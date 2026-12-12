# Alex OS 进度（自动同步自 hunt 检查点尾部，2026-12-13）

## §79 阶段五十：o153 产品件复跑（门禁全绿后首站）

### §79.0 设计预登记（2026-12-12；落盘后再动手）

**背景**：§78.2 门禁 G1–G7 全绿，停滞定罪为 verify 武装 E4 自测窗口触发、产品链不武装。阶段三十八 o153 产品件红因 containment halt 每 boot 开火（§67.2）；处置已改修复/杀线程/丢弃（aa1–ah1），val 零 halt。本阶段回答：处置进产品形态后 o153 金丝雀是否 3/3。

**产品件构成（ajprod，derive 自 ahval 链）**：检测＋处置代码与过门禁的 val 链逐字同源，只剥离行为改变型测试触发，等价论证如下：
- **E4 自测武装关闭**：fix28f 改 product 模式（移除 sti＋自 IPI 强制窗口 hook、ipi_once=0）＋新 patch aj1 把 ARM 字面 gp_once 1→0（t1e 同款）。两处皆死代码化，不动检测/处置；源码断言 e4_gp_once=1/e4_ipi_once=1 皆 absent。
- **自测武装全撤**：hval/ival/kval/lval/mval/nval/oval/pval/rval 九个 arming 补丁不应用；自测代码留驻但 armed=0（与 zfix 主件同口径），源码断言无 selftest_armed=1。
- **ac1 观察仪器剥离**：纯记录/打印、无逻辑（其 docstring 明示），且 ahinj 链本就不带 ac1 并已过注入门禁——剥离有现成等价证据。ai1 同理不进（§78.2 仅观察仪器）；ah2 及 z2/aa2/ab2/ad2/ae2/af2/ag2 注入钩子 val 链本无，不进。
- **打印保留**：[F59FIX]/[F59KILL]/[F61DISCARD] 等处置证据行与 [F52DEL] 保留——o153 逐 boot halt/wedge/discard 计数靠它们，且产品先例保留 [F45BAD]/[HLT:] 标签；纯度口径改为：[F60 absent（ac1 已剥）、[F64INJ] absent（无注入钩子）、处置字符串 present。静默化（全链 product 模式重锚）不在本阶段——那是封版形态决策，须另行全套重验，不得与本阶段结论混用。
- 守卫 (b) sw_inflight 不撤；阶段三十修复、V9/V10/V11 检测、aa1–ah1 处置逻辑一字不动；跨 CPU 楔恢复不做（独立设计排队）。

**o153 harness**：同阶段三十八口径（run_o153_s7ajprod.sh derive 自 run_o153_s7zprod.sh，TAG/EFI/存档目录改名，判据不变）：3 跑，checks＝[boot READY, T1 GET, T2 POST]，逐跑换 build/BOOTX64.EFI、串口逐跑存档 results/o152-fix28s7aj/、末尾恢复 fix27 EFI。fix27 对照基线沿 §67.2（同 harness 3/3）；仅当产品件红时补跑 fix27 单跑区分环境与构型。

**通过判据（预登记）**：
- G1 产品构建：rc=0、纯度/武装断言全过、树还原基线核验过、记录 raw/归一化 hash（双 PE 时间戳全清零口径）与尺寸。任一 FAIL 红停。
- G2 o153 产品件：3/3 跑 RESULT 3/3 且 unlock True；逐跑 [HLT:]=0、[WEDGE]=0。任一跑 RESULT<3 或 unlock False 或 halt/wedge>0 → 红停，不加轮，补 fix27 对照单跑后报主线。
- [F59FIX]/[F59KILL]/[F61DISCARD] 逐跑计数如实记（处置行使证据），不单独判红——红只看功能面（RESULT/unlock）与 halt/wedge；浏览器降级以 T1/T2 计。
- 裁决：G1+G2 过 → o153 产品件通过（去留报主线：产品回归 o215/run-chain 排期另定）；红 → 未通过停轮，不叠修复。

**实施文件（预登记）**：patch_fix28aj1.py（E4 GP disarm）、derive_fix28ajprod.py（build_fix28s7ajprod.sh＋run_o153_s7ajprod.sh，逐锚点 assert）、s50diag/progress.log 进度落盘。发车前实查 QEMU 空闲；独立存档目录；串口先存档再清大盘。

**§79.0 订正（构建首跑锚点失败后）**：fix28f product 模式不可中链替换——hunt30 锚在 E4 hook 原文上（首跑 AssertionError 实证）。改为 fix28f verify 原样、链尾 aj1 双 disarm：ARM 字面 gp_once/ipi_once 同翻 0，hook 与 GP fire 点留驻为死代码（t1e 惯用法扩展），断言两 flag 无其他 =1 赋值。等价性不变：触发不可达，检测/处置未动。

### §79.1 执行（2026-12-12 10:13–10:33 CST）
构建首跑两锚点失败（hunt30 锚 E4 hook→§79.0 订正；aj1 fire 点多行形态订正）后 BUILD-RC=0：ajprod EFI raw `94957750b471b0ea`、双 PE 时间戳全清零归一化 `0056626c87d0ef0c`、6,872,576 B；触发纯度断言全过（无 selftest/E4 武装、ac1 absent、[F60/[F64INJ] absent、处置字符串 present），树还原基线、build EFI 恢复 fix27。
o153 产品件 3 跑（10:19–10:29）：run1 RESULT 2/3、run2 1/3、run3 1/3，unlock 3/3 True、READY 3/3 True、browser open 3/3。逐跑串口 70,640/65,829/60,592 B；[HLT:]=0/0/0、[WEDGE]=2/0/0、[F59FIX]=7/9/10、[F59KILL]=0/1/1、[F61DISCARD]=0/1/0、[F45BAD]=7/10/10、[FAULT]=0/11/0、E4-REC=0/0/0（E4 disarm 实证）。
功能面形态：表单页加载通（DHCP/TCP SYN/loaded 皆在），死在 submit 后 fetch——run2/3 GET submit 打印后无 echo 导航（DLP 止于 tag=1、SYN=1），run1 GET 通、POST submit 未打印。run2/3 [F59KILL] tid=0xB kind=kern bad=0x13（site 字段串口交错）；run1 无 kill 但 BSP [WEDGE] streak=0x3E8。fix27 对照单跑 RESULT 3/3、T1/T2 全 True——环境健康，红是 ajprod 构型本身。

### §79.2 阶段五十裁决（2026-12-12）：o153 产品件未通过（G1 过、G2 红）
**G1 ✅** 产品构建与纯度全过。**G2 ❌**：3 跑无一 RESULT 3/3（2/3、1/3、1/3），run1 另有 [WEDGE]=2。按预登记停轮，不加轮、不叠修复，o215/run-chain 不排。
**与阶段三十八对照**：halt 已根除（[HLT:]=0/0/0，三十八为每跑 1–2 次 [HLT:F52]），unlock/READY/browser-open 全通——处置把「丢 CPU」换成了「杀功能线程/楔」：kill 落 tid=0xB kern 线程后 submit fetch 不再发出，功能面仍肉眼降级。val 轮浏览器 3/4 与此同族（处置附带损伤未被 val 场景计分抓住，o153 表单路径抓住了）。
**去留**：ajprod 保留为候选（不进产品、不谈封版，fix27 仍定版）。下一候选（只建议、待主线拍板）：处置附带损伤定性——tid=0xB 身份（疑 browser/fetch worker）、bad=0x13 形状为何走 kill 而非 repair、kern 线程 repair-vs-kill 阈值与 wedge streak 在产品构型的来源；定性后再谈处置收窄。串口存档 results/o152-fix28s7aj/（产品 3 跑＋fix27 对照）与本地 s50diag/；o153-state 大盘已清；QEMU 空闲无残留。

## §80 阶段五十一：处置附带损伤定性（kern 线程 kill 与 BSP wedge）

### §80.0 设计预登记（2026-12-12；落盘后再动手）

**背景**：§79.2 o153 产品件未通过——halt 根除（[HLT:]=0/0/0），但 run2/3 [F59KILL] tid=0xB kind=kern bad=0x13 后 submit fetch 不再发出，run1 无 kill 但 BSP [WEDGE] streak=0x3E8、POST 未提交；fix27 对照 3/3。本阶段只定性、不改处置。

**定性问题（预登记）**：
1. tid=0xB 身份：什么线程、职责、为何表单 fetch 依赖它（串口线程创建/命名行＋源码 thread_create 调用点核对；tid 编号是否跨 boot 稳定）。
2. bad=0x13 帧为何走 kill 而非 repair：f59_class 分类路径逐字（bad 位定义、RF-only 判据、kind=kern 判定），run2/3 帧字段原文。
3. kern 线程 repair-vs-kill 现行阈值与误杀面：kill 对 kern 线程是否无保护（与 idle/user 处置对照）、同 bad 形状在 val 轮的频次与落点。
4. run1 BSP wedge streak=1000 与 §78 switch 楔死是否同族：产品链 E4 已 disarm（E4-REC=0），触发源是什么（wedge 行上下文、streak 阈值、与 §78 机制逐项对照）。

**证据顺序**：s50diag 离线分析＋源码/补丁核对优先；不够再补观察轮（只加打印、不改逻辑，发车前实查 QEMU 空闲、独立状态目录、串口先存档）。裁决 §80.x：定性结论＋处置收窄建议（只建议待主线拍板）；不改阶段三十修复/检测/处置，守卫 (b) 不撤，不谈封版，fix27 仍定版，不排 o215/run-chain。

### §80.1 离线分析（2026-12-12；s50diag＋补丁/源码核对，未补观察轮）
- **bad=0x13 全是 RF-only**：三跑撕裂帧 bad 分布 0x13×21/29/32（另 0x14×1），[F45BAD]=7/10/10 与 [F59FIX]+[F59KILL] 逐一对应；帧 rip=0x2D05C1D5 cs=0x08 fl=0x10206→修复 0x206，f59_class=1（aa1 逐字：cs/rip 窗口合法、清 RF 后 fl 合法）。**kill 不是分类结果，是同 fa 修复预算升级**：aa1 f59_fix_budget 同 fa 修 >8 次落 [F59ESC] replay-budget-exceeded→f59_kill_current。run2/3 victim fa 各修满 8 次、第 9 次交付被杀（串口 [F59ESC] 原文在案）；run1 tid=0xA 修 7 次未达阈、无 kill。
- **预算无衰减＝长命 kern 线程必死**：f59_fix_fa[8]/cnt 只增不减、槽位不回收；修复只清 live 帧、saved[] 副本 RF 不清（aa1 注释自述 replay 成因），每次 switch-in 再交付。预算原为 stage-40 紧回路（同 fa 153×）设防，但产品形态下复发摊在正常调度里、线程两次修复间有真实进展（run1 GET 全程完成伴 7 次修复），计数不分回路与进展——saved 帧沾 RF 的长命 kern 线程 8 次 switch-in 后必被杀，与帧是否深撕无关。
- **victim 身份**：kind=kern＝tid≥0 无 proc（aa1 逐字）；tid 跨跑不稳（run1 0xA、run2/3 0xB，rend tid 亦 6/9/8 漂移，svc waiter churn 所致），fa run1/run3 同为 0x4F5B9A0。submit 打印在 rend 线程（browser_rend.c sbx_submit_resolve），其后 rend 发 SBX_HOST_ACT、host 侧 sbx_host_drain（present 线程）执行 fetch——kill 紧随 submit 打印、fetch 不再发出，victim 是浏览器单例 kern 线程对（rend/present）之一，两者皆无 respawn，杀任一即表单链断。离线证据定不到名字（th[].name 未打印、本地 map 陈旧不作符号定罪）；名字不影响机制结论，确切身份需观察打印（F59KILL/FIX 带 th name）一轮可定。
- **run1 wedge**：BSP cpu0 sw_inflight[0]=1 粘滞、vec=0x52（撕裂值、非真向量，stage-45 KF 同值）[SWHIT]×32、streak=1000、[WEDGE]×2，其余 CPU 活（VGPU flush 续），form-post 页能开但 POST submit 不打印——BSP 守卫连退活锁饿死 UI/host 路径。ae1 同步清 sw 只挂在 discard 路径，run1 [F61DISCARD]=0、恢复无从触发。与 §78 不同族：§78 是 switch 窗口外层 IF=0 楔死不再入、streak 永不触发、E4 武装触发；run1 是守卫连退活锁（§71 boot1 族），且 E4 已 disarm（E4-REC=0）——**自然撕裂同窗楔死在产品构型实证**，§78「未排除」项落地。

### §80.2 阶段五十一裁决（2026-12-12）：附带损伤定性成立——预算升级误杀＋自然 wedge
**定性**：o153 红不是处置分类错，是两条处置附带损伤：①RF-only 帧同 fa 修复预算（8 次、无衰减、不清 saved 副本）把长命浏览器 kern 线程判死刑，run2/3 第 9 次交付升级 kill，表单 fetch 链断；②run1 BSP 守卫连退活锁（sw 粘滞＋vec 撕裂 0x52），discard 挂载的 sw 清理未被触发，POST 饿死。halt 根除结论不变（[HLT:]=0/0/0）。
**处置收窄建议（只建议、待主线拍板）**，按根因序：(a) 修复时同步清 saved[] 副本 rflags RF（或 switch-in 归一化 saved fl，与阶段三十 uf[19]=0x202 同口径）——断 replay 源，预算回归紧回路保险本义；(b) 预算加进展衰减（两次修复间隔超阈/线程有 switch 进展则清零），防正常调度累积误杀；(c) kern 单例线程（rend/present/shell/beat）ESC 豁免、RF-only 无限 repair（RF 本身无害、自清），kill 只留深撕；(d) wedge 侧：streak 阈值强制清 sw＋重调度（§71 候选 1 未落地部分），或 discard 外的 sw 粘滞看门狗——跨 CPU/IF=0 形态仍须独立设计。单抬预算数字只推迟误杀、不治根，不建议。
**去留**：未改检测/处置，守卫 (b) 未撤；fix27 仍定版，不谈封版，不排 o215/run-chain。证据 s50diag 离线足够、未占 KVM（实查空闲）；victim 确切名字待观察打印轮（可选，不挡 (a)–(c) 决策）。

## §81 阶段五十二：修复清 saved[] RF＋streak 强制清 sw，o153 复跑
### §81.0 设计预登记（2026-12-12；落盘后再动手）
**前提（主线已拍板，§80.2）**：采 (a) 修复同步清 saved[] RF＋(d) streak 阈值强制清 sw；(b) 预算衰减可选；(c) kern 单例豁免不做；单抬预算不做。不改阶段三十修复、V9/V10/V11 检测；守卫 (b) 本体不撤；fix27 仍定版；o153 不过不排 run-chain。
**(a) ak1 落点**：sched.c 新 helper `f65_clear_saved_rf(fa)`——扫 th[]＋idle_ctx[]，以 frame_addr==fa 或 park_tmp 地址==fa 定位归属线程，清 saved[19]/park_tmp[19] 的 RF 位（仅此一位）、saved_sum=frame_sum(saved) 重算（不重算会触发 [SFRAME] corrupt-at-replay halt）；fa==frame_addr 时 home_sum 同步重算（live 帧 RF 已由修复清掉，校验和须跟随我们自己的改动）。interrupt.c f59_dispose 修复分支清 live RF 后同步调用，[F65SAVCLR] site=v9/v10 打印（cap 64，含 tid/命中与否）。另加 switch-in staging 落点：saved[]→park_tmp 拷贝前若 saved[19] 带 RF 先清 saved＋重算 saved_sum 再拷贝，[F65SAVCLR] site=stage——replay 源在交付前即断，修复落点覆盖已交付形态，两落点同一 helper 语义。安全性：saved[] 归属由 fa 精确匹配（frame_addr/park_tmp 均为 per-thread 独占地址，无别名）；只清 RF 一位，与阶段三十 clone/fork uf[19]=0x202 归一化同口径（RF 自清、无指令断点）；误清面＝归属线程 saved 帧少一个本应自清的位，无其他字段动。**(b) 不做**：(a) 断 replay 源后同 fa 修复不再累积，预算回归紧回路保险本义，衰减无必要且引入 tick 依赖。
**(d) ak1 落点**：sched.c 守卫连退分支 streak 计数后，streak 达 128 强制 sw_inflight[me]=0＋streak=0，[F65SWCLR] me/streak/tgt 打印（cap 8/CPU）。阈值论证：streak 只在无 normal entry 间隔时累积（normal 路径清零），合法 switch 窗口（unlock→switch_exit，微秒级）内连退次数有界于中断率×窗口长，128 次连退无一次 normal entry ⇒ 外层尾已死（§71 活锁 streak 10000、o153 run1 1000 均远超）；清的是粘滞残留非守卫本体。状态一致性沿 §74 五点：①outer tgt=cur_cpu[me] 已被外层覆写，清 sw 后首个 normal entry 以 cur=tgt 正常 park/pick，不双跑（tgt on_cpu=me 已置）；②ocur saved[] 已 park，清 sw 不触碰；③sched_lock 外层已 unlock、sw 同 CPU 单写者、守卫分支 IF=0 上下文，清除与 iretq 间无嵌套；④park_tmp staging 下次从 saved[] 全量覆写，无残留消费者；⑤cur 为合法 tgt/idle，cur-mismatch 哨兵不误报。残余风险：外层尾若在 128 连退后奇迹复活会 switch 到 stale tgt——streak 语义下该形态即活锁本身，强制清是唯一恢复路，后果有界且打印留痕。
**定向注入 ak2（verify-only，syscall 996）**：shape=9 saved-RF replay：arm 后该 tid 每次 park 落盘后 saved[19]|=RF（重算 saved_sum），共 12 次——无 (a) 时第 9 次修复 ESC 杀线程；须 [F65SAVCLR]≥9、零 [F59ESC]/[F59KILL]、probe 存活 P234-SAVRF-OK。shape=10 sw 粘滞：置 sw_inflight[me]=1（无外层尾）后 probe 连 yield，streak 达阈须 [F65SWCLR] 且调度恢复、probe 存活 P234-SWCLR-OK。probe234 追加两步，原步不动。
**构建/运行**：akinj←ahinj＋ak1＋ak2；akval←ahval＋ak1；akprod←ajprod＋ak1（derive 逐锚点 assert）。独立状态目录、串口先存档 results/、打字阶段三十六定式、发车前实查 QEMU 空闲、进度 s52diag/、裁决后清大盘。
**门禁**：G1 自测 F52/F57/F59 TEST PASS 每 boot（inj＋val）；G2 定向 savrf/swclr 各 ≥2 inj boot 行使＋存活＋零 ESC/kill（savrf 步）；G3 既有定向不回退（RF/deep/win/idle/kf/errkf/swwin/veckf/orphan/lock/bskf 标记齐）；G4 val 零 [HLT:KF]/[HLT:F59IDLE]/[HLT:F52]/[WEDGE]（[F65SWCLR] 后恢复不计 wedge 红，但须记录）、修复总数≥2、浏览器 open 逐 boot 记录；G5 串口有界 inj<128KB/val<256KB；G6 o153 产品件沿 §79：3/3 RESULT 3/3、unlock True、逐跑 [HLT:]=0/[WEDGE]=0，红停补 fix27 对照单跑。
### §81.1 执行（2026-12-12）
构建 akinj/akval/akprod rc=0（akprod 首跑 derive 误改 aj1 grep 模式 FAIL、订正重建 rc=0）；EFI raw 前缀 akinj `6bc78e399e9e3491`、akval `0b70455b4cd7ff0a`、akprod `d5cb91e98aa2473f`。定向 akinj 1×4：boot1/2/4 P234-PASS×2＋DONE×2，[F65SAVCLR]=24/25/24（12 植物×2 跑全清）、[F65SWCLR]=2/2/2、SAVRF-OK/SWCLR-OK 各 2、[F59ESC]=0、既有十步标记全 2；boot3 probe 早期未完成（RF10 步后停，kill=1，串口 41,198 B，同 ahinj r1 boot3 形态）。[WEDGE]=2/2/2 为 swsticky 注入 streak 100 打印、128 强制清恢复。val akval：boot1 浏览器 open True 但 [HLT:KF]=1（fix=5、savclr=3、kill=0、wedge=0），boot2 浏览器 open False、串口 17,386 B 停滞 34 分钟按纪律杀 QEMU、harness 空转后停轮（rc=3 NO-RESULT），boot3/4 未跑。o153 akprod 三跑 RESULT 1/3、2/3、1/3，unlock/READY 3/3；逐跑 fix=8/10/8、kill=1/1/1（kern tid=2/0xA/2、bad=0x13、site=v10）、esc=1/1/1、**savclr=0/0/0**、swclr=0/0/1、wedge=0/0/1、hlt=0/0/0、discard=0；fix27 对照单跑 RESULT 3/3，环境健康。
### §81.2 阶段五十二裁决（2026-12-12）：定向行使成立，val/o153 未通过——(a) 产品未接合
**G1 ✅** 自测每 boot PASS（inj＋val boot1/2）。**G2 ✅** savrf/swclr 各 3 boot 行使存活、零 ESC（savrf 步）。**G3 ✅** 既有定向十步不回退。**G4 ❌** val boot1 [HLT:KF]=1＋boot2 停滞停轮。**G5 ❌（口径）** inj 串口 140–231 KB 超预登记 128 KB，但 ahinj 基线同量级（134–214 KB），非本阶段回退，门槛口径待主线重定。**G6 ❌** o153 无一 3/3。
**关键定性**：(d) 行使成立（定向 swclr 恢复、o153 run3 自然 swclr=1 后 wedge 只 1 次未楔死）；(a) 定向成立但**产品未接合**——o153 修复 fa=0x49EEA50（tid=2、fl0=0x10202）同 fa 连修 8 次后 ESC 杀 kern 线程，savclr 全程 0：fa 既非归属线程 frame_addr 也非 park_tmp，归属匹配落空，staging 落点亦未触发（saved[19] 无 RF 或 staging 不走该线程）。replay 副本不在 saved[]/park_tmp 两处假设内，下一候选：按 tid 归属清（dispose 已知 sched_current_tid）或先定性 fa 槽位归属（gate snapshot/pris/per-CPU slot）再定落点。val KF 与 boot2 停滞为既有族（KF 签名漏、早期停滞），非 ak1 引入证据。去留：ak1 保留候选不进产品、不谈封版，fix27 仍定版；o153 不过不排 run-chain。串口存档 results/o152-fix28s7akinj/、o152-fix28s7akval/、o152-fix28s7aj/（akprod＋fix27ctl）；状态大盘已清，QEMU 空闲。

## §82 阶段五十三：replay fa 槽位归属定性
### §82.0 设计预登记（2026-12-12；落盘后再动手）
**问题**（§81.2）：o153 akprod 修复 fa=0x49EEA50（tid=2、fl0=0x10202、site=v10、path=0）同 fa 连修 8 次 ESC，savclr=0——fa 既非任一线程 frame_addr 也非 park_tmp（ak1 全表精确匹配落空），staging 清亦未触发。离线复核串口（results/o152-fix28s7aj/s7akprod-run1）：[F45BAD] rip=0x2D05C1D5 cs=8 rsp=fa+0xB8 ss=0x10，bad=0x13（word19 RF）；fa mod 4096=0xA50，栈顶帧槽 frame_addr≡0xF50（st+1MiB−176），fa=frame_addr−0x500 若同栈。V10 fa 即 gate pop（E2）时活帧地址 faddr，path=0 为 gate_hsp≤0 无快照分支。
**候选归属与判别证据**：
1. 当前线程内核栈上嵌套/深层中断帧槽（frame_addr 以下固定深度）：fa 落 cur stack_base..+1MiB 内、距栈顶偏移恒定 → 命中。
2. 其它线程/idle 栈槽：fa 落某非 cur 线程栈区间 → 命中（归属 tid≠cur tid）。
3. &th[tid].saved[0] 本体（ak1 未查此址）：fa==&saved → 命中。
4. gate snapshot/pris 槽本体或其记录 fa：fa==&gate_w/pris_w 槽，或 gate_fa/pris_fa 表内有 fa 记录（快照认领此 fa）→ 命中。
5. per-CPU ISR/IST 栈槽：以上全落空且 fa 不在任何线程栈区间 → 剩余候选。
**观察打印（al1，只加打印不改检测/处置/守卫）**：f59_dispose RF 修复分支调用 f66_fa_probe(fa)（sched.c，cap 24）：[F66FA] fa/tid/cur frame_addr/park_tmp/&saved/stack_base、saved[19]/park_tmp[19]、fa 词与 cur saved[]/park_tmp[] 逐字 diff mask、全表扫描命中（frame_addr/park_tmp/&saved 等址、栈区间包含 owner+距顶偏移）；interrupt.c 同点 [F66GATE] gate_hsp/pris_sp、gate_fa/pris_fa 认领与槽址等址命中。判读：同 fa 连修样本 ≥2 次打印一致即定罪归属；saved[19]/park_tmp[19] 是否带 RF 同步回答 staging 清为何未触发。
**轮次**：alprod（akprod 链+al1）o153 3 跑复现（§81 样本出自此场景）；3 跑无同 fa 连修（≥2）则 alval o215 1×4 补一轮，仍无记 INCONCLUSIVE 不无限加轮。发车前实查 QEMU 空闲、独立状态目录、串口先存档 results/o152-fix28s7al/、停滞杀 QEMU 按 live PID（§81 纪律）。
**不碰**：阶段三十修复、检测与处置逻辑、守卫 (b)；不谈封版 fix27 仍定版；不排 run-chain。
### §82.1 观察轮（2026-12-12）
alprod（akprod 链+al1，EFI 589e24750cada5c5）o153 3 跑：RESULT 3/3、1/3、2/3。串口存档 results/o152-fix28s7al/（备用机）三份。F59FIX=7/13/9，F66FA=7/13/8（run3 一行串口交错撕裂），SAVCLR=0/0/0，ESC=0/1/1（fa=0x4F5B9A0、tid=11，两跑同槽），KILL kern tid11×2＋idle×1，WEDGE=0。run2 首样本逐字复现 §81 样本：fa=0x49EEA50、cur=2、faddr=0x49EDBA0、stk=0x48EF000、offtop=0x5B0。
### §82.2 阶段五十三裁决（2026-12-12）：fa 归属定罪——当前线程内核栈活帧槽
**定罪（候选 1）**：28/28 样本 owner==cur（fa 落当前线程 stack_base..+1MiB），距栈顶 offtop 按调用路径恒定（0x220/0x5B0/0x660/0x9D0/0x11E0/0x1210/0x1250），同 fa 连修即同栈槽被 successive 中断复用（run2/run3 fa=0x4F5B9A0 各 8/7 次后 ESC）。exact 等址仅 12/28 且全为 frame_addr==fa（park 时 frame_addr 更新为活帧址后才等址），park_tmp/&saved 等址 0。sav19/park19 全样本 ∈{0x202,0x206}、**从不带 RF**——saved[]/park_tmp 不是 replay 源，ak1 (a) 清 saved 与 staging 清在产品结构性不接合（SAVCLR 三跑 0 与此一致），按 tid 清 saved 同样无物可清。gate/pris 全落空：hsp=0、psp=8（pris 满）、gclaim/pclaim/gslot/pslot 全 −2（28/28）。候选 2/3/4/5 排除。
**推论**：同 fa 预算数的是同栈槽的新鲜投递、非同一帧 replay，ESC 误杀健康 kern 线程（tid11 两跑）。RF 载体不在任何帧副本里，只在活 RFLAGS/同栈外层帧中（修复清内层帧、iret 后外层带 RF 恢复、下一次中断再推 RF，与同槽复现形态一致；外层帧载体待观察证实，不记实锤）。
**落点建议（只建议、待主线拍板）**：①预算改革——RF-only 修复间有进展（cur switches/tick 推进）即重置同 fa 预算，或 sav19/park19 干净时不对 RF-only ESC；②载体观察——修复时扫 cur 栈 fa 以上找带 RF 的外层帧尾字，证实后再谈同栈清 RF；③ak1 (a) 两清点保留无害但不作产品接合依据，(d) streak 清 sw 不受影响。去留：al1 观察件不进产品、不谈封版，fix27 仍定版；o153 未过不排 run-chain。QEMU 空闲，build EFI 已还原 fix27。

## §83 阶段五十四：预算改革（RF-only 不 ESC）＋载体扫描观察
### §83.0 设计预登记（2026-12-12；落盘后再动手）
**前提（主线已拍板，§82.2）**：①预算改革——RF-only 修复永不 ESC 杀线程，非 RF-only 类预算加进展重置；②载体扫描观察（修复时扫 cur 栈 fa 以上找带 RF 外层帧尾字，只观察不清除）；ak1 (a) 保留无害、(d) 不动。不改阶段三十修复、V9/V10/V11 检测；守卫 (b) 不撤；fix27 仍定版；o153 不过不排 run-chain。
**现状核对（源头）**：ESC 只有一处——aa1 f59_dispose 的同 fa 修复预算（>8 次）升级，作用对象只有 RF-only 类（class1）；非 RF-only（class2 深撕）现行即直接 kill、无预算。§82 定罪后预算语义已变：同 fa 计数数的是同栈槽新鲜投递（健康 kern 线程 8 次调度后被误杀），不是同一帧 replay；stage-40 的 153x 紧回路与 o153 的摊开复发在计数上不可分，靠进展信号分。
**am1 落点（interrupt.c＋sched.c，ak 链尾）**：
- RF-only 判定口径不变（f59_class==1：唯一异常字 word19 的 RF 位、清 RF 后 f52_fl_ok、rip/cs/ss 全合法）；class1 恒修复、永不 ESC。预算计数保留作观察：同 fa 计数跨过 9（旧 ESC 点）打印 [F67ESCX] fa/cnt/tid 一次（每重置周期一次），[F59ESC] 打印路径退役。
- 进展重置：预算槽记上次修复 tick（sched.c f67_tick() 读 tick_count，约 10ms/格）；同 fa 修复间隔 ≥8 tick（80ms）⇒ 修复间有真实进展（o153 复发间隔秒级），计数重置为 1；紧回路（stage-40 153x、间隔 µs–ms 级）不重置、计数照常累积并触发 ESCX 留痕。非 RF-only 类处置不变（class2 直接 kill 即升级本体）；其「预算」即此计数＋进展重置的观察面，kill 路径不加新门。
- 载体扫描 f67_carrier_probe(fa)（sched.c，修复点调用、cap 24 打印）：扫 cur 栈 (fa+176 .. stack_top-8) 逐 qword，候选＝RF 置位 ∧ f52_fl_ok_pub(w&~RF) ∧ 前一字 cs∈{0x08,0x1B} ∧ 前二字 rip 非零 canonical（外层帧 word19/18/17 形态）；[F67CAR] fa/tid/hits/firstoff。只观察不清除。hits>0 ⇒ 同栈外层帧载体实证；恒 0 ⇒ 载体在活 RFLAGS 或扫描形态外。
**定向（probe234 追加一步，内核注入复用 aa2）**：ESCX 步——12 次 {syscall(998,10) 注册 V10 RF 撕裂；syscall(39)}，同 syscall 深度同 fa 连修 12 次（旧预算第 9 次 ESC 杀 probe）；须 P234-ESCX-OK 存活、零 [F59ESC]、同 fa [F59FIX]≥9，[F67ESCX]≥1 预期（进展重置若触发则以同 fa 修复计数为行使证据并记录）。非 RF-only 升级行使＝既有 deep/win 形状 child 被 kill（P234-DEEP-OK/WIN-OK）不回退。
**构建/运行**：aminj←akinj＋am1；amval←akval＋am1；amprod←akprod＋am1（derive 逐锚点 assert；al1 观察件不进 am 链，载体扫描替代）。probe234.c 追加 ESCX 步后 musl-gcc 重编 /tmp/p234bin（备用机）。独立状态目录、串口先存档 results/o152-fix28s7am*/、打字阶段三十六定式、发车前实查 QEMU 空闲、进度 s54diag/、停滞杀 QEMU 按 live PID（§81 纪律）、裁决后清大盘。
**门禁**：G1 自测 F52/F57/F59 TEST PASS 每 boot（inj＋val）；G2 定向 ESCX 步 ≥2 inj boot 行使存活＋零 ESC/kill（该步）＋既有十一步标记不回退（RF/deep/win/idle/kf/errkf/swwin/veckf/orphan/lock/bskf/savrf/swclr）；G3 val 零 [HLT:KF]/[HLT:F59IDLE]/[HLT:F52]/[WEDGE]（[F65SWCLR] 后恢复记录不计红）、修复总数≥2、浏览器 open 逐 boot 记录；G4 串口有界 inj/val 与 ah/ak 基线同量级（§81.2 G5 口径问题沿用记录、不事后改门槛）；G5 o153 产品件沿 §79：三跑 RESULT 3/3、unlock True、逐跑 [HLT:]=0/[WEDGE]=0，红停补 fix27 对照单跑；G6 载体扫描样本数与 hits 逐跑记录（观察项，不作红绿）。
### §83.1 执行（2026-12-12）
构建 aminj/amval/amprod rc=0（EFI 前缀 aminj 首版 `bafc35a0390a0fe0`、amval `798a81d9f6b7f8f1`、amprod `1332e6a6f35b4a62`；aminj 加 am2 后重建 `c08d8149ed1550ed`）。定向步迭代四版：998 重注册＋syscall/忙等（v1–v4，父/子线程）V10 撕裂全不触发（f59inj 恒 3/boot——V10 只在稀有 epilogue 交付落地）；v5 改 am2 内核注入（syscall 996 shape=11，aa2 机制 left=12、V9 每交付撕裂）一次行使。定向 aminj 1×4 RESULT 4/4 P234-PASSx2：逐 boot fix=26/28/28/27、escx=2/2/2/2、esc=0、kill=4（deep/win child）、既有十一步标记齐、hltkf boot1=1（既有族）、wedge=2 为 swsticky 注入。val amval 1×4：浏览器 open 3/4（boot4 False，harness RESULT 14/56 nav 降级），逐 boot fix=2/3/14/2、kill=0、escx=0/0/1/0、discard=1/1/1/0、swclr boot4=1（wedge=1 后恢复）、halt 全零。o153 amprod 三跑 RESULT 3/3、3/3、3/3，unlock/READY 3/3；逐跑 fix=4/36/17、kill=0/0/0、esc=0、escx=0/2/0、wedge=0、hlt=0——run2 两次 ESCX 恰落在 §81 样本 fa=0x49EEA50 tid=2 与 §82 样本 fa=0x4F5B9A0 tid=11，旧预算必杀样本现豁免存活。载体扫描：inj 93 样本 hits>0 共 2、val 20 样本 hits>0 共 3（boot2 2/3、boot3 1/14）、o153 44 样本 hits 全 0——同栈外层帧形态偶见（残帧亦可同形），载体未定罪。串口存档 results/o152-fix28s7aminj/、o152-fix28s7amval/、o152-fix28s7am/（备用机）；状态大盘已清，QEMU 空闲，build EFI 已还原 fix27。
### §83.2 阶段五十四裁决（2026-12-12）：预算改革行使成立，o153 产品件通过
**G1 ✅** F52/F57/F59 TEST PASS 每 boot（inj＋val 8/8）。**G2 ✅** ESCX 步 4 boot 行使（escx=2/boot、子线程存活、零 ESC）、既有十一步不回退、deep/win kill 升级照常。**G3 ✅** val 零 halt、wedge 仅 boot4 swclr 恢复一例、修复 21、浏览器 3/4 记录。**G4 ✅（记录口径）** inj 串口 136–298 KB、val 83–243 KB，与 ah/ak 基线同量级。**G5 ✅** o153 三跑全 3/3、逐跑 halt/wedge/kill 全零——§79 以来首次产品件通过，附带损伤（预算误杀）根除实证。**G6 记录** 载体扫描 hits 偶见未定罪（见 §83.1），不作红绿。
**去留**：am1 保留为候选（预算改革＋载体观察；载体打印 cap 24 进产品与否待主线定），am2 仅 inj；不谈封版，fix27 仍定版。下一候选：①产品回归＋run-chain 排期（o153 已过）；②载体 hits 形态深挖或观察打印剥离；③跨 CPU switch 楔恢复（§78 挂账）。

### §84.0 阶段五十五预登记（2026-12-12；落盘后再动手）
**产品形态 anprod**：amprod 链（aa1-ab1-ad1-ae1-af1-ag1-ah1-aj1-ak1 检测＋处置全套、E4 双 disarm、九自测武装全撤、ac1/ai1/ah2 及注入钩子不进、处置证据打印保留）仅一处变更——am1 换 an1：预算改革原样（RF-only 永不 ESC、进展重置、[F67ESCX] 证据打印保留），载体扫描 f67_carrier_probe 及其 [F67CAR] 打印整体剥离（主线拍板：不进产品，inj/val 变体保留观察）。等价论证：探针 observe-only、从不清位，副作用仅串口打印＋cap 计数；剥离只减少修复路径扰动，不改检测/处置/守卫 (b)。纯度断言：[F67CAR] 字符串缺席、[F67ESCX] 在场、无 selftest/E4 武装、ac1 缺席。构建 build_fix28s7anprod.sh（amprod 脚本派生），产物 KERNEL-fix28s7anprod.EFI，所验即所封。
**回归范围（备用机 KVM，anprod EFI 置 build/BOOTX64.EFI）**：run-chain 单链（独立状态目录 s55-chain-state，CHAIN_EXTRA_TOOLS 带参，日志目录先建）按预计耗时升序：o163（TLS1.2）→o164（TLS1.3）→o157（JS DOM/XHR）→o181（cookie/localStorage）→o182（async fetch/XHR）→o153（表单）→o215（流媒体 4 boot，最长压尾）；链外 o153 再跑 2 次凑 §83 三跑口径，每跑串口先存档 results/o152-fix28s7an/ 再跑下一跑（o153 harness 自清状态目录）。已过检查点不重跑（链 marker 口径）。
**判据**：每测 RESULT x/x PASS；串口 [HLT:]=0 为硬线，kern 线程 kill/[F59ESC] 出现即红；wedge 经 swclr 恢复记记录不判红（§83 G3 口径）；浏览器 nav 降级记录。单测超时帽：o215 90 分钟、其余 30 分钟，串口停滞超帽按 §81 纪律按 PID 杀 QEMU、停轮存档、不事后改口径。
**fix27 对照口径**：anprod 任一测 FAIL 时同测换 fix27 EFI 复跑一次，区分回归与环境；全绿则不跑对照（§79/§81 已有 fix27 o153 3/3 基线）。
**去留预登记**：全绿→封版就绪评估报主线（本阶段不封版）；任一红→按对照结果定性，不排封版。跨 CPU switch 楔恢复（§78）、载体未定罪、hunt-C 首个 RF 创造子仍挂账，封版决策时一并呈报。
### §84.1 执行（2026-12-12）
anprod 构建 rc=0，EFI 631f04a201271ab8、6,873,600 B，纯度断言全过（[F67CAR] 缺席、[F67ESCX] 在场、无武装）。首发链以 lilong 身份跑、状态目录 root 属主致七测瞬间 rc=1（环境问题、非裁决样本），sudo（HOME=lilong）重发同链。链（17:09–17:53）：o163 9/9、o164 12/12、o157 4/4、o181 11/11、o182 9/17、o153 3/3、o215 59/60；o153 补跑 run2/run3 均 3/3。存档串口计数：o157/o163/o164/o181/o153×3/o215 四 boot [HLT:]/[WEDGE]/[F59KILL]/[F59ESC] 全零，[F59FIX] 合计 20/64/64/15/72/134，[F67ESCX] o164×9、o215×3，[F67CAR]=0。o182 链串口未存档即被对照覆盖（布局误判，harness 日志在 s55-chain-state 保留：a4 beacon none、a5/a6 nav 失败、halt signatures=1）。
fix27 对照（预登记）：o182 17/17、o215 60/60。anprod 复跑定性：o182 17/17（链样本不可复现）；o215 45/60——boot4 串口 18:42 后停滞（尾：[F57V11] bad=0x11 后 [F61DISCARD] site=v11，hlt/wedge/kill 计数零），nav 全 False 走完预算。串口存档备用机 results/o152-fix28s7an/（23 文件），状态大盘已清，QEMU 空闲，build EFI 已还原 fix27。
### §84.2 阶段五十五裁决（2026-12-12）：产品回归未全绿，不排封版
五测全绿（o163/o164/o157/o181/o153×3），o182 链 9/17、o215 链 59/60 按 §84.0 判红；fix27 对照两项全绿。复跑显示 o182 红为单样本降级（复跑 17/17），o215 红可复现且加重（59/60→45/60，boot4 discard 后停滞）——长浏览器负载下 anprod 降级/停滞样本 2 例（o182 链、o215 复跑 boot4），fix27 对照零例，样本量不足以定罪回归，但封版就绪评估为否。an1/anprod 保留候选，fix27 仍定版。下一候选：①o215 boot4 停滞定性（discard 后输入/调度面，§78 switch 楔族对照）；②降级率对照（anprod vs fix27 o215/o182 多跑）；③跨 CPU switch 楔恢复（§78 挂账）与①合并评估。
### §85.0 阶段五十六预登记（2026-12-12；落盘后再动手）
**o215 boot4 停滞离线定性（证据：results/o152-fix28s7an/o215-anprod-rerun-boot4-serial.log，417 行/33,904 B）**：尾序 [F57V11] bad=0x11 rip=0x202 cs=8 fl=0x10002 → [F61DISCARD] site=v11 me=2 n=1 sw=1 rel=0 lk=0 → [USB KEY]×2 → [F48PARK] SUM me=2 → 全机静默（无 [F64HB]、无 VGPU、无 USB）。末 HB tick=0x1082，h2/h3 推进中、lk=0；h0=0 为各 boot 常态非 BSP 停。计数 HLT/WEDGE/KILL/ESC/ESCX/SWCLR 全零，SWHIT=1，FIX=10。链 boot4（59/60）discard=0、4,104 行；复跑 boot1–3 discard=0 全健康——discard 与停滞同现且仅此一例。
**族对照**：非 §80 守卫活锁族（无 SWHIT 风暴/streak/[WEDGE]，且非「其余 CPU 活、单面饿死」而是全机输出静默）；近 §78 switch 楔族（外层上下文放弃后 IF=0 楔死）但触发点是 v11 discard 本身、且 me=2（AP）却 HB 全停，不同于 §78「楔 AP 则 HB 推进」。工作假说：discard 放弃的外层上下文持有全机共享资源（或 beat/输入/present 链同挂被弃上下文），rel=0 提示释放路径未走；离线证据不足以定罪具体资源，不记实锤。跨 CPU 楔恢复（§78 挂账）与本例合并评估的必要性由降级率对照结果决定。
**降级率对照设计**：o215 两臂各 N=3 跑，交替顺序 anprod/fix27×3 防环境漂移；每跑独立存档 results/o152-fix28s7ao/（harness 日志＋四 boot 串口），跑前实查 QEMU 空闲、EFI 哈希核对（anprod 631f04a2…、fix27 07f59b6d…）。单跑帽 2,100 秒（健康基线约 750 秒；§55 降级跑约 4,800 秒系 nav 重试烧预算），超帽按 §81 纪律按 PID 杀 QEMU＋harness、存档、该跑记降级，不事后改口径。降级定义：RESULT<60/60，或超帽被杀，或任一 boot 串口停滞伴 nav False。既有样本：anprod 2 跑 2 降级（59/60、45/60），fix27 1 跑 0 降级。
**判据**：新跑 anprod 降级 ≥2/3 且 fix27 0/3 → 定罪 anprod 回归（机制样本＋率差双证据），下一步跨 CPU 楔恢复与 discard 资源释放合并设计；anprod ≤1/3 且 fix27 0/3 → 不定罪、延长 +2 跑/臂一次再判；fix27 降级 ≥1 → 基础率/环境因素，不定罪 anprod 专属回归。任一结果 fix27 仍定版、本阶段不封版。
### §85.1 执行（2026-12-12）
对照 20:02–22:00 备用机 KVM 交替六跑，单跑帽 2,100 秒无一超帽，串口存档 results/o152-fix28s7ao/（36 文件），build EFI 已还原 fix27（07f59b6d…），QEMU 空闲。传输事故一例：tailnet 隧道在 1.3 MB 检查点直传时断裂、备用机副本截断至 4,581 行，已走直连 18822 gzip 全量恢复、md5 双边一致后才发车。
新跑 RESULT：anprod 50/60、58/60、54/60（降级 3/3）；fix27 60/60、59/60、56/60（降级 2/3）。含 §55 既有样本：anprod 五跑 59/45/50/58/54 降级 5/5、均值 53.2；fix27 四跑 60/60/59/56 降级 2/4、均值 58.75。anprod 签名合计（新跑 12 boot）：[HLT:]=2、[WEDGE]=3、[F59KILL]=3、[F61DISCARD]=1、[F65SWCLR]=3、[F59ESC]=0；fix27 无处置仪器、签名不可比，降级均为 nav 项丢失、无停滞跑。
### §85.2 阶段五十六裁决（2026-12-12）：降级有基础率，anprod 专属回归不定罪；严重度不对称挂账
按 §85.0 预登记判据：fix27 新跑降级 2/3 ≥1，o215 长浏览器负载本身有基础降级率（fix27 均值 58.75、半数跑丢分），率差不足以定罪 anprod 专属回归，不事后改口径。但严重度不对称是实测事实：anprod 五跑全降级、均值低 5.5 分，且带 [HLT:]/kill/wedge/discard 后停滞等处置相关签名，fix27 降级止于 nav 丢分。o215 boot4 停滞定性维持 §85.0：非 §80 守卫活锁族，近 §78 switch 楔族但 discard 触发、全机静默，资源归属未定罪。
去留：an1/anprod 保留候选，fix27 仍定版，不排封版。下一候选：①跨 CPU switch 楔恢复与 discard 资源释放合并设计（§78 挂账＋§85.0 假说，严重度不对称的处置面）；②o215 基础降级率本身的 harness/负载定性（两臂共同项，与 fix28 无关但挡封版判据）；③封版判据改用严重度加权（停滞/hlt/kill 为硬线、nav 丢分容忍带）须主线拍板后预登记，不在本阶段自改。

### §86.0 阶段五十七预登记（2026-12-12；落盘后再动手）
**discard 路径资源审计（anprod 链 ad1/ae1/af1/ag1/ak1/an1 + 基线 sched.c/process.c/serial.c/fs.c 逐字）**：discard 已释放四项——sw_inflight+streak（ae1）、孤儿 th[]（state==1&&on_cpu==me&&pinned<0，af1）、sched_lock owner==me 强释（ag1）、live/saved/park_tmp 重写（ad1）。§85 boot4 样本 sw=1/rel=0/lk=0：四项全走完仍全机静默，未覆盖资源必在清单外。外层被弃上下文可持有的全机共享资源逐项：①serial 递归锁（serial.c serial_owner/serial_depth，P6b1）：owner==me 时本 CPU 打印递归放行、他 CPU 在 serial_lock cli 自旋；serial_hold 唯一调用点 process.c tty 写段（IF=1 可抢占），中断打印段同理可被嵌套 fault 遗弃。②heap_lock/pmm_lock（memory.c，无 owner）：泄漏则 kmalloc 全机楔，但 HB 打印本身不分配、应先出声，与样本「HB 直接停」不合，次选。③fs_mtx（owner tid+depth，fs.c）：owner 状态 0/2 可偷，idle tid<0 不持 fs，低。④cpu_netrx_nest[me]（H17）：泄漏只使本 CPU 免抢占，HB 不停，低。⑤kb/svc/lx_map/ux/nl/dns/h2conn/tls_tkt/ttf_vec/rng 锁：均局部路径，泄漏不解释 HB+USB 全停，低。⑥孤儿扫描盲区：pinned_cpu>=0 与 state!=1 的 on_cpu==me 条目不释放（af1 条件），rel=0 不能排除 pinned 孤儿；但 pinned 孤儿只饿死单线程，不停 HB。⑦CR3/FS/fxrstor 在 sw 窗口前已提交（sched_common 尾序逐字），discard 后 idle 以 kernel_cr3 运行，无泄漏面。
**首选假说（未定罪）**：serial 锁 owner=2 泄漏。样本尾序恰合：discard 后仅 CPU2 侧打印（[USB KEY]×2、[F48PARK] SUM me=2）成功——owner==me 递归放行；BSP 下一次 HB 打印 cli 自旋、tick 停、全机静默。rel=0/lk=0 与之不矛盾（rel 数 th[]、lk 是 sched_lock owner）。
**合并设计（§78 楔恢复 + discard 释放同一框架）**：被弃上下文资源释放表——凡 owner 可判定的全机锁，discard 时 owner==me（或 owner==被弃 tid）即强释并计数打印（sched_lock 已此式）；无 owner 锁只观察不强释（误释活锁比泄漏更坏）。跨 CPU 楔（§78 switch 窗口外层 IF=0 楔死、本 CPU 无 discard 触发点）不在本阶段强行合并实现：同一释放表供未来 watchdog/NMI 恢复路径调用，本阶段只落 discard 侧 + 设计论证，不硬凑跨 CPU 补丁。
**观察设计（ap1，观察变体）**：discard 时资源快照一行 [F68RES]：serial owner/depth、heap/pmm 锁字、fs owner/depth、netrx nest[me]、cur_cpu 全 CPU tid、on_cpu==me 条目数（含 pinned/state 全口径）；各锁文件加只读 getter（serial.c/memory.c/fs.c/net.c），不改锁语义。健康 discard 快照作基线，停滞样本快照定罪。
**定向行使（ap2 inj）**：构造「持 serial_hold 的外层上下文被 discard 遗弃」场景（inj 形状：同 CPU 先 serial_hold 不放、再触发既有 idle/KF discard 形状），判据：无释放补丁时复现签名（本 CPU 打印活、HB 停、他 CPU 静默）；加释放补丁（ap1 正式件：discard 强释 serial owner==me + [F68SERREL] 计数）后同形状 HB 续行、零静默。heap/pmm 若快照显示泄漏再议，不预先强释。
**门禁**：定向（ap2 两臂：无补丁复现 / 有补丁恢复，各 ≥2 boot）＋val 1×4（零 halt、浏览器 ≥3/4 沿 §83）＋o215 对照复跑（aprod vs anprod 交替各 2 跑，判据沿 §85 降级定义 + 严重度签名计数；样本量只作方向证据不定罪率差）。发车前实查 QEMU 空闲、独立状态目录、串口先存档、单跑帽 2,100 秒、停滞按 PID 杀 QEMU 纪律沿 §81；每轮清大盘暂存。未定罪（定向不复现且快照无泄漏）则只交设计+观察件，不硬凑补丁。fix27 仍定版，不谈封版。

### §86.1 定向定罪与恢复（2026-12-12 22:24–23:02，备用机 KVM）
补丁：patch_fix28ap1.py（obs/rel/prod 三模式：discard 时 [F68RES] 资源快照＋serial owner==me 强释 [F68SERREL]；prod 只释放不快照）、patch_fix28ap2.py（inj shape=9 serhold：switch 窗口钩子 serial_hold 不放＋嵌套 KF）、make_ap_builds.py（派生 apobs/aprel/apval/approd 四 build，含 serial/memory/fs ap57-keep 还原与哈希断言）、patch_probe234_ap57.py（probe234 加 shape9 步）。
**apobs 定向复现成立**（EFI a3f8dec4e19fbcce，帽 1,200 秒 rc=124）：四 boot 全复现——serhold discard 快照 [F68RES] serown=me、serdep=1，heap/pmm/fs/netrx 全净、oncpu=0；串口止于 [F61DISCARD] 行，[F64HB] 冻结 32–47 行，P234-DONE/PASS/SERHOLD-OK 全零。健康 discard 快照 serown=FFFFFFFE（-2 空闲）作对照。**serial 递归锁 owner 泄漏定罪**，与 §85 boot4 停滞签名同形。
**aprel 定向恢复成立**（EFI a16152ac11d14623）：RESULT 3/4 P234-PASSx2；boot2/3/4 各 serrel=2、serholdok=2、PASSx2、hb=81 续行；boot1 输入面早死（unlock False、无 discard/inj、机器活着，harness 形态非 ap1 相关）。

### §86.2 val 与 o215 对照、裁决（2026-12-12 23:05–2026-12-13 01:47）
**val apval**（EFI a75f40e3b3382f54，rc=124 帽）：boot1 [HLT:CR] corrupt-at-replay（tid5、零 discard/F68，自然撕裂族非 ap1）、boot2 wedge=1、浏览器 0/2、boot3/4 未跑。val 门禁（零 halt、浏览器 ≥3/4）未过，但失败签名与 ap1 无关（ap1 仅 discard 时运行，两 boot 均无 discard）。
**o215 交替对照**（approd EFI 378f08a05f863891，纯度：含 [F68SERREL]、无 [F68RES]/[F68INJ]；anprod EFI 631f04a201271ab8）：approd r1 **60/60 PASS**（四 boot 零 halt/wedge/kill/discard）、approd r2 rc=124（boot2/3 各 hlt=1 wedge=1 kill=1、boot4 wedge=1）；anprod r1 rc=124（boot2 kill 刷屏 39,009 次/306,874 行、boot4 hlt=1 wedge=1 kill=1）、anprod r2 rc=124（boot4 kill=1、nav 停滞）。四跑 discard=0、serrel=0——ap1 在 o215 未接合，对照不检验 ap1 本身；降级签名（halt/wedge/kill 刷屏/nav 停）两臂共有，与 §85 基础降级率一致，率差仍不定罪。
**裁决**：serial 锁泄漏定罪＋discard 强释定向恢复成立，ap1 正式件保留进处置栈（释放表新增 serial，与 sched_lock 同式）；val/o215 红灯归既有降级家族、不归 ap1。跨 CPU switch 楔（§78）维持设计挂账（同一释放表供未来 watchdog/NMI 调用，本阶段未实现）。fix27 仍定版，未封 fix28，本阶段不谈封版。串口存档备用机 results/o152-fix28s7ap/；驱动 s57-driver.sh（killqemu 已修 sudo、o215 须 sudo 跑造盘 chown）；收尾 QEMU 空闲、build EFI 已还原 fix27 07f59b6d、状态大盘暂存已清。
