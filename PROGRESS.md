# Alex OS 进度（自动同步自 hunt 检查点尾部，2026-12-05）

- **撕裂槽核验**：val boot1 cpu3 转储 seq 0x5B–0x7A 连续、各 src 对（0/2、1/3、4/5）逐对内部一致——第 20 阶段撕裂过的 fa=0x400F9A0 槽型在本轮是干净的 src=0→src=2 对；boot2 与正轮 halt 转储同样无撕裂槽。**原子 head 修复经证据验证成立**，此后字段级配对不再需要逐 seq 人工剔伪影（分析器 DIFFERENTIAL 仍建议人工复核，但撕裂源已除）。
- 裁定：证据通道验准——#GP 若生于 handler 上下文，环的 src=4/5/7 记录＋[FAULT] rip 能共同指出当时的 handler 上下文与触发指令。val 轮在 boot2 后人工停轮（对照已两度成立；harness 不识别客机 halt、会空转剩余 boot，boot3/4 不跑；停轮按 live PID：runner→harness→QEMU sudo kill -9）。

### 26.3 数字表（E4-on；DIFF/WEDGE 按整行格式计数）

| 批次 | boot | DIFF | WEDGE | DBTEST | F21TEST | halt | 备注 |
|---|---|---|---|---|---|---|---|
| val | 1 | 0 | 0 | pass | 1 | 1（设计内） | 环 65 行（src4=9／src5=7／src7=1）；串口 24,253 B |
| val | 2 | 0 | 0 | pass | 1 | 1（设计内） | 环 65 行（src4=9／src5=7／src7=1）；串口 24,642 B |
| 正轮 R1 | 1 | 0 | 0 | pass | 0 | 0 | 健康；串口 39,215 B |
| 正轮 R1 | 2 | 0 | 0 | pass | 0 | **1（经典变体，§26.4）** | 环 57 行（src4=11／src5=6／src6=0／src7=0）；串口 23,663 B |

正轮 R1 于 15:47 发车；boot2 复现＋dispatch 级差分成立后按停轮口径于约 16:20 停轮（runner→harness→QEMU 按 live PID 依次停，QEMU PID 1894461 sudo kill -9 收尾），R2–R4 不跑、无轮 RESULT（harness 停于 boot2 中途）。证据串口：results/o152-hunt21s1e4/o215-hunt21s1e4-r1-boot2-serial-halt.log（boot1 串口同目录归档）。

### 26.4 R1-boot2 停机裁定（经典家族栈址变体；本阶段核心证据）

- 签名：[F17SNAP] me=1、e4f=0x4D29550、base=0x4D297F0；先行 E4 #GP 已 [E4-REC] 正常恢复（环 seq 0x08 src=5＝该 vec 0x0D dispatch 的出口记录、rip＝e4_gp_site+3）。致命故障：**vec=0D、rip=0x4D29A85（栈地址，base+0x295）、err=0x33、tid=FFFFFFFF、rsp=0x4D298F0**，交付帧 fa=0x4D29840（base+0x50）、帧内 ss=0x10 完好；DIFF 0、WEDGE 0。与第 19 阶段变体（rip=0x4D29AB5）同型：**经典家族栈地址 rip 变体**。
- **故障 CPU1 环完整**（head=0x18，24 条全转储）：窗口内只有 #DB（vec 1）dispatch 循环＋E4 的 vec 0x0D dispatch＋致命 vec 0x0D 入口（seq 0x17，src=4，此后无出口记录——fault 路径停机）。src=4/5 对与 src=1/3 对逐对 sane 一致；**无任何 src=0/2**（sched_common 在 cpu1 上从未消费帧）、无 src=6。
- #DB 帧的中断 rip 符号对位（本 boot 基址 0x2D0A4000、map o152hunt21）：**isr1+0、common+4、common+9、f17_e4_hook+0x2a4／+0x2ba**——监视点 #DB 被投递时，cpu1 正执行在 **common 桩序言内部与 f17_e4_hook 内部**（仪器自身的中断嵌套）。另有一笔 [DBWATCH] src=0x40 命中：rip=common+9、watch=0x4D29A58（base+0x268）、vec=1、benign=3——经 F17 机器分类为 benign（桩建帧写穿监视槽的既有形态），非写者。
- **阴性差分再扩展（本阶段主结论）**：致命帧**既无 src=3 出口记录、亦无 src=1 入口记录**（fa=base+0x50 在 ±0x6000 过滤内、仪器当时在武装——同 boot 的 src=1/3/4/5 均在正常记录）。cpu1 在致命入口前的最后一条记录是 seq 0x16 的 src=3 出口（fa=0x4D297C0、返回 common+9）。故致命转移发生在**该出口返回 common 桩序言之后、下一次 dispatch 入口（即 #GP 自身的投递）之前**的桩窗口内。结合 §26.2 对照（C handler 上下文被 src=4/5 完整包夹且全对干净）：**handler-内触发假说的 C 路径形态（dispatch→handler→thread_yield 一线）就此证伪；触发点收窄为 isr common 桩序言／嵌套 #DB 再入路径这一 asm 桩形态**——但「桩窗口内是某条指令自身触发、还是某个仍未被记录的 iretq 消费了毒帧」仍未分辨，触发指令未命名、写者未定位，假说整体未证实亦未证伪。
- §23.3 slot B 精确关系：本例未调用（f17b=0；致命 rip 0x4D29A85 对候选帧不满足 ss 槽址+7 关系，与经典家族不走该通道的既往分类一致）。ripA（快照时 +0x2A0 帧 rip 槽值）＝0x4D299B0（栈地址形态，与本家族的毒值同族）、ripB＝cpu_index+0x4d（文本、sane），存档备查。
- src=6 缺口：四 boot 全零——thread_yield 记录的 frame_addr 取上次保存帧、与窗口基址关系不稳定，采样从未命中；第 22 阶段若再用 yield 点，改记入口 rsp 推导的当前帧。

### 26.5 裁决与第 22 阶段建议

- **第 21 阶段不收官**：写者未定位、种入点未定位、§20.5 二选一未动（本例属经典变体、非 rip=0x1000 家族）；handler-内触发假说仅 C 形态被证伪、桩形态未证实。fix28 仍不封；守卫 (b) 不动；DIFF 自第 15 阶段起的连续零复现纪录延续（本阶段 4 个 boot 全 0）。
- 本阶段净收益：仪器债清零（原子 head 经三份转储验证）；正对照证明 dispatch 级通道可指认 handler 上下文与触发指令；消费点盲区从「尾声之前的任何地方」收窄到 common 桩序言窗口（src=3 出口→下一 dispatch 入口之间）；C handler 路径（interrupt_dispatch 包夹段＋sched_common 消费）被完整排除。
- 第 22 阶段建议（待主线定）：①布防进桩序言本身：common 桩入口（pushes 之前）与 isr1（#DB 桩）入口/出口各加一条记录（记正在构建的帧指针与目标 rip 字），覆盖最后这段未记录跨度；②对致命帧 rip 槽（本例 fa+136＝0x4D298C8 型地址）用第 17 阶段相对寻址法布数据监视——窗口帧相对偏移已稳定（致命帧恒在 base+0x50 附近），下一轮直接守 rip 槽抓写者；③src=6 改 rsp 推导后重验；④rip=0x1000 家族（§20.5）维持背景搭载（DR2=+0x2A0 不动）。

### 26.6 收尾核验（2026-12-04 停轮后逐项执行，全过）

- 源码树 8 项 hash 回 §20.8 基线：sched 18ed7bcd／process d1fa187c／interrupt f1a634b3／isr.S 2e68c2fe／cabnd.h ccb00c80／idt 72517f0d／smp.c 2aed56ef／smp.h 8aa37fc8（按 pristine keeps 逐个还原后复核，8/8 一致）。
- build/BOOTX64.EFI＝fix27（07f59b6d5fc19252…）✓；主机无残留 QEMU（pgrep -x 为空）✓。
- 大盘镜像清理：o215-hunt21s1e4-r1、o215-hunt21val-r1 两 state 目录的 *.raw/ext2root-* 已清（各目录 ≤1.2M、只剩 serial/日志）✓。
- 证据归档：results/o152-hunt21val/（boot1/boot2 f21test 串口）、results/o152-hunt21s1e4/（R1 boot1 串口、R1 boot2 halt 串口）✓。

## §27 第 22 阶段：common 桩序言覆盖＋致命帧 rip 槽直布监视——种入点定位，收官（2026-12-04）

### 27.1 仪器（叠在 hunt21 链后，补丁逐段 assert 落盘）
- src=8：isr.S `common` 桩在 15 个寄存器 push 后、调 interrupt_dispatch 前 call `f22_note_stub(fa)`，窗口过滤同 src=4/5（f17_base±0x6000）；isr1 为 Q 桩入 common、vec 字区分，故 src=8 同时覆盖 isr1 入口。
- src=9/10：`dbwatch_dispatch`（isr1 handler）入口/出口各记一笔。环写一律原子 head（`__sync_fetch_and_add(&f19_head` 站点 4→5，构建脚本断言）。
- DR3 改守：`f17_slot_b` 由 base+0x20+136（姊妹 +0x2C0 槽）改为 **base+0x50+136**（经典家族致命帧 rip 槽，[F17ARM] b=base+0xD8 实查落点正确）。理由：第 18 阶段已定案姊妹槽由 CPU 在 #PF 投递时写、无数据写者可抓；DR2＝+0x2A0、DR0/DR1＋DIFF 不动；`f17_slotb_fatal` 冻结分类不变，致命主张仍用 §23.3 精确关系裁决。
- src=6 改 rsp 推导：thread_yield 首句捕获 rsp，fa＝sp−160（CPU 推 24＋桩推 err/vec 16＋common 推 15 寄存器 120）。
- 构建：val EFI `BOOTX64.EFI.o152hunt22vale4` sha256 前缀 `773e8aa0d6985eb1`；主 EFI `BOOTX64.EFI.o152hunt22e4` 前缀 `25a62854a0ba0add`；签名槽同为 CABND fileoff 0x6757c0／FONT 0x675840（marker 搜索法重推导）；apic_id 返回地址 VMA 0x1400881b9 不变。

### 27.2 正对照（val 轮，2 boot 后按第 21 阶段先例人工停轮）
- 两 boot 均触发 F22TEST 并 halt，对照两度成立：[F22TEST] 后 [FAULT] vec=0D rip=0x2D13B426，经本 boot [SWIN] base 换算 VMA 0x140097426，objdump 确认正是 `f22_note_stub` 内 `mov %eax,%ss`（前一条 0x140097422 `mov $0x33,%ax`）——人为在桩序言造 #GP 被精确指认。
- 环尾顺序 src=8→4→9→10→5→1→3 同 fa 齐全，#GP 交付帧紧随 src=8/src=4：序言记录通道端到端可用。
- [F17TEST] pass hit=3 两 boot 均成立（新 DR3 槽自写命中且分类正确；boot1 打印有串口撕裂、boot2 干净 oldB=0x325F0D40）。
- src=6：两 boot 环转储命中 0（采样 1/256＋窗口过滤，本就稀有）；静态反汇编证明推导精确——thread_yield 仅一条 `sub $0x28,%rsp`，捕获的 _sp 与 `int $0x30` 执行时 rsp 逐字节相等，fa＝sp−160 无误。记「推导经构造验证、经验命中缺席」。
- 串口归档：主机 results/o152-hunt22val/（boot1/boot2 两份 f22test 串口）。

### 27.3 正轮（o215 E4-on，R1–R4 计划 16 boot，R4 boot1 复现后按停轮规则停轮）
| 轮次 | RESULT | boot 结果 |
|---|---|---|
| R1 | 23/59 PASS | 4/4 健康 |
| R2 | 23/59 PASS | 4/4 健康 |
| R3 | 20/56 PASS | 4/4 健康 |
| R4 | 停轮 | boot1 **HALT（家族复现）**；boot2 中途停轮（部分串口）；boot3/4 未跑 |
- 全轮合计：完成 boot 13、halt 1、部分 1；[IPI31-DIFF] 0/14、[WEDGE] 0/14、[DBTEST] pass 15/15（halt boot 在 halt 前已 pass）；[F17TEST] 每 boot 打印 1 次（串口撕裂致 pass 字样不可整行核验，val 轮已证同构建逻辑 pass）。

### 27.4 复现定案（R4 boot1，2026-12-04 20:17–20:18，串口归档 results/o152-hunt22s1e4/o215-hunt22s1e4-r4-boot1-serial.log）
- 签名：tid=0x0A、fcpu=2、e4f=0x48BC5E0、base=0x48BC880；致命 [FAULT] vec=0D rip=**0x48BCB19＝base+0x299**、err=0x33、rsp=0x48BC980；交付帧 fa=0x48BC8D0＝**base+0x50**、ss 完好。经典家族栈址变体第 3 例（第 19 阶段 +0x2C5、第 21 阶段 +0x205 系，本例 +0x299）；§23.3 姊妹精确关系不满足（非姊妹通道）。
- 故障 CPU 环完整闭合（本阶段仪器首次做到）：末段周期为 #DB 处理循环（src 8→4→9→10→5→1→3，帧 fa=0x48BC850/0x48BC8A0 交替）。关键三条：
  - seq 0x26 src=8：帧 fa=0x48BC850 的交付 rip＝**common+0x9**（0x2D40045F；common 布局：+0x0 push rax、+0x2＝push rcx 处、+0x9＝push r9）——即一个 #DB 在前一中断的 common 序言执行到第 8 个 push（push r8，+0x7）时投递：监视点就武装在该序言自己正在建的帧槽上，push 写槽即触发。
  - seq 0x2C src=3：该 #DB 帧的 epilogue iretq 消费 fa=0x48BC850、rip＝common+0x9——**iretq 回到桩序言中段**，恢复被打断的 prologue。
  - seq 0x2D src=8 / 0x2E src=4：恢复的 prologue 补完的帧被消费后即 #GP 投递（交付帧 base+0x50、rip=0x48BCB19），其后 halt，无其他记录。
- **种入点定案**：嵌套投递落在 common 桩序言窗口内、且嵌套帧与在建帧共用同一切换栈地址段（本深度帧距 0x30–0x50，而整帧 0xB0，构造上重叠）——被打断的 prologue 恢复后补完的寄存器帧，其低槽已被嵌套 #DB 帧覆写，原始中断的 epilogue iretq 遂消费毒帧、跳向残留栈值（本例 0x48BCB19）。野 rip 的具体值只是覆写后残留字，故各例不同（栈址／thread_yield+0x2／0x1000）。
- **写者问题就此消解**：不存在异常存储写者。DR3 守的致命帧 rip 槽由 CPU 在 #GP 投递时写（与第 18 阶段姊妹槽同理，架构上无数据写者可抓）；DIFF 全程 0/14 与「无跨 CPU 写」一致。历阶段「写者未定位」的提法作废：毒化通道是帧重叠，不是写。
- §20.5 二选一：本例为栈址变体、非 rip=0x1000 本体，二选一未被直接裁决；但 0x1000 家族帧几何全同（base+0x50、err 0x33、ss 完好），同机制（残留字恰为 0x1000）为首要解释，严格记「未证」。

### 27.5 边界与保留
- 仪器构建把监视点武装在序言自建帧槽上，#DB 落序言的频率远高于无仪器构建；fix27（o182 boot1）证明家族在无仪器时亦存在，但无仪器时的嵌套投递源（何种异常/中断落入序言窗口）本阶段未定——本阶段证的是**窗口与通道**，不是无仪器时的具体投递者。
- 防御方向（留待后续阶段裁定，本阶段只取证不动产品）：序言窗口内禁嵌套投递（投递前关 DR／桩改走独立 IST 栈／帧距与帧尺寸去重叠），三者任一可断链；守卫 (b) 与本机制无关、绝不能撤的结论不变。
- src=6 处置：推导已构造验证、经验命中缺席，后续阶段可保留或拆除，不再单独立项验证。

### 27.6 收官裁决与收尾核验
- 收官条件「种入点被定位」达成——**第 22 阶段收官**。fix28 仍不封；产品代码零改动；守卫 (b) 未动。
- 源码树 8 项 hash 回 §20.8 基线（hunt10-keep／hunt14-pristine-keep 逐项还原后复核）：sched 18ed7bcd477b1f44／process d1fa187c3ada2b39／interrupt f1a634b37664433e／isr.S 2e68c2fe65c03af0／cabnd ccb00c8064b361b9／idt 72517f0d06f22667／smp.c 2aed56efb0052c26／smp.h 8aa37fc87da330f2，8/8 一致 ✓。注：本阶段接管时树为 hunt21 补丁态（hunt22 补丁即叠在其上，与设计一致），收尾已按 pristine keeps 还原。
- build/BOOTX64.EFI＝fix27（07f59b6d5fc19252）✓；主机无残留 QEMU（pgrep -x 为空；停轮时 boot2 的 QEMU 为僵尸进程、其 harness 按 PID 杀除后已回收）✓。
- 大盘镜像清理：o215-hunt22val／hunt22s1e4-r1–r4 五个 state 目录 *.raw／ext2root-* 已清（各 ≤2.3M，只剩 serial/日志）✓。
- 证据归档：results/o152-hunt22val/（val 两 boot）、results/o152-hunt22s1e4/（r1–r3 各 boot dbwatch 串口＋r4-boot1 halt 串口全本）✓。

## §28 修复阶段：毒帧通道结构性修复（fix28 候选）

### 28.1 方案设计（2026-12-04，先行裁定）

**前提（§27 定案，不重查）**：common 桩在当前栈上建 22 字帧（0xB0）；异步投递在序言中途同栈嵌套时，嵌套帧距仅 0x30–0x50、与在建帧构造性重叠；序言恢复后低槽已被覆写，epilogue 的 iretq 消费毒帧 → #GP → halt。无异常写者；通道＝「同栈＋嵌套投递＋帧重叠」。修复必须消除通道本身，不得只堵仪器复现路径（§27.5：无仪器构建的嵌套源未定）。

**现状盘点（产品基线 8 文件实读）**：
- IDT 门：`sg()` 一律 ist=0、type 0x8e（中断门）；门只装 13/14（`idt_exception_gates`）与 32–255（`idt_init`）；向量 0–12、15–31 的门 type=0（不存在）——含 #DB(1)/NMI(2)/#DF(8)/#MC(18)：这些向量今日一旦投递，先撞不存在门 → #GP，#GP 投递再失败 → #DF → 三重故障。isr.S 只有 isr13/isr14 与 isr32–255 的桩。
- TSS：BSP 在 kernel.c `gdt_install()` 装自有 tss（仅 rsp0＝16KiB tss_stack）；AP 在 smp.c `ap_gdt_install()` 装 per-CPU ap_tss（仅 rsp0＝per-CPU 16KiB）。两处 tss_t 均含 ist1–ist7 字段、恒为 0，从未使用。IDT 为全 CPU 共享一张表（AP 只 idt_reload）。

**向量盘点（哪些投递能在序言/尾声窗口内同栈嵌套）**：
| 向量 | 能否在 IF=0 的桩窗口内投递 | 处置 |
|---|---|---|
| IRQ 32–255（含 timer 0x20、IPI 0x31、int 0x80） | 否：中断门进门即清 IF、序言从不 sti，掩码中断无法在窗口内嵌套 | 不动（构造安全） |
| #PF(14) | 同步于访存；序言 push 的目标是全尺寸预映射栈（o151 纪律），窗口内不可达；且 #PF 帧按调度器模型停泊在线程自有栈上（按需分页/杀进程），迁 IST 会破坏停泊模型 | 不动（刻意排除） |
| #GP(13) | 同步；序言指令流（push/call 至已映射目标）在 64 位模式下无从触发 #GP；历阶段 #GP 都是 iretq 消费毒帧时才投递、非窗口内产生 | 不动（刻意排除） |
| #DB(1) | 能：异常不受 IF 门控，调试条件（DR 监视点/TF）可在任意指令边界投递——即本 hunt 实证的投递者 | **IST1** |
| NMI(2) | 能：不可屏蔽、真正异步（虚拟机监控器注入/看门狗），任意时刻可达；且今日无门 | **建门＋IST2** |
| #DF(8) | 升级向量：在已损坏的当前栈上投递正是三重故障路径 | **建门＋IST3** |
| #MC(18) | 能：中止类异步，hypervisor 可注入 | **建门＋IST4** |
| 其余异常 0,3–7,9–12,15–17,19,20 | 同步于指令执行，序言指令流无从触发；今日无门、维持现状不在本通道范围 | 不动 |

**选定方案 (a)：IST 独立栈**（x86 惯例、最小且结构性）：
1. isr.S 新增桩：`Q 1`（#DB，无错误码）、`Q 2`（NMI，无错误码）、`QE 8`（#DF，CPU 已压错误码 0）、`Q 18`（#MC，无错误码），一律 jmp common，处理/分发路径与其它向量完全一致。
2. idt.c 新增 `sg_ist()`；`idt_exception_gates()` 增：sg_ist(1,isr1,1)、sg_ist(2,isr2,2)、sg_ist(8,isr8,3)、sg_ist(18,isr18,4)。
3. kernel.c（BSP）：新增 4×16KiB 专属栈，gdt_install 内置 tss.ist1–ist4 为各栈顶；注册链增 `interrupt_register(8,fault_dispatch)` 与 `interrupt_register(18,fault_dispatch)`——#DF/#MC 落入既有内核故障路径（打印 [FAULT]/[FFRAME] 后刻意 halt），优于今日的无记录三重故障。
4. smp.c（AP）：新增 per-CPU 4×16KiB 专属栈，ap_gdt_install 内置 ap_tss[idx].ist1–ist4。向量 1/2 不注册 handler：dispatch 空转后 iretq 返回（产品内无 DR/TF 武装源，#DB 空转返回安全；NMI 按惯例无源即返回）。

**不变量**：
- I1：向量 1/2/8/18 投递时 CPU 无条件（任意 CPL/IF 态）从 TSS IST 槽装 rsp——投递帧永不落在任何在建/在消费的帧所在栈上，序言与尾声两窗口同时关闭。
- I2：一向量一栈一 CPU（IST 投递即重置 rsp 至栈顶）：IST 向量的处理路径永不停泊帧、永不切上下文、永不在自身活动期间重触发本向量。产品侧成立：1/2 无 handler；8/18 的 fault_dispatch 内核路径只读调度状态并终局 halt，不切换。
- I3：#PF/#GP 帧继续停泊线程栈、IRQ 帧继续走当前栈——调度器帧模型零改动。
- I4：守卫 (b) 不动；基线 E4 识别 machinery 不动；任何 hunt 诊断仪器不进产品构建。

**为何不选 (c)（序言重入保护/帧去重叠）**：桩被进入时硬件帧已被 CPU 压在受害栈上，桩内切栈之前的第一批 push 仍在受害栈上，嵌套投递落在切栈完成前的窗口内通道依旧；帧地址由投递时 rsp 决定、无「拉开帧距」的构造手段。(c) 只能缩窗、不能断链。仅 (a) 在投递时刻切栈，按构造断链；且对 §27.5 未定的无仪器嵌套源同样成立——源无论是谁，只要经 1/2/8/18 任一向量投递即被隔离；若源是掩码 IRQ 则 IF=0 本就不可嵌套；若源是序言内 #PF（栈页未映射），其投递失败升级的 #DF 现落 IST3 成刻意记录 halt，不再静默三重故障。

**已知边界（如实记）**：同向量在自身 handler 活动期重入 IST 会重置栈顶覆写活帧——靠 I2 的 handler 纪律排除（产品 1/2 无 handler、8/18 终局 halt）；AP 在 ap_gdt_install 完成前（trampoline 期）无 TSS，NMI 在该窗口投递仍无门可入——该窗口内 LAPIC 未初始化、本内核从不发 NMI IPI、hypervisor 注入属操作员动作，接受并记档。.bss 增量：BSP 64KiB＋AP 4×16KiB×8＝512KiB，合计约 576KiB。

### 28.2 实现（产品树，patch_fix28.py product 模式，逐段 assert 落盘＋grep 验证）
- isr.S：新增 `QE 8`、`Q 1`、`Q 2`、`Q 18` 桩（基线 2e68c2fe65c03af0 → 06567334e1060036）。
- idt.c：新增 `sg_ist()`；`idt_exception_gates()` 增 sg_ist(1,isr1,1)/sg_ist(2,isr2,2)/sg_ist(8,isr8,3)/sg_ist(18,isr18,4)（72517f0d06f22667 → fdab9e7f319969b7）。
- kernel.c：BSP 新增 ist_stack[4][16KiB]，gdt_install 内置 tss.ist1–ist4；注册链增 interrupt_register(8/18, fault_dispatch)（基线 6113ea5e3ae2b50f → 339051603bed6dc7）。
- smp.c：AP 新增 ap_ist_stack[8][4][16KiB]，ap_gdt_install 内置 per-CPU ist1–ist4（2aed56efb0052c26 → 01a04fe0237db83b）。守卫 (b) 未动（grep sw_inflight 在位）；sched/process/interrupt/smp.h 零改动。
- 产品 EFI：`BOOTX64.EFI.fix28` sha256 前缀 `b6634802abe4a85e`、6,772,224 B（fix27 6,766,592 B，+5,632）；签名槽 marker 法重推导 CABND fileoff 0x670bc0／FONT 0x670c40，build#2 复核未移动；cabnd.h 同步后 2d531959ffaf7c32。产品纯度：[DBWATCH]/[F22TEST]/[F17ARM]/[DBTEST]/[F19RING] 五串全缺 ✓。修复后文件另存 *.fix28-final、基线另存 *.fix28-pristine-keep。
- 复验构建：hunt22 仪器链（build_hunt22.sh 同款补丁序、全断言通过）＋patch_fix28.py verify 模式（hunt13 已加 Q 1 桩与 sg(1,isr1) 门，verify 模式将其门改 sg_ist 并补 2/8/18）→ `BOOTX64.EFI.fix28ver` sha256 前缀 `355b2da589ca15a6`、6,792,192 B；签名槽 CABND 0x6759c0／FONT 0x675a40；仪器串全在。构建毕树已还原基线＋fix27 EFI。

### 28.3 复验（进行中）
- **IST 啮合实证（正面）**：R1 boot3 的 [EPI] 记录 vec=1、f=0x3AD9B990——#DB 帧落在 IST 栈区（0x3AD9…），与开关栈（0x46B…/0x4D29…）完全分离，frsp=0x46B4960 指回被中断上下文；该 boot 健康。且全部复验 boot 的 F19 环中 src=9/10（dbwatch 进/出记录）为 0——其 fa 已离开 F17 窗口过滤范围（hunt22 时在环内），与 IST 啮合一致。DBTEST 正对照 4/4 pass（DR 监视点 machinery 活性在位）。
- **R1（RESULT 21/53）**：boot1、boot2 各 1 次家族 halt（faulthalted=1、fault=23、diff=13、frm17=1）；boot3、boot4 健康（diff=0、faulthalted=0）。boot1 证据：[FRM17] f=0x4D299B0、n=13 词被改、inrsp=0x4D29A60、live=0x4D29630；[DBWATCH] 对 f17a ss 槽（0x4D29A58）的写触发 4 次、均判 benign（写者是同栈上另一帧的序言 push）；故障环 seq3 记录 fa=0x4D299B0 的 src=5 出口帧 rip=0x0000000400000000、ss=0x2D09C1B9（＝apic_id 返回地址，[SWIN] base 换算 VMA 0x1400881B9，与第 15 阶段写者值同值）、tgt 同值；其后 vec=0D rip=0x2D370781 halt。
- ** interim 裁决**：IST 按设计啮合并消除了「#DB 投递帧覆写」这一腿；但毒帧事件在 R1 仍以 2/4 boot 复现（DIFF/FRM17 阳性、ss 被写、写者为同栈帧构造流）——§27 机制不完整：通道另有腿（同栈帧构造对活帧/停泊帧的覆写，与 #DB 投递无关）。复验判据「x4 轮零该通道 halt」已被 R1 证伪；余下 R2–R4 照跑取全样本后再终裁，**fix28 不封**已定。

### 28.3（续完）全轮结果
| 轮次 | RESULT | boot 结果 |
|---|---|---|
| R1 | 21/53 | boot1 **HALT**、boot2 **HALT**（均 diff=13、frm17=1、faulthalted=1、fault=23）；boot3/4 健康 |
| R2 | 23/59 | 4/4 健康（diff=0、frm17=0、fault=11） |
| R3 | 23/59 | 4/4 健康（同上） |
| R4 | 无 RESULT（boot4 halt 后串口停滞 15 分钟，按协议杀 QEMU＋harness，runner STOP-RULE 收束） | boot1–3 健康；boot4 **HALT**（diff=13、frm17=1、faulthalted=1、fault=23） |
- 合计 16 boot：halt 3（R1b1、R1b2、R4b4），三例签名逐字相同且地址确定性复现（受害帧 fa=0x4D299B0、FRM17 n=13、ss/tgt=0x2D09C1B9＝apic_id 返回地址、rip 槽=0x0000000400000000、致命 #GP rip=0x2D370781、交付帧 fa=0x4D29980）；DBTEST pass 16/16；健康 boot 的 [DBWATCH] 活动照常（监视点武装、#DB 经 IST 正常处理）。证据归档：主机 results/o152-fix28ver/（含 r1b1/r1b2/r4b4 的 halt/diff/frm17 串口）。

### 28.4 门禁与封版：未执行（前置复验未过）
- 复验判据「x4 轮零该通道 halt」被 3 例 halt 证伪。按纪律：复验不过 → 不跑产品 o215 x4 回归、不跑 run-chain 门禁、**不封 fix28**。fix27 仍为现行定版。

### 28.5 裁决与收尾核验
- **裁决：修复不完整，fix28 不封。** IST 方案按 §28.1 设计完整落地且实证啮合——#DB 投递帧已迁 IST 栈（[EPI] f=0x3AD9B990），§27 定案的「同栈嵌套投递覆写在建帧」这一腿被结构性关闭（R2/R3 共 8 boot 在监视点全程武装下零 DIFF/零 FRM17）。但毒帧家族在 IST 之外仍以 3/16 复现，且 FRM17 证明写发生时 #DB 帧不在受害栈上——**通道另有腿：开关栈上帧区构造性重叠**（另一在飞上下文的帧构造流写穿活帧槽，写者指纹＝apic_id 返回地址、指向切换路径自身的 C 调用链），与异常投递无关。§27 机制据此收窄：其证明的是仪器武装场景下的序言窗口投递重叠；无仪器/与投递无关的帧区重叠腿独立存在，即第 15 阶段 rip=0x1000 家族「E4 帧干净、故障栈含 apic_id+0x9」签名的同源解释候选。
- 处置：产品树已还原 fix27 基线（9 文件 hash 全符：§27.6 八项＋kernel.c 6113ea5e3ae2b50f）；build/BOOTX64.EFI＝fix27（07f59b6d5fc19252…全哈希核对 ✓）；主机无残留 QEMU ✓；各轮 state 目录大盘镜像已清（仅剩 serial/vars）✓。IST 修复全套留档待与残腿修复合并后再封：patch_fix28.py、build_fix28.sh、build_fix28ver.sh、run-fix28ver-step1.sh、BOOTX64.EFI.fix28（全 sha256 b6634802abe4a85eb39b3a622489e593dcf692bf5567bbe7219831c1c43b4c21）、BOOTX64.EFI.fix28ver（355b2da589ca15a6ca8e67d02f3923dc325fe3551ca6d094efa9f7c0b7116049）、src/*.fix28-final 与 *.fix28-pristine-keep。
- 下一步建议（留待主线立项）：hunt 转向开关栈帧区分配本身——FRM17 增打被改词索引＋记录「谁在活帧区内构造帧」（sched_common 切换栈用法），利用三例 halt 的确定性布局（同负载点复现）低成本抓现行。
