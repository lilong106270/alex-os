# O66 — P1 第二步：标准 glibc 根布局＋真 coreutils 冒烟（编号 o72，2026-10-27 收官）

## 结论

**o72 定版 10/10**（同构建回归 o71 11/11、o64 7/7、o68 10/10 全绿）。

未改装的宿主 Ubuntu 24.04 coreutils 在 Alex OS 上经**标准路径**跑通：
`/usr/bin/ls /system/bin` 列表正确退出 0、`/usr/bin/cat` 读文件正确、
`/usr/bin/cp` 写盘建文件后 `ls /` 可见、回读内容一致。三个二进制的
PT_INTERP 都是原生的 `/lib64/ld-linux-x86-64.so.2`，无 rpath 绕行、无打补丁。

## 盘面（tools/make_android_disk.py 新增 ANDROID_DISK_GLIBC_STD=1）

在原 GLIBC 档（/system/lib64 的 ldx.so 绕行布局，保留兼容）之外加标准布局：

- `/lib64/ld-linux-x86-64.so.2`（宿主 ld 实体，236,616B）
- `/lib/x86_64-linux-gnu/`：libc.so.6、libselinux.so.1、libpcre2-8.so.0、
  libacl.so.1、libattr.so.1（ls/cp 的 DT_NEEDED 闭包，宿主逐项核对）
- `/usr/bin/`：ls、cat、cp（宿主原文件）

造盘沿用定序手工 FAT 五处扩展模式（目录项/簇分配/链/dir_bytes/写回）；
宿主侧 FAT 解析校验过目录结构与文件尺寸。64MiB 分区几何未动。

## 途中修掉的真 bug：st_ino 每次 stat 现编

o72 首轮 8/10：ls/cat 全过，cp 拒绝复制并报
`skipping file '...', as it was replaced while being copied`。

定案：`vfs.c` 的 find_node 用 `st->ino = ++next_ino`——同一文件每次 stat
都拿到**不同的 inode 号**。GNU cp 复制前后各 stat 一次核对源文件身份，
必然误判"被替换"；tar、find -samefile、test -ef 同类中招。

修复（永久进主线）：st_ino 改为路径的 FNV-1a 64 位稳定哈希（根目录保持 1，
哈希强制 ≥2）。stat/fstat 自洽，fd 在 open 时捕获的 ino 与路径 stat 一致。
代价：改名会改变 ino——与 Linux vfat 的目录项位置 inode 同款 caveat，
P2 文件系统语义层再统一处理。

## 观察到的优雅降级（无需动工）

- cp 先试 copy_file_range（326，未实现回 ENOSYS）→ 自动回退 read/write 完成复制。
- fadvise64（221）ENOSYS 被 glibc/coreutils 忽略。

## 诚实边界

- 客机 FAT 写路径给新文件存的是 **8.3 大写名**（COPIED.TXT）；读路径大小写
  不敏感，功能不受影响。LFN 写入列 P2 文件系统语义清单。
- getdents64 的 d_ino 仍是枚举序号伪造（idx+2），与 stat 的 ino 口径不一致，
  P2 一并统一为稳定身份。
- 本步只冒烟 ls/cat/cp 三件；coreutils 全家（及 bash、grep/sed 等）属 P1 出口
  与 P2 语料范围，后续按清单推进。

## 下一步

P1 余项：select/pselect、memfd_create、renameat、fallocate、inotify/signalfd
基础、/proc/self/status 合成、低地址双进程 ET_EXEC 同存活互扰 bug。
P1 整体收官时按用户定规拍 demo-p1.mp4（开机→终端→真 coreutils 实录）。
