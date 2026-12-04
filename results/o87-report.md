# O81／o87 —— P3 第六步：git（2026-10-28 收官）

未改装 Ubuntu 24.04 git 2.43.0 在客机 ext2 根上跑通：版本、init、add、commit、log、status、diff、本地 clone 全过。验收 qemu_o87_test.py 定版 **8/8 两轮**（run4/run5，同一棵树不重构建；MOUNTED／PROBE_DONE／GITVERSION_OK／GITCOMMIT_OK／GITSTATUS_OK／GITDIFF_OK／GITCLONE_OK／NO_TRIPLE）；回归 o86 7/7、o85 6/6、o84 7/7、o83 7/7、o82 8/8、o81 4/4（冒烟 35/35）。首轮 4/8 → 第二轮 4/8 → 第三轮 7/8 → 第四轮 8/8，三堵墙逐个现形、逐个修通。

## 三堵墙（均为内核改动）

1. **/dev/urandom 合成端点**（首轮 4/8，add 报 `unable to get random bytes for temporary file`）。git 建临时文件除调 getrandom 外还会 open /dev/urandom，而客机根本没有 /dev 层。顺 EP_NULL 模式加 vfd=2：open 特判接 /dev/urandom 与 /dev/random，read 回 rng_bytes，write 丢弃，stat 仍报字符设备。修后随机字节报错消失。
2. **O_CREAT 父目录缺失改报 ENOENT**（第二轮 4/8，add/hash-object 报 `unable to create temporary file: No space left on device`）。探针 TEMP-O87D 钉住失败 open：`.git/objects/9f/tmp_obj_xxx`（O_RDWR|O_CREAT|O_EXCL）回 ENOSPC；宿主 strace 对照揭示 git 的算法是先试建、拿 ENOENT 后才建 fanout 目录、换名重建——它依赖 ENOENT 触发重试。根因是 vfs_open_impl 的建文件分支失败一律报 ENOSPC。修法：建文件前查父目录，缺失回 ENOENT、非目录回 ENOTDIR，只有父级正常而建文件本身失败时才报 ENOSPC。临时探针已拆干净。
3. **execve 传 envp**（第三轮 7/8，clone 报 `git-upload-pack: command not found`、127）。宿主 strace 证明本地克隆也走 `sh -c "git-upload-pack ..."`，sh 能找到它是因为 git 启动时把 exec 目录（/usr/lib/git-core）加进了 PATH；而我们的 execve 一直丢弃 envp，子进程永远拿合成环境。修法：case 59 在拆旧镜像前把 rdx 的 envp 和 argv 一起拷出（\x01 join）；栈构建器加 envargs 参数，argv＋env 共用 1024 字节字符串区（argv 优先、超限 env 变量丢弃，单变量 ≤255 字符、超 64 个丢弃；NULL envp 回落合成环境）；spawn 老路（lxrun）不变。

## 造盘

git 本体 4MB，ET_DYN，NEEDED 仅 libpcre2-8/libz/libc——客机全有，**零补库**。/usr/lib/git-core 必须 symlinks=True 整目录复制：约 150 个助手是指向 git 本体的相对符号链接，解引用复制会把 4MB 复制 150 多份撑爆 96MiB 卷；/usr/share/git-core 模板 120KB（init 用）。整根约 74MB，96MiB 卷够用。git-remote-http 需 libcurl-gnutls，未入盘（见边界）。

## 边界

- 远程 http(s) 克隆/拉取不可用：git-remote-http 需 libcurl-gnutls 未入盘；本地 clone 已验过。curl/OpenSSL 步可能与此缺口会合。
- pty 仍未实现（本步只验非交互 git 命令）。
- /usr/share/perl5 与 perl5/5.38 的模块未入盘、_ctypes/_ssl/_sqlite3 需的库未入盘按需补、stat uid/gid 写死 1000、chroot 内绝对链接未重根、ext2 无日志（P5）、三级间接未做、socketpair 可读判定无 EOF 项。
- 本步已从边界清单划掉两项：O_CREAT 父缺失误回 ENOSPC（已修为 ENOENT）、execve 不传 envp（已传）。
- 诊断探针 probe92-diag.sh 与 qemu_o87diag_test.py 留在 tools/，供后人复用；TEMP-O87D 已拆。
