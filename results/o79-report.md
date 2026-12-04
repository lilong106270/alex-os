# O73 里程碑报告 — P2 第二步：ext2 写路径基础（测试编号 o79）

日期：2026-10-27。验收：**o79 定版 12/12（两轮）**；回归 o78 7/7、o72 10/10（最终树）。

## 本步交付

`src/ext2.c` 写路径（正确性优先：线性位图扫描、元数据全部直写落盘、无日志）：

- **分配**：alloc_block / alloc_inode（组位图扫描，同步回写位图、组描述符空闲计数、超级块空闲计数；
  新数据块先清零）；free_block / free_inode（含 i_mode=0 + i_dtime 的槽位作废）。
- **inode 落盘**：persist_inode 每次按当前块映射重算 i_blocks（512B 单位，含间接块自身），
  e2fsck 的块计数校验因此恒平；时间戳取 RTC。
- **文件写**：ext2_write_range 按块 ensure（直接/一级/二级间接按需分配并链接，洞读零）、
  部分块读-改-写；ext2_write_file = 不存在则建、存在则截断重写；ext2_truncate_file 按
  keep 边界精确回收三级块树（直接/单间接/双间接分段处理，保留区不误伤——实现时专门修掉
  一版把双间接整树交给全量回收会吃掉保留块的写法）。
- **目录**：dir_add（空槽复用/尾项切分/满则追加新块）、dir_remove（前项 rec_len 合并删除）、
  ext2_create_file（0100644）、ext2_mkdir（040755 + "." ".." + 父链接计数）、
  ext2_unlink（非空目录拒绝；链接计数归零才回收块与 inode）。
- `fs.c`：fmt=2 的 write_file/write_range/create/mkdir/unlink 五入口接真实现，
  挂载即读写（`disk_writable=true`，ext2 无需 WAL）；rename/set_attr 仍护栏（o80 做）。
  kernel 横幅：`[NVMe STORAGE] READY: GPT/ext2 writable`。

## 验收明细（o79）

客机侧（lxrun 真 coreutils，全在 ext2 卷上）：
cp 小文件 rc=0 + cat 回读一致；cp 2.1MB libc.so.6（跨直接+一级间接 ~520 块）rc=0，
客机 md5sum 与宿主机原文件 md5 一致；mkdir + 目录内 cp/cat；rm 后 cat 报 No such file。

宿主机侧（关机后对客机写过的卷独立验证）：
**e2fsck -n：clean**（41/24576 files, 4894/24576 blocks）；debugfs 读回嵌套文件正确；
根目录清单确认 rm 已落盘、big.bin/wdir 在位；debugfs dump 出的 /big.bin 与宿主机 libc md5 一致。

## 诚实边界

- rename、chmod/utimens、符号/硬链接、真 mode 位回读（vfs stat 现仍按 FAT attr 合成 0755）——o80 语义补全。
- 三级间接未做（单文件上限 ≈ 4K×(12+1024+1024²) ≈ 4.3GB，对 P2 语料足够）。
- 无日志：断电一致性靠「元数据直写 + 顺序保守」（先数据后指针的精神只部分成立），
  崩溃恢复验证留 P5 硬化；正常关机路径 e2fsck 恒 clean 已证。
- lx ftruncate 对 VFS 文件仍是 accept 空操作：cp 覆盖**已存在且更长**的目标时旧尾会残留
  （新文件路径不受影响）——已列入 o80（接 fs 级 truncate）。

下一步：**o80 语义补全**（符号链接跟随、硬链接、rename 保 ino、chmod/utimens、真 mode/ino 统一、ftruncate 落地）。
