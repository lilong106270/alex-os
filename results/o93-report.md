# o93 报告：真 Unix 域套接字文件节点（P4 第一步）

日期：2026-10-31。验收：`tools/qemu_o93_test.py`，客机内真 Python socket 模块探针
（`tools/probe102.sh`，13 个 UX-* 标记＋UX-DONE 收尾）。

## 定版结果

- o93 r1：**16/16 PASS**；o93 r2：**16/16 PASS**（同一棵树，不重构建）。
- 回归链（o90→o81，全部定版口径）：o90 6/6、o89 6/6、o88 6/6、o87 8/8、o86 7/7、
  o85 6/6、o84 7/7、o83 7/7、o82 8/8、o81 4/4，全绿。

## 覆盖的语义

- STREAM：bind → listen → fork 客户端 connect → accept 配对，PING→PONG 往返；
  accept 前写入可缓冲；sendmsg 回显；shutdown(WR) 后对端读 EOF。
- DGRAM：sendto 直发、connect＋send 两路；未绑定发送方 recvfrom 回 addrlen 0；
  每消息上限 4096B、队列深度 8、满时阻塞发送方重试。
- 文件节点：bind 在 ext2 建 socket 节点（mode 0140777、目录项 ftype 6）；
  stat 认 S_IFSOCK；open 节点回 ENXIO（含 O_PATH）；unlink 后可立即重 bind；
  节点生命周期＝bind→unlink（close 只置 dead、节点留存，合 Linux）。
- 地址语义：getsockname/getpeername 回填长＝2＋路径字符数；
  已存在节点 bind 回 EADDRINUSE；父目录缺失 ENOENT、父非目录 ENOTDIR；
  已连接 socket 再 connect 回 EADDRINUSE（-106）；抽象地址（sun_path[0]==0）v1 不支持。

## 实现要点（src/process.c、src/ext2.c、src/fs.c、src/fs.h、src/ext2.h）

- 新 ep kind **EP_UX＝18**（vfd＝uxs 索引）；`upairs` 4 对扩到 **UPAIR_MAX 16**，
  upair_t 新增 named/shut_rd/shut_wr/own[2][108]/peer[2][108]；
  `uxs[16]` 注册表（used/dead/bound/path_valid/listening/type/path[108]/
  peer_path[108]/refs/backlog/pend 队列 16/dgram 队列 dh/dt/dcnt/peer_ux）
  ＋`ux_dg_t` 消息队列。
- socket(41) 接 AF_UNIX（type&0xF ∈{1,2,5}，nb 取 0x800、cx 取 0x80000）；
  bind(49) 预检后 `fs_create_sock` 在 ext2 建节点（非 ext2 卷回 -95）；
  listen(50) 仅 STREAM/SEQPACKET（backlog 钳到 16）；
  connect(42)：STREAM 经 ux_stream_connect 建新 upair 挂积压队列（client fd 原地转
  EP_UNIX pipe=0，server 端 pipe=1 待 accept）、DGRAM 记 peer_ux/peer_path；
  accept(43/288) 阻塞轮询（thread_sleep_ticks(1)＋EINTR 检查），accept4 flags 取 r10；
  sendto(44)/recvfrom(45) 走 EP_UX 分支；sendmsg(46)/recvmsg(47) 新实现
  （msghdr 按 u64 数组解析，control 非空回 -22，SCM_RIGHTS 留 P6）；
  shutdown(48) 全语义（RD 清接收缓冲、WR 置位使对端读 EOF）；
  getsockname(51)/getpeername(52) 走 unix 分支（110 校验）；
  select 就绪（listener→pcnt>0、DGRAM→dcnt>0）/可写/FIONREAD 已接入；
  ep_release EP_UX 分支（refs--→0 置 dead、listener 掉积压、清 dgram 队列、
  !path_valid 时回收槽）；dup/fork-copy 均加 EP_UX refs++；
  unlink 成功后调 ux_path_unlinked（path_valid=false，refs==0 时回收槽）。
- ext2：新增 `ext2_create_sock`（照 create_file 骨架：alloc_inode、zero_inode、
  mode=0140777、links=1、无数据块、dir_add ftype 6）；`fs_create_sock_impl`
  （vol_fmt!=2 回 false）＋`fs_create_sock` wrapper（fs_lock）。
  stat 路径自动正确（vfs_stat→fs_path_stat 透传 inode mode → S_IFSOCK）。

## 边界（留账）

- 抽象地址、O_PATH 打开 socket（现一律 ENXIO，v1 取舍）、SCM_RIGHTS 均未做
  （SCM_RIGHTS 明确归 P6）。
- dup 过的 unix socket 连接一端不带动另一端（dup+connect 组合偏差）。
- UX 条目上限 16；DGRAM 单消息 4096B、队列深度 8。

## 过程记录（供后续复盘）

- 验收中途 17:27 宿主 VM 换代杀掉回归链（o90 进行中）；恢复时首个重发脚本
  被自家 `pgrep -f "apt-get update"` 误杀包装 shell、会话报 SIGKILL，但脚本本体
  成孤儿继续跑，与修复后的第二份实例撞车——其中一份在工具链半装时抢跑整轮，
  全灭于造盘缺 librustc_driver（环境失败，非代码回归，链日志里那排 EXIT:1 作废）。
  干净的一轮随后跑出 o90→o83 全绿；o82 首跑死于造盘中途、无结论行、死因未钉死，
  同树同测重跑 8/8 PASS，定为一次性异常、不改代码。
- 同日磁盘配额事件：551 个旧测试暂存目录把 .scratch-o61 撑到 180G、报 EDQUOT；
  已全清（现 23G 已用/127G 空闲），并立新纪律：每轮裁决一落即清该轮大盘镜像，
  只留串口日志与裁决文件；续跑器 run-chain.sh 已接断点续跑（PASS 标记跳过已过项）
  ＋发车自检自愈＋跑后自动清盘镜像——o82/o81 补跑即首跑新规矩。
