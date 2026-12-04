# o137 — virtio 现代协商层＋virtio-net（P8 首项，2026-11-05）

P8 = 四座山第②座：驱动广度。首项 o137：补 virtio 现代（1.x）
传输层，让 virtio-net 在 `disable-legacy=on`（设备 0x1041）下
工作——这正是 NAS 飞牛虚拟机当时认不出 virtio 网卡、被迫换
Intel E1000 的根因。验收 **10/10 PASS**（双型各 5 项），回归
o87 8/8、p6b6b 12/12、p6b6c 12/12 全过。

## 基线（修前）

- legacy（`-device virtio-net-pci`，dev 0x1000）：通。
  `[NET] virtio-net io=0x00006060 mac=52:54:00:12:34:56 ip=10.0.2.15`，
  DHCP 正常。
- modern（`disable-legacy=on`，dev 0x1041）：`[NET] no supported NIC found`。
  旧结论“virtio-net 全缺”是错的——legacy 后端一直在 `src/net.c`
  （O25），缺的是现代协商层。

## 实现

通用现代层放在 `src/virtio.c` / `src/virtio.h`（o138 virtio-input
是第二个消费者来证明通用性），不动 `virtio_gpu.c` 的私有实现：

- `virtio_modern_caps`：走 PCI cap 0x34 链找 type 0x09
  （1=common、2=notify（＋16 读 notify_mult）、4=device_cfg），
  BAR 取 `pci.c` 的完整 u64，置 PCI 命令 Memory＋BusMaster。
- `virtio_modern_begin` / `virtio_modern_host_features`（64 位，
  select 0/1 合并）/ `virtio_modern_guest_features` /
  `virtio_modern_features_ok` / `virtio_modern_driver_ok`。
- `virtio_modern_queue_init`：复用 legacy 的 vring 分配布局
  （desc/avail 页对齐段＋used 页对齐段，满足现代对齐要求），
  三寄存器各写 64 位地址（desc/driver/device），
  queue_msix_vector=0xFFFF（轮询，不用 MSI-X），queue_enable=1；
  返回每队列的 notify_off。
- `virtio_modern_notify`（notify＋off×mult）、
  `virtio_modern_config_read`（device_cfg MMIO）、
  `virtio_modern_submit_wait`（modern 版 submit，无 ISR ack，
  只 poll used ring）。
- vring 分配从 `virtio_queue_init` 抽成静态 helper，新旧共用
  （legacy 仍写 PFN；virtio-blk 走同一路径，见回归）。

`src/net.c`：`vnet_t` 加 `modern` / `mod` / `rx_ntf` / `tx_ntf`；
`vnet_notify` 与 `vnet_tx` 按 transport 分发；`virtio_net_init`
先试 legacy 0x1000（原路径不动），再试 modern 0x1041
（VERSION_1 bit32＋MAC bit5，MAC 从 device_cfg 读）；
RX/TX 队列逻辑与 DHCP 全复用。

## 定罪：modern 用 12 字节 virtio-net 头

现代模式初版认卡但 DHCP 失败、ping 报 `arp failed`，定罪过程
（证据在 `~/workspace/.scratch-o61/o137-logs/`）：

1. `[VMOD]` 调试值全部正常：common=0xC000000000、
   notify=0xC000003000、mult=4；q0 size=256 ntf=0、q1 size=256 ntf=1。
2. DHCP 三轮后计数：`rx used=0 tx used=3 rx avail=128 tx avail=3`——
   TX 三发全部完成，设备一个 RX 缓冲都没填。
3. filter-dump pcap 对照：legacy 的 DISCOVER 342 字节完好，
   OFFER/REQUEST/ACK 全程；modern 初版 DISCOVER 只有 340 字节、
   头两字节缺失，slirp 直接丢弃、零回包。12 字节 TX 头描述符后
   DISCOVER 恢复 342 字节完好、OFFER 回包出现。
4. RX 探针：OFFER 进缓冲后 `len=602`（=12＋590），数据头两字节
   为 `00 00`、真实目的 MAC 从第 3 字节起——设备按 12 字节写
   RX 头，10 字节头描述符会让包头错位两字节、被 handle_packet
   丢弃。

结论：QEMU 8.2 的 modern virtio-net（VERSION_1 已协商，未协商
MRG_RXBUF）双向用 12 字节头；legacy 用 10 字节。修复：
`vnet_hlen()`（modern 12 / legacy 10），TX 头描述符、RX 头
描述符（stride）与 RX 长度口径全部按它走。host feats
实测 `0x10130BF8024`（MAC bit5、VERSION_1 bit32 均在列）。

## 验收（tools/qemu_o137_test.py，双型各 5 项）

| 检查 | legacy | modern |
| --- | --- | --- |
| READY | ✓ | ✓ |
| `[NET] virtio-net` 行 | `io=0x00006060` ✓ | `modern dev=0x1041` ✓ |
| DHCP 拿 10.0.2.15 | ✓ | ✓ |
| ping 10.0.2.2（`[NET] ping ok`） | ✓ | ✓ |
| TCP+HTTP（宿主 http.server，客机 `pkg update`） | ✓ | ✓ |

**RESULT: 10/10 PASS**，调试版与干净版（调试打印全清后重建）
各跑一遍，均为 10/10。干净版串口在
`o137-logs/serial-o137-clean-{legacy,modern}.log`。

## 回归（run-chain，状态目录 o137-regress-state）

- o87：8/8 PASS（git/ART，覆盖 virtio-blk 共享的 vring 分配重构）。
- p6b6b：12/12 PASS；p6b6c：12/12 PASS（Wayland GTK/Qt）。

## 构建

最终干净构建 `build/BOOTX64.EFI`（5,206,528 B）：
sha256 `947dec3664ff274db01cb2cd40fd7c31af11969ca90958154fed1f8e0401c01f`。

注：本次不产 P8 更新包与安装镜像——按阶段收官规矩，更新包在
P8 收官时按 `-P8` 后缀统一产出。

## 下一步

o138 virtio-input（0x1052），用通用现代层作第二个消费者；
随后按 P8 施工序 o139 EHCI → o140 UHCI → o141 USB hub＋CDC-ACM
→ o142 SDHCI/eMMC → o143 NVMe 多队列（可选）→ S3 评估。
