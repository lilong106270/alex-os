# Alex OS 进度（自动同步自 hunt 检查点尾部，2026-12-12）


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

### §75.1 实现＋定向轮＋val 轮（2026-12-12）
af1（KF 签名 tid<0＋cs=0x08＋IF0；discard sw=1 时孤儿释放 rel=）双链，af2（shape5 veckf、shape6 orphan）inj 链，probe234 加两段。构建 afinj 09f4a3d438b3c4c3（首轮）/129ff9b4b6ed9245（orphan hook 排除 BSP 后重打）、afval 0bd011a57b9e284a。首轮 inj RESULT 1/4：veckf 三 boot 到达全 discard site=kf；orphan boot1 me=1 rel=1 行使，boot2/4 hook 在 BSP me=0 误触发（idle_ctx[0] 无效、discard 返回 0）[HLT:F59IDLE]，boot3 探针前自然 [HLT:CR]。修 hook 排除 bsp_idx 后重跑 inj RESULT 3/4 P234-PASSx2。val 1×4 RESULT 13/56、浏览器 3/4。

### §75.2 阶段四十六裁决（2026-12-12）：vec/RF 去除行使成立，门禁 FAIL（G3/G4/G5/G6/G7）
**行使成立**：定向 veckf/orphan 各 3 boot（每 boot 两跑 veckf discard site=kf、orphan rel>=1、零 wedge/halt）；val boot2/3 自然 KF discard site=kf sw=1（新签名抓获），val wedge/F59IDLE/F52/F61CAP 四 boot 全零、修复总数 17、discard 3。val rel 全零——自然孤儿目标未发生，孤儿释放仅定向行使、保留为防御不宣称修复 boot2。
**门禁（analyze75.py exit 3）**：G1 PASS；G2 PASS（RF 3 boot）；**G3 FAIL**（idle/kf/errkf 计数各 1 boot——[F61INJ] 打印交错使正则漏计，discard 计数证明形状已跑，属仪器计数面）；**G4 FAIL**（val boot4 [HLT:KF]=1：me=0 BSP、fa=4D29E40 vec=30 rip=yield，tid=0 非 idle 上下文，签名 tid<0 结构性不覆盖 BSP home）；**G5 FAIL**（处置/检测配对计数被交错漏计污染）；**G6 FAIL**（inj boot3 136,568 B＞128K，新增两段探针串口增长）；**G7 FAIL**（inj boot2 p234done=0：探针前自然深撕 discard site=v10 sw=1 rel=0 后串口冻结，ae val boot2 静默冻结形态复现，机制仍未定）。
**去留**：af1 保留为候选（vec/RF 去除双证、orphan 防御有界），不进产品、不谈封版，fix27 仍定版。下一候选（只建议、待主线拍板）：①BSP home KF 处置（th[0] 非无状态 idle，discard 语义须单独论证：重进 shell/desktop 入口或 park 恢复）；②discard 后静默冻结定性（两样本：ae val boot2 v11、af inj boot2 v10，均 sw=1 rel=0，discard 后无 wedge/halt/F48PARK 续发）；③analyze 计数交错鲁棒化＋inj 串口预算随探针段数调整。不跑 o153/产品回归/run-chain。串口存档 s46diag/（本地）与备用机 results/o152-fix28s7afinj/、o152-fix28s7afval/；QEMU 空闲。

## §76 阶段四十七：discard 后静默冻结定性＋BSP KF 处置＋analyze 鲁棒化

### §76.0 设计预登记（2026-12-12；落盘后再动手）

**静默冻结两样本离线对照**（s45 aeval-boot2 site=v11 / s46 afinj-boot2 site=v10）：共同点 me=1、sw=1、rel=0、n=1（本 boot 首 discard）、日志仅约 17.5KB（浏览器未开的早期）、discard 后全机静默（无 VGPU flush、无 F48PARK 续发、无 wedge/halt）；样本一 discard 后仅 USB MOUSE 垃圾码×2＋[F48PARK] SUM me=1×1 即 EOF。sw=1 discard 多数恢复（s45/s46 共 20+ 例），冻结是少数。对照定性假说：**sched_lock 泄漏**——discard 放弃 outer 上下文，若 outer 当刻持有 sched_lock（8 个取锁点全在 sched.c，spin_lock 关中断自旋），锁永不释放，其余 CPU 在下一次 sched_common 入口 IF=0 自旋、全机静默；discard CPU 本身进 idle 短暂存活（样本一 F48PARK me=1＋USB 垃圾码为其余 CPU 撞锁前残响）。sw 窗口正常形态下锁已释放（sw 置位于 unlock 前一条、switch_exit asm 清除），故多数 sw=1 discard 恢复；冻结样本为 discard 落入持锁子窗口（或 sw 陈旧时 discard 落入其它持锁路径）。离线证据与假说相容但未实锤（无锁状态记录），本轮以仪器＋定向复现定罪，不硬凑。

**仪器＋处置（ag1，sched.c）**：sched_lock owner 追踪（8 取锁点改走 f64 包装，owner=me+1，释放前清零）；discard 时若 owner==me 则强制释放并打 [F64LOCKREL]，[F61DISCARD] 行加 lk=（owner 原值）作自然样本证据；sched_tick BSP 每 200 tick 打 [F64HB]（tick＋四 CPU heart＋lock owner），未来样本可分单 CPU/全机冻结。安全性：owner==me 时本 CPU 是唯一持锁者且 outer 已被放弃，强制释放是唯一恢复路径；owner!=me 零触碰。守卫 (b) 不撤。

**定向 shape7 swlock（ag2）**：swwin hook 变体——tgt=idle 且 shape7 武装时在 spin_unlock **之前**（持锁）int 0x0D 嵌套 KF，discard 须 lockrel>=1、调度恢复、零 wedge。构造上证明持锁子窗口 discard 的泄漏与修复（无修复时锁必泄漏，不另烧一轮复现冻结）。

**BSP home KF 处置论证**：val boot4 KF me=0 tid=0 vec=0x30 rip=yield 区，签名 tid<0 结构性不覆盖。核源：th[0] 本体是 kernel_main 尾 hlt 循环（kernel.c:181），无状态；shell/beat/svc 是可迁移普通线程；BSP tick 职责（tick_count 推进、唤醒）在 sched_tick IRQ 内、不在 th[0]。故 BSP discard 语义成立：cur==&th[0] 时把帧改写为 hlt 循环入口（rflags=0x202 IF=1，rsp=投递槽顶 (u64)f+FRAME_WORDS*8——th[0] stack_base=0 无自有栈，投递槽是已知有效栈内存），saved/park_tmp 同步改写，timer 继续、sched_common 照常 pick 普通线程。签名 KF 尾 tid==0＋cs=0x08＋IF=0（与 AP 镜像）；误杀面：th[0] 为 cur 时的真实 BSP 内核 fault（如 IRQ handler 内 fault）被吞，cap 1024 有界，与 AP idle 同取舍。定向 shape8 bskf：gate 在 tid==0 时重定向 e4_gp_site、fault 头撕 cs=8/IF0，KF 尾须 discard site=kf me=bsp。论证成立，实施。

**analyze 鲁棒化**：G3 漏计真因核查——s46 inj boot1 gate=8 而 stage=fault 仅 4（veckf/orphan），idle/kf/errkf 的 fault 行整行不连续（serial_text 多段打印，段间被其它 CPU 交错；单段原子、段间可裂），discard 计数证明形状已跑。修法（只修仪器不改判据）：形状行使计数改数 `shape=<name>` 碎片（gate/fault 任一存活即行使证据，仍须 discard＋OK 标记配对）；G5 配对计数改无括号子串计数（F59FIX/F59KILL/F61DISCARD/F52DEL/F52V10/F57V11）。G6：inj boot3 136,568B 超 128K 是打印量（探针段数增长），非判据问题；inj 预算预登记调至 160K（实测 136K＋shape7/8 两段＋heartbeat 增量），val 256K 不变。

**门禁沿 §75**：G1 自测全绿；G2 RF≥2 boot；G3 deep/win/idle/kf/errkf/swwin/veckf/orphan/lock/bskf 各≥2 boot（orphan rel>=1、lock lockrel>=1、均零 wedge）；G4 val 零 HLT:F52/F59IDLE/KF/F61CAP、零 wedge、修复总数≥2；G5 配对（碎片计数）；G6 inj<160K val<256K；G7 val READY 4/4、inj p234done≥2 每 boot。不改阶段三十修复、V9/V10/V11 检测；处置仅 discard 持锁释放＋BSP 落点两处。

### §76.1 实现＋定向轮＋val 轮（2026-12-12）
ag1（sched_lock owner 追踪＋discard 持锁强制释放 [F64LOCKREL]＋BSP th[0] discard 分支＋KF 签名 tid==0＋[F64HB] 心跳＋discard 单段打印）双链，ag2（shape7 swlock 持锁嵌套、shape8 bskf gate 重定向）inj 链，probe234 加 LOCK/BSKF 两段。构建 aginj 5e301364147d1810、agval 4e6e0c4f97673657。inj RESULT 3/4 P234-PASSx2（boot1 打字面死、探针未启动）；val 浏览器 4/4。

### §76.2 阶段四十七裁决（2026-12-12）：锁泄漏类定向定罪＋修复行使，BSP discard 未行使，门禁 FAIL（G3/G6/G7）
**行使成立**：shape7 三 boot 每 boot 两跑 [F64LOCKREL]（site=v11、lk=me+1 持锁证据）＋P234-LOCK-OK＋零 wedge——持锁子窗口 discard 的锁泄漏构造定罪、ag1 强制释放修复行使。自然样本本轮未复现（val/inj 自然 discard lk 全 0）；两冻结样本的机制归属仍为强推断（无 lk 记录），但泄漏类已证、修复已覆盖该类。inj boot1 打字面死时 [F64HB] tick 推进、lk=0、discard site=kf lk=0——机器活着，非冻结样本（输入面楔死类）。val boot2 HB tick 停 0x4CE 而 F48PARK 续涨（BSP tick 疑楔、AP 调度续行），浏览器仍 4/4。
**BSP discard 未行使**：shape8 gate 零触发（shape=bskf 碎片 0/4 boot，P234-BSKF-OK 仅睡眠标记）——th[0] 为 cur 时 timer/IPI 投递在探针窗口内未发生，gate 落点不可达。BSP 分支代码已入链但无行使证据，不宣称成立。
**门禁（analyze76.py exit 3）**：G1 PASS；G2 PASS（RF 3 boot）；**G3 FAIL**（仅 bskf_boots=0，其余九形状各 3 boot——碎片计数修复生效，idle/kf/errkf 由 1 boot 回到 3 boot）；G4 PASS（val 零 HLT:F52/F59IDLE/KF/F61CAP、零 wedge、修复总数 40、discard 4、浏览器 4/4）；G5 PASS（碎片＋单段打印配对）；**G6 FAIL**（inj boot4 178,233B＞160K，自然 discard=14＋HB 打印量；预算口径须下轮预登记再定，不事后改）；**G7 FAIL**（inj boot1 p234done=0 打字面死；val READY 4/4）。
**去留**：ag1 保留为候选（锁释放双证、HB 仪器、单段打印），不进产品、不谈封版，fix27 仍定版。下一候选（只建议、待主线拍板）：①shape8 改 switch-window hook 确定性落点（me=bsp 且 tgt=th[0] 时 int 0x0D 嵌套 KF，弃 gate 重定向）后 inj 重跑；②inj 串口预算按段数＋HB 派生预登记（或 HB 周期 200→1000 tick 降打印）；③val boot2 BSP tick 楔死形态挂账观察。不跑 o153/产品回归/run-chain。串口存档 s47diag/（本地）与备用机 results/o152-fix28s7aginj/、o215-fix28s7agval-r1-state/；状态大盘已清，QEMU 空闲。

## §77 阶段四十八：BSP KF 确定性行使＋G6 预算预登记，门禁重跑

### §77.0 设计预登记（2026-12-12；落盘后再动手）

**BSP KF 确定性落点（ah2，inj 链）**：shape8 弃 gate 重定向（§76.2 gate 零触发：th[0] 为 cur 时投递窗口内未发生），改 switch-window hook——sched_common 尾（sw_inflight 置位、unlock 后，orphan hook 之后）me==bsp_idx 且 cur_cpu[me]==&th[0]（tgt=th[0]）且 shape8 武装时 int 0x0D 嵌套 KF（fl=RF+IF0，同 swwin 形态），fire 置 stage=2，fault 头撕 cs=0x08/fl=0x2/rip=fault_dispatch（ag2 形态保留），KF 尾须 discard site=kf 且 me=00000000、sw 同步清除、零 wedge/halt。gate 守卫 shape8 改为等待窗口（永不走 gate）；fault 守卫 tid==0 不变。探针 BSKF 段睡眠 4s→10s 给 BSP 切 th[0] 留窗口（th[0] 为 cur 已有 §75.2 val boot4 自然样本）。行使判据：shape=bskf 碎片＋discard site=kf me=0＋P234-BSKF-OK＋p234done>=2＋零 HLT，≥2 boot。

**G6 预算按打印量构成预登记**：s47 inj 四 boot 56,748/116,011/107,034/178,233 B。构成实测：确定性基线（探针十段＋自测）约 107–116K；[F64HB] inj 固定 61 行约 9.5K（val 随驻留时长 6–414 行、约 1–62K，val 最大 145,801 B）；boot4 超限增量非心跳非 discard 本体（discard 14 行约 1.2K），是自然撕裂簇的伴随打印——F19RING 408 行 50.0K（boot2 136 行 16.7K）、F41LAST 96 行 30.9K（boot2 32 行 10.3K）、FAULT 77 行 10.2K。自然 discard 数（8→14）与伴随打印量正相关、不可预先封顶；G6 本意是抓打印风暴/wedge 累积（§70.2 wedge boot 286K），不是封顶自然撕裂计数。故 inj 预算预登记调至 <224K（实测最大 178K＋约 25% 自然簇余量，仍低于 wedge 风暴量级 286K），val <256K 不变。本轮起按此判，不事后改。

**BSP tick 疑楔观察（ah1，双链，顺带不单独立项）**：[F64HB] 行尾加 park=（f48_park_total[bsp_idx]），与 tick/hearts/lk 同行对照；analyze77 逐 boot 报 HB tick 首/末/行数、park 首/末、F48PARK 行数。只观察不设门禁：tick 停而 park 涨＝BSP tick 楔而 park 路径续行；两者同停＝BSP 全停。

**G7 打字面重试口径预登记**：harness 已是 READY→unlock→立即打字 pace=0.12 两 attempt 定式。inj 某 boot p234done<2 且该 boot 无 P234-START 且 [F64HB] 在推进（机器活、输入面死，§76.2 boot1 形态）时，允许整轮 inj 重跑一次（新状态目录 r2、串口先存档），G3/G7 以重跑轮判；重跑再死则 FAIL，不再重试。val 不重试。

**门禁沿 §76**：G1 自测全绿；G2 RF≥2 boot；G3 十形状各≥2 boot（bskf 按上行使判据）；G4 val 零 HLT:F52/F59IDLE/KF/F61CAP、零 wedge、修复总数≥2；G5 配对；G6 inj<224K val<256K；G7 val READY 4/4、inj p234done≥2 每 boot（重试口径如上）。不改阶段三十修复、V9/V10/V11 检测；处置除 BSP 落点 hook 外不动（ah1 仅 HB 打印字段）；守卫 (b) 不撤。
