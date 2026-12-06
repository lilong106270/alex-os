# Alex OS 进度（自动同步自 hunt 检查点尾部，2026-12-06）


**前提（§32.2 定案，不重查）**：dispatch gate 已实证关死帧格通道（受害帧两次被扫掠均在消费关口逐字恢复、epilogue 消费恢复后原像），gate 保留。残腿＝嵌套处理链压栈的扫掠半径大于帧：帧以下、被恢复上下文仍依赖的活栈内容（外层 sched_common/switch_exit 在飞栈状态）同被破坏，同事件仍 halt。处置方向（§32.2 明示）：让调度类向量的投递根本不落在本栈——投递改走 IST；本内核到达调度器时 SS 为空选择子、iretq 五字尾自帧恢复 rsp，IST 帧回程天然成立（§32.1 消费点盘点：四处消费点中 epilogue 为在飞消费、switch_exit/switch_exit2 皆暂存副本消费、thread_launch 只消费 craft 帧——投递栈存续不被任何消费点依赖）。

**向量盘点与 IST 槽位分配**（TSS ist1–ist7：阶段一已占 1=#DB、2=NMI、3=#DF、4=#MC；余 5/6/7 三槽、四向量）：

| 向量 | 处理者链 | 槽位 | 依据 |
|---|---|---|---|
| 0x20 定时器 | ti→sched_tick→sched_common | **IST5 独占** | 真异步（LAPIC）；可在他链 sti 窗口内投递（E4 钩子 sched.c sti＋IPI 即此形态的实证） |
| 0x31 重调度 IPI | ii→sched_ipi→sched_common | **IST6 独占** | 真异步（跨 CPU send_ipi）；与 0x20 对称——两异步源若共槽，一帧在飞未停泊时另一源投递将重置 rsp 覆写在飞帧，正是要消除的通道形态，故分槽 |
| 0x30 yield 陷阱 | yi→sched_tick_yield→sched_common | **IST7 共享** | 同步软陷阱：全树唯一投递点 `int $0x30`（thread_yield，sched.c:986） |
| 0x32 睡眠陷阱 | si→sched_sleep_trap→sched_common | **IST7 共享** | 同步软陷阱：全树唯一投递点 `int $0x32`（thread_sleep_ticks） |

- **共享不变量 S7（0x30/0x32 共 IST7 的安全性）**：两向量的投递当且仅当线程上下文执行其唯一 int 指令；其处理链（sched_tick_yield／sched_sleep_trap→sched_common 及其被调用者）内无任何路径回到 thread_yield／thread_sleep_ticks——实读核对：thread_yield 全部调用者＝process.c 等待环＋thread_exit，thread_sleep_ticks 调用者＝线程上下文等待原语，皆线程上下文；调度处理链只直调 sched_common，从不经陷阱 API。故同一 CPU 上 IST7 至多一帧在飞未停泊；停泊后消费走 saved[] 副本（§32.1 盘点②③），IST 原帧弃置，后续投递重置 rsp 覆写弃置帧无害。IST7 处理期间 IF=0，掩码投递（0x20/0x31）不可达；异常投递走 IST1–4 独立槽。0x21/0x2C（ki/mi）不进 sched_common、无调度扫掠，按 §32 审计维持 ist=0＋gate 覆盖，不在本阶段迁移范围。

**栈深预算（每槽 16KiB，与 IST1–4、TSS rsp0 开关栈（tss_stack[16384]）、LX_KSTACK_BYTES 同规格）**：
- 固定开销：投递帧 22 字＝0xB0＋桩/dispatch 路径 ≪1KiB。
- 主体链 sched_common 及最深被调用链（切换停泊/reap/lx_switch_fs/netrx 延迟）：该链今日在 CPL3 投递时全程跑在 16KiB rsp0 开关栈上——每一次用户线程抢占即其实证，链深已被现网约束在 16KiB 内；CPL0 投递改走 IST 后链与栈规格均不变。
- 叠加项：链内嵌套 #PF（ist=0、同 CPL 投递落当前栈）帧＋fault_dispatch 链——今日同样叠加在 rsp0/线程栈上，总深度同受现网约束，#PF 停泊模型（副本消费）不变。链内 #DB/NMI/#DF/#MC 各走 IST1–4，不占本栈。
- 实证兜底（预登记）：verify 构建以 hunt27 仪器测三新槽高水位（栈底涂 0xA5…、[IPI31-POST] 时机扫描报 [F33HW] 每槽最小剩余）；判据⑦要求每槽实测最小剩余 ≥2KiB，不达则停轮、改 32KiB 再验。
- .bss 增量：BSP 3×16KiB＋AP 8 CPU×3×16KiB＝432KiB（ist_stack [4]→[7]、ap_ist_stack [][4]→[][7]）。

**IST 栈自身重叠风险处置**：
- 同向量重入：0x20/0x31 为中断门（入场清 IF、产品处理链不 sti——实读 interrupt_dispatch 与四处理者均无 sti；基线 sched.c 的 sti 仅在 E4 仪器条件内、产品不武装），同向量在处理期间不可再投递（LAPIC 内挂起，EOI 后到达时前帧已消费/停泊）；0x30/0x32 由 S7 排除；IST1–4 沿阶段一 I2 纪律不变。
- 异向量共槽：仅 IST7 一对，S7 处置（上）。
- 切换弃置：处理链切换上下文后 IST 栈弃置、下一投递重置栈顶，为设计内行为（回程论证见前提段）。

**与 dispatch gate 的分工**：
- IST（本阶段）：迁离扫掠源——0x20/0x30/0x31/0x32 的投递帧＋整条处理链（含其嵌套压栈）只落各自 IST 栈，帧以下任何线程/开关栈活状态不再被调度投递触及，§32.2 残腿的产生面关闭。
- gate（保留，patch_fix28c 零改动）：消费关口逐字恢复的最后防线，覆盖面不变 {0x20,0x21,0x2C,0x30,0x31,0x32}＋无处理者向量。对 IST 四向量防非调度源（0x21/0x2C 链、#PF 链等仍在当前栈运行者）残余扫掠触及已停泊/在飞帧的情形；对 0x21/0x2C 是唯一防线。复验中 [F32GATE] 计数为其工作证据（可非零、非失败）。
- 两者正交：IST 消除扫掠产生面、gate 消除扫掠消费面；阶段一（只 IST 异常向量）与阶段三（只 gate）各单独未竟全功，本阶段合并即 §31/§32 既定路线收官。

**不变量**：
- J1：四向量投递时 CPU 无条件（任意 CPL/IF）自 TSS IST5/6/7 装 rsp，其帧与处理链永不落线程栈/开关栈。
- J2：IST7 共享不变量 S7 成立（上）。
- J3：帧消费模型零改动（§32.1 四消费点不变）；gate／fix28b 停泊／守卫 (b)／#PF/#GP 停泊模型零改动。
- J4：启动顺序沿现行：BSP gdt_install（置 ist1–7）在 idt_init 之前（kernel.c:129）；AP ap_gdt_install 在 idt_reload 之前。AP trampoline 期无 TSS 窗口与阶段一同口径接受（该窗 LAPIC 未启、不收 0x20/0x31；0x30/0x32 为同步陷阱、trampoline 不执行其 int 点）。

**实现（patch_fix28d.py，product/verify 双模，叠在 fix28＋fix28b＋fix28c 之后）**：
- idt.c：idt_exception_gates() 尾增 sg_ist(0x20,isr32,5)；sg_ist(0x31,isr49,6)；sg_ist(0x30,isr48,7)；sg_ist(0x32,isr50,7)（isr32/48/49/50 既有 extern 声明与桩，不新增桩）。
- kernel.c：ist_stack[4]→[7]；gdt_install 增 tss.ist5/6/7 置值（槽序 5=timer、6=IPI、7=陷阱对）。
- smp.c：ap_ist_stack[][4]→[][7]；ap_gdt_install 增 ap_tss[idx].ist5/6/7 置值。
- verify 侧另加 patch_o152hunt27.py（仅 verify 链）：三新槽涂 A5＋f33_hw_bsp/f33_hw_ap 高水位函数＋sched.c [F33HW] 扫描打印（挂 [IPI31-POST] 时机）。

**预登记复验判据（跑前登记，承 §32.1 口径并加严⑤⑦⑧）**：verify 构建（s3fix 全链＋fix28d verify＋hunt27）o215 E4-on ×6 轮 24 boot：①halt=0 全 boot；②每 boot 有 RESULT；③F32TEST A/B 全 pass；④stage-mismatch=0；⑤FRM17 开火＝0（IST 后扫掠源已迁离，FRM17 再开火即残腿未闭、判红——比 §32.1 更严）；⑥[F32GATE] 修复计数可非零，但须与 halt=0 并存方算防线生效；⑦[F33HW] 每槽最小剩余 ≥2KiB；⑧IST 啮合阳性：串口 [EPI]/[F19RING] 中 0x20/0x31 帧址落入构建 map 的 ist_stack/ap_ist_stack 地址区间。§27 场景回归：verify 链含 hunt22 全套，F22TEST/F17TEST 正对照每 boot 在场且 pass 即旧通道仍闭合。产品构建 o215 ×4 轮：RESULT 全在、halt=0、无回归。任一红 → 停轮写卡点，不进门禁，fix28 不封。

### 33.2 实现与构建（2026-12-05 23:3x–23:52）：四补丁全过、双构建成功

- patch_fix28d.py（product/verify 双模）已写并全锚命中：idt.c 四条 sg_ist（0x20→5、0x31→6、0x30→7、0x32→7）；kernel.c ist_stack[4]→[7]＋ist5/6/7 置值；smp.c ap_ist_stack[][4]→[7]＋ist5/6/7 置值。product 与 verify 两链的 idt 锚点同文（`sg_ist(18,isr18,4);}`），一次命中。
- patch_o152hunt27.py（仅 verify）已写：kernel/smp 两文件在 fix28d 置值行后涂 0xA5 漆＋EOF 追加 f33_hw_bsp/f33_hw_ap；sched.c 的 f33_scan_all 定义＋挂钩在 hunt13 post-E4 snapshot 行后。首跑构建失败一次：f33_scan_all 定义初版插在 sched_tick_yield 前（位于调用点之后）→clang 报 undeclared；已改锚至 sched_common 定义行前，重跑成功。此为仪器自身的排序 bug、与产品补丁无关。
- 产品构建 build_fix28s4prod.sh 成功：BOOTX64.EFI.fix28s4 sha256=b7367aa0b52cf265866e718a9325ae65f88337ef20e102aed6a4cee289d6b2de（6,773,760 B）；纯度表全过（[F33HW]/f33_hw 等仪器串缺席）；final hashes：isr=06567334e1060036 idt=851ac97f2325294f kern=01ff0835e9d93978 smp=8a21a6a17d477a43 cabnd=130832dd524a573c sched=227d26a8ff7e8748 schedh=c47efbfc66e834c8。
- verify 构建 build_fix28s4fix.sh 成功：BOOTX64.EFI.fix28s4fix sha256=2b71bd290020f910…（6,810,112 B）；构建后基线已自动还原。
- IST 栈地址（relink /MAP 对 fix28s4fix 核验，apic_id 校验通过）：ap_ist_stack VMA=0x14DD5E540（RVA 0xDD5E540，跨度 0xE0000）；ist_stack VMA=0x14DE5EA90（RVA 0xDE5EA90，跨度 0x1C000）。运行时址＝[SWIN] base＋RVA。

### 33.3 复验红灯（2026-12-06 00:13–00:25）：round 1 boot1/boot2 双双被 [SFRAME] bad-rsp 守卫停机——按预登记纪律停轮

- 现象：r1 boot1（串口 35,269 B）与 boot2（30,281 B）均以 `[SFRAME] halting` 收尾；无 [FAULT]、无 "kernel fault - halted"。boot2 串口自 00:13 停滞、QEMU 驻留，按协议核 PID 后依次停 runner（2320183）→harness（2320190/2320192）→QEMU（2322227，sudo），无残留。两 boot 串口已存 results/o152-fix28s4fix/。
- 守卫记录：boot1 `[SFRAME] bad-rsp tid=0x59 rspv=0x3AD53530 faddr=0x3AD53490 rip=0x2D1702C3 stack_base=0x46BD000`；boot2 `tid=0x58 rspv=0x3AD37530 faddr=0x3AD37490 rip=0x2D1702C3 stack_base=0x45B5000`。两 boot 的 [SWIN] base 同为 0x2CF8D000。
- 地址裁决（map §33.2）：boot2 faddr RVA=0xDDA7490，落在 ap_ist_stack 内（偏移 0x48F50＝CPU2 块、slot 4＝IST5 定时器、槽内 0xF50——投递时 IST5 栈已深约 0x3000 的嵌套帧）；boot1 faddr RVA=0xDDA6490，偏移 0x47F50＝CPU2 块 slot 3 槽顶 −0xB0 的 fresh 帧位置，且与 [SMP-DIAG] idlestate 所报 idle 线程 frame_addr 同值（slot 3 按下标为 IST4，其帧产生路径——投递/构造——待源码级复核，不影响定性）。两例 rspv 均恰＝faddr+0xA0。
- 毒性排除：两 boot 的 [IPI31-DIFF]=0、[FRM17]=0、[F32GATE]=0、[FAULT]=0——无 o152 毒化证据；守卫是在消费前主动停机（fail-loud 按设计工作）。
- **根因定性**：fix28b 的环 0 回放规则把恢复 rsp 推导为 rspv＝frame_addr+0xA0，其前提是帧投递在线程自己的内核栈上（同特权级投递只压 3 字尾、rsp 槽不存在）。IST 投递必然换栈、硬件压全 5 字尾——帧的 rsp 槽是真值、而 frame_addr 落在 IST 栈（.bss）上，fa+0xA0 必然落在线程栈范围之外 → bad-rsp 必然开火。凡调度向量帧被停泊后再回放（sched_ap_start 路径）必中，故两 boot 皆早段停机（E4 窗口未及开启，[E4-REC]=0、DBTEST 未跑）。直接切换路径不经此推导、两 boot 在停机前调度流量正常（[SWHIST] 持续）——损伤面仅限停泊回放路径。**这是阶段二回放规则与阶段四 IST 迁移的交互缺陷，不是 o152 毒化复发，也不是 gate 失效。**
- 判据对照 §33.1：①halt=0 **红**（守卫停机 2/2 boot）；余项未及评估。按预登记纪律：停轮、不进产品回归与门禁、**fix28 不封**（现行定版仍为 fix27）。产品件 BOOTX64.EFI.fix28s4（b7367aa0…）仅留档，不得交付：其回放路径含同一缺陷。

### 33.4 修复方向（阶段五输入，已定性、未实现）

- patch_fix28e（fix28b 修正案）：停泊时记录帧是否 IST 投递（frame_addr 落入 ist_stack/ap_ist_stack 范围；两数组现为 kernel.c/smp.c 的 static，须加导出谓词或改 extern 可见）；回放分流：IST 帧 → rspv＝saved[FR_RSP]（真槽值）按既有 bad-rsp 范围校验、switch_exit2 的 R＝saved[FR_RSP]（5 字尾写 [R−40,R) 落在被中断线程自身栈顶下方的未用区，与硬件投递同构）；非 IST 帧 → 现行规则（rspv＝fa+0xA0、R＝fa+0xA0）不变。bad-rsp 打印与守卫 (b)、gate 均不动。
- 实现前须源码级复核两点：①boot1 slot 3 帧的产生路径（确认 IST 帧判据覆盖之）；②switch_exit2 尾写窗口对 R＝saved_rsp 的精确字节范围（以 isr.S 现行实现为准）。
- 复验沿 §33.1 预登记判据全项重跑（x6 轮 24 boot＋产品 x4＋门禁），绿前 fix28 不封。

## §34 修复阶段五：patch_fix28e——回放规则与 IST 的交互修正（2026-12-06）

### 34.1 源码级复核（§33.4 两项，先行完成）

**① boot1 slot 3 帧的产生路径——§33.3 的地址裁决有算术错误，帧实为 IST5 定时器帧（本机 python 精算，[SWIN] base＝0x2CF8D000、ap_ist_stack RVA＝0xDD5E540 与 build/BOOTX64.map.fix28s4fix 一致）：**

- boot1 故障帧 faddr＝0x3AD53490：RVA 0xDDC6490、数组内偏移 0x67F50＝**CPU3 块（idx＝CPU 号，smp.c ap_entry/ap_gdt_install 实读确认）、slot 4＝IST5（0x20 定时器）、槽顶 −0xB0**。§33.3 所记「CPU2 块 slot 3＝IST4、fresh 帧」系手工减法错位（0x3AD53490−0x2CF8D000 误算 0xDDA6490）；boot2 故障帧 0x3AD37490 同理实为 **CPU2 块 slot 4＝IST5、槽顶 −0xB0**（§33.3 记「槽内 0xF50、已深约 0x3000」亦错，实为标准首投递深度）。三台 AP idle 的 idlestate fa 呈同一形态：各自 CPU 块、slot 4、槽顶 −0xB0（间隔恰 0x1C000＝一块）。
- 产生路径（源码链完整）：AP idle 线程在自身 1MiB 栈的 hlt 环运行（saved rip 三台同址、saved rsp＝stack_base＋0xFFFC8＝栈顶 −0x38，与 ap_idle_fn 浅链吻合）→ 0x20 定时器投递，fix28d 后 CPU 自 TSS ist5 装 ap_ist_stack[cpu][4] 栈顶 rsp，硬件压全 5 字尾＋桩压 17 字，帧基址恒＝槽顶 −0xB0（22 字）→ sched_tick→sched_common park：环 0 帧 frame_addr :＝(u64)f（sched.c park 段），即 IST5 槽顶 −0xB0 → 其后该 idle 被他线程换入时走 sched_common 回放，fix28b 的 rspv＝fa＋0xA0 落在 .bss IST 区、与 nxt->stack_base（PMM 栈区）范围校验必然冲突 → bad-rsp。**无第三产生路径**：craft 帧（craft_frame/thread_create_frame/sched_ap_start）的 frame_addr 恒在线程自身栈顶槽、首次 park 即被投递址覆盖；§33.4 的「frame_addr 落入 ist_stack/ap_ist_stack 范围」判据天然覆盖本路径。定性不变（阶段二回放规则×阶段四 IST 迁移的交互缺陷、非毒化复发），但向量归属更正为 0x20/IST5——同时说明该缺陷对 0x20/0x31（IST5/6）停泊回放普遍成立，非 #MC 小概率路径。

**② switch_exit2 尾写窗口精确字节范围（实现在 sched.c 的文件级 __asm__ 块、由 patch_fix28b 注入——§33.4 所记「isr.S」为误记，isr.S 内无 switch_exit2）：**

- 以 R（%r10）为基准的全部写：[R−32] 暂存 saved rcx（字 12）；[R−24] rip（字 17）；[R−16] cs（字 18）；[R−8] rflags（字 19）；[R＋0] rsp（字 20）；[R＋8] ss（字 21）。**总写窗＝[R−32, R＋16)，共 48 字节**；其后 rsp :＝R−24，回读仅 [R−32]（rcx 暂存）与 iretq 弹栈 [R−24, R＋16)，无其他栈读写；窗口内纯 asm、IF＝0、提交点（sw_inflight 清零）在 GPR 恢复之前。
- R＝saved[FR_RSP]（IST 帧）时窗口落在被中断线程自身栈的 [rsp−32, rsp＋16)——与现行非 IST 路径（R＝fa＋0xA0，其值按构造即被中断 rsp）**逐字节同位**，不引入新危险类：[R, R＋16) 是 rsp 之上的空栈（同栈投递时硬件帧与别名字 20/21 所在），[R−32, R) 为栈顶下死区、唯一消费者是 switch_exit2 自身且在控制转移前消费完毕。前提：rspv 必须先过 bad-rsp 范围校验再调用 switch_exit2——sched_common 现行顺序（校验块→staging→消费）满足之；IST 帧的 saved[FR_RSP] 由硬件投递时压入（IST 投递恒压 5 字尾，与同特权级投递只压 3 字、字 20/21 别名栈顶字的非 IST 帧本质不同），是真值而非别名。
- 结论：§33.4 修正案**无需调整**，按原文实现：停泊时以投递址 f（非重定位后的 frame_addr）判定并记录 frame_ist；回放分流 rspv 与 switch_exit2 的 R；非 IST 路径逐字不变。补充一条实现约束：frame_ist 须在每次 park 时按本次投递重写（线程槽回收复用），craft 两站点显式置 0。

### 34.2 实现与构建（2026-12-06）

- **patch_fix28e.py**（产品补丁，叠 fix28d 之后；product/verify 双模同锚）：sched.c 加 thread_t.frame_ist 字段＋frame_on_ist()/frame_resume_rsp() 帮手（park_slot 声明后）＋craft 两站点 frame_ist=0＋park 时以投递址 f 记录＋bad-rsp 的 rspv 改走 frame_resume_rsp（打印不动）＋sched_common 消费与 sched_ap_start 的 switch_exit2 的 R 改走 frame_resume_rsp；kernel.c/smp.c 的 ist_stack/ap_ist_stack 去 static 改 extern 供分类。非 IST 分支表达式逐字保留（frame_addr + FRAME_WORDS*8 - 16）。
- **patch_o152hunt28.py**（仅 verify）：回放全检查通过、消费前对 frame_ist 帧打印 [F34IST]（每 boot 前 16 次，含 me/tid/faddr/rspv/cs）——IST 分支真被走到且被接受的正向证据。
- 干跑：verify 全链（hunt22 链→fix28→hunt23/24→fix28b→hunt25→fix28c→hunt26→fix28d→**fix28e→hunt27→hunt28**）与产品链（fix28→fix28b→fix28c→fix28d→fix28e）在主机临时目录全锚一次通过。
- 构建（build_fix28s5fix.sh / build_fix28s5prod.sh，克隆 s4 并插入 fix28e 步）：verify EFI `BOOTX64.EFI.fix28s5fix` sha256 前缀 64c859a02d10e98e（6,811,136 B；签名槽 CABND 0x67a3c0／FONT 0x67a440、RVA 0x67b1c0／0x67b240）；产品 EFI `BOOTX64.EFI.fix28s5` sha256＝157206401fcc1d3d849030244f14f8ad7807d48bdb8807f824959335e4a4f335（6,774,272 B；CABND fileoff 0x6713c0／FONT 0x671440、RVA 0x6731c0／0x673240），纯度表全过（[F34IST]/f34_ist 等仪器串缺席、[SFRAME] bad-rsp/stage-mismatch/corrupt-at-replay 在场）。
- **预登记复验判据（跑前登记，承任务书加严）**：verify 构建 o215 E4-on ×6 轮 24 boot——①halt＝0（faulthalted＝0 且 halting＝0）；②FRM17 开火＝0；③[SFRAME] 守卫停机＝0（bad-rsp＝0、stage-mismatch＝0、corrupt-at-replay＝0）；④每 boot 有 RESULT；⑤**每 boot [F34IST] ≥1**（IST 分支正向证据，非靠未触发过关）；⑥F32TEST A/B 全 pass、F22TEST/F17TEST 在场 pass（§27 旧通道仍闭合）；⑦[F33HW] 每槽最小剩余 ≥2KiB；⑧stage 判据其余项同 §33.1。任一红 → 停轮写卡点，不进产品回归/门禁，fix28 不封。

### 34.3 复验结果：红灯（round 1 boot3 真 halt）——fix28e 关闭阶段四缺陷，但 §22 毒化通道仍可达 IST 栈上嵌套帧

- 运行：run-fix28s5fix-step1.sh round 1（4 boot）后按纪律停轮（round 2 已发车即停，进程/QEMU 按 live PID 清净）。round 1 RESULT 11/49（boot3 死亡拖低分数，非判据本体）。
- **绿的判据**：②FRM17＝0（4/4 boot）；③bad-rsp＝0、stage-mismatch＝0、corrupt-at-replay＝0（4/4）——**阶段四的回放规则×IST 交互缺陷确认关闭**（阶段四为 2/2 boot bad-rsp 停机）；⑤[F34IST] 每 boot 14/15/15/16（上限 16）——fix28e 分流路径被反复真实走到：串口可见 faddr＝0x3AD1B490（CPU1 IST5 槽顶−0xB0）与 0x3AD37490（CPU2 IST5）等 IST 帧经 sched_common 以 saved[FR_RSP] 成功回放；⑥F32TEST A/B 在 4 boot 均 pass（f32apass＝f32bpass＝1、f32fail＝0）。
- **红的判据**：①halt≠0——**boot3 真 halt**。计量更正：裸 faulthalted 计数被 [FFRAME]/[SWHIT-SUM] 转储回显污染（健康 boot1 亦有 3 条同串），不作判据；真 halt 以「串口终行＋其后客机沉默＋harness 该 boot 导航全失败」三证合一判定，boot3 三证齐全，boot1/2/4 均以 VGPU/[SWHIT-SUM] 尾行正常收尾。
- boot3 致命帧（串口存档 results/fix28s5-red-r1/boot3-serial.log 末尾）：CPU1，f＝0x3AD1B350；[FFRAME] vec＝0x0D、rip＝**0x1000**、cs＝0x08、rflags＝0x10247、rsp＝0x3AD1B400、ss＝0x10；[F19RING] seq 0x15/0x16 同帧 tgt＝0x0D，随后 `[FAULT] kernel fault - halted` 为串口终行。[DBWATCH]（行 14402）示该帧即 F17 测试帧 B（f17b＝0x3AD1B350）。
- 帧定位（同 boot 兄弟帧推算）：0x20 帧 0x3AD1B490＝IST5 槽顶−0xB0、0x31 帧 0x3AD1F490＝IST6 槽顶−0xB0、两槽顶距 0x4000 → 致命帧位于 **IST5 槽内、槽顶−0x1F0**（嵌套深度），且其 FR_RSP＝0x3AD1B400 同样落在 IST5 槽内（被中断上下文当时就跑在 IST5 上）——即嵌套投递（0x20 处理链在 IST5 上执行期间再入投递）所建之帧。仅 rip 一字被写成 0x1000，其余十字尾完好——与 §22/§24 定案的扫掠覆写同形，**扫掠半径可达 IST 栈上的嵌套帧**。
- 防线状态：4 boot 内 [F32GATE] 恢复计数全零（f32gate＝0、f32gatepark＝0）；致命帧无 [F32GATE]、无 [F34IST] 记录——其消费路径不经 sched_common 的 park 关口（与 §32 定案的在飞 epilogue 消费通道同类），gate 的入口快照/出口恢复对该帧未生效（快照未建或消费点不在两关口覆盖内，本轮证据不分这两说）。
- **裁决：复验红灯。** fix28e 本身达标（其针对的缺陷关闭、正向证据充分），但整修复（fix28 累积）未达封版线：E4-on 场景下 24 boot 零 halt 的判据在 round 1 第 3 boot 即被击穿（1/4 boot）。按预登记纪律：不跑产品 o215 ×4 回归、不跑 run-chain 门禁、**fix28 不封**，fix27 仍为现行定版。产品件 `BOOTX64.EFI.fix28s5`（157206401fcc1d3d…）与 verify 件（64c859a02d10e98e…）仅留档、不得交付（与阶段四产品件同处置）。

### 34.4 收尾状态与下一步建议

- 主机产品树已用构建脚本的 restore_baseline 恢复基线并自验（9 文件 hash 全合＋build/BOOTX64.EFI＝fix27 07f59b6d5fc19252）；fix28s5 的 *.fix28e-final 补丁态文件留档在树内（sched.c.fix28e-final 等，与历阶段同例）。证据：results/fix28s5-red-r1/（round 1 四 boot 串口＋runs.log）。round 1/2 状态目录大盘镜像已清；无残留 QEMU/进程。
- 残余问题定性（供主线立项，不在本阶段执行）：毒化通道对 **IST 栈嵌套帧** 仍开，且消费可走在飞 epilogue 路径、绕开 gate 两关口与 fix28e 分流。候选方向：①gate 覆盖面复审——IST 投递帧的入口快照键与 epilogue 出口关口是否对 IST 帧址建键（本轮 f32gate 全零与 §32「gate 两度修复受害帧」反差即线索）；②IST 栈嵌套深度治理——0x20/0x31 处理链在 IST 上执行期间对同向量再入投递的屏蔽窗口（投递层、非 C 层）；③F17 帧 B 的投递向量与消费点钉死（下一轮探针：对 f17b 地址在 dispatch 入口/出口/park/epilogue 四点同步打点）。

## 35. o152 修复阶段六：IST 槽内同向量再入与在飞帧二次消费（2026-12-06）

### 35.1 取证裁决（三路并查，源码＋串口环＋符号三证合一）

取证材料：boot3 串口环（results/fix28s5-red-r1/boot3-serial.log）逐注记解码；isr.S／idt.c／interrupt.c／sched.c 在完整 verify 补丁链源码（主机 /tmp/s6src，与 s5fix 构建同链）上实读；s5fix 重构建后 relink map（relink_map_s5fix.py：relink 与 verify EFI 头部掩码后逐字同、map 符号 14043 个；重构建 CABND/FONT 槽 0x67a3c0/0x67a440 与原构建同 → 布局同、map 对 boot3 有效）。符号解析（本 boot [SWIN] base＝0x2CF8D000）：

- 被 0x31 帧与第三个 0x20 帧共同打断的 rip 0x2D16FA3F → **send_ipi+0x3f**（smp.obj）——send_ipi 的 ICR 投递状态自旋轮询点；
- 早期 #GP 帧（环 seq 0–2）rip 0x2D02245F → e4_gp_site+0x3——E4 GP 正对照站点，良性、已处理；
- [DBWATCH] 中 #DB 打断 rip 0x2D0247CC → f21_note_dispatch+0x5c（仪器自身在 IST5 深处执行，仅背景色）；
- 0x20 帧（seq 3–10）rip 0x2D02C1A7 → sched_common+0x3cc7；
- 致命帧字 3＝0x2D170590 → ap_idle_fn+0x0（上下文残留色，非机制）。

**线①（gate 建键复审）**：gate 键为裸帧址、对栈种属无感——IST 投递帧正常建键（boot3 的嵌套 0x20 帧即被 push/pop 且零差分，其像从未被逐字扫掠）。致命 #GP 帧（vec 0x0D）无 gate 记录是**构造性排除**：gate_on 对有注册处理者且不在审计清单 {0x20,0x21,0x2C,0x30,0x31,0x32} 内的向量不建键，vec 13 恰被排除（fault_dispatch 合法改写信号帧，排除本身正确）。该 #GP 帧是**后果帧而非受害帧**：其 rip＝0x1000 由硬件在「某次向 0x1000 的转移」时交付、非数据覆写。四 boot gate 恢复计数全零与本机制相容（boot3 无任何受门帧被逐字扫掠；外层帧条目已在 park 点按设计摘除）。gate 对本类失明的结构性原因：**两个在飞 dispatch 共用同一帧址**——嵌套 dispatch 与其 epilogue 先消费共享帧、外层 epilogue 再消费其残骸（二次消费）；逐字差分无法表达「此帧已被消费过一次」，且已 park 帧在 epilogue 处无任何关口。

**线②（IST 同向量再入）——机制定案**：IDT 全为中断门（type 0x8E、投递清 IF）；产品链 sti 全审计：interrupts_enable 唯一调用点 kernel.c 初始化（线程上下文）、mouse.c 轮询助手（线程上下文）、fix28 产品补丁无 sti——**唯一的链内 IF＝1 窗口是 sched_common 尾部（park 块之后、switch_exit 消费之前）的第 6 阶段 E4 钩子**：`sti; smp_ipi_resched(me)`，其后 send_ipi 在 ICR 轮询上自旋。该钩子**编译在基线内、由 sched_init 每次开机武装**（基线 sched.c:311 置 e4_ipi_once=1、:940 钩子本体；hash 核验的基线即 fix27 与全部 fix28 候选的共同源码）——**窗口是产品真实窗口，非验证脚手架假象**（此点纠正本阶段立项时的默认假设；hunt12 的 e4on 只是叠加更多仪器）。boot3 实况（CPU1）：外层 dispatch A 为 0x20 链（IST5），尾部钩子开窗自旋于 send_ipi+0x3f（其 rsp＝0x3AD1B400＝槽顶−0x140）；窗内自 IPI 投递 IST6（帧 0x3AD1F490、打断 rip 同为 send_ipi+0x3f、干净完成）；定时器再投递 0x20 → **IST 投递硬件把 rsp 重置到 IST5 槽顶 → 嵌套帧落 0x3AD1B490，与 A 的帧字节级同址**（ist=0 投递则按当前 rsp 下降、构造性不重叠；IST 同向量再入是**全帧重叠**，非 §22 的 0x30–0x50 部分重叠）。嵌套 dispatch 跑完 sched_tick/sched_common 并由其 epilogue 消费共享帧（尾字＝A 链中段上下文：rip send_ipi+0x3f／rsp 0x3AD1B400）；A 的 dispatch 返回后 isr_epilogue **第二次消费同一内存**，把链中段上下文当作新鲜中断返回复活（僵尸尾程），在一遍尾程内某次转移吃下残留 0x1000 → #GP（err 0x33，帧 0x3AD1B350＝中断 IST5 上 rsp≈0x3AD1B3F0 的上下文）→ fault_dispatch 记录式 halt。FRM17 四 boot 全零与此相容（损坏是同址复用＋二次消费，非扫过监视槽）。

**线③（消费路径）**：环＋几何＋符号已钉死，无需新仪器先行：致命消费＝外层 dispatch 的 isr_epilogue 对已消费共享帧的二次消费；不经 park/saved[]（帧内容在 park 时已验净拷入 saved[]、gate_repair_park 在该点开火），不经 switch_exit/switch_exit2（只消费 saved[] 副本）。hunt29 仍补两件仪器供复验取正向证据：[F35STUB]/[F35EPI] 全尾（含字 20 rsp）投递像/消费像对拍，[F35RE] 同槽再入检测器（IST 向量帧的字 20 落入本 CPU 同向量槽内即报）。

附带更正：§34.3「FR_RSP 同指 IST5 槽内」定性时把字 20 当被中断 rsp——环 0 IST 投递下字 20/21 是压栈区之上的残留、非硬件真值；本节按「#GP 帧 rsp_int＝帧基+0xA0＝0x3AD1B3F0 ∈ IST5 槽」重新推导，定性（嵌套投递深度）不变、依据更正如此。

### 35.2 修复选型（patch_fix28f ＋ patch_o152hunt29）

不变量：**投递到某 IST 槽的帧，在其唯一一次消费完成之前，必须是该槽唯一的在飞帧；任何投递不得落到前一链尚在飞的槽上。**

- 候选 (a) gate 关口扩展至 epilogue：**否**。本事件无受门帧被逐字扫掠；损坏是帧址碰撞＋二次消费，逐字恢复原理上表达不了。
- 候选 (b) IST 帧址纳入 gate 建键：**否**。IST 帧已经正常建键（嵌套帧 push/pop 零差分即证），问题不在键。
- 候选 (c) 投递层同向量再入屏蔽：**采纳**，两件：
  1. **产品摘除窗口**（patch_fix28f 产品模式）：删 sched_common 尾部 E4 sti+自 IPI 钩子、sched_init 内 e4_ipi_once 置 0。窗口既是第 6 阶段诊断残留、又已证是产品中唯一的链内 IF＝1 窗口；摘除后任何 dispatch 链内不存在可掩蔽再投递的窗口，故障类投递各走本槽或按下降嵌套（ist=0）——不变量由构造保持。verify 模式保留钩子作复现器。
  2. **0x20 链全程掩蔽 APIC 定时器**（patch_fix28f 两模式）：interrupt_dispatch 入口对 vec 0x20 置 LVT 0x320 掩码位、出口清除；park 点（gate_repair_park 旁）亦清除（链经切换离场的那一程）。掩码位 RMW 保留 apic_timer_init 写入的向量/周期位。效果：即便链内存在 IF＝1 窗口（verify 复现器、或未来回归），定时器不能再投递 IST5——投递层屏蔽、无嵌套深度上限。窗内自 IPI 仍落 IST6（异槽、合法嵌套，即 boot3 中干净完成的那一腿）。
- 0x31 同槽再入需要「0x31 链内 IF＝1 窗口＋窗内自 IPI」双条件：产品摘除后两者皆不存在（审计在 35.1）；IPI 无掩码锁存位可依。verify 侧 hunt29 把 E4 钩子改域：**不在 0x31 链内开窗**（[F35ES] 记跳过）——该子情形在产品中不可表示（产品 0x31 链无 sti、自 IPI 发送者仅该钩子且已摘除），保留它只会测脚手架假象、非产品风险；[F35RE] 检测器在全部复验轮次站岗。
- 0x30/0x32（IST7）：同步陷阱，§33 S7 不变量复核仍立（链内不再陷阱、无 sti），不动。
- 实现：patch_fix28f.py（两模式；interrupt.c 掩码对＋sched.c park 清除＋产品模式钩子摘除/解除武装）、patch_o152hunt29.py（verify 专用：[F35STUB]/[F35EPI]/[F35RE]/[F35EW]/[F35ES]＋E4 改域）。两补丁已在 verify 全链与产品全链（基线＋fix28→28b→28c→28d→28e）干跑：逐锚 assert 全过；产品干跑核验 lvt_timer_mask 在位、sti 钩子消失、e4_ipi_once=0。

**复验轮 1 第一次尝试（fix28s6fix 首构建 2ba19aef59259711）——停轮**：boot1 客机早段停滞（串口仅 1300 行、健康 boot 为 7742–12103 行；[F17ARM] 0、无 [FAULT]/halt/FRM17/bad-rsp；boot2 同构建健康：12103 行、[F17ARM] 1）。定性：疑似掩码泄漏——某条「不经 park 块的尾程切换」路径（如 cur==NULL 的开机早期 tick）使 0x20 链离场而掩码未释放、该 CPU 定时器被永久掩蔽，竞态性与 boot1 中招/boot2 幸免相容（未逐行钉死具体路径，按整类封堵）。修：patch_fix28f 增第三个释放点——sched_common 尾程 switch_exit/switch_exit2 之前按入帧向量释放（两链干跑全过、sched.c 内 lvt_timer_unmask 调用点＝park＋尾程共 2 处＋声明 1 处）。以新构建重跑轮 1；若 24 boot 全部满程（串口行数与 [F17ARM] 正常）则泄漏类经验性关闭。

**复验轮 1 第二次尝试（尾程释放版 f6f048f67b19f080）——boot2 再楔、停轮**：boot1 满程健康（95388 行、[F35EW] 1 开火且存活、[F35STUB]/[F35EPI] 各 64 满额、[F35RE] 0、FRM17 0、F32TEST A/B 与 DBTEST 全过）；boot2 在 [F35EW] 开火（行 14016）、[F17ARM]（14054）后又跑约 200 行正常 SVC 活动、于行 14252 静默楔死（串口冻结 ≥6 分钟、QEMU 60% CPU 空转、harness 卡在 big.bin nav_fire；[F35RE] 0、无 FAULT）。串口已存档 results/fix28s6-stalls/（boot1-ok/boot2-wedge）。两次停滞签名不同（开机早段 vs 工作中段），逐路径追堵不可扩展——**fix28f 升 rev 2：投递入口自愈**。lvt_heal_check（interrupt.c，两模式）：vec ∈ {0x31,0x30,0x32} 的 dispatch 入口若见本 CPU 定时器掩码位置位、且被打断上下文 rsp 不在任何 IST5 槽内（即不在定时器链内），即判定掩码被此前某链滞留、当场清除——把「永久楔死」降为「至多滞留到下一次 IPI/陷阱投递」；真嵌套（rsp ∈ IST5）不动。hunt29 同步加 [F35LEAK] 采样器（dispatch 出口 gate_pop 后、非 0x20 且非 IST5 嵌套的 dispatch 若见掩码位置位即打印）：下一轮若 [F35LEAK] 开火＝泄漏实证且自愈已兜底；若楔死再现而 [F35LEAK] 全程为零＝掩码理论证伪、另案处理。

**复验轮 1 第三次尝试（rev 2 自愈版 59a4a5b841c4fd29）——boot1 再楔、停轮；掩码方案整体撤回（fix28f rev 3）**：boot1 串口冻结于 6042 行（末两行为一对 [F35STUB]/[F35EPI]：同址 0x3AD1B490 IST5 帧，EPI 读得 vec 字已被改写为 0x4031——采样对撕裂/复用，本身非判据），QEMU 仅 14.8% CPU（vCPU 多在 hlt——与「定时器被掩蔽、CPU 永睡」相容；自愈须等一次非定时器投递到达，整机静默后永不触发，故 rev 2 兜不住整机级静默）。三尝试合计 5 boot 出 3 次静默楔死，而 s5fix 基线同口径 4/4 满程、历阶段 verify 轮从未见此密度——楔死归因于掩码（唯一行为增量）虽未直接观测到滞留位（采样器随整机静默同样永不运行、与归因相容），证据权重已足。**裁决：LVT 掩码＋自愈整体撤回。** 能让调度器丢掉定时器的机制，其失败模式比它所保的理论再入更坏；且窗口摘除后链内已无 sti，掩码所保的风险在产品中不可表示。**fix28f rev 3 ＝ 仅产品摘除 E4 窗口（钩子删除＋解除武装），别无他物**；hunt29 rev 2 相应调整：E4 复现器**改域为只在 0x30/0x32 链内开窗**（0x20/0x31 链内只记 [F35ES] 顺延、不消耗武装）——其再投递分别落 IST6/IST5 空槽，是产品摘除后仍可表示的全部交错（中途切换期嵌套 dispatch 的原始 E4 压力完整保留）；[F35STUB]/[F35EPI]/[F35RE] 保留。复验判据不变，另加：任一 boot 串口未满程（冻结）即红。

### 35.3 复验（判据预登记）

- verify 构建 fix28s6fix（s5fix 全链＋fix28f(verify)＋hunt29）：o215 E4-on ×6 轮（24 boot）——halt 零、FRM17 开火零、守卫停机（bad-rsp/stage-mismatch）零、[F35RE] 零；且 [F35EW] 至少一 boot 开火（boot3 型窗口条件真复刻）而该 boot 存活、[F35STUB]/[F35EPI] 对 IST 帧有全尾记录。任一红即停轮写卡点。
- 产品构建 fix28s6（fix28f 产品模式全链）：o215 ×4 无回归后 run-chain 全链（备用机 KVM、CHAIN_EXTRA_TOOLS 必带、断点续跑）；全绿才封 fix28（三件套＋阶段名命名＋哈希清单＋演示视频 demo-P11-fix28.mp4）；封版后跑 sync-repos.sh。

