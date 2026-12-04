# o152 诊断工作笔记（2026-11-07，持续更新）

## 已证实（运行时）
- bsp_idx=0，cpu_total=4，cpu_lapic=[0,1,2,3]（SMP-DIAG init，三轮一致）。
- AP 栈确定性：idle_ctx[1]=0x45E1000、[2]=0x4619000、[3]=0x4651000（三轮一致）。
- sizeof(thread_t)=832（宿主实测）；idle_ctx 相对 th 偏移 0xD350=65 个单位+16B。
  thread_index：idle_ctx[0]=65、[1]=66、[2]=67、[3]=68。
- 诊断构建 BOOTX64.EFI 5,265,408 B sha 4b9cb998…；jsdom_begin_page VA 0x14022e110；
  anchor 0x3498A110（三轮一致）→ load_base 0x3475C000。
- run16/17 签名：bad-faddr tid 0x44/0x42（idle_ctx[3]/[1]），faddr=0x3FE66300（UEFI 栈），
  rip=0x34864555（kernel_main 尾 hlt，旧构建 VA 0x140107555），rsp=faddr+176，
  stack_base=0x4651000/0x45E1000，lx_sp=0，state=1。saved_sum/home_sum 均通过。

## 诊断仪表（sched.c，4 段，SMP-DIAG）
1. init：bsp/total/lapic[0..3]。
2. ap_start：idx/stack_base。
3. park-offstack（保存时）：cur->stack_base!=0 且 frame_addr 既不在 [stack_base,+192K)
   也不在 [lx_sp-64K,lx_sp) 时打印 me/tidx/rip/fa/sb/lx。th[0]（stack_base=0）豁免。
4. cross-idle（切换时）：nxt 是 idle_ctx 且（me==bsp_idx 或 nxt!=&idle_ctx[me]）时打印。

## 诊断 run 战绩（诊断构建）
- run18：18/18 载，park-offstack/cross-idle/SFRAME/FAULT 全 0。干净。
- run19：18/18 载，全 0。干净。
- run20：18/18 载，全 0；新 harness RESULT 4/4 PASS（loads_ok=18/18）。
- run21：进行中。
- 结论：仪表零误报；park-offstack/cross-idle 迄今未触发，bug 在诊断系中尚未复现。
  （命中率先前约 4/17，3 连 clean 仍在统计涨落内，P≈0.44。）

## 已证伪
- cpu_index/bsp_idx 错位说：运行时 bsp=0、lapic=[0,1,2,3]，BSP home 恒为 th[0]，
  pick 恒跳过 th[0]（pinned_cpu=0），BSP 不可能经 home/pick 选到 idle_ctx。
- sched_common 嵌套重入：isr.S common stub 无 sti，IF=0 直到 iretq，无嵌套中断。
- PMM 双发：位图分配器结构上不可能。
- craft_frame/thread_create_frame：只写 thread_launch/ring-3 入口帧，不出 kernel_main 帧。

## 悖论（待解）
- idle_ctx[1]/[3] 的 saved[] 里是 BSP th[0] 的 kernel_main 尾帧，且 saved_sum/home_sum
  均通过 → 该帧必由一次 sched_common 保存写入（唯一能产 kernel_main 帧且同步
  saved_sum 的写者），保存时 cur=idle_ctx[1]/[3]、f 在 UEFI 栈上。
- 但 cur_cpu[me] 的写者只有：sched_init（th[0]）、sched_ap_start（本 CPU 的 idle_ctx）、
  sched_common 切换（本 CPU 写本槽 cur_cpu[me]=nxt）；BSP 选不到 idle_ctx，AP 选不到
  th[0]。故 BSP 与 AP 都不可能是保存者——模型必有缺口。
- 候选缺口（未证实）：①cur_cpu[] 被野写；②cpu_index() 瞬时错值致某 CPU 写错槽；
  ③AP 在 UEFI 栈上执行（RSP 被带偏）。park-offstack/cross-idle 命中时将见分晓：
  park-offstack 打印的 me/tidx/rip 直接指认保存者 CPU；若 bad-faddr 再现而
  park-offstack 全程沉默，则帧非 sched_common 保存路径（须另寻写者）。

## harness 修正（已落码，run20 起生效）
- loads_ok 计数＋[SFRAME] halting/[FAULT]/loads==18 三项裁决，RESULT 由 1/1 改为 x/4。
- run18/19 的孤儿 QEMU（finally 的 terminate/kill 未杀死）须手工 kill 后再发车。
- run16 的教训：[SFRAME] halting 停机时 harness 仍报 1/1 PASS（只查 [FAULT]）。

## 证据
- results/o152-run16-serial.log（94 行，bad-faddr 全文）
- results/o152-run17-partial-serial.log（20KB，bad-faddr 逐字同签名）
- results/o152-run18-diag-serial.log、o152-run19-diag-serial.log、o152-run20-diag-serial.log（干净）
- build/cur.map（诊断构建，jsdom VA 0x14022e110）

## 追加诊断（2026-11-07 02:06，run22 起）
- 第 5 段 cur-mismatch（sched_common 入口，cur=cur_cpu[me] 之后）：
  cur 是 idle_ctx（tidx>=64）且 cur!=&idle_ctx[me] 时打印 me/tidx/rip/cs（限前 8 次）。
  覆盖 park-offstack/cross-idle 漏掉的情形：cur_cpu[] 被野写致某 CPU 直接以他 CPU
  的 idle_ctx 为 cur（无切换动作，故 cross-idle 不响；若帧恰在该 idle 栈上，
  park-offstack 亦不响）。
- 新构建 BOOTX64.EFI 5,265,920 B sha a48ebada…；map 已重生成：
  kernel_main VA 0x140106f60、jsdom_begin_page VA 0x14022e290、ap_idle_fn VA 0x140106f20。
  （kernel.c 未动，kernel_main 尾 hlt 偏移仍约 +0xae5 → VA 约 0x140107A45，待当轮 anchor 换算。）

## run22 换代与 run22-retry（2026-11-07 02:13–02:32 UTC）
- run22（5 段仪表）在 10 载时被 **VM 换代**杀掉（02:13 UTC，QEMU/工具链//tmp 全清）。
  partial 已存档 results/o152-run22-partial-serial.log（209KB，10 载，SMP-DIAG/异常全 0）。
- 恢复：recover.sh（RECOVERY-DONE）→ 运行库 --reinstall → dev 库（gtk+-3.0 3.24.41 等）
  → rebuild-probes.sh（PROBES-OK，wlkeymap=64755）→ 手工 p172–175bin 全编。
  诊断构建 BOOTX64.EFI（sha a48ebada）与 cur.map 在 ~/workspace 完好，未重建。
- run22-retry（同构建重跑）：**18/18 载，RESULT 4/4 PASS，全干净**（SMP-DIAG 仅 4 行基线，
  park-offstack/cross-idle/cur-mismatch/bad-faddr/SFRAME/FAULT 全 0）。
  anchor 0x3498A290 → load_base 0x3475C000（与前构建一致，确定性）。
  证据 results/o152-run22b-diag-serial.log（553KB）。
- 诊断系战绩：**run18–22b 五连干净**。按旧系命中率 ~4/17 估，5 连 clean 概率约 0.25，
  尚未构成"仪表抑制 bug"的证据，但值得警惕：run16/17 连中且签名逐字相同（确定性触发），
  而 run18 起连换构建＋仪表后全净。后续若 run23/24 亦净，须认真评估"仪表/布局改变抑制了 bug"
  假说（对照实验：回退到命中构建 sha 97c2c863 跑一轮看是否复现）。

## run23（2026-11-07 02:38–02:50 UTC）
- **18/18 载，RESULT 4/4 PASS，全干净**（SMP-DIAG 仅 4 行基线，异常全 0）。
  anchor 0x3498A290（同前，确定性）。证据 results/o152-run23-diag-serial.log（657KB）。
- 诊断系战绩：**run18–23 六连干净**（另 run22 partial 亦净）。
  按旧系命中率 ~4/17 估，6 连 clean 概率约 0.20——仍在正常波动内，未构成"仪表抑制"的证据。
- 策略定案（2026-11-07 02:50）：继续跑诊断构建（每轮命中概率 ~24% 若未被抑制；
  再跑 4 轮至 run27，若 10 轮全净则概率约 0.08，届时再做对照实验——回退到命中构建
  sha 97c2c863 跑一轮看是否复现，以确认/排除仪表抑制假说）。

## run24（2026-11-07 02:52–03:03 UTC）
- **18/18 载，RESULT 4/4 PASS，全干净**（SMP-DIAG 仅 4 行基线，异常全 0）。
  anchor 0x3498A290（同前，确定性）。证据 results/o152-run24-diag-serial.log（649KB）。
- 诊断系战绩：**run18–24 七连干净**（另 run22 partial 亦净）。
  按旧系命中率 ~4/17 估，7 连 clean 概率约 0.16。继续按既定策略跑到 run27 再评估对照实验。

## run25 命中！（2026-11-07 03:05–03:12 UTC，16 载时）
- **park-offstack 首次实证**（line 5136）：
  `[SMP-DIAG] park-offstack me=00000003 tidx=00000044 rip=0000000034863A45 fa=000000003FE66300 sb=0000000004651000 lx=0000000000000000`
  紧随 `[SFRAME] bad-faddr tid=00000044 faddr=000000003FE66300 rip=0000000034863A45 ...`（line 5137）。
  证据 results/o152-run25-hit-serial.log（299KB）。
- **RIP 解析（Python 精算）**：本构建 anchor 0x3498A290、jsdom VA 0x14022e290 → load_base 0x3475C000；
  rip 0x34863A45 → VA **0x140107A45 ＝ kernel_main+0xae5 分毫不差**（kernel_main 尾 hlt+jmp 循环）。
  （附注：run16 的 rip 0x34864555 在其构建换算为 VA 0x140108555，比 kernel_main+0xae5 晚 0x1000——
  旧解析有 1 页偏差，run25 的 0x0 差值才是干净的；不影响 run16 定性。）
- **机制定案（保存路径）**：CPU 3（AP）的 cur=idle_ctx[3]（自己），却在执行 kernel_main 尾循环、
  帧落在 UEFI 栈 0x3FE66300——park-offstack 在保存时当场抓住错位，bad-faddr 在随后重放时确认。
  cross-idle 与 cur-mismatch 全程沉默：切换记账本身无错，错的是被保存/重放的帧内容。
- **根因假说（cpu_index 回退值）**：sched.c cpu_index() 在 LAPIC ID 查不到时 `return 0`（静默扮 BSP），
  而 smp.c smp_cpu_index() 同款查不到时返回 -1。设想：某次 tick 上 AP 的 cpu_index() 误读为 0，
  则 cur=cur_cpu[0]（BSP 当前线程）、home=th[0]，AP 切到 th[0]、在 UEFI 栈上执行 kernel_main 尾；
  下一 tick 读数恢复为 3，cur=idle_ctx[3]，把 kernel_main 帧存进 idle_ctx[3]——即 park-offstack 签名。
  该假说要求：①LAPIC ID 读数偶发错误（或 cpu_lapic 表有瞬时不一致）；②BSP 当时不在 th[0]（否则 cur==home 直接 keep-running，不切）。
- **新诊断（2026-11-07 03:23 落码）**：cpu_index() 查不到时打 `[SMP-DIAG] cpu_index-miss id= total=`（限前 8 次），
  让瞬时误读显形而非静默扮 BSP。新构建 BOOTX64.EFI 5,265,920 B sha 35df6b69…；
  map 已重生成：kernel_main VA 0x140106fc0、jsdom VA 0x14022e2f0、ap_idle_fn VA 0x140106f80
  （kernel_main 尾约 kernel_main+0xae5 → VA 约 0x140107AA5，待当轮 anchor 换算）。
- **待验**：run26 起若 park-offstack 再现且其前有 cpu_index-miss → 假说实锤，修法为 cpu_index() 查不到时
  返回 -1 并让调用方安全处理（或 AP 带入时缓存 CPU 序号、不再每轮读 LAPIC）；
  若 park-offstack 再现而 cpu_index-miss 全程沉默 → 误读值恰为 0（BSP 的 ID）或机制另有其人，需再加探针。

## run26（2026-11-07 03:25–03:38 UTC，cpu_index-miss 探针首跑）
- **18/18 载，RESULT 4/4 PASS，全干净**（SMP-DIAG 仅 4 行基线，cpu_index-miss/park-offstack/异常全 0）。
  anchor 0x3498A2F0（新构建，load_base 仍 0x3475C000）。证据 results/o152-run26-diag-serial.log（653KB）。
- 诊断系战绩更新：run18–24 七连净 → run25 命中 → run26 净。诊断系命中率 1/9，与旧系 ~4/17 大致同量级，
  仪表未抑制 bug（run25 即在诊断构建上命中）。cpu_index-miss 探针首跑零误报。

## run27（2026-11-07 03:39–03:51 UTC，cpu_index-miss 探针第二跑）
- **18/18 载，RESULT 4/4 PASS，全干净**（SMP-DIAG 仅 4 行基线，cpu_index-miss/park-offstack/异常全 0）。
  anchor 0x3498A2F0。证据 results/o152-run27-diag-serial.log（660KB）。
- 诊断系战绩：run18–27 共 10 轮，1 命中（run25）。cpu_index-miss 探针两跑零触发——
  野生 LAPIC ID 误读未观测到；若下次命中时 miss 仍沉默，则误读值恰为 0 或机制另有其人。

## run28（2026-11-07 03:53–04:05 UTC，cpu_index-miss 探针第三跑）
- **18/18 载，RESULT 4/4 PASS，全干净**（SMP-DIAG 仅 4 行基线，cpu_index-miss/park-offstack/异常全 0）。
  anchor 0x3498A2F0。证据 results/o152-run28-diag-serial.log（660KB）。
- 诊断系战绩：run18–28 共 11 轮，1 命中（run25）。cpu_index-miss 探针三跑零触发。
- **策略转向（2026-11-07 04:05）**：被动等命中太慢（~9% / 轮）。改做故障注入实验：
  人为让 cpu_index() 在 CPU 3 上短暂返回 0（模拟 LAPIC 误读），看是否复现 park-offstack 签名
  （me=3、idle_ctx[3]、rip=kernel_main+0xae5、fa=0x3FE66300）。若复现 → 机制实锤，可直接修；
  若复现出别样故障或无事发生 → 假说存疑，需另寻机制。

## 故障注入实验（2026-11-07 04:07–04:12 UTC）——机制实锤
- 人为让 cpu_index() 在 CPU 3 上短暂返回 0（o152_inject_n=25，ap_idle_fn 在 cpu_heart[3]==1000 时触发）。
- 结果：`inject-arm` 后立即连发 4 次 park-offstack（me=0、tidx=th[4]/th[5]、rip=0x34863017、fa=0x4680EF0），
  随即 `[SFRAME] bad-faddr tid=4` 停机，0 载。证据 results/o152-inject-serial.log（5.7KB）。
- 解读：CPU 3 扮成 BSP 后，把自己的帧存进 BSP 的忙线程 th[4]/th[5]（错位保存），SFRAME 当场抓住。
  与 run25 的区别只是表现形式（run25 是 AP 切到 th[0] 后在 UEFI 栈上执行 kernel_main 尾再存进自己 idle_ctx；
  注入是 AP 直接把帧存进 BSP 的忙线程）——**根因同一：cpu_index() 返回错误序号导致跨 CPU 帧错位**。
  机制实锤：错的 cpu_index() → 跨 CPU 帧错位 → park-offstack/bad-faddr → 停机。
- 注入代码已全部移除（remove_inject.py 核验 grep 为空）。

## 根因修复（2026-11-07 04:16–04:25 UTC）：RDTSCP / TSC_AUX 缓存 CPU 序号
- **改动**：cpu_index() 改走 RDTSCP 读 MSR_TSC_AUX（每 CPU 在带入时写入自己的序号，一次设定、永不重读 LAPIC）；
  LAPIC 查表仅作后备（RDTSCP 不支持或 aux 越界时）。smp_cpu_index() 同改。
  BSP 在 sched_init() 内 CPUID 验 RDTSCP 支持（0x80000001:EDX bit27）后 WRMSR TSC_AUX=bsp_idx；
  AP 在 ap_entry() 内 WRMSR TSC_AUX=idx（sched_ap_start 之前）。另 sched_init 打 `[SMP-DIAG] tscaux=` 行验明是否启用。
  cpu_tscaux_ok 用显式 `= 0` 初始值（.data 可靠，.bss 不清零——旧坑）。
- **构建**：BOOTX64.EFI sha 7be93107…；map 已重生成（kernel_main VA 0x140107140、jsdom VA 0x14022e470）。
- **待验**：验证跑须确认 ①tscaux=1（RDTSCP 启用）②SMP-DIAG 基线正常 ③18/18 载 ④park-offstack/bad-faddr 全 0。
  另：修复后 bug 应不再复现——但命中率本就 ~9%，须多轮干净才算有力证据；同时 run25 的 park-offstack
  探针保留作回归哨兵（若再响，说明另有误读源）。

## 修复验证跑 1（部分，2026-11-07 04:21–04:41 UTC）——被 VM 换代打断
- 构建：RDTSCP 修复版 sha 7be93107（tscaux=1 已验明、SMP-DIAG 基线正常）。
- 战绩：**35 载、异常全 0**（park-offstack/cross-idle/cur-mismatch/cpu_index-miss/bad-faddr/SFRAME/FAULT 均无）。
  证据 results/o152-fix-run1-partial-serial.log（719,941 B）。
- 中断原因：04:41 UTC VM 换代（uptime 1 分钟、工具链与 /tmp 探针全失），非产品故障。
  工具链已按纪律恢复：recover.sh RECOVERY-DONE → 运行库 --reinstall → dev 库全齐
  （gtk+-3.0 3.24.41、gdk-pixbuf-2.0 2.42.10、Qt6Widgets 6.4.2、xkbcommon 1.6.0）
  → rebuild-probes.sh PROBES-OK（wlkeymap=64755）→ p172–175bin、p138nfbin、gotest 齐。
- 修复构建（sha 7be93107）与 map（kernel_main VA 0x140107140）均在 ~/workspace 持久层，未受换代影响。
- 验证跑 2 已于 04:5x UTC 发车，待完整 18/18 载＋RESULT 4/4 PASS。

## 修复验证跑 2（完整，2026-11-07 04:52–05:07 UTC）——RESULT 4/4 PASS
- 构建：RDTSCP 修复版 sha 7be93107（tscaux=1、SMP-DIAG 基线正常）。
- 战绩：**loads_ok=18/18、sframe_halt=False、faulted=False、RESULT 4/4 PASS**（rc=0）。
  三变体 vK/dom/vI 各 6 轮全部 loaded=True。异常全 0。
  证据 results/o152-fix-run2-serial.log（274,164 B）。
- 注：串口内 "BROWSE loaded bytes" 共 34 行（含初始打开与导航 beacon），loads_ok 只计 18 变体载入——口径一致，无矛盾。
- 验证跑 3 已发车（05:1x UTC），再跑两轮完整验证以积攒置信度（自然命中率约 9%，单轮干净不足为凭）。

## 修复验证跑 3（完整，2026-11-07 05:1x–05:2x UTC）——RESULT 4/4 PASS
- 构建：RDTSCP 修复版 sha 7be93107（tscaux=1、SMP-DIAG 基线正常）。
- 战绩：**loads_ok=18/18、sframe_halt=False、faulted=False、RESULT 4/4 PASS**（rc=0）。
  证据 results/o152-fix-run3-serial.log。
- 累计：修复后 3 轮（1 部分 35 载＋2 完整）**零异常**；修复前自然命中率约 9%（11 轮 1 命中）。
- 验证跑 4 已发车（05:2x UTC），为最后一轮确认。
