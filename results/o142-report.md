# o142 报告：SDHCI/eMMC 存储驱动（P8 第 6 项）

日期：2026-11-06　结论：**收官**（验收 5/5、回归既定口径全绿）

## 交付（src/sdhci.c/.h，新增；kernel.c/build.py/shell.c 挂接）

PCI class 08/05 的 SD 主机控制器驱动，接现有 driver_t/block 框架（ahci 先例）：

- **控制器初始化**：BAR0 MMIO → 读 Capabilities（基频 0x34=52MHz、版本 1）→ 全复位 → 中断状态使能（轮询模式，信号使能关）→ 超时计数拉满 → 识别时钟 400kHz（v3 风格 10 位分频）→ 3.3V 上电（caps 位 24 校验）。
- **命令引擎**：Argument/TransferMode/Command 寄存器组装（响应类型/CRC/索引检查位），NormalIntStatus 轮询完成与错误，错误后复位 CMD/DAT 线。完成队列单消费者纪律：全驱动只有一个轮询消费者。
- **卡识别**：CMD0 → CMD8（0x1AA 回显判 v2）→ ACMD41 循环（HCS＋3.2–3.4V 窗）至 busy 清、记 CCS；**ACMD41 失败回退 CMD1（MMC SEND_OP_COND）**——这是 eMMC 在真机上的初始化序列，按规范写成、QEMU 8.2 无 PCI eMMC 设备可验（明记）。随后 CMD2 CID → CMD3 RCA（MMC 路径补发 RCA 赋值）→ CMD9 CSD 容量解析 → CMD7 选中 → CMD16 块长 512 → 时钟升至 25MHz → block_register（512B 块）。
- **数据路径（PIO）**：CMD17/CMD24 单块传输，PresentState 的 BREN/BWEN 把门，BufferDataPort 每次 128 个 u32；多块由块层 op 逐块循环。ush 新增 `sdtest` 命令（storagetest 先例风格）供验收与日后现场诊断。

## 验收（tools/qemu_o142_test.py，5 项）

形态：q35＋NVMe 根盘照旧，另加 `-device sdhci-pci`＋`-device sd-card,drive=sddrv`（64MiB raw 镜像，LBA0 植魔数 "ALEXSD42"、LBA100 植模式字节 (i*7+3)&0xff）。

- **5/5 PASS**：READY、SDHCI_CARD（`[SDHCI] card SDSC rca=00004567 blocks=0000000000020000 ready`）、CAPACITY（131072 块＝64MiB 精确）、SDTEST（魔数读＋模式读＋LBA200 写/读回比对 → `[SDHCI TEST] PASS`）、NO_ERROR。
- **回归**（run-chain，o142-regress-state）：mousetab 3/3、o87 8/8、p6b6b 12/12、p6b6c 12/12、o138 9/12、o139 8/12、o140 8/12、o141 12/14（均为各自干净版既定口径）。
- 干净构建 **5,238,784 B，sha256 7dcc930195d3874808a13a8fcc9b2531193597e848e00ac80507d37355fd1dde**（本步无验收仪表打印，[SDHCI] 两行是产品打印）。

## 坑与定案

1. **CSD 容量解码（主坑）**：初版按"R2 响应＝CSD 左移 8 位的字流"解码，64MiB 卡算出 13,728 块（差约 9.5 倍），而数据路径首跑即全通——错只在解码。对 QEMU 源码定案：sd.c 的 CSD 是 16 字节数组按线序发出（CMD9 应答 memcpy 原样），sdhci.c 的打包是 resp3＝线字节 0–2（落在位 23:8、低字节为 0）、resp2＝字节 3–6、resp1＝字节 7–10、resp0＝字节 11–14、字节 15 被丢弃（只有格式/CRC 位、无容量字段）。正解＝**先按此打包重建 16 个 CSD 字节，再按规范位号取字段**（位 n 在字节 (127−n)/8 的第 n%8 位）。与 sd.c 的构造公式对拍：64MiB SDSC 的 C_SIZE=255、C_SIZE_MULT=7、READ_BL_LEN=9 → 256×2^9×2^9＝131,072 块，分毫不差。
2. **QEMU 设备 id 冲突（harness 坑）**：drive 用 `id=sd0` 会与其自动生成 id 的 sd-card 设备撞名（"Device with id 'sd0' already exists"，QEMU 当场退出、串口文件都不生成）——drive id 改 `sddrv` 解决。凡 -device 的自动 id（sd0、其同类）不要再用作 drive id。

## 边界（明记）

- PIO only：无 ADMA/DMA、无 4-bit 总线宽（ACMD6 未做）、无高速模式（时钟上限默认速 25MHz）、无 SDIO、无插拔热检测（仅启动时 PresentState 判在位）。
- eMMC 的 CMD1 回退路径未在 QEMU 验证（8.2 无 PCI eMMC 设备）；SDHC 的 CSD v2 解码路径已按规范写成并经字节级对拍，但 QEMU 本轮给的是 SDSC 卡，v2 实卡验收待大容量卡形态（>2GiB 镜像）后续补。
- 单控制器单卡（claimed 守卫，与 uhci 先例一致）；块层 flush 为空实现（PIO 同步写无缓存）。
