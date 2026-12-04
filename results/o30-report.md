# O30 报告 — 蓝牙（USB HCI 栈 + 设置蓝牙页）

日期：2026-10-23。版本保持 6.8。EFI 716,800 字节。
设计稿：drafts/bt-notes.md。

## 环境实锤（决定验证形态）

**QEMU 在 7.0 移除了整个蓝牙子系统**；本机 QEMU 8.2.2 无
`usb-bt-dongle` 或任何蓝牙设备模型（`-device help` 实查，仅有无关的
IPMI BT）。因此 HCI 传输无法在虚拟机里对真实控制器验证。本轮采用
双轨验证（协议逻辑宿主实测 + QEMU 验页面与诚实状态），边界见末尾。

## 交付内容

**HCI 栈（新 `src/bt.c` / `src/bt.h`，build.py 已加）**
骑现有 xHCI 协议栈：枚举循环在 MSC 之后调用 `bt_attach()`，认领
E0/01/01（Wireless/RF/Bluetooth）设备；从配置描述符解析事件端点。
- 命令通道：EP0 类控制传输（bmRequestType 0x20）发 HCI 命令包；
- 事件通道：xhci_hid3 新增通用中断-IN 端点支持
  （`xhci_hid3_add_interrupt/arm/status`，事件回调新增 bt_evt 分支，
  TRB 长度与端点 MPS 解耦——事件可达 256B 而端点 MPS 仅 16）；
- 初始化序列：HCI_Reset → Read_BD_ADDR → Read_Local_Version →
  Set_Event_Mask（Linux 同款掩码），串口打印
  "[BT] dongle ok addr=.. hci=.."；
- 扫描：HCI_Inquiry（GIAC，3×1.28s）异步事件驱动——Inquiry Result
  （含 RSSI 变体）解析地址/CoD 并去重（上限 8 台），Inquiry Complete
  收尾；bt_poll() 由 desktop_tick 驱动。
对外 API：bt_present / bt_addr_str / bt_hci_version / bt_scanning /
bt_start_inquiry / bt_dev_count / bt_dev_str / bt_summary。

**设置蓝牙页（索引 12，追加式）**
侧栏扩到 13 页；窗口高 400→432、侧栏命中界 358→390——所有旧页的
坐标与索引不变（老测试零改动）。页面：无适配器时如实显示
"未检测到适配器 No adapter found"；有适配器时显示地址＋HCI 版本、
扫描按钮、设备列表（地址＋CoD），扫描状态经 desktop_tick 实时重绘。

## 验收（双轨）

**宿主协议测试 `tools/test_bt_host.c` — PASS（10 项）**：以模拟控制器
对接 bt.c 的真实代码（控制传输桩捕获命令字节并回放标准 HCI 事件）：
attach/present、BD_ADDR 线序→冒号格式（52:54:00:12:34:56）、HCI 版本、
Inquiry 命令字节（LAP 338B9E）、三台设备解析、重复结果去重、
CoD 格式化、扫描完成状态回收，全过。

**QEMU 验收 `tools/qemu_o30_test.py` — 6/6 PASS**：BOOT、设置打开、
页 12 切换（"settings page 12"）、无适配器文案墨迹、storagetest、
ACPI 关机。截图 results/longos-ui-o30-btpage.png（蓝牙页＋13 项侧栏）。

**全量回归 GREEN**（results/o30-regression.log）：主体 32 套 rc=0 后
运行时重启换 VM 打断（工具链丢失）；重装后尾段补跑 o29/o30/host/
探针 6 场景全 rc=0，裁定附记在日志内。

## 如实边界

- **HCI over USB 未在真实/模拟控制器上跑过**：协议逻辑经宿主实测
  （模拟端严格按 HCI 事件格式回放），USB 中断传输与真 dongle 的互操作
  待真机或 USB 直通环境验证。
- 仅 BR/EDR 发现（inquiry）：无配对/绑定、无 ACL 连接、无远程名字
  读取（列表显示地址＋设备类别）、无 LE。
- 只认领第一台 E0/01/01 设备；热插拔不处理。
- 树内另有 src/wifi.c/h（O31 子系统核心，未接入构建）。

## 产物

- 源码：src/bt.c、bt.h；xhci_hid3.{c,h} 中断端点支持；xhci_hid3.c
  枚举挂接；desktop.c 蓝牙页＋窗口加高；build.py。
- 测试：tools/test_bt_host.c（宿主）、tools/qemu_o30_test.py（6 项）；
  回归脚本 regress_o30.sh；日志 results/o30-regression.log。
- 镜像：results/LongOS-6.8-install.img 已刷新（EFI 716,800B）；
  全量 diff 30,262 行（313 文件条目）；截图
  results/longos-ui-o30-btpage.png。
