# o190 Web API 长尾段收官回归报告

- 基线构建（o189 终版）：`8ee2100004f6d2fd8becafe00ca082595a8fb8c6e64e776585287fccce885872`（5,898,752 B）
- 修后构建（仅 install 修复，见 §4）：`c326eb5af07b09c807397217ee7640971f722851a4a4e024b4aaf3bd819f1da1`（5,898,752 B）
- 时间：2026-11-12（CST，UTC+8；VM 时钟为 UTC，文件 mtime 按 UTC 显示）
- 状态目录：`~/workspace/.scratch-o61/o190/`；检查点 `o190/checkpoint.md`

## §0 结论

**Web API 长尾段收官。** o181–o189 九步主验收全量复核 213 项全部通过（两处单次偶发经立即重跑结清，见 §2），标准门禁六套全绿（56 项），20 站校正 A7/B11/C0/未判2（18/18 已载页面字节与镜像逐字同），install 补跑在修掉一个真 bug 后 17/17。主验收全轮零 halt（同族第 13 例出在 20 站中断轮，见 §6，不阻塞收官）。

段内发现并修掉一个真产品 bug（o190-F1）：install 签名槽偏移自 o179 后陈旧，致 install 基线 11/17；两行 #define 修复后 install 17/17。修复仅动 installer 路径立即数，见 §4。

## §1 基线、方法与双构建说明

- 开工核对：树内 `build/BOOTX64.EFI` sha256 与 o189 终版 `8ee21000…` 一致后才开工；o181–o189 主验收、门禁、20 站均在该构建上复核。
- install 补跑先在同一构建上跑出基线 11/17（§4），定位根因为签名槽偏移陈旧后修两行 #define 重建，新构建 `c326eb5a…` 仅跑 install 17/17。两构建差异：与修前重链版逐字节比对仅差 8 字节（两处立即数＋PE 时间戳），尺寸同为 5,898,752 B，布局未动（marker 重验槽位仍在 0x59c890/0x59c910）。
- 引用点核查：`CABND_SIG_OFF` / `FONT_SIG_OFF` 仅 `src/install.c:129/162` 使用（installer 路径专用），其余套件不受此修影响；主验收不需在新构建上重跑。
- 每套 RESULT 行均写进状态目录文件并重读核验；每轮独立状态目录；故障串口先拷 `results/` 存档再清盘；每轮裁决一落立即清大盘镜像。
- 回归期间 VM 换代 5 次（§8），均按既定模板恢复、无裁决损失；其中第 5 次恢复首跑假成功，已识破并重跑（§8）。

## §2 各步复核总表（主验收 213 项）

| 步 | 套件 | 复核 | halt 扫描 | [STK] 峰值 | 备注 |
|---|---|---|---|---|---|
| o181 | persist-basic | **11/11 PASS** | 0 | 0xC1E8 | |
| o181 | persist-cap | **14/14 PASS** | 0 | 0xC1D8 | |
| o181 | corrupt | **10/10 PASS** | 0 | 0x153D8 | 损坏 64B 0xAA 落盘；写回 COOKIE.JAR 372B / LS.DB 460B 含 o150，与原轮逐字一致 |
| o182 | 真异步 | **17/17 PASS** | 0 | B1 0x15198 / B2 0xBE98 | |
| o183 | HTTP 缓存 | **29/29 PASS** | 0 | B1 0x14080 / B2 0x10a30 | [CACHE] B1 hits=7 miss=42 store=28 evict=8 |
| o184 | ws:// | **16/16 PASS** | 0 | 0xc900 | W1 open/text/bin/close=1000/rs=3；W2 len=70000 sum=4550000；W3 frag ok；W3ping PONG-OK；W4 并发 4＋第 5 throw；W4b err/close=1006 |
| o185 | idb-basic | **10/10 PASS** | 0 | B1 0x187D8 / B2 0xf2a8 | adddup ConstraintError、nokey TypeError、跨重启读回 2 条 |
| o185 | idb-quota | **8/8 PASS** | 0 | B1 0x187D8 / B2 0xf298 | 31 条 256 KiB 成功、第 32 条 QuotaExceededError、重启后 count/getAll 31、文件 8,126,843 B |
| o185 | idb-corrupt | **7/7 PASS** | 0 | 0xf278 | 64B 0xAA 损坏→`[IDB] load corrupt, empty`→put fresh 写回 65B magic IDB1 |
| o186 | up-form | **14/14 PASS** | 0 | 0xbf08 | HELLO.TXT 525B＋BIG.BIN 300 KiB 服务端 sha 逐字对；空字段不发 part；不存在文件回错不提交 |
| o186 | up-fd | **7/7 PASS（run2）** | run1 一例，run2 为 0 | 0xd970（两轮同值） | run1 6/7，轮尾 SFRAME corrupt-at-replay 单次偶发（见 §7）；立即重跑 run2 7/7 |
| o187 | dl-basic | **14/14 PASS** | 0 | 0x5d48 | 小文件 527B、3 MiB（3,145,728 B，sha afc1870a…）流式逐字对；CD filename、URL 回退、`<a download>` 两形态、穿越清洗 `_.._EVIL.TXT`、空文件、同名改名 hello-1.txt、404 回错；debugfs 读回 8 文件全对、根目录无 /EVIL.TXT |
| o188 | wss:// | **22/22 PASS（run5）** | 0 | 0xc900 | run4 21/22（W4 时序边际，见 §7）→ run5 22/22；W4 全开 open=1..4＋throw，W2 70KB ticks=40，W6/W7 fail-closed；TLS 握手 ok 28 行 |
| o189 | 覆盖小项 | **34/34 PASS** | 0 | B1 0x1a2f0 / B2 0x5d48 | u1–u4、s1、r1–r4、l1、c1、w1c、g1、g2、e1、h1 全 pass；服务端五项全 True（LONG-REQ pathlen=850、COOKIE-COUNT n=128、WS Origin、WS cookies=128、WS-CLOSE 1000）；S1B、M1–M3 畸形 URL 存活、S2 全过；STK 与 o189 原轮 run7 逐字节同 |

halt 扫描口径：park-offstack / bad-faddr / cross-idle / cur-mismatch / cpu_index-miss 五签名＋[FAULT]，逐轮独立扫描（o183–o189 另加 [SFRAME]）。主验收全轮为 0，唯一例外是 o186 up-fd run1 的一例 SFRAME（§7）。

### 门禁六套（run-chain，41 分钟，六枚 .pass 在盘）

| 套件 | 分数 |
|---|---|
| o153 | 3/3 |
| o157 | 4/4 |
| o181 | 11/11 |
| o182 | 17/17 |
| o163 | 9/9 |
| o164 | 12/12 |

## §3 20 站校正（run3，06:04–06:47 CST，43 分钟，SITES_EXIT=0）

harness 原始分 A7/B11/C2；以串口 `[BROWSE]` 原文逐项校正后 **A7/B11/C0/未判2**。

- A：t01、t05、t07、t12、t14、t15、t18（7 站）
- B：t03、t04、t06、t08、t09、t10、t11（fdeg=8）、t13、t16、t17、t19（11 站）
- C：0
- 未判：t02、t20（2 站，见下）

逐站实载（[BROWSE] status/loaded 字节）与镜像 `index.html` 逐字对：**18/18 相同**（t01 730,302、t03 548、t04 28,587、t05 46,039、t06 9,486、t07 126,610、t08 6,770、t09 1,480、t10 2,397、t11 222,096、t12 1,150,000、t13 107、t14 966,039、t15 122,421、t16 5,624、t17 11,255、t18 156,172、t19 541,175）。[NET] http 200 计 39；传输零 Type I 损坏；halt 五签名＋[FAULT]＋[SWHIST] 全 0；[STK] 峰值 tid1=0x1B300（与 o189 20 站峰值同）、tid2=0x8010、tid3=0xF88；缓存终态末次打印（t18 后）hits=0/miss=17/store=14/evict=0/bytes=740,104（t19 的 541,175 B 页超单条 256 KiB 上限未存入，另 +1 miss 未打印）。

- **t02 未判**：两次导航打字均损坏（第 1 次打成 `http://01/`、第 2 次打成 `http://ttp://1!!*)(#?T)@?`，Shift 粘滞出 shifted 垃圾），正确 URL 从未打开——harness PS/2 打字抖动、非产品问题。run2 同款（两次打坏后第 3 次正确打开并取回 200/93,007 B）亦证实浏览器与网络路径本身无碍。
- **t19 C→B**（与 o189 同款迟到行误归属）：541,175 B 实载（status 000841F7，与镜像同），layout 343,430 ms / 799 boxes、fdeg=0 / gdeg=6 / grid=5 / parts=2 的迟到行落在 t20 段内被 harness 误算给 t20；按串口原文校正为 B。nav 150 秒预算被超大页布局撑爆是已知 harness 债（o189 同款）。
- **t20 未判**：harness 的 t20 行（bytes=541175、layout 343430/799、gdeg=6）实为 t19 迟到行；串口内 t20 从未出现 `[BROWSE] open`，URL 打字中途即被 harness 收尾（其 wait_for 命中 t19 迟到 loaded 行后立即返回）。

对照：o183 轮 A8/B11/C0/未判1，o189 轮 A8/B11/C0/未判1；本轮 A 少 1 系 t02 打字未判（非浏览器退化），其余分布一致。

## §4 install 17/17——基线 11/17 与真 bug o190-F1

### 基线（o189 终版构建，06:50 CST）：11/17

6 项失败全在签名播种链：P0 install PASS / P0 cabnd sig ok / P0 cabnd seeded sha512 / P0 font sig ok / P0 font seeded sha512 / B runtime cjk loaded from seeded /FONT。其余 11 项过（含 P0 boot/capture/disk list、无 fault 行，Phase B boot/browser/cjk.html loaded——位图回退）。串口证据：`[CABND] captured size=000000000002014F`（bundle 捕获正常）后 `[INSTALL] FAIL cabnd: bundle signature invalid`。基线串口存档 `results/o190-install-baseline-serial.log`（P0）＋`results/o190-install-baseline-serial-PB.log`（Phase B）。

### 根因定案：签名槽偏移自 o179 后陈旧

`src/cabnd.h` 写死的 `CABND_SIG_OFF=0x56ca90` / `FONT_SIG_OFF=0x56cb10` 是 o179 终版值；o181–o189 加代码使布局移动 **+0x2FE00**，当前终版槽位实为 **CABND 0x59c890 / FONT 0x59c910**——三法一致：

1. link map（为当前构建现生成 `build/cur.map`，188 个 .obj 重链，与终版 EFI 仅差 2 字节 PE 时间戳）：`cabnd_sig_slot` VA 0x14059E090、`font_sig_slot` VA 0x14059E110；
2. PE 节头（.data VA 0x59E000 / raw 0x59C800）：文件偏移 0x59C890/0x59C910 ↔ RVA 0x59E090/0x59E110；
3. marker 字节搜索（`cabnd.py sig_off` / `font_sig_off`）：0x59c890 / 0x59c910。

旧偏移现指 .rdata 内普通数据，Ed25519 验签读到垃圾必失败。`make_uefi_disk.py` 侧按 marker 搜索签名，签的是正确位置——错只在 installer 读侧。这正是 `cabnd.h` 注释预言过的“偏移陈旧到 install 才暴露”（`build.py` 只断言 marker 存在、不验偏移；o181–o189 均未重跑 install）。

### 修复与重跑（07:00–07:01 CST）：17/17 PASS

修复：`src/cabnd.h` 两处 `#define`（＋两处 `_RVA`）改 0x59c890/0x59e090、0x59c910/0x59e110。重建 `BUILD SUCCESS`，新构建 `c326eb5a…`（5,898,752 B，同尺寸）；marker 重验槽位仍在 0x59c890/0x59c910（布局未动）；与修前重链版仅差 8 字节（两处立即数＋PE 时间戳）。

重跑 install：P0 六项全过（install PASS id=00000002、cabnd sig ok len=0002014F、seeded /CA.BND sha512=a679892c…==host、font sig ok len=001DC350、seeded /FONT sha512=e5058e83…==host、无 fault 行）；Phase B 六项全过（boot/unlock/browser/cjk.html loaded、runtime cjk loaded from seeded /FONT：`[FONT] cjk loaded bytes=001DC350 glyphs=00001AFC`、无 fault 行）。两轮串口 halt 五签名＋SFRAME＋[FAULT]＋halting 全 0；Phase B [STK] tid1=0x5D48。

## §5 halt 扫描与 [STK] 复核

- 主验收＋门禁＋20 站 run3＋install 两轮：五签名＋[FAULT] 全 0（唯一例外 o186 up-fd run1 的一例 SFRAME，§7）。
- [STK] 各轮峰值均在 192 KiB 线程栈上限内，最高为 o189 run1 B1 0x1a2f0 与 20 站 tid1 0x1B300（与 o189 原轮逐字节同）。
- 同族 halt 第 13 例出在 20 站中断轮（§6），不计入主验收轮次。

## §6 同族 halt 第 13 例（20 站中断轮，run1）

20 站第一轮（run1，约 05:05 CST 被换代杀断前）实为同族 halt 第 13 例，串口存档 `results/o190-sites-interrupted-serial.log`（86,367,508 B、778,194 行）：

- 串口构成：[SWHIST] 777,948 行（仪表洪水债，见 §8）；浏览器 open about:start 后导航 t01，[CACHE] miss、[NET] http host 解析、cookie send 后即出 `[SMP-DIAG] park-offstack me=00000003 tidx=00000044 rip=000000003365CFC3 fa=0000000004226F10 sb=0000000004267000`（第 246 行）＋ park-x；此后 778k 行全为 [SWHIST]，再无任何 [BROWSE]/[LAYOUT]/[NET] 进展——t01 从未载完，harness 侧 t01/t02/t03 均判 grade=C bytes=0（超时口径）。
- RIP 精算（为当前构建现生成 map，三法见 §4）：jsdom_begin_page VA=0x14028D430，anchor=0x33785430 → slide=−0x10CB08000；kernel_main 运行时地址 0x3365CFD0；park-offstack rip=0x3365CFC3 = **kernel_main−0xD = ap_idle_fn+0x33**（ap_idle_fn VA 0x140164F90，长 0x40，kernel_main 起 0x140164FD0）；tidx=0x44=68 即 65+3，确为 CPU 3 的 AP idle 线程。
- 事后首条 SWHIST faddr=0x43F3E60，与 o173-run1 / o176 第六例逐字节同——同族特征再现。
- 定案：AP idle 线程 park-offstack（o174 家族第 13 例），未定案项如实续记，不阻塞段收官。run2（45,710 B，t01 干净载完、t02 打字损坏后正确打开取回 200/93,007 B）与 run3 全轮零 halt，证实该例为偶发、非必现。

## §7 已知边界清单逐项现状

| 边界项 | 来源 | 本段复核现状 | 去向 |
|---|---|---|---|
| Vary 忽略 | o183 | 未变（本段未动缓存分条） | 仍为已知边界；需缓存按 URL＋请求头分条重构 |
| IDB Blob / ArrayBuffer 值与多 store | o185 | 未变（本段未动落盘格式） | 仍为已知边界；落盘格式级重设计 |
| WS 二进制消息限 0x01–0x7F | o184/o188 | 未变 | 仍为已知边界；需 ArrayBuffer/TypedArray 值贯通（与 IDB Blob 同依赖） |
| 畸形 URL 冻结 | o187 | 未证实（o189 15 次试验全存活；本段 o189 复核 M1–M3 全过） | 维持未证实，不硬修 |
| o187 两起静默冻结 | o187 | 仍立档（run3 下载中途冻结、run5 畸形 URL 取回后冻结；本段未复现） | 维持立档；假说含 tick 中断饿死 |
| o186 run1 SFRAME corrupt-at-replay 单次偶发 | o190 本段 | run2 立即重跑 7/7、halt 0；2 轮 1 例，功能 6/6 两轮全过 | 新记已知边界（o174 同族表亲），不阻塞收官；证据 `o186-up-fd-halt1-state`＋`results/o190-upfd-halt-serial.log` |
| o188 run4 W4 时序偶发 | o190 本段 | run5 重跑 22/22，W4 全开 | 定案时序偶发；证据 `o188-run4-w4-state`＋`results/o190-o188-w4-serial.log` |
| o188 遗留：4 路并行握手疑似串行化、TLS 1.2 P-256 组未单独覆盖、wss 单路握手约 5–10 s | o188 | 未变（本段未动） | 仍为已知边界 |
| 上传速率约 2.8 KB/s | o186 | 未变 | 待窗口化 |
| o186 run2 异步上传楔子未复现偶发 | o186 | 本段 up-fd run2 7/7 未复现 | 维持立档 |
| o185 遗留：事务/索引/游标/版本升级迁移/事件式 IDBRequest/keyPath/autoIncrement、全局 32 MiB 未单独实证、每库 256 条上限 put 侧回错未补测 | o185 | 未变 | 仍为已知边界 |
| o183 缓存遗留：单条 >256 KiB 不存、重定向不存、fetch_binary/HTTPS 不走缓存、落盘缓存 /CACHE/ 未做 | o183 | 未变（本段 20 站证实 >256 KiB 页不存：t19 541,175 B 未入缓存） | 仍为已知边界 |
| o186 遗留：图形文件选择器归外壳段、多文件上传未验收、File.lastModified 默认 0、new FormData(form) 不支持、DataView 作 FormData 值未支持 | o186 | 未变 | 仍为已知边界/归外壳段 |
| o187 遗留：HTTPS 下载未接、POST 响应不触发下载、下载上限 64 MiB、同名改名上限 -99 | o187 | 未变 | 仍为已知边界 |
| fetch 局限：无自定义头/arrayBuffer/blob/AbortController、512 KiB 上限；原始 Blob 体 >2048 reject | o182/o186 | 未变 | 仍为已知边界 |
| XHR 局限：无 responseType/timeout/abort | o182 | 未变 | 仍为已知边界 |
| TLS 缺口：HTTPS 缓冲 512 KiB、fetch/XHR 的 https 与 cookie-over-HTTPS；P-384 锚定不支持、RSA-3072 证书进不了 rsa_pub_init 的 2560 位上限 | o163–o188 | 未变 | 仍为已知边界 |
| o174 同族 halt（现 13 例） | o174 | 本段新增第 13 例（§6），主验收全轮零 halt | 未定案，仪表常驻攒样本 |
| webfont 注册表 8 槽在字节损坏下耗尽 | o179 | 未变 | 仍为已知边界 |
| LX syscall 路径以 IF=0 运行 | o179 | 未变 | 调度器层潜伏问题，另立专步 |
| Type I 接收路径竞态（口径 B 未定案） | o178hunt | 本段 18/18 字节逐字同、传输零损坏（o179–o190 多轮零损坏） | 未正式定案关闭；后续含 RX 验 TCP 校验和、流校验和仪表 |
| SWHIST 仪表洪水债 | o184/o190 | 本段中断轮再现：单次 park 淹出 777,948 行 SWHIST（86 MB 串口） | 仪表债：SWHIST 无速率限制，待限流 |
| o190-F1 install 签名槽偏移陈旧 | o190 本段 | **已修并验收**（§4） | 销账；教训：改布局后须重推导偏移并跑 install 验证（见 §8） |

## §8 环境事故与纪律教训（本段）

- **VM 换代 5 次**：R1 约 01:40 CST（o183 进行中）、R2 约 03:40 CST（o188 run5 进行中）、R3 约 05:05 CST（20 站 run1 进行中）、R4 约 05:40 CST（第一位代理退出前后）、R5 约 06:00 CST（20 站 run2 进行中）。每次工具链全失、/tmp 全清，均按既定模板恢复（recover-run*.log），无裁决损失；o181–o189 复核分数均以盘上 RESULT 行为准，换代杀断的轮次一律不计分重跑。
- **恢复首跑假成功（R5，第 5 次恢复）**：`recover-run5.log` 末尾虽印 `RECOVERY-ALL-DONE`，但 RUNTIME_RC=100 / DEV_RC=100——系统自带 replay apt 占着 dpkg 锁（pid 8493/8967/9460），脚本内全部 apt-get 均报 lock 失败；独立核验仅 qemu/clang/ld.lld 在，musl-gcc/go/rustc 缺失，pkg-config 四项全无，/tmp 探针全无。教训：脚本末尾的 `RECOVERY-ALL-DONE` 是无条件 echo、不是门控，恢复是否成功一律以独立核验（which＋pkg-config＋探针）为准；等锁释放后重跑 `recover-run5b.log` 真成功（RECOVER_RC=0/RUNTIME_RC=0/DEV_RC=0，六工具＋pkg-config 四项＋wlkeymap 64755 B＋探针全套在位）。
- **第一位代理中途退出**：o183–o189＋门禁已完成时因模型错误退出，无最终报告；主线按盘核实后派续跑代理接替，断点续跑成立（checkpoint 机制有效）。
- **20 站 harness 打字损坏**：run2/run3 两轮均在 t02 导航两次打坏（PS/2 sendkey 丢键＋Shift 粘滞）；run3 的 t02 与 t20 记未判而非 C。harness 债：nav() 不清地址栏、不校验打出的 URL，150 秒预算被超大页布局撑爆（t19），迟到行误归属下一站（t19→t20，o189 同款）。
- **.scratch-o61 大盘残留**：o169–o184 等旧步大盘仍在（非 o190 的，未动，留主线定夺）。

## §9 段收官结论与移交

- **Web API 长尾段（o180–o190）收官**：o181 cookie/localStorage 落盘、o182 真异步、o183 HTTP 缓存、o184 ws://、o185 IndexedDB、o186 文件上传、o187 文件下载、o188 wss://、o189 覆盖小项九步全部落地并经本段全量复核；已知边界逐项在 §7 交代去向；同族 halt 与两起静默冻结如实立档、未宣称修好。
- **构建口径**：主验收＋门禁＋20 站认 o189 终版 `8ee21000…`；install 认修后构建 `c326eb5a…`（仅两处 installer 立即数之差）。P11 收官包以修后构建为准（含本段 o190-F1 修复；另含 usb_diag 门控修复，待 P11 收官包带出）。
- **下一段**：媒体段（`<video>`/`<audio>`，NAS 转码 MJPEG 路线已定案；NAS 相关项如实标注）。
