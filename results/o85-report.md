# O79／o85 —— P3 第四步：Python 3（2026-10-28 收官）

未改装 Ubuntu 24.04 python3.12.3 在客机 ext2 根上跑通：`python3.12 --version`、`python3 -c` 核心导入组、写文件＋json 脚本三段全过。验收 qemu_o85_test.py 定版 **6/6 两轮**（MOUNTED／PROBE_DONE／PYHELLO_OK／PYIMPORTS_OK／PYSCRIPT_OK／NO_TRIPLE）；回归 o84 7/7、o83 7/7、o82 8/8、o81 4/4（冒烟 35/35）。

## 造盘

解释器本体 8MB 只依赖 libm/libz/libexpat/libc（无独立 libpython），客机补 libexpat.so.1 一项即可；/usr/bin/python3 → python3.12 符号链接。标准库全量 55MB，剪后约 14MB：去掉 test、tkinter、ensurepip、venv、pydoc_data、__phello__、全部 __pycache__，以及 config 目录（其 27MB 是给嵌入式链接的 libpython3.12.a 静态归档，运行时用不上；_sysconfigdata 本就在标准库根目录）。布局与宿主一致（/usr/bin/python3.12＋/usr/lib/python3.12），不用改 sys.path。整根约 50MB，96MB 卷够用。

## 唯一真墙：低地址 ET_EXEC＋解释器被拒

首轮 2/6：`python3.12 --version` 一跑即报 `[LX] dynamic binaries not supported yet`，探针随后无输出、900 秒等满。根因：Ubuntu 的 python3.12 是 ET_EXEC（非 PIE），段落在 0x400000 经典低地址，加载器将其划进 LX_BAND；而低地址带＋PT_INTERP 的组合被一行历史拒绝挡住（当时低地址程序只有 musl 静态的，从没走过解释器；bash 能跑因它是 ET_DYN）。核查确认低地址路径本身已通——段已映射进带内、lx_phdr/lx_brk 按低地址算、解释器固定挂高地址偏址、lx_range_ok 同时覆盖带内与栈区——挡路的只有那一行。已删拒绝并更新注释（process.c load_elf_src），重构建后第二轮 6/6（2 分多钟跑完）。

## 边界

- pty（/dev/ptmx＋pts 对）仍未实现：本步验收只覆盖 `-c` 与脚本执行，交互式 REPL 与 pty 模块未验，记账到后续（Perl 步不依赖 pty；git/curl 步若遇 pty 需求再议）。
- 扩展模块按需：_ctypes 需 libffi、_ssl 需 libssl、_sqlite3 需 libsqlite3，客机均未入盘，import 这些模块会失败；核心导入组（os/sys/json/re/math/collections/pathlib/hashlib 等）全过。需要哪个再补哪个库，不预先全量入盘。
- 带进下一步的边界（与此前一致）：stat uid/gid 写死 1000、O_CREAT 父缺失误回 ENOSPC、execve 不传 envp、chroot 内绝对链接未重根、ext2 无日志（P5）、三级间接未做、socketpair 可读判定无 EOF 项。
