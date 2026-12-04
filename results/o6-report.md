# LongOS 4.19 — O6 轮报告（调度负载均衡＋IPI 唤醒）

日期：2026-10-21 晚。用户令"继续"（取 O5 收尾菜单第一项：O4 的调度欠账）。

## 做了什么

**基线先行**：先只加计数（last_cpu 记录＋迁移计数）量出无亲和基线——
同一验收场景（-smp 4、双 SPIN 跑完）**mig=20**，
且 IPI 通路先行接入后 ipi=25。

**O6-1 last_cpu 亲和两遍挑选**（sched.c）：thread_t 新增 last_cpu
（切出时记录、创建时 -1）。sched_common 的挑选改两遍：第一遍只取
last_cpu==本核（或从未运行）的可运行线程；第二遍才偷任意线程
（亲和只是偏好、不是钉住，忙核的活仍会被空闲核偷走）。
迁移计数（被 !=last_cpu 的核选中且 last_cpu>=0 时 +1）经
sched_stats 导出，内核 shell `smp` 命令新增一行
`[SMP] mig= ipi= switches=`（十六进制）。

**O6-2 IPI 唤醒**：新区向量 0x31（interrupt_register，handler =
apic_eoi + sched_ipi→sched_common，等同一次额外抢占点）。
smp_ipi_resched(idx)（ICR fixed/edge/assert＋投递状态自旋等待＋
ipi_sent 计数）。kick_idle_aps()：在 sched_lock 下快照
cur==本核 idle 上下文的 AP 列表，解锁后逐个发 IPI（过期快照最多
多发一次无害 IPI；BSP 不踢，它的 home 是 th[0] 不是 idle）。
三个可运行转换点统一接 kick：thread_create、sched_thread_release
（用户进程 spawn 的放行点）、sched_tick 里 BSP 唤醒睡眠者后
（woke>0 才踢）。

效果（同场景复测两次）：**mig 20 → 4 / 5**（降约 75–80%，门限
定为 10）；W 阶段「运行中再 spawn 一个」后 ipi 22→26 / 22→27
（spawn 踢醒实证）。负载没有被亲和钉死：第二遍 steal 保证空闲核
总能拿到活，双 spin 在 4 核上并发跑完的时间与基线一致。

## 顺手挖出的真 bug（非 O6 引入，被 O6 触发）

**install.c 的 verify_buf 写死 320,000 字节**——O1 时代按当时 EFI
尺寸定的常数，O5 的 EFI 恰好 320,000 卡在边界上没爆；O6 的 EFI
长到 321,024 后 install 的写后回读校验直接报
`verify: image too large`，install/O2/O3 三个验收连环失败。
改为 `verify_buf[SELFIMG_CAP]`（1MiB，与捕获上限同源），常数
不再随 EFI 尺寸过期。

**验收基建加固**：qemu_o2/o3/o6_test.sh 原先没有失败清理，
脚本中途死掉会留下残留 QEMU 占内存（本机 8GB 无 swap），在套件
连跑时把后续测试拖进超时与采样抖动（本次 O4 hearts 与 O6
online 两次假失败均源于此级联）。三个脚本统一加 EXIT trap 按
PID 收尸；回归流程改为每测后检查残留数（全程 0）。

## 验收

- tools/qemu_o6_test.sh（新）：双 spin 完成＋mig≤10＋ipi>0＋
  W 阶段 spawn 后 ipi 增长＋storagetest。PASS（mig=5，ipi 22→27）。
- 全量回归：官方 NVMe 两段式 / install / power / O2 / O3 / O4 /
  O5（15 项）全 PASS；宿主机存储测试 4/4；探针 23/23 零 False。
- 介质：results/LongOS-4.19-install.img 已刷新（EFI 321,024 字节）。
- diff：results/longos419-full.diff（100 文件，9,519 行）。

## 诚实的边界

- 亲和是单 hint（last_cpu）而非运行队列长度模型：N 个线程挤在
  一核时不会主动往外推（靠抢占后第二遍 steal 自然扩散）；没有
  优先级/权重概念，所有线程仍是等权 round-robin。
- IPI 只踢「当前正跑 idle 上下文」的 AP；目标核在关中断临界区
  时 IPI 挂起、临界区结束立刻送达（可接受）。kick 快照与发送
  之间有竞态窗口，最坏多发/漏发一次——漏发时退化为等下一 tick
  （即 O4 行为），不会丢唤醒。
- 仍是⼤内核锁：kick 与挑选都在 sched_lock 语义下，fs/驱动没有
  细粒度锁；IPI 风暴上限 = 每次可运行转换最多 (CPU-1) 发，
  当前负载量级无压力。
- 唤醒延迟未做定量测量（无客户机内高精度计时断言），只验
  功能性（ipi 增长＋spin 完成时间无退化）。
