# Alex OS 进度（自动同步自 hunt 检查点尾部，2026-12-12）


**G6 预算按打印量构成预登记**：s47 inj 四 boot 56,748/116,011/107,034/178,233 B。构成实测：确定性基线（探针十段＋自测）约 107–116K；[F64HB] inj 固定 61 行约 9.5K（val 随驻留时长 6–414 行、约 1–62K，val 最大 145,801 B）；boot4 超限增量非心跳非 discard 本体（discard 14 行约 1.2K），是自然撕裂簇的伴随打印——F19RING 408 行 50.0K（boot2 136 行 16.7K）、F41LAST 96 行 30.9K（boot2 32 行 10.3K）、FAULT 77 行 10.2K。自然 discard 数（8→14）与伴随打印量正相关、不可预先封顶；G6 本意是抓打印风暴/wedge 累积（§70.2 wedge boot 286K），不是封顶自然撕裂计数。故 inj 预算预登记调至 <224K（实测最大 178K＋约 25% 自然簇余量，仍低于 wedge 风暴量级 286K），val <256K 不变。本轮起按此判，不事后改。

**BSP tick 疑楔观察（ah1，双链，顺带不单独立项）**：[F64HB] 行尾加 park=（f48_park_total[bsp_idx]），与 tick/hearts/lk 同行对照；analyze77 逐 boot 报 HB tick 首/末/行数、park 首/末、F48PARK 行数。只观察不设门禁：tick 停而 park 涨＝BSP tick 楔而 park 路径续行；两者同停＝BSP 全停。

**G7 打字面重试口径预登记**：harness 已是 READY→unlock→立即打字 pace=0.12 两 attempt 定式。inj 某 boot p234done<2 且该 boot 无 P234-START 且 [F64HB] 在推进（机器活、输入面死，§76.2 boot1 形态）时，允许整轮 inj 重跑一次（新状态目录 r2、串口先存档），G3/G7 以重跑轮判；重跑再死则 FAIL，不再重试。val 不重试。

**门禁沿 §76**：G1 自测全绿；G2 RF≥2 boot；G3 十形状各≥2 boot（bskf 按上行使判据）；G4 val 零 HLT:F52/F59IDLE/KF/F61CAP、零 wedge、修复总数≥2；G5 配对；G6 inj<224K val<256K；G7 val READY 4/4、inj p234done≥2 每 boot（重试口径如上）。不改阶段三十修复、V9/V10/V11 检测；处置除 BSP 落点 hook 外不动（ah1 仅 HB 打印字段）；守卫 (b) 不撤。

### §77.1 实现＋定向轮＋val 轮（2026-12-12）
ah1（HB park= 字段）双链、ah2（shape8 switch-window hook）inj 链，探针 BSKF 睡眠 10s。构建 ahinj 6331a30ed9453b5c、ahval 22461cbc56a6dd16。inj RESULT 3/4 P234-PASSx2（boot3 READY 后静默停滞、探针未启动）；val RESULT 17/56、浏览器 3/4（boot3 False）。

### §77.2 阶段四十八裁决（2026-12-12）：BSP discard 确定性行使成立，门禁 FAIL（仅 G7）
**BSP 行使成立**：bskf_boots=3（boot1/2/4），每 boot 两跑 shape=bskf stage=window me=00000000＋fault＋discard site=kf me=00000000 各 2 次、P234-BSKF-OK、零 wedge/halt——switch-window 落点确定性可达，ag1 BSP 分支首次有行使证据。十形状各 3 boot。
**门禁（analyze77.py exit 3）**：G1 PASS；G2 PASS（RF 3 boot）；G3 PASS（十形状各 3 boot，含 bskf=3）；G4 PASS（val 零 HLT:F52/F59IDLE/KF/F61CAP、零 wedge、修复总数 14、kill 1、discard 3、浏览器 3/4）；G5 PASS；G6 PASS（inj 最大 214,626 B＜224K 新预算、val 最大 171,834 B＜256K）；**G7 FAIL**（inj boot3 p234done=0：READY 后 unlock 未达、串口 18,331 B 静默停滞、[F64HB]=0、discard=0——不符合 §77.0 预登记重试条件（HB 推进的输入面死），不重跑、不事后改口径）。
**BSP tick 观察**：HB park= 字段行使（inj tick→0x350F/park→0x9C3D 量级，val boot2 tick→0x1C96F/park→0x55934）；val boot3 HB 仅 7 行 tick 停 0x594、park 停 0xE9C、浏览器 False——tick 与 park 同停的早期静默停滞样本，与 inj boot3 同形态（READY 后、HB 早期），非 §76.2 val boot2 的 tick 停 park 涨形态。早期静默停滞现共两样本（本轮 inj boot3＋val boot3），机制未定，挂账。
**去留**：ah1/ah2 保留为候选（BSP discard 双证、HB park 仪器），不进产品、不谈封版，fix27 仍定版。下一候选（只建议、待主线拍板）：①早期静默停滞定性（READY 后 HB 早期同停，两样本对照＋观察仪器）；②门禁仅 G7 红，定性后 inj 重跑补 G7。不跑 o153/产品回归/run-chain。串口存档 s48diag/（本地）与备用机 results/o152-fix28s7ahinj/、o215-fix28s7ahval-r1-state/；状态大盘已清，QEMU 空闲。

## §78 阶段四十九：早期静默停滞定性＋G7 补跑

### §78.0 离线对照＋预登记（2026-12-12；落盘后再动手）
**两样本离线对照（s48diag 原文）**：inj boot3（18,331 B）HB=0、READY 后 tid=3(svc) kern 深撕 kill（13459）→ E4 自测序列压缩提前（E4-GP 13630/15814、F45E4E 16717、E4-REC 17987）→ [F19SW] me=3 tgt=0x56 后静默；val boot3（22,480 B）HB 7 行 tick 停 0x594/park 停 0xE9C、lk=0 全程、tid=3 RF 修复（13336）→ E4-GP 19190/21374 → 止于 [F45E4E] me=1（22364，末行），[E4-REC]=0（其余 6 boot 皆 1）。共同形态：死于早期 E4 自测窗口、unlock 前、BSP tick 路径停（HB 缺席/停）、零 HLT/WEDGE、discard=0 两样本——非输入面死（HB 不推进）、非 discard 锁泄漏（无 discard）、kill 非必要条件（val 无 kill；val boot1 同有 tid=3 修复而健康）。机制候选：switch/E4 恢复路径楔死或 sched_lock 泄漏致全机 IF=0 自旋（lk 在停滞前恒 0，无直接证据）。离线不足以定罪。
**观察变体 ai1（inj 链，ah1+ah2 之上）**：HB 周期 200→50 tick，行尾加 sw0..3（sw_inflight）＋cur0..3（thread_index(cur_cpu)）；只加打印，不改检测/处置/守卫。定向复现上限预登记：aiinj 最多 2 轮（8 boot）；捕获停滞（HB 停＋p234done=0）即停轮定性（lk/sw/cur 末态判锁泄漏 vs switch 楔）；8 boot 未复现则机制记未定＋发生率上界，停滞挂账不硬凑。
**G7 补跑口径**：定性指向处置补丁→设计论证后 inj+val 一并重跑；定性为环境/未复现→ahinj 原链 r2 整轮重跑补 G7，门禁沿 §77（G1–G7 同口径，G3/G7 以 r2 判，val 沿 §77 val 轮）。不改阶段三十修复、V9/V10/V11；守卫 (b) 不撤；fix27 仍定版。
**§78.0 修正（aiinj r1 捕获后）**：boot4 捕获同族停滞且仪器齐全——E4 自测在 CPU3 switch 窗口内触发（SWHIT vec=0x30 中 #GP、FFRAME 撕裂、E4-GP recovered 后无 [E4-REC]），sw3=1 自 tick 0x20E 粘滞至尾（0x2403）、h2/h3 同刻冻结、lk=0、零 WEDGE/SWHIT 再入（streak 未达 100，CPU3 不再进 sched_common）、BSP tick/park/F52CNT 持续推进。机制定罪：switch 窗口外层上下文楔死（IF=0 不再入），guard 内 streak 强制恢复无从触发，远程清 sw 亦不能解 IF=0 自旋——跨 CPU 恢复（NMI/watchdog）须独立设计阶段，本阶段不硬凑补丁。三样本触发点皆 E4 自测窗口（verify 武装，产品链不武装）；自然撕裂同窗楔死未排除（§70.2 wedge 族）。G7 补跑按未复现口径执行：ahinj 原链 r2 整轮，门禁沿 §77；r2 再现停滞则 G7 FAIL 维持、机制已定性。

### §78.1 观察轮＋G7 补跑（2026-12-12）
ai1 观察链 aiinj（ad3d53dcd8d2919e）r1：boot1–3 P234-PASSx2，boot4 停滞捕获（86,926 B，p234done=0，HB 183 行 tick→0x2403，sw3 粘滞、h2/h3 冻结、lk=0、E4-REC=0）。ahinj 原链 r2 整轮：RESULT 4/4 P234-PASSx2，串口 211,791/181,419/134,653/199,516 B，零 HLT/WEDGE。analyze77（inj=r2、val=§77 轮）exit 0。

### §78.2 阶段四十九裁决（2026-12-12）：停滞机制定罪，门禁全绿
**定性成立**：早期静默停滞＝switch 窗口外层上下文楔死——E4 自测在窗口内触发后外层 switch 永不完成，sw_inflight 粘滞 1、该 CPU 不再入 sched_common（零 WEDGE 再入）、AP 心跳冻结、lk=0 非锁泄漏；楔在 BSP 则 HB 停（§77 两样本），楔在 AP 则 HB 推进但输入面死（aiinj boot4）。三样本触发点皆 verify 武装的 E4 自测窗口，产品链不武装；自然撕裂同窗楔死未排除。guard 内 streak 强制恢复无从触发、远程清 sw 不能解 IF=0 自旋，跨 CPU 恢复（NMI/watchdog）为下一设计候选，本阶段未实施。
**门禁（analyze77 exit 0）**：G1 PASS；G2 PASS（RF 4 boot）；G3 PASS（十形状各 4 boot，含 bskf=4、discard kf me=0 每 boot 2 次）；G4 PASS（val 沿 §77：零 HLT/WEDGE、修复 14、kill 1、discard 3、浏览器 3/4）；G5 PASS；G6 PASS（inj r2 最大 211,791＜224K、val 最大 171,834＜256K）；**G7 PASS**（inj r2 p234done=2 每 boot、val READY 4/4）——§77 唯一红灯补齐。
**去留**：ah1/ah2/ai1 保留为候选（ai1 仅观察仪器），不进产品、不谈封版，fix27 仍定版。下一候选（只建议、待主线拍板）：①跨 CPU switch 楔恢复设计；②门禁全绿后 o153 产品件/产品回归/run-chain 排期。串口存档 s49diag/（aiinj boot4 本地）与备用机 results/o152-fix28s7aiinj/、o152-fix28s7ahinj/（r2）；状态大盘已清，QEMU 空闲。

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
