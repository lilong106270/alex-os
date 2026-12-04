# o102 — 安装器 32 GiB 盘 "data format failed" 修复（P5 第二步，O97）

日期：2026-11-01。验收：tools/qemu_o102_test.py，5/5 PASS 两轮（单独一轮
＋合并回归链内一轮）；回归链 21 项全绿（17:38 CHAIN-EXIT 0）。
安装镜像已刷新：results/AlexOS-6.9-install.img.gz（5,127,545 B，
sha256 前缀 f3f8126f76c72d50）。

## 现场

2026-11-01 15:18 NAS 实机（飞牛虚拟机，32 GiB SATA 空白盘）用终版镜像
装机：GPT 与 ESP（FAT32）两步成功，第三步数据分区格式化失败——
install: FAIL - data format failed。本地验收盘只有 448 MiB，从未暴露。

## 复现

tools/qemu_o102_test.py：32 GiB 稀疏盘作安装目标，未修复构建上原样复现
[INSTALL] FAIL data format failed（串口实证），与现场一字不差。

## 根因

src/ext2.c 的 ext2_format 把全部分组描述符塞进单个 4 KiB 缓冲 xb1
（每描述符 32B ⇒ 最多 128 组），并有一行 if(e.groups > 128) return false。
分组为 32,768 块×4 KiB＝128 MiB/组，故卷 >16 GiB 必拒：32 GiB 数据分区
约 255 组，直接被算术拒绝。组 0 布局还写死了 GDT 恰占 1 块的前提
（bb=2/ib=3/it=4），且根 inode 所在块号写死为 4。读侧驱动本来就按
gd_first_block + (g*32)/block_size 寻址，原生支持多块 GDT——只有格式化
一侧是单块实现。

## 修复（仅 ext2_format）

- GDT 改多块组装逐块写入（块 1..gdt_blocks，gdt_blocks＝ceil(groups×32/4096)）；
  删除 groups>128 拒绝，换合理上限 groups≤8192（GDT ≤64 块，卷至 1 TiB；
  blocks 为 u32，更大盘需先加宽计数）。
- 组 0 布局泛化：bb＝1+gdt_blocks、ib＝bb+1、it＝ib+1、
  meta＝it+itable_blocks、root_blk＝it+itable_blocks。gdt_blocks＝1 时与旧
  布局逐值相同，小盘格式化结果不变。
- 顺带修连带写死点：根/lost+found inode 记录块改写到
  root_blk－itable_blocks（原来写死块 4，多块 GDT 下会写错位置）。

## 验收

o102 五项：32G 装机 [INSTALL] PASS；装好的系统独立开机、ext2 根卷可写；
update 槽位状态 cur=A pend=- 正常；无三重故障。两轮全过。
合并回归链 21 项（o102＋o101…o81）全绿，其中 o81（448 MiB 常规装机）
照常 4/4，证明小盘路径未被扰动。修复后镜像 INSTALL PASS＋独立启动 OK。
