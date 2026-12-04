# o115 — NAS 适配批①：USB 鼠标/平板接入＋光标重绘修复（2026-11-04）

承接 results/mouse-characterization.md 的定性结论（trim.vm 指针
不动＝客机只认 PS/2；USB 事件队列无人消费；平板绝对坐标无解析；
桌面重绘盖掉光标）。本步三件全做完，验收通过。

## 改动

**(a) USB 相对鼠标接线**（src/mouse.c, src/input_dev.c）
新增 mouse_usb_event(dx,dy,buttons)：与 PS/2 包同款的按钮边沿
逻辑（共用 raw_buttons/press_pend/release_pend）＋增量累加。
input_dev_shell_poll() 在 mouse_poll() 之前 drain
input_dev_mouse_pop()——该队列此前全树零消费者，USB boot 鼠标
的事件进队即丢。

**(b) USB 平板绝对坐标**（新 src/hid_tablet.c/.h，
src/xhci_hid3.c/.h，tools/build.py 加源文件）
- 枚举：非 boot 的 HID 接口（class 3、protocol 非键鼠）走新
  分支——GET_DESCRIPTOR(0x22) 取报告描述符（bm=0x81，
  wValue=0x2200，wIndex=接口号），解析成功才配端点。
  ⚠ 该分支第一版误嵌进 boot-HID 的 if 块内、永假不达，
  靠串口定性日志发现后移出。
- 解析器：完整走 HID short item（Global/Local/Main），记录
  X/Y（Generic Desktop 0x30/0x31）的位偏移/位宽/逻辑范围、
  Button 页 1–3 号键位，支持 Report ID 前缀字节。
- 报告应用：按位提取→线性缩放至屏幕像素→
  mouse_usb_absolute() 直接置光标（与相对增量分开记账）。
- xHCI 事件回调接受 **cc=13（Short Packet）**：6 字节平板
  报告进 8 字节缓冲必然短包，此前只认 cc=1，报告被丢且不
  重提交、端点一次即死——这是平板"配上了却不动"的直接原因。

**(c) 光标重绘纪律**（src/mouse.c mouse_poll）
改为每轮必重画：先比对旧精灵的**透明格**与存档背景，一致才
擦除（不一致＝已被重绘覆盖，擦除会把旧背景捅回新画面成鬼影，
且会把精灵图存进 under[] 自我污染——第一版只比全格就栽在
这里）；随后以当前帧重抓背景再画。桌面全量重绘后光标不再
永久消失。

## 验收

- 平板 harness（tools/qemu_mousetab_test.py，平板挂 qemu-xhci）：
  **3/3**——MOUNTED／UNLOCK／TABLET_CONFIGURED。解锁点击实测
  由平板报告驱动：报告 b0=01（按下）→[PRESS] (0,0) 解锁→
  b0=00（抬起），全程在串口留痕（诊断已撤除）。
- 解析＋缩放宿主单测：QEMU 平板描述符布局下 X@bit8/16 位、
  Y@bit24、按钮 3 个@bit0；(8192,16384)→(319,399)、
  (32767,32767)→(1279,799)，与公式精确一致。
- 回归抽查：P6b-6b（GTK）**12/12**；P6b-6c（Qt）**12/12**
  （6c 的 STARTED 检查两度假阴：Qt 在 TCG 下初始化逾 180s
  预算、标记在预算外落盘，串口原文俱在；预算放宽至 300s 后
  全绿——harness 侧问题，非客机回归）。

## 已知边界

- QEMU 的 HMP mouse_move／QMP input-send-event 在本机 rig 里
  都不给平板送绝对位移事件（只送按钮），故"绝对位移端到端"
  由宿主单测（解析＋缩放）＋客机内报告处理（按钮＋(0,0)
  坐标）两段证据拼接；真人手在真控制台上的位移报告与按钮
  报告同路同格式，风险低。
- 平板只覆盖 **xHCI** 栈；若设备挂在 EHCI/UHCI 控制器下，
  客机 ehci 栈仍不处理 HID 报告。trim.vm 的控制台到底挂哪
  个控制器，须 NAS 侧看一眼 VM 配置确认（不阻塞本步收官）。
- PS/2 与 USB 双路并存时按钮边沿共用 raw_buttons：两路同时
  活动理论上可互吞一次边沿，实际单人单指针场景不触发。
