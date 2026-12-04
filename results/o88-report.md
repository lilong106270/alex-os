# O82／o88 —— P3 第七步：curl/OpenSSL（2026-10-28 收官）

未改装 Ubuntu 24.04 curl 8.5.0 与 openssl 3.0.13 在客机 ext2 根上跑通：版本、HTTP GET 实测全过。验收 qemu_o88_test.py 定版 **6/6 两轮**（run1b/run2，同一棵树不重构建；MOUNTED／PROBE_DONE／CURLVERSION_OK／OPENSSLVERSION_OK／CURLHTTP_OK／NO_TRIPLE）；回归 o87 8/8、o86 7/7、o85 6/6、o84 7/7、o83 7/7、o82 8/8、o81 4/4（冒烟 35/35）。本步首轮即全过，**无内核改动**，纯造盘落地——o87 的 urandom 与 envp 两处修补在这里直接兑现（curl 的临时文件与子进程查找均无异常）。

## 造盘与一次造盘失败

curl 本体 297KB（PIE），libcurl.so.4 786KB，完整依赖链 27 个库（libssl.so.3、libnghttp2、libidn2、librtmp、libssh、libpsl、libgssapi_krb5、libldap、liblber、libbrotlidec、libunistring、libgnutls、libhogweed、libnettle、libgmp、libkrb5、libk5crypto、libcom_err、libkrb5support、libsasl2、libbrotlicommon、libp11-kit、libtasn1、libkeyutils、libresolv、libffi 及 libcurl 自身），真实增量 12.86MB；客机已有的 libcrypto/libz/libzstd/libc 不用再补。openssl 二进制 1MB，只要 libssl/libcrypto，基本白送。

首轮（run1）连 QEMU 都没进：mke2fs -d 在 96MiB 卷里塞文件时报 `Could not allocate block`——侦察时算的“还剩 9MB”漏了 ext2 元数据开销（inode 表、位图、保留块），87MB 文件＋元数据刚好顶穿。卷大小是参数化的（GPT 从尺寸现算），没必要为省空间砍真实依赖：make_ext2_root 的默认卷从 96MiB 改到 128MiB，重跑即 6/6。回归链同样跑在 128MiB 盘上。

HTTP 实测方法：测试在宿主上起 http.server（每次挑空闲端口），探针以该端口号为参数、经 QEMU 用户网关 10.0.2.2 直连取文件（IP 字面地址，DNS 本步不验）。

## 边界

- DNS 不验：客机 DNS 要走 QEMU 用户网的 UDP 转发，本沙箱宿主 UDP 被封，测了也是环境问题；验收一律用 IP 字面地址。
- HTTPS 未验（stretch 项）：镜像里尚无 CA 包，OpenSSL 在客机里的配置与 provider 加载行为未知；HTTP 收官不依赖它。
- git-remote-http 仍不可用：它要 libcurl-gnutls.so.4，与本步进盘的 libcurl.so.4 不是同一个 SONAME。
- 带进下一步的边界（与此前一致）：pty 仍未实现、Debian 工具模块与 Locale::gettext 未入盘、_ctypes/_ssl/_sqlite3 需的库未入盘按需补（注：libssl.so.3 本步已进盘，_ssl 只差模块本身）、stat uid/gid 写死 1000、chroot 内绝对链接未重根、ext2 无日志（P5）、三级间接未做、socketpair 可读判定无 EOF 项。
