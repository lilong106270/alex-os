# o138 — virtio-input（P8 第 2 项，2026-11-05）

P8 = 四座山第②座：驱动广度。第 2 项 o138：补 virtio-input
（设备 0x1052，只做 modern；QEMU 8.2 的三类设备默认即 0x1052，
无 transitional 0x1012），让 QEMU 的 virtio 键盘/鼠标/平板走
virtio 事件队列进系统。验收分三跑：**调试版三设备 11/12、
无平板变体 10/12（Y 翻转修复后）、干净版三设备行为 9/9**，
回归 o87 8/8、p6b6b 12/12、p6b6c 12/12、mousetab 3/3 全过。

## 设备模型（virtio 1.x §5.8，Linux uapi virtio_input.h 对照）

- 设备 ID 18 = **0x1052**；队列 0=eventq（设备填 8 字节缓冲）、
  1=statusq（v1 只建队列不发）；无 input 专属 feature，只协商
  VERSION_1（bit32）。
- 事件 8 字节 `{le16 type, le16 code, le32 value}`：EV_SYN=0
  （SYN_REPORT code 0 分隔包）、EV_KEY=1（value 1 按下/0 松开）、
  EV_REL=2（REL_X=0/REL_Y=1/REL_WHEEL=8）、EV_ABS=3（ABS_X=0/
  ABS_Y=1）、EV_MSC=4；BTN_LEFT=0x110、BTN_TOUCH=0x14a。
- 配置空间 136 字节：先写 select 再写 subsel 才触发回填（故
  现代层需新增 config_write）；select 值 ID_NAME=1、PROP_BITS=
  0x10、EV_BITS=0x11、ABS_INFO=0x12。

## 实现

- `src/virtio_input.c` / `.h`（新文件，已加进 build.py 清单）：
  扫 PCI 0x1AF4:0x1052（上限 4 台）→ modern caps/begin/
  VERSION_1/双队列 init → 贴 64×8B WRITE 缓冲 → config 查询
  （name、EV_BITS 判 key/rel/abs、ABS_INFO 判范围）→ driver_ok →
  打印 `[INPUT] virtio <name> key=… rel=… abs=…`。
- 事件分发：EV_KEY 经自带 Linux 码映射表调
  `input_dev_push_key(code, mods)`（press-only，value==1；修饰键
  自维护 lshift/rshift/lctrl/rctrl）；EV_REL→`mouse_usb_event`，
  REL_WHEEL→新增的 `mouse_usb_wheel`；EV_ABS 攒到 SYN_REPORT 时
  按 ABS_INFO 缩放调 `mouse_usb_absolute`；BTN_TOUCH 按左键处理。
- `src/virtio.c` / `.h`：新增 `virtio_modern_config_write`
  （字节写 device_cfg）。
- `src/mouse.c` / `.h`：新增 `mouse_usb_wheel(int d)`。
- `src/input_dev.c`：drain() 开头调 `virtio_input_poll()`；
  `src/kernel.c`：`virtio_rng_init()` 后调 `virtio_input_init()`。
- 基线对照：改前三设备挂载启动 READY ✓、INPUT 行无；改后三行
  全对——Keyboard key=1、Mouse rel=1、Tablet abs=1 且 x/y 范围
  均为 [0, 0x7FFF]。

## 注入路径：QMP input-send-event 是死路，改走 VNC

- QMP `input-send-event` 的 `device` 参数指的是**显示控制台
  设备名**、不是输入设备名（QEMU 8.2.2 源码 ui/input.c 实证）。
  传 virtio 设备 id（vkb0/vms0）会被当控制台名解析：设备树找
  得到它（不报 DeviceNotFound），随后的控制台查找 abort、QEMU
  以 SIGABRT 退出（`Property 'qemu-fixed-text-console.device'
  not found`）。广播（不带 device）可用但同时喂 PS/2，无法隔离
  virtio 路径。
- 验收改走 VNC（RFB）客户端注入：`tools/qemu_o138_test.py`
  内嵌最小 RFB 3.8 客户端（握手＋Security None＋ClientInit
  共享＋ServerInit；KeyEvent type 4 用 X keysym、PointerEvent
  type 5 绝对坐标＋按键掩码）。virtio 路径隔离证明靠驱动内
  **临时** `[VINPUT] t=<type> c=<code> v=<value>` 逐事件打印
  （验收后已清掉）。
- 12 项：READY、INPUT_KBD、INPUT_MOUSE、INPUT_TAB、
  VMOUSE_UNLOCK、VKEY_TYPE、VMOUSE_CLICK、VKEY_APP、DONE_OK、
  VKEY_EV、VREL_EV、VABS_EV。

## 定罪①：SEAT_POLL 不抽事件，队列满后 QEMU 丢批次

首轮 8/12：过 READY、3 设备识别、VMOUSE_UNLOCK、VKEY_TYPE、
VKEY_EV、VABS_EV；挂 VMOUSE_CLICK、VKEY_APP、DONE_OK、VREL_EV。
串口证据：`[VINPUT]` 共 112 行，在打字末尾 Enter 键后彻底停止；
(260,224) 的点击与后续 `a` 键一个都没到。

根因：`virtio_input_poll()` 只挂在 drain()，而 drain 只跑在
shell 线程；shell 线程在 `lxrun` 里同步阻塞后无人抽事件队列，
64 缓冲一满 QEMU 直接丢后续批次。PS/2 不受影响因它是 IRQ 驱动。
process.c 的 SEAT_POLL 注释早有此规矩。

修复：SEAT_POLL ioctl 处理里、`mouse_poll()` 之前调
`virtio_input_poll()`（drain() 里的调用保留，覆盖 TTY 路径）。
未放进 mouse_poll() 本体：mouse_usb_absolute→mouse_poll→poll→
flush→absolute 会递归。复测 11/12：`[VINPUT]` 129 行，Enter 后
事件继续，GHELLO CLICKED/KEY/DONE OK 全有。

## 定罪②：相对 Y 符号翻转（无平板变体挖出的真 bug）

VREL_EV 在三设备跑里是预期假阴：平板在场时 VNC 指针只产 ABS
不产 REL（串口里零 EV_REL；那行 `t=00000002` 是 `[BLOCK]` 行
的 count）。为证相对通道本身，跑无平板变体
（`tools/qemu_o138_notab_probe.py`，只挂键盘＋相对鼠标）：
VREL_EV 两次 True（11 条 EV_REL，数值正常），但 VMOUSE_CLICK
两次 False。

定罪证据：第二轮串口尾部 `W5 PUMP ... px=260 py=576`——点
(260,224) 的光标落在 (260,576)，X 准、Y 以起落点 400 为轴镜像
（400+176 vs 应得 400-176）。GHELLO 已启动，但点击落在按钮外、
无 BTNEV，故 VKEY_APP/DONE_OK 连带挂。

根因：mouse_poll 以 `ny = cur_y - dy` 消费累加器，累加器是
PS/2 的上正约定；但 USB HID boot Y 与 Linux EV_REL REL_Y 都是
下正，`mouse_usb_event` 原样 `acc_dy += dy` 等于反号。o115 的
USB 相对鼠标走同一函数、同款潜伏翻转（当时点击验收走 PS/2
注入，未测到相对通道的绝对落点）。

修复：`mouse_usb_event` 内改成 `acc_dy -= dy`，一处修两路
（virtio EV_REL＋USB HID 相对鼠标），注释已标 o138。变体复测
**10/12**：CLICK/APP/DONE 全翻 True，光标正中 (260,224)，
GHELLO CLICKED、DONE OK 全在；仅 INPUT_TAB 与 VABS_EV 为预期
缺失（无平板）。

## 干净版复测（裁决口径）

清掉 `[VINPUT]` 临时打印后重建，三设备主跑 **9/12**：行为
9 项全过（READY、3 设备识别、UNLOCK、TYPE、CLICK、APP、
DONE_OK），trace 三项（VKEY_EV/VREL_EV/VABS_EV）因打印已清
而无从通过、**不计入裁决**。事件通道的证据在调试版跑里：
三设备跑 129 行 `[VINPUT]`、无平板跑 11 条 EV_REL。
干净构建 BOOTX64.EFI 5,212,672 B，sha256
`85ea10de86d43a194a7c18ce5d4aa2004235fe53a3f0f389f95f81b022bdab2c`。

## 回归（run-chain，状态目录 o138-regress-state，.pass 全在）

- o87：**8/8 PASS**
- p6b6b：**12/12 PASS**
- p6b6c：**12/12 PASS**
- mousetab：**3/3 PASS**（输入栈相邻，Y 翻转修复后仍过）

## 长尾观察（未追，记名）

三轮串口（主跑＋变体两轮）里，加载器刚起后都有约 109–111 行
`[FAULT] vec=0000000E` 风暴（rip/cr2 地址确定、每轮相同），
11/12 的主跑里也有、GHELLO 随后正常启动——与 o138 改动无关
的既有现象。变体第一轮它恰好吞掉了启动（VKEY_TYPE 失败），
第二轮同款风暴后 GHELLO 正常起来。属加载期长尾，留待后续。

## 证据

- 验收：`~/workspace/.scratch-o61/o138-logs/`——主跑
  `longos419-o138-mxz79l3p`（11/12）、无平板修复后
  `longos419-o138-_eks61ie`（10/12）、干净版
  `longos419-o138-rbg2mbv5`（9/12 行为全过）；修复前变体
  `longos419-o138-4cafuhof`、`longos419-o138-0yl25k66`。
- 回归：`~/workspace/.scratch-o61/o138-regress-state/`（done/ 下
  四个 .pass）与 `o138-regress-logs/`。
- 侦察＋施工记录：`~/workspace/.scratch-o61/o138-inventory.md`。

下一步：o139 EHCI HID 中断传输（施工时并查 2026-11-05 晚 NAS
实机证据：trim.vm 控制台鼠标移动致显示损坏，见 GOAL.md P8 账）。
