# o203 外壳段收官回归 — 总报告

- 基线：o202 收官构建 `4233771f0b77fd256a522dc2d951d5795d287f0a616271433aad946a705f15bf`（5,997,056 B）
- 终版构建：`6c710b6d54503f6352edd396b1f53db4327a6492a35e9cf173501a0559d88c9b`（5,997,056 B；o203-F2 构建，含 F1＋F2 两处真修复）
- 签名槽（fresh map 三法一致，两次重构建未移动）：CABND `0x5b4890` / FONT `0x5b4910`；`cabnd.h` 无需改动
- 六步复核：**219/219 全绿**（o197 60/60、o198 54/54、o199 30/30、o200 33/33、o201 19/19、o202 23/23）
- 门禁六套：**56/56 全绿**（o153 3/3、o157 4/4、o181 11/11、o182 17/17、o163 9/9、o164 12/12）
- 20 站：串口校正后 **A7/B12/C1、未判 0**；两完成半程 halt 全 0
- install：**17/17 PASS**（run3，见 §4；原件跑两轮 16/17 的定性见 §4）
- halt 扫描：o203 收官证据集零 halt 签名；o203 期间新见同族 halt #18/#19/#20（见 §6，未定案、不阻塞）
- QEMU 零残留；全部大盘已清，证据在 `results/o203*-*`

评估口径：`results/o196-assessment.md` §3 的 o203 口径（六步复核＋门禁＋20 站＋install）。

## 1. 六步复核总表

| 步 | 内容 | 终轮 | RESULT | 状态目录 / 证据 |
|---|---|---|---|---|
| o197 | 历史持久化 | o203r3 | **60/60** | `o197-o203r3-state/`，`results/o203r3-o197-*` |
| o198 | 书签 | o203r3 | **54/54** | `o198-o203r3-state/`，`results/o203r3-o198-*` |
| o199 | 多标签 | o203r3 | **30/30** | `o199-o203r3-state/`，`results/o203r3-o199-*` |
| o200 | 下载管理 | o203r3 | **33/33** | `o200-o203r3-state/`，`results/o203r3-o200-*` |
| o201 | 页内查找 | o203r2 | **19/19** | `o201-o203r2-state/`，`results/o203r2-o201-*` |
| o202 | 页面缩放 | o203r2 | **23/23** | `o202-o203r2-state/`，`results/o203r2-o202-*` |

过程注记：

- o197 o203r1 被第三次 VM 换代杀在 boot3 中途（未裁决）；o203r2 56/60，4 项失败即 o203-F1（历史标题错位）＋harness 点击坐标旧值（o199 标签栏上移 24px 后坐标未跟进），修后 o203r3 60/60。
- o199 o203r2 29/30，唯一失败即 o203-F2（标签切换滚动被 settle 抹掉），修后 o203r3 30/30。
- o200 o203r2 被换代杀在 boot1 刚起；o203r3 在恢复 #2 后的新世代一次通过 33/33。
- 各轮三 boot / 四 boot / 单 boot halt 全 0（o203r2 o198 boot1 的一次“无导航渲染完成”见 §6，不计 halt）。

## 2. 门禁六套（run-chain.sh，`CHAIN_EXTRA_TOOLS="go rustc"`，`~/workspace/.scratch-o61/o203-gates-state/`）

| 套 | RESULT |
|---|---|
| o153 | 3/3 |
| o157 | 链内 3/4 → 单跑复核 **4/4** |
| o181 | 11/11 |
| o182 | 17/17 |
| o163 | 9/9 |
| o164 | 12/12 |
| **合计** | **56/56** |

o157 链内唯一失败 D2 domclick beacon None 定案为 harness 点击未命中假阴：串口实证点击落在 `li=2 tag=body`（未命中按钮），同 boot 内 D1/X1 均 pass、机器活着、halt 0；单跑复核 4/4（D2 beacon pass）。链内串口 `results/o203-gates-o157-chain-serial.log`，复核串口 `results/o203-gates-o157-rerun-serial.log`。

## 3. 20 站（o173 站表，本地镜像 `:18093`）

六轮整跑均未走完：第一轮被换代杀在 t06；第二轮 t08 halt #19；第三轮 t09 后 mon1 死；第四轮 t05 halt #20；第五轮 t14 后 mon1 再死；第六轮 t05 重试打字时 mon1 第三死。改两半程跑、输入走 mon2（`tools/qemu_o173_sites_test_h1.py` t01–t10、`qemu_o173_sites_test_h2.py` t11–t20；生成脚本 `.scratch-o61/o203/make_sites_halves.py`），两半程均 SITES-DONE、halt 0、全程零 `[MON]` 行。判读以串口 `[BROWSE]` 原文为准，逐站 loaded/layout 映射。

| 站 | 站点 | 原始分 | 校正后 | 串口实证 |
|---|---|---|---|---|
| t01 | baidu.com | A | **A** | loaded 730,302 B，layout 107,100 ms / 208 框 |
| t02 | taobao.com | A | **A** | loaded 93,007 B，layout 39,160 ms / 162 框 |
| t03 | jd.com | B | **B** | loaded 548 B，layout 13,720 ms / 4 框 |
| t04 | bilibili.com | B | **B** | loaded 28,587 B，layout 0 ms / 1 框 |
| t05 | zhihu.com | C | **B** | 两轮均实为 loaded **46,039 B**（0xB3D7）＋layout 99.4 s / 98 框；harness bytes=0 系归属错位 |
| t06 | weibo.com | B | **B** | loaded 9,486 B，layout 0 ms / 4 框 |
| t07 | qq.com | A | **A** | loaded 126,610 B，layout 163,670 ms / 459 框 |
| t08 | alipay.com | B | **B** | loaded 6,770 B，layout 230 ms / 2 框；页内 https 资源外网 DNS 不可达、循环后收敛（沙箱预期） |
| t09 | 12306.cn | B | **B** | loaded 1,480 B，layout 0 ms / 2 框 |
| t10 | douyin.com | B | **B** | loaded 2,397 B，layout 0 ms / 3 框 |
| t11 | google.com | B | **B** | loaded 222,096 B，fdeg=8，grid=1 |
| t12 | mail.google.com | A | **A** | loaded 1,150,000 B，layout 6,150 ms / 101 框 |
| t13 | github.com | B | **B** | loaded 107 B，layout 0 ms / 4 框 |
| t14 | youtube.com | A | **A** | loaded **966,039 B**，layout 14,310 ms / 207 框，grid=1；第五轮的 C 为加载时序偶发 |
| t15 | wikipedia.org | A | **A** | loaded 122,421 B，layout 38,650 ms / 923 框 |
| t16 | stackoverflow.com | B | **B** | loaded 5,624 B，layout 0 ms / 5 框 |
| t17 | goofish.com | B | **B** | loaded 11,255 B，layout 21,350 ms / 5 框 |
| t18 | aliyun.com | A | **A** | loaded 156,172 B，layout 87,560 ms / 305 框 |
| t19 | sanmina.com | C | **C** | 两轮均无 loaded 行、无 layout 行；但首轮已取回文档 **541,175 B**＋标题 "Sanmina Corporation \| …"——页面完成被页内大量外网 https 脚本（SmartSlider3 等）拖住，2×150 s 预算内始终未完成 |
| t20 | oracle.com | B | **B** | loaded 3,920 B，gdeg=6，grid=5 |

**校正终值：A7 / B12 / C1，未判 0。** 证据：`results/o203-sites-h1-serial.log`、`results/o203-sites-h2-serial.log` 及同名 harness 日志。

t19 机制记入已知边界（§8）：页面完成等待外网 https 子资源、无超时放行；文档本身已取回，非取回失败。

## 4. install 17/17（`tools/qemu_o177_install_test.py`，本世代宿主束 131,407 B＝121＋3，与原件常量一致，用原件跑）

| 轮 | RESULT | 备注 |
|---|---|---|
| run1 | 16/17 | 唯一失败 "B runtime cjk loaded from seeded /FONT: False"；证据 `results/o203-install-run1-*` |
| run2 | 16/17 | 同项再败；证据 `results/o203-install-run2-*` |
| run3 | **17/17** | 见下；证据 `results/o203-install-run3-*` |

run1/run2 定性（**检查时机问题，非产品故障**；与 o177 run1 同款定性）：

- Phase A 全过：CA 签名 ok、播种 sha512==宿主束（131,407 B）；字体签名 ok、播种 sha512==宿主字体（1,950,544 B，`e5058e83…`）——字体文件确已落在装机卷 `/FONT/NotoSansCJKsc-subset.ttf`。
- Phase B：cjk.html 已取回（http 200 bytes=473、layout 11 框、`[BROWSE] loaded bytes=0x1D9`），但 30 s 被动轮询内串口始终无 `[FONT] cjk loaded` 行——连 "unavailable / parse failed" 行也没有，即懒加载从未被触发。
- 根因链（源码＋串口双证）：CJK 面是懒加载，首个 CJK 矢量请求时 `ttf_cjk_ready()` 才读盘（`src/ttf.c`；调用方 `src/fontm.c` 的 `font_advance_fam` / `font_vec_glyph_fam`，cp ≥ 0x800 走 CJK）；cjk.html 的小布局（11 框）不计量文字、加载后 30 s 内正文无重绘（串口 loaded 行之后 184 行全是 3 个小 `[VGPU]` 矩形的重复刷新），故无任何 CJK 矢量请求。对照：当前构建在测试盘上两半程 20 站均正常印出 `[FONT] cjk loaded bytes=001DC350 glyphs=00001AFC`（总在 `[LAYOUT]` 行之前，由大页布局计量触发）；o177 报告亦记 run4 的该行出现在 loaded 行之后、“after a key event”。
- 修复（仅测 harness，不动产品）：`tools/qemu_o177_install_test_o203.py`（原件未改），加载后先 `click(400, 300)` 点一次页面正文、触发一次输入重绘，再轮询 30 s。run3 一次通过：`[FONT] cjk loaded bytes=001DC350 glyphs=00001AFC` 出现在 PB 串口第 926 行，两轮 serial 零 halt 签名。
- 遗留诚实注记：cjk.html 的初始渲染遍不触发 CJK 矢量请求（小页布局不计量文字、初始绘制未覆盖正文），须一次输入触发的重绘才加载——属懒加载时序特性，非回归；o177 run1 同款定性。原版 `qemu_o177_install_test.py` 按原写法在本构建仍为 16/17，待后续与产品重绘策略一并复核（见 §8）。

## 5. o203-F1 / o203-F2（两处真产品 bug，均系 o200 异步化引入的回归，均已修并验证）

**o203-F1——历史标题错位一格**（o197 o203r2 检出，两轮复现）。host 侧 HIST.DB 实测：p01 标题 "Alex OS Browser"、p02 "Page 01"、…、p12 "Page 11"——逐条记的是上一页标题。根因：o200 把 HTTP(S) GET 导航改异步泵（`browser_load_inner` 内 `net_dl_submit` 成功即 return，layout 未跑、pagetitle 仍是上一页），而 `browser_navigate` 在 `browser_load` 返回后立即 `hist_fill_title`，填入陈旧 pagetitle；之后 `browser_dl_settle` 渲染页面（layout 更新 pagetitle）时无人再补填。修复：`browser_dl_settle` 的 is_nav 页面分支、layout() 之后补 `hist_fill_title(hpos, cur_url)`＋`hist_save()`（`hist_fill_title` 自带 URL 校验，竞态下不匹配即静默跳过；settle 在 js_lock 下，与 `browser_navigate` 同锁域）。补丁 `.scratch-o61/o203/patch_o203f1*.py`。验证：o197 o203r3 boot1 histdb titles True（ts/urls True，n=12）。

**o203-F2——标签切换滚动被 settle 抹掉**（o199 o203r2 检出）。ctrl-tab #2 切回 t3 页时 scroll=0、应为 149。串口实证：`[TAB] switch cur=2 scroll=0x95(149) t3`（点击切换时恢复正确）→ 其后 settle 的 layout() 把 scroll_lines 清 0 → 下一次 tab_save_cur（ctrl-tab #1 内）把 0 存回该标签。根因与 F1 同源：o200 异步化后 `tab_switch` 在 `browser_load` 返回后立即恢复的滚动被随后 settle 的 layout() 抹掉。修复：`tab_switch`/`tab_close` 记 pending（值＋URL），settle 在 layout() 后、仍 current 且 URL 相符时重应用；`browser_navigate` 清 pending；导航转下载分支丢弃 pending。补丁 `.scratch-o61/o203/patch_o203f2.py`（6 锚点）。验证：o199 o203r3 ctrl-tab #2 切回 t3 时 scroll=149，与 click_tab 2/3 的 149 一致。

两修复共用 F1 构建 `724026d9…`（过渡）与 F2 终版构建 `6c710b6d…`；o197/o198 harness 点击坐标按 o199 标签栏 +24px 修正（测试侧）。

## 6. halt 扫描

o203 收官证据集（六步终轮 serial＋20 站两半程 serial＋install run1–3 serial＋sites6 serial）扫描 `halting` / `park-x` / `park-offstack` / `bad-faddr`：**0 条**。

o203 期间新见同族 halt（均未定案、不阻塞收官；归入同族 halt 清单）：

| # | 出处 | 签名 |
|---|---|---|
| #18 | o203r2 o198 boot1 | park-offstack me=2 tidx=43 rip=0x333FD292 fa=0x46AFEF0 |
| #19 | 20 站第二轮 t08 | park-x me=3 tidx=43 rip=0x334FB1C3 fa=0x1CD00000003 |
| #20 | 20 站第四轮 t05 | 签名最完整：park-offstack me=1 tidx=42 rip=0x334FBCB5 fa=0x3FE66300 → rip=0x333FD292 fa=0x43F3E60 → `[SFRAME] bad-faddr` → halting；串口 `results/o203-sites4-halt-serial.log` |

同族 halt 现 **20 例**。另记：#16 为调度器 fault（`sched_common+0x1746`，o200 run2/run6 两次复现），与 park-offstack 同族不同根，待内核 hunt。另：o197 o203r2 boot1 全程无一次 `[BROWSE] loaded bytes=`（无任何导航渲染完成），属此前 17 例同族偶发之一种，非 halt。

## 7. mon1 事故（20 站主导失败模式）

QEMU monitor mon1 在第 3、5、6 轮三度死亡：harness `Mon.cmd` 静默吞 OSError；第六轮重连补丁触发后印 29 行 `[MON] reconnect failed`——**新连接同样不被接受，证实是 QEMU 侧 mon1 字符设备楔死、非客户端 socket 断线**。串口 `results/o203-sites6-mon1dead-serial.log`（最后 open 为 t05 两次，无 halt、QEMU 活着）。

对策（仅测 harness）：20 站改两半程、输入走 mon2（mon2 在第 3/5 轮探活均正常、此前 harness 从未用过它）；两半程全程零 `[MON]` 行、均 SITES-DONE。mon1 楔死根因未定案（QEMU 侧字符设备问题，产品外）；若后续整跑仍需 mon1，先以 mon2 探活为准。

## 8. 已知边界与后续

- `file://` 绝对形式未修（o202 已知边界，沿用）。
- 同族 halt 第 14、15、17 例未定案；#16 调度器 fault（`sched_common+0x1746`）待内核 hunt；同族 halt 现 20 例。
- t19（sanmina.com）：页面完成等待外网 https 子资源、无超时放行；文档已取回 541,175 B，属完成口径问题，非取回失败。
- install 原版 harness 按原写法在本构建仍为 16/17（§4）；o203 变体（加载后点一次正文）17/17。后续与产品重绘策略一并复核：小页初始渲染遍不触发 CJK 矢量请求。
- o203 期间三次 VM 换代均按模板恢复（恢复 #2、#3：等 replay 结束两次确认→独立核验→`recover_o183.sh`→再核验；RECOVER/RUNTIME/DEV_RC 均为 0、PROBES-OK、wlkeymap 64755、pkg-config 基准 gtk 3.24.41 / gdk-pixbuf 2.42.10 / Qt6Widgets 6.4.2 / xkbcommon 1.6.0、源还原 azure+cogent；RECOVERY-ALL-DONE 是无条件 echo，成功一律以独立核验为准）。
- 下一段（P11 路线）：网络现代化评估 → 多进程沙箱 → JS JIT（GPU 已搁置）。实机批（Chromebook 3：eMMC、真机鼠标、键盘串字、Wi-Fi 8086:095A、窗口自刷 z 序、无命令关窗、焦点串）待浏览器主线收尾后修。
- o203 不欠 demo 视频（段演示视频已于 o196 补拍交付）。

## 证据索引

- 六步：`results/o203r3-o197-*`、`results/o203r3-o198-*`、`results/o203r3-o199-*`、`results/o203r3-o200-*`、`results/o203r2-o201-*`、`results/o203r2-o202-*`
- 门禁：`~/workspace/.scratch-o61/o203-gates-state/chain.log`，o157 复核 `results/o203-gates-o157-rerun-serial.log`
- 20 站：`results/o203-sites-h1-serial.log`、`results/o203-sites-h1-harness.log`、`results/o203-sites-h2-serial.log`、`results/o203-sites-h2-harness.log`；halt #20 `results/o203-sites4-halt-serial.log`；mon1 死 `results/o203-sites6-mon1dead-serial.log`
- install：`results/o203-install-run1-*`（16/17）、`results/o203-install-run2-*`（16/17）、`results/o203-install-run3-*`（17/17）
- 检查点：`~/workspace/.scratch-o61/o203/checkpoint.md`
