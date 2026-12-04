# O31 报告 — Wi-Fi 子系统框架（状态机 + PCI 识别 + 设置页）

日期：2026-10-23。版本保持 6.8。EFI 722,432 字节。
设计稿：drafts/wifi-notes.md。

## 交付内容

**子系统（新 `src/wifi.c` / `src/wifi.h`，build.py 已加）**
- 状态机：ABSENT / UNSUPPORTED / OFF / IDLE / SCANNING / CONNECTING /
  CONNECTED。驱动以 `wifi_driver_t`（scan/results/connect/disconnect
  函数表）注册接入；扫描生命周期、结果缓存（16 条）、连接门控都由
  子系统统一管理，不是空壳。
- 开机 PCI 检测（kernel.c 在 hda_init 后调 wifi_init）：遍历总线
  （含多功能设备的 fn 1..7），认 02/80 与 02/8D 类码＋已知无线厂商
  （Intel/Broadcom/Qualcomm/Atheros/Realtek/MediaTek/Ralink）——认出
  芯片即进 UNSUPPORTED 并串口打印厂商与 vendor:device；没有则打印
  "[WIFI] state=absent"。无驱动时 scan/connect 一律返回不可用，
  **不伪造任何 AP 或信号**。
- 接入点：shell 命令 `wifi`（打印 wifi_summary）；系统监视器在 USB 行
  下新增 Wi-Fi 行（窗口高 288→308）；desktop_tick 驱动 wifi_poll 并在
  Wi-Fi 页上实时重绘。

**设置 Wi-Fi 页（索引 13，追加式）**
侧栏扩到 14 页；窗口高 432→464、侧栏命中界 390→422，旧页坐标不变。
页面按状态如实渲染：ABSENT 显示"未检测到无线网卡"；UNSUPPORTED 显示
厂商与 "vendor:device (no driver)"；有驱动时显示状态、扫描按钮与
网络列表（SSID/信道/信号/加密）。扫描按钮在无驱动时点击记录
"wifi scan unavailable"，不产生假结果。

## 验收（双轨）

**宿主状态机测试 `tools/test_wifi_host.c` — PASS（14 项）**：无驱动时
scan/results/connect 全部如实不可用、summary="Wi-Fi: absent"；
注册模拟驱动后 IDLE→SCANNING→结果缓存（2 条，SSID/信道/RSSI 解析）
→CONNECTING 门控，全过。（wifi_init 的 PCI 探测含端口 I/O，宿主不测，
由 QEMU 覆盖 ABSENT 路径。）

**QEMU 验收 `tools/qemu_o31_test.py` — 9/9 PASS**：BOOT、串口
"[WIFI] state=absent"、设置页 13 切换、无卡文案墨迹、扫描点击、
监视器 Wi-Fi 行墨迹、storagetest、ACPI 关机。截图
results/longos-ui-o31-sysmon.png（"Wi-Fi: absent" 行与 USB 行同框）、
results/longos-ui-o31-wifipage.png。

**全量回归 GREEN**（results/o31-regression.log）：主体 25 套 rc=0 后
运行时重启换 VM 打断（o22 处）；重装工具链后尾段 o22–o31＋host＋
探针 6 场景补跑全 rc=0、零 FAIL 行，裁定附记在日志内。

## 踩坑记录

wifi.c 初版 PCI 读函数把端口 0xCF8 直接写进 "Nd" 约束的内联汇编，
clang 为其选了立即数形式导致 imm8 溢出、汇编报错；改为与 hda.c 相同
的经变量传端口的 outl/inl 辅助函数后通过。

## 如实边界

- **没有芯片驱动**：不发送/接收任何 802.11 帧。QEMU 本身也没有任何
  Wi-Fi 设备模型，UNSUPPORTED 分支只能靠代码审查＋厂商表保证（真机
  插卡时才会走到）。
- 未来真驱动的选型（固件加载方式）未定：Intel/博通/Realtek 主流芯片
  均需固件 blob，是独立工程，待用户选硬件/真机阶段再立项。
- 框架的 scan/connect API 已由模拟驱动在宿主验证为真实代码路径。

## 产物

- 源码：src/wifi.c、wifi.h；kernel.c/shell.c/desktop.c/build.py 接入。
- 测试：tools/test_wifi_host.c、tools/qemu_o31_test.py；回归脚本
  regress_o31.sh；日志 results/o31-regression.log。
- 镜像：results/LongOS-6.8-install.img 已刷新（EFI 722,432B）；全量
  diff 30,653 行（316 文件条目）；截图两张（见上）。
