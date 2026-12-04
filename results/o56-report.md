# O53 里程碑报告：文件系统升级 exFAT（o56/o56c/o57）

日期：2026-10-25。触发：用户问数据分区格式后下令"升级文件系统，突破最大文件限制"，选项卡确认按 exFAT 方案一步一步来。

## 方案

- 数据分区 FAT32 → **exFAT**：文件大小 u64，单文件上限只受分区容量约束（4GiB 墙消除）。
- **ESP 永远 FAT32**（UEFI 固件只认 FAT）；**双格式共存**：挂载按签名自动识别（exFAT 的 OEM 名＋MustBeZero 区双重判据，FAT32 卷不会误判），旧 FAT32 盘照常读写。
- 事务保证对齐原有基准线：exFAT 侧沿用同一 `wal.c` 日志核，日志区做成根目录文件 **/ALEXWAL**（连续单簇）；**带有效 ALEXWAL 的 exFAT 卷才可写，没有的一律只读**——外部格式化的 exFAT 盘在本系统里不会被无日志乱写。

## 阶段 1（o56，10/10）— 只读驱动

- `src/exfat.c/.h`：BPB 解析、FAT 窗口读、目录条目集扫描（0x85/0xC0/0xC1）、UTF-16 名（含代理对）→UTF-8、NoFatChain 连续读与 FAT 链读、u64 文件大小（`fs_path_info64`）。
- 测试盘由 mkfs.exfat 造基＋自研填充器写条目集：4,296,015,995B 连续大文件（跨 2GiB/4GiB 标记全中）＋1GiB 碎片链文件；宿主 fsck.exfat clean。

## 阶段 2a（o56b 口径 10/10）— 写路径

- 位图分配（先找连续整段走 NoFatChain、失败才 FAT 链）、FAT 双副本 RMW、目录流 IO 与条目集插入/删除/整体更新（校验和单点重写）、ValidDataLength 空洞语义（写前物理清零空洞，与真实驱动一致）。
- `exfatwtest`：跨 4GiB 稀疏写 4 标记读回＋1GiB 处空洞抽查全零、mkdir/rename/unlink/rmdir；重启复验（`exfatwverify`）通过；宿主 fsck clean。

## 阶段 2b（o56c，12/12）— /ALEXWAL 日志

- 驱动全部扇区写改走 8 扇区暂存层，flush 时 `wal_commit`（批内原子，与 FAT32 tx 同级；批外失败丢弃未提交部分）。
- `exfatwalinit` 在只读卷上开通日志并转可写；ALEXWAL 本体受保护（不可改名/删除/覆写）；重启后带日志可写挂载＋VERIFY 通过；宿主 fsck clean（文件数与 ALEXWAL 吻合）。

## 阶段 3（o57/o55）— 安装器切换

- `exfat_format`：自研格式化器（引导区＋备份＋校验和扇区、FAT、位图、根目录）。**upcase 表用规范表的压缩存储形**（5836B，与 mkfs.exfat 逐字节一致；其校验和按"对存储字节计算"＝0xE619D30D——曾先写自洽的部分映射表，被 fsck 以 "corrupted upcase table" 拒，实测纠正）。
- 期间抓到并修掉一个真 bug：格式化器位图填充**位号与簇号差 2**（位 n 对应簇 n+2），导致 ALEXWAL 被分配到位图簇上、日志覆写位图——o55 首轮 storagetest FAIL 后从盘镜像定位、自查修复。
- `install.c`：数据分区改 exfat_format＋装机即 provision ALEXWAL 并回读校验； provision 时临时摘除运行系统自身的日志指针，杜绝跨设备回放。ESP 流程不变。
- 验收：o55 **15/15**（介质自产→拒装系统盘→装空白盘→单盘启动 exFAT 可写＋storagetest PASS）；对装好的数据分区在宿主跑 `fsck.exfat`：**clean（directories 1, files 2＝ALEXWAL＋QEMU.TXT）**。
- 安装镜像已刷新：`results/AlexOS-6.9-install.img`（＋.gz 2.7MB）。新装的系统默认就是 exFAT 数据卷。

## 双格式回归（2026-10-25 晚，全绿）

- regress_o36.sh 全部套件（persistence/install/power、o2–o50、o36b–o36i）分两段跑完（中途 VM 换代两次，按日志断点续跑）：**run 套件 rc 全 0**；探针 6/6。
- 宿主套件：首跑链接失败——`test_storage_host.sh` 的源文件清单漏了新驱动 `exfat.c`、vfs 宿主桩缺 `fs_path_info64`，两处补齐后 **rc=0、9 处 PASS**（属测试侧维护，非内核问题）。
- exFAT 专项：o56 10/10、o56c 12/12、o55（exFAT 安装口径）15/15；三次宿主 fsck（阶段 1 盘/阶段 2 盘/安装产出盘）均 clean。

## 诚实边界

- exFAT 写保证为"批内原子"（单次 wal_commit ≤8 扇区），与 FAT32 现有 tx 层同级，非整操作原子。
- 跨 GiB 稀疏写按真实语义物理写零，大文件复制慢于元数据级稀疏（无 extent/稀疏支持）。
- exFAT 专利状态：微软已公开规范并加入 OIN，本实现按公开规范自研，未用任何厂商代码；upcase 表为互操作数据表（各实现通用同一张）。
