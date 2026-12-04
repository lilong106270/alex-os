# LongOS 4.19 — M1–M5 网络与桌面应用完成报告

日期：2026-10-21（接 L4–L8 之后，用户指令「继续优化，把浏览器，软件商店，终端等等 linux 有的功能全部做进去」）

## 做了什么

### M1 网络驱动与协议栈地基（新文件 net.c/net.h）
- PCI 增加写接口（pci_write16/32），用于使能网卡的 I/O 与总线主控。
- RTL8139 驱动：I/O 端口编程、64KB 接收环（WRAP 模式）、4 个发送描述符轮转、纯轮询收包（中断屏蔽）。缺网卡时不影响启动（官方验收环境无网卡，`net_init` 软失败）。
- 以太网/ARP（8 条缓存＋请求重答）/IPv4/ICMP 回显。内核 shell 新命令：`net`、`ping <ip>`、`dns [ip]`。
- 探针实测（QEMU user-net）：驱动初始化、网关 ARP、ping 网关 4/4 回复（rtt 2 ticks）。子网外目标走网关 MAC 的选路已验证。

### M2 UDP/DNS/TCP/HTTP
- UDP 单交换模型（DNS 查询用）、DNS A 记录解析（支持压缩指针）、单连接 TCP 客户端（握手、按序接收、重传重叠合并、FIN 三种形态、关闭后残段回 RST 掐重传风暴）。
- `net_http_get(url, out, cap)`：HTTP/1.0 GET、状态行解析、正文提取，上限 16KB。
- syscall 45（http_get）供用户态调用；ush 新增内置 `fetch <url> <file>`。
- 途中修掉的真 bug：①ip_checksum 把 u16 数组元素当字节拼——所有 IP 包校验和全错、被对端静默丢弃（ARP 因无 IP 校验和而独活，是定位关键）；②URL 端口解析把初值 80 也乘进累加（80→808123）；③IP 层误用以太网帧长（含最小帧填充）算 TCP 载荷——每个裸 ACK 让 rcv_nxt 漂移 6 字节，FIN 序号永远对不上、服务器无限重传 FIN 淹没接收环；改用 IP 总长字段后全清；④接收环失步时旧代码把 rx_off 重置为 0 造成无限重播，改为只前进＋单次轮询上限。
- 环境限制（如实）：本沙箱在宿主机层面封 UDP、重置 TCP/53，guest 侧 DNS 没有可用传输通道（已从宿主机直接验证）。DNS 解析器代码完整（查询构造＋响应解析），探针用 IP 直连断言；真实网络下 `fetch http://域名/` 可用。

### M3 浏览器（新文件 browser.c，WM 内置应用）
- 窗口：后退/前进/刷新按钮＋地址栏（点击全选编辑、Enter 导航、Esc 取消）＋状态栏。
- HTML 子集渲染：标题（进窗口标题栏）、h1–h6、p/div/li/tr/br/hr、b、img 占位、script/style 跳过、常用实体；自动换行、段落空行、链接段落着色＋下划线、相对 URL 解析、10 条历史、PageUp/PageDown/方向键滚动、整行单链接的宽容命中。
- 输入路由：input_dev 在内核焦点时先问 WM 截获（wm_capture_key），应用消费按键后统一重绘。
- 探针实测：起始页→点链接打开局域网测试站首页→相对链接跳第二页→后退→地址栏直达，全过，截屏存证。

### M4 软件商店（新文件 store.c，WM 内置应用）
- 目录：`NAME|标题|描述|URL` 行格式，HTTP 拉取，失败回落本地 /CATALOG.TXT；Refresh 按钮。
- 安装：下载 ELF→魔数校验→（新文件先 create，再写——fat32_write_file 只写已存在条目）→/NAME.ELF；已装检测走 fs_path_info，按钮变 Run。
- 运行：process_spawn_detached 分离启动，shell_poll 里 process_reap_detached 回收，进程槽不漏。
- 示例应用 user/clock.c：商店安装的 GUI 时钟（RTC 时间、每秒刷新、关窗即退）。
- 探针实测：目录 2 应用→安装 CLOCK（2256 字节）→运行出时钟窗口（截屏显示真实时间）→关窗回收→内核健康，全过。

### M5 终端与编辑器
- 终端：user tty 从「画满回卷、内容全丢」改为 200 行回滚网格＋视图滚动（面板右上角/右下角 ^/v 按钮），新输出自动回底；网格使 tty 内容能在窗口移开后由 render_all 恢复（顺带消掉一个 G 期已知边界）。串口镜像保持不变。
- 编辑器（新文件 editor.c，WM 内置应用）：打开任意文件（路径栏可改、Enter 载入），点击定位光标，插入/退格/删除/方向键/Home/End/PgUp/PgDn，F2 或 Save 按钮保存（缺文件先建），修改标记，状态栏。shell 命令 `edit [文件]`。
- 探针实测：ush 里造 25 行文件→cat 刷屏→点 ^ 回滚看到早期行（像素对比：上滚后画面变、回滚到底与原画面逐像素一致）→编辑器打开该文件、首字插入 Z、F2 保存→ush 回读得 "Zfirst-line"，全过。

## 总验收（最终构建）
- 官方两段式 NVMe 持久化：PASS。
- 宿主机套件：4/4 PASS。
- 探针 19 个场景全绿：ring3、fault、spawn、user、ush、battery、mouse、gui（WM 10/10）、bigwrite、keytest、lsbin、linux（18 项）、guiapp、net、fetch、browser、store、term。
- 说明：linux 场景在总门里曾出现两项假红——ush 的 `[tid N]` 提示与子进程输出字符级交错，探针把 tid 解析成空敲了 `kill ?`；改用 spin 自带完整 pid 行提取后单独重跑全绿。并发进程的 tty 输出交错本身是真实存在的现象（无行级锁），记录在此。
- 截屏：results/browser-start.png、browser-page.png、store-clock.png、editor.png、terminal-scrollback.png。
- 全量 diff 已刷新：64 个文件、5554 行（results/longos419-full.diff）。

## 已知边界（如实）
- 网络：单连接 TCP、无 TLS（HTTPS 不可用）、HTTP 正文上限 16KB、无分块传输解码；DNS 在本沙箱无传输通道（见 M2）；ICMP 外网受沙箱宿主机禁 raw ICMP 影响（网关可达已验）。
- 浏览器：HTML 子集（无 CSS/JS/图片解码、无表格布局算法），标题/链接以行为粒度命中，多链接同段落时按列范围区分。
- 商店：目录为明文 HTTP，安装包上限 16KB（当前全部用户程序都在此限内），无签名校验——目录源需可信。
- 终端：回滚 200 行；滚动靠面板按钮（无滚轮绑定）；tty 仍是固定面板而非可拖动窗口（窗口化需要把 tty 表面与 WM 窗口生命周期全面接线，单独立项）。
- 编辑器：文件上限 8KB、无撤销/查找、长行横向滚动为整窗统一偏移。
- 既有边界不变：线程 8/进程 5、vfs 暂存 16KB、kill 漏内核栈等（见 L4–L8 报告）。
