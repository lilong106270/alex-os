# Alex OS 进度（自动同步自 hunt 检查点尾部，2026-12-12）

**定罪判据（机制链逐环，缺环不予定罪）**：
- 环 A：置点记录 outer seq=S、fa、tgt，sw=1（[F60GUARD]/[F60WEDGE] 回读）。
- 环 B：嵌套守卫入口 outer seq=S，嵌套帧 fa/vec/rip 记录在案；E4 样本另须 [F60E4] 前后同 S、[E4-REC] sw=1。
- 环 C：consume 判定三选一——(i) consume seq≠S 且 entered/entered2 均未置（外层从未进 consume，嵌套 iret 后外层被遗弃）；(ii) entered2 置、cleared2 未置、sw=1（进了 switch_exit2 但清 sw 未执行）；(iii) cleared 置而 sw 又=1 且 seq 已推进、norm/swatt 移动（后一外层重新置位，非同一活锁）。
- 环 D：[F60EXIT] 帧 rip 与 [F35EPI] 落点一致性——iret 目标是外层 tail 还是 yield 返回点（`0x2D0814DD` 同族）。
- 环 E：streak 100→1000→10000 间 norm/swatt 冻结、outer seq 不变、[F60REC] 不出现（永久活锁）；或 [F60REC] 出现则记自愈样本并记录恢复时 streak。
三形态 (i)/(ii)/(iii) 互斥，观察轮只裁定落入哪一形态及逐环证据，不预设结论。

**实施文件（预登记）**：patch_fix28ac1.py（sched.c only，verify-only 观察打印）、derive_fix28ac_build.py（acval←abval＋ac1 步）、derive_fix28ac_run.py（run-fix28s7acval-step1.sh←abval 步、计数行加 f60*）、analyze72.py（逐 boot 活锁/环证据计数）。发车前实查 QEMU 空闲、工具链自检；进度落 s43diag/；串口存档 results/o152-fix28s7acval/＋s43diag/；裁决后清大盘。

**裁决产出**：§72.x 活锁机制定罪结论＋强制恢复设计建议（streak 阈值、清 sw_inflight＋丢弃/重调度嵌套帧的安全性论证要点，只建议待主线拍板）；同步备用机。

### §72.1 实现＋两轮 val（2026-12-11）

**实现**：patch_fix28ac1.py（sched.c only，verify-only）——置点 seq/outer 记录、consume seq/path 记录、switch_exit2 entered2/cleared2 asm 标记、[F60GUARD]/[F60EXIT]（streak≤4 或 10/100/1000/10000）、[F60E4] pre/post、[F60WEDGE]、[F60REC]。一处口径微调：[F60REC] 触发 streak≥10（预登记 streak>0 会被正常窗口命中后的恢复刷屏）。锚点先以探针构建捕获 abval 最终 sched.c 原文逐个 assert 后落补丁。acval EFI raw `5984fd126f7e21c3`、6,871,040 B，[F60*] 字符串断言全过，树还原基线。

**val 两轮（acval o215 1×4×2，analyze72.py）**：r1 RESULT 0/47、r2 RESULT 1/47；**8 boot 活锁样本 0**（[WEDGE]=0、maxstreak=0 全 boot）。逐 boot 降级全为另外两族：[HLT:KF] 4（r1b1/r1b3/r2b1/r2b2）、[HLT:F59IDLE] 4（r1b2/r1b4/r2b3/r2b4），浏览器 8/8 open=False。[F60GUARD]=1/boot（r2b4=0）、[F60EXIT]=1（r2b2/r2b4=0，串口交错）、[F60E4]=2（r2b2=1、r2b4=0）、[E4-REC]=6/8、[F59FIX] 合计 11、[F59KILL] 合计 5、[HLT:F52]=0。守卫分支每 boot 只进 1 次（即 E4 窗口命中本身，streak=1 后无 streak 2/3/4 打印）——外层 switch 8/8 完成 consume、sw 正常清除，活锁的必要条件（外层不完成）本轮零出现。串口存档 results/o152-fix28s7acval/（备用机）＋s43diag/（本地）；QEMU 空闲无残留。

### §72.2 阶段四十三裁决（2026-12-11）：INCONCLUSIVE——8 boot 零活锁样本，频率口径修正

**裁决**：预登记加轮上限（2 轮 8 boot）已用满，活锁未复现，记 **INCONCLUSIVE**，不事后加轮。复现率估计：本轮 0/8（95% 上界约 31%）；与阶段四十一 1/4 合并 1/12（约 8%/boot）。§71.2「活锁是唯一每 boot 可达的降级源」频率表述修正：本轮 8/8 boot 降级全部来自 KF（4）与 idle 深撕（4）两族，活锁显著更稀有；三族同为 E4 窗口后遗症的不同落点，外层完成与否是分水岭（完成→KF/idle 族，不完成→活锁族，此为形态推断、待样本钉死）。ac1 观察仪器保留为候选（打印有界、零逻辑改动，后续 val 轮可常带，样本出现即自动留链）；fix27 仍定版，不谈封版。

**强制恢复设计建议（只建议、待主线拍板；无样本不实施）**：
1. 触发：守卫分支 streak 阈值——verify 先 1000（与既有 [WEDGE] 打印点对齐、零误触发面：正常窗口命中 streak 恒 1–2，窗口本身是 unlock→iretq 的微秒级区间），产品化再议 100。
2. 动作形态（在守卫分支内执行，楔死 CPU 上唯一活上下文）：清 sw_inflight[me]＋streak 清零后照常 return，下一中断入口走 normal path 重新调度；不强行续跑外层 consume（park_slot 暂存帧与外层栈上下文完整性无样本证明，续跑风险高于重调度）。
3. 安全性论证要点（实施前逐项须证）：①cur_cpu[me] 现为从未运行的 outer tgt，恢复时须把 tgt 状态退回 runnable 且防双跑（on_cpu/state 字段一致性）；②让出线程（outer ocur）的 saved[] 已 park、其帧 fa 仍为后续入口帧，重调度不得丢弃；③sched_lock 在窗口前已 unlock，恢复动作不持锁、与 normal path 取锁无竞态；④park_slot[me] 暂存的 tgt 帧在恢复后被下一次 staging 覆盖前无消费者；⑤清 sw 后首个 normal entry 的 cur 判定（cur-mismatch 哨兵）不误报。
4. 优先级建议：KF/idle 两族本轮 8/8 命中，处置面收益远高于活锁强制恢复——建议主线先排 §71.2 候选 2（idle 深撕帧丢弃）与候选 3（KF 的 E4 族识别），活锁强制恢复待 ac1 仪器在后续轮次抓到样本、环 C 形态（i)/(ii)/(iii) 定罪后再实施。

## §73 阶段四十四：idle 深撕丢弃＋KF E4 识别（候选 2＋3 合并）

### §73.0 设计预登记（2026-12-11；落盘后再动手）

**前提（主线已拍板候选 2＋3）**：阶段四十三 INCONCLUSIVE（§72.2）——活锁 8 boot 零样本（合并约 8%/boot），KF/idle 两族 8/8 boot 命中、浏览器 8/8 降级。活锁强制恢复待样本，本阶段不做；ac1 观察仪器保留在 val 轮顺带抓活锁样本（打印有界）。不改阶段三十修复与 V9/V10 检测；守卫 (b) sw_inflight 绝不撤；不谈封版，fix27 仍定版；不跑 o153/产品回归/run-chain；裸机臂用户暂缓勿催。

**样本签名（s43diag 逐字）**：两族终局帧均为 tid=-1（AP idle_ctx 上下文）。
- idle 深撕：V11 bad=0x11，rip=`FF0000002D063A97`、cs=2、fl=`0x2D0612CC`、rsp=`0x4D29838`（r1b2），aa1 处置落 [HLT:F59IDLE]。
- KF：E4 恢复后 V10 修复 fl `0x10006`→`0x6`（tid=-1），随后第二 #GP vec=0x0D、rip=`0x2D063A97`（ret）、cs=0x08、fl=`0x10002`（RF＋bit1、IF=0）、err=0、tid=-1（r1b1/r1b3/r2b1 同形）。V11 对 RF-only 豁免放行，fault_dispatch 中 e4_inj 识别失败（armed 已清、rip≠e4_gp_site），落 [HLT:KF]。

**候选 3 路线二选一：选丢弃，不扩 e4_inj 识别、V11 不动**。理由：①扩识别的 recovery 动作是 rip+=3（跳过 e4_gp_site 的 3 字节 load），KF 终局 rip 是 ret，+3 落指令中间，无语义；②V11 改丢弃须先让 V11 对 RF-only 不豁免，与 E4 恢复链（RF-only 帧须进 recovery＋V10 修复）冲突；③KF 尾丢弃只在 halt 前最后一刻、签名最窄，误伤面最小。

**处置设计（ad1，verify-only）**：
1. **丢弃原语 `f61_idle_discard(f, site)`（sched.c）**：仅当 cur==&idle_ctx[me] 且该 CPU idle_fn 已登记（sched_ap_start 时存 per-CPU 指针）才成立，否则返回 0、调用方走原 halt。成立时把活帧 f、cur->saved[]、cur->park_tmp[] 三处一并重写为 craft_frame 同构的干净 idle 启动帧（零字＋r13=me、r12=idle_fn、rip=thread_launch、cs=0x08、fl=0x202、rsp=idle 栈顶、ss=0x10），重算 saved_sum/home_sum，cur state=1/on_cpu=me/reap_pending=false。打印 [F61DISCARD] site/me/n（cap 64/boot，计数不限）。丢弃上限 1024/boot，超限 [HLT:F61CAP] halt（防丢弃风暴，且计入 G4 红灯，不许靠换标签过门）。
2. **候选 2 落点**：`f59_kill_current` tid<0 分支改先试丢弃、成功即 return（V9/V10 调用方忽略 dispose 返回值，epilogue iretq 进干净 idle 启动帧；V11 调用方见下）。丢弃失败才原 [HLT:F59IDLE]。
3. **V11 落点**：fault_dispatch 首句 V11 钩子改：bad 且 tid<0 时先 f61 丢弃、成功直接 return（不进 fault 体）；tid>=0 或丢弃失败走原 f59_kill_current。V11 检测（f57_fault_check）一字不动。
4. **候选 3 落点**：fault_dispatch KF 尾、halt 前加签名判定 `f61_kf_sig(f)`：tid<0 && vec==13 && cs==0x08 && (fl&RF) && !(fl&IF) && err==0。命中则丢弃＋return；不命中原 halt。签名论证：正常 idle 循环 fl=0x202（IF=1、无 RF），RF 只由 E4 撕裂链带入 idle；IF=0 是 E4 帧 fl 家族（0x6/0x10002/0x10006）恒定特征。真 handler bug 在 idle 中断上下文 fault 且恰带 RF＋IF=0 的概率可忽略，且后果有界（丢弃回 idle、其余 CPU 活、计数留痕），严格优于 halt。
5. **E4 一次性语义对齐**：丢弃不重武装 e4_gp_armed、不重放 E4 帧、不续跑被撕上下文；被丢帧属投递槽/idle 上下文，无线程状态（idle 循环除心跳外无状态，重启 idle_fn 心跳续增）。saved/park_tmp 三处同写防撕裂副本经 switch replay 复活（aa1 同 fa replay 教训）。sw_inflight 不触碰：样本中外层 switch 均已完成（§72.1 sw 正常清除 8/8）；若丢弃发生在 sw 窗口内，后续守卫连退由 ac1 仪器留链、归活锁族，不在本阶段处置面。
6. **误杀面**：丢弃只发生在 tid<0（无用户/内核线程可杀的上下文，原处置本就是 halt 整 CPU）；tid>=0 路径逐字不变。BSP home th[0]（tid=0）不进丢弃。

**定向注入（ad2，verify-only，syscall 997）**：probe 子进程 arm shape 后，注入分两步——gate_push 在 idle 上下文（tid<0、vec 0x20/0x31）把投递帧改道 e4_gp_site（rax=DEAD 族、cs=0x08、fl=0x202 干净帧过 V9/V10）制造 idle #GP；fault_dispatch 头（V11 前）按 shape 落撕：shape=1 idle 深撕（cs=0、rip=0x5500000043、fl=0x2D0612CC，s43 样本形）须 V11 bad＋[F61DISCARD] site=v11；shape=2 E4-KF（cs=0x08、rip=fault_dispatch、fl=0x10002、err=0）须 V11 豁免放行＋KF 尾 [F61DISCARD] site=kf。两类均须零 HLT、probe 父进程存活打印 P235 标记。probe235 新探针（父 arm 两类、sleep 等待、存活即 OK），harness 派生自 p59。

**构建/运行**：adinj←abinj＋ad1＋ad2；adval←acval＋ad1（ac1 仪器保留）。独立状态目录、串口先存档 results/、打字阶段三十六定式、发车前实查 QEMU 空闲、进度落 s44diag/、裁决后清大盘。

**门禁（沿 §69/§70 G1–G7，G3/G4 按本阶段改）**：
- G1 自测：F52/F57/F59 TEST PASS 每 boot、零 FAIL（inj＋val）。
- G2 RF 定向：≥2 inj boot 双 site 注入＋修复＋存活（沿 §70）。
- G3 深撕＋新两类定向：deep/win 沿 §70（≥2 boot）；idle 深撕与 E4-KF 各 ≥2 inj boot 注入＋[F61DISCARD] 对应 site＋probe 存活＋零 HLT。
- G4 val 核心：零 [HLT:KF]/[HLT:F59IDLE]/[HLT:F52]/[HLT:F61CAP]/[WEDGE]，修复总数 ≥2；浏览器 open 数逐 boot 记录（不设门槛、裁决报告）。
- G5 处置配对：fix＋kill＋discard ≤ 检测计数（F52DEL＋F52V10＋F57V11）＋KF 签名丢弃数（site=kf 无检测行，单独加回）。
- G6 串口有界：inj <128 KB/boot、val <256 KB/boot。
- G7 完成：val 4/4 READY；inj 每 boot probe 两跑 DONE。

### §73.1 实现＋定向轮＋val 轮（2026-12-11）

**实现**：patch_fix28ad1.py（sched.c＋process.c，verify-only）——idle_fn per-CPU 登记、f61_idle_discard 三处同写干净 idle 启动帧、kill_current tid<0 丢弃返回、V11 钩子 tid<0 丢弃 return、KF 尾 f61_kf_sig 签名丢弃；patch_fix28ad2.py（interrupt.c＋process.c）——syscall 997 两步注入（gate_push idle 改道 e4_gp_site＋fault 头落撕）。probe234 追加 E/F 两步（WIN 子项保留）。adinj EFI `f919923141256feb` 6,874,624 B、adval EFI `d1f42c34c1cff8c7` 6,872,064 B，字符串断言全过，树还原基线。adinj 首建 ad2 锚点 void/int 笔误失败一次，修正后重建 RC=0。

**定向轮（adinj p234 1×4，RESULT 4/4 P234-PASSx2）**：idle 深撕与 E4-KF 各 4/4 boot 注入＋[F61DISCARD] 对应 site（v11/kf）＋probe 存活、零 HLT；RF/deep/win 沿用全过（rf/deep/win/idle/kf boots 均 4）。

**val 轮（adval o215 1×4，RESULT 0/47，浏览器 open 0/4）**：逐 boot [F59FIX]=1/1/2/2（合计 6）、[F59KILL]=0、[F61DISCARD]=1/1/0/1（全 site=kf）、[HLT:KF]=0/0/1/0、[HLT:F59IDLE]=0 四 boot、[WEDGE]=3/3/0/3（maxstreak=10000，boot1/2/4）。串口存档 results/o152-fix28s7adinj/＋results/o152-fix28s7adval/（备用机）与 s44diag/（本地，md5 双边一致）；状态目录大盘已清，QEMU 空闲。

### §73.2 阶段四十四裁决（2026-12-11）：丢弃行使成立，门禁 FAIL（G4）——签名漏一变体＋活锁被揭盖

**门禁（analyze73.py exit 3）**：G1 PASS（自测全 boot 绿）；G2 PASS（RF 4 boot）；G3 PASS（deep/win/idle/kf 各 4 boot）；**G4 FAIL**（val boot3 KF=1、boot1/2/4 wedge streak=10000；修复总数 6≥2、F59IDLE/F52/F61CAP 全零）；G5 PASS（处置配对）；G6 PASS（inj ≤102,980 B、val ≤78,427 B）；G7 PASS（val 4/4 READY、inj 每 boot 两跑 DONE）。

**两条红灯定性**：
1. **KF 签名漏 boot3 变体**：终局帧 err 字被撕（word16=`0xCADC`）、rip=`0x2D342705`、cs=0x08、fl=`0x10006`、tid=-1——f61_kf_sig 的 err==0 条件把真样本挡在门外。err 字本身是撕裂面，不该作签名条件；下一候选去 err 条件（tid<0＋vec13＋cs=0x08＋RF＋IF=0 已足够窄）。
2. **丢弃揭盖 sw_inflight 活锁（ac1 样本到手）**：boot1/2/4 丢弃（me=1/1/3）后同 CPU 立即 wedge streak=10000、norm/swatt 冻结、浏览器降级。F60 链逐环齐：outer seq=S、cseq=S-1、ent/clr/ent2/clr2 全 0——§72.0 环 C 形态 (i)「外层从未进 consume」。机制：KF 帧嵌在 switch 窗口内，丢弃 iretq 进 idle 启动帧等于遗弃外层 sched_common 尾，sw_inflight 永不清、后续入口全走守卫连退。此前 KF/idle halt 把这一族盖在 halt 之后（§72.2「完成→KF/idle 族，不完成→活锁族」形态推断须修正：三族同为窗口未完成的不同落点，halt 只是先到）。活锁样本三例，频率口径再修正：处置不 halt 后每 boot 可达。

**去留**：ad1 丢弃保留为候选（定向 4/4＋val 三 boot KF 丢弃实证、F59IDLE 归零），不进产品、不谈封版，fix27 仍定版。下一候选（只建议、待主线拍板）：丢弃时若 sw_inflight 置位，同步清 sw＋streak 并把 outer tgt/ocur 状态退回一致（§72.2 强制恢复设计要点①–⑤，样本已齐、环 C 形态 (i) 已定罪），合并去 err 签名条件后重跑 G4；不跑 o153/产品回归/run-chain。

## §74 阶段四十五：丢弃同步清 sw＋去 err 签名，G4 重跑

### §74.0 设计预登记（2026-12-11；落盘后再动手）

**前提（主线已拍板）**：阶段四十四丢弃行使成立、门禁 FAIL（G4）（§73.2）——①boot3 KF 终局帧 err 字被撕（0xCADC），f61_kf_sig 的 err==0 挡真样本；②boot1/2/4 丢弃后同 CPU 立即活锁 streak=10000，环 C 形态 (i) 定罪：KF 帧嵌在 switch 窗口内，丢弃 iretq 遗弃外层 sched_common 尾，sw_inflight 永不清。本阶段：丢弃落点同步清 sw＋streak、KF 签名去 err 条件，合并重跑 G4。不改阶段三十修复与 V9/V10/V11 检测；aa1/ab1/ad1 处置除丢弃落点外不动；守卫 (b) sw_inflight 本体不撤（清的是丢弃路径的残留状态）；ac1 仪器保留；不谈封版，fix27 仍定版；不跑 o153/产品回归/run-chain；裸机臂用户暂缓勿催。

**处置改动（ae1，verify-only，sched.c＋process.c，锚点 post-ad1）**：
1. `f61_idle_discard` 内：改写三处帧后，若 sw_inflight[me] 置位则同步清 sw_inflight[me]=0＋sw_guard_streak[me]=0；[F61DISCARD] 行尾加 `sw=` 字段记录清除前状态（行使证据）。sw 本为 0（外层已完成形态）时清除是 no-op，同一代码路径覆盖两种形态。
2. `f61_kf_sig` 去 `f->error==0` 条件，余 tid<0＋vec13＋cs=0x08＋RF＋IF=0。

**五点论证（§72.2 清单逐项）**：
- ①outer tgt 退回 runnable 防双跑：丢弃前置条件 cur==&idle_ctx[me]，而 cur_cpu[me] 在窗口前已被外层覆写为 tgt——故本路径 outer tgt 恒为 idle_ctx[me] 本身，不存在独立 tgt 需退回；丢弃已置 state=1/on_cpu=me，idle per-CPU 唯一、无双跑面。§72.2 的通用 tgt 顾虑在本落点被前置条件结构性排除。
- ②让出线程 saved[] 不丢：outer ocur 的帧在 pick 前已 park 进 saved[]、on_cpu=-1、state 为 runnable（或睡眠 state=3＋wake_at）；丢弃不触碰 ocur，清 sw 后首个 normal entry 即可重新 pick，帧 fa 仍为其后续入口帧。
- ③锁竞态：sched_lock 在 sw 置位后、窗口前已 unlock（spin_unlock 紧随 sw_inflight[me]=1）；丢弃路径不持锁；sw_inflight[me] 除 init 外只由本 CPU 写（尾部 asm commit 点），清除是同 CPU 单写者，与其他 CPU 的 normal path 取锁无竞态。丢弃执行上下文 IF=0（fault/gate），清除与 iretq 之间无嵌套入口。
- ④park_slot 无残留消费者：tgt=idle 的 park_tmp[] 已被丢弃改写为干净 idle 启动帧（saved[] 同写）；被遗弃的外层尾（park_slot_repair＋switch_exit）永不执行；下一次 staging 从 saved[] 覆写 park_tmp，两者同为干净帧，无消费者读到撕裂副本。
- ⑤cur-mismatch 哨兵不误报：cur_cpu[me]==&idle_ctx[me] 是合法自有 idle，哨兵只对他 CPU idle/越界指针开火；清 sw 后首个 normal entry cur=idle、存 idle 帧、正常 pick，路径与普通 idle tick 无异。

**去 err 签名误杀面**：err 字本身是撕裂面（boot3 word16=0xCADC 实证），作签名条件等于要求撕裂恰好避开该字。余下合取仍窄：正常 idle fl=0x202（IF=1、无 RF），RF 只由 E4 撕裂链带入 idle，IF=0 是 E4 fl 家族（0x6/0x10002/0x10006）恒定特征。真 handler bug 在 idle 中断上下文 fault 且恰带 RF＋IF=0 概率可忽略，后果有界（丢弃回 idle、计数留痕）严格优于 halt 整 CPU。误杀面不扩大种类：同一上下文类，少要求一个撕裂字完好。

**定向注入新增两类（ae2，verify-only，syscall 997 扩 shape）**：
- shape=3 err 撕裂 KF：gate 改道同 shape=2，fault 头落撕 fl=0x10006、err=0xCADC、rip=fault_dispatch（boot3 样本形）——须 KF 尾 [F61DISCARD] site=kf、probe 存活 P234-ERRKF-OK。
- shape=4 switch 窗口内丢弃：arm 后钩子挂 sched_common 尾（sw 置位＋unlock 之后、switch_exit 之前），首个 tgt==idle_ctx[me] 的窗口内以 fl=RF＋IF=0 触发 int 0x0D——KF 帧嵌窗口、丢弃 iretq 遗弃外层尾，与自然形态同构；须 [F61DISCARD] site=kf 且 sw=00000001、零 wedge、probe 存活 P234-SWWIN-OK（后续 normal 调度恢复即清 sw 证据）。一次性，触发前先 disarm。
- probe234 追加 G/H 两步（errkf/swwin），原 A–F 不动。

**构建/运行**：aeinj←adinj 链＋ae1＋ae2；aeval←adval 链＋ae1（ac1 仪器保留）。独立状态目录、串口先存档 results/、打字阶段三十六定式、发车前实查 QEMU 空闲、进度落 s45diag/、裁决后清大盘。

**门禁（沿 §73，G3 扩两类）**：
- G1 自测：F52/F57/F59 TEST PASS 每 boot、零 FAIL（inj＋val）。
- G2 RF 定向：≥2 inj boot 双 site 注入＋修复＋存活。
- G3 深撕＋丢弃定向：deep/win/idle/kf/errkf/swwin 各 ≥2 inj boot 注入＋对应处置行＋probe 存活＋零 HLT；swwin 另须 discard sw=00000001 且零 wedge。
- G4 val 核心：零 [HLT:KF]/[HLT:F59IDLE]/[HLT:F52]/[HLT:F61CAP]/[WEDGE]，修复总数 ≥2；浏览器 open 数逐 boot 记录（不设门槛、裁决报告）。
- G5 处置配对：fix＋kill＋discard ≤ 检测计数（F52DEL＋F52V10＋F57V11）＋KF 签名丢弃数（site=kf 无检测行，单独加回）。
- G6 串口有界：inj <128 KB/boot、val <256 KB/boot。
- G7 完成：val 4/4 READY；inj 每 boot probe 两跑 DONE。

### §74.1 实现＋定向轮＋val 轮（2026-12-11/12）

**实现**：patch_fix28ae1.py（sched.c＋process.c）——f61_idle_discard 同步清 sw_inflight＋sw_guard_streak、[F61DISCARD] 行加 sw= 字段；f61_kf_sig 去 err==0。patch_fix28ae2.py（interrupt.c＋sched.c）——997 shape=3 err 撕裂 KF（fl=0x10006、err=0xCADC）、shape=4 switch 窗口内 int 0x0D 嵌 KF 帧。probe234 追加 G/H 两步。aeinj EFI `b570bcc8232d24ad` 6,875,136 B、aeval EFI `cfc4b8027c0a3427` 6,872,064 B，字符串断言全过，树还原基线。

**定向轮（aeinj p234 1×4，RESULT 3/4 P234-PASSx2）**：boot1–3 每 boot 两跑 DONE 全过——errkf/swwin 各行使（errkf_boots=2、swwin_boots=3；boot2 gate 类注入未落地但 shape=4 两跑 discard site=v11 sw=00000001、零 wedge）；boot4 探针未完成（[HLT:F45] 在探针启动前自然发生、child B 未回，p234done=0）。

**val 轮（aeval o215 1×4，RESULT 9/53，浏览器 open 2/4：boot1/3 True、boot2/4 False）**：逐 boot [F59FIX]=13/0/12/1（合计 26）、[F59KILL]=1/0/1/0、[F61DISCARD]=1/1/0/0（boot1 site=kf sw=1、boot2 site=v11 sw=1）、[HLT:KF]=0/0/1/1、[HLT:F59IDLE]=0、[WEDGE]=0 四 boot。串口存档 results/o152-fix28s7aeinj/＋results/o152-fix28s7aeval/（备用机）与 s45diag/（本地）；状态目录大盘已清，QEMU 空闲。

### §74.2 阶段四十五裁决（2026-12-12）：同步清 sw 行使成立，门禁 FAIL（G4/G7）——KF 签名再漏 vec 撕裂变体

**门禁（analyze74.py exit 3）**：G1 PASS；G2 PASS（RF 3 boot）；G3 PASS（deep/win/idle/kf/errkf/swwin 各 ≥2 boot，swwin discard sw=00000001 且零 wedge）；**G4 FAIL**（val boot3/4 KF 各 1；修复总数 26≥2、F59IDLE/F52/F61CAP/wedge 全零）；G5 PASS；G6 PASS（inj ≤125,415 B、val ≤90,902 B）；**G7 FAIL**（inj boot4 p234done=0，val 4/4 READY）。

**行使成立部分**：丢弃同步清 sw 定向＋自然双证——shape=4 窗口丢弃 3 boot sw=1 清除、零 wedge；val boot1 KF 丢弃 sw=1、boot2 V11 丢弃 sw=1 后均无活锁（阶段四十四 boot1/2/4 streak=10000 形态消失，wedge 四 boot 全零）。去 err 签名定向 errkf 2 boot 抓获。F59IDLE 持续归零。

**两条红灯定性**：
1. **KF 签名再漏 vec 撕裂变体**：val boot3/4 KF 终局帧 vec 字同被撕为 0x52（rip=0x2D07F8DD yield 返回点、fa=0x4D29E40 idle 槽），f61_kf_sig 的 vec==13 把真样本挡在门外——与 err 同课：vec 字本身是撕裂面。boot4 链完整：V10 修复 fl 0x10002→0x2（tid=-1）＋[E4-REC] vec=0x52，二次 fault 落 KF 尾签名不中。fl 的 RF 位在交错打印中不可确证，不作主张。
2. **G7 inj boot4**：[HLT:F45] 在探针启动前自然发生（line 203，P234-START 在 259），child B 未回、p234done=0；与 ae1/ae2 无关的既有 E4 族 halt 先到。
3. 附带未解：val boot2 discard（v11 sw=1）后串口冻结（17,317 B）、浏览器未开，无 wedge/halt 打印——静默降级一例，机制未定，不计 G4 但记账。

**去留**：ae1 同步清 sw＋去 err 保留为候选（行使双证、wedge 归零），不进产品、不谈封版，fix27 仍定版。下一候选（只建议、待主线拍板）：KF 签名再去 vec 条件（tid<0＋cs=0x08＋RF＋IF=0；或更宽 tid<0＋cs=0x08＋IF=0，须先论证 RF 位在 vec 撕裂样本中的可确证性）合并重跑 G4/G7；boot2 静默冻结先离线定性再决定是否并入。不跑 o153/产品回归/run-chain。

## §75 阶段四十六：KF 签名去 vec＋RF 条件、discard 孤儿目标释放，G4/G7 重跑

### §75.0 设计预登记（2026-12-12；落盘后再动手）

**boot2 静默冻结离线定性（s45diag/aeval-boot2-serial.log 原文）**：冻结紧跟 discard——line 233-234 unlock/focus term，line 244 F60GUARD（me=1 seq=1388 ocur=5 otgt=0x54，switch 窗口内）与 F57V11（fa=4D297F0 vec=0D bad=11 rip=202 cs=8 fl=10002）交错，line 245 [F61DISCARD] site=v11 me=1 sw=1，其后仅两条 USB MOUSE 垃圾码＋一条 [F48PARK] SUM me=1 total=4000 即 EOF（17,317 B；对照 boot1 discard 后浏览器打开、F48PARK 37 条，boot4 77 条）。无 wedge/halt/F59 打印。定性：discard 在 switch 窗口内（sw=1）放弃 outer sched_common 尾部，ae1 只清 sw/streak；outer 已在窗口前写 nxt->on_cpu=me、cur_cpu[me]=nxt（sched.c 2466 行序），若 outer 目标为普通线程而 discard 时 cur 已是 idle_ctx，该目标 state=1/on_cpu=me 永不被 pick（pick 要求 on_cpu==-1）——目标线程孤儿化。shell/桌面线程若为孤儿则浏览器永不开、输入面死；其余 CPU 转 idle 后无 park 事件、F48PARK 停发，表象全机静默冻结（非 halt、非活锁）。F60GUARD otgt=0x54 为窗口内普通目标的直接证据（该记录可能属前一 cycle，故定性为机制成立、样本绑定为强推断不作实锤）。处置补丁（af1）：discard 且 sw=1 时扫描 th[]，state==1 && on_cpu==me && pinned_cpu<0 && &th[i]!=cur 者 on_cpu=-1 释放回 runnable 池，[F61DISCARD] 行加 rel= 计数作行使证据。安全性：discard 在本 CPU IF=0 上下文且 cur==idle_ctx[me]，此刻本 CPU 上无普通线程在执行，on_cpu==me 的普通线程按构造即孤儿；sw=0（outer 已完成）不扫描、零触碰；pinned 线程不释放（pick 本就跳过、走专属路径）；守卫 (b) 本体不撤。

**KF 签名去 vec＋RF**：boot3/4 终局帧 vec 同撕为 0x52，vec==13 挡真样本（§74.2）。RF 位可确证性论证：boot4 链 F59FIX fl0=10002→fl1=2（V10 修复清 RF），E4-REC vec=52，二次 fault 终局帧 fl 在交错打印中不可读（HLT:KF 前 vec/rip/rsp/ss 可读、fl 缺失）；且修复后 fl=2 意味着二次帧 RF 大概率已被清——RF 条件既不可确证、又可能结构性挡真样本，与 err/vec 同课。故签名改为 tid<0＋cs=0x08＋IF=0（vec、RF、err 全去）。
- 剩余字段撕裂面分析：tid 非帧字（sched_current_tid 取 cur_cpu），非撕裂面，但 cur_cpu 可陈旧（boot2 孤儿形态）——误判后果是 idle discard 本身，cur!=idle 时 discard 返回 0 保 halt，双重门。cs 为帧字是撕裂面：撕成非 0x08 时签名不中、保 halt（fail-safe 方向）；撕成 0x08 假命中须同时 tid<0＋IF=0。IF 为 fl 帧字一位是撕裂面：撕成 IF=1 挡真样本（halt，fail-safe）；撕成 IF=0 假命中同上双条件。最坏误杀：idle 上下文真实内核 fault（cs=8、IF=0，如 IRQ handler 内 fault 或 idle 本体 bug）被 discard 吞掉重进 idle 而非 halt——有界：discard cap 1024/boot 后 [HLT:F61CAP]，且仅 AP idle 上下文、ring3 与普通线程 fault 不受影响；掩盖真实 bug 的代价换每 boot 可达的 E4 后果不丢 CPU，与 ad1 既定取舍一致、范围仅扩 vec/RF 两维。
- 合法帧命中面：正常 idle fl=0x202（IF=1）不中；idle 上 IF=0 的合法帧只存在于中断/fault 处理中，KF 尾部仅未被其它路径消费的 kernel fault 到达。

**定向注入新增**：shape5 veckf（gate 重定向＋fault 头撕 vec=0x52、cs=8、fl=0x2 即 RF 清/IF0、rip=fault_dispatch，复刻 boot4 终局形态，KF 尾须 discard）；shape6 orphan（switch 窗口 hook 在 outer 目标为普通线程时置 cur_cpu=idle 后 int 0x0D，fault 头深撕 cs=0，V11 discard 须 rel>=1 释放孤儿目标、调度恢复）。probe234 加 ARMVECKF/VECKF-OK、ARMORPHAN/ORPHAN-OK 两段。

**门禁沿 §74**：G1 自测全绿；G2 RF≥2 boot；G3 deep/win/idle/kf/errkf/swwin/veckf/orphan 各≥2 boot（orphan 另须 rel>=1、零 wedge）；G4 val 零 HLT:F52/F59IDLE/KF/F61CAP、零 wedge、修复总数≥2；G5 处置/检测配对；G6 串口上限 inj<128K val<256K；G7 val READY 4/4、inj p234done≥2 每 boot。ac1 仪器保留（val 链）。不改阶段三十修复、V9/V10/V11 检测；处置仅 KF 签名＋discard 孤儿释放两处。

**§75.0 修正（动手前核源）**：thread_index 为指针差、MAXT=64，otgt=0x54=84 系 idle_ctx[1] 索引而非普通线程——boot2 该窗口 outer 目标即 idle 本身，孤儿普通目标推断不成立于此记录，boot2 冻结机制降级为未定（discard 后静默、浏览器未开、无 wedge/halt 的事实不变；可能同源撕裂另伤 shell/桌面帧）。af1 孤儿释放保留为有界防御（构造上 on_cpu==me 且 cur=idle 的普通线程必为孤儿，rel= 计数在 val 中作自然发生与否的证据），不宣称修复 boot2；shape6 定向只证明该防御行使。G4 不因 boot2 形态单独加门，val 浏览器 open 数照常记录报告。
