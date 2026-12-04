# O36-4 virtio-gpu 显示驱动 —— 已收官（2026-10-23，QEMU 6/6）

设备 1AF4:1050（现代 virtio，无 legacy 接口）。新文件 src/virtio_gpu.{c,h}。

## 实现
- 现代 virtio PCI 传输：能力链表漫步（vendor cap 0x09）取 COMMON/NOTIFY/DEVICE 区地址 = pci.c 已合并的 u64 BAR + cap 内偏移；只协商 VERSION_1；控制队列（queue 0）split vring 轮询单飞。
- 2D 扫描输出：GET_DISPLAY_INFO → CREATE_2D(B8G8R8A8) → ATTACH_BACKING → SET_SCANOUT 0 → console_init 重定向到自有 backing 缓冲（BGRX 无需 swap）→ desktop_tick 每帧 TRANSFER_TO_HOST_2D + RESOURCE_FLUSH。
- 无设备时静默跳过，GOP 路径不受影响。

## 调试实录（六跑）
1. 首跑 "transport setup failed"：cap 地址按旧代码二次拼接 BAR 高低位——改直接 dv->bars[bar]+off。
2. 二至五跑 "display-info refused"：调试打印把 u64 地址截成低 32 位，common=0/notify=0x3000 全是假象（BAR4 实为 0xC0:00000000 的 64 位 BAR）；status=0x0B、qsize=64 皆为真设备值，且命令从未超时。
3. 第五跑打出决定性证据：used_len=0x198=408（完整应答长度）、cmd0=0x0100（命令无误）、应答类型 0x1101。
4. 根因：virtio-gpu 成功应答族是 0x11xx（RESP_OK_NODATA=0x1100、RESP_OK_DISPLAY_INFO=0x1101），驱动里误写 0x02xx，设备一直正常应答、一直被拒。修正四处常量并清掉全部调试打印后，第六跑 PASS。

## 验收（tools/qemu_o36d_test.py）
PASS 6/6：VGPU_ACTIVE（"[VGPU] virtio-gpu scanout active res=00000500x00000320 scanouts=00000001"，即 1280x800）/ BOOT_READY / SCANOUT_SIZE / DESKTOP_PIXEL（无其他显示来源时桌面出现在 scanout 上，证明接管＋持续 flush）/ STORAGE_PASS / POWEROFF。

## 边界
- 仅 2D 路径，单 scanout；无 3D/virgl、无光标队列（cursorq）、无多头。
- 分辨率跟随接管时 GOP 模式（QEMU 下 1280x800）。
