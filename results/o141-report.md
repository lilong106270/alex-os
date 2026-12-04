# o141 报告：USB hub 支持＋UHCI bulk 传输与 FTDI 串口（P8 第 5 项）

日期：2026-11-05/06　结论：**收官**（仪表版验收 14/14、干净版 12/14、回归既定口径全绿）

## 范围裁定（开工时定，实证驱动）

分两半、顺序做、各自验收：

1. **Hub 支持落在 UHCI**：hub 类协议、端口上电/复位/变化中断、下游枚举、热插拔。递归只做一层（嵌套 hub 打印提示、不展开）。EHCI 下游全速设备需 split transaction（无 TT 支持）不在本步；QEMU 的 usb-hub 是 USB 1.1 设备，挂 EHCI 根口也会被 ich9 companion 路由到 UHCI；xHCI hub 走 slot/route 另一套，后置。
2. **Bulk 传输＋USB 串口落在 UHCI**。

**CDC-ACM 事实纠正**：查 QEMU 8.2.2 源码（hw/usb/dev-serial.c）定版——**QEMU 根本没有 CDC-ACM 设备**。`usb-serial` 是 FTDI FT232 克隆：VID:PID＝0403:6001、接口 class 0xFF、bulk IN 0x81＋bulk OUT 0x02、64B 包、IN 包每包带 2 字节状态头、OUT 裸数据、vendor 请求 FTDI_RESET=0/SET_BAUD=3/SET_DATA=4。故第二半改为 **UHCI bulk 机器＋FTDI 驱动**（真能力交付）；CDC-ACM 类绑定保持描述符可扩展，但 QEMU 无设备可验收——此处明记，不假装已验 ACM。

## 实现（src/uhci.c 为主，src/usb_desc.c 辅助）

- **枚举重构**：文件级地址分配器 `addr_used[128]`（uhci_start 显式清零、从 2 起分配；根口与 hub 下游共用）；`uhci_enum_dev(addr, ls, tag, hub_parent)` 统一根口/下游枚举，结果进文件级 `eres`；分发顺序为 HID 武装 → hub（根口调 hub_init、下游只打印嵌套提示）→ FTDI（0403:6001 调 ftdi_init）。
- **中断机器泛化**：槽位改为分配器（首个空闲槽，不再 slot=port-1）；新增 `int_kind[16]`（0 mouse/1 kbd/2 hub）；poll 扇出 kind==2 → `hub_on_change()`，其余走共享 HID 入口。o140 的根口判据格式保持兼容。
- **Hub 驱动**：`hubs[4]` 表；hub_init 分级读 hub 描述符 → 每口 SET_FEATURE PORT_POWER → 逐口 attach（GET_PORT_STATUS → 清 C_PORT_CONNECTION → PORT_RESET → 轮询至复位完成 → 清 C_PORT_RESET＋C_PORT_ENABLE → 按 bit9 判低速 → 分配地址枚举下游）→ 武装 hub 变化端点（kind=2）。hub_on_change 按位图逐口读状态、**清全部变化位**、连接变化时 attach/打印断开。
- **Bulk 机器**：调度链扩为 skel→intr→ctrl→bulk_in_qh→bulk_out_qh；bulk IN 常驻 TD（`uhci_bulk_poll()` 收割，挂 input_dev.c drain 与 process.c SEAT_POLL，紧随 uhci_intr_poll）；bulk OUT 同步分片传输复用 ctrl 的 tds[]/data_buf。
- **FTDI 绑定**：`usb_parse_bulk_eps()`（usb_desc.c 新增，扫首个 bulk IN＋首个 bulk OUT）取端点 → vendor 三连（RESET/SET_BAUD 0x4138/SET_DATA 8N1）→ 武装 IN → 打印 ready → bulk OUT 发 "HELLO-HOST\n"；IN 包剥 2 字节状态头后以 `[SER] rx` 打印可打印字符。
- 挂接：usb_desc.c/h、input_dev.c、process.c（build.py 清单无新增文件）。

## 验收（tools/qemu_o141_test.py，14 项）

形态：UHCI-only；usb-hub port=1、usb-kbd port=1.1、usb-serial port=2＋宿主 socket chardev（18741）。

- **仪表版 14/14 PASS**：READY、HUB_ENUM（根口 vid 0409）、HUB_PORTS（=8）、DOWN_ENUM（下游 0627）、DOWN_ARM、HUB_ARM、SER_ENUM（0403）、SER_READY、KEY_VIA_HUB（sendkey 经 hub 到下游键盘）、SER_OUT（宿主 socket 收到 HELLO-HOST）、SER_IN（宿主发 PING141 → 串口 `[SER] rx PING141`）、HOTPLUG（HMP device_add usb-mouse port=1.2 → 枚举）、MOUSE_VIA_HUB、NO_ERROR。
- **干净版 12/14**：剥离 [UHCI-IN] 仪表打印后 KEY_VIA_HUB/MOUSE_VIA_HUB 两项失去测量手段，按 o138–o140 先例不计；干净串口 [UHCI-IN] 计数 0 已核。干净构建 **5,229,568 B，sha256 734dc82c558329c3200822f078c6dc509d1ed5bfa15f751cc2e0d8b2f3d1c58e**。
- **回归**（run-chain，o141-regress-state）：mousetab 3/3、o87 8/8、p6b6b 12/12、p6b6c 链内 11/12（GHELLO 标记缺失、QHELLO 全过）→ **单跑复核 12/12**（批内时序抖动，按既定裁决口径不算回归）、o138 9/12、o139 8/12、o140 8/12（均为各自干净版既定口径）。

## 两大坑（均已定案修复）

1. **控制读短包后 STATUS TD 永不完成（QEMU UHCI 楔点）**：GET_DESCRIPTOR(hub) 请求 wLength=16、设备实回 10 字节。TD 取证：SETUP/DATA 两 TD 正常完成（actlen 7＋1，即 8＋2 字节正是 hub 描述符）、STATUS TD 的 ctrl 恒为 0x19800000（ACTIVE 永不落、零错误零 NAK），守护自旋到期判失败。USB core 源码（hw/usb/core.c）证状态包逻辑无误（DATA→ACK 态机、do_token_out 同步 ACK），楔点在 UHCI 完成路径；且本驱动全部历史成功传输（dev18/cfg9/cfg 全长）均为**精确长度**。修复＝**分级精确读**：先读 8 字节（setup 的 wLength 同步改 8——与 want 不一致会让设备停在 DATA 态、状态包被 STALL，首版即栽于此，已同步修正），取 byte0 的 bLength 后再按其精确读全长。此法对真实硬件同样合法。hub 类其余读（端口状态 4 字节）本就是精确长度，不受影响。
2. **C_PORT_ENABLE 未清 → 变化端点洪泛**：hub 复位使能后设备置 C_PORT_ENABLE（chg=0x02）；hub_on_change 初版只处理连接变化（chg&1），该位永不清，hub 每个轮询周期重报同一位图（实测约 7,600 次状态读），drain 上下文被 ctrl_xfer 风暴占满，下游键鼠中断交付被拖死（12/14、13/14 波动形态）。取证靠 [HUBCHG] 仪表打印 st/chg 原文（st=0x103 端口健康使能、chg=0x02）。修复＝hub_on_change 对每个命名的端口**清全部变化位**（CONNECTION/ENABLE/SUSPEND/OVERCURRENT/RESET），且 hub_port_attach 在复位收尾一并清 C_PORT_ENABLE。修复后 14/14 稳定。

另记工具坑：QEMU -trace 多事件配置下 td_load/td_complete/td_async 本轮全程沉默、只有 td_nextqh 出声（123,498 行）——继 o140 毒事件清单后，trace 阴性证据的不可信范围再扩大（详见 AGENTS.md 更新）。

## 边界（明记）

- 嵌套 hub 只打印不展开（第二层下游设备不枚举）。
- hub_on_change 跑在 poll 上下文，内部会做控制传输与枚举（settle 自旋），可接受但非中断上下文设计。
- CDC-ACM 无 QEMU 设备可验（见范围裁定）；EHCI hub（split transaction/TT）与 xHCI hub 后置。
- FTDI 波特率/数据格式为记账式设置（QEMU 侧只记账），真实芯片上 SET_BAUD 的除数编码 0x4138 对应 9600，未做多波特率验收。
