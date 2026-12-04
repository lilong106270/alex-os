# o140 报告：UHCI（USB 1.1）控制器驱动

日期：2026-11-05（P8 驱动广度第 4 项）
结论：**收官**。仪表版验收 12/12 PASS；干净版 8/12（4 项为已剥离的
[UHCI-IN] 打印依赖项，按 o138/o139 先例不计）；回归全绿（见下）。

## 交付内容

- 新增 `src/uhci.c` / `src/uhci.h`：PCI class 0C/03/00 发现（只驱动
  第一个 UHCI，`claimed` 守卫——o139 harness 里 ich9 有三个 companion
  函数，不守卫会互相覆写）；I/O 空间寄存器（BAR4）；LEGSUP 清 SMI；
  GRESET→HCRESET 复位序列；1024 项帧列表＋骨架 QH→中断 QH 链→控制
  QH 永久尾的调度形态；USBCMD = RS|CF|MAXP。
- 控制传输 `ctrl_xfer`：TD 链内全带 VF 位（QEMU hcd-uhci.c 定版语义：
  无 VF 时 HC 在第一个 TD 后离开该 QH、element 已推进，一 TD 一帧）；
  SETUP/DATA（toggle 交替）/STATUS 三段，IN 实际长度按各 TD 的
  Actual Length 字段求和；错误掩码排除 NAK（bit19 是活状态非错误）。
- 枚举镜像 EHCI 路径：get_dev8→SET_ADDRESS→dev18→cfg→
  usb_parse_config→SET_CONFIGURATION→HID boot 协议 1/2 且中断 IN
  端点则武装中断 QH。端口 LSDA 位判 LS/FS 并打印速度。
- 中断传输：每端点一 QH＋一循环 TD，`uhci_intr_poll()` 挂 drain()
  与 SEAT_POLL（o138 规矩：壳线程被 lxrun 泊住时座位消费者自带泵），
  完成经 `input_keyboard()`/`input_mouse()` 共享入口扇出；重挂时
  TD 与 QH element 双写（QEMU 会推进 el_link）；toggle 成功后翻转。
- 挂接：build.py 源清单、kernel.c 的 driver_register、input_dev.c
  drain、process.c SEAT_POLL，四处。

## 验收（tools/qemu_o140_test.py，12 项）

形态：仅 ich9-usb-uhci1，usb-kbd/usb-mouse 用显式 `port=1`/`port=2`
（探针实证：不写 port 时 QEMU 把第二个设备塞进 auto-hub 后面，
会撞 o141 的 hub 范围）。READY/UHCI_OK/ENUM_KBD/ENUM_MOUSE/
ARM_KBD/ARM_MOUSE/KEY_A/KEY_B/MOUSE_MOVE/MOUSE_BTN/NO_ERROR/
IDLE_QUIET **12/12 PASS**（HMP sendkey＋mouse_set 选 HID 鼠标后
mouse_move/mouse_button 注入，判据为驱动侧 [UHCI-IN] 计数）。

干净构建：BOOTX64.EFI 5,222,400 B，sha256
`621ee24831e5ab4bd3238a86de2601ec0bd470956fad411d037176830adf905e`。
干净版复跑 8/12：KEY_A/KEY_B/MOUSE_MOVE/MOUSE_BTN 四项的测量手段
就是已清除的 [UHCI-IN] 打印；干净串口零 [UHCI-IN]/[UHCI-DIAG] 行已核。

回归（run-chain，状态目录 o140-regress-state）：
mousetab 3/3、o87 8/8、p6b6b 12/12、p6b6c 12/12、o138 9/12
（3 项为 [VINPUT] 打印依赖；串口实证三条 [INPUT] 识别行＋GHELLO
全套标记在）、o139 8/12（即其干净版收官口径，4 项 [EHCI-IN]
计数不计）。

## 主坑：int_link 抹掉 int_rearm 刚写的 QH element

首跑 8/12：枚举与武装全过、无任何错误行，但中断 TD 零完成。
排查链：QEMU -trace 先后被两个假象误导（见下「工具坑」），最终靠
客机侧仪表定罪——uhci_intr_poll 周期转储原始状态：FRNUM 在走
（帧调度活着）、TD ctrl 恒为 0x19800000 原封不动（ACTIVE 置位、
NAK 位从未出现＝HC 从未执行该 TD）、**QH element 在内存里是
LINK_T**。回读代码：`uhci_intr_setup` 先调 `int_rearm()`（写
qh[1]=TD 地址），再调 `int_link()`，而 int_link 里有一行
`qh[1] = LINK_T;` 把 element 又清回终止——HC 永远看到空 QH，
直接跳过。修复：删该行并注明 element 归 int_rearm 独占。一行
修复后 12/12。

教训：描述符环的每个字段必须有唯一所有者；「建链」函数顺手
初始化 element 会和「武装」函数的写入互相覆盖，且症状（零
完成＋零错误＋状态原封不动）与硬件/协议问题完全同形，只有
回读内存原值能定罪。

## 工具坑（QEMU -trace，本机 8.2.2 实证）

- `usb_uhci_packet_link_async` / `_unlink_async` / `_cancel` 三个
  事件有毒：启用其中任一个，整张 -trace 清单零输出（连同清单
  的 queue_add 一起静默），文件 0 字节且 QEMU 不报错。二分实证。
- 多事件配置下 queue_add/packet_add 也会静默不触发（SeaBIOS
  基线单独启用时正常）；`usb_uhci_td_complete`、`usb_ehci_qh_fields`
  这类事件可靠。trace 结论只采信阳性证据，阴性（某事件没出现）
  不能证明事没发生。
- 无客机 OS 时 SeaBIOS 自带 UHCI 轮询会产生 queue_add 等事件，
  做宿主基线时要意识到这不是客机驱动的活动。

## 其他定版事实

- TD 位定义以 QEMU `include/hw/usb/uhci-regs.h` 为准：SPD=bit29、
  CERR=bits 28:27、IOS=bit25、IOC=bit24、ACTIVE=bit23、STALL=bit22、
  BABBLE=bit20、NAK=bit19、TIMEOUT/CRCTO=bit18。
- uhci_queue_token：EP0 用 token & 0x7FF00、其他 EP 用 & 0x7FFFF
  做队列身份；帧带宽上限 1280 B/帧。
- QH/TD 数组步距 16B（4 dword 元素天然 16B 对齐，o139 步距教训
  的正例）；中断状态用 magic 0xE140＋显式 init（bss 不清零教训）。

## NAS 涂抹记名项

UHCI 路径 QEMU 验收未见光标 under[] 异常（与 o139 EHCI 结论
一致）；trim.vm 控制器类型仍未确认，该项继续挂起至实机阶段，
用户在 NAS 控制台仍先只用键盘。

下一步：o141 USB hub＋CDC-ACM。
