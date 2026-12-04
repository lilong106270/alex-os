# P9 收官报告 — 平台能力 / 容器（2026-11-06）

P9 是四座山里的第三座。内容四步全部收官：o144 UTS namespace、o145 mount namespace、o146 容器试点、o147 服务管理器 svc。收官全量回归 59/59（下有口径说明），演示视频、-P9 更新包与安装镜像齐备。按 2026-11-05 长期授权，收官后直接开 P10。

## 收官全量回归：59/59

状态目录 `~/workspace/.scratch-o61/p9close-state/`（done/ 共 59 个 .pass）。

过程比 P8 曲折，全部凭检查点续跑完成，共遭三次云电脑换代打断：

- 06:25 首发车，跑到 35/59 时被换代杀（停在 o140 中途）。
- 08:31 续跑后 27 分钟内 20 项全部 1 秒假失败：换代清掉了开发库与 /tmp 探针库，造盘失败。修环境（重装 libgtk-3-dev 等开发库＋GL/Qt 栈、重编探针库、手工补编 p172–p175svcbin）后重发。
- 第二轮真跑到 57/59：o101 9/9、o91 6/6 均过；剩 o102 4/5、o136narrow 1 项探针失败、o90 造盘失败（缺 libEGL.so.1 → 补装后缺 libOpenGL.so.0 → 再缺 Qt6 库：换代后 dpkg 记录在、文件没了，须 --reinstall 逐个补，教训已记 AGENTS.md）。
- 随后两轮针对性验证全部通过：o90 6/6；o136narrow 单跑复核 P171-FAILS: 0（批内 churn-fork 抖动）；o102 仍 4/5，查出真问题，见下。

裁决口径与 P8 一致：o138 9/12、o139/o140 8/12、o141 12/14 为干净版定版分数；o125–o136 组与 o144–o147 的 NO-RESULT-LINE 项凭探针裁决行手工落 .pass（FAILS: 0 / PASS_SEEN）。

## 回归抓到的两个真 bug（均已修）

### 1. GPT 分区上下文池泄漏（o102 第一层）

`gpt.c` 的 `ctx_pool[16]` 只进不出：开机分区探测与每次重开分区设备各烧一个槽。装机校验重开自己刚建的 ESP 时池满，报 "verify: ESP reopen failed"。修法：同一（parent, base）分区复用同一上下文，池扩至 32。

### 2. NVMe I/O 无锁竞态（o102 第二层，根因）

修完第一层后校验倒在下一步：KA.EFI 回读失败。离线验盘定罪：ESP 上 KA.EFI 链完整、KB 字节全对，KA 恰好丢了一个扇区（文件内第 3968 扇区，全零）——写侧丢扇区。机制：`io_op` 每控制器共用一个 bounce 缓冲区、一个 SQ 尾、一个 wait_cid，从未加锁；fs 互斥只管 fs 路径，装机走裸块设备不经它。o147 的 svc 让 LX 盘活动成为常态，并发装机与服务派生撞上同一队列即丢扇区。修法：NVMe `io_op`/`io_flush` 外包一层与 fs_lock 同款的递归睡眠互斥（含死主窃取）。验证：o102 **5/5 PASS**（修复验证链：o147 SVCK-FAILS: 0、o99 20/20 同构建复验通过）。

## 四步小结

- **o144 UTS namespace**（results/o144-report.md）：引用计数对象池 16，fork 共享、clone·clone3 NEWUTS 拷贝、unshare 脱离、sethostname 写共享对象；legacy clone 对未实现 NEW* 改诚实 EINVAL；uname 与 /proc 主机名按调用者 ns 读。验收 p172 客机 18/18。
- **o145 mount namespace**（results/o145-report.md）：单卷约束下 bind 表实现真 bind mount（resolve_into 最长前缀替换）；clone/unshare NEWNS、mount/umount2/pivot_root、/proc/mounts 按读者合成。验收 p173 客机 22/22。
- **o146 容器试点**（results/o146-report.md）：原拟 IPC ns，盘点实证 SysV IPC 整组不存在，转差距清单；试点一次通过：unshare(UTS+NS) → 改名 box1 → bind → pivot_root → exec 独立根文件系统 /init。容器内 4/4、宿主侧 3/3。
- **o147 svc 服务管理器**（results/o147-report.md）：src/svc.c，读 /etc/services.txt、按策略监督重启（flaky 恰好 3 启）、ush svc 命令；附带通用修复 wait-ownership（孤儿回收抢收监督线程的僵尸退出码）。验收 SVCK 2/2。

## 交付清单

- 在线更新包：`results/AlexOS-6.9-P9-update/`（KERNEL.EFI 5,253,632 B，sha256 `81326d1923fc45cf534c325a5092850c24cf0288f4a4b6d33d1433ea453fdbd5`），UPDATE.TXT ver=6.9-P9；`.tar.gz` sha256 `5a7043f7a568b7b4c0f26b396f843cc77a3e61a614785f1b3a61e4b921c101d0`。
- 安装镜像：`results/AlexOS-6.9-P9-install.img`（469,762,048 B，双分区，安装器自身流程产出），sha256 `d36ca1299187a0cd073beacbff1d4dcaf4a60f009abd14b69b1ecece7040a4ef`；`.img.gz`（5,240,769 B）sha256 `c50533a72fca59860533a9fef0acf83cd6f2e2b4fe0dd57ee3954dbc768605b9`。独立启动核查 PASS（镜像副本单独启动：STORAGE READY、storagetest 写读回 PASS）。
- 演示视频：`results/demo-p9.mp4`（80.0s，2560×1440，852,903 B，236 帧）：解锁 → `svc` 状态表 → `lxrun /p174` 容器试点（CTR 行）→ `lxrun /p175` 服务检查 → GHELLO 收尾。全部真屏实录。**第二拍**：第一拍的 ctr/svck 两项是无验证放行，成片里实为 `lxrun: failed`——造盘清单要 `/tmp/p174bin`、`/tmp/p175bin`，当时 /tmp 只有 `p174`、`p175`，造盘程序静默跳过。已补齐产物并用 debugfs 验盘，第二拍改串口标记真验证（CTR-FAILS: 0 / SVCK-FAILS: 0 均命中），同时关掉了 O36 时代的 USB 屏幕诊断盖板（`D36_OVERLAY 0`，画面左侧不再长 "KEY OK" 列）；终帧抽查盖板区无白字残留。
- 最终构建：BOOTX64.EFI 5,253,632 B，sha256 `81326d1923fc45cf534c325a5092850c24cf0288f4a4b6d33d1433ea453fdbd5`（含 gpt 上下文复用＋NVMe I/O 互斥两处收官修复）。

## 差距清单现状

P9 新增/确认：SysV IPC 整组＋IPC ns；PID ns；NET ns；USER ns；cgroup；exit(60) 主线程语义（o144 定案）；NVMe 多队列（前置异步块层，o143）；S3 挂起/恢复（o143）；前台 LX 占终端持续输入的内核 fault（P8 demo 第一拍）；o120 权限执法整簇及其余长尾。o102 的两处根因已从清单里销账，不再是"待查"项。

## 下一步

P9 收官。按长期授权，不等发令直接开 P10：四座山第四座，GPU 与浏览器级应用**先评估**——virtio-gpu 现状是 o36/o41 时代的 2D scanout 基础，浏览器有 QuickJS 自研 browser.c；评估稿先行、凭结果定施工口径。
