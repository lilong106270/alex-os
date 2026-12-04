# P2 文件系统语义层 —— 总报告（2026-10-27 收官）

里程碑 O72–O75（测试编号 o78–o81）。出口标准：**bash 交互＋coreutils 冒烟 ≥90%、安装器数据卷切 ext2** —— 全部达成，冒烟实测 35/35（100%）。

## 定案

数据卷用 **ext2 自研读写驱动**（vol_fmt=2），FAT 家族保留给 ESP／安装介质／旧盘兼容；否决 FAT＋元数据覆盖层与 ext4（留 P5 复议）。备忘录：`goals/longos-development-takeover/files/p2-fs-decision.md`。

## 四步

| 步 | 里程碑／编号 | 内容 | 定版 |
|---|---|---|---|
| 1 | O72／o78 | ext2 只读驱动（超级块／组描述符／inode／直接＋一二级间接／路径遍历／目录枚举／区间读）；造盘管线换代 mke2fs -d；fs 挂载优先级接 fmt=2 | 7/7 两轮 |
| 2 | O73／o79 | ext2 写路径（位图分配回收＋三处计数同步直写、create/write/truncate/mkdir/unlink、目录项增删）；cp 2.1MB libc 后 md5 与宿主一致，关机后宿主 e2fsck clean | 12/12 两轮 |
| 3 | O74／o80 | 语义补全：符号链接跟随＋readlink、硬链接 nlink 真值、rename 保 ino、chmod 家族、utimensat/futimens、truncate 落地、getdents 与 stat 的 ino 统一 | 26/26 两轮 |
| 4 | O75／o81 | 出口：bash 真会话＋35 例冒烟全过；安装器数据卷由 exFAT 切 ext2（ext2_format 现场格式化＋真驱动端到端回验）；安装器专项验收 9/9 | 冒烟 4/4（35/35）、安装 9/9 |

## o81 出口途中修复的八类真 bug（均为真实程序路径上的语义缺口）

1. **fchdir(81)／getpgrp(111)／time(201) 未实现**——mkdir -p 与 find 遍历同源受阻。
2. **盘面缺工具与 /tmp**：cmp/echo/printf/true/false 补入 ext2 根；根加 /tmp(1777)，mktemp 不再失败后连环挂死冒烟。
3. **execve 带空格参数被切碎**：argv 原以空格 join/split——改为 '\x01' 分隔（build_stack_linux_sep），`grep '2 x'`、`tr '\n' ' '` 类参数保真（空字符串参数仍会塌陷，见边界）。
4. **\*at 族系统性忽略 dirfd**：openat、newfstatat(262)、statx(332)、mkdirat(258)、unlinkat(263)、faccessat(269)、readlinkat(267) 全部补 EP_VFS dirfd 解析（lx_at_resolve）——find 的 fts、tar -C、cp/mv 探测都靠它。
5. **creat(85) 未实现**——GNU tar 建归档第一步就撞墙，补 ＝open(O_WRONLY|O_CREAT|O_TRUNC)。
6. **fcntl F_GETFL 对任何文件恒回 0**——O_RDWR 的 fd 被宣称 O_RDONLY，sed -i 在临时文件校验处报 EINVAL；改透传 vfs fd 真实访问模式＋O_APPEND（新增 vfs_fd_flags）。
7. **openat2(437) 未实现**——tar 解包用它开目录句柄；并入 open/openat 共用实现（读 open_how 的 flags/mode，size<24 回 EINVAL，resolve 旗标接受——vfs 路径本就 confined 在卷内）。
8. **冒烟脚本自身健壮性**：run() 统一 `</dev/null` 防 stdin 永挂；mktemp 例改 && 链。

TEMP 诊断仪器（[LXOP] open 失败日志、[LXFC] fcntl 日志）定版前已拆除，grep TEMP-O81P＝0。

## 验收证据

- o81 全量：MOUNTED／BASH_SESSION／SMOKE_GATE_90／NO_TRIPLE 全 True，**smoke total=35 ok=35**。
- 安装器专项（qemu_o81_install_test.py）**9/9**：装系统盘被拒（refused: that is the running system disk）、空白盘 [INSTALL] PASS；宿主切出数据分区 **e2fsck clean（11/16384 files）**、根目录仅 lost+found（种子文件回验后已删）；装好的盘独立启动横幅 GPT/ext2 writable＋storagetest PASS。
- 最终树回归：o80 26/26、o79 12/12、o78 7/7、o72 10/10，全绿。
- 阶段演示视频 **results/demo-p2.mp4**（75 秒、282 帧、真屏幕实录，脚本 tools/demo_p2.py）：开机解锁→终端 lxrun bash→ls -li（真 ino）、ln -s＋cat 回读 EXT2-HELLO-42、cp 2.1MB libc＋md5sum 对版、printf|sort|uniq -c 管道、exit rc=0。诚实备注：管道命令首打被 harness 丢字成 `srt`，脚本的输出标记校验当场检出并重打成功——成片里这一处重打可见，是真录像的一部分，未剪除。

## 带进 P3 的边界（诚实清单）

- ext2 无日志：断电一致性未做（P5）；三级间接未做，单文件上限 ≈4.3GB。
- open(O_CREAT) 的 mode 未透传 fs_create_file，新建文件恒 0100644。
- 相对符号链接按文本路径解析；inotify 按路径监视；signalfd 挂起不排队。
- execve 空字符串参数仍塌陷；环境变量为硬编码 lx_env，execve 不传调用方 envp。
- 盘面 awk 为 mawk 冒名（gawk 需 libgmp/libmpfr，未装）；GUI 终端把 ls 制表符渲染成 “?”（显示层小疣）。

## 下一步

P3 运行时生态逐个猎杀（路线图序：dpkg/apt 离线源 → Python 3 → Perl → git → curl/OpenSSL → gcc 编译 hello → Go → Rust），每步跑通各自冒烟脚本后落盘汇报。
