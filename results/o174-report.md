# o174 报告：调度器 park-offstack＋bad-faddr 同族 halt 根源排查

日期：2026-11-09（CST）。开工基线：o173 终版构建 `4f551b63…`（开工时实测一致）。
结论口径：**B（证据级报告）——本步未定案，不把任何未证实猜测写成根因。**
已完成：五例证据逐份复核（含两处对既有记录的订正）、源码机制核对、四项假设排除/弱化、
新增常驻取证仪表（park-x＋per-CPU 切换历史环）、仪表构建 16 轮浏览器验收复现零命中（订正注记：本段与 §6 的轮数在收官时核定为 16 轮，原稿按计划轮数误写 22，2026-11-09 主线核盘后订正）、
硬门禁四套全过。本步后的树构建为仪表版 `7aa4b477…`（仅 src/sched.c 加仪表，见 §6）。

---

## 1. 五例全字段对照（串口原文逐份 grep 复核）

| 例 | 来源 | park me | tidx | rip | fa（frame_addr） | bad-faddr 的 rsp | sb（受害者 stack_base） | 形态 |
|---|---|---|---|---|---|---|---|---|
| o170 | results/o170-halt-serial.log:156-158 | 3 | 0x44（idle cpu3） | 0x3424A0A5 | 0x3FE66300 | 0x3FE663B0 | 0x4267000 | park 与 bad-faddr 相邻两行 |
| o171 | results/o171-halt-serial.log:446-448 | 2 | 0x43（idle cpu2） | 0x34156A55 | 0x3FE66300 | 0x3FE663B0 | 0x422F000 | 同上 |
| o172 | results/o172-halt-serial.log:990-992 | 3 | 0x44 | 0x339BE555 | 0x3FE66300 | 0x3FE663B0 | 0x4267000 | 同上 |
| o173-run1 | results/o173-run1-halt-serial.log:447-450 | 2／2／0 | 0x43／0x43／0x05 | 0x33904E45／0x3383B182／0x33904E45 | 0x5800000000／0x43F3E60／0x3FE66300 | 0x43F3F18（tid 0x43） | 0x422F000／0x422F000／0x43C4000 | 三条 park 连发后 bad-faddr；致命帧是第 2 条 |
| o143 | results/o143-demo-p8-fault-serial.log:3743-3745 | — | — | #PF rip=0x347EDF48 cr2=0x7EFFFFFFA9C0 cs=0x08 → #GP → kernel fault halted | — | — | — | **全文无 park-offstack／bad-faddr／SFRAME 任何一行** |

### 1.1 对既有记录的两处订正（重要）

1. **「五例同签名」不成立。** o143 的终止故障是内核态 #PF（野指针 cr2=0x7EFFFFFFA9C0）→#GP→
   `kernel fault - halted`，与 park/bad-faddr 签名无关。今后计数应作：**四例同签名
   （o170/o171/o172/o173-run1）＋一例异签名内核 fault（o143），o143 是否同根未证、不得并案。**
2. **「前四例 faddr 逐字同为 0x3FE66300」仅对 o170/o171/o172 成立。** o173-run1 的致命
   faddr 是 **0x43F3E60**（落在 th[5] 栈区间 [0x43C4000, 0x43F4000) 内、距栈顶 0x1A0；
   其 rsp=0x43F3F18 亦在该栈内）；0x3FE66300 在该例中只是第三条 park 的 fa（th[5] 被
   me=0 以 UEFI 栈帧保存）。o170–o172 三例的 rsp 则逐字同为 0x3FE663B0，且
   rsp−fa=0xB0 恰等于帧长（22 字×8=176B）——三例被保存的是同一 UEFI 栈位置的帧。

### 1.2 线程身份补注

- tidx 0x43/0x44 = idle_ctx[2]/idle_ctx[3]（thread_index 打印 65+idx；ap_start 打印的
  cpu2/cpu3 栈基址 0x422F000/0x4267000 与 sb 字段逐例对得上）。
- th[5] 身份已核实：**svc-waiter 内核线程**（sleeper 服务的等待者）。创建序：
  th[0]=kernel_main、th[1]=shell、th[2]=beat、th[3]=svc 管理、th[4]=sleeper LX 进程
  （串口 `[SVC] start sleeper tid=00000004`）、th[5]=其 svc-waiter、th[6]=flaky 进程。
  现场常伴 flaky 反复重启、waiter 频繁唤醒的 svc churn。

## 2. 结构性事实（源码核对，src/sched.c 现行版）

- park 与 bad-faddr 是**两次不同的 sched_common 调用**：park 是保存 cur 时的诊断打印；
  bad-faddr 是之后某次调用把该线程作为 nxt 重放时、帧址合法性校验不过而停机。单次调用内
  cur≠nxt，走不到以同一线程触发 bad-faddr。
- 重放校验序：`saved_sum`（帧副本校验和）→`home_sum`（frame_addr 处活字校验和）→
  frame_addr 合法性（bad-faddr）。**四例全栽在第三道、前两道全过**——即被保存的帧
  「内容自洽、位置错位」：保存时 frame_addr 处的活字与 saved[] 一致（home_sum 正是由
  frame_addr 处活字算出），错的只是这个地址不属于受害者自己的栈。
- frame_addr 全部写入点仅在 sched.c：craft_frame（线程创建）、thread_create_frame、
  sched_common 保存段；process.c 仅经 sched_thread_frame_addr 只读。saved[] 写者同理。
- 保存段的 frame_addr 取值：ring-3 帧且 stack_base≠0 → 自有栈顶槽（恒合法）；
  否则 =（u64)f 原地。**四例的错位帧都是 ring-0 原地帧**（fa 与 f 同址）。
- park 打印的 me 恒等于受害 idle 的 CPU 号（自洽）；cur-mismatch 哨兵四例均未响——
  但该哨兵只查「cur 是别的 CPU 的 idle_ctx」；若 me 本身与 cur 配套错位，哨兵跟着自洽、
  不会响。
- cpu_index()（sched.c:147-178）：cpu_tscaux_ok 时走 RDTSCP，**aux≠0 直接返回、零复核**；
  aux==0 才用 LAPIC 复核（与 BSP 同 LAPIC 才返回 0，否则打印 tscaux-zero-mismatch，
  限 8 次）；LAPIC 查表失败打印 cpu_index-miss（限 8 次）并 return 0。
  **五份日志中 tscaux-zero-mismatch 与 cpu_index-miss 均零出现**，仅开机一行
  `[SMP-DIAG] tscaux=00000001`。
- 0x3FE66300 的位置：PMM 管辖上限 0x3FE47000 之上约 0x1F300，属 1GiB 顶部固件（OVMF）
  保留区——与 o152 定案时「AP 在 UEFI 栈执行 kernel_main 尾循环」的现场同址；
  o152 的 run25 曾以 rip=kernel_main+0xae5 分毫不差定案。本步四例的 rip 属各自旧构建，
  其 map 均已不存在，**无法再解析到符号**（按纪律如实记，不拿现行 map 硬套）。
- 四例共同上下文：浏览器刚加载完一页（[BROWSE] loaded／[BOX] 转储）＋harness 正在
  高频注入 USB KEY/MOUSE 事件；**从未出现在任何全量回归**（P10 68/68 与 80 份串口
  零命中）；同构建重跑不复现。五例均为单步验收/演示场景。

## 3. 已排除／已弱化的假设及证据

- **H1 o152 原机制（LAPIC 误读静默扮 BSP）复发**：弱化但不能全排。五例零
  tscaux-zero-mismatch/cpu_index-miss 打印；o158 又修了 TSC_AUX 门控残留。但注意
  RDTSCP aux≠0 路径本身零复核零打印——若错位发生在 aux 值层面（而非 LAPIC 层面），
  现有哨兵同样无痕。此点是 §5 仪表 park-x 要补的证据。
- **H2 saved[] 被野写者改写**：排除。野写者须同时改 saved[]、saved_sum 与 frame_addr
  处活字三处且保持两道校验和一致，才能让故障恰好栽在第三道校验——四例全如此，不合算。
- **H3 帧保存后被他 CPU 覆写（home 污染）**：排除。覆写会先触发 home-corrupt，
  四例均未出现 home-corrupt 行。
- **H4 sched_common 被 IF=1 嵌套重入**（cur_cpu 已改 nxt、CPU 还在旧栈的窗口里再进
  一次切换）：基本排除。spin_lock 带 cli、spin_unlock 按入场 flags 恢复；全部入口
  （tick/yield/ipi/sleep 中断门、MSR syscall 入口 SFMASK=0x200 清 IF）入场 IF=0。
- **H5 受害者是 th[0] 本人**：排除。th[0] stack_base=0，park 打印恒豁免、bad-faddr
  对其恒 ok；四例受害者 sb 均非 0。
- **H6 o143 与四例同根**：未证。o143 是独立签名的内核 #PF；其 cr2=0x7EFFFFFFA9C0
  的野形态与「错位执行后的次生损坏」相容、也与独立缺陷相容，现有证据不足以并案
  也不足以分案，单列存档。

## 4. 剩余嫌疑排序（均未证实）

- **S1 cpu_index() 身份自洽性错误（o152 机制的变体）**：物理 CPU 与 cur 归属在
  「me 与 cur_cpu[me] 配套」的层面同时错位——可解释 me 恒等于受害 idle 的 CPU 号、
  cur-mismatch 恒不响、帧落在 UEFI 栈（BSP 的 kernel_main 上下文被记到 AP idle 名下）。
  现行代码里唯一无复核的信任点正是 RDTSCP aux≠0 路径。o173 例中 rip=0x33904E45
  同时出现在 idle2 名下（park 1）与 th[5] 名下（park 3）两条 park，提示同一执行流
  曾被两个身份各保存一次，与身份错位方向相容（但也仅是相容）。
- **S2 AP 真在外栈上执行**：更早某次 resume 已把 idle 送进外来帧，此后该 AP 在外栈
  上延续执行，直到下一次 park 才暴露。o173 的致命帧完整落在 th[5] 栈内近顶
  （fa 与 rsp 皆然）支持「帧来源错位」方向；难点是 resume 时的 bad-faddr 校验为何
  没拦下那一帧——可能的绕过路径是 cur==home 不切入的延续执行（校验只在切入 nxt
  时执行），未证。
- **S3 0x5800000000 一帧的来源未明**：o173 park 1 的 fa=0x5800000000 不属于任何
  已知栈区（非 UEFI、非任何线程栈、非 RSP0 栈），其 rip 却与 park 3 相同。该帧的
  物理来源是本案最孤立的一条线索，现有证据无法归类。

## 5. 本步新增取证仪表（已常驻，src/sched.c）

设计目标：下一次 park/bad-faddr 出现时，**一例即可在 S1/S2 之间裁决**。

1. **park-x 行**（park-offstack 时补打）：当场重读的 RDTSCP aux 原始值、LAPIC id
   原始值、被存帧的 cs/rsp、cur 是否本 CPU 的 home。
   判读：aux≠me 或 LAPIC 与 me 不符 ⇒ S1 当场坐实；全自洽 ⇒ 排除身份误读、
   转 S2。
2. **per-CPU 切换历史环 SWHIST**：每次成功切换（switch_exit 前、锁内）记一条
   {from, to, 帧址, rsp, rip}，每 CPU 留最近 16 条。park 时转储该 CPU 的环；
   bad-faddr 时另加 **badf-x／idlestate**：转储全部 CPU 的环＋每个 idle 的
   frame_addr/saved rip/rsp/stack_base/cur 归属全景。
   判读：若受害者上次 resume 记录的帧址就是外栈 ⇒ S2 坐实，且记录给出送错的
   那次切换的 from 与 CPU；若 resume 记录正常而 park 时活帧已在外栈 ⇒ 错位发生在
   resume 之后、执行之中，嫌疑转向该线程的执行路径本身。
3. 开销：热路径仅每次切换多写 5 个字（锁内、本就有串口打印的稀有路径才转储）；
   内存 8 CPU×16 条×40B=5KiB 静态。计数器在 sched_init 显式清零（本启动链 .bss
   不清零的既定纪律）。

仪表构建：`7aa4b47709e1fc2baf31c930f9d9f58956986423f92b0affa6fb7e82d8177c73`；
其符号 map 存 `~/workspace/.scratch-o61/o174/cur-instrumented.map`（配合每轮串口的
`[L151] begin anchor=` 可把当轮 rip 精确换算到符号）。仪表补丁脚本存
`~/workspace/.scratch-o61/o174_patch.py`，改前原版 sched.c 存
`~/workspace/.scratch-o61/o174-sched.c.orig`。

## 6. 复现与回归结果

- 复现：仪表构建跑 stock o173 验收（浏览器四页导航＋USB 键鼠注入，即四例的历史
  触发环境）共 **16 轮**，每轮独立状态目录：**16× RESULT 55/55 PASS，
  park-offstack／bad-faddr 及全部同族哨兵（cur-mismatch、cpu_index-miss、
  tscaux-zero-mismatch、bad-save、corrupt-at-replay、home-corrupt）零命中**。
  历史命中率粗估约 1/8–1/10 轮（o171 run1、o172 run8、o173 run1 等），16 轮零命中
  在该粗估下概率约 10–20%——**与「故障仍在、只是没撞上」相容，不构成已修复的证据**；
  同样与「仪表新增的每次切换 5 字记录改变了竞态时序、压低了触发率」相容。
  两种解释都如实保留，不下结论。
- 门禁（仪表构建，run-chain 新状态目录）：**o153 3/3、o157 4/4、o163 9/9、
  o164 12/12 全过**；四套串口扫同族哨兵零命中。仪表无回归。
- 环境备注：本轮 VM 换代后 libgtk-3-dev 因本机 libzstd 定制版本（+hatch1）与
  仓库 libzstd-dev 的精确版本依赖冲突未能装回，gtkhello/pixprobe 两个探针未重编；
  o173 复现链与四套门禁均不依赖这两件（maker 静默跳过），不影响本步结论；
  后续步若需 GTK 探针须先处理该依赖冲突。

## 7. 下一步取证方案（按优先级）

1. **保持仪表常驻，进入字体段等后续主线时顺带攒样本**：后续每步的浏览器验收
   都是潜在触发环境；任一步串口出现 park-offstack，先按 o150 纪律把当轮串口拷
   results/ 存档（命名 oXXX-halt-serial.log），park-x＋SWHIST 应能当场裁决 S1/S2。
2. **若想主动提高命中率**：做一版 hanghunt 式单次启动多轮页面加载＋USB 注入
   循环的 harness（单 boot 内多次进入历史触发窗口），比整轮验收的每轮一次窗口
   效率高一个量级；命中后同样先存档串口与当轮 anchor。
3. **若 park-x 坐实 S1**：给 cpu_index() 的 RDTSCP 路径加 LAPIC 交叉复核
   （aux 与 LAPIC 查表结果不一致时打印并以 LAPIC 为准），复核开销只在
   sched_common 入口一处，可承受。
4. **若 SWHIST 坐实 S2**：按环记录定位送错的切换后，针对该切换路径
   （from 线程类型与入口种类）做定向审计，并考虑把 frame_addr 校验前移到
   cur==home 延续执行路径之前。

## 8. 本步对树的变更

- src/sched.c：新增 o174 取证仪表（§5），纯诊断、无行为变更；门禁四套已验无回归。
  **建议保留常驻**（理由见 §7.1）；若主线决定回退，基线构建恢复为 4f551b63…、
  原版 sched.c 在 ~/workspace/.scratch-o61/o174-sched.c.orig。
- 其余文件无变更。tools/ 无新增（复现用生成的 harness 副本已逐轮删除）。
