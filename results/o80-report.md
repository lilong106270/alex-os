# O74 里程碑报告 — P2 第三步：ext2 语义补全（测试编号 o80）

日期：2026-10-27。验收：**o80 定版 26/26（两轮）**；回归（最终树）o79 12/12、o78 7/7、o72 10/10
（o72 首轮 9/10 系 harness 打字丢字符——命令被打成 `/usr/binls`，cp 本身 rc=0 且 cat 内容完整，复跑 10/10）。

## 本步交付

- **符号链接**：walk 改为带深度上限（8）的跟随解析（中间分量恒跟随、末分量按 follow 标志；
  相对目标按所在目录的文本路径解析，与 vfs 既有文本归一化口径一致）。ext2_symlink（短目标用
  fast link 内联存储）、ext2_readlink；lx 新增 symlink(88)/**symlinkat(266)**/readlink 通用路径；
  lstat 与 newfstatat/statx 的 AT_SYMLINK_NOFOLLOW 均走不跟随末分量的 stat。
- **硬链接**：ext2_link（link(86)/**linkat(265)**），目录拒绝；stat 的 st_nlink 改为真实值
  （lx_fill_statbuf 与 statx 都透传 vfs_stat_t.nlink）。
- **rename 保 ino**：ext2_rename——同目录/跨目录移动只摘挂目录项；目标存在时按 Linux 语义
  替换（类型配对校验、目录须空）；跨目录移动目录时修正其 ".." 与两个父目录的链接计数。
  fs_rename 对 fmt=2 放行；vfs_rename 在 ext2 上不再先行报 ERR_EXIST。
- **chmod / utimens**：ext2_chmod、ext2_utimens（UTIME_OMIT 哨兵）；lx 新增
  chmod(90)/fchmod(91)/fchmodat(268)、utimensat(280)、**futimens(261)**、truncate(76)。
- **真 mode / ino / 时间统一**：find_node 对 ext2 走 fs_path_stat，mode、ino、nlink、atime/mtime/ctime
  全部取自真实 inode；lx statbuf 补 atime/mtime/ctime；statx 补 mask/nlink/三时间与 NOFOLLOW。
  getdents 的 d_ino 改用驱动真实 inode（fat32_dirent_t 新增 ino 字段，FAT 家族留 0 走原伪造口径），
  d_type 对软链接报 DT_LNK——**stat 的 ino 与目录枚举的 d_ino 自此同源同值**（验收实测均为 12）。
- **ftruncate / O_TRUNC 落地**：lx ftruncate(77) 对 EP_VFS+ext2 走 fs_truncate_file；
  vfs_open 对 ext2 在 open 时执行 O_TRUNC（与 ranged write 路径一致），cp 覆盖大文件能正确变小。

## 排障实录（两起真 bug，都由真 coreutils 逼出来）

1. **coreutils 走 *at 家族**：`ln -s` 调 symlinkat(266) 而非 symlink(88)，`ln` 调 linkat(265)，
   `stat` 走 statx(332)。首轮大面积 ENOSYS——以宿主 strace 同版 coreutils 对照定案后补齐。
2. **O_DIRECTORY 被 lx open 标志掩码剥掉**：mv/cp 用 `open(dest, O_PATH|O_DIRECTORY)` 探测
   目标是否为目录，掩码 0x643 不含 0x10000 致探测恒成功——所有普通文件都被当目录
   （" '/r1.txt' and '/r2.txt/r1.txt' are the same file"）。掩码改 0x10643 修复；
   mv 的 renameat2(RENAME_NOREPLACE)→探测→renameat 全流程随之贯通。
3. **fast link 的 i_blocks**：persist 时把内联目标字节当块指针计数会给 fast link 写出非零
   i_blocks（还堵死了 link_target 的 fast 识别）。符号链接且 size<60 时 i_blocks 恒记 0。

## 诚实边界

- open(O_CREAT) 的 mode 仍未透传到 fs_create_file（新建文件恒 0644，靠随后 chmod 修正；
  绝大多数程序流程如此，bash/P3 语料若有直用场景再补签名）。
- 相对符号链接按「所在目录文本路径」解析，与 vfs 的文本归一化近似同源；含 .. 的手写
  相对目标已被上层归一化，不做物理回溯（与全系统既有口径一致）。
- FAT/exFAT 侧语义不变（rename 仍不替换、chmod 仍走 attr 位、时间为 0）。

下一步：**o81 P2 出口验收**——bash 交互＋coreutils 冒烟 ≥90%，安装器数据卷切换到 ext2；
P2 收官拍演示视频 demo-p2.mp4。
