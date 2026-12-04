# o183 HTTP 缓存 — 收官报告

**结论：收官。** 内存 HTTP 缓存落地：4 MiB／32 条、LRU 淘汰、max-age／ETag 304 回填；主验收 29/29、硬门禁十五套全绿、20 站静态抽测校正后 A8/B11/C0/未判 1；全轮零 halt 签名、零传输损坏。

- 终版构建：`9fb117e82eeee73a153e01cd3b3fc4ac9fb0167a9fc33dd05c7ac0613cd0e325`（5,734,912 B；o182 终版 5,722,624 B，+12,288 B）
- 基线：o182 终版 `0416d4f53cdca44e6c520c07befb51256a29fbdcb70678cc1803a997926899b1`
- 工作树：`~/workspace/longos-419/fix/longos419/`（仅改 `src/net.c`、`src/net.h`、`src/browser.c`）
- 报告日期：2026-11-11（UTC）

---

## 1. 任务与范围

按 o180 评估稿 §4.3（HTTP 缓存草案）落地，不扩范围：

- 内存缓存 4 MiB／32 条＋max-age／ETag 304 回填；LRU 淘汰。
- 同一 URL 二取命中；过期重取；304 回填一致；no-store 不缓存；POST 不缓存；只缓存 GET、只缓存 200。
- `fetch_binary`（字体／图片／脚本取回）本步不走缓存。
- 落盘缓存 `/CACHE/` 是后一步，本步不做。

分层落点：缓存落在 `net_http_get_cb` 之下、o182 异步状态机之外——同步路径与异步引擎各查一次表（见 §2），页面加载仍走同步路径，fetch/XHR 走异步引擎。

---

## 2. 实现

七补丁，全落盘于 `~/workspace/.scratch-o61/o183/patch*.py`；原文件备份 `net.c.orig`／`net.h.orig`／`browser.c.orig`＋`orig.sha256` 同目录。代码量：`net.c` 2876→3257 行（+381）、`net.h` +1 行、`browser.c` 行数不变（1 行改动）；diff 改动行 net.c 407、net.h 1、browser.c 2。

| 补丁 | 内容 |
|---|---|
| patchA_cache.py | 缓存表＋LRU＋头扫描器。常量 `CACHE_N` 32、`CACHE_BYTES_MAX` 4 MiB、`CACHE_ENTRY_CAP` 256 KiB、`CACHE_URL_CAP` 512；`cache_ent_t`：used／url[512]／etag[64]／lastmod[48]／charset[24]／body／len／expires_tick（0＝须重验证）／no_cache／tick；`cache_ensure` 用 `CACHE_MAGIC` 0x43414348 显式 init（.bss 不清零纪律） |
| patchB_drain.py | `http_drain_t` 增 `rec_etag`／`rec_lastmod`／`rec_maxage`／`rec_no_store`／`rec_no_cache`／`rec_set_cookie`＋`cap_buf`／`cap_len`／`cap_cap`／`cap_over`；仅非 chunked 分支在 sink 成功后捕获 |
| patchC_sync.py | 同步 `net_http_req_cb` 查表：新鲜→sink 直送＋200；过期带验证器→条件头；304 回填；200 入库；kmalloc 体锁外分配、锁内入表、逐出体锁后释放 |
| patchD_async.py | 异步引擎 pump RESOLVE 分支查表——DNS 之后（DNS 不可达的主机不能用缓存条目服务）；新鲜→sink 直送 finish；过期→`r->cond` 条件头＋reval；DRAIN 首见 headers 时 304 回填；finish 时 200 入库；`cap_buf` 每活动记录一份 kmalloc 256 KiB，submit 时分配、失败即 kfree |
| patchE_browser.py | `fetch_binary` 改走 `net_http_get_cb_nc`，字体／图片／脚本不走缓存 |
| patchF_neth.py | `net.h` 声明 `net_http_get_cb_nc` |
| patchG_304refresh.py | 304 回填刷新条目新鲜度／校验子（RFC 9111；同步＋异步两路；否则重验证后条目永不过期失效） |

语义口径（定案，写进代码与验收）：

- 只缓存 GET＋200；只在 `method==GET` 且 `extra_headers` 为空时查／存。
- no-store／no-cache／Set-Cookie 响应不存；Vary 忽略、Expires 不解析（客机无墙钟基准）、chunked 不存、单条 >256 KiB 不存、重定向不存、POST 不存、fetch_binary／HTTPS 不走缓存。
- 表访问一律 `net_rx_lock` 下，堆操作一律锁外（option B 锁纪律：锁永不跨等待持有）。
- 头扫描器：Cache-Control max-age／no-store／no-cache、ETag、Last-Modified、Set-Cookie 标志；与既有 `http_scan_location_to`／`http_scan_charset_to`／`http_scan_set_cookie` 并行复用。
- 新鲜度时钟 `sched_ticks_count()` 单调 tick（10 ms），`expires_tick = now + max_age*100`。

---

## 3. 验收

测试资产：站点 `~/workspace/.scratch-o61/o183-site/server.py`（:18301）：`/res-maxage`（60s／"m1"）、`/res-expire`（2s／"e1"）、`/res-nostore`、`/res-setcookie`（Set-Cookie o183cg=1）、`/res-404`、`/res-big`（300 KiB）、`/res-mid`（200 KiB）、`/capNN`（33 条）、`/page-cache.html`；条件请求答 304；每请求记 REQ count＋cookie；测试页与 `/beacon` 均 no-store（beacon 绝不进缓存，否则二次同结果 beacon 发不出去）；`/ping` 不计数（预检用）。harness `tools/qemu_o183_test.py`：boot1（C1–C10）＋boot2（内存缓存重启即空）；共 29 项检查。C2 等待 4 s（max-age=2 的 2 倍余量）；C8 36 次顺序取回约 72 s，beacon 预算 300 s。

### run1 — RESULT 27/29 PASS

构建 `9fb117e8…`。全部行为均证实，2 项未过皆为 harness 计数口径 bug（非产品）：

1. C1 期望 count==1，实得 2——预检 curl `/res-maxage` 自己占了 1 次。已修：预检改 `/ping`，不计数。
2. C9 期望 count==1，实得 3——C8 逐出了 `/res-maxage`（预检 1＋C1 1＋C9 首取重拉 1），第二 XHR 未再增计数。已修：C9 改增量口径 `pre_c9+1`。

逐项实证（run1）：C1 两体 maxage-ok；C2 四体 expire-ok、count 2（patchG 304 后刷新已证实）；C3 count 2；C4 POST count 2；C5 s1=404_s2=404、count 2；C6 count 2 且第二次请求带 cookie=o183cg=1（缓存与 o181 持久化互不干扰）；C7 二次导航 count 仍 1；C8 cap00=2／cap01=2／cap32=1（真 LRU 顺序）；C9 s1=200_s2=200 两体 ok；C10 big=307200,307200（count 2，未存）、mid=204800,204800（count 1，已存）；boot2 重启后 `/res-maxage` miss、count 3→4（内存缓存，重启即空）。

boot1 串口：`[CACHE] hit` 7、`reval` 1、`304` 1、`miss` 66、`store` 40、`evict` 8、终态 stats `hits=7 miss=66 store=40 evict=8 bytes=0x320BD`；`[STK]` max 0x13ef0（81,904 B，低于 o181 观察值 0x15248）；`[FAULT]` 0、`[NETRX]` 0、halt 签名 0。boot2：`[STK]` max 0x108a0；halt 0。hit 7 与逐项预期逐字吻合（C1 1＋C2 2＋C7 1＋C8 1＋C9 1＋C10 1）；evict 8 与 LRU 推演逐字吻合（C8 逐出 3 旧条＋cap00，cap00／01 重存各逐 1，C9 重存逐 1，C10 mid 存逐 1）。

harness 日志 `~/workspace/.scratch-o61/o183-run1-harness.log`；串口在 `~/workspace/.scratch-o61/o183-run1-state/{boot1,boot2}/serial.log`。

### run2（裁决轮）— RESULT 29/29 PASS

构建 `9fb117e8…`。逐项：C1 count 1（`/ping` 预检生效）；C2 count 2；C3 count 2；C4 POST count 2；C5 s1=404_s2=404 count 2；C6 count 2 且第二次请求带 cookie=o183cg=1；C7 二次导航 count 仍 1；C8 cap00=2／cap01=2／cap32=1；C9 count 1→2（增量 +1，C8 逐出后首取重拉、第二 XHR 命中）；C10 big count 2 ／ mid count 1；boot2 count 2→3（重启后 miss）；B1 STK 0x13ef0、B2 STK 0x108a0；halt 签名 0。

boot1 串口与 run1 逐项同值：`[CACHE] hit` 7、`reval` 1、`304` 1、`miss` 66、`store` 40、`evict` 8、终态 stats `hits=7 miss=66 store=40 evict=8 bytes=0x320BD`；`[FAULT]` 0、`[NETRX]` 0。boot2：`hits=0 miss=2 store=1 evict=0 bytes=9`。

harness 日志 `~/workspace/.scratch-o61/o183-run2-harness.log`；串口在 `~/workspace/.scratch-o61/o183-run2-state/{boot1,boot2}/serial.log`。两轮大盘镜像已清（各剩串口日志，run1-state 1.3M、run2-state 688K）。

---

## 4. 容量边界（C8 LRU）

33 条 `/capNN` 顺序取回（表 32 槽）：cap00=2／cap01=2（首批被逐出后重取）、cap32=1（最后一批常驻）。逐出顺序与 LRU 推演逐字吻合（run1 §3）；evict 计数 8 与推演逐字吻合。单条上限实证：300 KiB（`/res-big`）两次均重取、未存；200 KiB（`/res-mid`）二次命中、已存。

---

## 5. 硬门禁链 15/15 全绿

状态目录 `~/workspace/.scratch-o61/o183-gates-state/`，`run-chain.sh`，`CHAIN_EXTRA_TOOLS="go rustc"`；2026-11-10 14:03 UTC 发车，15:51:30 chain end，`done/` 内 15 个 `.pass`：

| 套 | 结果 |
|---|---|
| o153 | 3/3 |
| o157 | 4/4 |
| o163 | 9/9 |
| o164 | 12/12 |
| o169 | 44/44 |
| o170 | 74/74 |
| o171 | 43/43 |
| o172 | 68/68 |
| o173 | 55/55 |
| o175 | 31/31 |
| o176 | 48/48 |
| o177 | 78/78 |
| o178 | 97/97 |
| o179 | 70/70 |
| o181 persist-basic | 11/11（B2 STK 0x95f8、halt 签名 0） |

中途被运行时重启（VM 换代）打断：o173 进行中被杀（其日志只到 site preflight＋造盘），无残留 QEMU；工具链／dev 库／探针全丢（which 全空、`/tmp/p*bin` 0 个）；工作树与终版构建 `9fb117e8…` 完好。恢复：`recover_o183.sh` 重跑，RECOVERY-ALL-DONE（RC=0，探针 60 个，`/tmp/gotest` 在位）；核验 qemu／clang／ld.lld／musl-gcc／go／rustc＋pkg-config 四库＋OVMF 全过。链按检查点续跑（14:56:22 起 8 套 SKIP，从 o173 起，15:51:30 chain end，CHAIN2_RC=0）。

---

## 6. 20 站静态抽测（本地镜像口径）

`tools/qemu_o173_sites_test.py`，:18093，日志 `~/workspace/.scratch-o61/o183-sites-run.log`，串口 `~/workspace/.scratch-o61/o173-sites-state/serial.log`（305,130 B），约 41.6 分钟，SITES_RC=0。

### 6.1 原始与校正

harness 原始 **A7/B12/C1**，SITES-DONE halt-sentinels []。逐站原始：t01 baidu.com 730,302 B layout=(106950, 208) A；t02 taobao.com 93,007 B A；t03 jd.com 548 B B；t04 bilibili.com 28,587 B B；t05 zhihu.com 46,039 B A；t06 weibo.com 9,486 B B；t07 qq.com 126,610 B A；t08 alipay.com 6,770 B B；t09 12306.cn 1,480 B B；t10 douyin.com 2,397 B B；t11 google.com 222,096 B fdeg=8 B；t12 mail.google.com 1,150,000 B A；t13 github.com 107 B B；t14 youtube.com 966,039 B A；t15 wikipedia.org 122,421 B A；t16 stackoverflow.com 5,624 B B；t17 goofish.com 11,255 B B；t18 aliyun.com 156,172 B layout=(87550, 305) B；t19 sanmina.com bytes=0 layout=None C；t20 oracle.com bytes=541,175 layout=(343400, 799) B。

串口校正后 **A8/B11/C0/未判1**：

| 站 | 原始 | 校正 | 依据（串口原文） |
|---|---|---|---|
| t18 aliyun.com | B | **A** | harness 所印数字（305 盒、parts 0、fdeg／gdeg=None）按分级规则本身就是 A；独立重算（open 分段）亦为 A。harness 打印 B 为分级异常，记档（原因未深挖：与慢布局边界的段归属同族；产品侧字节／布局／降级三项全 clean） |
| t19 sanmina.com | C | **B** | 第 4025 行 `[BROWSE] open http://10.0.2.2:18093/t19/`、第 4026 行 `[CACHE] miss`、CSS s1／s2／s3 均取回、第 4281 行 `[BROWSE] loaded bytes=000841F7`（0x841F7 = 541,175 B）== t19/index.html（541,175 B），布局 (343400, 799)；分级规则下 grid degraded=6（第 4068 行）→ B，非 A（o179 轮 t19 为 A，本轮 gdeg=6 故 B）。C 系 harness 归属错位：布局 343,400 ms 超 150 秒预算 ×2 轮，加载行在段关闭后才到 |
| t20 oracle.com | B | **未判** | 全串口 0 次 t20 open、无 3,920 B 加载行；其 SITE 数字（541,175 B／(343400, 799)）实为 t19 的迟到完成行误归属。t20 从未真正导航 |

校正后 A＝t01、t02、t05、t07、t12、t14、t15、t18（8）；B＝t03、t04、t06、t08、t09、t10、t11、t13、t16、t17、t19（11）；C＝0；未判＝t20（1）。t01 的 A 属实：布局行 `ms=0001A1C6 boxes=000000D0`（106950, 208）串口唯一命中 1 次。

### 6.2 本轮缓存账（串口原文逐项对上）

`[CACHE] stats` 行在每次 store 后打印；终态（t18 存后，第 3721 行）：`hits=0 miss=24 store=15 evict=0 bytes=0xCB457`（832,599 B）。

- **miss 打印 25 条，计数器终值 24**：25 条＝19 次页面取回＋6 次打字丢字误导航重试（t01 的 `http://t01/` ×3、t02 的 `http://.2:18093/t02/` ×3，PS/2 打字丢字致误导航，各含 fetch_url 3 次重试、每次重试都是一次缓存查表；串口第 539–543、609–613 行，`[BROWSE] fetch retry 00000000/1/2` 为证）。最后一次 stats 打印在 t18 存后，t19 的 miss（第 4026 行）在其后，故计数器少 1；非丢计数。逐段 stats 亦逐项吻合（t02 存后 miss=8：t01 的 4 次＋t02 的 4 次；其后每存加 1）。
- **store 15 条**（t02–t11、t13、t15–t18），len 与各站 bytes 逐字同；bytes=832,599 与 15 条 len 之和逐字同。
- **未存 4 站皆超 256 KiB 单条上限**：t01 730,302、t12 1,150,000、t14 966,039、t19 541,175。
- **hit 0**（每 URL 只取一次，无二次取回可命中）；**evict 0**（15 < 32 槽）。

### 6.3 传输完整性

- `http 000` 0 次。
- 19/19 已载页面字节与镜像 `index.html` 逐字同（bytes-differ 0；唯二不符是 t19／t20 的 harness 归属互换，见 §6.1）。
- `[FAULT]` 0、`[NETRX]` 0、halt 签名 0（park-offstack／halting／SFRAME／bad-faddr／cross-idle／cur-mismatch 全 0）。
- `[STK]` tid1 峰值 0x1B170（110,960 B；与 o175 轮 0x1B130 同量级，t12 1.5 MB 页布局路径，非缓存引入）。
- 本轮传输零 Type I 损坏（与 o179 20 站轮同口径：http 000 0、bytes-differ 0）。Type I 本身仍未正式定案关闭（见 §8）。

---

## 7. 栈水位与 halt 扫描

- 验收 run2：boot1 `[STK]` tid1 max 0x13EF0（81,904 B），boot2 0x108A0；均低于 o181 观察值 0x15248（既有属性，o181 §7 已定案）。
- 门禁链：o181 轮 B2 STK 0x95f8；全轮零 halt 签名。
- 20 站：`[STK]` tid1 峰值 0x1B170（见 §6.3）；全轮零 halt 签名。
- o183 代码不增加 JS 求值栈深（缓存查表／捕获均在取回路径），水位与 o181／o182 同量级。

---

## 8. 遗留与记账

- **本步预定记账**（o180 §4.3 草案口径，未做）：Expires 不解析、Vary 忽略、chunked 不存、单条 >256 KiB 不存、重定向响应不存、fetch_binary／HTTPS 不走缓存。
- **install 验证本步未跑**：o183 未改 install／cabnd／font 播种路径（CA＋字体双签播种仍为 o179 终版口径），故未重跑 install 17/17；下一需要播种路径变动的步再跑。
- **Type I 接收路径竞态**（o178hunt 口径 B 未定案）：o179 已落 option B 锁＋头校验方向加固，o179 与 o183 两轮 20 站均零损坏（http 000 0、bytes-differ 0），但 Type I 本身未正式定案关闭；后续项仍含 RX 验 TCP 校验和、流校验和仪表。
- **harness 债**（不阻塞，记档）：20 站 harness nav() 150 秒预算被超大页布局撑爆误报（t19 本轮实证）；20 站 harness 字节归属错位（t01／t19／t20 多轮实证，判读以串口 `[BROWSE]` 原文为准）；t18 本轮分级打印异常（所印数字按规则为 A 却印 B）；PS/2 打字丢字致误导航（t01／t02 各一次，fetch 重试 3 次后由 harness 二次尝试纠正）。
- **环境插曲**：o183 开工时与门禁链中段各一次 VM 换代；均按既定模板恢复（`~/workspace/.scratch-o61/o183/recover_o183.sh`，RECOVERY-ALL-DONE：清华源整行换源 --reinstall 运行库集＋先降 `libzstd1=1.5.5+dfsg2-2build1.1` 再装 dev 库，pkg-config 全过；rebuild-probes PROBES-OK，`/tmp/p*bin` 60 个），凭检查点断点续跑，无裁决损失。
- o181／o182 遗留仍有效：满罐 128 条时每请求 Cookie 头受 512 B 缓冲截断；sessionStorage 未实现；Domain／Expires／Max-Age 只存不强制；单次异步传输引擎耗时（TCG 下一次 localhost 传输约 2 s，主因状态机每拍推进有限）；abort 拆除延迟；`net_async_pump` 与 `net_poll` demux 同类的 `tc_cur` 瞬时误读窗口仍在。

---

## 9. 构建与文件清单

- 终版构建：`9fb117e82eeee73a153e01cd3b3fc4ac9fb0167a9fc33dd05c7ac0613cd0e325`（5,734,912 B）；第一版 `c6a26f3a560647b4bfb778a268eeee601c2d818f2e4c7448cafda5e6464d9c9b`（同尺寸，patchG 前）。
- 本报告：`~/workspace/longos-419/results/o183-report.md`
- 工作笔记：`~/workspace/.scratch-o61/o183/checkpoint.md`
- 补丁与备份：`~/workspace/.scratch-o61/o183/patch*.py`、`net.c.orig`／`net.h.orig`／`browser.c.orig`＋`orig.sha256`
- 恢复脚本：`~/workspace/.scratch-o61/o183/recover_o183.sh`
- 验收日志：`~/workspace/.scratch-o61/o183-run1-harness.log`（RESULT 27/29）、`~/workspace/.scratch-o61/o183-run2-harness.log`（RESULT 29/29）；串口 `~/workspace/.scratch-o61/o183-run1-state/`、`~/workspace/.scratch-o61/o183-run2-state/`
- 门禁链：`~/workspace/.scratch-o61/o183-gates-state/`（`chain.log`，15 个 `.pass`）
- 20 站：`~/workspace/.scratch-o61/o183-sites-run.log`、`~/workspace/.scratch-o61/o173-sites-state/serial.log`
- 测试资产：`~/workspace/.scratch-o61/o183-site/server.py`（:18301）、`tools/qemu_o183_test.py`

---

## 10. 收官裁决

o183 收官：主验收 run2 **29/29 PASS**，硬门禁 **15/15**，20 站校正 **A8/B11/C0/未判1**，全轮零 halt、零传输损坏；终版构建 `9fb117e8…`。下一步按 o180 分步序为 o184 WebSocket ws://（主线派工）。
