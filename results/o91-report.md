# o91 收官报告 — P3 第十步：Rust 工具链落地（2026-10-31）

## 结论

未改装 Ubuntu 24.04 **rustc 1.75.0** 在 Alex OS 客机 ext2 根上完整跑通：
`rustc --version`、`rustc -O` 编译 hello（代码生成＋经 `cc` 链接）、
产物运行输出 **RUST-HELLO-42**。

验收 **6/6 两轮**（r10 2026-10-31 04:44、r11 05:05，同一棵树不重构建）；
回归链 o90 6/6、o89 6/6、o88 6/6、o87 8/8、o86 7/7、o85 6/6、o84 7/7、
o83 7/7、o82 8/8、o81 4/4 全绿（2026-10-31 06:48 第三遍链走完；
第一遍链死于造盘卷溢出、第二遍链被 VM 换代掐断，均非内核问题）。

## 造盘

- 闭包：librustc_driver（69MB）＋libLLVM-17（124MB）＋libstd .so＋
  19 个 rlib（137MB），外加传递尾巴 5 库（libedit/libbsd/libxml2/
  libicuuc/libicudata）——教训：maker 的 NEEDED 断言只查 tools 直接
  依赖，传递依赖靠宿主 ldd 全闭包对拍。
- sysroot 定案：Debian rustc 从规范化后的 librustc_driver 路径反推
  sysroot；客机 /lib 是真目录 → 推出 sysroot "/"。对策是造盘侧的
  `/lib/rustlib → ../usr/lib/rustlib` 镜像符号链接（非内核改动）。
- 链接名补齐：rustc 的链接行按名要 -lm/-lpthread/-ldl/-lrt/-lutil；
  入盘 libm.so 链接脚本＋libmvec.so.1＋四个版本存根
  （libpthread.so.0/libdl.so.2/librt.so.1/libutil.so.1），
  裸 .so 名以符号链接指向存根（glibc ≥2.34 的标准形态）。
- /usr/bin/cc → gcc 符号链接（rustc 默认链接器名）。
- 默认卷 512MiB → **1024MiB**：Rust 闭包约 340MB 把根目录撑过
  530MiB，mke2fs -d 在所有默认尺寸构建上失败；沿用"扩卷不砍依赖"。

## 真修复（全部留在定版树）

1. **MAX_PROC_FRAMES 65536→262144**（process.c）：rustc 三件套库的
   急切填充段约 61K 页，旧帽子在加载期顶穿，ld.so 报
   "failed to map segment from shared object"（libicudata.so.74）。
2. **futex FUTEX_WAIT_BITSET(9)/WAKE_BITSET(10)**（case 202）：此前
   未实现的 op 一律 -38，Rust 运行时直接 abort。宿主 strace 实证
   一轮 hello 编译打 19 次 WAIT_BITSET。超时按绝对时间换算
   （CLOCK_REALTIME 走 rtc、其余单调钟同刻度）。
3. **execve 刷新 lx_exe**：此前 /proc/self/exe 永远是最初启动器
   的路径，fork＋execve 后不更新。
4. **ext2 walk_f 的 ".." 真解析**：此前直接跳过，符号链接替换进来
   的相对目标自带 ".."（如 ../usr/lib/rustlib）时查错目录、全路径
   ENOENT——所有 ../ 相对链接此前全灭，只是没被踩到。
5. **进程 fork 认领 clone 的 child_stack**（lx_fork_impl 加 stack
   参数）：此前丢弃子栈，glibc posix_spawn 给孩子备的蹦床栈被扔
   掉，孩子在父栈复印件上醒来、蹦床弹出全零，每个 Rust std 派生
   的孩子都死在 execve 之前（固定空指针 rip）。
6. **socketpair 放行 SOCK_SEQPACKET(5)**（case 53）：Rust std 的
   spawn 用 `socketpair(AF_UNIX, SOCK_SEQPACKET|SOCK_CLOEXEC)` 作
   子进程错误回传通道，此前只收 STREAM、回 -94。STREAM/SEQPACKET
   现落到同一字节环 pair（消息边界不保真，std 只写一个小错误包，
   够用）。
7. **spawn 错误通道三件套**（r8b→r10 的最后一堵墙）：父进程
   panic "the CLOEXEC pipe failed: EBADF"。宿主 strace 定案 std 的
   读走的是 **recvfrom(45)** 而非 read(0)，子进程的错误写走
   **sendto(44)**，两者此前都只认 TCP/UDP、对 EP_UNIX 回 -9。
   现 sendto/recvfrom 均接 EP_UNIX（upair_write/upair_read）；
   socketpair 按 SOCK_CLOEXEC 置 ep.cx（execve 据此真关写端，
   父侧 recvfrom 才见 EOF）；recvfrom 与 read 的 EP_UNIX 分支
   改为阻塞语义（非 nb 时睡眠等待数据/对端关闭，EINTR 回 -4），
   与管道读同款——否则父在子 exec 前抢读会吃 EAGAIN 被 std
   当致命错误。

## 诊断方法留档

宿主 strace 对拍是本步的决定性工具（futex op、SEQPACKET、
recvfrom 三处全靠它定案）。客机侧 spawn 姿势矩阵
（~/workspace/.scratch-o91/spawn*.rs）把 rustc 的派生拆成
posix_spawn 快路 vs fork 老路、捕获/继承 stdio、带/不带 env
逐项隔离；最终确认毒组合＝"捕获输出＋无斜杠名＋自定义 PATH"
（走 fork 老路＋错误通道）。内核临时诊断打印已全部拆除。

## 边界（带进 P3 收官与后续）

- cargo 未入册：crates.io 需网络；离线零依赖 cargo 可后评。
- clone3(435) 仍 -38 ENOSYS，glibc/Rust std 均回退旧路可活。
- pty 未实现；DNS/HTTPS 不验；git-remote-http 仍需 libcurl-gnutls。
- HPET tick 恒快 1.357 倍未修；stat uid/gid 写死 1000；
  chroot 内绝对链接未重根；ext2 无日志（P5）；三级间接未做。
- SEQPACKET 消息边界不保真（字节环近似）；SCM_RIGHTS 未实现
  （P6 图形前置要用，届时补）。
- fadvise64(221) 未实现，rustc 打一次 unimplemented，良性。

**下一步：sqlite3 补验小步（o92，语料最后一项），随后 P3 整体
收官：总报告＋demo-p3.mp4＋安装镜像刷新。**
