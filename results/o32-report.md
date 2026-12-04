# O32 在线账户 — 收官报告（2026-10-23）

路线最后一站（O27 内核 6.8 → O28 声音 → O29 USB → O30 蓝牙 → O31 Wi-Fi → O32 在线账户），六站全部收官。

## 交付内容

- **net.c raw TCP 会话 API**：net_tcp_connect / net_tcp_send / net_tcp_read / net_tcp_close，骑在既有单连接 TCP 栈上（net_busy 独占；连接 3 次 SYN 重试；发送等 ACK、未确认重传一次；读为 rdpos 消费语义，>0 字节 / 0 超时或 FIN / -1 RST）。HTTP 路径未动。
- **src/imap.c**：真 IMAP 明文对话（143 端口）：greeting 检查 → LOGIN（user/pass 引号+反斜杠转义）→ SELECT INBOX 采 EXISTS → LOGOUT。失败返回静态标签 resolve/connect/greeting/login/select/timeout。串口证据永不含密码、不打印 LOGIN 行："[IMAP] login ok"、"[IMAP] inbox n=%08X"、"[IMAP] fail <tag>"。
- **src/accounts.c**：账户存 /ACCOUNTS.TXT（key=value，仿 /SYS.CFG）：email/host/port/user/pass。页面懒加载（vfs 打开成功才置闩锁，失败留给 wm_poll 式重试）。保存串口仅 "[ACCT] saved configured=N"。
- **设置页 14「账户」**（侧栏 15 页，窗口加高到 496，老页索引零改动）：未配置显示添加入口；已配置显示邮箱/服务器 host:port/用户三行 + 验证/编辑/清除三按钮 + 上次验证结果行（成功显示收件箱封数、失败显示 (tag)）；底部明示边界。
- **五步表单链（prm kind 2..6)**：邮箱 → 服务器 → 端口（纯数字、空=143、编辑时预填现值）→ 用户名 → 密码（星号掩码、编辑时空提交保留旧密码）。ESC 取消、每步 wm_log "account step"，提交 accounts_set+save。字符集补 '@'（shift+2，特判排在数字分支之前）。

## 验收（双轨）

- **宿主**：tools/test_imap_host.c 10 项 PASS——桩 net_tcp_* 回放脚本化服务器对话：LOGIN 字节格式、SELECT/LOGOUT 行、EXISTS=42 跨多行应答解析、登录拒绝标签、坏 greeting 标签、解析辅助函数。分片口径后来强化为 62B 整段（复现 QEMU 报文模式，见下）。
- **QEMU**：tools/qemu_o32_test.py **17/17 PASS**——宿主机 Python 夹具 IMAP 服务器（10.0.2.2:1143，真协议对话）：
  两次启动：①空账户页 → 五步表单录入（shift+2 敲 @）→ "[ACCT] saved configured=00000001" → 点验证 → "[IMAP] login ok" + "[IMAP] inbox n=0000002A" → 结果行墨迹；②重启后账户仍在 → STORAGE_PASS → POWEROFF。
  截图 results/longos-ui-o32-acctpage.png（账户页显示"上次验证： 成功， 收件箱 42 封"）。
- **全量回归 GREEN，且是本轮唯一一次无需裁定的满绿**：37 套 QEMU 全部 rc=0（persistence/install/power/o2–o32），host 组 rc=0（存储组 + BT/WIFI/IMAP 宿主测试全 PASS），探针 6 场景 rc=0，日志零 ": False"、零 "TEST: FAIL"，尾行 ALL DONE（results/o32-regression.log）。
- 产物：EFI 735,232B；安装镜像已刷新（results/LongOS-6.8-install.img，EFI 735,232B）；全量 diff 31,551 行。

## 验收途中修掉的两个真 bug

1. **IMAP 行读取器跨行扫描 bug**：read_line 入口把扫描起点设为 line_len，默认"缓冲里的字节都已扫过"——但上一行消费后残留的字节只扫到过它自己的换行符，若残留里已含一整行（多行应答同一 TCP 段到达时正是如此），新行会被整段跳过、和下一行拼成一行返回，until_tagged 永远等不到 "a2" 行而超时。宿主测试最初用 17B 滴灌分片，恰好掩盖了它；QEMU 的 25B 整段应答才把它逼出来。修法：每次 read_line 入口从 0 扫描（≤512B，成本可忽略），调用内游标只对本调用内追加的尾部有效。宿主分片口径同步改为 62B 整段防回归。
2. **整行先拷出再消费**：read_line 找到换行后先把整行拷进 cur_line 再移位消费缓冲——否则消费步骤会用残留字节覆写行首，调用方读到的行是错的（宿主测试第一轮就抓到，greeting 检查失败）。
3. 小修：prm 的 '@'（shift+2）原被数字分支抢先匹配，邮箱会被敲成 "lilong2example.com"；特判已前置。QEMU 验收断言 "[IMAP] inbox n=0000002A"——serial_hex32 是大写字母（老教训复现，测试侧改正）。

## 边界（诚实清单）

- **仅明文 IMAP、无 TLS**：Gmail/Outlook 等现代提供商物理上不可达（强制 TLS/OAuth），可达的是自建/局域网明文 IMAP 服务器；页面底部与本报告均明示。
- **密码明文存于本机数据卷**（与开机 PIN 同一威胁模型：日常防窥级，非防取证级）；屏幕掩码显示，绝不进日志/串口。
- 仅"验证连接+读收件箱计数"，不拉取/阅读邮件正文；单账户。
- 表单字符集受 prm 既有集合限制（字母数字 . - _ @ 与空格类），密码含其他符号时无法录入。
- TCP 仍是单连接串行栈：验证期间 net_busy 独占（与浏览器/商店互斥，和既有 HTTP 行为一致）。

## 路线总收官

2026-10-23 用户定的六站路线全部落地，每站双轨或三轨验收+全量回归绿：
O27 内核 6.8 / O28 HDA 声音 / O29 EHCI+xHCI 速率 / O30 蓝牙 HCI 栈 / O31 Wi-Fi 框架 / O32 在线账户（IMAP 真连接）。
