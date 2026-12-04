# o127 — P7 挂账清扫第 4 项：clock_gettime02 与时钟语义

2026-11-04 收官。o120 记的「两宗」都销了，实跑中还揪出
真正的批次杀手：**给 clock_gettime 传一个 PROT_NONE 页
当结果指针，会让内核在内核态写穿 fault、整机 halt**——
这才是当年楔死整批的机制之一，现已堵死。

## 修复（src/process.c，case 228/229/403/404）

1. **非法 clock id 回 EINVAL**：此前任何非零 id 一律当
   MONOTONIC 返回成功，LTP 的 MAX_CLOCKS/MAX_CLOCKS+1
   用例「意外通过」。现按内核口径校验：静态时钟 0..9
   与 11（TAI）合法，其余（含负数与动态 cpuclock 编码）
   EINVAL；且**校验先于碰用户指针**（EINVAL 先于
   EFAULT，与内核 do_sys_clock_gettime 同序）。
2. **PROT_NONE 写穿硬化**：数值范围检查之后再过
   lx_buf_denied(…, writable)——PROT_NONE 页数值上在
   范围内、旧代码直接写 → `[FAULT] cs=00000008` 整机
   halt（v1 实跑在 clock_gettime02 第 3 个用例复现，
   cr2 为 arena 内的 PROT_NONE 页）。这是 o120 给
   read/write 加的同一道防护，时钟路径此前没挂。
3. **CPU 时间改真账**：CLOCK_PROCESS/THREAD_CPUTIME_ID
   此前返回墙钟 tick（进程睡着 CPU 时间也涨）。现接
   sched 的每线程 uticks/kticks 采样计数：进程时钟按
   /proc/self/stat 同一口径汇总本进程全部线程。
4. **顺带**：clock_gettime64/getres64（403/404）由
   ENOSYS 改为与 228/229 共体（本机 timespec 同为
   16 字节）；clock_getres 传 NULL 合法化（返回 0）。

## 验收

- probe157（/p157）全过：非法 id ×5 双调用 EINVAL、
  EINVAL 先于 EFAULT、PROT_NONE 指针 EFAULT 且进程
  存活、getres NULL、time64 双胞胎与 228 一致；语义
  判别组：睡 300ms 时 THREAD_CPUTIME +0ms（MONOTONIC
  +310ms），忙等 300ms 时 CPU 时间 +160ms（tick 采样
  粒度内）。
- **LTP 实测与宿主基线逐行一致**：同一批 LTP 二进制
  在宿主（内核 7.0）与客机各跑一遍——clock_gettime02
  10/10 TPASS、Summary passed 10；clock_gettime01
  16 TPASS、0 FAIL。两边都只跑出编译期在册的变体集
  （此构建无 time64 变体），客机不多不少。o120 的
  clock_gettime02 FAIL 就此转 PASS；01 保持 PASS 且
  其 setup 的 utime 自旋不再出现。
- 回归 o87 8/8。

## 边界与挂账

- REALTIME_COARSE/ALARM/TAI 为近似映射（RTC 秒级／
  单调时钟），无 NTP 闰秒与挂起计时，BOOTTIME＝
  MONOTONIC。动态 per-process cpuclock id 不支持
  （EINVAL）。
- 本次只给时钟路径挂了 lx_buf_denied；**其余 syscall
  的用户指针写穿同类风险仍在**（凡 lx_range_ok 后直接
  解引用写回者）——列为后续「写穿硬化」清扫项，不在
  本步展开。
- LTP 变体在 TCG 下启动慢（单个测试双变体约 10 分钟
  级），验收 harness 已改按 Summary 计数等待；批量
  复跑 LTP 时注意这一量级。
