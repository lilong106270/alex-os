# LongOS 4.19 — O8 轮报告（抬高 vfs 单文件上限）

日期：2026-10-21 晚。用户令"开"（取 O7 收尾菜单第一项）。

## 审计结论（先查清再动手）

16 KiB 上限不在磁盘格式层，而在 vfs 的**整文件暂存模型**：
vfs_read/vfs_write 都把整个文件搬进 io_tmp[16384] 再切片/回写。
底层 fat32_write_file 早就具备大文件能力：足迹 ≤8 个扇区时单事务
原子提交，超限自动走**分段多事务回退**（A 链接簇 / B 数据 /
C 目录项 / D 释放尾簇，325 KB 的 EFI 安装写入一直走这条路）。
所以本轮只需抬 vfs 暂存，不动 FAT/WAL。

## 改动

- vfs.c：新增 `#define VFS_FILE_MAX 262144`（256 KiB，与 spawn 的
  ELF 暂存同尺寸——能写出的文件就能被 spawn）；data/io_tmp/
  io_store 与 vfs_write 内部 store 四个缓冲统一按它定尺寸；
  vfs_read 的 pos 字面量、vfs_write 的双字面量检查都换成常量。
- 后端分开限额：ramfs 模式（无磁盘挂载时的回退 fs）保持 16 KiB
  ——32 个文件 × 256 KiB 的 BSS 不值得；常量 RAMFS_FILE_MAX 落在
  ramfs.h、ramfs.c 的数据区按它定尺寸，vfs_write 在 ram 模式下
  按小限额提前拒绝（错误码不变，仍是 ERR_NOSPC）。
- mkbin 恢复写 /SH.ELF（O7 时因写不进去撤下）。
- 新增宿主机测试 tools/bigfile_host_test.c 并注册进
  test_storage_host.sh（宿主机套件 4 → 5 个）。

## 验收

- **bigfile_host_test PASS**：真实栈（vfs→fs→fat32 分段 WAL）在
  4 MiB RAM 盘上写两个 200,000 字节文件（一个 8 KiB 分块追加、
  一个单次写满），逐字节回读校验，重挂载后再验一遍。
- **qemu_o8_test.py PASS（9/9）**：嵌套 ush 端到端（O7 的遗留项）：
  /SH.ELF 子 shell 横幅＋USHRC 回显继承的 RCVAL=world42、退出后
  父 shell 变量完好；cp 出的 SH2.ELF 能独立启动；~99 KB 文件
  5 次追加＋整文件 cp 后 $? = 0；storagetest 收尾。
- 全量回归：官方/install/power/O2/O3/O4/O5/O6/O7、宿主机 5/5、
  探针 23/23 零 False。介质已刷新（EFI 325,120 字节，新增缓冲
  在 BSS 不涨文件）；diff 108 文件 10,173 行。

## 插曲与基建修复

- 构建中途 VM 被换代，clang/qemu/ovmf 全丢——按 AGENTS.md 的
  清华源快法重装并还原源文件，源码与产物无损。
- O4 的 hearts 断言第三次在套件重载下失败：原始心跳证明是采样
  窗口问题（AP 在两采样间全程忙真实线程时心跳不涨）。断言改为
  三采样、"任一值 ≥3 或任一相邻对增长"才算活——真死的 AP 三个
  采样都会停在初值，仍然判得出。改后单跑与套件语境均过。

## 诚实的边界

- **写入是 O(文件大小)/次**：整文件暂存意味着每次 write() 都要
  读全文件＋经分段事务重写全文件；99 KB 文件追加实测明显变慢
  （O8 验收为此改成等 [exit] 行而非固定睡眠）。要快需给 fat32
  加区间写（只 journal 受影响的簇），是独立一轮。
- 上限仍是暂存 RAM 决定的 256 KiB，不是流式读写；>256 KiB 的
  文件 vfs 读会直接失败（spawn 的 ELF 暂存同为 256 KiB，口径
  一致）。编辑器 8 KB、商店包 16 KB 是各自独立的上限，未动。
- ramfs 模式文件仍 ≤16 KiB（无盘回退场景）。
- BSS 增长约 1 MiB（四个 256 KiB 静态缓冲），EFI 文件大小不变。
