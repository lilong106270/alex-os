# O76／o82 —— P3 第一步：dpkg 离线装包主链（2026-10-27 收官）

P3 运行时生态首项 dpkg/apt（离线源）的第一小步：**未改装的 Ubuntu 24.04 dpkg 1.22.6 在客机 ext2 根上把真 .deb 装到底**。验收 qemu_o82_test.py 定版 **8/8 两轮**（MOUNTED／PROBE5_DONE／DEBX_OK／DPKGI_OK／STATUS_OK／QUERY_OK／HELLO_X2／NO_TRIPLE）。

## 客机盘面新增

- 二进制：dpkg、dpkg-deb、dpkg-query、dpkg-split、diff（/usr/bin），ldconfig（静态）、start-stop-daemon（/usr/sbin）；sh → bash 符号链接。
- 库闭包新增：libmd.so.0、libbz2.so.1.0、liblzma.so.5、libz.so.1、libzstd.so.1（造盘 NEEDED 断言覆盖）。
- /var/lib/dpkg 骨架（info/updates/triggers＋空 status）按真实布局预置。
- 夹具包 alex-hello_1.0_amd64.deb 由造盘脚本用宿主 dpkg-deb 现场构建（--root-owner-group；DEBIAN 目录须 chmod 0755 否则宿主 dpkg-deb 拒绝）。

## 五堵墙（逐轮串口＋宿主 strace 定案）

1. **uid 人格**：dpkg 报 "requested operation requires superuser privilege"——lx 的 getuid 全家恒回 1000。改回 0（单用户系统的人格即 root），setuid 家族维持接受。
2. **chown 全家缺失**：uid 改 0 后 dpkg-deb 的 tar 子进程以 root 解包、逐文件 chown 0:0，ENOSYS 被 tar 当致命错。补真实现：chown(92)/lchown(94)/fchown(93)/fchownat(260，含 NOFOLLOW/EMPTY_PATH/dfd)；ext2 侧 ext2_chown 按 inode 原始布局 RMW 写 uid/gid 低＋高 16 位与 ctime；FAT/ramfs 无所有者概念按接受。
3. **rmdir(84) 整个未实现**：dpkg 失败清理时对普通文件也调 rmdir（宿主 strace 实证），ENOSYS 被当致命错。并入 unlink 实现＋目录校验（非目录 ENOTDIR）。
4. **PATH 与必备程序**：dpkg 装机前检查 root PATH 上 sh/diff/ldconfig/start-stop-daemon，缺一拒装。lx_env PATH 扩为 root 常规形状（/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin），四程序入盘。
5. **dpkg-split 缺失**：dpkg 装包前经 PATH 调 dpkg-split -Qao 做归档重组，补入盘面。

顺带：fchmodat2(452) 并入 fchmodat 实现（dpkg-deb 解包设权限在用，原 ENOSYS 靠其内部降级绕过）。

## 实证（串口原文）

```
Selecting previously unselected package alex-hello.
(Reading database ... 0 files and directories currently installed.)
Preparing to unpack /pkgs/alex-hello_1.0_amd64.deb ...
Unpacking alex-hello (1.0) ...
Setting up alex-hello (1.0) ...
DPKGI rc=0 → 文件回读 ALEX-DEB-HELLO-42；status: install ok installed；dpkg-query -W: install ok installed 1.0
```

## 边界（带进 o83 及以后）

- **postinst 未通**：夹具包无维护者脚本。dpkg 跑脚本要 chroot(161)（lx 未实现）＋脚本 #! 执行，两件都在 o83。
- stat 的 uid/gid 仍写死 1000（ext2 inode 真实所有者未透传到 lx_fill_statbuf），ls 显示的所有者不可信；chown 本身已真落盘。
- vfs_open 的 O_CREAT 在父目录缺失时回 ENOSPC 而非 ENOENT（dpkg 首轮 triggers 锁文件的假 ENOSPC 即此），属已知小疣。
- sync_file_range(277) 仍 ENOSYS，dpkg 容忍（rc 不受影响）。
- apt 本体未碰：离线源（file:// 仓库＋apt-get update/install）排在 postinst 之后。
