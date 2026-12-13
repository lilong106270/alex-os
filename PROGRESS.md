# Alex OS 进度（自动同步自 hunt 检查点尾部，2026-12-13）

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

## §87 阶段五十八（终局）：严重度判据预登记＋终局门禁＋封版

### §87.0 严重度加权判据预登记（2026-12-13；用户拍板，落盘后再动手，判据不事后改）
**背景**：五十七阶段证据——处置栈定罪类全闭（传播缺陷修复、RF-only 修复、深撕杀线程、idle/KF/BSP discard、discard 同步清 sw、sched_lock/serial 锁强释、预算改革 RF-only 不 ESC）；门禁 G1–G7 全绿过一次（§78）；o153 产品件三跑 3/3 halt 全零（§83）；val/o215 长负载降级两臂共有基础率（fix27 亦降级、均值 58.75），严重度 anprod 略重（§85/§86）。fix27 当年带 halt 挂账封版；fix28 封版线按严重度加权预登记如下，残余如实挂账不假装清零。
**产品形态**：approd 链（ap1 在内、观察打印剥离、纯度断言含 [F68SERREL]/[F67ESCX]、无 [F68RES]/[F68INJ]/[F67CAR]/自测/E4 武装），EFI 378f08a05f863891。inj 定向用 aprel（a16152ac，含 shape9 serhold），val 用 apval（a75f40e3）。
**终局门禁构成**：①inj 定向 aprel 1×4（全形状）；②val apval 1×4；③o153 approd 三跑；④run-chain 七项 approd（o163→o164→o157→o181→o182→o153→o215，耗时升序，独立状态目录）；⑤o215 approd 2 跑（fix27 基线沿 §85 四跑样本，不重跑）。串口先存档 results/o152-fix28s7aq/，单跑帽沿 §84/§85（o215 2,100 秒、其余 1,800 秒、inj 1,200 秒），停滞按 PID 杀 QEMU 纪律沿 §81，每轮清大盘暂存。
**严重度分级**：重＝全机停滞（串口＋HB 冻结、帽杀）或 [HLT:] halt；中＝wedge 未恢复、kern 线程 kill、[F59ESC]；轻＝nav 丢分、wedge 经 swclr 恢复。修复/discard/ESCX/SERREL 是处置工作证据，不计降级。
**通过线（逐项，任一不过即停轮不封、不改判据）**：
- G-A inj 定向：每 boot p234done≥2（§77 重试口径：HB 推进的输入面死允许整轮重跑一次）；全形状各 ≥2 boot 行使；serhold 恢复 serrel≥1 于 ≥2 boot；零 serial 泄漏停滞签名。
- G-B o153：三跑各 3/3，halt/wedge/kill 全零（§83 硬线不变）。
- G-C run-chain：o163/o164/o157/o181 全 PASS；o182 全 PASS 或单样本降级复跑一次全 PASS（§84 先例预登记）；o153/o215 链内结果计入 G-B/G-D 样本池。
- G-D val＋o215 长负载（val 4 boot＋o215 8 boot）：①discard/serial 泄漏类全机停滞＝0（ap1 定罪类硬线）；②halt ≤2 boot 且每例单 CPU（HB 其后推进、机器继续）；③wedge 未恢复＝0、kern kill ≤2 boot、ESC＝0；④val 浏览器 ≥2/4；⑤o215 approd 两跑均值 ≥55 且单跑 ≥45（fix27 基线均值 58.75、anprod 53.2，容忍带内不劣于 anprod）。
**残余挂账（封版说明如实写）**：首个 RF 创造子未定罪（hunt-C，裸机臂用户暂缓）；跨 CPU switch 楔恢复未实现（§78，释放表已备）；val/o215 基础降级率与严重度不对称未清零；载体（活 RFLAGS/同栈外层帧）未定罪；#16 低频 fault、单次大读 >131KB、SBX/DAC/Gmail 差距清单沿旧。
**封版交付（判据全过才执行）**：定版 P11-fix28，KERNEL.EFI＝approd EFI（哈希如上），install.img＋update.tar.gz 同 fix27 三件套格式存 results/，镜像上传 Drive「Alex OS 镜像」，GitHub 同步（sync-repos.sh），封版说明含残余清单，演示视频 demo-P11-fix28.mp4。判据不过：停轮报主线，不封、不改判据，fix27 仍定版。

### §87.1 执行（2026-12-13 07:11–07:33 CST，备用机 KVM）
approd 纯度断言全过（[F68SERREL]/[F67ESCX] 在场、[F68RES]/[F68INJ]/[F67CAR] 缺席，EFI 378f08a05f863891）。inj 定向 aprel 1×4 RESULT 3/4 P234-PASSx2：boot1/2/3 p234done=2、serholdok=2；boot4 p234done=0——P234-START 已达、探针行至 ARMDEEP 后死（kill=1、discard=0、HB 138 行持续推进、park 续涨，机器活、探针面死），不符合 §77 输入面死重试条件（START 已达），不重跑。serrel 仅 boot3（=2），boot1/2 serholdok=2 但 serrel=0、shape=serhold 未触发（钩子落点未命中、OK 标记照发）；boot2 hlt=1（inj 自然撕裂）。串口存档备用机 results/o152-fix28s7aq/。
按 §87.0 预登记「任一不过即停轮」：G-A 两子项红（boot4 p234done、serrel ≥2 boot），07:33 停轮——val apval 中途终止（无裁决样本）、run-chain/o153/o215 未跑，QEMU 按 PID 杀净、build EFI 还原 fix27 07f59b6d。停轮操作事故一例：pkill -f 匹配自身 ssh 命令行（已知教训复发），驱动本体已死、QEMU 另按 PID sudo 杀净，无证据损失。

### §87.2 阶段五十八裁决（2026-12-13）：终局门禁 G-A FAIL，不封 fix28
**判据逐项**：G-A FAIL（boot4 p234done=0 非输入面死无重试资格；serrel 仅 1 boot＜预登记 2 boot；零 serial 泄漏停滞签名一项过）；G-B/G-C/G-D 未跑（停轮纪律）。不事后改判据、不封版，fix27 仍定版，approd 保留候选。
**定性**：boot4 探针死为 deep 形状行使中自然撕裂处置波及探针面（机器全程活、HB/park 推进），与 §86 aprel boot1 输入面早死、§57 val 自然撕裂族同类低频事件，非处置新缺陷证据；serrel 行使不确定性源于 serhold 钩子落点命中率（§86 三 boot 命中、本轮一 boot），判据「≥2 boot」与钩子确定性不匹配是判据设计问题，须主线重新预登记才能改，本阶段不自改。
**去留/建议（待主线拍板）**：①重新预登记 G-A（serhold 改确定性落点或 serrel 行使口径按 §86 既有证据合并判定、探针面死重试口径明文）后整轮终局门禁重跑；②或接受 §86 定向证据、仅补 val/chain/o153/o215 余项。残余挂账清单同 §87.0 不变。

## §88 阶段五十九：G-A 判据重新预登记＋终局门禁整轮重跑

### §88.0 重新预登记（2026-12-13；主线拍板走 §87.2 建议①，落盘后再动手，判据不事后改）
**背景**：§87 终局门禁 G-A FAIL 不封——boot4 探针死于 deep 行使自然撕裂波及（机器活、HB 推进）；serrel 仅 1 boot＜预登记 ≥2（serhold 钩子只在 switch-to-idle 事件触发，已 idle 的 AP 不再经过，命中靠概率）。G-B/C/D 未跑。本阶段重新预登记后整轮重跑，不合并 §86/§87 旧证据放行。
**serhold 确定性落点（aq2，inj-only 测试构造）**：钩子双落点——(i) 原 switch-window tail（cur_cpu[me]==&idle_ctx[me]）；(ii) 新增 sched_common idle 早退路径（无 runnable、cur==home==&idle_ctx[me]、me≠bsp，spin_unlock 前）：idle AP 每 tick 必经此路，arm 后一个 tick 周期内必触发，不再依赖 switch-to-idle 事件。形态不变：serial_hold() 不放＋嵌套 KF int 0x0D（RF、IF=0），discard 放弃外层上下文；落点(ii) 外层另持 sched_lock，由 ag1 owner 强释（§76 shape7 先例）＋ap1 serial 强释（§86）同表回收。探针改两轮 arm＋sleep 5s（每轮独立行使机会，serrel 可累积）。产品形态 approd（378f08a05f863891）与 val apval（a75f40e3）不变，aqrel 为新 inj EFI（构建后哈希记 §88.1）。
**探针面死重试口径（明文）**：inj 轮出现下列形态之一，允许整轮重跑一次（总轮数上限 2，重跑轮须独立全过 G-A，首轮证据存档不合并计数）：(a) 输入面死——P234-START 未达且 HB 推进（§77 口径）；(b) 探针面死——P234-START 已达、该 boot p234done＜2、最后 P234 标记后 [F64HB] ≥10 行持续推进（机器活）、且该 boot kill≥1（处置波及探针面签名）。下列形态不重试、直接判红：机器死（HB 冻结/全机静默）、serial 泄漏停滞签名、serrel 行使不足（确定性落点下仍不足即钩子/补丁问题，不靠重跑）、重跑轮再现任一红项。
**判据（G-A 修订项＋其余沿 §87.0 不动，任一不过即停轮不封）**：
- G-A inj 定向 aqrel 1×4：每 boot p234done≥2（重试口径如上）；全形状各 ≥2 boot 行使；serhold 恢复 serrel≥1 于 ≥2 boot；零 serial 泄漏停滞签名。
- G-B o153 approd 三跑各 3/3，halt/wedge/kill 全零（链内一跑＋补跑两轮，样本池口径沿 §87.0）。
- G-C run-chain 七项 approd（o163→o164→o157→o181→o182→o153→o215）：o163/o164/o157/o181 全 PASS；o182 全 PASS 或单样本降级复跑一次全 PASS。
- G-D val apval 4 boot＋o215 approd 8 boot（链内 4＋补跑 4）：①discard/serial 泄漏类全机停滞＝0；②halt ≤2 boot 且每例单 CPU（HB 其后推进）；③wedge 未恢复＝0、kern kill ≤2 boot、ESC＝0；④val 浏览器 ≥2/4；⑤o215 两跑均值 ≥55 且单跑 ≥45。
**执行**：G-A 先行并裁决，过后才跑 val→chain→o153 补跑×2→o215 补跑×1；串口存档 results/o152-fix28s7ar/，单跑帽沿 §87.0（inj 1,200 秒、o215/val 2,100 秒、其余 1,800 秒），独立状态目录，停滞按 PID 杀 QEMU（禁 pkill -f），每轮清大盘暂存。残余挂账与封版交付沿 §87.0（P11-fix28、install/update 三件套、Drive「Alex OS 镜像」、GitHub 同步、demo-P11-fix28.mp4、封版说明含残余清单）。

### §88.1 执行（2026-12-13 07:34–09:33 CST，备用机 KVM）
aqrel EFI 8f16e3bbfe473bc7（aq2 双落点＋探针两轮 arm）。G-A r1：RESULT 3/4，boot2/3/4 p234done=2、serrel=4、全形状 3 boot；boot1 探针死于 ARMIDLE 后（START 已达、done=0、HB 后续 130 行、kill=2）符合 §88.0(b) 重试口径。G-A r2：RESULT 4/4 P234-PASSx2，每 boot done=2、serrel=4、12 形状各 4 boot、hlt=0——确定性落点行使成立，serrel 不再靠概率。val apval rc=124 撞 2,100 秒帽：boot1/2 浏览器 True、boot3 未完、boot4 未跑（boot2 downloads cancel 降级吃时）；三 boot hlt/wedge/esc 全零、kill=1、discard=5、serrel=1（自然接合）。chain approd（sudo 修正后）：o163 3/9（https bytes 空×3）、o164 12/12、o157 4/4、o181 11/11、o182 12/17、o153 1/3（form POST 未达）、o215 boot1 中按停轮纪律终止（G-B/G-C 已红）；chain 存档串口 hlt 全零、kill 全零、wedge 仅 o163 一例。驱动事故三例已修：chain/o153/o215 须 sudo（make_ext2_root chown）、旧 root 状态目录挡 rmtree、killqemu 须 sudo 按 PID。串口存档备用机 results/o152-fix28s7ar/（35 文件），build EFI 还原 fix27 07f59b6d，QEMU 空闲（1 僵尸待 init 回收），大盘暂存已清。

### §88.2 阶段五十九裁决（2026-12-13）：G-A PASS，G-B/G-C/G-D FAIL，不封 fix28
**判据逐项**：G-A PASS（r2 独立全过，r1 证据存档不合并）；G-B FAIL（chain o153 1/3，补跑未跑）；G-C FAIL（o163 3/9、o182 12/17；o164/o157/o181 全 PASS）；G-D FAIL（val 撞帽样本不全，o215 未成跑）。不事后改判据、不封版，fix27 仍定版，approd/aqrel 保留候选。
**定性**：serhold 确定性落点与探针面死重试口径均按预登记工作，§87 两红项已闭。今日降级重于 §84/§85（o163 TLS https 空、o153 POST 未达、val DL cancel 失败、o182 nav 丢分），但 halt/kill 签名近零（val+chain hlt=0、kill 仅 val boot1 一例）——降级形态是 nav/fetch 功能面，不是处置附带损伤复发。val 2,100 秒帽与降级 boot 时长不匹配是判据/帽设计问题（§57 同撞）。
**去留/建议（待主线拍板）**：①降级定性（o163/o153/val 三处 fetch 面失败是否同源）后重跑终局；②重新预登记 val 帽/分 boot 判据＋o163/o182 单样本复跑口径后整轮重跑；③接受严重度证据（halt/kill 近零）改判据封版。残余挂账同 §87.0 不变。

## §89 阶段六十：fetch 面同源定性＋判据修正重跑终局

### §89.0 预登记（2026-12-13；主线拍板走 §88.2 建议①＋②，不走③，落盘后不事后改）
**离线定性（§88 串口存档 results/o152-fix28s7ar/）**：三处 fetch 失败均非出网/代理/TLS 服务器面——o163/o153 目标是宿主本地服务（10.0.2.2:18443 TLS、10.0.2.2:18099 HTTP，slirp host），与备用机出网/Geph 无关。o163 串口仅 [BROWSE] open about:start、无 [TLS]/[NET] https 行：导航未达 TLS（输入面/地址栏焦点丢失形态），客机存活（HB 推进、F45BAD RF 修复 668 行）。o153 T2 nav form-post 后 submit 重发旧 GET 表单：点击落在旧页（页面未加载完/焦点时序），POST 未发出而非服务器拒收。val boot2 DL cancel 页正常加载（bytes=0xF1、NAV_DONE），失败是 cancel 动作未生效＋降级吃时撞帽。三处同源假说：长负载下 nav/输入时序降级（§85 基础降级率同族），非 fetch 通道本身坏、非处置附带损伤（halt/kill 近零）。
**环境健康前置（门禁开始前，任一不过不发车、不计门禁）**：①QEMU 无活进程（僵尸不算，qidle 按 stat≠Z 判）；②宿主端口 18443/18099 无残留监听；③fix27 同日对照 o163＋o153＋o182 三项全 PASS（fix27 EFI 07f59b6d）。对照任一红＝环境/harness 当日不健康，停轮修环境后整轮重来，对照证据存档；对照全绿后 approd 同项失败一律计门禁、不设环境排除后门。
**判据修正项（其余沿 §88.0，任一不过停轮不封）**：
- G-A 已 PASS 不重跑（跑过就不用跑了）。
- G-B o153 approd 三跑各 3/3、halt/wedge/kill 全零（沿 §88）。
- G-C run-chain 七项 approd：o164/o157/o181 全 PASS；o163/o182 链内红允许复跑一次、复跑须全 PASS（o163 9/9、o182 17/17），复跑再红即 FAIL；o153/o215 链内跑计入 G-B/G-D 样本池。
- G-D val apval 4 boot 帽 2,100→3,600 秒，须 4 boot 跑完（再撞帽即 FAIL，不缩样本）；严重度五项沿 §88.0 G-D①–⑤（停滞=0、halt≤2 boot 单 CPU、wedge 未恢复=0/kern kill≤2 boot/ESC=0、val 浏览器≥2/4、o215 两跑均值≥55 且单跑≥45）。
**执行**：环境前置→val→chain→o153 补跑×2→o215 补跑×1（链内 o215 一跑＋补跑一跑成两跑）；串口存档 results/o152-fix28s7as/，独立状态目录，停滞按 PID 杀 QEMU（禁 pkill -f），每轮清大盘暂存。全过封 P11-fix28（install/update 三件套、Drive「Alex OS 镜像」、GitHub 同步、demo-P11-fix28.mp4、封版说明含残余：首个 RF 创造子未定罪/裸机臂暂缓、跨 CPU switch 楔恢复未实现、o215 基础降级率、载体未定罪）；不过停轮报主线。

### §89.1 执行（2026-12-13 09:44–11:05 CST，备用机 KVM）
环境前置全过：端口 18443/18099 空闲，fix27 同日对照 o163 9/9、o153 3/3、o182 17/17 全 PASS——环境/harness 当日健康，approd 失败计门禁。val apval 帽 3,600 秒仍 rc=124 撞帽（09:58–10:58）：4 boot 串口齐、浏览器 open 4/4、boot4 近尾未完；nav loaded=False 遍布（boot1 b1/b2、boot3 b4/b5 两试全 False，本地服务 10.0.2.2:21501），DL 面 boot2/4 正常。逐 boot hlt/wedge/kill/esc 全零、discard=1/1/1/1、fix=11/3/1/4、escx boot1=1。chain approd 10:58 发车，o163 7/9（TLS handshake ok×4、https ok bytes×3 三轮 fetch 全达，红在套件/无故障段检查），o164 运行中按停轮纪律终止（G-D 已红）：驱动/harness/QEMU 按 PID 杀，串口存档 results/o152-fix28s7as/（20 文件），build EFI 还原 fix27 07f59b6d，QEMU 空闲，大盘暂存已清。

### §89.2 阶段六十裁决（2026-12-13）：G-D FAIL，不封 fix28
**判据逐项**：G-A 沿 §88 PASS 不重跑；G-B/G-C 未成跑（停轮）；G-D FAIL——val 3,600 秒帽再撞、4 boot 未跑完，按 §89.0 明文判红，不事后改判据、不封版，fix27 仍定版。
**定性**：fetch 同源假说修正——三处失败非出网/代理/TLS 服务器面（目标全宿主本地服务），fix27 同日对照全绿排除环境；approd/apval 长负载 nav 时序降级是真实差异（val nav loaded=False 遍布而 fix27 对照 o163/o153/o182 全达；o163 approd 今日 fetch 三轮全达但 7/9）。严重度签名仍干净（val hlt/wedge/kill/esc 全零），降级是功能面不是处置附带损伤。val 单 boot 时长约 15 分钟、4 boot 超 60 分钟帽，帽与降级 boot 时长结构性不匹配（§57/§88/§89 三撞）。
**去留/建议（待主线拍板）**：①val 分 boot 独立跑（每 boot 单独帽/单独判据）后整轮重跑终局；②nav 降级定性（apval/approd 与 fix27 的 nav 时序差异源：处置打印/修复频率/调度扰动）；③接受严重度证据改判据封版。残余挂账同 §89.0 不变。

## §90 阶段六十一：nav 时序降级定性
### §90.0 预登记（2026-12-13；落盘后不事后改）
**离线基线（§89 存档 s61diag）**：val apval 四 boot nav 全 False、零 [TCP]（submit 后 fetch 不发），每 boot 恰 1 次早期 kf discard（browser 前）、fix=11/3/1/4、hlt/wedge/kill 全零；串口 146–184KB/boot，其中 [F64HB] 71KB（boot1）。approd chain-o163 串口 85.5KB、fix=24、discard=4、kill=1，fetch 三轮全达但 7/9；fix27 control-o163 51KB、fix/discard/kill 全零、9/9。serial.c：serial_text 全程 cli＋全局自旋锁＋逐字 THR 轮询 outb（VM exit），打印量即时序扰动面。
**候选成因**：C1 处置证据打印量（串口写阻塞/锁争用）；C2 修复频率本身；C3 discard/kill 调度扰动；C4 检测器开销（本阶段不许改检测，只间接判别：打印剥离后检测原样）。
**对照设计**：三臂 fix27／approd（378f08a0）／aqprod（approd＋aq1 打印剥离：serial_text 丢弃 [F* 证据打印，白名单 [F61DISCARD]/[F59KILL]/[F59ESC]/[F68SERREL] 保留计数面，[F64HB] 落点关；检测/处置逻辑零改动）。o153×3/臂＋o163×2/臂，三臂轮转交替防环境漂移，单跑帽 900 秒；另 approd hunt5 单 boot 观察帽 1,200 秒（只判 boot1 nav）。指标：RESULT、墙钟、串口字节、fix/discard/kill/hlt/wedge 计数、nav loaded 行。
**判别规则**：aqprod≈fix27 且 approd 差 → C1 定罪；aqprod≈approd 且差于 fix27 → C1 排除，余 C2/C3/C4 以 fix/discard 计数与失败相关性判别；三臂无差 → 本负载不可复现，嫌疑转 val verify 变体（HB/自测武装）专属。停滞杀 QEMU 纪律沿 §81；每轮独立状态目录、串口先存档 results/o152-fix28s7at/、清大盘暂存。
### §90.1 执行（2026-12-13 11:18–12:28 CST，备用机 KVM）
aqprod 构建 6878522b（approd＋aq1）。o153：fix27 3/3×3 wall 160–168s；approd 3/3×3 wall 159–171s fix=3/29/20 discard/kill 全零（r2 hlt=1）；aqprod 1/3（unlock False、串口 8KB、tcp=0）、1/3（wedge=1 kill=1 tcp=0）、3/3。o163：fix27 9/9×2；approd 9/9×2 fix=2/16；aqprod 5/9（wall 466s loaded=1）、9/9。val1 approd hunt5 帽 1,200：boot1 nav b1/b2 均 loaded=True try1（fix=11 discard=0 tcp=537），boot2 wedge=1 tcp=0 帽内未完。串口存档 results/o152-fix28s7at/（49 文件），QEMU 空闲，build EFI 已还原 fix27。
### §90.2 阶段六十一裁决（2026-12-13）：C1 反转排除，降级为 val verify 变体专属＋长负载 wedge
**定罪**：C1 打印量不是 nav 降级成因，方向相反——剥离打印显著变差（aqprod 失败 3/5 跑 vs approd 0/5、fix27 0/5），证据打印的串口节拍在掩盖撕裂竞态，剥离暴露 wedge/kill/输入面死。C2 修复频率排除（approd fix=29 仍 3/3，计数与 nav 成败无相关）。C4 检测器开销排除（aqprod 检测原样却更差）。C3 discard 未单独定罪：approd 全程 discard=0 且 nav 全达，apval 每 boot 1 次早期 kf discard 后 nav 全死，但与 verify 变体（HB 周期 50＋自测/E4 武装）混杂。approd 产品形态在 o153/o163/val boot1 与 fix27 无差；残余是长负载 boot2 wedge（val1 boot2 wedge=1 tcp=0）与 apval 变体专属 nav 死。
**产品形态建议（待主线拍板）**：①证据打印保留、不剥离（剥离进产品被本轮证伪）；②val 分 boot 判据：每 boot 独立帽 1,500 秒独立判（nav loaded＋严重度计数），4 boot 分开跑不共帽，boot2+ wedge 单列严重度不与 nav 混判；③终局门禁 val 臂改用 approd 产品形态而非 apval verify 变体（verify 变体降级不代表产品）。fix27 仍定版，不封 fix28。

## §91 阶段六十二：终局门禁重跑（val 臂改产品形态）

### §91.0 重新预登记（2026-12-13；主线拍板 §90.2 三建议全采，落盘后不事后改）
**背景**：§61 定罪 C1 打印量反转排除（证据打印串口节拍掩盖撕裂竞态，剥离反暴露 wedge/kill，aqprod 不进产品）；approd 产品形态 o153/o163/val boot1 与 fix27 无差；nav 降级为 apval verify 变体专属＋长负载 wedge。主线拍板：①证据打印保留不剥离；②val 分 boot 独立帽 1,500 秒独立判、boot2+ wedge 单列严重度；③终局门禁 val 臂改 approd 产品形态（378f08a05f863891），不用 apval verify 变体。
**产品形态**：approd 不变（ap1 在内、证据打印保留、纯度断言含 [F68SERREL]/[F67ESCX]、无 [F68RES]/[F68INJ]/[F67CAR]/自测/E4 武装）。环境前置：QEMU 无活进程（僵尸不算）、端口 18443/18099/21501/21502 无残留监听、approd 哈希核对；fix27 同日对照沿 §89/§90（12-13 当日全绿）不重跑。
**val 分 boot 形态**：hunt5 harness 副本 qemu_o215_hunt5_s62.py 加 O215_ONLY_BOOT 开关（检测/判据逻辑零改动）：四 boot 分开四次调用、共用同一 ext2 盘顺序执行（DL.DB 跨 boot 语义不变，boot1 建盘、boot2–4 复用），每 boot 独立帽 1,500 秒、独立 RESULT 与串口存档、独立判。boot 未完撞帽＝该 boot 判未完，后续 boot 照跑（独立判的本意）；撞帽时 HB 冻结/全机静默记停滞（重），HB 推进记 nav 降级（轻），离线按串口尾序定级。
**判据（任一不过即停轮不封、不改判据）**：
- G-A 沿 §88 PASS 不重跑（跑过就不用跑了）。
- G-B o153 approd 三跑（链内一跑＋补跑两轮）各 3/3，halt/wedge/kill 全零（§83 硬线不变）。
- G-C run-chain 七项 approd（o163→o164→o157→o181→o182→o153→o215，独立状态目录 s62-chain-state）：o164/o157/o181 全 PASS；o163/o182 链内红允许复跑一次、复跑须全 PASS（9/9、17/17），再红即 FAIL；o153/o215 链内跑计入 G-B/G-D 样本池。
- G-D val approd 4 boot＋o215 approd 8 boot（链内 4＋补跑 4），严重度分级沿 §87.0（重＝全机停滞或 halt；中＝wedge 未恢复、kern kill、ESC；轻＝nav 丢分、wedge 经 swclr 恢复；修复/discard/ESCX/SERREL 不计降级；boot2+ wedge 单列不与 nav 混判）：①discard/serial 泄漏类全机停滞＝0；②halt ≤2 boot 且每例单 CPU（HB 其后推进、机器继续）；③wedge 未恢复＝0、kern kill ≤2 boot、ESC＝0；④val 浏览器 open ≥2/4；⑤o215 两跑均值 ≥55 且单跑 ≥45。
**执行**：val 四 boot→chain→（o163/o182 复跑如需）→o153 补跑×2→o215 补跑×1；串口先存档 results/o152-fix28s7au/，单跑帽 val 1,500 秒/boot、o215 2,100 秒、其余 1,800 秒、chain 总帽 7,200 秒，独立状态目录，停滞按 PID 杀 QEMU（禁 pkill -f），每轮清大盘暂存。中途硬红（val ESC>0 或 halt≥3 boot；chain o164/o157/o181 红或链内 o153 非 3/3）即停轮存档判 FAIL，不烧余项。
**封版交付（判据全过才执行）**：定版 P11-fix28，KERNEL.EFI＝approd EFI，install.img＋update.tar.gz 同 fix27 三件套格式存 results/，镜像上传 Drive「Alex OS 镜像」，GitHub 同步（sync-repos.sh），演示视频 demo-P11-fix28.mp4，封版说明残余如实写：首个 RF 创造子未定罪（hunt-C，裸机臂用户暂缓）、跨 CPU switch 楔恢复未实现（§78，释放表已备）、载体（活 RFLAGS/同栈外层帧）未定罪、verify 变体 nav 降级（apval 专属、产品形态无此症）、o215 基础降级率。判据不过：停轮报主线，不封、不改判据，fix27 仍定版。
### §91.1 执行（2026-12-13 12:33–14:28 CST，备用机 KVM）
环境前置：21501/21502 残留 o215-site 服务（§61 val1 孤儿，root pid）按 PID 清除后端口全空；approd 哈希 378f08a05f863891、纯度断言全过。val approd 分 boot 四调用（hunt5 副本 O215_ONLY_BOOT、共盘顺序、帽 1,500 秒/boot）：boot1 12/13 wall176s（hlt=1 KF 于检查尾段、wedge=1 swclr=1、fix=4、discard/kill/esc 全零、浏览器 open、nav b1/b2 loaded）；boot2 16/16 wall183s（全净、fix=16）；boot3 4/14 wall799s（nav b4/b5 两试全 loaded=False、wedge=1 swclr=1、hlt/kill/esc 全零、浏览器 open）；boot4 12/17 wall837s（B6 重下无进展、wedge=1 swclr=1、fix=19、浏览器 open）。val 浏览器 4/4。chain approd（13:07–13:47）：o163 9/9、o164 12/12、o157 4/4、o181 11/11、o182 17/17、o153 3/3、o215 59/60，链串口 hlt/wedge/kill/esc/discard 全零（fix 合计 99、escx o215 boot2/3=1/10），o163/o182 无需复跑。o153 补跑 run2/run3 均 3/3（hlt/wedge/kill 全零、fix=11/24）。o215 补跑 run2 rc=124 撞 2,100 秒帽（boot4 B6 中途、无 RESULT）：boot1 全净 fix=6；boot2 discard=3 serrel=1（自然接合、无停滞）、B3 sha 不符；boot3 nav b4/b5 全死、wedge=1 swclr=1；boot4 撞帽未完。串口存档 results/o152-fix28s7au/（37 文件），build EFI 已还原 fix27 07f59b6d，QEMU 空闲，大盘暂存已清。
### §91.2 阶段六十二裁决（2026-12-13）：G-B/G-C PASS，G-D FAIL，不封 fix28
**判据逐项**：G-A 沿 §88 PASS。**G-B PASS**（o153 三跑各 3/3、halt/wedge/kill 全零）。**G-C PASS**（o163/o164/o157/o181/o182 全 PASS 零复跑）。**G-D FAIL**：①discard/serial 泄漏停滞=0 过（run2 boot2 discard+serrel 自然接合无静默）；②halt=1 boot≤2，但 boot1 KF 后 HB 推进证据缺席（末 HB 在 halt 前、halt 后仅 wedge dump＋swclr、harness 尾段完成）——单 CPU 机器继续一项证据不足；③wedge 未恢复=0（val 三例＋o215 run2 一例全 swclr 恢复）、kern kill=0、ESC=0 过；④val 浏览器 4/4 过；**⑤o215 两跑均值/单跑 FAIL**——链跑 59/60，补跑撞帽无 RESULT 分数，均值≥55 且单跑≥45 无从成立，按预登记判红，不事后改判据、不封版，fix27 仍定版，approd 保留候选。
**定性**：val 臂改产品形态后 verify 变体专属 nav 全死未复现（boot1/2 nav 全达、浏览器 4/4、四 boot 全部帽内独立完成——分 boot 独立帽口径成立）；但 nav 降级在 approd 长负载仍现（val boot3 全死、boot4 B6 无进展、o215 run2 boot3 全死＋boot2 B3 sha 不符），与 §85 基础降级率同族，严重度签名干净（kill/esc 全零、wedge 全恢复、discard 释放接合）。o215 单跑时长在降级 boot 下超 2,100 秒帽是本轮直接红因（§57/§88/§89 帽结构性不匹配的 o215 版）。
**去留/建议（待主线拍板）**：①o215 补跑改分 boot 独立帽（同 val 口径）后仅重跑 G-D⑤＋②证据项，G-B/G-C 沿本轮 PASS 不重跑；②或重新预登记 o215 帽/分数口径整轮重跑；③接受严重度证据改判据封版。残余挂账同 §91.0 不变（首个 RF 创造子未定罪、跨 CPU 楔恢复未实现、载体未定罪、verify 变体 nav 降级、o215 基础降级率）。

## §92 阶段六十三：G-D 余项重跑（o215 分 boot 帽）

### §92.0 重新预登记（2026-12-13；主线拍板 §91.2 建议①，落盘后不事后改）
**背景**：§62 G-B/G-C PASS（o153 三跑 3/3、chain 七项全绿零复跑、签名全零）；G-D FAIL 两处——②halt=1 boot 单 CPU 继续 HB 证据不足、⑤o215 补跑撞 2,100 秒整跑帽无 RESULT。主线拍板：o215 改分 boot 独立帽，仅重跑 G-D⑤＋②证据项，G-A/G-B/G-C 沿既有 PASS 不重跑；G-D①③④ 沿 §91 PASS，但 §63 新 boot 池须不引入新违规（①discard/serial 泄漏停滞=0、③wedge 未恢复=0/kern kill≤2 boot/ESC=0 在新池复核）。
**产品形态**：approd 不变（378f08a05f863891，ap1 在内、证据打印保留、纯度断言同 §91.0）。环境前置同 §91.0（QEMU 无活进程、端口 18443/18099/21501/21502 无残留监听——残留 o215-site 按 PID 清、approd 哈希核对）。
**harness**：qemu_o215_hunt5_s62.py 副本 qemu_o215_hunt5_s63.py 仅加 O215_DWELL_S（Boot.stop 前驻留秒数，客机继续运行、串口 HB 继续落盘；检测/判据逻辑零改动）。每 boot 独立调用、共盘顺序（boot1 建盘、boot2–4 复用 DL.DB）、独立 RESULT/串口存档 results/o152-fix28s7av/、独立状态目录。boot 撞帽＝该 boot 未完、后续 boot 照跑，未达检查计失败。
**判据（任一不过即停轮不封、不改判据）**：
- G-D② halt 证据：先跑 val boot1 场景（approd、O215_ONLY_BOOT=1、帽 1,500 秒、dwell 90 秒）至多 3 次独立状态目录，取得 halt 样本即停该项；其后 o215 两跑 8 boot 同池。§63 池 halt boot 总数 ≤2，且每例 halt 后须有 ≥2 行 [F64HB]、tick 严格递增（单 CPU 停泊、机器继续的直接证据；dwell 保证 halt 在检查尾段亦有 HB 窗口）。val 三次＋o215 8 boot 全无 halt 时，②以计数 0≤2＋§91 样本 halt 后 wedge dump/swclr/RESULT 继续运行证据判过（无新样本不虚构 HB 证据，如实记）。中途 halt boot 达 3 或 ESC>0 或 discard 停滞即硬红停轮。
- G-D⑤ o215 approd 两跑（每跑 4 boot 分 boot 独立帽 1,500 秒/boot、dwell 45 秒/boot）：单跑分数＝四 boot RESULT 分子之和/60 固定分母（未达检查计失败，不因分母缩水抬分；与 §91.0⑤均值≥55 且单跑≥45 等价且不宽松），两跑均值 ≥55 且单跑 ≥45。
**执行**：环境前置→val boot1 dwell（≤3）→o215 run1 四 boot→o215 run2 四 boot；停滞按 PID 杀 QEMU（禁 pkill -f），每轮清大盘暂存，串口先存档。
**封版交付（G-D 全过才执行）**：定版 P11-fix28，KERNEL.EFI＝approd EFI，install.img＋update.tar.gz 同 fix27 三件套格式存 results/，镜像上传 Drive「Alex OS 镜像」，GitHub 同步（sync-repos.sh），演示视频 demo-P11-fix28.mp4，封版说明残余如实写（同 §91.0：首个 RF 创造子未定罪、跨 CPU switch 楔恢复未实现、载体未定罪、verify 变体 nav 降级、o215 基础降级率）。不过：停轮报主线，不封、不改判据，fix27 仍定版。
### §92.1 执行（2026-12-13 14:41–15:46 CST，备用机 KVM）
环境前置：残留 o215-site（pid 758687）按 PID 清除、端口全空、approd 378f08a05f863891 纯度全过、s63 harness（dwell 唯一改动）编译过。val boot1 dwell 三次：13/13、13/13、13/13（wall 307/285/289 秒，hlt/wedge/kill/esc/discard 全零，fix=9/6/4，hb=108/108/109），无 halt 样本。o215 run1 分 boot：boot1 5/13 wall944（b1/b2 nav 两试全 loaded=False、wedge=1 swclr=1 恢复、escx=1、fix=10）；boot2 16/16 wall261（kill=1 kern tid=0、fix=19）；boot3 14/14 wall195（[HLT:F45] 行 133、fix=10）；boot4 10/17 wall1492（cancel nav 两试 False、discard=1 serrel=1 自然接合无停滞、escx=20、fix=64）。run1 合计 45/60——单跑线 ≥45 恰达，但均值 ≥55 即使 run2 满分 60 亦仅 52.5，数学上不可能，按 §92.0「任一不过即停轮」于 run2 boot1 中途停轮（driver/harness/QEMU 按 PID 杀，partial 串口存档，签名全零）。串口存档 results/o152-fix28s7av/（23 文件），大盘暂存已清，QEMU 空闲，build EFI 仍 fix27 07f59b6d。
### §92.2 阶段六十三裁决（2026-12-13）：G-D② PASS、⑤ FAIL，不封 fix28
**判据逐项**：G-A/G-B/G-C 沿既有 PASS。**G-D② PASS**：§63 池 halt=1 boot≤2（o215r1-boot3 [HLT:F45]），halt 后 [F64HB] 81 行、tick 616→16884 严格递增、该 boot RESULT 14/14——单 CPU 停泊、机器继续直接证据成立，§91 证据缺口补齐。G-D① PASS（discard=1 serrel=1 无停滞）；③ PASS（wedge 1 例 swclr 恢复、kern kill 1 boot≤2、ESC=0）；④沿 §91 PASS。**G-D⑤ FAIL**：o215 run1 45/60，均值线数学不可能，不事后改判据、不封版，fix27 仍定版，approd 保留候选。
**定性**：分 boot 独立帽口径成立（每 boot 帽内独立完成、RESULT 齐全，boot4 wall1492 贴帽完成）；红因是分数本身——boot1 nav 全死丢 8 分＋boot4 cancel nav 死丢 7 分，与 §85/§91 基础降级率同族，严重度签名干净（esc=0、wedge 全恢复、discard 释放接合、halt 单 CPU 继续）。o215 approd 分数样本池更新：59（§62 链）、45（§63 run1），均值判据在当前降级率下不可达。
**去留/建议（待主线拍板）**：①接受严重度证据、重新预登记 o215 分数口径（如单跑线/严重度加权）后重跑；②nav 降级根因 hunt（boot1 b1/b2 全死形态与 wedge 时序对照）；③维持 fix27 定版、fix28 处置栈作候选挂账。残余同 §91.0 不变。
