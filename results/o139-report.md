# o139 报告：EHCI 中断传输（P8 第 3 项）

日期：2026-11-05。构建：干净版 BOOTX64.EFI 5,215,744 B 级别，
sha256 `9f344e9adc8459bb40fba65964ded78c32891582ba9b9724bbb8c1b65578e842`
（仪表版先行验收 12/12，见下）。

## 交付内容

`src/ehci.c` 在既有控制传输之上补齐中断传输：

- **周期调度**：USBCMD 置 PSE（bit4），1024 项帧列表指向中断 QH 链
  （每 QH 挂全部帧项、QH 间横向链、尾 Terminate 不自环——QEMU
  fetchqh 有 seen>1 判圈）。
- **每设备一中断 QH＋一循环 qTD**：QH 用满 12 dwords（含 overlay
  区），完成时按 qTD token 的 TBYTES 余量算实际长度，重挂时 qTD 与
  QH overlay 双写。
- **完成轮询 `ehci_intr_poll()`**：Active 清零即完成，报告经共享入口
  `input_keyboard()`/`input_mouse()` 压入输入队列（与 xHCI 路径同一
  扇出）。泵点与 o138 同规矩：`input_dev.c` 的 drain() 与
  `process.c` 的 SEAT_POLL 都调（壳线程泊在 lxrun 时靠 SEAT_POLL，
  不得只挂 drain）。
- **FS/LS 枚举分支**：端口 PE 清但 CCS 置位时读 LineStatus 判
  FS/LS、走低速/全速参数枚举（QEMU 的 usb-kbd/usb-mouse 是双速
  设备、挂 EHCI 协商为 HS，故 QEMU 验收走 HS 路径；FS/LS 与 TT
  字段为真机范围，实现顺手做、验收不依赖）。

验收 harness：`tools/qemu_o139_test.py`（12 项，ich9 EHCI＋UHCI
companions＋usb-kbd/usb-mouse 挂 ehci.0；HMP sendkey 注入键盘，
鼠标先 `info mice` 解析 "QEMU HID Mouse" 序号再 `mouse_set` 后
mouse_move/mouse_button 注入——HMP 当前鼠标默认是 PS/2）。

## 验收结果

- **仪表版 12/12 PASS**：READY/EHCI_OK/ENUM_KBD/ENUM_MOUSE/
  ARM_KBD/ARM_MOUSE/KEY_A/KEY_B/MOUSE_MOVE/MOUSE_BTN/NO_HALT/
  IDLE_QUIET。键盘与鼠标中断均端到端实通（[EHCI-IN] 计数）。
- **干净版 8/12**：清除 [EHCI-IN]/[EHCI-DBG] 临时打印后复跑，
  8 项不依赖打印的项目全过；KEY/MOUSE 四项的测量手段即打印本身，
  按 o138 先例不计（仪表版同构建仅差打印语句，已 12/12）。
- 回归（状态目录 `~/workspace/.scratch-o61/o139-regress-state/`）：
  mousetab 3/3、o87 8/8、p6b6b 12/12、p6b6c 12/12、o138 主跑
  9/12——失败三项即 [VINPUT] 打印依赖项（o138 干净版起即不计），
  串口实证行为全在（三条 [INPUT] 识别行、GHELLO
  SHOWN/STARTED/CLICKED），与 o138 收官口径一致。

## 三个坑（按发生顺序）

1. **验收首跑卡死——bss 不清零**。`int_head` 首次使用不是 0 而是
   加载器残留指针（0x14CB5000，恰为本机 EHCI 数据区地址），旧
   int_link 跟随垃圾指针走到地址 0 自环。定罪靠带步进打印的
   诊断跑＋监视器寄存器/字节锚点。修复：`int_state_init()`＋magic
   cookie（0xE139）显式初始化全部中断状态；int_link 改 int_tail
   尾指针追加、永不遍历链表。**通则：本启动链（SLOTBOOT/UEFI
   LoadImage）不保证 .bss 清零，新增静态状态一律显式初始化。**
   （diag9 第一版变体又栽在同一坑：新加的 int_count 静态变量
   非零起步把帧列表写花——诊断代码同样适用此律。）
2. **第二个 QH 永不被服务——QH 数组步距破坏 32B 对齐**。
   `int_qh[16][12]` 元素 48B，奇数槽地址低 5 位非零
   （slot1 = 0x…730）；EHCI 链接指针低 5 位是类型/T 位，硬件
   （QEMU）按 `addr & ~0x1F` 取 QH，实际取到 0x…720——那是
   slot0 的后半截，被解码成 devaddr=0 的幻影队列，永不匹配
   设备、永不执行。客机侧内存转储一切"正确"（链、QH1 内容逐
   字节对），因为错位发生在硬件取址掩码里。定罪链：内存转储
   （QH1 的 current_qtd 恒 0＝从未被取）→ 帧列表扇出实验（一半
   帧直指 QH1 仍不取，排除横向遍历）→ QEMU trace
   `usb_ehci_qh_fields` 抓到 `QH @ 0x14cb2720` 的乱码字段
   （rl 1, mplen 1227, dev 0）。修复：`int_qh[16][16]`（步距
   64B，每槽 32B 对齐）。qTD 是 32B 整数倍步距，未中招。
   **通则：DMA 结构数组的步距必须是其对齐要求的整数倍。**
3. **epchar 端点位段未掩码（顺手修掉的真 bug）**：
   `((u32)ep << 8)` 中 ep=0x81 的 bit7 落进 bit15（H 位），
   epchar 实测 0x0008A102/0x0004A103 带 H=1。QEMU 周期路径忽略
   H 位故无症状，真机上 H 位是队列头标志、会断链。已改
   `(ep & 0xF) << 8`。

另：NAS 实机记名的"trim.vm 控制台鼠标涂抹"候选——EHCI 路径的
under[] 存/恢复在本步 QEMU 验收中未见异常（鼠标报告经共享入口
与 xHCI 同一扇出），控制器类型未确认前仍按 o140 UHCI 批次
继续观察，不在本步定案。

## 边界与长尾

- FS/LS 设备在 QEMU 的 EHCI 上够不到（端口 reset 后 PED 只对
  HS 置位，FS 靠 TT/companion）——真机范围，与 o140 UHCI 一并
  考虑；EHCI 分裂事务 QEMU 未实现（fetchsitd TODO）。
- 中断 QH 上限 16 台设备；每设备单 qTD 循环重挂，无批量队列。
- [FAULT] vec=0E 风暴（o138 起观察到的既有现象）与本步无关，
  未追。
