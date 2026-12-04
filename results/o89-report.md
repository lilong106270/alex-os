# O83／o89 —— P3 第八步：gcc 编译 hello（2026-10-28 收官）

未改装 Ubuntu 24.04 gcc 13.3.0 在客机 ext2 根上编出动态链接 hello 并跑出 GCC-HELLO-42。验收 qemu_o89_test.py 定版 **6/6 两轮**（同一棵树不重构建；MOUNTED／PROBE_DONE／GCCVERSION_OK／GCCCOMPILE_OK／GCCHELLO_OK／NO_TRIPLE）；回归 o88 6/6、o87 8/8、o86 7/7、o85 6/6、o84 7/7、o83 7/7、o82 8/8、o81 4/4（冒烟 35/35）。

## 造盘

gcc 驱动本体 1MB（NEEDED 仅 libc）；cc1 30.5MB 与 collect2 336KB 住在 **/usr/libexec/gcc/x86_64-linux-gnu/13/**（`gcc -print-prog-name` 定案，不在 /usr/lib/gcc/13/ 下，造盘须原样镜像该路径）；as 750KB、ld 1.36MB 走 PATH 裸名查找，/usr/bin/as 与 /usr/bin/ld 送本体。链接件：默认 -pie 用 Scrt1.o＋crtbeginS.o/crtendS.o，libc.so 链接脚本指 /lib/x86_64-linux-gnu/libc.so.6＋libc_nonshared.a，libgcc_s.so 是 GROUP（libgcc_s.so.1 -lgcc）的脚本故 libgcc.a（3MB）也进盘，collect2 的 -plugin liblto_plugin.so（68KB）一并进盘。新库 7 件约 4.6MB：cc1 需 libisl/libmpc/libmpfr（libgmp 已有），as/ld 需 libbfd/libsframe/libctf/libjansson。头文件闭包：`gcc -H -E` 现算 stdio.h 程序共 25 个文件、145,504 字节，按相对路径原样入盘；默认卷 128MiB→**160MiB**（整根约 86MiB＋约 39MB gcc 闭包≈125MiB 文件，128MiB 卷连元数据都塞不下，o88 的老教训）。

## 三堵墙（均为内核改动，造盘补丁不算）

1. **低地址带 20MiB 顶穿（首轮 3/6，`[LX] execve load failed`）**。cc1 是非 PIE 的 ET_EXEC，段尾到 0x22C7228，而 LX_BAND 上限自 O38 起一直是 0x1400000（20MiB，按 Python 时代产物定的）。段一超带，加载器在非低地址分支直接回 -6。修法：LX_BAND_HI 扩到 0x4000000（64MiB，`src/lx.h`），`src/memory.c` 的物理预留同步扩到 [4MiB, 64MiB)，保住低地址身份镜像“内核永不占这段物理地址”的不变量。cc1 映射页约 7879 页＋解释器与库，仍在 MAX_PROC_FRAMES 16384 内。
2. **stdc-predef.h 漏盘（第二轮 4/6，features.h:480 fatal error）**。该文件在顶层 /usr/include（libc6-dev），不在 multiarch 目录；侦察的 `gcc -H -E` 清单没列出它——cc1 会预包含它，features.h 里那行在宿主是带守卫的 no-op。客机实编才暴露：清单补 `usr/include/stdc-predef.h` 一件。
3. **argv 上限截断 collect2（第三轮 4/6，`ld: no input files`）**。宿主 `-v` 实测：collect2 传给 ld 的是 50 个参数、1182 字节，而加载器三处全是按玩具程序定的上限——execve join 缓冲 1024 字节、argv 指针只读 16 个、`build_stack_linux_sep` token 上限 16 个且字符串区 860 字节。第 16 个之后的参数（Scrt1.o、.o 文件、-lc 等输入）全被静默丢掉，ld 自然报无输入。修法（三处一起扩）：execve join 缓冲 1024→4096 字节、指针上限 16→128、env join 1024→2048、#! 重组缓冲同步 4096；栈顶页重布局——向量区 [TOP-4096, TOP-3072)（128 槽）、字符串区 [TOP-3072, TOP-128)（2944 字节），argv token 上限 128、字符串上限 2600，argv＋env 指针合计限 95 以保向量区不溢进字符串区，rsp 改为页首。顺带：旧布局下向量区本身也只有 64 槽，argv 稍长就会把向量写进字符串区——这是同类潜伏缺口，不只 gcc 会踩。

附带观察（未修，记账）：cc1 途中调 clone3（0x1B7）打了一行 unimplemented，但 glibc 回退后编译正常通过；clone3 本体仍是缺口，留待需要它的程序。

## 边界

- DNS 不验（IP 字面地址口径与 o88 一致）；HTTPS 未验（无 CA 包）。
- git-remote-http 仍不可用（需 libcurl-gnutls.so.4 异 SONAME）。
- pty 仍未实现；Debian 工具模块与 Locale::gettext 未入盘；_ctypes/_sqlite3 需的库未入盘按需补（libssl.so.3 已在盘，_ssl 只差模块本身）。
- stat uid/gid 写死 1000、chroot 内绝对链接未重根、ext2 无日志（P5）、三级间接未做、socketpair 可读判定无 EOF 项（与此前一致）。
