# Alex OS 实机批诊断方案（Chromebook 3 / Celes）

拟制：2026-11-23。样本机：Samsung Chromebook 3（Celes，MrChromebox-4.19 固件，Celeron N3050，2GB RAM，焊死 eMMC 无 SATA）。
基线：2026-11-12 用户实测四项缺陷——①eMMC 枚举 0 盘（`sdtest` FAIL、install 无盘）②真机鼠标/触控板不可用 ③键盘串字（字符替换、停顿后首行打歪）④Wi-Fi 8086:095A 无驱动。窗口管理三项（z 序自刷、焦点串、无命令关窗）已在 QEMU 侧修完（窗口管理批 37/37＋N8 的 `gui close`），本轮只在真机复核。

## 0. 本轮镜像

| 项 | 值 |
|---|---|
| 镜像 | `AlexOS-6.9-REALHW-install.img`（469,762,048 B）＋`.img.gz`（10,202,746 B） |
| img sha256 | `4b0fe919fa0c7acd64ebe2e802de91b628f2b2042b63c69cfb06f795a17f356d` |
| img.gz sha256 | `2d981783f36ee64018d0423400d03b781acbf65f68739fb05f0a64ca8fc57f36` |
| 内核基线 | 窗口管理批定版 EFI `69d910aa…`（FEATURE_BITS=31） |
| 出厂验证 | o177 install 套件 **17/17 PASS**（签名/播种/装好盘独立启动全过） |
| 镜像内 EFI 核验 | 从镜像 ESP 提取 `/EFI/ALEX/KA.EFI`（8,072,817 B＝PE＋CA bundle 131,849＋字体 1,950,544＋ALEXSEED 尾缀 24 B）：PE 段与定版逐字节比对，差异仅在 CABND/FONT 两签名槽内（盘构建签名步写入的 Ed25519 签名，与 P11 包同口径），其余逐字一致 |

## 1. 证据采集总则（先说清边界）

这台机没有用户可用的串口：内核的 `[HW]` 全量转储与 `[SDHCI]` 失败行**只走串口**，屏幕上看不到。本轮屏幕侧能拿到的证据命令如下，足够定性四项中的大部分；定不到的层级在各项判定树里如实标注，不猜。

| 命令 | 屏幕回显 | 用途 |
|---|---|---|
| `hwinfo` | 一行 `hwinfo: full inventory on serial, pci=N` | PCI 设备总数 N（与预期台数比对，判枚举完整性） |
| `pci` | 前 16 台设备的 bdf 列表 | 枚举清单（只有 bdf、无厂商号） |
| `install` | 盘列表（或无盘） | eMMC/块设备枚举的直接证据 |
| `sdtest` | `SD card test: PASS/FAIL` | SDHCI 块设备读写裁决 |
| `wifi` | `Wi-Fi: unsupported Intel 8086:095A`（预期式样） | Wi-Fi 枚举＋自报型号 |
| `net` | `net: no NIC found`（预期） | 无网卡驱动的旁证 |

拍照要求：每条命令回车后拍一张，画面里要包含敲入的命令原文与回显。键盘打错时**不要退格修正**，直接回车——错行本身就是证据（见 §4）。

串口侧完整口径（若日后能取串口再用，本轮不依赖）：`[HW] storage sdhci present <bdf> 8086:<dev> spec=<x.x> raw=<reg>` 或 `absent`；`[HW] disk …` 有无；`[HW] storage controllers=N disks=M`；`[SDHCI]` 的失败点（BAR0/caps/no card inserted/clock/3.3V/card init (post-id)）。

## 2. ① eMMC（SDHCI 初始化）

**采集**（进桌面后、内核 shell 里依次敲）：`install` → `sdtest` → `hwinfo` → `pci`，各拍一张。

**判定树**：

- `install` 列出盘（哪怕只有 U 盘一条）→ 块层枚举活着；若列表里有约 29/58 GB 的盘（Celes eMMC 容量级）→ eMMC 已通，本项直接转复核：跑 `storagetest` 看 PASS/FAIL。
- `install` 无盘 ＋ `sdtest` FAIL → 与 2026-11-12 定案同型：SDHCI 初始化失败、块设备未注册。屏幕侧到此为止；细分要靠串口 `[SDHCI]` 失败行：
- `[HW] storage sdhci absent` → 控制器不在 PCI 枚举里（固件/枚举层问题，查 MrChromebox 是否把 eMMC 控制器关了、或枚举总线范围）。
- `present` 但无 `[HW] disk` ＋ `[SDHCI] FAIL no card inserted` → 控制器在、卡检测误判（焊死 eMMC 的 CD 信号口径，驱动需按常驻卡处理）。
- `FAIL clock` / `no 3.3V in caps` / `FAIL card init (post-id)` → 分别对应时钟、电容能力位、CMD1 SEND_OP_COND 初始化路径（sdhci.c 已有 eMMC 专用 CMD1 路，但从未在真机验过，Braswell 的 caps/时序差异是头号嫌疑）。
- `present` 且有 `[HW] disk` 但 `install` 不列 → 块层与安装器之间的问题（与初始化无关，另立）。
- `sdtest` PASS 但 `install` 无盘 → sdtest 只挑带 ALEXSD42 魔数的块设备验读写，PASS 说明某块设备通；此时看 `install` 列表原文再判。

**本轮预期**：大概率仍是「无盘＋FAIL」（本镜像未含 eMMC 修复，hwinfo 步只加了检测）。本项本轮目标是**把失败钉在判定树的哪一格**：屏幕证据先确认同型复现；若主线需要更深一格，下一构建给 `hwinfo` 加屏幕/落盘镜像后复跑（见 §6 建议）。

## 3. ② 鼠标 / 触控板

已知定性（QEMU 侧）：光标唯一驱动是 PS/2；USB HID 鼠标事件进内核队列、在 shell/GUI 泵里有消费；该机旧记录为 8042 双通道皆无字节。Celes 触控板大概率是 I2C HID 设备，树内无 I2C HID 驱动。

**采集**（按顺序，每步拍/记结果）：
1. 开机进桌面后，先用触控板划动手指约 5 秒——光标动不动？
2. 插一只普通 USB 鼠标，划动约 5 秒——光标动不动？点击桌面图标有无反应？
3. 拔鼠标，插一个普通 USB 键盘，敲 `date` 回车——能打出字、能执行吗？（对照组：判 USB HID 栈整体死活）

**判定树**：
- USB 鼠标能动、触控板不能 → USB HID 栈与鼠标消费路径都通；触控板单独缺驱动（I2C HID 方向立项，与 PS/2 无关）。
- USB 鼠标不能动、USB 键盘能打 → USB 枚举/键盘路通，问题在鼠标报告路径（HID 报告描述符解析或鼠标消费）——带回主线按 o115 清单查。
- USB 键鼠都不能、内置键盘能打 → xHCI 枚举或 USB HID 整体未起（Celes 是 xHCI-only 机型，查 xHCI 初始化与 HID 枚举）。
- 触控板能动 → 与旧记录矛盾（8042 第二通道活了或固件口径变了），如实记录，旧定性作废重查。

## 4. ③ 键盘串字

已知样本：`ls` 被打成 `is`（l→i 字符替换）；`install`/`sdtest` 停顿后第一次敲必歪、重敲即好。本轮要把「替换规律」采全。

**复现协议**（内核 shell 里逐行敲，每行回车前拍照；打错不退格、直接回车）：
1. 慢打（一秒一键）：`abcdefghijklmnopqrstuvwxyz`
2. 慢打：`0123456789`
3. 正常速度连打：`the quick brown fox jumps over the lazy dog`
4. 停手等 10 秒，再打：`install`（停顿后首行样本）
5. 紧接着再打一行：`date`（对照：非首行是否正常）

**记录法**：每行记「期望串 vs 屏上实际串」，逐字标出差异属于哪类：替换（X→Y）、吞字（少一个）、多字（多一个）、重复。

**判定树**：
- 替换是固定映射（如 l 恒→i）→ 扫描码表/集合翻译错位，按映射表定位错位键区。
- 只在停顿后首行集中出错、后续行正常 → 轮询节奏/FIFO 残留（shell 线程泊住期间字节积压或首字节被误读），与 F3 已修的「shell 线程轮询 keyboard_irq」机理同线查。
- 随机替换/吞字、无规律 → 时序采样问题（EC 8042 仿真节奏与轮询间隔），需按实际错样再定仪表方案。

## 5. ④ Wi-Fi 8086:095A

本轮**只取证、不修**：Intel 7265 级无线驱动是独立大项，本批先把型号与枚举钉死。

**采集**：`wifi` → `net` → `hwinfo`，各拍一张。

**判定树**：
- `wifi` 回 `Wi-Fi: unsupported Intel 8086:095A` → 枚举与自报都通，缺的只是驱动本体（现状定案，与 2026-11-12 一致）。
- `wifi` 回无设备/其他型号 → 枚举层有变，先按实际回显重判（注意 Celes 也有机型配 7260/3165，以屏上型号为准）。
- `net` 回 `net: no NIC found` 为预期旁证（有线无线均无驱动时如此）。

## 6. 复核项（窗口管理批，QEMU 已修、真机确认）

1. `gui system` 开监视器 → 再 `gui settings`：设置窗口内容应完整、不再被监视器文字整块覆盖（z 序自刷已修）。
2. `gui term` 开一个窗口 shell，在里面敲 `ls`；再点回下面的内核 shell 敲 `date`：两处输出应各归各的窗口、不再双份同出（焦点串已修）。
3. `gui close settings`（或对任一开着的应用）：窗口应被命令关掉（N8 已落地，真机复核）。
4. 每项拍一张。

**给主线的建议**（不在本批范围，仅登记）：`hwinfo` 全量转储只走串口是真机取证的硬伤；下一构建可给 `hwinfo` 加一个屏幕分页或写文件到 U 盘数据卷的出口，实机批后续轮次即可直接拿 `[HW] storage sdhci` 行与 `[SDHCI]` 失败点，不必再靠屏幕子集推断。

## 7. 用户操作清单（照着做就行）

> 全程约 30 分钟。标「本人」的步骤只能你亲手做。

1. 电脑下载 `AlexOS-6.9-REALHW-install.img.gz`，解压得到 `.img`。
2. 用 balenaEtcher（或 Rufus）把 `.img` 写入一只 U 盘。注意：U 盘会被清空。
3. Chromebook 3 关机，插上 U 盘，开机时按 `Esc`，在启动菜单里选 U 盘启动（这台机 2026-11-12 已用同法跑过 P11 包，固件不用再动）。
4. 等桌面出现。先别碰触控板，按 §3 第 1 步划动触控板 5 秒，记下光标动没动。
5. 按 §3 第 2、3 步依次试 USB 鼠标、USB 键盘（有线即可），记下结果。
6. 在下面黑色 shell 区依次敲并拍照：`install`、`sdtest`、`hwinfo`、`pci`、`wifi`、`net`。命令打错不要退格，直接回车再重敲一遍即可。
7. 按 §4 敲 5 行测试串，每行回车前拍照。
8. 按 §6 做 3 个复核动作，各拍一张。
9. 把全部照片发回聊天，另用文字补三句：触控板动没动、USB 鼠标动没动、USB 键盘能不能打字。
10. 注意：本轮**不要**在 `install` 里选盘确认安装（只看它列不列盘）；看完直接长按电源关机、拔 U 盘即可，机器原系统不受影响。
