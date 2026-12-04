# o130：sb 字段错位小项 — 收官报告（2026-11-04）

## 结论

修完。客机 ext2 的超级块特征字读写点把 `s_feature_incompat`
错写在 sb+100（那是 `s_feature_ro_compat` 的槽位），现已改到
正确的 sb+96；同族字段复核全对。验收：区分盘探针 PASS
（incompat 置 FILETYPE、ro_compat 清 LARGE_FILE 的组合下，
客机写出的目录项 file_type 字节正确）；回归 o87 8/8、6b 12/12
全绿。

## 真布局核对（不凭记忆）

按内核 `struct ext2_super_block` 字段顺序推算（宿主头文件
不在位，以字段顺序为准；且客机其余偏移全部吻合，可互证）：
`s_feature_compat`=92、`s_feature_incompat`=96、
`s_feature_ro_compat`=100。

## 错位点与影响面

- 读侧 `src/ext2.c:270`：挂载时 `e->incompat = rd32(sb + 100)`，
  读到的其实是 ro_compat。
- 写侧 `src/ext2.c:1580`：格式化时 `wr32(sb + 100, 0x2)`，
  注释自称 incompat filetype，实际写进了 ro_compat。
- 两侧同错，客机自洽，所以自家测试盘一直没炸；互操作
  两头都错：
  - 客机格式化的卷：incompat 字为 0、ro_compat 字带 0x2。
    真内核/e2fsck 读到"无 filetype"，目录项的 file_type
    字节会被按旧格式误读；还多一个并不成立的 LARGE_FILE
    声明。
  - 真 mke2fs 的卷挂进客机：客机把 ro_compat 当 incompat
    读，`has_ft = (ro_compat & 0x2)`，只有 ro_compat 恰好
    带 LARGE_FILE 时才蒙对；不带时客机写目录项会丢
    file_type，损坏真读者的目录解析。
- o124 的 `sb_set_large_file` 早就撞见过这个碰撞（注释
  明写"格式化器把 filetype 位放在 sb+100"），当时按碰撞
  做了将就处理；本次修完后该函数就是纯粹正确的
  ro_compat LARGE_FILE 置位（仅在文件真正跨 4GiB 时），
  注释已同步更新。

## 同族复核（全部正确，不动）

超级块其余读写偏移逐一对照真布局：inodes_count 0、
blocks_count 4、free_blocks 12、free_inodes 16、
log_block_size 24、log_frag_size 28、blocks_per_group 32、
frags_per_group 36、inodes_per_group 40、mtime 44、wtime 48、
magic 56、state 58、rev_level 76、first_ino 84、inode_size 88、
uuid 104。格式化扇区写前整扇区清零，故修后 ro_compat
干净为 0、incompat 为 0x2。

## 改动（三处，src/ext2.c）

1. 挂载读：`rd32(sb + 100)` → `rd32(sb + 96)`。
2. 格式化写：`wr32(sb + 100, 0x2)` → `wr32(sb + 96, 0x2)`。
3. `sb_set_large_file` 注释更新（函数本体本就正确，不改代码）。
   `has_ft` 的两处使用点（dir_add、mkdir）读的是已修正的
   `e->incompat`，无需改动。

## 验收：区分盘探针（probe165＋qemu_o130_test.py）

- 建盘后、启动前，宿主直接改测试盘超级块：incompat
  置 0x2、ro_compat 清 0x2（实测 mke2fs 默认盘本就是
  incompat=0x2、ro_compat=0x3，改后为 0x2/0x1）。
- 客机探针建 `/o130t/f1`；停机后宿主解析镜像目录项：
  目录项 byte 7：目录=2、文件=1（ext2 规范值 1=文件、
  2=目录、7=链接，不是 Linux d_type 的 8/4；首轮期望值
  写错 4/8 判了假 FAIL，核对 `ftype_of` 后修正期望，
  重跑 PASS）。旧代码在此组合下会写出 0/0。
- 回归：o87 8/8、6b 12/12。

## 过程附记：中途换代

6b 首跑进行中云 VM 换代（服务重启），/tmp 探针库与
qemu/OVMF/开发库全丢，那轮只走到启动阶段、无裁决。
按发车自检纪律恢复：recover.sh（RECOVERY-DONE）→
清华源整行换源补装开发库并还原源→rebuild-probes.sh
（PROBES-OK，keymap 64755B）→手工补编 p164/p165→
重建 EFI→重跑 6b 12/12、o87 8/8。p165 已加入
make_ext2_root.py 的探针钩子（下次换代随库重建，
不再手工补编；p164 仍待补进脚本，见 o129 报告）。

## 残留（不在本步）

- signalfd 的 rdx==8 口径差异（o129 记名）。
- 文件/memfd 背景 fresh PROT_NONE 旧编码（o128 记名）。
- 位图 first-fit 窄窗次要异常（todo  pending，单独排期）。
