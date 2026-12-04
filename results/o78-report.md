# O72 里程碑报告 — P2 第一步：ext2 定案 + 读路径（测试编号 o78）

日期：2026-10-27。验收：**o78 定版 7/7（两轮）**；回归 o72 10/10、o64 7/7（最终树）。

## 定案（files/p2-fs-decision.md）

数据卷采用 **ext2 自研读写驱动（vol_fmt=2）**；FAT 家族保留给 ESP/安装介质/旧盘兼容。
否决 FAT+元数据覆盖层（UMSDOS 式边角沼泽、与 WAL 原子性冲突）与 ext4（日志/extents 过度工程，P5 复议）。
ext2 胜因：POSIX 语义原生（长文件名、大小写敏感、软/硬链接、权限位、真 inode）、结构最简、
宿主 e2fsprogs 全套 QA（mke2fs -d 造卷、e2fsck 独立校验、debugfs 检视）。

## 本步交付（o78，只读）

- `src/ext2.c/.h`：超级块解析（块 1K/2K/4K、inode 128/256）、组描述符、inode 读、
  块映射（直接 + 一/二级间接，洞读零）、路径逐分量遍历、目录线性枚举、按区间读文件。
  静态双缓冲（xb1/xb2），靠 fs 递归锁串行（A-7 规矩）。
- `fs.c` 接入 vol_fmt=2：分区扫描链在 exFAT 后加 ext2 探针；优先级 WAL-FAT > exFAT > **ext2** > 普通 FAT；
  读分发（read_range/read_file/path_info64/path_attr/file_count/file_info/list）全接；
  一切写入口对 fmt=2 显式返回 false（防误调 FAT 写 ext2 卷）；recover 例外放行。
- `kernel.c` 启动横幅补 ext2 分支：`[NVMe STORAGE] READY: GPT/ext2 read-only`（原二分字符串会把 ext2 误标 FAT32）；
  新增 `fs_is_ext2()`。
- 造盘管线换代：`tools/make_ext2_root.py` —— 宿主目录树 → `mke2fs -t ext2 -b 4096 -O ^dir_index -d` 成卷 → GPT 包装。
  根布局＝标准 glibc 布局（/lib64/ld-linux、/lib/x86_64-linux-gnu 五库、/usr/bin/{ls,cat,cp}、/linkerconfig）
  + 兼容 o71 探针的 /system/lib64/{ldx.so, libc.so.6}（ghello 的 PT_INTERP 写死该路径）。
  镜像在宿主先经 debugfs 目检 + e2fsck clean 才上机。

## 验收明细（o78，NVMe GPT/ext2 盘）

MOUNTED（横幅 GPT/ext2 read-only）✓、GHELLO_OK（glibc 动态首跑 GLIBC-HELLO-42，解释器与 libc 均自 ext2 读入）✓、
LS_OK（/usr/bin/ls 列 /system/bin 得 ghello）✓、CAT_HELLO_OK（cat /hello.txt 得 EXT2-HELLO-42）✓、
CAT_LD_OK（cat /linkerconfig/ld.config.txt）✓、RUN_RC0（runpath rc=0 code=0）✓、NO_TRIPLE ✓。

## 排障插曲（两起，均为测试侧）

1. 首轮 2/7：harness 在内核 shell 里敲了裸路径——ush 只认 `lxrun <path>`，裸路径回 "command not found"
   （截图实证）。改 harness 后 6/7。
2. 余下 GHELLO 失败：ghello 的 PT_INTERP 写死 /system/lib64/ldx.so（o71 盘面路径），ext2 根未镜像该位置；
   补镜像后 7/7。产品代码无锅；o72 对照轮（同构建 FAT 盘）10/10 佐证基线健康。

## 诚实边界

- 只读：写路径是下一步 o79（分配/创建/写/截断，写后宿主 e2fsck 校验）。
- 不跟随符号链接（造盘用 cp --dereference 解引用；跟随在 o80 语义补全）。
- 三级间接未实现（P2 根文件远未及此）；目录为线性扫描（造盘关 dir_index 与之匹配）。
- vfs stat 的 ino 仍为路径哈希口径，与 ext2 真 ino 的统一在 o80。
- 安装器数据卷仍为 exFAT；切换到 ext2 在 o81 出口验收一并做。

下一步：**o79 ext2 写路径基础**。
