# O15 报告：流式读写破 256KB 文件上限（2026-10-22）

用户令："继续下一个版本" → 按 O14 收官菜单第一项开工：流式读写破 256KB。

## 上限原来卡在哪（三层）

1. **vfs_write** 开头一行限额：磁盘文件 pos+count 超 262,144 直接
   ERR_NOSPC——而它下面早就是 O9 的 fs_write_range 区间写快路径，
   等于一扇没锁的门前焊了道栅栏。
2. **ELF 加载器**：spawn 两条系统调用路径各有一个 kimg[262144]
   静态缓冲，整文件读入才能跑；商店 store_run 同理（spawnbuf）。
3. **商店** PKG_MAX = 262,144（O14 定的）。

## 改法

- **vfs.c**：磁盘文件限额改为 VFS_DISK_MAX（1GiB，余量给 FAT32 簇链
  簿记自行拒绝）；ramfs 不变。快路径失败后的 staged 整文件回退加
  守卫：超 VFS_FILE_MAX 直接 NOSPC，绝不让 io_tmp[262144] 溢出。
- **process.c 加载器流式化**：引入 elf_src_t（内存镜像 | 磁盘路径）
  + elf_rd 区间读；load_elf_src 逐个 phdr 读、逐页只读该页与段的
  交集字节（fs_read_range），不再整文件入内存。load_elf 内存路径
  保留为薄包装（内核内嵌镜像 spawn 零改动）；spawn 核心收敛为
  spawn_src，两个系统调用 spawn 点、商店 detached 全部改走磁盘源，
  kimg/kimg2/spawnbuf 三个 256KB 静态缓冲删除（EFI 反而只涨 1KB）。
- **store.c**：PKG_MAX 抬到 16MiB（防目录失控填盘的健全性上限，
  流本身受介质约束）；store_run 改 process_spawn_detached_path。
- **顺带修 O14 流式下载的窗口死锁**：首跑 305KB 在 48,948 /
  130,868 字节两处随机截断——排空接收缓冲后不发 ACK，对端零窗口
  干等，15s 总上限先到。改为每次排空后主动发窗口更新 ACK；
  流式 GET 总上限 15s→120s、闲置收口 2s→6s（缓冲版 GET 未动）。

## 验收（tools/qemu_o15_test.py，10/10 PASS，约 90 秒）

测试现编 BIGAPP.ELF（301,512B：小代码 + 300,000B .incbin 载荷，
载荷是真 PT_LOAD 内容、位于文件 256KB 之外）：

- 商店流式安装 301,512B + SHA-256 验过 ✓
- 运行打印 size=300000 与载荷校验和，与宿主计算一致 ✓
  （加载器确实读到了 256KB 之外的数据且逐字节正确）
- ush 里 cp /BIGAPP.ELF /COPY.ELF（4KB 分块读写走 vfs 区间写
  破 256KB），副本运行校验和一致 ✓
- storagetest 收尾 PASS ✓

## 全量回归

19 套 QEMU（新增 o15）+ 宿主机 7/7 + 探针 6 场景全绿。
唯一初跑红：o14 在回归满载下 BOOT_READY 串口假阴性（其余 11 项
全过），单独复跑 12/12 PASS。

EFI 607,744B；全量 diff 130 文件 / 21,428 行；安装镜像已刷新。

## 诚实的边界

- "破限"的口径：单文件实际上限现在由介质与 FAT32 簇链簿记决定
  （vfs 侧健全性上限 1GiB）；没有做 >1MB 级的端到端实测——验收
  规模是 301,512B（旧限的 1.15 倍），商店健全性上限 16MiB。
- 编辑器仍是 8KB 缓冲、浏览器仍是 16KB 缓冲版 GET——那是各应用
  自己的口径，不在本轮范围。
- ramfs 文件上限不变（RAMFS_FILE_MAX，内存文件系统另算）。
- 流式 GET 仍单连接、无 TLS、无断点续传。

## 产物

- 报告：results/o15-report.md；回归日志：results/o15-regression.log
- 介质：results/LongOS-4.19-install.img（已刷新）；diff：results/longos419-full.diff
- 代码：src/process.c（elf_src/load_elf_src/spawn_src）、src/vfs.c、
  src/store.c、src/net.c（窗口更新 ACK）、tools/qemu_o15_test.py、
  tools/bigapp.c
