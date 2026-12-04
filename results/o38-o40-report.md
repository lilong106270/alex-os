# O38–O40 缺口审计 P0 解决报告（2026-10-23）

用户指令（2026-10-23 20:44）：审计四项 P0 中前三项全部解决，第四项（真机首启）等用户有空再说。

## O38 / P0-1 DHCP 客户端 —— 已解决（QEMU 真验）

- `net.c` 新增 DHCP 客户端：开机在后端初始化后运行 DISCOVER→OFFER→REQUEST→ACK（广播 BOOTP、xid 随机、选项 53/50/54/55）。
- 应用 yiaddr、子网掩码（1)、网关（3)、DNS (6)、租约（51)；3 次重试无应答则保留编译期静态地址并打印 `dhcp no answer, keeping static`。
- 时序纪律：net_init 在 APIC 定时器启动之前运行，等待一律用自旋计数轮询 net_poll，不用 tick；输入过滤放行 IP 广播的 UDP（DHCP 应答）。
- 设置中心网络页文案同步更新。
- 验收 `tools/qemu_o38_test.py` **PASS 5/5**：串口实测 `[NET] dhcp ip=10.0.2.15 mask=255.255.255.0 gw=10.0.2.2 dns=10.0.2.3 lease=00015180`（租约 24h），随后 ping 通。

## O39 / P0-2 浏览器接 TLS —— 已解决（QEMU 真验）

- `net.c` 新增 `net_https_get()`：与 `net_http_get` 同契约，走 O33 TLS 客户端；分块传输解码与明文版一致；暴露 `net_https_unpinned()` / `net_https_error()` 给 UI 如实呈现信任状态。
- 踩坑修正：https 层不得预占 `net_busy`——TLS 的原始会话 open 自己获取该锁，预占会让连接以 "tcp" 标签即刻失败（首测实证，已加注记）。
- `browser.c`：`https://` 导航分支、相对链接解析放行 https、起始页新增 HTTPS 测试链接、状态栏区分「certificate verified / unverified, TOFU」、失败页展示 TLS 错误标签。
- 验收 `tools/qemu_o39_test.py` **PASS 7/7**（OpenSSL 夹具：good CA + rogue CA）：先 fetch CA 证书装入 /CA.DER → 浏览器点开 HTTPS 链接 → `[NET] https ok bytes=00000093 unpinned=0`（证书已验）→ 点 rogue 链接 → `[NET] https fail untrusted`。

## O40 / P0-3 Wi-Fi 芯片驱动 —— 驱动已交付（协议层宿主全验；射频层待真机）

选型 Atheros AR5k 系列（5210/5211/5212/5413/5414/5424，无固件 blob)。

- `src/dot11.c/.h` 纯逻辑软 MAC：管理帧构造/解析（探针、信标、开放认证、关联、去关联）、扫描结果汇集与去重、安全分类（开放/WPA-WPA2 by RSN/WPA IE＋隐私位）、连接状态机、ToDS/FromDS 数据帧 LLC/SNAP 封装解封。
- 宿主验收 `tools/test_dot11_host.c` **ALL PASS 13/13**（合成帧驱动：扫描/去重/安全分类/加密网拒绝/认证→关联全序/AID/数据往返/坏帧拒绝）。途中修掉测试宏双重求值的假失败（被测代码本身正确，独立复现证明）。
- `src/ath5k.c` 硬件层：PCI 探测（168C 旧系 ID 表）、BAR0 映射、SREV 读取、MAC 复位与站 ID 编程、RX/TX 描述符环、QCU0 发送、扫描驻留调度（13 信道）、经 `wifi_poll` 轮询排空 RX 并喂给软 MAC；经 `wifi_register_driver` 注册进 O31 框架（scan/results/connect/disconnect 齐全）。
- **诚实边界**：RF/PLL 增益表与 EEPROM 读出无法在无硬件条件下验证，已隔离在 `ath5k_hw_reset()` 的射频段与 MAC 地址来源处并在开机日志明示 `(MAC up; RF tables pending field validation)`；加密网络在软 MAC 层直接拒绝（WPA 恳求者为后续项，不假装能连）。
- QEMU 验收 `tools/qemu_o40_test.py` **PASS 6/6**：无卡环境如实打印 `[ATH5K] no AR5k device`，其余子系统无回归。
- 收尾动作：随 P0-4 真机首启一并验证射频层（信道锁定、真实信标扫描、开放网关联与 DHCP over Wi-Fi)。

## 审计文档状态

`results/system-gap-audit.md` 文末已追加解决注记：P0-1/P0-2 关闭，P0-3 驱动交付待真机验证，P0-4 按用户指示待其有空。
