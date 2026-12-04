# LongOS 4.19 — O1 安装器轮报告（从“镜像系统”到“可安装系统”）

日期：2026-10-21。用户指令：「做到可以像 linux 系统一样，可以安装到
实体机上」。本轮交付：**把 LongOS 装到另一块盘上并独立启动**的完整闭环。

## 关键设计：自镜像（self-image）

启动盘（ESP）在实体机上多为 USB/SATA，内核没有这些驱动，启动后
**读不回自己**。解法在 UEFI 阶段完成：`efi_main` 在 ExitBootServices
之前用 Loaded Image 协议找到启动设备、经 Simple File System 打开
`\EFI\BOOT\BOOTX64.EFI` 把自身文件读进 1 MiB 静态缓冲
（串口实证 `[SELFIMG] captured size=0x41600`，与文件大小逐字节一致）。
安装时直接把这份内存镜像写进目标盘 ESP——全程不需要任何新驱动。

## 存储栈的三处加固（安装的前提）

1. **block 回调签名**：read/write 增加 self 参数（原 ctx 不传给回调，
   多设备无法区分）。fat32/gpt/wal 全部调用点与宿主机测试 mock 同步。
2. **NVMe 多 namespace**：按 Identify 的 NN 逐个识别 namespace，各自
   注册为块设备（ctx=nsid，共享同一 I/O 队列——同步轮询模型下安全）。
   `[BLOCK] count=2` 实测。
3. **GPT 分区设备 ctx 化**：旧设计把 parent/base 放在文件静态变量里，
   给第二块盘建分区设备会把**正在运行的系统卷**的 I/O 悄悄重定向
   过去——安装前实证发现并修复为每设备自带 ctx（池 16）。
4. **挂载选卷**：`fs_mount_disk` 扫描 GPT 分区，优先选带有效 WAL 的
   分区作系统卷（装好的盘上 ESP 在前、数据分区在后，不能选错）；
   无 WAL 时回退第一个 FAT32 分区只读挂载（旧语义不变）。

## 安装器本体

- `gpt_write_layout`（gpt.c）：保护 MBR + 主/备 GPT 头与条目阵列，
  CRC 用读取器同款 crc32。
- `fat32_format`（fat32.c）：按挂载校验规则生成 BPB/FSInfo/双 FAT/
  根目录（reserved=32 以容纳 sector 12 起的 WAL 区）；spf 迭代到
  标准不动点。
- `install.c`：布局 = ESP 128 MiB（spc=1，目录树
  `\EFI\BOOT\BOOTX64.EFI` 按 make_uefi_disk.py 同款簇排布写入自
  镜像）+ 数据分区（其余空间，FAT32 + `wal_format`）。装完自检：
  数据卷挂载 + WAL 挂载 + ESP 中 BOOTX64.EFI 全文逐字节比对。
- 内核 shell 命令：`install`（列盘+镜像状态）、`install <id>`
  （警告）、`install <id> confirm`（执行）；**系统盘硬拒绝**。

## 验收（全绿）

- 新增 `tools/qemu_install_test.sh` **PASS**：阶段 A 双 namespace
  启动→拒绝装系统盘→`install 2 confirm` PASS；阶段 B 把装好的盘
  当唯一系统盘启动（OVMF 读其 ESP、内核挂其数据分区）→可写挂载
  + storagetest PASS。串口证据 results/install-phaseB-serial.log。
- 原有验收不回退：官方两段式 PASS；探针 23/23；宿主机 4/4。
- 安装介质镜像：`results/LongOS-4.19-install.img`（136 MiB，
  GPT+ESP；写入 U 盘即可 UEFI 启动，启动后 `install` 装机）。

## 诚实的边界（实体机就绪度）

- **只在 QEMU/OVMF 验证过，未上真硬件。**
- 目标盘仅限 NVMe（多 namespace 已支持；**多控制器未做**——驱动
  状态仍单例，第二块独立 NVMe 控制器盘暂不可见）；SATA/AHCI 无
  驱动（O2 做）；USB 介质靠自镜像绕过（盘本身不可读写，O3 做）。
- 安装源是**当前运行的这一份**镜像（无版本选择、无签名校验）。
- 数据分区 <96 MiB 或整盘 <约 226 MiB 拒绝；ESP 固定 128 MiB。
- GUID 唯一性为装饰级（由标签+镜像校验和派生）；挂载选卷靠位置
  + WAL，不依赖 GUID。
- 自镜像缓冲 1 MiB（当前 EFI 282 KiB）；超限则捕获失败、install
  明确拒绝。
- 关机/重启/多核/分辨率自适应等见后续轮次（O2–O5）。
