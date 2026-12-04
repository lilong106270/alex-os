# o218 网络段收官回归报告

- 日期：2026-11-17 14:54 至 2026-11-18 08:58 CST
- 基线：o217 终版构建 `BOOTX64.EFI` sha256 `683ca847e80ddb78d9e6d3678a64fe7855c5f2b808d9805ed4eb95a74d3af79b`（6,248,960 B）；签名槽 CABND 0x5f1e90 / FONT 0x5f1f10（src/cabnd.h 已同步）
- 检查点：`~/workspace/.scratch-o61/o218/checkpoint.md`；驱动：`~/workspace/.scratch-o61/o218/run-o218.sh`
- 结论：**回归跑完**。主验收 766/784；门禁六套 56/56；20 站 20/20；install 17/17。**段未全 clean**：DRAIN 层产品缺陷两步独立复现（见 §5），hunt 紧随其后；修后重跑 o208 B6、o214 B2（o212 B6、o213 B2、o216 顺带干净重跑）方能段收官。

## 1. 主验收复核（终版构建重跑，o205–o217）

| 步 | 内容 | 原始收官 | 复核 | 失分定案 |
|---|---|---|---|---|
| o205 | TCP 选项＋窗口 | 31/31 | **31/31** | 三轮才满分：轮 1 boot3 halt #40（26/31）；轮 2 唯一失分是 o214 CORS 执法所致（测试页期望过期，测试侧加 ACAO 后轮 3 满分） |
| o206 | TCP 可靠性 | 51/56（合并证据） | **56/56** | 好于原始收官 |
| o207 | 连接池复用 | 65/65 | **65/65** | — |
| o208 | 下载泵＋断点续传 | 68/68 | 65/68 | B6 3 项：**DRAIN 缺陷**（§5） |
| o209 | 压缩 | 68/68 | **68/68** | B5 期望被 o215 设计变更取代（测试侧对调后满分） |
| o210 | HTTP/2 | 62/62 | **62/62** | o211 的 PRIORITY 前缀（测试服务端漏剥离）＋[H2]→[H2M] 改名（测试侧 5 处模式过期），均测试侧修 |
| o211 | 多路复用 | 103/103 | **103/103** | — |
| o212 | TLS 会话恢复＋0-RTT | 49/49 | 43/49 | B6 6 项全是 halt #45 后果；"ticket stored x0"/"0rtt sent x0" 是 harness 打印模式写错（串口实有 3 次 stored、1 次 0rtt sent 0x3A），测试侧已修 |
| o213 | P-384＋OCSP＋HSTS | 42/42 | 39/42 | B2 3 项全是 halt #46 后果；B3/B5a 的错值是 RESULT 记录字符串写错，测试侧已修 |
| o214 | fetch/XHR 现代化 | 72/72 | 71/72 | B2 1 项：**DRAIN 缺陷**（§5，第二例复现） |
| o215 | 流式 body＋Range | 60/60 | **60/60** | — |
| o216 | Cookie＋缓存 | 80/80 | 75/80 | B4 5 项全是 halt #47 后果 |
| o217 | WebSocket 余项 | 28/28 | **28/28** | 驱动曾报 NO-RESULT，定案为驱动/harness 接口错配（harness 只 print 不写 RESULT.txt＋驱动 sed 名字颠倒），非换代、非 harness 崩；已修，RESULT 按日志原文转录 |
| **合计** | | **784** | **766/784** | 满分 8 步；失分 5 步（见上） |

## 2. 门禁六套 56/56

o153 3/3、o157 4/4、o181 11/11、o182 17/17、o163 9/9、o164 12/12，run-chain rc=0，六枚 .pass 全在。

- o163 首轮 2/9（三轮导航均未连上测试服务器，串口快照 md5 全同、止于 DHCP，本身陈旧、无客机侧证据），**重跑 9/9 翻案，定案为偶发**，不立 hunt；快照陈旧记 harness 待修项。

## 3. 20 站全量 20/20（两轮合并）

- r1（t01–t14）：百度 730,302、淘宝 93,007、京东 548、B站 28,587、知乎 46,039、微博 9,486、QQ 126,610、支付宝、12306 1,480、抖音 2,397、谷歌 222,096、Gmail 1,150,000、GitHub 107、YouTube 966,039——全部有字节（百度/B站/知乎/抖音与 o217 样本基线一致）。
- r2 续跑（t15–t20）：维基百科 122,421（A）、Stack Overflow 5,624（B）、闲鱼 11,255（B）、阿里云 156,172（A）、Sanmina 541,175（B）、Oracle 3,920（A），SITES-DONE，halt 哨兵为空。
- 第一轮 20 站在 t07 遇 halt #48（见 §6），t07–t13 全 0 是 halt 后果；重跑 t07 已过（126,610，A）。

## 4. install 17/17

- cabnd 镜像捕获 131,849 B（本世代宿主束，见下）、双签、PASS；font 1,950,544 B。
- 宿主 CA 束逐代 ±1–2 B 漂移（o217 世代 131,849 → o218 期间实测 131,850、131,848、131,849），install 测试硬编码期望须跟当前世代实测值走。本轮终值 131,849（0x20309），已独立核验：直接调 `cabnd.build_bundle()` 得 len 131,849、sha512 `277c1bbe8040…`、121 公共证书＋4 测试证书，与测试实测分毫不差；测试侧 6 处期望 131848/20308→131849/20309，产品构建未动。

## 5. DRAIN 层产品缺陷（未修，hunt 紧随其后，阻塞段收官）

两步独立复现同一 `phase=4` 故障，嫌疑点 `src/net.c` ANET_PHASE_DRAIN 收尾判定 `ok = headers_done && (!has_content_len || chunked || delivered == content_len)`：

- o208 B6：evict 跨源 fetch，服务端响应 198 B 含 ACAO（CORS 已排除），客机 `[ANET] fail phase=4 (DRAIN)`、`[NET] http 200 bytes=377`——delivered=377 ≠ Content-Length 4（多送）。两轮确定性复现。
- o214 B2：跨源 POST，预检 OPTIONS 204 成功、POST 已到服务端；客机 `[ANET] fail tag=00000000 phase=00000004`、`[NET] http 200 bytes=0`，fetch 以通用 Error 拒绝；服务端响应 `Content-Length: 19`，TCP WIN 下沉 332 B 证明字节全到 TCP，但 drain 层 delivered=0（少送）。
- 不同体量（19 B vs 4 B）、相反方向（0 vs 377），drain 层（`http_drain`/`http_consumed` 口径）有真缺陷，疑重复计数/重传段去重问题。修后重跑 o208 B6 与 o214 B2（o212 B6、o213 B2、o216 顺带干净重跑，状态目录先改名 -rN 保存）。

## 6. 同族 halt：新增 #40–#48（9 例，均未定案、不阻塞）

o152 定案族（调度器帧重放损坏；仪表 SFRAME/park-offstack 常驻）。#16 调度器 fault 仍待 hunt，不阻塞。

| 编号 | 出处 | 签名（rip / fa） | 存档 |
|---|---|---|---|
| #40 | o205 boot3 | park-offstack rip 0x332D4A95 fa 0x3FE66300 | results/o218-o205-boot3-serial.log |
| #41 | o210 boot1 | park-offstack rip 0x332D3FA3 fa 0x4547F10 | results/o218-o210-boot1-serial.log |
| #42 | o208 boot6 | SFRAME home-corrupt rip 0x332D3FA3 | results/o218-o208-boot6-serial.log |
| #43 | o210 boot4 | park-offstack rip 0x332D4A95 fa 0x3FE66300 → bad-faddr rip 0x331B7EF2 | results/o218-o210-boot4-serial.log |
| #44 | o212 boot4 | park-offstack rip 0x332D3FA3 fa 0x4547F10 | results/o218-o212-boot4-serial.log |
| #45 | o212 boot6 | B6 6 项失分之后果 | （o212 状态目录） |
| #46 | o213 boot2 | [SFRAME] bad-save | （o213 状态目录） |
| #47 | o216 boot4 | park-offstack me=3 tidx=44 rip 0x332D4A95/0x331B7EF2 fa 0x3FE66300 | results/o218-o216-b4-serial.log |
| #48 | 20 站 t07 | SFRAME home-corrupt rip 0x332D3FA3 | results/o218-sites-halt48-serial.log |

## 7. 本轮测试侧修复（无产品改动）

- o205-site / o208-site：全响应加 `Access-Control-Allow-Origin: *`（o214 CORS 执法后旧测试页期望过期）。
- o209：B5 两项期望对调（o215"解码下载"设计变更取代旧期望）。
- o210-site：HEADERS 分支补 PRIORITY 前缀剥离（照抄 o211-site）；o210 harness 5 处模式 [H2]→[H2M]。
- o212 harness 打印/记录模式 3 处、o213 B5a 记录 1 处（均离线验证真值）。
- o217 harness：补写 RESULT.txt；驱动 sed 名字颠倒已修；o217 RESULT 按日志原文转录。
- install 测试：CA 束期望跟当前世代（131849/0x20309，6 处）。
- 20 站：续跑变体（SITES[14:]，t15–t20），r1 的 t01–t14 证据另存 logs/sites-r1.log。

## 8. 观察项（不阻塞）

- o205 boot3 视频 pause/resume 期间两起 `[JS] EXCEPTION: InternalError: stack overflow`（Symbol.replace→replace→b→pause），MEDAPI 各项仍全过；疑媒体页 pause 处理的 JS 递归问题。
- o163 harness 串口快照陈旧（三轮 md5 全同）——快照路径待修。
- o208 B1 轮次出现单 boot 启动迟滞（串口仅 304 行、无 [BROWSE]，monitor 命令失败 230 次），boot2–6 同台正常；PS/2 sendkey 丢键致 URL 打字错误两起（已知抖动类）。

## 9. 环境：14 次 VM 换代

2026-11-17 07:2x 至 2026-11-18 08:28 共 14 次换代杀断驱动/恢复（最密间隔约 13 分钟；06:11 一次打断恢复首跑）。恢复轮 1–14 均走 recover_o183.sh＋独立核验（which 六项、pkg-config 四库基准、探针 61 枚、OVMF、EFI 哈希、maker 拷库）；第三次换代恢复轮 1 曾假成功（dpkg 锁被系统 replay apt 占着，dev 库全没装上，脚本尾行照印 RECOVERY-ALL-DONE——尾行不是门控，独立核验为准）。断点续跑＋检查点驱动全程生效，无一轮从零重来。

## 10. 下一步

1. **DRAIN hunt**（专项，阻塞段收官）：`src/net.c` ANET_PHASE_DRAIN，`http_drain`/`http_consumed` 口径。
2. 修后重跑：o208 B6、o214 B2（o212 B6、o213 B2、o216 干净重跑并入，状态目录先改名 -rN 保存）。
3. 其后按队列开**多进程沙箱**（先评估再拆步）。
