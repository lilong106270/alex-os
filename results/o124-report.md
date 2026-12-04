# o124 — P7 挂账清扫第 1 项：大文件 size 64 位化＋三级间接块

2026-11-04 收官。验收 8/8 PASS（tools/qemu_o124_test.py，
6GB 卷、同一卷双开机＋fsck 对账＋宿主 e2fsck）。

## 为什么必须两件事一起做

三级间接原为死区，原因不在分支缺失而在上限错位：
xino_t.size 是 u32（上限 4GiB−1），而 4K 块下三级区起点
(12+1024+1024²)×4096＝4,299,210,752 字节，已超 u32 上限。
且本树卷块大小恒 4096（mke2fs -b 4096、ext2_format 写死
4096）。只加三级分支、不拓宽 size，首个三级块永远到不了；
只拓宽 size、不加三级分支，超 4.3GB 的文件仍无处落块。
故本步合并做「size 64 位化＋三级间接」才诚实。

## 落地（src/ext2.c，四段，均 assert 图案命中＋grep 核对）

1. **size 64 位化**：xino_t.size u32→u64；read_inode 对普通
   文件以 inode 偏移 108（i_dir_acl 槽）作 i_size_high 合成；
   persist_inode 写低 32 位＋普通文件写 +108 高位；size 跨
   4GiB 时调 sb_set_large_file（xsb 扇区 RMW 置 sb+100
   bit 0x2，镜像 sb_bump_free 纪律＋xcache_inval(0/1)）。
   vfs 层 size 本就是 u64、ext2 对外 size 出参全是 u64*，
   拓宽无外溢。三处增长赋值去 (u32) 截断（write_range、
   truncate 两处）。新静态缓冲 xib2[4096] 上提到文件顶部
   （与 xb1/xb2/xib 并列；map_block 在文件前部用 xib/xib2，
   原中部声明会报未声明）。
2. **map_block / link_block 三级分支**：outer→xib2、
   mid→xib、leaf→xb2；link 发布顺序同双间接（父表项先落
   盘、alloc 预清零，崩溃只留空洞）；ensure_block 上限改
   u64 三级顶；count_file_sectors 三级全链计数（i_blocks
   须含整链）；free_file_blocks 三级全释放（xib2/xib/xb2
   嵌套）。
3. **truncate Phase B2＋Phase C**：tbase＝12+ppb+ppb²；
   drop14＝keep≤tbase；顺序同 o119 纪律——outer 全超界
   mid 项先落盘清零、边界 mid 的全超界 leaf 项先落盘清零、
   边界 leaf 尾项先落盘清零，之后才释放（mid 原件在 xtb、
   leaf 原件在 xib2、outer 原件在 xtb2）；Phase C 增
   have14（orig[14] 暂存 xib2）＋nin.block[14] 清零＋落盘
   后整树释放。
4. **fsck_count_blocks 三级游走**：outer xib2、mid xtb2、
   leaf xtb＋链块自身计数（inds[] 增 block[14]，数组容量
   3 恰满）。不做这段，fsck-lite 会把三级链误判漏块、回
   收掉活文件。

构建：python3 tools/build.py 成功，BOOTX64.EFI 5,184,000 B；
ext2.c 内 o124 标记 15 处。

## 验收（tools/probe154.c，/p154；harness 双 Boot）

模式 A（首开机）：建 /big、ftruncate 到 4,600,000,000，在
0、T0−4096（末个双间接块）、T0＝4,299,210,752（首个三级
块）、T0+8192、4,499,996,416（深三级）、FSIZE−4096 写
4096B 花纹（"P154"＋u64 偏移＋填充）并回读校验；区内
部分裁剪到 T0+8192+100（走 B2 边界 mid＋边界 leaf）校验
存留；裁到 100（Phase C 全树 drop）校验；再重建留置。
模式 B（重启后）：stat 尺寸＋全点校验＋unlink。

结果（~/workspace/.scratch-o61/o124-v1/harness.out）：

- READY1 / P154A_RAN / P154A_PASS（串口 P154A PASS fails=0）
- READY2，第二开机 [FSCK] scan=5641，ref-fixed / leaks /
  dbl / orphans / ino-fixed / gd-fixed 全 0
- P154B_RAN / P154B_PASS（串口 P154B PASS fails=0）
- 宿主 e2fsck -n rc=0：clean，5640/393216 files，
  212827/1572864 blocks
- **O124 RESULT: 8/8 PASS**

## 边界与记名未修项

- 本树卷块大小恒 4096 的前提未变；三级顶按 ppb＝1024 算。
- **sb 字段错位未动（留作后续独立小项）**：本树 probe 与
  ext2_format 都把「incompat」读写在 sb+100（真实布局
  incompat 在 96、ro_compat 在 100）；靠 mke2fs 默认
  base_features 同时带 large_file（ro_compat 0x2）＋
  filetype（incompat 0x2），has_ft 读到的恰好是想要的位、
  自洽至今。真实风险仅在「本树格式化卷被真 Linux 挂载」
  时目录项 name_len 解释不一致。修时须同步改 probe 解析
  ＋format 写入＋验证 has_ft 在两种卷上都对。
