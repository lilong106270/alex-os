# Alex OS — P3 阶段收官报告（运行时生态）

日期：2026-10-31
范围：路线图 P3 全部十步 o82–o91 ＋ 补验 o92（sqlite3）。语料覆盖率：命令行组全覆盖（见下表），每步定版两轮全绿＋回归链全绿后才收官。

## 逐步结论

| 步 | 内容 | 结果 | 关键修复/说明 |
|---|---|---|---|
| o82 | dpkg 离线装包 | 8/8 ×2 | 夹具 deb 的 DEBIAN 目录权限 0755 |
| o83 | postinst 脚本 | 7/7 ×2 | chroot＋per-proc lx_root；边界：chroot 内绝对符号链接未重根 |
| o84 | apt 离线源 | 7/7 ×2 | PIPE_CAP 65536；管道 EOF 语义（cnt>0 ‖ writers==0）；pty 以 Dpkg::Use-Pty=false 绕行 |
| o85 | Python 3 | 6/6 ×2 | 唯一真墙＝非 PIE ET_EXEC 低地址拒绝，删拒绝即过；_ctypes/_ssl/_sqlite3 未入盘 |
| o86 | Perl | 7/7 ×2 | 无内核改动 |
| o87 | git | 8/8 ×2 | /dev/urandom 合成；O_CREAT 父目录缺失报 ENOENT；execve 传 envp。边界：git-remote-http 需 libcurl-gnutls 未入盘 |
| o88 | curl/OpenSSL | 6/6 ×2 | 无内核改动；边界：DNS/HTTPS 未验（仅字面 IP＋http） |
| o89 | gcc | 6/6 ×2 | LX_BAND_HI→64MiB；stdc-predef.h 补盘；collect2 argv 扩容 |
| o90 | Go 1.22.2 | 6/6 ×2 ＋干净树再 ×2 | 大量真修复：ext2 块/inode 缓存、getdents 单次遍历、信号每线程化＋sigaltstack 真实现、fd 三层对齐 1024、clone 判据 CLONE_THREAD、MAP_SHARED 真回写、wait4 自旋修复 |
| o91 | Rust 1.75.0 | 6/6 ×2 ＋回归链全绿 | 七处真修复：MAX_PROC_FRAMES→262144、futex BITSET 绝对超时、execve 刷新 lx_exe、ext2 ".." 真解析、fork 认领 child_stack、socketpair SEQPACKET、recvfrom/sendto 接 EP_UNIX＋CLOEXEC 落地 |
| o92 | sqlite3 3.45.1 补验 | 8/8 ×2 | 无内核改动，纯造盘（libsqlite3＋libreadline 入盘） |

## 语料覆盖（P3 完成定义）

coreutils、bash、grep/sed/gawk、tar/gzip/bzip2/xz、findutils、util-linux、procps（P2/o81 冒烟 35/35 基础上）＋ dpkg/apt、Python 3、Perl、git、curl、OpenSSL、gcc、Go、Rust、sqlite3 —— 命令行组 100% 冒烟通过（未改装发行版二进制，ext2 根上真跑）。

## 演示视频 demo-p3.mp4

2560×1440（客机 1280×800 Lanczos 放大＋补边）、90 秒、真屏幕实录：开机解锁 → Go（version＋真编译＋运行 GO-DEMO-42）→ rustc（-O 真编译＋RUST-DEMO-42）→ gcc → python3 → dpkg 离线装包 → git → sqlite3 → curl → 退出。

制作说明（如实记录）：宿主云 VM 当日多次换代，全程单拍四次被掐断。最终成片由两段真录像在场景交界（bash 提示符静止帧）拼接：主体段（开机→Go→rustc，3494 帧中取 3417）＋补拍尾段（gcc→退出，356 帧中取 294），每段均为脚本化键鼠在 QEMU 内的真实操作、真实输出，无生成、无静态图轮播。

拍摄中确立的两条校验纪律（已固化进 demo_p3.py）：
1. 现场打字的源码文件一律以 `wc -c` 字节数核验（65/20/65/37），回显自带标记不可信——曾因此误判两拍。
2. go 冷编译在客机 TCG＋慢盘下需要热身（先 go version）＋单次不间断长窗口（45 分钟）；20 分钟超时重打会把命令灌进忙碌的终端，反而搅局。

## 边界与未决（转 P4/P5 清单）

- cargo 未入册（需网络拉 crates）；clone3、pty 未实现；SCM_RIGHTS 未实现（P6 图形前置补）。
- DNS 解析与 HTTPS 校验证书未验（o88 边界）；Python _sqlite3/_ssl/_ctypes 未入盘；sqlite3 WAL 模式未单独验。
- go 工具链冷编译耗时长（客机实测首编约 40 分钟量级，伴随低地址 mmap 窗 0x7EFD 段缺页密集）——性能与懒预留路径列入 P4 排查。
- HPET tick 恒快 1.357 倍（o90 留账）；memfd 共享写仍按私有处理。
- chroot 内绝对符号链接未重根（o83 边界）。

## 下一阶段

P4 服务语义：按路线图推进（进程/会话服务语义、日志、定时与常见守护进程语料）。
