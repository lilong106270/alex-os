# 鼠标硬件驱动定性报告（P6 收官前 NAS 适配批①）

日期：2026-11-04。结论：**trim.vm 的"指针不画不动、键盘正常"与 Chromebook 3 的"键鼠同死"是两个不同的根因**，不要按同一个修。

## trim.vm：定性为"控制台鼠标不是 PS/2，客机只认 PS/2"

证据链（代码＋QEMU 实证）：

1. **客机光标的唯一驱动是 PS/2**：桌面光标只由 mouse_poll() 按 PS/2
   增量（acc_dx/acc_dy）绘制；USB HID 鼠标报告经 xhci_hid3 →
   hid_boot36_mouse → input_mouse → mq 队列，但
   **input_dev_mouse_pop() 在全源码树中零调用**——USB 鼠标事件
   进队后无人消费。USB 平板（绝对坐标）更进一步：客机只做
   boot-protocol 解析，没有 HID 报告描述符解析，绝对 X/Y 根本
   读不出来。
2. **PS/2 中断投递不是 trim.vm 的 culprit**：壳线程循环里直接调
   mouse_irq() 轮询 8042（kernel.c shell_thread_fn），即使
   IRQ12 不投递，有包也会被捞到；且键盘正常证明 8042 通路活着。
   所以"中断不通"解释不了 trim.vm。
3. **QEMU 对照实验**（tools/qemu_mousetab_test.py，-usb -device
   usb-tablet）：向平板发绝对坐标 (8192,8192)（对应像素
   (320,200)），光标既不到 (320,200)，也不留在中心——像素
   变化轨迹证明它走了 PS/2 相对路径一路滑到底边
   (1148,799) 且只剩 1 个黑像素（裁剪所致）。即：**客机对 USB
   平板绝对输入完全无响应**，与代码审计一致。
4. **"不画"的另一半是独立 bug**：input_dev_shell_poll() 的顺序
   是 mouse_poll() 在前、wm_poll() 在后——桌面每次全量重绘
   都会盖掉光标，而 mouse_poll 只在 mdirty 时重画；没有后续
   鼠标包时光标永久消失。trim.vm 上"无包＋首绘被盖"叠加，
   正好就是"不画不动"。

修复清单（即下一步工作）：
- (a) 消费 USB 鼠标队列：shell poll（或 mouse_poll）里 drain
  input_dev_mouse_pop()，把相对增量并入 PS/2 同款光标路径；
- (b) USB 平板绝对坐标：xhci HID 路径加报告描述符解析
  （usage page 01、usage 30/31），绝对位置直接置 cur_x/cur_y；
- (c) 光标重绘顺序：wm_poll 全量重绘后必须重画光标（或
  mouse_poll 移到 wm_poll 之后且每轮重画），否则任何全屏
  重绘都会让光标消失到下一个鼠标包。

## Chromebook 3（2026-10-25，U 盘 live 进锁屏后键鼠全无响应）

与 trim.vm 不同：键盘也死。壳线程同时轮询 keyboard_irq()，
若 8042 在 0x60/0x64 上有字节，轮询本应捞到——双通道同死
指向该机键盘控制器根本不在标准 8042 端口上（Chromebook
EC 键盘路径），或壳线程未进入轮询。这不是鼠标驱动能修的，
属"驱动广度"（P7 第二座山）的硬件兼容项，不与 trim.vm
同批处理；真机复测时再定。

## 待 NAS 侧确认（需用户在 NAS 上看一眼，不阻塞修）
- trim.vm 控制台实际呈现的输入设备类型（飞牛 VM 设置里看
  是 USB 平板／PS/2／virtio-input 中的哪一种），用于最终
  闭环验证；QEMU 侧的证据已足以开工修复。
