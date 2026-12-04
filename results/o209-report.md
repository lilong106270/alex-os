# o209 HTTP 压缩 — 收官报告

**结论**：收官。主验收 run2 **68/68 PASS**，install 流程验收 **17/17 PASS**，门禁六套 **56/56**：链内 o182 得 4/17（已定性为已知同族调度器 halt，非 o209 回归），单独重跑 **17/17 PASS** 补齐（见 §5）。

- 终版构建：`bda14eefd01c1ce33fe84cf3d1a7f5a761257361868e19a6a0aaadfe3aafb15b` / 6,036,480 B（较 o208 +7,168 B）。
- 签名槽：CABND `0x5be290`（RVA 0x5c0090）/ FONT `0x5be310`（RVA 0x5c0110），较 o208 各 +0x1C00；三法一致，`src/cabnd.h` 已同步。
- 范围（按 o204 评估稿 o209 节）：请求加 `Accept-Encoding: gzip, deflate`；gzip/deflate 响应解压；`Content-Encoding` 处理；与缓存配合（解码后存、命中直接取）；不做 Brotli、HTTP/3/QUIC、IPv6；Vary 留 o216。

## 1. 实现

- `src/img.c`/`src/img.h`：静态 `zlib_inflate`/`raw_inflate` 改为公开 `img_zlib_inflate`/`img_raw_inflate`；新增 `img_gzip_inflate`（RFC 1952 头解析＋CRC32＋ISIZE 校验）与 `img_deflate_inflate`（zlib 头校验＋Adler32 校验）。宿主单元测试 **15/15 PASS**（gzip/deflate 正常、空/1 字节/FNAME、截断/坏 CRC/坏 Adler/坏头/超 cap 全拒；测试二进制随 VM 换代 /tmp 清空而失，结论已记检查点）。
- `src/net.c` 8 段（S1–S8，每段 assert＋grep 逐锚点验证）：
  - S1：`#include "img.h"`；`http_drain_t` 新增 gz 字段（`gz_enc` 0=identity/1=gzip/2=deflate、`gz_bad`、`gz_done`、`gz_buf/gz_len/gz_cap`、`gz_decoded`）。
  - S2：gz 辅助函数（`gz_scan_encoding`、`gz_stage_sink` 几何增长、上限 512 KiB；`gz_finish` 完成时一次性 inflate、上限 4 MiB、8 KiB 分块喂 `cap_sink_cb`；`gz_maybe_finish`；`gz_free_buf` 锁外释放）；上限宏前置到文件顶部。
  - S3：`http_drain` 头部扫描定编码（下载 `dl_active` 时不设；不支持的编码置 `d->bad` 诚实失败）；chunked 分支 sink 改 gz-aware；非 chunked 分支暂存压缩体；尾部 `gz_maybe_finish(d, false)`。
  - S4：同步路径 `net_http_req_cb`：手工初始化 gz 字段；循环后 `gz_maybe_finish(&d, true)`；结果与缓存谓词改用解码长度（`body_len`），wire 长度仍管 Content-Length 判定。
  - S5：anet：终端分支 `gz_maybe_finish(&r->d, true)`；结果长度与缓存谓词用解码长度；`net_async_take_done` 锁外释放 gz_buf。
  - S6：dlp：终端分支同上（ok 谓词加 `!r->d.bad`）；`net_dl_take_done` 锁外释放 gz_buf。
  - S7：请求头 AE——同步 `net_http_req_cb`、异步 `anet_build_req`、HTTPS `net_https_get`、dlp `dlp_build_req`（S7d，见 §7）。Legacy `net_http_get` 不加。
  - S8：HTTPS 响应：de-chunk 后整包 inflate，失败返回 -1 并置 `https_err_label="encoding"`。
- 关键口径：`d.delivered` 保持 wire 字节；`gz_decoded` 供结果/缓存判定；缓存 `cap_len` 须等于解码长度才存；下载（dl_active）存原始字节、不解压；`[NET] http … bytes=` 与 `[BROWSE] loaded bytes=` 打印的是 wire 字节（8 位 hex）。

## 2. 主验收（harness `tools/qemu_o209_test.py`，5 boot；站 `~/workspace/.scratch-o61/o209-site/` :20901/:20902）

### run2（终版构建）：68/68 PASS

| Boot | 内容 | 结果 |
|---|---|---|
| B1 | gzip/deflate、chunked、identity、连接池 | 全绿：5 导航 loaded＋5 beacon ok；AE 全为 `gzip, deflate`；gz-ok=4、gz-fail=0；accepts=3、reuse=7；halt 0 |
| B2 | 大页（~150 KiB 解码）、close-delimited、空体 | 全绿：`[GZ] ok wire=534 decoded=144242`；gz-empty `[GZ] ok wire=20 decoded=0`；halt 0 |
| B3 | anet fetch＋pool 复用 | 全绿：fetchgz beacon `ok_len=19`；pool-gz1/2 beacon ok；ae_api=`gzip, deflate`；accepts=1、gz-ok=3、reuse=6；halt 0 |
| B4 | 诚实失败：br、坏 CRC | 全绿：br → `[GZ] unsupported encoding`；坏 CRC → `[GZ] inflate fail enc=00000001 wire=191`；坏页后无 gz beacon；halt 0 |
| B5 | 下载存 raw＋缓存配合 | 全绿：下载落盘 sha＝压缩体（gz=True、raw=False）；fetch-fetch 两 beacon ok、服务端对 `/gz-cache.html` 请求恰 1 次；halt 0 |

- STK 高水位：tid1 24616、tid2 60864~73312、tid3 3976~4696（均远低于 192 KiB 线程栈）。
- 证据：`~/workspace/.scratch-o61/o209-run2-state/RESULT.txt`（68/68）＋各 boot serial.log；大盘镜像已按纪律清掉。

### run1：66/69 PASS（已复核，3 项失败全为 harness 侧）

1. biggZ：旧断言要 beacon 长度 >100000，实际串口 `[GZ] ok wire=534 decoded=144242`——beacon 长度恒 ≤223 是 `els[].text` 224B 上限，与解压无关。
2. gz-empty：旧正则 `enc=1` 匹配不到 hex 格式的 `enc=00000001`；串口实有 `[GZ] ok wire=20 decoded=0`。
3. B5 缓存：nav-nav 探针设计错——dlp 导航按 o208 设计从不查缓存（`dlp_enter_drain` 置 `cap_buf=0`；`cache_find` 只在同步路径与 anet），故第二次导航合法地再次请求（1→2）。
- 修复：biggZ 改串口 decoded 最大值断言、gz-empty 正则改 `enc=[0-9a-fA-F]+`、B5 缓存改 fetch-fetch 探针（测试站新增 `/gz-cache-fetch.html`，两次顺序 fetch `/gz-cache.html`）。三处修复在 run2 全部变绿。run1 证据：`~/workspace/.scratch-o61/o209-run1-state/RESULT.txt`（66/69）。

## 3. install 流程验收（`tools/qemu_o177_install_test.py`；终版构建）

**17/17 PASS**。P0 安装 11 项＋B 卷启动 6 项全绿：cabnd/font sig ok、seeded sha512 与 host bundle/font 一致、无 fault 行。证据：`~/workspace/.scratch-o61/o209-install-state/`（RESULT.txt＋serial.log＋serial-PB.log）；o208 旧 install 日志已先备份至 `~/workspace/.scratch-o61/o177-install-state-o208/`。

## 4. 门禁六套（run-chain.sh，`CHAIN_EXTRA_TOOLS="go rustc"`）

状态目录 `~/workspace/.scratch-o61/o209-gates-state/`，链 12:34–13:30：

| 套件 | 结果 |
|---|---|
| o153 | 3/3 PASS |
| o157 | 4/4 PASS |
| o181 | 11/11 PASS |
| o182 | 4/17（见 §5） |
| o163 | 9/9 PASS |
| o164 | 12/12 PASS |

合计 43/56；除 o182 外全部通过。

## 5. o182 4/17 定性与重跑中断

### 定性：已知同族调度器 halt，非 o209 回归

- boot1 串口在 A1 通过后、a2 导航前命中 halt：`[SMP-DIAG] park-offstack` ×2、`[SFRAME] bad-faddr`（fa=0x3FE66300、rip=0x334C1155）、`[SFRAME] halting`，串口止于第 1233 行——签名与 o152 定案逐字节一致，属已知同族 halt（21 例未定案、按既定口径不阻塞）。
- 两 boot 串口 `[GZ]` 行均为 0：o182 站点发纯文本页，o209 的 gzip 代码在本轮根本未执行。
- boot2 本身无 halt、启动正常；其 2 项失败是连带后果（a6 未跑，cookie/localStorage 未落盘）。
- 13 项失败全部是这一次 halt 事件的下游；o209 自身 5 boot＋install＋其余 5 门禁套件共 12 轮 halt 扫描均为 0。
- 证据已存档：`~/workspace/longos-419/results/o209-o182-run4-boot1-serial.log`、`o209-o182-run4-boot2-serial.log`、`o209-o182-run4-harness.log`。

### 重跑中断（待续）

按“批内 FAIL 先单跑复核”纪律，o182 单独重跑于 13:31 发车，约 9 分钟后（约 13:40 UTC）被 VM 换代以 SIGTERM 中断，未产生裁决；换代后工具链（qemu/clang/musl/go/rustc、/tmp 探针）已清空。工具链恢复与 o182 重跑待主线另行安排（恢复须按既定模板走，成功以独立核验为准）。

### 重跑结果：17/17 PASS（接力代理补记，2026-11-14 约 13:56–14:08 UTC）

主线亲自重读 recover_o183.sh 确认与既定模板逐字一致后，接力代理执行恢复：replay apt 归零（发车前实测无 apt 进程在跑）→ recover_o183.sh，RECOVER/RUNTIME/DEV_RC 全 0；独立核验全过（which 六项、pkg-config 3.24.41/2.42.10/6.4.2/1.6.0、/tmp/p*bin 60 个、wlkeymap 64755 B、OVMF 4M、/tmp/gotest 在位、apt 源已还原）。构建哈希复核 bda14eef…（6,036,480 B）一致后重发 o182（独立状态目录 `~/workspace/.scratch-o61/o209-o182-rerun-state/`）：boot1 六导航全过（A1 ticksF=5/ticksS=14、A2–A6 beacon 全 ok）、boot2 cookie-echo present=True＋ls-read182 pass，两 boot halt 扫描 0、STK max 0x6028，**RESULT: 17/17 PASS**，QEMU 零残留。链内 4/17 定案不变：确为同族调度器 halt 偶发（与 o152 定案签名逐字一致的新实例；序号是否计为第 22 例由主线定），重跑一次即全绿，不阻塞收官。门禁六套至此全部补齐：56/56。证据：重跑状态目录（RESULT.txt＋boot1/boot2 serial.log，大盘已清）与驱动日志 `~/workspace/.scratch-o61/o209/o182-rerun-driver.log`；检查点已同步更新。

## 6. 构建与文件

- 终版构建：`bda14eefd01c1ce33fe84cf3d1a7f5a761257361868e19a6a0aaadfe3aafb15b` / 6,036,480 B（`build/BOOTX64.EFI`）。
- 签名槽：CABND `0x5be290`（RVA 0x5c0090）/ FONT `0x5be310`（RVA 0x5c0110），三法一致（fresh map＋节表算术＋marker 搜索）；`src/cabnd.h` 已同步。注：`tools/build_map.py` 是陈旧副本（缺约 30 个源文件），fresh map 改用 build.py 精确对象顺序＋`/MAP` 生成。
- 源码：`src/img.c`、`src/img.h`、`src/net.c`、`src/cabnd.h`（签名槽同步）。
- Harness：`tools/qemu_o209_test.py`；测试站 `~/workspace/.scratch-o61/o209-site/`（server.py，含新增 `/gz-cache-fetch.html`）。
- 检查点：`~/workspace/.scratch-o61/o209/checkpoint.md`。
- 证据：主验收 run1/run2 状态目录（RESULT.txt＋serial.log＋harness/requests 日志，大盘已清）；install 证据 `~/workspace/.scratch-o61/o209-install-state/`；门禁链日志 `~/workspace/.scratch-o61/o209-gates-state/chain.log`；o182 run4 串口见 §5。

## 7. 中途修正记录

- **dlp 必须发 AE（S7d）**：首轮主验收 boot1 实测服务端 AE 为 `-`——HTTP 导航走 dlp 泵（browser.c:7996 `net_dl_submit`），同步 `fetch_url` 只是泵满回退。已补 `dlp_build_req` 加 AE；下载仍存原始字节；重建后槽位未动。
- **beacon 脚本 innerText**：jsdom 只有 innerHTML、无 innerText；`document.body.innerText` 抛错杀死脚本、beacon 永不发出。测试站两处已改 innerHTML。
- **pool TTL 驱逐**：60 s 闲置 TTL 按客机 tick 计，TCG 客机时间约 2 倍墙钟，约 40 s 墙钟导航间隔可合法过期——boot1 出现 keep 后 evict、3 个连接，属正确产品行为、非 o209 回归。断言改为 reuse≥2、accepts≤3。
- **biggZ 长度与 224B 上限**：`els[].text` 只有 224 字节，innerHTML 长度恒 ≤223，与解压无关；页缓冲实得 144,242 字节。beacon 只证 marker 存在；大页尺寸改从串口 `[GZ] decoded=` 最大值断言（>100000）。
- **loaded bytes 为 hex**：`[BROWSE] loaded bytes=` 是 8 位 hex（0x23372=144242、0x101=257），与 decoded 逐项一致。

## 8. 差距与后续

- o182 单独重跑已完成：17/17 PASS（§5；门禁六套至此 56/56）。链内 4/17 的 halt 计为同族 halt 第 22 例（与 o152 定案签名逐字一致的新实例，未定案、不阻塞）。
- 本步骤未动 o208 新立的两项产品差距（`browser_dl_settle` 缺 `wm_redraw`、install.c sha512 逐字节打印非原子），留后续步骤。
- 下一步按队列为 o210 ALPN＋HTTP/2；之后 o211 多路复用、o212 TLS 会话恢复、o213 P-384＋OCSP＋HSTS、o214 fetch/XHR 现代化、o215 流式 body 与断点续传、o216 Cookie 与缓存现代化、o217 WebSocket 余项、o218 段收官回归。
