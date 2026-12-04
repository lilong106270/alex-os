# usb_diag 屏幕直写门控修复（2026-11-08，插队·用户亲自盯）

## 案情

demo-p10 截屏左列的 "KEY OK / MOUSE OK" 刷字来自 `src/usb_diag.c` 的
`usb_diag()`：除串口外，它还用 `console_text(30, y, "阶段名 OK", …)`
直写帧缓冲——x=30、y 自 170 起每行 +15、写满绕回 170 叠写、永不擦除、
绕过 WM。调用点在 `usb_input.c`（每个 USB 键/鼠事件一行）与各 USB
枚举路径；桌面会话期间 USB 输入一直活着，所以演示（USB 键鼠脚本
驱动）刷满左列。这不是 P9 已关的 d36 盖板（`D36_OVERLAY=0` 仍关着，
本步未动）。

## 改动（仅 `src/usb_diag.c`）

- 新增 `#define USB_DIAG_OVERLAY 0`，与 `usb36_diag.c` 的
  `D36_OVERLAY` 同款发布门控：门控关时 `usb_diag()` 的屏幕段
  （拼串＋`console_text(30,y,…)`＋y 游标推进）整段静默，
  `usb_diag_init()` 的 y 复位一并门控。
- **串口输出逐字未动**：`[USB <阶段>] OK/FAIL code=… value=0x…` 的
  全部 serial 调用与 `usb_diag_text()` 原样保留。改 1 即可复活
  屏幕输出供 USB 调试。
- 调用方（`usb_input.c`、`xhci_usb.c`、`kernel.c` 等）一律未动，
  符号不变。

## console_text 全树调用方逐个判定（查第三个直写口）

| 文件 | 判定 | 依据 |
|---|---|---|
| `console.c` | 本体定义 | console_text 实现处 |
| `usb36_diag.c` | 诊断盖板，**已门控** | `D36_OVERLAY 0`，函数体首行 return |
| `usb_diag.c` | 诊断直写，**本步门控** | 见上 |
| `kernel.c` | 正常开机画面，不动 | 桌面/WM 接管前的 boot 横幅与 READY 行（x=30,y=30..135）；`usb_diag_init()` 的 BOOT 行在随后的 `console_clear` 前写、被清掉，真正残留的只有桌面期 KEY/MOUSE 行 |
| `store.c` / `editor.c` / `ai.c` / `desktop.c` / `browser.c` 的 `txt()` | 正常 UI，不动 | 各应用窗口内容绘制 |
| `shell.c` `put()`/命令回显 | 正常 UI，不动 | 壳/终端窗口的命令行绘制 |
| `process.c` tty 面板 (tty_draw_row) | 正常 UI，不动 | 带 scrollback 的用户 tty 渲染，先 fill 背景、受可见性开关控制 |
| `process.c` GUI 文本 syscall (case 42) | 正常 UI，不动 | 经 WM 窗口几何＋可见性校验后绘制，是 LX GUI 的正路 |
| `process.c` fault 横幅 | 故障告示，保留不动 | "KERNEL FAULT - HALTED" 红字，写完即停机，是给用户的最终告示、非运行期刷字 |

结论：无门控的运行期诊断直写只有 usb_diag 一处，已处理；无待裁项。

## 验收（tools/qemu_usbdiag_test.py，GOP-only rig，RESULT 13/13 PASS）

- 流程：开机 → `info mice` 选 **#4 QEMU HID Mouse**（mouse_set）→
  USB 鼠标点击解锁 → USB 键盘打 `gui browser` 开浏览器 → 地址栏
  打字＋10 次退格 → USB 鼠标多点移动＋3 次点击 → screendump。
- 串口保留实证：`[USB …]` 共 **143 行**，其中
  `[USB BOOT] OK` 1、`[USB KEY] OK` **86**、`[USB MOUSE] OK` **55**
  ——诊断信息一条没少，只是从此只走串口。
- 截帧判定法：解析 screendump PPM（1280×800），对 usb_diag 曾用的
  两个精确颜色逐像素计数——绿 `(0xAA,0xFF,0x00)`：左带（x<420）
  **0**、全帧 **0**；红 `(0xFF,0x40,0x40)`：全帧 **0**。截图目检
  （results/usb-diag-gate-leftband.png）：左列只有顶栏与终端/
  浏览器窗口本体，零 "OK" 字样。
- 健康：零 FAULT/SFRAME/park-offstack/halting，`[SWIN]` 正常。
- 证据：`results/usb-diag-gate-screen.png`（全帧）、
  `results/usb-diag-gate-leftband.png`（左带裁切）、
  `results/usb-diag-gate-serial.log`（同场串口）；harness 日志
  `.scratch-o61/usbdiag-run1.log`。

## 构建

- 新构建 sha256：`3b06b51a5a255579802e9a3f1c4b0db64a2b5fccac0b04621fd73dfc2c9e29ff`（5,473,280 B）
- 中间基线（o172 在途）：`ebc8fbee…`（5,473,792 B，小 512 B 与屏幕段编译消失相符）
- 差异范围：仅 `src/usb_diag.c`（外加新增验收脚本
  `tools/qemu_usbdiag_test.py`）；**browser.c / jsdom.c 未动**，
  o172 续跑时其终版自然带上本修复。
