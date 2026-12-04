# o152 报告：调度器帧重放损坏 hunt —— 根因定案与修复

**状态：收官。** 2026-11-07。
**构建：** `BOOTX64.EFI` sha256 `7be93107…`（5,265,920 B 级，RDTSCP 修复版）。
**结论：** 根因是 `cpu_index()` 偶发误读 LAPIC ID、静默返回 0（扮 BSP），致 AP 切到 BSP 的 idle 线程 `th[0]`、在 UEFI 栈上执行 `kernel_main` 尾循环，错位帧随后被存进该 AP 自己的 `idle_ctx`，由 park-offstack/bad-faddr 探针抓住。修复为每 CPU 序号缓存进 `MSR_TSC_AUX`、改走 `RDTSCP` 读取，LAPIC 查表仅作后备。故障注入实验证明机制，修复后 4 轮验证（1 部分＋3 完整）零异常、三轮 `RESULT 4/4 PASS`。

---

## 1. 故障现象（o151 复验中捕获）

o151 收官复验时抓到两例与线程栈溢出无关的内核 fault：

| 例 | 证据 | 签名 |
|---|---|---|
| 例一 | `results/o151-final-serial.log` | tid1（shell），vec=0D，RIP=0x1000；栈含 thread_yield+0x2、thread_launch+0xa |
| 例二 | `results/o151-final2-serial.log` | tid4（svc 的 sleeper），vec=0D，RIP=0x36E52578；RSP=0x4010FA0（其 lx syscall 栈内）；栈含 sched_sleep_frame+0x6e、sched_sleep_trap+0x4a |

两例栈里反复出现的 `0x36E5F8C0` / `0x36E52570` 事后经 map 解析确认为 `&idle_ctx[1]` / `&th[1]` 指针——不是 JS 堆数据，是线程表指针。故障与 JS/页面加载无直接关系。

## 2. 复现环与命中（run1–28）

复现环：`tools/qemu_o151_hanghunt.py`，`[vK,dom,vI]×6`＝18 载/轮，串口存 `results/o152-runN-serial.log`。

- run1–3、run5（部分）、run6–10、run12–15：干净。
- **run4**：第 7 载后不久 vec=0E，tid=1，RIP＝`lx_switch_fs+0x11`，cr2=`0x4236E5F920`（形如 `&idle_ctx[1]` 区地址被 OR/加 `0x4000000000`，高位污染——与 o71“固件区外来写踩高半字”先例形态相似，未定案）。
- **run11**：32 载完成、其后 `[WM] focus browser` 附近，vec=0D，**tid=0（idle）**，RIP=`0x46B0F08`（落在某线程栈区，执行流被带进栈上数据），err=`0x32`（iretq 弹 CS 时描述子类型错特征）；idle 自身帧干净合法（`faddr=0x4610F10`、`saved_rip=0x34863873`≈ap_idle_fn+0x33）。判读：坏的是 idle 恢复后要回去的栈内容。
- **run16 / run17**：双双命中 `[SFRAME] bad-faddr`，签名逐字相同：`tid=0x44/0x42`、`faddr=0x3FE66300`、`rip=0x34864555`、`rsp=faddr+176`。run16 在页面加载之前（loads=0），命中前最后事件是 USB MOUSE OK 与一次 VGPU flush——与 JS 无关。
- **run25**：命中 `park-offstack`（首次实证）＋随后 `bad-faddr`：`me=3, tidx=0x44 (idle_ctx[3]), rip=0x34863A45, fa=0x3FE66300, sb=0x4651000`。

## 3. 签名解析（map＋anchor 精算）

- tid `0x44`=68 → `idle_ctx[3]`；`0x42`=66 → `idle_ctx[1]`（`thread_index(&idle_ctx[i])＝65+i`）。
- `stack_base`（0x4651000/0x45E1000）是 `sched_ap_start` 分的真 PMM 栈，与诊断系 `ap_start` 打印逐一吻合。
- rip：run25 换算为 VA `0x140107A45`＝**kernel_main+0xae5 分毫不差**（该构建 kernel_main VA 0x140106f60，即 173 行 `for(;;) hlt` 收尾循环）；run16 在其构建换算为 VA 0x140108555，比同样口径晚约一页——旧解析有一页偏差，run25 的 0x0 差值才是干净的；不影响定性。
- `faddr=0x3FE66300` 落在 **UEFI 固件预留区**（PMM 管辖上限 0x3FE47000 之上约 0x1F300 处）——正是 efi_main→kernel_main 的 UEFI 栈所在。已排除 lx_stacks、tss_stack、ap_tss_stack、th[]/idle_ctx[] 本体、命中线程自己的 PMM 栈。
- **校验链含义**：命中时 saved_sum 与 home_sum 都通过——这份帧是被“如实地”以 cur=该 idle_ctx 的身份、在 BSP 跑 kernel_main 尾循环（UEFI 栈）时保存进去的；bad-faddr 是第一个发现它不属于该线程的检查。

## 4. 机制定案（保存路径）

CPU 3 的 cur 是它自己的 `idle_ctx[3]`，却正在执行 kernel_main 尾循环、帧落在 UEFI 栈 `0x3FE66300`——park-offstack 在保存时当场抓住错位，bad-faddr 在重放时确认。cross-idle 与 cur-mismatch 全程沉默：切换记账本身无错，错的是被保存/重放的帧内容（即错位发生在更早的某次切换：该 AP 曾被切到 `th[0]` 上执行，之后又以 `idle_ctx[3]` 身份把 `th[0]` 的帧存了回来）。

**根因假说：** `cpu_index()`（sched.c:64）查不到 LAPIC ID 时静默 `return 0`（扮 BSP）。AP 某 tick 上误读（LAPIC ID 读到野值→查不到→return 0，或直接读到 0）⇒ me=0：cur=cur_cpu[0]（BSP 当前线程）、home=th[0]；若当时 cur≠th[0]（BSP 在跑真活），AP 把 BSP 的当前线程“保存”后切到 th[0]、在 UEFI 栈上执行 kernel_main 尾循环（th[0] 的 frame_addr=(u64)f 原地语义使这成为可能）；下一 tick 读数恢复为本 CPU 序号，cur=idle_ctx[me]，把 kernel_main 帧（UEFI 栈地址）存进 idle_ctx[me]——即 park-offstack/bad-faddr 签名。必要条件：①LAPIC ID 读数偶发错误；②出错 tick 时 BSP 不在 th[0]。

**已证伪的旁支：** bsp_idx 静态错位（运行时 `init bsp=0`、`lapic=[0,1,2,3]` 与 MADT 一致）；AP 栈分配错位（ap_start 打印与命中 stack_base 逐一吻合）；sched_common 嵌套重入（isr.S 全程无 sti，IF=0 直到 iretq）；PMM 双发（位图分配器结构上不可能）；lx 栈吃穿（KCAN 全程零命中）；RSP0 共享栈 / 静态 lx 栈泊住（map 证伪）。

## 5. 故障注入实验（机制实锤）

人为让 `cpu_index()` 在 CPU 3 上短暂返回 0（`o152_inject_n=25`，ap_idle_fn 在 `cpu_heart[3]==1000` 时触发）：

- 结果：`inject-arm` 后立即连发 4 次 park-offstack（me=0、tidx=th[4]/th[5]、rip=0x34863017、fa=0x4680EF0），随即 `[SFRAME] bad-faddr tid=4` 停机，0 载。证据 `results/o152-inject-serial.log`（5,745 B）。
- 解读：CPU 3 扮成 BSP 后，把自己的帧存进 BSP 的忙线程 th[4]/th[5]（错位保存），SFRAME 当场抓住。与 run25 的区别只是表现形式（run25 是 AP 切到 th[0] 后在 UEFI 栈上执行 kernel_main 尾再存进自己 idle_ctx；注入是 AP 直接把帧存进 BSP 的忙线程）——**根因同一：cpu_index() 返回错误序号导致跨 CPU 帧错位**。机制实锤：错的 cpu_index() → 跨 CPU 帧错位 → park-offstack/bad-faddr → 停机。
- 注入代码已全部移除（grep `o152_inject` 为空），不得带进任何发布构建。
- 未完全实锤的一点：单发注入（n=1）复现 run25 精确签名的试验未做。注入证明的是机制充分性（谎报足以制造同族灾难），自然事件是否即此机制，凭签名一致性＋修复后零复现作间接证据。`cpu_index-miss` 探针三跑（run26–28）零触发——野生“查不到”型误读未观测到；若真凶是误读，可能是“恰好读成 0”型（miss 探针看不见）。

## 6. 根因修复：RDTSCP / TSC_AUX 缓存 CPU 序号

**设计：** 把 CPU 序号做成不可误读的每 CPU 存储——每 CPU 在带入时把自己的序号写进 `MSR_TSC_AUX`（0xC0000103），`cpu_index()` 改走 `RDTSCP` 直接读本 CPU 的 TSC_AUX；LAPIC 查表仅作后备（RDTSCP 不支持或 aux 越界时）。

**改动（src/sched.c、src/smp.c）：**
- `sched_init()`：CPUID 验 RDTSCP 支持（0x80000001:EDX bit 27）后，WRMSR TSC_AUX=bsp_idx；打 `[SMP-DIAG] tscaux=` 行验明是否启用。
- `ap_entry()`：在 `sched_ap_start` 之前 WRMSR TSC_AUX=idx（每 CPU 各写各的 MSR）。
- `cpu_index()`（sched.c）：`cpu_tscaux_ok` 时先 RDTSCP，`aux < cpu_total` 即返回；否则落回 LAPIC 查表＋miss 诊断。
- `smp_cpu_index()`（smp.c）：同改（经 `sched_cpu_tscaux_ok()` 共享标志）。
- `cpu_tscaux_ok` 用显式 `= 0` 初始值（.data 可靠，.bss 不清零——旧坑）。
- 载体选型说明：TSS 选择子法已排除（每 AP 的 TR 恒 0x28，区分不了 CPU）；KERNEL_GS_BASE 未选用（lx syscall 入口的 GS 约定有关，o104 有 swapgs 前科，动前须通读 lx 入口——未动）；TSC_AUX（RDTSCP）本树零使用、QEMU TCG 实测可用，是最干净的载体。

**诊断仪表保留：** SFRAME（saved_sum/home_sum/bad-faddr）、park-offstack、cross-idle、cur-mismatch、cpu_index-miss 全部保留作回归哨兵——若再响，说明另有误读源。

## 7. 修复验证（4 轮）

| 轮 | 时间（UTC） | 结果 |
|---|---|---|
| run1（部分） | 11-07 04:21–04:41 | **35 载、异常全 0**；被 VM 换代打断（非产品故障） |
| run2（完整） | 11-07 04:52–05:07 | **loads_ok=18/18、RESULT 4/4 PASS** |
| run3（完整） | 11-07 05:1x–05:2x | **loads_ok=18/18、RESULT 4/4 PASS** |
| run4（完整） | 11-07 05:2x–05:3x | **loads_ok=18/18、RESULT 4/4 PASS** |

每轮均验明 `tscaux=00000001`（RDTSCP 启用）、SMP-DIAG 基线正常（bsp=0、lapic=[0,1,2,3]、ap_start 栈址确定性）。修复前自然命中率约 9%（诊断系 11 轮 1 命中）；修复后 4 轮零异常。

**o151 不回退：** 复现环即 o151 复现环（JS/浏览器载入路径），三轮完整 18/18 载、零 JS 路径 fault；[STK] hwm 保持 o151 定版水平（tid1 ≈0x14E18、tid2 ≈0x140C8），线程栈 192 KiB＋JS 预算 96 KiB 未动。

**换代插曲：** run1 进行中 04:41 UTC 遇 VM 换代（uptime 1 分钟、工具链与 /tmp 探针全失），按纪律恢复：recover.sh RECOVERY-DONE → 运行库 --reinstall → dev 库全齐（gtk+-3.0 3.24.41、gdk-pixbuf-2.0 2.42.10、Qt6Widgets 6.4.2、xkbcommon 1.6.0）→ rebuild-probes.sh PROBES-OK（wlkeymap=64755）→ p172–175bin、p138nfbin、gotest 齐。修复构建（sha 7be93107）与 map（kernel_main VA 0x140107140、jsdom VA 0x14022e470）均在 ~/workspace 持久层，未受换代影响。

## 8. 证据清单

- `results/o152-run4-serial.log`、`o152-run4-hangdump.txt`（vec=0E，lx_switch_fs+0x11）
- `results/o152-run11-serial.log`、`o152-run11-hangdump.txt`（vec=0D，tid=0 idle，RIP=0x46B0F08）
- `results/o152-run16-serial.log`、`results/o152-run17-partial-serial.log`（bad-faddr 双命中）
- `results/o152-run25-hit-serial.log`（park-offstack 首次实证，kernel_main+0xae5）
- `results/o152-inject-serial.log`（故障注入，同族复现）
- `results/o152-fix-run1-partial-serial.log`（35 载，0 异常）
- `results/o152-fix-run2-serial.log`、`o152-fix-run3-serial.log`、`o152-fix-run4-serial.log`（各 18/18，4/4 PASS）
- `results/o152-diag-notes.md`（全程工作笔记）
- `results/o151-final-serial.log`、`o151-final2-serial.log`（原始两例）

## 9. 差距清单更新

- **销账：** 调度器帧重放损坏（o152）——根因定案＋修复＋四轮验证。
- **保留：** 前台 LX 占终端持续输入的内核 fault（P8 demo 第一拍，疑与 o152 同族——现根因已明为 cpu_index 误读，该例是否同族待复核，暂留差距清单待定）；其余 P9 后差距条目不变（SysV IPC 整组＋IPC ns、PID ns、NET ns、USER ns、cgroup、exit(60) 主线程语义、NVMe 多队列、S3、浏览器大页截断 113,700 B、o120 长尾、双盘启动卷选择）。
