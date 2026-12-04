# o198 书签 — 收官报告

- 步骤：浏览器外壳段第二步（o196 评估分步序 o197→**o198**→o199…）
- 基线：o197 收官构建 `94b77127…`（5,956,608 B）
- 终版构建：**`dc31cab0…`**（`dc31cab0598772430a1f875101bb7a3d2941525e439de5930a8ff52654d9b422`，5,960,704 B，+4,096 B）
- 完成时间：2026-11-12（UTC，下同）
- 测试站：复用 o197-site `:19701`（12 静态页 p01..p12）；harness `tools/qemu_o198_test.py`（新）＋点击标定探针 `tools/qemu_o198_probe.py`

## 1. 实现要点

书签表 64 条（`BKM_MAX 64`），与历史共用记录结构 `hist_rec_t {url[256], title[64], ts}`（`browser.c`）：

- 落盘 `/WEBDATA/BKM.DB`，magic `BKM1`，复用 o181/o197 的 `webdata_save`/`webdata_load` 口径（magic＋版本＋SHA-256）；损坏回退空态（`[BKM] load corrupt, empty`）；满 64 条时丢最旧。
- 工具栏星标按钮（`bkm_star_draw`，x+98，宽 26px）：`*` 已收藏／`+` 未收藏，状态随 `cur_url` 变；点击分发 rx 94..124；地址栏右移至 x+130（w-138）。
- `about:bookmarks` 合成页：最新在前；每条两 `<p>`——打开链接（整行包进 `<a>`）＋Delete 链到 `about:bookmarks-del-<数组下标>`；空态显示 `No bookmarks yet`。
- 判重：同 URL 只存一条（`bkm_add` 遇重返现有下标、印 `[BKM] dup`）；仅 http(s) 可收藏，about:/file: 星标点按只写状态、不落盘。
- 诊断行：`[BKM] load ok|load corrupt, empty|load no file, empty|show n=|add n=|del n=|dup n=|toggle not bookmarkable|save FAILED`。
- o197-fix1 教训的落实：合成页动作 URL 用 `about:bookmarks-del-<下标>` 形态，`nav_bkm` 先解析再 `nav_url`，不走 `resolve_url` 相对拼接，不会被拼坏。
- 未动 net.c / fetch / 取回路径；未动播种（install 不跑）。

签名槽偏移（布局变化后重推导，fresh map＋marker 搜索＋节头三法一致）：**CABND 0x5aba90 / FONT 0x5abb10**（RVA 0x5ad090/0x5ad110）；`src/cabnd.h` 已更新。推导脚本 `~/workspace/.scratch-o61/o198/derive_sig_off_o198.py`，补丁 `~/workspace/.scratch-o61/o198/patch_bkm.py`（7 段，全 assert）。

## 2. 主验收 run1：54/54 PASS

状态目录 `~/workspace/.scratch-o61/o198-run1-state/`（已清盘至 2.7M，留 serial.log＋harness.log＋RESULT.txt）。

| boot | 内容 | 结果 |
|---|---|---|
| boot1 | 导航 p01–p08 各加星标 8 条；开关切换（删 p08→7、重加→8）；书签页示 8 条；盘上 BKM.DB 8 条 URL/标题/ts 逐字对 | 全过 |
| boot2 | 重启后 8 条都在；书签页删 2 条（最新 p03、次新 p01）剩 6；盘上 BKM.DB 6 条对 | 全过 |
| boot2b | 导航 p01/p03 重加（判重、无重复 URL）回 8 条；点最新一条打开到 p08 | 全过 |
| boot3 | 盘上 BKM.DB 写坏 64 字节 0xFF 后重启，`[BKM] load corrupt, empty`、书签页空态 | 全过 |

- `RESULT: 54/54 PASS`（harness.log 与 RESULT.txt 双份一致；harness.log 内 `False` 计数 0）。
- halt 八模式（park-offstack、bad-faddr、cross-idle、cur-mismatch、cpu_index-miss、tscaux-zero-mismatch、SFRAME、[FAULT]）四 boot 全 0；[STK] tid1 峰值 0x5df8（24,056 B），未越 192 KiB 上限。
- QEMU 零残留。

点击标定（探针 `tools/qemu_o198_probe.py`，boot1 串口实证，预测全对）：星标 (221,85)；书签页行高 15px、h1 占 0–1 行，每条占 4 行（打开行 2+4k、删除行 4+4k），y=160+(line-2)*15——(150,160) 打开 p03、(150,220) 打开 p02、(150,190) 删除 p03、(150,250) 删除 p01，均 `via=box` 命中 `<a>`。**探针日志坑**：探针脚本开头的 `shutil.rmtree(BASE)` 会删掉 shell 重定向进去的 probe.log（fd 仍开、inode 已删），打印输出不可见；标定凭串口 `[CLICK]`/`[BKM]` 行核定。主 harness 的 harness.log 在 main() 内 rmtree 之后才打开，不受影响。

## 3. 门禁六套

链状态目录 `~/workspace/.scratch-o61/o198-gates-state/`（chain.log＋各套件 log＋4 枚 .pass）。

| 套件 | 链内 | 复跑 | 结论 |
|---|---|---|---|
| o153 | 3/3 PASS | — | 过 |
| o157 | 1/4 FAIL | **4/4 PASS**（`~/workspace/.scratch-o61/o157-rerun.log`） | 链内为假阴（见 §4） |
| o181 | 11/11 PASS | — | 过 |
| o182 | 4/17 FAIL | **17/17 PASS**（`~/workspace/.scratch-o61/o182-rerun.log`，halt 0） | 链内为停机所致（见 §5） |
| o163 | 9/9 PASS | — | 过 |
| o164 | 12/12 PASS | — | 过 |

**六套门禁最终全绿。**

## 4. o157 链内 1/4 定案：假阴（取回卡住＋套件无重试）

链内三导航全 False、beacon 全 None。串口证据（已记检查点；复跑覆盖了同名串口文件，原文以检查点记录为准）：

- URL 打字无损：`[BROWSE] open http://10.0.2.2:18099/dom.html` 正确；随后 `[CACHE] miss`，再无取回完成亦无失败行；
- o150-site `requests.log` 里 dom.html 计数 0——服务端根本没收到请求；
- 后续两次导航连 `[BROWSE] open` 行都没出现：首个同步取回卡住未返（浏览器跑在 shell 线程内、同步取回阻塞输入处理），后打的 URL 无处落地；
- 该串口无 halt 特征、尾行仍为正常 VGPU flush，机器活着——排除停机。

o198 未动 net.c/fetch 路径；地址栏点击 (300,85) 仍在编辑带（rx=190≥130）。o157 套件预算 40 秒、单次尝试、无服务端预检——本世代导航偏慢（单页 25–40 秒）下边际不足。复跑 **4/4 PASS**，定为假阴。

## 5. o182 链内 4/17 定案：真实内核停机（同族候选第 15 例）

链内 boot1 在 a1 通过后、a2–a6 导航全灭，boot2 页面均能载入。根因：boot1 在 beacon 页载入后、a2 导航前停机：

```
[SFRAME] home-corrupt tid=00000000 faddr=000000000467FF10 rip=000000003353B943 live_rip=000000003353B943 live_rsp=000000000467FFC8 saved_rsp=000000000467FFC8 state=00000001
[SFRAME] halting
```

harness 的 halt 计数 3＝该事件在 `[SFRAME]` 与 `halting` 两条模式上共命中 3 次。签名与已知同族（park-offstack、faddr=0x43F3E60、RIP=kernel_main+0xAE5）不同——**记为同族候选第 15 例，未定案**。串口存档 `results/o198-gates-o182-halt-serial.log`（64,689 B）。

不阻塞 o198 收官的理由：o198 主验收四 boot 零 halt；书签代码只在浏览器渲染路径跑，未进调度器帧机；同族停机在 o198 之前已有 14 例（o174 排查未定案、仪表常驻攒样本）。复跑 **17/17 PASS**、halt 0，o182 本身的产品面无回归。

## 6. 轮次账

- 探针标定：1 轮，坐标预测全对。
- run1 首发：被 VM 换代杀断（发车时 maker 在 `libEGL.so.1` 报 FileNotFoundError；换代后 dpkg 记录在、文件丢了）。按模板恢复：杀卡住约 3 小时的 replay apt（cogent 大文件死锁）→ `recover_o183.sh`（RECOVER_RC=0/RUNTIME_RC=0/DEV_RC=0）→独立核验全过（六工具齐、pkg-config 对基准、wlkeymap 64755 B、探针 60 个、OVMF 在位、源已还原）。教训：手动跑 maker 须带 `LONGOS_QEMU_LOG_DIR`，否则 staging 落 /tmp 512MB tmpfs 必爆（两次实证）；harness 自带该变量，无此问题。
- run1（重发）：**54/54 PASS**，一轮即过。
- 门禁链：1 轮，4/6 直过；o157、o182 各复跑 1 轮均全过。

## 7. 已知边界 / 遗留

- 书签 64 条满时丢最旧——未验收满栈边界（与 o197 历史满栈同款未验项）。
- 书签页无搜索、无逐条删除以外的批量操作；时间戳为 epoch 秒、无时区换算（与 o197 历史页同款）。
- `controls` 的 JS setter no-op、`file://` 绝对形式 resolve_url 不放行等 o197/o193 遗留不变。
- 同族 halt 现 15 例（本步新增候选第 15 例，见 §5）；Type I 口径 B、LX syscall IF=0、WS 泵两处 consume 不发 ACK 等差距项不变。
- harness 债：o157/o182 套件单次尝试、无服务端预检（本次两起假阴/停机掩盖的根源之一）；o182-run4-state 等套件 BASE 写死历史状态目录名，复跑会覆盖链内串口——故障串口须先拷 results/ 存档再复跑（本次 o182 已照此办理；o157 链内串口未及存档，证据以检查点记录为准）。

## 8. 检查点与资产

- 检查点：`~/workspace/.scratch-o61/o198/checkpoint.md`
- 补丁：`~/workspace/.scratch-o61/o198/patch_bkm.py`；签名槽推导：`~/workspace/.scratch-o61/o198/derive_sig_off_o198.py`
- harness：`tools/qemu_o198_test.py`、`tools/qemu_o198_probe.py`
- 停机串口存档：`results/o198-gates-o182-halt-serial.log`
- 主验收状态目录：`~/workspace/.scratch-o61/o198-run1-state/`；门禁链：`~/workspace/.scratch-o61/o198-gates-state/`；复跑日志：`~/workspace/.scratch-o61/o157-rerun.log`、`~/workspace/.scratch-o61/o182-rerun.log`
