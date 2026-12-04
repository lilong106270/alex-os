# O80／o86 —— P3 第五步：Perl（2026-10-28 收官）

未改装 Ubuntu 24.04 perl 5.38.2 在客机 ext2 根上跑通：版本、hello、strict＋warnings 运算、数组＋正则＋写文件脚本、反引号外调 echo 全过。验收 qemu_o86_test.py 定版 **7/7 两轮**（MOUNTED／PROBE_DONE／PERLHELLO_OK／PERLSTRICT_OK／PERLSCRIPT_OK／PERLSYSTEM_OK／NO_TRIPLE）；回归 o85 6/6、o84 7/7、o83 7/7、o82 8/8、o81 4/4（冒烟 35/35）。本步首轮即 7/7，**无内核改动**，纯造盘落地。

## 造盘

解释器本体 4MB，ET_DYN（高地址布局，无 o85 式低地址问题），依赖仅 libm/libc/libcrypt——客机补 libcrypt.so.1 一项。核心库只取 perl-base 一个目录 5.1MB：strict/warnings/Carp/Config/Cwd/IO/POSIX/Socket 与 auto/ 下的编译扩展全在里面。/usr/share/perl5（1.6MB，Debian 工具模块 Dpkg/Git/Debconf）与 perl5/5.38（80KB，Locale::gettext/Text::Iconv）属冷门，暂不进盘。整根约 59MB，96MB 卷够用。

## 边界

- 反引号外调链路（fork＋管道＋/bin/sh）已验过；system() 走同一链路，未单独列项。
- /usr/share/perl5 与 perl5/5.38 的模块未入盘，需要 Dpkg/Git/Debconf 等 Debian 工具模块或 Locale::gettext 时再补。
- 带进下一步的边界（与此前一致）：pty 仍未实现、_ctypes/_ssl/_sqlite3 需的库未入盘按需补、stat uid/gid 写死 1000、O_CREAT 父缺失误回 ENOSPC、execve 不传 envp、chroot 内绝对链接未重根、ext2 无日志（P5）、三级间接未做、socketpair 可读判定无 EOF 项。
