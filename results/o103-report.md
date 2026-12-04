# o103 报告 — P5 第一步：LTP/POSIX 子集基线

2026-11-01。P5 硬化的第一步不是先修，而是先量：把 Linux Test Project 的
syscalls 子集搬进客机跑一遍，得到一张可复测的基线分数表，后续每一步
修复都对着这张表刷分。本步只建基线＋归类，不改内核行为（唯一的内核
改动是途中补的 /proc/meminfo 合成文件，见下）。

## 方法

- LTP 官方源码（master），以 musl-gcc 静态构建 39 个 syscall 测试目录，
  收集 305 个测试二进制（剔除 *_16 变体），分 6 批（每批约 51 个，
  kill 家族与已知挂死项垫底）逐批全新开机跑。
- 运行器 tools/probe109.sh：逐个执行、每测 60 秒看门狗、结果逐测落盘
  （前四批用共享结果文件，后因数据完整性事件改为一测一文件，见下）。
- 验收 tools/qemu_o103_test.py：从磁盘镜像抠结果按 LTP rc 位分类
  （1=FAIL、2=BROK、4=warn 仍 PASS、32=CONF），另加进度看门狗
  （停滞 240 秒即切并抠部分结果——b3 的 mmap11 曾让旧版 harness
  白耗约 20 分钟，此后不再）。
- 途中修复：全套测试最初都在搭建期 TBROK 于缺 /proc/meminfo——内核
  /proc 合成表新增 id 5 meminfo（真实页计数），重建后全套才跑得动。

## 基线分数（302 个真实测试，另 3 个为 LTP 辅助二进制不计）

| 类别 | 数量 | 占比 |
|---|---|---|
| PASS | 166 | 55.0% |
| FAIL | 30 | 9.9% |
| BROK | 100 | 33.1% |
| CONF（测试自认不适用） | 5 | 1.7% |
| HANG | 1 | 0.3% |

**已裁定项（PASS＋FAIL）通过率 84.7%。** BROK 的大头不是断言失败，
而是测试在搭建期就退出（缺设备、缺 syscall、库函数前置检查不过），
所以 55% 的表面分低估了已实现语义的正确率；刷分的主战场是把 BROK
逐簇定罪：夹具缺口补夹具，真语义缺口进修复队列。

## FAIL 解剖（30）

- **fcntl 家族 26 个**：fcntl11/14/17/18/19/20/21/22/24/25/26/31/32
  的 32/64 位双版本全灭——记录锁（F_SETLK/F_GETLK/OFD 锁）语义是
  单一根因嫌疑，o104 第一优先。
- 其余 4 个：mmap18、mprotect01、mprotect04、nanosleep04。

## BROK 归类（100，主要簇）

- **waitpid 家族 10**（waitpid01/03/06/07/08/09/10/11/12/13）：进程
  等待语义簇，搭建期即 BROK，需逐个看原文定罪。
- **mmap 家族 10**（mmap01/02/08/09/14/15/16/20/21/22、munmap04）：
  多与地址/长度边界和文件映射搭建有关。
- **rename 家族 9、open 家族 6、kill 家族 6**（kill02/06/08/10/11/13）：
  kill 簇与 b1 的 fork 毒化事件相关（见下）。
- **夹具缺口**：约 10 个测试 TBROK 于 "Failed to acquire device"
  （LTP 要一块测试块设备做格式化/挂载，客机没有）——不是内核缺陷，
  补一块草稿盘夹具即可解锁。
- **seteuid 降权**：setresuid/setreuid 家族未实现回 ENOSYS，多个测试
  在降权搭建时 BROK（b2 实证）。
- 散点：fsync/getdents/stat/symlink/unlink/link/pipe/poll/read 等的
  边界语义，逐簇在 o104 处理。

## HANG（1）

mmap11：两次运行都卡死在内核里，LTP 自带超时与看门狗 SIGKILL 都救
不回（信号投递到不了），只能整机切断。o104 必查：mmap 边界路径的
内核死等。

## 两起完整性事件（比分数更重要）

1. **b1 的 fork 毒化**：kill02 跑完之后，同批后续全部测试首 fork 报
   EAGAIN，拐点精确落在 kill02。b2 把 kill 家族垫底后未复现。嫌疑：
   kill02/kill11 的大量子进程残骸未回收占满进程表。o104 用隔离探针
   定罪（单跑 kill02 后接 fork01）。
2. **b4 的结果文件块别名**：b4 全部 51 测串口证明都跑了，但共享结果
   文件的**第一个数据块**被一块 LTP checkpoint 共享页覆盖（文件头是
   "LTPM" 魔数，前 5 个测试的输出整段消失）。证据保存在
   results/o103-ltpm-evidence.bin（前 8192 字节）。嫌疑方向：MAP_SHARED
   写回落错文件/块，或块分配器把在用块二次分配。此事件后运行器改为
   一测一文件，b4 的 5 个受害测试单独重跑回收（access04/chmod06/
   creat06 BROK、chown03/close01 PASS）。**数据完整性问题列 o104 最高
   优先——它若咬到真实负载，丢的就不只是测试输出。**

## 附带结论

- clock_gettime01 在试点时曾挂死 ≥34 分钟，但 b6 正式跑只得 BROK
  未挂死，不稳定复现，列观察项。
- 批次运行中两次遭遇云 VM 换代/运行时重启（b3 被切、b5 被杀于
  39/51）：靠逐测落盘＋部分结果抠取＋断点续批全部回收，无整批重跑。
  工具链按既定 recover.sh 自愈。

## o104 修复队列（按优先）

1. 结果文件块别名 / MAP_SHARED 写回完整性（定罪探针先行）
2. kill02/kill11 fork 毒化定罪（隔离探针）
3. fcntl 记录锁家族（26 个 FAIL，最大单簇）
4. setreuid/setresuid 家族补实现（ENOSYS 解锁多个 BROK）
5. mmap11 挂死根因；waitpid/mmap BROK 簇逐个定罪
6. LTP 测试块设备夹具（解锁约 10 个夹具性 BROK）
7. mprotect01/04、mmap18、nanosleep04 四个散点 FAIL

基线全量数据：~/workspace/.scratch-o61/o103-final-tally.json；
逐批串口与摘要在 o103-b*/ 目录（大镜像已按草稿卫生清理）。
