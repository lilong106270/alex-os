# O70 — P1 第六步：inotify 基础（编号 o76，2026-10-27 收官）

## 结论

**o76 定版 16/16**（两轮全过；同构建回归 o72 10/10、o64 7/7）。

## 实现

- **端点 EP_INOTIFY=17**，实例表 lx_inos[3]：每实例 8 个监视（规范路径
  ＋掩码＋wd）＋4KB 字节 FIFO（预格式化 inotify_event 记录，名字
  8 字节对齐填充）。dup/fork 的 refs 维护与其他小表端点同款。
- **syscall**：inotify_init(253)/inotify_init1(294)、
  inotify_add_watch(254)、inotify_rm_watch(255)——编号以宿主
  unistd_64.h 为准（曾误写 292/293，与 dup3/pipe2 撞号，构建当场抓出）。
  add_watch 对同路径返回既有 wd 并更新掩码（IN_MASK_ADD 语义）；
  rm_watch 发 IN_IGNORED 后摘除。
- **事件源（路径级路由 lx_notify_*，声明在 fs.h、实现在 process.c）**：
  - lx 侧 vfs 流量：vfs_open→IN_OPEN、vfs_write→IN_MODIFY、
    vfs_close→IN_CLOSE_WRITE/IN_CLOSE_NOWRITE（fd_t 新增 wr 标记区分）。
  - fs 元数据包装：fs_create_file→父目录 IN_CREATE、fs_mkdir→
    IN_CREATE|IN_ISDIR、fs_unlink→IN_DELETE＋被删文件自身的
    IN_DELETE_SELF＋IN_IGNORED、fs_rename→IN_MOVED_FROM/TO（同 cookie
    配对）＋被改名对象的 IN_MOVE_SELF，且**监视跟随新路径**（含被监视
    目录子树的前缀改写）。
  - 文件事件同时投递给“文件本身的监视”（name 空）与“父目录的监视”
    （name=叶名），与 Linux 的父目录可见性一致。掩码过滤＋IN_ONESHOT
    （触发后自动 IN_IGNORED 摘除）＋队列满置 IN_Q_OVERFLOW（读时合成）。
- **read**：整条记录为单位出队，缓冲装不下下一条且已读 0 条回 EINVAL；
  空队列 NONBLOCK 回 EAGAIN，阻塞型按全家惯例 ~30 秒上限＋EINTR 谓词；
  poll/select 就绪接通。

## 探针 tools/inoprobe.c（musl 静态，进 GLIBC 档盘面）
16 项：目录监视建/关写、文件监视写入、改名 cookie 配对、MOVE_SELF、
删除＋DELETE_SELF、rm_watch 后安静，及 DONE/RC0/NO_TRIPLE。

## 插曲（非产品问题）
回归批中途平台 VM 换代杀掉批次，o72 报 9/10：查串口原文证实 ls 输出
两行齐全（ghello 在第二行）——o72 的检查在 ls 首行落盘即切片，第二行
还没刷出。修 harness（等末行 toybox 再切片）后 o72 复跑 10/10。
工具链亦随换代丢失，已按清华源流程全量恢复（clang/qemu/musl/gdb）。

## 诚实边界
- 无 IN_ACCESS（逐次读事件量太大，基础版不发）；原生侧整文件写
  （fs_write_file，如编辑器保存）不产生 MODIFY/CLOSE 事件，lx 的 vfs
  流量与全部元数据操作（建/删/改名/建目录）都覆盖。
- 监视按**路径**而非 inode：硬链接别名、经别名路径的改动不保证
  （FAT 无硬链接，前者基本无场景）；监视上限 3 实例×8 个。

## 下一步
P1 最后一件：低地址双进程 ET_EXEC 同存活互扰 bug。清零后 P1 整体
收官（总报告＋demo-p1.mp4 实拍演示）。
