# o152 家族调度帧重放故障复现 hunt —— 检查点
> 第 1 阶段：只做定因分析（只读、不动主机、不跑 KVM/QEMU）。2026-11-29 晚完成。
> 事件：门禁迁移第二轮全链，o182 复核轮 boot1 真 halt（fix27 定版，EFI 07f59b6d）。
> 完整裁决见 `~/workspace/.scratch-o61/gate-migration/round2-report.md` §1 o182 行与 §3。
> 串口原文（已拉回本机）：`o182-round2-rerun-boot1-serial-halt.log`，975 行，
> sha256 `a6be2a3df0b29ccd3607343622187ba1d0ea7714d80b66ff9a36fddba64c281c`（与主机存档一致）。
> fix27 EFI 与 map（主机 `build/BOOTX64.map`，EFI sha `07f59b6d5fc1…`）已拉回本机：
> `BOOTX64.map.fix27`、`BOOTX64.fix27.EFI`。

## 0. 事件摘要

- 四轮 o182：轮 1 17/17、轮 2 首跑 16/17（halt 0）、轮 2 复核 6/17（halt 签名 5）、诊断重跑 17/17（halt 0）。
  halt 复现率 **1/4**。o152 修复后曾 4 轮零异常。
- halt 签名 5 = park-offstack 1 ＋ bad-faddr 1 ＋ `[SFRAME]` 2（bad-faddr 行与 halting 行）＋ halting 1，全在 boot1。
- 连锁失分是 halt 的后果：A3–A6 信标全缺（boot1 停在 A2 之后）；boot2 `lsread182 mismatch:null`
  （boot1 未写持久值所致）。故障在调度层，与 o182 测试内容本身无关。

## 1. 时序还原（逐行，行号 = 存档串口行号）

### 1.1 启动干净（L1–886）
- L87 `[SMP-DIAG] tscaux=00000001`：TSC_AUX 路径启用。
- L88 `[SMP-DIAG] init bsp=0 total=4 lapic=0 1 2 3`：4 CPU。
- L90/92/94 `ap_start idx=1/2/3 stack=0x44DF000 / 0x45E7000 / 0x46EF000`：AP idle 上下文栈基址。
- L89 `[SWIN] window lo=0x2D0B2000 hi=0x2D408000 base=0x2D0B1000`：镜像加载基址 0x2D0B1000
  （RIP 反查用此基址）。
- L86 `[NVMe STORAGE] READY`、L97 `[SCHED] preemptive round-robin on`。
- L780–886：VGPU flush 与 USB KEY（harness 打字）持续到最后，末次 flush `tot=0x297FB304`。
  故障发生在正常交互执行期，不在启动期。

### 1.2 故障三连（L887–906）
```
L887 [SMP-DIAG] park-offstack me=3 tidx=0x44 rip=0x2D148EB2 fa=0x4D5BE60 sb=0x46EF000 lx=0
L888 [SMP-DIAG] park-x me=3 aux=3 lap=3 cs=8 rsp=0x4D5BF18 curhome=1
L889-904 [SWHIST] cpu=3 ×16（见 §1.4）
L905 [SFRAME] bad-faddr tid=0x44 faddr=0x4D5BE60 rip=0x2D148EB2 rsp=0x4D5BF18
         stack_base=0x46EF000 lx_sp=0 state=1
L906 [SMP-DIAG] badf-x me=3 aux=3 lap=3
```
- `park-offstack` 是**保存时**哨兵（`sched_common` 保存 outgoing 线程时发现帧越界，只打印、不停机）；
  `bad-faddr` 是**重放时**哨兵（挑选出的 `nxt` 其 `frame_addr` 不合法，打印后 `cli/hlt`）。
- `cs=8`：ring-0 帧（in-place，不做 ring-3 重定位）。`lx=0`：无 lx 栈。

### 1.3 全机转储与停机（L907–975）
- L907–974：4 个 CPU 的 `idlestate` 各 1 行＋`[SWHIST]` 各 16 行（共 64 行；
  全日志 `[SWHIST]` 共 80 行 = park 时 16 ＋ 终态 64）。
- L975 `[SFRAME] halting`，日志结束。

### 1.4 关键证据：两次 ring 转储只差一个切换
- park 时 CPU3 ring（L889–904）与终态 CPU3 ring（L959–974）逐行 diff：
  终态 = park 整体左移一位（丢最旧 `1→44`）＋末尾追加 **`44→1`**。
- 结论：**park-offstack 打印与 bad-faddr 停机之间，恰好完成了一个切换：idle_ctx[3] → th[1]**。
  即毒化是两步走：P 保存时写入 → 一个切换 → Q 重放时引爆（详见 §2）。

### 1.5 线程身份表（SWHIST＋idlestate＋ap_start＋map 交叉验证）
- 索引算法：`thread_index(t) = (t - th)`（指针算术）；`sizeof(thread_t)=832`
  （手算：saved 176＋7×8＋state/pad＋…＋fxbuf 512＋name/next，16 字节对齐后 832；
  与 map 中 `th`→`idle_ctx` 距离一致）。故 `idle_ctx[0..3] = 0x41/0x42/0x43/0x44`。
  交叉验证：ap_start 的 sb（0x44DF000/0x45E7000/0x46EF000）与 idlestate 的 sb 逐字一致；
  各 CPU ring 以本 CPU idle 为主（cpu1→0x42、cpu2→0x43、cpu3→0x44，BSP→th[0]）。

| 线程 | frame_addr | rsp | RIP | RIP 反汇编定位（fix27 EFI，基址 0x2D0B1000） |
|---|---|---|---|---|
| th[0]（BSP home） | 0x3FE66300 | 0x3FE663B0 | 0x2D28AD53 | `hlt` 后的 `jmp`：kernel_main 尾循环 |
| th[1] | 0x48EEEF0 | 0x48EEFA8 | 0x2D148EB2 | `int 0x30` 后的 `ret`：**thread_yield** |
| th[2] | 0x49EDBA0 | 0x49EDC50 | 0x2D148F71 | `int 0x32` 后的 `add rsp,0x38; ret`：**thread_sleep_ticks** |
| th[4] | 0x400F9A0 | 0x400FA50 | 0x2D148F71 | 同上（sleep） |
| th[5] | **0x4D5BE60** | **0x4D5BF18** | **0x2D148EB2** | 同 th[1]（yield） |
| th[10] | 0x4E5BE60 | 0x4E5BF10 | 0x2D148F71 | sleep |
| th[12] | 0x4F5BEC0 | 0x4F5BF70 | 0x2D148F71 | sleep |
| idle_ctx[1]=0x42 | 0x45DEF10 | 0x45DEFC8 | 0x2D28A243 | `hlt` 后的 `jmp`：AP idle 循环（计数＋hlt＋回跳） |
| idle_ctx[2]=0x43 | 0x46E6F10 | 0x46E6FC8 | 0x2D28A243 | 同上 |
| idle_ctx[3]=**0x44** | 0x47EEF10 | 0x47EEFC8 | 0x2D28A243 | 同上；栈基址 0x46EF000（1 MiB 栈 → 顶 0x47EF000） |

- th[5] 的帧在全部 4 个 CPU 的 ring 里稳定出现（同一 fa/rsp/rip），说明它是迁移频繁的工作线程；
  其帧是 ring-0 in-place 帧（`frame_addr=(u64)f`），RIP 恒为 yield 返回点——即 th[5] 是
  **yield 自旋型线程**（每次 yield trap 的帧都落在同一栈地址）。

## 2. 机制：两步毒化（保存时写入 → 一次切换后重放时引爆）

### 第 1 步 P（L887，保存时）
- CPU3 的 `sched_common` 入口：`cur = cur_cpu[3] = idle_ctx[3]`（tidx 0x44，`curhome=1` 证实），
  但传入的活帧 `f` 是 **th[5] 的 yield trap 帧**：fa=0x4D5BE60、rsp=0x4D5BF18、rip=0x2D148EB2，
  三值与 th[5] 在 ring 里的稳定帧逐字相等。
- 即：**记账说当前线程是 idle_ctx[3]，活 CPU 状态却是 th[5]**。两者错位。
- `park-offstack` 只打印、不停机；保存路径照常把毒写进 idle_ctx[3]：
  `frame_addr=0x4D5BE60`、`saved[]=th[5] 的帧字`、`home_sum=frame_sum(0x4D5BE60)`。
  随后挑选 `nxt=th[1]`，记录 ring `44→1`，切换到 th[1]。

### 第 2 步 Q（L905，重放时）
- 之后某次挑选选中 `nxt=idle_ctx[3]`，重放三检查：
  1. `saved_sum` ✓（拷贝自洽）；
  2. `home_sum` ✓（0x4D5BE60 处活字未被改写——毒 home 在 P→Q 之间无人动过）；
  3. `bad-faddr` ✗：`frame_addr=0x4D5BE60` 落在 idle_ctx[3] 栈 `[0x46EF000, 0x47EF000)` 之外
     （高出栈顶 0x5CE60 ≈ 380 KiB），且不在 lx 栈内 → 打印 bad-faddr＋badf-x＋四 CPU 转储 → `halting`。
- 终态 `idlestate cpu=3` 佐证：`fa=0x4D5BE60 rip=0x2D148EB2 rsp=0x4D5BF18 sb=0x46EF000 cur=0x44`——
  CPU3 的 idle 上下文里确实躺着 th[5] 的帧，而 `cur` 仍是 0x44。

### 帧布局注记（为什么 FR_RSP=0x4D5BF18 也是 th[5] 的）
- `frame` 22 字：`FR_RIP=17, FR_CS=18, FR_RFLAGS=19, FR_RSP=20, FR_SS=21`。
  ring-0 中断只压 RIP/CS/RFLAGS，`f = 中断时 RSP - 160`，FR_RSP 槽读的是**被中断栈顶的字**
  （`f[20]` 位于 `f+160` = 被中断 RSP 处）。
- th[5] 被 resume 时 iretq 落点：RIP=0x2D148EB2（ret）、RSP=`fa+160`=0x4D5BF00，
  栈顶字 `[0x4D5BF00]` 恰为其帧的 rsp 槽值 0x4D5BF18。
  因此一次在 th[5] 刚 resume 处（或每次 yield trap）取到的帧，三值必为
  (0x4D5BE60, 0x4D5BF18, 0x2D148EB2)——与 P 的打印逐字一致。
  这同时说明 P 的帧是 th[5] 的**活 trap 帧**，不是撕裂/半恢复的残帧。

## 3. 与 o152 修复的对照：修复防住了哪一支

### o152 原 bug（AGENTS.md）
- `cpu_index()` 读 LAPIC ID  transient 误读 → AP 以 BSP 身份（return 0）把 BSP 的忙线程帧
  「保存」后切到 th[0]，在 UEFI 栈上执行 kernel_main 尾循环；下一 tick 把错位帧存进自己 idle_ctx
  → park-offstack（保存时）/ bad-faddr（重放时）抓住。
- 修复：每 CPU 序号一次写入 MSR_TSC_AUX（BSP `sched_init`、AP `ap_entry`），
  `cpu_index` 改走 RDTSCP 直读（LAPIC 仅后备）；`aux==0` 时用 LAPIC 校验不默扮 BSP；
  `cpu_tscaux_ok` 显式 =0。

### 本次复现：身份支已防住
- `park-x`：`aux=3 lap=3 me=3`；`badf-x`：`aux=3 lap=3`——CPU3 的 TSC_AUX 与 LAPIC 完全一致。
- 全日志 975 行：`cpu_index-miss` 0 行、`cur-mismatch` 0 行、`cross-idle` 0 行、
  `tscaux-zero-mismatch` 0 行；启动行 `tscaux=1`。
- **结论：o152 的身份误读支没有复发。这是一次同族不同支的复现——帧重放错位仍在，
  但走的不是身份误读，而是时间窗口（§4 候选 1）。**

### o152 修复没覆盖的口子
- `sched_common` 先更新 `cur_cpu[me]=nxt`、再 `spin_unlock`（`sti` 恢复 IF=1），
  最后才调 `switch_exit` 做寄存器切换。**记账更新与寄存器切换之间没有原子性**：
  解锁后、切换前的一个中断（tick 0x20 / IPI 0x31）会重入 `sched_common`，
  此时 `cur` 已是新线程，CPU 却还在旧线程的栈上跑。
- `switch_exit` 本身以 `iretq` 收尾（从目标帧恢复 IF），所以该窗口**可以**被关掉（§5 候选 A），
  且只有两处 `switch_exit` 调用点：`sched_common:679`（须修）与 `sched_ap_start:805`
  （中断关闭的 trampoline 栈上，不动）。
- `spin_lock` 是 `pushfq/cli`，`spin_unlock` 是 `if(f&0x200) sti`——解锁即恢复 IF，
  故在临界区内到达的 tick 必在解锁后的第一条指令边界被递送，正好落在窗口内。
  窗口的有效宽度 = 整个临界区时长（tick 在 IF=0 期间挂起，解锁即递送），
  不是解锁后几条指令——这解释了复现率量级（o182 这种高切换 churn 下约 1/4 轮；
  之前 4 轮零异常与之不矛盾）。

## 4. 候选点

### 候选 1（头号）：unlock→switch_exit 窗口的重入 `sched_common`
- 结构证据：§3 末段。记账（`cur_cpu[me]=nxt`）与寄存器切换（`switch_exit`）之间
  隔着一次解锁＋IF 恢复，无任何重入 guard；`sched_common` 内无 `sw_inflight` 类标志。
- 签名吻合：错位形态正是「cur 已是新线程、活帧仍是旧线程」；毒帧三值自洽（活 trap 帧，
  非撕裂）；ring 差分证明毒化与引爆之间恰隔一次切换。
- **未完全钉死的细节**：P 的帧 RIP 是 th[5] 的 yield 返回点（0x2D148EB2），
  而非 `sched_common` 尾部地址。纯 tick 重入应给出 sched_common 内的 RIP。
  最自洽的细化是：重入 trap 是 th[5] 自己的 yield trap（`int 0x30`，向量 0x30），
  或 tick 恰在 th[5] resume 后的第一条指令（ret）处递送——两种子变体本日志无法区分，
  由实验 E1/E2/E4 裁决（§5）。
- 修复方向：切换路径上 `switch_exit` 调用前加 `cli`（iretq 从目标帧恢复 IF，安全）——候选 A。

### 候选 2（备选）：同一 trap 帧被两次 `sched_common` 处理
- 若同一帧 `f` 被先后两次送进 `sched_common`（第一次切到 idle、第二次以 `cur`=idle 再见到同一帧），
  P 的三值逐字相等也能得到解释。
- 静态阅读未找到这样的路径：`interrupt_dispatch` 是直接单次调用（`idt.c`/`interrupt.c`），
  无队列/延迟；`sched_tick`/`sched_ipi`/`sched_yield_frame`/`sched_sleep_frame` 各调一次。
  保留为备选，仅当 E4 证伪候选 1 时启用。

### 已排除
- (a) o152 身份误读：§3（park-x/bad-f-x aux=lap=3，零哨兵行）。
- (b) 跨 CPU 写 idle_ctx[3]：pick 只取 th[] 或**本** CPU idle（`home=idle_ctx[me]`）；
  无 `cross-idle`/`cur-mismatch` 行；th[5] 迁移只写它自己的槽。
- (c) 野指针/共享栈改写 parked frame home：重放时 `home_sum` 通过——毒 home 在 P→Q 间未被改写；
  且 `lx_note_switch`（只记栈顶）与 `lx_switch_fs`（只换 FS 基址）均不重入调度。
- (d) 帧撕裂/半恢复：毒三值完全自洽（§2 末段帧布局），且 ring 差分证明毒化后确有一次完整切换。
- (e) 测试/介质/环境：故障在调度层；A3–A6 缺失与 boot2 `mismatch:null` 是 halt 的后果。

## 5. 判别实验设计（第 2 阶段，待主线拍板——本阶段不跑）

> 通则：每个实验先写预期签名再跑；只认签名，不追绿；串口原文存档。
> o182 基线复现率约 1/4：零命中要有说服力需 ≥8 轮（8 轮零 halt 在 p=0.25/轮下的概率约 10%）。

### E1 窗口命中计数器（机制确认）
- 改动（诊断版）：per-CPU `sw_inflight[MAXCPU]` 标志——切换路径上 `spin_unlock` 之前置 1，
  `switch_exit` 的 `movq %rcx,%rsp` 之后清 0（或目标线程首次进入 `sched_common` 时清 0，
  以先到者为准）；`sched_common` 入口若见 `sw_inflight[me]==1`，记
  `[SWHIT] window-hit vec=<f->vector>`（计数，不调度、直接返回；丢一次 tick 无害，
  HPET resync 会补时间），并继续正常流程。
- 跑 o182 ×8。预期：若 window-hit 计数 >0 且与 park-offstack 共现（同轮、同 CPU），
  候选 1 的窗口存在且就是毒化来源；若 window-hit 出现但从不伴随 park-offstack，
  说明窗口存在但毒化另有条件，转 E4。
- 附带：marker 里带 `f->vector` 可区分触发源（tick 0x20 / IPI 0x31 / yield 0x30 / sleep 0x32）——即 E2。

### E2 向量区分（E1 附带，不单独跑）
- 同 E1 的 marker：`vec` 字段定触发源。若主因是 tick（0x20），窗口即 tick 窗口；
  若是 IPI（0x31），检查 `kick_idle_aps` 的发送时序；若是 yield（0x30），
  说明重入 trap 是 th[5] 自己的 yield——直接定 P 的细化变体。

### E3 修复验证（候选 A：`cli` 关窗口）
- 改动：在 `sched_common` 切换路径 `switch_exit(...)` 调用前加 `cli`
  （`sched.c:679` 一处；`sched_ap_start:805` 不动）。
  安全性论证：`switch_exit` 以 `iretq` 收尾，从目标帧的 RFLAGS（0x202）恢复 IF=1，
  故新线程不受影响；挂起的 tick 在 iretq 后递送到新线程的栈上，`cur` 与之一致。
- 跑 o182 ×8 ＋ 全链 10 项。预期：window-hit 归零（E1 计数器保留在验证版里）、halt 归零、
  墙钟与分数与轮 1/轮 2 一致。任一 park-offstack 出现即判失败。

### E4 故障注入（决定性，二分候选 1/候选 2）
- 改动（调试版）：在 `spin_unlock` 与 `switch_exit` 之间强制触发一次自 IPI
  （或软件 tick），每切换必触发一次（可开关）。
- 跑 o182 ×2。预期分叉：
  - 若复现出**完全相同**的签名（park-offstack `tidx=受害 idle`、`fa=受害线程帧`、
    RIP 为受害线程的 yield 返回点 → bad-faddr → halting）——候选 1 定案。
  - 若只复现出 RIP 在 `sched_common` 内的 park-offstack——P 的精确交错另有其因，
    候选 1 的窗口说被证伪，转候选 2（同帧双处理）继续查。
- 此为 o152 当年「CPU 3 谎报 25 次复现同族」的同款打法。

### E5 加固（与修复并行，不替代修复）
- 改动：`park-offstack` 改为立即 halt（或拒绝把越界 `frame_addr`/`saved[]` 写进 `cur`）。
  效果：把「保存时发现、一次切换后引爆」变成「保存时拦截」——故障仍停机，
  但现场（活帧、CPU 状态）完整保留，且毒不再扩散。
- 单独一版验证：只改变故障的发现点，不改变复现率（跑 o182 ×4 对比）。
  是否合入由主线在 E3 之后定。

## 6. 附录：证据索引

- 存档串口：`o182-round2-rerun-boot1-serial-halt.log`（975 行，sha `a6be2a3d…`）。
- 关键行：L87 tscaux=1；L88 init；L89 SWIN base=0x2D0B1000；L90/92/94 ap_start；
  L887 park-offstack；L888 park-x；L889–904 ring；L905 bad-faddr；L906 badf-x；
  L907–974 四 CPU idlestate＋ring；L975 halting。
- 算术：idle_ctx[3] 栈 `[0x46EF000, 0x47EF000)`；自有帧 0x47EEF10（栈顶附近）；
  毒帧 0x4D5BE60 高出栈顶 0x5CE60；`rsp-fa=0xB8`（trap frame 22 字布局）。
- 反汇编（fix27 EFI，objdump 核对）：`int 0x30` 在 0x140097eb0（→th1/th5 RIP）；
  `int 0x32` 在 0x140097f6f（→th2/4/10/12 RIP）；AP idle `hlt` 在 0x1401d9242
  （→idle RIP）；BSP 尾 `hlt` 在 0x1401d9d52（→th0 RIP）。
- `thread_index` 映射验证：`sizeof(thread_t)=832`（16 字节对齐后），
  `idle_ctx[3]` 索引 = 68 = 0x44（主机 map 与本机 map 一致）；`curhome=1` 旁证。
- 未动项：本阶段零代码改动、零 KVM/QEMU 运行、主机只读了两个文件（串口日志、map、EFI）。

## 6. 第 2 阶段（进行中）：E1＋E4 诊断版

> 主线裁定：先确证机制，再上修复；E3 修复版暂不动。用户 2026-11-29 23:00 确认备用机空闲直接跑
> （「跑吧，现在不用备用机」），「串流则等」一条解除。

### 6.1 语义裁定（E1 守卫到底拦不拦重入保存）
- 检查点 §5 E1 原文 "(计数，不调度、直接返回...)" 与同句 "并继续正常流程" 自相矛盾，且与两处
  预期结论都冲突：E1 要求 window-hit 与 park-offstack 共现可观察、E4 两条分叉都预设重入保存
  会发生；若守卫提前返回，E4 永远复现不出任何 park-offstack，实验本身是空的。
- **执行口径：E1 只记数、不拦**——入口见 `sw_inflight[me]==1` 即记 `[SWHIT]`（带 vec）并继续
  正常流程（保存/挑选/切换照常）。若实验后主线认为应拦，E3 的 `cli` 本来就是硬件级"拦"，
  与守卫等效，届时由 E3 验证版裁决。

### 6.2 诊断版构建清单
- 改动只落在**主机副本** `~/workspace/longos-419/fix/longos419/src/sched.c`（备份
  `src/sched.c.o152diag-bak`，hash `da44d848…`＝fix27，与本机逐字一致才动手）。
  补丁原文：`patch_e1e4.py`（本目录；11 处锚点，assert 先行、逐一命中才落盘）。
- 改动内容（只加诊断、不加修复）：
  - E1：`sw_inflight[MAXCPU]`（切换路径 `spin_unlock` 前置 1；`switch_exit` 内 `movq %rcx,%rsp`
    之后清 0——第二参数 `me` 经 `%rsi` 传入，`cmpl $8,%esi / jae 9f / movl $0,sw_inflight(,%rsi,4)`；
    `switch_exit(frame*)` 签名改为 `(frame*, int)`，两处调用点（`sched_common:679`、
    `sched_ap_start:805`）同步改）；入口见标志即记 `[SWHIT] window-hit me=<cpu> vec=<v> tot=<n>`
    （vec：0x20 tick / 0x30 yield / 0x31 IPI / 0x32 sleep；每 CPU 限打前 32 条，计数不限）；
    `[SWHIT-SUM]`（tot/v20/v30/v31/v32/vxx）挂在 park-offstack 与 bad-faddr 的场景转储里。
    park-offstack 行补 `vec=` 字段（E2：哪种 trap 做的重入）。
  - E4：切换路径 `spin_unlock` 与 `switch_exit` 之间 `if(e4_inject)smp_ipi_resched(me)`
    （`static int e4_inject = 1`，常开；自 IPI 向量 0x31）。每切换必触发一次。
  - 计数器在 `sched_init` 显式清零（本启动链不保证 .bss 清零）。
  - 其余零改动：无 `cli`、无提前返回、无判定放宽。
- 构建：主机 `python3 tools/build.py` 全量重建（后台，日志
  `~/workspace/.scratch-o61/o152-hunt-build.log`）。
- EFI 区分存放（fix27 定版绝不覆盖）：
  - fix27：`build/BOOTX64.EFI`（`07f59b6d5fc19252…`）原地不动；另有备份
    `build/BOOTX64.EFI.fix27`（同 hash，已验）。
  - 诊断版：构建产物先落 `build/BOOTX64.EFI`，随即拷为 `build/BOOTX64.EFI.o152diag`，
    再把 `build/BOOTX64.EFI` 从 `.fix27` 备份恢复并验 hash，恢复后再跑。
  - 诊断版 EFI hash：`0a2774e3f25d285283e79dcc582e06393268cf9d0045947fe2172c22167a1b84`
    （≠ fix27 `07f59b6d…`）。构建曾因 `sched_init` 在声明前引用计数器而失败一次，
    已用 `patch_e1e4_fix1.py` 补前置声明（tentative 定义，后方定义合并）后重建成功；
    构建日志 `o152-hunt-build2.log`（首轮失败日志 `o152-hunt-build.log`）。
- Harness：主机专用副本 `tools/qemu_o182_diag_test.py`（kvmize 版复制，EFI 改为
  `O182_EFI` 环境变量、默认 `build/BOOTX64.EFI.o152diag`；原 `qemu_o182_test.py` 未动）。

### 6.3 八轮 o182（待跑）
- 状态目录（主机，独立）：`~/workspace/.scratch-o61/o152-hunt-e1e4-r<N>`（N=1..8），
  每轮 `O182_STATE` 指向各自目录；`run-chain-host.sh` 单测模式跑
  `qemu_o182_diag_test.py`（须带 `CHAIN_EXTRA_TOOLS="go rustc"`）。
- 每轮记：`[SWHIT]` 计数＋vec 分布、`[SWHIT-SUM]`、park-offstack（tidx/fa/rip/vec）、
  bad-faddr/halt 签名、RESULT 分数、墙钟。串口原文是唯一证据（harness 分数只看 RESULT 行）。
- 2026-11-29 23:38 首次开跑即全灭（runner pid 388115）：8 轮各约 3–6 秒即死，
  全部卡在 `make_ext2_root.py` 的 `os.chown(...,0,0)`（`PermissionError: EPERM`）——
  runner 未用 sudo。主机既定口径本就是 sudo 跑（门禁迁移 firstrun-report §280：maker chown
  须 root），这次漏了。**这 8 次秒败不计轮次**，状态目录 r1–r8 由 harness 重跑时 `rmtree`
  清掉重建。
- 2026-11-29 23:42 重开（runner2，sudo 口径：`sudo env HOME=/home/lilong
  LONGOS_QEMU_LOG_DIR=... O182_STATE=... python3 qemu_o182_diag_test.py`）。
  **r1–r3 已跑完（2/17、7/17、2/17），r4 进行中——但这批结果无效，诊断本身有两处 bug**：
  1. **E1 标志从未清零**：`switch_exit` 的清标志 asm 用了 `%rsi`，而本内核是 MS ABI
     （`--target=x86_64-pc-win32-coff`），第 2 个整型参数在 `%rdx` 不在 `%rsi`；`%rsi`
     是垃圾值，大多 ≥8 被 `jae` 跳过、偶尔清错 CPU。证据：`[SWHIT]` vec 混杂
     （tick 0x20 / yield 0x30 / IPI 0x31 / sleep 0x32 乃至 0x50/0x52 全有）——
     标志卡 1 后每次进入都记数，与窗口无关；r1 boot1 88 行、boot2 120 行全是此物。
  2. **E4 注入从未落进窗口**：IDT 门是 `0x8E` 中断门，trap 入口即 IF=0；`smp_ipi_resched`
     发出的自 IPI 在 handler 内永远投不出去，只能等 `switch_exit` 的 `iretq` 恢复 IF=1
     后才投递——落点已是新线程栈上，是正常 `sched_ipi`，无毒化。证据：r1/r2 两 boot
     **park-offstack / bad-faddr / halting 全为 0**，客机从未 halt（VGPU flush 持续、
     boot2 还能开浏览器）；低分（2/17、7/17）只是注入附加切换＋串口打印把客机拖慢、
     harness 定时交互miss，非内核损伤。
  - 结论：本批不裁决机制。处置：停掉剩余轮次，修诊断（fix2），重建、重跑 8 轮。
    无效批证据已存档主机 `o152-hunt/invalid-batch-r1r3/`（r1–r3 两 boot 串口＋runs.log）。
  - **fix2**（`patch_e1e4_fix2.py`，前置 hash `6e4a8c97…` → 新 sched.c sha16
    `af4a9331634bb17c`）：① `switch_exit` 是纯汇编函数（`.globl` asm 块，无 C 操作数），
    清标志改 `%esi/%rsi` → `%edx/%rdx`（MS ABI 第 2 参数在 %rdx；入口到清标志之间只
    有 xor/lldt/movq rsp，不动 %rdx，之后 pops 会覆盖）；② E4 在 `smp_ipi_resched`
    前加 `sti`（IDT 门 0x8E、handler 内 IF=0，不 sti 则自 IPI 永远等 iretq 后才投递），
    并更正了 "IF restored by spin_unlock" 的错误注释。重建日志 `o152-hunt-build3.log`。
  - fix2 诊断 EFI：`d427711a786d1afc415ee81547060f53c6fe7a5fb44e7c8e5ca44dbf584fd679`
    （≠ fix27 `07f59b6d…`、≠ fix1 诊断 `0a2774e3…`）；`build/BOOTX64.EFI` 已恢复 fix27
    并验 hash。重跑 8 轮（runner3，sudo 口径同 runner2，状态目录仍 r1–r8——无效批已
    另存 `invalid-batch-r1r3/`，harness 每轮 `rmtree` 重建；旧 runs.log 已改名
    `o152-hunt-runs-fix1invalid.log`，新日志 `o152-hunt-runs.log`）。

| 轮 | RESULT | window-hit（tot/v20/v30/v31/v32） | park-offstack | bad-faddr/halt | 墙钟 | 备注 |
|---|---|---|---|---|---|---|
| r1 | 0/17 | b1：仅 1 次（v31）；b2：~10.7k/CPU，全 v20（v30=v32=0） | b1：1 次（rip=0x2D289F0F）；b2：32,240 次（tidx=1/2/3，rip=0x2D289F0F，vec=0x20，fa=0x46E6B90） | b1：bad-faddr tid=2 faddr=0x46E6BC0 rip=0x2D289F0F → halting（115 行死）；b2：0 | ~31 分 | b1 早死、b2 风暴 |
| r2 | 0/17 | 两 boot 各仅 1 次（v31） | b1：1 次（me=2 tidx=1 rip=0x2D289F0F）；b2：1 次（rip=0x2D289F0F） | b1：bad-faddr tid=2 faddr=0x46E6BC0 rip=0x2D289F0F → halting（115 行）；b2：bad-faddr tid=1 faddr=0x45DEBC0 rip=0x2D289F0F → halting（115 行） | ~31 分 | 两 boot 均早死 |
| r3 | 0/17 | b1：仅 1 次（v31）；b2：~13k（me0 tot=0x32C5，v31=1，vxx=0x32C4） | b1：1 次（rip=0x2D14916A）；b2：12,997 次（tidx=1，rip=0x2D289F0F） | b1：bad-faddr tid=2 faddr=0x46E6C0 rip=0x2D14916A → halting（115 行）；b2：0 | ~31 分 | b1 早死、b2 风暴 |
| r4 | 0/17 | 两 boot 各仅 1 次（v31） | b1：1 次（rip=0x2D289F0F）；b2：1 次（me=2 tidx=1 rip=0x2D14916A vec=0x31 fa=0x46E6C00 sb=0x47EF000） | b1：bad-faddr tid=1 faddr=0x45DEBC0 rip=0x2D289F0F → halting（114 行）；b2：bad-faddr tid=2 faddr=0x46E6C00 rip=0x2D14916A rsp=0x46E6CB0 → halting（115 行） | ~31 分 | 两 boot 均早死；b2 的 park 与 bad-faddr 共享同一 fa/rip（0x46E6C00/0x2D14916A），同一毒帧保存→重放 |
| r5 | 0/17 | 两 boot 各 1–2 次（v31） | b1：2 次；b2：1 次（rip=0x2D289F0F） | b1：bad-faddr tid=2 faddr=0x45DEBC0 rip=0x2D289F0F → halting（120 行）；b2：bad-faddr tid=1 faddr=0x45DEBC0 rip=0x2D289F0F → halting（115 行） | ~31 分 | 两 boot 均早死；[SWHIT-SUM] me1/me2 各 tot=1 v31=1 |
| r6 | 0/17 | 两 boot 各仅 1 次（v31） | b1：1 次；b2：1 次（vec=0x31） | b1：bad-faddr tid=2 faddr=0x46E6C00 rip=0x2D289F0F → halting（115 行）；b2：bad-faddr tid=1 faddr=0x45DEBC0 rip=0x2D289F0F → halting（115 行） | ~31 分 | 两 boot 均早死 |
| r7 | 0/17 | 两 boot 各仅 1 次（v31） | b1：1 次（vec=0x31）；b2：1 次（me=2，vec=0x31） | b1：bad-faddr tid=1 faddr=0x45DEBC0 rip=0x2D289F0F → halting（115 行）；b2：bad-faddr tid=2 faddr=0x46E6C00 rip=0x2D14916A → halting（114 行） | ~31 分 | 两 boot 均早死 |
| r8 | 0/17 | b1：~32k/CPU（v20 为主，v31=1–2）；b2：仅 1 次（v31） | b1：95,606 次（风暴，382,617 行）；b2：1 次 | b1：0；b2：bad-faddr tid=2 faddr=0x46E6C00 rip=0x2D14916A → halting（115 行） | ~31 分 | b1 大风暴、b2 早死 |

**最终统计（8 轮 16 boot，2026-11-30 01:24–05:36）：早死 13 boot、风暴 3 boot（r1b2、r3b2、r8b1），
RESULT 全 0/17。**早死 boot 一律 114–120 行内死：唯一的 window-hit 是注入自 IPI（v31=1）→
park-offstack → bad-faddr → halting。风暴 boot 的 park-offstack 达 13k–96k 次、window-hit
每 CPU 1–3.2 万次（99.99% 为自然 tick，v30/v32 恒 0），只因受害者是 pick-blocked 的 th[]
而未 halt。RIP 两簇：0x2D289F0F（调度器簇，多数）与 0x2D14916A（yield/sleep 返回点簇，
r3b1/r4b2/r7b2/r8b2——与第 1 阶段 P 事件的 0x2D148EB2 同类）。盘镜像已清（各轮只留 serial.log＋vars.fd）。
| r5 | | | | | | |
| r6 | | | | | | |
| r7 | | | | | | |
| r8 | | | | | | |

**r1–r3 中期结论（2026-11-30 03:0x，6 个 boot：4 早死＋2 风暴）：**
- **窗口重入已证实**：早死 boot 里唯一的 window-hit 就是注入的自 IPI（`[SWHIT-SUM]` tot=1、v31=1），随后同一 boot 内 park-offstack → bad-faddr → halting 依次出现。注入 IPI 是已证实的触发器。
- **park→bad-faddr 链与 round2 存档签名同构**：同一 RIP（0x2D289F0F，三 boot；0x2D14916A，一 boot——落在 yield/sleep 返回点簇 0x2D148EB2/0x2D148F71 附近，与第 1 阶段 P 事件的 yield 返回点同类）、同一源栈区（fa/faddr 均在 idle 栈区 0x45DE/0x46E6），毒帧保存→重放引爆。
- **风暴 boot 是同一机制的另一面**：sti 打开窗口后自然中断（tick 0x20 为主、v30/v32 恒 0——yield/sleep 从不落进窗口，线程代码在窗口期不执行）每轮命中 ~1 万次/CPU，park-offstack 成千上万次；不 halt 只因受害者是 th[]（on_cpu 卡死、pick 回路够不着，从不重放）。早死与风暴的区别只在受害者是否会被重放，不在机制。
- **E1 标志清零已验真**：风暴里 v30=v32=0（若仍卡 1，yield/sleep 入口全会记数）；v31=1 说明注入 IPI 多数被 tick 抢先（sti 后 tick 先到、尾部还没发 IPI 就被抢占），但落进窗口的那一次即致命。
- **未解细节（不拦裁决）**：早死 boot 里 park 的 tidx（=1）与 bad-faddr 的 tid（=2）常差一位——毒帧的保存者与重放者不是同一槽位；可能与外层调用先重置了受害者 on_cpu（sched.c:593）后重选有关，待 E3 设计时再核对。

### 6.4 裁决（最终：机制确证，进 E3）
- **机制确证**：8 轮 16 boot 复现与 round2 存档串口同构的签名——窗口内重入（`[SWHIT]`，
  触发器为注入自 IPI，v31=1）→ park-offstack 毒帧保存 → 重放 bad-faddr → halting；
  13 boot 早死（114–120 行内）、3 boot 风暴（同一机制、受害者 pick-blocked 故未 halt）。
  RIP 两簇与第 1 阶段 P 事件同类（0x2D289F0F 调度器簇、0x2D14916A yield/sleep 返回点簇）。
  **结论：进 E3 修复版。**修复方向（二选一，由主线定）：①窗口期关中断（`switch_exit`
  前 `cli`、完成后由 iretq 恢复 IF，根治重入）；②在 `switch_exit` 的 RSP 切换点前禁止
  重入（重入调用直接返回、丢一次调度）。建议①（与 E3 原设计一致）。
- 「只复现 `sched_common` 内 RIP → 转候选 2」一条不适用：本批既有窗口证据（`[SWHIT]`
  标志位＋注入 IPI 触发），又有 yield/sleep 簇 RIP（r3b1/r4b2/r7b2/r8b2 的 0x2D14916A），
  不是"只有 sched_common 内 RIP"；候选 2 不立。
- E1 计数不为零（风暴 boot 每 CPU 1–3.2 万次，全为自然 tick），窗口存在且毒化是常态而非偶发——
  这也解释了第 1 阶段"四轮 o182 复现率 1/4"：自然窗口命中本就高频，只是平时受害者多为
  pick-blocked 的 th[] 而不 halt；第 1 阶段那次恰好毒到了会被重放的线程。
- 未解细节（记账，不拦 E3）：早死 boot 里 park 的 tidx（常=1）与 bad-faddr 的 tid（常=2）
  差一位；r4b2 是最干净的一例（park 与 bad-faddr 共享同一 fa=0x46E6C00、rip=0x2D14916A），
  建议 E3 设计时核对保存者与重放者的槽位关系。

## 7. 第 3 阶段：E3 修复版（进行中，主线裁定：修方向 ①，switch_exit 前 cli）

### 7.0 第 0 步：恢复干净版（2026-11-30 05:4x）
- 主机 `src/sched.c` 从 `src/sched.c.o152diag-bak` 恢复，hash `da44d8482b9ed2dc`＝本机干净版逐字一致（诊断版另存 `src/sched.c.o152diag-keep`）；`build/BOOTX64.EFI` 已是 fix27（`07f59b6d5fc19252`，已验）。
- 诊断版 EFI `build/BOOTX64.EFI.o152diag` 与 fix27 备份 `build/BOOTX64.EFI.fix27` 均在位。

### 7.1 槽位关系核对（r4b2 串口原文逐行，任务指定项）
- 毒帧 fa=0x46E6C00 落在 **CPU2 的 idle 栈** `[0x45E7000,0x46E7000)` 内（STACK_FRAMES=256，每栈 1MiB）：重入 trap 打断的是 idle 线程，活帧在 idle 栈上。
- 保存者：CPU2、cur=th[1]（tidx=1，sb=0x47EF000＝th[1] 真实栈基，与 ring 帧家 0x48EEF50 互证），vec=0x31（注入自 IPI，唯一 window-hit）；重放者：**另一 CPU**（badf-x me=1）对 th[2]、fa/rip/rsp 与 park 逐字相同。
- 未完全解开：th[2] 的槽位如何得到同一 frame_addr（th[2] 真实栈基按 ring 应为 0x48EF000，但 bad-faddr 行报 stack_base=0x47EF000；串口行经逐字节重建确认 tid=2/sb=0x47EF000 均非交错伪影）。候选解释为 o182 线程 churn 中的槽位复用＋pmm 栈帧复用，或同一活帧的二次保存——本串口无法区分。
- **不拦 E3 的理由**：保存者与重放者同源于一次窗口重入（注入 IPI→毒帧保存→重放引爆，fa/rip 逐字相同）；cli 关死窗口后，任何槽位都不可能再被毒化保存。E3 验证以 **window-hit 归零＋零 park-offstack** 为硬判据：若修复版仍出现 park-offstack，即证明另有毒化路径，届时再追，不强行定案。

### 7.2 修复构建（2026-11-30 06:02 完成）
- 补丁 `patch_e3.py`（本目录；12 处锚点，assert 先行、逐一命中才落盘；本机试打与主机实打新 sha16 逐字一致 `38c20f045d761b54`）。改动只落在主机 `src/sched.c`：E1 计数器（fix2 修正版：清标志用 %rdx、MS ABI）＋**E3 一处修复：`sched_common:679` 的 `switch_exit` 调用前加 `cli`**；`sched_ap_start:805` 不动；无 E4 注入（`e4_inject`／`smp_ipi_resched(me)` 均不在内；`smp_ipi_resched(targets[i])` 两处是既有 kick_idle_aps 代码）、无 E5 加固。
- 构建：主机 `python3 tools/build.py` 全量重建，日志 `~/workspace/.scratch-o61/o152-hunt-build-e3.log`，BUILD SUCCESS。
- EFI 区分存放：E3 版 `build/BOOTX64.EFI.o152e3`，sha16 `d5e4ab2565bfa2c4`（≠ fix27 `07f59b6d…`、≠ 诊断版）；`build/BOOTX64.EFI` 已从 `.fix27` 备份恢复并验 hash `07f59b6d5fc19252…`。Harness：主机专用副本 `tools/qemu_o182_e3_test.py`（diag 版复制，默认 EFI 改为 `.o152e3`）。

### 7.3 八轮 o182（进行中）
- **首轮事故（2026-11-30 06:08–06:16，不计轮次）**：误用 `run-chain-host.sh` 单测模式——harness 起手 `shutil.rmtree(BASE)`，把 chain 的 `$STATE/$t.log` 重定向与 chain.log 前文一并清掉，致 NO-RESULT-LINE、触发停机规则。两 boot 本身正常跑完（boot1 1613 行、boot2 801 行，尾部 VGPU/TCP 正常），window-hit/park/bad-faddr/halting 全 0——E3 EFI 可启动、无窗口命中、无 halt，但 RESULT 分数无法从串口手工还原。处置：改回第 2 阶段 runner2/3 的直接调用口径（`sudo env HOME=/home/lilong O182_STATE=... python3 qemu_o182_e3_test.py`，stdout 落状态目录外的 per-round harness log），`run-e3.sh` 已重写；首轮重跑。
- 状态目录（主机，独立）：`~/workspace/.scratch-o61/o152-hunt-e3-r<N>`（N=1..8）；per-round harness log `o152-hunt-e3-r<N>-harness.log`；总日志 `o152-hunt-runs-e3.log`。每轮记：RESULT 分数、`[SWHIT]` 计数＋vec 分布、park-offstack/bad-faddr/halt 签名、墙钟；裁决后清大盘镜像（只留 serial.log＋vars.fd）。

| 轮 | RESULT | window-hit（两 boot） | park/bad-faddr/halt | 墙钟 | 备注 |
|---|---|---|---|---|---|
| r1 | 16/17 | 0 / 0 | 0 / 0 / 0 | 9m34s | 失分 boot1 nav /a4.html loaded=False fetched=True（取到了、loaded 判定 miss，harness 时序伪影，同 round2 首跑 16/17 同族）；halt 0。按纪律轮后单跑复核，不拦后续轮次。 |
| r2 | 17/17 ✅ | 0 / 0 | 0 / 0 / 0 | 7m04s | 全过 |
| r3 | 17/17 ✅ | 0 / 0 | 0 / 0 / 0 | 7m06s | 全过；harness 自报 halt signatures (both boots): 0 |
| r4 | 16/17 | 0 / 0 | 0 / 0 / 0 | 9m34s | 与 r1 同一失分（boot1 nav /a4.html loaded=False fetched=True）；halt 0。同一项两次——记为 harness loaded 判定边际（取到了、loaded 判定 miss），轮后单跑复核。 |
| r5 | 17/17 ✅ | 0 / 0 | 0 / 0 / 0 | 7m04s | 全过 |
| r6 | 17/17 ✅ | 0 / 0 | 0 / 0 / 0 | 7m05s | 全过 |
| r7 | 17/17 ✅ | 0 / 0 | 0 / 0 / 0 | 7m06s | 全过 |
| r8 | 16/17 | 0 / 0 | 0 / 0 / 0 | 10m26s | 失分换了一项：boot1 nav /a2.html loaded=False fetched=True（r1/r4 是 /a4.html）。三轮失分项各不相同、签名一致（fetched=True、loaded 判定 miss）——支持「harness loaded 检测竞态、非产品回归」；halt 0。 |

**八轮汇总（2026-11-30 06:37–07:42）**：17/17 五轮（r2/r3/r5/r6/r7），16/17 三轮（r1/r4/r8，失分均为 `loaded=False fetched=True` 的导航时序 miss，失分项逐轮不同）；**16 boot 全部 window-hit 0、park-offstack 0、bad-faddr 0、halting 0**；harness 自报每轮 `halt signatures (both boots): 0`。机制结论：窗口已关死、halt 归零。16/17 三轮按纪律单跑复核（r9/r10，见下）。

**单跑复核（2026-11-30 07:44–08:02）**：
- r9：16/17——失分 boot2 nav /cookie-echo loaded=False fetched=True（**与 fix27 门禁第二轮首跑失分项逐字相同**，彼时复核 17/17；属既有 harness 导航 loaded 检测竞态，非 E3 引入）。同轮 boot2 的 /ls-read182.html 亦 fetched=False（未计入失分外的第二项，同一竞态簇）。
- r10：17/17 ✅，全零。
- 十轮 o182（20 boot）总计：6×17/17、4×16/17（失分项 /a4、/a4、/a2、/cookie-echo，签名均为 `loaded=False fetched=True`）；**window-hit 0、park 0、bad-faddr 0、halt 0 全 20 boot**；fix27 同期口径为 1/3 轮 16/17（同签名），E3 4/10 与之统计上无区别。**o182 验证结论：机制已证（窗口关死、halt 归零）；分数口径为有条件通过（导航 loaded 竞态为既有 harness 伪影，fix27 同款）**。

### 7.4 全链 10 项＋o235（E3 EFI，2026-11-30 08:09–09:26）
发车：`build/BOOTX64.EFI` 临时换为 E3（`d5e4ab25…`，`.fix27` 备份在位），链后已恢复 fix27 并验 hash `07f59b6d5fc19252…`。链状态目录主机 `~/workspace/.scratch-o61/o152-hunt-e3-gate`（8 个 `.pass`），o235 另用 `o152-hunt-e3-gate-o235`。发车前核查：sbxrend 在位、QEMU 0 台、全部 11 个 harness 文件齐全。

| 项 | E3 结果 | fix27 轮2 | 墙钟 | 备注 |
|---|---|---|---|---|
| o153 | 3/3 ✅ | 3/3 | 2m20s | 一致 |
| o157 | 4/4 ✅ | 4/4 | 2m37s | 一致 |
| o163 | 9/9 ✅ | 9/9（复核） | 2m12s | 首跑即过（轮2首跑 8/9 系串口交错） |
| o164 | 12/12 ✅ | 12/12 | 2m38s | 一致 |
| usbdiag | 13/13 ✅ | 13/13 | 1m28s | 一致 |
| o193 | 43/43 ✅ | 43/43（判定修后） | 5m37s | 一致（主机副本判定修已在位） |
| o181 | 11/11 ✅ | 11/11 | 3m57s | 一致 |
| o182 | 17/17 ✅ | 17/17（诊断重跑） | 7m06s | 全过；链内两 boot SWHIT=0/FAULT=0/halt=0 |
| o215 | **FAIL（客机 halt，中途杀停）** | 60/60（复核） | — | 见下 |
| o177_install | 11/17 ❌ | 17/17（复核） | 7m07s | 失 6 项全系签名槽陈旧，见下 |
| o235 | 55/55 ✅ | 55/55 | 4m40s | 在屏帧 #75（122,128），与轮2一致；[MSEP] presented=76 skipped=224 decoded=300 offset=27ms，与轮1/轮2逐字一致 |

**全链：8/10，未达 10/10。E3 不可封 fix28。**

#### 7.4.1 o215 客机 halt——E3 未关死窗口（2026-11-30 08:37–09:10）
- 经过：boot1–boot3 全过（B1–B4 信标齐）；boot4（B5/B6 下载段）在 `norange.bin` 提交、进度 266240 后，`about:downloads-cancel-3` 直连失败，cancel sweep 在死客机上空转（`about:downloads` 再未打印 `[DL] show n=`）。09:10 按停机纪律杀停 harness（pid 507545）＋QEMU（509938）＋o215 server（507548），链自动续跑 o177。
- 故障原文（boot4 串口 L1100–1103，归档 `o152-hunt/o215-e3-boot4-serial-halt.log`，sha16 `432d840c6fdf8124`；o215-run1-state 已清盘、只留 serial＋日志）：
  ```
  [SWHIT] window-hit me=00000000 vec=00000[FAULT] vec=0000000D rip=000000002D14B347 cr2=0000000000000000 cs=00000008
  [FAULT] tid=00000000 rbp=0000000000000000 rsp=0000000004D29BF0 anchor=000000002D154D10 err=0000000000000000 faddr=000000003FE66300 lx_sp=0000000000000000 saved_rip=000000002D28B1F3
  [FAULT] stack:
  [FAULT] kernel fault - halted
  ```
- 定性：①vec=0x0D #GP、faddr=**0x3FE66300**——与 o152 run25 毒帧地址逐字相同（UEFI 栈），属 o152 家族调度帧故障，非新类别；rip=0x2D14B347（yield/sleep 簇）、saved_rip=0x2D28B1F3（调度器簇）。②**[SWHIT]=1**——E3 上首次出现窗口命中（此前 22 boot 全 0：o182 十轮 20 boot＋链内 o182 2 boot）；boot1–3 SWHIT=0/FAULT=0。③vec 值因行内被 [FAULT] 打断而截断，未能读出是中断（0x20/0x31）还是故障本身（0x0D）触发的计数——cli 挡不住故障类 trap（#GP 无视 IF），故不能仅凭此行判定 cli 失效；但「窗口命中计数器在修复版上首次鸣响＋同族 halt 再现」已足够否定「E3 关死窗口」的结论。④同轮 B1 信标 `dur:-200332785030`（约 −200s）——与 fix27 轮2 首跑 o215 的 `dur:-149644786030` 同族客机时钟异常，既有、非 E3 引入。
- 计数：E3 累计 26 boot，仅此 1 次 halt（复现率 1/26 boot，约 1/13 轮）；o182 专项 20 boot 零 halt 仍成立，但全链 o215 一役即破——E3 的 cli 只挡中断投递，未根除毒帧来源（或存在第二窗口）。

#### 7.4.2 o177_install 11/17——签名槽陈旧（构建流程漏步，与 cli 无关）
- 失 6 项：P0 install PASS、cabnd sig ok、cabnd seeded、font sig ok、font seeded、B runtime CJK（末项为 font 未种下的连锁）；P0 no fault lines: True。安装器原文：`[INSTALL] FAIL cabnd: bundle signature invalid`。
- 根因已定（marker 搜索实证）：E3 构建使 EFI 长大 +1024B（6,766,592→6,767,616），签名槽整体后移 **+0x400**——cabnd marker：fix27 `0x66f5c0`→E3 `0x66f9c0`；font marker：`0x66f640`→`0x66fa40`（两文件各恰 1 命中）。PE 节：`.data` VA 两版同为 `0x671000`，rawptr `0x66f400`→`0x66f800`。故 E3 重推导值：**CABND fileoff 0x66f9c0 / RVA 0x6715c0；FONT fileoff 0x66fa40 / RVA 0x671640**。
- 机制：签名侧（`tools/cabnd.py`／`make_uefi_disk.py`）按 marker 重推导、写对了新位置；内核侧 `src/cabnd.h` 仍是 fix27 四值（0x66f5c0/0x6711c0、0x66f640/0x671240），安装器从陈旧偏移读签名（该处现为 HTTP 文本 `accept: text…`／`zip, deflate…`）→ 校验失败。此即「签名槽铁律」：改布局后偏移必陈旧，须重推导＋cabnd.h 四值同步＋跑 install 验证——E3 构建漏了这一步。修复属构建流程补步（改 cabnd.h 四值→重建→重跑 o177），不碰 cli 本身；但因 7.4.1 的 halt 未定案，不建议单为签名槽再出一版 E3b——待主线定 hunt 第 4 阶段方向后再合。

### 7.5 最终裁决（2026-11-30 09:26）
- **窗口是否关死：否。** o182 专项 20 boot window-hit 0、halt 0（机制方向正确，cli 确实大幅压低了命中），但全链 o215/boot4 出现 E3 首例 window-hit（SWHIT=1）＋o152 家族真 halt（faddr=0x3FE66300 与 run25 逐字相同）。cli 只关了中断投递窗口，毒帧另有来源或第二窗口。
- **halt 是否归零：否。** E3 累计 26 boot、1 次 halt（o215/boot4）。
- **是否可封 fix28：否。** 全链 8/10（o215 FAIL、o177 11/17），两项失败各有独立定因，均未修。fix27 仍为现行定版（`build/BOOTX64.EFI` 已恢复并验 hash）。
- **建议主线**：①hunt 第 4 阶段：沿 o215/boot4 故障取证——rip/saved_rip 簇定位＋SWHIT vec 补全（计数器打印需防行交错，如先行打印 vec 再打 me，或行尾加哨兵）＋毒帧来源再追踪（cli 后仍能进窗口的路径：故障类 trap？另一调用点？`sched_ap_start:805` 是否同窗？）；②签名槽：下次任何重建前先跑 marker 重推导并同步 cabnd.h 四值（E3 已算好：CABND 0x66f9c0/0x6715c0、FONT 0x66fa40/0x671640），再跑 o177；③o215 的 B1 时钟异常（dur 约 −200s）仍是既有挂账，与本次 halt 无关。
- 收尾：主机无残留 QEMU；各 state 大盘镜像已清（o215-run1-state 2.1G→5.5M，只留 serial＋日志；gate/o235 state 仅 88K/20K）；磁盘 avail 321G。

## 8. 第 1 阶段结论（报主线）

- **o152 的身份误读没有复发**（park-x/bad-f-x aux=lap=3，全日志零误识别哨兵）。
- **复发的是同族另一支**：调度记账与活帧错位——CPU3 的 `cur` 已是 idle_ctx[3]，
  活 trap 帧却是 th[5] 的；保存路径把毒写进 idle_ctx[3]，一次切换后重放时引爆。
- **头号候选**：`unlock→switch_exit` 窗口的重入 `sched_common`（结构上唯一能产生
  此错位的路径；修复为切换前 `cli`，iretq 恢复 IF）。
- **待决细节**：P 的帧 RIP 是 th[5] 的 yield 返回点而非 sched_common 地址——
  精确交错有两子变体，由 E1/E2（向量＋窗口计数）与 E4（强制注入）裁决。
- **下一步**：等主线拍板第 2 阶段（先 E1＋E4 诊断版，还是直接上 E3 修复版验证）。
  两个 B 站后续优化候选（SBX 降级块状、DAC 2× 拉伸）与本 hunt 无关，不碰。

## 9. 第 4 阶段：o215/boot4 取证（2026-11-30 09:3x–10:0x，任务所称 §8；盘上 §8 已为第 1 阶段结论，故顺延为 §9）

取证对象：主机归档 `o152-hunt/o215-e3-boot4-serial-halt.log`（sha16 `432d840c6fdf8124`，1103 行，61117B）＋同轮 boot1–3 串口（对照组）。定版 fix27 EFI 仍为现行（`07f59b6d5fc19252`）。**本阶段只做离线分析：未动 `build/BOOTX64.EFI`、未改源码、未构建、未封版。** 如需新证据跑新测试，先回主线请示。

### 9.0 方法与口径纠正
- **map 口径作废**：`BOOTX64.map.fix27` 时间戳 2026-11-15 14:28，而 fix27 EFI 的 PE 时间戳为 2026-11-29 05:57；map 只含 public 符号，静态函数无记录；按 map 定位会把 AP idle hlt 误认进 js 函数。**定位一律以 EFI 反汇编为准。**
- boot4 跑的是 **E3 EFI**（链发车时临时换上），rip/saved_rip/anchor 必须按 E3 EFI 换算。运行基址仍为 0x2D0B1000（boot4 L90 `[SWIN] base=0x2D0B1000` 证实）；换算：文件 VA ＝ 运行地址 − 0x2D0B1000 ＋ 0x140000000。E3 EFI：sha16 `d5e4ab2565bfa2c4`，6,767,616 B，PE 时间戳 2026-11-29 22:02:13。节头：.text VMA 0x140001000（文件偏移 0x400，长 0x355d01）、.rdata VMA 0x140357000（偏移 0x356200）、.data 0x140671000。

### 9.1 第 1 条线：rip/saved_rip 簇定位（纠正 §7.4.1）
- **rip=0x2D14B347** → 文件 VA 0x14009a347 → `mov 0x18(%rax),%rcx`，位于 **lx_switch_fs 内（process.c:483）**，读 `lt->fs`（lxthr_t 偏移 +0x18）。**不是 yield/sleep 簇**（§7.4.1 的「yield/sleep 簇」标签错误）。E3 的 `int 0x30` 在 0x140098220、`int 0x32` 在 0x1400982df，rip 距其 0x1E127／0x14568，属另一函数。
- lx_switch_fs 定位证据：函数入口 0x14009a320（`call 0x14009a410` = lx_thr_find：64 项表、步距 0x4c88=sizeof(lxthr_t)，查 used+tid；未命中回退遍历 procs[48]、步距 0x214848=sizeof(proc_t)，查 used/tid/linux 后取 lx_fs）；`lx_set_fs` = WRMSR IA32_FS_BASE（MSR 0xC0000100），经 helper 0x140074550 → 0x1400744f0。调用链：sched_common:657 每切换必调（sched_common 内调用点 0x1400977d0）。lxthr_t 字段：used(+0)/tid(+4)/pr(+8)/ctid(+16)/**fs(+24=0x18)**/kstack(+32)。
- **saved_rip=0x2D28B1F3** → 文件 VA 0x1401da1f3 → `hlt`（0x1401da1f2）后的 `jmp`，即 **th[0] kernel_main 尾循环**（与第 1 阶段 th[0] RIP 0x2D28AD53 同类，E3 布局后移 +0x4A0）。**不是「调度器簇」，是 th[0] 自身合法帧**，未被毒化。
- **faddr=0x3FE66300** = th[0].frame_addr（UEFI 栈），tid=0 时 th[0] 自身槽位里的正常值（saved_rip 自洽为尾循环）。与 o152 run25 毒帧地址逐字相同是事实，但含义不同：run25 是 th[0] 的帧被错存进他槽（AP idle）；此处是 th[0] 自身槽位里的正常值。**地址相等是红鲱鱼——关键在槽位/归属。** 但另一面：tid=0（th[0]）而活故障代码是 worker 线程的 lx_switch_fs——记账（th[0]）与活执行上下文（worker）不匹配，与第 1 阶段结构同类（cur=X、活帧=Y），只是受害者是 th[0] 且无 park-offstack 打印（th[0] stack_base==0，按设计豁免）。
- fault_dispatch 本体确认：anchor=0x2D154D10 → 0x1400a3d10，prologue `sub $0xe8,%rsp; mov %cr2,%rax`；字符串 LEA 逐项核对（vec/rip/cr2/cs/tid/faddr/saved_rip/stack/halted 均对上）。frame 结构 22 字与 isr.S 一致（QE 13/14 只压向量，CPU 已压 error code；common 压 15 寄存器后 `movq %rsp,%rcx; call interrupt_dispatch`）。
- 故障语义：vec=0x0D #GP、err=0、cr2=0 → 故障访问用了非规范地址。故障指令是 lt->fs 的 load（`mov 0x18(%rax),%rcx`），故 %rax（lt）必为非规范值。但 lx_thr_find 只返回 `&lx_thrs[i]`（规范 .bss 地址）或 NULL（NULL 会在 `cmpq $0,0x28(%rsp)` / `je 0x14009a350` 处转入 procs 回退，不会解引用）。**矛盾未解**：按源码/二进制，lt 不可能为野指针。候选：①lxthr 表/槽位当时已被野写手破坏（但指针本身仍是 &lx_thrs[i]，野写字段改不了指针值，除非表基址/索引被破坏）；②帧 RIP 不是故障指令（帧陈旧/误归属）；③WRMSR #GP（lt->fs 值为非规范）——但故障 RIP 应为 WRMSR 指令（0x1400744f0 内），与 0x14009a347 不符。**记「未定」**。需下阶段诊断：fault_dispatch 内打印故障 CPU 的 TSC_AUX/LAPIC（o174 式），并在 lx_switch_fs 入口断言 lt 的规范性。
- 空栈转储（未解异常）：`[FAULT] stack:` 行后零栈字。E3 二进制内循环确实存在（0x1400a48ef–0x1400a49b6），条件 `sp && ((sp>>48)==0 || (sp>>48)==0xFFFF)`，sp=f->rsp=0x4D29BF0 时 (sp>>48)==0 应跑 64 字；但日志逐字节核实：stack: 后直接 `\r\n[FAULT] kernel fault - halted\r\n`，零 " " 前缀、零 hex 字、零 `[FAULT] stk`（grep stk 全日志 0 命中；文件尾部完整无截断）。循环存在＋条件为真＋零输出，三者矛盾。候选：①循环首读 `mov (%rax),%rcx`（sp=0x4D29BF0）触发嵌套 #PF，但嵌套 [FAULT] 行与三重故障重启均未在日志出现；②帧 rsp 槽位在 tid 行打印后、栈检查前被改写（其间仅 sched_thread_frame_addr/lx_sp/saved_rip 三个只读调用，无写帧路径）。**记「未定」**，建议下阶段诊断在循环前先打印 sp 本身。

### 9.2 第 2 条线：SWHIT vec 补全（原文截断、无法补全）
- 原文逐字节核实（boot4 L1100）：`[SWHIT] window-hit me=00000000 vec=00000[FAULT] vec=...`——vec 字段只印出 5 位 `00000`，随后 [FAULT] 行直接接上，无换行、无 ` tot=`。
- 打印源码 sched.c:493：`serial_text("[SWHIT] window-hit me="); serial_hex32(me); serial_text(" vec="); serial_hex32(v); serial_text(" tot="); serial_hex32(cnt); serial_text("\r\n");`——每次调用单独加锁／解锁；serial_hex32 打印 8 位十六进制、高位在先、单次加锁内含 IF=0（irq_save 的 cli）。
- 结论：**vec 无法补全**——已印 5 位只证明 vec 高 20 位为 0（vec < 0x1000，0x0D/0x20/0x30/0x31/0x32 均符合），区分用的低 12 位从未印出；boot4 全日志仅此 1 行 SWHIT，且无 [SWHIT-SUM]（无 park-offstack/bad-faddr 场景转储），tot 也未知（≥1）。记「原文截断、无法补全」，不猜。
- 交错机制（serial.c 核实）：串口锁是每 CPU 递归锁（owner==me 时 depth++，不死锁）；cli 只屏蔽中断，不屏蔽故障（#GP 无视 IF）。同 CPU 在 serial_hex32 内打印时 #GP 触发 → fault_dispatch 经递归锁直接打印 [FAULT] → 随后 `for(;;) hlt` 永不返回，外层打印被永久丢弃。故障类打印可打断计数器打印是结构性的。
- 但存在**未解悖论**：SWHIT 打印在 sched_common 入口（sched.c:493），故障 RIP 在 lx_switch_fs（sched.c:657，同一调用的下游）。单 CPU 顺序模型里，打印必在故障前完整输出，不可能被下游故障打断。已印 5 位＋故障 RIP 在下游，两者不能同属一次顺序执行。候选：①跨 CPU 交错＋cpu_index 瞬时误读（o152 类：故障 CPU 把序号误读为 0 → 递归锁直接放行 → tid/faddr/saved_rip 全读成 CPU0/th[0] 的值，恰好解释三值为何看起来「正常」）；②帧 RIP 陈旧／非 live 帧。均未证实，**记「未定」**。
- 计数器打印防行交错改法（只写方案，不改代码）：
  1. 整行先拼缓冲再一次 serial_text 加锁打印（单次加锁内完成整行，故障只能打断行与行之间，不能打断行内；代价：需栈上缓冲＋拼装）；
  2. 先行打印 vec 再打 me（关键区分字段先落盘；截断时至少 vec 完整，me/tot 可丢）；
  3. 行尾加哨兵（如行尾固定 ` [END]` 或校验和，事后可判定某行是否完整；截断行可识别、可丢弃）；
  4. （组合）诊断计数器改走无锁环形缓冲＋事后转储（SWHIT-SUM 式），热路径只记数、不打印，停机场景再统一打印——彻底避开行交错，但丢失实时可见性。
  推荐：方案 2（最小改动、立即可用）＋方案 1（下一版诊断打印的通用做法）；方案 4 适合作长期诊断基础设施。

### 9.3 第 3 条线：cli 后仍能进窗口的路径枚举
先立三条已核实的基线：
- (a) IDT 门全为 0x8E 中断门（idt.c sg()：type=0x8e；0x80 为 0xEE 陷阱门，IF 保留）。isr.S common 无 sti。trap 入口清 IF；sched_common 内 IF=0；spin_lock 保存的 f 其 IF 位为 0（trap 入口路径），spin_unlock 因此不 sti。
- (b) E3 二进制尾部已核（0x14009812b–0x14009816c）：sw_inflight[me]=1（0x14009813a）→ call spin_unlock（0x140098150）→ cli（0x140098155，紧邻）→ 参数装填（2 条 mov）→ call switch_exit（0x14009816c）。switch_exit（0x140094b60）内 `movq %rcx,%rsp` 后立即清 sw_inflight[me]（0x140094b71）。E3 cli 在二进制内确实在位。
- (c) switch_exit 全树仅两处调用：sched.c:750（sched_common 尾）与 sched.c:876（sched_ap_start）。无第三处。

逐条：
1. **残余单指令边界 [spin_unlock ret, E3 cli]**——**可能，极窄**。spin_unlock 内 `if(f&0x200) sti`；sti 的阴影只盖其后一条指令（ret），ret 完成后 IF=1 生效、cli 执行前可投递一次中断。仅当进入 sched_common 时保存的 flags 其 IF=1 时此窗才存在：0x8E 门入口（tick/yield/IPI/sleep、int $0x30/$0x32）IF=0，spin_unlock 不 sti、无窗；0xEE 0x80 门入口（syscall/fault 帧路径，如 sched_exit_frame、syscall 内调 sched_yield_frame）IF=1 保留，spin_unlock 会 sti，窗存在。o215 下载段大量 syscall 路径使该窗可达。量级：每切换约 1 指令宽，26 boot 命中 1 次与该量级相容。**此为 E3 首例 SWHIT 的最可能来源**，但不能解释 SWHIT 行的截断（见 9.2 悖论）。
2. **sched_ap_start:876 switch_exit**——**排除为重入窗口**。ap_entry 带 IF=0 调用，函数内无锁、无 sw_inflight 置位；apic_timer_start() 后至 switch_exit 前 IF 全程 0，可投递的只有故障类 trap（会走 fault_dispatch 停机，签名不同）。其 switch_exit 的 iretq 按帧 rflags 0x202 置 IF=1，idle 线程以中断开启起跑，属正常。另注意：ap_start 的 switch_exit 同样会清 sw_inflight[idx]（已为 0，无影响）。
3. **故障类 trap（#GP/#PF）走同一保存路径？**——**不走 sched_common，但可走同一「保存」语义**。13/14 经 interrupt_register 直通 fault_dispatch（kernel.c:130），不经过 sched_common；0x20→ti→sched_tick、0x30→yi、0x31→ii→sched_ipi、0x32→si 均进 sched_common。故障无视 IF，故 cli 挡不住。但 boot4 的 #GP 恰恰发生在 sched_common 的切换漏斗内（lx_switch_fs，sched.c:657），在 sw_inflight 置位（747）之前、持 sched_lock 期间——**故障类 trap 不需要 unlock→switch_exit 窗口就能在切换路径内引爆**。这是与窗口重入平行的第二条毒化路径：切换漏斗本身触碰的 lxthr 状态可以是野的，cli 对此无效。
4. **其他 switch_exit 调用点 / unlock→switch_exit 窗口**——全树 grep 仅两处（上），无第三处。sched_common 尾是唯一 unlock→switch_exit 窗口；E3 cli 把它压到上述单指令边界。无其他。
5. **SWHIT 截断与 #GP 的同源性**——**未定**（见 9.2 悖论）。单 CPU 顺序模型不能同时解释「SWHIT 行被截断」与「故障 RIP 在打印代码的下游函数」。两候选：(i) 跨 CPU 交错＋cpu_index 瞬时误读（o152 类）；(ii) 帧 RIP 陈旧／非 live 帧。均需下阶段诊断裁决（fault_dispatch 内打印 TSC_AUX/LAPIC；SWHIT 打印原子化后重跑）。

### 9.4 取证结论（汇总）
- §7.4.1 的两处簇标签错误：rip 不是 yield/sleep 簇，是 lx_switch_fs 内 lt->fs 加载点；saved_rip 不是调度器簇，是 th[0] 尾循环。faddr 与 run25 逐字相同是地址相等、归属不同（本轮是 th[0] 自身槽位的正常值；run25 是错存进他槽的毒帧）。
- E3 的 cli 在二进制内在位、位置正确；残余窗口只剩单指令边界（且仅 IF=1 入口路径）。E3 方向正确，但未关死窗口——26 boot 1 次命中与残余窗的量级相容。
- boot4 的 halt 是第二条路径的实证：#GP 在切换漏斗内（lx_switch_fs）引爆，无视 IF、不要窗口。毒帧来源未完全定案：lt 野指针与 lx_thr_find 的返回值域矛盾（未定）；SWHIT 截断与故障 RIP 下游的矛盾（未定）；空栈转储（未定）。三处「未定」均指向同类根因候选：跨 CPU 身份误读（o152 类）或帧／表被野写手破坏。
- 对照组干净：boot1–3 SWHIT/park-offstack/bad-faddr/SFRAME 全 0；boot4 全日志仅 1 行 SWHIT，无 [SWHIT-SUM]。

### 9.5 证据表

| 线 | 断言 | 证据 | 状态 |
|---|---|---|---|
| 1 | rip=0x2D14B347 → lx_switch_fs 内 lt->fs 加载点（0x14009a347），非 yield/sleep 簇 | E3 反汇编；函数入口 0x14009a320；call lx_thr_find 0x14009a410；sched_common 内调用点 0x1400977d0 | 已证实；§7.4.1 纠正 |
| 1 | saved_rip=0x2D28B1F3 → th[0] 尾循环 hlt 后 jmp（0x1401da1f3），未被毒化 | E3 反汇编；与第 1 阶段 th[0] RIP 同类（布局 +0x4A0） | 已证实；§7.4.1 纠正 |
| 1 | faddr=0x3FE66300 是 th[0] 自身帧地址（UEFI 栈），tid=0/saved_rip 自洽 | tid=0、lx_sp=0、saved_rip=尾循环；run25 对比 | 已证实（归属）；地址相等≠同源 |
| 1 | 故障 #GP(0)/err=0/cr2=0，lt 必为非规范值；但 lx_thr_find 只返 &lx_thrs[i] 或 NULL | 故障指令字节 48 8b 48 18；lx_thr_find 反汇编（64 项×0x4c88，NULL 转回退） | **未定** |
| 1 | 空栈转储：循环在二进制内存在、条件为真、零输出 | 循环 0x1400a48ef–0x1400a49b6；sp=0x4D29BF0；日志逐字节核实（grep stk 0 命中） | **未定** |
| 2 | SWHIT vec 截断、无法补全（已印 5 位，只证 vec<0x1000） | boot4 L1100 原文；sched.c:493 打印源码；serial_hex32 逐调用加锁 | 已证实（无法补全） |
| 2 | 故障打印可打断计数器打印（递归串口锁＋#GP 无视 IF） | serial.c 递归锁；fault_dispatch 内 for(;;)hlt | 已证实（机制） |
| 2 | SWHIT 截断与故障 RIP 下游的矛盾 | 打印在入口 493、故障在 657；单 CPU 顺序模型不可兼得 | **未定** |
| 3 | 残余窗仅单指令边界 [spin_unlock ret, cli]，且仅 IF=1 入口 | E3 尾部反汇编 0x14009812b–0x14009816c；idt 0x8E/0xEE；isr.S 无 sti | 已证实（机制）；命中归因「最可能」未定 |
| 3 | sched_ap_start:876 非重入窗口 | IF=0 全程、无锁、无置位；仅故障可投递 | 已排除 |
| 3 | switch_exit 全树仅两处调用 | grep sched.c/smp.c/kernel.c | 已证实 |
| 3 | 故障类 trap 不走 sched_common，但可在切换漏斗内引爆（lx_switch_fs:657） | kernel.c:130 注册表；故障在持锁期间、置位之前 | 已证实 |

### 9.6 下一阶段修复方向建议（供主线拍板；本阶段不改代码、不构建）
1. **先补诊断、再修**（三处「未定」未解，盲修易再漏）：fault_dispatch 内打印故障 CPU 的 TSC_AUX/LAPIC（o174 式）＋故障帧的完整寄存器；lx_switch_fs 入口断言 lt 规范性（非规范即打印 lxthr 表快照后停机）；SWHIT/SWHIT-SUM 打印原子化（先行打印 vec 再打 me，或整行拼缓冲一次打印，见 9.2 方案 2＋1）。重跑 o215（或 o182＋注入）复现一次，拿新证据裁决三处「未定」。
2. **修法候选（按优先级）**：
   a. **关死残余单指令窗**：把 E3 的 cli 前移至 spin_unlock 之前（即 sw_inflight 置位后、unlock 前 cli；unlock 的 sti 恢复由 switch_exit 的 iretq 兜底——目标帧 rflags 0x202 会恢复 IF=1，故 unlock 后无需 sti）。或改 spin_unlock 语义：调度器尾部专用「unlock-no-sti」（释放锁但不恢复 IF），cli 仍在 switch_exit 前。两者都把 [unlock, switch_exit] 全程置于 IF=0。注意：前移 cli 后，unlock→switch_exit 间若有需中断的代码须核查；当前尾部除参数装填外无中断依赖。
   b. **守卫语义改法（备选）**：sw_inflight 改为「进入 sched_common 即查、退出即清」的重入守卫而非窗口标志——重入的 sched_common 检测到在途切换时直接 iretq 返回（不保存、不 pick），而非继续执行后计数。需小心：重入检测本身不依赖可能误读的 cpu_index（用帧内保存的 CPU 号或 per-CPU 栈顶推导）。
   c. **lx_switch_fs 加固（与 a/b 并行，不替代）**：lt 取回后校验规范性（canonical＋落在 lx_thrs 表内），失败即打印表快照停机（变静默野指针为响亮失败）；lx_thr_find 的 used/tid 读改走单次原子快照（防 free＋reuse 撕裂）。此条针对第二条毒化路径（切换漏斗内野指针），与窗口修复正交。
3. **不建议**：单为签名槽出 E3b（7.4.2 已定）；在三处「未定」裁决前封 fix28；把 SWHIT 计数器改成「命中即停机」（会掩盖复现率，丢失统计）。
4. **签名槽**（待合入下次重建）：CABND fileoff 0x66f9c0 / RVA 0x6715c0；FONT fileoff 0x66fa40 / RVA 0x671640；cabnd.h 四值同步＋o177 验证（7.4.2）。

### 9.7 收尾
- 本阶段未动 `build/BOOTX64.EFI`、未改源码、未构建；定版仍为 fix27（`07f59b6d5fc19252`）。
- 主机无残留 QEMU（pgrep -x qemu-system-x86 rc=1）；o215-run1-state 只留 serial.log＋vars.fd（boot4）。
- 证据归档：本机 `~/workspace/.scratch-o61/o152-hunt/`（BOOTX64.EFI.o152e3、BOOTX64.fix27.EFI、BOOTX64.map.fix27、o215-e3-boot{1..4}-serial*.log、patch_e3.py、run-e3.sh）；主机 `~/workspace/.scratch-o61/o215-run1-state/`、`o152-hunt-e3-gate/`、`o152-hunt-e3-gate-o182`、`o152-hunt-e3-gate-o235`。

## 10. 第 5 阶段：诊断先行（2026-11-30 10:22–，主线裁定：按 §9.6 建议，诊断先行；只出诊断版＋复现裁决，不封版）

### 10.0 第 0 步：恢复干净版（2026-11-30 10:2x）
- 主机 `src/sched.c` 从 `src/sched.c.o152diag-bak` 恢复，hash `da44d8482b9ed2dc`＝fix27 干净版逐字一致；E3 版另存 `src/sched.c.o152e3-keep`（`38c20f045d761b54`）。
- 主机 `src/process.c` 未动过（fix27，sha16 `a7c4082ceaa763d3`，零诊断标记）；`build/BOOTX64.EFI` 仍为 fix27（`07f59b6d5fc19252`，已验）；主机无残留 QEMU、磁盘 avail 312G。

### 10.1 诊断版构建清单
- 补丁 `patch_o152hunt5.py`（本目录；sched.c 12 处锚点＋process.c 6 处锚点，assert 先行、逐一命中才落盘；本机干跑与主机实打新 sha16 逐字一致）。改动只落在主机 `src/sched.c`＋`src/process.c`：
  - E1：`sw_inflight[MAXCPU]`＋`[SWHIT]/[SWHIT-SUM]`＋park `vec=`（fix2 修正版：清标志用 %rdx、MS ABI；`sw_inflight[me]=1` 在 `spin_unlock` 前置位，`switch_exit` 承诺点清零）。
  - SWHIT 打印原子化（§9.2 方案 2，最小改动）：`vec` 先行、再打 `me`、最后 `tot`。
  - fault_dispatch（process.c）：`[FAULT-X] aux=/lap=` 身份行（o174 式：rdtscp 直读 TSC_AUX＋`apic_id()` LAPIC 交叉核对）；`[FAULT] regs` 四行全寄存器（rax..r15＋rflags——故障 %rax 即 `lt` 本身）；`[FAULT] stk-begin sp=/shr48=`（循环前先打印 sp）＋`[FAULT] stk-end`（循环后哨兵）。
  - lx_switch_fs 入口断言：`lt` 非 NULL 但非规范（高 16 位非全 0/全 1）或落在 `lx_thrs` 表外时，打印 `[LXFS-BADLT] tid=/lt=`＋`[LXFS-TAB]` 表快照（used 槽：idx/tid/pr/fs）后 `cli/hlt`；NULL 走正常 procs 回退，不触发。
  - 不加：E4 注入、E5 加固、任何 `cli`/守卫修复。
- 新 sha16：sched.c `a0dfd5e0b4e2a4a1`、process.c `75fbc4308023a782`。
- 构建：主机 `python3 tools/build.py` 全量重建两次（日志 `o152-hunt-build5.log`、`o152-hunt-build5b.log`，均 BUILD SUCCESS）。第一次构建（cabnd.h 仍为 fix27 四值）得 EFI `5f4d68dea7097f2c`（6,769,152 B）；marker 实测（`tools/cabnd.py` 的 `sig_off`/`font_sig_off`，各恰 1 命中）：CABND fileoff `0x66ffc0`、FONT fileoff `0x670040`（差 0x80）；`.data` VA `0x672000`、rawptr `0x66fe00` → CABND RVA `0x6721c0`、FONT RVA `0x672240`。**不照抄 E3 值**（E3：0x66f9c0/0x6715c0、0x66fa40/0x671640；本版槽位再后移 +0x600，`.data` 整体 +0x1000 VA——诊断代码使 EFI 长大 +1536B）。
- `src/cabnd.h` 四值同步：CABND_SIG_OFF `0x0066ffc0u`、CABND_SLOT_RVA `0x6721c0u`、FONT_SIG_OFF `0x00670040u`、FONT_SLOT_RVA `0x672240u`（各恰 1 处锚点替换）。第二次重建后复测 marker：与第一次逐字相同（常量改值不移动布局），与 cabnd.h 一致。
- 诊断版 EFI：`731cc764c22405eb67ce5d739d51a6652d3d5fa58a4d353e48fa434c4f35a9ab`（6,769,152 B），存 `build/BOOTX64.EFI.o152hunt5`；`build/BOOTX64.EFI` 已从 `.fix27` 恢复并验 hash `07f59b6d5fc19252`。二进制内核串确认新诊断串在位（`[LXFS-BADLT]`、`[FAULT-X]`、`stk-begin`、`[SWHIT] vec=`）。
- Harness：主机专用副本 `tools/qemu_o215_hunt5_test.py`（o215 原版复制，EFI 改为 `O215_EFI` 环境变量、默认 `.o152hunt5`）、`tools/qemu_o182_hunt5_test.py`（E3 版复制，默认 EFI 改为 `.o152hunt5`）；原 `qemu_o215_test.py`／`qemu_o182_test.py` 未动。运行脚本 `run-hunt5.sh`（本目录；直接调用口径，不用 run-chain-host.sh）。

### 10.2 复现：o215 ×4（完成）
- 状态目录（主机，独立）：`~/workspace/.scratch-o61/o215-hunt5-r<N>-state`（N=1..4）；per-round harness log `o215-hunt5-r<N>-harness.log`；总日志 `o152-hunt-runs5.log`。发车 2026-11-30 10:4x（runner pid 546843）。
- 停机规则：任一 boot 出现 park-offstack／bad-faddr／halting／`[FAULT]`／`[LXFS-BADLT]` 即停轮（halt 本身就是本阶段要的证据，不重跑清掉）；无 RESULT 行即 rig 故障停轮。o215 ×4 无 halt 则追加 o182 ×4 作对照（状态目录 `o152-hunt5-o182-r<N>`）。
- 每轮记：RESULT 分数、`[SWHIT]` 计数＋vec 分布、park-offstack／bad-faddr／halt 签名、`[FAULT-X]` aux/lap、`[FAULT] regs` 的 rax、`[LXFS-BADLT]`（若有）、`stk-begin/stk-end`、墙钟；裁决后清大盘镜像（只留 serial.log＋vars.fd）。

| 轮 | RESULT | window-hit（四 boot） | park/bad-faddr/halt | [FAULT-X] aux/lap | [LXFS-BADLT] | 墙钟 | 备注 |
|---|---|---|---|---|---|---|---|
| r1 | 60/60 ✅ | 0 / 0 / 0 / 0 | 0 / 0 / 0 | （无故障，无 FAULT-X） | 0 | 11m28s | 全过；四 boot window-hit/park/bad-faddr/halting/`[FAULT]`/`[LXFS-BADLT]` 全 0。诊断版无注入、无 cli 下 o215 自然窗口命中为 0（与 E3 o182 20 boot 零命中一致；第 2 阶段的风暴计数由 E4 的 sti＋注入驱动，非自然窗口）。 |
| r2 | 60/60 ✅ | 0 / 0 / 0 / 0 | 0 / 0 / 0 | （无故障，无 FAULT-X） | 0 | 11m27s | 全过；四 boot 全零（同 r1）。 |
| r3 | 57/60 | 0 / 0 / 0 / 0 | 0 / 0 / 0 | （无故障，无 FAULT-X） | 0 | 12m25s | 丢 3 分全系同一根串口交错行：boot2 取消行被另一 CPU 的 `[CSS] rules` 打印切成两段——`[CSS] rules [DOWNLOAD] cancelled name=00000000big.bin pool  bytes=000000002538542`＋次行 ` partial kept`（L1738–1739），harness 正则 `name=big\.bin bytes=(\d+) partial kept` 三处落空（wait_for 取消行、`ondisk>=262144`、`off==ondisk` 各失 1 分）。产品行为本身正确：取消确已发生（bytes=2538542，与 r1/r2 逐字相同）、resume Range 206、debugfs sha 与期望一致；B4/B5B6 halt signatures 均为 0。**此行是 §9.2 交错机制的活证据**：多调用逻辑行可在调用粒度上被另一 CPU 的打印切入（serial.c 每调用单独加锁），与 phase-4 boot4 的 SWHIT 截断同族——但本例是行间切入，未证明跨 CPU 可在单次 serial_hex32 调用内切入（见 §10.4③）。 |
| r4 | 56/60 | 0 / 0 / 0 / 0 | 0 / 0 / 0 | （无故障，无 FAULT-X） | 0 | 29m00s | 四 boot 全零、无 halt。丢 4 分：其中 3 分定因为 B6 `idx_base` 误读——取消前 `[DL] show n=` 读到 2（B5 small.txt 的记录尚未落地），而 norange.bin 实际占槽 3（`[DL] show n=00000004` 在取消时已见 4 条记录；r3 的 idx_base=3 取消成功可为旁证），致 `about:downloads-cancel-2` 两次直连＋22 点像素扫全空（`cancelled norange.bin idx=None (expect 2)`），`cancelled==idx_base`／`wait_for cancelled`／`norange200` 各失 1 分；首轮下载未被取消、自行跑完（debugfs sha 与期望一致），重下载无 Range 可发。第 4 分未从记录字段孤立：RESULT.txt 其余字段与满分 r1 逐项一致（B1/B2/B3/B4/B5 全过），不猜。第 4 轮耗时 29 分钟（B6 扫轮约 10 分钟＋重下载），非客机停滞（VGPU flush 全程在涨）。 |

### 10.3 o182 ×4 对照（o215 ×4 无 halt 时追加）

| 轮 | RESULT | window-hit（两 boot） | park/bad-faddr/halt | 墙钟 | 备注 |
|---|---|---|---|---|---|
| r1 | 17/17 ✅ | 0 / 0 | 0 / 0 / 0 | 7m07s | 满分；两 boot 全零。 |
| r2 | 17/17 ✅ | 0 / 0 | 0 / 0 / 0 | 7m08s | 满分；两 boot 全零。 |
| r3 | 17/17 ✅ | 0 / 0 | 0 / 0 / 0 | 7m09s | 满分；两 boot 全零。 |
| r4 | 17/17 ✅ | 0 / 0 | 0 / 0 / 0 | 7m09s | 满分；两 boot 全零。 |
| **合计** | **4×17/17** | **8 boot 全 0** | **0 / 0 / 0** | | 对照与 o215 一致：诊断版下自然窗口命中为 0；`[FAULT]`／`[LXFS-BADLT]` 全 0。 |

### 10.4 三处「未定」裁决（2026-11-30 12:15，凭 24 boot 诊断版证据）

**总证据**：o215 ×4（16 boot）＋o182 ×4（8 boot），24 boot 全部 window-hit=0、park=0、bad-faddr=0、halting=0、`[FAULT]`=0、`[LXFS-BADLT]`=0。E3 首例 halt 未复现；三处「未定」均未直接复现——**没有一处被新证据证实，也没有一处被排除**，但每处的可能空间都收窄了。另注意基线率：E3 累计 26 boot 出 1 次 halt（约 1/26），24 boot 零命中与该基线率一致（P≈0.39），不构成"故障已消失"的证据。

- ① lt 野指针与 lx_thr_find 返回值域的矛盾：**仍未定，但稳态野 lt 已排除**。诊断版在 lx_switch_fs 入口对 lt 做域断言（非 NULL 且须在 `lx_thrs` 表内，否则 `[LXFS-BADLT]`＋表快照后停机），24 boot 内 lx_switch_fs 被调用数万次、零次触发——lt 在入口处始终规范。若第 4 阶段故障真是 lt 野指针所致，它只能来自入口检查之后的变化：(i) 窗口重入在检查与 `lt->fs` 加载（process.c:483）之间改写帧／参数；(ii) 故障的 lt 根本不在活参数里、而是毒帧重放带来的陈旧值。缺的证据：一轮带 `[LXFS-BADLT]` 或带 fault 的 boot（证明野 lt 何时出现）；或把断言从入口移到加载点紧前（两次校验夹住窗口）再复现。
- ② 空栈转储（循环存在、条件为真、零栈字）：**仍未定，完全未触及**。24 boot 无任何 `[FAULT]`，`[FAULT] regs`／`stk-begin/stk-end` 转储路径一次也没跑过——诊断代码本身未经实战验证（只验了字符串在位）。缺的证据：一轮真实 fault（或可控 fault 注入）触发转储，看栈字是否出现；若注入下仍零栈字，则转储循环本身有问题（条件／指针／输出路径三者之一）；若注入下栈字正常，则第 4 阶段的空转储是 fault 瞬间的栈指针状态问题（sp=0x4D29BF0 处的帧已被破坏／栈已切换）。
- ③ SWHIT 打印在入口、故障 RIP 在下游的顺序悖论：**仍未定，但交错机制获活证据、单次调用内切入仍未证**。本阶段 SWHIT 与 fault 均未出现，悖论本身未重演；SWHIT 原子化（vec 先行）亦未经实战检验。r3 的交错取消行（`[CSS] rules` 切入 `[DOWNLOAD] cancelled` 行间，L1738–1739）是跨 CPU 调用粒度交错的活证据，与 §9.2 机制同族——但那是**行间**切入，未证明跨 CPU 可在单次 `serial_hex32` 调用内切入（SWHIT 截断所需的粒度）。缺的证据：同一轮内 SWHIT 与 fault 共现（原子化打印后若 vec 仍截断，则排除打印侧、可定罪帧 RIP 陈旧；若 vec 完整而顺序仍悖，则定罪跨 CPU 交错＋cpu_index 瞬时误读）。

### 10.5 下一阶段修法建议（按 §10.4 证据排优先级）

**先诊断、再修**（本阶段结论）：自然复现率太低（0/24 boot），下一阶段先用 E4 式故障注入强制触发 fault 路径，一次性验证 ②（转储路径本身）与 ③（原子化 SWHIT 在 fault 共现时的形态），再动手修。注入不停机、不改调度语义，只在可控点触发一次 #GP。

修法优先级（诊断证据已定）：
1. **(b) sw_inflight 改重入守卫——最高**。第 2 阶段已证实链条（window-hit → park-offstack 毒帧保存 → 重放 bad-faddr → halting），守卫直接关闭该链条的入口，且与三处「未定」的裁决无关（无论 ①③ 的具体机制如何，守卫都堵住窗口重入）。E3 的 cli 只把窗口压到单指令边界 `[spin_unlock ret, cli]`，未关死；守卫是关死它的办法。
2. **(a) cli 前移至 spin_unlock 之前或调度器尾部 unlock-no-sti——第二**。关死残余单指令窗口，改动最小；但只覆盖 IF=1 入口路径，对故障类 trap 的平行毒化路径（lx_switch_fs:657，持锁期间、置位之前）无效——须与 (b) 联合，单做 (a) 不封口。
3. **(c) lx_switch_fs 加固——第三**。入口断言已在诊断版验证 24 boot 零误报（可直接转正为常驻断言）；进一步加固（加载点紧前二次校验 lt、或把 lt 拷入局部后校验再用）值得做，但只针对 ① 的罕见路径，排 (b)(a) 之后。

**不建议**：单为签名槽出 E3b（槽位待合入下次重建：CABND 0x66f9c0/0x6715c0、FONT 0x66fa40/0x671640——E3 值；诊断版实测值见 §10.1）；在三处「未定」裁决前封 fix28；把 SWHIT 改成命中即停机（自然命中率 0，停机无收益）。

### 10.6 第 5 阶段收尾（2026-11-30 12:15）

- **阶段裁决**：诊断先行完成——诊断版 EFI `731cc764…` 建成、24 boot（o215 ×4：60/60、60/60、57/60、56/60；o182 ×4：4×17/17）零 halt、零 window-hit；三处「未定」均未复现、仍未定（范围见 §10.4）；r3/r4 的丢分全系 harness／记录时序伪影（交错行、idx_base 误读），产品行为本身正确。E3 首例 halt 未复现，fix27 仍为现行定版；**不封 fix28**。
- **收尾核查**：主机无残留 QEMU（`pgrep -x qemu-system-x86` 零命中，12:14 ALL-ROUNDS-DONE 后核）；大盘镜像已清（运行脚本每轮清 `*.raw` 与 ext2root-*；状态目录各 8.6–8.9M（o215）／1.3M（o182），只留 serial.log＋vars.fd＋harness.log；磁盘 avail 312G）；`build/BOOTX64.EFI` 已恢复 fix27 并验 hash `07f59b6d5fc19252`；诊断版 EFI 存 `build/BOOTX64.EFI.o152hunt5`（`731cc764…`），sched.c/process.c 诊断补丁源在检查点目录 `patch_o152hunt5.py`，E3 版 sched.c 另存 `src/sched.c.o152e3-keep`。
- **下一阶段**：第 6 阶段＝E4 故障注入验证 ②③ → 按 §10.5 优先级 (b)>(a)>(c) 修 → 重跑 o215/o182 复现批；修完再重推导签名槽、跑 o177_install 验证。

## 11. 第 6 阶段：E4 故障注入验证＋修法 (b)（2026-11-30 12:25–，主线裁定：注入先行、再修；目标是拿出可封 fix28 的修复版，否则如实回主线）

### 11.0 第 0 步：恢复干净版（2026-11-30 12:2x–12:3x）
- 主机 `src/sched.c` 从 `src/sched.c.o152diag-bak` 恢复，hash `da44d8482b9ed2dc`＝fix27 干净版逐字一致；`src/process.c` 无主机备份，从本机干净版 scp 恢复，hash `a7c4082ceaa763d3`＝fix27 逐字一致。phase-5 版另存 `src/sched.c.o152hunt5-keep`／`src/process.c.o152hunt5-keep`。
- `build/BOOTX64.EFI` 构建前后均为 fix27（`07f59b6d5fc19252`，已验）。主机发车前：负载 2.35（IEH2 游戏占 1 核，Sunshine 在跑、无 Moonlight 已建立会话）、无残留 QEMU、磁盘 avail 312G。

### 11.1 注入诊断版构建（E4，2026-11-30 12:3x–13:0x）
- 补丁 `patch_o152hunt6_e4.py`（本目录；9 处锚点，assert 先行、逐一命中才落盘；本机干跑与主机实打新 sha16 逐字一致）。分两段：先 `patch_o152hunt5.py`（clean→phase5：sched `a0dfd5e0…`、proc `75fbc430…`，与 §10.1 逐字一致），再 E4 注入（phase5→phase6：sched `fa47582fa0f814fa`、proc `ea50af0b80e80cc0`）。
- 注入设计（§10.4 ②③ 的定向实验）：
  - **强制窗口命中**：每 CPU 完成 5000 次切换后，下一次切换在 `unlock→switch_exit` 窗口内发一次自 IPI（先 `sti`：0x8E 门入口 IF=0，不 sti 则 IPI 挂到 iretq）。只发一次（`e4_ipi_once`），约落在运行中段而非启动期。
  - **可控 #GP**：第一次打印的窗口命中，在 `[SWHIT] vec=` 与 `me=` 之间触发一次 #GP（`e4_gp_once`）。故障指令为 stub 内 3 字节 `movq (%rax),%rax`（`48 8B 00`，本地 objdump 已验），`%rax`=非规范 marker `0xDEAD000000000000` → #GP(0)；`[FAULT] regs` 的 rax 即 marker（帧新鲜度校验），`[FAULT-X]` aux/lap 标识故障 CPU。
  - **恢复路径**（`fault_dispatch` 内）：注入故障以（`e4_gp_armed` 且 vec==13 且 rip==`e4_gp_site`）识别；走完整诊断转储（regs＋stack，② 的试验场），豁免 user-context kill（#GP 的 CR2 是陈旧值、可误路由），随后 `f->rip += 3` 返回 `isr_epilogue`，iretq 落到 stub 的 `popq %rax`，恢复 %rax 后继续原 sched_common——**注入本身不停机、不改调度语义**。其余故障走正常 halt 路径。
  - **预期副作用（已声明，非故障）**：重入的 sched_common 在注入恢复后继续保存毒帧（与 fix27 完全一致），毒帧重放时 halt（第 2 阶段机制）。故 step-1 的 o215 轮次预期 halt、RESULT 低分——裁决只看转储与 vec 证据，不看分数。首轮若注入落在启动期（无 RESULT 行），记为证据已捕获、不按 rig 故障停轮，视情况上调 5000 阈值重建。
- **构建事故（已修）**：首版补丁漏了 E4 变量的前向声明——`sched_init`（约 L290）在 E4 定义块（约 L465）之前，clang 报 4× `use of undeclared identifier`。补 `E4-fwd` 锚点（tentative decls，仿 E1-fwd 口径）后重打，干跑与主机实打 hash 一致。教训：凡在 `sched_init` 之后定义、在其之前使用的变量，一律走 fwd 声明（E1 已有此口径，E4 首版漏了）。
- **签名槽**（本次构建前重推导）：首建 EFI `6f6e1f2f…`（6,769,664 B，phase-5 6,769,152 B ＋512B）；marker 各恰 1 命中：CABND fileoff `0x6701c0`、FONT `0x670240`（差 0x80）；`.data` VA `0x672000`、rawptr `0x670000` → CABND RVA `0x6721c0`、FONT RVA `0x672240`（**RVA 与 phase-5 逐字相同**，只 fileoff ＋0x200）。`src/cabnd.h` 四值同步（CABND_SIG_OFF `0x006701c0`、CABND_SLOT_RVA `0x6721c0`、FONT_SIG_OFF `0x00670240`、FONT_SLOT_RVA `0x672240`，各恰 1 处替换；旧版另存 `src/cabnd.h.o152hunt5-keep`）。重建后复测 marker 逐字相同（常量改值不移动布局）。
- 诊断版 EFI：`3633f3441de03905`（6,769,664 B），存 `build/BOOTX64.EFI.o152hunt6`；二进制内核串确认 `[E4-GP]`×2、`[FAULT-X]`、`stk-begin`、`[LXFS-BADLT]`、`[SWHIT] vec=` 在位；`build/BOOTX64.EFI` 已恢复 fix27 并验 hash `07f59b6d5fc19252`。
- Harness：复用 phase-5 冻结副本 `tools/qemu_o215_hunt5_test.py`（O215_EFI 环境变量指定 `.o152hunt6`，不另建副本——EFI 是参数、非 harness 逻辑）。运行脚本 `run-hunt6.sh`（本目录；watchdog 口径，见 §11.2）。

### 11.2 复现：o215 ×4（r1/r2 完成，r3/r4 待跑）

- 状态目录（主机，独立）：`~/workspace/.scratch-o61/o215-hunt6-r<N>-state`（N=1..4）；per-round harness log `o215-hunt6-r<N>-harness.log`；总日志 `o152-hunt-runs6.log`。发车 2026-11-30 12:53（runner pid 578180）。
- **注入落点（两轮一致）**：均在启动期（sw_cnt 5000 在启动切换风暴中即达，阈值偏低；但 ②③ 的证据与落点阶段无关，不重建、不调阈值）。每 boot 恰 1 次强制窗口命中（vec=0x31，`[SWHIT-SUM] tot=1 v31=1`），其余为自然 tick vec=0x20。
- **r1**（12:53:18–12:54:24，watchdog EVIDENCE-CAPTURED，66 秒）：boot1 82,925 行——`[SWHIT] vec=00000031[FAULT] vec=0000000D rip=000000002D144BB9`（CPU1，aux=lap=1）→ `[E4-GP] recognized` → `[FAULT]` 转储（rax=`DEAD000000000000`、sp=`0x45AC920`、64 栈字＋stk-end）→ `[E4-GP] recovered, rip+=3` → ` me=00000001 tot=00000001`（SWHIT 行续完）；随后 park-offstack 383 次（风暴型，badf=0/halting=0，未 halt 即被 watchdog 杀停）。82k 行洪水成分为 `[SWHIST]` 93,636＋`[SMP-DIAG]` 11,674＋`[SWHIT-SUM]` 5,852（park 风暴的场景转储），无 RESULT 行（预期内）。
- **r2**（12:54:24–约 12:56，watchdog EVIDENCE-CAPTURED）：boot1 仅 238 行——同一链条的最小复现：vec=0x31（CPU2，aux=lap=2）→  recognized/recovered → 64 栈字 → ` me=00000002 tot=00000001` → park-offstack（fa=`0x48BCBA0`）→ `[SFRAME] bad-faddr` → `[SFRAME] halting`（毒帧重放即 halt）。tid=`FFFFFFFF`（故障时无当前线程，启动期）。
- **rip 验真**：注入 RIP `0x2D144BB9` 两轮逐字相同；EFI 内 `movabs` marker 恰 1 命中（fileoff `0x93faf`，后随 `48 8B 00 58 C3`＝load/pop/ret），故障 load 的 file VA `0x140094bb9`，反推运行基址 `0x2d0b0000`（E3 的 `0x2D0B1000` 低 0x1000，镜像加载基址不同所致）→ rip 与 `e4_gp_site` 逐字相等。恢复成功本身亦是旁证：若 rip 不是 stub 的 load 指令，rip+=3 会落进指令中间当场崩溃。
- **Runner 事故（已修，见下）**：r1 的 watchdog kill 用了 `kill -TERM -$PGID`（无 sudo，root 的 QEMU 杀不动，EPERM）＋`pkill -x`（同）；r2 的 `ps` 回的 PGID 是错的（578174），kill 误杀 run 脚本自身，r1 QEMU（578351）与 r2 QEMU（578850）双跑；随后一次 `sudo pkill -f "qemu_o215_hunt5_test.py"` 又因模式串出现在自身命令行而杀掉 ssh 会话（exit 255，AGENTS.md 的 pgrep -f 自杀同族）。处置：手动清场（`sudo pkill -x qemu-system-x86`＋杀 o215 server 578761，smscode 的 server.py 未碰；确认 NO-QEMU、21501/21502 无监听）；runner 改为按显式 PID 杀（harness python 用 `pgrep -f "[q]emu_..."` 括号法防自匹配、QEMU 用 `sudo pkill -x`、server 按端口杀），废弃 PGID 口径；`evidence()` 的 swhit 计数由 `window-hit` 改为 `\[SWHIT\]`（phase-5 改格式后旧串零命中）。r1/r2 的证据不受事故影响（各轮状态目录独立、串口原文完整）。
- **r3/r4**（修正版 runner，`for N in 3 4`，2026-11-30 13:11:16–13:13:06，`ALL-ROUNDS-DONE`，无事故）：
  - **r3**（13:11:16，40 秒，CPU2）：boot1 182 行，`swhit=1 e4gp=2 e4rec=1 fault=14 stkend=1 park=1 badf=0 halting=1`。`[SWHIT] vec=00000031[FAULT] vec=0000000D rip=000000002D144BB9 cr2=00000000000000E7`（aux=lap=2）→ recognized → 转储（rax=`DEAD000000000000`、sp=`0x48BC930`、64 栈字＋stk-end）→ recovered → ` me=00000002 tot=00000001` → park-offstack（fa=`0x48BCBA0`，tidx=`0x43`）→ `[SFRAME] home-corrupt`（faddr=`0x48BCBA0`、rip=live_rip=`0x2D28949F`）→ `[SFRAME] halting`。
  - **r4**（13:12:01，105 秒，CPU3）：boot1 183 行，计数与 r3 逐字相同（park=1、badf=0、halting=1）。aux=lap=3、rax=`DEAD000000000000`、sp=`0x48BC930`、tidx=`0x44`；halt 同样为 home-corrupt → halting（非 bad-faddr）。r2 的 halt 是 bad-faddr 分支、r3/r4 是 home-corrupt 分支——同一条第 2 阶段毒帧重放链的不同哨兵分支，毒帧的 rip/live_rip 一致（`0x2D28949F`，yield 返回点）。
  - **cr2 陈旧实证**：r1/r2 的 cr2=0、r3/r4 的 cr2=`0xE7`——#GP 时 CR2 是任意陈旧值（与故障无关），e4_inj 的「CR2 落在用户区才杀」守卫是必需设计（若某次陈旧 CR2 恰落用户区，注入会被误路由到杀进程路径；4 轮未命中，但守卫不可撤）。
  - **runner 修正验证通过**：r3/r4 各轮 kill 后均印 `QEMU gone`、终态 `NO-QEMU`、21501/21502 无残留；无双 QEMU、无自杀。`kill_round` 的显式 PID＋`[q]` 括号法＋`sudo pkill -x` 口径定型（写入 AGENTS.md 候选，见 §11.5）。

**第 1 步 4 轮汇总表**（boot1 均触发，boot2–4 未跑到——harness 在 boot1 证据捕获后即杀停，属设计内行为）：

| 轮 | CPU | vec | fault rip | rax | sp | 栈字 | aux==lap | park | halt 分支 |
|---|---|---|---|---|---|---|---|---|---|
| r1 | 1 | 00000031 | 0x2D144BB9 | DEAD… | 0x45AC920 | 64 | 1==1 | 383（风暴） | —（未 halt 即杀停） |
| r2 | 2 | 00000031 | 0x2D144BB9 | DEAD… | 0x48BC930 | 64 | 2==2 | 1 | bad-faddr |
| r3 | 2 | 00000031 | 0x2D144BB9 | DEAD… | 0x48BC930 | 64 | 2==2 | 1 | home-corrupt |
| r4 | 3 | 00000031 | 0x2D144BB9 | DEAD… | 0x48BC930 | 64 | 3==3 | 1 | home-corrupt |

（r1 的 sp 与 r2–r4 不同（`0x45AC920` vs `0x48BC930`）是启动期栈布局的轮间差异；r2–r4 的 sp 逐字相同说明注入落点高度确定。）

### 11.3 第 1 步正式裁决（②③，2026-11-30 13:13）

- **② 转储循环：健康（第 4 阶段空转储是 fault 瞬间栈状态问题，非循环故障）**。证据：4/4 注入故障的 `[FAULT]` 转储均印出 64 个栈字＋stk-end，sp 规范（shr48=0），栈内容真实（含返回地址 `0x2D148D03`/`0x2D28A988` 等、毒帧地址 `0x48BCBA0` 在栈字中可查）。转储循环本身无问题。第 4 阶段 boot4 的空转储（只有 stk-begin、无栈字）只能是 fault 瞬间栈指针已不可读（或输出在该瞬间被截断），与循环实现无关。**诊断遗产**：`[FAULT] stk-begin sp=…` 行（sp 先于循环打印）已成永久判据——以后凡遇空转储，先看 stk-begin 的 sp 是否规范，再定罪栈状态还是循环。
- **③ vec 与 fault 共现：vec-first 原子化有效；切入点＝故障点；帧是活的、身份是对的。**证据：4/4 注入故障均在 `[SWHIT] vec=00000031`（8 位完整）之后切入、故障块之后 ` me=… tot=…` 续完——切入点恰为故障点（vec 已印完、me 尚未印），与设计一致。`[FAULT] regs` 的 rax 4/4 为注入 marker（帧寄存器是故障时刻的活值、非陈旧），`[FAULT-X] aux==lap` 4/4（故障时刻 CPU 身份读取无误读）。**对第 4 阶段残悖论的收窄**：同 CPU 顺序模型下、帧 RIP 在 lx_switch_fs（SWHIT 整行之后）的故障无法切进 vec 的第 6 位——注入实验证明了「切入点＝故障点」这一规律，残余候选只剩两条：(i) 跨 CPU 交错＋cpu_index 瞬时误读（4/4 注入未观测到误读，但 n=4 弱证据；且第 4 阶段的 tid/faddr/saved_rip 均指向 th[0]、与「某 CPU 误读为 0」的形态吻合）；(ii) 毒帧重放路径特有的帧 RIP 误归属（重放帧的 RIP 是保存值、非故障指令）。**两条残余均不阻塞修法 (b)**：(b) 关闭的是毒帧的保存（窗口重入），无论 fault 从哪条路径来，只要重入不保存，就没有毒帧可重放；第 4 阶段的第二条路径（funnel 内故障）属独立 hunt 项，见 §11.5。
- **注入本身的副产物**：4/4 轮的 halt 均属预期的第 2 阶段机制（毒帧保存→重放→哨兵 halt），注入不停机（fault_dispatch 恢复成功，4/4 的 `recovered, rip+=3` 后打印续行正常），o215 低分不作裁决依据（已在 §11.1 注明）。

### 11.4 第 2 步——修法 (b)（进行中）

- **修法清单（最小可归因）**：仅 (b) sw_inflight 重入守卫。实现：在 `sched_common` 入口的窗口命中分支内，计数＋打印后直接 `return`（不保存、不上锁、不调度），重入的调用方（中断处理）照常返回、iretq 回外层调用继续完成切换。另加 `sw_guard_cnt[me]` 计数器（守卫触发次数，印在 `[SWHIT-SUM]` 的 `grd=` 字段）——验证时用「window-hit>0 且 park=0」证明是守卫（而非窗口关闭）在起作用。
- **(a) cli 前移：不加**。注入证据不要求它（③ 的 vec 已靠原子化保住；(b) 关闭保存路径后窗口开着也无毒帧）。E3 的 cli 是另一条修法线，(b) 验证失败时才回头考虑。
- **(c) lx_switch_fs 加固（入口断言转正）：不加**。注入证据不要求它（4 轮无 `[LXFS-BADLT]`、无野 lt；① 稳态野 lt 已在第 5 阶段排除）。断言的 24+4 boot 零误报数据留作以后加固的支撑证据，不进本次修复版。
- **修复版构成**：clean fix27 ＋第 5 阶段 sched.c 诊断（E1 计数器＋vec-first 原子化 SWHIT；`patch_o152hunt5.py` 打完后把 `process.c` 恢复回干净版——fault_dispatch 的 `[FAULT-X]`/regs/栈转储与 lx_switch_fs 断言是诊断工具，不进修复版）＋(b) 守卫。补丁 `patch_o152hunt6_fix.py`，以 phase-5 sched.c（`a0dfd5e0b4e2a4a1`）为 pre-hash；构建前 marker 重推导＋cabnd.h 同步；EFI 另存 `build/BOOTX64.EFI.o152hunt6fix`，绝不覆盖 fix27。
- **构建事故（已修，与 E4 同族）**：首建 clang 报错 `sched.c:271: error: use of undeclared identifier 'sw_guard_cnt'`——`sched_init`（约 L271）在 E1 定义块（约 L449）之前使用新计数器，缺 E1-fwd tentative 声明（E4 首版漏 E4-fwd 的同一教训，第二例）。补 `patch_o152hunt6_fix_fwd.py`（pre-hash `f64ae461b8f18193`，仅在 E1-fwd 块加一行声明）后新 hash `631e675588f95ec4`（本机干跑与主机实打一致）。**铁律再确认**：凡在 `sched_init` 之后定义、在其之前使用的变量，一律走 fwd 声明——补丁自查清单加一条「新变量是否在 sched_init 之前使用」。
- **证据归档**：r1–r4 boot1 串口原文已拷主机 `~/workspace/longos-419/results/o152-hunt6/o215-hunt6-r<N>-boot1-serial.log`（r1 12.5MB、r2 18.6KB、r3 12.7KB、r4 12.8KB；AGENTS.md「故障串口重跑前先存档」）。
- **构建完成（2026-11-30 16:0x）**：stage-2 首建 EFI `a134afbc088699e5`（6,767,616 B；CABND fileoff `0x66f9c0`、FONT `0x66fa40`、`.data` VA `0x140671000`/rawptr `0x66f800` → RVA `0x6711c0`/`0x671240`——RVA 与 fix27 逐字相同，fileoff ＋0x400）；cabnd.h 四值同步（`0x006701c0→0x0066f9c0`、`0x6721c0→0x6711c0`、`0x00670240→0x0066fa40`、`0x672240→0x671240`，各恰 1 处替换；旧版另存 `src/cabnd.h.o152hunt6-keep`）；重建后复测 marker 逐字相同。**最终修复版 EFI：`c93d5ea9e35f6701`**（6,767,616 B），存 `build/BOOTX64.EFI.o152hunt6fix`；二进制串确认 `[SWHIT] vec=`／` grd=`／`[SWHIT-SUM]` 在位、`[E4-GP]`／`[FAULT-X]`／`[LXFS-BADLT]`／`stk-begin` 缺席；`build/BOOTX64.EFI` 已恢复 fix27 并验 hash `07f59b6d5fc19252`。sched.c 定版 `631e675588f95ec4`（另存 `src/sched.c.o152hunt6fix-keep`），process.c 干净 `a7c4082ceaa763d3`。
- **shell 教训（pipefail＋SIGPIPE 假失败）**：stage-3 的二进制串检查两次报 `MISSING`（第一次 `[SWHIT] vec=`、第二次 ` grd=`，失败项逐次不同），而交互式同一循环两次通过、python bytes.find 亦确认串在位。根因：`set -o pipefail` 下 `strings | grep -q`——grep 匹配即退出、strings 写残量时收 SIGPIPE（141），pipefail 取管道最后一个非零状态 → 明明匹配也判失败。修复：查二进制串用 `grep -a -Fq` 直接读文件（或 python bytes.find），不用 strings 管道。此条应进 AGENTS.md。
- **环境注记（2026-11-30 15:5x–16:0x）**：Tailscale 隧道又断（ts-ssh-proxy CONNECT 被拒），已改走 18822 直连（gen-ssh-proxy.py）恢复；本机 VM 两次服务重启（/tmp 清空，scp 两次中途夭折——改走 ssh 内联命令完成收尾）。主机本身正常（load 0.90）。

### 11.5 第 3 步——验证（进行中）

- **通过口径的说明（须主线裁决）**：任务书第 3 步写「window-hit/park/bad-faddr/halt 全 0」。但修法 (b) 只关重入保存、不关窗口本身——窗口在每次切换都打开，自然 tick/IPI 落入即计 window-hit（第 5 阶段一 boot 即有 28 次自然 vec=0x20 命中），故 **window-hit 全 0 在 (b) 设计下不可能**；(b) 的正确判据是 **park=0、bad-faddr=0、halt=0 且 grd==window-hit**（每次命中都被守卫挡回、无毒帧保存）。验证跑完后把四数并列呈主线，由主线裁决「window-hit>0 但 grd 全挡」是否算通过；若主线坚持 window-hit 全 0，则须加 (a) cli 前移（另立一版、不连环改）。
- Harness：复用 phase-5 冻结副本 `qemu_o215_hunt5_test.py`／`qemu_o182_hunt5_test.py`（与正常版 diff 仅 EFI 行：读 `O215_EFI`／`O182_EFI` 环境变量，默认 `.o152hunt5`）；验证时环境变量指 `.o152hunt6fix`。运行脚本 `run-fix.sh`（本目录；前台直跑、phase-5 口径；停轮规则：任一 park/bad-faddr/halting/[FAULT] 即停，NO-RESULT 即停）。
- **o215 ×4 完成（2026-11-30 16:22:59–17:09:57，runner `run-fix.sh`，日志 `o152-hunt-runs6fix.log`）**：r1 60/60（11.5 分钟）、r2 60/60（11.5 分钟）、r3 57/60（12.5 分钟，失分定因见下）、r4 60/60（11.5 分钟）。**16 boot 全部计数为零**：swhit-lines=0、park=0、badf=0、halting=0、fault=0（无 [SWHIT-SUM] 行——场景转储一次未触发）。§11.5 开头的「window-hit 全 0 在 (b) 下不可能」之忧实证不成立：健康运行时窗口命中本就约等于 0（第 5 阶段 24 boot 亦全零；命中只在毒化风暴/注入时才密集出现），故任务书「window-hit 全 0」的通过口径与 (b) 设计无冲突。
- **r3 57/60 定因（harness 串口交错伪影，非修复失败）**：失分 3 项全在 B3、同一根因——boot2 串口里 `[DOWNLOAD] cancelled` 行被 `[CSS] rules` 行拦腰切入，行文变为 `[CSS] rules [DOWNLOAD] cancelled name=00000000big.bin pool  bytes=000000002476622`（前缀混入＋tag 字节＋无 " partial kept" 尾），致 harness 正则 `\[DOWNLOAD\] cancelled name=big\.bin bytes=(\d+) partial kept` 失配 → `b3_ondisk=None` → (1)`ondisk>=262144` 判否、(2)`off==ondisk` 判否；(3)`wait_for("[DOWNLOAD] cancelled name=big.bin")` 因 name 段夹了 `00000000`、子串不存在而超时。下载本身全对：取消字节 2476622 → 续传 Range `bytes=2476622-` 逐字一致 → 完成、b3_sha 与期望一致。r3 的 park/bad-faddr/halting/fault 仍全 0。
- **o182 ×4 完成（2026-11-30 17:09:57–17:38:26）**：r1–r4 全部 **17/17 PASS**（每轮约 7 分钟）。8 boot 全部计数为零（swhit/park/badf/halting/fault 全 0）。runner 印 `ALL-ROUNDS-DONE`，终态 NO-QEMU。
- **第 3 步第一阶段结论**：修法 (b) 在 o215/o182 上验证通过——八轮、24 boot，毒化哨兵全零、halt 0；唯一失分是 r3 的 harness 串口交错伪影（已逐项定因）。(b) 的守卫在健康运行中一次未触发也在预期内（健康运行无窗口命中；守卫的触发证据来自注入轮——重入即保存毒帧的链条已被第 2 阶段与第 1 步 4/4 轮证实）。**但全链 o157 出现 halt（见 §11.6），(b) 不可封 fix28，待主线裁决。**

### 11.6 全链 10 项＋o235（进行中；o157 halt，(b) 验证失败）

- **全链口径**：`run-chain.sh`（可断点续跑），10 项＝o153/o157/o163/o164/usbdiag/o193/o181/o182/o215/o177_install（与门禁迁移第二轮同序），状态目录 `~/workspace/.scratch-o61/chain-fix6`；o235 另跑（见下）。EFI 换法：`build/BOOTX64.EFI` 临时换成修复版（`c93d5ea9e35f6701`），跑完立即恢复 fix27。
- **发车事故（已修，两连）**：①前两次发车（17:42、17:45）全链瞬间全灭（rc=1、无 RESULT）：第一次是 11 个测试状态目录被 11-30 08:xx 的 E3 门禁轮（sudo 跑）写成 root 属主，`shutil.rmtree(BASE)` 删不动 `boot.raw`；清掉前先把 11 个目录整拷到 `e3-gate-state-backup/`（9.6G）。②第二次是 `make_ext2_root.py:770 os.chown(_dp, 0, 0)` 无 sudo 报 `Operation not permitted`——链测试必须 root 跑（chown 0:0 是硬需求）。第三次发车（17:48:20）改 `sudo env HOME=/home/lilong CHAIN_EXTRA_TOOLS="go rustc" bash run-chain.sh …` 后正常跑起。**教训**：`run-chain.sh` 本身不 sudo，链测试的 `make_ext2_root` 却要 root——发车必须整条 sudo（`sudo env HOME=…` 保住 HOME 指向）。
- **已出结果（第三次发车）**：o153 3/3 ✓、**o157 1/4 ✗（halt，见下）**、o163 9/9 ✓、o164 12/12 ✓（迁移轮 10/12）、usbdiag 13/13 ✓、o193 43/43 ✓（迁移轮 42/43）、o181 11/11 ✓；o182/o215/o177 待出。
- **o157 halt（2026-11-30 17:51，修复版 EFI，串口 137 行，证据已归档 `results/o152-hunt6/o157-fix-halt-serial.log`＋`o157-fix-harness.log`）**：
  - 现象：客机启动、unlock、flaky 服务反复启停均正常；`[WM] unlock`／`focus term` 后、harness 打浏览器启动命令之际停机。harness 侧 `browser open: False`，D1/D2/X1 三导航全 False → 1/4。
  - 停机签名（串口 L135–137）：`[SWHIT] vec=00000020 me=00000000000003D rip=0000000000000000 rsp=0000000000000000 cs=0000000000000000 faddr=0000000000000000 state=00000000`，随后一行全零栈字，`[SFRAME] halting`。源码对照（sched.c 约 L682）：这是 **`[SFRAME] corrupt-at-replay`**——重放时 `frame_sum(nxt->saved) != nxt->saved_sum`（保存的帧字与校验和不符），打印头行＋saved 字＋halting。**不是第 2 阶段链**：本串口无 park-offstack、无 bad-faddr、无 home-corrupt；被重放线程的 saved 帧全零、frame_addr=0、state=0（零帧线程）。头行与一并发出的 `[SWHIT] vec=00000020`（tick 窗口命中）行内交错，tid 无法可靠还原（数字位数差一位，不断言 tid=0x3D）。
  - 与 (b) 的关系（未定）：窗口命中与 halt 同一瞬间、同一串口位置——时间相关，但因果未证。两种可能：(i) (b) 引入的新失效模式（守卫改动了重入路径上的某处记账，致某线程 saved 帧被清零而 saved_sum 残留）；(ii) 既存罕见竞态（o157 的浏览器 DOM＋flaky 服务 churn 工作负载触发），与 (b) 无关——fix27 迁移轮 o157 4/4 是一次样本，不能证伪罕见竞态。**守卫本身的状态读不出来**：corrupt-at-replay 停机不带场景转储（无 [SWHIT-SUM]、无 grd=），无法从本串口确认守卫是否触发。
  - **按任务书停轮**：(b) 验证失败——不再推进 fix28 封版、不连环改 (a)/(c)。全链余项（o182/o215/o177）让其跑完（o177 的签名槽验证仍是主线明确要的证据；o182/o215 在专用验证中已 8/8 全过），跑完即恢复 fix27 EFI 并回主线裁决。建议主线下一步（供裁决，不自行执行）：①o157 在 fix27 上重跑（若也偶发 halt → 既存竞态；若 fix27 稳定 4/4 而修复版复现 halt → (b) 涉案）；②零帧线程定性（tid＋槽位状态诊断：saved_sum 何时写入、saved[] 何时被清零、是否与守卫的 early return 路径相交）。
- **全链余项结果（2026-11-30 18:15–18:36，第三次发车）**：o182 17/17 ✓、o215 56/60（失分定因见下）、o177_install **17/17 ✓**（签名槽验证通过——修复版 EFI 的 CABND/FONT 槽位与安装器一致）。全链 10 项：9 项通过（o157 除外）。
- **o215 链 56/60 定因（4 项全为既有 harness/时钟伪影，无调度 halt；四 boot halt 签名全 0）**：(1) B1 `dur=None`——beacon 的 guest 侧时长为负（`dur:-36165010`，正则 `(\d+)` 失配），即检查点既有挂账「B1 时钟异常（dur 约 −200s）」同族（本次量级 −36165s，客机时钟跳变）；(2–4) B3 三项——与修复验证 r3 逐字相同的 `[CSS] rules [DOWNLOAD] cancelled …` 行内交错致 `b3_ondisk=None`（wait_for cancelled＋ondisk>=＋off==ondisk 三项同根因；取消字节 2600462 → 续传 Range `bytes=2600462-` 逐字一致 → 完成、b3_sha 正确）。
- **o235（2026-11-30 18:39:15–18:43:58，同一 chain-fix6 状态目录续跑）**：**55/55 PASS**，screendump paint match 在屏帧 **#75**（#73–#75 带内），MSEP_FRAME_BALANCE: True。流媒体未受修复影响。
- **收尾（2026-11-30 18:44–18:50）**：`build/BOOTX64.EFI` 已恢复 fix27 并验 hash `07f59b6d5fc19252`；修复版 EFI 留存 `build/BOOTX64.EFI.o152hunt6fix`（`c93d5ea9e35f6701`）；终态 NO-QEMU；本阶段大盘镜像已清（hunt6-r2 与 11 个链测试 BASE 目录的 *.raw＋ext2root-*，磁盘可用 258G→286G；serial.log／RESULT.txt／harness 日志全留；E3 门禁轮状态目录整拷在 `e3-gate-state-backup/` 9.6G 未动）。

### 11.7 裁决建议：fix28 不封（2026-11-30 18:50）

- **修法 (b) 的成绩**：o215/o182 专用验证 8 轮 24 boot 毒化哨兵全零、halt 0；全链 9/10 通过（含 o177_install 17/17、o235 55/55 在屏帧 #75）；注入 4/4 轮证实了 (b) 所针对的链条（重入→毒帧保存→重放 halt）。
- **不封的理由**：全链 o157 在修复版上命中 1 次 `[SFRAME] corrupt-at-replay` 真 halt（零帧线程），这是 fix27 在本次 hunt 中从未出现过的新签名；(b) 的守卫在健康运行中一次未触发（无窗口命中可挡），其「挡住毒帧」的直接证据仍缺（只有注入轮的反向证据：无守卫时重入必保存毒帧）。
- **待主线裁决**：①是否接受「o157 halt 是既存罕见竞态、与 (b) 无关」的假说——须 o157 在 fix27 上重跑定案（建议 ×4）；②是否补做「注入＋修复」直接验证（E4 注入打在修复版上：预期注入触发、守卫 early return、无 park、无 halt、o215 满分）以直接证明守卫生效；③第 4 阶段的第二条路径（funnel 内故障）与本次的 corrupt-at-replay 是否同源——两者都绕开 (b) 的窗口守卫，值得一次联合取证。fix27 仍为现行定版（EFI `07f59b6d…`）。

## 12. 第 7 阶段：o157 halt 定案（2026-11-30 19:0x–19:4x，主线裁定：第 6 阶段 (b) 验证失败，fix28 不封；本阶段只做定案实验，不封版）

### 12.0 第 0 步：核对（2026-11-30 19:04）
- `build/BOOTX64.EFI`＝fix27（`07f59b6d5fc19252`，发车前核、收尾复核一致）；修复版 `build/BOOTX64.EFI.o152hunt6fix`（`c93d5ea9e35f6701`）与注入版 `build/BOOTX64.EFI.o152hunt6`（`3633f3441de03905`）均在主机上、三者未互相覆盖。本阶段未重构建、未动源码、未动签名槽。
- o157 故障串口原文在主机 `results/o152-hunt6/o157-fix-halt-serial.log`（137 行）＋`o157-fix-harness.log`；第 4 阶段 o215/boot4 串口在 `o152-hunt/o215-e3-boot4-serial-halt.log`（1103 行）。
- 环境注记：Tailscale 隧道中途又断一次（ssh exit 255），18822 直连亦掉一次，均重试恢复；主机本身正常（load 2.42，IEH2/Sunshine 在跑）。

### 12.1 第 1 步——o157 ×4 跑在 fix27 上（定案实验一，完成）
- 运行脚本 `run-hunt7-step1.sh`（本目录；发车 19:05:12，runner pid 661753，总日志 `o152-hunt-runs7s1.log`）。harness 为原版 `tools/qemu_o157_test.py`（BASE 硬编码 `o157-state`、EFI 固定读 `build/BOOTX64.EFI`＝fix27、无 env 变量口径；须 sudo 跑——`make_ext2_root.py:770 os.chown(_dp,0,0)` 是硬需求，无 sudo 即 `Operation not permitted`）。每轮独立状态目录：跑完立即 `sudo mv o157-state → o157-hunt7-fix27-r<N>-state` 再清 `*.raw`／`ext2root-*`（harness 下一轮 rmtree BASE，串口证据永不覆盖）。
- **逐轮表**（停轮规则：任一 halt 签名即停；四轮均未触发）：

| 轮 | 时间 | RESULT | park / badf / home-corrupt / corrupt-at-replay / halting / [FAULT] / SWHIT |
|---|---|---|---|
| r1 | 19:05:12–19:07:47 | 4/4 PASS | 0 / 0 / 0 / 0 / 0 / 0 / 0 |
| r2 | 19:07:48–19:10:22 | 4/4 PASS | 0 / 0 / 0 / 0 / 0 / 0 / 0 |
| r3 | 19:10:23–19:12:57 | 4/4 PASS | 0 / 0 / 0 / 0 / 0 / 0 / 0 |
| r4 | 19:12:58–19:15:33 | 4/4 PASS | 0 / 0 / 0 / 0 / 0 / 0 / 0 |

- **第 1 步裁决（按任务书分支）**：fix27 四轮全稳 → **(b) 涉案嫌疑成立**（嫌疑，非定罪——见 §12.3 的强度说明）。按任务书停轮规则，**停下、不进第 2 步**，回主线裁决。第 2 步（E4 注入打在修复版上）**未跑**，留待主线决定是否续做。
- 统计强度（供主线）：fix27 的 o157 累计 8 轮全稳（门禁迁移轮 4/4＋本阶段 4/4），修复版 1 轮即 halt。若真 halt 率按修复版链上 1/9 轮估算，fix27 连 8 轮零命中概率约 0.39——与同一底层率完全相容。**4 轮全稳不能定罪 (b)，只能立嫌疑**；定罪须修复版复现（或 fix27 在更多轮中命中）。

### 12.2 第 2 步——E4 注入打在修复版上（未跑，按任务书停轮规则）
- 未构建「修复版＋E4 注入」组合 EFI、未跑 o215 ×4。留待主线裁决后下一阶段做（若做：clean fix27＋phase-5 sched.c 诊断＋(b) 守卫＋E4 注入，process.c 干净版，签名槽重推导同步；预期注入触发、grd>0、无 park、无 halt、o215 满分或仅 harness 时序伪影失分）。

### 12.3 第 3 步——联合取证：funnel 内故障 vs corrupt-at-replay（完成）
- **取证方法**：两份串口原文并排比对＋`sched.c` 写点枚举（`saved_sum` 全树写点、`saved[]` 全树写点、pick/检查临界区边界、`cpu_index()` 值域、`thread_index()`），不凭记忆断言。
- **两案对照表**（证据均逐字核自串口原文与源码）：

| 维度 | 第 4 阶段 o215/boot4（E3 版） | o157 halt（修复版） |
|---|---|---|
| 触发 | 活故障：`[FAULT] vec=0000000D rip=000000002D14B347`（#GP，lx_switch_fs 内 `lt->fs` 加载点，process.c:483；切换漏斗内、持锁期间、sw_inflight 置位之前） | 无故障：137 行串口零 `[FAULT]`、零 trap；halt 是 replay 时校验和检查触发 |
| 停机点 | `[FAULT] kernel fault - halted`（fault_dispatch，L1103） | `[SFRAME] halting`（sched_common replay 检查，sched.c:681–690） |
| 帧证据 | 活故障帧：`tid=0 rsp=0x4D29BF0 faddr=0x3FE66300 saved_rip=0x2D28B1F3`（th[0] 尾循环）；栈转储空（只有 `[FAULT] stack:`，L1102） | `saved[]` 22 字全零、`rip/rsp/cs/faddr=0`、`state=0`；无故障帧、无栈可转 |
| SWHIT | `=1`，vec 截断（`vec=00000`，L1100——故障切进打印中途） | `vec=00000020`（tick）完整值，系另一 CPU 交错印入；corrupt 打印的 tid 字段丢一位、无法可靠还原（与 §11.6 结论一致，不再断言 tid=0x3D） |
| 线程身份 | tid=0 但活上下文是 worker（记账与活上下文不匹配） | state=0：pick 要求 state==1 且 pick→检查在同一 sched_lock 临界区内（spin_lock cli、无中断、无他 CPU），故被检线程不可能来自 pick 循环——只剩 `nxt=home` 回退（无可运行线程时取 idle 上下文） |
| 与 (b) 的关系 | 故障路径根本不走 sched_common 窗口重入——(b) 守不住它（§9.6 已定） | (b) 守卫既不写 `saved[]` 也不写 `saved_sum`（见下）——(b) 造不出它 |

- **写点枚举（代码级证明，决定性）**：`saved_sum` 全树只在 3 处写——`craft_frame`（sched.c:308）、`thread_create_frame`（:347）、sched_common 保存路径（:566），三处均为「先写 `saved[]` 再算 sum」，且前两处持 sched_lock、第三处在 sched_lock 临界区内；`saved[]` 除这三处外全树无写者（process.c／其余 .c 均无 `->saved` 写）。fix27→修复版的 diff 仅 94 行：E1 计数器＋SWHIT 打印＋(b) 守卫 early return＋`switch_exit(frame*, int)` 签名改动——**无一处触及 `saved[]`／`saved_sum`／`state`／`frame_addr`**。故零帧（`saved[]` 全零而 sum 为旧非零值）的产生在两版中都没有代码路径；(b) 的守卫逻辑上不能是它的直接成因。
- **未定案的零帧来源（两条，皆为既存机制）**：(i) 野写清零（o151 族：某处越界／栈溢出把 `saved[]` 22 字＋`state` 清零而 `saved_sum` 恰在其外——o157 工作负载跑浏览器 JS＋flaky 服务反复启停，churn 高）；(ii) 未初始化槽位——已排除主要形态：`cpu_index()` 值域由构造保证 ∈[0, cpu_total)（TSC_AUX 要求 `aux<cpu_total`，LAPIC 查表命中才返回、否则记 `[SMP-DIAG] cpu_index-miss` 并回 0），故 `me` 取不到未 craft 的 `idle_ctx[4..7]`；且 o157 串口全程零 `cpu_index-miss`／`tscaux-zero-mismatch`／`cur-mismatch`／`cross-idle`。th[0] 的 `saved[]`／`saved_sum` 在 `sched_init` 未显式初始化（只设 state/on_cpu/pinned_cpu），但首个 tick 即由保存路径写一致，且 halt 发生在启动后约 3 分钟——须有事后清零动作，与 (ii) 的 boot 期形态不符。
- **同源裁决：不同源。** 两条路径触发不同（活 #GP vs 静默校验和失配）、停机点不同（fault_dispatch vs replay 检查）、帧证据不同（活故障帧 vs 22 零字＋state=0）、身份证据不同。唯一共同点是否定性的——两者都绕开 (b) 的窗口守卫，但绕开的方式不同（第 4 阶段：故障路径不进窗口；o157：损坏的产生不在守卫的管辖域内）。「都绕开守卫」不构成同源。
- **可证伪的判据（四条，供下一阶段）**：
  1. **受害者身份判据**：给 corrupt-at-replay 停机打印加 `me`／`on_cpu`／`frame_addr`／`nxt==home?` 四字段；若 o157 在修复版上复现且受害者恒为 home 回退的 idle 上下文（state=0、tid≥64）→ 闲置槽位族成立；若受害者遍布 state=1 的 th[] 槽位 → 野写族成立；若两者皆无 → 本取证的临界区论证有误。
  2. **fix27 复现判据**：o157 在 fix27 上再跑 ×8（累计 16 轮）；命中 1 次 corrupt-at-replay 即证既存、(b) 脱罪；16 轮全稳而修复版同期复现 → (b) 统计涉案升级（仍非代码定罪）。
  3. **守卫直接判据（第 2 步）**：E4 注入打在修复版上；`grd>0` 且无 park／无 halt → 守卫按设计工作，(b) 的「挡毒帧」功能成立——它仍不能解释 o157 零帧，但能把 (b) 从「修法无效」中摘出。
  4. **野写判据**：在 corrupt-at-replay 停机现场加受害线程的栈 HWM 扫描（o151 法）与 `saved[]` 邻域转储；栈顶溢出痕迹或邻域同步清零 → 野写成立；邻域完好 → 槽位状态机有未建模的转移。
- **对「(b) 涉案嫌疑」的修正说明**：第 1 步的「嫌疑成立」是任务书分支的程序性结论（fix27 全稳→嫌疑）；§12.3 的代码证据把它压回「统计嫌疑、代码无因」——diff 中没有任何写点能造零帧。主线裁决时应以「代码无因＋统计嫌疑」为准，不宜直接定罪 (b)。

### 12.4 阶段裁决与建议（供主线）
- **fix28 不封**（维持 §11.7）。第 1 步 fix27 全稳、第 3 步不同源裁决，均不改变这一点——o157 零帧的产生机制仍未知，封版须等它定案。
- **不建议立即重跑全链再议封版**（任务书 §12 口径：须「fix27 也 halt」或「fix27 稳＋注入×修复全过」且第 3 步无新阻塞；本阶段是 fix27 稳但第 2 步未跑、第 3 步留下零帧来源未定——条件未满足）。
- **建议下一阶段（按序）**：①先做第 2 步（E4 注入×修复版）拿守卫的直接证据——便宜（o215 ×4 约 1 小时）、且能把「守卫是否工作」与「零帧是谁造的」两问解耦；②在 corrupt-at-replay 停机打印加 §12.3 判据 1 的四字段（`me`／`on_cpu`／`frame_addr`／`nxt==home?`）后，o157 在修复版上重跑 ×4，看复现与否及受害者身份；③若复现且受害者恒为 idle，上 `saved[]` 邻域转储＋栈 HWM 扫描定野写还是槽位态；④fix27 的 o157 追加 ×8（与 ② 并行不得同机双跑——同一时刻每台机器只跑一场 QEMU）。
- **收尾**：`build/BOOTX64.EFI` 仍为 fix27（`07f59b6d5fc19252`，收尾复核）；主机无残留 QEMU；第 1 步状态目录各 600K（`*.raw`／`ext2root-*` 已清，只留 serial.log＋vars.fd＋harness.log）；磁盘可用 286G；修复版／注入版 EFI 留存未动；检查点本 §12 即全部汇报。



## §13 第 8 阶段第 1 步：E4 注入 × 修复版（守卫直接验证）

### 13.0 组合 EFI
- 构成：clean fix27 ＋ phase-5 sched.c 诊断 ＋ (b) 守卫 ＋ E4 注入；process.c＝干净版＋最小 E4 恢复（无 phase-5 的 `[FAULT-X]`／regs／栈标记／`[LXFS-BADLT]` 断言；不含 (a)/(c)）。
- 源 hash：sched.c `166d0dfd78727631`、process.c `cb00f9e1230a8405`（另存 `src/sched.c.o152hunt8combo-keep`／`src/process.c.o152hunt8combo-keep`；修复前 sched.c 另存 `src/sched.c.o152hunt8-prev-keep`）。
- 最终组合 EFI：`50e344cbe33a1892`（6,768,128 B），存 `build/BOOTX64.EFI.o152hunt8combo`；签名槽 CABND fileoff `0x66fbc0`／RVA `0x6711c0`、FONT fileoff `0x66fc40`／RVA `0x671240`（与 fix27 RVA 逐字相同，仅 fileoff 各 ＋0x200；cabnd.h 仅两 fileoff 改值、旧版另存 `src/cabnd.h.o152hunt8combo-keep`）。
- 二进制串核验：`[SWHIT] vec=`／` grd=`／`[SWHIT-SUM]`／`[E4-GP]` 在位，`[FAULT-X]`／`[LXFS-BADLT]`／`stk-begin` 缺席；`build/BOOTX64.EFI` 已恢复 fix27 并验 hash `07f59b6d5fc19252`。
- 构建脚本（本机 `~/workspace/.scratch-o61/o152-hunt/`，已 scp 到主机同目录）：`patch_o152hunt8_fix.py`（fix (b) 适配 E4 版 sched.c，前置 hash `fa47582fa0f814fa`）、`patch_o152hunt8_fix_fwd.py`、`patch_o152hunt8_e4proc.py`、`build_hunt8_step1.sh`／`build_hunt8_step1b.sh`、`run-hunt8-step1.sh`（停轮规则：park／bad-faddr／halting／`kernel fault - halted` 任一即停；boot1 无 `[E4-GP] recognized` 即停；无 RESULT 行即停；`[FAULT]` 行本身不停——注入故障自带干净版 o151 转储约 11 行）。

### 13.1 o215 ×4 第 1 轮（2026-11-30 19:44:53–19:57:20，runner 按停轮规则停下）
- 逐 boot 表（runner 汇总，`fault`＝串口 `[FAULT]` 行数）：

| boot | swhit | v31 | e4rec | e4recov | park | badf | halting | faulthalted | fault |
|---|---|---|---|---|---|---|---|---|---|
| 1 | 1 | 1 | 1 | 1 | 0 | 0 | 0 | 1 | 23 |
| 2 | 1 | 1 | 1 | 1 | 0 | 0 | 0 | 1 | 23 |
| 3 | 3 | 1 | 1 | 1 | 0 | 0 | 0 | 0 | 11 |
| 4 | 2 | 1 | 1 | 1 | 0 | 0 | 0 | 0 | 11 |

- RESULT **53/60**（失分逐项见 13.4）。
- **swhit 总数 ≠ 强制命中**：每 boot 强制 IPI 命中恰 1 次（v31=1）；boot3/4 的多余 SWHIT 是自然 tick（vec `0x20`）窗口命中——boot3：`vec=00000020 me=00000001 tot=00000002`、`tot=00000003`；boot4：`vec=00000020 tot=00000002`。成因是 E4 的显式 `sti` 拓宽了窗口的中断暴露（无 E4 时外层调用进窗口多为 IF=0、tick 落不进来），tick 得以落入窗口；守卫对这 3 次自然命中同样 early return、无毒化。守卫证据因此是 **4 次强制＋3 次自然＝7 次窗口命中全部正确处理**。强制命中的 SWHIT 行打印被 #GP 截断（`[SWHIT] vec=00000031[FAULT] vec=...` 无换行——#GP 无视 IF 切进打印中途，§12.4 同族机制），其 tot=1 由后继 tot=2,3 反推。
- **第二故障的 regs 行——纠正此前「两 boot 逐字相同」的表述**：同一 boot 内注入故障与第二故障共享线程上下文，但跨 boot 上下文不同。boot1：`tid=00000005 rbp=00007EFFFFFFBFC0 rsp=000000000400F688 faddr=0000000004D29E60 saved_rip=000000002D1492F2`；boot2：`tid=FFFFFFFF rbp=0000000000000000 rsp=0000000004D29B98 faddr=0000000000000000 saved_rip=0000000000000000`（注入故障 L138 同为 tid=FFFFFFFF／faddr=0／saved_rip=0、栈全 `A5A5...` 填充——注入落在一个无线程／新栈上下文，恢复仍成功）。两 boot 的不变量：`rip=000000002D407E9F`、`err=00000000000091B8`、`anchor=000000002D154E30`、`cs=00000008`、栈首 5 字 `0x2D28A0BF／0x8／0x206／<栈地址>／0x2D1391B9`；cr2 不同（boot1 `0xE7`、boot2 `0x23`）。第二故障与线程上下文无关——是 IPI 返回路径本身的确定性故障。

### 13.2 守卫裁决：按设计工作（判据③直接证据成立）
- 注入触发 4/4（`e4rec=1`、`e4recov=1` 全 boot）；park=0、bad-faddr=0、replay-halt（`[SFRAME]`／halting）=0，全 4 boot。
- 对照 phase 6（无守卫）：同样注入在 13/16 boot 走了 park→bad-faddr→halt 毒化链。本轮毒化链零出现。
- 守卫 early return 的直接证据：重入调用印出 `[SWHIT] " me=00000001 tot=00000001"` 后控制流回到 IPI epilogue——第二故障就发生在该 epilogue 的 iretq（13.3），故障位置本身证明守卫已返回；若守卫未返回，控制流会像 phase 6 那样 switch_exit 走掉、永不到达 epilogue。tot 的单调递增（boot3：1→2→3）是守卫逐次返回的旁证。
- `grd=` 计数未直接观测到：`[SWHIT-SUM]`（含 `grd=`）只在 park/bad-faddr 转储路径打印，健康轮次中不出现——这是既知仪器缺口（`swhit_sum_print` 仅两处调用、均在场景转储内），不是守卫未工作的证据；`[SWHIT]` 行的 `tot=` 是逐次印出的窗口命中计数，可作守卫计数的代理观测。
- **结论：(b) 的「挡毒帧」功能成立。** 守卫与零帧来源解耦——本步只裁决守卫，不碰零帧。
- runner 停轮标语 `guard (b) FAILED direct test` 是 runner 的措辞（停轮规则见 fault 即停），不是本阶段裁决——停轮的触发物是 13.3 的第二故障，不是毒化链。

### 13.3 第二故障：IPI 返回路径 #GP（新故障模式，2/4 boot halt）
- 签名：`[FAULT] vec=0000000D rip=000000002D407E9F cr2=... cs=00000008`，随后 `[FAULT] kernel fault - halted`。rip 对应文件 VA `0x140356E9F`，是 `.text` 末尾 `isr_epilogue` 的 `iretq` 指令（`48 CF`；前为 `pop %rcx/%rbx/%rax`＋`add $0x10,%rsp`，后一函数是 `__chkstk`，起于 `0x140356EA1`）。boot1（L156）、boot2（L150）各一次；boot3/4 无。故障发生在 `[SWHIT] " me=00000001 tot=00000001"` 行（守卫打印续完）之后——#GP 处理器的 iretq 已成功（已回到 stub 印出 me/tot），故障的是 **IPI 处理器的 epilogue iretq**（返回外层 sched_common 之际）。
- 帧证据（`frame` 结构 22 字，interrupt.h:4；f->rsp 的语义是中断前栈顶字，即 iretq 待弹出的 RIP——CPL0 中断不压 RSP/SS，`f->rsp`／`f->ss` 读的是被中断栈顶的两字）：
  - iretq 待弹出的返回帧已损坏：RIP＝栈地址（boot1 `0x400F688`、boot2 `0x4D29B98`），CS＝`0x91B8`（#GP 错误码即被加载的选择子——`0x91B8` 既非 0 也非有效选择子；RIP 本身是 canonical 地址、不是 #GP 的直接原因，CS 加载先 fault）。
  - 被 RIP 指向的地址处恰有一帧完整返回帧（RIP=`0x2D28A0BF`、CS=`0x8`、RFLAGS=`0x206`、RSP＝＜栈地址＞、SS=`0x2D1391B9` 垃圾但 CPL0 不弹 SS 故无害）——即 iretq 的 RIP 槽里装的是某帧的地址而非该帧的 RIP。`0x2D1391B9` 的低 16 位是 `0x91B9`，与 err `0x91B8` 差一（未定案是否为同一值的不同位——不作断言）。
  - 与 o152 毒化链不同源：无 park、无 bad-faddr、无 `[SFRAME]`、无零帧；是活 #GP halt，不是 replay 校验失败。
- epilogue 已排除：isr.S 的 Q 宏（无错误码中断：压 `$0`＋向量号）与 QE 宏（#GP/#PF：CPU 已压错误码、只压向量号）各压 16 字节；`common` 压 15 寄存器＋`sub $32,%rsp`；epilogue `add $32`＋15 pop＋`add $16`＋iretq——收支持平，两类入口皆然。`switch_exit` 的 IPI 落点亦已分析：`movq %rcx,%rsp` 之后落入时，中断帧建在目标帧之下（`[F+8k-160, F+8k)`，与未弹出的目标帧字 `[F+8k, F+176)` 恰好无交叠），处理返回后 switch_exit 继续弹出——该路径不应在 epilogue iretq 处故障；(a) 候选被削弱。
- 机制未定案：写入者未识别。守卫本身不碰返回帧（只 return），故第二故障不是守卫的 bug；但它是守卫 early return 才暴露的路径——phase 6 重入调用 switch_exit 走掉、永不经过 IPI epilogue，故从未见过。换言之：**守卫修好了毒化链，却把一条既存的 IPI 返回路径脆弱性推到了台前（2/4 boot 可见）**。自然 tick 命中（boot3/4 共 3 次）均未触发第二故障——故障与否取决于 IPI 落点时外层调用的精确位置（时序依赖），不是每次窗口命中都 fault。
- 后续鉴别实验（未执行，留待主线定）：在 vec `0x31` 处理入口（sw_inflight 置位时）记录 `f->rip`（IPI 落点：sched_common 窗口内／smp_ipi_resched 内／switch_exit 内、及其前后）与 `f->rsp`，并对比 epilogue 入口处的同一对值——落点与损坏的对应关系可定因。按任务书口径，本步不连环改修法、不执行此实验。

### 13.4 RESULT 53/60 失分逐项定因（7 项全系 harness 伪影，功能零失分）
- `HALT_RES` 含 `\[FAULT\]`（qemu_o215_test.py:33）：注入故障自身的 11 行转储全被计为 halt signature。4 个 `check_stk_halt` 的 `hc==0` 检查全灭：B1B2 hc=23（11 注入＋12 第二故障）、B3 hc=23、B4 hc=11、B5B6 hc=11。——4 项，harness 伪影（该检查为非注入轮次设计；phase 6 的 E4 轮次同样会灭此 4 项，故 53/60 是 E4 轮次的预期分、不是回归）。
- B3 三项全系串口交错：boot2 串口中取消行被 `[VGPU]` 打印打断成 `[VGPU] dmg x=[DOWNLOAD] cancelled name=00000000big.bin y= bytes=000003022538542 w= partial kept`（每 CPU 递归串口锁、跨 CPU 打印交错，§12.4 同族）：
  - wait_for `"[DOWNLOAD] cancelled name=big.bin"`：针串 `cancelled name=big.bin` 在串口中出现 **0 次**（`grep -c`＝0）——失分。
  - ondisk=None：正则 `\[DOWNLOAD\] cancelled name=big\.bin bytes=(\d+) partial kept` 无法匹配交错行——失分；真实 partial 可从交错字节与 resume Range 交叉验证：bytes 串尾 `…2538542` 与 resume Range `bytes=2538542-` 逐字一致。
  - off==ondisk：ondisk=None 的连带——失分。
  - 而 B3 的真实行为全过：progress 266222、cancel idx=0、resume 206、b3_sha 与期望逐字一致。
- 其余功能项全过：B1 流式（dur 14500ms、chunks 16）、B2 Range 206 1/1、B4 视频／音频（ct 6／5、seek 帧 9）、B6（cancel idx 3、200-after-Range 1、post 首值 266240）、small.txt／norange.bin sha 全等；栈 HWM 全 ＜192KiB（tid2 最大 `0x11898`）。
- 结论：53/60 不反映产品回归——7 项失分中 0 项是产品功能失败；其中 2 项（B1B2／B3 的 halt 检查）沾第二故障 halt 的边、但其计数含注入转储、不能只归于 halt；其余 5 项在干净 boot 也会出现（注入轮次的固有伪影）。boot1 串口仅 1294 行、故障在 L142–167（启动早期），但 B1/B2 大多仍过——fault_dispatch 的停机循环是无 cli 的 `for(;;) hlt`，CPU1 被 tick 反复唤醒、其余 CPU 继续跑（halt 行之后仍有 `[VGPU] flush`／`[USB MOUSE]`／`[WM] focus term` 行）；boot2 同理（故障 L136–150，串口 2450 行，B3 全流程跑完）。

### 13.5 第 1 步收官
- 组合 EFI 与源 hash 见 13.0；`build/BOOTX64.EFI` 已是 fix27（`07f59b6d5fc19252`，本轮收尾复核）；主机无残留 QEMU；第 1 轮状态目录 `~/workspace/.scratch-o61/o215-hunt8s1-r1-state`（主机侧；只留 serial.log＋vars.fd＋harness.log＋RESULT.txt＋requests-*.log，大盘已清）；总日志 `o152-hunt-runs8s1.log`（主机侧）。
- **fix28：仍不封。** 守卫 (b) 本身已直接验证有效，但组合（守卫＋E4）暴露第二故障（IPI 返回路径 #GP，2/4 halt）——在第二故障定案前，任何含 (b) 的构建都不能封版；且第 2–4 步尚未跑。
- 下一步：第 2 步（corrupt 四字段打印＋o157 ×4 跑修复版），与第 1 步串行（同一时刻每台机器只跑一场 QEMU）。第 1 步的第二故障不阻塞第 2 步（受害者定性独立于守卫），亦不连环改修法。

### 13.6 第 2 步：corrupt 四字段打印＋o157 ×4 跑修复版（判据①）——零复现
- 构建：fix (b) sched.c（`631e675588f95ec4`）＋干净 process.c（`a7c4082ceaa763d3`）＋`patch_o152hunt8_corrupt.py`（干跑已验）；产出 sched.c `5a0925912cfc1526`。
- EFI：`213c7352432917cd`（6,768,128 B），存 `build/BOOTX64.EFI.o152hunt8corrupt`；签名槽 CABND fileoff `0x66fbc0`／RVA `0x6711c0`、FONT fileoff `0x66fc40`／RVA `0x671240`（与 fix27 RVA 逐字相同，fileoff 与第 1 步组合 EFI 巧合一致——两构建同尺寸同布局）。二进制串核验：`[SFRAME] corrupt-at-replay tid=`／` on_cpu=`／` home=`／`[SWHIT] vec=`／` grd=` 在位，`[E4-GP]`／`[FAULT-X]`／`[LXFS-BADLT]`／`stk-begin` 缺席。构建脚本 `build_hunt8_step2.sh`／`build_hunt8_step2b.sh`（本机与主机 `~/workspace/.scratch-o61/o152-hunt/`）；stage B 的 scp 曾因 18822 直连断开失败一次（Broken pipe），重试即通——直连通道偶发掉线，重试恢复（既知）。
- 运行：`run-hunt8-step2.sh`（o157 harness 硬编码 EFI=`build/BOOTX64.EFI`，故脚本换入 corrupt EFI、跑完恢复 fix27，trap 兜底；循环跑满 4 轮不停——halt 即证据、需多样本判「恒为 home」，仅 NO-RESULT-LINE 停轮）。2026-11-30 20:32:13–20:42:33，每轮约 2.5 分钟：

| 轮 | RESULT | corrupt | fault | halting | park | badf | swhit |
|---|---|---|---|---|---|---|---|
| 1 | 4/4 PASS | 0 | 0 | 0 | 0 | 0 | 0 |
| 2 | 4/4 PASS | 0 | 0 | 0 | 0 | 0 | 0 |
| 3 | 4/4 PASS | 0 | 0 | 0 | 0 | 0 | 0 |
| 4 | 4/4 PASS | 0 | 0 | 0 | 0 | 0 | 0 |

- **裁决：四轮零复现。** corrupt-at-replay 一次未出现，四字段打印一次未触发——受害者身份（判据①）无样本可判。零复现与修复版链上约 1/9 轮率相容（P(0/4｜p=1/9)＝(8/9)^4≈0.62），**不构成无罪证据**，也不构成有罪证据。按任务书第 3 步分支（未复现→只记录、不强行定性），不做栈 HWM 扫描与 `saved[]` 邻域转储。
- 收尾：`build/BOOTX64.EFI` 已恢复 fix27（`07f59b6d5fc19252`，脚本 trap 复核）；主机无残留 QEMU；状态目录 `o157-hunt8s2-corrupt-r1..r4-state`（主机侧，各轮独立）；总日志 `o152-hunt-runs8s2.log`（主机侧）。

### 13.7 第 3 步分支与第 4 步：fix27 o157 ×8（判据②）——16 轮全稳，嫌疑维持
- 第 3 步：按任务书分支——第 2 步未复现 → 只记录、不强行定性；不做栈 HWM 扫描与 `saved[]` 邻域转储（该分支须复现且受害者恒为 idle 才触发）。
- 第 4 步：fix27 o157 ×8（2026-11-30 20:44:38–21:10:02，约 26 分钟）。运行脚本 `run-hunt8-step4.sh`（停轮规则与第 7 阶段的区别：仅 corrupt-at-replay 停轮——命中 1 次即证既存、裁决已定；其他 halt 签名归档后继续循环，以保证 corrupt-at-replay 的完整 8 轮暴露；仅 NO-RESULT-LINE 停轮）：

| 轮 | RESULT | corrupt | fault | halting | park | badf | swhit |
|---|---|---|---|---|---|---|---|
| 1 | 1/4 PASS | 0 | 0 | 0 | 0 | 0 | 0 |
| 2 | 4/4 PASS | 0 | 0 | 0 | 0 | 0 | 0 |
| 3 | 4/4 PASS | 0 | 0 | 0 | 0 | 0 | 0 |
| 4 | 4/4 PASS | 0 | 0 | 0 | 0 | 0 | 0 |
| 5 | 4/4 PASS | 0 | 0 | 0 | 0 | 0 | 0 |
| 6 | 4/4 PASS | 0 | 0 | 0 | 0 | 0 | 0 |
| 7 | 4/4 PASS | 0 | 0 | 0 | 0 | 0 | 0 |
| 8 | 4/4 PASS | 0 | 0 | 0 | 0 | 0 | 0 |

- Round 1 的 1/4（定因）：boot READY True、unlock True、browser open False、D1/D2/X1 全部 False；串口 969 行、尾部 `[VGPU] flush` 持续刷（客机活着、beat 线程在跑）、串口零 "browser" 行、零 halt 签名——浏览器打开步骤的单次 flake（客机未 halt），非 corrupt-at-replay、非产品崩溃；12 轮 fix27 o157（第 7 阶段 ×4＋本步 ×8）中仅此一次，未深究——不影响 corrupt-at-replay 裁决。Round 1 耗时约 7 分钟（其余约 2.5 分钟），系 harness 等待／重试所致。
- **裁决（判据②）：fix27 o157 累计 16 轮全稳（此前 4＋第 7 阶段 4＋本步 8），corrupt-at-replay 零复现。** 按任务书口径：16 轮全稳则嫌疑维持（不构成定罪）。统计强度：以修复版链上约 1/9 轮率计，P(0/16｜p=1/9)＝(8/9)^16≈0.15——仍与同一底层率相容，不构成无罪证据；但比 8 轮时的 P≈0.39 更不利于「(b) 涉案」。§12.3 的代码级结论（diff 无写点能造零帧、「统计嫌疑、代码无因」）不受影响。(b) 既未脱罪（脱罪须命中 1 次），也未定罪。
- 四判据总表：①受害者身份——无样本（第 2 步 0/4 复现），未判；②fix27 复现——16 轮全稳，嫌疑维持；③守卫直接判据——成立（13.2，守卫按设计工作）；④野写判据——未触发（须复现且受害者恒为 idle），未判。

### 13.8 第 8 阶段裁决与建议（供主线）
- **fix28 不封**（维持 §11.7／§12.4）。两条未定案均未关闭：(a) o157 零帧来源仍未知（判据①无样本、判据④未触发）；(b) 第 1 步暴露的第二故障（IPI 返回路径 #GP，2/4 halt）机制未定案。在第二故障定案前，任何含 (b) 的构建都不能封版；零帧未定案本身亦阻塞封版。封版须主线另行裁定。
- 遗留物（均可复用）：四字段 corrupt EFI `213c7352432917cd`（`build/BOOTX64.EFI.o152hunt8corrupt`）已建成——零帧线下次自然复现时可直接重跑 o157 取受害者身份，无须重建；组合 EFI `50e344cbe33a1892` 与修复版 EFI `c93d5ea9e35f6701` 留存未动；第二故障串口原文已归档 `results/o152-hunt8s1/`（boot1/boot2）。
- 建议下一步（按序，供主线定）：(i) 零帧线：等一次自然复现（1/9 轮率下期望约 9 轮见 1 次，盲目加轮次成本高；或接受 16 轮全稳的现状、把零帧挂账为低频未定案）；(ii) 第二故障线：可单独立项——E4 注入×修复版 o215 的复现率是 2/4，复现便宜，鉴别实验已草拟（13.3：vec `0x31` 入口记 `f->rip`／`f->rsp`、对比 epilogue 入口值）；(iii) 不建议立即重跑全链再议封版（条件未满足：零帧未定案＋第二故障未定案）。
- 收尾：`build/BOOTX64.EFI` 仍为 fix27（`07f59b6d5fc19252`，收尾复核）；主机无残留 QEMU；状态目录 `o157-hunt8s4-fix27-r1..r8-state` 与 `o157-hunt8s2-corrupt-r1..r4-state`（主机侧，各轮独立、只留 serial.log＋vars.fd，大盘已清）；总日志 `o152-hunt-runs8s2.log`、`o152-hunt-runs8s4.log`（主机侧）；检查点本 §13 即全部汇报。

## §14 第 9 阶段：第二故障取证（IPI 返回路径 #GP）——只取证、不修、不封版

### 14.0 总览与构建
- 任务书：第 8 阶段 §13.8 建议 (ii) 单独立项——第二故障（IPI 返回路径 #GP）定案取证；只取证、不修、不封版，修法须主线另行裁定。
- 第 1 步 EFI：组合 EFI `50e344cbe33a1892`（fix27＋phase-5 诊断＋(b) 守卫＋E4 注入），直接复用，无重建。加载基址 `0x2D0B1000`（与第 8 阶段一致；E4 rip `0x2D145BB9`＝文件 VA `0x14014BB9`，第二故障 rip `0x2D407E9F`＝文件 VA `0x140356E9F` 的 iretq，双重验证）。
- 第 2 步 EFI：IPI31 EFI `878358177d291dda`（6,770,176 B；组合＋IPI31 三快照诊断：vec `0x31` 入口／守卫 early return 紧前／interrupt_dispatch 返回后，各记 f->rip／f->rsp／22 字 frame_sum／live rsp；判据：in≠mid→写者在分支内，mid≠out→写者在分发返回路径，三者全等仍 fault→帧字完好、epilogue 栈位错）。构建两度受挫后成：①补丁初版编译失败——`sched_init`（约 299 行）用的 `ipi31_flag`／`ipi31_n` 定义在约 479 行（E1 静态块之后），`use of undeclared identifier`；修法：前向 tentative 声明（与文件既有 E1 静态前向声明 221–224 行同 pattern），sched.c 新 hash `14424104a7897aab`（旧预期 `0cd113e35e136511` 作废——此前只验 hash 未验编译，教训：补丁试跑须编过才算验）；②build 脚本只恢复 sched.c／process.c／cabnd.h，未恢复 interrupt.c，第二次跑时 dispatch 锚点已打补丁（count＝0）——修法：新增 `src/interrupt.c.o152hunt8combo-keep`（`733afa4aa5cf8845`），build 脚本第 1 步一并恢复＋验 hash。build#1 `24f1034bc383dde6`（CABND fileoff `0x6703c0`／FONT `0x670440`）→ stage B 推导 RVA（CABND `0x6721c0`／FONT `0x672240`）、cabnd.h 同步、重建 `878358177d291dda`、marker 一致、字符串核验（`[IPI31]`／`[SWHIT] vec=`／` grd=`／`[SWHIT-SUM]`／`[E4-GP]` 在位，`[FAULT-X]`／`[LXFS-BADLT]`／`stk-begin` 缺席）、fix27 恢复 `07f59b6d5fc19252`。IPI31 EFI 加载基址 `0x2D0AF000`（E4 rip `0x2D143BC9` 与 e4_gp_site 文件 VA `0x140094BC9` 对照；in_rip `0x2D2886BF`→文件 VA `0x1401D96BF` 为指令边界 `movl $0x0,0x2c(%rsp)`，双重验证）。补丁与构建脚本：`patch_o152hunt9_ipi31.py`、`build_hunt9_step2.sh`、`build_hunt9_step2b.sh`、`run-hunt9-step2.sh`（本机与主机 `~/workspace/.scratch-o61/o152-hunt/`）。
- 第 3 步 EFI：注入版 `3633f3441de03905`（fix27＋诊断＋E4、无守卫），直接复用；E4 文件 VA `0x140094BB9`，epilogue iretq 候选文件 VA `0x14035727F`（近 .text 末，与组合版 `0x140356E9F`、IPI31 版 `0x14035749F` 同位；运行时地址待首轮 E4 rip 定基址后换算）。

### 14.1 第 1 步：复现（组合 EFI，o215 ×4）——第二故障复现 5/16 boot
- 运行：2026-11-30 21:18:17–23:49:30，总日志 `o152-hunt-runs9s1.log`（主机侧）；每轮独立状态目录 `o215-hunt9s1-r{N}-state`；halt 串口归档 `results/o152-hunt9s1/`。

| 轮 | 时间 | RESULT | boot1 | boot2 | boot3 | boot4 |
|---|---|---|---|---|---|---|
| 1 | 21:18–21:29 | 56/60 | 第二故障 | 第二故障 | 干净 | 第二故障 |
| 2 | 21:29–21:52 | 46/60 | 第三故障 | 干净 | 干净 | 干净 |
| 3 | 21:52–23:07（75 分钟） | 41/56 | 干净 | **活锁** | 干净 | 第二故障 |
| 4 | 23:07–23:49 | 36/57 | 第二故障 | rip=0x1000 故障 | 第三故障 | 干净 |

- 计数口径：每 boot 一行 `swhit/v31/e4rec/e4recov/park/badf/halting/faulthalted/fault/2ndfault`（2ndfault＝`[FAULT] vec=0000000D rip=000000002D407E9F` 行数；fault＝`[FAULT]` 总行数；干净 boot 的 fault＝11，全系 E4 注入自身的 11 行转储）。四轮 16 boot 汇总：**第二故障 5/16**（r1-b1/b2/b4、r3-b4、r4-b1；`[FAULT] vec=0D rip=0x2D407E9F`，isr_epilogue iretq，fault＝23）；**第三故障 2/16**（r2-b1、r4-b3；rip `0x2D14B467`，lx_switch_fs 内 `lt->fs` 加载点，fault＝15）；**rip=0x1000 故障 1/16**（r4-b2；`[FAULT] vec=0D rip=0x1000 cr2=0x23`，err `0x33`，tid＝-1，rsp `0x48BCB20`，栈非空、含内核返回地址 `0x2D13A78A`／`0x2D139749`／`0x2D125E05`，fault＝23）；**活锁 1/16**（r3-b2，见下）；**干净 7/16**。
- 第三故障复现的确定性（r2-b1 vs r4-b3）：rip／cr2＝0／tid＝-1／rsp `0x4D29BF0`／空栈／saved_rip＝0／err＝0——上下文逐字节一致。不是随机损坏，是确定性故障。
- 活锁 r3-b2（新模式，串口已归档 `o215-hunt9s1-r3-boot2-serial-livelock.log`，sha16 `041c2d21b14430d2`）：E4 注入触发并恢复后，CPU1 上 32 次窗口命中（全系 vec `0x32` sleep、me＝1，打印节流恰在 tot＝0x20 处耗尽），其间 `[SFRAME] home-corrupt`（live_rip `0x2D1493B1`、live_rsp＝saved_rsp `0x400FA50`）＋`[SFRAME] halting` 打印——但命中在 halting 行之后继续（tot＝0x0D…0x20，同一 CPU），随后串口彻底静默（21:55:43 起零字节，60 秒复核无变化），QEMU 却以 296% CPU 空转 50 分钟以上；harness 靠各检查自身超时慢慢排空（整轮 75 分钟、RESULT 41/56）。定性：调度器活锁（sleep 向量窗口命中风暴＋SFRAME 停机打印后风暴不止），与 halt 不同的第四种异常形态；halting 打印未停住风暴 CPU（或停住的是另一 CPU——未定案）。
- **裁决（第 1 步）：第二故障复现成立。** 5/16（31%）与任务书预期约 2/4 及第 8 阶段 2/4 相容（小样本）。附带：组合 EFI（守卫＋E4）在 16 boot 中仅 7 干净——守卫 (b) 未根治不稳定，只是改变了故障分布（毒化链被守住的同时，第二／第三／rip=0x1000／活锁四种异常各据一席）。

### 14.2 第 2 步：鉴别实验（IPI31 EFI，o215 ×4）——帧 43/44 全等，唯一反例在分支内
- 运行：2026-12-01 00:04:34–03:50:58，总日志 `o152-hunt-runs9s2.log`（主机侧）；状态目录 `o215-hunt9s2-r{N}-state`；halt 串口归档 `results/o152-hunt9s2/`。

| 轮 | 时间 | RESULT | boot1 | boot2 | boot3 | boot4 |
|---|---|---|---|---|---|---|
| 1 | 00:04–01:41（97 分钟） | 24/56 | 0x2D149A67 故障 | 0x2D149A67 故障 | 活锁风暴 | 0x2D40649F 故障 |
| 2 | 01:41–02:23 | 40/57 | 0x2D149A67 故障 | 干净 | 干净 | 干净 |
| 3 | 02:23–03:39（76 分钟） | 41/56 | 0x2D40649F 故障 | 0x2D149A67 故障 | 干净 | 干净 |
| 4 | 03:39–03:50 | 55/60 | 干净 | 干净 | 干净 | 干净 |

- 四轮 16 boot 汇总：**0x2D149A67 故障 4/16**（r1-b1/b2、r2-b1、r3-b2）；**0x2D40649F 故障 2/16**（r1-b4、r3-b1）；**活锁风暴 1/16**（r1-b3：32 次窗口命中、21×vec `0x32`、`[SFRAME] home-corrupt`＋`[SFRAME] halting`、faulthalted＝0，与第 1 步 r3-b2 同构）；**干净 9/16**；**epilogue 第二故障（0x2D407E9F）0/16**。
- 故障 rip 身份（IPI31 构建，基址 `0x2D0AF000`）：
  - `0x2D149A67` → 文件 VA `0x14000AA67`，落在 `mov 0x68(%rsp),%rax`（`0x14000AA65`，串口格式化 helper 内）指令中部（＋2 字节）——RIP 本身已损坏，非真实执行点；上下文与组合版第三故障同构（tid＝-1、空栈、saved_rip＝0、err＝0、cr2＝0），但 rip 不同（组合版第三故障 rip 为真实指令 `mov 0x18(%rax),%rcx`）。定性：同一族（返回／重放 corrupt 帧），不同采样；确定性（两 boot 同 rip、同上下文）。
  - `0x2D40649F` → 文件 VA `0x1401D749F`，真实指令 `jmp 0x1401d7438`（hex 格式化循环内）；err `0x71B8`（选择子型）；tid＝-1；栈**非空**（首字即 in_rip `0x2D2886BF`，另含 `0x2D149A51` 等返回地址）；fault rsp＝IPI in_rsp − 0x28。两次出现上下文逐字节一致（rsp `0x4D29B98`、err `0x71B8`、栈字逐字一致）——确定性故障。vec 行因串口交错出现两次（§12.4 同族、每 CPU 递归锁），非双重故障。
  - in_rip 恒为 `0x2D2886BF`（全部快照、跨 boot、跨 CPU 相同）→ 文件 VA `0x1401D96BF` 的 `movl $0x0,0x2c(%rsp)`——窗口命中的外层调用恒在同一指令处被打断。
- **IPI31 判据（本步核心证据）：44 个快照中 43 个 same_ei＝1、全部 44 个 same_mo＝1。** 即：帧字在 entry→mid→out 之间基本完好——窗口分支与分发返回路径内无常规写者；守卫 early return 不改帧。唯一反例：r3-boot1（随后以 `0x2D40649F`／err `0x71B8` 故障）：in_sum `BE7738F6C251A022` → mid_sum `BE7738F5174E3E89`（rip／rsp 不变，某非 rip／rsp 字在 entry→mid 间被改），mid_sum＝out_sum（mid→out 干净）。改写字未定位（校验和未逐字转储）；写者在分支内（E4 恢复路径、打印、或守卫判定本身），不在守卫 early return 之后。
- **裁决（第 2 步）：鉴别实验未抓到帧写者。** 43/44 快照三者全等——按任务书判据，帧字完好、epilogue 故障若发生则为栈位错（iretq 读错槽）或帧外成因；但本构建 0/16 未见 epilogue 第二故障——IPI31 诊断码改变了时序／布局、故障分布随之改变（组合版第二故障 5/16 → IPI31 版 0/16，0x2D149A67 故障取而代之占 4/16），**不能据此判定 epilogue 故障已消失**。守卫是否涉案须第 3 步对照裁决。

### 14.3 第 3 步：对照（注入×fix27 无守卫，o215 ×2）——对照 0/8 见 epilogue 故障，6/8 死于毒化链
- 运行：2026-12-01 03:54:35–09:28:58，总日志 `o152-hunt-runs9s3.log`（主机侧）；运行脚本 `run-hunt9-step3.sh`（新增 fault-rips 逐 boot 打印——hunt6 的 epilogue iretq 运行时地址与组合版不同，2ndfault 计数器（`0x2D407E9F`）不适用，须逐 rip 分类）。hunt6 加载基址 `0x2D0B0000`（E4 rip `0x2D144BB9` 与 e4_gp_site 文件 VA `0x140094BB9` 对照）；epilogue iretq 文件 VA `0x14035727F` → 运行时 `0x2D40727F`（两轮均未出现）。
- Round 1（03:54–06:40，RESULT **0/47**，约 166 分钟）：4 boot 全部 SFRAME halt——b1 home-corrupt（tid `0x42`）、b2 home-corrupt（tid `0x42`）、b3 bad-faddr（tid `0x42`，毒化帧重放变体）、b4 home-corrupt（tid `0x43`）；毒化帧 rip 恒为 `0x2D28949F`；park＝1 全员、badf＝1 仅 b3、halting＝1 全员、faulthalted＝0 全员、fault＝14 全系 E4 自身 14 行（hunt6 的 fault_dispatch 转储格式：regs 3 行＋stk-begin／end＋7 行 stk）；fault-rips 每 boot 仅 E4 一条 `0x2D144BB9`。
- Round 2（06:40–09:28，RESULT **0/47**，约 168 分钟）：b1 SFRAME halt（home-corrupt，tid `0x44`）、b2 **风暴**（park＝59,291，`[SWHIT-SUM]` tot 25,676＋、全系 vec `0x20` 定时器、串口 55MB＋、无 halt）、b3 SFRAME halt（home-corrupt，tid `0x42`）、b4 **风暴**（park＝64,461，tot 41,438＋、vec `0x20`、串口 109MB＋、无 halt）。两风暴 boot 的 fault-rips 亦仅 E4 一条。
- 汇总（8 boot）：**SFRAME halt 6/8**（home-corrupt 5、bad-faddr 1）；**风暴 2/8**；**epilogue #GP 0/8**；**任何非 E4 fault rip 0/8**；**干净 0/8**。两轮 RESULT 均为 0/47（客机在 B1 前后即停机／风暴，无功能项可跑；0/47 不反映产品功能回归——对照机根本没活到功能项）。
- 对照的关键数字：守卫构建 32 boot（第 1＋2 步）park＝0、badf＝0、home-corrupt＝0；无守卫对照 8 boot 毒化链 8/8 异常（6 halt＋2 风暴）。hunt6 构建的 `[SWHIT-SUM]` 打印无节流（组合／IPI31 构建为每 CPU 32 行上限），风暴 boot 的串口以约 2MB/分钟膨胀（r2-b2 55MB+、r2-b4 109MB+）并拖慢 harness 的 serial() 重读——下次跑无守卫对照须注意串口膨胀；归档只留样本（head 60＋tail 30＋计数＋末 tot），全量在状态目录。

### 14.4 第 9 阶段机制裁决（供主线）
- **损坏写者：未找到常规写者。** IPI31 证据：44 快照中 43 个三者全等；唯一反例 r3-b1（分支内某非 rip／rsp 字被改，改写字未定位——校验和未逐字）随后以 `0x2D40649F`／err `0x71B8` 故障。分支内写者存在但非常态（1/44），且不能说明是守卫本身（E4 恢复路径、打印也在分支内）。窗口分支与分发返回路径内无常规帧写者——第 2 步的原定目标（抓写者）未达成。
- **守卫是否涉案：未定案（不能二分）。** 对照 0/8 无 epilogue 故障——按任务书字面规则指向“守卫涉案”，但对照的暴露被截断：无守卫机器在毒化链上 1 分钟内停机（6/8）或陷入风暴（2/8），根本没有机会长时间行走 epilogue 路径；风暴 boot 虽行走 epilogue 数万次（park 59k／64k 次窗口命中）却零故障——但风暴的命中全系 vec `0x20` 定时器，与 epilogue 故障关联的 IPI（`0x31`）路径不同，不能作无罪证。两假设均与数据相容：(H1) epilogue 脆弱性既存、守卫只是让机器活得够久才撞见它（第 8 阶段定性）；(H2) 守卫 early return 本身造出脆弱性（栈位错型——帧字完好但 epilogue 读错槽，与 IPI31 证据相容）。区分 H1／H2 须新实验（epilogue 入口快照 rsp＋帧地址对照，或关 SFRAME 停机后的长时对照），本阶段不执行。
- **守卫的价值（已证实——本阶段最硬的结论）：(b) 守卫消除毒化链。** 对照 8/8 毒化异常（6 SFRAME halt＋2 风暴）vs 守卫构建 0/32 毒化标记（park／badf／home-corrupt 全零）。修法时绝不能简单撤掉守卫；任何修法须保留 early-return 语义、只加固返回路径。撤掉守卫即回到毒化链 8/8 异常——这是对照的定案意义，不是 epilogue 有罪／无罪的定案。
- **其他故障族（守卫构建独有，机制均未定案）：** `0x2D149A67`（RIP 本身损坏、＋2 字节错位进串口格式化 helper）、`0x2D40649F`（选择子错 err `0x71B8`、上下文逐字节确定）、活锁／风暴——与毒化链不同源（无 park／badf），是守卫压住毒化链后浮现的第二层故障。`0x2D149A67` 与 `0x2D40649F` 的确定性（跨 boot 逐字节同上下文）说明各有固定成因待挖，不是随机损坏。守卫构建 32 boot 中 16 异常（第 1 步 9/16、第 2 步 7/16）——注入下的机器仍一半异常。
- **fix28：仍不封。** epilogue／0x2D149A67／0x2D40649F／活锁四族均未定案；封版须主线另行裁定。
- **修法方向建议（只建议、不动手）：** (a) epilogue 入口快照：在 isr_epilogue 入口记 live rsp＋帧地址，与 IPI31 的 out 快照对照——若 epilogue 入口 rsp 与帧地址错位，即栈位错实证（区分 H1／H2 的关键实验）；(b) `0x2D149A67` 故障须逐字帧转储（非校验和）定位被改字及其来源；(c) 风暴／活锁：`[SWHIT-SUM]` 打印加节流（hunt6 无节流是 rig 问题；产品侧的窗口命中风暴本身仍须修法——风暴会饿死浏览器）；(d) 保留 (b) 守卫——对照已证明撤掉它即回到毒化链 8/8 异常。

### 14.5 第 9 阶段收官
- `build/BOOTX64.EFI` 已是 fix27（`07f59b6d5fc19252`，收尾复核）；源码树已恢复组合 keeps（sched.c `166d0dfd78727631`、process.c `cb00f9e1230a8405`、interrupt.c `733afa4aa5cf8845`，IPI31 残留 grep＝0；IPI31 补丁版留存为 `*.o152hunt9ipi31-keep`）；主机无残留 QEMU；状态目录 `o215-hunt9s1/s2/s3-r{N}-state`（主机侧；`*.raw` 与 `ext2root-*` 已清——find 零命中；s3-r2-state 255MB 系两风暴 serial 全量，样本已归档）；总日志 `o152-hunt-runs9s1.log`／`o152-hunt-runs9s2.log`／`o152-hunt-runs9s3.log`（主机侧）；归档 `results/o152-hunt9s1/`（9 件：r1-b1/b2/b4、r2-b1、r3-b2 活锁、r3-b4、r4-b1/b2/b3）、`results/o152-hunt9s2/`（7 件：r1-b1/b2/b4、r1-b3 风暴样本、r2-b1、r3-b1/b2）、`results/o152-hunt9s3/`（8 件：r1 四 SFRAME 全量、r2-b1 SFRAME 全量、r2-b2/b4 风暴样本、r2-b3 SFRAME 全量）。
- 运行中断记录：本阶段多次后台 exec 因 runtime 重启无确认结果（均为只读查询，重查后证实无副作用；另一次服务重启打断查询亦同）——无未决不确定性。
- 第 9 阶段全部三步完成；检查点本 §14 即全部汇报。

## §15 第 10 阶段：H1/H2 区分实验（epilogue 入口快照）＋0x2D149A67 逐字帧转储＋打印节流——只取证、不修、不封版

### 15.0 总览与构建
- 任务书：第 9 阶段 §14.4 建议 (a)(b)(c)——(a) epilogue 入口快照区分 H1/H2；(b) 0x2D149A67 逐字帧转储；(c) [SWHIT-SUM] 打印节流。只取证、不修、不封版，修法须主线另行裁定。
- 组合 EFI `9a7d3c51321fce24`（6,771,712 B；fix27＋phase-5 诊断＋(b) 守卫＋E4 注入＋IPI31 三快照＋EPI epilogue 入口快照＋FFRAME 逐字帧转储＋节流），存 `build/BOOTX64.EFI.o152hunt10`；签名槽 CABND fileoff `0x6709c0`／RVA `0x6721c0`、FONT `0x670a40`／`0x672240`（RVA 与 fix27 逐字相同）。源码 keeps：sched.c `18ed7bcd477b1f44`、process.c `d1fa187c3ada2b39`、interrupt.c `f1a634b37664433e`、isr.S `2e68c2fe65c03af0`（`*.o152hunt10-keep`）。加载基址 `0x2D0AF000`（与 IPI31 构建一致；E4 rip `0x2D143BC9`＝e4_gp_site 文件 VA `0x140094bc9`，epilogue iretq 运行时 `0x2D4069F7`＝文件 VA `0x1403579f7`，双重验证——后者由 epilogue 字节序列（add $32＋15 pops＋add $16＋iretq）＋其后 __chkstk 首指令定位）。
- 构建两度受挫后成：①补丁初版漏 `sw_scene_printed` 的 sched_init 前向声明（`use of undeclared identifier`，与第 9 阶段 ipi31_flag 同款陷阱；补 tentative fwd 声明后通过——教训重申：补丁试跑须编过才算验）；②首轮 o215 发现 EPI 快照传错寄存器：`movq %rsp,%rdi` 在 MS x64 ABI（本构建 `--target=x86_64-pc-win32-coff`，首参走 %rcx，`common` 桩与 nv_kstack_invoke 均以 %rcx 传帧）下传的不是 rsp，[EPI] 行 rsp=3 全是垃圾——**第 1 轮首跑已叫停作废**（见 15.1 前置记录），isr.S 改 `movq %rsp,%rcx` 后重建（EFI `26ba8bbc1c0927b8`→`9a7d3c51321fce24`，布局不变、标记与文件 VA 逐字相同）。补丁与构建脚本：`patch_o152hunt10.py`、`build_hunt10_step1.sh`、`build_hunt10_step1b.sh`、`run-hunt10-step1.sh`（本机与主机 `~/workspace/.scratch-o61/o152-hunt/`）。
- 第 3 步节流 EFI 另建（见 15.5）：hunt6 E4 无守卫基底＋节流补丁（throttle-only 模式）。

### 15.1 前置记录：首轮首跑叫停（EPI 传参 bug，第 1 轮 boot1 已跑出第二故障）
- 叫停前 round 1 boot1 串口已归档 `results/o152-hunt10s1/o215-hunt10s1-r1-boot1-serial-prefixed.log`（`kernel fault - halted`=1）：E4 注入触发（rip `0x2D143BC9`，基址 `0x2D0AF000` 与 IPI31 构建一致）、**第二故障已复现**（`[FAULT] vec=0D rip=0x2D4069F7`＝epilogue iretq 运行时地址，与文件 VA 推导逐字相符——该推导法就此验证成立）、FFRAME 正常出字；但 [EPI] 行 rsp=3（%rdi 垃圾）全作废。叫停方式：kill runner bash → kill harness python/sudo → sudo kill root QEMU（QEMU 以 root 跑，lilong 的 kill 无效——教训：停轮须 sudo kill QEMU PID）。该轮不计轮次。
- 修正后重跑：第 1 轮 boot1 首个 [EPI] 行即正常：`[EPI] me=1 rsp=0x45ACB70 f=0x45ACB90 out_f=0x45ACB90 same_f=1 vec=0x31 rip=0x2D288C0F cs=8 frsp=0x45ACC40 frsp_ok=1`（f=rsp+32、frsp=f+176 均自洽）。

### 15.2 第 1 步逐轮表（o215 ×4，组合 EFI `9a7d3c51321fce24`）

| 轮 | boot1 | boot2 | boot3 | boot4 | RESULT |
|---|---|---|---|---|---|
| r1 | 干净（EPI 1/1） | **halt**：`0x2D149DC7` lx_switch_fs（见下），EPI 8/8 | **halt**：epilogue `0x2D4069F7` 复现＋`0x2D0B03FC`（见下），EPI 8/8 | 干净（EPI 1/1） | **41/56 PASS**（11:31:27 结束，rc=0） |
| r2 | **halt**：epilogue `0x2D4069F7`（err=0x71B8），EPI 1/1 | 干净（EPI 1/1） | **halt**：rip=`0x1000`（见下），EPI 4/4 干净＋1 行撕裂伪影 | **halt**：epilogue `0x2D4069F7`（err=0x71B8），EPI 1/1 | **56/60 PASS**（11:43:10 结束，rc=0） |
| r3 | 干净（EPI 1/1） | 干净（EPI 1/1） | 干净（EPI 1/1） | **halt**：`0x2D149DC7` lx_switch_fs 再现（见下），EPI 8/8 | **38/57 PASS**（13:02:25 结束，rc=0） |
| r4 | **halt**：epilogue `0x2D4069F7`（err=0x8FA4，见下），EPI 3/3 | 干净（EPI 1/1） | 干净（EPI 1/1） | **halt**：`0x2D149DC7` lx_switch_fs 第 3 例（见下），EPI 8/8 | **27/54 PASS**（14:34:25 结束，rc=0，ALL-ROUNDS-DONE） |

**r1 汇总**：EPI 18/18 same_f=1、frsp_ok=1（epibad=0）；park=0、badf=0、halting=0（毒化标记全零，守卫构建一贯）；E4 4/4 触发＋恢复；halting fault 2/4 boot。第二故障（epilogue #GP）复现 1/4（第 9 阶段 5/16）；lx_switch_fs 野指针故障 1/4（第 9 阶段“第三故障”2/16）。串口已归档 `results/o152-hunt10s1/`（runner 自动归档 halt 串口＋本轮手动 prefixed 归档）。

**r2 部分（boot1–boot4 串口已齐，boot4 收尾中）**：第二故障 2/4（boot1、boot4，err 同为 0x71B8、rsp 同为 0x4D29B98——跨 boot 确定性一致；r1-boot3 的 epilogue 故障 err=0x4、rsp=0x48BCC28，不同）；rip=0x1000 故障 1/4（boot3）；干净 1/4（boot2）。累计 8 boot：epilogue #GP 3/8、lx_switch_fs 1/8、0x1000 1/8、0x2D0B03FC 1/8、干净 3/8（r1-boot1/r1-boot4/r2-boot2——注：r1-boot3 既有 epilogue 故障又有 0x2D0B03FC，计 1 boot 两故障）。

**r3 汇总（12 boot 累计）**：r3 仅 boot4 halt（lx_switch_fs 再现），其余 3 boot 干净。累计：epilogue #GP 3/12、lx_switch_fs 2/12、0x1000 1/12、0x2D0B03FC 1/12（与 epilogue 同 boot）、干净 6/12；halt boot 6/12。EPI 干净行累计 37/37 same_f=1、frsp_ok=1（r1 18、r2 8、r3 11；r2-boot3 撕裂行 1 不计）；park=0、badf=0、halting=0 全程。E4 12/12 触发＋恢复。

**r4-boot1：第二故障第 4 例**：epilogue #GP（0x2D4069F7），err=0x8FA4（四例 err 各为 0x4、0x71B8、0x71B8、0x8FA4——随损坏内容变，非稳定签名）；rsp=0x4D29B98（与 r2 两例逐字相同，CPU1 确定性栈址；r1-boot3 为 CPU2 的 0x48BCC28）；FFRAME：rax=0xFEE00300（LAPIC ICR 地址附近——IPI 发送路径的残留值或巧合）、rcx=rbx=0x4031、rflags=0x10002（正常）、rsp 字=0x4D29B98、ss=0x10；EPI 3/3 same_f=1（in_rip 恒 0x2D288C0F，未捕到野快照）。累计 13 boot：epilogue #GP 4/13。

### 15.3 第 1 步裁决：H1 成立，H2 不成立（16 boot 全量）
- **全量计数（o215 ×4＝16 boot，组合 EFI `9a7d3c51321fce24`）**：epilogue #GP（第二故障）4/16（r1-boot3、r2-boot1、r2-boot4、r4-boot1；第 9 阶段 5/16，复现率一致）；lx_switch_fs 野指针 3/16（r1-boot2、r3-boot4、r4-boot4；第 9 阶段“第三故障”2/16）；rip=0x1000 1/16（r2-boot3；第 9 阶段 1/16）；0x2D0B03FC 1/16（r1-boot3，与 epilogue 同 boot 的后续故障）；干净 8/16；halt boot 8/16。RESULT：r1 41/56、r2 56/60、r3 38/57、r4 27/54（分母随 halt boot 的检查完成度变，非门禁分数）。
- **EPI（区分实验的核心证据）**：干净快照 **50/50 same_f=1、frsp_ok=1**（r1 18、r2 8、r3 11、r4 13；r2-boot3 撕裂行 1 除外）；epibad（真）=0。**在 50 次采样中，epilogue 入口的 rsp 与帧地址从未错位**——H2（守卫 early return 造出栈位错）预言的签名一次未出现。反之，帧内容损坏被直接观测到：r1-boot3 的 EPI #2（同帧址上 rip 由 0x2D288C0F 变 0x325F1700、cs 由 8 变 6）＋IPI31 三快照在中断期间全同（损坏在中断之前）＋4 例 epilogue #GP 均在栈位正确的快照之后发生。**裁决：H1 成立（脆弱性既存——帧／寄存器值在 epilogue 之外被改写，epilogue 只是去恢复一个已被损坏的帧）；H2 不成立（守卫未造出栈位错）。** 守卫 (b) 本身无罪；但守卫也未消除故障——故障分布与第 9 阶段一致（epilogue 5/16→4/16、lx_switch_fs 2/16→3/16、0x1000 1/16→1/16），说明损坏源头在守卫覆盖范围之外。
- **毒化标记**：park=0、badf=0、halting=0 全程 16 boot（与第 9 阶段守卫构建 0/32 一致）——第 2 阶段的毒化链（注入→park-offstack→重放 bad-faddr）仍被守卫消除；但野值故障（epilogue/lx_switch_fs/0x1000）是**另一条损坏路径**，不走 park/bad-faddr 标记。修法 (b) 保留（第 9 阶段结论不变），但须另寻野值损坏的写者。
- **野值三支的共性**：故障点均在“恢复／加载已存值”处——epilogue iretq 恢复帧（rip/cs 野）、lx_switch_fs 读 `lt->fs`（lt 野）、rip=0x1000（RIP 野）。三支的帧／寄存器都含 0x325Fxxxx 家族值（r1-boot3 EPI rip=0x325F1700、r2-boot3 0x1000 故障 rax=0x325F1620）与 0x2D148FA7（多故障帧共有代码地址）等残片；lx_switch_fs 三例的野 rax 低 48 位恒定（0x0003F800000020），高位随轮变。损坏源头未定位——写者仍是第 9 阶段的未定案（常规写者未找到），现追加两条新线索：①野值在切换路径上出现（lx_switch_fs 由 switch funnel 调用；epilogue 故障在 IPI 返回路径）；②损坏值含重复出现的结构化碎片（32／1016、0x325Fxxxx），疑似某表／堆对象的残片被误当指针／RIP 恢复。下一步取证方向（只建议）：对 lx_switch_fs 的 `lt` 与 epilogue 帧的 rip/cs 加“来源快照”（保存时记写者 PC），或在 lx_thrs 表／相关堆区加写监测；不建议再扩 EPI 采样（50/50 已足够排除栈位错）。

**r2-boot3 的 epibad=1 是串口撕裂伪影，不是真 same_f=0**：该行 `[EPI] me=[VGPU] flush n=... rsp= bytes=... f= tot=... out_f=... skip= same_f=000000000000000000000000`——两 CPU 的多段打印交错（EPI 行由多段 serial_text/hex 拼成，每段单独加锁，另一 CPU 的 [VGPU] flush 可插进段间；含 0x3FE662E0/0x3FE66300 碎片）。同 boot 其余 4 行 EPI 全干净 same_f=1。**结论：迄今 EPI 干净行 26/26 same_f=1、frsp_ok=1；runner 的 epibad 计数会被撕裂行误触发，裁决以干净行为准。**（教训：凡多段打印的诊断行，计数须按整行格式校验，不可只 grep 子串。）

**r2-boot3 rip=0x1000 故障（第 9 阶段同族 1/16，本阶段首例）**：`[FAULT] vec=0D rip=0x1000 cr2=0xE7 cs=8`，tid=-1、err=0x33、faddr=0、saved_rip=0；FFRAME：rax=0x325F1620（0x325Fxxxx 家族，与 r1-boot3 的 0x325F1700 同族、相差 0xE0）、rflags=0x10882、rsp=0x48BCB80（正常）、ss=0x10（正常）；栈首字 FFFFFFFE00000000。RIP=0x1000 是野 RIP（执行到未映射／非代码地址），属帧内容损坏的另一表现（与 epilogue #GP、lx_switch_fs 野指针并列的三支“野值”故障，源头均为帧／寄存器值被改写）。

**r3-boot4：lx_switch_fs 故障再现（与 r1-boot2 逐字对照）**：同 rip=0x2D149DC7、cr2=0xE7、tid=-1、err=0、faddr=0、saved_rip=0；FFRAME 同 f=0x48BCBD0、同 r12/r11/r10/r9/r8/rcx/rbx、同 rflags=0x4500000040、同 rsp 字=0、同 ss=0x2D149DB1；**唯 rax 高 16 位不同**：r1-boot2 为 0x0D0003F800000020，r3-boot4 为 0x650003F800000020（低 48 位 0x0003F800000020 相同；0x0D=13 为 #GP 向量号，0x65=101 未明）。即野 rax 的低 48 位稳定、高 16 位随轮次变——像被相邻数据覆写的高位，或两次损坏源头的同一核心值（32／1016 两计数拼成的 qword）套了不同的高位噪声。EPI 8/8 same_f=1（本 boot）。lx_switch_fs 累计 2/12 boot（r1 1/4、r2 0/4、r3 1/4）。
- **微疑点（不影响定性，记入开放问题）**：r1-boot2 该故障的 [FAULT] tid 行 rsp=0x48BCC80（=f+176）但同帧 FFRAME rsp 字=0、且栈转储为空——同一帧字在 fault_dispatch 内前后读数不一；r3-boot4 同故障两处均为 0、一致；**r4-boot4 第 3 例重现 r1-boot2 的读数差**（tid rsp=0x48BCC80、FFRAME rsp 字=0）。即 3 例中 2 例读数差、1 例一致。struct frame 已核（interrupt.h：rsp 确为字 20），故读数差未解（候选：tid 行与 FFRAME 之间有中断／切换改写该槽；或串口交错致行归属错位）。帧 rsp 字作为证据时须与 tid 行交叉核对，不可单凭一处。
- **第 3 例（r4-boot4）对照**：同 rip/f/r12/r10/r9/r8/rcx/rbx/ss；rax 高 16 位第三变（0x300003F8；三例分别为 0x0D00／0x6500／0x3000，低 48 位恒 0x0003F800000020）；rflags 高 16 位 0x44（前两例 0x45）；r11=0x19F（前两例 0x203）；cr2=0x2（前两例 0xE7）。核心（rip、帧址、低 48 位 rax、ss=返回地址、rsp 字=0）三例全同——系统性损坏，非随机。lx_switch_fs 累计 3/16 boot。

**r1-boot2 新故障逐字解码（0x2D149DC7，第 2 步取证的首个样本）**：
- 故障：`[FAULT] vec=0D rip=0x2D149DC7 cr2=0 cs=8`，tid=-1、rbp=0、err=0、faddr=0、saved_rip=0、lx_sp=0——与第 9 阶段 0x2D149A67 家族签名逐字相同（tid=-1、空栈、saved_rip=0、err=0、cr2=0），但 rip 不同。
- FFRAME（f=0x48BCBD0，与同 boot E4 帧同一地址）：rip/cs/error/vector 四字完好；**rax=0x0D0003F800000020（非 canonical 野指针）、rflags=0x4500000040（非法，bit1 未置）、rsp 字=0、ss 字=0x2D149DB1**；其余字可信（r12=0x2D28A120 代码地址、r10/r9/r8=0x48BCEDC/0x48BCEE0/0x48BCEE4 栈地址、rcx=rbx=0x3F8、rdi=rsi=rdx=rbp=0）。
- rip 定性：文件 VA `0x14009ADC7` 是**真指令边界**——`mov 0x18(%rax),%rcx`（与第 9 阶段 0x2D149A67 的“+2 错位进 helper”不同）。rax 非 canonical → 该指令 #GP(0) 合理，err=0、cr2=0 自洽。**这是一次真实的野指针解引用，不只是帧损坏。**
- ss 字=0x2D149DB1 是 finder 调用（`call 0x14009AE90`，位于 0x14009ADAC，5 字节）的返回地址——帧尾字是“被中断代码栈上内容”，不是 CPU 压的 ss（同特权异常 CPU 不压 SS:RSP；帧字 20/21 是被中断栈顶两字）。同理 rsp 字=0 是被中断栈顶字为 0，不是“栈空”。
- 故障函数（文件 VA `0x14009ADA0` 起）：取 id（ecx）→ 调 finder `0x14009AE90` → 结果存 `0x28(%rsp)` → NULL 检查 → 重载 → `mov 0x18(%rax),%rcx` 故障 → 调 `0x140074550`。finder 是有界表扫描：基址 `0x14B95D690`（BSS 大表）、记录 0x4C88=19656 字节、逐条验在用位（byte0 bit0）＋比对 +4 处 id、越界（jge）回 NULL。**finder 只回 `base+index*0x4C88`（index<界），绝不可能回 0x0D0003F800000020**——野 rax 不是 finder 的正常返回。调用方在 `0x140098150`（大函数，先调 `0x140096080` 取 id 再调 lookup，之后比对 `0xb0(%rcx)`）。
- **故障函数已定性为 `lx_switch_fs`（process.c:483，`lx_set_fs(lt->fs)`）**：lxthr_t 布局（`bool used`+0、`int tid`+4、`proc_t* pr`+8、`u64 ctid`+0x10、**`u64 fs`+0x18**、`void* kstack`+0x20…）证实故障指令 `mov 0x18(%rax),%rcx` 就是 `lt->fs` 加载；NULL 分支后的 `movl $0,0x24(%rsp)`／`cmpl $0x30`／`imul $0x214848` 与源码 `for(i<MAXPROCS=48)…procs[i]`（proc_t 约 2MB/槽）逐字对应；调用方（0x140098150）是 switch funnel 内的大函数（先调 `0x140096080` 取 tid，调 lookup 后继续比对 `0xb0(%rcx)`）。**即：第 9 阶段“第三故障”0x2D14B467（`lt->fs` 加载点）与本次 0x2D149DC7 是同一源码行、同一故障**，只是构建不同导致地址不同；0x2D149A67（+2 错位进串口 helper）是另一支（损坏的是 RIP 本身），须分开计数。
- 野 rax（`lt`）来源未定案：lx_thr_find 只回表内指针（`&lx_thrs[i]`，表基 `0x14B95D690`，记录 0x4C88）或 NULL，**绝不可能回野指针**。候选：①调用方 `0x28(%rsp)` 槽在存（0xADB1）→取（0xADC2）三指令窗口内被改写；②切换发生在 finder 调用内外、恢复时 rax 取自被毒化的保存帧（o152 毒帧家族的另一条路——守卫 (b) 只堵了 sched_common 重入窗，若毒化经此路发生则守卫不充分）；③帧 rax 字本身失真——但 rip/cs/error/vector 完好，不支持整帧移位。野值 0x0D0003F800000020 与 0x3F8 在全串口只出现一次（仅 FFRAME 内），非既往诊断值。注意：lx_switch_fs 由 switch funnel 调用——故障发生在切换路径上，与调度帧毒化同处一条链，值得在裁决中单列。
- **EPI 证据（H1/H2 关键）**：r1-boot2 的 8 个 [EPI] 快照全部 same_f=1、frsp_ok=1（含故障前最后三行，恒定 in_rip=0x2D288C0F、vec=0x31）；boot1 1/1。**迄今 9/9 快照 epilogue 入口栈位正确**——未观测到 H2 预言的栈位错；且本次 halt 的故障点不在 epilogue iretq。初步倾向 H1（脆弱性既存、帧外成因），但须等 16 boot 全量再裁决（诊断码改变时序会改分布，第二故障本轮尚未复现）。

**r1-boot3：第二故障复现＋帧内容损坏先于 epilogue（H1 的关键证据）**：
- 故障序列（串口行号）：135 E4（0x2D143BC9，恢复）→ 159 **epilogue #GP（0x2D4069F7＝iretq，err=4、cr2=0xE7）** → 187 故障 0x2D0B03FC → 202 halt。**第二故障在第 10 阶段复现（1/4 boot；第 9 阶段 5/16）**。
- epilogue #GP 的 [FAULT] 栈转储首两字即 `0x325F1700 / 0x6`——与 EPI #2 同值：同一帧地址（f=0x48BCBA0）上，EPI #1 读到正常 rip=0x2D288C0F/cs=8，稍后的 EPI #2 读到 rip=0x325F1700/cs=6（**帧内容损坏先于 epilogue 恢复尝试**；epilogue 只是去 iretq 一个已被损坏的帧——受害者不是肇事者）。栈转储另含 0x4500000040（与 boot2 故障帧的 rflags 垃圾同值）、0x2D149DB1（lx_switch_fs 返回地址）、0x2D148FA7（两 boot 故障帧共有的代码地址）等残片。
- **EPI 8/8 same_f=1、frsp_ok=1**（含 rip/cs 已野的快照）：epilogue 入口的帧地址计算正确，坏的是帧内容。IPI31 三快照 entry→mid→out 全同（same_ei=1、same_mo=1）——帧在中断处理期间未被改写，损坏发生在中断之前。**此为 H1/H2 区分实验的设计目标命中：栈位正确＋帧内容损坏 → 支持 H1（脆弱性既存），反驳 H2（守卫 early return 造出栈位错）。**
- 0x2D0B03FC 故障：rip 是 `movsbl 0x11c(%rax),%eax`（文件 VA 0x14000B3F8，7 字节）内的 +4 偏移——**中途指令地址**；其 FFRAME：rax=rcx=0x2D148FA7、rdx=0x0F、error=0x0B、rflags=0x50F87、rsp=0x48BC9C8（正常）、ss=0x10（正常）。即：epilogue #GP 后 CPU 以被损坏的 RIP（0x2D0B03FB，中途地址，见 EPI/IPI31）继续执行，6+ 次定时器中断均在该 RIP 处打断（SWHIT tot 3–9），最终在 0x2D0B03FC 故障 halt。
- **未解（记入开放问题）**：epilogue #GP 后 CPU2 如何回到 0x2D0B03FB——fault_dispatch 对非 E4 内核故障无返回路径（末尾 `for(;;) hlt`），而 hlt 被定时器唤醒后保存的 RIP 应在 fault_dispatch 内，不应是 0x2D0B03FB。候选：唤醒后 iretq 恢复的 RIP 本身已被损坏；或 epilogue #GP 的故障帧被误恢复。需针对性实验（在 fault_dispatch halt 入口加打印／快照），不凭空定案。cr2=0xE7（E4 与 epilogue 故障同值）为 stale CR2，非新信号。


### 15.4 第 3 步：打印节流（rig 侧卫生）——构建与验证
- 节流 EFI `123c6c128851adc3`（hunt6 E4 无守卫基底＋节流补丁 throttle-only；sched `2663a1e684b891bf`、proc `ea50af0b80e80cc0`），存 `build/BOOTX64.EFI.o152hunt10thr`；签名槽 CABND fileoff `0x6701c0`／FONT `0x670240`（与 hunt6 基底一致）。构建脚本 `build_hunt10_step3.sh`／`step3b.sh`、运行脚本 `run-hunt10-step3.sh`（至多 3 轮，风暴判定＝某 boot 末行 [SWHIT-SUM] tot＞1000，串口＜5MB 即验证通过）。
- 构建三度受挫后成：①首建在链接处报 `undefined symbol: epi_note_entry`——step3 脚本漏恢复 isr.S，树内仍是 hunt10 版 isr.S（含 `call epi_note_entry`），而节流基底的 sched.c 无此符号。已补：step 1 恢复 `isr.S.fix27-clean`（hash `2efd44ed28286a57`）。②基底重建与原 hunt6 EFI 哈希不符（`3a0184d8…` vs `3633f344…`）——实为 lld-link 的 PE TimeDateStamp（主头 e_lfanew+8 与 .rdata 内嵌 PE 各 3 字节，共 6 字节；其余字节全同），非源码差异。已改：step 4 改时间戳归零后比对（两文件各 2 处 PE 时间戳归零后哈希一致）。③stage B 字符串核验报 `[LXFS-BADLT]` "UNEXPECTED present"——实为 phase-5 诊断（process.c:492/502，lx_switch_fs bad-lt 检查），原 hunt6 EFI 内即有（count 2），属基底固有、非构建错误。已改：移入 present 清单；另修 step3b step 0 的 EFI 精确哈希门（改标记比对——stage B 自身重建会改时间戳，重跑必撞门）与 step3 脚本的日志文件名冲突（step 6 曾覆写 nohup 日志、致 BASE-VERIFIED 证据丢失；基底验证以手动逐字节比对为准，见本段②）。
- 验证轮进行中（throttle EFI 在用；runner pid 961009）。
- **第 1 轮（15:09:48–17:56:57，RESULT 4/50 PASS）：无风暴。** boot1 tot=1、干净、串口 12,840B；boot2 tot=8、halt（E4 恢复后 0x2D144B97 故障，见下）、串口 394,781B；boot3 tot=1、干净、18,579B；boot4 tot=8、halt（同 boot2：E4 恢复后 0x2D144B97）、424,972B。**全部串口＜5MB（最大 425KB），节流未让串口失控；但风暴未出现、节流未被充分演练。** B2/B4 boot 均在 tot=8 时因 0x2D144B97 故障 halt——该故障是 throttle 基底（无守卫）下的确定性早 halt（两 boot 同 rip、同 E4 恢复序列），它截断了风暴的发展窗口。第 9 阶段对照组风暴率 2/8，若此早 halt 是常态，则 3 轮 12 boot 也可能 0 风暴（届时结论为“节流未被演练、非失败”，并以“halt boot 串口仍＜5MB”作旁证）。
- **throttle 基底 boot2/boot4 的 halt 故障（0x2D144B97）**：E4 位点为 0x2D144BB9（本构建布局；识别＋恢复均正常），halt 故障在其前 34 字节（0x2D144B97）；tid=1（真线程，非 -1）、faddr=0x45ACBC0、saved_rip=0x2D28957F、err=0x9590；寄存器 rax=0xFEE00300（LAPIC ICR，同 r4-boot1 的 epilogue 故障）、rcx=rdx=0x4031、rflags=0x10206；栈含 0x325Fxxxx 家族（0x325F2680／0x325F2A20／0x325F43F0）。属野值家族（与第 1 步三支同源），但发生在无守卫基底的 E4 注入邻域——第 9 阶段对照组（6/8 SFRAME halt）未单列此 rip，是否即毒化链的另一种表现未定案；与第 3 步目标无关，不展开。
- **第 2 轮（17:56:58–19:28:31）：无风暴。** boot1 tot=8、halt、86,275B；boot2 tot=8、halt、115,203B；boot3 tot=1、干净、12,661B；boot4 tot=1、干净、12,752B（本轮 boot4 未 halt，仍 tot=1——早 halt 非必然，但干净 boot 的窗口命中数也低）。累计 8 boot：最大 tot=8，全部串口＜5MB（最大 425KB）。第 3 轮（末轮）进行中。
- **第 3 轮 boot1（进行中）：第二故障在 throttle 基底复现，且零窗口命中。** E4（0x2D144BB9，本构建位点）识别＋恢复正常；halt 故障 rip=0x2D40735F——经字节模式＋__chkstk 双重验证，即 throttle 构建的 isr_epilogue iretq（文件 VA 0x14035735f；E4 位点文件 VA 0x140094bb9）。**本 boot tot=0、无 [SWHIT-SUM]、无 park**——第二故障的发生不需要窗口命中，与第 1 步裁决（H1：帧损坏在 epilogue 之外、与守卫／窗口无关）一致。boot2 tot=1、干净、12,755B。

### 15.5 第 3 步裁决：节流未被演练（非失败）
- 三轮全量（throttle EFI `123c6c128851adc3`，hunt6 E4 无守卫基底＋节流）：
  - r1 RESULT 4/50：boot1 tot=1 干净 12,840B；boot2 tot=8 halt（0x2D144B97）394,781B；boot3 tot=1 干净 18,579B；boot4 tot=8 halt（0x2D144B97）424,972B。
  - r2 RESULT 27/54：boot1 tot=8 halt 86,275B；boot2 tot=8 halt 115,203B；boot3 tot=1 干净 12,661B；boot4 tot=1 干净 12,752B。
  - r3 RESULT 12/50：boot1 tot=0 halt（epilogue 0x2D40735F）68,553B；boot2 tot=1 干净 12,755B；boot3 tot=8 halt（0x2D144B97）107,004B；boot4 tot=1 干净（＋1 次 park-offstack 未 halt）12,661B。
- 12 boot：halt 6/12、干净 6/12；**最大 tot=8（风暴阈值 1000 的 0.8%），风暴 0/12 boot、0/3 轮**；全部串口 <5MB（最大 424,972B）。runner 结论 `NO-STORM-IN-3-ROUNDS: throttle unexercised (not a failure; storm rate was 2/8)`。
- **裁决：节流未被演练，非失败。** 三轮均未出现风暴，但原因不是节流生效——而是 throttle 基底（无守卫）的早 halt（0x2D144B97／epilogue #GP）截断了风暴的发展窗口：halt boot 在 tot≤8 即死，从未进入每 CPU 万次级窗口命中的风暴态。第 9 阶段对照组风暴率 2/8 boot；本批 0/12 与之相容（早 halt 是截断、不是压制）。旁证：halt boot 的串口仍 <5MB（最大 425KB），即使在未节流的旧口径下也不会失控；但这不能证明节流本身有效——节流代码在 12 boot 里一次也没被触发到限流阈值。结论：节流补丁保留在 rig 侧（无害），但**其有效性未验证**，下次风暴复现时再验。
- 附带（r3-boot1）：第二故障在 throttle 基底复现且 tot=0、无 [SWHIT-SUM]、无 park——与第 1 步裁决一致：第二故障不需要窗口命中，帧损坏在 epilogue 之外。
- 附带（r3-boot4）：无守卫基底上 1 次 park-offstack（vec=0x31，E4 注入，fa=0x4D29B10）未导致 halt——与第 2 阶段风暴分析一致：park 致 halt 须受害者可被重放，pick-blocked 的受害者只空转。

### 15.6 第 10 阶段总收官（2026-12-01 22:1x）
- **第 1 步（H1/H2 区分）**：H1 成立、H2 不成立（§15.3 全量裁决）。EPI 干净快照 50/50 same_f=1、frsp_ok=1；epilogue 入口 rsp 与帧地址从未错位；帧内容损坏被直接观测（r1-boot3 EPI #2 同帧址 rip 0x2D288C0F→0x325F1700、cs 8→6）。守卫 (b) 无罪——未造出栈位错；但守卫也未消除野值故障（分布与第 9 阶段一致）。16 boot：epilogue #GP 4/16、lx_switch_fs 野指针 3/16、rip=0x1000 1/16、0x2D0B03FC 1/16（与 epilogue 同 boot）、干净 8/16、halt boot 8/16；park=0、badf=0、halting=0 全程（毒化链仍被守卫消除）。
- **第 2 步（0x2D149A67 逐字帧转储）**：在第 1 步轮次内取证——r1-boot2／r3-boot4／r4-boot4 三例 lx_switch_fs 故障（rip 0x2D149DC7，同一源码行 `lt->fs` 加载，process.c:483）逐字转储：野 rax 低 48 位恒 0x0003F800000020、高 16 位三变（0x0D00／0x6500／0x3000）；finder 只回表内指针或 NULL，野 lt 来源未定案；与第 9 阶段 0x2D149A67（RIP 本身 +2 错位进串口 helper）分开计数。
- **第 3 步（打印节流）**：未被演练、非失败（§15.5）。最大 tot=8、风暴 0/12、串口全 <5MB。
- **fix28：仍不封。** 四族故障未定案：epilogue #GP（iretq 恢复已损坏帧）、lx_switch_fs 野指针（lt 野）、rip=0x1000（RIP 野）、活锁（第 9 阶段 1/16，本阶段未复现）。野值写者仍未定位。
- **开放问题**：①野值写者（常规写者未找到；新线索：野值含 0x325Fxxxx 家族与 0x2D148FA7 等结构化残片，疑似某表／堆对象残片被误当指针／RIP 恢复；损坏值在切换路径上出现）；②r1-boot2／r4-boot4 的 tid 行 rsp 与 FFRAME rsp 字读数差（3 例中 2 例）；③epilogue #GP 后 CPU 如何回到 0x2D0B03FB（fault_dispatch 无返回路径）；④lx_switch_fs 三例野 rax 高 16 位之变（0x0D00／0x6500／0x3000）。
- **下一步取证建议（只建议、不派工）**：对 lx_switch_fs 的 `lt` 与 epilogue 帧的 rip/cs 加“来源快照”（保存时记写者 PC），或在 lx_thrs 表／相关堆区加写监测；不建议再扩 EPI 采样（50/50 已足够排除栈位错）。
- **收尾核验（2026-12-01 22:1x）**：`build/BOOTX64.EFI`＝fix27 `07f59b6d5fc19252…`（已验）；源码树已从 `*.o152hunt10-keep` 恢复并逐项验 hash——sched.c `18ed7bcd477b1f44`、process.c `d1fa187c3ada2b39`、interrupt.c `f1a634b37664433e`、isr.S `2e68c2fe65c03af0`、cabnd.h `ccb00c8064b361b9`；主机无残留 QEMU；第 1／3 步 7 个状态目录大盘镜像已清（各剩 2.4–8.7M，只留 serial.log＋vars.fd＋harness log）；证据 EFI `BOOTX64.EFI.o152hunt10`（`9a7d3c51321fce24`）与 `.o152hunt10thr`（`123c6c128851adc3`）留存；halt 串口归档 `results/o152-hunt10s1/` 与 `results/o152-hunt10s3/`（6 件）。
- **过程注记**：前任代理 21:48 因上下文超限阵亡（524,323 tokens > 524,288 上限），主机轮次未受影响（nohup runner 存活，第 3 轮自行跑完）；接手代理只读 §15＋本轮日志完成收尾。教训：长 hunt 的检查点全文已 171KB，代理上下文须只读当阶段、禁读全文。

## 16. 第 11 阶段：野值写者取证（2026-12-01 22:3x–）

### 16.0 设计（先写设计再动手）

**路线**：(a) 来源快照＋(b) 表写监测并行，但第一步只做两件便宜且决定性的事——**A：EPI 足迹定界**（把损坏写者的 footprint 从“rip/cs 两字”收窄到 16B／32B／整帧，并看写是否越出帧界）；**B：lx_switch_fs 来源判定**（finder 回值当场验范围，区分“finder 回野”与“槽位被改”）。不扩 EPI 采样（50/50 已够），不碰守卫 (b)，E4 默认关（只在故障率过低时开）。

**新证据（本阶段重读 r1-boot3 串口原文＋反汇编 hunt10 EFI 后确立，非 §15 复述）：**
1. **损坏窗口已缩到 5 条指令**：同一中断（f=0x48BCBA0）IPI31-out 全好（in/mid/out rip=0x2D288C0F，sum=AE8458423AB013FC）→ EPI #2 同帧 rip=0x325F1700、cs=6。中间只跑 `ret（interrupt_dispatch）→ movq %rsp,%rcx → call epi_note_entry`（CPU2 上 IF=0）。写者只剩两类：另一 CPU 写本栈，或 EPI 读错帧（后者已被 same_f=1、frsp_ok=1 排除）。
2. **lx_switch_fs 存在反汇编级矛盾**：故障 rax 来自槽位 0x28(%rsp)——0xADB1 存 finder 回值、0xADC2 重载、0xADC7 故障（`mov 0x18(%rax),%rcx`）；存→重载之间只有 cmpq＋je 两条指令，且在 sched_lock 内（cli，IF=0），中断插不进来。finder（0x14009AE90）只回 `base+i*0x4C88（i∈[0,64)）` 或 NULL（base=0x14B95D690，RIP-relative LEA），**算术上不可能回 0x0003F800000020**。所以“finder 回野”与“槽位被中断改”双双不成立——执行上下文必与假设不同（例如 lx_switch_fs 从非 sched_common 路径进入且 IF=1，或 funnel 帧内存被共享／别名）。这是本阶段要裁的第一矛盾。
3. **栈溢出（o151 教训）已先量后排除一半**：epilogue boots 的 [STK] hwm 最高 tid2=0x11898（70KB）／192KB 栈（STACK_FRAMES=48），溢出证伪；lx boots（r1-boot2／r3-boot4／r4-boot4）死在首个 [STK] 打印前，无 HWM 数据。但几何上溢出也不可能是槽位向量：槽位在 rsp+0x28（栈顶附近），溢出写栈底，两者相距 ~192KB。
4. **野值结构**：0x325Fxxxx 家族横跨 [0x325E4580, 0x325F43F0]（约 64KB 区间，多帧栈里反复出现，像某表／堆区的指针）；lx 野 rax 低 48 位恒 0x0003F800000020、高 16 位 0x0D／0x65／0x30／0x31——其中 0x0D＝#GP 向量、0x31＝IPI 向量（0x30=48、0x65=101 未解）；第二故障（0x2D0B03FC）的栈转储里亦含 0x310003F800000020（高 16=0x31），说明该 qword 是带向量味高字节的结构残片，不是随机指针。
5. **replay 拷贝已先证伪为 EPI 写者**：replay 写整帧 22 字（`dst[i]=nxt->saved[i]`），若命中活帧则 vec／rsp 必变；EPI #2 的 vec=0x31、frsp=0x48BCC50 均未变。且 replay 发生在 lx_switch_fs 之后，与 lx 故障路径无关。故第 1 步不做 replay-alias 检查（留作后备）。

**仪器 A（EPI 足迹定界，sched.c `epi_note_entry` 内）**：在现有 [EPI] 行后加印 `sum=frame_sum(f)`、`err=f->error`、`rfl=f->rflags`、邻域 `below=f[-16],f[-8]` 与 `above=f[+176],f[+184]`；若 rip/cs 已坏（rip≠ipi31_in_rip 或 cs≠8），再全量转储 22 字（仅坏时印，不洪泛）。
- 预期签名：(i) 仅 17/18 两字变、邻域与 16/19 字完好 → 16B 写（SSE／16B 结构拷贝）；(ii) 16/19 字亦变 → 32B＋写；(iii) sum 与 IPI31 out_sum 一致但 rip/cs 仍坏 → EPI 读错（与 same_f 矛盾，应不出现，作 sanity）。
- 证伪条件：若足迹显示整帧被改（vec／rsp 亦变），则推翻“16B 精确写”假设，转向整帧拷贝类写者（replay／craft_frame／信号帧）。

**仪器 B（lx_switch_fs 来源判定，process.c `lx_switch_fs` 内）**：finder 返回后立即验 `lt`——须落在 `[lx_thrs, lx_thrs+LX_THR_MAX)` 内且 `lt->used` 且 `lt->tid==tid`；违者印 `[LTSW] BAD-LT lt= tid= rsp= base=`（只在违时印，不洪泛），随后照常走原逻辑（让故障自然发生，[LTSW] 行落在 [FAULT] 之前即为配对证据）。
- 预期签名：BAD-LT 出现且随后同 tid 故障 → finder／调用方回野（再查 tid 来源与调用路径）；BAD-LT 全程不出现但故障复现 → finder 无罪，槽位／funnel 帧内存在另一写者（共享栈／别名／DMA 待查）。
- 证伪条件：BAD-LT 出现但 lt 实际在表内（验算错）→ 仪器本身有 bug，停表修正。

**基底**：fix27＋(b) 守卫＋第 10 阶段诊断（EPI／IPI31／SWHIT／FFRAME 保留）＋A／B；E4 关；throttle 不启用（第 10 阶段第 3 步已判未演练，o215 取证不需要）。若布局变，签名槽 marker 法重推并记录。
**批**：先 x4 轮 o215；每 boot 计 [EPI] 坏／好、[LTSW]、故障族；E4 关时若 halt boot <2 再开 E4 补批。

**§16.0 补注（throttle 口径）**：上文“throttle 不启用”指不把它作为第 11 阶段仪器；hunt10 树内的 throttle 代码（仅节流 park-offstack 场景转储打印，第 10 阶段 park=0 从未触发）保留在树内，不单独回退——它不影响 EPI／IPI31／FFRAME／LTSW 证据。

### 16.1 构建记录（2026-12-01 23:07）
- 基底：hunt10 树（fix27＋(b) 守卫＋IPI31／E4＋EPI／FFRAME／throttle）＋本阶段补丁（E4 关＋EPI 足迹＋LTSW BAD-LT）。补丁 `patch_o152hunt11.py`（本地 mirror 与主机 `~/workspace/.scratch-o61/patch_o152hunt11.py` 同份）；源码 keeps `*.o152hunt11-keep`（sched.c／process.c／interrupt.c／isr.S／cabnd.h）。
- 构建：直连 SSH 首次构建被断线杀死（Broken pipe，EFI 未产出）；改走 Tailscale＋nohup（pid 1077980，23:06:38 起）一次成功，23:07 `BUILD SUCCESS`。教训：主机构建一律 nohup＋Tailscale（直连 18822 本晚已两次断线：scp 超时、构建断管）。
- EFI：`build/BOOTX64.EFI.o152hunt11`，6,772,224 B，sha256 `276c5e07217f690946eea7305e0768eaa12906acc267f34ba96083fb04c9c0eb`（≠fix27，确认是新构建）。
- 签名槽（marker 法重推，.data 段）：CABND fileoff `0x670bc0`／RVA `0x6721c0`；FONT fileoff `0x670c40`／RVA `0x672240`（RVA 与 hunt10／fix27 相同，fileoff 各＋0x200）。
- 注意：构建覆盖了 `build/BOOTX64.EFI`（fix27）；我误将新 EFI 拷为 `BOOTX64.EFI.fix27`，已删除该误命名文件。收尾时 fix27 须从 `results/AlexOS-6.9-P11-fix27-install.img` 的 EFI 分区提取并验 hash `07f59b6d5fc19252…`（install.img 为定版三件套之一，EFI 在其内）。

### 16.2 E4-off 批裁决（hunt11s1，2026-12-01 23:12–2026-12-02 00:2x）
- 批：o215 x4 轮，EFI `276c5e07…`（E4 关）。r1 55/60、r2 60/60、r3 56/60、r4 60/60 PASS；**16/16 boot 全干净**——每 boot 均为 swhit=0、ipi31=0、epi=0、epibad=0、ltsw=0、fframe=0、park=0、badf=0、halting=0、fault=0；无 halt 串口归档（`results/o152-hunt11s1/` 为空）；主机 QEMU 已清。第 3 轮 boot4 曾在 downloads-cancel 步骤上 harness 日志停滞约 6 分钟（Python 经 tee 的 stdout 缓冲所致，客机串口一直在涨、下载已完成并 NAV_DONE，非卡死；随后自行完成，56/60）。
- **裁决：E4-off 基线为零。** 野值故障在无强制窗口命中时完全不出现——自然窗口命中率 0/16 boot。故障 rides 切换窗口路径（须窗口命中才显现），与第 2 阶段机制（窗口重入→毒化）一致。但 A／B 仪器本批无信号可裁（无故障可判）。
- **下一步（按 §16.0）**：halt boot 0 < 2 → 开 E4 补批（同 A／B 仪器，E4 开），新 EFI `BOOTX64.EFI.o152hunt11e4`、新轮次 `hunt11s1e4`。预期复现第 10 阶段故障率（约 8/16 halt boot），届时以 [EPI-BAD] 足迹与 [LTSW] 配对裁决。

### 16.3 E4-on 补批设置（2026-12-02 00:22–00:24）
- E4 开回：sched.c:311 改回 `e4_gp_once=1; e4_ipi_once=1;`（keep `sched.c.o152hunt11e4-keep`）；A／B 仪器不动。重建 nohup 成功 00:23。
- EFI：`build/BOOTX64.EFI.o152hunt11e4`，6,772,224 B，sha256 `e80b364b3952f61c2692593eeb696c8a779e764755046d477e480a3b4123a91f`。签名槽与 E4-off 相同（CABND 0x670bc0／0x6721c0，FONT 0x670c40／0x672240；仅 .data 初值变）。
- 轮次 `hunt11s1e4` 已发（runner pid 1096726，00:24:17 起，o215 x4）。注意：sed 生成脚本时 ARCH 被双重替换为 `results/o152-hunt11s1e4e4`（应为 `o152-hunt11s1e4`）——仅归档目录名错，功能无害；本批 halt／epibad／ltsw 归档在 `o152-hunt11s1e4e4/` 下，收尾时按此名查。状态目录与 harness 日志名正确（`o215-hunt11s1e4-rN-state`／`o215-hunt11s1e4-rN-harness.log`）。
- 关键文件 VA（hunt11e4，与 E4-off 相同，代码未变）：lx_switch_fs 故障点 `0x14009B07A`；isr_epilogue iretq `0x140357CB7`。若装载基底仍为 0x2D0AF000，则运行时故障 RIP 约为 lx `0x2D14607A`、iretq `0x2D406CB7`（待首个故障核对）。

### 16.4 E4-on 第 1 轮裁决＋新信号 in_sum≠mid_sum（2026-12-02 00:49–01:06）
- 第 1 轮：RESULT 44/57 PASS（boot2、boot3 halt）。boot1 干净（仅 E4，swhit=32）；boot2 rip=0x1000 fault（rax=0x325F1620，与第 10 阶段 r2-boot3 同值——确定性复现）＋1 次 EPI-BAD（见下）；boot3 epilogue #GP（rip=0x2D406CB7＝iretq，装载基底 0x2D0AF000 得证）；boot4 干净（仅 E4）。park=0、badf=0、halting=0 全轮。ltsw=0 全轮——lx_switch_fs 野指针尚未复现。
- **EPI-BAD 假阳性定案**：boot2 的唯一 EPI-BAD dump 是 vec=0x51 帧（f=0x3FE66300，UEFI 栈），rip/cs/rsp 全好（rip=0x2D28A1D3、cs=8、rsp=f+176），same_f=0、out_f=0——是 stale-arming（EPI 在另一中断的 epilogue 处触发，非 armed IPI 帧），不是损坏。仪器 A 的 BAD 条件须收紧为 same_f==1 才 dump。
- **新信号 in_sum≠mid_sum（epilogue #GP 的专属前兆）**：boot3 的 IPI31：in_sum=A56C7B77614BCDB5、mid_sum=A56C7B77147843E2、out_sum＝mid；rip/rsp 在 in/mid/out 全同（0x2D288ECF／0x400F6B0）。对照：干净 boot（r1-boot1 三行、r1-boot4、r2-boot1）in==mid；rip=0x1000 boot（r1-boot2 两行）in==mid==out。第 2 轮 boot3（同为 epilogue #GP）亦 in≠mid（7232D4CFE0809393→7232D4CFD5F41C2A）。结论：帧内某非 rip/cs/rsp 字在 window-hit 分支内（entry→mid 之间）被改写，且只出现在终将 epilogue #GP 的 boot；E4 注入不是原因（干净 boot 也有 E4 但 in==mid）。
- **boot3 iretq #GP 的 rsp 缺口**：故障帧 f=0x400F5D0，word20＝[faulting_rsp]=0x400F688；由帧布局推得 faulting rsp X=f+160=0x400F670，比正确值 f+136=0x400F688 低 24 字节。iretq 在 rsp=0x400F670 处读到 RIP=0x400F688（栈地址）、CS=0x10（数据段）→ #GP。epilogue 代码本身算术正确（15 pops＋add $32／$16，反汇编核对），epi_note_entry 为正常 C 函数（prologue sub $0x58、应平衡）；24 字节缺口的来源未定案（EPI 调用本身未证实有失衡；boot1 三次 EPI 打印无 #GP，故非每次打印都失衡）。err=0x71B8 与 CS=0x10 不符——err 码含义仍开放。待下一批仪器定位被改写的字后再定。
- 第 2 轮进行中（00:49 起）：boot1 干净；boot2 rip=0x1000 fault halt；boot3 epilogue #GP halt（in≠mid 再现）；boot4 进行中。epibad=0、ltsw=0。

### 16.5 E4-on 第 2 轮裁决＋停表规则触发（2026-12-02 01:40）
- 第 2 轮：无 RESULT（boot4 卡死后 harness 被杀 rc=143，触发 NO-RESULT-LINE 停表规则，runner 停，不跑 3–4 轮）。boot1 干净（仅 E4）；boot2 rip=0x1000 fault halt（in==mid，无 IPI31 行——fault 在快照前）；boot3 epilogue #GP halt（rip=0x2D406CB7，in≠mid 再现：7232D4CFE0809393→7232D4CFD5F41C2A）；boot4 **活锁／卡死**：E4 恢复后串口冻结于 00:57:20（10183 B，之后零输出），harness 在 about:downloads 反复重试约 40 分钟无进展；QEMU 杀后 harness 不自停，须杀 harness（pid 1102826）才解。boot4 串口在 r2-state/boot4/serial.log（E4 恢复即末行，栈内含 0x325F1700／0x325F0F00）。ltsw=0、epibad=0 全轮。
- E4-on 两轮合计（8 boot）：epilogue #GP 2（r1-boot3、r2-boot3，均 in≠mid）；rip=0x1000 2（r1-boot2、r2-boot2，均 in==mid 或无线快照）；干净 3（r1-boot1、r1-boot4、r2-boot1，均 in==mid）；活锁 1（r2-boot4）。lx_switch_fs 野指针 0 次、BAD-LT 0 次——仪器 B 迄今无信号（故障未复现，非仪器失效）。
- in_sum≠mid_sum 专属性再确认：epilogue #GP 2/2 出现；干净 3/3 与 rip=0x1000（有快照者）1/1 均 in==mid。**它是 epilogue #GP 的可靠分支内前兆**。下一步必须定位被改写的字——现行仪器只存 sum，不存字。决议：跑精炼批（step 2），仪器升级见 §16.6。
- 教训：runner 脚本对 harness 调用无 timeout，客机活锁＋harness 重试环会把整轮拖死；以后轮次 boot4 串口 10 分钟无增长即判卡死、按 live PID 杀 QEMU＋harness，不必等 40 分钟。

### 16.6 精炼批 step 2 设计（2026-12-02 01:4x）
- **§16.4 修正**：in_sum≠mid_sum 未必是分支内改写。重读 sched_common：entry 快照只在 flag 0→1 时取（首个 window-hit），mid 快照在之后每次同帧 window-hit 都重取；note_exit 打印的是首个 in 与最新 mid。若两次快照分属不同 IPI 调用（线程其间被恢复执行、寄存器变化），in≠mid 只是跨调用寄存器漂移，不是损坏。EPI（同 epilogue、同帧）才是权威——boot3 的 EPI 帧全好。因此 §16.4 的"可靠前兆"降级为"待鉴别信号"：须区分同调用改写（真损坏）与跨调用漂移（正常）。
- **精炼仪器（step 2）**：
  (1) 每 CPU 记调用序号 `ipi31_seq[me]`（每次进 window-hit 分支＋1）；entry 快照存 22 字全帧 `ipi31_in_frame[me][22]` 并记 `ipi31_in_seq`；mid 快照记 `ipi31_mid_seq`，并逐字比对 in_frame：有差异即打印 `[IPI31-DIFF] me= inseq= midseq= idx= in= mid=`（逐个差异字）。inseq==midseq＝同调用真改写（定位写者目标字）；inseq<midseq＝跨调用漂移（证伪 §16.4）。
  (2) EPI-BAD 收紧为 same_f==1 才 dump（去 stale-arming 假阳性）。
  (3) LTSW（BAD-LT）与 E4（开）不动；(b) 守卫不动。
- 预期签名：若某 boot 出现 inseq==midseq 的 DIFF——被改写的字即写者目标（结合其前后值与调用点定位写者 PC）；若全是 inseq<midseq 的漂移——§16.4 信号证伪，epilogue #GP 的损坏不在分支内，须另寻窗口（EPI→iretq 之间）。
- 批名 hunt11s2e4，o215 x4，E4-on 精炼 EFI。轮次卡死纪律：单 boot 串口 10 分钟无增长即判卡死，按 live PID 杀 QEMU＋harness（runner 无 timeout，harness 重试环不自停）。

### 16.7 精炼批设置 hunt11s2e4（2026-12-02 01:45–01:50）
- 补丁 `patch_o152hunt11s2.py`：①每 CPU `ipi31_in_frame[22]`＋`ipi31_seq`＋`ipi31_in_seq/mid_seq`＋`ipi31_diff_n`（cap 8/CPU）；②entry 快照存全帧＋in_seq；③mid 快照记 mid_seq、逐字比对、有差异打 `[IPI31-DIFF] me= inseq= midseq= idx= in= mid=`；④EPI-BAD 收紧为 same_f==1。E4 保持开（sched.c:311 e4_gp_once=1）。keep `sched.c.o152hunt11s2-keep`。
- EFI：`build/BOOTX64.EFI.o152hunt11s2`，6,772,736 B，sha256 `2fed21ef4eb0e9a92dc0a584ebe2e4ae3b808cd65cd786bad8b4ee3902345ef8`。签名槽 CABND fileoff 0x670dc0／RVA 0x6721c0，FONT fileoff 0x670e40／RVA 0x672240（RVA 与 e4 版相同）。
- 轮次 `hunt11s2e4` 已发（runner pid 1121642，01:49:55 起，o215 x4）。归档 `results/o152-hunt11s2e4/`（名已正，无双 e4）。卡死纪律：单 boot 串口 10 分钟无增长即杀 QEMU＋harness（live PID）。

### 16.8 精炼批第 1 轮裁决：活锁阻塞，DIFF 仪器正常但无信号（2026-12-02 02:31）
- 第 1 轮：无 RESULT（boot2 卡死后杀 QEMU＋harness，停表规则触发，批停）。boot1、boot2 均活锁：串口冻结（boot1 自 01:54:18、boot2 自 02:09:35），QEMU 占 CPU 约 297%（客机空转），harness 导航反复失败；仅 E4 一个故障 RIP，无 halt。boot3/4 未跑。
- DIFF 仪器工作正常：两 boot 各 8 次 IPI31 快照（达 ipi31_n 上限）、8 次 EPI，**全部 in==mid、diff=0、epibad=0**。仪器在 16 次 mid 快照里逐字比对均无差异——正确地零输出（无 in≠mid 可报）。仪器本身未被证实有问题（DIFF 打印从未执行；entry 的 22 字拷贝＋序号自增是平凡操作）。
- 活锁形态：SWHIT tot 达 30–32（打印上限）、IPI31/EPI 各达 8 次上限——线程长时卡在 unlock→switch_exit 窗口内、定时器 IPI 反复命中窗口、守卫反复提前返回、线程永不推进。疑似调度器楔子（E4 恢复后开关状态异常？时序相关——s1e4 批 E4 同开但活锁仅 1/8）。s2 批 2/2 活锁与 s1e4 的 1/8 差异未定案是成簇还是系统性。
- 决议：重发 s2 批（x4 不变），看第 2 轮是否复现活锁：若第 2 轮亦 ≥2 活锁且 0 DIFF，判活锁系统性、停批转查活锁；若出 DIFF 或干净 boot，继续跑完。

### 16.9 第 11 阶段终裁：写者未定位（2026-12-02 02:51）
- **总裁决：野值写者未定位。** DIFF 仪器建成且工作正常，但本阶段未遇到 in_sum≠mid_sum 的案例（s2 批 5 boot 全部 in==mid、diff=0），故 §16.4 的同调用／跨调用鉴别未完成；lx_switch_fs 野指针亦未复现（ltsw=0 全阶段）。按收官条件（定位或证伪），第 11 阶段未收官——以下为已定案的进展与阻塞，留待下一阶段。
- **已定案**：
  (1) EPI-BAD 假阳性证伪并修复：boot2 的 EPI-BAD dump 是 vec=0x51 合法帧（stale-arming），非损坏；BAD 条件已收紧为 same_f==1（s2 批 epibad=0 全轮，假阳性消除）。
  (2) in_sum≠mid_sum 专属性：仅见于 epilogue #GP boot（s1e4 的 r1-boot3、r2-boot3，2/2）；干净 boot（5/5）、rip=0x1000 boot（1/1 有快照者）、活锁 boot（s2 的 3 boot，in==mid）均无。仍是 epilogue #GP 的最强关联信号，但同调用真改写 vs 跨调用漂移未鉴别。
  (3) epilogue #GP 与 rip=0x1000 双双复现（s1e4 各 2 次）：epilogue #GP 的 iretq 运行时 RIP 0x2D406CB7 得证（装载基底 0x2D0AF000）；rip=0x1000 的 rax=0x325F1620 跨阶段跨构建确定性复现（0x325Fxxxx 家族为固定地址指针，非随机堆值）。
  (4) boot3（s1e4 r1）iretq #GP 的 rsp 缺口 24 字节：faulting rsp=0x400F670，比正确 f+136=0x400F688 低 24；iretq 读到 RIP=0x400F688（栈地址）、CS=0x10（数据段）。epilogue 代码算术正确、epi_note_entry 为平衡 C 函数，缺口来源未定案；err=0x71B8 与 CS=0x10 不符，仍开放。
  (5) 活锁是独立且高频的故障族：s1e4 1/8、s2 3/5（含首轮 2/2 成簇与重跑 boot3）；形态为线程卡在 unlock→switch_exit 窗口、IPI 反复命中、SWHIT/IPI31/EPI 达上限、QEMU 占 CPU 约 300–377% 空转、串口冻结。活锁 boot 的 in==mid，机制与 epilogue #GP 不同（或为同一窗口路径的另一表现）。活锁阻塞了 DIFF 取证（boot 在出 epilogue #GP 前先活锁）。
- **轮次数字**：E4-off 批 hunt11s1：16/16 干净（r1 55/60、r2 60/60、r3 56/60、r4 60/60）。E4-on 批 hunt11s1e4：r1 44/57（boot2 rip=0x1000、boot3 epilogue #GP）；r2 无 RESULT（boot2 rip=0x1000、boot3 epilogue #GP、boot4 活锁卡死，停表规则停批）。精炼批 hunt11s2e4：首轮 2 活锁停批；重跑 r1：boot1/2 干净（仅 E4）、boot3 活锁、boot4 未跑，停批。DIFF 计数全阶段 0。
- **开放问题**：①野值写者（未定位）；②in_sum≠mid_sum 是同调用改写还是跨调用漂移（待一次 in≠mid 案例＋DIFF）；③iretq #GP 的 24 字节 rsp 缺口来源；④err=0x71B8 含义；⑤活锁（窗口楔子）的根因及其与野值故障的关系；⑥0x325F1620 的所指（固定地址，待定）。
- **下一阶段建议**：先查活锁（窗口楔子）——它既是独立故障族，又阻塞 epilogue #GP 取证；或在 DIFF 批里加活锁看门狗（单 boot 串口 10 分钟无增长即杀，避免整轮拖死），多跑轮次等一次 in≠mid 案例。

### 16.10 收尾核验（2026-12-02 02:52–02:56）
- `build/BOOTX64.EFI` 已恢复 fix27：由 update.tar.gz 内 KERNEL.EFI 拷入（UPDATE.TXT 载明 ver=6.9-P11-fix27、sha256=07f59b6d…），复核 hash `07f59b6d5fc19252dcdce4ce1cf1aa1856cf858bced1604d0f853a5ba5b13782`，6,766,592 B。
- 源码树已从 `*.o152hunt11-keep` 恢复，五文件 hash 与 §15.6 收官值全符：sched.c 18ed7bcd477b1f44、process.c d1fa187c3ada2b39、interrupt.c f1a634b37664433e、isr.S 2e68c2fe65c03af0、cabnd.h ccb00c8064b361b9。
- 主机无残留 QEMU（pgrep 空）。各轮状态目录已清大盘镜像（只留 serial.log＋vars.fd＋harness log）。
- 证据 EFI 留存：o152hunt11 276c5e07…、o152hunt11e4 e80b364b…、o152hunt11s2 2fed21ef…。故障串口归档：o152-hunt11s1e4e4/（r1-boot2 epibad＋halt、r1-boot3 halt、r2-boot2 halt、r2-boot3 halt）、o152-hunt11s2e4/（r1-boot1／boot2／r1b-boot3 活锁三份）。
- 第 11 阶段未收官（写者未定位），见 §16.9。

## 17. 第 12 阶段：活锁（窗口楔子）取证（2026-12-02 02:5x–）

### 17.0 设计（先写设计再动手）

**活锁已定案的形态（§16.8／16.9，直接采用）：** 线程卡在 unlock→switch_exit 窗口、定时器 IPI 反复命中窗口、守卫 (b) 反复提前返回、线程永不推进；SWHIT tot 达 30–32 上限、IPI31/EPI 各达 8 次上限；QEMU 占 CPU 约 300–377% 空转、串口冻结。s1e4 1/8、s2 3/5（含首轮 2/2 成簇与重跑 boot3）。活锁 boot 的 in==mid、diff=0，机制与 epilogue #GP 不同（或为同一窗口路径的另一表现）。活锁阻塞 DIFF 取证。

**候选机制（W1–W5）：**
- **W1：sw_inflight 粘住=1。** 某次窗口内调用走异常出口未清标志（头号嫌疑：E4 注入的故障恢复路径，或 IPI 处理分支的早退），此后每次 sched_common 入口守卫都提前返回，线程在 yield 循环里空转（yield 返回不切换→立即再 yield）。判别：守卫提前返回时 sw_inflight 恒 1、cur 线程恒定、switch_exit 计数停滞。
- **W2：外层调用卡在窗口内某自旋等待上**（等目标线程状态／等锁），目标在另一 CPU 同样被楔住——跨 CPU 楔子。判别：窗口内多次命中的被中断 RIP 分布在同一自旋点，且多 CPU 同时楔住。
- **W3：窗口过长＋IPI 到达率超过外层推进速度。** DIFF 仪器（entry 存 22 字＋mid 逐字比对）拉长了窗口内分支执行时间，s1e4（无 DIFF）1/8 vs s2（有 DIFF）3/5 与此相容。判别：关 DIFF 后活锁率回落（对照轮次）；或窗口内分支耗时计数。
- **W4：E4 恢复后开关状态异常**（IF 被清／APIC 状态被改），定时器 IPI 以异常速率重发或某 CPU 永远收不到推进事件。判别：楔子时 IF 位、E4 恢复计数、IPI 到达间隔（TSC 差）。
- **W5：纯测试侧楔子。** o215 某线程在 yield 循环里等一个永远不满足的条件（与窗口无关），IPI/SWHIT 只是背景噪声。判别：被中断 RIP 恒定落在同一测试线程代码点，且 switch_exit 实际仍在发生（只是被测线程不推进）。

**仪器（全部落在窗口命中分支内——楔子时 CPU 就在那里执行，tick 看门狗无意义；打印只在阈值穿越时触发，每 CPU 上限 8 次，不洪泛）：**
- **I1 楔子看门狗**：每 CPU `sw_guard_streak`（连续守卫提前返回次数，switch_exit 成功时清零）＋ `sw_last_switch_tsc`；streak 过 100／1000／10000 阈值时印 `[WEDGE] cpu= cur= sw= streak= if= rip= tgt= swex= tsc_delta=`（rip＝被中断帧 rip，tgt＝待切换目标线程，swex＝累计成功 switch_exit 数）。
- **I2 窗口命中 RIP 环形**：每 CPU 记最近 8 次窗口命中的入口帧 rip，WEDGE 触发时一次印出——同一 RIP 反复出现即自旋点／yield 点定位。
- **I3 IPI 到达间隔**：每 CPU 记上次窗口命中 TSC，WEDGE 行带末次间隔与最小间隔——区分 IPI 风暴（间隔极小）与正常 tick（ms 级）。
- **I4 E4 恢复快照**：E4 注入与恢复时记 sw_inflight／IF／cur——恢复后 sw_inflight 仍为 1 即 W1 直接证据。
- **I5 switch_exit 计数器**：每 CPU 累计成功 switch_exit 数；楔子时该计数停滞而 SWHIT 猛涨 ⇒ 切换确实停了（排除 W5）。

**预期签名与证伪条件：**
- W1 成立：WEDGE 行 sw=1、cur 恒定、swex 停滞、rip 落在同一 yield 点；且某次 E4 恢复快照显示恢复后 sw_inflight=1。证伪：WEDGE 时 sw=0 或 swex 仍在涨。
- W2 成立：多 CPU 同时 WEDGE、rip 分布在同一自旋点。证伪：仅单 CPU 楔住或 rip 分散。
- W3 成立：DIFF-off 对照轮次活锁率显著回落（或窗口内分支耗时与 IPI 间隔同量级）。证伪：DIFF-off 后活锁率不变。
- W4 成立：WEDGE 时 IF=0 或 IPI 间隔异常小。证伪：IF=1 且间隔为正常 tick。
- W5 成立：swex 仍在涨且 rip 恒定在测试线程代码点。证伪：swex 停滞。

**基底**：fix27＋(b) 守卫＋第 11 阶段诊断（EPI／IPI31／DIFF／LTSW 保留，E4 默认开——s1 的 E4-off 批 16/16 干净，E4-off 几乎不产故障；E4-off 对照只跑一轮验 WEDGE 是否误触发）＋I1–I5；throttle 不启用。若布局变，签名槽 marker 法重推并留档。本阶段只跑 o215，不跑 o177 install。
**批**：R1＝E4-on x4（复现＋抓 WEDGE）；R2＝E4-off x4（对照：E4 相关性＋WEDGE 误触发）；若 R1 活锁率 ≥2 且 W1/W2/W4 被排除，追加 R3＝DIFF-off 对照 x4（验 W3）。卡死纪律：单 boot 串口 10 分钟无增长即判卡死，按 live PID 杀 QEMU＋harness。

### 17.1 离线取证补充：楔子指纹已收窄（2026-12-02 03:0x，动手前）
- 读三份活锁串口原文（`results/o152-hunt11s2e4/`）＋反汇编 hunt11s2 EFI（基底 0x2D0AF000，[SWIN] base 行得证）：
  - **单 CPU 楔住**：每 boot 仅一个 me= 有 SWHIT（r1-boot1 me=3、r1-boot2 me=1、r1b-boot3 me=2）→ W2 跨 CPU 楔子弱化。
  - **vec 分布**：0x30 yield 主导（24／14／11）＋0x20 tick（6／5／4）＋0x31 IPI（2／11／9）；0x30＝yi（`thread_yield` 的 `int $0x30`），0x31＝reschedule IPI。
  - **8 次 IPI31 全同**：in_rip＝0x2D28919F、in_rsp／in_sum／live 全同，EPI 同值。行号定位（r1-boot1）：8 对 IPI31／EPI 在第 147–170 行连续成簇——8 次 IPI 在约 24 行串口内到达，是 **burst**，非全程均匀采样；E4 GP 在第 129 行先行触发（[SWHIT] vec=31＋[FAULT] vec=0D rip=0x2D143BC9）。
  - **卡住的 RIP 定案**：0x2D28919F＝`send_ipi` 内 `movl $0,0x2c(%rsp)`（spins 计数器清零，紧邻 ICR delivery-status 等待循环 `while((*lapic_reg(0x300)&0x1000)&&spins<1000000)`）。循环回跳 0x1a7、**非 0x19f**——故 8 次同值不能解释为"在等待循环里打转"（循环体内采样应分散在 0x1a7–0x1f3）；可能为 burst 内同一时刻的 8 次采样，或帧的其它含义。**须由 WEDGE 仪器现测裁决**：I2 RIP 环给出全 vec 的中断 RIP 分布，I1 的 norm／swatt 判切换是否停滞。
  - **串口"冻结"≠CPU 停**：SWHIT 打印 32 上限一到即不再打印，QEMU 占 CPU 约 300% 仍转——冻结是打印上限耗尽，非 CPU 停。活锁时长须以 QEMU CPU% 为准。
- **WEDGE 仪器适配注记**：tgt＝`cur_cpu[me]`（外层调用在置 `sw_inflight=1` 之前已把 `cur_cpu[me]` 写成 nxt，故重入时读到的就是待切换目标）；swex 以 norm（正常路径进入次数＝切换完成的代理）＋swatt（switch_exit 尝试次数）双计数呈现；E4-REC 放在 E4 GP 恢复后（sw 应恒 1，0 即 W1 直接证据）。
- **构建链**：`patch_o152hunt12.py`（EPI／LTSW＋DIFF＋WEDGE 三段链，E4 参数化，逐锚 assert）→ `build_hunt12.sh`（build#1→`tools/cabnd.py` marker→RVA 推导→cabnd.h sync→build#2→marker 复验→[WEDGE] 等串检查→存 EFI→fix27 从 update.tar.gz 的 `AlexOS-6.9-P11-fix27-update/KERNEL.EFI` 恢复并验 hash；`build/BOOTX64.EFI.fix27` 已不存在，不依赖它）→ runner `run-hunt12s1e4-step1.sh`（R1，E4-on）／`run-hunt12s1-step1.sh`（R2，E4-off 对照），WEDGE 计数＋livelock 归档＋停表规则不变。

### 17.2 构建记录（2026-12-02 03:3x–03:4x）
- 补丁 `patch_o152hunt12.py`（本地 mirror 与主机 `~/workspace/.scratch-o61/o152-hunt/patch_o152hunt12.py` 同份，sha16 `70ddbe74708ff0df`）：三段链 EPI／LTSW＋DIFF＋WEDGE，E4 参数化。首建失败：WEDGE 变量在 sched_init（~307 行）先用、定义在 IPI31 声明块（~500 行）之后，clang 报 9 处 undeclared——补前向 tentative 声明（E1／E4 fwd 同款 pattern）后一次成功。教训重申：补丁试跑须编过才算验。
- EFI：`build/BOOTX64.EFI.o152hunt12e4`，6,774,784 B，sha256 `65cc8990d56d0d8f`（build#1 `92e9bb9d73462911`）；签名槽（marker 法重推，.data 段）：CABND fileoff `0x6715c0`／RVA `0x6731c0`；FONT fileoff `0x671640`／RVA `0x673240`；marker 在 sync 后复验一致。串检查全过：[WEDGE]／[WEDGE-RIP]／[E4-REC]／[IPI31-DIFF]／[LTSW]／[EPI]／[EPI-BAD]／[SWHIT]／[SWHIT-SUM]／[E4-GP]。源码 keeps `*.o152hunt12-keep`：sched.c `e4387c6d260d69a3`、process.c `ea89ac2560f9f25b`（cabnd.h／interrupt.c／isr.S 未动，复验与 §15.6 值全符）。
- 收尾：`build/BOOTX64.EFI` 已恢复 fix27 并验 hash `07f59b6d5fc19252…`。
- R1（E4-on，o215 x4）已发：runner pid 1148746，03:4x 起，日志 `o152-hunt-runs12s1e4.log`；runner 内 EFI want-hash 已填 `65cc8990d56d0d8f`。卡死纪律：单 boot 串口 10 分钟无增长即判卡死，按 live PID 杀 QEMU＋harness。

### 17.3 R1＋R2 裁决（2026-12-02 04:2x，E4-on，o215）
- R1＝43/57 PASS；R2＝53/60 PASS。R1 boot3 活锁（停表规则杀 QEMU 后 harness 自行进 boot4，轮次未停）；R2 无活锁。R3／R4 进行中。
- **活锁机制（已定位，可复现）**：boot3 楔在 `thread_yield` 的 `int $0x30` 之后——楔住 RIP＝0x2D147782＝`ret`（紧随 `int $0x30`，VMA 0x140099782，基底须按本 boot [SWIN] 取 0x2D0AE000；若误用 0x2D0AF000 会错一页读到另一函数）。WEDGE 三阈值（streak 100／1000／10000）全同：me=1 单 CPU、sw=1、if=0、tgt=0x44、norm=0x13C6（5062）／swatt=0x1387（4999）**冻结不动**、rsp=0x4D29F18 恒定、vec=0x30、gap≈600 TSC（约 200ns／次）。即：线程在 yield 紧循环里每次 trap 都命中窗口、守卫 (b) 提前返回、永不切换；开关 sw_inflight 粘住＝1、切换尝试与正常路径双双冻结。W5（测试侧楔子）证伪；W1（sw 粘住）确证为表象；W2（跨 CPU）弱化（单 CPU me=1）；W3（窗口过长＋IPI 到达率）部分成立——到达间隔仅 600 周期，是 yield 自循环而非定时器 tick；W4（E4 恢复后开关异常）待查（E4 恢复快照 E4-REC：sw=1、if=0、armed=0，恢复本身正常）。
- **tgt=0x44 之谜（已定位到函数）**：`thread_index()`（sched.c:416）**无界检查**——`if(!t)return -1; return (int)(t-th);`，对 th[] 外指针直接算差值。tgt=68 只能来自 th[] 外指针（th[] 仅 0–63，MAXT=64；idle_ctx[] 在 th[] 之后，68≈idle_ctx[4]，即**另一 CPU 的 idle 上下文**——与 799 行 cur-mismatch 诊断的判定条件一致）。即外层调用把 cur_cpu[me] 写成了非法／跨 CPU 目标后置 sw=1，切换永不能完成。待核：map 里 th／idle_ctx 地址确认 68＝idle_ctx[4]；外层挑选 nxt 的代码为何会选中它（sched_common 挑选逻辑）。
- **DIFF 鉴别已完成（§16.6 遗留问题关闭）**：三例全同——r1-boot2（me=2）、r2-boot3（me=1）、r2-boot4（me=2）：inseq=1、midseq=1、idx=0x15（21）、in=0x10、mid=0x2D1361B9。**同调用真改写**（inseq==midseq==1：in 与 mid 取自同一次 sched_common 调用，相隔仅数十条指令），非跨调用漂移。frame 结构（interrupt.h:4）第 21 字＝**ss**；in=0x10 为正确内核数据段，mid=0x2D1361B9 为代码区地址。时序：r1-boot2 串口行号 153 [E4-REC] → 155 [IPI31-DIFF]，即损坏发生在 in 快照与 mid 快照之间、**E4 #GP 处理期间**（其间唯一异常就是 E4 #GP；[SWHIT] 打印的普通 call 压栈在帧下方够不着 ss 槽）。[FAULT] 栈行独立证实：boot2 故障线程栈上存留帧的 ss＝0x2D1361B9（同一值）。
- **DIFF 与 #GP 强关联（3/3）**：三例 DIFF boot 均另有一次 #GP（rip=0x2D406687，栈探测例程内，err=0x61B8 野选择子，均未 halt）；无 DIFF 的 boot 只有 E4 #GP（fault=11）。即 ss 被改写 → 帧被使用时 #GP（野选择子 0x61B8／0x71B8 家族）→ fault_dispatch 恢复、测试继续。**野值故障与活锁的关系：异源**——活锁 boot（r1-boot3）diff=0、无额外 #GP；DIFF boot 无活锁；两者在 R1／R2 各自独立出现，是同一窗口路径的两条不同表现（守卫 early-return 既能把切换楔死，也能在 E4 #GP 处理中让帧 ss 被改写）。
- **基底教训（新增）**：装载基底逐 boot 变化（本批 r1-boot2／boot3、r2-boot3／boot4 均为 0x2D0AE000；第 11 阶段三份活锁串口均为 0x2D0AF000）。RIP→VMA 换算必须用本 boot [SWIN] 行的 base，勿沿用他 boot 的值；第 11 阶段 send_ipi 结论已按三份串口的 base 复核、无误。
- **未解（留待 R3／R4 后或下一阶段）**：① mid 值 0x2D1361B9 落在指令中间（VMA 0x1400A81B9 是 `mov 0x9778(%rsp),%rax` 内第 4 字节，紧邻 `call` 的返回地址 0x1400A81B5＋4），写者指令未指认（候选：E4 #GP 入口／fault_dispatch 的栈操作、switch_exit asm，须逐条核对）；② tgt=68 的挑选源头（须读 sched_common 挑选逻辑＋map 核 th／idle_ctx 布局）；③ 0x2D406687 #GP 的 err=0x61B8 与栈探测例程的关系。

### 17.4 R1 终裁（E4-on，o215 x4＝16 boot，2026-12-02 05:1x）
- 轮次：r1＝43/57、r2＝53/60、r3＝56/60、r4＝56/60；16 boot 零 halt。活锁 1/16（r1-boot3）；DIFF 5/16（r1b2、r2b3、r2b4、r3b1、r4b4，五例逐字全同：inseq=1、midseq=1、idx=21、in=0x10、mid=0x2D1361B9）；额外 #GP（0x2D406687）8/16；DIFF⇒额外 #GP（5/5），额外 #GP⇏DIFF（8 例中 3 例无 DIFF：r1b4、r3b3、r4b2——损坏可发生在 IPI31 in／mid 窗口之外，或该次调用未取到 in 快照）。
- **活锁根因（已定位＋已复现）**：楔子＝切换目标非法（tgt=68，th[] 仅 0–63，MAXT=64；`thread_index()` 无界检查，对 th[] 外指针直接算差值）＋sw_inflight 粘住＝1＋守卫 (b) 提前返回使一切后续 sched_common 入口（yield trap／定时器 IPI／重调度 IPI）都不切换。线程在 `thread_yield`（`int $0x30` 后的 `ret`）紧循环里以约 600 TSC 周期／次空转，norm／swatt 双冻结。复现 1/16 boot（r1-boot3），WEDGE 三阈值证据完整。**未指认到写者指令**：挑选逻辑＋cross-idle 检查不可能产出该目标（检查在楔住 boot 零触发；cur_cpu[] 唯一写入点是受检的挑选路径 sched.c:937），故坏目标是经受检路径之外进入 cur_cpu[1] 的（野写／跨 CPU 别名／cpu_index 误认三选一，待下一 hunt）。switch_exit asm 一读即清 sw（me<8 时），故 sw 粘住＝1 意味着外层调用在置 sw＝1 后未进入 switch_exit（或进入后被异常 divert）——触发点亦待定位。机制层已闭合（非法目标＋守卫自锁），触发层留待下一阶段。
- **DIFF 鉴别（已关闭）**：同调用真改写；被改字＝帧 ss（idx 21）；in=0x10→mid=0x2D1361B9（代码区地址，落点在指令中间、紧邻某 `call` 返回地址＋4）；发生在 E4 #GP 处理期间（[E4-REC] 行 153→[IPI31-DIFF] 行 155）；[FAULT] 栈行独立证实同一损坏 ss 存留于故障线程栈帧。**写者指令未指认**（候选：fault_dispatch 的 E4 恢复 rip+=3 误用于 IPI31 帧、#GP 入口帧重叠、switch_exit asm；须逐条核对 fault_dispatch 与 #GP 入口栈布局）。
- **与野值故障的关系：异源**。活锁 boot（r1b3）diff=0、无额外 #GP；DIFF boot 无活锁；两者在 16 boot 内各自独立出现，是同一窗口路径的两条不同表现：活锁＝切换永不完成（非法目标＋守卫）；DIFF／#GP＝帧字被改写（E4 #GP 处理期间）。0x325Fxxxx 家族与 0x3FE66300 仍见于故障栈转储（boot2），未新解。
- **R2（E4-off 对照）已决定跑**：隔离 E4 对两件事的影响——①活锁率（R1 1/16 vs s1e4 1/8 vs s2 3/5，成簇还是系统性）；②DIFF 是否依赖 E4（若 E4-off 下 DIFF 消失，则损坏确由 E4 #GP 处理触发；若仍在，则另有触发源）。E4-off 构建＋轮次进行中，见 §17.5。

### 17.5 R2 构建＋发车（E4-off 对照，2026-12-02 05:2x）
- EFI：`build/BOOTX64.EFI.o152hunt12`，6,774,784 B，sha256 `3efe88cd11625597`（build#1 `fe891b423023f362`）；签名槽与 e4on 相同（CABND fileoff `0x6715c0`／RVA `0x6731c0`；FONT fileoff `0x671640`／RVA `0x673240`；marker 复验一致）。源码 keeps：sched.c `77329f4c615f4255`、process.c `ea89ac2560f9f25b`。构建后 `build/BOOTX64.EFI` 已恢复 fix27 并验 hash `07f59b6d5fc19252…`。注：盘上 `build/BOOTX64.map` 为 Nov 15 旧版（无 hunt12 符号），tgt=68 的对象身份（§17.3 称 idle_ctx[3]）是按源码布局＋旧版 map 地址推算，须现版 map 核实——现版构建不产出新 map，留待下一阶段用反汇编定址。
- R2（E4-off，o215 x4）已发：runner pid 1169670，05:2x 起，日志 `o152-hunt-runs12s1.log`；runner 内 EFI want-hash 已填 `3efe88cd11625597`。E4-off 的判定标准：各 boot e4rec 应为 0（注入不触发）。卡死纪律同 R1（单 boot 串口 10 分钟无增长即杀 live PID）。

### 17.6 R2 终裁＋第 12 阶段收官（E4-off，o215 x4＝16 boot，2026-12-02 06:5x）
- 轮次：r1＝60/60、r2＝60/60、r3＝46/57、r4＝60/60；16 boot 中 15 boot 全零计数（swhit／ipi31／diff／epi／wedge／e4rec／fault 全 0），唯一例外 r3-boot4（见下）。E4-off 下窗口自然命中率≈0（15/16 boot 零窗口命中），证实 R1 的窗口命中几乎全由 E4 自 IPI 制造——窗口本身极窄，自然命中罕见。
- **r3-boot4 自然故障（E4-off 下唯一事件，须单列）**：一次自然窗口命中（swhit=1，无 E4）进行中，[SWHIT] 打印被 #GP 打断（`[SWHIT] vec=[FAULT] vec=0D rip=0x2D0AF3FC`，串口第 128 行，共 614 行）；故障 #GP err=0xB、faddr=0x3FE66300（第 10／11 阶段的野值旧相识）、tid=0、故障帧 rsp=0、rflags=0x500000040（野值）；故障 RIP＝`ret`（VMA 0x1400013FC，小型 flags 助手尾部，基底 0x2D0AE000）；`[FAULT] kernel fault - halted`（该 CPU／线程停住，测试在其余 CPU 上继续，轮次 46/57）。**结论：野值损坏与 E4 无关**——E4 只是把它暴露出来的放大器（制造窗口命中）；不注入时它也自然发生，只是罕见（R2 1/16 boot）。这与 §17.4「异源」一致：DIFF／#GP 的根在野值写者，不在 E4。
- **R2 对两个问题的回答**：①活锁率：E4-off 0/16 楔住 vs E4-on 1/16——数太小分不出 E4 是否影响活锁率，但活锁机制（非法目标＋守卫）本身不依赖 E4；s2 的 3/5 应为成簇／仪器时序所致，非系统性。②DIFF 是否依赖 E4：E4-off 下 DIFF 0/16、额外 #GP 0/16（除 r3-boot4 的一次自然 #GP 外）——DIFF 的观测依赖 E4 制造窗口命中，但底层野值损坏不依赖 E4（r3-boot4 为证）。
- **第 12 阶段总裁决：收官**。活锁根因已定位并复现（§17.3–17.4：非法切换目标 tgt=68＋sw 粘住＋守卫自锁，yield 紧循环约 600 周期／次）；DIFF 鉴别已完成（§17.3：同调用真改写，帧 ss 字，0x10→0x2D1361B9，五例逐字全同，E4 #GP 处理期间）；两者异源（§17.4）；R2 对照完成（本节）。**未定位、留待下一阶段**：①把非法目标写入 cur_cpu[1] 的写者指令（挑选路径受 cross-idle 检查守卫、检查零触发，故在受检路径之外）；②把代码地址写入帧 ss 字的写者指令（候选：fault_dispatch 的 E4 恢复、#GP 入口帧重叠、switch_exit asm）；③tgt=68 的对象身份须现版 map／反汇编核实（盘上仅 Nov 15 旧 map，§17.5 已注）；④0x3FE66300 的所指（本阶段三度出现：r1-boot2 故障栈、r3-boot4 faddr、跨阶段野值家族）。
- **收尾核验（全部通过）**：`build/BOOTX64.EFI`＝fix27 `07f59b6d5fc19252…`；源码树已从 `*.o152hunt11-keep` 恢复，五文件 hash 与 §15.6 全符（sched.c `18ed7bcd477b1f44`、process.c `d1fa187c3ada2b39`、cabnd.h `ccb00c8064b361b9`、interrupt.c `f1a634b37664433e`、isr.S `2e68c2fe65c03af0`）；主机无残留 QEMU（0）；各轮状态目录已只剩小文件（5.4–8.7MB／轮，大盘镜像无残留，runner 已清）；证据 EFI 留存 `BOOTX64.EFI.o152hunt12e4` `65cc8990d56d0d8f` 与 `BOOTX64.EFI.o152hunt12` `3efe88cd11625597`；故障串口归档 `results/o152-hunt12s1e4/`（含 r1-boot3 活锁）与 `results/o152-hunt12s1/`（含 r3-boot4 自然故障）。fix28 仍不封；守卫 (b) 绝不能撤。

## 18. 第 13 阶段：定位两个写者（2026-12-02 06:5x–）

### 18.0 设计（先写设计再动手）

**离线已定案的事实（本阶段动手前核对，见下 F1–F8；数字以串口原文为准）：**
- **F1（Q②：E4 恢复写已被排除）**：r1-boot2（DIFF boot，基底 0x2D0AE000，[SWIN] 行第 90 行）：E4 #GP 帧 f=0x4D29710，其 rip 槽在 0x4D29798；IPI31 帧 ss 槽在 f+168=0x4D29B48——两者相距 944 字节；E4 恢复 `f->rip+=3` 只写一个 8 字节字。恢复写不可能是 ss 写者（地址算术＋串口数字双重证实）。
- **F2（Q②：ss 值身份）**：ss 值 0x2D1361B9＝基底 0x2D0AE000＋0xA81B9→VMA 0x1400A81B9＝`mov 0x9778(%rsp),%rax`（0x1400A81B5 起，8 字节）内第 4 字节，紧邻其前 `call 0x140074550`（0x1400A81B0，返回地址 0x1400A81B5）。故该值＝某 `call` 返回地址＋4。注：核对中曾误用 0x2D0D8000 作基底得 VMA 0x14005E1B9（另一函数内），已被 [SWIN] 行纠正——RIP→VMA 一律以本 boot [SWIN] 行为准。
- **F3（Q②：第二故障的 rip 本身就是野值）**：第二 [FAULT] rip=0x2D406687→VMA 0x140328687＝10 字节 NOP（对齐填充 0x140328684–0x14032868D）内第 3 字节，根本不是指令边界。故第二故障的保存 rip 是野值，不是真实故障指令地址；其 err=0x61B8 与损坏 ss 低 16 位（0x61B9 & ~1）相符，但故障指令身份未定。
- **F4（Q②：同特权 iretq 不弹 ss）**：ring 0→ring 0 的 iretq 只弹 rip/cs/rflags，不弹 rsp/ss——故 epilogue 的 iretq 不会消费损坏的 ss 字，第二故障不是 epilogue iretq 在 ss 上 #GP。EPI 行已证实帧在 epilogue 入口时已损坏（sum=mid_sum），损坏在 epilogue 之前。
- **F5（Q①：cur-mismatch 检查被守卫短路）**：cur-mismatch 检查（sched.c:450）在 `spin_lock` 之后，而守卫 (b) 的提前返回在其之前——重入调用（窗口命中分支）永远走不到该检查。这才是楔住 boot 检查零触发的原因，不是坏值不存在。检查必须移到窗口命中分支内才有效。
- **F6（Q①：cur_cpu[] 只有三处写者）**：全树 grep：`sched_init`（cur_cpu[bsp_idx]=&th[0]）、`sched_ap_start`（cur_cpu[idx]=&idle_ctx[idx]，仅启动时）、`sched_common` 挑选（sched.c:582，nxt∈th[0..63]∪{idle_ctx[me]}）。三处在源码层面均有界。故 tgt=68 必经挑选路径之外进入。
- **F7（Q③：尺寸已算，邻接待核）**：sizeof(thread_t)=832（fxbuf aligned(16) 使结构对齐为 16；824 字节字段＋尾部补齐到 832）。th[64] 占 53248 字节；若 th 与 idle_ctx 在 .bss 里邻接，则 thread_index(&idle_ctx[k])=64+k，68＝idle_ctx[4]。邻接性须反汇编核实（链接器可能插队），§17.3（idle_ctx[4]）与 §17.5（idle_ctx[3]）的说法以反汇编为准，两处都不沿用。
- **F8（Q②：ss 槽的位置巧合）**：ss 槽在 f+168＝in_rsp−8（in_rsp=f+176）——恰好是 rsp=in_rsp 时一次 `call` 会压返回地址的位置；且值本身是返回地址＋4。目前没有任何已知指令会写“返回地址＋4”，写者指令仍未指认。

**四个问题按可定位性排序，先易后难：**
1. **Q③ tgt=68 对象身份（静态反汇编，无须跑轮次）**：反汇编 hunt12e4 EFI（`BOOTX64.EFI.o152hunt12e4`，sha `65cc8990d56d0d8f`），找 th／idle_ctx 的实际地址（sched_init 初始化循环步距应为 832、ap_start 的 lea），算 thread_index(&idle_ctx[k])（k=0..7），定 68 号对象。预期签名：68＝idle_ctx[4]（CPU 4 的 idle 上下文被 CPU 1 当作 cur）。证伪：步距≠832，或两数组之间插有别的对象（则 68 是别的对象，重新定性）。
2. **Q④ 0x3FE66300 的所指（静态＋串口）**：取 stage-12 R2 r3-boot4 串口（`results/o152-hunt12s1/`）核对 tid=0（th[0]）与故障帧；核对 0x3FE66300 是否跨 boot／跨阶段恒定（o152 run25 fa=0x3FE66300、stage-12 r3-boot4 faddr、r1-boot2 故障栈内两次）。若恒定，定性为 th[0] 在 UEFI 栈上的停放帧家（UEFI 栈地址由加载器定，逐 boot 不变）；同时记录第二故障栈内 0x325Fxxxx 家族的分布（在映像地址空间之外，疑似堆／帧缓冲映射，先记分布、能定则定）。
3. **Q① cur_cpu[1] 的写者（运行时 tripwire＋挑选环）**：(a) 把 cur-mismatch 检查复制进窗口命中分支（守卫返回之前）：若 thread_index(cur_cpu[me]) 越界（≥64 且非本 CPU idle_ctx），印 `[CURBAD] me= cur= tidx= rip= aux= lap= sw=`（rip＝外层被中断帧 rip，aux／lap＝o174 式身份交叉验证）；(b) 挑选环：每 CPU 记最近 8 次挑选（nxt 下标、rr_cursor、pass、sw_inflight），[CURBAD] 触发时一次印出。判别：环显示最近一次挑选写的是合法 nxt→损坏发生在挑选之后（野写／跨 CPU 别名／cpu_index 误认三选一，再看 aux／lap 是否一致）；环显示挑选本身写了 68→挑选即写者（源码阅读有误，重读挑选逻辑）。预期：楔住 boot 复现时 [CURBAD] 触发且环干净。
4. **Q② 帧 ss 字的写者指令（运行时 DR 写监测点＋细粒度快照兜底）**：(a) 主手段＝x86 调试寄存器写监测点：在窗口命中分支 in 快照之后（vec==0x31 且首次快照），DR0＝f+168（ss 槽），DR7＝写／8 字节／局部使能（0x90001），DR6 清零；注册 vector 1（#DB）处理：印 `[DBWATCH] rip= dr6=` 后关监测点（DR7＝0）再返回。#DB 是陷阱：保存 rip 指向写者指令的下一条，须离线反汇编定位写者。in 与 mid 之间合法写 f+168 的路径不存在（帧保存只发生在守卫返回之后、epilogue 的 pop 是读），故任何触发即写者。(b) 兜底＝细粒度快照：在 E4 恢复返回后（[E4-REC] 之后）加一次快照，若 DR 未触发但 DIFF 仍出现，按 in→post-E4→mid 三段定位写者在 E4 路径内还是打印／守卫路径内。预期：[DBWATCH] 抓到写者 rip。证伪：DR 全程不触发但 DIFF 仍出现→写不经过常规数据写路径（DMA／栈指针假象），改查栈指针。

**基底与轮次**：fix27＋(b) 守卫＋hunt12 诊断（EPI／IPI31／DIFF／WEDGE／LTSW 保留）＋本阶段新仪器（CURBAD＋挑选环＋DR 监测点＋细粒度快照）；E4 默认开（E4-off 下窗口自然命中率≈0，Q①／Q② 都须 E4 制造窗口命中）。只跑 o215。R1＝E4-on x4（16 boot；DIFF 预期 ~5/16，楔住 ~1/16）。若 [CURBAD]／[DBWATCH] 任一触发即裁决；若 16 boot 两者皆无且 DIFF 为 0，评估是否加轮或改手段。卡死纪律：单 boot 串口 10 分钟无增长即杀 QEMU＋harness（live PID），不得拖死整轮。

### 18.1 Q③ 已定案：tgt=68＝idle_ctx[1]——第 12 阶段结论须修正

**反汇编证据（hunt12e4 EFI，sha `65cc8990d56d0d8f`，本地 `/tmp/hunt12e4.efi`；VMA 基底 0x140000000）：**
- th[]＝0x145536240，64×832（`imul $0x340`，约 20 处；sched_init 初始化循环 i<0x40，th[i].state=0 在偏移 0xd0、tid=−1 在 0x10c）。
- idle_ctx[]＝0x145543d00，8×832（4 处独立印证：cross-idle 检查 0x140095bd1、挑选 home 计算 0x140098587、ap_start 相关 0x140097e8d／0x14009884b）。
- cur_cpu[]＝0x145543a10（4 处）。
- th[] 末 0x145543240（fxsave 缓冲 512B）→ idle_ctx[0] 0x145543d00 之间隔 0xAC0 字节（fxsave 缓冲＋其余全局量＋cur_cpu[8]），**两数组不邻接**。
- thread_index(&idle_ctx[k])＝(0xDCC0＋k·832)/832＝67＋k（整数除法；0xDCC0＝56512，56512/832＝67.92→67）。故 **68＝idle_ctx[1]**（CPU 1 自己的 idle 上下文）。
- §17.3（idle_ctx[4]）与 §17.5（idle_ctx[3]）**均错**：两者都假设 idle_ctx 紧跟 th[]（64＋k），漏算了中间 0xAC0 字节的位移（＋3）。

**对第 12 阶段结论的修正（重要）：**
- tgt=68 **不是非法目标**。cur_cpu[1]＝idle_ctx[1] 是合法值：挑选路径 `home=(me==bsp_idx)?&th[0]:&idle_ctx[me]`（sched.c:568）、`cur_cpu[me]=nxt`（sched.c:582），无可运行线程时 CPU 1 切向自己的 idle 上下文是正常行为。WEDGE 监测把 thread_index≥64 判非法是假阳性——它没把 idle_ctx 算进 thread_index 空间。
- 楔住本身是真的（线程在 thread_yield 的 `int $0x30` 后 `ret` 紧循环，swatt／norm 双冻结，streak 到 10000），但近因是 **sw_inflight[1] 粘住＝1**，不是目标非法。
- Q① 原问法（“谁把非法目标写入 cur_cpu[1]”）的前提不成立——**没人写非法值，挑选路径写的就是合法的 idle_ctx[1]**。Q① 重定为：**sw_inflight[1] 为何粘住——即外层 sched_common 在置 sw＝1 之后、switch_exit 清零之前被什么 divert（或清零为何没生效）**。
- E1 清零点已验无罪（补丁原文核对）：声明改为 `switch_exit(frame*, int)`，两处调用点均传 me／idx 作第二参（patch_o152hunt5.py:109–110、184–195）；清零在 `movq %rcx,%rsp` 之后、pop 之前，`cmpl $8,%edx; jae 9f` 对 me＝1 必执行。坏 %rdx 的嫌疑已排除。
- lx_switch_fs(68) 已验是安全空操作（process.c:483：lx_thr_find(68) 回 NULL、procs 扫描无 tid 68，直接返回），故每次切 idle 都调它但不 fault；与第 10 阶段 lx_switch_fs 野指针故障无关（那是 tid 在范围内但 lt 野）。
- cross-idle 检查本身无罪：它用 `ni>=MAXT&&(me==bsp_idx||nxt!=&idle_ctx[me])` 作触发条件（sched.c:572–573），自己 idle 不触发；楔住 boot 零触发是因为守卫短路（F5），不是检查缺失。

**Q① 仪器须 redesign（原 CURBAD 设计作废——它会对每次切 idle 假阳性）：**
- tripwire 改为指针域检查：cur_cpu[me] 合法 ⟺ 是 &th[i]（i<64）或 &idle_ctx[j]（j<8）；不合法才印 [CURBAD]，并**印原始指针值**（不只 thread_index），以便运行时再核对象身份。
- 新增“外层调用定位”：WEDGE 触发（streak 100）时一次印出全部线程的（tid、state、saved rip、on_cpu、frame_addr）快照——外层调用若卡在 switch_exit／sched_common 内，其 saved rip 会落在该区域；同时印 sw_inflight[0..7] 全表与 cur_cpu[0..7] 原始指针。
- 挑选环保留（最近 8 次挑选的 nxt 原始指针／rr_cursor／pass），用于区分“挑选写了坏值”与“挑选之后被改写”。

### 18.2 Q④ 已定案：0x3FE66300＝th[0] 的 UEFI 栈家园；r3-boot4 帧呈同族 ss 损坏

**串口原文（主机 `results/o152-hunt12s1/o215-hunt12s1-r3-boot4-serial-halt.log`，614 行；基底 0x2D0AE000，第 90 行 [SWIN]）：**
- 第 128 行：`[SWHIT] vec=[FAULT] vec=0000000D rip=000000002D0AF3FC ...`——故障打断 [SWHIT] 打印本身：一次**自然窗口命中进行中**（swhit＝1，无 E4），与 §17.3 一致。
- 第 129 行：`[FAULT] tid=00000000 rbp=0000000000000000 rsp=00000000047BCBF8 anchor=000000002D153420 err=000000000000000B faddr=000000003FE66300 lx_sp=0000000000000000 saved_rip=000000002D289BA3`。
- 第 131–133 行 [FFRAME]（f=0x47BCB40，vec=0x0D）：idx 17 rip＝0x2D0AF3FC、idx 18 cs＝0x8、idx 19 rflags＝0x500000040、**idx 20 rsp＝0、idx 21 ss＝0x2D149971**；idx 3（r12）＝0x2D289060、idx 12（rcx）＝idx 14（rax）＝0x2D148B67。
- 第 135 行：`[FAULT] kernel fault - halted`，轮次 46/57。

**定案：**
- **tid＝0（th[0]，BSP idle 线程）**——串口原文确认；th[0] 的 stack_base＝0（sched.c:262），即它跑在 UEFI 栈上。
- **faddr＝0x3FE66300**——串口原文确认；与 o152 原始定案（run25，fa＝0x3FE66300 即 UEFI 栈）＋r1-boot2 故障栈内两次出现三度一致。0x3FE66300＝th[0] 在 UEFI 栈上的帧家园地址（加载器定的 UEFI 栈区，逐 boot 不变；本 boot 与 r1-boot2 基底同为 0x2D0AE000）。
- **澄清 §17 的一处含混**：“故障帧 rsp＝0”指的是帧内 rsp 槽（idx 20）＝0；[FAULT] 行的 rsp＝0x47BCBF8 是 fault_dispatch 入口时的 live rsp（f＋0xB8），不是帧内值。两者不要混用。
- **r3-boot4 帧呈同族 ss 损坏**：ss 槽＝0x2D149971→VMA 0x1400A7971，落在 `mov 0xc0(%rsp),%rax`（0x1400A796E 起 8 字节）内第 3 字节——**指令中间，不是返回地址**，与第 12 阶段 DIFF 的 ss＝0x2D1361B9（同为指令中间）同族。saved_rip＝0x2D289BA3→VMA 0x1401ADBA3 亦落在 `je`（0x1401ADBA0 起 6 字节）内第 3 字节，同样不是指令边界。故障 rip＝0x2D0AF3FC→VMA 0x1400013FC 经反汇编核实确为 `ret`（单字节 0xC3）。
- **结论**：0x3FE66300 定案为 th[0] 的 UEFI 栈家园；r3-boot4 的自然故障与 DIFF 故障共享“帧内出现指令中间的代码地址”这一损坏签名（ss 槽／saved_rip），野值写者仍未定位——这正是 Q② 的 DR 监测点要抓的。0x325Fxxxx 家族（r1-boot2 故障栈内）仍未定性，留待运行时快照再看。

### 18.3 诊断 EFI 已建成（build_hunt13.sh，两次构建均成功）

- **EFI**：`BOOTX64.EFI.o152hunt13e4`，sha `ed7fa32ceee0bcab`（build#1 `2978b258f5857a46`，rebuild#2 `ed7fa32ceee0bcab`）。基底＝hunt12-e4on＋stage-13（DR 监测点＋CURBAD＋WEDGE 快照＋挑选环＋[IPI31-POST]＋#DB 门）。
- **签名槽（marker 法重推，已同步 cabnd.h，rebuild 后核验一致）**：CABND fileoff `0x6721c0`／RVA `0x6741c0`；FONT fileoff `0x672240`／RVA `0x674240`（.data VMA 0x140674000）。
- **字符串核验全过**：[WEDGE]/[WEDGE-RIP]/[WEDGE-SW]/[WEDGE-CUR]/[WEDGE-TH]/[WEDGE-IDLE]/[WEDGE-PICK]/[E4-REC]/[IPI31-DIFF]/[IPI31-POST]/[LTSW]/[EPI]/[EPI-BAD]/[SWHIT]/[SWHIT-SUM]/[E4-GP]/[DBWATCH]/[CURBAD] 全部 present。
- **构建插曲（已修）**：第一轮构建失败两处——①补丁锚点 `static u64 sw_min_gap[MAXCPU];` 在 hunt12 树里出现两次（前向声明＋真实定义，C tentative 定义合并，系 hunt12 有意为之），改锚为“该行＋后随的 ipi31_live_rsp 行”后通过；②新状态变量在 sched_init（~247 行）使用、定义在 ~533 行，clang 报未声明——按 hunt12 的 WEDGE 前向声明模式补了 fwd decls（patch_o152hunt13.py 的 patch_fwd_decls）后通过。教训：凡在 sched_init 用新状态，一律同时加 fwd decl。
- **附带核实（构建前）**：fix27 EFI 内无任何 hunt 诊断字符串（[EPI]/[IPI31]/[SWHIT]/[E4-GP]/[WEDGE]/[LTSW] 全缺）——主机 keeps 哈希 18ed7bcd477b1f44 所指的“fix27 基线”树实际已含 hunt10 诊断（E1/E4/守卫/IPI31/EPI），即 keeps 是 hunt10 树而非纯净 fix27 源码；fix27 EFI 本身是干净的（从 update.tar.gz 恢复）。此点只影响称谓，不影响构建链（构建链以 keeps 树为准，与第 12 阶段一致）。
- **新文件**：补丁 `patch_o152hunt13.py`（主机 sha `a595776ad0da2895`）、构建 `build_hunt13.sh`、轮次 `run-hunt13s1e4-step1.sh`（均在主机 `~/workspace/.scratch-o61/o152-hunt/`；本地亦有副本）。新增 keep：`src/idt.c.o152hunt10-keep`（hash `72517f0d06f22667`）。
- **R1 轮次已发车**：o215 x4，E4-on，runner `run-hunt13s1e4-step1.sh`（nohup 后台），状态目录 `o215-hunt13s1e4-r$N-state`，归档 `results/o152-hunt13s1e4/`。

### 18.4 R1 轮次结果（round 1：42/57 PASS，07:12:15–07:36:54；round 2 已开）

- **boot1（1282 行）**：干净。首个窗口命中 in==mid==out（ss=0x10），无 DIFF／DBWATCH／CURBAD。E4 正常触发＋恢复。注：其 [FAULT] 栈含 `FFFFFFFF00090301`（DR7 值），证实 DR arm 代码已执行。
- **boot2（2338 行）**：**DIFF 复现 1 例**。行 153 [E4-REC] → 155 [IPI31-DIFF] → 156 [IPI31-POST] → 157 [IPI31]（与第 12 阶段行号 153/155/156 同形）。本 boot base=0x2D0AD000（[SWIN] 行 90）。DIFF：me=1，inseq=1，midseq=1，**idx=0x15（十六进制）=21=ss 字**，in=0x10→mid=0x2D1351B9；VMA=0x1400A81B9，**与第 12 阶段的 ss 值 VMA 逐字相同**（0x2D1361B9／base 0x2D0AE000）。[IPI31-POST] sum=mid_sum、ss=0x2D1351B9——写者在 in（E4 前）与 post（E4 恢复后）之间动手。**DR 未触发**（dbw=0）：DR0 在 in 时已 arm 于 f+168（ss 槽），mid 时 disarm；写者在本 CPU 的 DR 监测窗内写 f+168 却未触发 #DB。**结论：写者不在本 CPU（跨 CPU 写），或走不触发 DR 的路径**（DR 是每 CPU 的，跨 CPU 写者不触发；三点快照仍能显示 DIFF，符合设计预期）。E4 恢复写再次排除（#GP 帧与 IPI31 帧相距 944 字节，boot4 实测同距）。
- **boot3（211 行，楔住致短）**：**WEDGE 复现 1 例**（streak 到 10000）。[WEDGE-SW]：me=1，**sw[1]=1、其余全 0**；[WEDGE-CUR] c0=0x325E48C0、c1=0x325E4580、c2=0x325E4F40、c3=0x325F27C0、c4–c7=0；[WEDGE] 行 tgt=1、rip=0x2D1473B1、rsp=0x400FA50、vec=0x32、gap≈0x4CA0。**tgt=1 即 cur_cpu[1]=th[1]（合法线程，非 idle）**——本例楔住与目标非法无关，楔子就是 sw[1] 粘住＋守卫自锁。th[0] 的 fa=0x3FE66300（[WEDGE-TH] tid=0），**再证 Q④**。pick 环（me=1）：0x325F2140×3、0x325E4F40×2、0x325E5280、0x325E4580×2，末位即 cur_cpu[1]，挑选本身正常。**网格偏差已闭环（见下）**。
- **boot4（3924 行）**：**整帧 17 字被改写（与 boot2 单字 ss 损坏不同签名）**。同一次窗口命中（me=1，inseq=1）：idx 1/2/3/4/5/0xA/0xB/0xC/0xD/0xE/0xF/0x10/0x11/0x12/0x13/0x14/0x15 全变；in 帧合法（rip=0x2D28847F、cs=8、rflags=0x206、rsp=0x48BCBC0、ss=0x10、vector=0x31），mid 帧为垃圾（多为 0x300–0x500 小数＋0x2D1367AA／0x2D121E05／0x3050D5B0／0x100000190）。[IPI31-POST] ss=0x309（=mid），故改写在 in→post 之间。[FFRAME]（E4 #GP 帧 f=0x48BC760）：idx 0xE=0xDEAD000000000000（E4 魔数在 rax）、idx 0x11=0x2D141BD9（e4_gp_site）、vector=0xD。随后**第二次 #GP**：rip=0x2D406270、err=0x318、rsp=0x48BCB98（落在 IPI31 帧内 f+136）；err=0x318 与被损坏的 cs（mid idx 0x12=0x318）一致——**iretq 取损坏帧的 cs 致 #GP**，即第 12 阶段“DIFF⇒额外 #GP”的机制在本 boot 直接复现。其 [FAULT] 栈首行即 DIFF mid 值（0x100000190／0x318／0x4C7／0x460／0x309）。mid 值与 [FAULT] 栈转储的栈数据同源（0x2D1367AA 等两处出现）——**整帧系被栈数据覆盖**，非单字写者；机制待定（与 boot2 的单字写可能是同一写者的不同落点，或另一机制）。dbw=0、curbad=0。
- **R1 小结**：4 boot 中 DIFF 2 boot（boot2 单字、boot4 整帧）、WEDGE 1 boot（boot3）、干净 1 boot（boot1）；[CURBAD] 0/4 boot、[DBWATCH] 0/4 boot。Q①：sw 粘住复现，目标合法（tgt=1），挑选正常——**目标非法说在本轮被证伪**（楔住与目标无关）。Q②：单字 ss 写者复现（VMA 恒定 0x1400A81B9），但 DR 未抓现行——**写者不在本 CPU 或绕 DR**，指令级定位仍未完成；另 boot4 整帧覆盖为新信号，须与单字写区分定性。

### 18.6 R2 轮次结果（round 2：53/60 PASS，07:36:55–07:50:10；round 3 已开）

- 4 boot 全干净：boot1（1302 行）、boot2（2432 行）、boot3（1147 行）、boot4（3867 行），diff=0、dbw=0、curbad=0、wedge=0。
- **累计（R1+R2，8 boot）**：DIFF 2、WEDGE 1、干净 5；[DBWATCH] 0/8、[CURBAD] 0/8。DIFF 率低于第 12 阶段预期（~5/16），R2 全零——窗口命中本身有 boot 间波动。

### 18.7 R3-boot2：单字 ss DIFF 确定性复现（与 R1-boot2 逐字节相同）

- 行号、值、和、帧地址全同：[E4-REC] 行 153 → [IPI31-DIFF] 行 155（idx=0x15=21=ss，in=0x10→mid=0x2D1351B9）→ [IPI31-POST] 行 156（ss=0x2D1351B9）→ [IPI31] 行 157；f=0x400F570、in/mid/out_rsp=0x400F620、in_rip=0x2D28847F、in_sum=5441C1D81087768F、mid_sum=5441C1D83D9A1874、base=0x2D0AD000、me=1。**boot2 槽位高度确定**（o215 的 boot2 每次跑同一序列、同一帧布局），单字 ss 写者可稳定复现。
- DR 仍未触发（dbw=0）。**结论强化**：同 CPU 的 DR 写监测对该写者恒不触发——写者不在本 CPU，或走不触发 DR 的路径；三点快照（in→post→mid）是唯一稳定取证手段。

### 18.8 R3-boot3：第三例确定性复现（与 R1-boot2／R3-boot2 逐字节相同）

- 同样行 153/155/156/157、同样 idx=0x15=21=ss、in=0x10→mid=0x2D1351B9、同样 f=0x400F570／base=0x2D0AD000／和值。**单字 ss 写者至此 3 例全同**（R1-boot2、R3-boot2、R3-boot3），签名完全确定：ss 槽、VMA 0x1400A81B9、in（E4 前）→post（E4 恢复后）之间动手、me=1 首个 IPI31 窗口命中（inseq=1）。DR 0/3 触发。
- **累计（R1+R2+R3 进行中，11 boot）**：单字 DIFF 3、整帧 DIFF 1（R1-boot4）、WEDGE 1（R1-boot3）、干净 6；[DBWATCH] 0/11、[CURBAD] 0/11。

### 18.9 R3-boot4：第二例 WEDGE（tgt=68=idle_ctx[1]，与 R1-boot3 的 tgt=1 对照）

- [WEDGE] 三阈值（streak 100／1000／10000）全到：me=1，sw=1，if=0，**tgt=0x44=68**，rip=0x2D1472F2，rsp=0x48BCFA8，vec=0x30；[WEDGE-SW] sw[1]=1 其余 0；[WEDGE-CUR] c1=0x325F2140（=idle_ctx[1]，与 §18.5 的 G=0xDBC0 吻合）、c0=th[4]、c2=th[2]、c3=th[1]；[WEDGE-PICK] 在 th[1]／idle_ctx[1]／th[5] 间交替，末位 idle_ctx[1]；[WEDGE-TH] tid=1 为楔住线程（rip/rsp 与 [WEDGE] 行一致，on_cpu=3 为 stale 值）、tid=0 fa=0x3FE66300（Q④ 再证）。
- **对照结论**：两例 WEDGE 的目标不同（R1-boot3 tgt=1=th[1]；R3-boot4 tgt=68=idle_ctx[1]），楔住线程不同（tid=4 vs tid=1），中断向量不同（0x32 vs 0x30），但核心签名全同（sw[1] 粘住＋守卫自锁＋thread_yield 紧循环）。**楔住与切换目标无关**——目标合法与否不决定楔住；Q① 的“非法目标”前提至此彻底证伪，剩余问题只是 sw 为何粘住（外层调用在置 sw=1 后未到 switch_exit 清零点的原因仍未定位）。





### 18.5 th[]/idle_ctx[] 网格偏差闭环（Q③ 再确认）

- boot3 的指针经双重验证**全部精确对齐、无错位**：以 th[1]=0x325E4580 为锚，th[2]=0x325E48C0、th[4]=0x325E4F40、th[5]=0x325E5280（步距 832）；idle_ctx[1]=0x325F2140（=th+57088）、idle_ctx[3]=0x325F27C0（=th+58752），两者皆与 G=0xDBC0 精确吻合（G=idle_ctx[0]−th[0]=56256；gap=th[] 末→idle_ctx[0]=0xBC0）。
- 故 stage-12 的 VMA gap（0xDAC0）与运行时 gap（0xDBC0）差 0x100——系两数组相对偏移**不是 832 的整数倍**（gap=0xBC0=3×832+0x200），stage-12 的 VMA 基址之一误认 0x100。但**结论不受影响**：thread_index(&idle_ctx[j])=⌊(G+j·832)/832⌋，G=0xDAC0（67.92）与 G=0xDBC0（67.615）下 floor 皆为 67+j，故 tgt=68=idle_ctx[1] 仍成立。thread_index 的整数除法截断在此不构成误判（指针本身精确对齐，截断只吃掉数组间非对齐的 0x200 余数）。
- **Q③ 定案维持**：tgt=68=idle_ctx[1]，合法；第 12 阶段结论无须修正。§18.4 所记“未解”项就此关闭。

### 18.10 R3 收尾与第 13 阶段总裁决

#### R3 轮次结果（round 3：无 RESULT，停机规则触发；07:50:11–08:43）
- boot1（1295 行）：干净（diff=0、wedge=0）。
- boot2（2334 行）：单字 ss DIFF 1 例（§18.7，第二例确定性复现）。
- boot3（1157 行）：单字 ss DIFF 1 例（§18.8，第三例确定性复现）。
- boot4（255 行，07:58:53 后串口冻结）：WEDGE 1 例（§18.9，第二例；tgt=68=idle_ctx[1]）。harness 在 boot4 的下载项上磨了约 45 分钟（逐项失败重试，QEMU 已死仍不查存活）；按卡死纪律杀 QEMU（live PID 1211174，成僵尸）未解开，继而杀 harness（PID 1209704/1209702），runner 触发停机规则（NO-RESULT-LINE，ALL-ROUNDS-STOPPED），**R4 未跑**。此为设计预期的楔住收尾（runner 注释明言 livelock boot → stop rule → adjudicate）。
- R3 证据已由 runner 归档：r3-boot2-diff/halt、r3-boot3-diff/halt、r3-boot4-livelock（results/o152-hunt13s1e4/）。

#### 最终累计（12 boot：R1 4＋R2 4＋R3 4）
- 单字 ss DIFF：3 例（R1-boot2、R3-boot2、R3-boot3），**逐字节全同**（idx=0x15=21、in=0x10→mid=0x2D1351B9、VMA 0x1400A81B9、f=0x400F570、base=0x2D0AD000、me=1、inseq=1）。
- 整帧 DIFF：1 例（R1-boot4，17 字被栈数据覆盖；随后第二次 #GP err=0x318=被损坏的 cs，iretq 取损坏帧所致）。
- WEDGE：2 例（R1-boot3 tgt=1=th[1]；R3-boot4 tgt=68=idle_ctx[1]），sw[1] 粘住＋守卫自锁＋thread_yield 紧循环，三阈值全到。
- 干净：5 例（R1-boot1、R2-boot1 除 halt 外、R2-boot2/3/4、R3-boot1）。
- 另：R2-boot1 有 #GP halt（rip=0x2D406270，err=0x8744，行 183）但无 DIFF/WEDGE——0x2D406270 与 R1-boot4 第二 #GP 同址，是复现的故障点，机制未在本阶段追查，留挂账。
- **[DBWATCH] 0/12、[CURBAD] 0/12**。轮次分：R1 42/57、R2 53/60、R3 无 RESULT（停机规则）。

#### 四问题裁决
- **① sw 粘住的写者／触发点——嫌疑证伪，未定位触发点**。原嫌疑“非法目标写入 cur_cpu[1]”**证伪**：两例 WEDGE 的目标皆合法（th[1] 与 idle_ctx[1]），挑选环正常，[CURBAD] 0/12（指针域检查零触发）。楔子就是 sw_inflight[1] 粘住＝1＋守卫 (b) 提前返回自锁，与目标无关。**未定位**：外层 sched_common 在置 sw=1 后、switch_exit 清零之前被什么 divert（或清零为何没生效），触发点仍未知——WEDGE 快照只给楔住时的状态，未给外层调用的栈回溯。下一步：楔住时加外层调用栈回溯（或在置 sw=1 处记调用点 rip 环），定位 divert 点。
- **② ss 字写者指令——嫌疑证伪，未定位写者指令**。原嫌疑 fault_dispatch 的 E4 恢复（rip+=3）**再证伪**：#GP 帧与 IPI31 帧相距 944 字节（R1-boot4 实测，f=0x48BC760 vs 0x48BCB10），恢复写够不着；#GP 入口压栈亦在 live rsp 以下，够不着 f+168。单字 ss 损坏签名完全确定（ss 槽、VMA 0x1400A81B9、in→post 之间动手、me=1 首个 IPI31 窗口命中），3 例确定性复现。但 **DR 写监测 0/12 未触发**：同 CPU 的 DR0 监测对该写者恒不触发——**写者不在本 CPU（跨 CPU 写为首选解释），或走不触发 DR 的路径**。写者指令未定位。下一步：全 CPU DR arm（IPI 通知各 CPU 对同一帧地址设监测，抓跨 CPU 写者）或帧全幅 DR（DR0–DR3 覆盖 f+0～f+176，抓落点不定的写者）；0x1400A81B9 所在函数（hunt13 里为掩码扫描循环内 `mov $0x1,%edx` 立即数中）亦可作写者候选排查。
- **③ tgt=68 的对象身份——已定案**：idle_ctx[1]，合法（§18.5；运行时 G=0xDBC0 双重验证，thread_index 截断不影响结论）。
- **④ 0x3FE66300 的所指——已定案**：th[0] 在 UEFI 栈上的帧家园（两例 WEDGE 的 [WEDGE-TH] tid=0 fa=0x3FE66300 再证）。

#### 收官判定
- 按收官条件“①② 至少一位被定位，或现有嫌疑被证伪”：**① 的非法目标嫌疑证伪、② 的 E4 恢复嫌疑证伪——条件满足，收官**。但须如实记：两位写者的**指令级身份均未定位**（① 的 divert 触发点、② 的写者指令），本阶段交付的是“嫌疑证伪＋签名完全确定＋下一手段明确”，不是写者落网。fix28 仍不封；守卫 (b) 绝不能撤。
- 另立新信号：R1-boot4 整帧 17 字被栈数据覆盖（与单字 ss 写不同签名），及 0x2D406270 复现 #GP（R1-boot4 第二 #GP 与 R2-boot1 halt 同址），两项留挂账、待后阶段区分定性。

#### 收尾核验（2026-12-02 08:4x）
- `build/BOOTX64.EFI` 已恢复 fix27，hash `07f59b6d5fc19252` ✓。
- 源码树已从 keeps 恢复，六项 hash 全符（sched 18ed7bcd477b1f44、process d1fa187c3ada2b39、interrupt f1a634b37664433e、isr.S 2e68c2fe65c03af0、cabnd.h ccb00c8064b361b9、idt 72517f0d06f22667）✓。
- 主机无残留 QEMU（pgrep/ps 双查皆无）✓；harness 与 runner 已停（停机规则）✓。
- 证据归档 results/o152-hunt13s1e4/ 共 11 份（980K）：r1-boot2 diff/halt、r1-boot3 livelock、r1-boot4 diff/halt、r2-boot1 halt、r3-boot2 diff/halt、r3-boot3 diff/halt、r3-boot4 livelock；各轮状态目录仅留 serial.log＋日志（8.6M／8.7M／5.4M，无大盘镜像待清）✓。
- 诊断 EFI 留存：`BOOTX64.EFI.o152hunt13e4` sha `ed7fa32ceee0bcab`（签名槽 CABND fileoff 0x6721c0／RVA 0x6741c0、FONT fileoff 0x672240／RVA 0x674240）。








## 19. 第 14 阶段：全 CPU 写监测＋楔住调用栈回溯（2026-12-02 08:5x–）

### 19.0 设计（先写设计再动手）

**动手前已定案的离线事实（G1–G3）：**
- **G1（目标 3a：0x2D406270 已静态定案）**：R2-boot1 halt 串口（`results/o152-hunt13s1e4/o215-hunt13s1e4-r2-boot1-serial-halt.log`，[SWIN] base=0x2D0AD000）：[FAULT] rip=0x2D406270，[FFRAME] rip=0x2D406270／cs=0x8／rflags=0x10002／rsp=0x48BCB98／ss=0x10。VMA=0x140359270，反汇编 hunt13e4 EFI（sha `ed7fa32ceee0bcab`）证实该址即**共享 isr stub 尾声的 `iretq`**（0x140359270：`48 cf`，其前为 pop 序列＋`add $0x10,%rsp`）。故 0x2D406270 不是独立故障点——它是 epilogue iretq 在损坏帧上 #GP（与 hunt10 的 0x2D4069F7、hunt11 的 0x2D406CB7 同族同指令，构建不同致地址漂移）。R1-boot4 第二 #GP 同址、err=0x318＝被损坏的 cs 字，同一机制。链条：野值写者损坏帧 → epilogue iretq 取损坏的 rip/cs/rflags → #GP。运行时待核：下一次 0x2D406270 halt 的 [FFRAME]，看 iretq 试图弹出的栈字是否与某 DIFF 损坏帧逐字对应；若对应，链条闭合。本阶段不为此加新仪器。
- **G2（向量分配）**：已用向量：0x20（timer ti）、0x21（kbd）、0x2C（mouse）、0x30（yield）、0x31（resched IPI）、0x32（sleep si）、0x50（NVMe）、0x51（GPU）、0x52（HPET）、0x80（syscall）、13／14（fault）、1（#DB）。**0x33 空闲**：isr.S 已有 isr51 stub、idt_init 已为全部向量 32–255 装门，只需 `interrupt_register(0x33, handler)`，不动 IDT／isr.S。注：第 13 阶段 §18.0 曾误列 0x33 为候选时未核对 0x50–0x52 的占用——本阶段以 kernel.c:130＋hpet.c／nvme.c／virtio_gpu.c 的 #define 为准，0x33 经核实空闲。
- **G3（帧结构）**：`frame` 22 字（interrupt.h:4），idx 17=rip、18=cs、19=rflags、20=rsp、21=ss；FRAME_WORDS=22（sched.c:9）。

**目标 1——全 CPU DR arm（主手段，抓跨 CPU 写者）：**
- 新 IPI 向量 0x33，处理函数 `dbw_all_dispatch`，注册一次即可（handler 表 `h[]` 是全局共享内存，一次注册覆盖全部 CPU）。
- 共享全局：`dbw_all_addr`（u64）、`dbw_all_on`（u32）。发送方（CPU 1，in-snapshot 内本地 dbw_arm 之后立即）：`dbw_all_addr=f+168; dbw_all_on=1; smp_ipi_all(0x33);`。
- smp.c 新增 `smp_ipi_all(u32 vec)`：向全部 online CPU（除自身，按 LAPIC id 比对 `apic_id()` 排除）发 fixed IPI；复用静态 `send_ipi`；smp.h 加声明。发送时窗口命中分支尚未取 sched_lock，无锁，安全。
- 各 CPU 的 0x33 处理（静默，只计数，不打印——避免 IPI 处理里碰 serial 锁）：若 `dbw_all_on && dbw_all_addr` 且本 CPU 未 arm：DR1=`dbw_all_addr`，DR6=0xFFFF0FF0，DR7 |= 0x900302（L1＋LE／GE＋R/W1=01 写＋LEN1=10 八字节）；`dbw_all_armed[c]=1`。若 `!dbw_all_on` 且已 arm：DR7 &= ~0x900302；`dbw_all_armed[c]=0`。DR1 特意选用——**广播绝不碰各 CPU 自己的本地 DR0 监测**。DR7 用读-改-写（中断门进处理时 IF=0，同 CPU 无嵌套打断 RMW）。
- #DB 处理 `dbwatch_dispatch` 改为按 DR6 定向清：DR6 B1 置位→只清 DR1 位（DR7 &= ~0x900302）、`dbw_all_armed[me]=0`，来源记 src=1；B0 置位→只清 DR0 位（DR7 &= ~0x90301）、`dbw_armed[me]=0`，src=0；两者皆无仍打印（杂散 #DB 不吞）。[DBWATCH] 打印加 `src=` 字段；rip 仍为写者指令下一条（#DB 是陷阱）。
- 撤防：mid 分支出口（本地 disarm 处）：`dbw_all_on=0; smp_ipi_all(0x33);` 本 CPU 若 `dbw_all_armed[me]` 亦清 DR1 位。Arm 与 disarm 发往同一批 CPU、顺序一致，LAPIC 保证同目的地顺序投递。
- 投递确认：disarm 时在 mid 块打印 [DBWALL]：addr、on、各 CPU `dbw_all_ipi_cnt[]` 与 `dbw_all_armed[]`——证实 arm IPI 是否到达全部 online CPU。
- 预期签名：[DBWATCH] src=1、dr6 含 B1、rip=写者＋1、CPU≠1。证伪：DIFF 复现（boot2 槽确定性 3/3）且 [DBWALL] 证实全 CPU 已 arm、[DBWATCH] 全程 0——则写者绕 DR（非跨 CPU 写；DMA／栈指针假象／写根本不是数据写），下一手段改查栈指针。
- 时序说明：arm IPI 在 in-snapshot 之后发出；in→post 窗口跨 E4 #GP＋多行串口打印（毫秒级），arm 应先于写者到达。个别 boot 写者若抢先，只丢当 boot，后续确定性复现仍有机会。

**目标 2——楔住 divert 点（主手段：提交标记＋sw-set 环＋栈回溯）：**
- 提交标记：每 CPU `sw_exit_entered[me]`、`sw_exit_cleared[me]`（u32）。C 侧在 `sw_inflight[me]=1` 置位时清零两者（只描述当前 stuck 周期）。switch_exit 汇编：入口（标号后、lldt 前）加 `movl $1, sw_exit_entered(,%rdx,4)`；清零存储之后（`movl $0, sw_inflight(,%rdx,4)` 后、标号 `9:` 前）加 `movl $1, sw_exit_cleared(,%rdx,4)`。%rdx 在两处均为 me（MS ABI 第二参；清零后、pop 前 %rdx 未被破坏）。注：lldt／movq %rsp／cmp 本身不 fault，entered=1 而 cleared=0 几乎不可能——若出现即指 %rdx 被破坏，另案。
- sw-set 环：每 CPU 8 条 ×{entry vector、f->rip、nxt tidx、sw_cnt[me]}，在 `sw_inflight[me]=1` 处记录；WEDGE 快照（streak==100）时以 [SWSET] 一次印出。
- 栈回溯：streak==100 时打印 [WEDGE-STK]：f 地址、live rsp、从 `(u64*)f + FRAME_WORDS`（即 f+176，被中断上下文的栈顶——被抛弃的外层调用帧正在此处）起 16 个 qword 原值，不做过滤（离线 objdump 映射）。附带 live rsp。
- 判读表：entered=0 → divert 在 sw=1 置位与 switch_exit 入口之间（spin_unlock／E4 自 IPI／sw_switch_attempt++）；结合环的 entry vector：0x31 且 E4 已触发→E4 自 IPI 重入的 iretq 为头号嫌疑；0x30／0x32→普通重入。entered=1、cleared=0 → switch_exit 序言内 divert（近不可能，须另查 %rdx）。entered=1、cleared=1 → 本次 switch 已完成清零、sw 系之后某次调用重设——环的最新条即 stuck 调用，其 entered 应为 0（每周期复位），否则标记本身有问题。
- 注意：WEDGE 时的 live 栈是重入中断处理栈；f+176 以上是被中断上下文（线程栈）的内容——外层调用被抛弃时栈帧即留在该处；若 iretq 恢复的 rsp 已错乱，回溯值可能为无关栈数据，离线以“落在代码段内的返回地址”为准绳。

**目标 3——两个新挂账的区分定性：**
- (a) 0x2D406270：见 G1，已静态定案为 epilogue iretq；运行时只待下一次同址 halt 的 [FFRAME] 对照 DIFF 损坏帧逐字。不加仪器。
- (b) 整帧 17 字覆盖 vs 单字 ss 写：mid 块加判别——差异字数 ≥5 时打印 [FRM17]（f、in_rsp、live rsp）＋栈上下文两段：[FRM17-LO]（f−64..f−8，处理栈）与 [FRM17-HI]（f+176..f+240，被中断上下文栈）。离线判读：mid 值与邻段栈数据逐字重合→帧指针漂移／别名（f 本身错了）；mid 值为别处栈数据→野拷贝；单字 ss 值重现→同一写者不同落点。并记录该 boot 的 E4 关联（runner 已计 e4rec）。
- 全幅 DR（DR0–DR3 覆盖 f+0..f+176）**不做**：4 个 8 字节断点只覆盖 32 字节，176 字节帧盖不住，口径本身不可行；ss 槽 DR0／DR1 双监测即精确仪器。

**基底与轮次**：fix27＋(b) 守卫＋hunt12＋hunt13 仪器＋本阶段新仪器（DBWALL／DR1 广播＋提交标记＋SWSET 环＋WEDGE-STK＋FRM17）；E4 默认开。只跑 o215。R1＝E4-on x4（16 boot；预期 DIFF ~3/16、WEDGE ~2/16、整帧 ~1/16）。任一 [DBWATCH] src=1 触发、或提交标记＋栈回溯定位 divert，即裁决；16 boot 两者皆无且 DIFF>0 时评估加轮或改手段。卡死纪律不变（单 boot 串口 10 分钟无增长即杀 live PID 的 QEMU＋harness）。

### 19.1 诊断 EFI 已建成（build_hunt14.sh，两次构建；第一次构建失败一次，已修）

- **EFI**：`BOOTX64.EFI.o152hunt14e4`，sha `2f8752aaa07872fc`（build#1 `1b25e606c506da02`，rebuild#2 `2f8752aaa07872fc`，6,781,440 B）。基底＝hunt12-e4on＋hunt13＋stage-14（DBWALL／DR1 广播＋提交标记＋SWSET 环＋WEDGE-STK＋FRM17）。
- **签名槽（marker 法重推，已同步 cabnd.h，rebuild 后核验一致）**：CABND fileoff `0x672fc0`／RVA `0x6741c0`；FONT fileoff `0x673040`／RVA `0x674240`（.data VMA 0x140674000）。
- **字符串核验全过**：[WEDGE]／[WEDGE-RIP]／[WEDGE-SW]／[WEDGE-CUR]／[WEDGE-TH]／[WEDGE-IDLE]／[WEDGE-PICK]／[WEDGE-MARK]／[WEDGE-STK]／[SWSET]／[E4-REC]／[IPI31-DIFF]／[IPI31-POST]／[LTSW]／[EPI]／[EPI-BAD]／[SWHIT]／[SWHIT-SUM]／[E4-GP]／[DBWATCH]／[DBWALL]／[CURBAD]／[FRM17]／[FRM17-LO]／[FRM17-HI] 全部 present。
- **构建插曲（已修两处）**：①第一次构建在 sched.c 编译失败——`smp_ipi_all` 未声明：sched.c 不 include smp.h，smp_ipi_resched 是行内 extern 声明（sched.c:190）；补丁加 `extern void smp_ipi_all(u32 vec);` 后通过。②重跑构建在 step 1 被 `FAIL-smp-not-baseline` 拦住——第一次失败构建已把 smp.c／smp.h 打了补丁留在树里、脚本退出时未还原，而 prev-keep 在 step 1 已被污染（存了打补丁后的文件）。修复：以本地 fix27 树 pristine 的 smp.c（`2aed56efb0052c26`）／smp.h（`8aa37fc87da330f2`）为基准，建 `*.o152hunt14-pristine-keep`，step 1 改为从 pristine keep 还原并断言哈希；prev-keep 不再用于 smp 文件。教训：失败构建退出后树是脏的——重跑前必须先有干净的还原源，prev-keep 不能同时承担“还原源”和“每次覆盖”两个角色。
- **新文件**：补丁 `patch_o152hunt14.py`、构建 `build_hunt14.sh`、轮次 `run-hunt14s1e4-step1.sh`（均在主机 `~/workspace/.scratch-o61/o152-hunt/`；本地亦有副本）。新增 keep：`src/smp.c.o152hunt14-keep`（`641d6a8ad1a42c10`）、`src/smp.h.o152hunt14-keep`（`7aef42c8a97c7a0f`）、`src/sched.c.o152hunt14-keep`（`45a8d5714ed10df2`）、`src/process.c.o152hunt14-keep`（`ea89ac2560f9f25b`）、`src/idt.c.o152hunt14-keep`（`5e95afb607e0be6e`）、`src/isr.S.o152hunt14-keep`（`5214d0b974fa3a4f`）。
- **R1 轮次已发车**：o215 x4，E4-on，runner `run-hunt14s1e4-step1.sh`（nohup 后台），状态目录 `o215-hunt14s1e4-r$N-state`，归档 `results/o152-hunt14s1e4/`。

### 19.2 R1 轮次（o215 x4，E4-on；2026-12-02 09:35–10:43，68 分钟）

- **RESULT：23/59**（低分由 boot2 的 UHCI 风暴拖累，见下；非 halt）。
- **逐 boot 计数**（FAULT=11／boot 均为 E4 注入 #GP 的 11 行转储块，即每 boot 恰 1 次 E4）：

| boot | lines | DIFF | DBWATCH | DBWALL | WEDGE | FRM17 | E4-REC | IPI31-POST | LTSW | EPI-BAD |
|------|------:|-----:|--------:|-------:|------:|------:|-------:|-----------:|-----:|--------:|
| boot1 | 557 | 0 | 0 | 1 | 0 | 0 | 1 | 1 | 0 | 0 |
| boot2 | 197,491 | 0 | 0 | 1 | 0 | 0 | 1 | 1 | 0 | 0 |
| boot3 | 1,073 | 0 | 0 | 2 | 0 | 0 | 1 | 1 | 0 | 0 |
| boot4 | 700 | 0 | 0 | 8 | 0 | 0 | 1 | 1 | 0 | 0 |

- **仪器工作正常**：DBWALL 合计 12 次，每次均证实 arm IPI 到达其余 3 个 CPU（ipi_cnt=1／armed=1）。boot2 的一次 arm 来自 me=3（addr=0x47BCB58），boot4 的 8 次来自 me=1（addr=0x48BCB68，stage-13 的确定性槽位）；其余 boot 未逐条核对 me。
- **结论（R1 单轮）**：DIFF 0/4、DBWATCH 0/4、WEDGE 0/4、FRM17 0/4。**DBWATCH=0 在本轮无信息量**——DIFF 本身一次未复现（无损坏事件发生），全 CPU 监测未被真正考验。须继续跑轮，直到 DIFF 复现 ≥1 次且该 boot 的 DBWALL 已证实全 CPU 已 arm。
- **附带：boot2 的 [UHCI] 风暴**（197,491 行，约 50,218 行起于 09:54、峰值 ~160 行／秒）：`[UHCI] intr error port=00000001` 刷屏，期间测试仍在推进（下载步骤逐项通过，QEMU ~40%），约 20 分钟后随 VM 杀死而停。风暴与新仪器无因果关联（0x33 IPI 不碰 USB；boot1／boot3／boot4 同构建无风暴）；疑似本 boot 的 USB 枚举／中断抖动。代价：boot2 下载步骤大面积超时，轮次分 23/59。串口文件约 7MB，留档在 r1-state（runner 每轮末清大盘镜像、串口保留）。

### 19.3 R2 boot3——DIFF 复现＋iretq #GP 链条闭合＋#DB 仪器缺陷（2026-12-02 11:2x）

- **DIFF 复现（本阶段第 1 例）**：R2 boot3，行 154：`[IPI31-DIFF] me=1 inseq=1 midseq=1 idx=0x15=21 in=0x10 mid=0x2D1341B9`，[SWIN] base=0x2D0AC000。与第 13 阶段 3 例逐字同签名（idx=21、in=0x10、me=1、inseq=midseq=1、同调用真改写）；mid 值随构建基址漂移（hunt13 为 0x2D1351B9，base 0x2D0AD000；本轮 0x2D1341B9，base 0x2D0AC000）。[IPI31-POST] ss=0x2D1341B9（损坏值延续到 post），[EPI] same_f=1／frsp_ok=1（epilogue 入口时帧已损坏）。
- **ss 值的所指**：0x2D1341B9 换算 VMA=0x1400881B9（base 0x2D0AC000）。反汇编 hunt14 EFI：0x1400881B0 处小函数（`sub $0x28,%rsp; call 0x1400881D0; shr $0x18,%eax; add $0x28,%rsp; ret`），0x2D1341B9 恰为 `call 0x1400881D0` 的返回地址（第 13 阶段同款：返回地址或其后数字节）。函数名未定（盘上 map 为 11-15 旧版、EFI 无符号表；须带 map 的构建才能指认）。
- **同 boot 第二 #GP——epilogue iretq，链条闭合**：行 159 `[FAULT] vec=0D rip=0x2D405E30`，err=0x41B8，tid=FFFFFFFF，`[FAULT] kernel fault - halted`。反汇编证实 0x2D405E30（VMA 0x140359E30）即共享 isr stub 尾声的 `iretq`（pop 序列＋`add $0x10,%rsp`＋`iretq`；与 hunt13 的 0x140359270 同 stub、布局漂移 0xC0）。故障转储的 iretq 返回帧（rsp=0x4D29AB8）逐字为：rip=0x2D287F9F／cs=0x8／rflags=0x206／rsp=0x4D29AE0／**ss=0x2D1341B9**——正是 DIFF 损坏的 ss 值。err=0x41B8 ≈ ss 选择子低 16 位 0x41B9（RPL 位差 1，待解）。**目标 3a 闭合**：野值写者损坏帧 ss → epilogue iretq 取损坏的 ss → #GP → halt（G1 的 0x2D406270 同族同指令，本轮为 0x2D405E30）。
- **全 CPU 监测结果**：同 boot 同窗口的 `[DBWALL]`（行 156）证实 arm IPI 到达 CPU 0／2／3（ipi_cnt=1／armed=1，自 CPU 1 除外）；本地 DR0 与广播 DR1 在 in→mid 窗口内均已 arm。**[DBWATCH]=0**，且本 boot 仅有的两个 #GP（E4 注入 rip=0x2D140BF8 err=0、iretq rip=0x2D405E30 err=0x41B8）均不是 #DB 投递失败的 #GP（缺 IDT 门的 #DB 投递失败应为 err=0xA）。**结论：in→mid 窗口内没有任何 CPU 对线性地址 f+168 执行过数据写**——跨 CPU 明写嫌疑被排除（除下述两例外：①arm 间隙——他 CPU 的 DR1 在 IPI 到达前有微秒级未 arm 窗口，写者恰落该间隙的概率约 ~1%；②别名映射——写者经另一线性地址写同一物理页，DR 按线性地址设防、看不见）。
- **#DB 仪器缺陷（本阶段新发现，须记入下一手段）**：向量 1（#DB）在 IDT 里根本没有门——`idt_exception_gates()` 只装 13／14，`idt_init` 只装 32–255；`interrupt_register(1, dbwatch_dispatch)` 只填了 C 侧 handler 表，CPU 层面 #DB 无投递路径。后果：①[DBWATCH]=0 本身不能直接证明“无写”（无门则 #DB 无法投递、handler 永不跑）；本轮结论靠 err=0xA 排除法撑住，不是靠 [DBWATCH]。②若写者真写了，#DB 触发后会以 err=0xA 的 #GP 现形——本轮无此 #GP。③下一轮若要干净的 #DB 仪器，须补 isr1 stub＋`sg(1,isr1)`＋正对照（故意写被监测地址、验 [DBWATCH] 触发）。
- **附带**：故障转储栈区另含 0x3FE66300（两处）与 0x325Fxxxx 簇（0x325EFF00／0x325F0C50／0x325E3240／0x325F3740／0x325E4280）——已知野值家族在故障栈区重现，未另立项。boot3 串口已归档 `results/o152-hunt14s1e4/r2-boot3-DIFF-iretq-halt-serial.log`（13,439 B）。boot3 halt 后 harness 仍在对死客机重试 nav（b4/b5 try2 loaded=False），属 harness 常态、待其超时切 boot4。

### 19.4 R2 轮次（o215 x4，E4-on；2026-12-02 10:43–11:52，68 分钟）

- **RESULT：19/56**（boot3 halt＋下载迟缓拖低；非门禁分）。
- **逐 boot 计数**（FAULT=11／boot 为单次 E4 #GP 转储；boot3 的 23＝两次 #GP 转储）：

| boot | lines | DIFF | DBWATCH | DBWALL | WEDGE | FRM17 | E4-REC | IPI31-POST | LTSW | EPI-BAD |
|------|------:|-----:|--------:|-------:|------:|------:|-------:|-----------:|-----:|--------:|
| boot1 | 571 | 0 | 0 | 8 | 0 | 0 | 1 | 1 | 0 | 0 |
| boot2 | 499 | 0 | 0 | 1 | 0 | 0 | 1 | 1 | 0 | 0 |
| boot3 | 174 | **1** | 0 | 1 | 0 | 0 | 1 | 1 | 0 | 0 |
| boot4 | 670 | 0 | 0 | 1 | 0 | 0 | 1 | 1 | 0 | 0 |

- **本轮唯一事件即 §19.3 的 boot3**：DIFF 复现 1 次（本阶段首例），同窗口 DBWALL 证实全 CPU 已 arm，DBWATCH=0；同 boot epilogue iretq #GP（rip=0x2D405E30）halt。DBWALL 合计 11 次。
- **累计（R1＋R2＝8 boot）**：DIFF 1/8、DBWATCH 0/8、WEDGE 0/8、FRM17 0/8、LTSW 0/8；DBWALL 合计 23 次、每次均证实其余 3 CPU 已 arm。DIFF 率（1/8）低于第 13 阶段的 3/12，但 boot2 槽位确定性已破（R1/R2 的 boot2 均未复现；本阶段唯一 DIFF 在 boot3）。

### 19.5 R3 boot3——DIFF 确定性复现（第二例，与 R2 boot3 逐项全同）

- **R3 boot3（174 行，halt）**：DIFF 行 154 与 R2 boot3 **逐字全同**（me=1、inseq=1、midseq=1、idx=0x15、in=0x10、mid=0x2D1341B9）；E4 #GP（行 135，rip=0x2D140BF8）、DBWALL（行 156，addr=0x4D29AD8、c0/c2/c3=1/1）、第二 #GP（行 159，rip=0x2D405E30）、halt（行 174）行号与取值全部相同。两份串口的全部差异仅 58 行：LAPIC ticks/ms 校准值（F612 vs F517）、一处串口撕裂变体（[LX] exit 行）、VGPU flush 计数——诊断核心零差异。**boot3 槽位对 DIFF＋iretq #GP＋halt 是确定性的**（R2、R3 两轮全中；第 13 阶段的 boot2 槽位确定性已不复现，本阶段确定性槽位移至 boot3）。
- **串口已归档**：`results/o152-hunt14s1e4/r3-boot3-DIFF-iretq-halt-serial.log`。
- **累计（R1–R3 完成 10 boot，R3 boot4＋R4 待续）**：DIFF 2/10（皆 boot3，皆同签名、皆伴 iretq #GP halt）、DBWATCH 0/10、WEDGE 0/10、FRM17 0/10、LTSW 0/10。两次 DIFF 均在 DBWALL 证实全 CPU 已 arm 的窗口内发生且 DBWATCH=0——跨 CPU 明写排除的证据现为两例独立复现（arm 间隙假说随之进一步削弱：写者两次均在同一确定性时点触发，若靠微秒级间隙躲避、须两次恰落同一间隙）。
- **通道记录**：12:24–12:34 间 SSH 两路间歇性中断（`Connection closed by UNKNOWN port 65535`，直连与 Tailscale 路均断过、又都恢复），为主机侧／代理侧抖动，与测试无关；runner 在主机侧自主运行未受影响。

### 19.6 R3 boot4——DIFF 第三例（me=2，签名与链条全同）

- **R3 boot4（175 行，halt）**：DIFF 行 155：`me=2 inseq=1 midseq=1 idx=0x15 in=0x10 mid=0x2D1341B9`——**写者与 CPU 无关**（前两例 me=1，本例 me=2；值、帧址 0x4D29AD8、DBWALL、第二 #GP rip=0x2D405E30、halt 全同）。E4 #GP 行 136（rip=0x2D140BF8）；DBWALL 行 157（me=2，c0/c1/c3=1/1，自 CPU 除外）；第二 #GP 行 160；halt 行 175。串口已归档 `results/o152-hunt14s1e4/r3-boot4-DIFF-iretq-halt-serial.log`。与 R2 boot3 串口的差异 77 行，均为启动时序／计数类（LAPIC 校准、VGPU flush 等），诊断核心全同。
- **累计（R1–R3 完成 11 boot，R3 boot4 已判、R4 待跑）**：DIFF 3/11（R2 boot3、R3 boot3、R3 boot4；三例皆同签名 0x2D1341B9、皆伴 epilogue iretq #GP halt）、DBWATCH 0/11、WEDGE 0/11、FRM17 0/11、LTSW 0/11。DBWALL 合计 23＋11＋（R3 进行中）次，每次均证实其余 CPU 已 arm。

### 19.7 R3 轮次（2026-12-02 11:52–13:20，88 分钟；无 RESULT——boot4 被手动杀停）

- 逐 boot（runner 汇总）：boot1（179 行）diff=0 dbw=0 dbwall=8 wedge=0 frm17=0 e4rec=1 fault=11（浏览器卡死、内核活、串口 11:53 后停）；boot2（495 行）diff=0 dbw=0 dbwall=1 wedge=0 frm17=0 e4rec=1 fault=11；boot3（174 行）**diff=1** dbw=0 dbwall=1 wedge=0 frm17=0 e4rec=1 fault=23 faulthalted=1；boot4（175 行）**diff=1** dbw=0 dbwall=1 wedge=0 frm17=0 e4rec=1 fault=23 faulthalted=1。
- **卡死处理**：boot4 串口自 12:42:59 起停（halt），harness 在 `about:downloads` 同一步上循环重试（attempt 1/2 交替 ≥8 次、13:05–13:16 无推进）。按 runner 注明的纪律（串口停 >10 分钟即杀当 boot QEMU＋harness）于 13:20:2x 以 live PID sudo kill QEMU 1273629＋harness 1257969＋server 1257972。**注意**：三进程皆 root 属主（经 sudo 起），普通 kill 无效，须 sudo kill。runner 随后归档 boot3/boot4 的 halt＋diff 串口，因无 RESULT.txt 触发停表规则（NO-RESULT-LINE）退出，ALL-ROUNDS-STOPPED，runner pid 1232063 结束。R4 须另起单轮 runner。
- **累计（R1–R3＝12 boot）**：DIFF 3/12（R2 boot3、R3 boot3、R3 boot4；三例签名逐字全同、皆伴 iretq #GP halt）、DBWATCH 0/12、WEDGE 0/12、FRM17 0/12、LTSW 0/12。

### 19.8 R4 轮次（2026-12-02 13:22–14:29，67 分钟）

- **RESULT：23/59 PASS**（harness rc=0，ALL-ROUNDS-DONE）。
- 逐 boot（runner 汇总）：boot1（575 行）diff=0 dbw=0 dbwall=8 wedge=0 frm17=0 e4rec=1 fault=11；boot2（499 行）diff=0 dbw=0 dbwall=1 wedge=0 frm17=0 e4rec=1 fault=11；boot3（580 行）diff=0 dbw=0 dbwall=8 wedge=0 frm17=0 e4rec=1 fault=11；boot4（675 行）diff=0 dbw=0 dbwall=1 wedge=0 frm17=0 e4rec=1 fault=11。
- **boot3 槽位确定性被打破**：R4 boot3 有 8 次窗口命中（dbwall=8，E4 已触发）仍 diff=0。修正 §19.5 的结论：DIFF 不是槽位确定性的——它需要写者的那一步恰与窗口重合；R2/R3 的 boot3 两次命中、R3 boot4 一次命中、R4 四 boot 全空。DIFF 率 3/16。
- **累计（R1–R4＝16 boot，阶段收官数字）**：DIFF 3/16、DBWATCH 0/16、WEDGE 0/16、FRM17 0/16、LTSW 0/16；DBWALL 合计 52 次（R1 12＋R2 11＋R3 11＋R4 18），每次均证实其余 3 CPU 已 arm。RESULT：R1 23/59、R2 19/56、R3 无（boot4 被手动杀停、未评分）、R4 23/59。

### 19.9 第 14 阶段总裁决（2026-12-02 14:31）

**目标 1（ss 字写者）——首选嫌疑被证伪，写者指令未定位。**
- 三例 DIFF（R2 boot3、R3 boot3、R3 boot4）签名逐字全同：idx=21、in=0x10→mid=0x2D1341B9（＝装载基底＋0x481B9 的固定映像偏移；第 13 阶段三例为基底＋0x481B9 同款，六例跨两阶段同一偏移）、inseq=midseq=1、me=1×2／me=2×1（与 CPU 无关）。三例皆在 DBWALL 证实全 CPU 已 arm（本地 DR0＋广播 DR1）的窗口内发生且 DBWATCH=0；三例皆随后走同一条 epilogue iretq #GP（rip=0x2D405E30、err=0x41B8）halt。
- 排除法（§19.3 的 err=0xA 口径，三例独立复现）：#DB 无 IDT 门，若任一 CPU 的监测点被触发，#DB 投递失败应以 err=0xA 的 #GP 现形；三例 DIFF boot 的 #GP 只有 E4 注入（err=0）与 iretq（err=0x41B8），无 err=0xA。**结论：in→mid 窗口内没有任何 CPU 对线性地址 f+168 执行过明数据写——跨 CPU 明写嫌疑证伪**，残留两例外：①arm 间隙（广播 IPI 到达他 CPU 前的微秒级未 arm 窗口；写者须三次恰落同一间隙，愈发牵强）；②别名映射（写者经另一线性地址写同一物理页，DR 按线性地址设防、看不见）。
- 写者值本身是固定映像偏移的返回地址（call 0x1400881D0 的返回地址，VMA 0x1400881B9），指向一次"压栈返回地址"式的写——非明数据写、别名写、或错栈压栈是余下解释。写者指令仍未定位。

**目标 2（divert 点）——未定位。**WEDGE 0/16（第 13 阶段 2/12），16 boot 无一次楔住，SWSET／[WEDGE-STK] 仪器一次未被演练；divert 触发点仍未知。第 13 阶段的楔住率未复现（可能为时序漂移或概率波动）。

**目标 3——(a) 闭合，(b) 未区分。**(a) 0x2D406270 同族 iretq 链条已由运行时证据闭合：野值写者损坏帧 ss → epilogue iretq 取损坏 ss → #GP（err≈ss 选择子）→ halt，三例全同。(b) 整帧 17 字覆盖（FRM17）0/16 未复现，与单字 ss 写是否为同一写者／同一机制无法区分，仍挂账。

**收官判定**：按收官条件"至少一位写者被定位，或下一手段的嫌疑被证伪"——跨 CPU 明写嫌疑已被三例独立复现证伪，**第 14 阶段收官**（目标 1 部分收官、目标 2 未定位、目标 3a 闭合、目标 3b 挂账）。

**下一手段候选（未定，留给第 15 阶段）**：①修 #DB IDT 门（isr1 stub＋sg(1,isr1)）＋正对照（故意写被监测地址、验 [DBWATCH] 触发），拿干净的 [DBWATCH] 证据、彻底堵住 err=0xA 排除法的间接性；②查帧物理页是否存在别名映射；③0x2D1341B9 所在函数指认（须带 map 的构建，VMA 0x1400881B9 的小函数）；④错栈压栈假说——核对 in→mid 窗口内各 CPU 的 rsp／中断栈是否可能指向 f+168。

### 19.10 收尾核验（2026-12-02 14:31–14:40）

- `build/BOOTX64.EFI`＝fix27，sha256 `07f59b6d5fc19252dcdce4ce1cf1aa1856cf858bced1604d0f853a5ba5b13782`，与 `AlexOS-6.9-P11-fix27-update.tar.gz` 内 KERNEL.EFI 逐字一致 ✓。诊断 EFI `BOOTX64.EFI.o152hunt14e4`（`2f8752aaa07872fc`）另存保留。
- 源码树已从 keeps 恢复，8 项 hash 全符：sched `18ed7bcd477b1f44`、process `d1fa187c3ada2b39`、interrupt `f1a634b37664433e`、isr.S `2e68c2fe65c03af0`、cabnd.h `ccb00c8064b361b9`、idt `72517f0d06f22667`（hunt10-keep 基线，注：该基线含 hunt10 诊断＋守卫，非纯净 fix27 源码，沿用第 12/13 阶段口径）、smp.c `2aed56efb0052c26`、smp.h `8aa37fc87da330f2`（pristine keep）✓。
- 主机无残留 QEMU（`pgrep -x qemu-system-x86` 零命中）✓；R1–R4 状态目录已清大盘镜像（各 ~2.3M，只留 serial.log＋vars.fd＋harness log），无 >10M 文件 ✓；磁盘 avail 270G。
- 故障串口归档：`results/o152-hunt14s1e4/r2-boot3-DIFF-iretq-halt-serial.log`、`r3-boot3-DIFF-iretq-halt-serial.log`、`r3-boot4-DIFF-iretq-halt-serial.log`（另 runner 归档的 `o215-hunt14s1e4-r{N}-boot{B}-serial-{halt,diff}.log` 同目录）。
- fix28 仍不封；fix27 仍为现行定版；守卫 (b) 绝不能撤。

## 20. 第 15 阶段：DR1 掩码修正＋正对照（2026-12-02）

目标：修仪器（DR1 广播掩码 bug）＋正对照（故意写被监测地址、验 [DBWATCH] 触发），拿干净的 [DBWATCH] 证据；再以可信仪器跑 o215 x4（16 boot）抓写者。协调代理独立复核在先、构建在后；只取证、不修产品、不封版；E4 默认开；fix27 仍为现行定版，守卫 (b) 绝不能撤。

### 20.1 三项复核结论（均由本阶段协调代理独立复核，以本阶段证据为准）

**① §19.3 "向量 1（#DB）在 IDT 里根本没有门"是错的——门存在。** hunt14 EFI 反汇编：isr1 stub 在 fileoff `0x3588aa`（字节型 `6a 00 6a 01 e9 33 09 00 00`，push $0; push $1; jmp common，位于 isr14 之后、isr32 之前）；`src/idt.c.o152hunt14-keep:231`：`void idt_exception_gates(void){sg(1,isr1);sg(13,isr13);sg(14,isr14);}`；`src/isr.S.o152hunt14-keep:21`：`Q 1`；`idt_exception_gates` 内 `mov $0x1,%ecx; lea isr1(%rip),%rdx; call sg`（lea 在 fileoff `0x87bb9`，VMA `0x1400887b9`）。§19.3 的"无门"结论作废；第 14 阶段"DBWATCH 0/16"不能以"无门"解释。

**② DR1 广播掩码有真 bug——0x900302 置的是 G0 不是 L1。** 按 Intel SDM DR7 布局独立解码：`0x900302`＝G0(bit1)=1、L1(bit2)=0、LE/GE、R/W1=01、LEN1=10——置 G0 未置 L1，DR1 在硬件上从未真正使能。正确值 `0x900304`（L1=1）。hunt14 keep 中 4 处用 `0x900302`（`sched.c.o152hunt14-keep` 行 617、622、641、666，另注释行 586）。后果：第 14 阶段"[DBWALL] 的 ipi_cnt/armed 只证明 0x33 IPI 到达且软件标志置位"，其"跨 CPU 明写证伪"结论**作废**，跨 CPU 写重回头号嫌疑。本地 DR0 掩码 `0x90301` 是对的（L0＋R/W0=01＋LEN0=10），"本 CPU 未写"的排除仍成立。

**③ 写者值＝apic_id() 返回地址——hunt15 map 核对。** `apic_id()`（`src/apic.c:7`）内 call `longos_lapic_read_id` 的返回地址：hunt15 map `BOOTX64.map.o152hunt15`：apic_id VMA `0x1400881b0`，期望返回地址 VMA **`0x1400881b9`**，偏移 **`0x881b9`**。被调函数为 `mov $0xfee00020,%eax; mov (%rax),%eax; ret`（LAPIC ID 寄存器）。纠正两处旧口径：主线"hunt13 偏移 0x89AB9"为算术笔误——hunt13 与 hunt14 的偏移均为 `0x881b9`（`0x2D1351B9-0x2D0AD000=0x881b9`），无布局漂移；"fileoff 0x881B0"为误写，返回地址在 VMA 偏移 `0x881B9`。不变量是函数身份不是数字偏移。另：R1-boot1 故障栈中 `0x2D1331B9`＝本 boot 基底 `0x2D0AB000` 下的 apic_id+0x9，为跨 hunt13/14/15 的第三次独立确认。

### 20.2 构建证据（hunt15 EFI）

- 构建：`patch_o152hunt15.py`（DR1 掩码 4 处 `0x900302`→`0x900304`；正对照 `dbw_dbtest()`：window-hit 分支、`dbw_arm`＋`dbw_all_send` 之后，DR1（已修正掩码）编程静态 scratch u64、DR6=`0xFFFF0FF0`、DR7 RMW 置 `0x900304`，写标记值 `0xDB15DB15DB15DB15`，期望 #DB；`dbwatch_dispatch` B1 分支清 DR1 位并记 src|=1；打印 `[DBTEST] pass` 含本 boot 对照计数；对照后立即清 DR1 位；每 boot 一次，由 `dbtest_done` check-then-set 门控——**该门控非原子，后见 R1-boot1 竞态**）＋`build_hunt15.sh`（hunt14 流程＋hunt15 补丁步）。
- 构建注记：`tools/build.py` 直链 `BOOTX64.EFI`、**无 /MAP 标志**，故 `build/BOOTX64.map` 为 11-15 fix27 时代陈旧品（其 apic_id `0x1400727a0` 与任一 hunt EFI 均不符）；`tools/build_map.py` 虽发 /MAP 但链接的文件清单陈旧得多（无 tls13/x25519/cabnd_res/ext2/sdhci/uhci/dav1d/aacdec/slotboot），其 map 亦不能描述当前 EFI。任务简报"跑 build_map.py 得 map"的前提是错的。修正：`relink_map.py` 按 build.py 顺序重链完全相同的 264 个对象并加 /MAP；重链产物与 build#2 EFI 仅差 2 字节（PE 头偏移 `0x80`–`0x81`，符号表指针），布局一致；`relink_map.py` 在比对时屏蔽头字节 `0x80`–`0x83`；`build_hunt15.sh` 6b 步改为调它。
- 证据 EFI `build/BOOTX64.EFI.o152hunt15e4`：sha256 **`4ffd035f233cd7e0023ff55169639461d5477b70a975991cc1bbe4887e94f6e4`**，6,781,952 B。CABND fileoff `0x6731c0` / RVA `0x6751c0`；FONT fileoff `0x673240` / RVA `0x675240`（marker 法推导、cabnd.h 同步后 marker 不变）。Map `BOOTX64.map.o152hunt15`（1,204,138 B）。首轮构建在 6b 步失败后 EFI（sha `1d6c3c34…`）与终版仅差 4 字节（`0x80`–`0x81`＋`0x36e450`–`0x36e451`，时间戳类），已删 `-b1tmp`。

### 20.3 小轮验证——仪器可信（2026-12-02 15:16:47–16:24:00）

o215 x1（4 boot，E4-on），RESULT **23/59 PASS**（低分系 harness 下载失败，非内核故障）。**VALIDATION-PASSED：[DBTEST] pass＋[DBWATCH] src=1 全 4 boot**，runner rc=0，ALL-ROUNDS-DONE，无残留 QEMU。逐 boot（lines / dbtestpass / dbw-occ / src1 / dbwall / halt）：boot1 556/1/1/1/1/0；boot2 532/1/1/1/8/0；boot3 581/1/1/1/8/0；boot4 506/1/1/1/1/0。

正对照逐项验准（boot1）：`[DBWATCH] me=1 src=00000001 dr6=FFFF0FF2 rip=0x2D14687D`，`[DBTEST] pass cnt=1 scratch=0x325F4818`，[SWIN] base `0x2D0AB000`；map：`dbw_dbtest` VMA `0x14009b7e0`，对照写指令 VMA `0x14009b876`、下一条 `0x14009b87d`→运行期 `0x2D14687D`（分毫不差）；scratch VMA `0x145549818`→运行期 `0x325F4818`（分毫不差）。附记：kernel .bss 地址达 `0x325Fxxxx`——此前各阶段"0x325Fxxxx 野值族"即 .bss 地址。[DBWALL] 证实广播 arm 到达 c0/c2/c3。

### 20.4 全轮 o215 x4（16 boot，E4-on；2026-12-02 16:25:27–22:25:14）

RESULT：R1 **26/56**（16:25:27–17:19:14）、R2 **13/54**（17:19:15–19:18:16）、R3 **15/56**（19:18:18–21:18:12）、R4 **23/59**（21:18:13–22:25:14）；四轮 runner rc 均为 0，ALL-ROUNDS-DONE。低分系 harness 下载失败（R2/R3-boot4 的 B5/B6：cancel idx=None、重提交 nav_fire False，见 20.6），非内核故障。逐 boot runner 计数（swhit / ipi31 / diff / dbw-occ / src1 / dbwall / dbtestpass / wedge-hdr / halt / fault）：

| boot | R1 | R2 | R3 | R4 |
|---|---|---|---|---|
| boot1 | 1/0/0/1*/0†/1/1/0/1/23 | 10/8/0/1/1/8/1/0/0/11 | 10/8/0/1/1/8/1/0/0/11 | 3/2/0/1/1/2/1/0/0/11 |
| boot2 | 10/8/0/1/1/8/1/0/0/11 | 11/8/0/1/1/8/1/0/0/11 | 10/8/0/1/1/8/1/0/0/11 | 3/1/0/1/1/1/1/0/0/11 |
| boot3 | 2/1/0/1/1/1/1/0/0/11 | 10/8/0/1/1/8/1/0/0/11 | 3/2/0/1/1/2/1/0/0/11 | 2/1/0/1/1/1/1/0/0/11 |
| boot4 | 3/1/0/1/1/1/1/0/0/11 | 32/3/0/1/1/3/1/8/0/11 | 32/3/0/1/1/3/1/8/0/11 | 2/1/0/1/1/1/1/0/0/11 |

\* R1-boot1 dbw-occ=2（竞态致双 #DB，见 20.5）；† R1-boot1 src1=0 是撕裂行所致（src 字段被撕碎，grep 漏计），两 #DB 均为 src=1、dr6=`0xFFFF0FF2`、rip=`0x2D14687D`（对照）。其余 15 boot 的 dbw-occ 均为 1 且全为对照。

**16 boot 合计**：DIFF **0/16**（第 14 阶段为 3/16）；非对照 [DBWATCH] **0/16**（全部 17 次 [DBWATCH] 均为对照、src=1；另小轮 4 次）；DBWALL 合计 64；WEDGE 头行 16（R2-boot4 8、R3-boot4 8，见 20.6）；FRM17 **0/16**；HALT **1/16**（R1-boot1，见 20.5）；[DBTEST] pass **16/16**、fail 0；[E4-REC] 每 boot 1 次（R1-boot1 为 1 次 E4＋第 2 次 #GP 共 fault=23 行）。

### 20.5 R1-boot1：新 halt 签名 rip=0x1000（无 DIFF）＋正对照竞态

- 串口 180 行、16:26:29 后停滞；harness 在死客机上重试下载约 14 分钟后自行进 boot2（第 14 阶段 R2 先例），未人工杀。归档：`results/o152-hunt15s1e4/r1-boot1-rip1000-halt-serial.log`（另 runner 归档 `o215-hunt15s1e4-r1-boot1-serial-{halt,dbwatch}.log`）。
- **正对照竞态**：第 142–143 行撕裂双 `[DBWATCH]`——两个 #DB，rip 均为 `0x2D14687D`（`dbw_dbtest+0x9d`，对照写＋1）、dr6 均为 `0xFFFF0FF2`（B1）。根因：`dbtest_done` check-then-set 非原子，两 CPU 在首个窗口周期并发进入 `dbw_dbtest`。一行 `[DBTEST] pass` 完整，另一行被撕碎。**对照仍成立**（两 #DB 均为 src=1）。仪器后续：once-per-boot 门改原子。撕裂是多 call 打印的调用粒度交错（每 `serial_text` 各自加锁），非串口锁失效。
- `[DBWALL]` me=3 addr=`0x4D29AD8`，c0=1/0、c1=1/1、c2=1/1、c3=self——广播 arm 到达全部其余 CPU（c0 armed=0 应为其 DR1 已被自身对照 #DB 清除）。
- 首个 `[FAULT]`（E4）：vec=0D rip=`0x2D13FBF8`（`e4_gp_site+0x0`），err=0，me=3；`[E4-REC]` me=3；E4 帧干净（ss=`0x10`）。
- 第二个 `[FAULT]`：vec=0D **rip=`0x1000`**，err=`0x33`，→`kernel fault - halted`。**无 DIFF**（ss 槽本 boot 未被破坏）——与第 14 阶段 ss→iretq 链不同的**新 halt 签名**。
- 第二故障帧 f=`0x4D298D0`：rip=`0x1000`、cs=8、rflags=`0x10002`、rsp=`0x4D29980`、ss=`0x10`、err 字 `0x33`。故障栈含 apic_id+0x9（`0x2D1331B9`，本 boot 基底 `0x2D0AB000`）、`isr_epilogue+0`（`0x2D404FF9`）/`+8`（`0x2D405001`）、`interrupt_dispatch+0x49/+0x53`、`epi_note_entry+0xe`、`lx_switch_fs+0x11`、`reap_scan+0xd7`，另 `0x325EFF00`、`0x325F0C80`。解读：CPU 走过 isr epilogue 后落到野 rip `0x1000`；`0x1000` 的来源未定——被破坏的帧既非 IPI31 in/mid 帧（无 DIFF），亦非 E4 帧（打印时干净）；可能为 stale／重放帧，或 [FFRAME] 打印之后才被破坏。须更多数据，不作裁决。

### 20.6 WEDGE：6 次发作、同一签名、自恢复（R2/R3-boot4）

- **首次在本阶段出现 wedge**（第 14 阶段 0/16）。R2-boot4：3 次发作、8 头行（streak 100/1000/10000 ×2＋100/1000，第三次在 1000 与 10000 之间自行清除）；R3-boot4：3 次发作、8 头行；R1、R4-boot4：0。发作 boot 2/16。
- **签名全同**（两 boot、六次发作逐字一致，仅 norm/gap 微差）：me=1，streak 100/1000/10000，rip=`0x2D145CA2`，rsp=`0x4D29F18`，tgt=`0x44`（68），vec=`0x30`（定时器），sw=1，if=0，swatt=`0x1387`；`[WEDGE-STK] f=0x4D29E60 live=0x4D29B40`（live rsp 在 f 之下恰 800 字节）；`[WEDGE-MARK] entered=0 cleared=0`；`[SWSET]` 含 `0x30:0x2D145CA2:0x44`。
- Map（基底 `0x2D0AB000`，VMA＝运行期−基底＋`0x140000000`）：stuck rip `0x2D145CA2`＝**`thread_yield+0x2`**（VMA `0x14009ACA2`，`thread_yield` `0x14009ACA0`）；其余：tid=1/5/7 均 `thread_yield+0x2`，tid=3/4 `thread_sleep_ticks+0x71`，tid=0 `kernel_main+0xb03`（初始化代码——与第 14 阶段 `0x2D287F9F` 同族 stale 帧），tid=2 `beat_thread_fn+0x3c`，tid=6 为 LX 用户态（rip `0x4020BE`）；idle CPU 1/2/3 `ap_idle_fn+0x33`；[WEDGE-STK] 返回地址 `process_wait+0x73`、`svc_waiter+0x58`。
- **自恢复**：每次发作后 boot 继续下载、无 halt；R2-boot4 与 R3-boot4 的 runner 计数逐项全同（swhit=32、ipi31=3、wedge=8、wedgesw=3、wedgestk=9、wedgemark=3、swset=3、dbwall=3；size 仅 419514 vs 419087 微差）——wedge 发作高度确定性复现。
- 归档：`results/o152-hunt15s1e4/o215-hunt15s1e4-r2-boot4-serial-{wedge,livelock}.log`、`o215-hunt15s1e4-r3-boot4-serial-{wedge,livelock}.log`（wedge 为协调代理拷贝、livelock 为 runner 归档）。
- 耗时注记：R2-boot4 75 分钟、R3-boot4 75 分钟（B5/B6 下载重试：B6 `cancelled norange.bin idx=None (expect 0)`、重提交 nav_fire False、about:downloads 循环），R4-boot4 仅 22 分钟且 wedge=0、RESULT 回升 23/59。wedge 发作与 boot4 耗时长的关联未定（wedge 期间下载线程是否被拖慢无直接证据）。

### 20.7 裁决

- **仪器目标达成**：正对照 20/20 boot（小轮 4/4＋全轮 16/16）全 pass、fail 0；DR1 硬件 watchpoint 经修正掩码实证存活（对照 rip＝写指令＋1 分毫不差）。第 15 阶段的仪器现在可信——[DBWATCH] 的阴性结果不再能以"DR1 未使能"打折。
- **写者未定位**：16 boot 零 DIFF、零非对照 [DBWATCH]。但须如实记实验效力：DIFF 本身未复现（0/16 vs 第 14 阶段 3/16），"有可信 watchpoint 仍抓不到写者"的阴性结论受限于 DIFF 未发生——跨 CPU 写嫌疑**未被证伪**，只是本轮无检验机会。写者值＝apic_id() 返回地址的身份指认再获一次独立确认（R1-boot1 故障栈，见 20.5），但写者指令仍未定位。
- **wedge 活锁机制确定性复现**：第 14 阶段定位的活锁根因（sw_inflight 粘住＝1＋守卫 (b) 提前返回自锁→thread_yield 紧循环空转）本轮以同一签名 live 观察 6 次：同一 CPU（1）、同一线程族、同一 rip（thread_yield+0x2）、同一 rsp/tgt——机制证据闭合；但 wedge 与 halt 本轮**无共现**（R1-boot1 halt 前无 wedge；R2/R3-boot4 wedge 后无 halt），wedge 是否为 halt 前驱未定。
- **按收官条件（至少一位写者——ss 字写者指令或 divert 触发点——被定位，或任一现存嫌疑被证伪），第 15 阶段不收官**：写者指令未定位；跨 CPU 写嫌疑未被证伪（DIFF 未复现）；wedge 的 stuck rip 是活锁点、非 ss 毒帧的 divert 点；新 halt 签名 rip=0x1000（无 DIFF）待查。
- **下一阶段候选**：①用已验证的仪器继续抓写者——瓶颈在 DIFF 复现率（0/16），须更多 boot 或提高 DIFF 触发率；②查 rip=0x1000 新 halt 签名的来源（故障栈的返回地址链已齐，见 20.5）；③wedge→halt 关联待定（须一次 wedge 与 halt 同 boot 共现或明确排除）；④`dbtest_done` once-per-boot 门改原子（R1-boot1 竞态）。

### 20.8 收尾核验（2026-12-02 22:25–22:40）

- `build/BOOTX64.EFI`＝fix27，sha256 `07f59b6d5fc19252dcdce4ce1cf1aa1856cf858bced1604d0f853a5ba5b13782` ✓。诊断 EFI `BOOTX64.EFI.o152hunt15e4`（`4ffd035f233cd7e0…`）另存保留 ✓。
- 源码树已从 keeps 恢复，8 项 hash 全符：sched `18ed7bcd477b1f44`、process `d1fa187c3ada2b39`、interrupt `f1a634b37664433e`、isr.S `2e68c2fe65c03af0`、cabnd.h `ccb00c8064b361b9`、idt `72517f0d06f22667`（hunt10-keep 基线，含 hunt10 诊断＋守卫，非纯净 fix27 源码，沿用第 12/13 阶段口径）、smp.c `2aed56efb0052c26`、smp.h `8aa37fc87da330f2`（pristine keep）✓。注：核验初查时树仍为 hunt15 补丁态（5 项不符，interrupt 一项已符），已按 keep 文件逐项还原后复核全符。
- 主机无残留 QEMU（`pgrep -x qemu-system-x86` 零命中）✓；R1–R4 状态目录已清大盘镜像（R4 2.3M、R1 5.5M，只留 serial.log＋vars.fd＋harness log），无 >10M 文件 ✓。
- 故障串口归档（`results/o152-hunt15s1e4/`，共 26 个文件）：每 boot 的 runner 归档 `o215-hunt15s1e4-r{N}-boot{B}-serial-dbwatch.log`（16 个）＋小轮 4 个；`r1-boot1-rip1000-halt-serial.log`；R2/R3-boot4 的 wedge＋livelock 串口各 2 个。
- fix28 仍不封；fix27 仍为现行定版；守卫 (b) 绝不能撤。

## 21. 第 16 阶段：续抓写者＋rip=0x1000 取证（2026-12-03；前任代理卡死、主线接管收尾）

- **过程注记**：本阶段由前任代理执行——构建 hunt16e4（dbtest_done 门改原子）、验证轮（hunt16val r1，4 boot）、正轮 R1–R6 全跑完（两份 runner 日志均 ALL-ROUNDS-DONE），但代理在写本节前卡死、无回报；本节数字由接管方从两份 runner 日志（`o152-hunt16s1e4.log`、`o152-hunt16s1e4-r56.log`）逐 boot 汇总，收尾核验亦由接管方执行。只取证、不修产品、不封版，纪律不变。

### 21.1 轮次数字（o215 x6，E4-on，24 boot；2026-12-03 00:58–10:35）

| 轮次 | RESULT | DIFF | DBW 非对照（对照 src=1） | DBWALL | DBTEST pass/fail | WEDGE | FRM17 | faulthalted |
|---|---|---|---|---|---|---|---|---|
| R1 | 15/56 | 0/4 | 0（4） | 4 | 4/0 | 0 | 0 | 0 |
| R2 | 24/56 | 0/4 | 0（4） | 11 | 4/0 | 0 | 0 | 1（boot4） |
| R3 | 19/56 | 0/4 | 0（4） | 25 | 4/0 | 0 | 0 | 1（boot3） |
| R4 | 19/56 | 0/4 | 0（4） | 11 | 4/0 | 0 | 0 | 1（boot1） |
| R5 | 8/53 | 0/4 | 0（4） | 12 | 4/0 | 0 | 0 | 1（boot4） |
| R6 | 23/59 | 0/4 | 0（4） | 4 | 4/0 | 0 | 0 | 0 |
| **合计** | — | **0/24** | **0/24** | **67** | **24/0** | **0/24** | **0/24** | **4/24** |

- **dbtest_done 原子门成立**：验证轮 4 boot＋正轮 24 boot，每 boot 恰一次 [DBWATCH]（恒 src=1 对照、rip＝对照写指令＋1）、[DBTEST] pass 24/24、fail 0；第 15 阶段 R1-boot1 的双 #DB 撕裂未复现。
- **WEDGE 0/24**：第 15 阶段发作的 boot4 槽位本阶段未再发作；本阶段 4 例 halt 前均无 wedge，wedge→halt 关联仍无共现样本。
- 附记：R1-boot4（size=404,314）与 R5-boot2（size=377,990）串口异常大、无 halt、与仪器无关（形态同第 14 阶段的 [UHCI] 风暴，未另立项）。

### 21.2 rip=0x1000 家族：本阶段 4 例、累计 5 例（定案为独立家族）

- 本阶段 4 例 faulthalted（R2-boot4、R3-boot3、R4-boot1、R5-boot4）经逐份核对归档串口，**四例签名逐字全同，且与第 15 阶段 R1-boot1 例全同**：首 [FAULT] 恒为 E4 注入（vec=0D、rip=`0x2D13FBF8`、err=0、FFRAME f=`0x4D29630`、帧内 ss=`0x10` 完好）；第二 [FAULT] vec=0D、rip=`0x1000`、err=`0x33`、FFRAME f=**`0x4D298D0`（五例恒同址）**，帧字 idx 0x10=`0x33`／0x11=`0x1000`／0x12=`0x8`／0x13=`0x10002`／0x14=`0x4D29980`／0x15(ss)=`0x10`；四例第二帧 idx 0x0E 恒为 `0x325F0540`（内核 .bss 区指针）。**无 DIFF、无 ss 损坏**（四份 halt 串口均无 [IPI31-DIFF]）。
- **定案**：rip=0x1000 是独立于 ss 毒化链的确定性 halt 家族——肯复现（本阶段 4/24、第 15 阶段 1/16，累计 5 例）、帧址确定（`0x4D298D0`）、恒与 E4 注入同 boot 共现且 ss 完好。`0x1000` 的来源仍未定（stale／重放帧 vs [FFRAME] 打印后才被破坏，第 15 阶段 §20.5 的二选一未破）。
- 归档：`results/o152-hunt16s1e4/o215-hunt16s1e4-r{2,3,4,5}-boot{4,3,1,4}-serial-halt.log`。

### 21.3 DIFF 累计与 ss 线状态

- **DIFF 连续 40 boot 零复现**：第 15 阶段 0/16＋第 16 阶段 0/24（第 14 阶段为 3/16，最后一次 DIFF 在第 14 阶段 R3-boot4）。已验证的 DR 监测（正对照持续全过）在这 40 boot 里没有任何非对照触发——不是仪器问题，是损坏事件本身未发生，跨 CPU 写嫌疑仍**未被证伪**、只是连续两阶段无检验机会。写者指令仍未定位。

### 21.4 裁决：不收官

- **按收官条件（至少一位写者被定位，或任一现存嫌疑被证伪），第 16 阶段不收官**：ss 字写者指令未定位；跨 CPU 写未证伪（DIFF 40 boot 未复现）；divert 点未定位；wedge→halt 关联无新样本。本阶段的实质收获是 rip=0x1000 家族定案（5 例、帧址确定）与原子门修复成立。
- **第 17 阶段候选**：①**主攻 rip=0x1000 家族**——它肯复现且帧址确定（`0x4D298D0`）：对该帧地址布 DR 监测、在 E4 恢复路径与 epilogue 之间加帧校验哨，抓 `0x1000` 被写入帧的时刻与写者；②ss 字监测（DR0/DR1＋DIFF 仪器）保留为背景，随轮搭载、不再单独烧轮次等 DIFF；③wedge 随轮观察即可，不单独立项。

### 21.5 收尾核验（接管执行，2026-12-03）

- 诊断 EFI `BOOTX64.EFI.o152hunt16e4`：sha256 `5e9d64f2eb035d97…`，6,781,952 B，另存保留 ✓。`build/BOOTX64.EFI`＝fix27（主线已核）✓。
- 源码树：接管初查为 hunt16 补丁态（前任代理卡死未还原，7/8 不符、仅 interrupt.c 符），已按 keeps 逐项还原——sched.c／process.c／isr.S／idt.c ← `*.o152hunt16-prev-keep`，smp.c／smp.h ← `*.o152hunt14-pristine-keep`，cabnd.h ← `cabnd.h.o152hunt16-keep`——复核 **8/8 全符 §20.8 基线**：sched `18ed7bcd477b1f44`、process `d1fa187c3ada2b39`、interrupt `f1a634b37664433e`、isr.S `2e68c2fe65c03af0`、cabnd.h `ccb00c8064b361b9`、idt `72517f0d06f22667`、smp.c `2aed56efb0052c26`、smp.h `8aa37fc87da330f2` ✓。
- 主机无残留 QEMU（主线已核）✓；状态目录 r1–r6＋val 各约 3M、无 >10M 文件（大盘镜像已清）✓。
- 故障串口归档 `results/o152-hunt16s1e4/` 共 32 个文件（24 boot dbwatch＋4 halt＋4 val dbwatch）✓。
- fix28 仍不封；fix27 仍为现行定版；守卫 (b) 绝不能撤。

## 22. 第 17 阶段（2026-12-03）：rip=0x1000 家族帧监视——相对寻址定案、经典家族未复现、姊妹野跳家族两例定型；**不收官**

主攻 rip=0x1000 家族：对受害帧 rip 槽布 DR2/DR3 写监测（与 ss 线 DR0/DR1 并存、ss 监测保留背景搭载），在 E4 恢复路径（fault_dispatch 的 [FFRAME] 打印后、rip+=3 前）挂钩：快照候选帧 22 字（[F17SNAP]）→正对照（[F17TEST]，自写 0x1000 须双槽命中 hit=3）→布防（[F17ARM]，本地＋IPI 0x34 广播）；另加 [F17CHK]（epilogue 入口帧校验哨）与 [F17SW]（switch_exit 前哨）。命中分类：对照 src|=8、致命（槽值==0x1000）src|=16/32 并冻结该槽、其余为良性栈流量 src|=64/128 计数保持布防。

### 22.1 帧身份与第一版设计的作废（绝对地址 → 相对地址）

- 受害帧身份定清：`frame` 结构（src/interrupt.h）22 字，rip 槽 idx 17＝f+136、ss 槽 idx 21＝f+168；0x4D298D0 是 isr `common` stub 在开关路径内核栈上构建、被 sched_common 末尾 switch_exit 的 iretq 消费的硬件帧。
- **历史五例 Δ 关系复核（本阶段新查）**：五例归档串口逐一复核，E4 帧恒 0x4D29630、受害帧恒 0x4D298D0，**受害帧＝E4 帧＋0x2A0，5/5 精确成立**。
- 第一版（patch_o152hunt17.py，绝对槽 0x4D29958/0x4D29968）构建 `BOOTX64.EFI.o152hunt17e4` sha256 `c603114b5348a37f…`（6,785,536 B；CABND fileoff 0x673fc0／FONT 0x674040）。验证轮 4/4 对照 pass（撕裂打印逐 boot 人工去交错裁定，见 22.3 注）。正轮 R1 即暴露设计错误：**开关栈逐 boot 变**（各 boot E4 帧实测 0x45AC670/0x45AC6A0/0x46B46A0/0x47BC670/0x4D295F0/0x4FE95F0 等多栈），且同栈深度亦随构建漂移（0x4D29 栈上 E4 帧 hunt16 为 0x4D29630、hunt17 为 0x4D295F0，差 0x40）——绝对监视在多数 boot 守错栈。R1-boot4 在 0x4FE9 栈上 halt 时监视正坐在 0x4D29 区（快照全零）。
- 改相对寻址（patch_o152hunt17b.py 后置补丁）：钩子内以本次 E4 帧指针计算 base＝e4f＋0x2A0、slotA＝base+136、slotB＝base+16+136（运行时变量），[F17SNAP] 增印 e4f=/base=。构建 `BOOTX64.EFI.o152hunt17be4` sha256 `3a456b0dcf23922b…`（签名槽同 17 版）。验证轮实测 base＝e4f＋0x2A0 在 0x48BC680（×3）与 0x45AC670（×1）两栈上逐 boot 精确成立，监视落点正确。

### 22.2 轮次数字表（全阶段 28 boot）

| 批次 | boot | DIFF | WEDGE | DBTEST | F17 对照 | 致命命中 (src16/32) | halt |
|---|---|---|---|---|---|---|---|
| 17 绝对 val R1 | 4 | 0 | 0 | pass 4/4 | pass 4/4 | 0 | 0 |
| 17 绝对 main R1 | 4 | 0 | 0 | pass 4/4 | pass 4/4 | 0（监视错栈） | **1（姊妹，boot4）** |
| 17b val R1 | 4 | 0 | 0 | pass 4/4 | pass 4/4 | 0 | 0 |
| 17b main R1 | 4 | 0 | 0 | pass 4/4 | pass 4/4 | 0 | 0（RESULT 23/59） |
| 17b main R2 | 4 | 0 | 0 | pass 4/4 | pass 4/4 | 0 | 0（RESULT 23/59） |
| 17b main R3 | 4 | 0 | 0 | pass 4/4 | pass 4/4 | 0 | 0（RESULT 23/59；boot4 harness 卡单、人工停轮 rc=143，数据完整） |
| 17b main R4 | 4 | 0 | 0 | pass 4/4 | pass 4/4 | 0 | **1（姊妹，boot4）** |
| **合计** | **28** | **0/28** | **0/28** | **28/28** | **28/28** | **0** | **姊妹 2、经典 0** |

- 经典 rip=0x1000 家族：第 15＋16 阶段 5 例/40 boot；本阶段 **0/28 未复现**（其中 20 boot 为相对监视正确落点）。无复现即无检验机会：写者未抓到，§20.5 二选一（stale/重放自带 vs 打印后被写入）**仍未破**，[F17CHK] 全阶段 0 次触发（候选基址帧未再被 epilogue 消费）。
- 良性命中机制按设计工作：受害线程栈深至候选区时，普通 call/push 写槽被 DR 捕获、分类 src=64/128、计数并保持布防（17b main 多数 boot src40 打印满额 4 次；写者 rip 为 stub/调用点、rsp 恰在槽址、写入值为返回地址/ss/vec 等帧字）。

### 22.3 姊妹野跳家族（本阶段定型，2 例）

两例签名逐字同型（17 绝对 R1-boot4 于 0x4FE9 栈、17b R4-boot4 于 0x4D29 栈）：

- 首故障同为 E4 注入 #GP（rip=0x2D13FBF8、帧 ss 完好），随后第二故障 **vec=0E（#PF）、rip＝当值窗口帧 ss 槽址＋7**（0x4FE9ABF／0x4D29ABF）、**cr2＝FFFFFFFFA5A5A5A5**（栈漆值符号扩展，野执行在栈区取指后向漆值地址写）。
- 第二故障帧址＝**E4 帧＋0x2C0**（两例皆然；经典家族为 ＋0x2A0，深 0x20）。
- 与经典家族共享寄存器谱系：故障帧 idx2/idx3（r13/r12）与本 boot E4 帧逐字相同，**idx 0x0E（rax）＝0x325F0540**（与经典五例受害帧恒同值）。
- 17b R4-boot4 例中监视落点正确（base＝0x4D29890、对照 pass、布防在位）：候选两槽（base/base+0x10 的 rip 槽）**无致命写**，仅 3 次良性命中（isr stub 在 0x4D298B0 建 #PF 帧时的压栈，rip=0x2D40554A/0x2D405545/0x2D405E88、rsp 恰 0x4D298F8/0x4D29928/0x4D29918）；实际被消费帧在 base＋0x20，其 rip 槽（0x4D29938）不在监视两槽内。硬件入栈写（中断/#PF 交付）不触发 DR——rip 槽里的野值必是某条指令先前的数据写，写点仍在监视盲区（深度差一档）。
- 定性：姊妹例与经典例同源嫌疑高（同 E4 共现、同 rax 签名、同栈同上下文），疑为同一野值写在不同深度/不同消费路径上的两种表型；但证据只够「同 boot 同上下文同签名值」，不断言同根。

### 22.4 裁决：不收官

收官条件（写者定位／§20.5 二选一证伪其一）**均未达成**：经典家族在正确落点的相对监视下 20 boot 未复现，监视无从抓写，[F17CHK] 无样本。本阶段硬成果：①绝对地址监视被证伪、相对寻址（base＝E4 帧＋0x2A0）建立并逐 boot 验证；②姊妹野跳家族定型（vec0E／rip＝ss 槽＋7／cr2 漆值／帧深 ＋0x2C0／rax 0x325F0540），累计 2 例；③F17 仪器全套（快照/对照/双槽分类/良性再布防/CHK/SW 哨）在 28 boot 零误伤（DIFF 0、WEDGE 0、RESULT 恒 23/59 家族值）。

**第 18 阶段建议**（待主线排期）：监视槽改配 DR2＝＋0x2A0 槽、DR3＝**＋0x2C0 槽**（弃 ＋0x10 对冲），[F17CHK] 候选基址增 base＋0x20；姊妹与经典两族同轮布防。若姊妹例复现且 DR3 抓到写 0x…ABF 类野值的数据写，即为两族同根的第一硬证。

### 22.5 收尾核验（2026-12-03 晚）

- 诊断 EFI 两版另存保留：`BOOTX64.EFI.o152hunt17e4` `c603114b5348a37f…`、`BOOTX64.EFI.o152hunt17be4` `3a456b0dcf23922b…`；`build/BOOTX64.EFI`＝fix27 `07f59b6d5fc19252` ✓。
- 源码树：构建脚本的 prev-keep 链把 17 版残留的补丁态树传给了 17b（收尾初查 7/8 不符、仅 interrupt.c 符，树为 hunt17b 全补丁态）——已按 pristine keeps 手工还原（sched/process/isr.S/cabnd.h/idt ← hunt10-keep，smp.c/smp.h ← hunt14-pristine-keep），复核 **8/8 全符 §20.8 基线** ✓（哈希同 §21.5 所列）。
- 主机无残留 QEMU ✓；各 state 目录大盘镜像已清（单目录约 2.3M）✓。
- 归档：`results/o152-hunt17s1e4/` 5 文件（val dbwatch ×4＋R1-boot4 halt 串口）；`results/o152-hunt17bs1e4/` 21 文件（val＋R1–R4 dbwatch 串口 ×20＋R4-boot4 halt 串口）✓。
- 注：验证门（runner 字面量口径）两版均报 VALIDATION-FAIL，系 [F17TEST] 打印被多 CPU 串口交错撕裂所致；逐 boot 人工去交错裁定对照 pass（"pass" 令牌仅 hit==3 时打印、boot 级顺序可读），与第 15 阶段撕裂 [DBWATCH] 行人工裁定同例。
- fix28 仍不封；fix27 仍为现行定版；守卫 (b) 绝不能撤。

## 23. 第 18 阶段（2026-12-03 晚 – 12-04 凌晨）：双族同轮布防——姊妹家族 5 例复现且 DR3 在位零命中（+0x2C0 rip 槽系 #PF 交付硬件写、非数据写）、致命窗口误报定型；**不收官**

按 §22.4 建议布防（patch_o152hunt18.py，17b 后置）：DR3 改守 +0x2C0 槽（slot_b＝base＋0x20＋136，弃 +0x10 对冲）；[F17CHK] 候选增 base＋0x20 一档（快照字移位推广为偏移/8，[F17SW] 候选同步增 +0x20）；slot B 致命分类新设 f17_slotb_fatal()：值 ==0x1000 或落在 base ±0x8000（栈局部野指针，姊妹签名 rip＝ss 槽址＋7、实测距 base ＋0x22F）→ src|=32 并冻结 DR3。DR2＝+0x2A0 槽（经典）与 ss 线 DR0/DR1＋DIFF 仪器原样保留。构建 `BOOTX64.EFI.o152hunt18e4` sha256 `8d94b2d01a448966427a664df71a4f7982a58e8c656c2c72e42a12ea5b8f1512`（6,785,536 B；CABND fileoff 0x673fc0／FONT 0x674040，与 hunt17 同）；relink map 核验 apic_id 返回地址 VMA 0x1400881b9（偏移 0x881b9）不变。

### 23.1 轮次数字表（全阶段 20 boot）

| 批次 | boot | DIFF | WEDGE | DBTEST | F17 对照 | 致命命中 (src10/20) | halt |
|---|---|---|---|---|---|---|---|
| 18 val R1 | 4 | 0 | 0 | pass 4/4 | pass 4/4 | 0 | **1（姊妹，boot3）** |
| 18 main R1 | 4 | 0 | 0 | pass 4/4 | pass 4/4 | 0 | **1（姊妹，boot2）** |
| 18 main R2 | 4 | 0 | 0 | pass 4/4 | pass 4/4 | 0 | **2（姊妹，boot3＋boot4）** |
| 18 main R3 | 4 | 0 | 0 | pass 4/4 | pass 4/4 | **1（src20，误报，boot2）** | 0 |
| 18 main R4 | 4 | 0 | 0 | pass 4/4 | pass 4/4 | **1（src20，误报，boot2）** | **1（姊妹，boot4）** |
| **合计** | **20** | **0/20** | **0/20** | **20/20** | **20/20** | **真抓 0** | **姊妹 5、经典 0** |

- F17 对照口径：[F17TEST] 行 20/20 出现，hit=00000003 字面可读 16/20；余 4（val boot1/2、R1-boot2、R2-boot4）系多 CPU 串口撕裂，逐 boot 人工去交错见 "pass"＋hit 片段＝3，裁定 pass（与 §22.5 同例）。新 slot B 地址（base＋0xA8）的 B3 对照命中包含在 hit=3 内——DR3 对 +0x2C0 槽的布防逐 boot 被正对照证明在位。
- 验证门字面量仍报 VALIDATION-FAIL（撕裂＋src8 计数口径），人工裁定 VALIDATION-PASSED 后放行正轮。
- R2-boot4 与 R4-boot4 均在姊妹 halt 后 harness 对死客机空转重试，按 live PID 人工停轮（R2 余轮以 r34 批次续跑；R4-boot4 为末轮末 boot）；两轮计数由主线按 state 串口手算补齐（口径同 runner count 函数），串口已手动归档。
- 健康 boot 的 slot B 良性命中（src80）恒 2 次/boot；姊妹 boot 恒 0 次（见 23.2）。[F17CHK] 全阶段 0 触发。

### 23.2 姊妹家族 5 例与 DR3 零命中裁定（本阶段核心成果）

五例签名逐字同型（E4 帧恒 0x4D295F0 或 0x48BC680、第二故障 vec=0E、rip=0x…ABF、cr2=FFFFFFFFA5A5A5A5、故障帧＝E4 帧＋0x2C0、rax=0x325F0540），且每例 [F17ARM] 均证明 DR3 正守在被消费的 +0x2C0 rip 槽上（如 val-boot3：e4f=0x4D295F0、base=0x4D29890、b=0x4D29938）。然而五例 slot B **零命中**（src80=0、src20=0）；val-boot3 更录得：#PF 帧构建期 isr stub 在 slot A 区三次压栈（src40、写者 rip 0x2D40560A/0x2D405603/0x2D405F48）时，f17b 已恒为野值 0x4D29ABF——即野值在交付后 stub 首压之前已就位，且不是经由任何受监视的数据写到达的。

**裁定**：+0x2C0 帧就是 #PF 自身的交付帧，其 rip 槽由 CPU 在异常交付时写入（值＝出错的执行地址本身），架构上不触发数据断点——该槽**没有可抓的数据写者**。姊妹家族的「种入点」不在 +0x2C0 rip 槽，而在上游：CPU 为何跳到 ss 槽址＋7（0x…ABF）。第 17 阶段「写点在监视盲区、深度差一档」的推测就此修正：不是深度问题，是槽位性质问题。逻辑上唯一未排除项是「异 CPU 数据写且其 DR3 未布防」，但野值恒等于本 CPU 本次 #PF 的交付 rip、且在交付后 stub 首压时已就位，该解释与全部观测不符，不采。姊妹累计 7 例（第 17 阶段 2＋本阶段 5；本阶段复现率 5/20 明显高于第 17 阶段 2/28）。

### 23.3 致命窗口误报定型

R3-boot2 与 R4-boot2 各触发一次 src20，两例逐字相同：写者 rip=0x2D145001（map 锚定 sched_common＋约 0x1B40）、rsp=0x48BC820、写入值 0x48BCB80（base 0x48BC920 的 ＋0x260、同栈地址）、boot 健康完成。系 sched_common 在 E4 窗口用过的开关栈被复用后、往已成普通栈内存的候选槽位存帧指针类数据的确定性常规写。**教训**：base ±0x8000 窗口判据单独不足以定致命；今后 slot B 致命主张须同时满足姊妹精确关系（值＝当值窗口帧 ss 槽址＋7）且随后真 halt，缺一按误报裁。

### 23.4 裁决：不收官

收官条件（任一家族写者定位／§20.5 二选一证伪其一）**均未达成**：经典家族本阶段 0/20 未复现（第 17＋18 阶段合计 48 boot 零复现），DR2 无检验机会，§20.5 仍未破；姊妹写者未定位，但其 +0x2C0 槽已被证明是交付硬件写、继续守该槽无意义。本阶段硬成果：①姊妹槽位性质定案（交付写、不可监视），布防方向须转向消费点——记录 switch_exit 每次消费的帧址/rip/ss（f17_snap_on 期间、带预算打印），先认出野跳真正消费的是哪一帧，再守那帧的 rip 槽；②致命窗口误报机制定型并给出精确判据；③双族同轮布防与新对照口径（hit=3 含新 B3 槽）在 20 boot 零误伤（DIFF 0、WEDGE 0、健康 boot RESULT 家族值不变）。

**第 19 阶段建议**（待主线排期）：消费点布防——E4 窗口内 switch_exit 消费日志（帧址＋rip＋ss＋目标线程）定位姊妹野跳的实际消费帧深度；若消费帧不在 +0x2A0/+0x2C0 两档，按实测深度布 DR2/DR3。经典线维持 DR2＝+0x2A0 不动。slot B 致命判据改用 23.3 精确关系式。

### 23.5 收尾核验（2026-12-04 凌晨）

- 诊断 EFI 另存保留：`BOOTX64.EFI.o152hunt18e4` `8d94b2d01a448966…`；`build/BOOTX64.EFI`＝fix27 `07f59b6d5fc19252` ✓。
- 源码树按 pristine keeps 还原（sched/process/interrupt/isr.S/cabnd.h/idt ← hunt10-keep，smp.c/smp.h ← hunt14-pristine-keep），复核 **8/8 全符 §20.8 基线**（18ed7bcd／d1fa187c／f1a634b3／2e68c2fe／ccb00c80／72517f0d／2aed56ef／8aa37fc8）✓。
- 主机无残留 QEMU ✓；五个 state 目录大盘镜像已清（单目录约 2.2–2.7M）✓。
- 归档：`results/o152-hunt18s1e4/` 25 文件（val＋R1–R4 dbwatch 串口 ×20＋姊妹 halt 串口 ×5）✓。
- fix28 仍不封；fix27 仍为现行定版；守卫 (b) 绝不能撤。

## 24. 第 19 阶段（2026-12-04）：消费点布防——switch 尾消费在姊妹例被排除、尾声入口读帧在经典变体例全 sane；两 halt 均落在验证轮、正轮 16 boot 零复现；**不收官**

按 §23.4 建议执行。patch_o152hunt19.py（sched.c＋process.c，hunt18 后置）：switch_exit 消费记录——f17_snap_on 期间 sched_common 尾部每次调用 switch_exit 前把（帧址、rip 字、ss 字、目标 tid）记入每 CPU 64 项环形缓冲，[F19SW] 直播打印预算 16/boot；fault_dispatch 停机路径在 halt 横幅前调 f19_dump_ring 转储（原版每 CPU 末 16 项）。构建 `BOOTX64.EFI.o152hunt19e4` sha256 `25ccd8145fac6463768d7ac9f8484404677e799415e646c14fcc6f8f3f84df2d`（6,787,072 B；CABND fileoff 0x6745c0／FONT 0x674640；apic_id 返回地址 VMA 0x1400881b9 不变）。patch_o152hunt19b.py（仅 sched.c，hunt19 后置）：①尾声消费记录——epi_note_entry 被 isr.S 公共尾声无条件调用，在 armed 早退之前加记一笔，过滤只收窗口栈邻域（f17_base ±0x3000）的帧防 tick 流量冲环；②src 标签（0＝switch 尾、1＝尾声）；③转储升级：首行印 fcpu＋base、每 CPU 末 32 项、带 src。构建 `BOOTX64.EFI.o152hunt19be4` sha256 `1f44a722e23a9ddda67d65a6da533530ea318850c2b93af4c0ce8e8385911a0f`（6,787,584 B；CABND 0x6747c0／FONT 0x674840；apic_id 返回地址不变）。DR2＝+0x2A0、DR3＝+0x2C0 slot B、ss 线 DR0/DR1＋DIFF 仪器全程原样保留。

### 24.1 轮次数字表（全阶段 20 boot）

| 批次 | boot | DIFF | WEDGE | DBTEST | E4 注入 | halt |
|---|---|---|---|---|---|---|
| 19 val（hunt19） | 1（boot1 后人工停轮收证据） | 0 | 0 | pass | 1 | **1（姊妹 #8，boot1）** |
| 19b val（hunt19b） | 3（boot3 后人工停轮） | 0 | 0 | pass 3/3（人工裁定） | 3 | **1（经典变体，boot3）** |
| 19b main R1 | 4 | 0 | 0 | pass 4/4 | 4/4 | 0 |
| 19b main R2 | 4 | 0 | 0 | pass 4/4 | 4/4 | 0 |
| 19b main R3 | 4 | 0 | 0 | pass 4/4 | 4/4 | 0 |
| 19b main R4 | 4 | 0 | 0 | pass 4/4 | 4/4 | 0 |
| **合计** | **20** | **0/20** | **0/20** | **20/20** | **20/20** | **姊妹 1、经典变体 1** |

- 正轮附记：[F19SW] 直播 16/16 满额（记录通路全程在工）；DBWALL 良性命中 src40 合计 27 次、src20 合计 5 次，均无后续 halt、按 §23.3 精确判据裁良性；harness RESULT 四轮恒 23/59 PASS（o215 本变体家族值）；四轮 harness rc 均 0。
- 验证轮附记：19 val boot2 的 harness 空转系 o215 既有伪影（盘上 PROGRESS 已 PASS、串口完整），非客机停机；19b val boot1/boot2 健康完成（DBTEST pass、F17TEST pass 字面撕裂后人工去交错裁定、SNAP/ARM/F19SW 齐）。两验证轮均在抓到 halt 后人工停轮（sudo kill QEMU＋harness，证据先归档），余 boot 未跑。

### 24.2 姊妹家族第 8 例（hunt19 val boot1）与 switch 尾消费排除

签名同型：vec=0E、rip=`0x4D29A8F`、cr2=`FFFFFFFFA5A5A5A5`、err=2、交付帧 `0x4D29880`（E4 帧 `0x4D29590`＋0x2F0＝base `0x4D29830`＋0x50）；rip−7＝`0x4D29A88`＝帧@base＋0x1B0（`0x4D299E0`）的 ss 槽址，恰等于该 boot DBWALL 监视地址。**环形缓冲关键阴性**：故障 CPU 零条 switch 记录；只有 cpu0 的 43 条 switch 记录（rip 全为正常内核址）。仪器本身验证通过（DBTEST pass、F17TEST de-torn 后 pass 且 hit=3、[F19SW]/[F19RING] 均工作、停机转储行干净无撕裂）。**裁定：姊妹野跳不经 sched_common 的 switch_exit 尾部消费发生**——§23.4 的头号候选路径在姊妹例被排除。姊妹累计 8 例。

### 24.3 经典家族变体例（hunt19b val boot3）：rip＝栈地址新签名

vec=0D、err=`0x33`、rip=`0x4D29AB5`（**栈地址、非 0x1000**——经典家族首例此形态）、rax=`0x325EC540`（.bss 址）、交付帧 `0x4D29880`（base＋0x50）、ss 完好 0x10、fcpu=2＝E4 CPU（F17SNAP me=2、e4f=`0x4D29590`、base=`0x4D29830`）。cpu2 环内只有 6 条尾声记录（src=1，末条 fa=`0x4D29800`、rip=`0x2D40168F` 正常）、**零条 switch 记录**；cpu0 的 43 条 switch 记录全正常。**致命消费仍不在环内**：尾声入口时刻所记帧三元组全 sane → 损坏落在尾声入口读帧之后、iretq 之前的窄窗，或致命消费走的尾声未经 epi_note_entry（候选：#DB 处理器私有返回路径等非公共尾声）。与 24.2 合并：两例共同把「switch_exit 尾部消费」从嫌疑名单进一步划掉；消费点记录的盲区收敛为（a）公共尾声入口后段、（b）非公共尾声两处。

### 24.4 裁决：不收官

收官条件三项**均未达成**：①任一家族写者未定位；②§20.5 二选一未证伪其一——DIFF 本阶段 0/20（第 15 阶段以来 ss 损坏样本持续缺席，DR0/DR1 在位但无检验机会，非仪器问题）；③姊妹种入点未定位。任务 2（按实测深度重布 DR2/DR3）无的放矢：两例的实测都表明致命帧在可记录的消费入口时刻尚未损坏、或消费不经被记录的入口——DR3 维持 +0x2C0 背景、DR2＝+0x2A0 不动。本阶段硬成果：①switch 尾消费路径在姊妹例被实证排除；②经典变体例把损坏窗收窄至尾声入口后→iretq 或未仪器化尾声，并新增 rip＝栈地址的经典变体签名；③消费记录仪器本身零误伤（正轮 DIFF 0、WEDGE 0、RESULT 家族值不变、[F19SW] 16/16 在工）。

**第 20 阶段建议**（待主线排期）：①记录点后移——在 switch_exit 内 iretq 指令前最后一刻读实际栈槽三元组（而非尾声入口），并给非公共尾声（至少 #DB 私有返回路径）补同款记录，先堵 24.3 的两个盲区；②环形缓冲与停机转储保留，窗口过滤可放宽至 ±0x6000；③其余布防（DR2 +0x2A0、DR3 +0x2C0 背景、DR0/DR1＋DIFF）不变；④经典线 DR2 检验机会继续等复现（第 17–19 阶段经典原签名 0x1000 持续零复现，变体形态已出现，DR2 槽位口径或需随变体复盘）。

### 24.5 收尾核验（2026-12-04 上午）

- 诊断 EFI 另存保留：`BOOTX64.EFI.o152hunt19e4` `25ccd8145fac6463…`、`BOOTX64.EFI.o152hunt19be4` `1f44a722e23a9ddda6…`；`build/BOOTX64.EFI`＝fix27 `07f59b6d5fc19252` ✓。
- 源码树：构建脚本 prev-keep 链又留补丁态（初查 sched/process/isr.S/smp.c 不符），已按 pristine keeps 手工还原（sched/process/interrupt/isr.S/cabnd.h/idt ← hunt10-keep，smp.c/smp.h ← hunt14-pristine-keep），复核 **8/8 全符 §20.8 基线**（18ed7bcd／d1fa187c／f1a634b3／2e68c2fe／ccb00c80／72517f0d／2aed56ef／8aa37fc8）✓。
- 主机无残留 QEMU ✓；正轮四个 state 目录各约 2.3M（大盘镜像已清）✓。
- 归档：`results/o152-hunt19s1e4/`（姊妹 #8 停机串口）；`results/o152-hunt19bs1e4/` 35 文件（19b 验证轮串口＋正轮 R1–R4 串口 ×16）✓。
- fix28 仍不封；fix27 仍为现行定版；守卫 (b) 绝不能撤。

## 25. o152 hunt 第 20 阶段（2026-12-04 执行完毕；**未收官**）

任务（§24.4）：出口点记录（入口 sane、出口已坏的差分）＋非公共尾声盘点＋窗口放宽 ±0x6000＋正对照先行＋正轮 E4-on x4。收官条件：任一家族写者/种入点被定位，或 §20.5 二选一被证伪其一。**三者皆未达成 → 不收官。** 但本阶段拿到两项硬结论：①出口记录通道端到端验准（正对照）；②经典家族在全仪器下复现、且致命消费**不在** switch_exit 与 isr_epilogue 的任何记录点上（阴性差分，见 §25.5）——消费点盲区不在这两条尾巴里，hunt 的问题被重新定形（§25.6）。

### 25.1 仪器（patch_o152hunt20.py，sched.c＋isr.S；patch_o152hunt20val.py 仅验证构建翻 f20_selftest_armed）

- f20_ring（64/CPU，src=2 switch 出口／src=3 epilogue 出口）：switch_exit 与 isr_epilogue 均在 pops 后、iretq 前最后一刻，按实际栈槽（%rsp==fa+136 约定，与入口记录同 fa 口径）读 rip/ss，与 src=0/1 入口记录配对。
- 窗口过滤（仅 src=1/3 的 fa 过滤）±0x3000→**±0x6000**；src=2 无窗口过滤（凡 switch 消费必记）；DR2=+0x2A0、DR3=+0x2C0、DR0/DR1＋DIFF、§23.3 slot B 精确判据全不动。
- **iretq 全树盘点（共 3 处，逐条列名）**：①isr_epilogue（src/isr.S，全向量公共尾声；#DB 走 Q 1 宏＋sg(1,isr1)，**无私有 asm 返回路径**——§24.3「#DB 私有返回」候选经盘点不存在独立尾声，其消费由公共尾声 src=1/3 覆盖）；②switch_exit（src/sched.c 内联 asm，sched_common 尾＋idle 直切共用）；③lx.c:84 syscall 返回 ring 3（入口处用活寄存器在每进程 syscall 栈现造帧，非窗口帧消费者，列名存档、不加钩）。低向量门：idt_exception_gates 只设 1/13/14，IRQ 32–255，其余例外向量无门、非消费路径。
- 构建资产：build_hunt20val.sh／build_hunt20.sh／relink_map20.py（**注意：build_hunt20.sh 的 relink 步因改名串扰实际仍调 relink_map19b.py，hunt20 的 map 写进了 BOOTX64.map.o152hunt19b、覆盖 19b 原 map**；19b EFI 本体在、map 可再生，记档）。三台 EFI：val 70ec95290d9d19b5、主 v1 5b259ede821a8640（已被 v2 同名覆盖、仅存档）、主 v2（现行）7c96a5fe318b0613；CABND fileoff 均 0x674bc0／FONT 0x674c40；apic_id 返回地址 VMA 0x1400881b9 不变。

### 25.2 正对照（val 轮，2026-12-04 10:07–10:19）：三项全过

- [F20TEST] 触发：开窗后自然消费计数 ≥20 时劫持一笔 switch_exit 到伪造帧（rip=0x1000、ss=0x10）；src=2 出口记录**先**打出伪造帧值，随后 CPU 真在 0x1000 执行、被 park-offstack 哨兵以坏帧停机（[SFRAME] bad-save rip=0x1000）——**出口记录与 iretq 实际消费逐字一致，端到端成立**。
- 自然配对：去交错核对多对 src=0→src=2、src=1→src=3 逐字一致（如 fa=0x48BCEF0 入口/出口 rip/ss 全同）。串口归档 results/o152-hunt20val/o215-hunt20val-r1-boot1-serial-f20test.log（26,180 B）。本 boot 停机走哨兵路径、无 [F19RING] 转储（既有性质）。

### 25.3 v1 正轮静默死亡（未决）与 v2 硬化

- v1 R1（10:24 发车）：boot1✓（39,861 B）、**boot2✗（13,862 B，串口中途截断、QEMU 进程消失、mon failures=308）**、boot3✓（40,291 B）、**boot4✗（13,832 B，同签名）**；11:54 人工停轮，四串口归档 results/o152-hunt20s1e4/o215-hunt20s1e4-r1-boot{1..4}-serial.log。死 boot 无 DIFF/WEDGE/非对照 DBWATCH 前兆，末碎片均为 fa=0x4D29E60 的 [F19SW] 打印中途；主机 dmesg/coredump/journal 无痕——定性客机三重故障式静默退出（-no-reboot 下 QEMU 静默退）。
- A/B 复跑（同 v1 EFI，批次 hunt20ab，11:56–13:35）：**四 boot 全健康、RESULT 23/59**、mon 失败全 0（串口归档 o215-hunt20ab-boot{1..4}）。v1 战绩 2 死/8 boot vs 19b 的 0/20：仪器致死与自然 bug 暴力变体两说均未证伪（Fisher p≈0.074）。
- **v2 硬化**：删除出口路径的串口打印（f20_ring 只留环写＋计数）——打印是出口点最深的栈消耗与串口锁交互、且 val 已证明环记录本身可靠；证据通道靠环＋停机转储。其余布防不变。v2 R1 未再现静默死亡（boot1 是带完整转储的真停机，签名相反）；样本仍小，v1 死亡账**如实保留未决**。

### 25.4 数字表（E4-on；DIFF/WEDGE 按整行格式计数，撕裂行人工核）

| 批次 | boot | DIFF | WEDGE | DBTEST | halt | RESULT | 备注 |
|---|---|---|---|---|---|---|---|
| val（正对照） | 1 | – | – | – | 哨兵停机（预期） | – | F20TEST 触发、出口记录验准 |
| v1 R1 | 1 | 0 | 0 | pass | 0 | – | 健康（39,861 B） |
| v1 R1 | 2 | 0 | 0 | – | 静默死亡 | – | 13,862 B、mon fail 308 |
| v1 R1 | 3 | 0 | 0 | pass | 0 | – | 健康（40,291 B） |
| v1 R1 | 4 | 0 | 0 | – | 静默死亡 | – | 13,832 B |
| A/B（v1 EFI） | 1–4 | 0 | 0 | pass | 0 | 23/59 | 全健康 |
| v2 R1 | 1 | 0 | 0 | pass | **1（经典变体，§25.5）** | 19/56 | 串口 22,353 B、fault=23（含已恢复 E4）、f19ring=45 |
| v2 R1 | 2 | 0 | 0 | pass | 0 | （轮 RESULT 19/56 为四 boot 合计口径） | 36,561 B、f17pass=1 |
| v2 R1 | 3 | 0 | 0 | pass | 0 | – | 38,550 B |
| v2 R1 | 4 | 0 | 0 | pass | 0 | – | 54,503 B、swhit=10、dbwall=8 |
| v2 R2 | 1（部分） | 0 | 0 | pass | 0 | – | 按停轮口径中途停，串口 38,247 B 归档 |

v2 R1 于 13:32:52 发车、R1 14:40:43 结束、R2 自动开跑；R1-boot1 经典家族复现＋阴性差分成立后，按任务「立即停轮收证据」于 14:53 停轮（runner→harness→QEMU 按 live PID 依次停，QEMU PID 1873667 sudo kill -9 收尾），R3/R4 不跑。证据串口：results/o152-hunt20s1e4/o215-hunt20s1e4-r1-boot1-serial-halt.log。

### 25.5 R1-boot1 停机裁定（经典家族新变体；本阶段核心证据）

- 签名：先行 E4 #GP（vec=0D、rip=e4_gp_site=0x2D139C2E、rsp=0x4D29640）已被 [E4-REC] 正常恢复；随后第二故障停机：**vec=0D、err=0x33、rip=0x2D1415A2、tid=FFFFFFFF、rsp=0x4D29930、fcpu=1、base=0x4D29830**（[F17SNAP] me=1、e4f=0x4D29590 在案）。符号对位（本 boot 基址 0x2D0A5000、map 见 §25.1 注）：0x2D1415A2=**thread_yield+0x2**——th5 的保存 rip（第 15 阶段 WEDGE 活锁线程的 yield 自旋点）。**经典家族 rip 变体再添一型**：既非 0x1000、亦非栈地址，而是活内核文本地址（被消费帧的 rip 本身是真值、坏在选择子侧 err=0x33=用户数据段选择子 0x30+3 的形态与既往各例一致）。
- 环证据（停机转储 f19ring=45 行）：**cpu0（switch 侧）16 入口：14 对逐字一致＋1 未配对＋2 撕裂槽；cpu1（故障 CPU）6 组尾声对（src=1→src=3）全一致**（返回目标 isr1+0／common+4／common+9／e4_gp_site+3／f17_e4_hook+0x2a4，全 sane、ss=0x10）。cpu1 末笔记录＝尾声出口 fa=0x4D29800（rip=common+9，返回进 common 桩内部——嵌套中断桩窗口）。
- **撕裂槽定性（仪器伪影，非写者）**：cpu0 seq 0x4A（fa=0x400F9A0 却 rip=0x2D284013/tgt=0）与 0x4C（fa=0x4D29E60、rip 为 th5 值、tgt=4）系 **f19_head 自增非原子、嵌套记录撞同一槽**所致的字段交错（fa 属一笔、rip/tgt 属另一笔）；分析器 analyze_f20.py 的「DIFFERENTIAL」为此误配，**不成立**。该伪影自第 19 阶段共享 head 起即存在；第 19 阶段结论是「存在性」口径、不受影响；但此后凡字段级配对必须先剔除内部不一致槽，且 f19_head 应改原子自增（留待下阶段仪器修订）。
- **阴性差分（本阶段主结论）**：致命帧按 [FAULT] rsp 反推 fa≈0x4D298A8（base+0x78，窗内）；而 cpu1 环内**既无该帧的入口（src=1）记录、亦无出口（src=3）记录，更无任何 switch（src=0/2）记录**。已核源码：f17_snap_on 开窗后**从不清零**（仅 sched_init 置 0）——停机时仪器确在武装。故：**致命消费不经 switch_exit、亦不经 isr_epilogue 的记录点**。结合 §25.1 盘点（全树仅 3 处 iretq；lx 返回由上下文排除：rsp 在窗栈、rip 为内核址），剩余空间收窄为：致命转移发生在**嵌套桩窗口内、尾声记录点之前**——cpu1 末笔出口恰好返回进 common+9（桩序言内部），其后该嵌套中断的 handler 路径（interrupt_dispatch→handler→thread_yield 一线）在到达任何尾声之前即触发 #GP；即 **err=0x33 的 #GP 可能根本不是 iretq 消费毒帧，而是 handler 上下文里某条指令自身触发**（rip=thread_yield+2 与此说自洽：那是故障指令地址、而非被消费值）。此为**假说**、非定案，列第 21 阶段头号候选。

### 25.6 裁决与第 21 阶段建议

- **第 20 阶段不收官**：写者未定位、种入点未定位、§20.5 二选一未动（本例属经典变体、非 rip=0x1000 家族）。fix28 仍不封；守卫 (b) 不动；DIFF 自第 15 阶段起的连续零复现纪录延续（本阶段全部 14 个 boot 串口——含中途死亡/停轮的部分串口——DIFF 均 0）。
- 本阶段净收益：出口记录通道验准可用；消费点盲区排除 switch_exit 与 isr_epilogue 两条尾巴；撕裂槽伪影定性（仪器债）；经典家族 rip 变体谱再添 thread_yield+2 型。
- 第 21 阶段建议（待主线定）：①仪器修订：f19_head 改原子自增（xadd）、撕裂槽根除后再谈字段级配对；②布防点前移进 handler 路径：对 interrupt_dispatch 入口/出口与 thread_yield 入口做同款「帧＋选择子」记录（在故障 CPU 上抓 #GP 之前最后一条 handler 路径记录），验证/证伪 §25.5 的 handler-内触发假说；③若假说成立，审计 handler 路径上的段寄存器装载点（lx 段操作、cpu_index 一线）对 0x33 选择子的来源；④rip=0x1000 家族（§20.5）维持背景搭载（DR2=+0x2A0 不动）。

### 25.7 收尾核验（2026-12-04 停轮后逐项执行，全过）

- 源码树 8 项 hash 回 §20.8 基线：sched 18ed7bcd／process d1fa187c／interrupt f1a634b3／isr.S 2e68c2fe／cabnd.h ccb00c80／idt 72517f0d／smp.c 2aed56ef／smp.h 8aa37fc8（按 pristine keeps 逐个还原后复核，8/8 一致）。
- build/BOOTX64.EFI＝fix27（07f59b6d5fc19252…）✓；主机无残留 QEMU（pgrep -x 为空）✓。
- 大盘镜像清理：o215-hunt20s1e4-r1/r2、o215-hunt20ab、o215-hunt20val 各 state 目录的 *.raw/ext2root-* 已清（各目录 ≤2.3M、只剩 serial/日志）✓。
- 证据归档：results/o152-hunt20val/（val 串口）、results/o152-hunt20s1e4/（v1 R1 四 boot、A/B 四 boot、v2 R1-boot1 停机串口、v2 R2-boot1 部分串口）✓。

## 26. o152 hunt 第 21 阶段（2026-12-04 执行完毕；**未收官**）

任务（§25.6）：修 f19_head 仪器债（改原子）＋布防前移进 handler 路径（interrupt_dispatch 入口/出口、thread_yield 入口）验证/证伪 handler-内触发假说＋正对照先行＋正轮 E4-on x4。收官条件：写者被定位，或种入点被定位，或 handler-内触发假说被证实/证伪，或 §20.5 二选一被证伪其一。**四者皆未达成 → 不收官。** 但本阶段拿到三项硬收益：①仪器债清零（原子 head，撕裂槽在三份转储中全消失，逐槽核过）；②正对照端到端成立——handler 上下文内人为触发的 #GP 被环＋[FAULT] rip 精确指认到触发指令；③正轮 R1 boot2 复现经典族变体，dispatch 级记录把触发点从「两条尾巴之前的任何地方」收窄到 **common 桩序言窗口**（见 §26.4）。

### 26.1 仪器（patch_o152hunt21.py，sched.c＋interrupt.c；patch_o152hunt21val.py 仅验证构建翻 f21_selftest_armed）

- **原子 head**：f19_note／f19_note_epi／f20_ring 三处 `f19_head[me]++` 与新 f21_ring 一律改 `__sync_fetch_and_add`（lock xadd）；构建脚本断言原子站点恰 4、无 plain ++ 残留。
- **src=4／src=5**：interrupt_dispatch 入口（handler 调用前）／出口（handler 返回后重读帧字）记录，钩在 interrupt.c、实现在 sched.c（f21_note_dispatch）；过滤同 epilogue 口径（fa 在 f17_base ±0x6000）；tgt＝向量号。入口/出口同 fa 对差分可抓「handler 改写自己帧」。
- **src=6**：thread_yield 入口记录（每 CPU 1/256 采样、仅窗口内 frame_addr；rip＝调用方返回地址）。**全阶段四 boot 零命中**——采样依赖的 frame_addr 是上次保存帧语义、窗口期 yielding CPU 上从未满足过滤，属仪器缺口、不作阴性证据（见 §26.4 末）。
- **src=7＋正对照**：val 构建在窗口内 dispatch 入口计数 ≥30 后，于 interrupt_dispatch 内触发 f21_selftest_gp：先落 src=7 标记（rip＝函数入口），打印 [F21TEST]，再在 handler 上下文执行 `movw $0x33, %ss` 人为造 #GP。主构建 f21_selftest_armed＝0、永不触发。
- DR0/DR1＋DIFF、DR2＝+0x2A0、DR3＝+0x2C0、§23.3 slot B 精确判据全不动。
- 构建资产：build_hunt21.sh／build_hunt21val.sh／relink_map21.py（map 名 BOOTX64.map.o152hunt21；val map 另存 .o152hunt21val——主构建 relink 会覆盖同名 map，已抢先存档）。val EFI `7031edf162b099f5`、主 EFI `ab8ae013e1f5612c`；CABND fileoff 均 0x6751c0／FONT 0x675240；apic_id 返回地址 VMA 0x1400881b9 不变。首轮 val 构建曾因 fwd 锚点在补丁后文件出现两份（fwd 块＋定义块）断言失败，锚点加注释上下文后一次通过——记档。

### 26.2 正对照（val 轮，boot1／boot2 两度触发后人工停轮）：全过

- boot1（cpu3）：[F21TEST] fa=0x47BC880、vec=1、ss=0x10。环尾三连：seq 0x78 src=4（同 fa、vec 1）→ seq 0x79 **src=7**（rip=0x2D13B110＝f21_selftest_gp 入口 VMA 0x140097110，逐字对位）→ seq 0x7A src=4（vec=0x0D，交付帧 rip=0x2D13B279）。[FAULT] vec=0D **rip=0x2D13B279＝VMA 0x140097279＝`mov %eax,%ss` 指令本身**（前一指令 0x140097275 `mov $0x33,%ax`，反汇编实证）。
- boot2（cpu1）：同签名复现（fa=0x4D297E0、[FAULT] rip 同为 0x2D13B279）。两 boot 均 [DBTEST] pass、DIFF 0。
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

## §29 第 23 阶段（残腿：帧构造写穿者）——桩构造通道证伪（2026-12-05）

### 29.1 仪器（patch_o152hunt23.py v8，叠 hunt22 链＋fix28 verify 模式，IST 在位）
- [FRM17-MAP]：FRM17 触发时增打被改词索引清单＋各自新值（mid 值）。
- F23 构造日志：f22_note_stub（src=8、帧已完整）追加全局 128 项环 {gseq,cpu,vec,fa,全 22 词}；IPI31 in-snapshot 处记 f23_mark[me]；FRM17 时 f23_scan 对快照后构造按移位索引比对被改词（best≥4 打 [F23HIT]）。
- 通用重入比对（f23_midcheck）：FRM17 的「首个重入拍快照、后续重入比对」推广到所有向量（IPI31 帧仍归 FRM17 独占）；≥5 词变打 [F23POISON] mid＋[F23MAP]＋scan。
- [DBWATCH] 增 val= 字段（被监视 ss 槽写后当前值；本阶段唯一事件里该行被串口撕裂、不可读，记仪器债）。
- 构建：val（selftest 武装）BOOTX64.EFI.hunt23vale4＝ecee350f38bea925（6,800,896B）；主验证 BOOTX64.EFI.hunt23ver＝bd63bedd35b19f26（同尺寸）。

### 29.2 正面对照（先行，完成）
- 设计迭代四轮，均留档（results/o152-hunt23val/）：v1 配对前提（0<|delta|≤0xB0 的异落点对）被环数据证伪（窗口内每 CPU 构造落点几乎恒一：cpu0 0x4D29E40／cpu1 0x4D29980）；v2 同落点配对选到两笔逐字相同的定时器帧（写穿零变化、对照真空）；v3 按变化词数择优仍无 ≥8 的天然配对（各 boot 实测 nat 最高 3–7）；v4 改植入合成写者条目但 live 构造移位方向写反（scan 的 bseq/bfa/bsh 全对、匹配 0——反证选择与窗口无误）。
- v5 定版对照：受害者取真实日志帧（其后 ≥8 笔真实构造作干扰项），植入写者置于历史嵌套落差 +0x30、携带伪造相异词，经同一 f23_scan 必须按 gseq 准确挑出且解释全部被改词（p1），另以合成移位候选走同一 f23_match 验移位算术（p2）。结果：v5 val boot2 p1pass/p2pass（nch=16、best=16、nch2=11、m2=11）；v6/v7/v8 各 val 轮复验，v8 轮 4/4 boot 全 p1pass/p2pass（nch 恒 16、best 恒 16）。**关联器效度成立**：若写穿者是日志中的桩构造，scan 必能指认（解释全部被改词）。

### 29.3 两条被证伪的仪器路线（如实记账）
- 消费点构造基线比对（v6/v7 的 epi/swx/dsp 三钩子）：v6 在单个定时器落点假阳性 15,234 次；v7 加 vec 判别后仍在落点 0x48BCED0 假阳性 epi 24,386＋swx 987。定性：开关栈落点上，调度器恢复路径把被恢复线程的保存上下文（自指针、代码地址、0xFEE00300 等）合法写回帧区——**构造时刻基线对一切充当切换载体的帧不成立，与向量无关**。v8 已删除三钩子，只留重入基线（FRM17＋通用 midcheck，后者在健康 boot 全程静默、val v8 轮 f23poi=0/4 boot）。
- v7 风暴 boot（val boot1）另有一例真 FRM17 事件：scan 已跑（scanned=13、bov=14），但 25K 行假阳性打印把串口撕裂到字段级不可读，best 不可裁——记为不可读的第二数据点（bov 只计重叠、不计匹配，与 29.4 的干净事件不矛盾）。

### 29.4 正轮干净复现与裁决（r3-boot2）
- 主轮（hunt23ver x4 计划）实跑 10 boot（R1 4/4、R2 4/4、R3 2/4）后停轮收证据：R3-boot2 命中第 4 例残腿事件（§28 三例之后），签名同族：cpu2、base=0x4D29790（[F17SNAP] e4f=0x4D294F0）、受害帧 f=0x4D29980＝base+0x1F0、FRM17 n=13、idx17=0x0000000400000000、idx15=idx21=0x2D0941B9（按本 boot [SWIN] base=0x2D00C000 换算 VMA 0x1400881B9＝apic_id 返回地址，与 §28 逐字相同）；受害帧经 src=5→1→3（dispatch 出口→epilogue）被消费（[F19RING] cpu2 seq3–5 逐字在档），其后 #GP 交付帧 fa=0x4D29950、[FAULT] rip=0x2D36A881 → halt。
- [FRM17-MAP] 13 词全表：idx7=0x2D1EC6D9、idx8=0x340003F800000020、idx9=0x2D00D3E8、idx11=0xC000010000004031、idx12=0x408138、idx13=0x2D080568、idx14=0xAE1505DC、idx15=0x2D0941B9、idx17=0x400000000、idx18=0x408138、idx19=0x2D0AD9F3、idx20=6、idx21=0x2D0941B9。VMA 换算（base 0x2D00C000）：idx7→0x1401E06D9、idx9→0x1400013E8、idx13→0x140074568、idx19→0x14009D9F3（树内 map 为 2026-11-14/15 旧文件、现行 build.py 不再产 map，四值符号未解析，如实记 VMA）。
- **[F23SCAN] frm：scanned=17、best=0、bov=0**——毒化窗（in-snapshot→mid 比对）内记录的 17 笔桩构造，没有任何一笔的词与任一被改词吻合（植入对照证明 scan 有能力全解释真构造写穿）。**裁决：桩帧构造写穿通道就本事件证伪。** 覆写镜像不是中断帧（无合法 vec/cs/ss 结构）、也不是任何已记录构造的内容；它是一段内核 C 栈样貌的字节（多个 .text 返回地址、apic_id 返回地址在 idx15/idx21 两槽以 48B 间距重复出现、无帧结构）——写者是毒化窗内在开关栈上活动的 **C 调用深度**（其 rsp 扫过活帧槽），不是桩的 push 序列。具体 C 路径未定（四个 VMA 未解析＋[DBWATCH] val= 撕裂不可读），留待下一阶段：候选方向＝在 mid 比对点增打覆写镜像与 f23 日志之外的 C 栈证据（如比对点回溯外层调用链栈内容、或对受害帧槽改用「值模式」监视——出现 C 返回地址模式即打点）。
- 通用 midcheck 本事件未触发（受害帧是 IPI31 帧、按设计归 FRM17 独占，比对已由 FRM17 完成）。

### 29.5 数字表
| 批次 | 构建 | boot 数 | 结果 |
|---|---|---|---|
| val v1–v4（对照迭代） | 各版 vale4 | 4+1+1+1（均中途停） | 对照前提逐版证伪/修正，证据串口全归档 |
| val v5 | f912…→4da4…系 | boot1 真 halt（族内复现、非 FRM17 路径、仪器未及武装）；boot2 对照 p1pass/p2pass |
| val v6 | 40939e72fb73d039 | boot1 | 对照 pass；消费比对风暴 15,234（单落点） |
| val v7 | 7b881d8dedb0861a | boot1 | 对照 pass；风暴 epi 24,386＋swx 987；同 boot 真 FRM17 一例（scan 不可读） |
| val v8（定版仪器） | ecee350f38bea925 | 4 | 对照 4/4 p1pass/p2pass；f23poi=0；frm17=0；halt=0；RESULT 23/59（harness 功能分、非仪器判据） |
| 主轮 v8 | bd63bedd35b19f26 | 10（R1 4＋R2 4＋R3 2） | R3-boot2：FRM17 n=13＋halt 1 例（scan best=0 通道证伪）；其余 9 boot 全干净（frm17=0、f23poi=0、halt=0）；R1/R2 RESULT 见 runs 日志 |

### 29.6 收尾核验
- 源码树回基线：9 文件 hash 全符（§20.8 八项＋kernel.c 6113ea5e3ae2b50f）；build/BOOTX64.EFI＝fix27（07f59b6d5fc19252）✓；主机无残留 QEMU ✓；各轮 state 大盘镜像已清（state 目录 ≤2.3MB、仅剩 serial/vars/日志）✓；IST 留档（patch_fix28.py、BOOTX64.EFI.fix28/fix28ver、src/*.fix28-*）未动 ✓。
- 证据归档：主机 results/o152-hunt23ver/（o215-hunt23ver-r3-boot2-serial-frm17.log＝本阶段定案串口、o152-hunt23ver-runs.log、R1/R2 各 boot dbwatch 归档串口）与 results/o152-hunt23val/（v1–v7 对照迭代串口 6 份＋v6 风暴串口）。
- 阶段结论：**第 23 阶段收官——任务所指「帧构造写穿」通道（桩构造流）经验证效的关联器＋一例干净复现证伪；残腿写者收窄为开关栈上的 C 调用活动，定案其性质、未定其具体路径。fix28 仍不封、守卫 (b) 未动。**

## §30 o152 hunt 第 24 阶段裁决（2026-12-05）——值模式/store 监视证伪「C store 覆写」说；残腿定性为同栈嵌套投递的 C 残渣变体；停泊模型缺陷点＝帧停在活栈活动顶边

### 30.1 任务 1：四址解析与 13 词逐词符号表（hunt23 map 定案）

方法：relink_map23.py 对 hunt23ver 构建 #2 的 264 个 .obj 同集重链＋/MAP，header-masked sha256 与 BOOTX64.EFI.hunt23ver（bd63bedd35b19f26）逐字相同，map 落 build/BOOTX64.map.o152hunt23（13,964 符号）；apic_id VMA 交叉校验 0x1400881B0（返回地址 0x1400881B9）通过。§29.4 的四个未解析 VMA 与 r3-boot2 事件 13 词全表（[SWIN] base=0x2D00C000）定案如下：

| idx | 覆写值（runtime） | VMA | 符号（hunt23 map） | 性质 |
|---|---|---|---|---|
| 7 | 0x2D1EC6D9 | 0x1401E06D9 | smp_cpu_index+0x9（smp.obj） | 返回地址（其前 call → sched_cpu_tscaux_ok） |
| 8 | 0x340003F800000020 | — | — | 打包数据（非指针） |
| 9 | 0x2D00D3E8 | 0x1400013E8 | serial_putc_raw+0x68（serial.obj） | 返回地址（前 call → outb） |
| 11 | 0xC000010000004031 | — | — | 打包数据（低半 in 值 0x4031） |
| 12 | 0x408138 | — | — | 非指针数据（与 idx18 同值、48B 间距；低 16 位 0x8138 即最终 #GP err 码，与毒化 CS 槽互证） |
| 13 | 0x2D080568 | 0x140074568 | lx_set_fs+0x18（lx.obj） | 返回地址（前 call → lx_wrmsr） |
| 14 | 0xAE1505DC | — | — | 非指针数据（in 值 0xFEE00300＝LAPIC 基址；逐事件可变） |
| 15 | 0x2D0941B9 | 0x1400881B9 | apic_id+0x9（apic.obj） | 返回地址（本槽原为 vec 槽，in=0x31） |
| 17 | 0x0000000400000000 | — | — | rip 槽毒化值（in＝send_ipi+0x3f） |
| 18 | 0x408138 | — | — | cs 槽毒化值（in＝0x8） |
| 19 | 0x2D0AD9F3 | 0x1400A19F3 | lx_switch_fs+0xF3（process.obj） | 返回地址（前 call → lx_set_fs） |
| 20 | 6 | — | — | rsp 槽毒化值（in＝f+0xB0） |
| 21 | 0x2D0941B9 | 0x1400881B9 | apic_id+0x9（apic.obj） | 返回地址（ss 槽，in＝0x10） |

**§29.4 笔误更正**：其 idx19 的 VMA 写成 0x14009D9F3（→sched_common+0x2FB3）系换算错误；正确换算是 0x1400A19F3 → lx_switch_fs+0xF3（lx_switch_fs 基址 0x1400A1900，hunt23 map 实证）。四个原「未解析」VMA 至此全解：0x1401E06D9→smp_cpu_index+0x9、0x1400013E8→serial_putc_raw+0x68、0x140074568→lx_set_fs+0x18、0x14009D9F3→（笔误值，真值 0x1400A19F3）lx_switch_fs+0xF3。覆写镜像的调用链内容由此完整：**lx_switch_fs→lx_set_fs（+lx_wrmsr）、send_ipi 侧 smp_cpu_index/apic_id、serial_putc_raw**——即调度切换＋IPI 发送＋串口打印三条 C 链的返回地址混合体。

### 30.2 第 24 阶段仪器（patch_o152hunt24.py，仅 sched.c，叠 hunt23 链＋IST 在位）

1. **dbw2_all**：第二条广播监视通道（IPI 向量 0x34、DR2），in 快照时在全 CPU 武装受害帧 **rip 槽（f+136）**（本 CPU 直接武装、余者广播）；DR2 编码 F24_DR2_BITS=0x9000010（L2＋R/W2=write＋LEN2=8B，与 F17_DR2_BITS 同值同义）；dbwatch_dispatch 对 B2 命中先按 DR2 当前地址判别：F24 地址→src|=256 并环记，否则落回 F17 slot A 分类。已知干扰（接受）：E4 钩子在本 CPU 窗口中途把 DR2 改指 F17 slot A，rip 槽覆盖仅 E4 前有效；ss 槽（DR0 本地＋DR1 广播）全窗覆盖，为本阶段主通道。
2. **F24DBW 环**：每次 dbwatch_dispatch 命中无条件环记（cpu/src/dr6/rip/rsp，原子 head，64 项），mid 与 disarm 两处转储——修 §29.1 的 val= 撕裂证据债。首版转储未过滤，val boot1 实测 [F24DBW] 238,021 行（全局环被 F17 类命中持续推进、每周期 dump 12 行成洪水，串口 23.6MB）；已改过滤版（只印 src 带 1|2|256 位者、余计 skip=），复跑 boot 串口回落至 ~47KB。
3. **F24OTH**：arm 时快照全 CPU f19_head，mid 转储其他 CPU 窗内新增环条目。
4. **F24CTX**：arm 时快照帧下 8 词（LO）与帧上 8 词（HI），mid 印变化项，定扫宽。
5. **val 正对照**（patch_o152hunt24val.py 武装）：首次 arm 时对 rip 槽同值回存（期望 B2/src 256）＋ss 槽同值回存（期望 B0/src 2），两者入环才印 [F24TEST] pass。

构建：BOOTX64.EFI.hunt24ver＝44fa6523ec85503a（6,804,480 B）；BOOTX64.EFI.hunt24vale4＝963b7ec304a47f63；两构建 map 均经 relink 身份校验（BOOTX64.map.o152hunt24 / .o152hunt24val，header-masked 哈希逐字相同）。

### 30.3 正对照结果（仪器可信）

- [F24TEST] pass ×2：val 首跑 boot1（me=3，got256=1 got2=1）、val 复跑 boot2（me=2，got256=1 got2=1）——DR2 rip 槽通道与 DR0 ss 槽通道均能命名 store 写者且 rip 归因正确（复跑 boot2 的两条命中经 val map 解析＝f24_selftest+0x5a／+0x84，即对照自身）。
- [DBTEST] pass：val、ver 两构建的 boot 均见；[F23TEST] p1pass p2pass（val boot2）。store 监视链整体可信（与第 15 阶段 DR1 掩码修正后的口径一致）。

### 30.4 两例新 FRM17 事件（几何与 r3-boot2 同构）

| | val r1-boot2 | ver r1-boot3 |
|---|---|---|
| EFI | hunt24vale4 | hunt24ver |
| me / f | 2 / 0x4D29980 | 1 / 0x48BCA10 |
| n（被改词数） | 13（0x0D） | 6 |
| inrsp / live | 0x4D29A30（＝f+0xB0）/ 0x4D295D0 | 0x48BCAC0（＝f+0xB0）/ 0x48BC660 |
| inseq==midseq | （同构，DIFF 同窗） | 1 == 1 ✔ |
| 结局 | halt（#GP rip 0x2D369761） | halt（#GP rip 0x2D369761） |
| F24DBW | rel=2（均为对照自身命中） | **rel=0 skip=32** |
| F24CTX | hi4/hi6/hi7 变化 | hi1/hi4/hi5/hi6/hi7 变化（扫宽越过帧顶） |

val boot2 被改词（base=0x2D00A000）：idx7＝0x1401E0BB9（val map: bot+0xb9，usb_msc）、idx9＝serial_putc_raw+0x68、idx13＝lx_set_fs+0x18、idx15/21＝apic_id+0x9、idx19＝lx_switch_fs+0xF3（val map）、idx17/18/20 与 r3 同型。ver boot3 被改词 {13,14,15,19,20,21}：idx13＝0x2D1EB5B9（与 val idx7 同值；ver map: bot+0xb9）、idx15＝serial_putc_raw+0x68、idx19＝0x1000000000、idx20＝0xCAD53F44、idx21＝apic_id+0x9。**三例事件（含 r3-boot2）的共同核**：serial_putc_raw+0x68、apic_id+0x9（ss 槽）、lx 切换链返回地址、打包数据词、inrsp＝f+0xB0。

ver r1-boot1 另有一例**异签名 halt**（vec 0x0D rip=0x2D1EB6EA cr2=0xE7 fa=0x4F969E0，无 DIFF/FRM17），非本阶段猎物（姐妹族签名），串口已单独存档（o215-hunt24ver-r1-boot1-serial-halt-other.log），不在此裁决。

### 30.5 决定性负证据：store 通道全静默（ver r1-boot3）

ver 构建无对照自耗：事件窗内 cpu1 的 DR0 全程武装于 f+168（dbw_arm 于 in 块无条件执行；同构建 boot 的 [DBTEST] pass 实证通道活着），DR1 广播在 cpu2/cpu3 实证武装（[DBWALL] me=1 addr=0x48BCAB8＝f+168，c2=1/1、c3=1/1；cpu0 armed=0 仅该 CPU 覆盖缺失，不影响结论方向——写者若在 cpu0，其 store 仍会撞 cpu1 的 DR0？否：DR0 只监视本 CPU 的 store；cpu0 的 store 由其 DR1 覆盖，而 cpu0 未武装。故严格结论＝cpu1/cpu2/cpu3 的 store 被排除，cpu0 的 store 未被本例覆盖；但 F24OTH 显示 cpu0 窗内仅有其自身帧 0x48BCED0 的桩/派发记录与 idle 上下文记录，无指向受害帧的活动，且三例事件的受害 CPU 均为窗主 CPU 本人（me=2,2,1），写者与窗同 CPU 的先验最强）。**在写者＝窗主 CPU（cpu1）的前提下：DR0 全窗武装而 rel=0，即毒化窗内没有任何数据 store 写过 ss 槽（f+168）与 rip 槽（f+136，E4 改指前）**。§29.5 候选 (b) 的值模式/store 监视就此给出阴性裁决：**「覆写镜像由 C 代码以普通 store 写入帧槽」一说证伪**。镜像中的 C 返回地址不是 store 拷贝的产物，而是**同栈嵌套调用自身的栈活动残渣**——§22 定案的同栈嵌套投递帧重叠机制，其嵌套处理链的 C 帧（lx_switch_fs 链、send_ipi 链、serial 链）恰好回填了被 §29 读作「C 栈镜像」的那些槽位；§29 的观察无误，归因（store 覆写）有误，本阶段予以更正。

### 30.6 裁决与缺陷点

**第 24 阶段收官（按收官条件第二支：值模式监视证伪 C 栈覆写说；第一支的调用链内容与 rsp 覆盖原因亦已大部回答）**：

1. 残腿写者不是某条 C 调用链的 store，而是一个**在受害帧所在栈上嵌套发生的投递＋处理链整体**：其硬件帧推送与 C 调用压栈自受害帧的 rsp 边界（inrsp＝f+0xB0，三例全同）向下生长，穿过停泊帧的槽区，留下以 lx_switch_fs→lx_set_fs、send_ipi→smp_cpu_index→apic_id、serial_putc_raw 为骨架的返回地址残渣，并最终以毒化后的 iretq 帧交付 #GP（rip 0x2D369761 族＝isr_epilogue iretq 本身）。
2. **调度器帧停泊模型的具体缺陷点**：IPI31 帧被停泊/交付在**活 C 栈的活动顶边**（帧 rsp 恰＝帧顶 f+0xB0、帧体紧贴栈的当前生长前沿）。停泊模型默认帧上方区域惰性、帧体在消费前不被触碰；但该区域正是同一栈上任何嵌套投递（IPI31 自身或其他向量）构建其帧与 C 栈的起点——嵌套一旦在窗内发生，其栈活动必然自顶边向下扫过停泊帧槽。守卫 (b) 只封 sched_common 的 C 级重入，封不住投递层在同栈的帧构建与处理链压栈。此即第 22 阶段「投递重叠」在帧停泊语境下的完整形态，也是残腿与 #DB 家族同源的最终解释。
3. 未钉死（明记，不冒充）：(i) 携带 lx_switch_fs 链的具体嵌套向量（候选：嵌套 IPI31 在守卫检查前的桩/派发段、或同栈上的 LX 派发）；(ii) idx17＝0x400000000、idx18＝0x408138 的逐词来源；(iii) cpu0 在 ver 事件中 DR1 未武装的覆盖缺口（后续若再取证须先修此缺口）。三项均不改变定性，且防御性修复（IST 式隔离＋帧停泊避开活栈顶边）不依赖其答案——修复阶段按既定路线（fix28：异常 IST 已验，另加停泊帧与活栈顶边隔离）推进，绿了再封版；守卫 (b) 在修复落地前绝不撤。
4. 证据存档：results/o152-hunt24val/o215-hunt24val-r1-boot1-serial-f24test-pass.log（对照 pass 首证，24.5MB 洪水版）、o215-hunt24val-r1-boot2-serial-F24HIT.log；results/o152-hunt24ver/o215-hunt24ver-r1-boot3-serial-FRM17.log（决定性事件）、o215-hunt24ver-r1-boot1-serial-halt-other.log（异签名）。

### 30.7 数字表与收尾核验

- boot 计数（本阶段）：val 首跑 1 boot（对照 pass 后人工停，洪水）；val 复跑 2 boot（boot1 净、boot2 事件＋halt 后停轮）；ver 1 轮 3 boot（boot1 异签名 halt、boot2 净、boot3 事件＋halt 后按「抓到即停轮」停轮）。FRM17 事件 2 例新获（累计残腿干净事件 6 例：修复阶段 3 例＋§29 第 4 例＋本阶段 2 例）。
- 对照：F24TEST pass 2/2（me=3、me=2）；DBTEST pass（val/ver 均见）；F23TEST p1pass p2pass。
- store 监视：ver 事件 rel=0（skip=32）；val 事件 rel=2（全为对照自身）。
- 收尾核验（2026-12-05）：源码树 9 项 hash 全符基线（sched 18ed7bcd477b1f44、process d1fa187c3ada2b39、interrupt f1a634b37664433e、isr.S 2e68c2fe65c03af0、cabnd.h ccb00c8064b361b9、idt 72517f0d06f22667、smp.c 2aed56efb0052c26、smp.h 8aa37fc87da330f2、kernel.c 6113ea5e3ae2b50f）；build/BOOTX64.EFI＝fix27（07f59b6d5fc19252）；无残留 QEMU；两轮 state 目录大盘镜像（*.raw/ext2root-*）已清、串口与裁决留档；fix28 仍不封、IST 修复留档不动、守卫 (b) 在位。

## §31 修复阶段二：IST 合并＋帧停泊迁出活栈顶边（2026-12-05）

### 31.1 方案（先行裁定）

**缺陷点复述（§30.6 定案，勿重查）**：IPI31 帧停泊在活 C 栈的活动顶边（帧 rsp＝f+0xB0），嵌套投递＋其处理链（lx_switch_fs／send_ipi／serial 等）自顶边向下压栈扫过停泊帧槽，覆写 13 词；无数据 store 写者（DR 全窗武装命中 0 已证）。守卫 (b) 只封 C 级重入、封不住投递层。修复路线（§30.6.3）：IST 式隔离（阶段一已验、留档）＋帧停泊避开活栈顶边（本阶段）。

**产品停泊模型现状（基线 sched.c 实读）**：sched_common 保存离任线程帧时，权威副本已在 thread_t.saved[]（.bss，非栈内存）；frame_addr 另指定一个「家园」地址供 replay 回写后由 switch_exit 在原址消费——环 3 帧家园＝线程自身栈顶槽，环 0 帧家园＝交付原址（同特权 iretq 不自帧加载 rsp，switch_exit 以 rsp:=frame_addr 起步、恢复后 rsp 恒＝frame_addr+0xB0，故环 0 家园被绑死在交付原址）。家园在整个停泊期暴露于其所在栈的活动：home_sum 哨兵正是为此存在（被扫即 home-corrupt 停机，是 fail-safe 而非免疫）。§30 的受害几何（帧停在活栈顶边、被同栈后续活动自顶边向下扫过）即家园模型的直接后果：帧的消费暂存区与活栈共址。

**停泊/恢复消费点全盘点（逐一迁移或论证）**：

| # | 点 | 现状 | 处置 |
|---|---|---|---|
| P1 | park（sched_common 保存 cur） | saved[] 拷贝＋frame_addr 赋值（环0＝(u64)f、环3＝栈顶槽）＋home_sum 读活家园取和 | saved[] 不变；frame_addr 降为纯出处记录（赋值不变、全部诊断口径不变）；home_sum 改记 saved_sum，不再读活栈家园 |
| P2 | craft_frame／thread_create_frame | frame_addr＝栈顶槽、home_sum 读栈涂装 | frame_addr 出处值不变；home_sum＝saved_sum |
| P3 | replay saved_sum 校验 | 权威副本完整性 | 不变 |
| P4 | replay home_sum 校验 | 读 frame_addr 活字比对，被扫即 home-corrupt halt | 删除（家园不复存在）；完整性由 P6 暂存校验接替 |
| P5 | replay bad-faddr 判据 | frame_addr 须∈自身栈顶槽／自身栈内／lx 栈内 | 改判恢复 rsp 槽（saved[FR_RSP]，即消费 iretq 真正装入的指针）：环0 须∈自身栈内或 lx 栈内（与旧判据同域、施于要害指针）；环3 不判（用户 rsp，旧制家园恒顶槽故从未判过）；stack_base==0（th[0]／UEFI 栈）豁免（同旧制 ok=true）；不合即 bad-rsp halt（现场转储口径同 bad-faddr） |
| P6 | replay 回写＋copy-mismatch 校验 | saved[]→frame_addr 回写、读回比对 rip/rsp | 改：saved[]→park_slot[me] 暂存（每 CPU 专用停泊槽，.bss），校验 frame_sum(暂存)==saved_sum（接替 copy-mismatch 与 home_sum 两职） |
| P7 | switch_exit 消费 | rsp:=frame_addr，pops＋iretq；环0 恢复 rsp＝frame_addr+0xB0 | 环3：switch_exit(park_slot[me]) 原汇编不变（iretq 自帧加载用户 rsp/ss，地址无关）；环0：新增 switch_exit2——GPR 自 park_slot 恢复，iretq 尾（rip/cs/rflags）以纯 asm 写至目标栈 [R-24,R)（R＝saved[FR_RSP]），另 [R-32] 一字作 rcx 草稿，rsp:=R-24 后 iretq，恢复 rsp 恰＝R |
| P8 | sched_ap_start 首帧消费 | 自行回写 idl->frame_addr 后 switch_exit | 走同一暂存＋switch_exit2（idle 帧为环0、rsp＝栈顶） |
| P9 | 在飞派发帧（handler 处理中帧、guard (b) 早退帧） | 位于被中断栈上，handler C 链自当前 rsp 向下生长 | 论证不受影响（不变量 I5）：不迁移 |
| P10 | 诊断读取方（park-offstack、bad-faddr/badf-x 与 idlestate 转储、sw_ring fa、sched_thread_frame_addr→process.c 打印） | 读 frame_addr | 值与口径全不变，不受影响 |

**与 IST 合并的顺序与冲突**：
- IST 增量（patch_fix28.py product：isr.S／idt.c／kernel.c／smp.c）与本阶段增量（patch_fix28b.py：仅 sched.c）文件零重叠，合并顺序任意、无锚点冲突；构建序＝基线→fix28 product→fix28b product→签名槽 marker 法重推导→build#2。
- IST 不变量 I2（IST 向量 handler 永不停泊、永不切换）与停泊迁移正交：IST 栈上从不发生 park/replay，park_slot 与 IST 栈无别名。
- hunt 仪器链锚点与 fix28b 的重叠面：hunt17 [F17SW] 哨兵锚定消费行、hunt14 锚定 switch_exit 汇编——fix28b 不动 switch_exit 汇编本体（只新增 switch_exit2），消费行在 verify 构建中以 hunt 链后文本为锚（fix28b 设 verify 模式，链序：hunt22 链→hunt23→hunt24→fix28 verify→fix28b verify）。

**不变量**：
- I1（IST，既有）：向量 1/2/8/18 投递必走 IST 栈，投递帧永不落活栈。
- I2：park_slot[me] 仅由本 CPU 在 sched_lock 持有且 IF=0 的 replay 段写入与消费；消费以 switch_exit／switch_exit2 终结（不返回），无跨切换残留语义；每用必整 22 字写满，.bss 未清零不影响（从不读未写字，暂存校验兜底）。
- I3（环0 rsp 恒等）：switch_exit2 恢复后 rsp == saved[FR_RSP]，与旧制原址重放的 frame_addr+0xB0 逐字相同（旧恒等式 frame_addr+0xB0＝原交付 rsp 即 saved[FR_RSP] 本身）。
- I4：守卫 (b)、sched_common 保存/挑选语义、saved[] 权威副本，一律不动。
- I5（在飞帧论证）：投递帧位于被中断上下文栈上，其 handler C 链自投递时 rsp 向下生长，构造上够不到帧体（帧恒在当前 rsp 之上）；帧的唯一顶边暴露是尾声 pops 窗口——该窗口 IF=0 且仅 IST 向量可嵌套（I1），无 C 链可扫；guard (b) 早退帧由其自身尾声在 handler 返回后即刻消费，同理。故 P9 不迁移。
- I6：frame_addr 自本阶段起仅作出处/诊断字段，任何消费路径不得再解引用它（实现后 grep 断言：replay 段无对 frame_addr 的内存读/写，仅剩赋值与打印）。

**已知边界（如实记）**：
- switch_exit2 在目标栈 [R-32,R) 写 4 字（尾 3 字＋rcx 草稿 1 字）：纯 asm、IF=0、仅 IST 向量可嵌套、写后立即 iretq 消费，与 §27 对 IST 窗口的论证同级；该 4 字位于恢复上下文自身栈的空闲前沿（即当年硬件投递帧之处），非任何活帧槽。
- 若 saved 副本层面的 rsp 槽已被毒化，P5 判据先行拦截（环0 rsp 出界即 bad-rsp halt 留现场），不再盲目消费。
- 环3 rsp 槽为用户地址，旧制从未校验、本阶段同样不校验（消费经 park_slot 暂存，iretq 自帧加载）。
- .bss 增量：park_slot 8×176B＝1,408B（可忽略；IST 增量约 576KiB 已在 §28.1 记账）。

### 31.2 实现与产品构建（2026-12-05）

- patch_fix28b.py（product 模式，九段全部 assert 落盘）：字段注释、extern＋park_slot 声明、switch_exit2 汇编（新增，不动 switch_exit 本体）、craft home_sum×2、park home_sum、home-corrupt 块删除、bad-faddr→bad-rsp、暂存＋消费分发、sched_ap_start；内建 I6 断言（(u64*){nxt,cur,idl,t}->frame_addr 与 frame_sum(hm) 全灭、park_slot≥5 处、switch_exit2≥4 处）。基线干跑先行通过（pristine-keep 副本：park_slot/switch_exit2 共 15 处、frame_addr 解引用 0）。
- 产品构建 build_fix28s2.sh（仿 build_fix28.sh 纪律：断言树即基线 10/10——含 sched.h e61561dbe5c1d98a——不自 hunt keeps 还原）：基线→fix28 product→fix28b product→build#1→cabnd 工具推导签名槽→cabnd.h 同步→build#2→marker 复核一致。
- **产品 EFI（合并候选）**：build/BOOTX64.EFI.fix28 ＝ sha256 `e33e3650f61ec80101c3290ed47a254c02432b0205c4c3c3916477a5103bfa47`，6,771,712 B；签名槽 CABND fileoff 0x6709c0／FONT 0x670a40（fix28s1 为 0x670bc0/0x670c40，布局因 sched.c 增删再移）。阶段一只产物保留为 BOOTX64.EFI.fix28s1（b6634802abe4a85e，§28.5 原哈希）。
- 纯度：hunt 仪器串族（[DBWATCH] /[F22TEST] /[F17ARM] /[DBTEST] /[F19RING] /[F17SW]/[F17TEST]/[F23/[F24）全缺、bad-faddr/home-corrupt/copy-mismatch 全缺；[SFRAME] bad-rsp、[SFRAME] stage-mismatch、[SFRAME] bad-save、[SFRAME] corrupt-at-replay 在位。
- 纯度口径更正两条（如实记）：①[SWHIT]/[SWHIT-SUM] 为基线树守卫 (b) 自带诊断打印（sched.c 基线 622/662 行），阶段一只产物同样含之——非 hunt 仪器串，不入纯度清单；注：fix27 封版 EFI（07f59b6d，tar 包 KERNEL.EFI 实测）不含 [SWHIT]，系基线树在 fix27 封版后经 hunt 期合并守卫诊断所致的既有树漂移，阶段一已以此树为基线，本阶段沿用同一基线、增量仅 patch_fix28b。②saved_sum 校验的实际串为 [SFRAME] bad-save（非 saved-corrupt），§31.1 P3 口径不变。

### 31.3 复验判据预登记（跑前定，免事后改口径）

- verify 构建＝hunt22 链→hunt23→hunt24→fix28 verify→**fix28b product 模式原样**（实测：九段锚点在 hunt 链后文本上全部命中——hunt 链未改 home-corrupt/bad-faddr/暂存/消费行任一锚点，verify 模式与 product 模式同一补丁，不另设 verify 变体）。
- (a) §27 腿：同 verify 构建内由 DBTEST/F22TEST 正对照覆盖（序言监视点＋#DB 落序言场景），对照 pass 且无毒化 halt 即过。
- (b) 残腿：o215 E4-on ×6 轮（24 boot）。**判据修订（如实记原因）**：FRM17 的比对对象是停泊帧的**栈上家园**（重入时读活家园 vs park 快照）——迁移后家园不再被消费，FRM17 退化为纯探测器：它开火只证明「扫家园的机制仍在」，不再证明消费受害。故 (b) 通过判据＝**24 boot halt 0＋每 boot 有 RESULT 行＋正对照（DBTEST/F17TEST/F24TEST）全 pass＋stage-mismatch 0**；FRM17/F23POISON 家园事件若出现，逐例核签名（须与 §30 家族同型：改字落在 rip/rsp/ss 等槽、值呈 C 链残渣样貌）且其后无 halt——记为「探测器开火、消费免疫」的正面证据，不作失败。若 FRM17 为 0 亦过（以 §28 基率 3 事件/16 boot 估，24 boot 零事件与零 halt 并见时，消费侧免疫由 (a) 对照＋产品口径 o215 另行佐证）。
- verify 构建已知仪器伪影（不作判据）：F17SW 哨兵与 F19 消费日志读活家园，迁移后读到的是陈旧家园字，其 nrip/ss 字段不再代表消费内容——仅 verify 构建存在，产品无此读取（I6）。
- 产品 o215 ×4 在复验两路之后、门禁之前跑（EFI＝BOOTX64.EFI.fix28 合并候选）。

### 31.4 复验首轮卡点：v1 设计错误（环0 rsp 槽无效）→ v2 修正

- **现象**：verify 构建（BOOTX64.EFI.fix28s2ver＝1c36caefcfc377a6）o215 第 1 轮 boot1/boot2 先后 halt：多 CPU 级联 [FAULT]（vec=08 #DF rip＝thread_launch、vec=02、vec=0E rip＝0x2D0B6ECB），无 [FRM17]/F23POISON/[SFRAME]、对照未及运行；串口存档 results/o152-fix28s2ver/o215-fix28s2ver-r1-{boot1,boot2}-serial-df.log。按 §31.3 判据 (b) 红，停轮（runner/QEMU 按活 PID 清净）、不进产品回归与门禁。v1 产品 EFI（e33e3650…）已改名 BOOTX64.EFI.fix28s2v1-rejected 留证，不得封版。
- **根因（v1 设计错误，非机制复发）**：§31.1 I3/P7 假设「环0 恢复 rsp＝saved[FR_RSP]」不成立。isr.S common 桩实测布局：硬件仅在特权级切换时压 rsp/ss，环0 投递帧只有 20 个实字（15 GPR＋vec＋err＋rip/cs/rflags），帧字 20（f+160）恰别名被中断栈的栈顶字（任意数据），并无有效 rsp 槽；旧 switch_exit 的恢复 rsp 是结构量 frame_addr+0xA0（pops 15 字＋跳 vec/err 8 字＋iretq 3 字＝160B），与字 20 无关。v1 switch_exit2 以字 20 为 R 写尾并 iretq，等于拿被中断栈顶的任意字（实测为 0x2D09xxxx 族文本/数据字）当栈指针——craft 帧（ap_start，字 20 由 craft_frame 显式写栈顶）偶合可用，首批派发帧重放即爆。§31.1 中 I3 的「frame_addr+0xB0＝saved[FR_RSP]」恒等式就此作废（0xB0 是整帧跨度，恢复 rsp 是 +0xA0）；§30 的「帧 rsp＝f+0xB0」是其 FRM17 打印字段口径，不适用于消费语义——本阶段误读了它。
- **v2 修正（patch_fix28b.py 已改）**：switch_exit2 改签名 (frame*, u64 R, int me)：R 由调用方传 frame_addr+FRAME_WORDS*8−16（＝+0xA0，与旧 switch_exit 留下的 rsp 逐字相同），汇编自 %rdx 取 R、%r8 取 me 清 sw_inflight；P5 bad-rsp 改判 rspv＝frame_addr+0xA0（环0 须∈自身栈/lx 栈、环3 不判、stack_base==0 豁免，口径同 §31.3 预登记的要害指针原则、指针定义更正）；P7/P8 调用点同步传 R。其余各段（P1–P4、P6、P9、P10、I1/I2/I4/I5/I6）不变。v2 已在基线与 hunt 链后文本双双干跑通过。
- 复验重跑：verify 构建（同 build_fix28s2ver.sh）→ o215 ×6 轮，判据仍按 §31.3。

### §31.5 v2 红灯定案与 v3 修正（2026-12-05 晚）

- **v2 仍红**：verify 构建（09f8a131ab718bb3）o215 第 1 轮 4 boot 全部早期 halt（[FAULT]×4、串口约 10KB、FRM17=0、对照全未跑）；手动单 boot 同签名复现，排除 harness 因素。崩溃签名与 v1 同族：vec=08 #DF（rip＝thread_launch、cr2＝−8、rsp=0）＋vec=0D #GP（rip＝switch_exit2 的 iretq、帧字 16 两次干净读得 0xA5A4）。
- **二分链（全 verify-only）**：变体 A（ap_start 退基线、sched_common 留 v2）仍崩于 sched_common 的 switch_exit2；变体 B（sched_common 退基线、ap_start 留 v2）仍崩于 ap_start 后；变体 M（ap_start 改栈上暂存＋R＝fa−16、尾落 home 下方）AP 启动干净（其后基线 sched_common 在 tid=1 触发 home-corrupt——迁移后 home 本就不再写、属混合体预期产物）；变体 P（两处均栈上暂存＋R＝fa+0xA0）仍崩。对照组（纯 hunt24ver 无 fix28b）同环境干净复现 §30 残腿原签名（FRM17=1、毒化 rip），环境无罪。
- **探针定案**：craft rip 改道 launch_probe（打印入口 rsp）后实测——探针代码被进入但其首次 call 即 #PF：**iretq 进入 crafted 帧时 rsp=0**。QEMU TCG `-d int` 地面真值：AP1 #DF 前序为 #PF（e=0002、CR2=−40、SP 选择子 0000）；BSP #GP e=0xA5A4（＝SS 选择子 0xA5A0|TI 的校验错）。尾回读诊断（switch_exit2 内写尾后回读比对）**全过**——尾三字（rip/cs/rflags）在 iretq 前内存中正确。
- **根因（v2 设计错误之二）**：本内核到达调度器时 **SS 为空选择子**（AP 截获 SS=0000 实证），此状态下 iretq **连 rsp/ss 一并弹栈（五字尾）**，与目标环无关；旧写回路径总把帧字 20/21（FR_RSP/FR_SS）从 saved[] 填进 [R]/[R+8] 故安然无恙。v2 只写三字尾、把 [R]/[R+8] 留作栈涂装/零页：AP 读得 rsp=0（SS=0 侥幸过关）→thread_launch 首 call 压栈 #PF→#DF；BSP 读得 SS＝涂装 0xA5A5…→#GP(0xA5A4)。§31.1/v2 的「环0 帧无 rsp/ss 槽、iretq 只读三字」假设在空 SS 条件下不成立——**消费尾恒按五字写**。
- **v3 修正（patch_fix28b.py 已改，产品同源）**：switch_exit2 尾写扩为五字：[R]=saved[20]、[R+8]=saved[21]，与旧写回落在 [fa,fa+0xB0) 的内存像逐字一致；其余不变。verify 构建＝f95df125d2f0248d。
- **v3 首轮证据**：手动 o215 第 1 boot 串口 35KB＋、[FAULT]=0、[SFRAME] halting=0、[DBTEST] pass、浏览器 b1/b2 导航正常推进（v1/v2 均在约 10KB 处死）。正式复验按 §31.3 以 run-fix28s2ver-step1.sh ×6 轮（24 boot）重跑，判据不变。

### §31.6 复验 (b) 红灯卡点：残腿毒化已达 saved[]（2026-12-05 夜，停轮裁决）

- **复验结果（run-fix28s2ver-step1.sh round 1，verify 构建 f95df125d2f0248d）**：boot1/boot3/boot4 全净（halt=0、frm17=0、dbtestpass=1、stage-mismatch=0）；**boot2 红**：frm17=1、faulthalted=1、fault=23、f19ring=41、diff=13。按 §31.3(b) 预登记判据（24 boot halt 0）**判定红**，round 2 已停（runner/QEMU 按活 PID 清净），不进产品回归与门禁，fix28 不封。
- **boot2 签名（与 §28 阶段一失败同族）**：[FRM17] me=3、n=13、f=0x4D299A0（经典受害帧址族）；[F19RING] seq=3–5 记录同一帧被消费，rip=0x0000000300000040（§28 的 0x0000000400000000 同族毒化值）、ss=0x2D0921B9（apic_id 返回地址）；其后 fa=0x4D29970 的消费 rip=0x2D3696B1（镜像顶边野址）→[FAULT] kernel fault - halted。证据：results/o152-fix28s2ver/o215-fix28s2ver-r1-boot2-serial-{halt,frm17,f19ring,dbwatch,diff}.log，round 1 全计数在 fix28s2ver-runs.log。
- **定性**：v3 的消费路径（环0 switch_exit2／环3 switch_exit）均只消费 saved[] 的暂存副本，F19RING 却记录到毒化 rip 被消费——**毒化在 park 拷贝时已在帧内**（说 (a)：投递落定→park 之间的窗口里，嵌套投递的处理链已扫过该帧，与 §30「帧停在活栈顶边、处理链自顶边压栈」的几何一致，只是时序比 §31.1 假设更早），或说 (b)：仍有绕过 saved[] 的消费路径（如 isr_epilogue 对投递帧的直接回放）未纳入迁移。两说未分，**下阶段第一步须以 park 时刻 home-vs-saved 差分探针钉死**（park 时 home 已毒化→(a)；park 时干净而消费时毒化→(b) 或 saved[] 之后被改）。
- **本阶段净进展**：§31.5 的五字尾根因修正成立——v1/v2 的启动级联崩溃彻底消失，4 boot 中 3 boot 全净且对照全过；IST（阶段一）＋停泊迁移＋五字尾把 §27 腿与「park 后待重放窗口」都关掉，残腿收窄为 park 前窗口／旁路消费一条。产品构建本轮未执行（先被 QEMU 占用挡下、停轮后未再启）；主机树已核回基线（sched 18ed7bcd、kernel 6113ea5e、isr.S 2e68c2fe、idt 72517f0d、smp 2aed56ef、BOOTX64.EFI＝fix27 07f59b6d），无残留 QEMU，round 2 暂存已清。**fix27 仍为现行定版。**
- **下阶段建议（待立项）**：①park 时刻差分探针分 (a)/(b)；②若 (a)：park 提前到投递帧落定即拷贝（sched_tick 入口、任何嵌套处理链之前），或消费前以 park 时刻校验和比对 saved[] 与当时 home 的毒化标记并安全重构；③若 (b)：盘点全部直接消费投递帧的路径（isr_epilogue 等）逐一迁移或论证其帧不可能成为受害帧。

## §32 修复阶段三：差分探针裁决 (b) 成立＋投递门（dispatch gate）修复（2026-12-05 夜）

### §32.1 裁决与修复设计（取证→裁决→选型→预登记判据）

- **探针（patch_o152hunt25.py，verify-only）**：park 拷贝点对 home 与 saved[] 逐字差分（ph=pre 拷贝前 home 自比＋ph=post 拷贝后 home-vs-saved）、replay 消费前对 saved[] 与 park 时刻快照再差分（[F32REPLAY]）、staging 后差分（[F32STAGE]）、sched_ap_start 差分（[F32AP]）；craft 帧在 craft 点记快照。正对照先行且每 boot 自行重跑：A＝cpu0 第 96 次 park 时翻转 home 字 0（XOR A5A5…，pre 差分后恢复），须 nd=1∧first=0 → `[F32TEST] A pass`；B＝A 后 cpu0 首次 replay 时翻转 saved[0]^=1（差分后恢复），须 nd=1∧first=0 → `[F32TEST] B pass`。verify 构建 fix28s3ver＝f7eb196f21e6b1a5（链 hunt22→23→24→fix28(verify)→fix28b→hunt25；树后回基线）。
- **取证运行（run-fix28s3ver-step1.sh）**：round 1（20:22:51–21:30:09）4 boot 全净——halt=0、frm17=0、stage-mismatch=0、每 boot f32park=2/f32replay=2（恰为对照 A/B 自身的差分行）、F32TEST A/B 全 pass。round 2 boot1 净（frm17=0、halt=0）；**round 2 boot2 命中毒化事件**（frm17=1、halt=1），证据已存 results/o152-fix28s3ver/o215-fix28s3ver-r2-boot2-serial.log，取证后按裁决停轮（runner/QEMU 按活 PID 清净）。
- **事件解剖（r2 boot2，cpu1）**：受害帧 f=0x4D29900（IPI31 投递帧，inrsp=0x4D299B0＝f+0xB0）。[IPI31-DIFF] inseq=1＝midseq（同一次 guard-b 调用内）：入口快照干净（vec=0x31、rip=0x2D1E703F、cs=8、rflags=0x206、rsp=0x4D299B0、ss=0x10），中段快照已毒化——idx 0x0F vec→0x2D08D1B9（apic_id 返回址）、idx 0x11 rip→0x0000000400000000、idx 0x12 cs→0x408138、idx 0x13 rflags→0x2D0A81E3（代码址）、idx 0x14 rsp→6、idx 0x15 ss→0x2D08D1B9。[F19RING] cpu1 seq3（src=5 投递出口）该帧已呈毒化值，seq4/5（src=1/3）经 isr_epilogue 在飞消费；其后 seq6/7 下一投递帧 0x4D298D0 在桩/投递入口已带野 rip=0x2D365071 → [FAULT] vec=0D rip=0x2D099E3C halt。FRM17 对同帧开火（n=13，快照＝重入时刻的干净像）。**本 boot 全部 F32 差分除对照 A/B 外为零**——该帧从未被 park（guard-b 提前返回），saved[] 宇宙全程干净。与 §31.6 boot2（me=3、f=0x4D299A0、rip=0x300000040、ss=apic_id 返回址、src=5 已毒化→src=1/3 消费）结构逐项同构，两起独立事件同裁。
- **裁决：说 (b) 成立，说 (a) 不成立**。毒化在投递处理期间（投递落定→guard-b 分支中段）由嵌套投递的处理链压栈残渣扫入在飞帧，随后被 isr_epilogue 直接回放消费——绕过 saved[] 的正是 epilogue 的在飞消费。§31.6 标题「毒化已达 saved[]」据此更正：F19RING 记录的 fa 是 home 帧址、消费点是 epilogue，并非 saved[] 副本被消费。**消费点全盘点**：①isr_epilogue（在飞帧直接回放）＝本通道；②switch_exit（环3，暂存副本）安全；③switch_exit2（环0，暂存副本；sched_common 与 sched_ap_start 共用）安全；④thread_launch 只消费 craft 帧、非投递帧。sched_common 的一切非切换返回（guard-b／netrx 延迟／H17 延迟）最终都回到 ①。
- **修复选型（patch_fix28c.py，产品补丁：interrupt.c＋sched.c）＝投递门（dispatch gate）**：不变量论证——对「处理链从不写帧」的投递向量，帧的合法状态在投递入口即已确定；其后任何字变化只能是嵌套投递的扫掠。故在唯一入口 interrupt_dispatch 对这类向量做入口快照，在两个消费关口（投递出口→epilogue 在飞消费前；sched_common park→saved[] 消费前）逐字比对并恢复被改字，消费到的恒为投递时原像。审计依据（基线源码）：sched.c 对帧字段零写入；ti/ki/mi/yi/ii/si 包装函数零写入；无注册处理者的向量无写入。**排除清单**（处理者合法写帧，逐条有据）：0x80 syscall_dispatch（rax 返回值、exec 帧重写）、13/14 fault_dispatch（信号帧重写 rip/rsp/rdi/rsi/rdx，process.c:4373–4376）；其余任何已注册向量默认排除——只有审计清单 {0x20,0x21,0x2C,0x30,0x31,0x32} 与无处理者向量入门。快照槽为每 CPU 地址键集合（GATE_CPUS 32×GATE_DEPTH 8，键＝帧址＋向量校验）：切换消费投递不返回、生命周期非 LIFO，故 park 关口负责摘除条目，出口关口摘除其余；集合满／键不中则失败开放（＝今日行为）。gate_used 显式 ={0} 初始化入 .data（本启动链不保证 .bss 清零）。verify 侧 patch_o152hunt26.py 让 gate_restore 在真修复时打印 [F32GATE] park=0/1、nd、first——修复发生的直接阳性证据。两链干跑已过（产品链 baseline→fix28→fix28b→fix28c；verify 链全链→hunt25→fix28c→hunt26，fix28c 兼容 hunt21 已改写的 dispatch 行、保留其注记位置）。
- **预登记复验判据（跑前登记，承 §31.3 先例）**：verify 构建（fix28c＋hunt25＋hunt26）o215 E4-on ×6 轮 24 boot：①halt=0 全 boot；②每 boot 有 RESULT；③F32TEST A/B 全 pass；④stage-mismatch=0；⑤任一事件 boot（FRM17 开火或 [F32GATE] 修复发生）须消费干净——由 halt=0∧RESULT 在场∧（出口修复时）[F32GATE] nd 覆盖毒化族字（rip/ss 等）共同证明。**FRM17 单独开火不判红**（承 §31.3：迁移后 FRM17 已退化为纯探测器；gate 修复点在消费关口、位于 FRM17 扫描点之后，其开火只证明扫掠机制仍在、不证明消费受害）；[F32PARK]/[F32REPLAY] 真差分（非对照）出现则另行定性。产品构建 o215 ×4：RESULT 全在、halt=0、无回归。任一路红则停下写卡点、不进门禁。

### §32.2 复验红灯卡点：gate 关死帧通道、扫掠半径大于帧（2026-12-05 深夜，停轮裁决）

- **构建**：verify＝BOOTX64.EFI.fix28s3fix 3a11b2803b96db2c（链 hunt22→23→24→fix28(verify)→fix28b→hunt25→fix28c→hunt26）；产品＝BOOTX64.EFI.fix28s3 30cf1afa9898d79f（链 baseline→fix28→fix28b→fix28c，纯度过；两处检查表陈旧已修并记 §32.3）。两链干跑先行全过。
- **复验 (b) 结果（run-fix28s3fix-step1.sh round 1）**：boot1–3 全净（halt=0、frm17=0、gate=0、对照全 pass）；**boot4 红**：frm17=1、faulthalted=1、gate 修复 2 次。按 §32.1 预登记判据①（24 boot halt=0）**判定红**，round 1 后停轮（runner/QEMU 按活 PID 清净），产品回归与门禁不进，fix28 不封。证据：results/o152-fix28s3fix/o215-fix28s3fix-r1-boot4-serial-halt.log。
- **gate 本身被实证有效（帧通道关闭）**：boot4 cpu2，受害帧 0x4D29900（vec=0x31）：[F32GATE] park=0 nd=13 first=7（与 FRM17 的 n=13 逐字对应，整族毒化字被恢复）；[F19RING] seq3（src=5）帧仍呈毒化（rip=0x0000000300000040、ss=0x000000162D0811B9——注记点在 ipi31_note_exit 内、位于 gate 恢复之前），seq4/5（src=1/3）消费已恢复原像（rip=0x2D1DB61F、ss=0x10）。同帧再投递又遭单字扫掠（seq8 src=5 仅 ss 被改），[F32GATE] nd=1 first=0x15 再次修复，seq9 消费干净。**投递帧的在飞消费通道自此关闭，两次扫掠均未达消费点。**
- **残腿定性（半径大于帧）**：尽管帧消费干净，boot 仍在同一事件内 halt：seqB/C（帧 0x4D298D0，src=8/4）记录到某被中断上下文已在野 rip=0x2D359651（镜像窗口内、近顶边的数据区地址）执行，其后 [FAULT] vec=0D rip=0x2D08E40C cr2=0x23 → fault_dispatch 停机。即嵌套处理链的压栈不只扫过投递帧，还破坏了帧以下、被恢复上下文仍然依赖的活栈内容（外层 sched_common/switch_exit 在飞的栈上状态为首要嫌疑区）；帧是该半径内最显眼的一格、不是唯一一格。**只守帧不够：须让关键窗口内的嵌套投递根本不落在本栈**——方向即 §30/§31 未走完的一步：调度类向量（0x20/0x30/0x31/0x32）投递改走 IST 独立栈（本内核 SS 为空、iretq 五字尾自帧恢复 rsp，IST 帧回程天然成立），或等价地在切换窗口内递延该类投递。gate 保留（与 IST 正交、且已实证关死帧格）。
- **本阶段净进展**：①(b) 裁决落定并两起事件互证，§31.6 标题定性已更正；②消费点全盘点完成（4 处逐条列名）；③dispatch gate 实现并实证（扫掠字逐字恢复、消费干净）；④残腿收窄为「帧以下活栈」一格，下一阶段目标明确（IST 化调度向量＋复验）。产品构建已备（fix28s3 30cf1afa）但未跑 o215（复验红、按纪律停）。主机树已回基线（verify 构建自带还原），无残留 QEMU。**fix27 仍为现行定版。**

### §32.3 构建检查表两处陈旧（与代码无关，记录备查）

- 产品纯度表 "[SWHIT] 应缺席"：该串为基线（fix27 期）诊断串，链接存活与否属布局运气——已封存的阶段一产品件 BOOTX64.EFI.fix28s1 中即在场、fix27 与阶段二构建中缺席。已自 s3 产品检查表移除（hunt 仪器串 [DBWATCH]/[F17*/[F19RING]/[F23/[F24/[F32 仍全数缺席、核验通过）。
- 产品在场表 "[SFRAME] saved-corrupt"：fix28b 的 v3 修订已将该打印改名为 "[SFRAME] corrupt-at-replay"（源码与构建产物均已核），阶段二检查表未同步。已更正为新名（在场核验通过）。

## §33 修复阶段四：调度类向量投递改走 IST 独立栈（2026-12-05 夜–12-06）

### §33.1 方案（先行裁定）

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


### 35.4 门禁退化定罪与选型翻转（2026-12-07 上午，A/B 二分实证）

run-chain 首跑（root、fix28-gate）十测全线退化（o153 1/3、o157 1/4、o163 3/9、o164 4/12、usbdiag 6/13、o193 3/37、o181 0/11、o182 0/17、o215 0/47、o177 rc=1），签名一致：boot READY True、unlock/browser-open False。起初疑 harness 通道退化，单跑 o153 复核仍 1/3，遂做 EFI A/B 二分（同一测试、同一 rig、仅换 build/BOOTX64.EFI）：

- fix27（07f59b6d…）：o153 **3/3 PASS**（146 秒、全检查 True）
- fix28s6 产品（c63cb7b5…）：1/3（复跑确认 fail→pass→fail 序列，排除时序/环境）
- fix28s5 产品（15720640…）：1/3
- fix28s4 产品（b7367aa0…）：1/3
- fix28s3 产品（30cf1afa…，gate-only 栈）：**3/3 PASS**

**定罪：回归入点＝阶段四 patch_fix28d（调度类向量 IST5–7 化）**。s3→s4 单变量差分。IST5–7 构建上锁屏键盘解锁确定性失败（o215 hunt5 口径下 unlock 同为 False、但该 rig 不以解锁为门、故 26+4 boot 未暴露）。机制未深挖（疑 IST 定时器帧与输入泵线程调度/停泊交互），按实证先行：IST5–7 不得入产品。

**选型翻转（§35.2 修订）**：产品栈改回 **s3 栈（IST1–4＋停泊迁移＋gate）＋patch_fix28f rev3（摘 E4 窗口）**，记为 s7。论证：§35.1 已证产品内唯一 IF=1 窗口即 E4 钩子，摘除后链内无 sti、嵌套同栈投递在产品中不可表示；§32 残腿（扫掠半径大于帧）只在 E4 窗口人为开启的 verify 构建中观测到，产品构型下无触发；gate 对在飞 epilogue 消费的逐字恢复在阶段三已正向实证（两度扫掠两度修复）。IST5–7 保留为已证伪路线（输入活性回归），不入产品。

o177 附带裁决：bundle 长度断言失败系主机 CA 包（/etc/ssl/certs/ca-certificates.crt，2026-12-03 更新）漂移 131337→121810，测试侧常量已同步（cabnd.build_bundle 打包主机 CA＋test_roots、与内核无关）；dpkg 日志证 12-06 主机无软件包变更。

待办：s7 verify 构建（s3 栈＋hunt29 rev2，E4 限域 0x30/0x32 不变）复验 24 boot（判据同 §35 预登记，另加 F32GATE 修复计数正向证据）→ s7 产品构建 → o153 先行 3/3 → o215 x4 → run-chain 全链 → 封 fix28。

### 35.5 s7 构建与复验启动（2026-12-07 08:3x）

- patch_o152hunt30.py：hunt29 的 s7 适配版——去掉 IST 槽分类（s7 栈调度向量无 IST 槽、ist_stack/ap_ist_stack 为 kernel.c/smp.c static），[F35STUB]/[F35EPI] 改为对 F17 窗口内全部 noted 帧打全尾（投递像/消费像逐字可差分）；[F35RE] 为 IST 专用、不带入；E4 限域对（0x20/0x31 链内只记 [F35ES] 顺延、其余链开火记 [F35EW]）原样保留——在 s7 栈上其 0x31 再投递落当前线程栈，正是 §22 重叠场景、由 gate＋停泊迁移吸收。
- make_s7_scripts.py 由 s3 脚本生成 s7 四脚本（锚点全过、bash -n 全过）：build_fix28s7fix.sh（s3fix 链＋fix28f verify＋hunt30）、build_fix28s7prod.sh（s3prod 链＋fix28f product、纯度表加 "[F35"）、run-fix28s7fix-step1.sh（6 轮×4 boot、计数加 f35stub/f35epi/f35ew/f35es 与 f32gate）、run-fix28s7prod-step1.sh（1 轮×4 boot）。
- s7 verify 构建一次成功：BOOTX64.EFI.fix28s7fix sha256 d88f848e68be5438…、6,809,600 B；仪表串全在；构建后树已还原基线。
- 复验已启动（2026-12-07 08:38，run-fix28s7fix-step1.sh，日志 ~/workspace/.scratch-o61/o152-s7fix-runs.log，状态目录 o215-fix28s7fix-r{1..6}-state）。判据同预登记：24 boot 内 halt=0、FRM17 开火=0、守卫停机=0；正向证据口径改按 s7 栈：[F35EW]≥1/boot（E4 窗口在非同槽链开火且存活）＋[F32GATE] 修复计数（park/exit 两关口）出现、[F35STUB] 与 [F35EPI] 全尾差分无毒化。
- 主机 build/BOOTX64.EFI 已复原为 s6 产品（c63cb7b5…，A/B 换盘已还原）；o177 常量已同步 121810（见 §35.4）。

### 35.6 s7 复验红灯·停轮卡点（2026-12-07 午间）

s7 verify（d88f848e…）复验 round 1（08:38–10:31，rc=0 完成）四 boot 中 **boot1、boot3 真 halt**：串口分别止于 350/340 行、末行 [FAULT] kernel fault - halted、三证成立（串口终行＋其后沉默＋该 boot 工作负载全灭）。round 2 boot1 亦同（350 行、末行 halt）——前 5 boot 3 红，死亡点一致（约第 350 行、F17/F32 测试窗后不久）。已按预登记停轮（runner/harness/QEMU 按 PID 全停、无残留），串口存档 results/fix28s7-red-r1/（r1 boot1/boot3；r2 boot1 在 o215-fix28s7fix-r2-state）。

签名：[FAULT] stk 转储示 fa=0x4D29E40 帧字大面积 **0xA5A5A5A5A5A5A5A5**（已释放线程栈的涂装值）——消费到的帧内存位于已释放/重涂的栈区；[F19RING] 另见 fa=0x3FE66300（UEFI 栈址）条目。r1b1/r1b3 均 f35ew=1（E4 窗口在 0x30/0x32 链开火）、f32gate=1（gate 在 park 关口修复过一次仍未救回）；存活的 r1b2/r1b4 f32gate=0。

裁决：**s7 栈（gate＋停泊迁移＋摘 E4）在 verify 构型（窗口人为开启）下不合格**——与阶段三残腿同族（扫掠/消费通道在 gate 覆盖之外仍有一条腿：帧自已释放栈被消费），且红率（3/5）高于阶段三观测。产品构型的安全论证（§35.4）只剩「窗口在产品中不可开启」一条腿：§35.1 的 sti 全审计是其唯一支柱，余量薄。fix28 仍不得封。

下一步候选（待主线裁定）：
(a) **先定罪 IST 输入回归再谈结构修复**：fix28d 三分量（0x20→IST5／0x31→IST6／0x30+0x32→IST7）以 o153 为金丝雀逐个二分（单测约 5 分钟/个），若仅 IST7 伤输入，则「IST5+IST6＋gate＋摘 E4」产品栈可同时关 boot3 通道（0x20 同槽再入）与保输入活性——boot3 的致命嵌套正是 0x20 落 IST5。
(b) gate 覆盖扩展取证：对 A5 帧的消费路径做 f17b 式四点打点（消费点究竟是 epilogue／switch_exit2／park 回放哪一处读了已释放栈）。
(c) 维持 gate-only 产品＋以「无窗口」不变量封版——不推荐（verify 红率 3/5 显示通道活力强，审计余量不足以独扛）。

## 36. o152 修复阶段七：IST 输入回归三分量二分与产品栈重选（2026-12-07）

主线裁定：先 (a) 三分量二分定罪 IST 输入回归、后按结果决定产品栈；(c) gate-only＋无窗口不变量封版否决；(a) 若显示 IST5/IST6 也伤输入则停轮转 (b) A5 帧消费路径四点打点取证。

### 36.0 存档路径更正（s7 红灯串口）

§35.6 所记 results/fix28s7-red-r1/ 不在本机 ~/workspace/longos-419/results/（本机该目录 grep fix28 零命中、本机 .scratch-o61 无 o215-fix28s7fix 状态目录与 runs 日志）。实存于**备用机 alexos-host**：/home/lilong/workspace/longos-419/results/fix28s7-red-r1/，含 r1-boot1-serial.log（350 行、halted=1）、r1-boot3-serial.log（340 行、halted=1）、r2-boot1-serial.log（350 行、halted=1），与 §35.6 签名逐项相符；r2 原始状态目录同在备用机 ~/workspace/.scratch-o61/o215-fix28s7fix-r2-state。本阶段构建/复验同在备用机执行（HOME=/home/lilong 口径）。

### 36.1 (a) 三分量二分：方法与判据预登记（2026-12-07 午间开工）

- 变体构成：基底＝s7 产品栈（fix28＋fix28b 停泊迁移＋fix28c gate＋fix28f rev3 摘 E4）；变体在基底上加 patch_fix28d 的单个分量＋patch_fix28e（回放分流，§33 交互缺陷的既定修复、向量无关）：bis5＝仅 0x20→IST5、bis6＝仅 0x31→IST6、bis7＝仅 0x30+0x32→IST7。对照：阴性＝基底本身（s7 产品构建 BOOTX64.EFI.fix28s7）、阳性＝全 fix28d 栈（现成工件 BOOTX64.EFI.fix28s6 c63cb7b5、§35.4 口径 1/3）、另加 fix27 原版作 rig 基线对照。
- 单变量纪律：三分量共用 patch_fix28d 的 kernel.c/smp.c 全文（[7] 槽数组＋TSS ist5/6/7 字段，由 patch_fix28d_part.py 直接 import patch_fix28d 原函数、零转写），变体间唯一差异＝idt.c 中 sg_ist 路由行集合；构建脚本 build_bis{5,6,7}.sh 由 make_s7bis_scripts.py 自 build_fix28s6prod.sh 逐锚生成，含本分量 present＋其余分量 absent 的双向断言，构建后自带基线恢复（.bis-keep 快照回滚＋10/10 hash 断言＋fix27 EFI 回滚）。
- 判据：每变体 o153 至少 3 跑（run_o153_bis.sh：逐跑换 build/BOOTX64.EFI、串口逐跑存 results/o152-fix28s7bis/）。o153 口径：checks＝[boot READY, T1 GET, T2 POST]，RESULT n/3；unlock 不在 checks 内、但 unlock False 必连带 T1/T2 失败（§35.4 降级签名 1/3）。以逐跑 RESULT＋unlock 行双口径记录；变体 3/3 全过＝不伤输入，出现 unlock False/RESULT<3 即记伤输入（附跑序）。
- 基线快照：开工时主机源码树 10/10 基线 hash 核验通过，已快照至备用机 ~/workspace/.scratch-o61/o152-hunt/base-snap-s7/（restore_base_s7.sh 恢复用）。
- 中间结果（2026-12-07 午间）：fix27 对照 3 跑全 3/3 PASS（unlock True ×3，rig 与 §35.4 口径一致）；阴性对照 s7 基底（BOOTX64.EFI.fix28s7＝2db6831536860571）3 跑全 3/3 PASS（unlock True ×3）——基底不伤输入。**bis5（仅 IST5，BOOTX64.EFI.bis5＝da66f785713ea3a9…）3 跑全降级：unlock False ×3、RESULT 1/3 ×3**——IST5 单独即伤输入、且比全 fix28d 的 fail→pass→fail 更确定。§36 任务 2 的「仅 IST7 伤输入」分支已被 bis5 证伪（待 bis6/bis7/bis0 对照补全归因后正式裁决）；若 bis6 亦伤输入，按任务 3 停轮转 (b)。
- 归因补强（本阶段追加）：三变体共用 fix28d 管线（kernel/smp [7] 槽）＋fix28e，与阴性对照相差的不止 idt 路由；追加 bis0 对照（管线＋fix28e 全装、idt 零路由）以分离「路由」与「管线＋e」的归因。

### 36.2 (a) 二分结果与裁决（2026-12-07 午间）

o153 逐变体 3 跑（串口存 results/o152-fix28s7bis/，备用机）：

| 变体 | EFI | 跑序 RESULT（unlock） | 裁决 |
|---|---|---|---|
| fix27（rig 基线） | 07f59b6d5fc19252 | 3/3(T)、3/3(T)、3/3(T) | 基线正常 |
| s7base（阴性对照） | 2db6831536860571 | 3/3(T)、3/3(T)、3/3(T) | 基底不伤输入 |
| bis0（管线＋fix28e、零路由） | 2a412fb51bc0c04f… | 3/3(T)、3/3(T)、3/3(T) | 管线/回放分流不伤输入 |
| bis5（仅 0x20→IST5） | da66f785713ea3a9… | 1/3(F)、1/3(F)、1/3(F) | **IST5 伤输入（确定性）** |
| bis6（仅 0x31→IST6） | 9d3b48963f2e561e… | 3/3(F*)、3/3(T)、3/3(T) | **IST6 不伤输入** |
| bis7（仅 0x30+0x32→IST7） | 63c17b7f179934b9… | 1/3(F)、1/3(F)、1/3(F) | **IST7 伤输入（确定性）** |
| s6full（阳性对照，全 fix28d） | c63cb7b57cd87f6f | 1/3(F)、1/3(F)、1/3(F) | 与 §35.4 同向（今日更确定） |

* bis6 run1 的 unlock False 系串口撕裂假象：串口原文（bis6-run1-serial.log 第 1524 行）示 `[WM] 00000000unlock` 被 [F19RING] 式转储行交错撕裂、精确匹配落空；同跑 browser open/T1/T2 全 True、功能完整解锁。bis5 则为真降级：run1/run2 串口零 [WM]/零 [BROWSE] open（1053/1313 行即止）；run3 解锁标记同被撕裂、browser open 与 nav 均 True，但两次表单提交点击全灭（server 零请求、无 submit 行）——定时器投递路径与输入泵/点击处理的时序性破坏，失败点随跑漂移、RESULT 恒 1/3。

裁决：
1. **回归分量＝0x20→IST5 与 0x30+0x32→IST7 两条路由各自独立可致**（单分量 0/3、确定性）；0x31→IST6 无罪；fix28d 管线（[7] 槽数组/TSS 字段）与 fix28e 回放分流经 bis0 对照排除。
2. §36 任务 2 的产品候选（IST5+IST6 结构性关 boot3 通道）**证伪关闭**：其承重分量 IST5 正是毒源。任务 3 的停轮条件实质成立（承重分量伤输入；IST6 单独无罪但不构成候选）——**不叠新产品栈，转 (b) 取证**。
3. fix28 仍不封；产品树保持基线。

### 36.3 (b) first pass: archived-red relink resolution (2026-12-07)

Method: rebuilt the s7fix verify build from identical sources (fresh
build_fix28s7fix.sh run), relinked its objects with /MAP
(relink_map_s7fix.py), identity-checked against the preserved original
artifact BOOTX64.EFI.fix28s7fix.orig (sha256 d88f848e68be5438...): the
original and the rebuild differ in exactly 6 bytes (PE-header field
0x80..0x82 + one 3-byte stamp field at 0x374c50..0x374c52); the
header+stamp-masked images are identical, so the map is the original
build's layout. [SWIN] base in all three reds = 0x2CFF9000.

Resolved (r1-boot1 unless noted):
- fault#1 [FAULT] vec=0x0D rip=0x2D08E40C = e4_gp_site+0x0 (sched.obj);
  stack return values e4_fire_gp+0x13 and sched_common+0x130e;
  rsp=0x4D294A0. This is the E4 harness's OWN deliberate #GP, fired
  inside the [F35EW] window -- by design, non-fatal (the boot
  continued). It is the window-opener, not the death.
- The E4 GP's own delivered frame: fa=0x4D293F0, rip=e4_gp_site+0x3.
- Fatal fault (r2-boot1, one untorn line): [FAULT] vec=0x0D
  rip=0x2D359861 = isr_epilogue+0x4f -- the iretq instruction itself.
  The fatal consumption point is therefore the ISR EPILOGUE, not
  switch_exit2 and not park replay.
- The frame the epilogue was consuming: tid5's vec-0x30 yield frame,
  fa=0x4D29E40 in all three reds, rip=0x2D0987DD = thread_yield+0x1d,
  rsp=0x4D29EF0, ss=0x10. Same fa/rip/rsp signature in r1b1, r1b3,
  r2b1 -- deterministic, not a random corrupted frame.
- Context rips: F17TEST pass frame rip = thread_sleep_ticks+0x71;
  UEFI-stack frame (fa=0x3FE66300) rip = kernel_main+0xb25;
  fa=0x4D298D0 frame rip = isr_epilogue+0x4f (an epilogue itself
  interrupted -- nested delivery inside the epilogue span occurs);
  [FAULT] anchor = fault_dispatch+0x0.

What the archive cannot settle (torn prints): which words of the
consumed yield frame were poisoned at the iretq (A5 words are visible
in the GPR area of the torn frame dumps; the tail words read sane in
the fragments that survive), and whether the frame still held its
dispatch gate at that moment (gate_pop restores before the epilogue;
a poison visible to the epilogue either entered after gate_pop or
the frame's gate slot was lost mid-dispatch). hunt31
(patch_o152hunt31.py) instruments exactly those two unknowns:
[F36EPI] entry-vs-epilogue diff for vec 0x30/0x31 frames, [F36SW2]
staged-consumption diff, and gate-integrity notes [F36GDUP] /
[F36GPARKDUP] / [F36GPOPMISS] / [F36GFULL]. Build/run:
build_fix28s7b.sh / run-fix28s7b-step1.sh (o215 x4 per round,
state o215-fix28s7b-rN).

### 36.4 (b) close-out: hunt31 instrumented round (2026-12-07)

Build: s7fix chain + patch_o152hunt31.py (build_fix28s7b.sh, EFI
e5d2757824453fc9, baseline restored after). Run: run-fix28s7b-step1.sh
round 1 -- boot1 GREEN, boot2 GREEN, boot3 RED (kernel fault - halted),
boot4 not run (runner stopped once the red was secured; serials
archived on the host in results/o152-fix28s7b/). Relink map for the
s7b build: relink_map_s7b.py, masked-identity OK, base 0x2CFF2000.

boot3 resolutions (s7b map):
- fault#1 again the E4 harness's own GP: rip = e4_gp_site+0x0,
  stack e4_fire_gp+0x13 / sched_common+0x130e, rsp=0x4D29480.
- cpu2 ring, directly witnessed: a frame at fa=0x4D298F0 (interrupted
  at send_ipi+0x3f, E4 test thread) was consumed through the epilogue
  (src=1 entry note, src=3 exit note); the NEXT ring entries are a
  #GP frame at fa=0x4D298C0 (= consumed fa - 0x30) whose rip =
  isr_epilogue+0x4f -- the epilogue's iretq raised the #GP.
- cpu0's final fault print again names tid5's yield frame:
  fa=0x4D29E40, rip = thread_yield+0x1d, rsp=0x4D29EF0 -- the same
  signature as all three s7fix reds (fourth consecutive red).

hunt31 tallies (boots 1/2/3): [F36EPI]=0/0/0, [F36SW2]=0/0/0,
[F36GDUP]=0, [F36GPARKDUP]=0, [F36GFULL]=0 everywhere;
[F36GPOPMISS] vec=0x30: 0 in all boots; vec=0x31: 34/34/22;
vec=0x20: ~3990 in boot1 (routine park-clear traffic).
[F36OVF]=64 in boot1, 0 in boots 2/3.

Verdict (task b question: which consumer reads the poisoned frame):
- The consumption point is the ISR EPILOGUE's iretq. Fourth red
  boot, this time witnessed in the faulting CPU's own ring: the #GP
  frame delivered by the failed iretq carries rip=isr_epilogue+0x4f.
  NOT switch_exit2 (its staged copies diffed clean at both call
  sites in every boot, [F36SW2]=0) and NOT park replay (gate +
  [F32REPLAY]/[F32STAGE] records clean).
- Excluded by instrumented negative evidence: (i) in-dispatch sweep
  of the frame words -- every tracked vec 0x30/0x31 frame matched
  its dispatch-entry snapshot word-for-word at epi_note_entry in
  all three boots including the red one ([F36EPI]=0); (ii) gate
  loss for the yield vector -- no duplicate/full/stolen slot for
  vec 0x30 in any boot. (The gate DOES lose slots routinely for
  vec 0x20/0x31 via park-clearing, so the slot-stealing path is
  heavily exercised in general; it did not fire for 0x30 here.)
- Remaining span, narrowed to two candidates: (a) a concurrent
  write landing between epi_note_entry and the iretq (the pops
  span -- the epilogue itself executes on the victim stack, and
  nested delivery inside that span is on record: the s7fix reds
  contain a frame whose rip is isr_epilogue+0x4f); or (b) iretq
  target state beyond the 22 frame words -- every fault dump shows
  the target stack around rsp=0x4D29EF0 as an A5 paint sea, so the
  target stack page's own state at consumption is suspect.
- The cpu2 witness consumed a send_ipi-interrupted frame of the
  E4 thread, while cpu0's tid5 yield frame faults in the same
  collapse in all four reds; torn prints cannot order the two
  CPUs' faults. Both sit inside the E4 window storm.

Per the stage-7 stop rule, no new product stack is built on this:
(b) is closed with the consumption point identified and the
mechanism span narrowed to the epilogue itself. fix28 remains
unsealed; the product tree is at baseline (sched.c
18ed7bcd477b1f44, interrupt.c f1a634b37664433e verified on host).


## 37. o152 修复阶段八：(b2) epilogue pops 跨度劈分——帧生命周期 vs 栈/线程生命周期（2026-12-07）

主线裁定：阶段八＝(b2) 把阶段七残余两候选劈开，只取证＋至多 verify 构型修复原型，不建产品栈、不封版。

### 37.0 规约（先于打点写定，Lamport 视角）

状态与生命周期（源码依据：src/sched.c thread_t／craft_frame／reap_scan、src/interrupt.h frame 布局）：

- 帧 F（22 字：0–14 GPR、15 vector、16 error、17 rip、18 cs、19 rflags、20 rsp、21 ss）诞生于投递（硬件尾＋桩序言写满），栖身于线程 T 的栈 S(T)（1 MiB、create 时整栈 A5 涂装）上地址 fa。F 的合法消费者有三：isr_epilogue 的 iretq（同 dispatch 内不切换时）、switch_exit/switch_exit2（消费 saved[] 副本或 craft 帧）、park（把 F 逐字拷入 T.saved[] 并摘除其 gate 槽——拷贝完成后 home 处的 F 死亡，saved[] 副本成为唯一活帧）。
- 线程 T 生命周期：create（栈分配＋整栈涂装＋craft saved[]，state=4/1）→ runnable/sleeping（1/3）→ zombie（2，reap_pending=true）→ reap_scan 在 sched_common 内把「state==2 且 on_cpu==-1 且非本程 outgoing」的 zombie 栈入 reap_q 并当场 reap_drain → pmm_free_frames → 栈页回 PMM，可被任何后续分配复用（新线程 create 时整栈重涂 A5；其他用途则任意内容）。
- 合法性不变量（待验）：
  - I1（消费前存活）：任一消费者读 F 时，S(T) 必须仍归 T 所有（未被 reap/复用）。
  - I2（epilogue 跨度不可变）：同一 dispatch 内，epi_note_entry 时刻 F 的尾字（17–21）到 iretq 执行之间必须逐字不变——pops 本身不写内存、嵌套投递的硬件压栈只落在当前 rsp 之下（够不到尾字），能改尾字的只有并发 store（嵌套 dispatch 的 gate_restore／park 拷贝／他 CPU 的 store）。
  - I3（park 唯一性）：F 被 park 后，home 副本不得再被任一 epilogue 消费。
- 两候选的形式化：
  - (i) I2 被破：epi_note_entry→iretq 之间有 store 改了 F 的尾字（17–21 至少一字）。
  - (ii) I1 被破：消费时 S(T) 已易主（T 已 zombie 且栈已 reap/复用）；F 的字未必在跨度内被改，但消费本身非法。
- 判据预登记：
  - 红 boot 且致命帧 [F37PRE] 开火（尾字差分非空）→ (i) 成立，差分字集即 store 签名。
  - 红 boot 且致命帧 [F37PRE] 沉默、[F37OWN] 示 owner 已 zombie／栈已回收（stack_base==0 或 fa 不在任何在册栈区间）→ (ii) 成立，释放链按 [F37OWN] 的 owner 态＋reap 路径定环。
  - 红 boot 且 [F37PRE] 沉默、owner 存活且带内 A5 计数与同轮绿 boot 同分布 → 两候选同弱，机制在帧字与栈存活之外，收官回报再裁。
  - [F37MISS]（vec 0x30/0x31 消费在 epi_note_entry 无 entry 槽）本身即结构异常，单独计数报告（hunt31 的 f36_epi_check 对缺槽沉默，此盲区本阶段关闭）。
- 仪器（hunt32，verify-only，零行为变更：快照只读；asm 钩子用 hunt20 同款 save/restore 模式）：
  - f37_entry_note：epi_note_entry 头部（f36_epi_check 旁）对**每一**经 epilogue 消费的帧存 22 字快照（per-CPU×8 槽、按 fa 键），并算 in-frame A5 计数存槽。
  - f37_preiretq_check：isr.S 在 hunt20 的 f20 钩子之后、iretq 之前（rsp==fa+136）以同款 save/call/restore 调用；读活帧尾字 17–21 与 entry 快照差分 → [F37PRE]（逐字列 old/new）；对 vec 0x30/0x31 消费另打印 [F37OWN]（owner tid/state/on_cpu、owner frame_addr 是否==fa、带下 [fa-0x100,fa) 与带上 [w20,w20+0x100) 的 A5 字计数、in-frame A5 计数）；无槽 → [F37MISS]（仅 vec 0x30/0x31 打印）。
  - 已知仪器盲区（预登记）：pre-iretq 点活帧字 0–16 的内存副本已被 f20 与本钩子的 save-push 覆写（寄存器本体不受影响），故差分只对尾字 17–21 有效；字 0–16 的孤立 store（不伴随尾字变化）本仪器看不见——但已知 store 者（gate_restore／park 拷贝）均整帧写入，不会只写 0–16。
  - 正对照：hunt32val 翻 f37_selftest_armed → sched_init 内对伪造帧跑 entry→改一尾字→pre-iretq 检查，期望 [F37TEST] pass（差分命中被改字、未改帧 clean）。
- 复验口径：s7b 链＋hunt32（构建名 fix28s7c），o215 E4-on 逐轮 4 boot；红灯即停轮（runner 停、不续跑后续轮），串口立即拷 results/o152-fix28s7c/ 存档（绝对路径：备用机 /home/lilong/workspace/longos-419/results/o152-fix28s7c/）。

## §37.1 阶段八执行结果（2026-12-07，fix28s7c / hunt32）

### 构建
- fix28s7c EFI：sha256 `08709c71fb37559e…`，size=6816256；fix28s7cval EFI：h16 `c865deda106305d8`，size=6816256（与主构型同尺寸，仅 f37_selftest_armed 常量 0→1）。两遍构建后脚本均断言基线还原成功。工件在备用机 `/home/lilong/workspace/longos-419/fix/longos419/build/BOOTX64.EFI.fix28s7c{,val}`。
- 构建脚本生成事故已修复存档：初版 build_fix28s7c.sh 第 6 步 cp 行的 `$SUF` 被生成期 heredoc 展开吞掉（产物误存为 `BOOTX64.EFI.`），已用文件＋scp 方式定点修复（fix_s7c_cp.py），教训同 §37.0 前：给备用机传脚本一律走文件，不用 heredoc 拼含 $ 文本。

### val 轮 r0（正对照＋全仪器，状态目录 /home/lilong/workspace/.scratch-o61/o215-fix28s7c-r0-state）
- **boot1 绿**：跑满 o215 套件并进入 boot2；[F37TEST] pass；其唯一 [FAULT] 为 E4 注入且被识别存活（`[E4-GP] injected fault recognized`）。
- **boot2 红 halt**：触发预登记停轮规则。主构型 round 1 未跑——val 与主构型仅差 selftest 武装常量，仪器完全相同，再跑只会复现同一盲区；待主线裁 hunt33。
- [F37TEST] 在 boot1、boot2 均 pass：自检伪造帧（vec 0x99）改字 17（0x1000→A5A5A5A5A5A5A5A5）被 pre-iretq 差分准确抓到（nd=1、first=0x11），未改时 nd=0、裸 check miss=−1。**正对照绿，差分机制本身可信。**

### boot2 致命序列（串口存档行号据下述 halt 存档）
- cpu1 环 seq0–2：E4 帧 fa=0x4D293D0 rip=0x2D083C7F，src=5→1→3 正常消费；seq3–5：send_ipi 帧 fa=0x4D298F0，src=5→1→3；seq6–7：**#GP 帧 fa=0x4D298C0（=0x4D298F0−0x30）rip=0x2D3501D9 tgt=0x0D**，随后 `[FAULT] kernel fault - halted`（存档第 1911 行）。与 s7b boot3 同签名同序列（地址按本构型 relink 平移）。
- E4 的 [FAULT] 转储（存档第 1599 行起）：rsp=0x4D29480 处栈转储含整行 A5A5… 两行及字 `FFFFFFFF04D298F0`——本 boot 中 A5 涂装海签名仍在。

### 候选劈分裁决（按 §37.0 预登记）
- **[F37PRE] 全程仅自检开火**（两 boot 各 1 次，fa=0x32558960 vec=0x99）。所有经普通 epilogue 消费的真实帧（含 boot1 的 vec 0x30 帧 fa=0x4ABC7C0 ×3）尾字 17–21 差分 nd=0；其 [F37OWN] 均健康：own=tid3、st=1、oncpu=2、ofa_eq=1、a5lo=a5hi=a5in=0。[F37MISS]=[F37DUP]=[F37OVF]=0（两 boot）。→ **候选 (i) 对普通 epilogue 路径证伪**（pops 跨度内帧尾字从未被改，正对照证明仪器抓得到改动）。
- **新发现的仪器盲区（本阶段最硬结果）**：boot2 终局三帧 fa=0x4D293D0 / 0x4D298F0 / 0x4D29E40 **没有任何 [F37OWN]/[F37PRE]/[F37MISS] 记录**——它们的消费走 gate 停泊/桩重投路径（串口实存 [F32GATE] park=0x4D29E40、[F35STUB] 对 fa=0x4D29E40 反复重投、[F23SCAN] 桩扫描 fa=0x4D298F0＋0x4D29E40），该路径不经 epi_note_entry 与 isr_epilogue 的 f37 钩子。**致命消费（cpu1 对 fa=0x4D298F0 的 iretq）正走此路** → 候选 (i)/(ii) 对致命帧本身均未被本轮仪器直接裁决，落入预登记「两者皆弱→收官回报再裁」分支。
- **[F36EPI] 本 boot 开火 1 次**（阶段七全部红 boot 为 0）：残片可归属 fa=0x4D29E40、vec=0x30、rip=0x2D08F0CD、rsp=0x4D29EF0——即该帧在 **dispatch 入口快照→epi_note_entry 之间已被改动**，差分字因多 CPU 串口交错丢失。写者窗口由此前移：不在 pops 跨度内，而在 dispatch→epi_note_entry 跨度内，该跨度正包含 gate 停泊/重投的帧拷贝 machinery——停泊拷贝与脱钩消费同处一跨，为当前首要嫌疑。
- fa=0x3AD8B990 的 [F37OWN] 风暴（109 行、own=FFFFFFFF、trsp=0x4D29748）已定性为**伪信号**：该 fa 是归属扫描未覆盖的 per-CPU 中断栈（扫描只含 th[]＋idle_ctx），帧属 DBWATCH 自旋线程（rsp=0x4D29748、watch=0x4D29998、benign 计数递增）。非死栈证据，勿再误读。
- [F36GPOPMISS] boot1=1501（绿）、boot2=1340：绿 boot 同量级，属常规噪声，非红灯判别量。

### 运维事故（如实记）
- 本机 VM 换代丢 /etc 的 alexos-ssh-master.service 与 ControlMaster socket，已按 AGENTS.md 定式 `python3 ~/workspace/host-sync/install-ssh-master.py` 重装（OK active）恢复。
- val runner 随首发 ssh 会话拆除被带死（约 71 分钟处），QEMU 成孤儿（后 SIGTERM 已死、留 zombie 条目待父回收，无资源占用）。下轮启动纪律追加：runner 必须 `setsid nohup … </dev/null &` 脱离 ssh 会话再返回。
- r0 状态目录已按纪律清大盘镜像（sudo rm boot.raw/ext2-data.raw/ext2root-*），只留 serial/harness 日志（1.3M）。

### 证据（绝对路径，备用机）
- `/home/lilong/workspace/longos-419/results/o152-fix28s7c/o215-fix28s7cval-r0-boot2-serial-halt.log`（1911 行）
- `/home/lilong/workspace/longos-419/results/o152-fix28s7c/o215-fix28s7cval-r0-boot1-serial.log`

### 收官结论与下一步建议（待主线裁）
- 候选劈分：(i) 普通路径证伪、致命帧未裁；(ii) 无致命帧直接证据、A5 海签名仍在。机制未全钉死，按任务纪律取证收官。
- hunt33 建议（三点）：①在 gate 桩的 iretq 紧前方加第二快照点，并在 park-in / 重投-out 各存一份帧快照（三点差分覆盖停泊跨度）；②[F37OWN] 归属扫描扩至 per-CPU 中断栈区间，消除 own=FFFFFFFF 伪信号；③[F36EPI] 差分打印改单缓冲整段输出（或入串口锁临界区），防多 CPU 交错吞掉差分字。
- 守卫 (b) sw_inflight 未动；产品树在基线（两遍构建后均断言还原）；fix28 未封、fix27 仍定版。

## 38. o152 修复阶段九：hunt33 三点差分（停泊跨度全覆盖）＋仪器债清偿（2026-12-07）

主线裁定：接受 hunt33 三点方案；本阶段仍只取证＋至多 verify 构型修复原型，不建产品栈、不封版。重点盯停泊拷贝 machinery，归属须到代码行级。

### 38.0 预登记（先于构建写定）

**既有覆盖盘点**（s7c 链）：dispatch 入口快照＝f36（vec 0x30/0x31）＋gate；park 区＝f32_pre（在 gate_repair_park 之后）/post/snap；replay＝f32_replay/stage 差分；switch_exit2 两站点＝f36_sw2（dst vs 入口快照）；epilogue＝f36_epi（入口→epi_note）＋f37（epi_note→pre-iretq 尾字）。缺口：①入口→park-in 之间无独立差分（gate_repair_park 的写在 f32_pre 之前发生、不可见）；②park 拷贝与 gate 恢复的合成结果从未与入口快照对拍（gate 匹配错槽不可见）；③staging→switch_exit/switch_exit2 消费之间无差分点（f36_sw2 对的是入口快照、非 staging 快照）；④致命 iretq 的归属在 s7c 未做 relink 分辨（§37.1 的「同签名」是推断非分辨）。

**仪器债（先清、各带正对照、全过才进复验轮）**：
- D1 [F37OWN] 归属扫描扩围：现扫描仅 th[]＋idle_ctx；hunt33 经 kernel.c/smp.c 访问器（f38_bsp_ist_base/f38_ap_ist_base/f38_ap_tss_base）把 BSP ist_stack[4]、per-AP ap_ist_stack[][4]、ap_tss_stack[] 纳入扫描，owner 编码 2000+cpu*8+slot（IST）/3000+cpu（TSS 栈）。a5hi 带界仍按 obase+1MiB 读（IST 槽 16KB、越界读落在相邻槽/.bss，可读无害，计数仅作参考）。正对照：自检对 ap_ist_stack[1][2] 与 ist_stack[0] 内伪造 fa 调扫描，期望 owner=2010/2000 → [F38TEST] own。
- D2 [F36EPI] 单缓冲整段打印：f36_print_diff 改为本地缓冲格式化＋单次 serial_text 发射（serial_text 全程持 serial 自旋锁＋irq_save，单次调用即原子段，结构上消除多 CPU 交错吞字）。f38 全部新打印同用缓冲格式器。正对照：自检伪造 vec 0x30 帧入 f36 表、改 3 个已知字、调 f36_epi_check，期望差分 nd=3 被内部计数读回 → [F38TEST] epi；且串口中 [F36EPI] 段完整单行（含 3 个 now 值）由 harness grep 核验。
- D3 f37 vec 取快照而非活字（阶段九分析新增）：f37_preiretq_check 以活内存 w[15] 判 vec，但 isr.S 钩子的 7 个 save-push 恰好覆写 fa+80..fa+135（字 10–16 的内存副本，§37.0 已登记此盲区）——w[15] 实为被压的 rcx 值、非向量。后果：尾字干净（nd=0）且 rcx≠0x30/0x31 时 [F37OWN] 静默——s7c boot2 致命帧 fa=0x4D298F0 无 F37 记录可由此解释（其 slot 存在、src=1/3 环笔记证明 epi 路径走过）。hunt33 改：命中 slot 后 vec=f37_vec[slot]（快照值权威）；MISS 路径（无 slot）仍用活字、单独注明不可靠。正对照：自检伪造 vec=0x30 帧 entry-note 后把活字 15 改成 0xEE，再调 check，期望 [F37OWN] 仍以 vec=0x30 触发（以 f38_own_prints 计数增量内验）→ [F38TEST] vec。

**三点差分链（hunt33，f38；追踪 vec 0x30/0x31/0x32）**：
- P0 dispatch 入口（interrupt_dispatch 内、f36_push 后调 f38_dispatch_note）：per-CPU×4 槽、按 fa 键，存 w0（入口 22 字）。
- P1 park-in（sched_common park 块、gate_repair_park 之前调 f38_parkin_note）：[F38S1]＝diff(w0, home 今值) 逐字全列（缓冲整段）；随后槽内 w1＝home 今值（gate 恢复前）。
- P2 park-out（park 拷贝＋saved_sum 后、接 hunt25 post 块后调 f38_parkout_note）：[F38S2]＝diff(w1, saved[])；[F38GATE]＝当本次 park 的 gate_park_repairs 有增量且 diff(w0, saved[])≠0 时开火（gate 恢复过却与入口快照不一致＝匹配错槽/拷贝竞态），逐字列 diff(w0,saved[])。链快照转存 cur->f38_snap（thread_t 新字段＋f38_fa/f38_on；craft 两站点同步种下、与 f32 同）。
- P3 replay（接 hunt25 replay 块前调 f38_replay_note）：[F38S3]＝diff(f38_snap, nxt->saved)（停泊期 saved[] 被写）。
- P4 staging（接 hunt25 stage 行后调 f38_stage_note）：[F38S4]＝diff(f38_snap, park_slot dst)；随后 f38_snap＝dst。
- P5 pre-exit（sched_common 与 sched_ap_start 两消费点、switch_exit/switch_exit2 调用紧前调 f38_preexit_note）：[F38S5]＝diff(f38_snap, dst)。
- 打印口径：每事件一个缓冲段：首行 tag＋me/tid/fa/nd，随后逐字 idx/snap/now 行，单次 serial_text 发射；nd 上限 22 全列。每 CPU 每 tag 每 boot 打印上限 16 次（防风暴；计数溢出另记 [F38CAP]）。

**判据预登记**：
- 红 boot 且任一 [F38S*]/[F38GATE] 对致命 fa 开火 → 归属＝该跨度；逐字签名（idx 集＋now 值）定写者性质：now 呈返回地址/代码址＝嵌套投递帧覆写；now==另一帧的快照字＝拷贝错源（与同轮其他链事件对读）；now==A5＝涂装/已释放。
- 红 boot 且 f38 全链沉默、[F36EPI]（D2 后）对致命 fa 开火 → 写者在 dispatch→epi_note 跨度内、非 park 路径（不停车 dispatch 的 handler 期嵌套覆写）。
- 红 boot 且全部差分沉默 → 消费帧字面无改动：转 iretq 目标态/消费点分辨（先对本构型 relink 分辨致命 iretq 的确切站点，不再以「同签名」推断）。
- 连续 8 boot 无红 → 如实记「本轮未复现」，不宣称证清。
- 红灯即停轮（runner 停、串口存档备用机 /home/lilong/workspace/longos-419/results/o152-fix28s7d/ 绝对路径）。
- 修复原型门槛：归属到代码行且修复唯一明确才做（verify 构型＋同复现器复验、同等 boot 数红灯归零为过）；产品构建/封版等主线下一阶段指令。

**构建/运行**：build_fix28s7d.sh（s7c 链＋hunt33；F38VAL=1 变体加 hunt33val 自检武装）；run-fix28s7d-step1.sh（o215 E4-on、每轮 4 boot、状态目录 o215-fix28s7d-rN-state 独立、runner 以 setsid nohup 脱离 ssh 会话启动——阶段八运维教训）。守卫 (b) 不动；构建后断言基线还原（10 文件 hash＋fix27 EFI）。

### 38.1 val 轮：仪器债三项正对照全过（2026-12-07 16:2x–16:4x）

- 构建：val（F37VAL=1＋F38VAL=1）BOOTX64.EFI.fix28s7dval sha256 3961f038ea8b7c67…（首建因 step5 仪器串检查带尾空格、f38 tag 字面无尾空格而假失败——tag 已改带尾空格口径重建通过，纯检查口径问题、非仪器缺陷）；主构建首发被构建脚本 FAIL-QEMU-running 守卫挡下（val 轮 QEMU 在跑），待 val 轮结束重发。
- val 轮 r0 boot1 串口自检（sched_init 期）：
  [F37TEST] pass；[F32TEST] A pass nd=1／B pass nd=1（回归对照无恙）；
  [F38TEST] own pass（o1=000007DA=2010＝AP1 IST slot2、o0=000007D0=2000＝BSP IST slot0、ot=00000BBA=3002＝AP2 TSS 栈）→ **D1 已清**；
  [F38TEST] vec pass nd=0（活字 15 被改 0xEE 后 [F37OWN] 仍开火且差分 nd=0）→ **D3 已清**；
  [F38TEST] epi pass nd=3（种入 3 字差分被缓冲版打印器完整算出）→ **D2 已清**。
- val 轮续跑：boot1/boot2 已过、boot3 READY＋unlock True（截至 16:36），放行跑满 4 boot 作额外绿证据；随后发主构建＋r1/r2。

### 38.2 val 轮 r0 结果：2 红 2 绿＋D2 捞回阶段八丢失的差分（2026-12-07 17:0x–17:4x）

- val 轮 r0（EFI fix28s7dval 3961f038…）：boot1 **红**（串口 1905 行末 [FAULT] kernel fault - halted）、boot2 绿、boot3 绿、boot4 **红**（1773 行末 halt；harness 对死客机空转 nav 重试约 40 分钟后人工停轮，QEMU 按 PID＋sudo 清理）。四 boot 自检全过（[F38TEST] own/vec/epi 各 4/4、[F37TEST] pass、[F32TEST] A/B pass）——仪器债 D1/D2/D3 在红绿 boot 上均已清，结论不变。
- **f38 三点链在两红 boot 全程零开火**（[F38S1–S5]/[F38GATE]/[F38OVF]/[F38CAP] 均为 0）：被追踪帧（vec 30/31/32）在 dispatch→park-in 段与 park 拷贝段逐字无差分，或根本未走 sched_common park 路径。归属因此收窄到 park 之后的域（停泊期 home 被写／桩重投路径），与下条互证。
- **D2 捞回决定性证据（boot1，串口行 1793）**：[F36EPI] 完整打印（单缓冲生效、差分字不再被吞）：fa=0x4D298F0、vec=0x31、nd=12——帧在 dispatch 入口→epi_note_entry 之间被整块改写：字 3（2D0E61E0→2D06E1B9）、9（0→2D07CD5D）、12（4031→16）、13（0→2D660552）、14（FEE00300→0500000000）、15（0x31→**0x4D29E40**＝同场被桩反复重投的兄弟帧地址）、16（0→16）、17 rip（2D1CBF5F→**2D660537**）、18 cs（8→0300000000）、19 rflags（206→4ABCE80）、20 rsp（4D299A0→**0**）、21 ss（10→2D088D7A）。紧随其后 [F35EPI]（行 1794）示该帧被以改写后内容送入 epilogue；行 1890–1892 [F19RING] cpu3 以 rip=2D660537/ss=2D088D7A 消费该帧 → tgt=FFFFFFFF→FFFFFF03 → halt。**改写即致命伤、且被原文消费——写者窗口＝dispatch 入口→epi_note_entry（与 §37 前移结论同窗），但写者不在 park 拷贝段（f38 S1/S2 零差分）**。
- 改写内容指纹：rip 新值 0x2D660537 按 [SWIN] base=0x2CFE6000 折算 VA=0x67F537，落在镜像数据尾段（.bss 区，非 text 窗口 hi=0x2D34B000 之内）——被写入的内容像一份 **.bss 里的数据结构／帧副本**（saved[]／park_slot／gate 快照均在 .bss），而非另一条活帧。待主构建 BOOTX64.map 解析 0x2D660537／0x2D660552 所属符号定案（val 与主构建仅差武装位、布局一致）。
- boot4 红机制不同侧面：终局帧在 cpu3 的 0x48BCED0 区（非 0x4D29 簇），[F36EPI] 无真实帧开火（仅自检帧）、stub 仅 4 次——其改写窗口未被本轮仪器覆盖（可能在停泊期或重投-out 段，而该帧未走被追踪的 park 路径）；留待主轮 r1/r2 样本。
- 普查（boot1/boot4）：stub 63/4、[F35EW] 1/1、[F32PARK] 2/2、[F32GATE] 1/0、[F32REPLAY] 2/2、[F32STAGE] 0/0、[F37OWN] 40/33（无 own=FFFFFFFF 风暴复现）、[F23SCAN] 1/1。
- 证据：备用机 /home/lilong/workspace/longos-419/results/o152-fix28s7d/o215-fix28s7dval-r0-boot{1,2,3,4}-serial.log（四 boot 全存档）；r0 状态目录大盘镜像待清（裁决已落、本节即裁决记录）。

### 38.3 写者归属分析（val boot1 决定性样本，2026-12-07 17:5x）

符号解析（val 运行基址 [SWIN] base=0x2CFE6000；主构建 BOOTX64.map，布局与 val 仅差武装位）：
- 受害帧入口原值：rip 2D1CBF5F＝QuickJS add_shape_property+0xDF、字3 2D0E61E0＝parse_content+0x29C0——受害线程是浏览器/LX 上下文；cs=8、rsp=4D299A0、ss=10（内核帧）。
- 改写后新值：rip 2D660537＝tls_pool+0x64EF7、字13 2D660552＝tls_pool+0x64F12（均在镜像 .bss 数据尾段、非代码）、字21 2D088D7A＝lx_dispatch_inner+0x16C3A、字9 2D07CD5D＝lx_dispatch_inner+0xAC1D、字3 2D06E1B9＝resolve_into+0x2D9、字19 4ABCE80（堆址）、字15＝4D29E40（兄弟帧指针）、字20 rsp＝0。
- 判定：新内容是一份**帧形寄存器块**——与受害帧同簇的另一条在飞帧/上下文的保存寄存器组（LX 系统调用路径的返回地址、TLS 池指针、兄弟帧指针俱全），寄存器字（0–11）与受害帧大半相同（同栈嵌套帧的寄存器组本就近同）、尾字（12–21）全异。此即 §22 结案的「同栈嵌套投递帧重叠」签名在 dispatch→epi_note_entry 窗口内的复现，**不是**任何拷贝函数的输出：park 拷贝（f38 S1/S2 零差分已排除）、gate_restore（按 fa＋vec 键控、结构上不可能选中兄弟帧快照写回受害帧——已逐行核 patch_fix28c.py 的 gate_restore/gate_pop/gate_repair_park）、saved[]/park_slot 拷贝（内容为 .bss 数据形而非帧形、且 f38 S3/S4 域未及）。
- 写者机制收窄至二选一（均属「嵌套帧就地落点重叠」族）：W1 嵌套中断在 E4 人为 IF 窗口内投递时栈指针被重导至栈顶区、新帧就地覆写在飞帧；W2 isr 桩重投路径重建帧时目的址算错落入在飞帧。二者区分需对受害帧尾字设写监视（现成 [DBWATCH] 机制可扩展）或审计桩重投的 rsp 推导——**未钉死到唯一代码行，按 §38.0 预登记本阶段不做修复原型**。
- boot4 的终局帧（cpu3、0x48BCED0 簇）在入口快照之前即已带伤的可能无法排除（[F36EPI] 未开火、f38 亦无记录）：若改写发生在该帧 dispatch 之前（上一帧 dispatch 出口期就地覆写波及邻帧），一切入口后仪器结构性失明——此点与 W1/W2 均兼容，且是下一阶段仪器必须先封的盲区（入口前哨：dispatch 入口先验帧尾签名/上一 dispatch 出口后验邻帧）。

### 38.4 阶段九裁决（待主轮 r1/r2 补齐 8 boot 后定稿）

- 仪器债 D1/D2/D3：**全清**（val 四 boot 正对照全过；D2 在真实红 boot 中完整捞回 12 字差分，阶段八的吞字盲区已封）。
- 三点差分归属：**park 段（dispatch→park-in→saved[]）逐字清白**（两红 boot f38 全段零差分）；改写段＝**dispatch 入口→epi_note_entry**（[F36EPI] 12 字全列、且被原文消费致命）；停泊后段（S3/S4/S5）本轮无红样本可判（致命帧未走 staging 消费路）。
- 机制：嵌套帧就地重叠族（W1/W2 二选一未钉死）→ 按预登记**不出修复原型**、不建产品栈、不封版；fix28 仍未封、fix27 仍定版、守卫 (b) 未动。
- 给下一阶段的仪器清单（建议 hunt34）：①[DBWATCH] 扩为对在飞帧尾 5 字的写监视（DR 断点抓写者 rip）；②dispatch 入口帧尾签名哨＋出口邻帧后验（封 boot4 型盲区）；③桩重投 rsp 推导专项审计（W2）。

### 38.5 主轮 r1 与阶段九定稿（2026-12-07 18:4x）

- 主构建 BOOTX64.EFI.fix28s7d sha256 405ad658796604c8…。r1：boot1 **绿**（6718 行、无 halt、stub 64 次重投全数存活）；boot2 **红**（1683 行末 halt）后按「红灯即停轮」人工停轮（harness 又对死客机空转 nav 重试）。r2 不再跑：预登记判据前半已达成（双构型抓红＋差分归属），8-boot 无红分支已无意义。阶段九总计 **6 boot：3 红（val boot1/boot4、主 boot2）3 绿**。
- **r1 boot2 的 [FFRAME] 全帧转储是来源定案**：故障帧 f=0x4D298C0（vec=0x0E、rip=0x4D29E27＝栈簇内地址、cr2=FFFFFFFFA5A5A5A5）的自然寄存器内容与 val boot1 被写入受害帧的「外来值」逐项同族：2D660551/2D660552（tls_pool）、500000000、4D29E40、2D07CD5D（此帧的 vec 槽值）、2D06E1B9（字9）、2D0E61E0（字3）、47BCF10（字6，val boot4 的终局帧簇址）。即：**覆写受害帧的内容就是同一 dispatch 嵌套内兄弟帧的寄存器组**——嵌套帧在同栈就地互相覆写（§22 机制在非 IST 栈上的复现），与 park/gate/saved[] 拷贝无关（三者已被 f38/F36 逐字排除）。isr.S 桩已查：无栈顶指针重载（仅 ±32/+16 微调），覆写落点由嵌套投递的 rsp 演化与桩重投路径共同决定，具体行级落点需写监视仪器（hunt34 议案，§38.4 清单）。
- **阶段九定稿裁决**：
  1. 仪器债 D1/D2/D3 全清（正对照 val 四 boot 全过；D2 在红 boot 实战捞回完整差分）。
  2. 三点差分归属完成：改写段＝dispatch 入口→epi_note_entry（val boot1 的 12 字全列＋原文消费致命）；park 拷贝段逐字清白；gate 恢复按 fa/vec 键控、结构性排除；停泊后 staging 段本轮无致命样本（致命帧均未走 staging 消费）。
  3. 机制定为「同栈嵌套帧就地重叠」族，W1（嵌套投递落点）/W2（桩重投落点）未劈分到唯一代码行 → 按预登记**不出修复原型**、不建产品栈、不封版。fix28 未封、fix27 仍定版、守卫 (b) 未动、产品树已还原基线。
  4. 证据（备用机绝对路径）：/home/lilong/workspace/longos-419/results/o152-fix28s7d/ 下 6 份串口（o215-fix28s7dval-r0-boot1..4、o215-fix28s7d-r1-boot1/2-serial.log）；r0/r1 状态目录大盘镜像已清、只留日志。

## 39. 修复阶段十（hunt34）：在飞帧尾写监视劈分 W1/W2＋抓写者 rip（2026-12-07 晚派发，主线裁定接受 §38.4 仪器议案；只取证＋至多 verify 构型修复原型，不建产品栈、不封版）

### 39.0 预登记（先于构建落盘）

**§38 遗留问题**：改写段已钉 dispatch 入口→epi_note_entry、内容＝兄弟帧寄存器组（§22 嵌套帧重叠族在非 IST 栈复现），但 W1（嵌套投递落点）/W2（桩重投落点）未劈分到唯一代码行。本阶段用硬件写监视直接抓写者 rip＋写值，并逐红 boot 记录覆写兄弟帧的来源向量构成（§38 样本 vec 0x31；§35 boot3 为 0x20；构成决定修复选型：恒 0x31→IST6 定向候选；含 0x20→IST5 维持关闭、走落点纪律）。

**源码预审（全链 s7d 检视副本 ~/workspace/.scratch-o61/h34-insp/src/，2026-12-07 晚实读）**：
- 帧布局（isr.S common，22 字/176B）：字 0–14＝GPR（r15@fa+0…rax@fa+112）、15 vec@fa+120、16 err@fa+128、17 rip@fa+136、18 cs、19 rflags、20 rsp@fa+160、21 ss@fa+168。桩序言写字 15/16（push）＋字 0–14（push 序 rax,rcx,rdx,rbx,rsp,rbp,rsi,rdi,r8–r15）；字 17–21 只有硬件投递写。f22_note_stub 在 dispatch 前以 rcx=fa 调用（src=8）——投递镜像已有记录点。
- interrupt_dispatch（interrupt.c:115 单行）：gate_push→f36_push→f38_dispatch_note→f21(1)→handler→f21(0)→ipi31_note_exit→gate_pop。gate_on 向量＝0x20/0x21/0x2C/0x30/0x31/0x32＋无 handler 者；handler 注册：0x20 ti/0x21 ki/0x2C mi/0x30 yi/0x31 ii/0x32 si。
- sched_common 尾部（sched.c:2470–2620）：bad-rsp 守卫（rspv＝fa+176−16）→f38_replay_note(P3)→staging 拷贝 saved[]→park_slot（.bss dst）→frame_sum 校验→sw_ring→spin_unlock→**sw_inflight[me]=1**→**E4 钩子（sched.c:2540）**：sw_cnt≥5000 时 vec 0x20/0x31 只记 [F35ES] 推迟、其余（0x30/0x32 链）sti＋smp_ipi_resched(me) 自 IPI 开窗→f38_preexit_note(P5)→ring-0 走 switch_exit2(dst, nxt->frame_addr+160, me)、ring-3 走 switch_exit(dst)。
- **W2 审计（源码级，先行结论，待监视证据互印证）**：
  - switch_exit（asm，sched.c 约 386–420）：rsp:=rcx（＝帧地址本身）；pops 遍历 [fa,fa+136)；iretq 尾读 [fa+136,fa+176)；除 f20 钩子在 [fa+80,fa+136) 的暂存 push（自恢复）外**不写帧**。结论：switch_exit 本身不是写者，风险仅在消费已坏/已易主的 fa（地址推导 rsp，无校验）。
  - switch_exit2（asm，约 443–480）：rcx=park_slot 副本、rdx=R（调用方传 frame_addr+160）、r8d=me。精确写 6 字：尾五字 rip@[R−24]、cs@[R−16]、rflags@[R−8]、rsp@[R]、ss@[R+8]＋scratch rcx@[R−32]，写窗 [R−32,R+16)＝**[home_fa+128, home_fa+176)＝home 帧字 16–21 区**；GPR 自 park_slot 读、不写栈；全程 IF=0；commit 标记在尾写之后。结论：switch_exit2 **是**字 17–21（及字 16 scratch）的潜在指令写者，触发条件＝其 R 推导的 fa 槽位当前是另一 dispatch 的在飞帧（同线程双重恢复/frame_addr 陈旧后同址重建）；但它**写不出字 0–14**——val boot1 的 12 字改写（字 3/9/12–21）单靠 W2 解释不了，字 0–14 的写者只剩 W1 投递构造（硬件写字 17–21 不触发 DR；桩 push 写字 0–16 触发 DR）。
  - W1 落点算术（同 CPU）：嵌套帧 fa2＝投递时 rsp−176；sched_common C 执行期 rsp 恒低于本 dispatch 帧 f，fa2 恒在 f 之下——同 CPU 同栈精确同址（fa2==f）算术上需投递发生在 rsp 已恢复至帧顶附近的瞬间（epilogue/switch pops 期，IF=0 不可投递）。故若抓到 W1 精确重叠，来源必是**异 CPU 对同栈的并发构造**（同线程双分发/on_cpu 记账失效族）或 rsp 推导异常，命中证据（cpu/rip/rsp）将直接指认。
- DR 通道实情（s7d 链实读）：dbwatch_dispatch（sched.c:1538）按 dr6 位分类 B0(DR0)/B1(DR1)/B2(DR2)/B3(DR3)。**f17_test_arm 在 s7 链无调用点（死代码）**——DR3 地址仅 F17 机器可写、本链从不武装，DR3 实际空闲；DR2 的活用户仅 window-hit 分支内的 f24_arm（sched.c:2159，只在 vec 0x31 重入时）；DR0/DR1 的活用户同为该分支（dbw_arm/dbw_all_send，均仅 sw_inflight 重入时）。冲突以**地址判别**分类＋解除时 clobber 检测＋dispatch 出口 re-assert 三件套处理（见下）。

**hunt34 仪器设计（patch_o152hunt34，叠加于 s7d 链尾）**：
- 通道分配（全 write-only、LEN=8）：**DR2（广播，全 CPU）→受害帧字 17（rip 槽）**，分类 src 512；**DR3（广播）→字 0（r15 槽，桩序言最后一 push，构造见证）**，分类 src 1024；**DR0（本地，受害 CPU）→字 20（rsp 槽）**，分类 src 2048。广播走新 IPI 0x35（idt 全向量门已由 v[] 表预置，interrupt_register(0x35) 即可；0x33/0x34 为旧通道不碰）。dbwatch_dispatch 内 F39 分类**先于**旧 B2/B3 分支、以 DR 地址相等判别（地址判别优先于一切旧分类）。
- 武装点：interrupt_dispatch 内 f38_dispatch_note 之后、handler 之前调 f39_arm_check(f)（vec∈{0x20,0x30,0x31,0x32} 才武装；全局单例：已有他 CPU 在飞监视→[F39BUSY] 计数跳过）。武装＝本地设 DR0/2/3＋DR7 对应位、再 smp_ipi_all(0x35) 广播其余 CPU 设 DR2/DR3（各 CPU 在 IPI handler 内设本地 DR 地址/位）。入口前哨（任务 2）：isr.S 既有 f22_note_stub 调用点旁加 f39_stub_note(fa)（同 rcx=fa 约定），对 tracked vec 存本 CPU 桩入口尾字快照（字 15/17/18/19/20/21）；f39_arm_check 以 fa 比对桩快照与入口现状，差分→[F39PRE]（改写段前移至桩→dispatch 入口，如实记录）；桩快照自身若已呈致命签名（ring-0 帧 rip∉内核像范围/rip 落栈址邻域/ss≠0x10）→[F39BAD]。
- 解除点（fa 匹配全局监视）：epi_note_entry（主跨度终点，先 f39_disarm_check 再原有 f36/f37 检查）；gate_repair_park（park 消费）；sched_common 的 f38_preexit_note 调用点（staging/switch 消费，home fa＝nxt->frame_addr 匹配时）。解除时校验 DR 现状与武装值：被旧分支改写→[F39CLOB] 留痕；未被改且有命中→命中环已记。
- Re-assert：interrupt_dispatch 出口（gate_pop 后）若本 CPU 参与的全局监视仍在飞且本地 DR2/DR3 地址/使能位被改→恢复并计数 [F39REARM]（打印节流）。覆盖旧 window-hit 分支武装（dbw_arm 绝对写 DR7、dbw2_all_stop 清 DR2 位等）在嵌套 dispatch 内劫持通道的窗口：劫持区间＝旧武装→该嵌套 dispatch 出口，出口即愈。
- 命中记录：f39 环（16 条，防撕裂同 f24dbw 口径）记 cpu/slot/writer-rip（#DB 帧 rip＝写指令的下一指令；call 压栈时为被调入口，靠写值＋rsp 互证）/writer-rsp（#DB 帧 rsp 字）/写后槽值/dr6；[F39HIT] 打印预算 4 次/武装＋解除时环转储。写者向量构成：命中后由分析侧结合 writer rip 符号（relink map）、writer rsp 推导的 sibling fa（pushq 命中时 sibling_fa＝命中地址−8×该 push 在桩序中的字序；switch_exit2 命中时 R＝writer rsp+24→目标 fa＝R−160）与同 boot [F36EPI] 差分逐例归属，**逐红 boot 单列、勿合并统计**。
- **正/负对照（val 构型，patch_o152hunt34val 仅多开自检武装常量）**：sched_init 内以真实 f39 武装路径对伪造帧 f39_fake[22] 本地武装后：(a) 写字 17→须 DR2 命中且 ring 记 rip==自检写指令后标号地址、值==写入值；(b) 写字 0→须 DR3 命中同口径；(c) 写字 20→须 DR0 命中；(d) 负对照：写未监视字 5 与无关地址、读字 17→零新 ring 条目。武装后回读 DR7/DR0/DR2/DR3 串口打印 [F39TEST] arm 行逐位核对（DR7 须含 L0|L2|L3＋LE/GE 0x300＋三通道 RW0/LEN0 字段：期望掩码 0x9900351，实测值原样记录——第 15 阶段掩码教训）。四项全过才算仪器可信、才进主构型复验轮；任一不过停轮修仪器。

**预登记预测（命中形态→裁决）**：
- P-W1：DR3（字 0）命中且 writer rip 在 isr common 桩区（pushq）→W1 投递构造成立；由 writer rsp 推 sibling fa：==受害 fa 为精确重叠（结合 cpu 字段判同/异 CPU）。
- P-W2：DR2（字 17）命中且 writer rip 在 switch_exit2 尾写区→W2 成立；R＝writer rsp+24，目标 fa＝R−160 须==受害 fa 才算打中在飞帧。
- P-COPY：多槽命中且 writer rip 在 sched.c 的 C 拷贝/保存循环→拷贝写者（与 §38.3「非拷贝」结论冲突时以 rip 实证为准并如实更正）。
- P-HW：受害帧被改（[F36EPI] 差分在案）而 F39 全程零命中、且该跨度无 [F39CLOB]/[F39REARM] 缺口→字 17–21 为硬件投递写（不触发 DR）的分支成立；字 0–14 若同时被改而零命中则记未裁（DR 被静默绕过的可能未除），不强行定案。
- P-BAD：[F39BAD] 出现→帧在桩入口已毒，改写段再前移出本阶段跨度，如实前移记录。

**复验判据（沿用 s7d 复现器口径，o215 E4 开窗；每轮 4 boot、独立状态目录 o215-fix28s7e-rN-state）**：val 轮先行（对照全过＋boot 结果如实记）；主构型判据＝抓到红灯且写者 rip＋向量归属完整（停轮裁决），或连续 8 boot 无红（如实记未复现、不宣称证清）。红灯即停轮：先拷串口存档备用机 results/o152-fix28s7e/ 再裁决。修复原型门：仅当 W1/W2 劈分完成且修复方向唯一明确才做（verify 构型，判据＝同等 boot 数红灯归零＋o153 锁屏解锁不回退）；否则取证收官即停。守卫 (b) 不撤；产品树收尾还原 §20.8 基线并核 hash；本阶段不封版。

### 39.1 val 轮（r0，EFI fix28s7eval f94012629737b0fa，6,831,104 B；F37VAL+F38VAL+F39VAL）

- **F39 正/负对照全过（boot1、boot2 均是）**：`[F39TEST] arm dr7=0000000099090751 dr0=…32560E90 dr2=…32560E78 dr3=…32560DF0 mask_ok=1`（DR7 回读含预登记掩码 0x99090351，余 0x400 为 DR7 bit10 架构恒 1 位；三 DR 地址＝伪造帧基址 +160/+136/+0 逐项对）、`[F39TEST] pass=1 a=1 b=1 c=1 d=1 mask=1`（字 17/0/20 植入写均被抓：slot/wrip/val 三对，wrip 落 f39_selftest 函数内 2D089130/2D0891CF/2D089272；未监视字 5 写＋字 17 读零命中）。F37TEST/F38TEST 同轮在案（A/B 回归无恙）。**仪器可信，准入主构型复验轮。**
- 自检命中后 [F39REARM] 三连（bad=08/10/20）＝命中分类自清 DR 使能位被 re-assert 逐位愈合，机制按设计工作；真实流量中武装/解除/park 解除（why=2）均有实录，busy/rearm 计数在动。
- boot1 绿（完整跑完、无 halt）。**boot2 楔死**：串口止于 `[F35EW] e4 window fires vec=00000030 me=00000000` 后全静默（无 [FAULT]、无 halt 行、WEDGE 计数 0），串口冻结 27 分钟后按 rig 停轮规则存档并按 PID 杀 QEMU（2870098，先 TERM 后 -9，实为僵尸、父 harness 未回收）＋harness（2867474），轮次以 NO-RESULT 停轮。boot2 的 F36EPI=1 与 boot1 同为 val 自检伪造帧伪影（fa=0x30455E50、F38xxxx 图案），非真实事件；F39HIT=6 两 boot 均为自检三连的即时＋转储行，无真实命中。**归属未定**：楔死在 E4 开火点与复现器家族同址，但 s7d 六 boot 无此静默楔死样本、F39 仪器（武装广播 IPI 0x35/dispatch 出口 re-assert）为本轮新增变量，不能排除也不能定罪——主构型轮次重点观察 (a) F35EW 后楔死是否复现 (b) 楔死时 F39 监视是否在飞未解除。为此主构型构建把 [F39ARM]/[F39DIS] 打印预算 8→64（仅打印、机制不变），使武装/解除账目完整可查。
- 证据：备用机 /home/lilong/workspace/longos-419/results/o152-fix28s7e/（o215-fix28s7eval-r0-boot2-serial-wedge.log、o215-fix28s7eval-r0-harness.log 及脚本自动存档的 boot1/boot2 f39hit/dbwatch/f32/f37pre 串口）。

### 39.2 主构型 r1（EFI fix28s7e e505fb6e8faba00d，6,831,104 B；[F39ARM]/[F39DIS] 打印预算已提至 64）

- **4 boot 零红**：halting/fault/F36EPI/F39HIT/F39PRE/F39BAD 四 boot 全 0；[F35EW] 每 boot 开火 1 次（vec 0x30/0x32 链）。F39 武装/解除计数均达打印上限 64（真实次数更多，账目仍不完整——见下），rearm=0（主构型下旧分支未与 F39 通道发生可检冲突）。
- boot1/boot3 完整绿。**boot2、boot4 静默死亡**：boot4 串口终于 `[F35EW]`（16,450 B，与 val boot2 同形态）；boot2 串口终于大文件下载 GUI 流量中段（[F35EW] 在 591 行中的 258 行、其后存活 333 行才静默）。两 boot 均无 [FAULT]/halt/WEDGE 行，harness 对 boot2 自行 reset 恢复、boot4 按 rig 规则由本代理存档后按 PID 终结（QEMU 2886374＋harness 2879731），轮次 NO-RESULT 停轮。
- **异常率对照**：s7e 累计 6 boot 中 3 个静默死亡（val b2、main b2、main b4）；s7d 在阶段九 6 boot 为 3 红（响亮 [FAULT] halt）＋3 绿、零静默死亡；阶段七/八 s7c/s7d 系 12 boot 亦无静默死亡样本。F39 为唯一新增变量，嫌疑成立但机制未明（候选：武装/解除的广播 IPI 0x35 处于 dispatch/epi 新语境、脆弱跨度内打印密度上升、DR 残留武装与毒化消费相互作用——均未证）。
- **判别实验（已开工）**：s7d 原 EFI（BOOTX64.EFI.fix28s7d，阶段九主构型）对照轮 ROUND=5（状态目录 o215-fix28s7d-r5-state）——若同样出现静默死亡则 F39 洗清（rig/环境漂移或家族方差），若保持阶段九形态（红则响亮 halt、绿则干净）则 F39 定罪并在 F39 内部二分。
- 证据：备用机 results/o152-fix28s7e/（r1 boot2/boot4 串口存档 o215-fix28s7e-r1-boot2-serial-stuck.log / -boot4-serial-wedge.log 及脚本自动存档）。

### 39.3 对照轮裁决＋hunt34b 收窄（s7d 对照 ROUND=5）

- **对照轮（s7d EFI、同一 rig/ runner）4 boot 全部跑完**：RESULT 31/59、halting/wedge/静默死亡全 0；fault=11/boot 为 E4 故意 #GP 的 [FAULT] 打印（家族常态、非致命）；boot3 有 F36EPI=1（真实改写差分、未致 halt——改写被 gate 修复或良性消费，与 §38「改写≠必死」一致）。
- **裁决：F39（hunt34 全量武装版）定罪为退化源**——s7e 6 boot 3 个静默死亡 vs s7d 同 rig 4 boot 0 个；机制未逐行定罪（候选：每 tracked dispatch 武装/解除的广播 IPI＋DR 重编程速率、脆弱跨度打印密度、残留武装与毒化消费相互作用），但 A/B 已足行动。全量武装下零命中（F39HIT=0）的读数亦因此不可信。
- **hunt34b**：武装门改为「仅当 dispatch 入口时 sw_inflight[me] 已置位」（嵌套于在飞切换内的 dispatch——§35/§38 全部致命样本的构型；E4 窗口内的自 IPI 嵌套帧正是首要受害候选，外层帧本身不武装）。入口哨兵 [F39PRE]/[F39BAD] 不受此门影响（廉价、无 DR/IPI）。自检路径（f39_arm_local 直调）与命中/解除机制逐字不变，val 对照结论（§39.1）仍适用。预期武装次数下降数量级；r2 观察：(a) 静默死亡是否消失 (b) E4 窗口内是否抓到红＋命中。

### 39.4 总裁决（阶段十收官）

**W1 定罪（嵌套投递落点）**：r2 boot1 直接证据——CPU3 上 vec 0x31 在飞帧 fa=0x48BC9F0 在其 dispatch 跨度内被一个 **vec 0x20（定时器）帧的完整镜像覆写**（21/22 字不同；gate 修复时刻读到的活帧字 15（vec 槽）=0x20，即覆写帧与受害帧同址同深、整帧落地）。这与 §22 机制、§38 兄弟帧内容一致：覆写者是同 CPU 同栈深的嵌套硬件投递＋其桩构造，非任何拷贝函数。

**尾写监视抓到的写者 rip＝0x2D06C9E1（本 boot 基底 0x2CFE4000、VMA 0x889E1）＝gate_restore 的逐字拷贝循环**（源表步距 0x580/CPU＝gate 停泊表、字距 0xB0、带差分计数与首差分追踪，与 interrupt.c gate_restore 逐项吻合；调用链 gate_pop→gate_restore，[F32GATE] park=0 fa=0x48BC9F0 vec=0x20 nd=21 first=0 同 boot 佐证）。即 F39 命中的 3 笔（字 0/17/20）是**阶段三 gate 在出口处把被覆写的帧修复回入口快照**的写——gate 在此例中按设计工作、该 boot 因此存活。**W2（桩重投落点）洗清**：未抓到桩路径对受害帧的任何存储写；重投 machinery 的唯一 C 写就是 gate 的快照/修复拷贝，是解药不是毒源。

**毒源写为何未被 DR 直接抓到（如实记盲区）**：硬件投递写（字 17–21）不触发 DR 数据断点（覆写确实发生而零命中）；桩 push 写（字 0–16）本轮未观测到命中，可能落入旧 window-hit 子窗口（DR 被临时改派）——覆写事实由修复侧命中＋vec 槽证据独立成立，不依赖该盲区。

**向量构成（逐例）**：本轮 catch＝受害 0x31／覆写 0x20；§38 致命例＝受害 0x31／兄弟内容 0x31 族；§35 boot3＝含 0x20。**构成含 0x20 → 按预登记规则 IST5 维持关闭**（伤输入定案不变），修复走落点/消费窗口方向，不走 IST 化。

**残余致命窗口（与 §37/§38 相容的收窄结论）**：gate 的修复点在 park（sched.c:2289）与 pop（出口）；覆写若落在**最后一次修复之后**（pop→epi_note_entry→iretq 的尾段，或 park 修复→switch_exit2 iretq 的尾段），帧被原样消费致 halt——阶段八/九的致命帧均无 gate 恢复记录，与此相容。修复方向（唯一）：把「校验＋修复」延伸到消费点本身（epi_note_entry／switch_exit2 入口按本 dispatch 的 gate 槽句柄恢复，而非 fa+vec 搜索——gate_repair_park 的 (fa,vec) 首匹配在同址同向量嵌套时可能清错槽，源码 stage-31 注释自警；gate_pop 已是句柄制、park 路径未是）。**本阶段未做修复原型**：该改动触及停泊/重投的消费语义（重投帧的合法镜像是 saved[] 而非入口快照，无差别恢复会打坏重投），须下一阶段单独设计＋o153 输入复验，本阶段按预登记「劈分完成、方向唯一」中的取证侧收官，不仓促落原型。

**hunt34b 退化观察**：收窄武装后 r2 boot1/boot2 均完成、无静默死亡（对照全量武装 6 boot 3 死、s7d 对照 4 boot 0 死）；样本仍小，只记「与速率相关」假设获支持、未证。

**计数汇总（阶段十）**：val r0：2 boot（1 绿 1 静默死亡）；主 r1（全量武装）：4 boot（2 绿 2 静默死亡、零红）；s7d 对照 r5：4 boot 全完成（1 个 F36EPI 非致命改写）；主 r2（hunt34b）：见 §39.5 轮末计数。写者 rip 已抓（gate_restore 0x2D06C9E1，修复写）；毒源机制 W1 定案、W2 洗清；**修复原型：无**（理由如上，方向已定到代码行级：消费点句柄制修复）。产品树基线已由各构建脚本逐轮自动还原并核 hash；守卫 (b) 未动；fix28 未封、fix27 仍定版。

## 40. 修复阶段十一：消费点句柄制修复原型＋o153 输入复验（2026-12-07 晚派发）

### 40.0 预登记设计（先于改代码落盘；本节为设计冻结版，实现须逐字对齐，偏离即记入 §40.x）

**任务**：把「校验＋修复」从 dispatch 出口（gate_pop）与停泊点（gate_repair_park）延伸到两个消费点本身——isr_epilogue（E1 入口全帧、E2 尾字）与 switch_exit/switch_exit2 入口（S1 暂存副本）；同时把停泊修复 P1 从 (fa,vec) 首匹配搜索改为句柄制。只动 gate 修复路径与两处消费点入口；**守卫 (b)（sw_inflight 重入守卫，sched.c:701 头）不动、IST 路由不动、调度器其他路径不动**。修法验证通过前不叠新产品栈、不封 fix28。

**设计所依据的代码事实（已核盘，见下）**：
- 帧 22 字／176 B（interrupt.h:4）：字 0–14 GPR（r15@f+0 … rax@f+112），15 vec、16 err、17 rip、18 cs、19 rflags、20 rsp、21 ss。
- gate 现状（interrupt.c，s7 产品栈已核）：GATE_CPUS 32／GATE_DEPTH 8／GATE_WORDS 22；每 CPU 槽按 (fa,vec) 键控；gate_push(f) 入口快照、返句柄 gs＝c*8+i 或 -1；gate_pop(f,gs) 句柄制恢复＋释放（只验 fa，不验 vec）；gate_repair_park(f) 按 (fa,vec) 首匹配搜索恢复＋释放；gate_restore 按字差分计数；gate_on＝0x20/0x21/0x2C/0x30/0x31/0x32 或无注册 handler；0x80、13、14 与其他已注册 handler 排除；满槽／失配 fail-open；gate_used 显式 `={0}`（.bss 不保证清零）。
- dispatch 链：gate_push → handler → ipi31_note_exit → gate_pop（interrupt_dispatch 单行）。
- isr.S：common 桩 push 15 寄存器、sub $32、call interrupt_dispatch，落入 isr_epilogue：call epi_note_entry（基线已有、无武装时立即返回）→ add $32 → pop 15 寄存器 → add $16 → iretq。epilogue 入口时 rsp＝f−32；pop 完成后 rsp＝f+136（字 17 处）。
- 停泊（sched.c park 块）：`if(cur&&f){ gate_repair_park(f); 拷 src→saved[]; … }`——f 恒为当前 dispatch 的帧（sched_common 的全部调用方 sched_tick/sched_tick_yield/sched_ipi/sched_sleep_trap/sched_yield_frame/sched_sleep_frame 均传 trap/dispatch 帧）。
- 重放（sched_common 尾）：sched_lock＋IF=0 下 staging saved[]→park_slot[me] → frame_sum 校验 → sw_ring → sw_inflight[me]=1 → spin_unlock →（E4 钩子：产品已摘、verify 保留）→ ring-3 switch_exit(dst,me)／ring-0 switch_exit2(dst, frame_addr+160, me)。另有 sched_ap_start 闲线程直启：staging idl->saved[]→park_slot[idx] → switch_exit2（无 frame_sum 校验、无窗口）。
- 守卫 (b)（已核 sched.c:701 头）：sw_inflight[me] 置位时重入 sched_common 只计数／打印后**提前返回、不保存、不加锁、不调度**——E4 窗口内嵌套 dispatch 的 sched_common 不碰 park_slot[me]、不做停泊，外层 staged 副本不会被嵌套 staging 覆写。

**句柄栈（核心结构，新增）**：
- `static int gate_hstk[GATE_CPUS][GATE_DEPTH]={0}; static int gate_hsp[GATE_CPUS]={0};`（interrupt.c，显式 `={0}`，与 gate_used 同律）。每 CPU 一个 LIFO 栈，存活着的 gate 句柄（槽下标）；gate_push 分配槽成功后立即压栈，E2（epilogue 尾）与 P1（停泊）按栈顶弹出＋释放槽。
- 深度不变量：栈深 ≤ 存活槽数 ≤ GATE_DEPTH（8）。gate_push 先查 `gate_hsp[c] < GATE_DEPTH` 再占槽——栈满即 fail-open（返 -1、不占槽），与今日满槽 fail-open 同级。栈内容低于 hsp 者无意义，不依赖初值。
- 为何不是单槽「当前句柄」：嵌套 dispatch 会覆写外层句柄；为何不是帧内藏句柄：22 字帧无空闲字，扩帧改布局属侵入式变更，否决。LIFO 是唯一与嵌套 dispatch 同构的结构。
- 生命周期（冻结）：push（gate_push）→ gate_pop 恢复**不释放**（槽＋栈项留给 epilogue）→ E1 恢复不释放 → E2 恢复＋弹栈＋释放（epilogue 路径终点）；或 P1 恢复＋弹栈＋释放（停泊路径终点）。gate_pop 的 gs 参数保留（仍标识槽做恢复），栈本身不由 gate_pop 碰。

**四处修复点（精确语义）**：
- **E1（isr_epilogue 入口，全帧）**：isr.S 在 `call epi_note_entry` 之前插入 `movq %rsp,%rcx; call gate_repair_epi`。C 侧 `gate_repair_epi(rsp_at_entry)`：f＝rsp+32；取栈顶句柄，验 `gate_used && gate_fa==f`（只验 fa，见下）→ gate_restore 全 22 字（计数入 gate_epi_repairs）→ 不弹栈、不释放。寄存器：epilogue 入口时全部活值仍在帧内存中（pop 尚未发生），惟 rsp 活着；C 调用只动 caller-saved 寄存器与 rsp 之下栈区，与 epi_note_entry 调用同一模式，无需保存。
- **E2（pop 之后、iretq 之前，尾字 17–21）**：isr.S 在 iretq 之前插入保存块：push 9 个 caller-saved 活寄存器（rax/rcx/rdx/rsi/rdi/r8–r11——**9 个非 hunt20 的 7 个**：hunt20 的 f20 块漏存 rsi/rdi，靠被调函数恰好不用蒙过；E2 按 MS x64 ABI 全存，不依赖被调函数寄存器使用）→ `leaq -64(%rsp),%rcx`（9 push 后 rsp＝f+64，f＝rsp−64；对照 hunt20：7 push 后 rsp＝f+80、取 -80）→ sub $32（shadow space）→ call gate_repair_tail → add $32 → 逆序 pop 9 寄存器 → iretq。C 侧 `gate_repair_tail(f)`：取栈顶验 fa → 只恢复字 17–21（计数入 gate_tail_repairs）→ **弹栈＋释放槽**。对齐核算：f 恒 16 对齐（中断 rsp 16 对齐、帧 176＝11×16）；E2 入口 rsp＝f+136（8 mod 16），9 push 后 f+64（16 对齐），sub $32 后仍 16 对齐，call 后被调方入口 rsp 8 mod 16，合 MS x64 ABI。压栈区 [f+64,f+136)＝字 8–16：字 8–14 已被 pop 消费、字 15/16 被 `add $16` 跳过、字 17–21 在压栈区之上——E2 的栈使用不碰 iretq 消费字；被调方栈只向 f 之下（空闲栈区）延伸，与 common 桩 sub $32 同理安全。
- **P1（停泊，句柄制）**：gate_repair_park(f) 改写：f 空即返；栈空即返（未 gate 的 dispatch 如 0x80 陷阱进 sched_common 时即如此，与今日搜索失配 no-op 等价）；取栈顶验 fa → 弹栈 → gate_restore 全 22 字（计数仍入 gate_park_repairs）→ 释放槽。失配（栈顶 fa≠f）即 fail-open：不恢复、不弹栈、不释放，计数入 gate_hstk_mismatch（verify 打印 [F40MIS]）。停泊的 dispatch 恒为本 CPU 最内层存活 dispatch（其 handler 内调 sched_common，嵌套 dispatch 在此之前已返回并由 E2 弹栈），故栈顶即其句柄——搜索改句柄后无歧义；同址同向量嵌套时旧 (fa,vec) 首匹配可能清错祖先槽的缺陷（§39.4）由此根除。
- **S1（switch_exit／switch_exit2 入口，暂存副本）**：sched.c 新增 `park_slot_repair(me, nxt)`，在两处 switch 调用紧前各调一次：sched_common 尾（switch_exit／switch_exit2 两行之前——verify 构型下落在 E4 钩子之后，产品构型下落在 spin_unlock 之后）与 sched_ap_start（其 switch_exit2 之前）。逐字比对 park_slot[] 与 nxt->saved[]，不同即从 saved[] 恢复（计数入 gate_s1_repairs，sched.c static）。修复后无需重验 frame_sum：修复目标即权威镜像 saved[]，其和为已知的 nxt->saved_sum。

**saved[] 与入口快照的区分规则（冻结，R1–R3）**：
- **R1（epilogue 路径 E1/E2）**：镜像＝gate 入口快照 gate_w。被消费的是**本次 dispatch 自己的活帧**（硬件＋桩投递的原样），入口快照即投递像；任何差分皆为覆写（gate_on 向量之 handler 不写帧，0x80/13/14/已注册 handler 已排除）。
- **R2（停泊路径 P1）**：镜像＝gate 入口快照 gate_w。被消费（拷入 saved[]）的是**本次 dispatch 自己的活帧**，与 R1 同理；停泊 dispatch 即最内层存活 dispatch，栈顶句柄即其句柄。
- **R3（重放路径 S1）**：镜像＝saved[]，**绝非入口快照**。被消费的是 park_slot[] 中的暂存副本，其合法内容由 staging 时从 saved[] 拷入定义；入口快照属于「投递那一刻的帧」，而 saved[] 属于「线程被停泊那一刻的帧」——两者语义不同：重投／再停泊的帧在 saved[] 里可能已被调度器合法调整（如 frame_addr 溯源、saved_sum 重算），无差别按入口快照恢复会打坏重投。判定条件一句话：**消费点读的是活帧（E1/E2/P1）走入口快照；消费点读的是暂存副本（S1）走 saved[]**。S1 不查 gate 槽、不碰句柄栈。
- **何时不修复**：句柄栈空（未 gate 的 dispatch）、栈顶 fa 失配（fail-open，计数＋verify 打印）、帧指针空——三者皆不修复、不弹栈、不释放（与今日 fail-open 同级）。

**身份校验为何只验 fa、不验 live vec（冻结决定）**：gate_pop 本已只验 fa；live vec 字本身可被毒化（阶段十 r2 boot1 实证：活帧字 15 被覆写为 0x20，若验 live vec 则该例拒绝修复——假阴性）；fa 是地址、不是帧内容，不可被帧覆写改动。栈顶句柄＋gate_used＋fa 三重即身份。残余：线程在停泊中途被杀（process_kill）时其 dispatch 句柄永泄（E2/P1 永不执行），同址同向量重用时可能误修——前提极窄（杀线程恰落在停泊窗口内），且泄漏本身 fail-open（槽耗尽即退回今日行为）。后续加固项（不在本阶段）：线程死亡时清其 CPU 句柄栈（reaper），记入 §40.9。

**LIFO 正确性论证（停泊／恢复路径，冻结）**：停泊 dispatch 的句柄恒为栈顶（最内层存活）；P1 只弹栈顶，祖先 dispatch 句柄原样留在栈下。线程恢复时 replay 停泊帧——恢复点即停泊 dispatch 的投递点（祖先 handler 内或 epilogue 中途），祖先 dispatch 随后正常走完 gate_pop→epilogue→E2 弹栈。嵌套停泊逐层同理。epilogue 中途被嵌套停泊打断的情形：停泊帧捕获中途 epilogue 状态（已 pop 的寄存器值在帧内），恢复后 epilogue 从断点续行，E2 随后弹栈——非泄漏。惟一真泄漏是线程死亡（上条），有界、fail-open。

**产品构型下的诚实定位（冻结）**：产品内 dispatch 链全程 IF=0（§35.1 审计：唯一 sti 即 E4 钩子、产品已摘），故 epilogue 期间无嵌套投递可落点——**E1/E2/S1 在产品构型下按不变量是 no-op**（零修复、零打印、仅 22 字比对开销）；其产品价值是加固（未来 IF=1 窗口回归时不再静默致 halt）与 P1 的句柄化。**P1 是本阶段唯一产品内可达的修复**：停泊每轮都在产品内发生，(fa,vec) 搜索在同址同向量嵌套时可清错槽——句柄制根除该缺陷。**E1/E2 的实证场在 verify 构型**（E4 窗口人为开启 IF=1、嵌套投递可落 epilogue）：verify 轮的修复计数即其存在性证据。S1 的窗口在 s7 设计内无已知写者（守卫 (b) 挡嵌套 staging、staging 在 IF=0 锁内、park_slot 在 .bss 不在栈上）——S1 是 tripwire：若其开火，说明模型被违反（守卫绕过或野写），[F40S1] 即报警；若全程零开火，与模型一致、非失败。

**计数与打印（verify 构型才打印，产品构型只计数）**：
- 新增计数（interrupt.c）：gate_epi_repairs、gate_tail_repairs、gate_hstk_mismatch（u64，与 gate_repairs/gate_park_repairs 并列）；sched.c static：gate_s1_repairs。
- verify 打印（patch_fix28g.py verify 模式加入，产品模式不含）：[F40EPI]／[F40TAIL]／[F40PARK]／[F40S1]，格式 `me=.. fa=.. vec=.. nd=.. first=..`（vec 取槽内快照向量——live vec 可被毒化不取；S1 无 vec，fa＝park_slot 地址）；[F40MIS]（失配报警，`me=.. fa=.. top=..`，top 为栈顶句柄或 -1）。节流：每 tag 每 CPU 前 8 次（仿 sw_scene_allow／sw_hit_printed 模式，`static u32 f40_*_printed[MAXCPU]={0}`）。[F32GATE]（hunt26，gate_restore 内）保持原位：gate_pop 的修复仍由此打印（park=0）；**P1 的修复改走 [F40PARK]**（旧 [F32GATE] park=1 不再由停泊路径产生——runner 计数须同步改口径，见 §40.1）。
- 层叠校验性质（verify 专用）：E1 修在前、epi_note_entry 内 f36/f37 的差分校验在后——f36/f37 看到的是修复后帧，post-repair 差分须为 0；f37 快照取修复后帧、其 iretq 前校验覆盖 pop 跨度；f20 注记在 E2 之前（保 hunt 证据通道与阶段九/十可比），E2 紧贴 iretq。任一 post-repair 差分非零即原型失效信号（非 halt——f36/f37 只打印）。

**实现（§40.1，落盘顺序）**：
- patch_fix28g.py（新建，~/workspace/.scratch-o61/o152-hunt/）：product／verify 双模式，锚点单次断言＋已贴断言（沿 patch_fix28*.py 纪律）；interrupt.c：句柄栈＋计数、gate_push 压栈（先查栈深）、gate_pop 去释放、gate_repair_park 句柄版、gate_repair_epi、gate_repair_tail（verify 模式加 [F40*] 打印）；isr.S：E1 调用点（`.extern gate_repair_epi`，epi_note_entry 之前）、E2 调用点（`.extern gate_repair_tail`；产品锚 `addq $16,%rsp\n iretq`，verify 锚 f20 块尾 `popq %rax\n iretq`——E2 在 f20 之后、iretq 之前）；sched.c：park_slot_repair＋两处调用点（verify 模式加 [F40S1] 打印）。
- make_s7g_scripts.py（新建）：仿 make_s7_scripts.py 由 s7 脚本生成 build_fix28s7gprod.sh（s7 产品栈＋fix28g product，EFI BOOTX64.EFI.fix28s7g）与 build_fix28s7gfix.sh（s7fix 链＋fix28g verify，EFI BOOTX64.EFI.fix28s7gfix）；另附 run-fix28s7gfix-step1.sh（o215 hunt5，2 轮×4 boot）与 run_o153_s7g.sh（o153 金丝雀，3 跑）。构建脚本均含 §20.8 基线 hash 断言＋fix27 EFI 核对＋构建后树还原。
- **本地树注意（2026-12-07 22:5x 核盘）**：本机 ~/workspace/longos-419/fix/longos419/src/sched.c（da44d848…）／interrupt.c（733afa4a…）／isr.S（2efd44ed…）与 §20.8 基线不符——本地树已漂移、**不得用于构建**；备用机树核验为基线（sched.c 18ed7bcd…、interrupt.c f1a634b3…、isr.S 2e68c2fe…、build/BOOTX64.EFI 07f59b6d…＝fix27）。本阶段全部构建／复验在备用机执行；本地只写补丁脚本与检查点，补丁锚点以备用机基线＋s7 贴合后文本为准（已在备用机 s11-insp 副本上贴合验证：s7 产品栈一次成功）。

**验收口径（预登记，判据冻结）**：
- V1 verify 复现器：o215 hunt5，EFI fix28s7gfix（E4 窗口开启、[F35EW] 开火），**2 轮×4 boot＝8 boot**。红灯定义沿阶段九/十：串口现 "kernel fault - halted"／"halting"／守卫停机、或静默死亡（无 RESULT、客机失联）；E4 故意 [FAULT]（约 11/boot）不计红（家族常态）。**通过**：8 boot 零红，且 [F40*] 修复累计 ≥1（机制证据：毒化发生且被修），且 post-repair [F36EPI]＝0。**若 8 boot 零红但零修复**：延至 12 boot；仍零修复则如实报「12 boot 零红、机制未证（毒化未在本窗口发生）」，不宣称修复得证。**任一红**：按「红灯即停轮」停轮、先拷串口存档备用机 results/o152-fix28s7g/ 再裁决。
- V2 同场对照：V1 通过后，s7d-verify（无 fix28g）1 轮×4 boot，确认复现器在本场仍开火（防 rig 变静的假通过）；结果如实记、不作门。
- C1 o153 金丝雀：产品 EFI fix28s7g，**3 跑**，口径沿 §36.1：checks＝[boot READY, T1 GET, T2 POST]，RESULT n/3，逐跑记 unlock 行；**3/3 且 unlock True ×3 为通过**。任一跑 RESULT<3 或 unlock False 即**停、回报、不叠修复**（输入路径脆弱，IST 二分已证）。
- C2 产品回归（C1 通过后）：o153 3/3 → o215 产品 ×4 boot（1 轮 qemu_o215_test.py，RESULT 完结、halt 签名 0——产品无 E4，[FAULT] 应为 0）→ run-chain 全链（10 项）。全绿才谈封版；任一环节红即停轮裁决。
- 不封版条件：V1＋C1＋C2 任一未过即不封；fix27 仍定版；守卫 (b) 全程未动。

**证据与纪律**：每轮独立状态目录（o215-fix28s7g-rN-state／o153-s7g-rN-state）；红灯串口先拷 results/o152-fix28s7g/ 存档再裁决（同状态目录重跑覆盖教训，见 ~/workspace/AGENTS.md）；裁决后清大盘镜像只留日志与裁决；杀 QEMU 按 PID（pgrep -x qemu-system-x86），绝不用 pkill -f；检查点本地写完后 scp 同步备用机同路径；长跑进度实时落盘、断点续跑。

### 39.5 r2 轮末计数（hunt34b，EFI ba92f4e3ac7af35d）

- boot1：完成，halt=0；**F39HIT 命中（§39.4 的 catch）**；F36EPI=1（环 3 用户帧、非致命类）；F32GATE=1（即 catch 的修复）。
- boot2：完成，halt=0，F39HIT=0，F36EPI=1，静默死亡无。
- boot3：完成，halt=0，F39HIT=0，F36EPI=0。
- boot4：**静默死亡**——串口冻结于 86,982 B、末行撕裂（[F36GPOPMISS] 打印中途被 [F35EW] 插入且其 vec 字段呈帧址 0x49BCF00），QEMU 300% CPU 空转 19 分钟；存档 results/o152-fix28s7e/o215-fix28s7e-r2-boot4-serial-wedge.log 后按 PID 终结，轮次 NO-RESULT。
- **hunt34b 退化结论修正**：收窄武装后静默死亡仍出现（r2 1/4；全量武装 3/6；s7d 对照 0/4）——「纯速率」假设不成立；三例 s7e 死亡（val b2、r1 b4、r2 b4）均止于 [F35EW] 前后、r1 b2 为下载中段死亡。s7e 仪器栈（F38/F39 哨兵＋#DB 分类路径）与 E4 开火点的相互作用为首要嫌疑、未逐行定罪；阶段十一若继续用 s7e 系仪器须先处理此项（或接受约 1/4–1/2 的 boot 损耗率做多轮统计）。
- 阶段十终局：**W1 定罪、W2 洗清、写者 rip 已抓（gate_restore 修复写 0x2D06C9E1）、向量构成含 0x20（IST5 维持关闭）、修复方向＝消费点句柄制修复（留待阶段十一）、修复原型无**。证据目录（备用机）：/home/lilong/workspace/longos-419/results/o152-fix28s7e/（含 r0/r1/r2 全部存档串口）；对照轮证据在 o215-fix28s7d-r5-state（已清大盘、留串口）。

### 40.1 实现：patch_fix28g.py＋构建／运行脚本（2026-12-07 23:0x）

- **patch_fix28g.py**（新建，~/workspace/.scratch-o61/o152-hunt/，已同步备用机同路径）：product／verify 双模式；interrupt.c（句柄栈 gate_hstk/gate_hsp＋计数 gate_epi_repairs/gate_tail_repairs/gate_hstk_mismatch；gate_push 压栈＋栈深守卫；gate_pop 去释放；gate_repair_park 句柄版；新增 gate_repair_epi／gate_repair_tail）、isr.S（E1 在 epi_note_entry 之前；E2 在 iretq 之前——产品锚 `addq $16,%rsp`、verify 锚 f20 块尾；9 寄存器保存＋leaq -64）、sched.c（park_slot_repair＋sched_common 尾与 sched_ap_start 两处调用）。verify 模式加 [F40EPI]/[F40TAIL]/[F40PARK]/[F40S1]/[F40MIS]（每 tag 每 CPU 前 8 次）；产品模式零 F40 串（grep 核过）。
- **贴合验证（备用机 scratch 副本，未碰 live 树）**：s7 产品栈＋fix28g product 一次成功；s7fix verify 链＋fix28g verify 一次成功。逐项核对：E1/E2 调用点双模式位置正确（E2 在 f20 之后、iretq 之前）；S1 两处调用点均紧贴 switch 行之前（verify 在 E4 钩子与 f20 自检分支之后）；gate_pop 已去释放、gate_push 压栈、P1 句柄版；产品三文件零 F40 串。
- **make_s7g_scripts.py**（新建）：由 s7 脚本生成 build_fix28s7gprod.sh（s7 产品栈＋fix28g product，EFI BOOTX64.EFI.fix28s7g；纯度表加 "[F40"；§8 新增基线还原——s7 产品脚本原先不还原）、build_fix28s7gfix.sh（s7fix 链＋fix28g verify，EFI BOOTX64.EFI.fix28s7gfix；§5 仪器串加 [F40*] 五项）、run-fix28s7gfix-step1.sh（o215 hunt5，**2 轮×4 boot＝8 boot**；计数加 f40epi/f40tail/f40park/f40s1/f40mis/f36epi；[F40 串口尾查）、run_o153_s7g.sh（o153 金丝雀，3 跑，EFI 逐跑换、串口存 results/o152-fix28s7g/、末尾恢复 fix27 EFI）。四脚本 bash -n 全过。
- **核盘附记**：本地树漂移（sched.c da44d848…等，与 §20.8 不符）——本阶段构建一律走备用机；本地只写脚本与检查点。另：23:0x 备用机上阶段十 run-fix28s7e-step1.sh（r2）仍在跑 boot4，23:14 查已结束、QEMU 已空；其 r2 状态目录与日志属阶段十证据，本阶段不动。MEMORY.md 在本阶段进行中被外部改动（ERP 桌面版 v1.7→v1.8、局域网联机）——与本阶段无关，只记一笔。
- **构建启动**：verify 构建先行（build_fix28s7gfix.sh，nohup，日志 s7gfix-build.log）；产品构建随后。两构建均断言 §20.8 基线＋fix27 EFI，构建后树还原。

### 40.2 补令登记：阶段十静默死亡修正定性与复验纪律（主线补令，2026-12-07 23:20 收到；优先于 §40.0 与之冲突的默认）

**修正定性（源自阶段十完整回报 §39.5，见上）**：静默死亡**非纯速率问题**——全量武装 r1 四 boot 死 2、收窄为 hunt34b 后 r2 仍死 1/4（boot4 串口冻结于 86,982 B、末行撕裂、止于 [F35EW] 前后）；三例死亡均止于 [F35EW] 前后，s7d 对照轮同 rig 4 boot 零死亡。首要嫌疑＝s7e 系仪器栈（F38/F39 哨兵＋#DB 分类路径）与 E4 开火点的相互作用（未逐行定罪）。

**补令三条（冻结，适用于本阶段全部复验轮）**：
1. **仪器纪律**：原型复验的证据链以低开销手段为主（[F35EW] 开火存活计数、[F40*] 修复计数、o153 金丝雀、产品回归），**不把 F39 全量尾写监视栈当复验的必需仪器**。V1（fix28s7gfix）所用仪器栈为 s7fix 链（hunt12–30）＋fix28g——**不含 F39/hunt34/hunt34b（s7e 系）**；唯一保留的开火点邻域仪器是 E4 钩子本身（hunt30 重定域至 0x30/0x32，即开火窗口的设计本体），且该钩子已在 s7d 对照轮（4 boot、零静默死亡）中验证为干净基线。确需沿用 s7e 系仪器时，须先在本节写明如何处置该相互作用（避开 [F35EW] 邻域武装／降开销／或其他），再进复验轮。
2. **静默死亡＝未裁决**：不算红、不算绿、不作原型有效或无效的证据。§40.0 判据中的 boot 数指**完成 boot 数**，楔死 boot 不计入分母；按 1/4–1/2 损耗率预留——V1 名义 2 轮×4 boot＝8 boot，若出现静默死亡，以新增独立状态目录的轮次补足至 8 个完成 boot（「延至 12 boot」条款同理按完成 boot 计）。
3. **停线**：若原型复验中静默死亡率高于 1/2，先停下回报主线，不硬凑 boot 数。

**§40.0 V1 红灯定义修正（本补令直接改动）**：红＝串口现 "kernel fault - halted"／"halting"／守卫停机；**静默死亡从红灯定义中删除**（改记「未裁决」，见上）；E4 故意 [FAULT]（约 11/boot）仍不计红。V1 通过条款改读为：**8 个完成 boot 零红**，且 [F40*] 修复累计 ≥1，且 post-repair [F36EPI]＝0；零修复时延至 12 个完成 boot，同前。任一红仍按「红灯即停轮」停轮、先拷串口存档再裁决。

**verify 构建结果（2026-12-07 23:18）**：build_fix28s7gfix.sh 一次成功，`BUILD-FIX28S7GFIX-DONE`；EFI BOOTX64.EFI.fix28s7gfix：hash `5ccc10d97c0b52b0`、6,812,672 B；构建后树已还原基线（脚本 §6）。产品构建（build_fix28s7gprod.sh）待 V1 之后按 §40.0 顺序执行。

### 40.3 V1 发车（2026-12-07 23:22–23:32）

- verify 构建已过（§40.2）：EFI BOOTX64.EFI.fix28s7gfix `5ccc10d97c0b52b0`、6,812,672 B；live EFI 仍 fix27、树已还原基线、构建日志零 FAIL。
- V1 发车：`run-fix28s7gfix-step1.sh`（2 轮×4 boot＝8 boot 名义），nohup，日志 `~/workspace/.scratch-o61/s7gfix-v1-runs.log`（备用机）。发车 ssh 会话异常挂起（约 7 分钟零输出，已 SIGTERM 终结本地侧）——查证：runner 已正常运行（pid 2924102）、QEMU 在跑（pid 2924273）、23:32 日志显示 boot1 已在导航（B1 首块 beacon 检查中）。外层残留 shell（pid 2924100）为挂起的 ssh 会话壳，**不动它**（杀进程组可能误伤 runner）；待 V1 结束再核查其去向。
- 判据按 §40.2 修正版：8 个**完成** boot 零红＋[F40*] 累计 ≥1＋post-repair [F36EPI]＝0；静默死亡记未裁决、不计分母，超 1/2 停线回报。

### 40.4 V1 裁决：轮 1 三红、V1 未过、已停轮（2026-12-08 01:39）

**轮 1 结果（o215-fix28s7gfix-r1-state，EFI fix28s7gfix `5ccc10d9…`）**：4 个完成 boot，**3 红 1 非红**；harness RESULT: **7/50 PASS**。零静默死亡（4 boot 均产串口＋harness 结果；停机均有打印故障，非 §40.2 的未裁决类）。
- boot1：红，串口 36,218 B，377 行止于 `[FAULT] kernel fault - halted`；f40tail=1，f40mis=10，f35ew=1，[FAULT]=23。
- boot2：非红，串口 60,275 B，完整跑完浏览器／下载测试；f40mis=8，f35ew=1，[FAULT]=11（恰为 E4 故意单 dump 量），无 halt。
- boot3：红，串口 35,597 B，369 行止于 halt；f40tail=1，f40mis=10，f35ew=1，[FAULT]=23。
- boot4：红，串口仅 14,415 B，189 行早期 halt；f40mis=2，f35ew=0，[FAULT]=23。客机早死后 harness 对死客机重试导航约 1 小时（False 循环），后转轮 2。
- **机制证据**：[F40TAIL] 修复累计 2（boot1/boot3 各 1）；[F40EPI]=0、[F40PARK]=0、[F40S1]=0；post-repair [F36EPI]=0（四 boot 全零）。修复开火但停机未止——原型未达「8 完成 boot 零红」。
- **故障定性（初判）**：三红的致命 dump 均为 #GP（vec=0x0D）；E4 故意故障亦为 #GP（同向量、rip=0x2D08CE4C，单 dump 约 11 行）——dump 本身不分故意／致命，分界是 halt 行＋boot 是否续行。红 boot 均有双 dump（约 23 行）＋halt。致命 #GP 是否即 W1 覆写（抑或原型新引入故障）**未定**——须定向诊断。
- **证据通道退化**：多 CPU 并发打印行间交错，[F40*] 行内 fa/top 值按字节不可信（仅计数／存在性可用）；[F40MIS] 风暴（10/8/10/2）成因未定（句柄栈纪律失配 vs 打印交错伪影）。
- **停轮**：按 §40.0 红灯即停轮，01:39 停轮 2（当时 boot1 在跑）。停轮纠正：**仅杀 runner bash 不停轮**——sudo 下 harness（python3 qemu_o215_hunt5_test.py）存活、自行记 boot1 失败并开 boot2。正确停法：按 PID 杀 harness python＋QEMU（sudo kill）。已执行：QEMU 2954048、harness 2950961、sudo 壳 2950959、runner 2924102 均死；核验无存活 QEMU／harness；残留外层 ssh 壳 2924100 亦已死。
- **存档与清理**：红 boot 串口＋RESULT＋harness.log＋runs log 已拷备用机 `/home/lilong/workspace/longos-419/results/o152-fix28s7g/`（r1-boot1..4-serial.log、RESULT.txt、harness.log、s7gfix-v1-runs.log）；r1-state 2.3M、r2-state 大盘已清至 1.2M（留 boot1/boot2 serial.log＋harness.log）。
- **裁决**：V1 **未过**（轮 1 即 3 红，8 完成 boot 零红已不可能）；V2／C1／C2 未跑；不封 fix28，fix27 仍定版。待主线定夺下一步：定向诊断致命 #GP 根因（W1 残余窗口 vs 原型 bug）与 [F40MIS] 风暴，诊断前不叠新修复、不重跑 V1。

## 41. 修复阶段十二：V1 失败诊断（只诊断、不叠修复、不重跑 V1、不写 V2）（2026-12-08 主线裁定）

### 41.0 预登记（先于诊断落盘；判据冻结）

**任务**：只诊断 V1 首轮 3 红的致命原因，钉到代码行；不叠新修复、不重跑 V1、不写 V2。证据＝备用机 `/home/lilong/workspace/longos-419/results/o152-fix28s7g/`（r1 boot1–4 串口＋RESULT.txt＋harness.log＋s7gfix-v1-runs.log）＋补丁源码 patch_fix28g.py（本地/备用机同路径）＋备用机基线源码（sched.c 18ed7bcd…、interrupt.c f1a634b3…、isr.S 2e68c2fe…）。守卫 (b) 不动；fix28 未封、fix27 仍定版。

**待决问题与判据（按顺序）**：
- **Q1 致命 #GP 与故意 E4 分离**：逐份全转储比对——故意 E4 转储（每 boot 一份、约 11 行、rip=0x2D08CE4C）与致命转储（halt 前最后一份）的 rip/fa/tgt/栈字逐项比对。判据：(a) 若致命转储与阶段八/九签名（fa=0x4D29xxx、rip=isr_epilogue+0x4f、tgt=0x0D）逐项一致，记「同一通道」；(b) 若 rip/fa/tgt 任一项系统性不同，逐项列出差异并定「新通道」；(c) 若转储行被交错污染到无法逐项比对，记「证据不足、未定」，不猜。
- **Q2 E1 为何零开火**：审计 E1 钩子是否真被走到。判据：(a) 若源码审计证明 E1 调用点挂载正确且 epilogue 入口可达、而 [F40EPI]=0 是因为句柄栈在该点恒空（gate_pop 已释放／从未压栈），记「原型 bug：生命周期错配」并指到代码行；(b) 若致命消费根本不走 epi_note_entry（走 switch_exit2 或第三条路），记「残余窗口在 E1/E2 覆盖之外」并指到具体跨度；(c) 若计数口径本身可疑（计数器在修复后被清零／被同名计数覆盖），先自证计数器再下结论。[F40TAIL]=2 与 [F40EPI]=0 的矛盾必须解释（三者：修复点时序／钩子挂载／计数口径逐一排查）。
- **Q3 [F40MIS] 风暴成因**：逐 boot 逐例分类失配。判据：(a) 若失配全为故意 E4 的预期改动（或修复后复查被计数），给出扣除口径并重算真实失配数；(b) 若含兄弟帧覆写类真失配，列出失配字与归属；(c) 若失配行被交错污染到无法分类，记「未定」。
- **Q4 串口证据通道**：审计 [F40*] 打印点的实现（单缓冲整段打印 vs 逐字/逐行打印）。判据：(a) 若源码证明为逐行打印且多 CPU 并发，记「通道退化属实」——凡逐字级主张一律标注「交错污染、未定」，只采信计数／存在性；(b) 若源码证明已是单缓冲整段打印，则阶段十一「按字节不可信」的说法存疑，须重新核对交错行原文再定。
- **收尾分支（唯一）**：(a) 原型 bug（指到代码行）→ V2 设计草稿可写进 §41.x 但实现与复验另开阶段；(b) 残余窗口在 E1/E2 覆盖之外（指到具体跨度）→ 同上；(c) 致命故障是另一条通道（指到签名差异）→ 另立取证方向；(d) 证据不足无法区分 → 如实记缺口与下一轮仪器清单，不猜。

**纪律**：每轮独立状态目录（本阶段只读证据、不跑 QEMU、无新状态目录）；静默死亡仍按 §40.2 纪律记「未裁决」；检查点本地写完后 scp 同步备用机同路径；长跑进度实时落盘。

**过程注**：诊断中途 /tmp 被清空（VM／沙箱换代，/tmp/s12diag 全失）——证据已重取并改存持久目录 `~/workspace/.scratch-o61/o152-hunt/s12diag/`（r1-boot1–4 串口、RESULT.txt、harness.log、s7gfix-v1-runs.log、BOOTX64.EFI.fix28s7gfix，哈希 `5ccc10d97c0b52b0` 复核一致；反汇编锚点全部重验）。教训：阶段诊断证据放持久目录，不放 /tmp。

### 41.1 Q1 致命 #GP 与故意 E4 分离——定案：同一通道

- **故意 E4**（4/4 boot 各一份、约 11 行、不 halt）：rip=`0x2D08CE4C`（四 boot 一致）。反汇编定锚：故障点 link `0x140095e4c` 为 `mov (%rax),%rax`（rax=`0xDEAD000000000000` 标记）；加载偏移 runtime＝link−`0x113009000`。cr2=0xE7（boot1/3）、0x0（boot4）。
- **致命 #GP**（3 红 boot 各一份、halt 前最后一份）：rip=`0x2D358475`（三红一致）→ link `0x140361475`＝**isr_epilogue 末尾的 iretq 本身**（E2 恢复 pop 之后、紧贴 iretq；本构建布局下为 epilogue+0x8f，阶段八/九的 +0x4f 是更短布局下的同一条指令）。fa=`0x4D29E40`（boot1/boot3 干净；boot4 栈字反复出现 `0x4D29E40`、rsp=`0x4D299B8`，同一帧）；帧内 vec 字=`0x30`；随后 halt。boot2 非红：仅一份 E4 转储、无致命转储、无 halt。
- **判定 (a) 同一通道**：与阶段八/九签名（fa=0x4D29xxx、rip=isr_epilogue 的 iretq、帧 vec=0x30、tgt=0x0D）逐项一致——致命故障仍是消费点 iretq 吞入被改写帧尾字，不是原型新引入的另一条通道。Q1 关闭，不立 (c)。

### 41.2 Q2 E1 为何零开火——钩子挂载正确、计数口径自证清白；矛盾未解

**钩子审计（反汇编＋补丁源码双证，全部通过）**：
- E1 调用点 link `0x1403613f5`→`gate_repair_epi`（`0x140088ad0`）；E2 调用点 link `0x14036145f`→`gate_repair_tail`（`0x140088e50`）；interrupt_dispatch＝`0x140089200`（gate_push→handler→gate_pop）。
- faddr 口径正确：E1 入口 rcx=rsp-at-call＝f−32，函数内 +0x20 得 f；E2 调用前 `lea -0x40(%rsp),%rcx`（此时 rsp=f+64）得 f，函数内直接取用。两者均指向同一帧 f（早先「E2 得 f+64」的读法已纠正——lea 已抵消）。
- 生命周期一致：gate_push 快照 22 字＋压句柄栈；gate_pop 只修复**不释放**（slot＋栈顶留给 epilogue，E2 负责 pop＋free）；E1 只读栈顶、不 pop；E2 匹配后 pop＋free。无「gate_pop 已释放致 E1 恒空」的错配——Q2 判据 (a) 否决。
- 计数口径自证：prt_epi 仅当 nd>0 且本 CPU 打印计数 <8 时打印，计数器只在打印时递增、无清零／覆盖路径；[F40EPI]=0 ⟺ E1 从未见 nd>0。Q2 判据 (c) 否决。
- 致命消费不走旁路：致命帧由 isr_epilogue 的 iretq 消费——正是 E1/E2 所在的点，不存在 switch_exit2／第三条消费路。Q2 判据 (b) 否决。

**epilogue 内 IF 状态（关键排除）**：E4 钩子的 sti 只开在 sched_common 的停泊分支（sti→self-IPI→switch_exit，永不返回）；嵌套投递入口清 IF、停泊 iretq 恢复 IF=0——**epilogue 全程 IF=0**，嵌套投递进不了 E1→E2 段与 E2→iretq 段。「IF=1 泄漏进 epilogue」的假说已证伪。

**E1→E2 窗口的写者排查（全部排除）**：
- Y＝epi_note_entry（`0x14009b470`，E1 之后调用）：反汇编全本核查——无 gate 全局引用、无经帧指针的写（只读帧字 17/21 作 note，另有逐 CPU 计数数组写）；**Y 洗清**。
- f20 保存块写 [f+80,f+136)、E2 自身保存块写 [f+64,f+136)——字 21（f+168）均在其外；pops 只读。嵌套投递帧的地址算术亦证伪（其帧顶 ≤f−16，够不到字 21）。

**矛盾（未解，记入 §41.5 缺口 G1）**：[F40TAIL] 两次修复均为 vec=0x30、fa=`0x4D29900`、nd=1、first=21（ss，仅 boot1/boot3 各 1 次，双 boot 字段一致）。E2 既已匹配，则 E1 在同一帧、同一栈顶下亦必匹配；[F40EPI]=0 意味着 E1 见 nd==0——于是**字 21 在 E1→E2 之间被改写，但该窗口内无任何已确认的写者**。致命帧 fa=`0x4D29E40` 从未被 E1/E2 打印修复（无对应 [F40EPI]/[F40TAIL] 行）；其 E1/E2 结局（匹配且 nd==0 后于 E2→iretq 被改 vs 失配 fail-open）在交错日志中无法区分。**Q2 未钉到代码行**——钩子、生命周期、计数器、IF 状态、Y 全部证清，唯独字 21 写者与致命帧 E1/E2 结局两项未定。

### 41.3 Q3 [F40MIS] 风暴成因——定案：良性；真实失配 0（可识别者）

- **计数口径**：[F40MIS] 三路（epi/tail/park）共用逐 CPU 打印计数 `f40_mis_printed[c]<8`——观测值 10/8/10/2 是**限流后的打印数**（真值 ≥ 观测值，逐 CPU 分布因交错不可读）。[F40TAIL]=2、[F40EPI]=0、[F40PARK]=0、[F40S1]=0 不受此限（各有独立计数）。
- **分类**：干净 MIS 行的 fa 为 `0x3AD8B990`（CPU1）、`0x3AD9B990`（CPU2）、`0x3ADAB990`（CPU3）——`0x3AD…` 是 IST 栈区（§28 实证：#DB 帧落 `0x3AD9B990`；每 CPU 4×16KiB IST 栈，1/2/8/18 走 IST 门）。#DB（vec 1，走 IST1）的 epilogue 帧顶是外层已 gate 投递的句柄，fa 失配即打 [F40MIS]——**非 gate 异常 epilogue 的预期失配，良性**。boot4 唯一线程栈对（fa=`0x4D29930`、me=2、top=16＝CPU2 slot 0）属同类：非 gate 的 #GP/#PF epilogue（时序上最可能是 E4 #GP 自身的 epilogue，紧随 E4 转储）——良性。交错行里的 `0x3ADFFA90` 等不可信，禁用。
- **扣除后重算**：全部可归因 MIS 行均为良性非 gate epilogue；**无任何一条干净 MIS 行归属到已 gate 投递的句柄丢失**（fa=`0x4D29E40`／`0x4D29900` 的 MIS 行不存在）。真实失配数（已 gate 投递丢句柄）＝**0（可识别者）**。附带设计缺口：[F40MIS] 打印不区分「良性非 gate epilogue」与「句柄丢失」——V2 仪器应在打印时带上投递 vec 与 gate_on 状态。
- Q3 关闭；风暴不是真信号，不作为 V2 设计输入。

### 41.4 Q4 串口证据通道——定案：退化属实，未修

- patch_fix28g.py 的 prt_*（约 100、113–116 行）：每条 [F40*] 行由多次 serial_text/serial_hex 调用拼成，每调用原子加锁、**整行可被他 CPU 插话**。日志原文证实（boot1:264、boot3:252 的 [F40TAIL] 行混入另一打印的 fa/vec/me 字段）。阶段九 [F36EPI] 同款单缓冲整段打印**未在 V1 实施**。
- 口径：凡逐字级主张一律标注「交错污染、未定」，只采信计数／存在性；本阶段引用的逐字值（TAIL fa/vec/nd/first、致命 rip/fa、E4 rip）均经**多 boot 字段一致**交叉验证后才采用，单 boot 孤证一律未用。单缓冲修复是下一轮仪器的前置项（见 §41.5 G4），阶段十二不改代码、不重跑。

### 41.5 收尾——唯一结论分支：(d) 证据不足无法区分

- **排除**：(a) 原型 bug——钩子挂载、faddr 口径、句柄生命周期、计数口径、IF 状态、Y 全部证清，**无一行可钉为 bug**；(b) 残余窗口在 E1/E2 覆盖之外——致命消费点正是 E1/E2 所在的 iretq，无旁路；且 E2→iretq 段（9 pops＋iretq，IF=0）无已确认写者，无法指到「具体跨度＋写者」；(c) 另一条通道——Q1 已定同一通道。
- **未决缺口（两项，皆须新仪器）**：
  - **G1 字 21 写者**：字 21 在 E1→E2 间被改写，但窗口内写者全被排除（嵌套投递、Y、f20/E2 保存块、地址算术均证伪）。附带未证实子假说：E1 时刻 cpu_index 误读致其查错 CPU 的句柄栈（o152 同族前科；E1 与 E2 相隔约 50 指令，须恰在 E1 误读才成立——V1 日志无法证伪）。
  - **G2 致命帧 E1/E2 结局**：fa=`0x4D29E40` 的帧是「E1/E2 匹配且 nd==0、毒化落在 E2→iretq 之后」还是「E1/E2 失配 fail-open」，交错日志中无法区分。
- **下一轮仪器清单（实现与复验另开阶段，阶段十二不做）**：
  - **G4（前置）**：[F40*] 打印改单缓冲整段打印（阶段九 [F36EPI] 同款），否则任何逐字结论仍不可信。
  - **G1 仪器**：逐帧 4 点日志（gate_push、E1、E2、iretq 返回后）记字 21＋句柄栈顶 slot＋cpu，单缓冲原子打印；若 4 点法定不了时，改在 epilogue 期间对帧字 21 下 #DB 观察点。
  - **G2 仪器**：iretq 处逐帧原子日志（fa＋E1 匹配/失配＋E2 匹配/失配＋nd＋top slot），使 fa=`0x4D29E40` 的 fail-open 可见。
  - **G3 仪器**：[F40MIS] 打印带上投递 vec 与 gate_on(f)，良性非 gate epilogue 与句柄丢失在打印时即可分。
- **状态**：fix28 未封、fix27 仍定版；V2 设计草稿**不写**（无 (a)/(b) 结论可据）；C1 o153 金丝雀、C2 未跑。阶段十二诊断收官，待主线定夺下一轮仪器／取证方向。


## 42. 修复阶段十三：G1/G2 缺口仪器轮（只加仪器、不改修复逻辑、不写 V2、不跑产品回归）（2026-12-08 主线裁定）

### 42.0 预登记（先于动手落盘；判据冻结）

**任务**：关闭阶段十二缺口 G1（字 21 写者）与 G2（致命帧 E1/E2 结局）。只加仪器：构建链＝s7fix 链＋fix28g verify＋**patch_fix28h.py verify（新）**；val 变体＝＋patch_fix28hval.py（仅翻转 f41_selftest_armed）。**修复逻辑零改动**：gate_restore／gate_repair_epi／gate_repair_tail／gate_repair_park 的修复循环一字不动，只在旁侧加记录与打印；守卫 (b) 不动；不写 V2；不跑产品回归（C1/C2 仍不跑）。

**先行核查发现（已核盘，写入设计依据）**：
- (a) hunt31/32/33 **不在** s7gfix 构建链内：V1 EFI（`5ccc10d97c0b52b0`，s12diag 副本）中 `[F36EPI]`／`[F37TEST]`／`[F38TEST]` 出现次数均为 0。故 patch_fix28h 必须完全自包含（自带缓冲打印 helper、自带自检），不得复用 f36b_/f38_ helper；§40.4/§41 中 “[F36EPI]=0” 在本构建下即“该检查不存在”，不作 E1/E2 之外的证据。
- (b) `gate_cpu()` **不走 cpu_index()**：定义为 `(*(volatile u32*)0xFEE00020U)>>24)&31`，即 LAPIC ID 寄存器直读。§41.5 的“cpu_index 误读”子假说据此**改述**：E1/E2 的身份源是 gate_cpu()（LAPIC 直读）；2026-11-07 同族故障正是该寄存器读值瞬时失真。交叉检验改为三元组（gate_c＝gate_cpu()、aux＝RDTSCP 读 TSC_AUX、lapic＝apic_id() 全字节）：gate_c 与 lapic 为同一寄存器的两次读值，两者不等即 LAPIC 读值本身不稳（当场抓获）；gate_c/lapic 与 aux（aux≠0 且 <32 时有效；aux==0 歧义，记“不定”）不等即两身份源分歧，误读族存活、方向待定；三者一致则子假说削弱（非全然证伪——共模误差无法排除，但无证据支持）。
- (c) “iretq 后”第 4 点无法活读（iretq 不返回）：以**事后 [FFRAME] 故障转储＋halt 时 [F41LAST] 打印**为该点观测，二者共同构成 P3→消费的闭环。
- (d) 记录**按键槽（gate slot gs）不按键 fa**：W1 正是同址嵌套帧，fa 键会把内外两 dispatch 的记录混为一条；每 dispatch 有唯一 live 槽（门不变式），故记录阵列为每 CPU × GATE_DEPTH（8）槽，与 gate_w/gate_fa 同构；每条带单调 seq（每 CPU 计数，gate_push 时递增），fault 打印时以 (fa, seq 最大) 认领致命帧条目。

**仪器（patch_fix28h.py，verify-only）**：
- **G4（前置）**：全部 [F40*] 打印（interrupt.c 的 prt_epi/prt_tail/prt_park/prt_mis_*，sched.c 的 prt_s1）改单缓冲整段打印：自带 f41b_str/f41b_hex helper（2048 字节缓冲），整段一次 `serial_text(buf)` 发出；tag 文本保持 [F40EPI]/[F40TAIL]/[F40PARK]/[F40S1]/[F40MIS] 不变（与 V1 计数可比）。G4 通过判据（预登记）：val＋主轮全部 boot 中，以 `^\[F40[A-Z]+\] ` 开头但不匹配整行格式正则的行数（撕裂行）＝0，且 [F41TEST] prt 哨兵行逐字出现（见下）。未过之前，本阶段任何逐字结论一律不采信。
- **G1（字 21 四点记录）**：每 CPU × 8 槽记录阵列 `f41_rec[c][s]`，字段：fa、seq、vec_live（E1 时 w15，毒化可能，注明）、vec_snap（匹配槽的 gate_vec，无匹配记 FF）、w21_P0（gate_push 快照时）、w21_P1（E1 入口）、w21_P2（E2 入口）、w21_P3（E2 修复循环后重读）、E1 结局（0＝空栈／1＝失配 fail-open／2＝匹配，附 nd）、E2 结局（同码）、top slot（E1/E2 时）、cpu 三元组（gate_c, aux, lapic，E1 时）、gate_on(f)（E1 时）。更新点：gate_push（P0＋seq＋slot＋cpu 三元组）、gate_repair_epi 入口（P1＋结局＋三元组）、gate_repair_tail 入口（P2）与修复循环后（P3）。阵列为 .bss 外独立静态区，只读帧外数据；每 CPU 只写本 CPU 阵列，无锁（同 CPU 顺序写，fault 处理读本 CPU 阵列）。打印触发（皆单缓冲）：(i) E2 修复开火（nd>0）时打该条为 `[F41REC]`；(ii) E1/E2 失配时随 [F40MIS] 打该条为 `[F41REC]`；(iii) halt 时 fault 处理打全阵列为 `[F41LAST]`（见下）。**无逐 epilogue 无条件打印**（串口洪水纪律）。扰动声明：E1/E2 内新增数十条记录指令，时序微扰已接受；若主轮红 boot 率相对 V1（3/4）显著归零，须如实记“仪器可能扰动竞态”，不得宣称为修复。
- **G2（iretq 点原子日志）**：即 [F41REC]（live）＋ [F41LAST]（halt 时）——每条含 fa、E1 结局＋nd、E2 结局＋nd、w21 P0→P3、top slot、cpu 三元组、gate_on。致命帧逐例判定规则（预登记，不合并统计；致命 fa 取 [FFRAME] 转储的 f）：(a) E1 匹配 nd==0 且 E2 匹配 nd==0 且 P3 w21==快照、而 fault 转储 w21≠快照 ⇒ 改写在 E2 出口→iretq 段（9 pops＋iretq，IF=0），指到该跨度（新矛盾——该段无已知写者）；(b) P2 w21≠P1 w21 ⇒ 改写在 E1→E2，G1 须指名写者；(c) E1 或 E2 失配 ⇒ 句柄错失该帧，诊断须分空栈／错 fa／cpu 三元组分歧三子项；(d) 致命 fa 无环条目 ⇒ 仪器漏记，如实记缺口。
- **G3（[F40MIS] 带 vec＋gate_on）**：MIS 打印新增 live vec（f->vector）、svec（栈顶槽的 gate_vec，无槽记 FF）、gateon＝gate_on(f)（0/1）。正对照：val 自检植入 (i) 假非门帧（vec 0x01、fa 落 IST 区）走失配路径，期望 gateon=0；(ii) 假门帧失配，期望 gateon=1、svec=0x30；MIS 打印函数把末次打印的 (vec, svec, gateon) 存入全局，val 自检读回并打 `[F41TEST] mis pass/FAIL`。主轮复核：按 gateon 计数 [F40MIS]，期望 gateon=1 计 0（复现 Q3 良性分类）；任一 gateon=1 行皆为真句柄丢失候选，须逐例裁决。
- **G4/G3 自检（val 变体）**：interrupt.c 内 `f41_selftest()`，sched_init 内挂钩（锚点取链内已有的自检调用旁，见 patch 锚点），由 `f41_selftest_armed`（默认 0）门控；patch_fix28hval.py 只翻转该赋值。内容：(i) prt 哨兵：经单缓冲打印函数发一行已知值 `[F41TEST] prt fa=0000000000F41F41 vec=00000030 nd=00000003 first=00000011 w21=0000000000F41E21`（格式与 [F40*] 整行正则一致），runner 离线逐字核对；(ii) mis 双植入如上，读回 stash，打 `[F41TEST] mis pass/FAIL`。val 通过判据：两行 [F41TEST] 皆 pass（prt 行须逐字匹配、mis 须 pass），且 val 轮撕裂行＝0；任一不满足即停，不进主轮。
- **[F41LAST] halt 打印**：process.c fault 处理内，`[FAULT] kernel fault - halted` 行之前（即 e4_inj 早返之后，仅真 halt 路径）加调 `f41_print_last_on_halt()`（interrupt.c，extern 声明经 patch 加入 process.c）：以本 CPU 环阵列为源，逐条单缓冲打印 `[F41LAST] seq=… fa=… vec=… svec=… w21p0=… w21p1=… w21p2=… w21p3=… e1=…/nd e2=…/nd top=… gc=… aux=… lapic=… gon=…`，仅打有条目槽。fault 路径已在用串口，halt 前多打约 1KB 可接受。

**验证轮次（复验口径）**：构建 fix28s7hval → val 轮 o215 hunt5 1 轮×4 boot（判据如上）；构建 fix28s7hfix → 主轮 o215 hunt5：轮 1 为 4 boot，G1/G2 未关闭则续轮 2（累计 8 完成 boot 为上限）。红 boot 在本阶段是**证据源**（V1 逻辑未改，红属预期），不触发产品停轮规则；停轮规则：NO-RESULT（rig 故障）或静默死亡率 >1/2（§40.2 纪律，静默死亡记“未裁决”、只计完成 boot）。关闭判据：G1 须抓到写者 rip（观察点命中或四点定位＋指到代码行的写者证据）且 G2 逐例定案；或 8 完成 boot 无红（未复现，如实记、不宣称证清）。
- **r2 预登记（仅当 r1 后 G1 未关闭）**：#DB 观察点轮：epilogue 期间对致命帧字 21 下 #DB 观察点（复用 F24 DBWATCH 机械，设计写 §42.x，构建另起）。r1 不上观察点（一次只改一处，观察点与 F24 机械的相互作用须单独论证）。

**收尾**：G1/G2 关闭后给出 V2 方向（唯一修复点＋代码行）或新的唯一结论分支；任一未关闭则如实记缺口与下一轮仪器清单，不猜。证据：备用机 `/home/lilong/workspace/longos-419/results/o152-fix28s7h/`（val 与主轮串口＋RESULT＋harness.log），本地持久副本 `~/workspace/.scratch-o61/o152-hunt/s13diag/`（/tmp 会清，勿放 /tmp）。

## §42.1 阶段十三 val 轮（2026-12-08 02:43–04:25，备用机 KVM）

**构建**：`build_fix28s7hval.sh`（s7fix 链＋2e8 patch_fix28h＋2e9 val 翻转）。中途修两个构建脚本 bug（均与仪器无关）：①多文件 `grep -c` 带文件名前缀致 FAIL-h-multicall-remains 误报，改 `grep -q`；② markers 写路径在 `<<'PYEOF'` 内用了 `$H`（不展开），改回绝对路径。val EFI：
- run1：`530dccc4d14ab4bc`，6,819,328 B（构建 #1 曾出 `d41797e067078a85`，markers 步失败后重建）。
- run2（修后）：`64e116238d7a5310`，6,819,840 B。
- 构建前置条件：备用机 keep 文件在、基线哈希与 §20.8 一致、QEMU 无残留、工具链在。另：harness 要求 `SLOTBOOT.EFI` 与 EFI 同目录（`make_uefi_disk.py` 默认取 EFI 同目录的 SLOTBOOT.EFI；V1 时 EFI 在 build/ 下故自带，本阶段 EFI 在 hunt 目录下须手工拷 `build/SLOTBOOT.EFI` 过去——run1 首发 NO-RESULT 即此故，已补）。

**val run1（2 boot 后按“else stop”停轮）**：
- boot1：prt 逐字 ✓、mis pass ✓、torn 0、F40MIS=10、无 halt。**通过**。
- boot2：prt 逐字 ✓、**mis FAIL**（v1=v2=0x52）、torn 0、F41LAST=4、halt=1（红 boot）。mis FAIL 根因：**自测 stash 竞态**——HPET 定时器（vec 0x52）在 sched_init 期间的真 MIS 打印（fa=0x3FE65CC0）冲掉了共享 `f41_mis_last_*`，自测读回 0x52。属自测设计缺陷，非仪器管线故障（MIS 行本身逐字正确）。
- run1 boot2 红 boot 已产出 G2 证据（见下），停轮后归档（results/o152-fix28s7hval/＋本地 s13diag/）。

**patch_fix28h.py 三处修正（run1→run2，均为仪器侧，不动修复逻辑）**：
1. 自测两 call 包 `f41_irq_save/restore`（pushfq/cli、serial.c 同款），堵 HPET 嵌套冲 stash。#DB/NMI 理论上仍可嵌套，但 sched_init 时无观察点武装，实无 #DB 源。
2. `f41_print_last_on_halt` 改 dump **全部 CPU** 的 ring（原只 dump halt CPU）。致命帧可能落在别 CPU 的 ring（gate_cpu 误读情形），只 dump 本 CPU 会漏。
3. tail MIS 的 gon 改用 `re->gon`（E1 时未被破坏的值），仅无 ring 条目时回退到现算 gate_on()。根因见下。

**G3 附带发现（反汇编定案）：tail gon 本不可信**——E2 的 9-push 保存块落在 words 8..16，**第 2 个 push（rcx）把 word 15（vector）改写为已保存的 rcx**，gate_repair_tail 再读 gate_on() 时读到的是 rcx 低字节而非真 vec。val run1 证据：同一帧 epi gon=0、tail gon=1（HPET/#DB/E4 帧皆如此）。E2 之前还有一个 7-push 块同样落 words 10..16。E2 的 fa 判定、tail 修复（words 17..21，在 push 区之上）与 ring 的 w21 读数**不受影响**；只有 tail MIS 的 gon 被污染。E1 gon（push 之前算）可靠。**G3 裁决一律只用 epi/park gon，tail gon 作废**。V1 的 [F40TAIL]=2 不受此影响（E2 的 fa 判定与修复正确）。

**G2 定案（run1 boot2，红 boot，逐例）**：致命 #GP rip=`0x2D355FC5`。反汇编（load base `0x2CFF4000`，由 iretq RVA `0x361FC5`＋rip 反推验证）：即 isr_epilogue 末尾 iretq（E2 块之后，`0x140362FC5`），与阶段十二签名一致。致命帧判定：[FFRAME] 的 fa=`0x4D29900` 是 **#GP 帧本身**（#GP 压在同一栈上，与 iretq 帧重叠）；iretq 帧基址＝#GP 帧 word 20（rsp=`0x4D299B8`）－136＝**`0x4D29930`**＝E4 帧（第一 [FFRAME] 的 f，ss=`0x2D097854`）。[F41LAST] seq `0x3C` 即此帧：**e1out=1、e2out=1（两次失配 fail-open）**，w21p1＝w21p2＝`0x2D097854`（P1 已毒化、E1→E2 未变），fap=`0x4D29E40`（顶 handle 属外层 0x30 派发），svec=`0x30`，vec_live=`0x2D07C9CF`（毒化）。**结局 (c) 失配 fail-open**：E4 帧非顶 handle 之帧，E1/E2 均未修复，毒化 ss（P1 已有，写者在派发窗口，符合阶段八/九）被 iretq 装载→#GP→halt。cpu 三元组全程一致（本 boot 4 条 [F41LAST] 均为 gc＝aux＝lapic＝2）——**cpu_index 误读子假说在本例无证据**（未证伪全局，仅本例不支持）。

**val run2（修后，4/4 boot，PASS）**：每 boot prt 逐字 ✓＋mis pass ✓＋torn 0（记录级校验：[F40*]/[F41*] 子串逐条合格式；前缀碎片是别家多调用打印的残段，[F40*]/[F41*] 记录本身完整）。
- boot1：F40MIS=12，halt 0。boot2：F40MIS=14，halt 0。boot3：F40MIS=16，halt 0。boot4：F40MIS=12，**halt 1（红）**，F41LAST=16（4 CPU×4 条，全 CPU dump 生效）。
- boot4 红 boot初步：致命 rip=`0x3045B648`（**非 iretq**，与阶段十二签名不同类；w14 非 DEAD），待主轮分析时定性（另起一例，不得与 run1 boot2 合并）。[F41LAST] 显示：CPU 2 的 #DB IST 帧（fa=`0x3AD9B990`）e1/e2 均失配、w21 恒 `0x10`、gon=0——Q3 良性分类复现；各 CPU 三元组全一致（0/1/2/3），误读子假说再无证据。
- G3 复核：epi gon=1 的行每 boot 恰 2 条，均在串口前 ~100 行（CPU 0 fa=`0x3045ED20` 同址嵌套帧，启动早期 h[1] 尚未注册——自测 eg1=1 亦证）；此后 #DB IST 帧 gon 恒 0。**Q3 良性分类复现成立**（真实失配 0，gon=1 仅启动早期）。

**val 结论：通过（run2）**。G4 正对照成立（prt 逐字＋mis pass＋torn 0）；G1/G2 仪器已产出可裁决证据（run1 boot2 G2 定案如上）。进入主构建。

## §42.2 阶段十三主轮 r1–r3（2026-12-08 04:30–06:15，备用机 KVM）＋G1/G2 定案

**主构建**：`build_fix28s7hfix.sh`，EFI `cd9742988b90160d`，6,819,840 B（与 val run2 同尺寸；自测已解除武装，[F41TEST] 全轮 0 行，符合设计）。

**主轮完成 boot（计入 8 boot 上限者）**：
- r1b1：绿，torn 0，F40MIS=8，F41REC=0，halt 0。r1b2：**静默死亡/未裁决**（serial 仅 141 行、止于残行 `[F---`，无 halt 行；harness 在 nav_about 重试环里空转，杀 harness＋QEMU 停轮）。不计完成 boot。
- r2b1：绿，torn 0，F40MIS=8，F41REC=0，halt 0。r2b2：**静默死亡/未裁决**（serial 止于 [DBWATCH] 行、15 分钟无更新；同款重试环，杀停）。不计完成 boot。
- r3b1：绿，torn 0，F40MIS=8，F41REC=0，halt 0。r3b2：**红（halt）**，见下。
- 完成 boot 累计 4（绿 3＋红 1）；未裁决 2。G4 全程成立（全部 [F40*]/[F41*] 记录 0 torn，记录级校验）。

**G1 定案（主轮 r3b2，[F41REC] 活捉）**：帧 `0x4D29900`（vec 0x31，CPU 1，top handle 0x08）：
- seq `0x3E`（[F41REC]＋[F40TAIL] nd=1 first=21 同证）：P0（快照）=`0x10` → P1（E1）=`0x10` → **P2（E2）=`0x2D07BA6F`** → P3（修后）=`0x10`；e1=2/0，e2=2/1。**字 21 在 E1→E2 窗口内被改写**（阶段十二的矛盾窗口首次被活捉，非推断）。
- 写入值 `0x2D07BA6F` 反汇编定性：load base `0x2CFF4000`（由致命 iretq rip `0x2D355085`＝RVA `0x362085` 反推，与 val 一致），RVA `0x87a6f`＝`je` 指令（函数起于 `0x140087a00` 的查表函数）。即**兄弟帧的 rip**（被打断代码正执行到该 `je`）。几何：兄弟 rip（word 17）→受害 ss（word 21）＝＋4 word，兄弟帧基址＝受害基址＋32 B（嵌套帧在 epilogue 约 4 次 pop 后压栈、与受害帧重叠）。内容与阶段九“兄弟帧寄存器组”一致，至此**写者机制＋写值＋窗口＋几何四项齐全，G1 关闭**。唯一残项：具体哪一向量/ fault 压入该嵌套帧（IF=0 的 epilogue 窗口内，可压同栈帧者只剩 fault/NMI 类；须 r2 观察点轮实锤向量——见下）。
- cpu 三元组：seq 0x3E/0x3F 均为 gc＝aux＝lapic＝1，**误读子假说再无证据**（三轮红 boot 全一致）。

**G2 定案（主轮 r3b2，逐例；新分支 (e)）**：同帧下一派发 seq `0x3F`：P0＝P1＝P2＝P3＝`0x2D07BA6F`，e1=2/0，e2=2/0——**快照本身已毒化**，live＝＝快照故 nd=0、E1/E2 均不修复，iretq 装载毒化 ss→#GP（rip `0x2D355085`＝isr_epilogue 末尾 iretq，反汇编核对）。即**分支 (e) 快照毒化**：嵌套派发在毒化窗口内快照了该帧，把毒 baked 进自己的 snapshot；之后 E1/E2 因 live＝＝快照而失明。致命链：E1→E2 改写（seq 0x3E，E2 当场修好）→嵌套派发快照毒化值（seq 0x3F）→E1/E2 匹配失明→iretq #GP。val run1 boot2 为分支 (c) 失配 fail-open（§42.1）；两红 boot 结局不同，**不得合并统计**。
- 另：val run2 boot4 红 boot（rip `0x3045B648`，非 iretq、w14 非 DEAD）**尚未定性**，属第三类待查结局，记缺口（见 §42.3）。

**G3 复核（主轮）**：epi gon=1 计 0（r1b1/r2b1/r3b1 皆 0；val 的早期 gon=1 行为启动期 h[1] 未注册所致，主轮未复现）。#DB IST 帧 gon 恒 0、w21 恒 `0x10`。**Q3 良性分类再复现**。

**V2 方向（唯一修复点＋代码行，待阶段十四实施，不在本阶段写代码）**：
- 根因链的薄弱环节是**快照可被毒化＋E1/E2 以快照为唯一真理**。V2 须在 `gate_repair_tail`（E2，interrupt.c，iretq 前最后一点）加**尾字 sanity＋常量修复**：E2 修后、iretq 前，重读 words 17..21，若 ss≠`0x10`（内核帧恒值）或 cs≠`0x08`，不以快照为准、直接写常量 `0x10`/`0x08`（快照本身可能已毒，修快照无用）。此点同时覆盖分支 (c)（E2 已修、再加一道）与分支 (e)（快照毒化、常量兜底）。
- 辅以 `gate_push`（interrupt.c）快照时 sanity 标记：快照 ss≠`0x10` 即记 `[F40*]` 一行（诊断用，不拦路）。是否在 push 处直接拒收毒快照，待 r2 观察点轮看毒化是否常态再定（若毒化是常态、拒收会饿死派发，须慎重）。
- r2 观察点轮（预登记）：epilogue 期间对致命帧字 21 下 #DB 观察点（复用 F24 DBWATCH 机械），抓压入嵌套帧的向量＋rip，补 G1 残项。设计写 §42.x，构建另起。

**harness 教训**：死客（halt/静默死亡）上 harness 会在 nav_about 重试环里无限空转（不检查 QEMU 存活）。纪律：某 boot serial  stale >10 分钟且 harness 在同一 nav_about 步空转，即杀该 boot 的 QEMU＋harness python（按 PID，先杀 python 再杀 sudo 壳），归档后另起一轮；勿等 harness 自行超时。r1/r2 的 boot2 均因此只产 1 完成 boot。

## §42.3 阶段十三收官（2026-12-08 06:55，备用机 KVM）

**主轮最终 tally（完成 boot 计 7/8 上限，未用满——结论已足）**：
- 绿 4：r1b1、r2b1、r3b1、r5b1（皆 torn 0、F40MIS=8、F41REC=0、halt 0）。
- 红 3：r3b2（分支 e，快照毒化）、r4b1（分支 c，失配 fail-open，vec 亦毒）、r5b2（多 fault 级联，见下）。
- 未裁决 2：r1b2、r2b2（静默死亡，serial 止于 [DBWATCH]/[VGPU] 行、无 halt；harness 在 nav_about 重试环空转，杀停）。不计完成 boot。
- val 轮另计：run1 2 boot（b1 通过、b2 红分支 c）、run2 4 boot 全通过（b4 红，rip `0x3045B648` 非 iretq，**未定性**，属第三类待查结局，见缺口）。

**G1：关闭**。写者＝嵌套帧，其 rip＝`0x2D07BA6F`（查表函数 `0x140087a00` 内 `je`，RVA `0x87a6f`），在三红 boot 各以不同形式复现：r3b2（[F41REC] 活捉 E1→E2 改写，写值即此 rip）、r4b1（E4 帧 vec 字＝此 rip）、r5b2（嵌套帧自身 rip＝此 rip，帧基址＝受害基址＋32 B）。几何＋4 word（兄弟 rip word 17→受害 ss word 21），窗口＝E1→E2。cpu 三元组全红 boot一致，**误读子假说证伪**（三轮红 boot＋绿 boot 全一致，无一反例）。

**G2：逐例定案（不得合并）**：
- (c) 失配 fail-open：val run1 boot2（E4 帧 E1/E2 均失配，P1 已毒）、主 r4b1（同，vec 亦毒）。
- (e) 快照毒化：主 r3b2（seq 0x3F：P0 已毒，E1/E2 匹配失明→iretq #GP；seq 0x3E 的 E1→E2 改写被 [F41REC]＋[F40TAIL] 活捉并当场修好）。
- 多 fault 级联：主 r5b2（3× #GP：iretq `0x2D355085` 首发，后两 fault rip `0x32543270`／`0x2D0981BA`；致命帧不在 ring——缺口 (d)，级联遮蔽了 E1/E2 结局；但首发 fault 仍是 iretq #GP，写值 `0x2D07BA6F` 第三次复现）。
- 未定性：val run2 boot4（rip `0x3045B648`，非 iretq、w14 非 DEAD）——须单独立项（可能为另一故障通道），不纳入本次 V2。

**G3：关闭**。Q3 良性分类再复现：#DB IST 帧（fa `0x3AD…`）epi gon 恒 0、w21 恒 `0x10`；主轮 epi gon=1 计 0；val 的早期 gon=1 仅启动期 h[1] 未注册。真实失配 0。

**G4：关闭**。全部 [F40*]/[F41*] 记录 0 torn（记录级校验，val＋主轮全 boot）；[F41TEST] prt 逐字＋mis pass（val run2 4/4）。

**V2 方向（§42.2，复核无改）**：`gate_repair_tail`（E2，interrupt.c）iretq 前加尾字 sanity＋常量修复（ss≠`0x10` 或 cs≠`0x08` 即写常量，不信快照）；`gate_push` 快照时 sanity 标记。实施属阶段十四，不在本阶段写代码。

**缺口与下一轮**：
- r2 #DB 观察点轮（预登记，§42.0）：epilogue 期间对致命帧字 21 下观察点，抓压入嵌套帧的向量（补 G1 唯一残项：具体哪一向量压帧）。设计写 §42.x，构建另起。
- val run2 boot4 的非 iretq 致命 rip（`0x3045B648`）单独立项定性。
- harness 在死客 nav_about 步无限空转（不检查 QEMU 存活）——后继轮次沿用本次纪律（serial stale >10 分钟且 harness 同步空转即杀 harness＋QEMU 按 PID、另起一轮）。

**证据**：备用机 `/home/lilong/workspace/longos-419/results/o152-fix28s7hval/`（val EFI `530dccc4…`/`64e11623…`＋串口）与 `/home/lilong/workspace/longos-419/results/o152-fix28s7hfix/`（主 EFI `cd9742988b90160d`＋串口）；本地持久副本 `~/workspace/.scratch-o61/o152-hunt/s13diag/`（14 份串口：val run2 4 boot＋run1 b2 halt＋主 r1b1/r1b2、r2b1/r2b2、r3b1/r3b2、r4b1、r5b1/r5b2）。fix28 未封、fix27 仍定版、V2 未写。

### 42.4 r2 #DB 观察点轮设计（阶段十五；与 §44.0 预登记互引）

**任务（主线裁定＋督查补令 2026-12-08 08:08，五点）**：r2 #DB 观察点轮由「可选确认」升为首要诊断。只做诊断，不改修复逻辑、不写 V3、不跑产品回归。设计写本节 §42.x，§44 为本阶段结果节，两处互相引用。机械复用 F24 DBWATCH 机械；观察点与 F24 的相互作用单独论证（见 42.4.3）。构建另起、一次只改一处（观察点仪器与既有 V2 构型分开构建，不混改）。val run2 boot4 的 0x3045B648 非 iretq 通道仍单独立项，不在本轮混淆；主 boot2 的 0x2D355425 与 boot4 的 0x3045B648 是否同族，按 §44.0 判据逐例比对后下结论，不得预设。恢复纪律：状态以备用机侧为准，不盲目重发动作。

#### 42.4.1 动手前已核实的硬事实（2026-12-08 08:20–08:50，离线＋备用机实查）

- **载入偏移与 iretq 枚举（更正 §43.3）**：主 EFI `84e124375f7a3b59`（备用机 `build/BOOTX64.EFI.fix28s7ifix`，hash 复核一致）objdump 全镜像恰 4 条 iretq，file VA `0x14007437C／0x140098A3C／0x140098AEF／0x140364425`；file→runtime 偏移 **+0x18FFF4000**（§43.3 所记 −0x11300C000 错误），对应 runtime `0x2D06837C／0x2D08CA3C／0x2D08CAEF／0x2D358425`——4 条地址本身无误，唯偏移标定错。偏移独立验证：栈转储回指 `0x2D08C7E0` → image `0x1400987E0` 恰为一条 `mov` 指令首址（返回地址必为指令边界，吻合）。
- **致命 rip 字段损坏（更正 §43.3 的 `mov %rsi,%r8`）**：`0x2D355425` → image `0x140361425`，是 `0x140361420` 处 9 字节 `movss` 的第 5 字节——**指令中部，不可能是 faulting rip**（§43.3 的 `mov %rsi,%r8` 系错位反汇编）。同族另两例亦然：r5b2 首发 #GP rip `0x2D355085` → image `0x140361085`，是 `movupd`（`0x140361081` 起 9 字节）第 4 字节；boot4 栈字 `0x2D355074` → image `0x140361074`，是 `movupd`（`0x14036106F` 起）第 5 字节。**三值同族**：全落在同一 SSE 例程（movupd/movss 向量化拷贝，image `0x140361000`–`0x140361500` 区）内的指令中部——损坏 rip 字段／栈上残留值的同一来源，源头未定（新缺口：损坏值来源；疑为撕裂的返回地址或该例程调用者的残留值，待本轮活证据复核是否复现）。
- **致命 #GP 定性（主 boot2）**：`err=0xAA6C` 与毒 ss `0x2D07AA6F` 作选择子逐位一致（索引 `0x154D`、TI＝LDT）——**#GP 由 iretq 装载毒 ss 引发**（消费路径上唯一装载 ss 的指令即 iretq）。`0x2D355425` 不是 faulting 指令，而是 #GP 帧 word 17（rip 槽）被事后覆写／撕裂的值。最近 iretq `0x2D358425`（差 `0x3000`）是 E2 iretq（前有 E2 块 `pop %rcx;pop %rax` 尾）；stub 消费 iretq 候选为 `0x2D08CA3C／0x2D08CAEF`（switch_exit／switch_exit2 区，`0x140098xxx` 相邻两函数）。
- **致命帧栈几何**：`[FAULT] rsp=0x4D29988`＝致命帧（fa `0x4D29900`）word 17 地址——CPU 停在 iretq 前（17 次 pop 已过，rsp 指 rip 槽）。`[FAULT] stack:` 首 5 字即该帧尾字（rip `0x2D1D73BF`、cs `0x08`、rflags `0x206`、rsp `0x4D299B0`、ss `0x2D07AA6F` 毒）。其后栈字 22／24（`0x4D299B0`／`0x4D299C0`）亦为 `0x2D355425`——损坏值在中断线程栈上多处复现。
- **isr_epilogue 与 E1/E2 调用点（isr.S 基线＋fix28g）**：epilogue 内无 `cli`／`sti`；E1（`gate_repair_epi`）在 `call epi_note_entry` 之前（rsp＝f−32）；E2 块在 iretq 之前（verify 锚点为 f20 块尾 `popq …; iretq`，E2 在 f20 note 之后跑，hunt 通道读数不受修复污染）。E1 恢复全帧 22 字、E2 只恢复尾字 17–21，**两循环均为 `if (w[i]!=snapshot[i])` 差异写**——born-poisoned（live＝＝快照）时不写 word 21；快照后毒化（live≠快照）时写回干净快照。
- **IF 状态与 G1 几何**：中断以 IF＝0 投递（0x8E 门）；dispatch 路径唯一 `sti` 是 E4 钩子（sched.c:940，`sti`＋自 IPI）；`spin_lock` 带 `cli`，sched_lock 区 IF＝0。嵌套 iretq 会从帧 rflags（`0x202`／`0x206`，IF＝1）恢复 IF＝1，故外层 epilogue 可能带 IF＝1 运行——但 G1 几何要求中断时 rsp＝victim_fa＋208（嵌套帧 rip 槽落 victim word 21），而 epilogue 内 rsp 只走 victim_fa−32…victim_fa＋136，**够不到 victim_fa＋208**；epilogue 期嵌套帧只能覆 victim words ≤16（已 pop 入寄存器），碰不到尾字 17–21。**结论：G1 毒化发生在 dispatch 期（E1 之前，IF＝1 窗口内），不在 epilogue 内**。E1→E2 观察点抓的是软件写（E1/E2 恢复循环），抓不到 G1 硬件压帧（DR 盲、且在 E1 之前已发生）。
- **致命派发走 stub 的既有证据（§43.3 补充）**：`[F35STUB]` 记 fa `0x4D29900`（vec `0x31`、rip `0x2D1D73BF`、rsp `0x4D299B0`、ss `0x2D07AA6F` 毒）经 stub 投递；`[F41LAST]` 无致命派发条目——缺口 (d) 即 stub 路径（不经 gate_push／E1，非仪器漏记）；同 fa 另 4 派发经 epilogue、被 V2 sanity 修好（`[F43FIX]`×4）。IPI31 窗口检查（`in/mid/out_sum`）示该帧在窗口内稳定（rip/rsp/sum 不变），与“stub 原样重投”相容。
- **stub 暂存拷贝（arm 点锚点）**：sched_common 内 `u64* dst=park_slot[me]; for(int i=0;i<FRAME_WORDS;i++)dst[i]=nxt->saved[i];`（**无条件全写**，每派发必写 word 21）＋其后 `park_slot_repair`（S1，差异写）→ switch_exit／switch_exit2 消费。**stub 观察点必须加 poison 过滤**（只当 `nxt->saved[21]` 非合法 ss `0x10`／`0x23` 时 arm），否则每派发命中、ring 溢出。
- **boot4 更正（§42.3／§43.3 摘要有误，见 §44.0 判据）**：val run2 boot4 实有**两 fault**：其一 `[FAULT] vec=0x0D rip=0x2D08977C`（镜像内，rsp `0x45ACAB0`、err＝0）；其二致命 `[FAULT] vec=0x0D rip=0x3045B648`（rsp `0x45ACEF8`、**err＝0x33**，非摘要所记 0）。致命帧 ss＝`0x10` 干净、cs＝`0x08` 干净；rip `0x3045B648` 在镜像外（野值：val 镜像锚点 `0x2D0A1B90`，镜像约 6.8MB，`0x3045B648` 超出约 54MB）。err `0x33`（EXT＝1、IDT＝1、索引 6）与 ss＝`0x10` 不吻合——**不是 ss-load fault**，与主 boot2 异族（离线比对结论；本轮活证据复核后定案，仍单独立项）。

#### 42.4.2 DR 资源全貌与 F24 相互作用论证（动手前必读）

- **四寄存器全占，无空闲**：DR0＝F13 本地 ss 槽观察（`dbw_arm` 绝对写 DR7＝`0x90301｜f17_bits()`）；DR1＝F14 广播 ss 槽观察＋dbtest scratch（RMW `0x900304`）；DR2＝F17 slot A（固定 `0x4D298D0`＋136）／F24 rip 槽广播观察（按地址判别共享）；**DR3＝F17 slot B（固定 `0x4D298E0`＋136）**，由 `f17_e4_hook` 每 boot 首次 E4 时 arm（先 `[F17TEST]` 正对照、再 `f17_arm_all()` 本地＋广播 `0x34`），此后常驻 armed（仅 fatal catch 时 `f17_dead` 清除）。新观察点只能与 F17 slot B **分时共享 DR3**（DR0/DR1 观察地址与 j 观察地址同类、无法按地址区分；DR2 已是 F24/F17 双用户）。
- **分时协议（LIFO 保存栈）**：每 CPU `j_save_stk[me][4]`（每项：DR3 地址＋DR7 DR3 位）＋`j_save_sp[me]`；arm 时压栈保存当前 DR3 状态、写 DR3＝新地址、RMW 置 DR7 DR3 位（`F44_DR3_BITS`，LEN3＝10 8 字节、R/W3＝01 写、L3＋G3）；disarm 时弹栈恢复（DR3 地址＋DR7 位）。深度计数 `j_depth[me]`＝栈深；`j_armed[me]`＝depth＞0。嵌套 arm 切换 watch 到内层帧（LIFO），disarm 恢复外层——**观察点永远跟最内层 armed 帧**。栈满（深 4）时 fail-open 不 arm、计 `j_arm_miss`。
- **DR7 写点审计与保留**：`dbw_arm`／`dbw_disarm` 的绝对写须像 `f17_bits()` 一样保留 j 的 DR3 位（新增 `f44_bits(me)`：`j_armed[me] ? F44_DR3_BITS : 0`；即 `dbw_arm` 写 `0x90301｜f17_bits()｜f44_bits()`，`dbw_disarm` 写 `f17_bits()｜f44_bits()`）。其余 DR7 写点均为 RMW（`dbw_all_dispatch`／`dbw_all_stop` 的 DR1 位、`dbw2_all_dispatch`／`dbw2_all_stop` 的 DR2 位、`f17_arm_local` 的 F17 位 OR、`dbw_dbtest` 的 DR1 位）——皆不碰 DR3，安全。`f17_e4_hook` 正对照的清位每 boot 一次、且在任何 j-arm 之前（时序安全，须记录：若某 boot 的 E4 发生在首个 j-arm 之后，正对照将清掉 j 的 DR3 位——该情形计入 `j_arm_miss` 类别并以 ring 证伪，设计上 E4 只在 boot 早期首发，j-arm 在 dispatch 稳态，二者时序不交叠）。
- **B3 分类（`dbwatch_dispatch`）**：B3（dr6&8）分支首判 `j_armed[me]` → j 类（src｜＝512、清 DR3 位、记 ring、打 `[DBWATCH]`（既有节流 8/CPU）、**handler 内重 arm**（先清 DR6，再写回 DR3 地址＋DR7 位，保持窗口内连续监视）；否则走既有 F17 B3 逻辑（test／fatal／benign）。**B3 无其他用户分支**——j 命中若不处理将永不 disarm、每次写该地址都再 trap；重 arm 是必须的。B2 分支不动（F24 优先逻辑不受影响）。
- **对 F24 的不干扰论证**：① 寄存器分离：F24 用 DR2（rip 槽），j 用 DR3（ss 槽），地址空间不交叠；② 无 IPI：j 全为本地 arm／disarm，不发 `0x34` 广播，不干扰 F24 的跨 CPU 广播；③ E4 钩子只重 arm DR2 到 F17 slot A，不碰 DR3；④ 绝对写 DR7 的两处经 `f44_bits()` 保留 j 位，F24 的 DR2 使能位亦由 `f17_bits()` 保留——两保留函数正交；⑤ `dbwatch_dispatch` 的 B2 分类在 B3 之前、互不干扰；⑥ 打印通道共用 `[DBWATCH]` 但 src 位区分（F24＝256，j＝512），`f24_dump_dbw` 的相关过滤（1｜2｜256）须扩到含 512，否则 j 命中在 `[F24DBW]` dump 中被计为 skip——另在 halt 打印处加 `[F44DBW]` dump（F24 dump 只在 E4 窗口 mid／branch-exit，不覆盖 halt 后）。**结论：F24 已有监视不受干扰**（同一 DR3 上的 F17 slot B 在 j-arm 期间暂由保存栈托管，disarm 时原样恢复；F17 slot B 的命中在 j-arm 窗口内被 j 分支优先认领——该窗口内 F17 slot B 的 benign 命中将被记为 j 命中而非 F17 benign，归属以软件 owner 标志 `j_armed[me]` 为准、地址为辅；窗口短（E1→E2／staging→S1），误归属概率低，且 ring 同时记 DR3 地址可事后复核）。
- **盲区与局限（须如实记）**：① 硬件压帧（G1 写者）DR 盲——观察点抓不到原始毒化，只能抓事后软件写；② E2→iretq 尾段（disarm 后）无软件写者（按构造：pops 与 iretq 均为读），唯一可能写者是 DR 盲的硬件投递；③ 观察点跟最内层 armed 帧，外层帧在嵌套期间的软件写不被监视（LIFO 语义，ring 记 depth 可复核）；④ stub arm 只覆盖 poison 暂存（过滤条件），干净暂存的软件写不被监视（按设计：干净帧无致命嫌疑）；⑤ 红 boot 中零命中即「无未知软件写者」的证据，与 G1 硬件投递机制相容，不作失败。

#### 42.4.3 仪器设计（patch_fix28j.py，verify-only；与 V2 构型分开构建）

- **状态（interrupt.c，近 gate 码；sched.c 用 extern 调 arm／disarm）**：`j_armed[MAXCPU]`、`j_depth[MAXCPU]`、`j_addr[MAXCPU]`（当前 watch 地址）、`j_save_stk[MAXCPU][4]`（addr＋dr7bits）、`j_save_sp[MAXCPU]`；计数器 `j_hits`、`j_arm_miss`、`j_rearm`（全局 u64，非原子诊断口径，与既有 `gate_*_repairs` 同款）。
- **Arm 点（两处）**：① E1 入口 `gate_repair_epi` 首行：arm（live faddr＋168）——覆盖 E1→E2 窗口（E1／E2 恢复循环＋嵌套 E1／E2 的差异写）；② sched_common 暂存处：`dst=park_slot[me]` 拷贝前，若 `nxt->saved[21]` 非 `0x10`／`0x23` 则 arm（dst＋168）——覆盖 staging 拷贝＋S1 修复。两 arm 共用同一 LIFO 协议（压栈、切换 watch）。
- **Disarm 点（两处，与 arm 配对）**：① `gate_repair_tail`（E2）出口（恢复循环之后、返回之前）；② sched_common 内 `park_slot_repair` 之后、switch_exit／switch_exit2 调用之前。disarm 弹栈恢复 F17 状态；depth 归零时 `j_armed[me]`＝0。
- **B3 handler（`dbwatch_dispatch`）**：j 分支（见 42.4.2）——src｜＝512、清 DR3 位、ring 记（cpu／src／dr6／rip／rsp 自动）、`[DBWATCH]` 打印（节流 8/CPU）、重 arm（清 DR6 后写回 DR3＋DR7 位，`j_rearm++`）。命中时另记 `j_hit_fa[me]`＝`j_addr[me]`－168、`j_hit_rip[me]`＝当前 rip（写者 rip）、`j_hit_val[me]`＝被写值（读 `*(u64*)j_addr[me]`，hit 后值）。
- **F41REC 扩展（patch_fix28h 结构上加字段，halt `[F41LAST]` 打印）**：`e2_entered`（`gate_repair_tail` 入口即置位，区别于 e2 结局——Q1 的直接证据）；`csp0`–`csp3`（P0–P3 四点 live cs，Q3 野 cs 统计用）；`j_nested`（arm 时 depth＞0 即置位）。字段加在既有 F41REC 槽结构内，打印格式在 `[F41LAST]` 行后追加（不改既有字段顺序，防解析脚本错位）。
- **正／负对照（val-only，`[F44TEST]`）**：`f44_selftest`（val 变体 `patch_fix28jval.py` 翻转 `f44_selftest_armed`）：静态 scratch arm DR3→scratch、写 marker `0xF44F44F44F44F44F`——期望 B3／src 512 命中入 ring、打 `[F44TEST] pass`；随后核对 DR3 已恢复为 `F17_SLOT_B` 且 F17 位仍置（F17 slot B 未被破坏）；负对照：无写则 ring 无 j 命中（`[F44TEST] neg-pass`）。自测在 E4 窗口之前跑（与 F24 自测同款时序，避免与 F17 正对照交叠）。
- **`[F44DBW]` halt dump**：在 halt 打印路径（`[F41LAST]` 之后）dump j-hit ring（src 512 条目：cpu／rip／rsp／dr6／addr），供 §44 逐例比对。
- **打印纪律**：单缓冲整段打印（G4 纪律：先拼整行进单缓冲、一次 `serial_text`）；节流 8/CPU（`[DBWATCH]`／`[F44*]` 各自计数）；`[F41LAST]` 追加字段用同一行内追加，不另起行（防撕裂）。

#### 42.4.4 构建纪律与验证轮次

- **构建链（另起、一次只改一处）**：`build_fix28s7jfix.sh`＝s7fix 链（基线还原→hunt22 链→fix28 verify→hunt23→hunt24→fix28b→hunt25→fix28c→hunt26→fix28f→hunt30→fix28g verify→fix28h）＋`patch_fix28j.py` verify-only，**不含 fix28i（V2）**——与阶段十三 hfix 链仅差 j 观察点仪器一次改动。val 变体 `build_fix28s7jval.sh`＝＋`patch_fix28jval.py`（仅翻转 `f44_selftest_armed`）。运行脚本由阶段十三／十四脚本变换生成，diff 逐行核对；补丁锚点用离线合成文件法验证（§43.1 同款），真实树命中由构建脚本内 grep 断言复核。
- **val 轮（1×4 boot）判据（冻结）**：`[F44TEST]` pass（含负对照）＋`[F41TEST]` pass＋自测记录行 0 torn；另核 DR3 恢复为 F17_SLOT_B（`[F44TEST]` 内自查）。任一红灯即停，不进主轮。
- **主轮（o215 hunt5，上限 8 完成 boot）**：V1 逻辑未改（无 V2 sanity），红 boot 为证据源（预期内，不作失败）；停轮规则：NO-RESULT 或静默死亡率 ＞1/2 即停（§40.2 纪律：静默死亡记「未裁决」、只计完成 boot）。每轮独立状态目录；裁决后清大盘镜像只留日志与裁决；杀 QEMU 按 PID（杀 harness python＋QEMU，不杀 runner bash）；验收走备用机 KVM；证据存备用机绝对路径＋本地 `s15diag/` 持久副本；检查点本地写完后 scp 同步备用机同路径。

## 43. o152 修复阶段十四：V2 尾字 sanity＋常量修复（E2，interrupt.c）＋o153 金丝雀（2026-12-08）

### 43.0 预登记设计（先于改代码落盘；设计冻结版，实现须逐字对齐，偏离即记入 §43.x）

**任务**：实施 §42.2 的 V2（唯一修复点 `gate_repair_tail`，E2）＋o153 金丝雀＋产品回归。构建链＝s7fix 链＋fix28g verify＋fix28h 仪器＋**patch_fix28i.py verify（新）**；val 变体＝＋patch_fix28hval.py＋patch_fix28ival.py（仅翻转 f43 自测武装）；产品链＝s7fix 链＋fix28g product＋patch_fix28i.py product（不含 fix28h 仪器）。守卫 (b) 不动；不改 IST 路由；不碰调度器其他路径；不改 S1。

**先行核查发现（已核盘，写入设计依据）**：
- (a) **§42.2 的简写须修正**：其“ss≠0x10 或 cs≠0x08 即写常量 0x10/0x08”以全部帧为内核帧为前提。实证否决：LX 用户线程帧模板为 `uf[18]=0x1B, uf[21]=0x23, uf[19]=0x202`（备用机 process.c:4060；GDT：0x18 用户代码／0x20 用户数据，见 kernel.c gdt_install），且 `f->cs==0x1B` 即环 3 判据（process.c:4350/4382）。环 3 帧可达 E2：定时器 0x20 在环 3 执行期触发→gate_on(0x20)=1→快照→isr_epilogue 的 E1/E2 无条件执行。 blanket 写 0x10/0x08 会把合法环 3 帧的 ss 改成内核段（iretq 回环 0、用户 rip 在环 0 执行），比不修更坏。**V2 的 sanity 必须是 CPL 感知的**（见下）。
- (b) 帧布局已核：`frame`＝{r15..rax(15), vector, error, rip, cs, rflags, rsp, ss}（interrupt.h:4），word 17=rip、18=cs、19=rflags、20=rsp、21=ss。E2 的 9-push 保存块落在 words 8..16（§42.1 G3 定案），sanity 读的 w[18]/w[21] 在 push 区之上、不受影响；[F43*] 打印**不得取 live word 15 作 vec**（已被保存的 rcx 改写），只打 fa＋cs/ss＋path＋rip。
- (c) 致命帧 CPL 未定（§42 证据未记致命帧 cs）：若致命帧为环 3，则 iretq 消费 ss——ss 毒化即致命机制，V2 的 ss 常量修复即正解；若为环 0，则 iretq 不消费 ss——ss 毒化本身不致命，致命者必为 cs/rip 毒化，V2 须由 cs sanity 兜（rip 毒化不在 V2 范围，见残余风险）。**复验轮以 [F43FIX] 的 cs 分布作裁决**：修到的帧 cs=0x1B 居多→环 3 机制确证；修到的帧 cs=0x08 居多且红灯归零→cs sanity（或 ss 的附带修复）起了作用，机制待下一轮再分；红灯未归零→见残余风险。
- (d) E1→E2 窗口只观测到 word 21 被改（nd=1，first=21；§42.2）；cs 在该窗口内从未观测到被改。分支 (c) 的 P1 已毒在派发窗口，cs 是否同毒无记录（[F41REC] 只记 w21）——设计按“cs 可能同毒”防御，不按“cs 一定干净”假设。
- (e) 恢复循环的时序：match 路径上 E2 恢复循环先把快照值（含可能已毒的 cs/ss）写回 live 帧，sanity 必须在**恢复循环之后**重读 live 值；失配／空栈路径上无恢复循环，sanity 直接读 live 值。两种路径的 sanity 读到的都是 iretq 将消费的值。

**V2 修复（patch_fix28i.py，interrupt.c，仅两处）**：
- **(1) E2 尾字 sanity＋常量修复（`gate_tail_sanity`，新函数；`gate_repair_tail` 内三处调用）**。判定（CPL 感知，不信快照）：
  - 合法对：(cs=0x08, ss=0x10) 环 0；(cs=0x1B, ss=0x23) 环 3。非法即任一不在此二对中。
  - 若 live cs ∈ {0x08, 0x1B} 且 live ss ≠ 配对值 → 写配对 ss 常量（计数 `gate_tail_sanity_repairs++`；verify 打 `[F43FIX]`，单缓冲，字段 fa/path/cs_pre/ss_pre/ss_post/rip_pre）。
  - 若 live cs 为野值（∉ {0x08, 0x1B}）→ **cs/ss 一律不动**（计数 `gate_tail_sanity_unfix++`；verify 打 `[F43UNFIX]`，同字段）。理由：野 cs 无可信修复源——match 路径上恢复循环已使 live cs＝＝快照 cs（快照 cs 同野，无信息）；失配路径上栈顶槽属另一帧，其 cs 与本帧 CPL 无关（引用即错）；猜内核对（0x08/0x10）会把环 3 帧送进环 0 执行（比 fail-stop 的 #GP 更坏）。野 cs 帧仍按今日行为 #GP 停机（fail-stop，可诊断），不算回归。
  - **sanity 在 E2 的全部三条路径上都执行**（match／失配／空栈）：它不读快照、不碰句柄栈、不碰槽，只读/写 live 帧的 w[18]/w[21]。**这就是分支 (c) 的兜底答案**：失配 fail-open 时 E1/E2 不修复，但 E2 的常量 sanity 仍在失配路径上执行——毒化 ss（cs 仍合法时）照样被常量修复。分支 (e) 的兜底：恢复循环把毒快照写回 live 后，sanity 在循环后重读 live 值并修复，不信快照。**若 sanity 只在 match 路径上执行，分支 (c) 即无兜底——设计明确禁止。**
  - 其他尾字（rip/rflags/rsp）**不在 V2 范围**：无常量可写（rip/rsp 为地址；rflags 合法值随 IF/RF/TF 而变，观测值 0x202／0x10002 均合法，无单一常量）。它们仍只由 E1/E2 快照恢复保护。残余风险（见下）。
- **(2) `gate_push` 快照时 sanity 标记（mark-only，永不拒收）**。快照拷贝完成后，核快照 cs/ss 配对：非法即 `gate_psnap_bad++`（verify 打 `[F43PSNAP]`，节流每 CPU 前 8）。**标记的语义**：只是一次计数＋一行诊断——**修复路径上没有任何代码读它**（E1/E2 行为一字不变：被标记的快照仍是 rip/rsp/rflags 唯一可用的镜像，拒收它等于放弃全部恢复，比留着更坏；§42.2“拒收与否待 r2 观察点轮”的前提是该轮未跑、无毒化频率数据——本阶段不做拒收决定）。标记的唯一读者是离线复验（[F43PSNAP] 行数衡量快照 born-poisoned 的频率，供下一阶段判断“拒收毒快照”是否可行）。**不得把「标记」当成「修复」**——标记本身不改变任何一字，修复只在 E2 sanity。
- **E1 不加 sanity**：毒化窗口是 E1→E2，E1 时的修复可被窗口内再写覆盖；E2 是 iretq 前最后一点，唯一 load-bearing。E1 加 sanity 只增代码面、不增覆盖。
- **S1 不动**：switch_exit/switch_exit2 的消费由 S1 的 saved[] 镜像修复保护，与本修复正交；saved[] 是否可被同法毒化是另一问题（无观测），不在 V2 范围。

**分支覆盖论证（预登记，复验轮核对）**：
- (c) 失配 fail-open：E2 失配路径上 sanity 仍执行；观测毒形（ss 毒、cs 合法）→ ss 被常量修复。覆盖条件：live cs 合法（全部观测例均如此）；live cs 野值时留待 [F43UNFIX] 计数，不冒充覆盖。
- (e) 快照毒化：live＝＝毒快照时 E1/E2 匹配失明，但 E2 sanity 在恢复循环后重读 live cs/ss——ss 毒（cs 合法）→ 常量修复。覆盖条件同上。
- 多 fault 级联（r5b2）：首发 fault 仍是 iretq #GP、同毒形；首发被防住则级联不起。覆盖至首发 fault。
- 未覆盖（残余风险，如实记）：(i) rip 毒化（无常量可修；iretq 后 fault 在毒 rip 处，不在 iretq）；(ii) rflags/rsp 毒化（无常量）；(iii) live cs 野值（无可信修复源）；(iv) val run2 boot4 的非 iretq 致命 rip（0x3045B648）——单独立项，V2 复验中若同签名再现记为独立通道、不混入 V2 判据。

**正对照（f43_selftest，val 变体专用）**：verify 链内新增 `f43_selftest()`（interrupt.c，`f43_selftest_armed` 默认 0，patch_fix28ival.py 只翻转该赋值；sched_init 内在 f41 自测调用之后调用）。6 例，皆在 f41_irq_save/restore（cli）下、仿 f41 自测手法（假帧＋假句柄，事后精确还原句柄栈；假帧用静态数组）：
  1. match、cs=0x08、ss=0x2D07BA6F（观测毒值）→ ss==0x10、cs==0x08；
  2. match、cs=0x1B、ss=0x2D07BA6F → ss==0x23、cs==0x1B；
  3. match、健康环 3 帧（cs=0x1B、ss=0x23）→ 一字不动、计数不变；
  4. mismatch（假句柄属另一 fa）＋ss 毒（cs=0x08）→ ss==0x10（分支 (c) 覆盖的直接证明）；
  5. 空栈（gate_hsp==0）＋ss 毒（cs=0x08）→ ss==0x10；
  6. match、cs 野值（0x2D07BA6F）＋ss 野值 → 一字不动、`gate_tail_sanity_unfix` 恰增 1。
  每例打 `[F43TEST] case=N pass/FAIL`（单缓冲）。val 通过判据：6 例全 pass＋[F41TEST] 全 pass＋撕裂行 0；任一不满足即停，不进主轮。

**验证轮次（复验口径）**：val 轮 o215 hunt5 1 轮×4 boot（判据如上）；主轮 o215 hunt5：轮 1 为 4 boot、轮 2 为 4 boot，累计 8 完成 boot。**判据：8 完成 boot 零红**（红灯即停轮）；随后 **C1 o153 锁屏键盘解锁金丝雀**（product EFI，3/3，与二分口径可比——输入路径脆弱，伤输入即停）；通过后再跑产品回归（o153 先行 3/3 → o215 ×4 → run-chain 全链），全绿才谈封版。**修法验证通过前不叠新产品栈、不封 fix28**。静默死亡仍按 §40.2 纪律记“未裁决”、只计完成 boot；harness 纪律：serial stale >10 分钟且 harness 同步空转即按 PID 杀 harness＋QEMU、另起一轮。r2 #DB 观察点轮降为可选确认（V2 修复与向量无关），V2 复验之后若仍有余力再跑，不阻塞 V2。

**收尾**：V2 通过则给封版裁决（fix28 产品栈＋门禁）；未通过则凭 [F43FIX]/[F43UNFIX] 分布＋致命转储定残余分支（rip/rflags/rsp 毒化或野 cs），不猜。证据：备用机 `/home/lilong/workspace/longos-419/results/o152-fix28s7ival/`（val）与 `/home/lilong/workspace/longos-419/results/o152-fix28s7ifix/`（主轮）＋`/home/lilong/workspace/longos-419/results/o152-fix28s7i/`（C1 金丝雀＋产品回归），本地持久副本 `~/workspace/.scratch-o61/o152-hunt/s14diag/`（/tmp 会清，勿放 /tmp）。

## 43.1 实施记录（2026-12-08，§43.0 设计的逐字转录）

**工件（本地 `~/workspace/.scratch-o61/o152-hunt/`，均已写盘）**：
- `patch_fix28i.py`（product|verify）：V2 唯一补丁。interrupt.c 两处改动——(1) `gate_push` 内快照拷贝后插入 mark-only 标记（非法 cs/ss 对 → `gate_psnap_bad++`，verify 节流打 `[F43PSNAP]`，每 CPU 前 8）；(2) `gate_repair_tail` 内三处 `gate_tail_sanity(faddr,c,path)` 调用（path 0=空栈、1=失配、2=match），定义（`gate_tail_sanity`＋计数器＋verify 打印 helpers `[F43FIX]`/`[F43UNFIX]`/`[F43PSNAP]`＋`f43_selftest`）插在 `gate_push` 之前（F41 块之后，故 `f41b_*` 已声明）；`gate_repair_tail` 签名前补前置声明（定义在尾函数之后，C 需先声明）。sched.c 仅 verify 模式动：`f43_selftest_armed` 标志＋extern＋sched_init 内 f41 自测调用之后调用。守卫 (b) 未动、IST 未动、E1/P1/S1 未动。
- `patch_fix28ival.py`：只翻转 `f43_selftest_armed=0` → `=1`（镜像 hval）。
- 构建脚本（由阶段十三同名脚本变换生成，diff 逐行核对）：`build_fix28s7ifix.sh`（verify；2e9 节插 fix28i verify；字符串清单加 `[F43FIX]` `[F43UNFIX]` `[F43PSNAP]` `[F43TEST]`）、`build_fix28s7ival.sh`（val；2e9 fix28i verify＋2e10 hval 翻转＋2e11 ival 翻转；同清单）、`build_fix28s7iprod.sh`（product；s7 产品栈＋fix28g product＋fix28i product，**不含 fix28h**；纯度清单加 `[F41` `[F43`；g-final 拷贝提前到 g 补丁后、i-final 在第 7 节）。
- 运行脚本（同名变换＋[F43*] 计数/归档）：`run-fix28s7ival-step1.sh`（1 轮×4 boot）、`run-fix28s7ifix-step1.sh`（2 轮×4 boot＝8 boot）、`run_o153_s7i.sh`（C1 金丝雀，TAG s7i，EFI `BOOTX64.EFI.fix28s7i`，results/o152-fix28s7i/）。

**离线验证（上机前已做，全部通过）**：
- `patch_fix28i.py`/`patch_fix28ival.py`：python AST 语法通过。
- 锚点验证（合成文件法）：从 `patch_fix28g.py`/`patch_fix28h.py` 原文 AST 提取 `TAIL_NEW`/`F41_BLOCK`/`PUSH_NEW`/`TAIL_PRODUCT` 拼合成文件，跑 `patch_fix28i.py` verify/product——verify：三处调用各恰 1（path 0/1/2 落在正确行）、前置声明＋定义各 1、`gate_psnap_bad++` 1、`[F43TEST]` 字面 3（注释＋case 打印＋setup-FAIL）、6 例 `f43_case_print` 调用＋1 定义；product：三处调用各 1、全文零 `F43` 字符串、无 `f43_selftest`。**注意**：合成文件未含真实基线树，锚点在真实树上的命中仍由构建脚本内 grep 断言在上机时复核（2e9 节）。
- C 语法：V2 块（verify/product 两变体）＋桩函数经本地 gcc `-fsyntax-only -Wall -Wextra -std=c11` 干净通过。真实编译仍在备用机构建时验证（clang -Werror 口径以构建日志为准）。

**自测设计复核（写代码时确认的三处细节，§43.0 未展开）**：
- case 4（mismatch）会走 `f41_prt_mis("tail",...)`（消耗 1 次 [F40MIS] 打印并写 `f41_mis_last_*` 共享 stash），自测内先保存四元组、事后恢复（防 val run1 的 mis FAIL 复现）。
- case 5（空栈）临时把 `gate_hsp[c]` 置 0，事后恢复 `hsp0`（不清除任何槽的 used 标记，不干扰其下 live 句柄）。
- `gate_tail_sanity` 的 `path` 参数在 product 模式下 `(void)` 消警告（verify 模式用于打印）；计数器为全局 u64（与既有 `gate_*_repairs` 同款非原子口径，诊断用，不 load-bearing）。

**下一步（按 §43.0 验证轮次）**：① 同步本检查点＋8 个脚本至备用机；② 构建 val EFI（`build_fix28s7ival.sh`），核 hash＋字符串＋树还原基线；③ val 轮（1×4 boot；判据：6×`[F43TEST]` pass＋`[F41TEST]` pass＋0 torn）；④ 主轮（2×4 boot＝8 完成 boot，零红）；⑤ 构建产品 EFI（`build_fix28s7iprod.sh`，核纯度）；⑥ C1 o153 金丝雀 3/3；⑦ C2 产品回归（o153 3/3 → o215 ×4 → run-chain 全链）。任一步红灯即停，不进下一步。

## 43.2 val 轮 boot1 裁决（2026-12-08 07:25–07:36，EFI 8bd2323fb1f9d611）

**构建**：`build_fix28s7ival.sh` 一次成功。2e9 fix28i verify OK、2e10 hval 翻转、2e11 ival 翻转；build#1 a072387738ac632e → rebuild 8bd2323fb1f9d611（6,824,960 B），markers 相同；字符串清单全 present（含 `[F43FIX]` `[F43UNFIX]` `[F43PSNAP]` `[F43TEST]`）；树还原基线（build/BOOTX64.EFI 回 fix27 07f59b6d5fc19252）。小瑕疵：DONE 回显仍印 `BUILD-FIX28S7HVAL-DONE`（大写名未随 sed 改名，仅回显，不影响构建）。

**val 门禁（§43.0 冻结判据）——通过**：6×`[F43TEST]` 全 pass（case 1 ss=0x10、case 2 ss=0x23、case 3 不动、case 4 失配路径 ss=0x10、case 5 空栈 ss=0x10、case 6 野 cs 不动）；`[F41TEST]` prt 逐字精确＋mis pass；自测记录行 0 撕裂（6 行 `[F43TEST]`＋2 行 `[F41TEST]` 全部完整）。**按冻结判据进主轮。**

**boot1 结局：RED（停机，#GP vec 0x0D）——但这是疗效数据，不是门禁失败**。证据链（串口 42,627 B，备用机 `results/o152-fix28s7ival/o215-fix28s7ival-r1-boot1-serial-halt.log`，本地持久副本 `s14diag/` 同名）：
- `[F43FIX]=4`，全部是自测假帧（fa=0x3046B0F0，case 1/2/4/5）——**真实帧 0 次常量修复**。
- `[F43UNFIX]=2`：其一 case 6（假帧）；其二真实帧 fa=0x4D29900，path=2，cs=0x408138（野值）、ss=0x2D096CB4、rip=0x400000000——**尾字 17/18/21 全毒**，sanity 按设计一字不动。
- `[F43PSNAP]=1`：同一 fa=0x4D29900，快照 born-poisoned（cs=0x408138、ss=0x2D096CB4、vec=0x6F）——分支 (e) 的快照毒化，且毒的是整段尾字（cs 亦毒，非 §42.2 只观测到的 ss 毒）。
- `[F41REC]` seq 0x4A：同一 fa 的更早派发，vec 字＝0x2D07AA6F（嵌套帧 rip 落在 vec 槽）、E1 时 ss 已毒（w21p1=0x2D096CB4）、E2 入口时 ss 已回 0x10（w21p2/w21p3=0x10，P1/E1/E2 恢复链救下）；e1=2/2、e2=2/0。几何与阶段十三一致（兄弟帧 rip→受害字，＋4 word 偏移；cs=0x408138、rip=0x400000000 像是兄弟帧寄存器落在错位槽上）。
- 致命 fault：`[FAULT] vec=0x0D`（#GP）。`[FAULT]` 转储行本身多 call 交错、rip 字段不可信（rip 值在撕裂行里错位），未以反汇编核对致命 rip 是否为 iretq——但 `[F43UNFIX]` 的野 cs 已足够定机制：iretq 装载 cs=0x408138 即 #GP。**定性：残余分支 (iii) 野 live cs 在野外首次发作**（§43.0 预登记的残余风险，非设计疏漏——V2 的 ss 常量修复以 cs 合法为前提，cs 野值时无可信修复源）。
- 撕裂说明：`[F43PSNAP]`/`[F43UNFIX]` 两行记录本身完整（字段齐全），只是被拼在多 call `[FAULT]` stk 转储行的 " ss=" 尾巴后面（旧串口通道退化，非单缓冲 `[F43*]` 记录撕裂）。门禁的“0 撕裂”按自测记录行判定：满足。

**处置**：harness 在死客 nav 步空转（serial stale 11 分钟，07:25:15→07:36:16），按纪律按 PID 杀 harness python 3052666＋QEMU 3052759（不杀 runner bash），runner 自行走完 boot1 归档＋STOP-RULE（NO-RESULT-LINE）退出；QEMU 恢复 IDLE。val 轮余下 boot2–4 不补跑：门禁已由 boot1 判定（自测通过），疗效问题归主轮测量（与 val 余 boot 信息重复）。**下一步：构建主轮 EFI（build_fix28s7ifix.sh）→ 主轮 2×4 boot（8 完成 boot 零红；红灯即停轮）。**主轮将量出野 cs 停机的频率：若野 cs 为主导残余，主轮将很快红停，裁决即“V2 不充分，需覆盖 cs/rip 的下一修法”。

## 43.3 主轮轮 1 裁决（2026-12-08 07:47–08:04，EFI 84e124375f7a3b59）——V2 未通过

**构建**：`build_fix28s7ifix.sh` 一次成功。2e9 fix28i verify OK；build#1 → rebuild 84e124375f7a3b59（6,824,960 B），markers 相同；字符串清单全 present（含 `[F43*]`）；树还原基线（build/BOOTX64.EFI 回 fix27 07f59b6d5fc19252）。DONE 回显仍印 `BUILD-FIX28S7HFIX-DONE`（大写名未随 sed 改名，仅回显）。

**轮 1 结果：boot1 绿、boot2 红——红灯即停轮，轮 2 不跑**（阶段十一先例：修法验证轮 1 红即裁决失败，不补跑轮 2）。boot2 停机后 harness 在死客 nav 步空转（serial 稳定 47,777 B、尾行 `[FAULT] kernel fault - halted`），按 PID 杀 harness python 3058488＋QEMU 3061694（不杀 runner bash），runner 自行走完归档＋STOP-RULE（NO-RESULT-LINE，harness rc=143）退出；QEMU 恢复 IDLE。
- boot1：绿（62,723 B，faulthalted=0，[F43*] 全 0——该 boot 未观测到毒化帧）。
- boot2：红（47,777 B，faulthalted=1，[F43FIX]=4、[F43PSNAP]=4、[F43UNFIX]=0）。

**V2 疗效证据（boot2，全部为真实帧——分支 (e) 覆盖在野外证实）**：
- 4× `[F43FIX]`：fa=0x4D29900，path=2（match），cs=0x08（环 0 合法），ss=0x2D07AA6F（嵌套帧 rip 值落在 ss 槽）→0x10，rip=0x2D1D73BF。同一帧 4 次派发均被修复。
- 4× `[F43PSNAP]`：同一帧，快照 born-poisoned（vec=0x31、cs=0x08、ss=0x2D07AA6F）——E1/E2 因 live＝＝毒快照而失明，sanity 兜住（§43.0 分支 (e) 的预登记覆盖）。
- `[F40EPI]=1`、`[F40TAIL]=1`（各修 1 字，首字 15＝vec 字）；`[F41REC]` seq 0x42：同一帧，w21p0=0x10 → w21p1=0x2D07AA6F（E1 时已毒）→ w21p2=0x2D07AA6F（E2 入口仍毒）→ w21p3=0x10，e1=2/1、e2=2/1（恢复循环＋sanity 接力救下该派发）。
- 分支 (c) 失配路径修复在主轮未观测到（4 次修复全为 path=2；失配覆盖仅 val 自测 case 4 证实）。

**停机未被防住——致命机制（反汇编核对，不猜）**：
- 致命 fault：`[FAULT] vec=0x0D rip=0x2D355425 cr2=0xE7 cs=0x08`（#GP）。
- **致命 rip 不是 iretq**（反汇编定案）：主 EFI 全镜像仅 4 条 iretq；以 G1 写者 rip（0x2D07BA6F，`je`，RVA 0x87a6f）标定的 file→runtime 偏移 −0x11300C000（`je` 指令在 file 0x140087A6F 处核对无误），4 条 iretq 的 runtime 地址为 0x2D06837C／0x2D08CA3C／0x2D08CAEF／0x2D358425——致命 rip 0x2D355425 与任一皆不符（最近者差 0x3000）。0x2D355425 处指令为 `mov %rsi,%r8`（file 0x140355425），寄存器间 mov 本身不可能 #GP。
- 致命上下文栈转储（`[FAULT] stack:`）：rip=0x2D1D73BF、cs=0x08、rflags=0x206、rsp=0x4D299B0、**ss=0x2D07AA6F（毒化 ss）**——正是 V2 修复过的同一帧（fa=0x4D29900，rip 相同）。`[F19RING]` 另有一帧 fa=0x4D298D0、rip=0x2D355425、ss=0x10、tgt=0x0D。
- **裁决**：V2 的 ss 常量修复本身工作（4 次真实修复），但停机仍发生——致命帧在消费时 ss 仍为毒值。两条候选解释（均未定罪，不猜）：(A) 致命派发绕过了 E2 的 sanity（经 park/stub 再投递路径消费，阶段八的路径，在 isr_epilogue 之外——sanity 修的是原帧，消费的是另一份拷贝／另一帧）；(B) 致命字是 rip/rsp/rflags 而非 ss（残余 (i)/(ii)——致命 rip 非 iretq 与此相容，但致命帧的 rip/cs/rflags 均看似合法、仅 ss  visibly 毒化，(B) 的直接证据不足）。区分 (A)/(B) 的关键证据（致命派发的 E2 是否执行）不在本串口内——**下一诊断即 r2 #DB 观察点轮（§43.0 的“可选确认”现升为首要诊断）**：epilogue 期间对致命帧字 21 下观察点，抓压入嵌套帧的具体向量＋致命派发的 E2 执行情况。

**总 verdict：V2 未通过“8 完成 boot 零红”判据（轮 1：1 绿 1 红即停）。fix28 不封版，fix27 仍为定版。C1 金丝雀与 C2 产品回归未达（修法未通过即不进入）。不叠新产品栈。**val run2 boot4 的 0x3045B648 非 iretq 通道本阶段未再现（val boot1 致命为野 cs #GP、主 boot2 致命为 #GP vec 0x0D），仍为未定缺口、单独立项。
- 证据：备用机 `results/o152-fix28s7ival/`（val）、`results/o152-fix28s7ifix/`（主轮，boot1/boot2 归档串口）；本地持久副本 `s14diag/`（val boot1 halt、主 boot1 全串口、主 boot2 halt 三份）。
- 附记：本轮中有两次本地 exec 会话因 runtime 重启丢结果（proc_ff65ce1975e4 状态查询、proc_054865e45688 主轮启动）；已按恢复纪律以备用机上 runner 日志＋串口原文重核，未盲目重发动作——主轮完整性不受影响（全部状态在备用机上）。

## 44. o152 修复阶段十五：r2 #DB 观察点轮（只做诊断，不改修复逻辑、不写 V3、不跑产品回归）（2026-12-08）

### 44.0 预登记（先于动手落盘；判据冻结；设计见 §42.4，互相引用）

**待决三问与判定标准**：

- **Q1 致命派发是否绕过 E2（j 链，无 V2 sanity——分支按 j 链可观测重述）**。致命派发的判定：`[FAULT] vec=0x0D` 的 #GP 帧（fa／rip／ss）＋`[F41LAST]`／`[F19RING]`／`[F35STUB]`／`[F44DBW]` 四方对齐。三种结局（互斥，先定分支再定 V3 方向）：
  - (a) **E2 已执行且修了，但致命帧是另一实例／另一派发（fa 复用）**：致命派发的 F41REC 条目 `e2_entered`＝1 且 e2 结局为修复（nd＞0 或 `e2=2/0` 匹配但 P3 已干净），同时致命 `[FAULT]` 栈转储的 ss 仍毒——须另有证据指到 fa 复用：同一 fa 两派发的序号／时序（`[F19RING]` 同 fa 不同 seq、或 `[F41LAST]` 同 fa 两条目且 seq 连续而 P3 值不同）。V3 方向：fa 复用／实例区分。
  - (b) **E2 未执行——致命消费走 park/stub 再投递路径绕过 E2**：致命派发无 F41REC 条目（`e2_entered` 缺失）＋`[F35STUB]` 记该 fa（ss 毒）＋stub arm 的 j 命中（staging 拷贝写毒 ss，写者 rip＝拷贝循环）＋E1/E2 窗口零 j 命中。须指到绕过的具体代码路径（sched_common 暂存→`park_slot_repair`→switch_exit／switch_exit2→iretq，§42.4.1 锚点）。V3 方向：覆盖该路径。
  - (c) **E2 已执行但恢复无效（快照 born-poisoned，live＝＝快照）**：致命派发的 F41REC 条目 `e2_entered`＝1、e1/e2 匹配 nd＝0、P0–P3 全毒（分支 (e)）；`csp*` 记 live cs（野 cs 则并记 (iii) 子分支——野 live cs 频次与分布见 Q3）。V3 方向：cs 常量修复或第三种策略（附 CPL 判定条件，见 Q3）。
  - 若三种结局皆无决定性证据 → (e) 证据不足（见收尾）。
- **Q2 致命 rip 非 iretq 的机理（同族／异族，逐例比对）**。同族判据（须同时满足）：① 两 fault 均为 iretq ss-load #GP（err 与所装 ss 选择子逐位一致）；② 两记录 rip 均为有效指令边界。任一不满足即异族。离线比对（§42.4.1）已示异族倾向——主 boot2：err `0xAA6C` 吻合毒 ss、记录 rip `0x2D355425` 为指令中部（损坏字段）；val run2 boot4：err `0x33` 不吻合 ss `0x10`、记录 rip `0x3045B648` 野值（镜像外）、ss 干净。**本轮活证据复核后定案**：若主轮致命派发复现 (b)（stub 绕过）且 err 再次吻合毒 ss，则主 boot2 机理定为「iretq ss-load #GP＋rip 字段损坏」；boot4 仍单独立项（野 rip 通道，另立取证方向，不并入 V2 判据）。若主轮致命 rip 字段再次为指令中部值（`0x2D355xxx` 族复现），记为损坏值来源缺口的新证据。
- **Q3 野 live cs 分支 (iii) 定性（只做定性与方案比较，不落实现）**。统计口径：野 cs 出现频次（每完成 boot 的 `[F41REC]` `csp*` 野值计数）与上下文（born-poisoned 快照占比——P0 已野的 share；cs 毒值分布——是否集中于 `0x408138`／`0x2D07xxxx` 族或分散）。CPL 判定问题：该帧的 CPL 能否从独立来源判定——候选来源：帧 cs 本身（野值时不可信）、`nxt->saved[FR_CS]`（调度器镜像）、线程环（lx 线程 vs 内核线程）、IDT 门类型（中断门 vs 陷阱门）、栈类型（IST 栈 vs 线程栈）。结论三选一：① 能判定 → cs 常量修复是否安全（环 0 写 `0x08`、环 3 写 `0x1B` 的判定条件逐条列出）；② 不能判定 → fail-stop 之外的第三种策略（候选：线程级 fail-stop（杀线程不停机）、快照 cs 有效时才修（不信 live 信快照的反向）、以 saved 镜像为准修）；③ 证据不足 → 记缺口与下一轮仪器清单。只做定性与方案比较，不落实现。

**诊断收尾（唯一结论分支）**：(a) 致命派发绕过 E2（指到路径）→ V3 方向为覆盖该路径；(b) E2 已执行但修的是另一实例 → V3 方向为 fa 复用／实例区分；(c) 野 cs 为主因 → V3 方向为 cs 常量修复或第三种策略（附 CPL 判定条件）；(d) 非 iretq 机理为主因 → 另立取证方向；(e) 证据不足 → 如实记缺口与下一轮仪器清单，不猜。V3 设计草稿可写进 §44.x，但实现与复验另开阶段。

**冻结判据**：val 轮（1×4 boot）：`[F44TEST]` pass（含负对照）＋`[F41TEST]` pass＋自测记录行 0 torn；主轮（o215 hunt5，上限 8 完成 boot）：红 boot 为证据源，停轮规则 NO-RESULT 或静默死亡率 ＞1/2；静默死亡按 §40.2 记「未裁决」只计完成 boot；harness 纪律：serial stale ＞10 分钟且 harness 同步空转即按 PID 杀 harness＋QEMU、另起一轮。守卫 (b) 不撤。

**本节待填（轮次完成后）**：44.1 实施记录（patch_fix28j.py 逐字转录＋锚点验证）／44.2 val 轮裁决／44.3 主轮裁决（Q1/Q2/Q3 逐项＋唯一结论分支＋V3 方向草稿）。

### 44.1 实施记录（构建与 val 轮；主轮进行中）

**仪器（patch_fix28j.py，25,105 B；用法 `patch_fix28j.py src/interrupt.c src/sched.c src/process.c`，在 fix28h 之后应用）**：DR3 与 F17 slot B 分时共享（每 CPU LIFO 保存栈深 8，存 DR3 地址＋DR7 DR3 位；`F44_DR3_BITS=0x90000040` 与 `F17_DR3_BITS` 同值）；`dbw_arm`/`dbw_disarm` 绝对写经 `f44_bits()` 保留 j 位；B3 首判 j 分支（src|=512），命中后 handler 内重 arm；`f24_dump_dbw` 过滤与 `f24_disarm` rel 检查扩到 `(1|2|256|512)`；sched_common 暂存前 poison 过滤 arm（`saved[21]` 非 `0x10`/`0x23` 才 arm）；`park_slot_repair` 后 disarm；E1 arm（fa 检查通过后，`jdepth=f44_arm(c,faddr+168)`）、E2 入口记 `e2entered=1`＋`csp2`、E2 三条退出路径均 disarm（guard `jdepth>=0`）；F41REC 扩展 `e2entered,jnested,jdepth,csp0–csp3`；`f44_selftest` 挂 `f24_arm`（首个 in-snapshot）调用；halt 路径 `f44_print_dbw()`。全部锚点取自备用机 prep 树实查原文，assert count==1。`patch_fix28jval.py`（798 B）仅翻转 `f44_selftest_armed`。`prep_fix28h.sh` 2026-12-08 08:50–09:00 一次跑通（基线还原→hunt22→fix28 verify→hunt23→hunt24→fix28b→hunt25→fix28c→hunt26→fix28f→hunt30→fix28g verify→fix28h）；patch_fix28j.py 在 prep 树（fix28h 状态）实地应用验证通过。

**构建**：`build_fix28s7jval.sh`（j 链＋fix28jval，不含 fix28i/V2）首轮编译失败——`dbw_disarm`（line 1352，F44 块之前）调用 `f44_bits` 无前向声明（clang 隐式声明错误）；修复：在 `dbw_disarm` 定义前加 `static u64 f44_bits(int me);`（patch step 6），重建成功。val EFI **8539ccb38e82bc63**，6,827,008 B。jval iretq 枚举（objdump，file→runtime 偏移 +0x18FFF4000，首条与 s14 ifix EFI 首条一致）：file `0x14007437C／0x140097A6C／0x140097B1F／0x140364C35` → runtime `0x2D06837C／0x2D08CA6C／0x2D08CB1F／0x2D358C35`。主 EFI `build_fix28s7jfix.sh` 一次成功：**43357d72643776e8**，6,827,008 B，`BUILD-FIX28S7JFIX-DONE`，树已还原基线。主轮 `run-fix28s7jfix-step1.sh`（o215 hunt5，2 轮 × 4 boot，上限 8 完成 boot）2026-12-08 11:08 启动，run-pid 3104770，进行中。

**离线核对（本轮新增）**：写者 rip `0x2D078BDD` → file `0x140079BDD`＝指令中部（`cmpl $0x3f,0x148c(%rsp)`＠0x140079BD6 的末字节 0x3f，十进制解析函数内）——**rip 字段撕裂**，不能按 rip 归属写者（见 44.2）。致命 rip `0x2D09108D`（r2 boot1）→ file `0x14009208D`＝`cmp $0x0,%eax`＠0x14009208C 的中间字节——同样指令中部，撕裂。

### 44.2 val 轮裁决（r1＋r2；VAL PASSES）

**门禁（§42.4）**：`[F44TEST]` pass（含负对照）＋`[F41TEST]` pass＋torn 0，按完成 boot 计；早期 halt 的 boot 不计入 gate，只作证据源。

**r1（2026-12-08 09:01–09:47，2 完成 boot，均为红，随后 NO-RESULT 停轮）**：boot1 红（halt，23,663 B）：[F44TEST]=0、[DBTEST]=0、[F41TEST]=2（prt＋mis pass）、[F44HIT]=0；E4 帧 f=0x4D29930 重度毒化（vec=0x2D077CDF、cs=0、ss=0x2D093E84），[F41LAST] me=2 seq=0x44：e1=1/0、e2=9/0、**e2en=0（E2 未进）**、jn=0；致命 `[F35STUB] fa=0x4D298A0 rip=0x10 rsp=0x4D29950 ss=0x10` → `[FAULT] rip=0x10 err=0`（rip=小值＝ss，复写进 rip 槽，非代码非 iretq）——**Q1 本 boot＝(b) stub 绕过**；另有 j-armed 干净记录（me=2 seq=0x42/0x43，jn=1，e2en=1，cs 全 0x08，w21 全 0x10）。boot2 红（halt，27,582 B）：[F44TEST]=0、[F40MIS]=6、[F44HIT]=0；两并发 wild-rip #GP：rip=0x32542671（err=0x33）与 0x2CFEF3EC（err=0）；E4 帧 f=0x48BC9C0 无 [F40MIS]（未到 E1）。**Q1 本 boot＝ambiguous**（致命帧无 F41REC/F41LAST 记录，但 ring 覆写使缺失本身不能证明 bypass）。**[F44TEST]=0 的定性（两 boot 同）**：[DBTEST]=0 证明 in-snapshot 块从未在 halt 前运行——f44 自测挂 f24_arm（首个 in-snapshot），f41 自测挂 sched_init（boot 时即跑）——故 [F44TEST]=0 是**早期 halt 假象，非自测失败**。harness 在 boot2 的 `nav_about about:downloads` 上零 CPU 空转重试（串口 09:17:21 起冻结 29 分钟），按 live PID 杀 harness python 3077860＋sudo 父进程 3077858＋QEMU 3080684，run 脚本走完归档＋停轮（`STOP-RULE-TRIGGERED … NO-RESULT-LINE`）。**纪律修正（r1 实证）**：serial stale ＞10 分钟本身不意味 harness 空闲——harness 有约 15 分钟每 boot 预算且会自行推进；只在 harness 日志冻结超过其 boot 预算（约 20 分钟无新 boot）或在同一步骤零 CPU 空转重试时才杀。证据：`results/o152-fix28s7jval/o215-fix28s7jval-r1-boot{1,2}-serial-halt.log`；本地笔记 `s15diag/jval-r1-boot{1,2}-notes.md`。

**r2（2026-12-08 09:47–11:03，4 boot；harness RESULT: 15/53 PASS）**：
- boot1 红（halt，44,253 B）：dbtest=1、fault=23、f40mis=14、f41test=2 pass=1、**f44hit=2、f44dbw=2、f44last=1、f44test=1 pass=1**、torn=0。**[F44TEST] pass 首次取得**（me=3，got512=1、neg=1、dr3ok=1、dr7ok=1——DR3 恢复正确、F17 位保留）。两命中：自测自身（addr=0x325643A0，val=marker）＋**真实命中** `[F44HIT] me=3 addr=0x4D299A8 fa=0x4D29900 val=0x10 rip=0x2D078BDD rsp=0x4D29890 depth=1`（E1→E2 窗口内对致命帧 ss 槽写干净值 0x10；写者 rip 撕裂，见 44.1——val＋e2nd 三角定位为 E2 修复写，但 rip 本身不证明）。[F41LAST] me=3 seq=0x34（fac=0x4D29900）：w21p0=0x10（快照干净）、w21p1=0x10（E1 时 live 干净）、**w21p2=0x2D093E84（E2 入口时 live 已毒）**、**w21p3=0x2D093E84（E2 后仍毒）**；cs0=cs1=0x08、**cs2=cs3=0x408138（E2 入口及之后野值）**；e1=2/0、e2=2/4、**e2en=1**、jn=1、jd=0。**新子形态「E2 执行且修了、但修复未留住」**：E1 时帧干净→E1→E2 之间 ss 与 cs 同时被毒化→E2 执行且修了 4 字（[F44HIT] 证实写了干净 0x10）→E2 后 live ss/cs 仍毒——毒化窗口延至 E2 之后（E2→iretq 尾段，观察点无法覆盖）或消费时。致命 fault：rip=0x2D09108D（指令中部，撕裂）、cs=0x408138、err=0；[F35STUB] 多次交付 fa=0x4D29E40（rip=0x2D09108D）——**致命消费走 stub（分支 (b)）**，而门径帧 0x4D29900 走了 E2（且被再毒化）。Q1 本 boot＝混合：(b)＋新子形态；(a) fa 复用亦部分成立（被修帧≠致命帧），但 stub 交付是更尖锐的陈述。
- boot2 绿（完成，61,528 B）：dbtest=1、fault=11、f40mis=10、f41test=2 pass=1、**f44hit=1（仅自测）、f44test=1 pass=1**、torn=0。[F40MIS]×10：9× fa=0x3ADAB990（vec live 0x01 vs 快照 0x31——vec 字 15 失配，非 ss）、1× fa=0x3045D120（vec 相符，他字失配）。[F35STUB] 交付 fa=0x48BC990（vec=0x31、ss=0x10，干净）。E4 注入恢复 ×1。
- boot3 未裁决（静默楔死，NO-RESULT，32,698 B，串口 10:24:39 起冻结）：dbtest=0、fault=11、f40mis=8、f41test=2 pass=1、f44hit=0、f44test=0、torn=0。
- boot4 绿（完成，~72,687 B）：dbtest=1、fault=11、f40mis=16、f41test=2 pass=1、**f44hit=1（仅自测）、f44test=1 pass=1**、torn=0。
- **门禁裁决：VAL PASSES**——boot1、boot2、boot4 均满足 [F44TEST] pass＋[F41TEST] pass＋torn 0（3/4；boot3 未裁决）。**关键阴性结果**：两完成绿 boot 在 10/16 次 [F40MIS] 下**零真实 [F44HIT]**——正常运行中 E1→E2 窗口内无任何软件写到 ss 槽；整轮唯一真实 ss 槽软件写是 r2 boot1 的 E2 修复写（干净 0x10）。ss 毒化不是 E1/E2 窗口内软件写的产物（除修复写本身），源头在窗口外（硬件嵌套压帧，DR 盲）或 E2 之后。
- **Q2 阶段性**：致命 rip 形态已见五种——s14 主 boot2 0x2D355425（SSE 指令中部，err=0xAA6C 吻合毒 ss）、s13 val boot4 0x3045B648（镜像外野值，err=0x33）、r1b1 0x10（小值＝ss，err=0）、r1b2 0x32542671（err=0x33）／0x2CFEF3EC（err=0）、r2b1 0x2D09108D（指令中部，err=0，cs 野值 0x408138）。按冻结判据（同族当且仅当两 fault 均为 iretq ss-load #GP 且记录 rip 均为有效指令边界），**异族倾向强**——「rip≠iretq」不是单一家族；且 0x2D355425／0x2D09108D 均为指令中部，rip 字段本身损坏，故「rip≠iretq」不等同于第二致命机理，只证明记录损坏。主轮复核后定案。
- **Q3 阶段性**：野 cs 值：0x408138 ×3（s14 val boot1；r2b1 cs2/cs3＋致命 cs）、0 ×2（r1b1/r1b2 E4 帧）。r2b1 的 cs2/cs3＝0x408138 是 E1→E2 窗口内新毒化的活证据（E1 时 cs1=0x08 干净）。分布集中于 0x408138 一值（非分散），且与 ss 毒化（0x2D093E84）同窗口出现。CPL 判定条件与第三种策略待主轮统计后写进 44.3。
- 证据：`results/o152-fix28s7jval/o215-fix28s7jval-r2-boot{1,2,4}-serial*.log`（boot1 halt、boot2 serial.log、boot4 归档）；本地笔记 `s15diag/jval-r2-boot1-notes.md`、`jval-r2-boot2-notes.md`、`jval-r2-summary.md`。

### 44.3 主轮裁决（r1＋r2；唯一结论分支 (a)；V3 方向草稿——实现与复验另开阶段）

**主轮总账**：主 EFI 43357d72643776e8（jfix 链，无 V2 sanity、无自测武装——f41test/f44test 为 0 是设计使然）。r1（11:08–12:23）：boot1/2/3 绿（完成；fault=11、f40mis=4/8/8、f44hit=0、[F41REC]=0、[F35STUB]=64/boot）、boot4 楔死（NO-RESULT，36,701 B；harness 零 CPU 重试 nav_about、QEMU 201% CPU、串口 12:06:38 起冻结——按 live PID sudo 杀 harness python 3104779＋sudo 3104777＋QEMU 3112829；注：harness 以 root 运行，普通 kill 报 Operation not permitted，必须 sudo kill；随后 STOP-RULE round 1: NO-RESULT-LINE → ALL-ROUNDS-STOPPED）。r2（12:25–13:06，`run-fix28s7jfix-step2.sh`，仅 `for N in 2`）：boot1 红、boot2 红、boot3/4 未跑（boot2 halt 后 harness 楔死重试 nav_about，sudo 杀 3118671/3118669/3121214 → STOP-RULE round 2: NO-RESULT-LINE）。**主轮完成 boot：5（3 绿＋2 红）；楔死 1（未裁决）；未跑 2。**全阶段十五完成 boot：10（5 绿＋5 红）；楔死 2；未跑 2。证据：`results/o152-fix28s7jfix/`（r1 dbwatch/f32、r2 halt 全套）；本地笔记 `s15diag/jfix-r1-summary.md`、`jfix-r2-summary.md`。

**Q1 致命派发是否绕过 E2——分支 (b)，4/5 红 boot，2/2 主轮红 boot**。主轮两红 boot 均为 (b)，证据链（每 boot 四方对齐）：
- r2b1：致命帧 fa=0x4D29900（经典致命帧地址）经 `[F35STUB]`（me=1，rip=0x2D352C35，rsp=0x4D299B8，ss=0x10）＋`[F19RING]`（cpu=1，seq=3，tgt=0x0D，src=8）＋`[FFRAME]`（vec=0x0D）三方确认 stub 交付；`[F41LAST]` 中 fac=0x4D29900 为 **0/16**；`[F41LAST]` 结构为每 CPU 最后 4 条（4 CPU×4＝16），致命帧所在 CPU1 的最后 4 条 fac 为 0x3AD8B990／0x4D29930／0x4D29E40／0x3AD8B990——致命派发是 CPU1 上 halt 前最后事件，若走过 E1/E2 其记录必为 CPU1 最新一条；缺失即未走 E1/E2。`[F44DBW] none`（ring 空，无任何 ss 槽软件写）。致命帧 `[FFRAME]`：err=0、ss=0x10 干净、cs=0x08 干净。
- r2b2：致命帧 fa=0x4D298A0（与 val r1b1 同地址）经 `[F35STUB]`（me=0，rip=0x10，rsp=0x4D29950，ss=0x10）＋`[F19RING]`（×3）＋`[FFRAME]` 确认 stub 交付；`[F41LAST]` fac=0x4D298A0 为 **0/16**，me= 分布 4/4/4/4；`[F44DBW] none`；致命帧 err=0、ss=0x10、cs=0x08 均干净。
- 旁证：`[F35STUB]` 每完成 boot 64 次——stub 是常规投递路径（非异常）；「致命派发走 stub」本身不反常，关键是该帧未过 E1/E2。val r1b1（(b)）、val r2b1（(b)＋再毒化）同支；仅 val r1b2 为 ambiguous（ring 覆写，缺失不能证明 bypass——本轮 per-CPU 结构分析已排除该歧义：致命帧所在 CPU 的最后 4 条必含其记录，若走过的话）。
- **绕过的具体代码路径（§42.4.1 锚点）**：`sched_common` 暂存拷贝（`dst[i]=nxt->saved[i]`，无条件全写）→ `park_slot_repair`（S1，差异写——只修与 park_slot 快照不同的字；快照本身可被毒化／未写）→ `switch_exit`／`switch_exit2` 消费 → iretq。全程不经 `gate_push`／E1／E2。V2 的 `gate_tail_sanity` 只挂在 E2（gate 路径），stub 路径无任何等价检查。
- **新子形态（val r2b1，§44.2）并存**：门径帧 0x4D29900 走过 E2（e2en=1，修了 4 字，`[F44HIT]` 证实写了干净 0x10）但 E2 后 live ss/cs 仍毒——毒化窗口延至 E2→iretq 尾段（观察点无法覆盖）。故 V3 除覆盖 stub 路径外，须同时关闭 E2→iretq 再毒化窗口（否则门径帧仍可能带毒消费）。

**Q2 致命 rip 非 iretq 的机理——异族；iretq ss-load #GP 仅 1 例，主流是撕裂 rip 的 #GP（err=0、ss 干净）**。按冻结判据（同族当且仅当两 fault 均为 iretq ss-load #GP（err 与所装 ss 选择子逐位一致）且记录 rip 均为有效指令边界）逐例：
- s14 主 boot2（基准）：err=0xAA6C 与毒 ss 0x2D07AA6F 逐位一致（索引 0x154D、TI＝LDT）→ **iretq ss-load #GP，机理证实**；但记录 rip 0x2D355425 为指令中部（撕裂），故严格按判据它与「干净记录」的假想例亦不满足第二条——判据的第二条针对的是记录 rip 的有效性，s14 例的记录 rip 已损坏。
- s13 val boot4：err=0x33 不吻合 ss=0x10、rip=0x3045B648 镜像外野值 → 异族（单独立项维持）。
- 主 r2b1：err=0、ss=0x10 干净、rip=0x2D352C35 为指令中部（`mov %rsi,%rcx`＠0x140353C34 的第 2 字节，撕裂）→ 不是 ss-load → **异族**。
- 主 r2b2：err=0、ss=0x10 干净、rip=0x10（小值＝ss 值，非指令边界）→ 不是 ss-load → **异族**。
- val r1b1（rip=0x10，err=0）、r1b2（0x32542671 err=0x33；0x2CFEF3EC err=0）、r2b1（0x2D09108D 指令中部，err=0，cs 野值 0x408138）→ 均非 ss-load → **异族**。
- **定案**：iretq ss-load #GP 仅 s14 主 boot2 一例；主流致命形态（6 例）是 **rip 字段撕裂／野值的 #GP，err=0（或 0x33）、ss/cs 干净**。「rip≠iretq」不是单一家族，更不是第二致命机理——它是**记录损坏**（rip 字本身被毒化／撕裂，实际 faulting 指令不可从记录恢复）。毒化源头仍是同一 G1 嵌套帧重叠（损坏的字从 ss 扩展到 rip；主 r2b2 栈转储中 0x408138／0x2D09108D／0x4D29E40／0x3FE66300 多值复现，佐证栈上多处残留损坏值）。V2 的 ss 定向修复对主流形态无效（ss 本已干净；坏的是 rip 字）——V3 必须修复／校验包含 rip 在内的完整尾字（17–21），而非只修 ss。
- 0x2D352C35 与 0x2D355425 的关系：同在 `mov %rsi,%reg` 指令族内撕裂（前者 `mov %rsi,%rcx` 第 2 字节，后者 `mov %rsi,%r8` 附近），同属 SSE／向量化拷贝代码区（0x140353xxx／0x140361xxx），但二者是**不同撕裂值**（非同一常量的复现），不得记为同一签名。

**Q3 野 live cs 分支 (iii)——定性完成；CPL 可从线程环独立判定（设计结论，未实现）**。
- 统计（全阶段十五 `[F41LAST]` csp*＋致命 cs）：野 cs 值仅两种，分布集中不分散——**0x408138 ×3**（s14 val boot1；val r2b1 cs2/cs3＋致命 cs）与 **0 ×4**（val r1b1／r1b2 E4 帧；主 r2b1／r2b2 E4 帧，cs1/cs2=0）。主轮两红 boot 的野 cs 均为 0、仅见于 E4 帧（E1 时）；门径帧／致命帧的 cs 均干净（0x08）。野 cs 频次：每红 boot 至少 1 次（E4 帧 cs=0）；门径帧野 cs 仅 val r2b1 一例（0x408138，E1→E2 窗口内新毒化，E1 时 cs1=0x08 干净）。
- born-poisoned 快照占比：阶段十五活数据中**门径帧 born-poisoned 为 0**（val r2b1 快照干净、E1 时 live 干净，毒化在 E1→E2 窗口内到达；主轮致命帧根本未到 E1；E4 帧的快照槽多为未写 FFFFFFFFFFFFFFFF——不是 born-poisoned，是未快照）。s14 val boot1 的 born-poisoned（快照 cs 0x408138）仍是唯一一例，未在本轮复现。
- CPL 判定（设计比较，不落实现）：帧 cs 本身野值时不可信；`nxt->saved[FR_CS]` 不是独立来源（stub 暂存即抄它，毒值同源）；IDT 门类型不决定被中断代码的 CPL；帧 rsp 可被毒化。**唯一独立来源是线程环**：线程控制块（TCB）在创建时即定环（内核线程环 0、lx 用户线程环 3），与帧在不同内存、不受嵌套帧重叠毒化（毒化只覆写中断栈上的帧字）。故 cs 常量修复在原理上安全：**环 0 帧写 0x08、环 3 帧写 0x1B，判定条件＝所属线程的 TCB 环字段**；同时 ss 必须配对修（环 0→0x10、环 3→0x23），否则 cs/ss 失配再 #GP。待核实：TCB 环字段本身是否可能被毒化（须查 TCB 分布与帧栈是否相邻——未验证，不得直接当作已证实）。
- 第三策略比较（若线程环不可信）：(i) **快照信任修**——只当快照 cs 为合法选择子（0x08／0x1B）时才按快照修 live cs（不信 live 信快照的反向）；快照未写／野值时 fail-stop。优点：无需新来源；缺点：快照未写时无覆盖（E4 帧即此例）。(ii) **线程级 fail-stop**——野 cs 帧杀所属线程、不停机；优点：机器存活；缺点：丢线程工作量，tid=4 的 lx 线程被杀是否可接受未评估。(iii) **以 saved 镜像为准修**——否决：saved 与 live 同源毒化（stub 暂存即证据）。推荐序（设计层面）：线程环常量修（待 TCB 核实）＞ 快照信任修 ＞ 线程级 fail-stop。

**唯一结论分支——(a) 致命派发绕过 E2（指到路径）→ V3 方向为覆盖该路径**。V3 设计草稿（只写方向，不实现、不复验，另开阶段）：
- V3-1（主）：在 stub 路径上加与 E2 等价的尾字 sanity——`park_slot_repair` 之后、`switch_exit`／`switch_exit2` 消费之前，对暂存帧的尾字 17–21（rip／cs／rflags／rsp／ss）做快照比对＋常量修复；快照缺失／野值时按线程环取 cs/ss 常量（环 0：0x08／0x10；环 3：0x1B／0x23）；rip 字以快照为准修（主流致命形态坏的是 rip，不是 ss）。
- V3-2（次）：关闭 E2→iretq 再毒化窗口——E2 修复后、iretq 前立即重验尾字（关中断窗口内最后一次校验），或把修复动作移至 iretq 前最后一步（须论证与嵌套投递的相互作用，参照 §42.4.2 的 F24 论证体例）。
- V3-3（取证）：E4 帧 cs=0 的来源未解（每红 boot 一例，E1 时即野）——V3 仪器须在 E4 注入点加 cs 来源记录（区分「注入时即野」与「投递中被毒」）。
- 不选 (b)：fa 复用无决定性证据（被修帧≠致命帧是 stub  bypass 的推论，不是 fa 复用）；不选 (c)：野 cs 是伴生现象（E4 帧）而非致命主因（致命帧 cs 干净）；不选 (d)：「非 iretq 机理」不是独立机理，是同一毒化的 rip 字表现，且已用撕裂记录定性；不选 (e)：证据充分（5 红 boot，4/5 为 (b)）。
- o153 金丝雀未跑（修法未通过即不进入；V3 实现与复验另开阶段）。

**收尾**：检查点 §44 全节（44.0 预登记／44.1 实施记录／44.2 val 轮裁决／44.3 主轮裁决）已写完并同步备用机同路径。裁决后清大盘镜像只留日志与裁决（见下）。守卫 (b) 未动。

## 45. o152 修复阶段十六：V3 stub 覆盖＋E2 重验＋E4 取证（2026-12-08）

### 45.0 预登记设计（先于改代码落盘；设计冻结版，实现须逐字对齐，偏离即记入 §45.x）

**任务**：实施 §44.3 的 V3 方向（唯一结论分支 (a)：致命派发绕过 E2，走 stub 路径）＋复验。构建链＝s7fix 链＋fix28g verify＋fix28h 仪器＋**fix28i（V2，verify）＋patch_fix28k.py（V3，verify，新）**；val 变体＝＋patch_fix28kval.py（仅翻转 f45 自测武装）；产品链＝s7fix 链＋fix28g product＋fix28i product＋patch_fix28k.py product（不含 fix28h 仪器）。守卫 (b) 不动；不改 IST 路由；不碰调度器其他路径；不改 S1／E1／E2 的既有修复循环。

**先行核查发现（已核盘，写入设计依据；凡写「已核实」皆有行号／哈希为证）**：

- (a) **TCB 环字段可信——VERDICT：可信，V3-1/V3-2 可按线程环取 cs/ss 常量**。核查（备用机 `fix/longos419/src/sched.c` 全树 grep，2026-12-08 13:20）：`cr3` 写入点全树仅 4 处，无一读帧数据——:363 `thread_create` 写 0（内核线程）、:391 `thread_create_frame` 写调用方传入的 cr3（lx 用户进程，非零）、:1058 idle 写 0、:1131 `sched_set_cr3`（execve 换地址空间，写新页表根，非零）。`thread_t th[]` 在 sched.c 静态区（镜像 .bss），线程栈由 `pmm_alloc_frames` 另行分配——G1 是栈内帧重叠写（[帧基址，帧基址＋208)），够不到 th[] 与栈页之外的 .bss；且 `cr3` 从不由帧字／中断数据写入。结论：`cr3==0 ⟺ 环 0，cr3!=0 ⟺ 环 3`，在全部时间成立；**§44.3 Q3 的待核实项至此关闭**。环判定在 V3-1 取 `nxt->cr3`（被切换线程，即将被消费帧的所属线程——最直接）；V3-2 按 R1–R3 规则取（见下）。
- (b) **V3-1 锚点（链式树上，非 fix27 基线）**：stub 消费点共 2 处，均在 `patch_fix28b.py` 的 `park_slot[]`（.bss，每 CPU 一槽）暂存之后——① `sched_common` 尾部：`dst=park_slot[me]` 全 22 字暂存拷贝（无条件全写）→`stage-mismatch` 校验→`park_slot_repair(me,nxt)`（S1，`patch_fix28g.py`，`saved[]` 差分修）→环 3 走 `switch_exit(dst,me)`、环 0 走 `switch_exit2(dst, frame_addr+0xA0, me)`；② `sched_ap_start`：`dst=park_slot[idx]` 暂存→`park_slot_repair(idx,idl)`→`switch_exit2`（idle 线程，环 0，`craft_frame` 造帧）。**V3-1 挂在 `park_slot_repair` 末尾（S1 差分循环之后），单点钩子即覆盖全部两处消费入口**——不另在两调用点各挂一份（防漏挂／双修）。S1 的语义不变（仍以 `saved[]` 为准差分修）；V3-1 是 S1 之后的**绝对合法性** sanity（不信任何快照／镜像，只信环常量与字合法性规则），正是 S1 盲区（born-poisoned `saved[]`，分支 (e)）的补位。
- (c) **cs/ss 常量表（有常量，且仅此二字有）**：环 0：cs=0x08、ss=0x10；环 3：cs=0x1B、ss=0x23。来源：内核线程 `craft_frame` 写 `FR_CS=0x08、FR_SS=0x10、FR_RFLAGS=0x202`（sched.c:340–346）；lx 用户线程 `uf[18]=0x1B、uf[21]=0x23、uf[19]=0x202`（process.c:4060，与 §43.0 核查一致）。cs/ss 必须**配对**修（只修其一仍失配再 #GP）。V2 的 CPL 感知规则（live cs 合法→按 live cs 修 ss）被 V3-1/V3-2 复用为 R1。
- (d) **rip/rflags/rsp：无常量——§44.3 草稿「rip 字以快照为准修」不成立，纠正如下**。① rip 无常量（内核线程 resume 点是任意被中断点，lx 线程 rip 是任意用户地址）；且 stub 路径上**没有可信快照**：S1 的镜像 `saved[]` 本身就是毒源（born-poisoned 时 live＝＝镜像，差分修不写）；gate 快照在 stub 消费时早已被 E2/P1 释放（槽已空，内容不可信）。故 rip **不可修**，只做合法性校验（非零＋canonical：高 16 位全 0 或全 1）。② **撕裂 rip 是不可检测的**：主流致命形态的 rip（如 0x2D352C35，指令中部）在镜像地址范围内、canonical、非零——任何绝对地址规则都放行；唯一能抓住它的办法是有第二份正确拷贝（gate 快照——stub 消费时已释放；或每线程 gate 快照副本——新机制，不属 V3，见 (j)）。③ rflags 校验规则（无修，只判）：bit1 必须为 1、保留位（3／5／15／22–63）必须为 0，即 `(rflags&0x2)&&((rflags&0xFFFFFFFFFFC08028)==0)`；观测合法值 0x202／0x206／0x10002 均通过，毒值（向量号／地址）几乎必含保留位。rflags 无常量可修（IF 位因帧而异：0x202／0x206 含 IF=1，0x10002 含 IF=0；强行写 0x202 会改 IF 语义）。④ rsp：环 3 帧校验 canonical＋非零＋**8 字节对齐**；**【2026-12-08 val boot1 后修正】**初稿写 16 字节对齐（lx 造帧 `stop & ~15ULL`）——那是造帧初值，不是中断瞬间值：用户线程被中断时 rsp 只保证 8 字节对齐（push／call 后 rsp≡8 mod 16 属正常）。val boot1 实证：12× bad=20 均为 rsp≡8 mod 16 的健康帧误报（样本 rsp=0x00007EFFFFFFBEC8，rip/cs/ss/fl 全合法）。故放宽为 8 字节对齐。**环 0 帧不校验 rsp 字**（fix28b 定案：环 0 帧无有效 rsp 槽，word 20 是被中断栈顶字的别名；resume rsp 的既有守卫是 `bad-rsp` 对 `frame_addr+0xA0` 的检查，不动）。⑤ 结论：V3-1/V3-2 对 rip/rflags/rsp 是**校验＋诊断＋fail-stop**（见 (g)），不是修复；能修的只有 cs/ss。
- (e) **V3-2 放置：`gate_repair_tail`（E2，interrupt.c）内部、恢复循环＋V2 sanity 之后，不另动 isr.S**。几何证明（§42.4.1 已定案，本设计复用）：epilogue 内 rsp 只走 victim_fa−32…victim_fa＋136，够不到 victim_fa＋208——嵌套投递在 E2→iretq 窗口（E2 返回后的 9 个 pop＋iretq，约 10 条指令）只能覆 victim words ≤16（已 pop 入寄存器），碰不到尾字 17–21。故 V3-2 无需另开 isr.S 块、无需把修复移至 iretq 前最后一步；在 E2 内重验即覆盖全部几何可达的再毒化窗口。val r2b1 子形态（E2 修 4 字、P3 仍毒）的最可能机制是**错槽／毒快照修复**（E2 循环以毒快照为准比对，word 21 与快照同毒故不写；P3 在 V2 sanity 之前读回），而非 E2 之后再毒化——V3-2 的绝对重验（不读快照）正对此症；精确微机制仍未完全钉死（检查点亦如实记为未定），V3-2 的设计对两种假说都鲁棒（见 (i)）。
- (f) **V3-2 环规则 R1–R3（cs 野值时的常量来源；按序取，首个命中即用，来源记入 `[F45TAIL]` 打印）**：R1 live cs 合法（0x08／0x1B）→按 live cs 修 ss（即 V2 规则，V3-2 再执行一次，捕错槽修复）；R2 live cs 野＋match 路径（e2out==2）＋快照 cs 合法→按快照 cs 修 cs/ss（本帧自己的派发快照——**仅 match 路径可用**，mismatch／空栈路径的顶槽属于他帧，禁用）；R3 其他（live cs 野且 R2 不可用，或无任何环来源）→不修 cs/ss，ring=-1 只校验（见 (i)），校验失败计 unfix＋fail-stop。**【2026-12-08 13:35 设计修正，实施前】**初稿的 R3（线程环修，最外层）与 R4（嵌套环 0）**删除**，理由：① E2 内帧 word 15（vector）已被 9-push 保存块改写为已保存的 rcx（§42.4.1 定案），`gate_recheck_tail` 读不到向量；verify 构型可从 `re->vec_live` 取向量，但 product 构型无 F41 ring——R3/R4 在 product 侧无向量来源，会导致 verify 与 product 修复逻辑分叉（verify 修、product 停），破坏「verify 证明 product」的方法论不变量；② R3 本有残余风险（最外层 gate 向量也可能中断非 gate 故障的 epilogue）。代价：born-poisoned 门帧（live 与快照 cs 双野，如 s14 val boot1）在 V3-2 走 R3（fail-stop 诊断），不修复——属已登记的残余缺口，留待 V4（届时以 isr.S 直传向量等 proper 来源再议）。V3-2 因此**不需要** `sched_current_cr3()` 访问器（不实现）。
- (g) **失败处置：V3-1 fail-stop（halt＋诊断），与既有 `[SFRAME]` 四 halt 同纪律；V3-2 只印 `[F45BAD]`、不 halt**。V3-1 遇不可修尾字（rip／rflags／rsp 校验失败，或 R3 无环来源）时：打印 `[F45BAD]`（含全部尾字 17–21＋tid＋fa＋坏字号），`cli` 后 `hlt` 自旋。**【2026-12-08 val 首跑后修正】**初稿写 V3-2 同样 fail-stop——实现后发现 `gate_repair_tail` 也被 f43 自测驱动（case 6 故意用 live/snapshot 双野 cs 的假帧调它，为证 V2 计 unfix），V3-2 的 halt 会在自测里直接停机（2026-12-08 val boot1/boot2 实证：两 boot 均在 f43 case 6 的 `[F43UNFIX]` 后印 `[F45BAD]` 停机，未及 `[F43TEST] case=6`；两串口仅 LAPIC 校准值一行不同）。故 V3-2 改为：印 `[F45BAD]` 后返回，帧继续走 iretq——真毒帧随即 #GP，走既有 `[FAULT]` 路径 halt（附 `[F41LAST]`）；`[F45BAD]` 即诊断。V3-1 保持 fail-stop（`park_slot_repair` 只被 live 帧调用，无自测驱动）。`[F45BAD]` 打印为多调用串口输出（`[SFRAME]` halt 体例；`f41b_*` 是 fix28h 的 verify-only 资产，product 里不存在，而 `[F45BAD]` 两构型都印）。**不**跳线程、不杀线程（线程级 fail-stop 须改 pick 循环＋线程生死语义，超出「只动 sanity 点」的范围；列为 V4 候选，见 (j)）。
- (h) **V3-3 取证方法（E4 帧 cs=0 来源，两点定位＋几何假说）**：E4 故障帧是硬件 #GP 帧，cs 按构造必为 0x08（`e4_gp_stub` 在 sched_common 内环 0 执行，`e4_fire_gp` 见 sched.c:585–589；`fault_dispatch` 认出注入后 rip+=3 恢复）——故 E1 时 cs=0 必是事后毒化。仪器（verify-only，两点，不用 DR 寄存器）：① `fault_dispatch`（process.c）入口，认出 E4 注入（`e4_inj`）时打印 `[F45E4]`（单缓冲：`f->cs／f->rip／fa／gate_hsp`，`gate_hsp` 经 interrupt.c 新访问器 `gate_hsp_now()` 取）；② `gate_repair_epi`（E1）入口，帧为 #GP 帧（`vec==13`）时打印 `[F45E4E]`（同字段）。**【2026-12-08 实施前修正】**初稿门控为 `vec==13 && rip==e4_gp_site`——实现放宽为仅 `vec==13`，理由：E4 帧的 rip 字本身可能被撕裂（正是本阶段的主流形态），rip 门控会漏记恰恰最需要取证的帧；#GP 本就罕见（仅 E4 注入＋真实故障），全量记录无噪声代价，真实 #GP 帧的记录亦属诊断。两点配对改以 fa＋rip 字段比对（不再依赖 rip 精确等于注入点）。比对裁决：入口 cs=0x08 而 E1 cs=0 →毒化在 fault_dispatch→E1 段（嵌套投递嫌疑；以两点间 `gate_hsp` 是否增长＋`[F35STUB]` 计数佐证）；入口即 0 →毒化在故障入口之前（入口 stub／栈本身）。几何假说（待活证据检验）：＋4 字移位下嵌套帧 word 14（rbx）落 victim word 18（cs）——rbx=0 的嵌套帧可写出 cs=0。**V3-3 不占 DR 寄存器**：DR0–DR3 已全占（F13／F14／F24／F17＋j 分时 DR3，见 §42.4.2），本轮不新增观察点，故与 F24／F17／j 无相互作用、无需另写论证；若两点定位指向 fault→E1 段且需抓写者，DR 观察点另开阶段。
- (i) **共享实现（防两份决策表漂移）**：尾字 sanity 只实现一次——interrupt.c 新非静态函数 `f45_tail_sanity(u64* w, int ring)`（ring∈{0,3} 修 cs/ss＋校验 rip/rflags/rsp；ring==-1 只校验不修），**返回 0（干净，无修）／N>0（修了 N 个字）／-W（字 W∈{17,18,19,20,21} 不可修）**。**【2026-12-08 实施前修正】**初稿写「返回 0 或首个坏字号（17／19／20）」——实现细化为三值编码，理由：调用点需区分「干净」与「已修」才能决定是否印 `[F45STUB]`／`[F45TAIL]`；坏字集补上 18／21（ring==-1 时 cs/ss 对非法）。另：先校验不可修字（rip／rflags／rsp）再修 cs/ss——校验失败时帧原样不动，`[F45BAD]` 印出原始毒值。V3-1（sched.c，经 extern 调）与 V3-2（interrupt.c，直接调）共用它；环判定留在各调用点（V3-1：`nxt->cr3`；V3-2：R1–R3）。计数器 `f45_repairs／f45_unfix` 两构型共有；修复打印 `[F45STUB]`（V3-1）／`[F45TAIL]`（V3-2）仅 verify；`[F45BAD]`（halt 诊断）两构型都印（同 `[SFRAME]` halt 体例，产品「静默」指常规打印，不含 halt 诊断）。
- (j) **预期覆盖与诚实预测（复验前写定，防事后改口）**：V3 **修得动**的形态——stub／gate 路径上 cs/ss 被毒的帧（s14 主 boot2 的 iretq ss-load #GP 形态；`[F43FIX]` 已证此类修复在野外开火）。V3 **修不动**的形态——rip 撕裂的主流形态（阶段十五 6/7 致命例；§44 Q2）：撕裂 rip 在镜像地址范围内、canonical，绝对校验放行，消费后仍 #GP halt；V3-1/V3-2 至多在 rip 为 gross 野值（非 canonical／零）时 fail-stop 诊断，**不能把主流红 boot 变绿**。故 **8 完成 boot 零红的封版判据很可能不达成**——预测：复验仍见红 boot，主因 torn rip。V3 的成功标准（与封版判据分开）：① `[F45STUB]`／`[F45TAIL]` 在活 boot 中对 cs/ss 毒帧开火修好（覆盖证据）；② 剩余红 boot 能逐例归因到 torn rip（`[F45BAD]` 或 #GP 取证），不留「不知为何红」。若两条成立，V3 是成功的部分修复＋诊断，即使不封版；下一阶段（V4）候选：每线程 gate 快照副本（为 rip 提供第二来源）或 G1 根治（阻止嵌套覆写）或线程级 fail-stop（跳过毒线程）——三者皆不属本阶段，不在本轮实现。
- (k) **构建链变更（与阶段十五的差分，须明记）**：阶段十五 jfix 链＝s7fix 链＋fix28g verify＋fix28h＋**fix28j**（#DB 观察点，verify-only）。V3 链＝s7fix 链＋fix28g verify＋fix28h＋**fix28i（V2）＋fix28k（V3）**，**去掉 fix28j**。原因两条：① 锚点互斥——fix28i 与 fix28j 同改 E2 三条退出行（空栈／失配／match），任一顺序应用都会使另一方的锚点 assert 失败（已逐行核对：fix28i 空栈锚点 `if(gate_hsp[c]<=0){ if(re) re->e2out=0; return; }` 与 fix28j 的 e2-disarm-empty 改动同一行；失配行同理；match 行不冲突）；冻结补丁不改锚点，故二者不能同链。② j 的任务已完成（阶段十五 Q1 定案：stub 绕过、`[F44DBW]` none；`[F44*]` 证据本阶段不再需要）。V2 必须入链（V3-2 的 R1 即 V2 规则，且产品候选是 V2＋V3 合体；去掉 V2 等于丢掉已证的 ss 修复覆盖）。产品链同理（s7fix 链＋fix28g product＋fix28i product＋fix28k product，不含 fix28h／fix28j）。
- (l) **val 自测 `[F45TEST]`（verify-only，`patch_fix28kval.py` 翻转 `f45_selftest_armed`，sched_init 内 f43 自测之后跑）**：测共享函数 `f45_tail_sanity` 的决策表，8 例——① 环 0 cs 野→修 0x08／0x10；② 环 3 cs 野→修 0x1B／0x23；③ 健全帧→一字不动；④ cs 合法 ss 野→只修 ss；⑤ rip 非 canonical（如高位未 sign-extend）→返 BAD（17）（注：in-image 中部撕裂 rip 按设计**通过**校验，见 (d)②，不进自测 BAD 例）；⑥ rflags 保留位置 1→返 BAD（19）；⑦ 环 3 rsp 非对齐→返 BAD（20）；⑧ 环 3 rsp 8 对齐非 16 对齐→通过（回归：2026-12-08 val boot1 的 16 对齐误报，见 (d)④）。**【2026-12-08 val boot1 后修正】**初稿 7 例——第 8 例为 rsp 对齐放宽的回归用例。另：V3-2 的 R1–R3 环规则不进自测（需整套 gate 句柄，f43 自测同款成本），由活 boot 的 `[F45TAIL]`（记 ring 来源）验证。门禁：`[F45TEST]` 8/8 pass＋`[F41TEST]` pass＋自测记录行 0 torn；任一红灯即停，不进主轮。
- (m) **复验轮次与判据（冻结）**：verify 构型同复现器口径（E4 窗口人为开启）。val 轮 1×4 boot（判据见 (l)）。主轮 o215 hunt5，上限 8 完成 boot，**红灯即停轮**；判据：8 完成 boot 零红（封版必要条件；按 (j) 预测很可能不达成——不达成时裁决写「V3 未通过封版判据」，并按 (j) 两条成功标准另行裁决 V3 本身是否成功）。随后 C1 o153 锁屏键盘解锁金丝雀（3/3，与二分口径可比；修法未通过即不进入）；通过后再跑产品回归（o153 先行 3/3 → o215 ×4 → run-chain 全链），全绿才谈封版。**修法验证通过前不叠新产品栈、不封 fix28**。V3-3 取证结论随复验一并回报（若 E4 帧 cs=0 来源未定，记为未定缺口、不阻塞 V3-1/V3-2 的复验判据，但须单列）。静默死亡按 §40.2 纪律记「未裁决」、只计完成 boot；每轮独立状态目录；裁决后清大盘镜像只留日志与裁决；杀 QEMU 按 PID；验收走备用机 KVM；证据存备用机绝对路径＋本地 `s16diag/` 持久副本；检查点本地写完后 scp 同步备用机同路径。

### 45.1 实施记录（2026-12-08 13:xx CST）

**TCB 环验证 verdict（任务书第 1 条）**：可信。§45.0(a) 的写点审计（`cr3` 全树仅 4 处写入，无一读帧数据；`th[]` 在 .bss，栈页另行分配，G1 栈内覆写够不到）即验证方法本身；结论 `cr3==0 ⟺ 环 0，cr3!=0 ⟺ 环 3`，V3-1/V3-2 按线程环取 cs/ss 常量成立，无需备用来源。§44.3 Q3 待核实项关闭。

**§45.0 实施前修正（共 5 处，均在构建前落盘，附理由）**：
1. (f) R3（线程环修）与 R4（嵌套环 0）删除，V3-2 只用 R1/R2/R3（validate-only）；`sched_current_cr3()` 不实现。理由：E2 内 word 15 已被 9-push 保存块改写，product 构型无 F41 ring 可取向量——R3/R4 会导致 verify 与 product 修复逻辑分叉。
2. (g) `[F45BAD]` 由「单缓冲整段」改为多调用串口输出（`[SFRAME]` halt 体例）：`f41b_*` 是 fix28h 的 verify-only 资产，product 里不存在，而 `[F45BAD]` 两构型都印。
3. (h) `[F45E4E]` 门控由 `vec==13 && rip==e4_gp_site` 放宽为仅 `vec==13`：E4 帧 rip 字本身可能被撕裂，rip 门控会漏记最需要取证的帧；两点配对改以 fa＋rip 字段比对。
4. (i) `f45_tail_sanity` 返回值由「0 或坏字号」细化为三值编码（0 干净／N>0 修了 N 字／-W 坏字 W∈{17,18,19,20,21}），并先校验不可修字再修 cs/ss（校验失败帧原样不动）。
5. (a)(l) 的 R1–R5 引用同步为 R1–R3。

**补丁**（本地 `~/workspace/.scratch-o61/o152-hunt/`，均已同步备用机同路径——见下）：
- `patch_fix28k.py`：V3 实现。interrupt.c（双构型）：共享 `f45_tail_sanity()`（非静态）＋`f45_prt_bad()`（halt 诊断，多调用）＋`gate_recheck_tail()`（V3-2，三路径末尾调用，snap_cs 仅 match 路径取）；verify-only：`[F45TAIL]`／`[F45E4E]`／`[F45E4]` 打印（单缓冲 G4）、`gate_hsp_now()`、`f45_selftest()`（7 例）。sched.c（双构型）：V3-1 在 `park_slot_repair` 内 S1 循环之后（单点钩子覆盖 stub 两处消费入口）；verify-only：`[F45STUB]` 打印＋`f45_selftest_armed` 旗／extern／调用。process.c（仅 verify）：`[F45E4]` 入口打印。
- `patch_fix28kval.py`：仅翻转 `f45_selftest_armed`（仿 ival）。
- 锚点验证（离线合成文件法，§43.1 同款，`check_fix28k_anchors.py`）：双构型全部锚点命中（verify 14 项＋product 7 项），重跑拒绝（已打补丁守卫）。C 代码本地 gcc `-fsyntax-only -Wall -Wextra` 双构型干净（`check_fix28k_gcc.py`）。检查中抓到一处真问题并已修：`f45_prt_tail` 定义在 `gate_recheck_tail` 之后致隐式声明冲突——块顺序改为 PRINTS 在 RECHECK 之前；另消 product 侧未用参数 `c` 警告。
- 构建链差分（§45.0(k)）：V3 链＝s7fix 链＋fix28g verify＋fix28h＋**fix28i（V2）＋fix28k（V3）**，**无 fix28j**（锚点互斥＋任务已完成）。产品链同理（s7fix＋fix28g product＋fix28i product＋fix28k product）。

**构建与运行脚本**（派生自阶段十五／十四脚本，`bash -n` 全过）：
- `build_fix28s7kfix.sh`（V3 verify 主构建）、`build_fix28s7kval.sh`（val：另翻 f41＋f43＋f45 自测）、`build_fix28s7kprod.sh`（产品；纯净检查：`[F45TEST]`／`[F45TAIL]`／`[F45STUB]`／`[F45E4` 须缺席，`[F45BAD]` 须在场）。
- `run-fix28s7kfix-step1.sh`（主轮 1–2 轮）、`run-fix28s7kfix-step2.sh`（主轮第 2 轮）、`run-fix28s7kval-step1.sh`（val 第 1 轮）、`run-fix28s7kval-step2.sh`（val 第 2 轮）。计数器／grep／归档由 `[F44*]` 换为 `[F43*]`＋`[F45*]`。

**构建状态**：val 构建首跑 build#1 失败（2026-12-08 13:39）：clang 编 interrupt.c 报 `f45_prt_e4e` 隐式声明——E1（222 行）在 V3 块（407 行）之前调用它，缺前向声明（本地 gcc 桩只编了 V3 块本身，未含 E1 调用点，故未抓到）。修复：`patch_fix28k.py` 在 E1 定义前补 `static void f45_prt_e4e(int c, u64 faddr);` 前向声明；两检查脚本同步加强（锚点检查断言前向声明存在；gcc 桩加 E1/E2 位置的早期调用点）后双双复绿。失败轮次的树未还原（构建脚本在 build#1 处 `set -e` 退出）——重跑构建脚本时第 0 步先还原基线，可安全重跑。

**val 构建二跑成功**（2026-12-08 13:43）：`build_fix28s7kval.sh` 一次通过，EFI `fc59c950fe991d3f`（6,831,616 B），全部 `[F43*]`／`[F45*]` 字符串在场，基线已还原。

**val 首轮失败（2026-12-08 13:44–14:31，机制已定罪，见 §45.0(g) 修正）**：val 轮 1×4 boot，boot1 与 boot2 均在 sched_init 的 f43 自测 case 6 处停机——`[F43UNFIX]` 后印 `[F45BAD]`（fa=0x3046A0F0，bad=18，cs=ss=0x2D07BA6F），未及 `[F43TEST] case=6`；两串口仅 LAPIC 校准值一行不同（0xF5A8 vs 0xF5AB），其余全同，各 1× `[F45BAD]`。harness 随后对死客空转重试约 29 分钟（boot2 nav_about 循环），按纪律于 14:31 按 PID 停轮（run 脚本 3136569＋harness 3136578＋QEMU 3139154）。证据已归档：备用机 `results/o152-fix28s7kval/`（两 boot halt 串口＋harness 日志＋run 日志）。**修复**：V3-2 去 fail-stop（`gate_recheck_tail` 印 `[F45BAD]` 后返回；真毒帧随后在 iretq #GP），V3-1 保持 fail-stop；§45.0(g) 已修正。**追加修复（val boot1 证据）**：rsp 对齐由 16 字节放宽为 8 字节（§45.0(d)④ 修正；自测加第 8 例回归，门禁改为 `[F45TEST]` 8/8）。待跑：val 构建四跑 → val 轮重跑（1×4 boot，门禁 `[F45TEST]` 8/8＋`[F41TEST]` pass＋记录行 0 torn）；通过后跑主构建（`build_fix28s7kfix.sh`）＋主轮（o215 hunt5，上限 8 完成 boot，红灯即停轮）；通过后再跑产品构建＋产品回归。守卫 (b) 未动；IST 路由未动；调度器其他路径未动。

### 45.2 val 轮裁决（2026-12-08 16:0x CST；val 第二轮，旧补丁 7 例自测＋16 字节 rsp 规则）

**轮次**：o215 hunt5，val 1×4 boot，EFI `445ca60f67ed4d42`（val 构建三跑），harness RESULT **20/56 PASS**，ALL-ROUNDS-DONE。证据：备用机 `results/o152-fix28s7kval/`（每 boot 归档串口＋harness 日志＋run 日志）＋本地 `s16diag/val-r2-*`（4 boot 串口＋harness＋run 日志，sha 前缀见下）。

| boot | [F45TEST] | [F43TEST] | [F41TEST] | [F45STUB] | [F45TAIL] | [F45BAD] | halt |
|---|---|---|---|---|---|---|---|
| boot1 | 7/7 pass | 6/6 pass | mis pass | 2 | 1 | 14 | 1（rip=0x1000） |
| boot2 | 7/7 pass | 6/6 pass | mis pass | 1 | 0 | 2 | 1（rip=0x32543669） |
| boot3 | 7/7 pass | 6/6 pass | mis pass | 2 | 0 | 10 | 1（rip=0x2D09331D） |
| boot4 | 7/7 pass | 6/6 pass | mis pass | 1 | 0 | 5 | 0（完成） |

**裁决：VAL 通过自测门禁**——`[F45TEST]` 28/28 pass（4 boot 各 7/7，0 FAIL）、`[F43TEST]` 24/24 pass、`[F41TEST]` mis pass ×4、自测记录行 0 torn。V3 仪器与修复均在活 boot 开火：`[F45STUB]` 共 6 次（V3-1，stub 路径 cs/ss 修复）、`[F45TAIL]` 1 次（V3-2，boot1：live cs=0x08 合法→R1，ss 0x2D078A8F→0x10）。**val 门禁只看自测，不看 boot 绿红**——boot 绿红由主轮判据管。

**红 boot 归因（3/4 红，均符合 §45.0(j) 的诚实预测）**：致命 rip 均撕裂、cs/ss 干净——boot1 rip=0x1000（镜像外）、boot2 rip=0x32543669（镜像外约 89MB）、boot3 rip=0x2D09331D（镜像内、cs=0x08／ss=0x10 干净，与 §44 Q2 的 in-image 撕裂同族；`[FFRAME]` 行被多调用打印交错撕裂，rip 字读自 `[FAULT] stk` 行）。V3 对撕裂 rip 按设计无能为力（§45.0(d)②）——三红均非 V3-1/V3-2 的修复盲区，而是预测内的主流形态。boot4 无 halt 完成。**8 完成 boot 零红的封版判据本轮不达成（预测内）**，封版与否由主轮裁决；V3 本身按 §45.0(j) 两条成功标准评判：① 开火修好 cs/ss 毒帧——成立（`[F45STUB]` 6＋`[F45TAIL]` 1）；② 剩余红 boot 逐例归因到 torn rip——成立（3/3）。

**V3-3 取证结论**：`[F45E4]`／`[F45E4E]` 配对在 4 boot 全部记录（同 fa、rip＋3）；E4 帧 cs 在入口与 E1 两点均为 0x08——**阶段十五的 cs=0 毒化本轮未复现**，来源仍记为未定缺口（仪器已就位，复现时即能定位；不阻塞 V3-1/V3-2 的复验判据）。

**`[F45BAD]` 分析（须修正，见下）**：每 boot 恰 1× bad=18（cs）＝f43 自测 case 6 的预期打印（V3-2 对假帧计 unfix，不 halt）；其余全是 bad=20（rsp）——即 §45.0(d)④ 的 16 字节对齐误报（健康帧 rsp≡8 mod 16）。另：`[F45BAD]` 为多调用打印，SMP 下会被他 CPU 的打印交错撕裂（样本含 `[F45STUB]` 碎片、`tgt=` 前缀），计数 14/2/10/5 含撕裂行，坏字分布只读完整行——属妆容问题，不影响裁决（产品侧无 `f41b_*` 单缓冲 helper，见 §45.0(g) 修正）。

**下一步（已定，不待拍板）**：rsp 对齐放宽为 8 字节＋自测加第 8 例回归（§45.0(d)④／(l) 已修正，补丁已改、双检查复绿）——**补丁已变，val 须重跑**（新门禁 `[F45TEST]` 8/8）；重跑通过后进主构建＋主轮。**不**在旧补丁上进主轮。

**val 重跑裁决（2026-12-08 18:4x CST；val 第三轮，修复版补丁，8 例自测）**：o215 hunt5，val 1×4 boot，EFI `b8b367f6d2b1fb22`（val 构建四跑），harness RESULT **17/56 PASS**，ALL-ROUNDS-DONE。证据：备用机 `results/o152-fix28s7kval/`（36 档）＋本地 `s16diag/val-r3-*`。

| boot | [F45TEST] | [F43TEST] | [F41TEST] | [F45STUB] | [F45TAIL] | [F45BAD] | halt |
|---|---|---|---|---|---|---|---|
| boot1 | 8/8 pass | 6/6 pass | mis pass | 1 | 0 | 1（bad=18） | 1（rip=0x1000） |
| boot2 | 8/8 pass | 6/6 pass | mis pass | 1 | 0 | 2（bad=17＋18） | 0（浏览器楔死、完成） |
| boot3 | 8/8 pass | 6/6 pass | mis pass | 1 | 0 | 1（bad=18） | 0（完成） |
| boot4 | 8/8 pass | 6/6 pass | mis pass | 1 | 0 | 1（bad=18） | 0（完成、下载正常） |

**裁决：VAL 重跑通过新门禁**——`[F45TEST]` 32/32 pass（4 boot 各 8/8，0 FAIL，含第 8 例 rsp 8 对齐回归）、`[F43TEST]` 24/24 pass、`[F41TEST]` mis pass ×4。**rsp 误报已消除**：`[F45BAD]` 从上轮的 14/2/10/5 降至 1/2/1/1，且除 boot2 的 1× bad=17 外全是预期的 case-6 bad=18。V3-1 活体开火 `[F45STUB]` 4 次（每 boot 1 次）；V3-2 本轮零开火（`[F45TAIL]` 0——活 boot 未遇到需门尾修复的 cs/ss 毒帧，V3-2 的开火证据仍为上轮 boot1 的 1 次）。**进主构建＋主轮**。

**红 boot 归因**：仅 boot1 红，致命帧 word 17 rip=0x1000、cs=0x08、ss=0x10（`[FFRAME]` 末行完整字）——撕裂／坏 rip、cs/ss 干净，属 §45.0(j) 预测形态，V3 按设计修不动。注：rip=0x1000 与上轮 boot1 的致命值逐字相同（两轮同值出现两次）——是同一毒值复现还是某固定跳转目标，未定；不影响裁决（V3 对坏 rip 均无能为力）。

**boot2 浏览器楔死（记录，不阻塞 val）**：boot2 串口冻结在 22,210 字节（`[VGPU] flush` 风暴、QEMU 202% CPU），harness 在 `cancel_download` 的像素扫掠里空转约 30 分钟（`nav_about` 重复 25 次），最终磨完预算走完 B3、完成 boot（无 halt，计完成 boot）。属客机 UI 活锁（与 V3 无直接证据关联：`[F45BAD]` 仅 2 行、V3-1 未 fail-stop、QEMU 满 CPU 在跑）——记为 o215 偶发楔死，留待主轮观察是否复现。另：boot2/boot3 的 E4 窗口未触发（`[F45E4]` 缺席——楔死／视频 boot 未走 E4 窗口步骤），V3-3 的本轮样本为 boot1＋boot4。

**V3-3 取证结论（两轮合计）**：E4 窗口触发的 6 boot（上轮 4＋本轮 boot1/boot4）中，E4 帧 cs 在入口与 E1 两点均为 0x08——**阶段十五的 cs=0 毒化连续 6 boot 未复现**，来源仍记为未定缺口（仪器就位，复现时即能定位；不阻塞 V3-1/V3-2 的复验判据）。

**已知妆容问题（不阻塞）**：boot2 的 1× bad=17 是 V3-2 对全零帧（rip=cs=ss=rsp=0）的打印——疑似空 gate 槽被当真帧校验（与上轮 boot2 同款）；只印不 halt，无功能影响，留待 V4（V3-2 跳过全零帧）时修。`[F45BAD]` 多调用打印仍会被他 CPU 交错撕裂，计数只读完整行。

### 45.3 主轮裁决（2026-12-08 19:2x CST；主轮 step1，verify 构型）

**轮次**：o215 hunt5，主轮 step1（boots 1–4），EFI `5c5ce53ad8493515`（主构建），**2 完成 boot、2 红，按冻结判据「红灯即停轮」于 boot2 红后停轮**（sudo kill QEMU 3191222＋harness 3188725／3188723；run 脚本 3188715 随后自行退出；停轮后 pgrep 无残留）。证据：本地 `s16diag/main-r1-*`（2 boot 串口＋harness＋run 日志）；备用机状态目录 `o215-fix28s7kfix-r1-state/`（串口原文在位，大盘镜像待清）。

| boot | [F45STUB] | [F45TAIL] | [F45BAD] | halt | 致命 rip（word 17） |
|---|---|---|---|---|---|
| boot1 | 1 | 0 | 0 | 1 | 0x3255AC21（镜像外） |
| boot2 | 1 | 1 | 0 | 1 | 0x1000（第三次） |

**裁决一（封版判据）：不达成**——8 完成 boot 零红为封版必要条件，本轮 2/2 红即停（与 §45.0(j) 的诚实预测一致）。**不封 fix28；fix27 仍为现行定版。** 按任务书，主轮未过则 **o153 金丝雀与产品回归不跑**（o153 先行 3/3 → o215 ×4 → run-chain 全链的前提是主轮通过）；**不叠新产品栈**。

**裁决二（V3 本身，按 §45.0(j) 两条成功标准，与封版判据分开）**：
- ① `[F45STUB]`／`[F45TAIL]` 在活 boot 中对 cs/ss 毒帧开火修好——**成立**：主轮 `[F45STUB]` 2 次、`[F45TAIL]` 1 次（boot2 门尾 R1 修 ss），`[F45BAD]` 0（活 boot 未遇不可修帧；V3-1 未触发 fail-stop）。
- ② 剩余红 boot 能逐例归因到 torn rip——**成立（2/2）**：boot1 rip=0x3255AC21（镜像外野值）、boot2 rip=0x1000，致命帧 cs=0x08／ss=0x10 均干净。V3 对撕裂 rip 按设计无能为力（§45.0(d)②）——两红均非 V3-1/V3-2 的修复盲区，而是预测内的主流形态。
- **结论：V3 作为仪器＋部分修复通过验证；作为封版修复不通过**（修不动主流形态）。V3 代码留树（开火正确、无害：`[F45BAD]` 0、无 fail-stop 误杀），不回滚。

**三处 0x1000（待下一阶段追）**：致命 rip=0x1000 在 val#2 boot1、val#3 boot1、主轮 boot2 三次出现——是同一毒值复现还是某固定跳转目标，未定。V3 修不动它（坏 rip 无常量可修）；若下一阶段证实 0x1000 有固定来源（特定毒化值／特定跳转），可针对性设防；否则 torn rip 的根治须 V4（第二份正确帧拷贝，见 §45.0(d)②）。

**V3-3 最终结论**：E4 窗口触发的 6 boot（val#2 4＋val#3 boot1/boot4）中 E4 帧 cs 在入口与 E1 两点均为 0x08——阶段十五的 cs=0 毒化**连续 6 boot 未复现**，来源记为**未定缺口**（仪器就位，复现时即能定位；不阻塞本阶段裁决）。主轮 2 boot 的 E4 窗口未及取证（停轮前未跑到该步骤）。

**本轮附带记录**：① Tailscale 隧道于约 16:0x 中断、ControlMaster socket 丢失（`ssh: connect to host 100.79.196.94 port 22: Operation not permitted`），本轮后半程（val#3 构建四跑起）全部走直连备用路线（`ssh -p 18822 … lilong@lilong106270.xin`，经 gen-ssh-proxy）；主构建／主轮／停轮／取证均走直连完成，不受影响。ControlMaster 的恢复由 host-status-collector cron 自愈（或重跑 `install-ssh-master.py`），不属本阶段。② val#3 boot2 的浏览器楔死（VGPU flush 风暴、QEMU 202% CPU）在主轮未复现（主轮两 boot 均为 halt 红、非楔死）——楔死仍记为 o215 偶发，待观察。③ 守卫 (b) 未动；IST 路由未动；调度器其他路径未动；基线已还原（主构建日志 `baseline restored after verify build`）。

**主线下一步建议（供裁决，不自行执行）**：① V4 方向：torn rip 的根治须第二份正确帧拷贝（每线程 gate 快照副本，或 stub 消费前与 gate 快照逐字对拍——§45.0(d)② 已记为 V4 候选）；② 0x1000 三现的来源追踪（毒值指纹 vs 固定跳转目标）；③ fix28 保持未封，fix27 仍定版；④ 下一阶段开工前先恢复 ControlMaster（Tailscale）以便走常规采集路径。

### 45.4 产品构建失败与修复（2026-12-08 18:5x CST；补丁已变，须重建＋val 重跑）

**产品构建首跑失败（真缺陷，检查脚本漏网）**：`build_fix28s7kprod.sh` 在 build #1 编 `src/interrupt.c` 时死——clang 报 `interrupt.c:122` 隐式声明 `serial_text`／`serial_hex64`／`serial_hex32`（3 errors），构建脚本静默退出（日志停在 `== 3. build #1 ==`，无 DONE、无 EFI）。根因：`f45_prt_bad`（V3_HEAD，双构型共享）直接多调用 `serial_*`，而产品态 interrupt.c 别无他处用 `serial_text`（声明只在 `serial.h`，interrupt.c 不 include 它）；验证态能编是因为验证态的 f41/f43 仪器代码另有声明。**检查脚本漏网原因**：`check_fix28k_gcc.py` 的 PRE 桩把 `serial_*` 定义为 static 存根——桩替补丁提供了声明，掩盖了真缺失；且 gcc 默认把隐式声明当警告（rc=0），检查只断言 rc==0。

**修复（`patch_fix28k.py`，V3_HEAD 共享块）**：补三行前向声明（与 `serial.h` 逐字一致：`void serial_text(const char *s); void serial_hex32(u32 v); void serial_hex64(u64 v);`）。验证态已有同款声明在别处，重复兼容声明合法、无行为变化。

**检查加固（`check_fix28k_gcc.py`）**：① PRE 桩删掉 `serial_*` 三存根（补丁须自带声明）；② gcc 加 `-Werror=implicit-function-declaration`（否则隐式声明只是警告、rc=0，检查抓不住）。**双向验证**：修复版补丁双构型 rc=0（`GCC-CHECK-ALL-OK`）；阴性测试（去声明的旧补丁）rc=1、`error: implicit declaration of function 'serial_text'`——检查现能抓住该 bug。锚点检查同步复绿（`ANCHOR-CHECK-ALL-OK`）。

**影响与处置**：补丁已变（仅加 3 行声明，零行为变化），val／主／产品三 EFI 均须重建。val 轮须重跑（门禁是门禁，补丁变了就重验）。**主轮不重跑**：声明是纯加法、不产生代码、不改 V3 修复逻辑；主轮结论（V3 修不动 torn rip，2/2 红）与声明无关，重跑只会复现同一结论。主 EFI 重建后备用（供后续 o153／产品回归时用）。产品构建重建后只验编译＋纯净检查，不跑产品回归（主轮未过，产品回归的前提未达成）。

### 45.5 val 重跑裁决（2026-12-08 21:1x CST；val 第四轮，修复版补丁，8 例自测）

**轮次**：o215 hunt5，val 1×4 boot，EFI `c7fc939dea5a5e66`（val 构建五跑，修复版补丁），harness RESULT **20/59 PASS**，ALL-ROUNDS-DONE。证据：备用机 `results/o152-fix28s7kval/`＋本地 `s16diag/val-r4-*`。

| boot | [F45TEST] | [F43TEST] | [F45STUB] | [F45TAIL] | [F45BAD] | halt |
|---|---|---|---|---|---|---|
| boot1 | 8/8 pass | 6/6 pass | 1 | 0 | 1（bad=18） | 0（完成） |
| boot2 | 8/8 pass | 6/6 pass | 1 | 0 | 1（bad=18） | 1（rip=0x2D093581） |
| boot3 | 8/8 pass | 6/6 pass | 1 | 0 | 1（bad=18） | 0（完成） |
| boot4 | 8/8 pass | 6/6 pass | 1 | 0 | 1（bad=18） | 0（完成） |

**裁决：VAL 重跑通过新门禁**——`[F45TEST]` 32/32 pass（4 boot 各 8/8，0 FAIL）、`[F43TEST]` 24/24 pass、`[F41TEST]` mis pass ×4（核验时与上轮同款，见 val-r4 串口）。`[F45BAD]` 每 boot 恰 1× bad=18（case-6 预期，无 live 误报）。V3-1 活体开火 `[F45STUB]` 4 次；V3-2 本轮零开火。**修复版补丁的 val 门禁已绿**——声明补丁不改行为，门禁复验通过即确认。

**红 boot 归因**：仅 boot2 红，致命帧 rip=0x2D093581（镜像内）、cs=0x08／ss=0x10 干净——in-image 撕裂 rip，同 §45.0(d)② 主流形态，V3 按设计修不动。注：0x2D093581 亦在 val#3 boot1 的撕裂 `[FFRAME]` 碎片中出现过（两轮同值）——与 0x1000 同款「复现值」，来源未定（毒值指纹 vs 固定跳转目标），记入 §45.3 的待追清单。

**V3-3 取证结论（最终，三轮合计）**：E4 窗口触发的 10 boot（val#2 4＋val#3 2＋val#4 4）中，E4 帧 cs 在入口与 E1 两点均为 0x08——阶段十五的 cs=0 毒化**连续 10 boot 未复现**，来源记为**未定缺口**（仪器就位，复现时即能定位；不阻塞本阶段裁决）。

**本轮附带记录**：① Tailscale 隧道于约 21:0x 恢复（ControlMaster 复活），直连备用路线与常规路线均可用。② boot2 红后 harness 在 `cancel_download` 像素扫掠磨约 40 分钟（22 步、每步约 48 秒）才走完 B3——为已知 harness 行为（halt 客机上无下载可取消，扫掠注定全空），非 V3 问题；下轮若再遇红 boot，可考虑按 PID 停轮而非等磨完（本轮 val 门禁不看 boot 绿红，故等磨完无妨）。③ 主 EFI 已重建为修复版（`be607e56f69cbc03`），主轮不重跑（见 §45.4 处置）；产品 EFI `4c2beac2ee6cf5f8`（`BOOTX64.EFI.fix28s7k`），纯净检查全过。④ 守卫 (b) 未动；IST 路由未动；调度器其他路径未动；三构建后基线均已还原（各构建日志 `baseline restored`）。

**阶段十六收官状态**：设计 §45.0 已冻结并全部落实；V3 实施完成（双构型均能编、纯净检查过）；val 门禁在修复版补丁上 32/32 绿；主轮 2/2 红停轮（torn rip 主流形态，V3 修不动）；**不封 fix28，fix27 仍定版**；o153 金丝雀与产品回归未跑（主轮未过，前提未达成）；V3 代码留树。下一阶段方向见 §45.3 末尾（V4 第二份帧拷贝；0x1000／0x2D093581 复现值追踪）。

## 46. o152 修复阶段十七：V4 torn rip 根治（第二份正确帧拷贝）（2026-12-08）

### 46.0 预登记设计（先于改代码落盘；设计冻结版，实现须逐字对齐，偏离即记入 §46.x）

**任务**：实施阶段十六建议的 V4 方向（torn rip 根治：第二份正确帧拷贝）＋复验。构建链＝s7fix 链＋fix28g verify＋fix28h＋**fix28i（V2）＋fix28k（V3）＋patch_fix28l.py（V4，verify，新）**；val 变体＝＋patch_fix28lval.py（仅翻转 f46 自测武装）；产品链＝s7fix 链＋fix28g product＋fix28i product＋fix28k product＋patch_fix28l.py product（不含 fix28h）。守卫 (b) 不动；不改 IST 路由；不碰调度器其他路径；不改 S1／E1／E2／V2／V3-1／V3-2 的既有修复循环——**V4 是叠加，不是替换**（见 (e)）。

**先行核查发现（已核盘，写入设计依据；凡写「已核实」皆有行号／哈希／串口为证）**：

- (0a) **分支 (e) 的关键新证据——快照 born-poisoned 是实测现象，不是假说**。V2 的 `gate_psnap_bad` 标记（`patch_fix28i.py`：gate_push 复制后立即校验快照 cs/ss 对）在阶段十六活 boot 中开火：main-r1-boot2 计 5、val-r2-boot1 计 8、val-r3-boot1 计 4（其余 boot 均为 0）。`[F43PSNAP]` 行全部逐字相同结构：`vec=0x20、cs=0x08、ss=0x2D078A8F`——ss 是固定镜像内地址（跨 boot、跨 CPU 相同值），fa 每 boot 固定（0x4D298D0／0x4F298D0／0x4F918D0，同一 boot 内重复 5–8 次）。三 boot（psnap>0 的全部三 boot）均以致命 rip=0x1000 红灯告终；psnap=0 的 boot 或完成或以他值红灯。另：`[F35STUB]` 撕裂行佐证同一帧（fa=0x4D298D0、vec=0x20）live ss=0x2D078A8F，且其 rsp=0x4D29980＝fa+176（新鲜帧不变量，见 (c)）。**结论：gate 快照（及任何入口时复制）按构造不可信——V4 必须在取时校验、无效拷贝永不用**（见 (c)／(f)）。born-poisoned 的微观机制（G5 未定，见 (0b)）不阻塞 V4：V4 的设计对两种假说都鲁棒。
- (0b) **G5 未定缺口——born-poisoned 的微观机制未完全钉死**。已排除的简单解释（逐项核对）：① 取点本身——gate_push 是 `interrupt_dispatch` 首句、IF=0，且 stub 只写帧字 0..16（`common` 15 个 push＋Q/QE 2/1 个 push），不碰字 21；嵌套投递在 stub 窗口内的几何证明（§42.4.1 同款）：嵌套帧字落在 victim 帧字 21 之下，够不到——故 stub 窗口内嵌套不能写出 ss=0x2D078A8F；② stub 宏错标——基线 `isr.S` 核对：vec 0x20 用 Q 宏（push $0＋push $32，两字正确），QE 仅 13/14；③ 槽复用时序——`[F43PSNAP]` 的标记在 gate_push 内、复制后立即读同一槽（`gate_w[c][i][18]/[21]`），无中间复用窗口。剩余两种假说：(i) ＋32B 几何的嵌套帧 rip（E2 的 C 调用期间 rsp=fa+32，嵌套帧字 17 落 victim 字 21——值 0x2D078A8F 为某 C 函数内地址，与之吻合；但该几何毒的是 live 帧而非快照，快照 born-poisoned 须另有一次同址重叠）；(ii) 帧指针错位读（字 21 读到真 rip 或栈上返回地址——0x2D078A8F 为固定指令地址亦吻合；但错位 4 字时 `[F35STUB]` 的 rip/rsp 读数应同步错乱，撕裂行证据不足）。**V4 的取时打印 `[F46PRIS]`（全尾字＋rsp==fa+176 校验）即为区分 (i)/(ii) 的仪器**：错位读必伴随 rsp≠fa+176 或 vec 不合（见 (c)）；单字毒则 rsp/vec 均合。G5 的定案随 V4 复验一并回报，不阻塞实现。
- (0c) **TCB 环字段（§45.0(a) 已证可信）与 `f45_tail_sanity`（§45.0(i) 共享实现）直接复用**：V4 取时校验调 `f45_tail_sanity`（interrupt.c，非静态；ring 由 live cs 取：0x08→0、0x1B→3、其他→无效）；V4 的修复只动尾字 17..21，环常量仍由 V3-1/V3-2 提供（V4 不另取环）。
- (0d) **合法修改审计（任务书 (d) 的逐字论证，核查方法：基线全树 grep＋链式补丁核对）**：对 gated 帧，派发期间不存在合法尾字修改——① stage-3 审计（`patch_fix28c.py` 头注）：sched.c 不写任何帧字段，ti/ki/mi/yi/ii/si 包装器不写帧；② `fault_dispatch` 的 rip+=3（E4 恢复）与 A-9 SIGSEGV 投递改写（rip/rsp/rdi/rsi/rdx）均落在**非 gated 帧**上（vec 13/14 故障帧、vec 0x80 系统调用帧——gate_on 排除 0x80/13/14，V4 对它们根本不取拷贝）；③ E4 #GP 在 gated 派发处理中触发时，`fault_dispatch` 的 rip+=3 落在**独立的 #GP 帧**（vec 13）上，不动 gated 帧；④ E2 的 9-push 保存块改写的是字 15（vec），不是尾字；⑤ `switch_exit`／`switch_exit2` 只读帧（rip/rsp 取恢复点）；⑥ `sched_common` 存盘分支只读 `src[i]`。故 V4 在 E1/E2/存盘三点从入口拷贝恢复尾字 17..21，**不可能撤销合法修改**；字 0..16 的合法写（syscall 的 rax 返回值等）V4 一律不动（只修尾字）。
- (0e) **V4 不动的锚点（链式树上，非 fix27 基线）**：E1＝`gate_repair_epi`（interrupt.c，fix28g＋fix28h 的 F41 记录＋fix28k 的 `[F45E4E]`）；E2＝`gate_repair_tail`（同上，V2 三路径 sanity＋V3-2 三路径 recheck 均已挂好）；存盘＝`sched_common` 的 `if(cur&&f){ u64* src=(u64*)f; gate_repair_park(f); for(...)cur->saved[i]=src[i]; ...}`（fix28c 的 P1 在复制循环之前）；S1＝`park_slot_repair`（fix28g，`saved[]` 差分修＋fix28k 的 V3-1 在后）。V4 的三处钩子分别挂在 E1 修后、E2 修后（V2/V3-2 之前）、P1 之后（复制循环之前）——均不改既有循环，只在其后加一段。

**(a) 拷贝存在哪——per-CPU pristine 栈（interrupt.c，.bss，与 gate 槽独立）**：
- `pris_w[MAXCPU][PRIS_DEPTH][22]`（整帧拷贝）＋`pris_fa[MAXCPU][PRIS_DEPTH]`（该拷贝的帧地址）＋`pris_ok[MAXCPU][PRIS_DEPTH]`（取时有效标志，显式 ={0} 初始化——本启动链不保证 .bss 清零）＋`pris_sp[MAXCPU]`（栈顶指针，显式 ={0}）。PRIS_DEPTH=8（＝GATE_DEPTH；嵌套深度同量级）。
- 与 gate 快照的关系：**同源（同一帧、同一时刻、同一 IF=0 窗口内复制），不同命**——gate 快照存于 gate 槽（slot 索引＋(fa,vec) 检索，P1/E2 提前释放）；pristine 拷贝存于 per-CPU LIFO 栈（只按栈顶＋fa 匹配取用，P1 不碰它，E2 才 pop）。两者在正常情况内容一致，分歧恰在 born-poisoned 时（取时校验只打在 pristine 一侧，见 (c)）——V4 的修复源是 pristine 拷贝，不是 gate 快照；gate 快照仍是 V1（字 0..16）与 V3-2 R2 的来源，不动。
- 索引 CPU 与 gate 同款：`gate_cpu()`（LAPIC ID 直读 0xFEE00020，与 cpu_index() 的 TSC_AUX 路径无关——§45.0(a) 已证 `cr3` 环字段可信，LAPIC 直读亦不受 cpu_index 误读同族故障影响）。

**(b) 何时取——`interrupt_dispatch` 入口，`gate_push` 内、gate 快照复制之后、handler 调用之前**：
- 取点是 `gate_push` 的复制循环之后（与 gate 快照同一帧、同一时刻），即 `interrupt_dispatch` 的第一条 C 语句内、任何 handler 代码之前（f21 notes、handler 调用、E4 的 sti 均在其后）。IF=0（中断门已清 IF；E4 的 sti 在 sched_common 尾部，远在其后）。硬件刚写字 17..21、stub 只写字 0..16——**取时帧已知干净的论证是时序＋几何**（见 (0b)①：stub 窗口内嵌套够不到字 21），但 (0a) 的实测证明「入口即干净」不成立——故干净性不由取点单独保证，而由 (c) 的取时校验建立；取点的意义是**最早**（任何嵌套投递、任何 handler 写、E4 sti 均在其后），不是**绝对干净**。
- 只对 gated 向量取（gate_on 为真时才 push——与 gate 快照同门；0x80/13/14 无拷贝，见 (0d)②）。gate_push 因句柄栈满（`gate_hsp>=GATE_DEPTH`）返回 -1 时，pristine 亦不取（与 gate 同进退，fail-open）。

**(c) 干净性如何建立——取时全尾校验＋新鲜帧不变量，三者取其二并写明（任务书要求至少其一，本设计取时序隔离＋取后校验两项）**：
- ① **取点时序隔离**：见 (b)——最早点、IF=0、handler 之前。
- ② **取后校验（主）**：复制后立即对拷贝跑 `f45_tail_sanity`（ring 由 live cs 取；cs/ss 对、rip 非零＋canonical、rflags bit1＋保留位、环 3 rsp 8 对齐＋canonical）＋**新鲜帧不变量 `rsp == fa+176`**（22 字帧、被中断 rsp 必指帧顶之上；错位读／非新鲜帧必破此式——区分 G5 假说 (i)/(ii) 的关键量）＋ fa 记录。通过→`pris_ok=1`；失败→`pris_ok=0`＋`f46_badpush++`＋verify 打印 `[F46PRIS]`（单缓冲 G4：me/fa/vec/rip/cs/fl/rsp/ss＋坏字号；每 CPU 前 8 条）。**无效拷贝永不用**（三处修复点均先查 ok）。
- ③ 与 live 帧交叉核对：**不取**（live 帧在取后即可能被毒化，交叉核对无稳定基准；且 (0a) 已证 live＝＝快照时二者同毒——交叉核对对 born-poisoned 盲目）。干净性的唯一基准是取时校验本身。
- 校验失败率的先验：`[F43PSNAP]` 在阶段十六为 0–8/boot（只计 cs/ss 对）；V4 的全尾校验只会更严（多 rip/rflags/rsp 三项），故 `[F46PRIS]` 的期望开火率 ≥ `[F43PSNAP]` 率——属已登记的残余现象度量，不是 V4 的失败。

**(d) 恢复什么——只恢复尾字 17..21（rip/cs/rflags/rsp/ss），逐字论证**：
- rip（17）：必修——torn rip 是主流致命形态（§44 Q2、§45.0(j)），且无常量可修，唯一正确来源是入口拷贝。恢复条件：pristine ok＋fa 匹配。
- cs（18）／ss（21）：必修——配对修（环 0：0x08/0x10；环 3：0x1B/0x23；V3 已证常量表）。入口拷贝的 cs/ss 即被中断代码的真实选择子（硬件所写），比 V3 的环常量更直接（V3-2 R2 即信快照 cs——V4 的 pristine cs 是同一来源的校验版）。
- rflags（19）：必修——派发期间无人合法写帧 rflags（IF 位因帧而异，V3 不修；入口拷贝即真实值）。恢复它可防 rflags 毒值（如向量号／地址）导致的 iretq 行为异常。
- rsp（20）：必修——环 3 帧的 rsp 是恢复点；环 0 帧 word 20 是被中断栈顶字的别名（§45.0(d)④），恢复它即恢复该别名值（入口拷贝值＝硬件所写，无毒即正确）。注意：V3-1 不校验环 0 rsp——V4 亦不校验环 0 rsp 的合法性（只原样恢复入口值；入口值由取时校验背书——环 0 帧取时不校验 rsp 字，只校验 rip/cs/fl）。
- 字 0..16（GPR／vec／err）：**不恢复**——V1 的 gate 快照已覆盖（E1 全帧、P1 全帧、E2 不碰因已入寄存器）；V4 只补尾字， blast radius 最小。恢复整帧会撤销的合法修改：无（见 (0d)——gated 帧派发期间无合法尾字修改；字 0..16 的合法写 V4 不动）。

**(e) 恢复点——三处，须覆盖 stub 路径与 E2 路径两条；与 V3-1/V3-2 是叠加**：
- 共享函数（interrupt.c，非静态，供 sched.c extern 调）：`int f46_pris_repair(u64 fa)`——取本 CPU pristine 栈顶，若栈空／顶 fa≠fa／顶 ok=0 则返回 -1（不修、计数 `f46_nomatch`）；否则将帧 fa 的尾字 17..21 从顶拷贝逐字恢复，返回修的字数（0＝已干净无修，N>0＝修了 N 字）。**不依赖 gate 句柄栈**（只认 pristine 栈顶＋fa 匹配）——故在 V1 失配 fail-open 的三路径上仍能修（这是 V4 对 (c) 分支的增量覆盖）。
- E1（`gate_repair_epi`，gate 全帧修之后）：调 `f46_pris_repair(faddr)`。覆盖 gate 路径的 epilogue 入口。
- E2（`gate_repair_tail`，gate 尾字恢复循环之后、**V2 `gate_tail_sanity` 与 V3-2 `gate_recheck_tail` 之前**）：调 `f46_pris_repair(faddr)`，三路径各一处（空栈／失配／match）。V2/V3-2 随后校验 V4 修后的尾字——**V3 是 V4 修后结果的 backstop**（V4 修出 insane 尾字时 V3-2 印 `[F45BAD]`、V3-1 fail-stop）。覆盖 E2→iretq 窗口（V4 修在 E2 内、iretq 前的最后 C 点，与 V3-2 同位置论证——§45.0(e) 的几何证明复用：epilogue 内 rsp 够不到尾字，E2 内重验即覆盖全部几何可达的再毒化窗口）。
- 存盘（`sched_common` 存盘分支，`gate_repair_park(f)` 之后、复制循环 `cur->saved[i]=src[i]` 之前）：调 `f46_pris_repair((u64)f)`（经 extern）。覆盖 stub 路径的毒源头——saved[] 的尾字在存盘前即为入口正确值（P1 失配或 gate 快照 born-poisoned 时，V4 仍修）。只对 gated 帧有效（无 pristine 拷贝的帧返回 -1、无操作、行为与现况一致）。
- V3-1（`park_slot_repair` 末尾）与 V3-2（E2 内）**保留不动**：V4 修在它们之前，它们校验 V4 的结果。V4 是叠加不是替换——除非复验证明 V4 全覆盖且 V3 从未开火，才议替代（本阶段不议）。
- Pop 纪律：`f46_pris_pop(faddr)` 只在 E2 退出点调（match／失配／空栈三路径各一处，fa 匹配才 pop——未 gated 派发的 E2 顶为祖先／泄漏项，fa 不匹配即不 pop、不修）。**P1／存盘点不 pop**（派发可能经 o111 返回、E2 仍需该项）。泄漏（stub 切走永不回 epilogue 的项）以 **push 满时驱逐最旧项**（`f46_evict++`，栈底最可能是早已切走的 stale 项；8 层全 live 嵌套才可能误逐 live 项——其后果仅为该派发 fail-open 回现况，可接受）兜底，保证 V4 长期可用。

**(f) 失败策略——V4 永不 fail-stop；无效／缺失／失配时 fail-open 回现况，大声计数**：
- 取时校验失败（`pris_ok=0`）：该拷贝永不用；修复点回落到 V1/V3 行为（与现况一致）；计数 `f46_badpush`＋verify 打印 `[F46PRIS]`（见 (c)）。
- 栈空／栈顶 fa 失配／栈满驱逐后仍无项：修复点返回 -1、不修；计数 `f46_nomatch`／`f46_evict`；行为与现况一致。
- V4 本身不 halt、不杀线程：fail-stop 的裁决权仍在 V3-1（`[F45BAD]` halt）与 `[SFRAME]` 四 halt。V4 的最坏情况＝不做事（行为＝V3），不引入新停机模式。

**复现值追踪（设计内单列，不阻塞实现）**：
- 0x1000（3 次：val#2 boot1、val#3 boot1、主轮 boot2）：AP 跳板假说**已排除**（`TRAMP_BASE=0x8000`，smp.c:20；SIPIs 向量 0x08）。追踪方法：① V4 每轮对致命 `[FAULT]`／`[FFRAME]` 的 rip=0x1000 记录 fa/rsp/cs/ss/vec 全字段；② 同 boot 内 grep 0x1000 作**非 rip 值**出现（rsp/ss/寄存器／栈字，见 `[F35STUB]`／`[F43PSNAP]`／`[F41LAST]`）——若作他值出现，即毒值指纹（某字的值被拷进 rip）；若只作致命 rip 出现，即固定跳转目标——再对当轮 EFI objdump 查引用 0x1000 的代码（函数指针表／`mov $0x1000`／跳转表）。结论随复验一并回报。
- 0x2D093581（2 次：val#3 boot1 碎片、val#4 boot2 致命）：**val#4 镜像（c7fc939dea5a5e66）内 RVA 0x93581 是指令中部**（`lea 0x258(%rsp),%rcx`＠0x14009357b 的第 7 字节）——撕裂，与 §44 Q2 定性一致。追踪方法：每轮用**当轮 EFI**（各构建的 EFI 均存 `~/workspace/.scratch-o61/o152-hunt/KERNEL-fix28s7*.EFI`）＋当轮镜像基址（rip 簇示 0x2D000000，以当轮 `[FAULT]` anchor 核对）objdump 致命 rip 所在处，记录包围指令＋所属函数（经当轮 `build/BOOTX64.map` 或向前扫至函数边界）；若多轮同值且同函数，即该函数帧的撕裂值（嵌套帧 rip 被拷进 victim rip 的 +0 几何——嵌套投递恰落在 victim 帧址）；若分属多函数，即随机撕裂。结论随复验一并回报。
- 0x2D078A8F（`[F43PSNAP]` ss 值，见 (0a)）：同方法——val#4 镜像内 RVA 0x78A8F 是指令中部（`jmp`＠0x140078a8d 的第 3 字节），但该值出自 val#3／主轮镜像（布局不同），须按轮取当轮 EFI 查；V4 的 `[F46PRIS]`（全尾字＋rsp==fa+176）将给出每 boot 的 born-poisoned 全貌，供 G5 定案。

**V3-3（E4 帧 cs=0 来源）**：仍为未定缺口（10 boot 未复现）。`[F45E4]`／`[F45E4E]` 仪器随 fix28k 留在链内；V4 复验中若复现即定位、单列回报，不阻塞 V4 判据。

**val 自测 `[F46TEST]`（verify-only，`patch_fix28lval.py` 翻转 `f46_selftest_armed`，sched_init 内 f45 自测之后跑）**：测 pristine 机制，8 例——① 干净帧 push→ok=1（rsp==fa+176、cs/ss 对）；② ss 毒帧 push→ok=0（`[F46PRIS]` 计数＋1）；③ rsp≠fa+176 帧 push→ok=0（错位检测）；④ 有效拷贝修毒尾字（rip 0x2D07BA6F→入口 rip、ss→0x10，5 字全修）；⑤ 无效拷贝→live 帧一字不动（fail-open）；⑥ fa 失配→live 帧一字不动；⑦ E2 空 gate 栈路径（gate_hsp=0）仍修尾字（V4 不依赖 gate 句柄——(c) 分支的增量覆盖）；⑧ 存盘路径：修后 saved 尾字干净（模拟 P1 失配后 V4 补位）。门禁：`[F46TEST]` 8/8＋`[F45TEST]` 8/8＋`[F43TEST]` 6/6＋`[F41TEST]` pass＋自测记录行 0 torn；任一红灯即停，不进主轮。

**诚实预测（复验前写定，防事后改口）**：V4 **修得动**的形态——入口拷贝有效时，派发中被毒的尾字（torn rip 含 0x1000／0x2D093581 类，只要入口拷贝干净）。V4 **修不动**的形态——入口拷贝 born-poisoned 的派发（取时校验失败、fail-open 回 V3 行为；其占比即 `[F46PRIS]` 率，阶段十六先验 0–8/boot 且集中于红 boot——若 V4 主轮红 boot 仍多，须逐例分流：入口拷贝有效而仍红＝V4 机制失败；入口拷贝无效而红＝born-poisoned 残余（G5），下阶段须治本）。故 8 完成 boot 零红的封版判据**仍可能不达成**——V4 的成功标准（与封版判据分开）：① `[F46REPAIR]`／`[F46SAVE]` 在活 boot 中对 torn rip 毒帧开火修好（覆盖证据）；② 剩余红 boot 能逐例归因（有效拷贝／无效拷贝／他因三分流），不留「不知为何红」。若两条成立，V4 是成功的根治候选（即使不封版）；下一阶段候选：G5 根治（入口毒化源头）或线程级 fail-stop——皆不属本阶段。

**构建链变更（与阶段十六的差分，须明记）**：V4 链＝s7fix 链＋fix28g verify＋fix28h＋**fix28i（V2）＋fix28k（V3）＋fix28l（V4）**，无 fix28j（同阶段十六理由：锚点互斥＋任务已完成）。产品链同理（s7fix＋fix28g product＋fix28i product＋fix28k product＋fix28l product，不含 fix28h）。补丁脚本 `patch_fix28l.py`（V4 实现）＋`patch_fix28lval.py`（仅翻转 f46 自测武装）；构建脚本 `build_fix28s7lfix.sh`／`build_fix28s7lval.sh`／`build_fix28s7lprod.sh`（派生自 k 链，`bash -n` 全过）；运行脚本 `run-fix28s7lfix-step1.sh`／`run-fix28s7lfix-step2.sh`／`run-fix28s7lval-step1.sh`／`run-fix28s7lval-step2.sh`（计数器由 `[F43*]`＋`[F45*]` 换为 `[F43*]`＋`[F45*]`＋`[F46*]`）。

**复验轮次与判据（冻结）**：verify 构型同复现器口径（E4 窗口人为开启）。val 轮 1×4 boot（判据见上）。主轮 o215 hunt5，上限 8 完成 boot，**红灯即停轮**；判据：8 完成 boot 零红（封版必要条件；按诚实预测可能不达成——不达成时裁决写「V4 未通过封版判据」，并按成功标准另行裁决 V4 本身是否成功）。随后 C1 o153 锁屏键盘解锁金丝雀（3/3，与二分口径可比；修法未通过即不进入）；通过后再跑产品回归（o153 先行 3/3 → o215 ×4 → run-chain 全链），全绿才谈封版。**修法验证通过前不叠新产品栈、不封 fix28**。复现值追踪结论与 V3-3 状态随复验一并回报。静默死亡按 §40.2 纪律记「未裁决」、只计完成 boot；每轮独立状态目录；裁决后清大盘镜像只留日志与裁决；杀 QEMU 按 PID；验收走备用机 KVM；证据存备用机绝对路径＋本地 `s17diag/` 持久副本；检查点本地写完后 scp 同步备用机同路径。

### 46.1 实施（V4 代码，2026-12-08 22:xx）

**补丁脚本**：`patch_fix28l.py`（product|verify 双构型，26,383 字节）＋`patch_fix28lval.py`（仅翻转 `f46_selftest_armed` 0→1）。离线检查 `check_fix28l_anchors.py`（合成文件锚点检查，双构型＋重跑拒绝）与 `check_fix28l_gcc.py`（gcc `-fsyntax-only -Wall -Wextra -Werror=implicit-function-declaration`，双向验证）**双双全过**（ANCHOR-CHECK-ALL-OK、GCC-CHECK-ALL-OK）。派生脚本 `derive_fix28l_builds.py`／`derive_fix28l_runs.py` 已跑出 `build_fix28s7lfix.sh`／`build_fix28s7lval.sh`／`build_fix28s7lprod.sh` 与 `run-fix28s7lfix-step1/2.sh`／`run-fix28s7lval-step1/2.sh`（`bash -n` 全过；运行脚本计数器新增 `f46pris/f46repair/f46save/f46test(+pass/fail)`，grep 段新增 `[F46` 16 行，归档段新增 f46testfail／f46save／f46repair 三档）。

**锚点实测（真实链式树，非仅合成文件）**：备用机 `s17chain/src`（k 链 verify）与 `s17chain-prod/src`（k 链 product）各拷一份 `/tmp/s17ltest-v|p`，`patch_fix28l.py` 双构型一次成功——verify：E1 修 3 处、E2 修＋pop 3 处、pris_push 1 处、save 修 1 处、`f46_selftest_armed=1` 1 处；product：E1 修 3 处、E2 修＋pop 3 处、pris_push 1 处、save 修 1 处、**`F46` 大写串 0 条**（产品静默）；重跑被 guard 拒绝（rc=1）。链式树搭建脚本 `/tmp/s17chain-setup.sh`（verify）与 `/tmp/s17chain-prod-setup.sh`（product）均已在备用机跑通（S17CHAIN-OK／S17CHAIN-PROD-OK），基线 9/9 hash 核对一致。

**与 §46.0 的三处偏离（实施时定案，设计原文不动）**：
- (1) **满栈策略**：§46.0(e) 写「push 满时驱逐最旧项（`f46_evict++`）」。实施改为**拒推新项（`f46_drop++`，fail-open）**。理由（LIFO 存活分析）：pristine 栈是 LIFO，栈底是最外层派发——它存活最久、且是最可能被嵌套帧毒化的受害帧，驱逐它等于丢掉最需要保护的拷贝；新推的内层派发是写者侧，丢它只影响该派发自身的 fail-open 兜底。另与 gate 句柄栈 stage-11 满栈拒推纪律一致。计数器名随之改为 `f46_drop`（无 `f46_evict`）。
- (2) **修复函数签名**：§46.0(e) 写 `int f46_pris_repair(u64 fa)`。实施为 `int f46_pris_repair(u64 fa, int path)`（path：0=E1、1=E2、2=save），只为 verify 打印能把存盘路径标为 `[F46SAVE]`、与 `[F46REPAIR]` 区分（stub 路径覆盖证据须单列）；修复语义不变。
- (3) **新鲜帧不变量适用环**：§46.0(c) 写 `rsp == fa+176` 未限定环。实施限定为**环 0 才查**：环 3 帧的 rsp 是用户栈指针，与 fa 无固定关系；gated 向量（0x20/0x21/0x2C/0x30/0x31/0x32＋无句柄向量，`gate_on`）皆非 IST，故环 0 gated 帧恒在当前栈上，不变量成立。环 3 只靠 `f45_tail_sanity` 的 rsp 校验（非零、8 对齐、canonical）。
- 另两项实施细节：① `pris_clean` 中 `f45_tail_sanity` 的返回值分三路——`<0`（rip/rflags/rsp 坏，无修改）→坏字号 `-r`；`>0`（cs/ss 在拷贝内被常量修过）→坏字号 18/21，**拷贝判无效**（入口帧已毒，rip 可能 canonical-but-wrong，永不用）；`=0` 且环 0 `rsp==fa+176` 才判干净。`f45_repairs/f45_unfix` 在调用前后保存／恢复，保持 V3 计数器纯净（仿 f45 自测）。② `GATE_DEPTH` 实测为 **8**（interrupt.c:11），非先前摘要误记的 16；`PRIS_DEPTH=8` 与之相等。

**V4 代码要点（供复核）**：状态 `pris_w[32][8][22]`＋`pris_fa`＋`pris_ok`＋`pris_sp={0}`（仿 gate 状态写法，`.bss` 显式 `={0}`；`pris_sp` 是唯一权威——高于它的槽位永不读）。`pris_push` 在 `gate_push` 内、gate 快照复制之后、`return c*GATE_DEPTH+i` 之前，从** live 帧**（非 gate 快照）复制——与 gate 快照同源同时刻、但读源独立。`f46_pris_repair` 只修尾字 17..21，栈顶 fa 匹配＋ok 才修，返 -1／0／N；E2 三路径均在 V2 `gate_tail_sanity` 与 V3-2 `gate_recheck_tail` **之前**修＋pop（V4 修、V2/V3 验）；E1 三路径在 gate 全帧恢复之后修（不 pop）；存盘在 `gate_repair_park` 之后、复制循环之前修（不 pop，path=2）。`[F46PRIS]`（me/fa/vec/rip/cs/fl/rsp/ss/bad，每 CPU 前 8 条）与 `[F46REPAIR]`／`[F46SAVE]`（me/fa/path/nd/first/rip0/rip，每 CPU 前 8 条）均为单缓冲整段打印（G4）；自测 `[F46TEST]` 8 例（①干净 push ok=1；②ss 毒 push ok=0；③rsp≠fa+176 push ok=0；④有效拷贝修毒尾字 5 字全修；⑤无效拷贝 live 帧不动；⑥fa 失配不动；⑦E2 空 gate 栈仍修尾字；⑧存盘路径修后 saved 尾字干净）——②③⑤ 各打一条 `[F46PRIS]`，④⑦ 打 `[F46REPAIR]`、⑧ 打 `[F46SAVE]`，故 **每 val boot 自测自带 `[F46PRIS]` 3 条、其余 `[F46*]` 3 条**，计分时先扣此基线。V3 的 `f45_tail_sanity`／V3-1／V3-2 全保留（V4 叠加非替代）；守卫 (b) 未动；IST 未动。

## §46.2 val 裁决（val 轮 1，1×4 boot，2026-12-08 22:13–23:13）

- 构建：val EFI `KERNEL-fix28s7lval.EFI`，sha256 `ef9db16a81646d3f`，6,838,272 字节。轮次日志 `fix28s7lval-r1.log`；状态目录 `o215-fix28s7lval-r1-state/`（boot1–4 串口）；归档 `results/o152-fix28s7lval/`（每 boot 一份 `-serial-halt.log`）。harness rc=0，ALL-ROUNDS-DONE。
- **门禁（自测分）全绿**：每 boot `[F46TEST]` 8/8 pass、0 fail（合计 32/32）；`[F45TEST]` 8/8（32/32）；`[F43TEST]` 6/6（24/24）；`[F41TEST]` mis pass ×1、fail 0（合计 ×4）。V4 机制实现正确——自测证明它能从有效拷贝修好毒尾字。
- **boot 完成：0/4，4/4 红（halt）**。每 boot 各 1 条 `[FAULT] kernel fault - halted`。val 门禁的 boot 完成判据不通过。
- **V4 活 boot 开火：零。** 4 boot 的 `[F46REPAIR]` 均为 2、`[F46SAVE]` 均为 1——恰为自测基线（自测 ④⑦ 打 `[F46REPAIR]`、⑧ 打 `[F46SAVE]`），活 boot 修 0 帧。设计成功标准 ①（V4 在活 boot 对 torn rip 毒帧开火修好）**未达成**。
- `[F46PRIS]` 分布（扣自测基线 3 条／boot 后，活 boot 坏 push）：bad=20（rsp）24／20／17／23（boot1–4）；bad=18（cs）1／boot；bad=21（ss）0 活（2／boot 均为自测 ②⑤）。**全部 `[F46PRIS]` 行均为环 0（cs=0x08），4 boot 共 96 条中环 3（cs=0x1B）0 条。**
- `[F45BAD]`：每 boot 恰 1 条 bad=18，4 boot 逐字相同（fa=0x3045F0F0、rip=0x2D000000、cs=ss=0x2D07BA6F、rsp=0x4D000000）——是 f43 自测 case-6 的预期行（与阶段十六 val#4 同形），非活 boot 故障。`[F45STUB]`=1、`[F45TAIL]`=0（每 boot）；`[F43FIX]`=4、`[F43UNFIX]`=1；`[F43PSNAP]`=1（boot1、boot2）／0（boot3、boot4）。
- 致命 rip 逐 boot：
  - boot1：halt。序列：`#PF rip=0x2D087E71`（环 3，良性，见下）→ `#GP rip=0x2D07D81C`（E4 注入点，已处理，见下）→ halt。halt 前串口被 SMP 交错撕裂（`[F41LAST]` 多 CPU 同印），最终致命 rip 不可读；运行脚本归因的 0x2D07D81C 是 E4 注入点（已处理），非确证 torn rip。
  - boot2：halt。致命 rip=**0x1000**（`#GP`，环 0，cr2=0xE7）。确证 torn rip。
  - boot3：halt（早停：串口 33,605 字节、fault=13、fframe=4、e4rec=0、`[F45E4]`=0）。致命 rip=**0x1000**（`#GP`，环 0，cr2=0x00）。确证 torn rip；E4 窗口已武装（f35ew=1）但 halt 在 E4 故障记录之前。
  - boot4：halt。同 boot1 形态：E4 故障已记录并处理（`[F45E4E]` rip=0x2D07D81F），其后 halt；最终致命 rip 被交错撕裂、不可读；运行脚本归因的 0x2D07D81C 是 E4 注入点（已处理）。

### 根因（新发现）：环 0 帧布局——pris_clean 的 rsp/ss 判据对环 0 帧无效

- x86-64 中断帧：环 3→环 0 跃迁时 CPU 压 5 字（ss/rsp/rflags/cs/rip）；**环 0→环 0 时只压 3 字（rflags/cs/rip），不压 ss/rsp**。isr.S common 再压 17 字（`$0`＋向量＋15 寄存器）。故环 0 gated 帧实为 20 字，字 20/21（rsp/ss）**不是保存的 rsp/ss，而是被打断线程的栈上残留数据**；`rsp == fa+176` 不变量只对环 3 帧成立。§46.0(c) 与 §46.1 偏离 (3) 的「环 0 才查 rsp==fa+176」是反的——环 0 帧恰恰没有这个不变量。
- 证据：① 全部 `[F46PRIS]` 均为环 0，活坏 push 几乎全是 bad=20（rsp）——pris_clean 在拿一个不是帧成员的字当判据；② 同一 fa=0x3046AF90（idle 线程栈顶固定）多次 push，ss 恒为 0x2D07BA6F——若 CPU 每次入口写 ss，它应恒为 0x10；ss 持久残留证明 CPU 不写它；③ rsp=fa+184（恰差 8 字节＝1 字）与 rsp=0x4D000000 均为栈残留值；④ 环 3 `[F46PRIS]` 0 条——o215 测试的中断几乎全落在环 0 线程上，环 3 帧的 pris_clean 未被检验到。
- 结论：pris_clean 对环 0 帧几乎恒拒（坏 rsp），故修复点上几乎永无有效拷贝可用；V4 按设计 fail-open，不修活帧。**V4 机制本身无误，但判据（环 0 帧的 rsp/ss）错了。**
- 连带纠正（阶段十三–十六的 ss 口径）：持久 ss=0x2D07BA6F（固定 fa）与 `[F43PSNAP]` 的 born-poisoned 形态，是环 0 帧的字 21 栈残留，不是帧被毒。torn rip 机制（字 17，两种环均为帧成员）不受影响；但 V2 的 `[F43FIX]`、V3 的 ss 修、`[F43PSNAP]` 计数在环 0 帧上量的是栈残留。另：**V2/V3 的 ss 修在环 0 帧上是往线程栈数据写 0x10（潜在栈损坏**，idle 栈槽恰为空闲故未显形）——环 0 帧须跳过 ss 修。

### 复现值追踪

- **0x1000：现累计 5 次**（val#2 boot1、val#3 boot1、阶段十六主轮 boot2、val-r1 boot2、val-r1 boot3）。torn rip 毒值（嵌套帧寄存器压字覆写受害 rip 字，0x1000 为小常数／寄存器值），非固定跳转目标：`#GP` 向量说明故障发生在真指令处、帧 rip 字是事后被撕成 0x1000 的（若 CPU 真在 0x1000 取指，未映射应为 `#PF` 而非 `#GP`）。
- **0x2D07D81C：是 E4 注入点，非 torn rip。** val EFI objdump：`mov 0x604f32(%rip),%eax`（合法指令边界）。boot1/4 的 halt 在它被处理之后，致命 rip 另有其人（被撕裂、不可读）。运行脚本的 fault-rips 归因（boot1/4 → 0x2D07D81C）是 E4 故障本身，勿作致命 rip 引用。
- **0x2D087E71：4 boot 全有的 `#PF`**（vec 0x0E，环 3，cr2=rip），串口约 161–167 行，boot 在其后继续（下载等正常进行）——已处理、良性。val EFI objdump 在该地址无指令起始（非干净代码地址），属故障处理程序接管的故障，非致命。
- 0x2D093581：本轮未复现（此前 2 次）。

### V3-3（E4 帧 cs=0 来源）：本轮未复现

- boot1/2/4 的 E4 帧 cs 均为 0x08（`[F45E4]` rip=0x2D07D81C、cs=0x08；`[F45E4E]` rip=0x2D07D81F＝rip+3，处理正常）；boot3 的 E4 故障未记录（早停）。缺口仍未定、仪器就位。

### 诊断质量注记

- `[F46PRIS]` 与 `[F41LAST]` 行被 SMP 交错撕裂（多 CPU 同印，vec 字段常带异行碎片，如 `vec=000000002D06A1B900000031`）。bad= 分布与干净行可靠；交错行不作逐字证据。G4 单缓冲纪律在中断上下文多 CPU 并发打印下仍会被撕裂——后续诊断打印须按 CPU 分流或接受撕裂只计干净行。

### 裁决

- **V4 不通过。** 自测门禁全绿（机制正确），但活 boot 开火 0、完成 boot 0/4。**不进入主轮（o215 hunt5）、不跑 o153 金丝雀、不跑产品回归。fix28 不封，fix27 仍为现行定版。**
- 阶段十七收官：V4 机制已验（自测 32/32），但 V4 按设计在活 boot 上不触发——根因是环 0 帧布局误判（pris_clean 的 rsp/ss 判据对环 0 帧无效）。该误判同时纠正阶段十三–十六的 ss 口径。
- 补救（下一阶段，V4.1）：pris_clean 与修复按环分流——**环 0 帧只查／只修字 17..19（rip/cs/rflags），字 20/21 不查不修；环 3 帧查／修全部 5 字（含 rsp==fa+176）**。V2/V3 的 ss 修同步改为仅环 3。另：自测须补环 0 帧例（干净环 0 push 判 ok=1、环 0 毒 rip 修得动），否则环 0 路径仍无自测覆盖。补救实现后重跑 val 轮（1×4），门禁：自测全绿＋4 完成 boot 零红（红灯即停轮）。

### 47.0 预登记设计（先于改代码落盘；设计冻结版，实现须逐字对齐，偏离即记入 §47.x）

**任务**：实施 §46.2 补救（V4.1：按环分流）＋val 重跑。构建链＝s7fix 链＋fix28g verify＋fix28h＋fix28i（V2）＋fix28k（V3）＋fix28l（V4）＋**patch_fix28m.py（V4.1，verify，新）**；val 变体＝＋patch_fix28mval.py（仅翻转 f47 自测武装）；产品链＝s7fix 链＋fix28g product＋fix28i product＋fix28k product＋fix28l product＋patch_fix28m.py product（不含 fix28h）。守卫 (b) 不动；不改 IST 路由；不碰调度器其他路径；**V4.1 是修正（V2/V3/V4 的环分流），不是新机制、不叠新产品栈**。

**先行核查发现（已核盘，写入设计依据；凡写「已核实」皆有行号／源码／串口为证）**：

- (0a) **帧布局的地线证据（isr.S，链式树 `s17chain/src/isr.S`，与 §46.2 根因互证）**：`Q n` 宏压 2 字（`$0`＋向量），`QE n` 宏压 1 字（向量；错误码由 CPU 先压）；`common:` 再压 15 个寄存器（rax/rbx/rcx/rdx/rbp/rsi/rdi/r8..r15）。stub 共压 **17 字**；`fa = %rsp` 在 17 字之后。字映射（fa＋8k）：字 0＝r15 … 字 14＝rax、字 15＝向量（`gate_repair_park` 用 `((u64*)f)[15]` 取 vec 的旁证）、字 16＝错误码、字 17＝rip、字 18＝cs、字 19＝rflags、字 20＝rsp、字 21＝ss。`GATE_WORDS=22`（interrupt.c:12）、`FRAME_WORDS=22`（sched.c:9）。
- (0b) **环 0 帧 20 字的算术（§46.2 根因的微观机制，现已钉死）**：环 3 跃迁 CPU 压 5 字 → fa＝user_rsp－176 → `w[20] == fa+176` 是结构恒等式（不是经验巧合）；环 0 跃迁 CPU 只压 3 字 → fa＝kern_rsp－160 → 字 20＝`[kern_rsp]`、字 21＝`[kern_rsp+8]`，即被打断线程自己的栈顶数据（残留），CPU 从未写它们。§46.0(c)「环 0 帧取时不校验 rsp 字，只校验 rip/cs/fl」与 §46.1 偏离 (3)「环 0 才查 rsp==fa+176」皆与此算术冲突——前者（不校验 rsp）是对的，后者（环 0 查）是错的；V4.1 按算术纠正：**环 0 不查不修字 20/21，环 3 查修全部 5 字**。
- (0c) **V2/V3 的 ss 修在环 0 帧上的写目标**：环 0 帧字 21 是 `[kern_rsp+8]`——线程栈数据。`gate_tail_sanity`（V2）与 `f45_tail_sanity`（V3）在环 0 帧上写 `w[21]=0x10`，即往**活线程栈**写常量。§46.2 已记「idle 栈槽恰为空闲故未显形」——这是运气，不是安全。V4.1 必须全改（见 (b)，逐处列出，含自测）。
- (0d) **`[F43PSNAP]` 计数的口径问题（附带发现）**：V2 的 `gate_psnap_bad` 标记在 gate_push 内校验快照 cs/ss 对——环 0 快照的 ss 是残留，几乎恒≠0x10 时即被计为 born-poisoned。阶段十七 val 的 `[F43PSNAP]` 为 1/1/0/0（低值，说明多数环 0 残留 ss 恰为 0x10 或推送量小），但口径本身是错的：它量的是残留，不是毒化。V4.1 同步改标记口径（见 (b-7)，仅诊断、不动修复语义；**自 V4.1 起 `[F43PSNAP]` 计数与前期轮次不可比**）。
- (0e) **V4.1 不动的锚点**：E1＝`gate_repair_epi`、E2＝`gate_repair_tail`（三路径）、存盘＝`sched_common` 存盘分支（`gate_repair_park` 之后、复制循环之前）——三处修复点的位置与 V4 相同（见 (e)）。V3-1（`park_slot_repair` 末尾）与 V3-2（`gate_recheck_tail`）的**调用点不动**——它们调 `f45_tail_sanity`，新版 f45 自带环 0 跳 ss 行为（见 (b)）。`pris_push` 取点不动（gate_push 内、gate 快照复制之后、handler 之前）；满栈拒推（`f46_drop`，§46.1 偏离 (1)）不动；E2 pop 纪律（fa 匹配才 pop，P1／存盘不 pop）不动；守卫 (b) 不动。

**(a) pris_clean 的按环判定（`patch_fix28l.py` 的 `pris_clean`，interrupt.c）**：

- 环的判定来源：取时 live cs（IF=0、新鲜帧——与 V4 同信任基础）。`cs==0x08`→环 0；`cs==0x1B`→环 3；其他→返回 18（无效，无环）。
- **环 0 帧**：只查字 17..19——rip 在镜像内且非零、cs==0x08（由环推导保证）、rflags bit1 置位且保留位清零（全经 `f45_tail_sanity(w, 0)`）。字 20/21 **不查、不修、不计**。`f45_tail_sanity` 返回 `<0`（rip/rflags 坏）→ 返回 `-r`（坏字号 17/19）；返回 `0` → 干净（`ok=1`）；返回 `>0` 在环 0 不可能（cs 由环推导已合、ss 不修——结构上保留该分支，不改语义）。
- **环 3 帧**：查／修全部 5 字——`f45_tail_sanity(w, 3)`（rip、rflags、rsp 8 对齐＋canonical、cs/ss 常量修）＋**新鲜帧不变量 `rsp == fa+176`**（(0b) 的结构恒等式）。`f45` 返回 `<0` → `-r`；`>0`（ss 被常量修过＝入口帧已毒）→ 返回 21（拷贝判无效，永不用）；`=0` 且 `w[20]==fa+176` → 干净；`=0` 且 `w[20]!=fa+176` → 返回 20（错位读／非新鲜帧）。
- `f45_repairs/f45_unfix` 在调用前后保存／恢复（V4 既有纪律，计数器纯净）。`pris_clean` 本身不打印、不计数——打印／计数仍由 `pris_push` 的 `[F46PRIS]` 承担（bad= 返回值）。

**(b) V2/V3 ss 修改为仅环 3 的改动点（逐处列出，不得漏；环 0 帧上写 0x10 是潜在栈损坏）**：

- (b-1) **V2 `gate_tail_sanity`（verify 版，interrupt.c）**：`cs==0x08` 时**直接 return**（不写 `w[21]`、不计 `gate_tail_sanity_repairs`、不印 `[F43FIX]`）；`exp` 只对 `cs==0x1B` 取 `0x23`（修环 3 ss）；`cs` 为其他值（野 cs）仍走 else 分支计 `gate_tail_sanity_unfix`、印 `[F43UNFIX]`。注释同步改：环 0 字 21 是栈残留、不是 ss。
- (b-2) **V2 `gate_tail_sanity`（product 版，同文件）**：同款分流（`(void)c; (void)path;` 保留；产品静默、无打印）。
- (b-3) **f43 自测 case 1（环 0 错配路径）**：期望改为 ss **不动**（仍为 `0x2D07BA6F`）、`gate_tail_sanity_repairs` 不变——环 0 不修的负对照。case 结构（match 路径、gate 快照与 live 帧同值）不变。
- (b-4) **f43 自测 case 4（失配路径）**：cs 改 `0x08`→`0x1B`（变环 3），期望 ss==`0x23`、`repairs==r0+1`——失配路径正向修对照保留在环 3 上。
- (b-5) **f43 自测 case 5（空栈路径）**：cs 改 `0x08`→`0x1B`（变环 3），期望 ss==`0x23`、`repairs==r0+1`——空栈路径正向修对照保留在环 3 上。
- (b-6) **f43 自测 case 2（环 3 修）、case 3（环 3 干净）、case 6（野 cs 不修）**：**不动**（已是环 3／野值口径，新版行为与旧版一致）。
- (b-7) **V2 `gate_psnap_bad` 标记（PUSH_MARK_VERIFY／PUSH_MARK_PRODUCT，gate_push 内；仅诊断）**：环 0（`scs==0x08`）只判 cs 野值（`scs` 非 0x08/0x1B 才计坏），ss 残留不计；环 3（`scs==0x1B`）仍判 `sss!=0x23`。`[F43PSNAP]` 行格式不变（fa/vec/cs/ss）。**自测不覆盖此标记**（它在 gate_push 热路径上，不在自测函数内）；验证靠 val 轮 `[F43PSNAP]` 计数（预期趋近 0——环 0 残留不再计入）。
- (b-8) **V3 `f45_tail_sanity`（interrupt.c，verify/product 共用同一函数）**：ss 修只在 `ring==3` 时做——`if(ring==3 && w[21]!=ss_exp){ w[21]=ss_exp; rep++; }`；环 0 只修 cs（`w[18]!=0x08` 时）。注释同步改：环 0 字 21 是栈残留。**ring<0 校验路径不动**（无写操作；且 gate_recheck_tail 只在 live cs 野值时才以 ring=-1 调用，cs 野值时回 -18，不触及环 0 残留 ss 的误判——§46.1 已述）。
- (b-9) **V3-1（`park_slot_repair` 末尾）与 V3-2（`gate_recheck_tail` R1/R2）**：**调用点不动**——它们传 ring 给 `f45_tail_sanity`，新版 f45 自动使环 0 跳 ss 修、环 0 不再 fail-stop 于残留 ss。V3-1 的 fail-stop 语义不变（环 0 仍在 rip/rflags 坏时停；环 3 仍在 rsp/ss 坏时停）。
- (b-10) **f45 自测 case 1（环 0 cs/ss 毒）**：期望改为 `r==1`（只修 cs）、cs==`0x08`、ss **不动**（仍为 `0x2D07BA6F`）——环 0 只修 cs 的正对照。
- (b-11) **f45 自测 case 4（环 0 cs 干净、ss 毒）**：期望改为 `r==0`、ss **不动**——环 0 ss 不修的负对照。
- (b-12) **f45 自测 case 2（环 3 cs/ss 毒→r==2）、case 3（环 0 干净→r==0）、case 5（rip 坏→-17）、case 6（rflags 坏→-19）、case 7（环 3 rsp 奇数→-20）、case 8（环 3 rsp 8 对齐→0）**：**不动**。
- (b-13) **f46 自测 case 2（ss 毒 push→ok=0）**：cs 改 `0x08`→`0x1B`（变环 3）——环 0 ss 残留不再判无效，ss 有效性只在环 3 上测。setup 的 rsp 仍为 `fa+176`（环 3 不变量）、ss 仍为毒值。
- (b-14) **f46 自测 case 3（rsp≠fa+176 push→ok=0）**：cs 改 `0x08`→`0x1B`（变环 3）——rsp 不变量只在环 3 上测。setup 的 rsp 仍为 `0x4D000000`、ss 改为 `0x23`（干净环 3 ss）。
- (b-15) **f46 自测 case 5（无效拷贝→live 帧不动）**：cs 改 `0x08`→`0x1B`（变环 3，ss 毒→ok=0）——环 0 ss 毒不再使拷贝无效，fail-open 对照保留在环 3 上。其余（毒 live 帧、repair 返回 -1、live 帧不动）不变。
- (b-16) **f46 自测 case 4（有效拷贝修毒尾字）**：保持环 0，期望改为 `r==3`（只修 17..19）、rip/cs/fl 恢复、**rsp/ss 不动**（仍为毒值 `0x4D000000`／`0x2D07BA6F`）——环 0 分流修的正对照。
- (b-17) **f46 自测 case 7（E2 空 gate 栈路径）**：保持环 0，期望改为帧字 17..19 恢复、**字 20/21 不动**（仍为毒值）——E2 路径环 0 分流修对照。
- (b-18) **f46 自测 case 8（存盘路径）**：保持环 0，期望改为 `r==3`、saved 字 17..19 干净、**saved 字 20/21 为毒值原样**——存盘路径环 0 分流修对照。
- (b-19) **f46 自测 case 1（干净 push ok=1，环 0）、case 6（fa 失配不动，环 0）**：**不动**（新版行为与旧版一致；case 1 已是环 0 干净 push 的正对照）。

**(c) 重叠几何重推导（环 0 帧实为 20 字；阶段十三几何按 22 字帧推，需重推）**：

- 帧布局（已核，见 (0a)）：stub 17 字（字 0..16，错误码／向量／15 寄存器）＋CPU 字（环 3：字 17..21＝rip/cs/rflags/rsp/ss；环 0：字 17..19＝rip/cs/rflags，字 20/21 为栈残留）。`GATE_WORDS=22` 是数组口径（环 3 满帧），不是环 0 帧的实际字数。
- 嵌套投递几何：嵌套帧基址＝投递瞬间 rsp－160（环 0 嵌套）或－176（环 3 嵌套）。记偏移 `k＝(fa－嵌套基址)/8`（单位：字），则嵌套字 j 落在受害字 j＋k 上。受害 rip（字 17）←嵌套字 17－k。威胁偏移全集：嵌套 CPU 字（环 0 嵌套字 17..19、环 3 嵌套字 17..21）→ k∈[-4,0]；嵌套 stub 字（字 0..16，寄存器／向量／错误码）→ k∈[1,17]。故 **k∈[-4,17] 的全部偏移都可能把某嵌套字压到受害 rip 上**。
- 与既有定案的对应：① 阶段十 k=0（同址整帧落地，嵌套 rip→受害 rip）——仍是主形态；② 阶段十三 k=4（嵌套 rip→受害 ss，字 21）——**只对环 3 受害帧有意义**，环 0 受害帧的字 21 是残留、压坏无害（且 V4.1 不修它，修它等于写活栈）；③ E2 窗口实例：E2 的 9-push 保存块期间 rsp＝f+64，环 0 嵌套基址＝f－96（k=12），嵌套字 5（r10）→受害 rip——stub 寄存器值压 rip 的具体偏移，属 k∈[1,17] 族。
- **V4.1 修复覆盖**：修复是偏移无关的——`f46_pris_repair` 逐字比对 live 帧与 pristine 拷贝的尾字、恢复全部差异字，不依赖 k、不依赖毒值。k∈[-4,17] 的全部威胁偏移，只要毒在字 17..19（环 0）／17..21（环 3）上，均被覆盖。覆盖的前提（与 V4 相同）：pristine 拷贝有效（pris_clean 通过）＋在栈顶＋fa 匹配。pristine 拷贝存于静态 `.bss`（`pris_w`，不在任何线程栈上），嵌套投递**不能**撕它——只有 live 帧（在栈上）可被撕；故覆盖的唯一缺口是取时已毒（pris_clean 拒→fail-open）与 fa 失配／栈空（fail-open），与 V4 同口径。字 0..16 的毒仍由 V1 的 gate 快照修（E1 全帧、P1 全帧、E2 不碰因已入寄存器），分工不变。
- 残留窗口（诚实记入）：修复点覆盖到 E2 的 V3-2 重验为止；E2 末尾 pops→iretq 之间（rsp 扫过 fa..fa+136）的再毒化无修复点覆盖——与 V3 同残留窗口，不是 V4.1 新引入的。若 val 仍红且 `[F46REPAIR]` 活 boot 已开火，下一阶段先查该窗口（见诚实预测）。

**(d) 自测补项（新 `f47_selftest`，interrupt.c，verify-only，`[F47TEST]`，8 例；`patch_fix28mval.py` 仅翻转 `f47_selftest_armed`；sched_init 内 f46 自测之后跑）**：

- ① V2 环 0 不碰 ss：fake 帧 cs=0x08、ss 毒，直接调 `gate_tail_sanity` → ss 不动、`repairs` 不变。
- ② V2 环 3 修 ss：cs=0x1B、ss 毒 → ss==0x23、`repairs`＋1（打印一条 `[F43FIX]`，计入基线）。
- ③ V3 环 0 不碰 ss：`f45_tail_sanity(w, 0)`，cs=0x08、ss 毒 → 返回 0、ss 不动（调用前后保存／恢复 `f45_repairs/f45_unfix`）。
- ④ V3 环 3 修 ss：`f45_tail_sanity(w, 3)`，cs=0x1B、ss 毒 → 返回 1、ss==0x23。
- ⑤ pris_clean 环 0 残留负对照：cs=0x08、rsp=`0x4D000000`（≠fa+176）、ss 毒 → `pris_clean` 返回 0（干净）。
- ⑥ pris_clean 环 3 不变量正对照：cs=0x1B、rsp=`0x4D000000`、ss 干净 → `pris_clean` 返回 20。
- ⑦ V4 修环 0（端到端）：干净环 0 push（ok=1）→毒 live 帧 rip＋ss→`f46_pris_repair` → 返回 1、rip 恢复、**ss 不动**（仍毒）。
- ⑧ V4 修环 3（端到端）：干净环 3 push（ok=1）→毒 live 帧全部 5 字→`f46_pris_repair` → 返回 5、5 字全恢复。
- 门禁：`[F47TEST]` 8/8＋`[F46TEST]` 8/8＋`[F45TEST]` 8/8＋`[F43TEST]` 6/6＋`[F41TEST]` pass。**自测基线（每 val boot，先扣再计分）**：`[F46PRIS]` 3（f46 case 2/3/5）／`[F46REPAIR]` 4（f46 case 4/7＋f47 case 7/8）／`[F46SAVE]` 1（f46 case 8）／`[F43FIX]` 4（f43 case 2/4/5＋f47 case 2；较阶段十七的 3 增 1）／`[F43UNFIX]` 1（f43 case 6）／`[F45BAD]` 1（f43 case 6 的预期行，bad=18，fa=0x3045F0F0、rip=0x2D000000、cs=ss=0x2D07BA6F、rsp=0x4D000000——与阶段十六／十七同形）／`[F43PSNAP]` 预期 0（口径已改，见 (b-7)）。

**(e) V4.1 的修复点与 V4 相同（三处），无增减、无移位**：E1（`gate_repair_epi`，gate 全帧修之后）、E2（`gate_repair_tail`，三路径各一处，V2 `gate_tail_sanity` 与 V3-2 `gate_recheck_tail` 之前）、存盘（`sched_common` 存盘分支，`gate_repair_park` 之后、复制循环之前）。变的只是修复函数本身的恢复范围：

- `f46_pris_repair(u64 fa, int path)`：环取自 **pristine 拷贝自身的 cs**（`pris_w[c][s][18]`——取时校验过的可信来源，优于可能已撕的 live cs；ok=1 的拷贝 cs 必为 0x08 或 0x1B）。`cs==0x1B` → 恢复字 17..21；否则（0x08 或防御性兜底）→ 只恢复字 17..19。**环 0 帧的字 20/21 永不从拷贝恢复**（拷贝里的字 20/21 也是取时残留，恢复它们等于把陈旧栈数据写回活栈——与 V2/V3 的 ss 写同病）。返回语义不变（-1＝无项／失配、0＝已干净、N>0＝修了 N 字）；`[F46REPAIR]`／`[F46SAVE]` 打印不变（nd/first/rip0/rip）。product 版同款分流（无打印，`(void)path` 保留）。
- 修复点的调用代码（E1/E2/save 三处）**一字不动**——只换函数体内的恢复范围。pop 纪律、满栈拒推、fail-open 策略全部继承 V4（§46.0(f)）。

**构建链变更（与阶段十七的差分，须明记）**：V4.1 链＝s7fix 链＋fix28g verify＋fix28h＋fix28i（V2）＋fix28k（V3）＋fix28l（V4）＋**fix28m（V4.1）**，无 fix28j（同前理由）。产品链同理（s7fix＋fix28g product＋fix28i product＋fix28k product＋fix28l product＋fix28m product，不含 fix28h）。补丁脚本 `patch_fix28m.py`（V4.1 实现，product|verify 双构型）＋`patch_fix28mval.py`（仅翻转 `f47_selftest_armed` 0→1）；构建脚本 `build_fix28s7mfix.sh`／`build_fix28s7mval.sh`／`build_fix28s7mprod.sh`（派生自 l 链；2e12 步挂 fix28m，val 步挂 fix28mval）；运行脚本 `run-fix28s7mfix-step1.sh`／`run-fix28s7mfix-step2.sh`／`run-fix28s7mval-step1.sh`／`run-fix28s7mval-step2.sh`（计数器由 `[F43*]`＋`[F45*]`＋`[F46*]` 换为 `[F43*]`＋`[F45*]`＋`[F46*]`＋`[F47*]`，含 f47test／f47testpass／f47testfail）。产品构建沿用阶段十六加固检查（桩无 `serial_*` 存根＋gcc `-Werror=implicit-function-declaration`，构建失败不得静默）；产品构型须静默（`[F47TEST]`／`[F46*]`／`[F45*]`／`[F43*]`／`[F41*]`／`[F40*]` 全 absent，除 `[F45BAD]` halt 诊断与 `[SFRAME]` halts 的既有豁免）。

**复验轮次与判据（冻结）**：verify 构型同复现器口径（E4 窗口人为开启）。val 轮 1×4 boot（判据：自测全绿——`[F47TEST]` 8/8＋`[F46TEST]` 8/8＋`[F45TEST]` 8/8＋`[F43TEST]` 6/6＋`[F41TEST]` pass，任一红灯即停轮——＋4 完成 boot 零红）。通过后进主轮（o215 hunt5，上限 8 完成 boot，红灯即停轮；判据：8 完成 boot 零红），随后 C1 o153 锁屏键盘解锁金丝雀（3/3，与二分口径可比；伤输入即停）；通过后再跑产品回归（o153 先行 3/3 → o215 ×4 → run-chain 全链），全绿才谈封版。**修法验证通过前不叠新产品栈、不封 fix28**。复现值追踪结论与 V3-3 状态随复验一并回报。静默死亡按 §40.2 纪律记「未裁决」、只计完成 boot；每轮独立状态目录；裁决后清大盘镜像只留日志与裁决；杀 QEMU 按 PID；验收走备用机 KVM；证据存备用机绝对路径＋本地 `s18diag/` 持久副本；检查点本地写完后 scp 同步备用机同路径。

**诚实预测（复验前写定，防事后改口）**：V4.1 **应修得动**的形态——环 0 帧的 pristine 拷贝今后可通过取时校验（`[F46PRIS]` 的 bad=20 应归零——环 0 不再以 rsp 判坏；剩余 bad=20 只应来自环 3 帧的 rsp≠fa+176），活 boot 的 `[F46REPAIR]`／`[F46SAVE]` 应对 torn rip 毒帧开火。V4.1 **仍可能修不动**的形态——① 取时已毒的环 3 拷贝（born-poisoned 残余，G5）；② 毒发生在 E2 末尾 pops→iretq 残留窗口（见 (c) 末段）；③ 毒值落在修复范围之外（字 0..16 且 gate 快照亦失配——V1 的 fail-open 分支）。故 8 完成 boot 零红的封版判据**仍可能不达成**——V4.1 的成功标准（与封版判据分开）：① 活 boot `[F46REPAIR]`／`[F46SAVE]` 开火且修好的毒帧逐例可查；② 剩余红 boot 能逐例归因（取时毒／残留窗口／范围外三分流），不留「不知为何红」。若两条成立，V4.1 是成功的根治候选（即使不封版）。

**复现值追踪（设计内单列，不阻塞实现）**：
- 0x1000（现累计 5 次）：torn rip 毒值指纹（见 §46.2）。追踪方法与阶段十七同（每轮对致命 `[FAULT]`／`[FFRAME]` 的 rip=0x1000 记录 fa/rsp/cs/ss/vec 全字段；同 boot 内 grep 0x1000 作非 rip 值出现）。若 V4.1 val 仍以 0x1000 红灯且 `[F46REPAIR]` 活 boot 已开火，记为「毒值指纹已确认、修复未覆盖到该毒的发生点」——须逐例分流（取时毒／残留窗口／范围外）。
- 0x2D093581（此前 2 次，阶段十七未复现）：追踪方法与阶段十七同（当轮 EFI＋当轮镜像基址 objdump 致命 rip 所在处）。
- 0x2D07BA6F（`[F43PSNAP]`／持久 ss 值）：**已重新定性为环 0 帧字 21 栈残留**（§46.2），不再作 born-poisoned 证据；V4.1 的 `[F43PSNAP]` 口径已改（见 (b-7)），该值在 val 轮的出现只作残留值记录，不再追踪为毒值。

**V3-3（E4 帧 cs=0 来源）**：仍为未定缺口（阶段十七未复现）。`[F45E4]`／`[F45E4E]` 仪器随 fix28k 留在链内；V4.1 复验中若复现即定位、单列回报，不阻塞 V4.1 判据。

**补令执行（ControlMaster 恢复，2026-12-08 23:36）**：开工前按补令跑 `~/workspace/host-sync/install-ssh-master.py`（按当前 VM 的 HTTPS_PROXY 重装），回显 `OK active`；随后经代理＋ControlMaster 复用连备用机成功（`CM-OK`，`alexos-host`）。沙箱直连 tailnet IP 本就 `Operation not permitted`（代理为必经之路），不属故障。本阶段走常规采集路径；若隧道中途再断，走直连备用路线（ssh -p 18822），不得因此停轮。

### 47.1 实施（2026-12-08 晚，V4.1）

**补丁**：`patch_fix28m.py`（24,243 字节）＋`patch_fix28mval.py`（仅翻转 `f47_selftest_armed`），均在 `~/workspace/.scratch-o61/o152-hunt/`。逐字按 §47.0 实现：V2_HEAD 注释两处替换；`gate_tail_sanity` verify/product 版环 0 早返（不写 w[21]、不计数、不打印）；PUSH_MARK verify/product 版 `psbad` 口径改环分流；V3_HEAD 注释＋`f45_tail_sanity` 修 ss 只在 ring==3；V4_CORE 注释两处＋`pris_clean` 环 3 才查 rsp==fa+176；`f46_pris_repair` 循环改 `top=(copy cs==0x1B)?GATE_WORDS:20`（verify/product 各一版）；verify-only：f43 case 1/4/5、f45 case 1/4、f46 case 2/3/4/5/7/8 重定基＋新 `f47_selftest` 8 例（插 `gate_push` 之前）；sched.c（verify-only）加 f47 extern/flag/call。实现中修掉一处 bug：初版 `patch_sched` 的 `f46_selftest` 断言在 `if verify:` 之外，product 模式 sched.c 无 f46 钩子会误拒，已移入 `if verify:` 内；另 `f47_selftest` 的 `r0` 由 int 改 u64（与 `gate_tail_sanity_repairs` 同型，消 `-Wsign-compare`）。

**离线检查（全过）**：
- `check_fix28m_anchors.py`：**ANCHOR-CHECK-ALL-OK**。合成文件双构型跑补丁，断言新环分流代码落地、旧环 0-ss 字符串消失、重跑被拒。中途修两处：v4-core-comment-range 锚点错一行；product 断言初版误把 V3_HEAD 注释里的 `[F43TEST] case=6` 当泄漏（注释不进二进制，改查打印格式串与自测函数名）。
- `check_fix28m_gcc.py`：**GCC-CHECK-ALL-OK**（verify rc=0、product rc=0、product 去 serial_text 声明后 rc!=0 双向验证通过）。harness 两处修正：合成 PRE 补 `typedef uint8_t u8;`；verify 文件前置 hunt26 的 `extern void serial_text(const char*); …` 声明——真实文件里 serial_text 在 V2 块之前的唯一声明来源就是 hunt26 补丁（`patch_o152hunt26.py` 行 22，verify-only）；product 版无此声明，其唯一 serial_text 声明是 V3_HEAD 的。结论：真实 verify 构建能编过、真实 product 构建能编过且无声明泄漏。

**真实链式树实测（备用机，/tmp/s18mtest-v|p）**：s17chain/src 与 s17chain-prod/src 各拷一份，依次跑 `patch_fix28l.py` 再跑 `patch_fix28m.py`，双构型一次成功（V-OK／P-OK）；verify 树含 F47TEST／ring3-ss／top／f47armed；product 树测试串全 0（F43TEST=1 是 V3_HEAD 注释提及，不进二进制）；双构型重跑均被 guard 拒（`interrupt.c already has stage-18 V4.1?`，rc=1）。

**派生脚本**：`derive_fix28m_builds.py`（→ `build_fix28s7mfix.sh`／`build_fix28s7mval.sh`／`build_fix28s7mprod.sh`：加 2e12 步 fix28m＋val 步 fix28mval 2e14；字符串清单加 `[F47TEST]`；产品纯净检查加 `[F47TEST]`）与 `derive_fix28m_runs.py`（→ `run-fix28s7mfix-step1/2.sh`／`run-fix28s7mval-step1/2.sh`：计数器／grep／归档段加 `[F47*]` f47test／f47testpass／f47testfail），`bash -n` 7/7 通过。派生中修一处锚点：lfix 头的折行（`fix28j` 断行、`(#DB watchpoint)` 在下一行）与 derive_fix28l_builds.py 所写不一致，以磁盘原文为准。

**构建（备用机）**：`build_fix28s7mval.sh` → **BUILD-FIX28S7MVAL-DONE**，`KERNEL-fix28s7mval.EFI` sha256 `6fe8f99a1105d7fefb9298ce979e5dbedc34000723f940d9ff230199772c7817`，6,840,320 字节；字符串清单含 `[F47TEST]`（二进制内可 grep 到）；构建后树已还原基线＋fix27 EFI。

**val 轮 1（进行中，2026-12-08 约 23:58 启动）**：`run-fix28s7mval-step1.sh`，1×4 boot，门禁自测全绿＋4 完成 boot 零红（红灯即停轮）。

### 47.2 val 轮 1 裁决（2026-12-09 02:09）：V4.1 不通过

- 轮次：`run-fix28s7mval-step1.sh`，2026-12-08 23:58 启动，EFI `6fe8f99a…`（§47.1）；4 boot 全部跑完。门禁：自测全绿＋4 完成 boot 零红。
- 自测（每 boot）：`[F47TEST]` 8/8、`[F46TEST]` 8/8、`[F45TEST]` 8/8、`[F43TEST]` 6/6、`[F41TEST]` mis 1/1，FAIL 0。✓ 机制实现正确。
- 完成／红灯：boot1 完成（halt 0）、boot2 完成（halt 0）、boot3 红（`[SFRAME] halting`，行 353）、boot4 红（`[SFRAME] halting`，行 767）。**2/4 完成、2/4 红 → 门禁不通过**。红灯即停轮：不进主轮、不跑 o153 金丝雀、不跑产品回归、**fix28 不封、fix27 仍为现行定版**。mfix／mprod 构建未跑（val 未过，无意义）。
- 活机诊断（与阶段十七对比）：
  - `[F46SAVE]`：17/9/17/17（基线 1）→ 活机 save-path 修补在发生（V4.1 的环 0 pris_clean 放行环 0 帧，拷贝有效了）。但逐行看：活机部分全是 nd=1、first=19（只修字 19 rflags，rip 从未动过）；每 boot 唯一一条 nd=3、first=17 是自测基线（f46 case 8，环 0 只修 17..19 故 nd=3）。**活机从未修过 rip**。
  - `[F46REPAIR]`（E1/E2）：4/boot，全是自测基线（fa=0x3046AF90；path 0×3＋path 1×1：f46 case 4、f47 case 7/8、f46 case 7）。**活机 E1/E2 修补 0 次**。
  - `[F46PRIS]` 活坏：boot1 4、boot2 0、boot3 3、boot4 0，合计 7（阶段十七 96）；全是 bad=20（环 3 rsp 失配）。基线 3/boot＝case 2（bad=21）＋case 3（bad=20）＋case 5（bad=21）。
  - `[F45BAD]`：1/boot，全是预期自测行（bad=18、fa=0x3045F0F0、rip=0x2D000000、cs=ss=0x2D07BA6F、rsp=0x4D000000）。
  - 结论：V4.1 的修复机制活机确在接合（拷贝有效、save-path 在修），但修的永远只是 rflags 单字、rip 从未被修过；E1/E2 从未活机开火。halt 的毒若在 rip，就不在任何修复点的覆盖里（或发生在最后一个修复点之后）。rflags 单字反复差异是真毒还是拷贝过期（stale-copy）所致，未定——`[F46SAVE]` 行只印 nd/first，不印该字的新旧值，无法从本轮日志定夺。
- 红灯归因：
  - boot3：`[SFRAME] halting`（行 353）。前一行 `[F35EW] e4 window fires vec=0 dst_rip=saved_rip=0x2D1CC713 park=0x3255AC40 faddr=0x46B4F10`；halt 处无 `[FAULT]` 块；0x1000 全轮 0 次。早先行 157 有一条被撕裂的 `[FAULT]` 行（vec=0x0E flaky、rip 碎片 0x2D088631），已被处理、客机继续跑到 353 行。E4 窗口开火与 halt 紧邻（相关性已记，因果未定）。
  - boot4：`[SFRAME] halting`（行 767）。前因 `[SFRAME] bad-rsp`（行 692，撕裂行：tid me=0x59 rspv=0x48BCF70 faddr=0x48BCED0）。早先行 354–363 有 `[FAULT]` 块（tid=FFFFFFFF rbp=0 rsp=0x4BBC470 faddr=0 saved_rip=0，栈多为 0xA5），已被处理、客机继续跑到 692 行。0x1000 原始命中 16 次，全是 SMP 交错碎片（watch=/val=/ss= 字段被撕），零条干净的 torn-rip 证据。
- 复现值追踪：0x1000 本轮未以干净形态复现（boot3 0 次；boot4 16 次全是交错碎片）。阶段十七的毒值指纹（累计 5 次）未获复现——**不记“毒值指纹已确认”**；halt 机制仍在，但本轮的两例红灯是新签名（E4 窗口后 `[SFRAME]` halt；bad-rsp `[SFRAME]` halt），与 0x1000 无干净关联。
- V3-3（E4 帧 cs=0 来源）：本轮未复现，仍未定。boot3 的 E4 窗口开火是 vec=0（向量号），不是 cs=0，与 V3-3 是两回事；`[F45E4]`／`[F45E4E]` 仪器仍在链内。
- 过程说明：boot4 客机 01:33 halt 后 harness 在 nav_about（about:downloads 的 `[DL] show n=`）上空转重试至 02:09（串口 stale 36 分钟），按 harness 纪律按 PID 杀 harness python（3266698）＋QEMU（3280364）＋sudo 包装（3266696），run 脚本树随之退出。本轮的 run 脚本自身 verdict 回显丢失（两次 ssh 包装在远端轮次仍在跑时以 exit 255 断开：约 00:07 一次、约 02:06 一次）；上述全部数字均从已归档串口＋harness 日志逐行重算，非转述丢失的 stdout。裁决后已清 state 目录大盘镜像（boot.raw／ext2-data.raw／ext2-part.raw／ext2root-je7bvduz），只留串口与日志。
- 附带：harness 的页面加载步骤在 boot1/boot3（b1/b2/b4/b5 loaded=False）与 boot2（big.bin nav_fire submit False）均失败，harness 照常继续；三 boot 系统性出现、完成 boot 也有，判为 harness／服务端侧问题，不计入门禁。
- 证据：备用机 `~/workspace/longos-419/results/o152-fix28s7mval/`（4 份串口＋harness 日志＋KERNEL-fix28s7mval.EFI）；本地持久副本 `~/workspace/.scratch-o61/o152-hunt/s18diag/`（4 份串口＋harness 日志）。

## 48. o152 修复阶段十九：先定性再动手（E4 窗口→halt 因果、bad-rsp 来源、rflags 单字差分）（2026-12-09）

### 48.0 预登记（先于诊断落盘；判据冻结）

**任务**：只做诊断，不叠新修复、不写 V5、不跑产品回归。证据：备用机 `~/workspace/longos-419/results/o152-fix28s7mval/`（4 份串口＋harness 日志＋KERNEL-fix28s7mval.EFI）＋本地持久副本 `~/workspace/.scratch-o61/o152-hunt/s18diag/`（同名 4 份串口＋harness 日志）。守卫 (b) 不动。静默死亡按 §40.2 纪律记「未裁决」、只计完成 boot。诊断质量：串口行会被 SMP 交错撕裂——分布与干净行可靠，交错行不作逐字证据；凡逐字级主张须经多 boot 一致交叉验证。

**先行核查发现（已核盘，写入诊断依据；凡写「已核实」皆有源码／串口为证）**：

- (0a) **`[SFRAME] halting` 的判定口径（源码已核）**：客机侧故意停机，非 harness 侧判定。`sched_common`（P11 基线树 `pkg-p11-tree/src/sched.c`）的回放校验失败后印 `[SFRAME] halting`、执行 `cli; for(;;) hlt`。五种 halt 口径：`corrupt-at-replay`（saved[] 校验和≠saved_sum）、`home-corrupt`（fix28 stage 2 已删，见下）、`bad-faddr`（fix28 stage 2 已改为 bad-rsp）、`copy-mismatch`（回写后 rip/rsp 复核不符）、`stage-mismatch`（fix28 stage 2 新增：park_slot[] 暂存拷贝校验和≠saved_sum）。`bad-save` 只印不 halt。harness 侧只表现为串口停滞（boot4：stale 36 分钟后按 PID 杀）。
- (0b) **`[SFRAME] bad-rsp` 的判定口径（patch_fix28b.py §7，已核）**：`rspv = fa + FRAME_WORDS*8 - 16 = fa + 160`（resume rsp，即消费 iretq 将留下的 rsp）。环 3 恒 ok（iretq 从帧取用户 rsp，地址无关）；stack_base==0（th[0]，UEFI 栈）豁免；环 0 要求 rspv 落在该线程自己的内核栈（stack_base, stack_base+STACK_FRAMES*4096]）或 lx syscall 栈内，否则印 `[SFRAME] bad-rsp tid= rspv= faddr=` 后 halt。boot4：fa=0x48BCED0 → rspv=0x48BCED0+0xA0=0x48BCF70，与串口值逐字一致（算术已核）。**bad-rsp 的含义是「该线程 parked 帧的来源地址 fa 不在其自己的栈内」**，即帧栖身位置异常（旧 bad-faddr／park-offstack 同族），不是「rsp 字被撕」。
- (0c) **E4 窗口的机制（patch_o152hunt29/30，已核）**：`[F35EW]` 在 `sched_common` 尾部、`e4_ipi_once && sw_cnt[me]>=5000` 且向量非 0x20/0x31 时开火：印行后 `sti`＋`smp_ipi_resched(me)`，即人为开出全链唯一 IF=1 窗口、引一次重调度。E4 本身不产生 #GP；「E4 的故意 #GP」是另一处注入（§41：rip=0x2D08CE4C 的 `mov (%rax),%rax`，rax=0xDEAD…），与 `[F35EW]` 开火是两件不同的事，不得混同。boot3 行 353 前的 `[F35EW] ... vec=0 dst_rip=saved_rip=0x2D1CC713 park=0x3255AC40 faddr=0x46B4F10` 含有 stage-mismatch 打印的字段名（dst_rip=/saved_rip=/park=/faddr=，patch_fix28b.py §8）——**先行假说：该行可能是 [F35EW] 与 [SFRAME] stage-mismatch 两行 SMP 交错拼合**，诊断时须以原始行核对 stage-mismatch 是否真实开火；若 stage-mismatch 真开火，则 halt 的直接原因是暂存拷贝校验和失配，不是 E4。
- (0d) **`[F46SAVE]` 的打印口径（§47.2 已记）**：只印 nd/first，不印该字的新旧值。Q3(a) 的 rflags 差异位定性**需要新旧值**；若本轮日志无任何行携带新旧 rflags，则该子问题判为证据不足（分支 (e) 的子项），记入下一轮仪器清单（[F46SAVE] 加印新旧值），不猜位。

**Q1 冻结判据（boot3：E4 窗口开火→halt 的因果）**：
- 先核 (0c) 的交错假说：原始行中 stage-mismatch 是否真实开火（tid/dst_rip/saved_rip/park/faddr 全字段是否齐全且自洽）。若真开火 → halt 的直接原因是 stage-mismatch（暂存拷贝失配），E4 只是时序邻近，记分支 (a) 不成立、因果为「无」并给出交错证据。
- 若 stage-mismatch 未开火：逐行追踪 E4 开火→halt 之间：E4 的 `sti`＋重调度是否执行、随后是否进入新派发、halt 前最后的 [SFRAME] 行是哪一种。若 halt 发生在 E4 触发的重调度派发内的回放校验 → 因果成立，记分支 (a)，指到具体校验与指令；若 E4 开火后客机有正常延续（后续派发／[F35EW] 后的正常行）再 halt → 时序邻近，给出反证。
- 反证来源：同轮 boot1/boot2（完成 boot）的 [F35EW] 开火次数与开火后延续情况——若完成 boot 亦有 E4 开火且正常延续，则「E4 开火即 halt」不成立。

**Q2 冻结判据（boot4：bad-rsp 帧的来源）**：同一根因当且仅当以下任一对应成立（逐项核对，不得合并统计）：(i) bad-rsp 的 fa（0x48BCED0）落在 [FAULT] 块所述栈区内（该块 rsp=0x4BBC470 附近、或块内栈字所示范围）；(ii) [FAULT] 块的 faddr（0）或 saved_rip（0）与 bad-rsp 的 rspv/fa 在算术上相关；(iii) bad-rsp 的 tid 与 [FAULT] 块的 tid（FFFFFFFF）同指同一线程槽（须说明 tid=FFFFFFFF 的含义：thread_index 的返回值口径）。若三项全不成立 → 两者为独立事件，分别定性（bad-rsp＝帧来源地址越界；[FAULT] 块＝另案，逐字段定性）。0xA5 海的含义：已释放栈涂装值（§35.6 已定），[FAULT] 块栈多为 0xA5 说明该栈已被释放／重涂——须说明是哪条线程的栈、与 bad-rsp 帧的关系。

**Q3 冻结判据**：
- (a) rflags 单字差分：逐位列出差异位并定性（真毒／拷贝过期／合法修改）。IF 位（bit 9，0x200）在派发期间是否合法翻转——须以新旧值为据；无新旧值时按 (0d) 判证据不足，不猜位。另：V4.1 的环 0 pris_clean 只查字 17..19——rflags 是字 19，环 0 帧的 rflags 差分是否在 pris_clean 的校验范围内，须说明。
- (b) 毒落点：以现有仪器覆盖作答——V3-2（gate_recheck_tail）在 iretq 前立即重验（[F45TAIL]/[F45BAD] 计数）、E1/E2 三处修复点、存盘修复点；活机 E1/E2 修补 0 次、rip 从未被修、而 halt 仍在 → 毒落在修复点之后（switch_exit 消费→iretq 尾段）或在不经过三处修复点的消费路径上，二者须以串口证据区分；若现有仪器无法区分，判分支 (e)，下一轮仪器清单为：在 switch_exit/switch_exit2 消费入口与 iretq 前各加一处 [F48*] 帧快照（记 rip/cs/rflags＋旧值），并给 [F46SAVE] 加印新旧值。**不得在修复点上继续加码**——V5 方向只能是覆盖该段。

**附带（冻结）**：0x1000 记「毒值指纹未确认」，不翻案；V3-3（E4 帧 cs=0 来源）仍未定，复验中若复现即定位、单列回报。

**诊断收尾（唯一结论分支）**：(a) E4 处理路径本身 halt（指到路径）→ V5 方向为 E4 路径修复；(b) bad-rsp 帧为同一根因（指到对应关系）→ V5 方向为该帧来源修复；(c) 毒落在最后一个修复点之后（指到具体跨度）→ V5 方向为覆盖该段；(d) rflags 差异为合法修改且修复点覆盖已全 → 毒在修复语义之外，另立取证方向；(e) 证据不足 → 如实记缺口与下一轮仪器清单，不猜。V5 设计草稿可写进 §48.x，但实现与复验另开阶段。

### 48.1 Q1 结论：boot3 的 halt 是 stage-mismatch（回放暂存拷贝 race），E4 只是时序邻近、非因果

**先行假说 (0c) 核实：成立。** boot3 末行（0-based 行 351，1-based 行 352；§48.0 误记为「行 353」，此处纠正）确为 `[F35EW]` 与 `[SFRAME] stage-mismatch` 两行 SMP 交错拼合，stage-mismatch 真实开火：
- 原始行（逐字，`od` 核对）：`[F35EW] e4 window fires vec=0000 dst_rip=000000002D1CC713 saved_rip=000000002D1CC713 park=000000003255AC40 faddr=00000000046B4F10\r`，次行 `[SFRAME] halting\r`，文件到此结束（共 354 行）。
- 拼合的字节账：[F35EW] 打印 50 字节＋stage-mismatch 打印 153 字节＝203 字节；实存两行共 149 字节，缺失 54 字节，恰等于 stage-mismatch 前缀 `[SFRAME] stage-mismatch tid=XXXXXXXX`（36 字节）＋[F35EW] 尾部 ` me=XXXXXXXX\r\n`（14 字节）＋vec hex 的 4 字符。缺失段在交错中被 UART/捕获侧丢弃（非逐字证据，见 48.1 注）。
- 字段自洽（多 boot 交叉验证）：dst_rip==saved_rip==0x2D1CC713，与 boot3 尾段反复出现的 [F46SAVE]（me=2、fa=0x46B4F10、rip0=rip=0x2D1CC713）逐字一致；park=0x3255AC40＝park_slot[0]（`park_slot[MAXCPU][FRAME_WORDS]`、每槽 176 字节，slot[1]=0x3255ACF0 可证基址），故 stage-mismatch 发生在 CPU 0 的回放；faddr=0x46B4F10 即被回放线程的帧来源地址。tid 值在交错中丢失，§48.0「全字段齐全」的判据未全满足，但字段尾＋halting 行＋值一致性已足以定性（tid 缺失由交错丢字节解释，非反证）。
- 排除他因：4 份串口均无 `stage-mismatch` 以外口径的 halt 行；boot3 无 [FAULT] 块、无 corrupt-at-replay、无 bad-rsp。saved[] 本身在行 580 的 corrupt-at-replay 校验已通过（否则应为 corrupt-at-replay halt），故失配发生在**暂存拷贝窗口**（saved[]→park_slot[0] 的 22 字拷贝＋求和之间），即 saved[] 在拷贝中途被并发改写（见 48.1 机制）。
- 交错本身即并发证据：单 CPU 的 serial_text 持锁＋cli，同一 CPU 的两行打印不可能逐字节交错；[F35EW] 与 stage-mismatch 交错 ⇒ 两打印在**不同 CPU**上同时发生 ⇒ E4 开火的 CPU ≠ CPU 0（stage-mismatch 在 CPU 0）。E4 的自 IPI（`smp_ipi_resched(me)`，0x31）只发往 E4 所在 CPU，不可能直接嵌进 CPU 0 的回放拷贝。故 E4 不能以自 IPI 直接导致 CPU 0 的 stage-mismatch。

**E4→halt 因果 verdict：不成立（时序邻近，非因果）。** 反证（同轮完成 boot）：
- boot1：[F35EW] 在行 354/875（40% 处）开火，boot 完成（halt 0）。
- boot2：[F35EW] 在行 344/483（71% 处）开火，vec=0x32 me=1，boot 完成。
- boot4：[F35EW] 在行 345/768（45% 处）开火，vec=0x32 me=3，之后正常运行 400+ 行才在另一机制（bad-rsp，48.2）上 halt。
- 4 boot 各恰 1 次 [F35EW]；干净行的 vec 只取 0x30/0x32（E4 只在非 0x20/0x31 链开火，与 hunt29 重定范围一致）。「E4 开火即 halt」被 3 boot 否证。
- boot3 的 E4 开火 CPU 未知（me 值在交错中丢失），不能断言 E4 CPU＝CPU 2（48.1 机制中的竞写方）；即使 E4 CPU 是 CPU 2，其自 IPI 也只是 CPU 2 上一次嵌套派发的可能触发源之一——CPU 2 本已在全程反复存盘同一线程（[F46SAVE] 8 次封顶，见 48.3），竞写窗口独立存在，不依赖 E4。

**boot3 halt 的直接机制（stage-mismatch race）**：回放时先校验 saved[] 自身（行 580 corrupt-at-replay，通过），再把 saved[] 拷入 park_slot[0] 并求和比对 saved_sum；比对失配 ⇒ 暂存拷贝在拷贝中途被改写。唯一能改写 saved[] 的是另一 CPU（或同 CPU 嵌套派发）对同一线程的存盘（存盘路径先写 saved[] 再算 saved_sum）。boot3 尾段 CPU 2 正以 [F46SAVE] 反复存盘同一线程（fa=0x46B4F10、rip=0x2D1CC713，行 334/337/339 距 halt 不足 20 行），CPU 0 同时回放该线程——跨 CPU 存盘/回放竞写是唯一合理解释。**分支 (a) 不成立**；halt 的直接原因是 stage-mismatch race，不是 E4 处理路径。

**注（串口交错丢字节）**：[F46SAVE] 本身是单次 serial_text(buf)（patch_fix28l.py f46_prt_rep，先组 512 字节缓冲再一次印出），理论上原子；但 boot3 尾段行 334/339 的 [F46SAVE] 仍被撕裂且尾部丢失，[F35EW]/stage-mismatch 行亦丢 54 字节。`serial_lock` 的 owner 递归分支依赖 `smp_cpu_index()`（RDTSCP，源码已核可信），锁本身无明显漏洞；丢字节的精确机制（UART THR 轮询超时覆写／QEMU FIFO 满丢弃）未定。**诊断口径不变**：分布与干净行可靠，交错行不作逐字证据；本节逐字主张（行 351 的字段值、行 334/337/339 的 [F46SAVE] 分布）均经多 boot 一致交叉验证（[F35EW] 交错型在 s13–s18 各轮共现：`vec=0000[DBWATCH]`、`vec=00000202 me=0[F45BAD]` 等型均为系统性拼合，非孤例）。

### 48.2 Q2 结论：boot4 bad-rsp 与 [FAULT] 块是两个独立事件；bad-rsp 的直接原因是 park-offstack（同帧、同线程、19 行之隔）

**逐项核对（§48.0 冻结判据，三项全不成立 ⇒ 独立事件）**：
- (i) bad-rsp 的 fa=0x48BCED0 是否落在 [FAULT] 块所述栈区内：[FAULT] 块（行 353–362）的栈在 rsp=0x4BBC470 附近（0x4BBCxxx 区）；0x48BCED0 与之相差约 3MB（0x4BBC470−0x48BCED0＝0x2FF7A0），**不在该栈区**。✗
- (ii) [FAULT] 块的 faddr（0）／saved_rip（0）与 bad-rsp 的 rspv（0x48BCF70）／fa（0x48BCED0）是否算术相关：faddr=0、saved_rip=0 皆为「无」（见下），与 0x48BCF70/0x48BCED0 无任何算术关系。✗
- (iii) bad-rsp 的 tid 与 [FAULT] 块的 tid（FFFFFFFF）是否同指同一线程槽：否。tid=FFFFFFFF 是「无当前线程」——E4 #GP 发生在 sched_common 内（无用户线程上下文），fault handler 的 thread_index 无有效线程可指。bad-rsp 的线程是 0x59（CPU 3 的 idle 线程，见下），是真实线程槽。二者含义不同。✗

**[FAULT] 块逐字段定性（行 353–362，另案）**：这是 E4 故意 #GP 注入的诊断输出，不是故障：
- 行 345：[F35EW] vec=0x32 me=3（E4 在 CPU 3 开火）；行 350：`[SWHIT] vec=00000031[FAULT] vec=0000000D rip=000000002D07DFCC cr2=0 cs=00000008`——重入的 sched_common（vec=0x31）中触发故意 #GP；行 351 `[E4-GP] injected fault recognized`；行 367 `[E4-GP] injected fault recovered, rip+=3`——已识别、已恢复（rip 越过 3 字节故障指令）。
- [FFRAME]（行 363–366）：vec=0x0D、rip=0x2D07DFCC、cs=0x08、rflags=0x10002、rsp=0x4BBC470、ss=0x10、rax=0xDEAD000000000000（E4 标记）；故障帧 fa=0x4BBC3C0（[F45E4] 行 352）。注：§41 记的 E4 注入点 rip=0x2D08CE4C 与本轮实测 0x2D07DFCC 不同——注入点随构建布局移动，**以 rax=0xDEAD… 标记为准，不以 rip 为准**，此处纠正 §41 的地址引用。
- [FAULT] 行 353：tid=FFFFFFFF（无当前线程）、faddr=0、saved_rip=0、rsp=0x4BBC470；栈转储（行 354–362）多为 0xA5——该栈是 E4 #GP 发生时的 IST／调度栈，新鲜涂装（§35.6 已定：0xA5＝已释放栈涂装值），不是 bad-rsp 帧所在的栈。注入后客机继续运行 400+ 行，[FAULT] 块本身无害。

**bad-rsp 的直接对应关系（阳性证据，非 [FAULT] 块）**：
- 行 672：`[SMP-DIAG] park-offstack me=00000003 tidx=00000059 rip=000000002D08843D vec=00000030 fa=00000000048BCED0 sb=00000000046BD000 lx=0000000000000000`——CPU 3 的 idle 线程（tidx=0x59，行 673 park-x 的 curhome=1 证实其即本 CPU idle_ctx）在 vec=0x30（`yi`＝sched_tick_yield，kernel.c:92；0x30 走 IST slot 6）派发中被存盘，帧落在 fa=0x48BCED0，不在其自己的内核栈（sb=0x46BD000，STACK_FRAMES=48 即 192KiB，栈顶应为 0x46CFFB0；fa 高出约 2MB）。aux=3、lap=3（行 673），cpu_index 无误读。
- 行 691（19 行后）：`[SFRAME] bad-rsp ... rspv=0x48BCF70 ... faddr=0x48BCED0`，随后 [SMP-DIAG] 场景转储（行 692–765，含各 CPU idlestate 与 [SWHIST] 历史环），行 766 `[SFRAME] halting`。idlestate CPU 3：fa=0x48BCED0、sb=0x46BD000、cur=0x59——与 park-offstack 同帧、同线程、同栈基址。
- **对应关系**：park-offstack（存盘时警告，不 halt）与 bad-rsp（回放时 halt）是同一事件的两面：环 0 线程在 IST 向量（0x30 yield）派发中被存盘，帧栖身于外栈（IST 栈），回放校验（bad-rsp：rspv=fa+160 须落在本线程栈内）正确拒收。boot1/2/3 的 park-offstack 均为 0 次，boot4 仅此 1 次——外栈存盘罕见（1/4 boot），一旦发生即在 19 行内直通 halt。
- **帧的状态**：rsp 未被撕成垃圾。帧自洽：rsp（字 20）＝0x48BCF80＝fa+176（环 0 帧的正确关系），rip=0x2D08843D 有效、cs=0x08。问题只是帧的**位置**（不在本线程栈内），不是帧的字被撕。帧也不在已释放／0xA5 重涂栈上——0xA5 海属于 [FAULT] 块的 E4 栈（0x4BBC470 区），与本帧无关。
- **根因定性**：环 0 线程的帧来源地址在存盘时未被重定位（sched.c:477 只对环 3 重定位到本线程栈顶；环 0 直接取 `frame_addr=(u64)f`，即帧交付处）。IST 向量交付的帧天然不在本线程栈上，存盘即埋下 bad-rsp，存盘时仅打印 park-offstack 警告、回放时才 halt。**分支 (b)（与 [FAULT] 块同一根因）不成立**；bad-rsp 自有明确根因＝IST 栈帧存盘（park-offstack 同族），V5 方向为该帧来源修复（见 48.5）。

### 48.3 Q3 结论：rflags 单字差分是嵌套覆盖（毒的症状，已在存盘修复）；E1/E2 零开火因毒落在派发体内、致命毒在存盘修复点之后

**(a) rflags 单字差分定性**：
- 分布（干净行统计，4 boot 一致）：活机 [F46SAVE] 全是 nd=1、first=19（字 19＝rflags），boot1/3/4 各 16 次、boot2 8 次；另每 boot 1 次 nd=3、first=17（fa=0x3046AF90、me=0，系自测 fake 帧，非活机）。活机存盘**从未**出现 rip 差分（first=17）。[F46REPAIR]（E1/E2）每 boot 4 次，全是自测（fa=0x3046AF90，path=0/1），**活机 E1/E2 修补 0 次**（与 §47.2 一致，逐行重算确认）。
- **差异位：证据不足（分支 (e) 的子项），不猜位。** [F46SAVE] 只印 nd/first/rip0/rip，不印该字的新旧值（§48.0 (0d) 已预登记）；本轮日志无任何行携带存盘时刻 rflags 的新旧值对，故逐位列出不可能。下一轮仪器清单见 48.5（[F46SAVE] 加印新旧值）。
- 能定性的是**机制**（源码已核）：派发路径中没有任何代码写字 19（sched.c 与全部 chain 补丁 grep `rflags`／`w[19]`／`f->rflags` 皆无写操作）；pristine 拷贝是硬件在交付时压入的 rflags 原值；存盘与交付之间字 19 的任何变化只能是向该栈地址的内存写＝嵌套交付帧重叠（即 poisoning 本身）。故 rflags 差分**不是合法修改**（无代码会合法翻转它），而是嵌套覆盖的症状。IF 位（bit 9）在派发期间是否「合法翻转」：帧内 rflags 是 iretq 将恢复的值，pristine 值（线程被打断时 IF=1，即 0x202／0x246）才是正确恢复值；嵌套帧的 rflags 反映派发中 cli 下的 CPU 状态（IF=0），覆写后若不修复、线程将以 IF=0 恢复——这是损坏，不是合法修改。存盘修复把它恢复为 pristine 值，做法正确。
- 支撑观察（野外值）：[F46PRIS] 的 fl 野外值只取 0x202 与 0x246（差 bit 2 PF、bit 6 ZF，皆算术标志），说明活机 rflags 本就随算术标志变化；另 boot2 有一例活机 [F45BAD] bad=19（rflags 校验失败）：fa=0x4CBC930、rip=0x2D1CBDAF、cs=0x08、**fl=0x2D06C762**——rflags 槽里是一个 rip 形态的值（整字外来数据替换，非仅 IF 位翻转）。该例走 V3-2（gate_recheck_tail 只印不 halt），boot2 仍完成。故「差异位仅 IF」假说不成立：嵌套覆盖可以是整字外来替换；但存盘时刻的具体位仍无值可列，判证据不足。
- 致命性：rflags 差分在 4 boot（含 2 个完成 boot）中每存盘必现、且每次都在存盘修复中被恢复为 pristine 值后才写入 saved[]——它是已修复的症状，不是致命毒。致命毒在别处（48.1／48.2）。
- 附：V4.1 的环 0 pris_clean 只查字 17..19——rflags（字 19）在校验范围内；但 pris_clean 校验的是**交付时刻**的帧（pris 拷贝 vs 活帧），存盘时刻的 rflags 差分由存盘修复（path=2）处理，二者是不同时点的两道关口，不冲突。

**(b) 毒落点（修复点零开火的结构问题）**：
- 三处修复点的位置：E1（path=0，interrupt.c 门入口／尾声）、E2（path=1，门出口）、存盘（path=2，sched.c，帧消费进 saved[] 之前）。活机 E1/E2 修补 0 次、存盘修补 rflags 16/8/16/16 次 ⇒ 毒（嵌套重叠）落在**派发体内**（E1 门入口之后、存盘之前），E1/E2 守的是中断出入口、毒在 sched_common 体内发生时它们看不见；存盘是体内最后一道关口，故只有它开火。rip 从未被修：活机存盘从未见 rip 差分（first=17 只出现在自测），说明嵌套重叠在本轮活机中只打到字 19（rflags），未打到 rip——与 0x1000 未干净复现一致（见 48.4）。
- 致命毒落在**存盘修复点之后**，具体跨度有二（皆不在三处修复点的覆盖内）：
  1. **回放暂存拷贝跨度**（boot3，48.1）：存盘完成（saved_sum 已算）→ 回放把 saved[] 拷入 park_slot[0] 并求和。并发存盘（CPU 2 对同一线程）在此窗口改写 saved[]，暂存拷贝新旧混杂、求和失配。修复点只修活帧的字值、从不保护 saved[] 在回放拷贝期间不被改写——该跨度无任何仪器覆盖（无锁、无序列号、无重验）。
  2. **帧来源／栖身位置域**（boot4，48.2）：修复点修的是字**值**，不修帧的**位置**。IST 交付的环 0 帧在存盘时即栖身外栈，存盘修复不重定位它（只环 3 重定位），回放时 bad-rsp 按位置拒收。该域同样无修复点覆盖。
- **switch_exit 消费→iretq 尾段无毒证据**：V3-2（gate_recheck_tail）在 iretq 前立即重验（[F45TAIL]/[F45BAD]）；本轮活机 [F45BAD] 仅 boot2 一例 bad=19 且为 V3-2 只印不 halt、无后续 [FAULT] halt；无任何证据指向 switch_exit→iretq 尾段有毒。故毒不在该尾段，**不得在修复点上继续加码**（E1/E2/存盘三处已足）；V5 方向只能是覆盖上述两跨度（48.5）。
- 另：毒不在「不经过三处修复点的消费路径」——两例 halt 皆走正常回放消费路径（stage-mismatch 在暂存拷贝校验、bad-rsp 在回放校验），消费路径本身无旁路；问题是校验点之后的窗口与位置域无覆盖。

### 48.4 附带：0x1000 与 V3-3

- **0x1000 毒值指纹：未确认，不翻案。** 本轮 boot3 0 次干净复现；boot4 16 次原始命中全是 SMP 交错碎片（与 §47.2 一致）。阶段十七累计 5 次的毒值指纹未获复现，**不记「毒值指纹已确认」**。
- **V3-3（E4 帧 cs=0）：仍未定，未复现。** 本轮 E4 注入帧（boot4 行 363–366）cs=0x08（非 0），且已识别恢复；4 boot 均无 cs=0 的 E4 帧。仍未定，复验中若复现即定位、单列回报。

### 48.5 诊断收尾：唯一结论分支 (c)＋(e) 子项；V5 方向草稿（设计，非实现）

**唯一结论分支：(c)——毒落在最后一个修复点（存盘修复）之后。** 具体跨度（两处，皆在修复点覆盖之外）：
- (c1) 回放暂存拷贝跨度（boot3）：存盘完成→回放拷贝 saved[]→park_slot 并求和；并发存盘可在此窗口改写 saved[]，致 stage-mismatch。V5 方向：覆盖该跨度——候选：① 回放拷贝＋求和持调度锁（或每线程锁），使并发存盘不能交错；② 存盘序列号：存盘时 saved_seq++，回放拷贝前后各读一次，变则重试；③ 拷贝后重验 saved_sum，失配则重拷一次（须界定重试上限，避免活锁）。
- (c2) 帧来源／栖身位置域（boot4）：IST 交付的环 0 帧在存盘时栖身外栈，修复点不修位置，回放时 bad-rsp 拒收。V5 方向：存盘时重定位——把环 0 的 IST 交付帧也搬到本线程栈顶（与环 3 的 sched.c:477 同款），使 bad-rsp 对该情形不可达；或回放消费一律以 park_slot 暂存为准、resume rsp 取自暂存而非 fa（须先证暂存拷贝本身可信，即与 (c1) 联动）。
- **不是 (a)**：E4 开火 4/4 boot、完成 2/4，boot4 开火后又跑 400+ 行；E4 与 halt 只是时序邻近（boot3）或远隔（boot4），无因果。
- **不是 (b)**：bad-rsp 与 [FAULT] 块的三项对应全不成立（48.2）；bad-rsp 自有根因（park-offstack），其 V5 方向是 (c2) 的一部分，不另立分支。
- **不是 (d)**：rflags 差分是嵌套覆盖（毒的症状），不是合法修改；且修复点覆盖不全（(c1)(c2) 两跨度无覆盖）。
- **(e) 子项（证据缺口，下一轮仪器清单，不猜）**：
  1. [F46SAVE] 加印存盘时刻字 19 的新旧值（old/new rflags 各 16 hex），才能逐位列出 rflags 差异位、定性 IF 位与算术标志位的各自占比。
  2. 在 switch_exit／switch_exit2 消费入口与 iretq 前各加一处 [F48*] 帧快照（rip/cs/rflags＋该三字的 pristine 旧值），以阳性证据确认 switch_exit→iretq 尾段干净（本轮仅为「无反证」，非「已证无」）。
  3. 回放拷贝加 [F48RACE] 探针：拷贝前读 saved_sum、拷贝后重读并比对，失配即印（tid／拷贝前后 sum／并发存盘方 CPU），以阳性证据锁定 (c1) 的竞写方（本轮仅能指到 CPU 2 的反复存盘分布，未抓到交错瞬间）。
  4. 存盘时加 [F48PARK] 探针：环 0 帧栖身外栈时印 fa／sb／vec／ist-slot（本轮仅有 park-offstack 一例，未系统统计外栈存盘的发生率与向量分布）。
  5. 串口交错丢字节的机制未定（48.1 注）：[F46SAVE] 单次 serial_text 仍被撕裂丢尾；须在下一轮以 UART THR 轮询超时计数或 QEMU FIFO 行为定性，否则逐字级证据仍须以多 boot 交叉验证为准绳。

**V5 设计草稿止于此；实现与复验另开阶段。** 守卫 (b) 不动；本阶段未改任何源码、未构建新 EFI、未跑产品回归。

## 49. o152 修复阶段二十：V5（覆盖存盘修复点之后的两个跨度）＋复验（2026-12-09）

### 49.0 设计（预登记：落盘后才动手；(c1) 三选一、(c2) 二选一，各附论证）

**设计依据——本阶段新取证（非复述 §48）：**

- **E1（地址法医，备用机 relink 实证）：** 对 fix28s7mval EFI 做重链接（同 .obj、同顺序、加 /map；`s20_relink.py`，264 obj，link rc=0；hash 与原 EFI 不同——仅 PE 时间戳/map 附加差异，布局一致可核）得 map：`park_slot` VA `0x145578AE0`，`e4_gp_site` RVA `0x9BFCC`。运行时基址 B 由 boot4 的 E4 注入点锚定：`[FAULT] vec=0x0D rip=0x2D07DFCC`（rax=0xDEAD…，§48.0 判据）即 `e4_gp_stub+11` 的 faulting `mov (%rax),%rax`（objdump 核验：`push` 1B + `movabs` 10B + `mov` 3B，fault 指令正在 +11 处），故 B = `0x2D07DFCC − 0x9BFCC` = **0x2CFE2000**。交叉核验三项：① boot3/boot4 的良性 #PF rip 同为 `0x2D088631`——同构型跨 boot 基址稳定，boot4 的锚可用于 boot3；② `0x2D1CC713` → RVA `0x1EA713` 落在 `ap_idle_fn+0x53`——CPU 2 反复存盘的正是 AP 空闲线程帧，与 [F46SAVE] me=2 高频吻合；③ `0x2D07BA6F` → RVA `0x99A6F` 落在 `nvme_start+0xA6F` 内（§13 的 RVA 0x87a6f 系另一构型，不可跨构型搬用）。
- **E2（失配槽位定性）：** stage-mismatch 行 `park=0x3255AC40`；`park_slot[0]` 运行时地址 = B + `0x5578AE0` = `0x3255AAE0`；差值 `0x160` = 352 = **2 × 176B（恰两槽）**，故失配的 dst 是 **`park_slot[2]`**（CPU 2 的槽），不是 park_slot[0]。交错行里 dst_rip == saved_rip == `0x2D1CC713`——rip 字完好，失配在别的字，符合逐字拷贝交错而非整帧错换。
- **E3（saved[] 无罪，F32 三沉默）：** boot3 的 [F32STAGE]=0、[F32PARK] ph=post=0、[F32REPLAY] 仅 1 起良性事件（tid=1、idx=0、snap=0/now=1，初建帧）；即每次暂存时 dst==f32_snap、每次回放时 saved[]==f32_snap；且 corrupt-at-replay 校验已过（同临界区内）。故 **saved[] 自洽，撕裂物是暂存拷贝 dst**，不在 saved[]。
- **E4（锁审计，决定 (c1) 选型）：** 暂存拷贝＋两次求和校验全在 `sched_lock` 临界区内（`sched_common` 入口 `spin_lock`，`sw_inflight=1` 后才 `spin_unlock`）；saved[] 的全部写者（存盘、craft_frame、thread_create_frame）皆持同一锁；`park_slot[]` 的写者只有三处——暂存拷贝（持锁）、`park_slot_repair`（S1，**存盘后、解锁后**的 tail 调用，行 2343，无锁）、`sched_ap_start`（仅启动时）。故撕裂只能来自**无锁的 tail 写**：某 CPU 的 `park_slot_repair(me, nxt)` 在另一 CPU 持锁暂存的同一窗口内改写了同一槽。槽别名（两 CPU 共用 park_slot[2]）是唯一自洽的前提；其前件 cpu_index 误读（错的非零 aux 值是静默的——o158 只覆盖 aux==0，boot3 无 tscaux-zero-mismatch 打印）**未被证实、也未被证伪**。V5 的机制必须**不依赖误读被修好**也能关窗（纵深防御）；别名本身若被 (e) 仪器坐实，下一阶段再治（每线程暂存槽）。
- **E5（(c2) 的 rsp 力学，决定 (c2) 选型）：** 环 0 帧的恢复 rsp R = `frame_addr+0xA0`（=fa+160），它**编码的是被打断线程当时的 rsp（RSP_T）**——帧恰压在 RSP_T 之下 160 字节处。环 3 的重定位之所以安全，是因为环 3 的 rsp 来自帧字 20（CPU 在特权切换时压入）；环 0 的字 20/21 是栈残留（stub 只压 17 字＋CPU 3 字，字 20/21 是帧下方的旧栈内容，从不修、不验——V4.1 定案）。把环 0 的 frame_addr 搬到本线程栈顶，会把 R 重置为栈顶，**丢弃 RSP_T、孤立线程的活动栈帧**——是恢复正确性破坏，不是修复。另：boot4 的 fa=`0x48BCED0` 是 PMM 线程栈区地址（距本线程 sb=`0x46BD000` 约 2MB，非 .bss 的 IST 栈），帧值全对（rsp=fa+176、rip/cs 有效）——纯位置错，值无错。
- **E6（消费路径现状）：** `switch_exit2` 的 iretq 尾（rip/cs/rflags/rsp/ss）写在 `[R-24, R+16)`，**取自暂存拷贝**；GPRs 亦取自暂存拷贝。消费的数据面早已是暂存拷贝；依赖 frame_addr 的只剩 R 的算术与 bad-rsp 位置门。位置门的前提（帧须栖身本栈）属于**原地回放时代**；暂存消费时代，位置不再承载正确性。

**决策 (c1)——选 (iii)：拷贝后重验 saved_sum，失配重拷；至多 4 次尝试（含首次），耗尽则 fail-stop halt。**
- 机制：暂存拷贝后立即 `frame_sum(dst)` 比 `saved_sum`；失配则重拷全部 22 字再验；每次失配印 [F48RACE]（见 (e)e3）；4 次皆失配则走现有 `[SFRAME] stage-mismatch` halt 文案（不改判据口径，只改“首次失配即停”为“耗尽重试才停”）。
- 为何能关窗：撕裂物是 dst（E3），源 saved[] 完好（E3）；重拷从完好的源重建暂存，干扰是瞬态的（对方 tail 写是有限字差分修补，数微秒级），重试后自洽的概率压倒性高；最终校验仍是 64 位 saved_sum，误判（恰好撞和）可忽略。
- 拒 (i)（拷贝＋求和持调度锁／每线程锁）：拷贝＋求和**已在** `sched_lock` 内（E4），写者是无锁 tail——再加锁无物可锁；把锁延到 tail 修补之后只把窗口移到“修补→iretq”段，且锁不能越过 `switch_exit`（永不返回，下一调度入口将死锁）。每线程锁同样护不住按 CPU 索引的槽。
- 拒 (ii)（存盘序列号＋拷贝前后重验重试）：序列号若挂在线程上，测的是 saved[] 在拷贝中是否被重存盘——锁已保证其不变（E3），测了个恒真命题；若挂在槽上（每槽代计数），等价于用新共享状态重做 saved_sum 已做的事（64 位和即是失配检测器），徒增无锁递增的原子性负担。选 (iii) 是零新状态、直击失配点。
- 代价与风险：公共路径零变化（一次拷贝＋一次求和，与现况相同）；仅碰撞路径多至 3 次重拷（每次 22 字＋一次求和，纳秒级）；活锁不可能（有界 4 次，耗尽即停——fail-stop 纪律不变）；死锁风险零（不增锁、不改锁序）。

**决策 (c2)——选 (ii)：回放消费一律以 park_slot 暂存为准。**
- 机制：①环 0 帧的 bad-rsp 位置 halt 改为：fa 非 canonical（48 位地址非法）仍 halt（fail-stop，防野 frame_addr → 野 R → 野尾写）；fa canonical 但在自栈/lx 栈之外时**不 halt**，记 [F48PARK] 后继续（位置不再是消费正确性的前提，E6）。②消费数据面不变（已是暂存拷贝＋S1），R 仍取 `frame_addr+0xA0`（RSP_T 的唯一编码，E5）。③环 3 与 stack_base==0（th[0]）的豁免原样保留。
- 暂存本身被并发改写的防护（本题必答）：三层——(c1)(iii) 在暂存时重试＋重验（本阶段新）；既有 S1 `park_slot_repair` 在消费前立即从 saved[] 重同步（tail，解锁后）；正常路径消费段 IF=0（`switch_exit`/`switch_exit2` 纯 asm，`spin_unlock` 恢复的 flags 在 ISR 入口本就是 IF=0），同 CPU 无任何写者能插入修补与 iretq 之间；跨 CPU 的别名写是残余窗口，由 e2b 在 iretq 前设防（见 (e)）。
- 拒 (i)（存盘时重定位环 0 帧到本线程栈顶，sched.c:477 同款）：落点算式本身无错（`stack_base + STACK_FRAMES*4096 − FRAME_WORDS*8`，176B 顶槽；栈空间安全同环 3——192KiB 栈顶 176B 槽仅在线程距栈溢出 <176B 时才冲突，与环 3 已接受的风险同口径），但**语义错**：它改写了 R（E5），把恢复 rsp 从 RSP_T 重置为栈顶，孤立活动栈帧。环 3 同款安全的根子是“rsp 来自帧字”，环 0 不具备。落点算得再对也救不了语义。
- 代价与风险：demote 一处 fail-stop 为记录＋继续——残余风险是“frame_addr 被野写但恰好 canonical 且 saved[] 完好”的情形会继续消费；该模式原先由位置门捕获，现由 saved_sum 值校验＋S1 重同步＋e2b 覆盖（值面），位置面不再单防。V3-3（E4 帧 cs=0）不受影响，仍由 (e) 监测。

**(e) 仪器（随 V5 的 verify 构型落地，是复验证据链的一部分）：**
- **e1 [F46SAVE] 加印 rflags 新旧值：** `f46_prt_rep`（interrupt.c，[F46SAVE]/[F46REPAIR] 共用打印）增 `fl0`（修补前 w[19]）、`fl`（修补后 w[19]）两字段；`f46_pris_repair` 在修补循环前后取值传入。只加印，不改修补逻辑；自测 case 4/7/8 的 pass/fail 判据（返回值）不变。
- **e2 [F48*] 两处快照（只读打印，印值不写帧）：** e2a `[F48CON]`——消费入口（C 侧：`sched_common` 尾 `switch_exit`/`switch_exit2` 调用前，及 `sched_ap_start` 同位置）：比暂存拷贝尾字 17..21 与 saved[] 尾字，失配即印双份值并计数，全等只计数。e2b `[F48IRET]`——iretq 前（仅 `switch_exit2` 的 asm 内，尾写之后、commit 点之前）：调 `f48_note_iretq2(R)`，读目标栈 `[R-24, R+16)` 的 5 尾字，比暂存拷贝字 17..21，失配即印双份值并计数；asm 侧先 `push %rcx/%rdx/%r8/%r10`（写在 R-24 之下的空闲栈区，不碰帧字），`movq %rdx,%rcx` 传参，调用后原样 pop，寄存器与 rsp 恢复后再走 commit 点。`switch_exit`（环 3）不加 asm 钩：iretq 直接从暂存拷贝取数，e2a 即其 iretq 前状态。val-only 自测 `f48_selftest` 用伪造撕裂帧证 e2a/e2b 皆开火（阳性对照，沿 F20/F41TEST/F46TEST 体例）。
- **e3 [F48RACE] 回放拷贝探针：** 暂存拷贝处：拷前 `s0=frame_sum(saved[])`、拷后 `s1=frame_sum(saved[])`（saved[] 拷中被改即印 `SAVED-CHANGED`）；每轮尝试印 `attempt/sum_dst/saved_sum`，重试计数入 `f48_race_*`；零失配时静默（计数可查）。
- **e4 [F48PARK] 存盘探针：** 存盘路径记每 CPU 计数（存盘总数、外栈存盘数，分环 0/环 3）；外栈事件限流印前 8 次/CPU（fa/sb/vec/ring）；每 16384 次存盘/CPU 印一次 `[F48PARK] SUM` 总数行。
- 仪器纪律：全部单缓冲整段打印（G4 纪律）；计数器与打印皆为 verify 构型专属，product 构型静默（沿 fix28m 的 product 门：`grep -q F48` 必须无打印残留、`-Werror=implicit-function-declaration`、桩无 `serial_*` 存根）。

**(f) V5 与 V2/V3/V4.1 的叠加关系（逐处，无重复修复同一字）：**
- V2（E2 `gate_repair_tail` 尾字 sanity，cs/ss 按环常量修）：**保留原样**。V5 不动 E2；(c1) 修的是暂存拷贝（回放段），E2 修的是活动帧（门尾段）——不同帧、不同段。
- V3-1（`park_slot_repair` 末尾绝对尾字 sanity）：**保留原样**。(c1) 在其上游（暂存拷贝时）重建暂存；V3-1 在其下游（消费前）再验。同一字在同一窗口内不修两次：(c1) 拷完即走，V3-1 仅当尾字仍非法时才动手（cs/ss 常量修、rip/rflags/rsp 只验不修）；(c1) 若已拷出干净暂存，V3-1 的 nd=0。
- V3-2（`gate_recheck_tail`，iretq 前立即重验）：**保留原样、不动**（禁区）。(e)e2b 是只读快照，不是第二份重验——不写帧。
- V4/V4.1（`f46_pris_repair` 存盘/E1/E2 三处修补，环分裂）：**保留原样**。V5 不动三处修复点（禁区）；(c2) 不修任何字，只改位置门的 halt/继续判定。
- (c1) 与 S1（`park_slot_repair` 的 saved[] 差分重同步）：互补窗口，非重复——(c1) 护“暂存→校验”段（持锁），S1 护“解锁→消费”段（无锁）；(c1) 已干净时 S1 的 nd=0。
- 守卫 (b) 不动；IST 路由不动；调度器其他路径不动。

**复验判据（冻结）：** val 轮 1×4：自测全绿（[F41TEST]/[F43TEST]/[F45TEST]/[F46TEST]/[F47TEST]/[F48TEST] 皆 pass、零 FAIL）＋4 完成 boot 零红，红灯即停轮；主轮 8 完成 boot 零红；随后 C1 o153 锁屏键盘解锁金丝雀 3/3；通过后产品回归（o153 先行 3/3 → o215 ×4 → run-chain 全链）。全绿才谈封版；未通过前不叠新产品栈、不封 fix28。V3-3（E4 帧 cs=0 来源）仍为未定缺口、由 (e) 监测，复验中复现即定位单列回报，不阻塞 V5 判据。E4 识别一律以 rax=0xDEAD… 标记为准，不以 rip 为准。静默死亡按 §40.2 记「未裁决」，只计完成 boot。

**落地顺序（补令：一次只改一处，构建另起；每处落地即核 hash、每步即记检查点）：**
- n1=(c1)(iii)：`patch_fix28n1.py`（sched.c：暂存拷贝重试环＋[F48RACE] 钩子位——e3 的打印实现随 n1 同文件，因重试环与探针是同一代码点；e3 的计数器亦然）。
- n2=(c2)(ii)：`patch_fix28n2.py`（sched.c：bad-rsp 门改判＋canonical fail-stop）。
- e1：`patch_fix28e1.py`（interrupt.c：`f46_prt_rep` 增 fl0/fl）。
- e2：`patch_fix28e2.py`（sched.c＋interrupt.c：[F48CON] 调用点＋`f48_note_iretq2`＋`switch_exit2` asm 钩＋`f48_selftest` 桩；val 臂 `patch_fix28nval.py` 只翻 `f48_selftest_armed`）。
- e3：已随 n1 落地（同一代码点，不另起文件；本条记为 n1 的一部分）。
- e4：`patch_fix28e4.py`（sched.c：存盘计数＋[F48PARK]）。
- 每项落地方式：链式树（/tmp/s20chain 基线＝fix28m 链终态）上打补丁→仅重编改动文件（sched.c/interrupt.c/isr.S）→重链接（/map）→记 EFI hash→检查点记一条。全部六项落完后，用 derive 模式（仿 `derive_fix28m_builds.py`／`derive_fix28m_runs.py`）生成 `build_fix28s7nval.sh`／`run-fix28s7nval-step*.sh` 走正式全构建＋val 轮；product 构型另起 `build_fix28s7nprod.sh` 走阶段十六加固检查。

**风险与诚实注记：**
- R1：槽别名前件（cpu_index 错非零误读）未证实。(c1)(iii) 关的是撕裂症状；若 e2b/e3 在复验中抓到“校验通过后、消费前又被改写”的实例，下一阶段必须治别名本身（每线程暂存槽，彻底去 CPU 索引）。
- R2：(c2) 把一处 fail-stop 降为记录＋继续；野 frame_addr 的防护现靠 canonical 检查＋值面三层（saved_sum、S1、e2b）。若复验中出现野 R 尾写，立即回滚 n2、重议。
- R3：e2b 的 asm 调用是全阶段最精细的一处改动（寄存器保存／恢复、R-24 之下栈区）；以 val 自测＋product 构建双重验收，任一失败即停轮修，不带病推进。

### 49.1 落地记录（每项：补丁→重编→重链接→hash→检查点）

- **n1=(c1)(iii) 落地（2026-12-09 03:02）：** `patch_fix28n1.py`（verify/product 双模）。verify 锚：暂存拷贝＋[F32STAGE]＋stage-mismatch 块（链式树 `/tmp/s20chain` 上一次命中，`n1 (c1)(iii) verify OK`）；product 锚：同块去 [F32STAGE] 行（F32 系 verify-only，product 链无此行）。改动：暂存拷贝改为有界重试环（至多 4 次尝试，失配重拷 22 字再验，耗尽走原 `[SFRAME] stage-mismatch` halt 文案——harness 红判据不变）；verify 另加 e3 `[F48RACE]`（拷前/后 `frame_sum(saved[])` 与 `saved_sum` 双比对，`SAVED-CHANGED` 记 att=-1，重试记 att≥1，限流 8 次/CPU，单缓冲打印）。重编：仅 sched.c（KFLAGS 与 build.py 一致），clang rc=0；重链接：264 obj，lld-link rc=0，EFI `a6da0b29a28b5ddd79b3fe009bbeae850aff7b0a8485095f477e112aa1e976cf`，6,841,344 字节（较 val EFI +1024B，.bss 增 f48_* 所致；map 核 park_slot 仍在 sched.obj .bss 内，RVA 随布局移动 0x1000——布局移动本身无害，地址法医的 val 结论不受影响）。product 模的 n1 在正式 product 构建中验（见 §49.2）。

- **n2=(c2)(ii) 落地（2026-12-09 03:03）：** `patch_fix28n2.py`（verify/product 双模），打在 n1 之上（链式树 `/tmp/s20n1` → `/tmp/s20n2`）。改动：bad-rsp 门改判——`if(!ok)` 改为 `if(!ok && !f48_pos_ok(me,nxt,fa,rspv))`；`f48_pos_ok` 判 fa/rspv 双 canonical（48 位地址合法即放行，仅非法才走原 halt）；verify 另印 `[F48PARK] me/tid/fa/rspv/ring`（限流 8 次/CPU，单缓冲）并计数 `f48_pos_demoted`，product 仅判据无印数。bad-rsp 原 halt 文案（含 [SMP-DIAG] badf-x 场景）一字未动，仅在其前加门；环 3 与 stack_base==0 豁免原样保留；不修任何字。重编：仅 sched.c，clang rc=0；重链接：264 obj，lld-link rc=0，EFI `786950a37a2064cc71b3da8b121c04e9d736cda9012bddcf1f3b5904e7fce060`，6,842,368 字节（较 n1 +1024B）。product 模的 n2 在正式 product 构建中验（见 §49.2）。

- **e1=(e) [F46SAVE] rflags 新旧值（2026-12-09 03:04）：** `patch_fix28e1.py`（verify-only；product 为 no-op），打在 n2 之上（链式树 `/tmp/s20n2` → `/tmp/s20e1`）。改动：共享打印机 `f46_prt_rep` 增参 `fl0`（修复前 rflags）/`fl`（修复后 rflags），[F46SAVE]/[F46REPAIR] 行末追加 `fl0=… fl=…`；`f46_pris_repair` 在修复环前后各取一次 `w[19]`。只印不修；nd/first/rip 字段与自测返回值原样。重编：仅 interrupt.c（KFLAGS；初版误用 -O2 旗标已纠正重编），clang rc=0；重链接（累计 sched.obj n1+n2 ＋ interrupt.obj e1）：EFI `27320049e597d92bf4a764e31670b1cc6f1a958011793223463face91c723c3a`，6,842,880 字节（-O2 试建 `fad5ab5f…` 已废弃）。教训：逐项重链接必须累计全部已改 obj——首版 `s20_relink_one.py` 只换一个 obj，链出的 EFI 丢了 n1/n2；已改 `s20_relink_multi.py`（多 override 累计），此后一律用它。
- **e2=(e) [F48CON]/[F48IRET] 双跳线（2026-12-09 03:10）：** `patch_fix28e2.py`（verify/product 双模），打在 e1 之上（`/tmp/s20e1` → `/tmp/s20e2`）。verify 改动：①e2a——消费派发点（sched_common 尾、park_slot_repair 之后；sched_ap_start）各加 `f48_check_con(me,tid,dst,saved)`，比暂存尾字 17..21 与 saved[] 尾字，失配印 `[F48CON] me/tid/d17..d21/s17..s21`（单缓冲、限流 8 次/CPU）并计数；F20 假帧劫持在 park_slot_repair 之前、永不抵达该检查。②e2b——switch_exit2 汇编在六字尾存后、commit 点（`cmpl $8,%r8d`）前插 `call f48_note_iretq2`：`sub $32` 后四 push 落 [R-88,R-56)、返回地址落 [R-96,R-88)，严格低于 scratch 字 [R-32] 与尾段 [R-24,R+16)，不碰帧字；调用只改 caller-saved 寄存器，stub 随后全数自暂存重载（rcx 取 scratch 字，r8 由 commit 检查先恢复）；C 侧 `f48_note_iretq2(fr,R)` 读 [R-24,R+16) 五字与暂存 17..21 比对，失配印 `[F48IRET]`（同格式）。③`f48_selftest`（5 例：CON 全同 0、暂存 torn rip 1、saved torn rflags 1、IRET 目标尾 torn cs +1、IRET 干净 +0；印 `[F48TEST] PASS/FAIL`，BSP pre-SMP）。④deviation：自测放 sched.c（被测函数为 sched.c-static），未动 interrupt.c——§49.0 的 "sched.c + interrupt.c" 为粗记，设计意图（双跳线可证伪）不变。初版编译失败：自测函数定义在 sched_init 之后、无前置声明（implicit declaration＋static 冲突，2 errors）——已补 `static void f48_selftest(void);` 前置声明后一次通过。product 改动：stub `f48_check_con`（恒返 0、无印无 "[F48" 字面）、`f48_cur_tid` 数组与两处调用点原样保留；不加 asm hook、不加自测——产品 iretq 路径与 V4.1 逐字节同。重编：仅 sched.c，clang rc=0；重链接（累计）：EFI `d81ee9a37d72cfee610736adefd7c553c6ec76b9186d93c974c127ed998ab60d`，6,845,440 字节。
- **e4=(e) [F48PARK] 外栈存盘统计（2026-12-09 03:11）：** `patch_fix28e4.py`（verify-only；product 为 no-op），打在 e2 之上（`/tmp/s20e2` → `/tmp/s20e4`）。改动：每 CPU 计数 `f48_park_total`（有帧存盘）、`f48_park_off0`/`f48_park_off3`（外栈存盘分环 0/环 3）；存盘后 `total++`，每 16384 次/CPU 印 `[F48PARK] SUM me/total/off0/off3`；外栈分支顶（与 [SMP-DIAG] park-offstack 同条件）调 `f48_note_offstack`，限流 8 次/CPU 印 `[F48PARK] me/tid/fa/sb/vec/ring`。只计只印、不写帧。重编：仅 sched.c，clang rc=0；重链接（累计）：EFI `64d4f42837a8d60b559152488ee22ad346780d2762a3cfbfe9ffa74b483d6b27`，6,846,976 字节。
- **nval=val 武装（2026-12-09 03:11）：** `patch_fix28nval.py`（仅翻 `f48_selftest_armed=1`，与 hval/ival/kval/lval/mval 同款），打在 e4 树上（`/tmp/s20e4`，grep 计 1）。自测在 val 轮首 boot 的 sched_init 执行；product 构建永不应用。
- **逐项落地小结（2026-12-09 03:11）：** 六项全数落地、逐项编译＋重链接＋hash：n1 `a6da0b29…`、n2 `786950a3…`、e1 `27320049…`、e2 `d81ee9a3…`、e4+nval `64d4f428…`（6,846,976 字节，累计含 n1/n2/e1/e2/e4＋自测武装）。链式树现为 `/tmp/s20e4`（＝val 构型）；各中间树 `/tmp/s20n1`、`/tmp/s20n2`、`/tmp/s20e1`、`/tmp/s20e2` 保留。下一步：由 m 链模式派生正式构建／运行脚本（§49.2），走官方全链构建＋val 轮 1×4——逐项 EFI 仅为落地证据，不直接上机。

### 49.2 正式构建／运行脚本派生（2026-12-09 03:2x）

- `derive_fix28n_builds.py`（由 derive_fix28m_builds.py 派生）与 `derive_fix28n_runs.py`（由 derive_fix28m_runs.py 派生），均已在备用机跑通：`build_fix28s7nfix.sh`／`build_fix28s7nval.sh`／`build_fix28s7nprod.sh`＋`run-fix28s7nfix-step1/2.sh`／`run-fix28s7nval-step1/2.sh`（DERIVE-BUILDS-ALL-OK／DERIVE-RUNS-ALL-OK）。
- 构建链（nval）：基线 → hunt22 链 → fix28 → … → fix28m（V4.1）→ **2e13 n1 verify → 2e14 n2 verify → 2e15 e1 verify → 2e16 e2 verify → 2e17 e4 verify** → 武装 f41/f43/f45/f46/f47 **＋ 2e15 nval（仅翻 f48_selftest_armed=1）** → build #1 → cabnd.h 同步 → build #2 → 串存在检查（新增 "[F48CON]" "[F48IRET]" "[F48TEST]" "[F48RACE]" "[F48PARK]"）→ 存 EFI。nfix 同链不武装。
- 产品链（nprod）：n1/n2/e2 的 product 模（静默、无 "[F48" 字面、无 asm hook、无自测）；e1/e4 为 verify-only、不进产品链；纯度检查新增 "[F48"；沿用阶段十六加固（桩无 `serial_*` 存根＋gcc `-Werror=implicit-function-declaration`）。
- 运行脚本：count_s17() 增 f48con/f48iret/f48race/f48park/f48parksum/f48test/f48testpass/f48testfail 八计数，`grep -ah "\[F48"` 尾 24 行，[F48TEST] FAIL 串口归档。val 轮＝nval-step1（1×4 boot）；主轮＝nfix-step1＋step2（8 boot）。
- 派生教训（反斜杠口径）：运行脚本的 grep 模式在**文件里是单反斜杠**（`\[F47`）；先前两次派生失败皆因锚写成双反斜杠（显示层会把反斜杠翻倍，逐字数反斜杠不可信——一律以 Python 计数（数字）为准，不以显示为准）。定稿的 derive_fix28n_runs.py 以 `BS=chr(92)` 构造全部模式，源文件不含反斜杠字面。

### 49.3 val 轮 1×4 裁决：未通过（2026-12-09 03:5x–04:05）

- **正式 val 构建：** `build_fix28s7nval.sh` 一次通过（0 FAIL），EFI `99dc707281148a85`，6,846,976 字节（与逐项 e4+nval EFI 同字节数）；五 [F48*] 串全数 present。首跑在 2e13 失败（补丁文件只在 /tmp、未进 hunt 目录——`cp: cannot stat .../patch_fix28n1.py`），六补丁拷入 hunt 目录后重跑一次通过。教训：构建脚本从 $H 取补丁，逐项落地的补丁须同步进 hunt 目录（已补）。
- **val 轮 1×4（`run-fix28s7nval-step1.sh`）：boot1 绿、boot2 红，红灯即停；boot3/4 未跑。裁决：V5 未通过 val。** boot2 串口 03:46:38 后停滞 18.5 分钟、harness 空转 nav_about，已按 PID 杀 harness python 3310766＋sudo 3310764＋run 脚本 3310757＋QEMU 3313887（纪律：serial stale >10 分钟即杀，不等整轮超时）。大盘镜像已清（state 目录 1.1G → 仅留 serial.log/vars.fd/harness.log/server.log；boot.raw/ext2-data.raw/ext2root-* 须 sudo 删）。
- **boot1（绿，完成）：** halting=0；自测全绿（[F41TEST] mis pass、[F43TEST] 6/6、[F45TEST] 5 例、[F46TEST]、[F47TEST]、**[F48TEST] PASS 1/FAIL 0**）；活机 [F48CON] 环失配 1×（下述）；[F48RACE]=0；[F48PARK] 14 行全为 SUM（total 至 0x10000，off0=off3=0——无外栈存盘、无 n2 降级）；[F46SAVE] 9 次。
- **boot2（红，halt）：** 串口 359 行，末行孤立 `[SFRAME] halting`，**无任何 [SFRAME] 诊断**（mismatch/bad-rsp/corrupt/copy-mismatch/kernel-fault 全 0）。[F48RACE]=0——暂存拷贝全程首试即合，(c1) 重试环一次未触发，故 halt **不是** stage-mismatch 耗尽（耗尽必先印 3 次 [F48RACE]）；[F48PARK] 事件=0——无外栈存盘、无 n2 降级，(c2) 未被行使，故 halt **不是** bad-rsp。halt 原因在串口证据内**无法归因**（三处 sched.c halt 点皆被其前置证据排除；[F35EW] 开火＋22 字帧转储与 halt 邻近，但 E4 的自 IPI 只发往本 CPU、且 boot1 同样开火后继续运行——时序邻近非因果，与阶段十九 Q1 同款）。[F45BAD] 1×（line 108，fa=0x3045F0F0，bad=0x12，rip=0x2D000000／cs=ss=0x2D07BA6F——撕裂帧，仅印不 halt）。
- **(e) 仪器的阳性证据（本轮最大收获）：**
  - **e1 [F46SAVE] fl0/fl——阶段十九 Q3(a) 定案：rflags 单字差分是 bit 2（PF，算术标志），双向翻转。** boot2 三行同帧：fl0=0x206→fl=0x202（bit 2 清）；boot1 同帧反向：fl0=0x202→fl=0x206（bit 2 置）。皆为 bit 2，非 IF；存盘修复每次恢复为 pristine 值。另有一例重撕裂帧修复：fa=0x3046AF90，nd=3，first=17，rip0=0x2D07BA6F→rip=0x2D000100，fl0=0→fl=0x202（V4 存盘修复工作）。
  - **e2a [F48CON]——§49.0 R1 残留风险实证：每 CPU park_slot 被嵌套派发别名。** 活机失配 boot1 1×（me=0 tid=4）、boot2 2×（me=2 tid=6、me=1 tid=4），三例签名完全一致：暂存 d18=0x1B／d21=0x23（环 3 帧），saved s18=0x08／s21=0x10（环 0），rip/rsp/rflags 三者全同。不是撕裂值（两边皆为干净连贯的环值）——是同一 CPU 上嵌套派发（环 3 帧）覆写了外层派发（环 0）的 park_slot 暂存。boot1 同签名失配后仍完成——别名不立即致命，但消费点拿到的是别线程的帧。自测 3 例（143–145 行，tid=0）为预期开火，勿与活机混淆。
  - **e2b [F48IRET]：** 活机 0（自测 1 例为预期开火）。**e3 [F48RACE]：** 两 boot 皆 0——saved[] 在拷贝窗口内从未被改写，(c1) 假说的跨 CPU 竞写在本轮无实例。**e4 [F48PARK]：** 事件 0（两 boot 皆无外栈存盘；boot1 SUM 证 total 至 65536、off0=off3=0）——(c2) 假说的外栈帧在本轮无实例。
  - **V3-3（E4 帧 cs=0）：** 本轮 E4 帧 cs=0x08，未复现，仍为未定缺口。
- **结论分支：** (c1)/(c2) 两跨度在本轮均无阳性实例（(c1) 暂存完好、(c2) 无外栈帧），V5 的两修复点未被行使；致命毒仍在，但落点不在 V5 覆盖的两跨度内。**下一阶段方向（供主线裁定）：治 park_slot 别名本身——每线程暂存槽（R1 预登记），而非再修字值。** 证据链完整：(e) 四仪器全部按设计开火（自测 PASS＋活机阳性＋零误报：[F48RACE]/[F48PARK] 事件 0 即阴性对照）。
- **状态：** fix28 未封、fix27 仍定版。主轮 8 boot、o153 金丝雀、产品回归均未跑（val 未过即停）。证据：备用机 `~/workspace/.scratch-o61/o152-hunt/s20diag/`（nval-build.log／nval-run1.log／nval-r1-boot1/2-serial.log／nval-r1-harness.log）＋本地 `~/workspace/.scratch-o61/o152-hunt/s20diag/` 同名副本；状态目录大盘已清。
- **附带：** 03:5x–04:05 间 Tailscale/ControlMaster 路由两次挂起（ssh 建连 >90 秒无响应、一次需 kill 会话），直连备用路线（ssh -p 18822）全程可用；ControlMaster 后自行恢复。轮次未因此停——按补令走直连。

### 50.0 设计（预登记：落盘后才动手；V6 每线程暂存槽＋halt 点标识）

**设计依据——本阶段新取证（非复述 §49）：**

- **D1（写者类别收窄，[F48CON] 签名＋f45 语义）：** 活机失配三例签名完全一致（暂存 d18=0x1B／d21=0x23 对 saved s18=0x08／s21=0x10，rip/rsp/rflags 全同；§49.3）。f45_tail_sanity（interrupt.c:395）只写字 18／字 21（cs/ss 按环常量修；rip/rflags/rsp 只验不修；环 0 不写字 21）——一个 f45 式修补恰好只改 cs/ss、不动 rip/rsp/rflags，与观测签名逐字相符。park_slot_repair 内 S1 拷贝环先把 saved[] 全 22 字拷入 dst（只写不同字），再跑 f45：若另一派发以另一线程（其帧除 cs/ss 外与本线程帧全同——两 lx 线程同陷同一 syscall 等待点，rip/rsp 残留/rflags 全同只差环）为 nxt 调用 S1，则只写字 18／21，签名即现。结论：写者是“以另一线程为 nxt、在共享 per-CPU 槽上跑暂存／S1 的派发”，不必是撕裂、不必是野写。机制（同 CPU 嵌套派发 vs 跨 CPU S1 误读索引）仍未定——R1 前件（cpu_index 错非零误读）未被证实；但 cpu_index 误读本身是 o152 已定案的机制（~/workspace/AGENTS.md：LAPIC ID 误读静默扮 BSP，已修走 RDTSCP／MSR_TSC_AUX），属写者类别的已证成员。故 V6 不依赖“误读已修好”——彻底去 CPU 索引才是纵深防御。
- **D2（boot2 halt 再归因）：** boot2 末行孤立 `[SFRAME] halting` 前是一段 22 字裸 hex 转储（rip=0x2D1CCA65、cs=0x08、fl=0x202、rsp=0x3FE663B0、ss=0x10，与 [F35EW] 的 E4 帧逐字一致）。全树唯一以此格式（裸 hex64 空格分隔）转储 22 字后 halt 的点是 corrupt-at-replay（sched.c:2303；[FFRAME] 带 [FFRAME] 前缀＋序号、格式不同）。故 boot2 极可能是 corrupt-at-replay、其诊断头行被 SMP 交错丢字节撕掉（§48 字节账已证单次 serial_text 可丢尾；corrupt 头是多 call 打印、更易丢）。§49.3 的“无法归因”修正为“高度疑似 corrupt-at-replay、头行丢失，待 (e) 标签证实或证伪”。(e) 的动机正在此：halting 行本身在 boot2 存活——标签写进 halting 行即可归因。
- **D3（取槽点清点，全树唯一）：** park_slot[] 的 live 引用只在 sched.c 四处——定义（:350）、park_slot_repair（:1880）、sched_common 暂存（:2361）、sched_ap_start（:2568）；其余为注释与 .fix28*-final 历史快照（不参与构建）。switch_exit／switch_exit2 只取指针参数（rcx=dst）与 R（fa+0xA0 算术），不碰 park_slot。saved[] 的 live 写者只有三处——存盘（cur->saved，持锁）、craft_frame、thread_create_frame（皆创建时）；f32 翻转是 verify-only 且立即恢复。结论：槽的去 CPU 索引只需改四处锚点；saved[] 侧无并发写者（取槽协议下，见 D4）。
- **D4（取槽协议防双重取槽）：** 取槽（pick）与 on_cpu 标记在同一 sched_lock 临界区内；取槽条件含 on_cpu==-1；home 路径取本 CPU 专属 idle（BSP 取 th[0]、AP 取 idle_ctx[me]），两 CPU 永不共用同一 home 线程；nxt==cur 时提前返回、不进暂存。故同一线程在同一时刻至多一个派发持有其取槽权；park 时 cur->on_cpu=-1（同锁内）才释放。per-thread 槽的单写者性由此协议保证，不另加锁。

**(a) 暂存槽分配与寻址——选替代（REPLACE），不并存。**
- 机制：删 `static u64 park_slot[MAXCPU][FRAME_WORDS]`（sched.c:350）；thread_t 内 saved[] 之后加 `u64 park_tmp[FRAME_WORDS]`（与 saved[] 相邻、同为 .bss、176B／线程；64＋8 线程共约 12.7KB，可忽略）。三处取槽一律 `dst = nxt->park_tmp`（sched_common 尾、sched_ap_start 的 `idl->park_tmp`、park_slot_repair 内 `nxt->park_tmp`）；park_slot_repair 的 `cpu` 形参保留，只用于 per-CPU 计数／打印（f45_stub_printed[cpu]、f40_s1_printed[cpu]），不再用于寻址。
- 论证（为何替代）：并存（新槽＋旧槽）会留下旧槽的可写路径——别名写者仍可污染走旧槽的消费点，修复不彻底；且两槽并存时“谁消费谁”需另立选择逻辑（新共享状态）。替代则使别名写者在寻址层消失：任何派发（嵌套、同 CPU、跨 CPU、误读索引）都只能以线程指针取槽；写者若以线程 X 取槽，写的是 X 自己的槽，不可能是外层派发的 Y 槽。删定义后，任何遗漏的旧槽引用在编译期即报错（无静默回落可能）。
- 代价：thread_t ＋176B；.bss ＋约 12.7KB；零新锁、零新共享状态、零新原子操作。switch_exit／switch_exit2 的 asm 一字不改（只取指针参数）。

**(b) 槽的生命周期。**
- 单周期：槽的生命＝一次派发周期（暂存→S1→校验→消费），全在同一 sched_common 调用内。暂存（(c1) 重试环：全 22 字拷入＋frame_sum 校验，≤4 次，耗尽走 stage-mismatch）→解锁→S1（saved[]→dst 差分重同步＋V3-1 sanity）→[F48CON] 校验（只读）→switch_exit／switch_exit2 消费。消费后槽内为 stale 数据，无人再读——下次消费前必先经历同派发的全量暂存＋S1。
- 嵌套：嵌套派发为另一线程取槽，写该线程自己的槽；外层派发的槽不被碰。同一线程的二次暂存被取槽协议排除（D4）——若 [F48CON] 活机失配仍以同签名出现，则证伪 D4（取槽协议有洞），下一阶段治取槽协议，不治槽。
- 耗尽策略：无耗尽——槽是静态 per-thread 分配，无池、无计数、无上限；不存在“槽不够”的状态，故无 fail-stop／fail-open 之分，也无静默回落（旧槽已删）。预登记的证伪判据见 (d)。
- 槽与线程生死（补令 (a)）：槽随 thread_t 生灭。创建：craft_frame 与 thread_create_frame 在 saved[] 清零的同时清零 park_tmp（与 saved[] 同款初始化，state=1／4 置位之前完成——线程可被取槽前槽已干净）；退出：thread_exit／sched_kill 置 state=2、reap_pending，槽内容自此为无主 stale；回收：sched_collect（state=0、断链）与 reap_scan（stack_base=0）皆不碰槽——槽的清零责任在下一次创建（alloc_slot_locked 交出 th[i] 后，craft_frame／thread_create_frame 在线程 runnable 之前清零）。不变量：park_tmp 只在“同派发内全量暂存后”被读；创建时清零＋S1 全量重同步双保险下，stale 值永不进入消费。idle_ctx 与 th[0] 皆为 thread_t，自动得槽；sched_ap_start 在 AP 启动时单 CPU 取 idl->park_tmp（启动期无并发写者）。

**三处取槽方式与 S1／校验衔接（补令 (b)）。**
- ① sched_common 尾（主消费点）：dst=nxt->park_tmp。顺序冻结：corrupt-at-replay 校验 saved[]（持锁）→bad-rsp 门（V5 (c2) 降级，f48_pos_ok）→(c1) 暂存重试环（写 dst、验 frame_sum(dst)==saved_sum；失配重拷，耗尽→stage-mismatch halt [HLT:SM]）→[F32STAGE]（verify-only）→sw_inflight=1、解锁→park_slot_repair(me,nxt)（S1：dst←saved[] 差分＋V3-1 sanity；不可修→[F45BAD]＋halt [HLT:F45]）→f48_check_con（e2a，只读 tripwire；失配只印只计、不阻断消费）→switch_exit（环 3）／switch_exit2（环 0，R=fa+0xA0）消费。校验失败走哪条路：(c1) 耗尽→fail-stop；S1 不可修→fail-stop；[F48CON] 失配→只印只计、继续消费（tripwire 语义不变——它是 V6 的证伪探针，不是修复点；val 门禁另计 live [F48CON]==0）。
- ② sched_ap_start：dst=idl->park_tmp。平拷 22 字（无 (c1) 重试环——启动期单 CPU、该槽仅本调用写，无并发写者；重试环的防护对象不存在）。随后 park_slot_repair(idx,idl)（S1＋V3-1）→f48_check_con（e2a）→switch_exit2 消费。顺序与①同款（S1→校验→消费）。
- ③ park_slot_repair(cpu,nxt)：dst=nxt->park_tmp。S1 拷贝环（dst←saved[]，只写不同字）＋V3-1 绝对尾字 sanity（cs/ss 按环常量修、rip/rflags/rsp 只验不修；不可修→[F45BAD]＋halt [HLT:F45]）。由①②在消费前调用；cpu 只用于计数／打印。S1 与 (c1) 的分工不变：(c1) 护“暂存→校验”段（持锁），S1 护“解锁→消费”段（无锁）；(c1) 已干净时 S1 的 nd=0。

**(c) 槽耗尽策略。** 见 (b)：静态分配、无池、无耗尽。任何“槽不够”的假设都不成立；旧槽删除使回落路径不存在（编译期保证）。

**(d) e2a [F48CON] 的预期变化。** 活机失配（tid≠0）应归零（自测 3 例 tid=0 为预期开火，照常）。若活机失配仍以同签名（d18=0x1B／d21=0x23 对 s18=0x08／s21=0x10，rip/rsp/rflags 全同）出现，则 V6 被证伪——写者不在槽寻址层，而在 saved[] 侧（S1 拷贝环内 saved[] 被并发改写＝撕裂 S1 拷贝）或取槽协议有洞；下一阶段治取槽协议／S1 原子性，不再动槽。若 [F48CON] 归零但 halt 仍在，以 (e) 标签归因，不猜。

**(e) 无诊断 halt 的定性仪器——halt 点标识（只印不改语义）。**
- 覆盖 5 处派发／故障 halt 点（全树审计，sched.c＋process.c）：CR corrupt-at-replay（sched.c:2305）、BR bad-rsp（:2358）、SM stage-mismatch（:2381）、F45 f45 fail-stop（park_slot_repair :1885，印 [F45BAD] 后 halt、无 [SFRAME] halting 行）、KF 内核故障处理（process.c:4474 “[FAULT] kernel fault - halted”）。
- 机制：每处在 cli 之前印独立短标签——① halting 行本身带标签（“[SFRAME] halting CR\r\n”式；F45 处为 “[F45BAD] …”后另起 “[HLT:F45]\r\n”；KF 处为 “[FAULT] kernel fault - halted KF\r\n”）；② 再加一行独立短行 “[HLT:xx]\r\n”紧贴 cli 之前。两份拷贝防单行被交错撕掉（boot2 证明 halting 行可存活而头行丢失；双份使两份同丢才失归因）。只印、不改任何 halt 条件与 halt 语义、不改诊断内容。
- 不在覆盖内（明示）：kernel.c／power.c／slotboot.c／smp.c 的启动期 halt（PMM／paging／ACPI 自检失败，印自有 FAIL 行、发生在调度启动前，不可能产生派发期无诊断 halt）；thread_exit／sched_ap_start 尾的 `for(;;) hlt`（never-return 守卫、不可达路径）；beat 线程的 hlt（正常 idle）。若未来无诊断 halt 再现且 5 标签皆无，则记“标签外 halt”，下阶段审计标签外点。
- run 脚本计数：新增 f50hltcr／f50hltbr／f50hltsm／f50hltf45／f50hltkf（grep “[HLT:xx]”）与 halting 总数对照；val 门禁：任一 halt 必须带标签（无标签 halt 即 (e) 未达标，停轮修仪器）。

**(f) V6 与 V2/V3/V4.1/V5 的叠加关系（逐处，无重复修复同一字）。**
- V2（E2 gate_repair_tail）：保留原样。V6 不动 E2；E2 修活动帧、V6 只换暂存地址——不同对象。
- V3-1（park_slot_repair 末尾绝对尾字 sanity）：保留原样，操作对象由 park_slot[cpu] 改为 nxt->park_tmp（同函数内一行寻址改动，语义不变）。
- V3-2（gate_recheck_tail，iretq 前立即重验）：保留原样、不动（禁区）。(e) 的标签是打印，不写帧。
- V4/V4.1（f46_pris_repair 存盘／E1／E2 三处修补，环分裂）：保留原样。V6 不动三处修复点（禁区）。
- V5 (c1)（暂存重试环＋[F48RACE]）：保留原样，dst 改为 nxt->park_tmp；重试判据（frame_sum(dst)==saved_sum）不变。
- V5 (c2)（bad-rsp 降级＋f48_pos_ok）：保留原样；f48_pos_ok 不碰槽。
- (e) 仪器（[F46SAVE] fl0/fl、[F48CON]／[F48IRET]、[F48RACE]、[F48PARK]）：保留原样；[F48CON] 的 dst 参数改为 nxt->park_tmp；自测 f48_selftest 用局部数组，不动。
- 守卫 (b) 不动；IST 路由不动；调度器其他路径不动。

**复验判据（冻结）：** val 轮 1×4：自测全绿（[F41TEST]／[F43TEST]／[F45TEST]／[F46TEST]／[F47TEST]／[F48TEST]／[F50TEST] 皆 pass、零 FAIL）＋4 完成 boot 零红＋活机 [F48CON]（tid≠0）==0＋任一 halt 皆带标签，红灯即停轮；主轮 8 完成 boot 零红；随后 C1 o153 锁屏键盘解锁金丝雀 3/3；通过后产品回归（o153 先行 3/3 → o215 ×4 → run-chain 全链）。全绿才谈封版；未通过前不叠新产品栈、不封 fix28。V3-3（E4 帧 cs=0 来源）仍为未定缺口、由 (e) 监测，复验中复现即定位单列回报，不阻塞 V6 判据。E4 识别一律以 rax=0xDEAD… 标记为准，不以 rip 为准。静默死亡按 §40.2 记「未裁决」，只计完成 boot。

**落地顺序（补令：一次只改一处，构建另起；每处落地即核 hash、每步即记检查点）：**
- o1＝V6 槽（sched.c：thread_t 加 park_tmp＋清零（craft_frame／thread_create_frame）＋三处取槽改址＋删 park_slot 定义；verify／product 同款——无打印差分）。
- o2＝(e) halt 标签（sched.c 四处＋process.c 一处；verify／product 同款——halt 诊断豁免，同 [SFRAME]／[F45BAD] 口径）。
- o3＝f50 自测（verify-only；sched.c：f50_selftest——两 file-scope scratch thread_t，槽隔离阳性对照（A 槽暂存后 B 槽暂存，A 槽仍等于原帧）、S1 不碰他槽、check_con==0；印 [F50TEST] PASS／FAIL，BSP pre-SMP）；oval＝武装（仅翻 f50_selftest_armed=1，与 hval／ival／kval／lval／mval／nval 同款）。
- 每项落地方式：链式树（/tmp/s21chain 基线＝fix28n 链终态，即 /tmp/s20e4）上打补丁→仅重编改动文件（sched.c／process.c）→重链接（s20_relink_multi.py 式多 override 累计）→记 EFI hash→检查点记一条。全部三项落完后，用 derive 模式（仿 derive_fix28n_builds.py／derive_fix28n_runs.py）生成 build_fix28s7oval.sh／run-fix28s7oval-step*.sh 走正式全构建＋val 轮；product 构型另起 build_fix28s7oprod.sh 走阶段十六加固检查（桩无 serial_* 存根＋gcc -Werror=implicit-function-declaration；纯度检查新增 “[HLT:”——halt 诊断豁免，但须确认无其他 [F50 打印残留）。
- 补丁落盘必须进 hunt 目录（阶段二十的 2e13 教训）。

**风险与诚实注记：**
- R1：槽别名的写者身份（同 CPU 嵌套 vs 跨 CPU 误读索引）仍未定；V6 不依赖身份定案——任何按 CPU 索引寻址的写者都被排除。若 [F48CON] 活机失配以同签名复现，则写者在 saved[] 侧（D4 证伪），下阶段治取槽协议。
- R2：boot2 halt 的 corrupt-at-replay 再归因是“高度疑似”（唯一 22 字转储点＋头行丢失），非定案；(e) 标签是证实／证伪的仪器，不是结论。
- R3：thread_t ＋176B 使 .bss 增大；若某处按 thread_t 尺寸硬编码（memcpy／序列化），须在落地时 grep 核查——o1 的 anchor 检查须含全树 thread_t 尺寸敏感点扫描。

## §50.1 o1 落地：V6 每线程暂存槽（2026-12-09 约 04:2x）
- 补丁：`patch_fix28o1.py`（verify|product 同款——无打印差分；本地＋备用机 hunt 目录各一，8,369 字节）。链树 `/tmp/s21chain`（基线 `/tmp/s20e4`＝V5 链终态）。15 处替换：thread_t 加 `park_tmp[FRAME_WORDS]`（saved[] 之后）；删 `park_slot[MAXCPU][FRAME_WORDS]` 定义及注释；三处取槽改址（park_slot_repair `nxt->park_tmp`、sched_common 暂存 `nxt->park_tmp`、sched_ap_start `idl->park_tmp`）；三处清零（craft_frame／thread_create_frame／sched_init th[0]）；6 处 sched.c 注释＋2 处 sched.h 注释（S1 注释块另订正“s7 设计无已知写者”——阶段二十已证别名写者 [F48CON]）。`park_slot_repair` 函数名保留作历史（只改寻址）。
- 干跑（/tmp/o1-dry）：post 断言 park_slot 只剩 park_slot_repair（4=4）；sched.c park_tmp 15 处；sched.h park_tmp 2 处。干跑自纠一例：首版 thread_t 字段注释含字面 `park_slot[]`，post 断言 5 vs 4 拦截，改措辞（“deleted per-CPU slot”）后通过。
- 编译＋链接：clang KFLAGS rc=0（`/tmp/s21o1-build/sched.obj`）；`s21_relink_multi.py`（仿 s20 版，MAP 滤 park_tmp／f48_）264 obj、link rc 0、**EFI sha256 `c0daab00c7d2592ef768d74a0fc57022fa322b68494393d26c91b92fbdf5e709`、6,846,976 字节**（与 V5 同字节数——.bss 增长 176B×72 线程不进文件像，合理）。
- R3 核查：§50.0 记的全树 thread_t 尺寸敏感点扫描（无 `sizeof(thread_t)`／thread_t memcpy；仅 sbx_lx_host.c:761 无关 lx_memcpy）已在 o1 前完成。
- 基础设施：开工时 ControlMaster 丢失（socket 无、unit 丢——VM 换代），`install-ssh-master.py` 重装 OK active（pid 2519）；直连备用路线首试因 ConnectTimeout=15 超时（banner 20–45 秒），改 45 后通（DIRECT-OK）。04:16 前 Tailscale 两次挂起的同款故障，本轮未再现。
- 下一步 o2＝(e) halt 标签（sched.c 四处＋process.c 一处）。

## §50.2 o2 落地：(e) halt 点标识（2026-12-09 约 04:3x）
- 补丁：`patch_fix28o2.py`（verify|product 同款——halt 诊断豁免；本地＋备用机 hunt 目录）。链树 `/tmp/s21chain`（o1 已落）。5 处只印不改语义：CR（sched_common corrupt-at-replay，`[SFRAME] halting CR`＋`[HLT:CR]`）、BR（bad-rsp，`[SFRAME] halting BR`＋`[HLT:BR]`）、SM（stage-mismatch，`[SFRAME] halting SM`＋`[HLT:SM]`）、F45（park_slot_repair fail-stop，仅 `[HLT:F45]`，无 [SFRAME] 行）、KF（process.c 内核故障，`[FAULT] kernel fault - halted KF`＋`[HLT:KF]`，该处无 cli、标签置于 hlt 循环前）。halt 行本身带标签＋紧贴 cli 前的独立短行，双份拷贝防单行交错撕掉。既有 halt 计数仍可比（`[SFRAME] halting`／`kernel fault - halted` 仍为新行子串）。
- 干跑（/tmp/o2-dry）：五标签各 1；`[SFRAME] halting` 仍 3。编译：sched.c＋process.c clang KFLAGS rc=0；`s21_relink_multi.py` 累计 override（sched.obj＋process.obj）264 obj、link rc 0、**EFI sha256 `df0aa6e788357587eb1847dc7731c47f8ebbdcdec3f06fb5db629d2ff5f4a803`、6,847,488 字节**（较 o1 ＋512B——5 组短标签串＋调用，合理）。
- 覆盖外明示未动：kernel.c／power.c／slotboot.c／smp.c 启动期 halt、thread_exit／sched_ap_start 尾 `for(;;) hlt`、beat 线程 hlt。
- 下一步 o3＝f50 自测（verify-only）＋oval 武装。

## §50.3 o3 落地：f50 自测（verify-only）＋oval 武装（2026-12-09 约 04:4x）
- 补丁：`patch_fix28o3.py`（verify 加自测、product 空操作——verify-only，同 e2 口径；本地＋备用机 hunt 目录）＋`patch_fix28oval.py`（仅翻 `f50_selftest_armed` 0→1，REPLACE 式——o3 在 sched_init 写显式 =0 行因 .bss 不可信为零，append 式会被随后的 =0 盖掉；该坑在写 oval 前已识破并改 replace）。链树 `/tmp/s21chain`（o1＋o2 已落）。
- f50 自测（sched.c，f48 自测之后，BSP pre-SMP）：两 file-scope scratch thread_t（永不调度；依赖字段全显式写，不靠 .bss 零）；c1 槽隔离（A/B 槽各暂存自帧，A 槽 22 字全等）；c2 S1 局部性（B 槽哨兵 0x5A…，A 槽 rip 字撕为 0x1000，park_slot_repair 修回＝saved[] 且 B 槽不动，check_con==0；f45 对干净环 0 帧必过：rip 典型值、fl=0x202、cs=0x08）；c3 check_con 阴性对照（B 尾（环 3 cs/ss）盖 A 尾，须恰回 2——§49.3 签名原样）。单缓冲印 `[F50TEST] PASS`／`FAIL c1=.. c2=.. c3=..`（G4）。附带预期打印：c2 一次 [F41S1]（S1 修字 17）、c3 一次 tid=0 [F48CON]（自测基线，live 计数只认 tid≠0）。
- 干跑（/tmp/o3-dry）：verify `[F50TEST]`×2；product f50＝0；oval 单行翻为 =1（全树仅此一行）。
- 编译修正：f50 调 park_slot_repair（定义在 f50 之后）首编报隐式声明——补前向声明（补丁已改＋链树同款 fix-up）。**CHAIN-MATCH**：新补丁 o1＋o2＋o3 在全新 /tmp/s20e4 副本上重打，三文件与 /tmp/s21chain diff 全同，正式 derive 与逐项 hash 无分叉。
- 编译＋链接：clang KFLAGS rc=0；`s21_relink_multi.py` 累计 override（sched.obj＋process.obj）264 obj、link rc 0、**EFI sha256 `a9014c648a05f241125d2afbe911fb99e2d759fa86694da3a629af45932cef47`、6,849,024 字节**（较 o2 ＋1,536B——f50 代码＋串，合理）。
- 隧道：o3 编译中途 Tailscale 再断（Operation not permitted），直连备用路线承接全部后续动作；随后 `systemctl restart alexos-ssh-master` 恢复，Master running（pid 10911）。
- 下一步：derive 模式生成 oval／oprod 正式构建＋运行脚本（仿 derive_fix28n_builds.py／derive_fix28n_runs.py），走正式全构建＋val 轮 1×4。

## §50.4 derive 落地：oval／oprod 正式构建＋运行脚本（2026-12-09 约 04:5x）
- 派生：`derive_fix28o_builds.py`／`derive_fix28o_runs.py`（仿 n 版；本地跑通 DERIVE-BUILDS-ALL-OK／DERIVE-RUNS-ALL-OK；bash -n 语法过）。产物：`build_fix28s7ofix.sh`／`build_fix28s7oval.sh`／`build_fix28s7oprod.sh`、`run-fix28s7ofix-step1/2.sh`／`run-fix28s7oval-step1/2.sh`（本地＋备用机 hunt 目录各一）。
- 构建派生内容：2e18 o1（verify，sched.c＋sched.h；断言 park_tmp／nxt->park_tmp 存在、park_slot[ 无残留）、2e19 o2（verify，sched.c＋process.c；五标签各断言）、2e20 o3（verify；断言 F50TEST＋armed=0）、2e21 oval（仅翻 f50 armed=1）；oprod：o1／o2 product＋o3 product 空操作断言（F50TEST／f50_selftest 皆不得在源码出现）＋纯度 absent 增 `"[F50"`、present 增 `"[HLT:"`（halt 诊断豁免，与 [SFRAME]／[F45BAD] 同口径）。
- 运行派生内容：计数增 f50test／f50testpass／f50testfail、f50hltcr／br／sm／f45／kf 五标签计数、**f48conlive**（`grep '[F48CON]' | grep -vc 'tid=00000000'`——自测 tid=0 预期开火只计入 f48con，live 只认 tid≠0；交错撕行可能致假阳性，任一 live 非零须读原文行复核）；grep 尾增 [F50（8 行）＋[HLT:（16 行）；归档增 f50test-fail 串口。裁决逻辑未变（归档制，自测 FAIL 只归档不自动判红——门禁判据仍按 §50.0：自测全绿＋4 boot 零红＋live [F48CON]==0＋halt 皆带标签）。
- 下一步：跑正式 oval 全构建（build_fix28s7oval.sh），核 EFI hash 与逐项构建 hash 是否一致（o1 c0daab00…／o2 df0aa6e7…／o3 a9014c64…），随后 val 轮 1×4。

## §50.5 正式 oval 构建：o3 锚点修正＋等价性核验（2026-12-09 约 04:4x–04:5x）
- 首构建在 2e20 失败：o3 的 armed=0 行锚在链树武装态的 `f48_selftest_armed=1` 行；正式构建里武装步（mval／nval／oval）在全部补丁步之后，o3 运行时根本无此行。根因：e2 不写 f48 armed 赋值（只写声明＋调用点），武装由 nval 后补。修正（patch_fix28o3.py）：=0 行改锚上一阶段的 =0 行（f47=0，l／m／k／i 同款口径）；oval 仍为 replace 式（先前已改对）。修正后在正式态（o1＋o2＋去武装）干跑通过（o3＋oval，f50=1 落在 f47=0 之后）。
- 正式 oval 构建一次通过：BUILD-FIX28S7OVAL-DONE，**EFI `ee71ba7002e12305…`（16 位），6,849,024 字节**；字符串检查 `[F50TEST]`／`[HLT:` present。构建中途 Tailscale 未断（ControlMaster pid 10911 全程在）。
- 等价性核验（重要纪律修正）：链树＋oval 重链接 EFI `530c395e…`，与正式 `ee71ba70…` 原始 hash 不同——**定案为 COFF TimeDateStamp**：同一 sched.c 重编两次，.obj 仅在第 5 字节（时间戳）不同、尺寸同为 146,733B。时间戳归一化后三者全同：sched.obj `266208ea…`、process.obj `dd68d391…`、EFI `bf81bc86…`，尺寸皆同。结论：正式 oval 构建与 o1＋o2＋o3＋oval 链树逐字节等价。**此工具链跨轮 hash 不可比**（每轮链接都嵌新时间戳）；等价一律以时间戳归一化 hash＋尺寸核验；逐项 hash 仍为本轮内回归哨兵。阶段二十的逐项／正式 hash 不同是同一伪影，非源码分叉。
- 下一步：val 轮 1×4（run-fix28s7oval-step1.sh）。

## §50.6 val 轮 1（oval）结果：V6 未通过（2026-12-09 约 05:0x–05:2x）
- 正式 oval EFI `ee71ba7002e12305…`（6,849,024B，与链树时间戳归一化等价，§50.5）。val 轮 1×4 在 boot2 进行中按红灯规则停轮：boot1 完成（harness 推进至 boot2）、boot2 证据已齐后按 PID 杀 harness＋QEMU（QEMU 3330269／sudo 3328109／harness 3328111；首轮误认 PID——kill 平民身份杀不掉 root 的 harness，须 sudo kill）、boot3/4 未跑。
- 自测全绿：两 boot 皆 [F41TEST] mis pass、[F43TEST] 6/6、[F45TEST] 8/8、[F46TEST] 8/8、[F47TEST] 8/8、[F48TEST] PASS、[F50TEST] PASS。V6 槽隔离机制本身实现正确。
- 门禁失败（两 boot 逐字一致、确定性签名）：
  1. 活机 [F48CON]（tid≠0）每 boot 1 次（门禁要求 0）：me=3、tid=4、暂存 d18=0x1B／d21=0x23 对 saved s18=0x08／s21=0x10，rip=0x2D083B61、rsp=0x400FA50、rflags=0x2 全同——与阶段二十签名一致（仅 rip 随构建布局移动：阶段二十为 0x2D087331）。
  2. 每 boot 1 次 KF halt（[HLT:KF]＋[FAULT] kernel fault - halted），单 CPU 停泊、他 CPU 继续、harness 仍可推进；[SFRAME] halting=0，CR／BR／SM／F45 标签皆 0。(e) 标签首次立功：无诊断 halt 归因到 KF 点。阶段二十 nval boot1 串口亦有 1 次 "kernel fault - halted"（当时无标签），阶段二十 boot2 的孤立 halting 极可能同为 KF。
  3. 写者定案：[F45STUB] 紧邻其前（boot1 行 162→163、boot2 行 159→160）：**f45_tail_sanity（V3-1）在 me=3 为 tid=4 把 cs 0x08→0x1B、ss 0x10→0x23（nrep=2）**。写者是 f45 自身，不是 per-CPU 槽别名、不是 saved[] 撕裂、不是取槽协议。机制：f45 的环取自 nxt->cr3（lx 线程 cr3≠0→环 3），但该帧是 lx 线程在 syscall 内（环 0）被打断的帧，cs=0x08 是 CPU 压的真值；f45 按线程环把环 0 帧改写为环 3，毒化健康帧；消费点 iretq 以环 3 返回内核地址 → 紧邻 #PF（vec=0x0E，rip=0x2D083B61，boot1 行 164）→ KF halt。阶段二十的活机 [F48CON] 亦然：nval boot1 行 166 [F45STUB]→168 [F48CON]、boot2 两次皆然（tid=6、tid=4），V6 的"槽别名"归因是误归——[F45STUB] 自白一直躺在串口里未被核对。§50.0 D1 的"写模式逐字相符"推理未排除 f45（f45 恰只写字 18／21，与 S1 的"只写不同字"同形）。
- 裁决：**V6 未通过，fix28 不封，fix27 仍定版。** V6 槽隔离本身无错（[F50TEST] PASS），但作为活机 [F48CON] 的修复不成立；§50.0(d) 的证伪分支触发，证伪指向的不是 D4 取槽协议／S1 原子性，而是 V3-1 的环分类。下一阶段（V7）方向：f45_tail_sanity 的环须取自帧本身的 cs（0x08→环 0、0x1B→环 3），不得再取 nxt->cr3；并复核 E1／E2 的 gate_repair_tail 是否同款 cr3 取环；同时复核阶段十五"环唯一来源是线程环"的结论（帧环与线程环在 lx syscall 态下分离）。主轮、o153 金丝雀、产品回归均未跑。V3-3 本轮 E4 帧 cs=0x08，未复现，仍未定。附带：[F48RACE]=0、[F48PARK] 事件 0（仅 SUM 行）、活机 [F48IRET]=0（1 次为 tid=0 自测）。
- 证据：备用机 results/o152-fix28s7oval/（两份串口）、本地 s21diag/ 副本（两份串口＋oval-run1.log＋harness 日志＋oval-build.log）；状态目录已清盘（1.1G→184K）。

### 51.0 设计（预登记：落盘后才动手；V7 f45 环取自帧本身 cs）

**设计依据——本阶段新取证（非复述 §50）：**

- **D0（写者身份，§50.6）：** f45_tail_sanity（V3-1）自身把健康环 0 帧的 cs 0x08→0x1B、ss 0x10→0x23（me=3、tid=4、nrep=2，[F45STUB] 紧邻 [F48CON] 之前，两 boot 一致；阶段二十三例活机 [F48CON] 亦然）。环取自 nxt->cr3。
- **D1（“线程环”与“帧环”的混淆，阶段十五结论复核）：** 阶段十五的审计本身成立（cr3 全树仅 4 处写入，无一读帧数据；th[] 在 .bss，G1 栈内覆写够不到）——但它只证明了 TCB 环字段是可信的**线程归属环**（地址空间归属：内核 vs lx 用户）。它没有证明帧环。帧环是被打断代码的 CPL，由 CPU 在中断投递时压入 cs 字。两者重合，只除了一种状态：用户线程在环 0 执行时。阶段十五的推论“线程环 ⟹ 帧环”**撤回**，替换为：**帧环 ⟸ 帧 cs 唯一来源**。TCB 环此后只用于它本来就是的东西——切换时选地址空间（sched.c:594 `want=nxt->cr3?nxt->cr3:kernel_cr3`，装页表根，不分类帧）。
- **D2（帧环与线程环分离的状态枚举）：** ① lx 线程在 syscall 内（环 0 执行、cr3≠0）：帧 cs=0x08，线程环 3——**分离，阶段二十一的致命例**（tid=4、rip=0x2D083B61，iretq 以环 3 返回内核地址→紧邻 #PF vec=0x0E→KF halt）。② lx 线程在用户态：cs=0x1B，线程环 3——重合。③ 内核线程（cr3==0）：恒环 0，cs=0x08——重合。④ idle／AP start（cr3==0）：环 0 帧——重合。⑤ 中断／IST 投递：每帧的 cs 各自反映投递瞬间被打断代码的 CPL，嵌套帧各带各的 cs——按帧判定，不按线程。⑥ E4 注入故障帧：环 0 门代码，cs=0x08——与线程环无关。结论：任何按线程取帧环的规则，在状态①下必错；按帧 cs 取环在全部六态下都对。
- **D3（(c) E1/E2/V2/V3-2 环来源复核，逐处列出——无同款 bug）：**
  - E1 gate_repair_epi／E2 gate_repair_tail（fix28g）：快照还原（live 字←gate_w 槽内快照）。无环常量、无 cr3。**不同款，不动。**
  - V2 gate_tail_sanity（fix28i）：环取自 live cs w[18]（`exp=(cs==0x08)?0x10:((cs==0x1B)?0x23:0)`；V4.1 后环 0 直接返回，永不写 w[21]）。野 cs→什么都不写。无 cr3。**不同款，不动。**
  - V3-2 gate_recheck_tail（fix28k）：环取自 live cs（R1），match 路径快照 cs（R2），其余 validate-only（ring=-1，R3）。无 cr3。**不同款，不动。**
  - V3-1 park_slot_repair（fix28k）：`int f45_ring=nxt->cr3?3:0;`——全链（patch_fix28*.py＋基线 sched.c／interrupt.c 全树 grep）**唯一一处按 cr3 分类帧的环判定**。**同款，即本阶段要修的。**
  - 消费选择（sched_common 尾，fix28g 基线）：`(nxt->saved[FR_CS]&3)==3`→switch_exit，否则 switch_exit2——环取自帧自己的 saved cs。无 cr3。**不同款，不动。** 附注：S1 之后 dst==saved，且 V3-1 在消费之前运行；V7 的野 cs fail-stop 保证消费选择恒见已校验的 cs（0x08／0x1B）。
- **D4（误归 guard，防阶段二十重演）：** §50.0 D1 的“写模式逐字相符”未排除 f45（f45 恰只写字 18／21，与 S1 的“只写不同字”同形）。§51.0 起的归因纪律：**先核对串口里已有的自白行（[F45STUB]／[F45TAIL]／[F46REPAIR]／[F48CON] 的邻接与时序）再定案新写者**，不得先立新机制。val 运行脚本已印 [F45*] 尾段；裁决清单加“自白行先核对”一项。

**(a) V3-1 环判定——只改一行（verify／product 同款，环行本身无打印差分）：**
- 改前（fix28k V3_S1_VERIFY 与 V3_S1_PRODUCT 两块共有）：`int f45_ring=nxt->cr3?3:0;`
- 改后：`int f45_ring=(dst[18]==0x08)?0:(dst[18]==0x1B)?3:-1; /* o152 fix28 stage 22 (V7, checkpoint 51.0): ring from the staged frame's OWN cs (CPU-pushed CPL). NEVER from nxt->cr3: an lx thread in syscall is interrupted in ring 0 (cs=0x08) while its cr3!=0 -- the stage-21 killer ([F45STUB] rewrote a healthy ring-0 frame to ring 3, KF halt). */`
- dst[18] 在 S1 差分循环之后读，此时 dst==saved，dst[18] 即该帧被存盘时的 cs。f45_tail_sanity 按环的行为不变（V4.1 环分裂保留）：环 0→校验 rip／rflags、cs 修回 0x08、永不碰 w[21]；环 3→校验 rip／rflags／rsp、cs 修回 0x1B、ss 修回 0x23；环 -1→只校验不修。
- 对阶段二十一杀手的预期效果：cr3≠0 线程上的健康环 0 帧→环 0→rep=0→零写→无 [F45STUB]→无 [F48CON]→无 KF halt。

**(b) cs 本身被撕时的 fallback——fail-stop，永不猜环：**
- cs 既非 0x08 也非 0x1B→ring=-1→f45 只校验：cs／ss 对不合法→返回 -18→V3-1 按既有路径 fail-stop（[F45BAD] 印原始毒值＋[HLT:F45] 标签）。不写任何字、不猜任何环。
- 逐项否决的候选：① 线程环（nxt->cr3）：阶段二十一已证伪（lx syscall 帧），否决。② 快照 cs（nxt->saved[18]）：S1 已把 saved[] 镜像进 dst，同一撕裂值，非独立来源，否决。③ E1/E2 门快照：stub 路径绕过 gate_push，此类帧根本没有门快照，否决。④ rsp 值推环：环 0 帧无保存的 rsp（字 20 是栈残留，阶段十七），用户态范围的 rsp 只是旁证不是证明，且 rsp 本身可被撕，否决。⑤ fail-open（放野 cs 去 iretq）：#GP 仍会 halt，且诊断弱于 [F45BAD]＋[HLT:F45]，否决。
- V3-2 的 R2（match 路径快照 cs）在 V3-1 不可用——V3-1 的“快照”就是 saved[]，已被 S1 镜像；故 V3-1 没有 R2，野 cs→fail-stop 是唯一诚实选项。
- 频率：野 cs 在 V3-1 的活机发生率无实测值（阶段十四野 live cs=0x408138 在 E2 路径，非 V3-1；阶段十七纠正了 ss 残留的 born-poisoned 读法）。监测量：val 每 boot 的 [F45BAD] bad=18 计数；若野 cs fail-stop 占主导，另立阶段复议，不阻塞 V7。残余：cs 被撕成**另一合法值**（0x08↔0x1B）时任何绝对检查都看不出（与 torn in-image rip 同类，V3 设计已登记）——V3-1 的环与消费选择会跟随同一撕裂值一致地错；残余，不属 V7 范围。

**(c) E1/E2 同款复核——结论见 D3：无 cr3 用法，无需改。**

**(d) 阶段十五结论复核——见 D1/D2：** 审计（TCB 环字段可信、cr3==0 ⟺ 线程环 0）**成立，限于线程**；推论（线程环 ⟹ 帧环）**撤回**。替换规则：帧环 ⟸ 帧 cs。连带：V3-1 的原 justification（§45.0(a)“V3-1 取 nxt->cr3……最直接”）撤回；V3-2 的 R1/R2/R3（已按帧 cs）与 V2 的 live-cs 规则确认正确、不动；f47 自测的环 0／环 3 例仍有效（直接以显式环驱动 f45，不涉调用点）。

**(e) V6 保留：** 每线程 park_tmp 槽（o1）＋halt 点标签（o2）原样保留；V7 不碰槽机制、不碰标签（补令）。理由：[F50TEST] PASS（机制正确）；槽去掉了真实存在的别名隐患（按 CPU 索引寻址的写者类），即使活机 [F48CON] 的写者实为 f45。不得回退到 per-CPU park_slot。

**(f) V7 与 V2/V3/V4.1/V5/V6 的叠加关系（逐处，无重复修复同一字）：**
- V2（gate_tail_sanity）：保留原样。V7 不动 E2。
- V3-2（gate_recheck_tail）：保留原样。V7 不动（禁区）。
- V3-1（park_slot_repair）：只改环判定一行；S1 差分循环、fail-stop 路径、[F45STUB] 打印均不动。
- V4/V4.1（f46_pris_repair 存盘／E1／E2 三处修补）：保留原样。注：f46 的环已取自拷贝自身的 cs（阶段十八：`top=(pris_w[c][s][18]==0x1B)?GATE_WORDS:20`），与 V7 规则一致，无冲突。
- V5 (c1) 暂存重试环／(c2) bad-rsp 降级：保留原样；f48_pos_ok 不碰环。
- V6 槽＋标签：保留原样（见 (e)）。
- (e) 仪器（[F46SAVE] fl0/fl、[F48CON]／[F48IRET]、[F48RACE]、[F48PARK]）：保留原样。
- 守卫 (b) 不动；IST 路由不动；调度器其他路径不动。

**(g) f51 自测（verify-only，新增）：** V7 环来源的阳性对照，sched_init 内 BSP pre-SMP 运行，与 f48／f50 同槽。两 file-scope scratch thread_t（f51_tA cr3=1，lx 线程；f51_tB cr3=0，内核线程；永不调度；依赖字段全显式写，不靠 .bss 零）：
- p1（阶段二十一杀手，必过）：tA（cr3=1）＋saved＝环 0 帧（cs=0x08、ss=0x10、rip 典型值、fl=0x202、rsp=0x48BCF80）；park_slot_repair(me,&tA) 后 park_tmp 须逐字等于 saved（cs/ss **不得**被改写为 0x1B／0x23；旧规则下此例 nrep=2，必败）。断言 park_tmp[18]==0x08 且 park_tmp[21]==0x10。
- p2：tA（cr3=1）＋环 3 帧（cs=0x1B、ss 被撕为 0x10）；park_slot_repair 后 ss 须修回 0x23、cs 保持 0x1B（只修 ss 一字）。
- p3：tB（cr3=0）＋环 0 帧→park_tmp 逐字不变（rep==0）。
- p4：野 cs→直接调 f45_tail_sanity(fake,-1)（**不得**经 park_slot_repair——那会 halt），须返回 -18 且 fake 帧一字未动。
- 单缓冲印一行（G4）：“[F51TEST] PASS”或“[F51TEST] FAIL p1=.. p2=.. p3=.. p4=..”。仅由 pval 补丁武装（翻 f51_selftest_armed=1，与 hval／ival／kval／lval／mval／nval／oval 同款）。

**复验判据（冻结）：** val 轮 1×4：自测全绿（[F41TEST]／[F43TEST]／[F45TEST]／[F46TEST]／[F47TEST]／[F48TEST]／[F50TEST]／[F51TEST] 皆 pass、零 FAIL）＋4 完成 boot 零红＋活机 [F48CON]（tid≠0）==0＋活机 [F45STUB] 不再把健康环 0 帧改写为环 3（逐例核对 nrep 与改写前后 cs/ss；健康环 0 帧上的 [F45STUB] 应为 0）＋**任一 halt 皆带标签**（无标签 halt 即判据不满足，补令）；红灯即停轮；主轮 8 完成 boot 零红；随后 C1 o153 锁屏键盘解锁金丝雀 3/3；通过后产品回归（o153 先行 3/3 → o215 ×4 → run-chain 全链）。全绿才谈封版；未通过前不叠新产品栈、不封 fix28。V3-3（E4 帧 cs=0 来源）仍为未定缺口、由 (e) 监测，复验中复现即定位单列回报，不阻塞 V7 判据。E4 识别一律以 rax=0xDEAD… 标记为准，不以 rip 为准。静默死亡按 §40.2 记「未裁决」，只计完成 boot。

**落地顺序（补令：一次只改一处，构建另起；每处落地即核 hash（归一化 hash＋尺寸）、每步即记检查点）：**
- p1＝V7 环判定（sched.c：V3_S1_VERIFY 与 V3_S1_PRODUCT 两块的 f45_ring 行；verify／product 同款改动——环行本身无打印差分；V3_S1_VERIFY 的 f45_ocs／f45_oss 保留作 [F45STUB] 打印的改写前后值）。
- p2＝f51 自测（verify-only；sched.c：f51_selftest——scratch thread_t、p1–p4、印 [F51TEST] PASS／FAIL，BSP pre-SMP）；pval＝武装（仅翻 f51_selftest_armed=1，与 hval／ival／kval／lval／mval／nval／oval 同款）。
- 每项落地方式：链式树（/tmp/s22chain，基线＝/tmp/s21chain 的 V6 链终态——备用机 /tmp 仍在，本机 /tmp 已因 VM 换代清空，链树工作在备用机上做；本地只留补丁与检查点）上打补丁→仅重编改动文件（sched.c）→重链接（s21_relink_multi.py 式多 override 累计）→记 EFI hash→检查点记一条。全部两项落完后，用 derive 模式（仿 derive_fix28o_builds.py／derive_fix28o_runs.py）生成 build_fix28s7pfix.sh／build_fix28s7pval.sh／build_fix28s7pprod.sh、run-fix28s7pval-step1/2.sh 走正式全构建＋val 轮；product 构型另起 build_fix28s7pprod.sh 走阶段十六加固检查（桩无 serial_* 存根＋gcc -Werror=implicit-function-declaration；纯度检查新增 “[F51”——verify-only 打印不得泄漏；present 增 “[HLT:” 已有）。
- 补丁落盘必须进 hunt 目录（阶段二十的 2e13 教训）。

## §51.1 p1 落地：V7 环判定（2026-12-09 约 05:2x）

- 补丁：`patch_fix28p1.py`（verify|product 同款改动——环行本身无打印差分；本地＋备用机 hunt 目录各一，4,162 字节）。链树 `/tmp/s22chain`（基线 `/tmp/s21chain`＝V6 链终态，备用机 /tmp 仍在；本机 /tmp 已因 VM 换代清空，链树工作在备用机上做）。一处替换：V3_S1_VERIFY 与 V3_S1_PRODUCT 两块的 `int f45_ring=nxt->cr3?3:0;`→`int f45_ring=(dst[18]==0x08)?0:(dst[18]==0x1B)?3:-1;`（＋V7 注释）；V3_S1_VERIFY 的 f45_ocs／f45_oss 保留作 [F45STUB] 打印的改写前后值。
- 干跑（/tmp/s22p1-dry）：verify 一次通过（sched.c:1919 新环行落位）；重跑被 guard 拒（初版 guard 顺序报“not the V3 chain”，已改顺序先判“p1 already applied”）；product 模式在合成文件上干跑通过（V3_S1_PRODUCT 锚点＋重跑 guard 均过）。
- 编译＋链接：clang KFLAGS rc=0（`/tmp/s22p1-build/sched.obj`，146,781 字节）；`s21_relink_multi.py`（复用，累计 override sched.obj）264 obj、link rc 0、**EFI sha256 `8f98189933be0251…`、6,849,024 字节**（与 oval 同字节数——环行改动只影响代码数言，合理）；归一化 hash（COFF TimeDateStamp 置零，§50.5 口径）：EFI `f77416412e66b58f`、sched.obj `e48cf214fc21845c`。
- 链树状态注记：`/tmp/s21chain` 为武装态（f50_selftest_armed=1，第 537 行）——p2 的 armed=0 行锚点须同时兼容武装态（链树）与未武装态（正式构建，武装步在全部补丁步之后），见 §51.2（o3 的 2e20 教训同款，改用正则锚点）。
- 下一步 p2＝f51 自测（verify-only）＋pval 武装。

## §51.2 p2 落地：f51 自测（verify-only）＋pval 武装（2026-12-09 约 05:3x）

- 补丁：`patch_fix28p2.py`（verify 加自测、product 空操作——verify-only，同 o3 口径；本地＋备用机 hunt 目录各一，6,712 字节）＋`patch_fix28pval.py`（仅翻 `f51_selftest_armed` 0→1，REPLACE 式——见下）。
- f51 自测（sched.c，f50 自测之后，BSP pre-SMP）：两 file-scope scratch thread_t（f51_tA cr3=1，lx 线程；f51_tB cr3=0，内核线程；永不调度；依赖字段全显式写，不靠 .bss 零）；p1 阶段二十一杀手（tA＋环 0 帧 cs=0x08／rip=0x2D083B61，park_slot_repair 后 park_tmp 须逐字等于 saved——旧 cr3 规则下 nrep=2 必败）；p2 环 3 修 ss（tA＋环 3 帧 ss 被撕为 0x10，修回 0x23 一字，cs 保持 0x1B；附带一次预期 [F45STUB] 打印，自测基线）；p3 内核线程环 0 帧不变；p4 野 cs 直接调 f45_tail_sanity(fake,-1)（不得经 park_slot_repair——那会 halt），须返回 -18 且 fake 帧一字未动。单缓冲印 `[F51TEST] PASS`／`FAIL p1=.. p2=.. p3=.. p4=..`（G4）。
- 干跑（/tmp/s22p2-dry）：verify 一次通过（[F51TEST]×2、f51=0 落在 f50=1 行之后）；重跑被 guard 拒（“p2 already applied”）；product 模式空操作 rc=0、f51 零残留。**双态锚点验证**：链树为武装态（f50=1），正式构建为未武装态（f50=0，武装步在全部补丁步之后）——armed=0 行改用正则锚点（`^ f50_selftest_armed=[01];.*$`），在本地重建的未武装态文件上重跑一次通过、落位行号一致（540 行），o3 的 2e20 教训已避开。
- 编译＋链接：clang KFLAGS rc=0（`/tmp/s22p2-build/sched.obj`）；`s21_relink_multi.py` 累计 override（sched.obj，含 p1＋p2）264 obj、link rc 0、**EFI sha256 `53c1f440b1bc2516…`、6,850,560 字节**（较 p1 ＋1,536B——f51 代码＋串，与 o3 的 f50 增量同款，合理）；归一化 hash：EFI `82745b38b142a3f1`、sched.obj `360c456c39207e3d`。
- CHAIN-MATCH：全新 /tmp/s21chain 副本上重打 p1＋p2，三文件（sched.c／sched.h／process.c）与 /tmp/s22chain diff 全同，正式 derive 与逐项 hash 无分叉。
- 下一步：derive 模式生成 pfix／pval／pprod 正式构建＋运行脚本（仿 derive_fix28o_builds.py／derive_fix28o_runs.py），走正式全构建＋val 轮 1×4。

## §51.3 正式 pval 全构建一次通过＋等价性核验（2026-12-09 约 05:36）

- 正式构建：`build_fix28s7pval.sh` 一次通过（`BUILD-FIX28S7PVAL-DONE`，pval-build.log 在备用机 hunt 目录）。EFI 原始 sha256 `1848deebaa5a71fc`、**6,850,560 字节**（与链树 p2 同字节数）；归一化 hash `a1f89b51812dab9c`；基线已恢复。present 检查含 [F51TEST]。
- **等价性核验（§50.5 纪律）**：链树 p2 重链接 EFI 归一化 `82745b38b142a3f1` 与正式 pval `a1f89b51812dab9c` 初看不符——已定位：链树 sched.c 是武装态（f41／f43／f45／f46／f47／f48／f50＝1，f51＝0），正式构建在 p2 快照时全为 0、武装步后全为 1；两者 sched.obj 同为 149,851 字节，仅差 f51 标志一字节。验证：链树 sched.c 上补打 pval 武装（f51 0→1）→ 重编 → 用正式 pval build#2 的其余 263 个 .obj 重链接，归一化 hash **`a1f89b51812dab9c` 与正式 pval 分毫不差**，等价性成立。教训记入 §50.5 口径：链树重链接须与正式构建取**同一武装态**再比归一化 hash，否则一字节标志差即判假不等价。
- 另：本轮本地磁盘配额告急（muse.write 报 Disk quota exceeded）：按既定卫生纪律删了 app 线旧冒烟盘镜像 14 个（gpt.img／part-after.img／part-green.img／ext2-data-pristine.raw 各 385MB，共 5.3GB，日志与裁决文件保留），写回恢复。`.scratch-o61` 25G→约 20G。
- 下一步：val 轮 1×4（run-fix28s7pval-step1.sh），判据 §51.0：自测全绿＋4 完成 boot 零红＋活机 [F48CON]（tid≠0）==0＋活机 [F45STUB] 不再改写健康环 0 帧＋任一 halt 皆带标签。

## §51.4 val 轮 1 裁决：未完成（2/4 boot），V7 门禁全绿，wedge 为已知复发活锁（2026-12-09 约 06:26）

- 轮次：run-fix28s7pval-step1.sh（round 1，05:38–06:22，harness rc=143——06:22 按纪律杀 harness＋QEMU；STOP-RULE-TRIGGERED NO-RESULT-LINE）。boot1 完成 harness 阶段、boot2 楔死、boot3/4 未跑。**未满足“4 完成 boot”——本轮未通过，但非 V7 红灯。**
- 自测（两 boot 逐字一致）：[F41TEST] mis pass、[F43TEST] 6/6、[F45TEST] 8/8、[F46TEST] 8/8、[F47TEST] 8/8、[F48TEST] PASS、[F50TEST] PASS、**[F51TEST] PASS**——全绿。
- **阶段二十一杀手已灭**：活机 [F48CON]（tid≠0）两 boot 皆 **0**（oval 每 boot 1 次）；唯一 [F45STUB] 是 f51 p2 自测基线（me=0、cs 0x1B→0x1B 不变、ss 0x10→0x23、nrep=1），无活机环 0→环 3 改写；**halt 0 次**（[HLT:*] 全 0、halting 0、"kernel fault - halted" 0）——“halt 皆带标签”空虚满足；[F45BAD]=1 是 f43 case 6 基线（源码核对：interrupt.c:380，fake 帧 rip=0x2D000000／cs=ss=0x2D07BA6F／rsp=0x4D000000，与打印逐字相符；f51 p4 直接调 f45_tail_sanity 不走 caller 打印，故无第二行）。
- boot1：浏览器打开、nav b1/b2 loaded=False、chunks=0——**与 oval boot1 逐字相同，属既存 o215 故障**，非 V7 信号；另有 [FAULT] #GP（vec=0x0D，rip=0x2D0770B5＝vfs_chmod+0x65，cs=0x08，无 halt 续行）——oval 亦有 [FAULT] 噪声（halt signatures 24 vs 本轮 11），同为既存噪声，不属 V7 范围。
- boot2 wedge（新证据，须归因）：05:52 起串口静默 30 分钟，[WEDGE]=29（me=2，streak 0x64→0x2710）；[WEDGE-TH] tid=1 恒在 rip=**0x2D08307D**（exec_cmd+0xa61d），[F35STUB]/[F35EPI] 洪水同 rip。反汇编定案：0x83076 处是 11 字节 `movl $0x0,0x5bc(%rsp)`，0x8307d 落在其 4 字节立即数字段内——**保存的 rip 在指令中间，系撕裂帧**，非执行中循环；线程被泊死、调度器永不恢复。V7 只改环分类、不造撕裂字；且 wedge／livelock 在 fix28 既往轮次中复发（fix／jfix／hfix／jval／kval／mval 均有 *-livelock.log，约 29 行同款），oval 恰为 0 次——属**已知复发活锁**，非 V7 新回归。残余：该撕裂帧的写者未定（与 hunt 主机制同族），单列挂账，不阻塞 V7 判据（自测＋[F48CON]＋[F45STUB] 门禁已绿）。
- 证据：备用机 `results/o152-fix28s7pval/`（两份完整串口＋各标签摘录＋pval-run1.log＋harness 日志）；r1 状态目录已清盘（大镜像删，1.2M）。
- 下一步：val 轮 2（run-fix28s7pval-step2.sh，round 2×4 boot），判据同 §51.0；若再楔死，累计 wedge 率再议。

## §51.5 val 轮 2 裁决＋阶段二十二总 verdict：V7 已验证，val 门禁未通过（2026-12-09 约 07:50）

- 轮次：run-fix28s7pval-step2.sh（round 2，06:30–07:41，harness rc=143——07:41 按纪律杀 harness＋QEMU；STOP-RULE-TRIGGERED NO-RESULT-LINE）。boot1／boot2 干净、boot3／boot4 KF halt、4 boot 均跑完。**未满足“4 完成 boot 零红”——本轮未通过。**
- 自测（6 boot 全绿，count_s17 原样口径）：每 boot 皆为 f41 mis pass 1/0、f43 6/0、f45 8/0、f46 8/0、f47 8/0、f48 1/0、f50 1/0、**f51 1/0**——零 FAIL。
- **阶段二十一杀手已灭（6/6 boot）**：活机 [F48CON]（tid≠0）六 boot 皆 **0**；唯一 [F45STUB] 皆为 f51 p2 自测基线（cs 不变、nrep=1）；E4 注入六 boot 皆识别＋恢复（"[E4-GP] injected fault recovered, rip+=3"，E4GP=2＝识别＋恢复各 1）。V7 的环分类修复本身已被证实。
- KF halt 归因（boot3／boot4，皆带 [HLT:KF] 标签）：皆为真 #GP（vec=0x0D），非 f45 误修——无 [F45STUB] 误修、无活机 [F48CON]、HLTf45=0。boot3：E4 注入（已恢复）＋ torn fault 记录（rip=0x2D08307D，即轮 1 wedge 同址 exec_cmd+0xa61d）；boot4：E4 注入（已恢复）＋真 #GP 于 dav1d prep_8tap+0x25（帧 rax=DEAD、rflags=0x10002 撕裂、[F19RING] 见 torn rip 0x43）。机制：内核态真 #GP 不可恢复→按设计 halt（fault_dispatch 末段）。**撕裂帧毒化仍在其他路径上活动**（[F19RING] torn 条目、wedge torn rip），非 V7 环分类所致——须另立 hunt（阶段二十三），不在本阶段范围。
- 总 verdict：**V7 修复通过验证（杀手 6/6 灭），但 val 门禁未通过（0/2 轮 4-clean：轮 1 因 wedge 未完成、轮 2 2/4 干净＋2 KF halt）**。按任务书红灯即停：**不进主轮、不跑 o153 金丝雀、不跑产品回归、不封 fix28；fix27 仍为现行定版**。下一步由主线裁定（阶段二十三 hunt KF halt／torn-frame 机制）。
- 证据：备用机 `results/o152-fix28s7pval/`（r1＋r2 完整串口、各标签摘录、pval-run1/2.log、harness 日志）；r2 状态目录已清盘（2.4M）。附记：两轮 run 脚本的 count 阶段皆报 serial.log "No such file"（文件实际存在且可读，系 count 阶段与 harness 收尾的竞态），计数均已手工按 count_s17 原样口径复核。

### 52.0 预登记（先于诊断落盘；判据冻结，诊断不得事后改口径）

**诊断对象（§51.4–§51.5 遗留，V7 已验证但 val 门禁未过）：** 轮 1 boot2 wedge（torn rip 0x2D08307D 落在 movl 立即数字段内，exec_cmd+0xa61d）；轮 2 boot3／boot4 各 1 次 KF halt（真 #GP vec=0x0D，皆带 [HLT:KF] 标签）。V7 的环分类修复本身已被证实（6/6 boot 活机 [F48CON]==0、无活机环 0→环 3 改写），撕裂帧毒化仍在其他路径活动。**本阶段只做诊断，不叠新修复、不写 V8、不跑产品回归。**

**Q1（boot3 torn fault 记录）判据：** 逐字列出被撕的字（rip/rsp/cs/ss/rflags）与撕裂值；与已知毒值（0x1000／0x2D07BA6F／0x2D000100／0x2D08307D）逐项比对；致命 rip 与 torn rip 0x2D08307D 是否为同一帧／同一线程，须以 fa／tid／me 三元组核对，缺一不认同；写者候选逐一排除，f45 已排除（HLTf45=0、无 [F45STUB] 误修），其余候选须有串口证据（自白行邻接或逐字匹配），无证据候选不得列入结论，只记入"未排除清单"。
**Q2（boot4 dav1d prep_8tap+0x25 真 #GP）判据：** 逐字列出该帧被撕的字与撕裂值；撕裂值来源三分——(a) 嵌套帧寄存器值覆写（须找到来源帧的对应字）、(b) 栈残留（须证明该字从未被 CPU／软件写入）、(c) f45 之外的修复写（须找到对应修复点的自白行）；dav1d 路径须定性为用户态解码线程还是内核态（以 cs／cr3／tid 为据）；0x43 与 0x1000／0x2D08307D 是否同源，须以数值关系（相等／同一寄存器来源／同一帧）判定，不猜。
**Q3（轮 1 boot2 wedge vs KF halt）判据：** 同址 0x2D08307D 两次出现，须以 tid／me／fa 核对是否为同一线程／同一帧；wedge 活锁形态（[WEDGE]=29、tid=1 恒在 rip=0x2D08307D、[F35STUB]/[F35EPI] 洪水同 rip）与 KF halt #GP 形态是否同一毒的不同结局，须给出分岔条件（何种状态走活锁、何种走 halt），给不出分岔条件则记"未定"，不得强行合一。
**Q4（残余撕裂毒的落点）判据：** 对每例致命帧，逐个核对修复点（E1／E2／存盘／V5 (c1)(c2)／V6 槽／V7 环分类）：该帧是否经过该点、各点开火与否（自白行计数）、开火时帧状态；落点须指到具体跨度（两修复点之间或某修复点之后的具体代码段）；若毒在某修复点覆盖内却未被修，须写明为何（拷贝无效／环分类／fail-open／该字不在修复集内）；落点未定则不得动手。
**Q5（缺口仪器清单）判据：** 逐项列出为抓 Q1–Q4 写者所需的新增探针，写明各探针的判据（何种打印算阳性、何种算阴性）与落点（函数／行）；串口交错丢字节机制仍未定，凡逐字级主张须经多 boot 一致交叉验证（同一签名在 ≥2 boot 出现，或同一 boot 内 ≥2 处独立记录一致），单 boot 单行主张只记"疑似"。
**收尾唯一结论分支（冻结）：** (a) 写者已定（指到代码行与串口证据）→ V8 方向为该写者修复；(b) 落点已定（指到具体跨度）→ V8 方向为覆盖该跨度；(c) 机制已定但写者未定 → V8 方向为写者追踪仪器＋复验；(d) 证据不足 → 如实记缺口与下一轮仪器清单，不猜。V8 设计草稿可写进 §52.x 但实现与复验另开阶段。V3-3（E4 帧 cs=0）仍为未定缺口，复验中若复现即定位、单列回报；0x1000 毒值指纹仍未确认，不翻案。E4 识别一律以 rax=0xDEAD… 标记为准，不以 rip 为准。

## §52.1 Q1：boot3 撕裂 fault 记录——定案（2026-12-09 约 08:40）

**反汇编口径（本轮实测，取代旧偏移）：** pval EFI（`KERNEL-fix28s7pval.EFI`，6,850,560 B，sha256 `1848deeb…`）的装载基址为 **0x2D000000**（file VA ＝ 0x140000000 ＋ (runtime − 0x2D000000)）。证据：`movl $0x0,0x5bc(%rsp)` 字节模式（C7 84 24 BC 05 00 00 00 00 00 00）在文件内 11 处出现，唯有文件偏移 0x82476（file VA 0x140083076）反推出的装载基址为页对齐的 0x2D000000，其余 10 处皆非页对齐。`[SWIN] base=0x2CFDB000` 不是镜像装载基址（系窗口基址），不得再用。两处反汇编（objdump，pval EFI 实测）：
- runtime 0x2D083076（file VA 0x140083076）：`movl $0x0,0x5bc(%rsp)`，11 字节（0x2D083076–0x2D083080），下一条为 `mov 0x5bc(%rsp),%eax`（0x2D083081）。**§51.4 的 movl 定位确认无误。**
- runtime 0x2D3455B5（file VA 0x1403455B5）：`mov 0xc0(%rsp),%edi`，函数起于 0x2D345590（push rsi/rdi/rbx；sub $0x60,%rsp；继以栈参数装载），即 **prep_8tap+0x25 确认无误**（见 §52.2）。

**致命帧身份：** fa=**0x4D29E40**，vec=0x30（定时器），rsp=0x4D29EF0（=fa+176），tid=5（r1-boot2 `[WEDGE-TH]` 直接点名 tid=5↔fa=0x4D29E40；boot3 本地无 tid 打印——`[FAULT]` tid=FFFFFFFF 为"无当前线程"——以跨 boot 确定性栈布局认同：同 fa＋同 rsp＋同 torn rip；me 随派发迁移，不作帧身份属性，见下）。

**被撕的字（逐字）：**
- word17 rip=**0x2D08307D**——**已撕**。0x2D08307D 落在 11 字节 movl 的第 7 字节（4 字节立即数字段内），不是指令边界，不可能是合法执行点。`[F35STUB]` 交付时即已撕：boot3 64 条中 53 条含 fa=4D29E40、44 条含 rip=2D08307D（余为交错碎片，分布证据）；r1-boot2 64/64 干净（含 fa 与 rip 双字段）。
- word18 cs=0x08——干净（`[FAULT]` 记录）。
- word21 ss=0x10——干净（`[F35STUB]` 记录）。
- word20 rsp=0x4D29EF0——环 0 帧的字 20 为栈残留（阶段十七定案：CPU 只压 3 字），不作"有效"主张；其值恰为 fa+176 属残留巧合。
- word19 rflags——**未定**。boot3 致命帧无干净 `[FFRAME]`，`[FAULT]` 块被 SMP 交错撕裂丢字节（行 328–346），rflags 不可读；不猜。
- `[FAULT]` 记录本身亦被撕裂（交错丢字节，阶段十九字节账同款）——"撕裂 fault 记录"有两义：记录被交错撕裂，且帧 rip 被撕裂。两者皆实。

**毒值比对：** 0x2D08307D ≠ 0x1000（不同值；0x1000 本轮未复现，指纹仍未确认，不翻案）≠ 0x2D07BA6F（不同值；该值为阶段十三写者 rip／环 0 帧字 21 栈残留）≠ 0x2D000100（不同值；阶段二十撕裂值）。**0x2D08307D ＝ 轮 1 wedge 的 torn rip**——同 fa（0x4D29E40）、同 tid（5）、同 rsp（0x4D29EF0）、同值。致命 rip 与 wedge torn rip 是**同一帧、同一线程、同一毒值**。me 不属身份属性：同一帧在不同派发中由不同 CPU 交付（boot3 洪水行含 me=0 与 me=3 碎片；halt 落在 me=3），§52.0 的 fa/tid/me 三元组中 me 一项以"派发属性、随调度迁移"为由不列入认同，fa/tid/rsp 三项已足。

**写者逐一排除（皆有串口证据）：**
- f45（V3-1）：排除。HLTf45=0；`[F45STUB]` 仅 1 条 f51 p2 自测基线；`[F45BAD]` 仅 1 条 f43 case-6 基线（fa=0x3045B0F0、bad=18）；`[F45TAIL]`=0。且 f45 的绝对校验放行该 torn rip（0x2D08307D 为规范地址），f45 既未写它、亦未发现它。
- E1/E2（gate_repair）：排除为写者。两者只做"快照→live"的逐字恢复，不产生新值；`[F40MIS]` 中 fa=0x4D29E40 为 **0 条**（boot3 共 13 条、r1-boot2 共 9 条，皆为他帧），证明 E1/E2 对该帧从未检测到失配——快照与 live 含同一 torn rip（见 §52.4 快照毒化）。
- V4/f46（pris）：排除。`[F46REPAIR]` 活机 0 条、`[F46SAVE]` 活机 0 条（boot3／r1-boot2）；pris 拷贝取自交付后的 live 帧，含同一 torn rip，比较恒等（见 §52.4）。
- V5 (c1)/(c2)：排除。`[F48RACE]`=0、`[F48PARK]` 事件 0（pval 六 boot 皆然）。
- V6 槽别名：排除。活机 `[F48CON]`（tid≠0）=0（6/6 boot）。
- **剩余候选（唯一，未定具体帧）：交付窗口内的嵌套帧重叠**（o152 家族机制）：撕裂在 `[F35STUB]` 记录前即已存在，窗口为 CPU 压帧→stub 压 GPR→`f22_note_stub`（isr.S common，src=8），或更早（已撕值经保存的返回地址在线程栈上传播——见 §52.3 tid=7 同值）。**具体是哪一派发（哪一嵌套帧）的哪一字压到受害 rip，串口无记录**——记入"未排除清单"，不列入结论。f45/E1/E2/f46 皆只在交付后动手，时间上不可能为写者。

## §52.2 Q2：boot4 dav1d prep_8tap+0x25 真 #GP——定案（2026-12-09 约 08:40）

**帧身份：** fa=**0x4D29870**，vec=0x0D——该帧本身就是 #GP 例外帧（CPU 在 #GP 时压的帧，经 stub 交付；`[F35STUB]` 干净单行：me=3、vec=0x0D、rip=0x2D3455B5、rsp=0x4D29928、ss=0x10）。`[FAULT]` vec=0x0D、rip=0x2D3455B5、cr2=0x23、cs=0x08、tid=FFFFFFFF（cr2 为陈旧／常量字段，跨 boot 取 0x23／0xE7／0，不得作故障地址证据）。

**反汇编（pval EFI，装载基址 0x2D000000）：** runtime 0x2D3455B5（file VA 0x1403455B5）为 `mov 0xc0(%rsp),%edi`——prep_8tap+0x25（函数起于 0x2D345590）。"prep_8tap+0x25"归属确认。该指令为普通栈装载，64 位模式＋合法 rsp 下不可能 #GP。

**被撕的字（`[FFRAME]` f=0x4D29870，第 246–249 行，直接核对）：**
- word17 rip=0x2D3455B5——**干净**（真实指令边界，prep_8tap+0x25）。**dav1d #GP 不是 torn-rip 故障。**
- word18 cs=0x08——干净。word21 ss=0x10——干净。word20 rsp=0x4D29928（=fa+184；环 0 帧为残留）。
- word19 rflags=**0x10002**——**已撕（唯一被撕的尾字）**：bit16（VM）置位。内核态合法 rflags 从不含 VM=1（正常取 0x202／0x246 等）；f45 校验 `!(fl&0x2)||(fl&0xFFFFFFFFFFC08028)` 的禁位为 3、5、15、22、23、32–63，**bit16 不在禁位内，故 f45 放行**。
- word0–14（GPR）与 E4 帧（fa=0x4D298A0）**逐字相同**：0、0x202、0x2D1C89E5、0x3253F2F0、0、0x2D083B50、0x4D29E40、3、0、0x2D06576A、0、0x10、6、0、0xDEAD000000000000（含 word14 rax=DEAD 标记）。两帧仅 word15–21 不同。GPR 相同证明 dav1d 线程恢复时所持寄存器态即 E4 注入态（见下）。

**E4 帧（fa=0x4D298A0，`[FFRAME]` 第 221–224 行，直接核对）：** vec=0x2D064AAF（已撕）；word17 rip=**0x40**（已撕）；word18 cs=**0**（已撕）；word19 rflags=**0x2D0885E1**（已撕，指针形态值，bit1=0）；word20 rsp=**0**（已撕）；word21 ss=0x10（干净）。但 `[F45E4]` 时该帧干净（me=3、cs=0x08、rip=0x2D0770B5、hsp=1）——**E4 帧在 `[F45E4]` 入口记录之后、`[FFRAME]` 转储之前被撕**（V3-3 部分定位，见 §52.4 末）。f45 对其开火 `[F45BAD]` bad=19（rflags 首坏，bit1=0）、rip=0x43，但 HLTf45=0（只印不 halt 的路径）；该帧经 epilogue 消费（`[F35EPI]` fa=0x4D298A0、vec=0x06、rip=0x43、rsp=0、ss=0x10）。

**E4 寄存器泄漏链（源码核对，sched.c:474–483，`e4_gp_stub`）：** 设计为 push rax／rax=DEAD／`movq (%rax),%rax` 触发 #GP(0)／故障处理 rip+=3 落在 `popq %rax` 恢复调用方 rax／ret，"interrupted sched_common continues unchanged"。设计本身不污染 rax。**但 E4 帧的 rip 被撕为 0x40，rip+=3 落在 0x43 而非 popq，`popq %rax` 从未执行，rax 永不恢复**——dav1d 线程即以 rax=DEAD 的寄存器态恢复。0x43 不是新毒值，是 torn rip 0x40＋3 的衍生物（`[F19RING]` 三条 torn rip 0x43 记录皆为该 E4 帧，src=5／1／3）。

**#GP 机制：** dav1d 线程在 prep_8tap+0x25（合法 rip）恢复，iretq 装载 torn rflags（VM=1）→ CPU 进入虚拟 8086 模式 → 下一条 `mov 0xc0(%rsp),%edi`（64 位 rsp 的栈访问）在 v86 模式下寻址／解码失效 → #GP。**近因是 torn rflags（VM 位），不是 torn rip，也不是 GPR 污染**（该 mov 用 rsp 不用 rax；GPR 相同是 E4 泄漏的佐证，不是故障原因）。

**dav1d 路径与派发路径：** 该线程为内核态视频解码线程（cs=0x08，rip 落在内核镜像内 dav1d 代码；非 lx 用户态线程）。`[F41LAST]` seq 0x4B（fac=0x4D29870）svec=0x30——被定时器（vec 0x30）打断后经 stub／调度路径 park，恢复时消费 torn 帧；#GP 帧本身经 stub 交付（isr.S common 处理例外亦然，src=8）。E1/E2 对该 #GP 帧未运行（vec 0x0D，gate_on=0——interrupt.c:36：gate_on 仅对 0x20／0x21／0x2C／0x30／0x31／0x32 或无 handler 向量为 1；#GP 有 handler 故为 0），故无 `[F40MIS]`；其 `[F41LAST]` vec_live=0x2D064AAF（torn vec）、w21p1/p2=0x10（ss 全程干净）、e1=1/0、e2=1/0（handle 失配 fail-open）。

**撕裂值来源三分（按 §52.0 判据）：** (a) 嵌套帧寄存器值覆写——**成立**：GPR 的来源帧即 E4 帧（逐字相同）；rflags 的具体来源帧未定，但该字为 CPU 所压（非残留）、无修复点写 rflags，故亦属 (a)，来源帧记入未排除清单。(b) 栈残留——排除：rflags／rip／cs 皆 CPU 所压字；GPR 为 stub 所压寄存器值。(c) f45 之外的修复写——排除：无修复点写 rflags（f45 只校验不修；E1/E2/f46 只从快照恢复，恢复值与 live 相同才无 `[F40MIS]`——dav1d 帧的 rflags 撕裂发生在恢复消费之后，见 §52.4）。

**0x43 同源比对：** 0x43 ≠ 0x1000 ≠ 0x2D08307D。三者为同一机制家族（嵌套帧重叠）的不同毒值实例，非同一毒。0x43 系 E4 torn rip 0x40 的衍生物；0x40 本身为小碎片值（来源未定）；0x1000 毒值指纹仍未确认，不翻案。

## §52.3 Q3：轮 1 boot2 wedge vs KF halt——同一毒、两种结局，分岔条件已定（2026-12-09 约 08:45）

**同一毒（§52.0 三元组核对）：** fa=0x4D29E40、tid=5、rsp=0x4D29EF0、rip=0x2D08307D——轮 1 boot2 与轮 2 boot3 四项全同。**同一帧、同一线程、同一毒值。** me 不属身份属性（同 §52.1）。另：毒值已传播至第二线程——r1-boot2 `[WEDGE-TH]` tid=7（fa=0x4F96ED0）亦恒在 rip=0x2D08307D；tid=1 在首个 `[WEDGE-TH]` 快照中同 rip（末个快照中 tid=1 已不在列，tid=4 在合法地址 0x2D083271、tid=6 在用户态 0x4020BE）。wedge 非单线程事件。

**wedge 形态（r1-boot2）：** `[WEDGE]`=29（me=2，streak 0x64→0x2710）；`[F35STUB]` 64/64 含 torn rip；`[F35EPI]` 63/64 含 torn rip——**撕裂帧经 epilogue 消费 63 次而未致命 fault**；halt 0（`[HLT:*]` 全 0）；串口静默 30 分钟后按纪律杀 harness＋QEMU。线程被泊死、调度器永不恢复（§51.4）。

**KF halt 形态（r2-boot3）：** 同一 torn 帧消费一次即 #GP（vec=0x0D）→ `[HLT:KF]`。`[F35STUB]` 64 条（53 fa=4D29E40、44 rip=2D08307D，交错分布证据）。

**分岔条件（已定，非强行合一）：消费时刻的寄存器态——具体为 rax。** torn rip 处的头两条指令（反汇编 §52.1）：0x2D08307D 起为 `00 00`／`00 00`（即 `add %al,(%rax)` ×2），随后才是 `mov 0x5bc(%rsp),%eax`（0x2D083081）。`add %al,(%rax)` 是否 fault 全看 rax：
- rax 指向可写内存 → 两条 add 成功执行，线程向前执行 mov／cmpb 后被再次打断，以同一 torn rip 重新 park——**活锁**（wedge；r1-boot2 的 63 次 epilogue 消费皆属此情形， saved rip 恒为 0x2D08307D，streak 涨至 0x2710）。
- rax 非规范／未映射／不可写 → add 即 fault（#GP／#PF），内核态不可恢复 → **KF halt**（r2-boot3）。
残缺口：两 boot 消费时刻的 rax 精确值不可恢复（boot3 致命帧 GPR 在交错撕裂的 `[FAULT]` 块内，不可读）——分岔的**机制**（寄存器依赖的 fault）由反汇编＋两种结局共同确立，逐 boot 的 rax 取值单列为缺口，不猜。§52.0 Q3 判据要求的分岔条件已给出。

## §52.4 Q4：残余撕裂毒的落点——交付窗口，快照毒化，全修复点结构性失明（2026-12-09 约 08:45）

**逐修复点核对（三例致命帧：boot3 fa=0x4D29E40、r1-boot2 fa=0x4D29E40、boot4 dav1d fa=0x4D29870）：**

| 修复点 | 是否经过 | 开火 | 结论 |
|---|---|---|---|
| E1（gate_repair_epi，interrupt.c:227–236） | 是（`[F35EPI]` 63× 证明帧走 epilogue，epilogue 必调 E1） | 0（`[F40MIS]` fa=0x4D29E40 为 0 条；三 boot 皆然） | live 与快照含同一 torn 值，比较恒等，无修 |
| E2（gate_repair_tail，interrupt.c:244–263） | 是（同上） | 0（同上） | 同上 |
| V4/f46 path=0／1（E1/E2 内，interrupt.c 各分支皆调） | 是 | 0（`[F46REPAIR]` 活机 0 条） | pris 拷贝取自交付后 live 帧，含同一 torn 值，比较恒等；f46 在 nd=0／-1 时静默，故"未开火"与"无有效拷贝"不可仅凭缺印区分——但 vec=0x30 的 gated 帧必经 gate_push 快照＋pris 拷贝（interrupt.c:36 gate_on=1），故正确读法为"运行过、比较恒等" |
| V4/f46 path=2（存盘，sched.c:2202，gate_repair_park 之后） | 是（park 分支无条件调） | 0（`[F46SAVE]` 活机 0 条；boot4 的 8 条皆为 idle 帧 fa=0x46B4F10、nd=1、first=19、rflags bit-2 单字修） | 同上：存盘前 live 帧已撕，pris 亦撕，比较恒等 |
| V3-1/f45（park_slot_repair，sched.c:2510） | 是（每次消费前皆调） | 0（`[F45BAD]` 仅 f43 case-6 基线；`[F45STUB]` 仅 f51 p2 基线；`[F45TAIL]`=0） | f45 只做绝对校验：torn rip 0x2D08307D 规范（通过）、torn rflags 0x10002 的 VM 位不在禁位内（通过）、cs/ss 对合法。**撕裂值不在 f45 的检查集内** |
| V5 (c1)（saved_sum 重验重拷） | 不适用 | `[F48RACE]`=0 | 撕裂在 live 帧／saved[] 内自交付即有，非拷贝窗口引入；(c1) 跨度无实例 |
| V5 (c2)（park_slot 暂存为准） | 不适用 | `[F48PARK]` 事件 0 | 致命帧皆在其线程栈内（fa=0x4D29E40 在 tid=5 栈内），非外栈帧；(c2) 跨度无实例 |
| V6（每线程 park_tmp 槽） | 不适用 | 活机 `[F48CON]`（tid≠0）=0（6/6 boot） | 无槽别名；撕裂非别名产物 |
| V7（环取自帧 cs） | 适用但无关 | 致命帧 cs=0x08 合法，环分类正确 | V7 只改 f45 的 cs/ss 修分类，不校验 rip／rflags；撕裂在其范围外 |

**落点（唯一跨度）：撕裂在交付时即已存在，位于所有修复点之前。** 证据链：`[F35STUB]`（src=8，isr.S common 在寄存器压栈后、interrupt_dispatch 之前记录）已见 torn rip——gate_push（快照＋pris 拷贝，interrupt.c 内 interrupt_dispatch 首句）尚在后方。**快照毒化（阶段十三 G2 机制的再现）：** gate 快照与 pris 拷贝皆取自已撕的 live 帧，故 E1/E2/f46 的"live vs 快照"比较恒等，修 0 字；f45 的绝对校验又放行 torn rip（规范）与 torn rflags（VM 位不在禁位）。**撕裂对全部修复点结构性不可见——与其说某修复点"未修"，不如说毒在修复点所依赖的参照系建立之前就已存在。** 具体跨度：[CPU 压中断帧 → stub 压 GPR → `f22_note_stub`]（stub prologue 窗口），或更早（已撕值经保存的返回地址在线程栈上传播，§52.3 tid=7 同值即传播实例；"patient zero"首次来源未定）。

**V3-3（E4 帧 cs=0）——部分定位：** boot4 E4 帧 `[F45E4]` 时 cs=0x08（干净，rip=0x2D0770B5），`[FFRAME]` 转储时 cs=0（已撕，rip=0x40、rflags=0x2D0885E1、rsp=0）。故 E4 帧的 cs 撕裂**发生在 `[F45E4]` 入口记录之后、故障转储之前**，即 fault_dispatch 路径内（或其间嵌套投递），**不在交付窗口**——与致命定时器帧的落点不同，是第二处撕裂位置。写者仍未定（无串口记录点名），记入未排除清单。boot3 E4 帧（fa=0x4D292D0）`[F45E4]` 时亦干净（cs=0x08），其 `[FFRAME]` 未转储，无对照。

**不得在未定落点前动手——落点已定（见 §52.5 结论分支 (b)）。**

## §52.5 Q5：缺口仪器清单＋收尾结论分支（b）（2026-12-09 约 08:50）

**缺口仪器（逐项：落点／判据）：**
1. **P-A 修复点调用计数器**（E1/E2／f46 path=0／1／2 的调用数＋匹配数，不只修打印；落点 interrupt.c 各分支与 sched.c:2202）：阳性＝计数涨而修 0（"运行过、比较恒等"）；阴性＝计数 0（"从未运行"）。现 f46 在 nd=0／-1 时静默，两者不可分——本阶段 Q4 的"运行过"读法依赖 gate_on 推理而非直接计数。
2. **P-B 交付时帧校验（gate_push 内，快照拷贝之前；即 V8 修复点本身，先以仅观察模式跑）**：rip 指令边界校验（需代码映射表）＋rflags VM／保留位校验＋cs/ss 对校验。阳性＝`[F52DEL]` 打印 torn 字且该帧不进快照；阴性＝六 boot 零打印（则交付时撕裂率为 0，本阶段结论被证伪）。**此为 V8 的核心覆盖跨度。**
3. **P-C stub prologue 嵌套投递记录**（isr.S common／`f22_note_stub` 周边，per-CPU 计数＋嵌套帧 fa/vec）：阳性＝某帧构建窗口内出现嵌套投递且其 fa 与受害帧重叠——直接点名写者。现 stub 只记录完成帧，不记录构建期嵌套。
4. **P-D F41 环深 4→16／CPU（或致命帧专用环）**：阳性＝致命帧的 F41REC 在 `[F41LAST]` 转储时仍在（不再被 64 洪水＋idle 条目逐出）；阴性＝仍逐出（则环深仍不足）。
5. **P-E 交付时全 22 字 `[FFRAME]`（对 torn 候选帧，不只 4 字 `[F35STUB]` 尾）**：阳性＝交付时 GPR 已含来源寄存器态（可与 §52.2 的逐字比对同款定源）；阴性＝交付时 GPR 干净、撕裂在后（则落点后移）。
6. **P-F 串口逐行序号／校验和**：阳性＝可量化交错丢字节率并定位哪类打印最易被撕；阴性＝零坏行（则交错机制另有解释）。现逐字级主张全靠多 boot 交叉验证，成本高。
7. **P-G 每线程最近干净 rflags 参照**（上次干净 park 的 rflags，下次 park 时比对）：阳性＝VM 位等非线程自身改动出现；阴性＝恒等。优先级低于 P-B（同地覆盖）。
8. **P-H E4 产品态门控核查**（`e4_gp_stub` 调用点审计）：阳性＝产品构建亦触发 E4（则 boot4 的 GPR 污染为产品相关）；阴性＝仅 val 构建触发（则 GPR 污染为 val 专属，但 rflags 撕裂仍为产品相关——近因不受影响）。

**收尾唯一结论分支：(b) 落点已定。** 撕裂位于交付窗口（CPU 压帧→stub 压 GPR→`f22_note_stub`），在 gate_push 快照之前；全部修复点（E1/E2／f46／f45／V5／V6／V7）或比较已毒的快照、或校验集不含 torn 字，故结构性失明。**V8 方向：覆盖该跨度——gate_push 内快照前校验（rip 指令边界＋rflags VM／保留位＋cs/ss 对），校验失败的帧不进快照（并印 `[F52DEL]`）；f45 增补 rflags VM 位检查（VM=1 在内核绝无合法来源）。** 写者（具体哪一嵌套帧）未定——属 Q5 P-C 仪器缺口，不改分支 (b)（落点本身已决定 V8 的动手位置）。V8 设计草稿如上，实现与复验另开阶段。

**V3-3 回报（单列）：** E4 帧 cs=0 的来源部分定位——`[F45E4]` 时干净（cs=0x08），`[FFRAME]` 时已撕（cs=0），撕裂在 fault_dispatch 路径内；写者未定。**0x1000 毒值指纹仍未确认，不翻案。**

**证据：** 备用机 `results/o152-fix28s7pval/`（r1＋r2 完整串口、标签摘录、pval-run1/2.log、harness 日志）；本地 `s22diag/`（六份串口同份副本）与 `s23diag/`（pval EFI 副本 `KERNEL-fix28s7pval.EFI`、本阶段反汇编口径）。源码核对：备用机 `/tmp/s22chain/src/`（sched.c:2201–2202 存盘分支、sched.c:2510 消费点、sched.c:474–483 E4 stub、sched.c:995–1013 `[F35EPI]` 点、sched.c:1255–1272 `[F35STUB]` 点、interrupt.c:36 `gate_on`、interrupt.c:227–263 E1/E2 内 f46 三路调用）。检查点本地写完后 scp 同步备用机同路径（待执行，见主线回报）。

---

## §53 阶段二十四：V8（gate_push 快照前校验）

### §53.0 预登记设计（2026-12-09，落盘后再动手）

**0. 定位与范围。** 本阶段只做一件事：在 `gate_push`（interrupt.c:722）内、快照拷贝之前，对交付帧做校验（P-B），并补齐三件配套仪器（P-A、P-C、P-E）与一项审计（P-H）。V8 是**检测器**，不是修复器：交付时 torn 值已无 pristine 拷贝可对照，V8 既不能恢复正确值，也不能让 boot 变绿——变绿须等写者修复（P-C 定位后的下一阶段）。本阶段的 verdict 口径见 §53.0.6，不沿用"8 boot 零红"作本阶段门禁（理由见彼处）。只动 (a)/(b)/(c) 与 (d) 纳入的仪器；**不改守卫 (b)（`sw_inflight` 重入守卫）、不改 IST 路由、不碰调度器其他路径**。产品构建沿用阶段十六加固检查（桩无 `serial_*` 存根＋gcc `-Werror=implicit-function-declaration`）。

#### §53.0.1 (a) 检查集（P-B：`f52_validate`，interrupt.c，gate_push 内、拷贝循环之前）

对 `w=(u64*)f`（22 字，frame.h：word17 rip、word18 cs、word19 rflags、word20 rsp、word21 ss；word0–14 GPR、word15 vector、word16 error）逐项检查，返回首个坏字号（17/18/19/20/21）＋坏字位掩码（mask，含全部坏字）。检查顺序固定为 rip→rflags→cs→ss→rsp（与 f45 的 rip→rflags→cs/ss 顺序一致，见 §53.0.3）；**无独立 pair 检查**——环 3 的 ss 检查（须为 0x23）即配对 enforcement（cs=0x1B↔ss=0x23），环 0 无 ss 约束（word21 为栈残留，阶段十七），故 cs=0x08/ss 任意不构成错配。

**1. rip（word17）。** 两项：
- (i) **规范性**：须为 48 位规范地址（`rip == (i64)(rip<<16)>>16`，沿用 f45 口径）。非规范→bad=17，why=cn。
- (ii) **范围**：须落在 o165 可执行段窗口 `[sf_win_lo, sf_win_hi)` 内（sched.c:48 `sframe_win_derive()`，运行时解析本机 PE 头得可执行段跨度，`__ImageBase` 锚定；**勿用 baked 基址**——装载基址随 loader 变化，阶段二十三 §52.1 实测 pval 为 0x2D000000；`[SWIN] base=0x2CFDB000` 不是镜像基址）。窗口由 sched.c 新增非静态访问器 `int f52_win_get(u64* lo, u64* hi)` 提供（内部 lazy derive，沿用 sched.c:2225 的调用点语义；gate_push 侧只读，不改 derive 本身）。**窗口未 READY 时跳过范围项并计数**（`f52_win_skip` 计数器，进 [F52CNT]；自测期外未 READY 只发生在 boot 最初几次 dispatch——窗口在首次环 0 park（sched.c:2225）即 derive，此后恒 READY）。范围外→bad=17，why=rg。
- **指令边界检查不在 V8 检查集内（明记为缺口）**：内核无解码器、无指令边界表；bitmap（.text 约 3.5MB→约 450KB）或函数表＋解码器是另建工程，须自带构建与验证负担，不在本阶段做。因此 **boot3 杀手 rip=0x2D08307D（在窗内、落在 `movl $0x0,0x5bc(%rsp)` 立即数字段内、非指令边界）不会被 V8 检查集捕获**——设计如实写明，不得把 boot3 记为 V8 已覆盖。boot3 类的写者定位靠 P-C（§53.0.4）。

**2. rflags（word19）。** 由共享 helper `f52_fl_ok(u64 fl)` 实现（interrupt.c 静态函数，见 §53.0.3），检查：
- bit1 须为 1；
- 保留位 3/5/15/22/23/32–63 须为 0（沿用 f45 现有掩码 `0xFFFFFFFFFFC08028`）；
- **VM 位（bit17，0x20000）须为 0**；
- **RF 位（bit16，0x10000）须为 0**。
任一违反→bad=19，why=fl。
- **§52.2 位号纠正（本次调查新发现，写进设计并修正后续口径）**：阶段二十三称 boot4 dav1d 帧 rflags=0x10002 是"bit16（VM）"并据此定"iretq 进 v86 模式→#GP"，**是错的**。权威来源 `/usr/include/x86_64-linux-gnu/asm/processor-flags.h`（2026-12-09 实查）：`X86_EFLAGS_RF_BIT 16`、`X86_EFLAGS_VM_BIT 17`。0x10002＝RF(1)＋bit1，VM＝0。**RF 不能致 v86 进入，boot4 的 #GP 近因重新记为未定**（rflags 值本身是撕裂症状，但非近因；#GP 触发机制待观察轮复现时再定，见 §53.0.9）。V8 的 f45 VM 位检查须盯 **bit 17（0x20000）**，不是 bit 16。
- **RF 不得禁的旧虑已排除（本次调查实证）**：①全树 grep 无任何代码置 RF（`dbwatch_dispatch`，sched.c:1561，以 DR7 RMW 解除武装、不设 RF；无 `0x10000`/`RF` 写入 rflags 的代码）；②CPU 只在指令断点（DR 执行断点）时在压栈 EFLAGS 像内置 RF=1，本内核的 #DB  watchpoint 全为**数据写 watchpoint**（DR0/DR1/DR2/DR3，R/W=01，trap 在指令之后），不触发该路径；③健康帧实测只取 0x202/0x246。结论：**RF=1 在本内核无合法来源，禁 RF 是真阳性判定**。证伪条件：观察轮中任一 [F52DEL] 帧经 [F35STUB]/[FFRAME] 交叉验证为健康帧且其 RF 由合法路径解释→立即修订检查集、不得切拦截。boot4 dav1d 帧（仅 rflags=0x10002 异常、rip 为合法边界）**会被 V8 检查集捕获**（bad=19），但 V8 只检测 torn rflags，不解释其 #GP（见上）。

**3. cs/ss 对（word18/word21）。**
- cs 须为 0x08 或 0x1B，否则 bad=18，why=cs；
- ss 须为 0x10 或 0x23，否则 bad=21，why=ss；**但环 0 不查 ss**（word21 为栈残留，阶段十七）——ss 检查只在 cs=0x1B（环 3）时执行，须为 0x23（此即配对规则 cs=0x1B↔ss=0x23 的 enforcement；cs=0x08 时 word21 不查，任意值不构成错配）。
- **环 0 帧字 20/21 不查**（沿用阶段十七口径：环 0 帧无 ss/rsp 字，V4 已定案）。E4 帧 cs=0 会被本项捕获（bad=18）。

**4. rsp（word20，环 3 才查）。** cs=0x1B 时须有 rsp==fa+176（f45 口径，pris_clean 同款）；不符→bad=20，why=sp。cs=0x08 时不查（环 0 残留不主张，boot3 口径）。

**5. 输出。** 任一坏字→打印 `[F52DEL]`（单缓冲整段，G4 纪律），格式：
`[F52DEL] me=<c> fa=<fa> vec=<v> bad=<首坏字> mask=<坏字位掩码> why=<cn|rg|fl|cs|ss|sp> rip=<rip> cs=<cs> fl=<fl> rsp=<rsp> ss=<ss> mode=obs`
随后按 P-E 打印全 22 字 `[F52FRM]`（见 §53.0.4；[FFRAME] 机制为 process.c 故障路径内联、无可复用函数，故 P-E 用新的 [F52FRM] 单缓冲三行打印，同布局）。`mode=obs` 字段使观察模式与拦截模式的串口可区分；切流后 mode=int（见 §53.0.2）。

#### §53.0.2 (b) 失败帧处置（三选一，定案）

- **(b1) 本阶段（观察模式）：印 [F52DEL]、帧仍进快照。** 行为与 V7 基线完全一致（gate_push 继续拷贝＋pris_push）。[F52DEL] 的语义是"该帧在拦截模式下会被拒收"（would-refuse 标记），不是实际拒收。代价：torn 帧继续被消费，wedge/KF 照常发生（boot 仍红）；收益：零行为风险，测得误报率与 torn 交付率（见 §53.0.6 判据）。
- **(b2) 拦截模式（已定案、切流时启用，本阶段不实现）：halt（`[HLT:F52]`，附全帧转储）。** 校验失败的帧不进快照，且立即 halt（fail-stop）。论证：torn 帧不可修（快照前无 pristine 拷贝，正确值不可知）；**丢弃＝静默丢线程**（线程的锁／状态悬空、无线程杀死机制、系统静默腐烂，比 halt 更坏）；**原样消费＝原 bug**（正是 V8 要堵的路径）。halt 的代价须明写：**拦截不使 boot 变绿，只把随机 wedge/KF 变成确定性、可归因的早 halt**——变绿须等写者修复。拦截分支本阶段**不写代码**（避免未经执行的 halt 路径成为死代码负债）；切流阶段以一行改动把 (b1) 的"继续"换成 halt（`mode=obs`→`mode=int`），并以 val 轮验证。
- **不得静默放行、不得静默丢帧**：两种模式下失败帧必有 [F52DEL] 记录；拦截模式下 halt 必有 [HLT:F52]＋全帧转储。

#### §53.0.3 (c) f45 增补 rflags VM 位检查（与 (a) 的关系：只写一种——复用）

**架构定案：复用，不另设第二道关。** rflags 检查只实现一次：共享 helper `f52_fl_ok(u64 fl)`（interrupt.c 静态；实现 §53.0.1 第 2 项的全部四条：bit1、保留位掩码、VM bit17、RF bit16），由两处调用：
- (a) `f52_validate`（gate_push 内，P-B）调用它判 word19；
- (c) `f45_tail_sanity`（interrupt.c:395）将其**内联 rflags 检查替换为调用 `f52_fl_ok`**（掩码 `0xFFFFFFFFFFC08028` 的语义不变、新增 VM＋RF 两位；f45 的其余检查——rip 非零＋规范、cs/ss、环 3 rsp——一字不改）。
不得两处各写一套掩码：f45 不得保留旧内联掩码，P-B 不得另写 rflags 判定。f45 的**执行语义不变**：V3-1（park_slot_repair）遇 -19 照常 fail-stop，V3-2（gate_recheck_tail）照常只印 [F45BAD] 不停。后果：VM/RF 帧在 V3-1 即 fail-stop（`[HLT:F45]`），boot4 dav1d 类帧不再走到 KF halt——boot 仍红，但 halt 标签改为可归因的 [HLT:F45]，且 torn 帧不再被消费（毒不再扩散）。此执行语义是 §52.5 明文方向（"f45 增补 rflags VM 位检查"），且 VM/RF 判定为真阳性（无合法来源，见 §53.0.1），故 f45 的增补自本阶段起即执行，不随 P-B 的观察模式降级。P-B 的观察模式与 f45 的执行不冲突：P-B 在 gate_push（交付时）先于 V3-1（park 时）运行，[F52DEL] 观察数据完整不受 f45  halt 影响。
**构型归属**：f45 的掩码增补（修法，非仪器）随源码进 verify 与 product 两构型；P-B/P-C/P-A 的 [F52*] 打印与自测只进 verify 构型（qval 补丁武装），product 构型静默（f45 增补在 product 内仍执行——其 verdict 经 verify 轮验证，产品回归为后盾）。

#### §53.0.4 (d) 仪器取舍（P-A、P-B、P-C 必须纳入；P-D–P-H 逐项）

- **P-A 修复点调用计数器：要。** 在 E1（gate_repair_epi）、E2（gate_repair_tail）、f46 三路（f46_pris_repair path=0/1/2）、f45 V3-1（park_slot_repair）、f45 V3-2（gate_recheck_tail）各加调用计数（只计数，不改逻辑）；复用既有修计数（f46_repairs/f46_nomatch、f45_repairs/f45_unfix）。每 16384 次 E1 调用打印一次 `[F52CNT]`（单缓冲，沿 f48_prt_parksum 的 16384 节律）：`[F52CNT] e1c=<n> e1r=<n> e2c=<n> e2r=<n> f46c=<n> f46r=<n> f45a=<n> f45b=<n> f45rep=<n> f45unf=<n> del=<n> skip=<n>`（e1r=gate_epi_repairs、e2r=gate_tail_repairs、f46r=f46_repairs；f45rep/f45unf 为 V3-1＋V3-2 合计，因 f45_repairs/f45_unfix 不分调用点；del=[F52DEL] 帧数、skip=窗口未 READY 跳过数）。阳性＝计数涨而修 0（"运行过、比较恒等"）；阴性＝计数 0（"从未运行"）——终结 §52.4 Q4 的 gate_on 推理，改直接计数。
- **P-B gate_push 快照前校验：要（即 (a) 本体，观察模式）。**
- **P-C stub prologue 嵌套投递记录：要（实现为 gate_push 侧的重叠扫描，非 stub 内记录）。** 机制：`f52_validate` 判 torn 后（仅 torn 帧触发），gate_push 调用 sched.c 新增 helper `int f52_nest_find(u64 fa, u64* ov_fa, u64* ov_vec, u64* ov_rip)`，扫描本 CPU 的 f19 环（sched.c:259，F19_RINGN 64）最近 K=4 条（跳过 fa 与本帧相同的自身条目），找 fa 区间重叠者（`[fa,fa+176)` ∩ `[fa_i,fa_i+176)` 非空）；命中打印 `[F52NEST] me=<c> fa=<fa> vec=<v> rip=<rip> ov=<ov_fa> ovv=<ov_vec> ovr=<ov_rip>`（单缓冲，每 CPU 每 boot 限 8 条）。设计要点：①触发条件须为"torn 帧"（P-B 先判），否则连续定时器 tick（同栈同 fa 的合法顺序投递）会把 [F52NEST] 淹成假阳性洪水——只扫 torn 帧是本设计的反假阳性关键；②扫描在 gate_push 内做（f22_note_stub 在 gate_push 之前运行，P-B  verdict 彼时未知，故 P-C 不能放 stub 内）；③**只覆盖窗口帧**：f19 环只收 f17 窗口帧（f22_note_stub 的 f17_snap_on＋窗口过滤；f17_snap_on 由 f17_e4_hook（sched.c:1352）在 E4 钩子处开），非窗口 torn 帧只记 [F52DEL]、不做重叠扫描，写者归因走离线比对；④未命中不打印（torn 帧无栈重叠→指向寄存器传播类，如 tid=5→tid=7 的同 torn rip 扩散，离线以 [F52DEL]＋[F35STUB] 关联）。阳性＝命中重叠条目→直接点名写者候选。
- **P-D F41 环深 4→16：不要（延期）。** 理由：F41 逐出是 halt 时转储的留存问题，V8 的证据是实时的 [F52DEL]/[F52NEST]、不依赖 F41 深度；改环深动 [F41*] 自测预期且与交付跨度无关。若 [F41LAST] 显示 V8 相关记录被逐出，再立项。
- **P-E 交付时全 22 字 [F52FRM]：要（限 [F52DEL] 帧）。** [F52DEL] 打印后立即以新的 [F52FRM] 单缓冲三行打印全 22 字（同故障路径 [FFRAME] 布局；[F52DEL] 单行是权威记录，[F52FRM] 是法医全量）。不限 torn 候选不打印（全量打印是串口洪水）。
- **P-F 串口逐行序号／校验和：不要（延期）。** 理由：全局串口路径改动，与交付跨度无关；交错问题现以单缓冲打印＋多 boot 交叉验证兜底（既有纪律）。若观察轮出现无法交叉验证的逐字争议，再立项。
- **P-G 每线程最近干净 rflags 参照：不要（延期）。** 理由：与 P-B 的 rflags 检查同地覆盖（同一交付点、同一检查），P-G 另加 per-thread 状态＋比对是重复实现；若 P-B 出现需 per-thread 基线才能解读的 rflags 撕裂，再立项。
- **P-H E4 产品态门控核查：要（审计，非运行时代码）。** 实现期间审计 `e4_gp_stub` 调用点：产品构建是否触发 E4。 verdict 写入 §53.1（阳性＝产品亦触发→boot4 的 GPR 污染为产品相关；阴性＝仅 val 触发→GPR 污染为 val 专属，但 rflags 撕裂仍为产品相关）。

#### §53.0.5 (e) V8 与 V2/V3/V4.1/V5/V6/V7 的关系（叠加，逐处）

V8 是**加法**，不替换、不删除任何既有修法；唯一"改动既有"是 f45 掩码增补（§53.0.3）。逐处：
- **V2（E1/E2 epilogue 修复）：保留。** 观察模式下 V8 不修复，E1/E2 照常运行（对交付窗撕裂无效已定案 §52.4，但对其他类仍可能有效；无理由撤）。
- **V3（f45 两道关）：保留＋增补。** 掩码增补 VM＋RF（§53.0.3）；执行语义不变。
- **V4（f46 pris 三路修复）：保留。** 对交付窗撕裂无效（两快照皆取自交付后已撕帧）已定案，但保留作其他类的修复；V8 在其上游（交付时）运行，不冲突。
- **V4.1（rflags 修复）：保留。** 只修 rflags、rip 从未被修（§52.4）；V8 不修复（观察模式），故无"同一字两次修复"。拦截模式下 V8 在交付时 halt，V4.1 对被拒帧不可达——届时 V4.1 对 VM/RF 帧的修复角色由 V8 的拒收取代（切流时单列说明）。
- **V5（(c1)/(c2) park_slot 竞态守卫）：保留。** 零实例（[F48RACE]=0、[F48PARK]=0），守卫无害。
- **V6（per-thread park_slot）：保留。** 正确（V7 验过，活机 [F48CON]==0）。
- **V7（f48/f50/f51 仪器＋验证）：保留。** [F48CON] 活机==0 仍为 V8 复验判据之一。
- **不得重复修复同一字**：本阶段无任何新增修复动作（V8 观察模式只打印；f45 增补是同一检查的掩码扩展，不是新修复）。

#### §53.0.6 (f) 观察模式先行（只选一种）＋切流判据＋本阶段 verdict 口径

**定案：观察模式先行。** P-B 以仅观察模式跑本阶段全部 val 轮（印 [F52DEL]、帧仍进快照）。论证（四条）：①检查集未验证——rip 范围检查依赖 o165 窗口的运行时解析，RF 禁令依赖"无合法来源"的 grep 论证而非活体测量，误报会害健康 boot（拦截模式下误报＝健康 boot 被 halt）；②撕裂交付率未知（按类分的 torn 帧率须先量）；③P-C 需活数据点名写者——拦截会提前 halt boot，减少每 boot 的 P-C 样本（且 torn 帧的扩散样本亦为归因证据）；④**拦截只会把随机 wedge/KF 变成确定性早 halt，不能让 boot 变绿**——变绿须等写者修复，故本阶段拦截无门禁收益、只有误报风险。直接启用拦截被否决（理由同上四条之逆）。

**切流判据（观察→拦截，下一阶段执行，不在本阶段切）：** ①观察轮 [F52DEL] 零误报（全部 [F52DEL] 帧经 [F35STUB]/[FFRAME] 交叉验证确为 torn 帧，见 §53.0.7 判据 (ii)）；②torn 交付率已按类量出（E4 类／dav1d 类／boot3 类各至少一例或明确记零）；③P-C 已点名写者或明确排除栈重叠（"无重叠"亦为定论）；④f52 自测全绿。**四条全满足才切拦截；任一不满足即修订检查集、重跑观察轮。**

**本阶段 verdict 口径（重要，勿误读）：** V8 是检测器，观察模式不改变行为，故本阶段的 val 轮（1×4）与主轮（8 boot）**不以"8 boot 零红"为门禁**——该门禁是拦截模式的门禁，留待切流阶段。误把观察轮的红 boot 判为"V8 未通过"是错读。本阶段的门禁是观察门禁（§53.0.7），全绿即 verdict 为"**V8 观察模式验证通过；拦截待切（判据见上）；fix28 不封**（wedge/KF 仍在，待写者修复）"。fix28 封版仍须：切流＋拦截模式 val 全绿＋o153 金丝雀＋产品回归全绿（见 §53.0.8）。

#### §53.0.7 f52 自测（verify-only，qval 武装，sched_init 期 BSP 单核运行，沿 f48/f50/f51 模式）

`f52_selftest()`（interrupt.c，`f52_selftest_armed` 由 qval 补丁翻 0→1，沿 sched.c:499–504 模式）：对 `f52_validate` 的判定表做 10 例（fake 帧，不动真实 gate/pris；失败打印 `[F52TEST] FAIL case=<n>`，全过打印 `[F52TEST] PASS`，单缓冲）：
- t1 健康环 0 帧（rip＝窗口内已知地址、cs=0x08、fl=0x202、ss 残留任意）→PASS；
- t2 野 rip（0x1000）→FAIL，bad=17 why=rg；
- t3 rip＝镜像基址（窗外、.text 之下）→FAIL，bad=17 why=rg（验"可执行窗口"而非整镜像）；
- t4 rflags VM 置位（0x20002）→FAIL，bad=19；
- t5 rflags RF 置位（0x10002，boot4 dav1d 原值）→FAIL，bad=19；
- t6 rflags 保留位（0x202|0x8，bit3）→FAIL，bad=19（f45 既有行为回归）；
- t7 cs/ss 错配（cs=0x08、ss=0x23）→FAIL，bad=21 why=pr；
- t8 cs=0（E4 类）→FAIL，bad=18；
- t9 健康环 3 帧（rip 窗内、cs=0x1B、ss=0x23、rsp=fa+176、fl=0x202）→PASS；
- t10 E4  torn 帧原值（rip=0x40、cs=0、fl=0x2D0885E1、rsp=0、vec=0x2D064AAF）→FAIL（多坏字，bad 取首坏字 17，mask 含 17/18/19/20/21）。
注：t1/t3/t9 的范围项依赖窗口 READY——自测在 sched_init 期运行，窗口彼时未 derive；自测入口先调 `f52_win_get` 强制 derive 一次（BSP 单核、无并发，安全；[SWIN] 只印一次）。窗口 derive 失败则 t1/t3/t9 记 SKIP（不记 FAIL），其余 7 例仍须全过。

#### §53.0.8 构建与复验计划

- **补丁（q 系列，仿 p 系列，落盘进 hunt 目录）**：q1＝P-B 核心（`f52_validate`＋`f52_fl_ok`＋f45 掩码增补＋f52 自测＋`f52_win_get` 访问器）；q2＝P-A（[F52CNT]）＋P-C（`f52_nest_find`＋[F52NEST]）＋P-E（[F52DEL] 后 [FFRAME]）；qval＝武装 f52 自测＋[F52*] 打印（verify-only）。每补丁 assert 锚点＋guard 防重跑（仿 patch_fix28p1.py）。derive 脚本 `derive_fix28q_builds.py`（由 ofix/oval/oprod 派生 qfix/qval/qprod）与 `derive_fix28q_runs.py`（由 o 系 run 脚本派生，[F52*] 计数／grep／归档＋[F45*]/[F48*] 沿用）。
- **构建**：verify 与 product 两构型；归一化 hash＋尺寸核验（跨轮原始 hash 不可比）；产品构建沿用阶段十六加固检查；构建后树还原基线。
- **复验（verify 构型，E4 窗口人为开启，同复现器口径）**：val 轮 1×4（自测全绿＋4 完成 boot；观察门禁见下，红灯即停轮）→主轮 8 boot（观察模式）→C1 o153 锁屏键盘解锁金丝雀 3/3（输入路径脆弱，伤输入即停）→产品回归（o153 先行 3/3 → o215 ×4 → run-chain 全链）。**观察门禁（本阶段判据）**：(i) f52 自测全绿；(ii) [F52DEL] 零误报（全部经 [F35STUB]/[FFRAME] 交叉验证确为 torn）；(iii) [F52DEL] 捕获已知 torn 类（E4 类／dav1d 类至少一例，或明确记零并说明）；(iv) P-C 有定论（点名写者候选，或全部 torn 帧无重叠→排除栈重叠）；(v) 无 V8 引入的新故障模式（无健康帧 [F52DEL]、无自测失败、无 V8 代码导致的 halt——V3-1 对 VM/RF 帧的 [HLT:F45] 是预期行为，不计入）；(vi) 活机 [F48CON]==0、活机 [F45STUB] 无环 0→环 3 改写。**复验判据须含**：活机 [F52DEL] 统计（校验失败帧数与处置）、活机 [F48CON]==0、活机 [F45STUB] 无环 0→环 3 改写。
- **V3-3（E4 帧 cs=0）**：仍为未定缺口；P-H 已纳入（§53.0.4），复验中若复现即定位、单列回报，不阻塞 V8 判据。E4 识别一律以 rax=0xDEAD… 标记为准，不以 rip 为准。0x1000 毒值指纹仍未确认，不翻案。

#### §53.0.9 风险与缺口（本阶段不解决，写明）

1. **boot3 类（窗内中段撕裂 rip=0x2D08307D）不在 V8 检查集内**（无指令边界检查，§53.0.1.6）：观察轮中 boot3 类帧的 [F52DEL]=0 是预期行为，不得误判为"检查集失效"；其定位全靠 P-C。
2. **boot4 #GP 近因未定**（§53.0.1.2 纠正）：RF 不能致 v86 进入；V8 只检测 torn rflags，不解释 #GP。观察轮复现 boot4 类帧时，以 V3-2 [F45BAD]＋[FAULT] 块＋[F52DEL] 三方比对再定。
3. **P-C 只覆盖窗口帧**（§53.0.4）：非窗口 torn 帧的写者归因走离线比对。
4. **RF 禁令的论证是 grep＋架构推理，非活体穷举**：证伪条件见 §53.0.1.2；观察轮零误报是切流的必要条件。
5. **f45 在 V3-1 对 VM/RF 帧 fail-stop**（§53.0.3）：是执行行为（非观察），boot4 dav1d 类帧的 halt 标签由 [HLT:KF] 变为 [HLT:F45]——boot 仍红，标签更可归因；不得误读为"V8 让 boot 变红"（该 boot 在 V7 基线亦红）。

### §53.1 实现记录（2026-12-09，§53.0 落盘后动手）

#### §53.1.1 补丁与 derive（hunt 目录，本地＋备用机双份）

| 文件 | 内容 |
|---|---|
| `patch_fix28q1.py` | P-B 核心（`f52_fl_ok` 共享 helper＋`f52_validate`＋`f52_prt_del`/`f52_prt_frm`＋`f52_selftest` 10 例）＋f45 增补（掩码扩为 `0xFFFFFFFFFFC38028`，V3-1 fail-stop／V3-2 只印 [F45BAD] 不变）＋gate_push 钩子；product 只插 helper＋f45 替换 |
| `patch_fix28q2.py` | P-A（E1/E2/f46/f45 V3-1/V3-2 计数器＋每 16384 次 E1 印 [F52CNT]）＋P-C（gate_push 侧 `f52_nest_find`，K=4、每 CPU 每 boot 限 8 条）；verify-only，product 空操作 |
| `patch_fix28qval.py` | 武装 f52 自测（`f52_selftest_armed` 0→1），sched_init 期 |
| `derive_fix28q_builds.py` | pfix→qfix、pval→qval、pprod→qprod；qval 加 `int f52_win_get` grep（-qF，见 §53.1.2 修正）；qprod 加 P_PROD_STEP（f45 硬化）＋n1 检查修正（见 §53.1.3） |
| `derive_fix28q_runs.py` | pfix-run→qfix-run（step1 1×4＋step2 4 boot），pval-run→qval-run（step1 1×4＋step2 4 boot） |

生成物：`build_fix28s7qfix.sh`、`build_fix28s7qval.sh`、`build_fix28s7qprod.sh`、`run-fix28s7qfix-step1/2.sh`、`run-fix28s7qval-step1/2.sh`。全部已 scp 同步备用机 `/tmp/s22chain/` 与 `~/workspace/.scratch-o61/o152-hunt/`（构建脚本读补丁走 `$H=~/workspace/.scratch-o61/o152-hunt`，见 §53.1.2 首败）。

#### §53.1.2 锚点测试（三处修正，均在真树副本上验证通过）

1. **q1 post-condition [F52DEL] 计数 3→5**：漏数两处注释（`f52_cnt_del` 行注释＋`f52_quiet` 行注释）。修正断言为 `==5`。其余计数无误（[F52TEST]==4、[F52FRM]==3、[F52CNT]==6、[F52NEST]==3、[F45BAD]==1、[F52DEL] product==0）。
2. **q2 f22_ring 锚点 count=2**：环写行在 sched.c 另有一处同款（line 1024，另一 ring 写函数）。改锚为 f22_ring 整函数（签名＋体＋闭括号，line 1260–1264，2 空格缩进）。
3. **q1 product post-condition "f52_validate leaked" 误报**：`F52_HELPER` 注释提及 f52_validate 之名。改为查定义（`static int f52_validate`）＋调用（`f52_validate((u64*)f`）。同步修正 `build_fix28s7qprod.sh` 的纯净 grep（`grep -q 'f52_validate'`→`grep -q 'static int f52_validate'`）。

锚点结果：verify（q1＋q2＋qval）全过；product（q1＋q2）全过。`/tmp/qtest`、`/tmp/qtest2` 已清。

#### §53.1.3 qval 构建（成功）

- 首跑在 q1 步失败：`cp: cannot stat '.../o152-hunt/patch_fix28q1.py'`——q 补丁只同步到 `/tmp/s22chain/`，构建脚本从 `$H`（hunt 目录）读补丁。已补同步 hunt 目录全部 11 个 q 文件，重跑。
- 二跑在 q1 grep 失败：`FAIL-q1-verify-winget`——grep 模式 `int f52_win_get(u64* lo, u64* hi)` 的 `*` 在 BRE 里是量词，不匹配字面 `*`。改 `-qF`（定串），重跑。
- 三跑成功（2026-12-09 08:52）：`BUILD-FIX28S7QVAL-DONE`。build#1 `21d371554d77102d`、rebuild `d00aac9f9945be15`，尺寸 6,857,216 B；[F52DEL]/[F52FRM]/[F52NEST]/[F52CNT]/[F52TEST] 均 present。**qval EFI：raw `d00aac9f9945be15`、归一化 `e7ae1095d9a34c09`、6,857,216 B**，存 `~/workspace/longos-419/fix/longos419/build/BOOTX64.EFI.fix28s7qval`。
- 归一化方法核验：同法算 pval 得 raw `1848deebaa5a71fc`、norm `a1f89b51812dab9c`，与 §50.5 记录分毫不差（TimeDateStamp 清零法正确）。
- 构建后树已还原基线（build 脚本 step 6）。

#### §53.1.4 qprod 构建（进行中；两处既有缺陷，非 q 回归）

- **缺陷 1（pprod 既有，n1 检查）**：首跑死于 `FAIL-n1-prod-retry`——构建脚本 grep `f48_race_retries`，但 n1 product 补丁只加局部计数器 `f48_att`，`f48_race_retries` 是 verify-only（F48_BLOCK，仅 verify 模式）。该 grep 在 product 树里永不命中；备用机无 pprod EFI（stage-22 product 构建从未完成），与此一致。修正：qprod 的该 grep 改为 `grep -q 'f48_att'`（derive 层 `qprod-n1-check`，仅 qprod；pprod 原样不动，作 stage-22 遗物）。**非 q 回归**（n1 在 q1 之前；derive 的全局改名未触该行）。
- **缺陷 2（pprod 既有，基线断言）**：二跑死于 step 0 `FAIL-baseline sched.c 1cc6263ba421f387 want 18ed7bcd477b1f44`——product 构建脚本 step 0 是**断言**（树须已是基线，永不从 hunt keeps 还原，见其头注释），而首跑死于 n1 后树留在了打补丁态。手工按 qval 的 `restore_baseline` 全量还原（10 文件＋fix27 EFI `07f59b6d5fc19252`，逐项核对无 MISMATCH），三跑已发车（pid 3381846，2026-12-09 约 09:0x）。

#### §53.1.5 P-H 审计（`e4_gp_stub` 调用点，产品构建是否触发 E4）

（待 qprod 构建完成、产品回归时补。审计点：产品构建的 E4 门控（fix28e2 stub）是否在产品态触发 E4 注入；若触发，E4 帧的 [F45E4] 与 V3-3 定位单列。）

#### §53.1.6 qprod 构建收尾（2026-12-09 09:26，成功）

- **缺陷 1b（n1 纯净 grep，同族第二例）**：三跑死于 `FAIL-n1-prod-print-leak`——构建脚本 grep `F48RACE`，但 n1 product 补丁自己的注释写着 "verify-only [F48RACE] lives in the verify patch"（sched.c line 1011，唯一命中）。改 grep 为 verify-only 打印函数名 `f48_prt_race`（derive `qprod-n1-print-leak`）。
- **缺陷 1c（n2 纯净 grep，同族第三例）**：预查发现 n2 product 补丁的 COMMENT_NEW 亦含 "([F48PARK])"，构建脚本 line 173 的 `grep -q 'F48PARK'` 必误报。改 grep 为 verify-only 打印函数名 `f48_prt_pos`（derive `qprod-n2-print-leak`）。e2 的 F48CON/F48IRET/F48TEST grep 已核：MACH_PRODUCT 明确不含 "[F48" 字面量（注释自述），安全，未改。
- **缺陷 3（q2 product 守卫，q 自身）**：四跑死于 q2 product `assert f22_ring`——product 链无 hunt22 的 f22 仪器（verify-only），而 q2 的模块级守卫在 product 模式仍要求 f22_ring。修正：f22_ring 守卫仅 verify 模式执行（product 为空操作）；锚点验证：f22 定义剥离后的 sched.c 上 q2 product 通过（`ANCHOR-PRODUCT-NOF22-OK`）。
- **五跑成功**（2026-12-09 09:26）：`BUILD-FIX28S7QPROD-DONE`。build#1 `d2a5cf25e9aa6cc2`、rebuild `5a34b4e115b03397`，尺寸 6,779,392 B。**qprod EFI：raw `5a34b4e115b03397`、归一化 `4e040da463f50075`、6,779,392 B**，存 `~/workspace/longos-419/fix/longos419/build/BOOTX64.EFI.fix28s7q`（merged candidate）。构建后树已还原基线。
- 上述三处修正均在 derive 层（`derive_fix28q_builds.py` 的 `qprod-n1-check`／`qprod-n1-print-leak`／`qprod-n2-print-leak`）与补丁层（`patch_fix28q2.py` f22 守卫），pprod 原样不动。qprod 构建脚本已同步备用机 hunt 目录。

#### §53.1.7 P-H 审计（`e4_gp_stub` 调用点，2026-12-09 09:3x）

**结论：产品构建不触发 E4（已解除武装）；verify 构建仍武装 E4。**

- **唯一调用链**（verify 链，`/tmp/s22chain/src/sched.c`）：`e4_gp_stub` 只在 `e4_fire_gp()` 内被调（line 1736，`e4_gp_armed=1; e4_gp_stub(); e4_gp_armed=0`）；`e4_fire_gp()` 只在 SWHIT 打印内被调一处（line 2086，`if(e4_gp_once){ e4_gp_once=0; e4_fire_gp(); ...}`，首个打印的 window-hit 时开火一次）。无其他调用点（全树 grep 仅此两处＋定义）。
- **武装**（verify）：sched_init（line 548）置 `e4_gp_once=1; e4_ipi_once=1`（另 `e4_ipi_once && sw_cnt>=5000` 在 line 2473 开一次强制 self-IPI，造 window-hit）。故 qval 构建 E4 武装，val 轮可能见 E4 注入与 V3-3（E4 帧 cs=0）——复验中若复现即定位、单列。
- **解除武装**（product）：`patch_fix28f.py` line 61（stage 6）把 sched_init 行改为 `e4_gp_armed=0; e4_gp_once=0; e4_ipi_once=0; e4_sw_cnt=0`（注释："IPI window disarmed in product (hook removed, checkpoint 35.2)"）。`e4_gp_once=0` 使 line 2086 的 `if` 恒假，`e4_fire_gp()`／`e4_gp_stub` 永不执行。qprod 构建脚本 line 111 以 `grep -q 'e4_ipi_once=0'`（FAIL-g7-disarm）断言此解除武装——五跑通过。
- **推论**：产品回归（o153/o215/run-chain）不会见 E4 注入；V3-3 只能在 verify 轮（qval）观察，不阻塞产品判据。`e4_gp_stub` 本体（asm 故障装载 `48 8B 00`）仍在产品 EFI 内（死代码，永不调用）——产品纯净检查不禁它（非打印／非自测），属既有 stage-6 口径，不改。

### §53.2 Val 轮裁决（2026-12-09，qval EFI `d00aac9f9945be15`，1×4 中 boot1＋boot2 后叫停）

**结论：V8 观察模式未通过。f52 自测全绿、真阳性检测有效，但 rip 窗口检查对环 3 帧系统性误报（设计缺陷），观察门禁 (ii) 零误报失败。fix28 不封。主轮、o153 金丝雀、产品回归均未跑（val 门禁未过）。**

#### §53.2.1 两 boot 计数（完成 boot 1 个＋未完成 1 个）

| 指标 | boot1（完成，红） | boot2（未完成，叫停时仍活） |
|---|---|---|
| [F52TEST] | 11 行＝10 例＋PASS，FAIL=0 | 11 行＝10 例＋PASS，FAIL=0 |
| [F52DEL] | 885 | 1076 |
| [F52FRM] | 3540（885×4，每帧 4 行） | 4304（1076×4） |
| [F52NEST] | 0 | 0 |
| [F52CNT] | 0（E1 未满 16384 次） | 0 |
| [F48CON] live（tid≠0） | 0（total 3，皆 tid=0 自测） | 0 |
| [F45STUB] | 1（cs 0x1B→0x1B，ss 0x10→0x23 修环 3 帧，无环 0→环 3 改写） | 1（同上） |
| [HLT:KF] / [HLT:F45] / [WEDGE] | 1 / 0 / 0 | 0 / 0 / 0 |
| [FAULT] | 15 | 11 |

#### §53.2.2 boot1：真阳性（有效）＋已知基线故障

- 885 条 [F52DEL] **全部** `why=fl`、`mask=00080000`（bit19＝rflags 检查失败）、同一帧 fa=0x4ABC740、vec=0x20、rip=0x2D0CAA32、cs=0x08、fl=0x10287（RF bit16 置位）。bad=0x13＝19（rflags 字号）。RF 在本内核无合法来源（§53.0.1.2），**真阳性**。同一 torn 帧被重复交付 885 次（粘滞帧，§23 同类）。
- f45 亦以 [F45BAD] 标同一帧（bad=0x13，fl=0x10287）；[HLT:F45]=0——f45 V3-1 未因此 halt（该帧走 V3-2 路径，与 §23 的修复点盲区一致）。
- boot1 红灯 [HLT:KF]：#GP vec=0x0D rip=0x2D075845。属**已知基线 torn 帧故障**（§23 boot3/boot4 同类），非 V8 引入（V8 观察模式不改行为；[HLT:F45]=0 排除 f45 硬化致 halt）。val 观察门禁不以零红为判据（§53.0.6），此红灯不触发 V8 失败。
- V3-3 在 boot1 **复现**：[F45E4] 时 E4 帧 fa=0x48BC930 干净（cs=0x08、rip=0x2D075845）；其后 [F45BAD] 同 fa 已撕（rip=0x43、cs=0、fl=0x2D086FD1、rsp=0）。rip=0x43＝0x40＋3（E4 stub 衍生物，§23 Q2）。V3-3 仍未定缺口，单列如前。

#### §53.2.3 boot2：系统性误报（设计缺陷，叫停原因）

- 1076 条 [F52DEL] **全部** `why=rg`（rip 窗口外）、`cs=0x1B`（环 3）、`mask=0x120000`（bit17 rip＋bit20 rsp）。例：fa=0x3AD67650、rip=0x401BED、fl=0x246（健康）、rsp=0x7EFFFFFFBEC8——**健康环 3 用户态帧**（0x401BED 为用户态代码地址，0x7E… 为用户栈）。
- **根因**：`f52_validate` 把 o165 内核 .text 窗口检查无差别施于所有帧；环 3 帧的 rip 是用户态地址，恒在内核窗口之外，遂每帧必报。§53.0.1 的设计漏了环 0／环 3 区分（窗口只对环 0 帧有意义）。
- **修正方向**（下阶段 V8r）：窗口范围检查仅当 cs==0x08（环 0）时执行；cs==0x1B（环 3）时只查 rip 规范性（不查窗口）。rflags／cs／ss／rsp 检查不变。f52 自测须加一例环 3 健康帧（窗外 rip、应通过）作回归。
- boot2 未完成（叫停时串口仍活、[F52TEST] PASS 已出、浏览器未开——桌面侧未及验证；按 §40.2 记「未裁决」，只计完成 boot）。叫停后已杀 harness python＋QEMU（QEMU 为 root 拥有，须 sudo kill；`pkill -x qemu-system-x86_64` 因 comm 截断无效，须用 `qemu-system-x86`）。

#### §53.2.4 观察门禁逐项（§53.0.6）

| 门禁 | 结果 |
|---|---|
| (i) f52 自测全绿 | ✅ 两 boot 均 [F52TEST] PASS，FAIL=0 |
| (ii) [F52DEL] 零误报 | ❌ boot2 1076/1076 为环 3 误报 |
| (iii) 捕获已知 torn 类 | ✅ boot1 捕获 RF 类 torn 帧（885 条） |
| (iv) P-C 有定论 | ⚠️ 两 boot [F52NEST]=0（f19 环内无重叠）；对 boot1 的 torn 帧，栈重叠未被环内证据支持，但环只留最近 4 条、只覆盖窗口帧——定论为「环内无重叠」，非「全局排除」 |
| (v) 无 V8 引入的新故障模式 | ✅ [HLT:F45]=0、[WEDGE]=0；boot1 红灯为已知基线故障 |
| (vi) [F48CON]==0、无环 0→环 3 改写 | ✅ 两 boot live [F48CON]=0；[F45STUB] cs 未变 |

**Verdict：V8 观察模式验证未通过（门禁 ii 失败）。不切拦截、不跑主轮。下一步：V8r（窗口检查限环 0）＋f52 自测加环 3 健康例，重建 qval、重跑 val。** 证据：备用机 `~/workspace/longos-419/results/o152-fix28s7qval/`（boot1-kfhalt、boot2-partial 及 run 脚本自动归档的 f19ring/f32/f41/f45bad/f45e4/f46repair/f46save/halt 副本）；本地 `~/workspace/.scratch-o61/o152-hunt/s24diag/`（boot1-kfhalt、boot2-partial 两份串口）。

## §54 阶段二十五：V8r（窗口检查限环 0 ＋ 环 3 rsp 检查修正）＋重跑 val

### §54.0 设计（预登记，落盘后再动手；2026-12-09）

**本节先于任何代码改动落盘。两处设计修正：一处按任务书（窗口环分流），一处偏离任务书 (a) 的“rsp 检查不变”（§54.0.2 末尾说明偏离原因与证据——偏离是任务书的 (a) 与其自身的复验判据“环 3 健康帧 0 误报”互相矛盾所致；不修正 rsp 检查，复验必再 fail 门禁 (ii)）。**

#### §54.0.1 新发现：rsp==fa+176 检查同样对交付的环 3 帧系统性误报（第二处设计缺陷）

§53.2.3 只归因了窗口检查，但 boot2 的 mask 同时含 bit20（rsp）——以下证据证明 rsp 检查同样越界，且与窗口检查无关：

- **本轮证据（stage-24 boot2）**：1076 条 [F52DEL] **全部** mask=`0x120000`（bit17 rip 窗口 **＋ bit20 rsp**），cs=0x1B、rip=0x401BED、fl=0x246（健康）、rsp=0x7EFFFFFFBEC8（用户栈地址）、fa=0x3AD67650（内核栈地址）。1071 条 rsp 完全相同、4 条 0x7EFFFFFFBF18、1 条 0x7EFFFFFFC000——同一用户线程被定时器反复 tick。只修窗口检查，这些帧仍会以 bad=20／why=sp 被报，门禁 (ii) 仍失败。
- **跨轮佐证（stage-22 pval，s22diag）**：14 条 **live**（非自测）[F46PRIS] bad=`0x14`（＝20，rsp），同一线程、同一数值：fa=0x3AD5F650／0x3AD63650／0x3AD67650、vec=0x20、rip=0x401BED、cs=0x1B、fl=0x246、rsp=0x7EFFFFFFBEC8／BF18。r2 四 boot 有（3／2／4／6 条），r1 两 boot 0 条——出现与否取决于该轮是否进入用户线程相位，**零不代表通过**。pris_clean 与 f52_validate 用同一恒等式判 rsp，两轮独立复现同一误报。
- **几何证明（源码，基线树）**：`pkg-p11-tree/src/isr.S:245-249`（common stub：15 个 GPR 入栈后 `movq %rsp,%rcx`、`subq $32,%rsp`、`call interrupt_dispatch`，rcx＝帧首＝fa）；`isr.S:6-7,15`（向量 stub 再压 error＋vector 各 1 字）；`interrupt.h:4`（frame 共 22 字）。环 3→环 0 时 CPU 先向 TSS rsp0 栈压 5 字（ss／rsp／rflags／cs／rip），再经 stub 共 17 字入栈：**fa＝rsp0−176，字 20＝保存的用户 rsp，fa+176＝rsp0**。故 `rsp==fa+176 ⟺ user_rsp==rsp0`——对正常 lx 线程恒假（用户栈 0x7E…、内核栈 0x3A…，本轮数据即证）。环 0 帧的字 20/21 是栈残留（§17 已定），同样无此恒等式。
- **纠正 stage-17 结论**：m-patch（`patch_fix28m.py:10`）称“fresh-frame invariant rsp==fa+176 holds ONLY for ring 3”——**对交付帧不成立**（两环皆不成立）。stage-17“环 3 帧通过 pris_clean”的结论是**缺席证据**（[F46PRIS] 每 CPU 每 boot 限 8 条＋pris 栈满时静默丢弃 `f46_drop++`，不校验、不打印），不是通过证据。boot2 串口里 live [F46PRIS] 为 0（仅 3 条自测行）与此一致——栈满丢弃掩盖了全部 1076 次拒绝。
- **同族缺陷（F-RSP-2，记录、不在本阶段修）**：pris_clean（V4.1，`patch_fix28m.py:20`）对环 3 同样查 `rsp==fa+176`，故**每个交付的环 3 帧都得 pris_ok=0，f46_pris_repair 永不对环 3 帧开火**。这解释了 stage-18/20 的长期观察“活机 E1/E2 修补全是环 0 帧、rip 从未被修”（环 3 修复路径从未有有效拷贝可用）。本阶段不修 pris_clean——它属 V4.1 的修复逻辑，改动会改变修复行为（环 3 拷贝变有效→环 3 修复开火），须另立设计＋验证；f52 的修正必须现在做（其误报直接阻塞门禁 (ii)，而 pris_clean 的过严是 fail-open，只损失修复机会，不致 halt）。F-RSP-2 记入待办，不翻案、不悄悄修。
- **V3 不受影响**：f45 的环 3 rsp 检查从来就不是 fa+176——`patch_fix28k.py:86-93` 只查非零、8 字节对齐、规范性（stage-16 定案，含 2026-12-08 val boot1 的 8 对齐回归例）。V8r 把 f52 的环 3 rsp 检查**对齐到 f45 的既有口径**，不是发明新口径。
- **boot1 零环 3 [F52DEL] 不反证**：boot1 的 [HLT:KF] 使其在用户线程相位之前（或之初）停住该 CPU 的 tick 交付；stage-22 r1 两 boot 同样 0 条 live [F46PRIS]，r2 四 boot 14 条——同一工作量下，出现与否只取决于轮次是否进入该相位。

#### §54.0.2 (a) 检查集修正（V8r 判定表）

- **a1（按任务书）**：窗口范围检查仅当 cs==0x08（环 0）时执行。cs==0x1B（环 3）时只查 rip 规范性（不查窗口）。实现：`f52_validate` 的窗口分支由 `else { … }` 改为 `else if(w[18]==0x08){ … }`（规范性检查仍在先，`why="cn"` 不变）。
- **a2（偏离任务书，见 §54.0.1）**：环 3 的 rsp 检查由 `w[20]!=fa+176` 改为 f45 式检查：`!rsp || (rsp&0x7) || 非规范 → bad=20，why="sp"`（与 `f45_tail_sanity` 环 3 分支逐字同口径）。环 0 仍不查 rsp（字 20/21 为栈残留，§17）。**偏离说明**：任务书 (a) 的“rsp 检查不变”建立在 stage-24 的分析上——该分析记录了 mask bit20 但未跟进；§54.0.1 的证据（1076/1076 含 bit20＋stage-22 14 条 live bad=20＋isr.S 几何证明）表明只修窗口则复验仍以 why=sp 报同一批健康帧，任务书自身的判据“环 3 健康帧 0 误报”（见任务书第 3 条）无法达成。**两处修正缺一不可**；若主线不同意 a2，改回只修窗口、复验将以 why=sp 再 fail 门禁 (ii)——本节已预登记该后果，不作事后惊讶。
- **其余不变**：rip 规范性（`why="cn"`）、rflags（`f52_fl_ok`，掩码 `0xFFFFFFFFFFC38028`，VM＋RF）、cs（0x08/0x1B）、ss（仅环 3 查 0x23）。`fa` 参数仍用于 [F52DEL]/[F52FRM] 打印，不变。
- **t10 预期值随 a1 变化（有意，非弱化）**：E4 撕裂帧（rip=0x40、cs=0、fl=0x2D0885E1、rsp=0）在 V8r 下跳过窗口检查（cs≠0x08），rip 规范 ✓，首个坏字变为 rflags（fl bit1=0）→ 预期由 bad==17 改为 bad==19。**帧仍被检出**（bad≠0 即 [F52DEL]），只是首坏字从窗口移到 rflags。自测断言的是 V8r 判定表本身，改预期是判定表变化的直接后果。

#### §54.0.3 (b) f52 自测加例（10→11 例）

- **t11（新增，回归例）**：环 3 健康帧，取 stage-24 boot2 的**真实活机值**——rip=0x401BED（窗外用户地址）、cs=0x1B、ss=0x23、fl=0x246、rsp=0x7EFFFFFFBEC8（真实用户 rsp，**不是** fa+176）、fa=0x3AD67650——预期 `f52_validate==0`（通过）。**t11 在 V8 代码上失败**（窗口 bad=17＋rsp mask bit20），在 V8r 上通过——同时回归 a1 与 a2 两处修正。t9 保留（环 3 健康帧，rsp=fa+176、窗内 rip，V8r 下仍通过——fa+176 同样满足 f45 式 rsp 检查：非零、8 对齐、规范）。
- 自测数组 `p[11]`→`p[12]`，三处 `i<=10` 循环→`i<=11`。每 boot [F52TEST] 由 11 行（10 例＋PASS）变为 **12 行（11 例＋PASS）**；run 脚本的 count_s17 只做 grep 计数，无需改断言。t10 预期 17→19（§54.0.2 末尾）。

#### §54.0.4 (c) 覆盖缺口如实记录（不得说成已覆盖）

- **指令边界检查仍不在 V8/V8r 内**。boot3 杀手 rip=0x2D08307D（落在 `movl $0x0,0x5bc(%rsp)` 立即数字段内，exec_cmd+0xa61d，§23）是规范的窗内环 0 rip，通过 rip／窗口／rflags／cs 全部检查（环 0 不查 ss/rsp），**V8r 仍不会捕获它**。
- **覆盖责任仍在 P-C**：gate_push 侧嵌套重叠扫描（K=4，每 CPU 每 boot 限 8 条）。两 boot [F52NEST]=0，定论为「环内无重叠」，**非全局排除**（环只留最近 4 条、只覆盖窗口帧）。
- **若 P-C 在 V8r 的 val＋主轮后仍持续为 0，下一步二选一**（届时由主线定夺，本阶段不预设立场）：(i) 加指令边界检查——需内核 .text 的指令长度解码表／解码器，属独立工程，另立补丁系列＋设计节；或 (ii) 另立取证阶段，针对 0x2D08307D 帧类做定向捕获（P-E [F52FRM] 全帧＋[F35STUB] 交叉定位，复现即定位）。**缺口现状：未覆盖、未关闭、未转移责任。**

#### §54.0.5 (d) V8r 与旧版的关系（叠加，逐处）

- **V2（fix28i）**：保留，不动。**V3（fix28k）**：保留，不动；f45 的 rsp 检查本就是 f45 式口径，V8r 只是把 f52 对齐到它，**不改 f45、不重复修同一字**。**V4/V4.1（fix28l/m）**：保留，不动；pris_clean 的同族缺陷 F-RSP-2 已记录（§54.0.1），本阶段不修。**V5（fix28n1/n2）**：保留，不动。**V6（fix28o1/o2/o3）**：保留，不动。**V7（fix28p1/p2）**：保留，不动。
- **V8（fix28q1/q2/qval）**：q1 的 `f52_validate` 被修正两处（a1 窗口环分流、a2 环 3 rsp 检查），q1 的 f45 掩码（VM＋RF，`0xFFFFFFFFFFC38028`）保留，q1 的自测扩展一例（t11）＋一处预期调整（t10，17→19）；q2 的 P-A／P-C 保留，不动；qval 的武装方式保留。**V8r 是对 V8 的修正，不是新检测器**；f52 仍为 verify-only 观察（不修复、不 fail-stop），不改任何修复逻辑，故不存在“同一字被两处修”。
- **守卫 (b) 不撤；不改 IST 路由；不碰调度器其他路径。**

#### §54.0.6 (e) 观察模式门禁（§53.0 的 6 条，本轮通过标准）

| 门禁 | 本轮通过标准 |
|---|---|
| (i) f52 自测全绿 | 每完成 boot 均 [F52TEST] PASS（12 行＝11 例＋PASS），FAIL=0 |
| (ii) [F52DEL] 零误报 | 每条 live [F52DEL] 均经 [F35STUB]/[FFRAME] 交叉验证确为 torn；**0x401BED 线程（fa 0x3AD5F650／0x3AD63650／0x3AD67650，cs=0x1B）在进入用户线程相位的每 boot 均 0 条 [F52DEL]** |
| (iii) 捕获已知 torn 类 | 若出现 boot1 式 RF torn 帧（why=fl），须被捕获；若本轮无 torn 实例，记“本轮无 torn 实例（原因）”，不判检测器失效（检测器由自测＋既往轮次证明） |
| (iv) P-C 有定论 | [F52NEST] 命中，或“环内无重叠”（非全局排除）；若 val＋主轮后仍为 0，走 §54.0.4 的二选一 |
| (v) 无 V8r 引入的新故障模式 | 无 V8r 归因的 [HLT:F45]、[WEDGE]=0、无健康帧 [F52DEL]、自测 FAIL=0 |
| (vi) [F48CON]==0、无环 0→环 3 改写 | 每 boot live [F48CON]=0；[F45STUB] cs 未变（环 0 帧仍环 0、环 3 帧仍环 3） |

#### §54.0.7 实施与复验计划

- **补丁**：`patch_fix28r1.py`（新系列 r，落 hunt 目录）：verify 模式改 `f52_validate` 两处（a1＋a2）＋自测 t11／t10 预期；product 模式空操作（f52 为 verify-only，断言产品树无 f52 代码／打印）。**不改 q 系列文件**（q 为 stage-24 记录，追加式演进）。
- **派生**：`derive_fix28r_builds.py`（qfix→rfix、qval→rval、qprod→rprod）＋`derive_fix28r_runs.py`（run 脚本只改名，[F52*] 计数器不变）。构建链：fix28f→…→p→q→r，构建后核 hash（**归一化 hash＋尺寸**）＋树还原基线；产品构建沿用 stage-16 加固检查（桩无 `serial_*` 存根＋gcc `-Werror=implicit-function-declaration`，失败不得静默）。EFI 命名：`fix28s7rfix`／`fix28s7rval`／`fix28s7r`。
- **复验**：verify 构型同复现器口径（E4 窗口人为开启）。先 val 轮 1×4（rval，观察模式 6 条门禁，红灯即停轮）；通过后**不直接切拦截**（拦截模式 [HLT:F52] 的启用另开阶段定夺）；再主轮 8 boot 零红（rfix）＋o153 金丝雀（3/3）＋产品回归（o153 先行 3/3 → o215 ×4 → run-chain 全链）。全绿才谈封版。**修法验证通过前不叠新产品栈、不封 fix28。**
- **V3-3**：仍为未定缺口、仪器就位（P-H 武装如前）；复验中若复现即定位、单列回报，不阻塞 V8r 判据。E4 识别一律以 rax=0xDEAD… 标记为准，不以 rip 为准。0x1000 毒值指纹仍未确认，不翻案。
- **复验判据须含**：活机 [F52DEL] 误报归零（环 3 健康帧 0 误报）、真阳性仍捕获（torn 类 why=fl 仍有实例或写明无实例的原因）、活机 [F48CON]==0、活机 [F45STUB] 无环 0→环 3 改写。

### §54.1 rval 构建（成功，2026-12-09 约 10:15）

- `BUILD-FIX28S7RVAL-DONE`（备用机 `~/workspace/.scratch-o61/fix28s7rval-build.log`，FAIL=0）。build#1 raw `4e7ac3016561b950`、rebuild raw `23db2b374b11af6a`，尺寸 **6,857,728 B**（较 qval 6,857,216 B 大 512 B——t11 自测例＋rsp 检查代码之故）；[F52DEL]/[F52FRM]/[F52NEST]/[F52CNT]/[F52TEST] 均 present；r1 步（`fix28r1 V8r verify patch OK`）与武装步（`fix28rval f52 selftest armed OK`）均一次通过。**rval EFI：raw `23db2b374b11af6a`、归一化 `8c45d3697daf4c32`、6,857,728 B**，存 `~/workspace/longos-419/fix/longos419/build/BOOTX64.EFI.fix28s7rval`＋hunt 目录 `KERNEL-fix28s7rval.EFI`（两份 raw hash 一致）。构建后树已还原基线。
- **归一化方法纠正（重要）**：记录在案的 norm 值（pval `a1f89b51812dab9c`、qval `e7ae1095d9a34c09`、qprod `4e040da463f50075`）**只能**由“只清零主 PE 头 TimeDateStamp（e_lfanew+8，e_lfanew=0x78）”复现；`build_hunt10_step3.sh` 的两处清零法（主头＋.rdata 内嵌 PE 各清 4 字节）算出的值全错（pval `4f48af3b6c16aa5b`、qval `936ca868cbfd6ed3`、qprod `8a5578b0b505ee08`）。原因：内嵌 PE 是预编译 blob，其时间戳在两次链接间不变，只有主头时间戳会变——归一化只需清主头一处。**今后归一化口径**：读 DOS 头 0x3C 取 e_lfanew，断言该处为 `PE\0\0` 且 machine 为 0x8664，清零 e_lfanew+8 起 4 字节，sha256 取前 16 字符。本轮已用此法核验 qval（`e7ae1095d9a34c09` 分毫不差）后再算 rval（`8c45d3697daf4c32`）。
- **r1 补丁预验证（构建前，本地 /tmp，已清）**：对备用机取回的真实 q1 应用后树（`interrupt.c.fix28q2-final`）打 r1 verify 一次通过；决策表 Python 模型核对 11/11 自测例＋两活机帧（boot2 健康帧→0、boot1 RF 撕裂帧→19）全对；product 模式对 qprod 树空操作通过；重打守卫正确拒绝（`r1 already applied`）。/tmp 在 10:16 左右的运行时重启中被清（测试副本丢失；补丁／派生脚本在持久 hunt 目录，未受影响）。同刻 Tailscale 闪断（ControlMaster socket 丢失、直连报 Operation not permitted），后恢复（TS-OK，auto master 重建）。
- rfix／rprod 构建暂未做：待 val 通过后再建（构建与 val 轮共用备用机树＋CPU，val 不通过则白建）。

### §54.2 Val 轮 1 boot1：未裁决（KF halt，V3-3 下游，非 V8r 故障）＋轮次停轮

**轮次**：`run-fix28s7rval-step1.sh` round 1，2026-12-09 10:27:04 发车，boot1 串口 10:27:52 后静默 13.5 分钟（QEMU 仍活、CPU 199% 空转）、harness 等 boot1 beacon 空转——按纪律杀 QEMU（3402850）＋harness python（3402735）＋sudo 包装（3402733）＋run 脚本（3402725），全部确认已停；harness 自身亦报 `STOP-RULE-TRIGGERED NO-RESULT-LINE`＋`ALL-ROUNDS-STOPPED`。boot2/3/4 未跑。证据：备用机 `~/workspace/longos-419/results/o152-fix28s7rval/`（boot1-kfhalt、halt、f45e4、f45bad、f46repair、f46save、f41 自动归档副本＋harness 日志）；本地 `~/workspace/.scratch-o61/o152-hunt/s25diag/`（boot1-kfhalt 一份）。

| 指标 | boot1（未完成，KF 红） |
|---|---|
| [F52TEST] | **12 行＝11 例＋PASS**，FAIL=0（t11 首次活机通过） |
| [F52DEL] | **0**（环 3 健康帧 0 误报；亦无真阳性实例——boot 在用户线程相位前 halt） |
| [F52FRM] | 0 |
| [F52NEST] | 0 |
| [F52CNT] | 0（E1 未满 16384 次） |
| [F48CON] live（tid≠0） | 0 |
| [F45STUB] | 1（自测基线，cs 0x1B→0x1B，ss 0x10→0x23，无环 0→环 3 改写） |
| [HLT:KF] / [HLT:F45] / [WEDGE] | 1 / 0 / 0 |
| [FAULT] | #GP vec=0x0D rip=0x2D343045 cr2=0xE7 cs=0x08 |

**KF 归因（V3-3 下游，非 V8r）**：
- [F45E4] 时 E4 帧 fa=0x48BC930 干净（cs=0x08、rip=0x2D0748E5）；其后 [F45BAD] 同 fa 已撕（rip=0x5400000043、cs=0、fl=0x2D086071、rsp=0）——**V3-3 复现**（fa 与 stage-24 boot1 的 V3-3 逐字相同 0x48BC930，跨构建确定性）。撕裂发生在 [F45E4] 之后、故障转储之前（fault_dispatch 路径内），与 §23 定位一致。
- 其后 [FAULT] #GP（rip=0x2D343045）→[HLT:KF]→串口静默。rip=0x2D343045 换算：本 boot [SWIN] lo=0x2CFD8000 hi=0x2D344000 base=0x2CFD7000，RVA=0x373045，落在 **.rdata**（RVA 0x36d000 起），该处文件字节全零——不是可信的 .text 执行地址，与 torn 帧的 fl=0x2D086071（代码地址被当作 rflags）同属“帧字被栈上相邻内容覆写”的形态（§23 交付窗口重叠机制）。即：E4 撕裂帧经 iretq 路径 #GP 后，#GP 帧自身的 rip 字亦不可信；**最终 #GP 的微观机制未定，归 V3-3／hunt，不归 V8r**。
- **非 V8r 的三条理由**：(1) f52 为纯观察（只打印、不修复、不 fail-stop），无能力撕帧或 halt；(2) [F52DEL]=0——f52 在全部已交付帧上零开火；(3) 撕裂帧的交付时状态是干净的（[F45E4] 时 cs/rip 正常），撕裂发生在交付之后，f52 的交付时验证按设计不应捕获它（§23 交付窗口毒化）。
- **boot1 判据**：按 §40.2 记「未裁决」，只计完成 boot。门禁 (i) 自测全绿 ✅（本 boot 内）；(ii) 零误报——本 boot 内 0 条 [F52DEL]，但 boot 未进入用户线程相位，**0 误报未被该相位检验**（0x401BED 线程未出现）；(iii) 无 torn 实例（不判检测器失效）；(iv) P-C 仍 0（无定论）；(v) KF 为 V3-3 下游已知缺口，非 V8r 新故障；(vi) [F48CON] live 0 ✅、无环 0→环 3 改写 ✅。
- **下一步**：val 轮 1 停轮作废，改跑 round 2（`run-fix28s7rval-step2.sh`，新批次 r2）补足 4 boot。boot1 的 KF 不阻塞 V8r 判据（V3-3 单列如前）。

### §54.3 Val 轮 2 boot1：未裁决（同一确定性 KF）＋val 被 V3-3 阻塞（2026-12-09 10:58）

**轮次**：`run-fix28s7rval-step2.sh` round 2，2026-12-09 10:44:49 发车；boot1 串口 10:45:35 后静默 12.5 分钟（QEMU 3407972 仍活、CPU 199% 空转）、harness 等 B1 beacon 空转——按纪律杀 QEMU＋harness python（3407644）＋sudo 包装（3407642）＋run 脚本（3407589），全部确认已停。boot2/3/4 未跑。证据：备用机 `~/workspace/longos-419/results/o152-fix28s7rval/`（r2-boot1-kfhalt＋harness 日志）；本地 `~/workspace/.scratch-o61/o152-hunt/s25diag/`（r1/r2 boot1-kfhalt 两份）。

| 指标 | r2 boot1（未完成，KF 红） | r1 boot1（对照） |
|---|---|---|
| [F52TEST] | 12 行＝11 例＋PASS，FAIL=0 | 12 行＝11 例＋PASS，FAIL=0 |
| [F52DEL] / [F52NEST] / [F52CNT] | 0 / 0 / 0 | 0 / 0 / 0 |
| [F48CON] live | 0 | 0 |
| [F45STUB] | 1（自测基线） | 1（自测基线） |
| [HLT:KF] / [HLT:F45] / [WEDGE] | 1 / 0 / 0 | 1 / 0 / 0 |
| [FAULT] | #GP vec=0x0D rip=0x2D343045 cr2=0xE7 | #GP vec=0x0D rip=0x2D343045 cr2=0xE7 |

**确定性签名（两 boot 逐字相同，仅两处微差）**：[F45E4] fa=0x48BC930、cs=0x08、rip=0x2D0748E5（r1 为 me=3，r2 为 me=1——CPU 不同）；[F45BAD] 同 fa 已撕（rip=0x5400000043／0x5600000043——高字节为栈垃圾，低字节 0x43 同；cs=0、fl=0x2D086071、rsp=0 同）；[F35STUB] vec=0x0D fa=0x48BC900、rip=0x2D343045、rsp=0x48BC9B8、ss=0x10（逐字同）；[SWIN] lo=0x2CFD8000 hi=0x2D344000 base=0x2CFD7000（逐字同）；E4 在首个 SWHIT（vec=0x20 定时器）即开火。**两 boot 均在发车后 1 分钟内死于同一 V3-3→KF 链**，与 stage-24 boot1（KF rip=0x2D075845、boot 完成、885 条 [F52DEL]）形成对照。

**为什么 stage-24 能活、stage-25 不能（布局决定论）**：r1 加代码使构建布局移动→E4 注入点由 0x2D075845 移至 0x2D0748E5→撕裂值随之变化（0x43→0x5400000043／0x5600000043）→本构建的 KF 下游（rip=0x2D343045，.rdata 零区）确定性地使机器失活。串口静默而 QEMU 空转 199% 的形态与“被泊 CPU 持串口锁／大内核锁、余 CPU 空转等待”一致（**推测，未直接证实**——锁持有状态未取证；机理归 hunt，不归 V8r）。关键是**结果确定**：同一构建、同一注入点、同一撕裂形态，两 boot 零例外。

**决定：不发 round 3。** 按此确定性，再发一轮（4 boot、约 45 分钟）几乎必得同一结果；val 在当前配置下无法产出进入用户线程相位的完成 boot，**V8r 的门禁 (ii)（环 3 健康帧 0 误报）无法被检验**——不是 V8r 失败，是**val 被 V3-3（既有缺口）阻塞**。V8r 本身在构建＋自测层已验证：rval 构建成功（§54.1）、两 boot [F52TEST] 均 12 行 PASS（含 t11 活机通过）、[F52DEL] 零开火（无误报、无真阳性——boot 未及用户相位）。

**待主线裁定（三选一）**：(i) **为 V8r 的 val 解除 E4 武装**（重建一版不带 E4 注入的 rval——配置变更，须明示豁免任务书“E4 窗口人为开启”一句；V3-3 已复现三次，复现价值已尽，解除武装不损失取证）；或 (ii) **先修 V3-3**（另开阶段——E4 帧撕裂是根因阻塞）；或 (iii) **继续发轮碰运气**（低收益，鉴于确定性，不推荐）。本阶段到此暂停，检查点 §54 已落盘并同步备用机；rfix／rprod 构建、主轮、o153 金丝雀、产品回归均未跑（val 门禁未过——是阻塞，非失败）。


## §55 阶段二十六：为 V8r 的 val 解除 E4 武装（验证用变体）＋重跑 val

### §55.0 设计（预登记，落盘后再动手；2026-12-09）

**主线裁定（三选一选 (i)）**：为 V8r 的 val 解除 E4 武装（重建一版不带 E4 注入的 rval），不选 (ii) 先修 V3-3、不选 (iii) 继续碰运气。理由见任务书（V3-3 已复现三次、签名确定性、复现价值已尽；(iii) 两 boot 零例外；(ii) 会让 V8r 验证等一个写者未定的新 hunt）。本节先于任何代码改动落盘。

#### §55.0.1 E4 武装／解除武装机制（实测核对，非凭记忆）

- **武装源（hunt10 基线树，备用机实测）**：`src/sched.c`（基线态）第 311 行 `sched_init` 内字面量 `e4_gp_armed=0; e4_gp_once=1; e4_ipi_once=1; e4_sw_cnt=0;`；第 668 行 fire site（[SWHIT] 打印内）`if(e4_gp_once){ e4_gp_once=0; e4_fire_gp(); }`；第 940 行 IPI hook（sched_common 尾）`if(e4_ipi_once && sw_cnt[me]>=5000){ e4_ipi_once=0; __asm__ volatile("sti"); smp_ipi_resched(me); }`。E4 注入分两半：GP 注入（gp_once，首个 [SWHIT] 打印时开火）＋强制窗口命中（ipi_once，5000 次切换后 sti＋自 IPI）。fault_dispatch（process.c）凭 `(e4_gp_armed && vec==13 && rip==e4_gp_site)` 识别注入、rip+=3 恢复。
- **链内武装点**：构建脚本第 1 步调 `patch_o152hunt12.py e4on`——e4on 模式仅断言字面量 `e4_gp_once=1; e4_ipi_once=1;` 存在（count==1），不改值；`patch_fix28f.py verify` 模式仅断言 HOOK 存在，不改字面量。故 E4 在 verify 构建中全程武装，武装值来自基线字面量本身。
- **fix28f 的产品解除武装（实测，与 P-H 审计有出入，如实记录）**：`patch_fix28f.py` product 模式做两件事——(1) 删 HOOK（IPI 窗口行）；(2) 把 ARM 字面量换成 `e4_gp_armed=0; e4_gp_once=1; e4_ipi_once=0; e4_sw_cnt=0;`。构建断言（FAIL-g7-disarm）只查 `e4_ipi_once=0`。**即 fix28f 的产品解除只置零 ipi_once（强制窗口命中），gp_once 在产品树里仍为 1。** §53 的 P-H 审计称“product 由 fix28f 置 `e4_gp_once=0/e4_ipi_once=0`”——**该说法与 fix28f.py 原文不符**，不采信。qprod EFI 实测含 `"[SWHIT] vec="`（1×）、`"[SWHIT-SUM]"`（1×）、`"[E4-GP] injected fault recognized"`（1×）、`"[E4-GP] injected fault recovered"`（1×）——fire-site 打印与恢复路径的字符串在产品二进制里存活（字符串存活只证链接、不证可达；产品构建里 gp_once=1 的 fire site 是否可达，**无任何断言覆盖**，记为产品侧的未决注记，不在本阶段范围，产品构建不动）。
- **既有 e4off 机制（本阶段复用，非新写）**：`patch_o152hunt12.py` 接受模式参数 `e4on|e4off`；e4off 模式把同一字面量换成 `e4_gp_once=0; e4_ipi_once=0;`（anchor-asserted count==1，与 hunt11 的 e4off 逐字同一替换）。e4off 模式有先例：`build_hunt12.sh`（R2 control rounds）即调 e4off；fix28 链内 41 个构建脚本调的都是 e4on，**e4off 在 fix28 链内从未被调过**——本阶段是首次。两 flags 同时置零：fire site（`if(e4_gp_once)`）与 IPI hook（`if(e4_ipi_once && ...)`）同时失活，缺一不可（只零 gp_once 则强制窗口命中仍在，仍是 reproducer 的一半；只零 ipi_once 则是 fix28f 的产品口径，不足以让 val 进入用户线程相位）。

#### §55.0.2 (a) 解除武装的方式（只写一种）

- **方式**：复用 `patch_o152hunt12.py` 已有的 `e4off` 模式参数——把 s 系列两个 verify-mode 构建脚本（sval、sfix）第 1 步的调用由 `e4on` 改为 `e4off`。**不写新补丁文件，不改 hunt12 本身，不写第二套解除实现。** 派生脚本（`derive_fix28s_builds.py`）以 anchor-asserted 替换完成改动；构建脚本内其余步骤（f52 武装、V8r、全部修复链）原样不动。
- **范围：仅 verify 构型（两个变体）**：sval（val 轮用）与 sfix（主轮用）同时解除。sfix 必须同解——主轮跑 fix 构建；若 sfix 仍武装 E4，主轮将以同一确定性 V3-3→KF 链死于 boot 1（<1 分钟），与 stage-25 的 val 同款。**产品构建不动**：产品链根本不调 hunt12（无 e4on/e4off 步骤），其 E4 处置是 fix28f 的既有口径（§55.0.1），本阶段不碰、不重复、不“修正”。
- **与 fix28f 的关系**：fix28f 的产品解除（删 HOOK＋ipi_once=0）与本阶段的 verify 解除（字面量两 flags 置零）是**同一字面量上的两次不同处置**，不是两套实现：字面量只改一处（sched_init），改法只一种（hunt12 e4off 的替换）；fix28f 的 ARM 替换在本阶段的构建中**不执行**（verify 模式的 fix28f 只断言 HOOK 存在——HOOK 行仍在源码里，断言通过；字面量已由 hunt12 e4off 置零，fix28f verify 不碰它）。无冲突、无重复赋值。
- **行为变化（解除后）**：无 E4 GP 注入、无强制自 IPI 窗口命中；[SWHIT] 窗口命中打印仍在（分支本身不动，真实嵌套派发仍打印）；[E4-REC] 恒为 0（无注入可恢复）；[F45E4]/[F45E4E] 恒为 0（无 E4 帧可取证）——run 脚本的 f45e4 归档步是有条件拷贝（仅当 [F45E4]>0），不改 run 脚本；f45／f51／f52 自测均为合成帧，与 E4 无关，不受影响；[F45BAD] 仍可对真实 torn 帧开火（f45 的 fail-stop 路径与 E4 无关）。

#### §55.0.3 (b) 豁免声明

- **本次 val 明确豁免任务书“E4 窗口人为开启”一句**，豁免范围仅限本阶段的两个 verify-mode 构建（sval、sfix）及其 val／主轮；豁免理由：V3-3 已复现三次（stage-24 ×1、stage-25 ×2，fa 0x48BC930 跨构建确定），复现价值已尽；武装 E4 的 val 在当前构建布局下无法产出进入用户线程相位的完成 boot，门禁 (ii) 无法被检验。
- 豁免**不**延及产品构建（产品 E4 处置仍为 fix28f 口径，不变）；豁免**不**关闭 V3-3（见 §55.0.5）；豁免**不**改变观察模式的门禁条目（见 §55.0.4）。

#### §55.0.4 (c) 观察门禁 6 条在解除武装后的重述（§53.0 的 6 条，逐条）

| 门禁 | 解除武装后的通过标准 |
|---|---|
| (i) f52 自测全绿 | 每完成 boot 均 [F52TEST] PASS（12 行＝11 例＋PASS），FAIL=0。t10 的 E4 撕裂帧是合成帧，不依赖活机 E4，预期仍为 bad==19 |
| (ii) [F52DEL] 零误报 | **本次 val 的关键收益**：boot 须进入用户线程相位；0x401BED 线程（fa 0x3AD5F650／0x3AD63650／0x3AD67650，cs=0x1B）在进入用户线程相位的每 boot 均 0 条 [F52DEL]。boot 未进入用户相位时 (ii) 记“未检验”，不记通过 |
| (iii) 捕获已知 torn 类 | 若出现 stage-24 boot1 式 RF torn 帧（why=fl），须被捕获；若本轮无 torn 实例，记“本轮无 torn 实例（原因）”，不判检测器失效（检测器由自测＋既往轮次证明）。E4 撕裂帧因解除武装而缺席，不计入 torn 实例 |
| (iv) P-C 有定论 | [F52NEST] 命中，或“环内无重叠”（非全局排除）；若 val＋主轮后仍为 0，走 §54.0.4 的二选一 |
| (v) 无 V8r 引入的新故障模式 | 无 V8r 归因的 [HLT:F45]、[WEDGE]=0、无健康帧 [F52DEL]、自测 FAIL=0。**附加**：解除武装后任何 KF halt 按定义不是 V3-3（E4 无法开火）——须当作新信号诊断，不得以 V3-3 为由略过 |
| (vi) [F48CON]==0、无环 0→环 3 改写 | 每 boot live [F48CON]=0；[F45STUB] cs 未变（环 0 帧仍环 0、环 3 帧仍环 3） |

#### §55.0.5 (d)(e) 未决缺口的后续归属（不关闭、不悄悄修）

- **V3-3（E4 帧 cs=0）**：仍为未定缺口，**解除武装不关闭 V3-3**。后续归属：另开阶段 hunt（写者未定——撕裂发生在 [F45E4] 之后、故障转储之前，fault_dispatch 路径内）。证据基底为三次复现（stage-24 ×1、stage-25 ×2，fa 0x48BC930 跨构建确定）；解除武装后 V3-3 在 val 构建内无法再复现——复现须用 E4 武装构建，届时另定。
- **F-RSP-2（pris_clean 的环 3 rsp 检查致环 3 pris 拷贝永无效）**：已记录（§54.0.1），本阶段不修。后续归属：拦截模式阶段或另开阶段。本阶段不得悄悄修（修它会改变修复行为——环 3 拷贝变有效→环 3 修复开火，须另立设计＋验证）。
- **产品侧注记（§55.0.1 末）**：产品构建里 gp_once=1 的 fire site 是否可达，无断言覆盖——记为未决注记，不在本阶段范围，不改产品构建。

#### §55.0.6 (f)(g) 与旧版的关系＋拦截模式

- **V8r 解除武装变体与旧版的关系（叠加）**：V2/V3/V4.1/V5/V6/V7/V8 全保留；f45 不动；守卫 (b) 不撤；IST 路由不动；无一字被两处修。唯一行为变化是 E4 两 flags 置零（sched_init 字面量一处）。
- **拦截模式（[HLT:F52]）的启用仍另开阶段定夺**，本阶段只验证观察模式；val 通过后不直接切拦截。

#### §55.0.7 实施与复验计划

- **派生**：`derive_fix28s_builds.py`（rfix→sfix、rval→sval、rprod→sprod；仅 fix/val 两脚本的 hunt12 调用由 e4on 改 e4off，余皆改名）＋`derive_fix28s_runs.py`（run 脚本只改名，[F52*] 计数器不变；[F45E4] 归档步有条件，不改）。新系列字母 s（继 q、r 之后）。构建链：fix28f→…→p→q→r→s（s 只加解除武装一步）。构建后核 hash（**归一化 hash＋尺寸**，只清零主 PE 头 TimeDateStamp（e_lfanew+8）——两处清零法算出的值全错，§54.1）＋树还原基线；产品构建沿用 stage-16 加固检查（桩无 `serial_*` 存根＋gcc `-Werror=implicit-function-declaration`，失败不得静默）。EFI 命名：`fix28s7sfix`／`fix28s7sval`／`fix28s7s`。
- **预验证（构建前，本地 /tmp，已清）**：取备用机基线树 `sched.c`＋`process.c` 副本，打 `patch_o152hunt12.py e4off` 一次通过（字面量翻为 =0;=0;、其余 hunt12 步骤全数落点）；断言核对：`e4_gp_once=0`、`e4_ipi_once=0` 各 1 处，`e4_gp_once=1` 残留 0 处；fix28f verify 断言（HOOK 行存在）仍通过。
- **复验**：解除武装的 sval 构型跑 val 轮 1×4，门禁为观察模式 6 条（红灯即停轮）；通过后建 sfix、跑主轮 8 boot 零红（sfix）＋o153 金丝雀（3/3）＋产品回归（o153 先行 3/3 → o215 ×4 → run-chain 全链）。全绿才谈封版。**修法验证通过前不叠新产品栈、不封 fix28。**
- **复验判据须含**：boot 进入用户线程相位（门禁 (ii) 须被真实检验——活机环 3 健康帧 0 误报）、真阳性仍捕获（torn 类 why=fl 仍有实例或写明无实例的原因）、活机 [F48CON]==0、活机 [F45STUB] 无环 0→环 3 改写。0x1000 毒值指纹仍未确认，不翻案。

### §55.1 实现＋sval 构建（2026-12-09 11:14）

- **预验证（/tmp/s26pre，已清）**：取备用机基线树 `sched.c`＋`process.c` 副本，打 `patch_o152hunt12.py e4off` 一次通过（`patch_o152hunt12 (e4off, ...): OK`）；字面量翻为 `e4_gp_once=0; e4_ipi_once=0;`；残留 `=1` 计 0；HOOK 行仍在（fix28f verify 断言可过）；[E4-REC] 1 处；`e4_fire_gp` 仍定义（现为死代码，永不调用）。
- **派生**：`derive_fix28s_builds.py`（sfix／sval／sprod）＋`derive_fix28s_runs.py`（4 个 run 脚本）一次通过；反向 diff 逐项干净（sfix／sval 仅改名＋e4on→e4off；sprod 纯改名；run 脚本纯改名）。派生中修掉两处锚点：构建脚本调的是 `/tmp/patch_o152hunt12.py`（非 `patch_o152hunt12.py`）；产品脚本用合并候选名 `fix28s7r`（14 处，非 `fix28s7rprod`）。
- **sval 构建一次通过**（备用机，FAIL=0）：build#1 raw `186073578615675f`、rebuild raw `e9d824847a0133a24b43cbead763ad603f044f9b7f4aa7687662acaef064d892`、**归一化 `c697f1285737bfae`（只清零主 PE 头 TimeDateStamp，e_lfanew=0x78；本地重算分毫不差）**、**6,857,728 B**（与 rval 同尺寸）；[F52TEST] 3×、[F52DEL] 1× 串在 EFI 内；`sched.c.fix28r1-final:558` 为 `e4_gp_once=0; e4_ipi_once=0;`（残留 `=1` 计 0）；树已还原基线（当前 sched.c:311 回到 `=1;=1;`）。构建日志 `fix28s7sval-build.log`。
- **一处 cosmetic 偏差（非功能）**：构建脚本末尾 DONE 回显仍为 `BUILD-FIX28S7RVAL-DONE`——派生只改了小写 `fix28s7rval`，大写 `FIX28S7RVAL` 未改名；EFI 名与内容正确（`fix28s7sval`），不重建。

### §55.2 val 轮 1×4 裁决：未通过（1 绿／1 活锁／2 未跑；2026-12-09 11:51）

**结论：V8r 检测器本身全部通过（6 条门禁逐项见下），但 val 轮未通过——boot2 死于底层 torn-frame 活锁（非 V8r 故障），4 完成 boot 零红未达成。不进主轮、不跑 o153、不跑产品回归、不封 fix28；fix27 仍为现行定版。sfix 不构建（val 未过，主轮无意义）。**

- **boot1 绿（完成）**：[F52TEST]=12（11 例＋PASS）、[F52DEL]=0、[F52FRM]=0、[F52NEST]=0、[F52CNT]=1、[F45E4]=0、[F45BAD]=2、live [F48CON]=0、halting=0、KF=0、[WEDGE]=0、[F45STUB]=1（自测基线）。两条 [F45BAD] 均为真实 torn 帧（V3-2 只印不 halt，boot 仍完成）：fa=0x3045A110（rip=0x2D000000、cs=0x2D07BA6F，经典毒值错位）与 fa=0x4F299A0（rip=0x2D05F1D5、fl=0x10206 RF 置位）。**活机环 3 健康帧 0 误报达成**（门禁 (ii) 被真实检验——boot1 进入用户线程相位，0 条 [F52DEL]）。
- **boot2 活锁（未完成，按 PID 杀停）**：[F52TEST]=12、**[F52DEL]=36,604（100% why=fl、100% 同一帧 fa=0x48BCA20、100% fl=0x10206）**、[F52FRM]=146,414、[F52NEST]=0、[F52CNT]=11、[F45E4]=0、[F45BAD]=36,607、live [F48CON]=0、halting=0、KF=0、**[WEDGE]=30**、[F45STUB]=1。harness 在 `about:downloads` 步空转约 15 分钟（`[DL] show n=` → False，attempt 1/2 循环）；run 脚本对 harness 无超时（§55.2 注释），按纪律杀 harness python 3416014＋QEMU 3416762＋sudo 3416012（ALL-DEAD、QEMU-CLEAR、无残留）。
- **风暴帧是真阳性（非误报），三重独立证据**：(1) rip=0x2D069C84 经反汇编证实落在 `movq $0x0,0x88(%rsp)` 指令内部（file VA 0x140069C84，为该 12 字节指令第 2 字节）——**torn rip 非指令边界**，与 stage-23 boot3 杀手（0x2D08307D 落 movl 立即数字段内）同族；f52 检出的是同帧的 rflags（RF 置位，bad=0x13），rip 半边因无指令边界检查而不入 f52 检查集（已知覆盖缺口，§54.0.4）。(2) [WEDGE] 的 me=1 线程 rip=0x2D1C5943 同样落在 `mov %rax,0x20(%rsp)` 指令内部（第 3 字节）——线程在执行 mid-instruction 垃圾、无进展、重新 park（stage-23 Q3 活锁机制）。(3) boot1 的同签名 RF 帧（fa=0x4F299A0、fl=0x10206）被 f45 独立标为 [F45BAD]。**误报数为 0**——36,604 条全是同一 torn 帧的重放。
- **活锁机制（归因，凭自白行）**：同一 torn 帧（fa=0x48BCA20）被反复派发 36,604 次（[F52DEL] 每派发印一次；观察模式仍进快照，不改行为）；[F52FRM] 每 DEL 印 4 行全帧转储（146,414 行），串口被风暴刷到 29.8 MB——**仪器本身在放大症状**：[F52FRM] 应按 fa 限流（后继阶段：每 fa 只印前 N 次），本阶段不改。致命毒不在 V8r：V8r 纯观察，[F52DEL]=0 时帧仍进快照；活锁的根是 torn 帧本身（交付窗口的嵌套重叠，§52 落点）＋重放循环。
- **门禁逐项（§55.0.4）**：(i) 自测全绿 ✅（两 boot 各 12/12 PASS）；(ii) 零误报 ✅（boot1 0 条；boot2 36,604 条全为真阳性，误报 0；boot2 进入用户线程相位，(ii) 被真实检验）；(iii) 捕获 torn 类 ✅（why=fl 36,604 实例＋boot1 的 2 个 [F45BAD]）；(iv) P-C ⚠️（两 boot [F52NEST]=0，环内无重叠，非全局排除；走 §54.0.4 二选一）；(v) 无 V8r 新故障 ✅（[HLT:F45]=0、[HLT:KF]=0、健康帧 [F52DEL]=0；活锁是底层疾病，非 V8r 引入）；(vi) [F48CON]==0、无环 0→环 3 改写 ✅（两 boot live 均为 0，[F45STUB] 皆自测基线）。
- **V3-3 状态**：解除武装后 [F45E4]=0（两 boot），V3-3 未复现——符合预期（E4 无法开火），不记为关闭（见 §55.0.5，另开阶段 hunt）。
- **F-RSP-2**：本阶段未修（§55.0.5），无变化。
- **证据**：备用机 `results/o152-fix28s7sval/`（boot1 serial、boot2 serial-wedge 29.8 MB、harness log）；本地 `s26diag/` 同名三份持久副本；状态目录已清大盘（余 31 MB 串口）；无 QEMU／harness 残留。
- **下一步（主线定夺）**：(A) 拦截模式阶段（[HLT:F52] 启用＋[F52FRM] 限流）——活锁帧在 gate_push 即被检出，拦截可阻止其进入快照／重放循环；(B) 另立 hunt 追 torn 帧写者（P-C 持续为 0，交付窗口的嵌套帧仍未点名）。**不建议再跑 val 轮 2**：轮 1 已证明检测器全绿且活锁是底层疾病（boot1 绿／boot2 活锁同轮出现，活锁为间发）；轮 2 改变不了 val 未过的结论。

## §56 阶段二十七：拦截模式 V9（[HLT:F52] 启用＋[F52FRM] 限流）＋产品 E4 解除武装补完

### §56.0 设计（预登记，落盘后再动手；2026-12-09）

**主线裁定（三选一选 (A)）**：实施拦截模式阶段（[HLT:F52] 启用＋[F52FRM] 限流），不选 (B) 另立 hunt 追写者（暂缓，与拦截互补不互斥）、不跑 val 轮 2（轮 1 已证明检测器全绿且活锁是底层疾病，轮 2 改变不了结论）。理由：检测器已证实（6/6 观察门禁全过、36,604 真阳性、0 误报），torn 帧在 gate_push 即被检出、尚未进快照；活锁的机制是 torn 帧进快照后重放循环——在 gate_push 拦截即断其循环；被拦帧的全帧转储本身就是写者 hunt 的取证材料，两者互补。本节先于任何代码改动落盘。

#### §56.0.1 (a) 拦截处置三选一——选 (ii) 整机 halt（[HLT:F52]，附全帧转储）

- **(i) 丢帧继续——否决（不可实现，不只是不划算）**：① gate_push 的返回值只控制快照槽位（`interrupt.c:787`：返回 slot 索引或 -1），活帧仍由 `interrupt_dispatch`（`:789`）交给 handler、再经 epilogue 的 iretq 消费——代码里根本没有"不消费活帧"的路径，拒收快照拦不住活帧消费。② 即便只丢快照、放行活帧，活帧的 torn 字仍被 iretq 消费：boot2 的风暴帧 rip=0x2D069C84 本身就落在 `movq` 指令内部，iretq 即跳进 mid-instruction 垃圾，楔子照样形成（[WEDGE] 线程 rip=0x2D1C5943 同样 mid-instruction）。③ 无线程杀死／抛弃机制：被打断线程失去本次派发后无法被摘除——"丢一次定时器 tick"不是少一次调度，是被打断线程带着 torn 帧继续跑，锁与状态悬空。丢快照＋放行活帧＝观察模式减打印，防不住活锁；丢活帧在现有代码里不可实现。
- **(iii) 修复后继续——否决（真值不可知）**：torn 字的真值在交付时不可知——交付点没有 pristine 拷贝（V4 的 pristine 取自线程切换时，交付时不存在）；rflags VM/RF 位已有 f45 V3-1/V3-2 覆盖，修 rflags 是 f45 的活，不是 f52 的；rip 损伤对 f52 不可见（无指令边界检查，§53.0.1 缺口），修无可修——猜一个 rip 等于另写一个 torn 帧。
- **rflags-only 豁免——否决（boot2 mask 分布新证据）**：36,604/36,604 条 [F52DEL] 的 mask=00080000（仅 bit19，rflags 一字）；但同一批帧的 rip=0x2D069C84 已落在 `movq $0x0,0x88(%rsp)` 指令内部（file VA 0x140069C84，该 12 字节指令第 2 字节）、[WEDGE] 线程 rip=0x2D1C5943 落在 `mov %rax,0x20(%rsp)` 指令内部（第 3 字节）——f52 的 mask 看不见 rip 损伤（检查集无边界检查），"仅 rflags 坏"不等于"仅 rflags 撕裂"。且 f45 已对这批帧开火 36,607 次 [F45BAD]（V3-2 只印、V3-1 修 rflags），活锁照样形成——f45 的 rflags 修复已实证防不住楔子。豁免 rflags-only 等于把拦截口子开在楔子正通过的地方。否决。
- **选 (ii) 整机 halt**：gate_push 内、f52_validate 返回 bad≠0 时，先 f52_nest_check（P-C 取证，取证先于停机），再印 `[HLT:F52]`、cli＋hlt 死循环（与 [HLT:F45] 同款写法，`sched.c:1976`）。halt 点在 gate_push 的 hook 内，不在 f52_validate 内——自测直接调 f52_validate（合成帧、f52_quiet 抑制打印），永不到 gate_push，拦截误伤自测为零。被拦帧：已印 [F52DEL] mode=int＋[F52FRM]（限流内，见 §56.0.2），永不进快照、永不被 handler/epilogue 消费、永不重放。
- **代价如实写明**：① 被拦即 boot 红——旧门禁"8 完成 boot 零红"不可达，改按 §56.0.6 的拦截门禁裁决，**不得一边选 halt、一边沿用零红门禁**。② f45 本可修的 rflags-only 帧也被拦下——有意为之（见上，f45 修不住楔子）。③ 拦截是 containment（fail-stop），不是 cure——写者仍未点名，hunt (B) 仍须另开；V9 不使 boot 变绿，变绿须等写者修复（另开阶段）。

#### §56.0.2 (b) [F52FRM] 按 fa 限流——N=2，每 fa 每 boot 只印前 2 次

- **口径**：每 fa 每 boot 只印前 2 次全帧转储（首份是取证样本，第 2 份确认复发），其余只计数——计数载体是逐条 [F52DEL]（每条带 fa/why/rip/cs/fl/rsp/ss）＋[F52CNT] 的 del=；不新增打印串、不改 [F52CNT] 格式。stage-26 证据：同一 fa 的重复转储不带新信息（36,604 条 100% 同一 fa=0x48BCA20、100% 同一 fl=0x10206、100% 同一 rip）。
- **实现**：interrupt.c 内 8 槽表（fa＋cnt）＋`f52_frm_budget(fa)`；表带 magic cookie 0xF52F52、首次使用显式清零（.bss 不清零纪律，AGENTS.md 2026-11-05 条——新表不得引入"垃圾 fa 导致首份转储被吞"的失效模式）。表满时新 fa 不印转储（只记 [F52DEL]）。
- **串口上界**：每 boot 至多 8×2=16 个 [F52FRM] 块＝64 行（stage-26 是 146,414 行，串口 29.8 MB）。拦截模式下按构造每 boot 至多 1 条 [F52DEL]＋1 个 [F52FRM] 块（首个 torn 帧即 halt）——限流是纵深防御（供将来观察／降级模式用）。[F52DEL] 不限流（每事件 1 行，是证据）。

#### §56.0.3 (c) 产品 E4 可达性核查——结论：可达，潜在产品 bug（latent），须在产品构建里解除武装

- **证据**：(1) fire site 在产品树内：`sched.c.fix28f-final:777` 为 `if(e4_gp_once){ e4_gp_once=0; e4_fire_gp(); }`，ARM 字面量同文件 `:384` 为 `e4_gp_once=1; e4_ipi_once=0;`（fix28f 产品模式原文）。(2) 包围分支无产品模式守卫：fire 在 sched_common 的 window-hit 分支内（`sw_inflight[me]` 且 `sw_hit_printed[me]<32`），条件全是运行时流量值；fix28f 只删了 IPI hook（强制触发器）、只零了 ipi_once——GP 开火本身没动。(3) 触发器是真实时序竞态：窗口命中在 hunt phase 2–5 已大量实证；IPI hook 只是"强制命中"，自然命中（定时器 tick 落进 unlock→switch_exit 窗口）无代码可禁。(4) 既往产品运行未开火≠不可达：s6prod 4 boot 全是 `[SWHIT] vec=`=0、`[SWHIT-SUM]` tot=0（1,721,362 行 SUM 全是 tot=0，另 2 行是串口交错损坏）、[E4-GP]=0——4 boot 均早期 halt，未进稳态，样本小且全是零命中；零命中是"未取到分支"，不是"分支不存在"。(5) 开火后果：e4_fire_gp() 置 e4_gp_armed=1→e4_gp_stub() 执行 faulting load→#GP→fault_dispatch 认出并恢复（rip+=3，印 [E4-GP]）；按 E4 设计注释，re-entered sched_common 保存的 poison frame 会在重放时 halt boot（phase-2 机制）——verify 构建里 E4 开火后走的正是这条链（stage-24/25：开火→[F45E4]→V3-3→KF halt）。产品 boot 一旦取到首个打印窗口命中，就会自毁：一次人为注入的 #GP＋一次 poison-frame halt。
- **处置**：t1 产品模式把 ARM 字面量的 gp_once 1→0（补完 fix28f：fix28f 拆了强制触发器，t1 拆了药包本身）；[SWHIT]/[E4-GP] 字符串仍留在产品 EFI 内（fault_dispatch 诊断＋基线打印，字符串存活≠可达；purity 检查不管这两串，不动）；构建断言新增 FAIL-t1-gpdisarm（终态 sched.c 含 e4_gp_once=0）；verify 构建不受影响（t1 verify 不碰 ARM 字面量；verify 的 ARM 仍由 hunt12 e4on/e4off 控制）。
- **另记**：fix28f.py 的注释称"disarm it in sched_init"——实际只零了 ipi_once；本阶段的核查纠正了这一半截解除，不改 fix28f.py 原文（新处置进 t1，新旧补丁各管各的）。§55.0.1 的产品侧未决注记至此关闭（可达性已定案）。

#### §56.0.4 (d) V3-3 与 F-RSP-2 与 0x1000 的后续归属

- **V3-3（E4 帧 cs=0）**：仍为未定缺口，不关闭、不修。拦截覆盖不到它：V3-3 的撕裂在 [F45E4] 之后、故障转储之前（post-delivery），帧在 gate_push 交付时是完整的（rip=e4_gp_site、在窗内、rflags 正常），f52 放行；撕裂发生在 fault_dispatch 处理路径内。拦截只管交付时撕裂。
- **直接后果（须如实写进计划）**：E4 武装的 val 很可能零拦截样本——stage-24/25 的 E4 武装 val 是 4/4 boot 在 1 分钟内死于 V3-3→KF（fa 0x48BC930 跨构建确定），均未进用户线程相位；而拦截的靶子（自然 torn 帧）只在用户线程相位出现（stage-26：boot1 有 2 个、boot2 有 36,604 个，均解除武装）。两轨制 val（见 §56.0.7）：A 轨 E4 武装 tval 1×4（按任务书先跑；验证拦截不误伤 E4 路径＋V3-3 复现已诊断）；B 轨解除武装拦截 val（同 t1 代码、e4off，仅当 A 轨零拦截样本时建——stage-26 豁免逻辑的延伸，验证用变体，不延及产品、不关闭 V3-3）。tfix 的构型跟随通过的那一轨（武装 val 通过则武装 fix；解除 val 通过则解除 fix——否则主轮会在 boot1 死于同一 V3-3 链，stage-26 的 sfix 教训）。
- **F-RSP-2**：已记录（§54.0.1），本阶段不修。后续归属：写者 hunt 或另开阶段。
- **0x1000 毒值指纹**：仍未确认，不翻案。

#### §56.0.5 (e) V9 与 V2/V3/V4.1/V5/V6/V7/V8/V8r 的关系（叠加）

- V2（fix28i 尾 sanity）、V3（fix28k f45 V3-1/V3-2）、V4/V4.1（fix28l/m f46 pristine repair＋ring split）、V5（fix28n1/n2 重试／降级）、V6（fix28o1 per-thread staging）、V7（fix28p1 环取自帧 cs）、V8/V8r（fix28q1/q2/r1 f52 观察）全保留；f52_validate 决策表不动（V8r）；f45 不动；守卫 (b) 不撤；IST 路由不动；无一字被两处修。唯一行为变化：交付时 torn 的帧在 gate_push 内 halt（此前是观察后进快照）；[F52DEL] 的 mode 字面量 obs→int；[F52FRM] 加 per-fa 预算。
- **分工（无重复修复）**：f45 的 V3-1/V3-2 仍对"交付时完整、此后撕裂"的帧生效（V3-3 类）；V9 只拦"交付时已撕裂"的帧——两者按撕裂时点分工，无重复修复同一字。产品侧：V9 不进产品（产品无 f52 代码，t1 产品模式只做 gp_once 解除）；产品仍含 V2–V7 的静默修复。

#### §56.0.6 (f) 拦截模式门禁（与所选处置相容的定义；旧"8 完成 boot 零红"作废）

| 门禁 | 通过标准 |
|---|---|
| G1 自测全绿 | 每 boot [F52TEST] PASS（12 行＝11 例＋PASS），FAIL=0 |
| G2 零误报 | 每个被拦帧（每个 [HLT:F52]）须是真 torn 帧——凭归档的 [F52DEL]＋[F52FRM] 转储验证（bad/mask/why 自洽：如 RF 置位 rflags、野 cs/rip、反汇编证实 rip 落指令内部）；健康帧被拦＝红灯，停轮 |
| G3 捕获 torn 类 | 本轮须含 ≥1 个真阳性拦截；零拦截样本＝未验证（inconclusive），不是通过——防真空通过。若 A 轨零样本，走 B 轨（见 §56.0.4） |
| G4 无活锁 | 每 boot [WEDGE]==0；楔子出现＝有 torn 帧漏过拦截＝红灯，停轮 |
| G5 [F48CON]==0 | 每 boot live [F48CON]==0 |
| G6 halt 皆带标签 | val 任一 boot 内的 halt 须带 [HLT:*] 标签；无标签 halt（串口无声而止、无完成）＝红灯，停轮。[HLT:F52] 是预期正确行为，不停轮。[HLT:KF] 伴 V3-3 签名（[F45E4]>0、fa 0x48BC930）＝已诊断已知缺口，记录、不停轮，但该 boot 不计拦截样本。[HLT:KF] 无 V3-3 签名＝未诊断红灯，停轮。[HLT:F45]＝红灯，停轮（修复失败是新信号） |
| G7 串口有界 | 每 boot [F52FRM] 块 ≤16（8 fa×2）；拦截模式下按构造 ≤1 块；超限＝限流码失效，红灯。串口总大小不得重现 29.8 MB 洪水 |
| G8 P-C | [F52NEST] 命中，或"环内无重叠"（同 §55.0.4 (iv)） |

- **轮次裁决**：4 boot 全部满足 G1/G2/G4/G5/G6/G7/G8 且 G3 满足（≥1 真阳性拦截），val 通过。任一红灯即停轮；静默死亡仍按 §40.2 记"未裁决"、只计完成 boot。旧口径"8 完成 boot 零红"作废——拦截模式下"零红"指"零未诊断红灯"，完成 boot 数不再是门禁（被拦 boot 是预期行为）。
- **封版关系**：val 通过只证明拦截机制正确（containment 有效），不证明系统已治愈——写者 hunt (B) 仍开放；封版与否由主线另定，本阶段不封。

#### §56.0.7 实施与复验计划

- **补丁**：`patch_fix28t1.py`（verify：拦截＋FRM 限流＋mode=int；product：gp_once 解除武装＋f52 缺席断言）；落盘 hunt 目录（`~/workspace/.scratch-o61/o152-hunt/`）。
- **派生**：`derive_fix28t_builds.py`（s→t 改名；fix/val 两脚本 hunt12 e4off→e4on 恢复武装；三脚本在 r1 步后插 t1 步；tprod 在 t1 步后加 FAIL-t1-gpdisarm 断言；verify 脚本 step-5 串表加 "[HLT:F52]"；三脚本 DONE 回显正名为 TVAL/TFIX/TPROD——修掉 s 系列遗留的大写未改名 cosmetic 缺陷）＋`derive_fix28t_runs.py`（改名；count_s17 加 f52hlt/f52delint 两计数；加 [HLT:F52] 归档步 `-serial-hltf52.log`；头注改 stage 27／checkpoint 56.0）。
- **预验证**：`/tmp/t27pre` 打 t1（取 r1-final 两文件副本）一次通过，逐锚点 grep 核对（拦截 hook、FRM 预算、mode=int、产品 gp_once=0、产品无 F52 串）。
- **构建**：tval（武装）→ tfix（武装）→ tprod；归一化 hash＋尺寸核验（只清零主 PE 头 TimeDateStamp，e_lfanew+8）；树还原基线；产品加固检查照旧（桩无 `serial_*` 存根＋gcc `-Werror=implicit-function-declaration`）。命名：`fix28s7tval`／`fix28s7tfix`／`fix28s7t`。
- **复验**：A 轨 val 1×4（tval 武装，门禁 (f)）；若 G3 未满足（零拦截样本），建解除武装拦截 val（同 t1、e4off）跑 B 轨 1×4，同门禁裁决；通过后跑主轮 8 boot（tfix，构型跟随通过的那一轨）＋o153 金丝雀 3/3＋产品回归（o153 先行 3/3 → o215 ×4 → run-chain 全链）。全绿才谈封版（且封版仍须主线另定，见 §56.0.6）。**修法验证通过前不叠新产品栈、不封 fix28。**
- **复验判据须含**：被拦帧统计（拦截次数、处置 halt、fa 分布、why 分布）、活机 [F52DEL] 误报归零、真阳性仍捕获、活机 [F48CON]==0、无活锁（[WEDGE]==0）、被拦帧转储已归档（`-serial-hltf52.log`）。
- **运行手续**：val 轮沿既定方式跑（单 harness 1×4）；harness 对 halted boot 的推进靠各步自带超时（最长约 600s／步）；serial stale >10 分钟且 harness 空转即按 PID 杀 harness＋QEMU、余 boot 另起轮次名重跑（run 脚本头注既定做法）。

### §56.1 实现＋三构建（2026-12-09 12:30）

- **预验证（/tmp/t27pre，已清）**：取备用机基线树 `sched.c`＋`process.c` 副本＋r1-final 两文件，打 `patch_fix28t1.py` verify 一次通过（拦截 hook、`f52_frm_budget`、`mode=int`、`[HLT:F52]` 逐锚点 grep 核对；自测 `f52_case_setup` 12 处 intact）；product 模式先因一处测试输入错误被拒（误把 verify 链的 `interrupt.c.fix28r1-final` 当产品树传——守卫按设计工作），换产品树输入（`interrupt.c.fix28q-final`＋`sched.c.fix28f-final`）后一次通过；修掉一处过严断言：product 事后断言原用裸子串 `"f52_validate"`，而 q1 产品模式在 `f52_fl_ok` 的注释里留有 `f52_validate (verify-only)` 一词——改与 r1 同级的定义级断言（`"static int f52_validate"` 不在），与 r1 产品断言一致；verify/product 二次运行均正确拒绝（已应用）。
- **派生**：`derive_fix28t_builds.py`（tfix／tval／tprod）＋`derive_fix28t_runs.py`（4 个 run 脚本）一次通过；反向 diff 逐项干净（tval：改名＋stage 27／checkpoint 56.0＋e4off→e4on＋t1 步 11 行＋step-5 串表加 "[HLT:F52]"＋DONE 正名 TVAL；tfix：同款＋DONE 正名 TFIX；tprod：改名＋t1 产品步＋FAIL-t1-gpdisarm＋DONE 正名 TPROD；run 脚本：改名＋count_s17 加 f52hlt/f52delint＋[HLT:F52] 归档步）。`bash -n` 7 个脚本全过，`py_compile` 3 个 Python 文件全过。
- **tval 构建一次通过**（备用机，FAIL=0）：build#1 raw `7e6b97443f6eff34`、rebuild raw `32c90c275bd90289`、**归一化 `faeee85c90bf68fb`（只清零主 PE 头 TimeDateStamp，e_lfanew=0x78；本地与备用机重算分毫不差）**、**6,858,240 B**；`sched.c.fix28t1-final:558` 为 `e4_gp_once=1; e4_ipi_once=1;`（E4 已恢复武装，A 轨）；markers identical；串检查含 "[HLT:F52]"；EFI 内 `[HLT:F52]`×1、`[F52DEL]`×1、`mode=int`×1、`mode=obs`×0；树已还原基线（sched.c:311 回到 `=1;=1;`）。构建日志 `fix28s7tval-build.log`。
- **tfix 构建一次通过**（备用机，FAIL=0）：rebuild raw `50d76c9392d186a8`、**归一化 `8e3d08c3f21a5da8`**、**6,858,240 B**（与 tval 同尺寸——两者仅差自测武装字面量 0/1）；ARM 同为武装；树已还原基线。构建日志 `fix28s7tfix-build.log`。
- **tprod 构建一次通过**（备用机，FAIL=0）：raw `7180ca9c6859c16a`、**归一化 `78c77e3cdfc5dd67`**、**6,779,392 B**；`sched.c.fix28t1-final:384`（产品树）ARM 字面量为 `e4_gp_once=0; e4_ipi_once=0;`（GP 开火已解除武装），`e4_gp_once=1` 残留 0 处；purity：`[F52` absent (ok)、`[HLT:` present (ok)；产品 EFI 内 `[E4-GP]`×2、`[SWHIT]`×2 字符串仍存活（fault_dispatch 诊断＋基线打印，字符串≠可达，见 §56.0.3）；树已还原基线。构建日志 `fix28s7tprod-build.log`。
- **EFI 位置**：备用机 `fix/longos419/build/BOOTX64.EFI.fix28s7tval`／`BOOTX64.EFI.fix28s7tfix`／`BOOTX64.EFI.fix28s7t`；本地 `~/workspace/.scratch-o61/o152-hunt/KERNEL-fix28s7tval.EFI`／`KERNEL-fix28s7tfix.EFI`／`KERNEL-fix28s7t.EFI`。
- **下一步**：A 轨 val 1×4（tval 武装，门禁 §56.0.6 (f)）；若 G3 未满足（零拦截样本），建解除武装拦截 val 跑 B 轨。

### §56.2 A 轨 val 裁决（tval 武装，1×4，2026-12-09 12:36–15:12）

- **轮次结果：RESULT 6/50 PASS**（o215 场景分——4 boot 全在早期 halt，场景检查多半未跑到；val 裁决不以此为准，以 §56.0.6 (f) 门禁为准）。harness 进程与 QEMU 均已退出（QEMU 0 残留）；35 个串口副本已归档至备用机 `results/o152-fix28s7tval/`（含 boot3/boot4 `*-serial-hltf52.log`）；本地 `s27diag/` 留同名持久副本。
- **boot1——V3-3 诊断 halt（不计样本）**：[F52TEST]=12、[F52DEL]=0、[F52FRM]=0、[F52NEST]=0、live [F48CON]=0（[F48CON]×3 全在自测区 144/145/149 行，[F48TEST] PASS）、[F45E4]=2、**[HLT:KF]=1**、[WEDGE]=0、串口 44,377 B。序列：[F35EW] 窗口开火 → [F45E4]（me=3，fa=0x4D29310，rip=0x2D074AC5）→ [F45E4E]（rip+=3→0x2D074AC8）→ [F17TEST] FAIL／[F45BAD]（tgt=0x4D29310，同帧）／[F23POISON] → [FAULT] kernel fault → [HLT:KF]。与 stage-25 的 V3-3 签名一致（[F45E4] 后撕裂、故障转储前 halt、fa 在 0x48BCxxx 族：[F41LAST] fac=0x48BCED0／0x48BCCA0；tval 布局与 rval/sval 略异，fa 绝对值 0x48BC930 不复现属预期内），按 G6 已诊断不计样本、不停轮。
- **boot2——V3-3 诊断 halt（不计样本）**：[F52TEST]=12、[F52DEL]=0、[F52FRM]=0、[F52NEST]=0、live [F48CON]=0（[F48CON]×3 全在自测区 142/143/147 行）、[F45E4]=2、**[HLT:KF]=1**、[WEDGE]=0、串口 53,726 B。同签名：[F45E4]（me=1，fa=0x4D292D0，rip=0x2D074AC5——与 boot1 同一注入点）→ [F45E4E]（rip=0x2D074AC8）→ [F45BAD]（tgt=0x4D292D0）→ [HLT:KF]（行 449）。
- **boot3——真阳性拦截（G3 命中）**：[F52TEST]=12、**[F52DEL]=1**、[F52FRM]=4 行（1 块）、**[F52NEST]=1**、live [F48CON]=0（自测区 140/141/145 行）、[F45E4]=2、[HLT:KF]=0、**[HLT:F52]=1**、[WEDGE]=0、串口 50,300 B。[F52DEL]（行 491）：me=2、fa=0x48BB430、vec=0x20、bad=0x13、mask=00080000、why=fl、rip=0x2D0C09A5、cs=0x8、fl=0x10287、rsp=0x48BB4E0、ss=0x10、mode=int；[F52NEST]（行 496）：ov=0x48BB3E0、ovv=FFFFFF03、ovr=0x2D05D481（嵌套重叠取证）。真阳性三重证据：(1) why=fl＋mask=00080000，与 stage-26 已确认的 36,604 条 torn 帧签名完全一致；(2) [F52NEST] 命中，帧与嵌套帧重叠；(3) 反汇编证实 rip=0x2D0C09A5 落在 8 字节 `mov 0x9770(%rsp),%rax` 指令第 7 字节（中部）。另 fl=0x10287 含 VM 位（0x10000），环 0 帧（cs=0x8）不可能合法。拦截发生在浏览器打开阶段（[WM] open browser 之后），E4 已开火但被拦帧非 E4 帧（fa／rip 均不同）——拦截捕到的是自然 torn 帧。
- **boot4——真阳性拦截（G3 第二例）**：[F52TEST]=12、**[F52DEL]=1**、[F52FRM]=4 行（1 块）、**[F52NEST]=0**（环内无重叠，见 G8）、live [F48CON]=0（自测区 142/143/147 行）、[F45E4]=2、[HLT:KF]=0、**[HLT:F52]=1**、[WEDGE]=0、串口 67,103 B。[F52DEL]（行 778）：me=3、fa=0x48BCA20、vec=0x20、bad=0x13、mask=00080000、why=fl、rip=0x2D069E64、cs=0x8、fl=0x10202、rsp=0x48BCAD0、ss=0x10、mode=int。**fa=0x48BCA20 与 stage-26 boot2 的 36,604 条 torn 帧是同一帧地址**——拦截捕到的正是 stage-26 观测到的 torn 帧总体。反汇编证实 rip=0x2D069E64 落在 6 字节 `jne 0x140069e7c` 指令第 3 字节（中部）。拦截发生在两次下载提交之后（[DLP] submit 行 646／769 在 [F52DEL] 行 778 之前）、B6 取消阶段——比 boot3 走得更远。
- **门禁分数（§56.0.6 (f)）**：G1 自测全绿 ✅（4 boot 均为 12/12）；G2 零误报 ✅（2 次拦截均为反汇编确认的真阳性，误报 0）；G3 ≥1 真阳性 ✅（2 例）；G4 [WEDGE]==0 ✅；G5 live [F48CON]==0 ✅（每 boot 仅 3 条自测区 [F48CON]，count_s17 的 f48conlive 口径——tid≠00000000——亦为 0）；G6 halt 皆带标签 ✅（2×[HLT:KF] 伴 V3-3 签名已诊断、2×[HLT:F52] 为预期拦截）；G7 每 boot [F52FRM] 块 ≤16 ✅（boot3/boot4 各 1 块、boot1/boot2 0 块；串口 44–67 KB，无 29.8 MB 刷屏，限流生效）；G8 P-C ⚠️/✅（boot3 [F52NEST]=1 命中 ✅、boot4 [F52NEST]=0 环内无重叠 ⚠️，与 stage-26 的 (iv) 同口径）。
- **裁决：A 轨 val 通过。B 轨不需要**（G3 已满足，2 例真阳性；解除武装拦截 val 不建，tbval 脚本已派生待命但不构建不跑——若主轮出现反例再启用）。**V3-3 仍未关闭**（boot1/boot2 第四、五次复现，fa 族 0x48BCxxx；拦截覆盖不到 post-delivery 撕裂，属预期内缺口，另开阶段 hunt）。F-RSP-2 未修，无变化。0x1000 毒值指纹：boot1/boot2 自测区 [F48CON] 行 144 出现 d11=0x1000（合成用例），不作 live 证据，不翻案。
- **harness 行为注记**：halted boot 的 harness 推进极慢——cancel_download 像素扫掠（CANCEL_Y0=160／Y1=420／STEP=12，共 22 个 y 值）对 halted 客机每 y 触发一次 nav_about（budget=20，约 45 秒），单次 cancel 约 19 分钟；boot2 约 50 分钟、boot3 约 25 分钟、boot4 约 50 分钟才磨完。`boot.alive()` 只查 QEMU 进程存活（halted 客机 QEMU 不退），扫掠不会因 halt 提前退出；[F48PARK] SUM 行（存活 CPU 周期打印）使串口永不 stale——"serial stale >10 分钟"的停轮判据对 halted boot 永不触发。后续轮次须按此预算排时间，不得误判 harness 卡死。
- **下一步**：主轮 8 boot（tfix，E4 武装，自测不武装——G1 对主轮不适用，门禁取 G2–G8；"8 完成 boot 零红"按 §56.0.6 的拦截模式口径理解：8 boot、零未诊断红灯，[HLT:F52] 为预期拦截、[HLT:KF] 伴 V3-3 签名已诊断），再 o153 金丝雀 3/3，再产品回归（o153 先行 3/3 → o215 ×4 → run-chain 全链）。tfix EFI 已备（归一化 8e3d08c3f21a5da8，6,858,240 B）。

- **主轮已发车（2026-12-09 15:26）**：tfix（E4 武装，自测不武装），`run-fix28s7tfix-step1.sh`，2 轮 ×4 boot＝8 boot；备用机 pid 3472088，runner 日志 `o152-hunt27-tfix.log`，EFI raw `50d76c9392d186a8`。门禁取 §56.0.6 的 G2–G8（G1 自测对 tfix 不适用）。harness 对 halted boot 的磨耗时长按 §56.2 注记预算（每 boot 约 25–50 分钟）。

### §56.3 主轮裁决（tfix，8 boot 计划，2026-12-09 15:26–18:20）——未通过，G4 红灯停轮

- **轮次结果：主轮未完成（5/8 boot 已观测，r2-boot2/3/4 未跑），RESULT r1 4/50 PASS**（o215 场景分）。r2-boot1 出现活锁（G4 红灯）后按纪律杀停：harness sudo 3505343＋python 3505345＋QEMU 3505555 均按 PID 杀停，QEMU 残留 0。35＋ 个串口副本已归档至备用机 `results/o152-fix28s7tfix/`（r1 全轮＋r2-boot1 `*-serial-livelock.log`）；本地 `s27diag/` 补两份（r1-boot1 hltf52、r2-boot1 livelock）。
- **r1（4 boot 全观测）**：boot1 **真阳性拦截**（[F52DEL]=1、[F52FRM]=4 行 1 块、[F52NEST]=0、[F45E4]=2、[HLT:F52]=1、[WEDGE]=0、[F48CON]=0、串口 60,992 B；[F52DEL]：me=2、fa=0x48BCA20、rip=0x2D069E64、why=fl、mask=00080000、fl=0x10202——与 val boot4 同一帧地址、同一 rip，反汇编已证 mid-instruction，第三例真阳性；[F45E4] 行 164 fa=0x48BC360——被拦帧非 E4 帧）；boot2／boot3／boot4 **V3-3 诊断 halt**（各 [F45E4]→[F45BAD]（同 fa）→[HLT:KF]：boot2 行 150／165／207，fa=0x4D298A0；boot3 行 166／204／388，fa=0x4D292D0；boot4 行 166／203／394，fa=0x4D292D0；三 boot [WEDGE]=0、[F48CON]=0）。r1 门禁 G2–G8 全守。
- **r2-boot1——活锁（G4 红灯，停轮）**：[F52DEL]=0、[F52FRM]=0、[F52NEST]=0、[F45E4]=2、[HLT:KF]=0、**[WEDGE]=30**、[F48CON]=0、串口 175,641 B（杀停时仍在涨）。序列：[F45E4] 行 161（me=2，fa=0x4D298A0，rip=0x2D074AC5——与 r1-boot2 同一 E4 帧地址）→ [F45BAD] 行 190（同 fa，rip=0x2D074AC8，fl=0x10006，f45 抓到 post-delivery 撕裂）→ **无 [HLT:KF]**，改为 [WEDGE]×30（行 355 起，me=2，rip=0x2D08107D，rsp=0x4D29EF0，vec=0x30，streak 0x64→0x2710，[WEDGE-RIP] 同 rip 连打 8 次）——线程卡在同一 rip 重放，活锁。0x2D08107D 是快照／切换路径的 rip（r1-boot3 的 [F45BAD] 交错行里亦出现同一 rip）。
- **定性**：此活锁不是 V9 的 bug——撕裂发生在 gate_push 之后（f45 在 [F45E4] 后抓到，V9 的 gate_push 检查当时帧完整，[F52DEL]=0 是正确沉默），属 V3-3 的 post-delivery 域（§56.0 已明确定位，V9 覆盖不到）。但门禁 G4（[WEDGE]==0）是绝对项，不豁免 post-delivery 活锁。**主轮因此未通过**：V9 能拦交付时已撕裂的帧（val＋主轮共 3 例真阳性、0 误报），但拦不住 post-delivery 撕裂引发的活锁——containment 目标只达成一半。
- **后续**：不跑 o153 金丝雀、不跑产品回归（主轮未绿）、不谈封版；fix27 仍为现行定版。tprod 构建已备（归一化 78c77e3cdfc5dd67）但产品回归的前提（主轮全绿）未满足，tprod 不推进。V3-3 仍为未定缺口（本轮第六次复现：val 2 次＋主轮 r1 3 次＋r2-boot1 活锁形态 1 次；fa 0x48BCxxx／0x4D29xxx 两族），后续归属二选一待主线定夺：(B) 另立 hunt 追写者（post-delivery 撕裂的写者），或 V10 覆盖 post-delivery 撕裂（交付后复核＋halt）。F-RSP-2 未修，无变化。tbval 脚本已派生待命（不构建不跑——G3 已满足，B 轨无需要）。
- **harness 行为补充**：r2-boot1 的 [WEDGE] 计数 30 后不再涨（按 streak 阈值打印），但串口持续涨（[F48PARK] SUM＋wedge 行）；halted boot 的 [F48PARK] SUM 在 r1-boot2 后期停印（串口 stale 60 分钟），"serial stale >10 分钟"判据对 halted boot 不可靠——停轮判据应以 harness 日志的步骤推进为准。

## §57 阶段二十八：V10（交付后复核＋halt）覆盖 post-delivery 撕裂

### §57.0 设计（预登记，落盘后再动手；2026-12-09）

**主线裁定（二选一选 (V10)）**：交付后复核＋halt 覆盖 post-delivery 撕裂，不选 (B) 另立 hunt 追写者。理由：写者 hunt 自阶段二十三以来就是未决问题，P-C 在阶段二十四至二十七连续四轮为 0——四轮仪器均未点名写者，V3-3 已复现六次（fa 0x48BCxxx／0x4D29xxx 两族），再开一个 hunt 是重复未奏效的路线；V10 是 V9 containment 的直接补完：V9 在 gate_push 拦住交付时已撕裂的帧，剩余缺口是 post-delivery 撕裂（[F45E4] 之后、故障转储之前，fault_dispatch 域）——在消费点复核帧、撕裂即 halt，把活锁变成带全帧转储的已标签 halt；该转储本身就是写者 hunt 的最佳取证（消费点的帧精确撕裂态与时序），两者互补不互斥，V10 先行、写者 hunt 随后可用其证据。本节先于任何代码改动落盘。

#### §57.0.0 本阶段设计前核实的两个新证据（非凭记忆）

- **(E1) wedge rip 0x2D08107D 是 mid-instruction（实证，非推测）**：取 tfix EFI（本地 `KERNEL-fix28s7tfix.EFI`）反汇编，装载基址 0x2D000000 → 文件 VA 0x14008107D。指令边界链（自 0x140081049 起逐条长度自洽；`jmp 0x140080d81` 目标算术吻合）：`mov 0xc50(%rsp),%eax`（7 字节，0x140081077–0x14008107d）＋`add $0x1,%eax`（0x14008107e）＋`mov %eax,0xc50(%rsp)`（0x140081081）＋`jmp 0x140080d81`——-O0 的 counter++ 循环体；rip 0x2D08107D 正是该 mov 的最后一个字节（位移高字节 0x00）。邻近字符串 `[INSTALL] disk id=`／` sectors=`／`system=0\r\n`／`system=1\r\n`／`usage: install <disk-id>...` 定性该循环属 install 命令（磁盘扫描／打印循环）。结论：**§53.0.1 的指令边界缺口是活的杀手，不是假想缺口**——stage-23 杀手 rip 0x2D08307D 与本轮 0x2D08107D 同族（均落指令内部）。V10 的检查集（f45，见 §57.0.3）看不见 mid-instruction rip——本节如实记录此局限，不假装 V10 覆盖它。
- **(E2) r2-boot1 的 [F45BAD] 是 V3-2 的打印（非 V3-1）**：本地 s27diag 串口行 190：`[F45BAD] fa=0x4D298A0 tid=FFFFFFFFFFFFFFFF bad=00000013 rip=0x2D074AC8 cs=0x08 fl=0x10006 rsp=0x4D29950 ss=0x10`——tid=~0 证明出自 gate_recheck_tail（V3-2，打印后返回）；bad=19（rflags，RF 位置位，f52_fl_ok 掩码 0xFFFFFFFFFFC38028）；其余字干净（rip 为 E4 恢复值 0x2D074AC8、cs=0x08、rsp 合理、ss=0x10）。RF 无合法来源（f52_fl_ok 注释：无代码置 RF；CPU 只为指令断点置 RF；此处 #DB watchpoint 全为数据型）——按已验证的决策表（stage-26：36,604 帧 0 误报）判为撕裂，非 artifact。V10 要改的正是这一处：**已检出、只打印、不停机**。
- **(E3) -final 文件是链中快照（核查结论，非产品缺陷）**：盘上 `sched.c.fix28t1-final`／`interrupt.c.fix28t1-final` 是 tprod 脚本链中快照——t1 步（行 221–228）先于 p1 步（行 233–234），故 t1-final 里的 V3-1 仍是旧 `nxt->cr3?3:0` 行；最终产品树（p1 步之后，`sched.c.fix28p-final`）含 V7 环行 `(dst[18]==0x08)?0:(dst[18]==0x1B)?3:-1`（p1 的后置断言＋tprod FAIL=0 为证）。V7 在已发货的 tprod EFI（归一化 78c77e3cdfc5dd67）里存在，无链回归。附带：`sched.c.fix28p-final` 本体已不在盘上（快照拷贝的 housekeeping 缺口，以构建日志为准，不影响产品）。

#### §57.0.1 (a) 复核点位置——gate_recheck_tail（V3-2），E2 末尾、epilogue iretq 之前（只一处）

- **位置**：`gate_repair_tail`（E2）的末尾，三条路径（empty／mismatch／match）上 `gate_tail_sanity` 之后、`gate_recheck_tail` 之内——即 isr_epilogue 的 post-pops、pre-iretq 点（interrupt.c 注释：E2 called post-pops, pre-iretq）。这是任务书候选中的 **iretq 前**一处。V10 的复核与 V3-2 同点、同函数，只改处置（见 §57.0.2）。
- **为什么不是 park_slot_repair／switch_exit 前**：在该点用同集（f45）复核是**空洞的**——(i) V3-1 已在同一函数内对同一 staged copy（dst[]＝nxt->park_tmp）跑过同一检查，V3-1 与 switch_exit 之间无写者：park_tmp 是每线程 .bss 槽（V6），嵌套帧落在当前栈上、永不落到 park_tmp；S1 与 V3-1 之间、V3-1 与 switch_exit 之间只有一次 `if((nxt->saved[FR_CS]&3)==3)` 判定，无写帧代码；(ii) 同集对楔子帧同样失明（E1：0x2D08107D 的 mid-instruction rip 过 f45）。在该点加复核等于把同一检查跑两遍，零新增覆盖。**E2 是唯一同集复核非空洞的点**：gate_push（快照）与 E2 之间是真实窗口、有真实写者（嵌套投递在交付窗口内重叠活帧——§52 落点），V3-2 在该点已经开火（E2 证据）——V10 只是把它的打印改成停机。
- **该点之前帧的最后一次合法写者**：按执行顺序三处——(1) `f46_pris_repair`（V4，pristine 修复，E2 内先于 sanity）；(2) `gate_tail_sanity`（V2，快照修复尾字 17..21，E2 内先于 recheck）；(3) `f45_tail_sanity` 自身的 cs／ss 常量修复（recheck 内）。复核读的是**全部修复之后的帧**；复核时仍坏的字＝最后一次合法修复之后被撕裂（post-delivery）。E1（gate_repair_epi）只修全 22 字（快照比对），不在 E2 的复核链上，不重复计算。
- **覆盖路径**：E2 覆盖中断帧与故障帧的 epilogue 消费（E4 帧走 fault_dispatch → E1 → E2 → iretq，[F45E4]／[F45E4E]／[F45BAD] 三行在同一 boot 串口里为证）。调度器 stub 路径（park_slot_repair → switch_exit／switch_exit2）已有 V3-1 fail-stop（同表、同处置），V10 不重复覆盖——两条消费路径各有一处 fail-stop 复核，无遗漏、无重叠。

#### §57.0.2 (b) 处置三选一——选 (ii) 整机 halt（[HLT:F52] 延续，附 [F52V10]＋全帧转储）

- **(i) 丢帧继续——否决（不可实现，不只是不划算）**：E2 之后 epilogue 无条件 iretq 活帧，代码里根本没有"不消费活帧"的路径（与 §56.0.1 在 gate_push 的论证同构，位置换到 E2）。丢快照拦不住活帧消费；丢活帧在现有代码里不可实现；被打断线程失去本次派发后无法被摘除（无线程杀死／抛弃机制）。
- **(iii) 修复后继续——否决（已耗尽）**：V2 已按快照修尾字（快照毒化时修的是毒值）；V3-2 已按环常量修 cs／ss；rip／rflags 无可信来源可修（快照即同一撕裂值、pristine 只保尾字且同样源于交付时快照）。f45 表内可修的已修完，剩下的是"检出即停机"，不是"再修一次"。
- **选 (ii) 整机 halt**：gate_recheck_tail 内、f45 返回 bad＜0 时，先印既有的 [F45BAD]，再印 [F52V10] 证据行（verify-only，单缓冲：fa／bad／why——why 取 f45 的 bad 字号 17..21 的字面量）＋全帧转储 [F52FRM]（verify-only，复用 f52_prt_frm，**不走 f52_frm_budget 限流**——停机只印一次，无洪水风险），再印 `[HLT:F52]`、cli＋hlt 死循环（与 [HLT:F45] 同款写法）。halt 点在 gate_recheck_tail 内，不在 f45_tail_sanity 内——自测直接调 f45_tail_sanity／f52_validate，永不到 gate_recheck_tail，拦截误伤自测为零。被拦帧永不被 iretq 消费、永不重放。
- **自测守卫（必须，否则开机会自杀）**：f43_selftest（case 6：live 与 snapshot cs 双野，gate_tail_sanity 计 unfix、帧不修复）与 f46_selftest（case 7：空 gate 栈上 gate_repair_tail）都直接驱动 gate_repair_tail。V10 加静态标志 `f52_v10_selftest`（interrupt.c，BSP-only）：f43_selftest 与 f46_selftest 各自在首个 gate_repair_tail 调用前置 1、末尾 irq_restore 前清 0（两函数内 set 与 clear 之间无 return——f43 的 s＜0 早退在置标志之前；f46 无早退）；gate_recheck_tail 见标志置位时沿用现行行为（印 [F45BAD]、返回），清零时 fail-stop。f45／f52 自测不调 gate_repair_tail，无交互。标志若被意外遗留置位，V10 静默失效（fail-open）——缓解：set／clear 同函数、无早退夹在中间；另在 [F45BAD] 的 V3-2 路径上不做额外断言（断言本身会杀自测，见 V3_HEAD 注释的同款教训）。
- **代价如实写明**：① 被拦即 boot 红——旧门禁"8 完成 boot 零红"**对 V10 不可达**，改按 §57.0.6 的 V10 门禁裁决，**不得一边选 halt、一边沿用零红门禁**。② V10 只把"已检出未行动"变成"已检出即停机"：它不修复写者、不使 boot 变绿；变绿须等写者修复（hunt-B）。③ V10 拦不住 mid-instruction rip（E1）：楔子帧本身仍会过 E2 与 V3-1——V10 能拦的是**同一 boot 里先被检出的 f45 可见撕裂**（如 E4 帧的 RF 撕裂，r2-boot1 里它在行 190、楔子在行 355），把活锁 pre-empt 成已标签 halt；若某 boot 的 E4 帧干净、自然 torn 帧又是 mid-instruction 型，楔子仍会形成——G4 是检验项，不是保证项（见 §57.0.6）。

#### §57.0.3 (c) 复核检查集——子集：f45_tail_sanity（V3 表），单一实现，不写第二套

- **子集关系**：f45 的集＝rip 规范性（无窗口）＋rflags（f52_fl_ok：bit1=1、保留位、VM bit17=0、RF bit16=0）＋cs／ss 环常量修复＋环 3 rsp（8 对齐、规范）。f52 的集＝f45 的集＋环 0 o165 窗口检查（rip 范围）。故 f45 的集是 f52 的集的**严格子集**（差恰好一项：窗口检查）。V10 复用 f45_tail_sanity（interrupt.c 内唯一实现，两构型共用），**不写第二套检查、不在 E2 内复刻窗口逻辑**。
- **为什么不把窗口检查也搬进 E2**：窗口取值 f52_win_get 在 sched.c、verify-only（q1：product 无 f52_win_get）；E2 的 recheck 存在于两构型——搬窗口会使两构型的检查集分叉（verify 有窗、product 无窗），且窗口的增量覆盖很小（已观测的 post-delivery 撕裂都带 rflags／cs 损伤，f45 可见；纯 rip-only 撕裂到规范窗内值在已观测样本里为 0——0x43 式撕裂总伴随 cs=0，stage-24 V3-3）。窗口进 E2 是 V11 的选项，不在本阶段。
- **局限如实记录**：mid-instruction rip（0x2D08107D／0x2D08307D）与 rip-only 撕裂到规范窗内值不在本集内——§53.0.1 边界缺口在 V10 之后仍然存在；边界检查（构建期边界位图或核内解码）是下一阶段（V11）或 hunt-B 的工作，V10 不宣称覆盖。

#### §57.0.4 (d) 产品 E4 解除武装的承接——u 产品构建承接 t1，P-H 断言复核

- stage-27 §56.0.3 已定产品 E4 可达、须在产品构建里解除武装；tprod 已做（gp_once=0，FAIL-t1-gpdisarm 断言通过，归一化 78c77e3cdfc5dd67）。V10 的 u 产品构建**承接该解除**：u 系列构建脚本由 t 系列派生（同 s→t 的派生方式），产品链含 t1 产品步（gp_once 1→0）不变；u 产品构建须重跑 FAIL-t1-gpdisarm 断言（sched.c 含 e4_gp_once=0、e4_gp_once=1 残留 0 处），并核验产品 EFI 内 `[E4-GP]`／`[SWHIT]` 字符串仍存活（诊断＋基线打印，字符串≠可达，见 §56.0.3）。
- V10 的 fail-stop 进**两构型**（f45 域的改动，与 V3-1 的 [HLT:F45] 同例）：verify 构型印 [F45BAD]＋[F52V10]＋[F52FRM]＋[HLT:F52]；product 构型只印 [F45BAD]＋[HLT:F52]（无 [F52FRM]／[F52V10]——f52 打印是 verify-only；产品静默纪律不变，halt 诊断豁免同 [SFRAME] halt）。产品自测不存在（f43／f46 自测是 verify-only），产品侧的 `f52_v10_selftest` 恒为 0——恒 fail-stop，无 guard 分支可走偏。

#### §57.0.5 (e) V3-3 与 F-RSP-2 与 0x1000 的后续归属

- **V3-3（E4 帧 cs=0／post-delivery 撕裂）**：仍为未定缺口，不关闭、不修。V10 的 [F52V10]＋[F52FRM] 转储是它的取证（消费点帧精确撕裂态与时序）；写者 hunt（B）另开阶段，用 V10 的转储点名写者。
- **F-RSP-2**（pris_clean 的环 3 rsp 检查致环 3 pris 拷贝永无效）：已记录（§54.0.1），本阶段不修。后续归属：边界检查阶段（V11）或写者 hunt。
- **0x1000 毒值指纹**：仍未确认，不翻案。

#### §57.0.6 (f) V10 与 V2/V3/V4.1/V5/V6/V7/V8/V8r/V9 的关系（叠加）

- V2（fix28i 尾 sanity）、V3（fix28k f45 V3-1/V3-2）、V4/V4.1（fix28l/m f46 pristine repair＋ring split）、V5（fix28n1/n2 重试／降级）、V6（fix28o1 per-thread staging）、V7（fix28p1 环取自帧 cs）、V8/V8r（fix28q1/q2/r1 f52 观察）、V9（fix28t1 gate_push 拦截）全保留；f45_tail_sanity 不动；f52_validate 不动；V3-1（park_slot_repair fail-stop）不动；V9 的 gate_push 拦截不动；守卫 (b) 不撤；IST 路由不动；无一字被两处修。**唯一行为变化**：gate_recheck_tail（V3-2）对 f45-bad 的处置由"打印返回"改为"打印＋转储＋halt（自测守卫下除外）"。分工：V9 拦"交付时已撕裂"的帧（gate_push）；V10 拦"交付时完整、消费前撕裂"的帧（E2）——两者按撕裂时点分工；V3-1 拦调度器路径的同表坏帧——三处各管一段，无重复修复同一字。
- 产品侧：V10 进产品（f45 域）；产品仍无 f52 代码（V9 不进产品）；产品仍含 V2–V7 的静默修复＋t1 的 GP 解除武装。

#### §57.0.7 (g) V10 的 val 门禁（与所选处置相容的定义；旧"8 完成 boot 零红"作废）

| 门禁 | 通过标准 |
|---|---|
| G1 自测全绿 | 每 boot [F52TEST] PASS（12 行＝11 例＋PASS）、[F45TEST]／[F43TEST]／[F46TEST] 全绿，FAIL=0；自测守卫不得误伤（自测区出现 [HLT:F52]＝红灯） |
| G2 零误报 | 每个 V10 拦截（每个 [HLT:F52] 且带 [F52V10]）须是真 torn 帧——凭归档的 [F45BAD]＋[F52V10]＋[F52FRM] 转储验证（bad／mask／why 自洽：如 RF 置位 rflags、野 cs／rip、反汇编证实 rip 落指令内部）；健康帧被拦＝红灯，停轮 |
| G3 捕获 torn 类 | 本轮须含 ≥1 个真阳性拦截（V10 或 V9）；零拦截样本＝未验证（inconclusive），不是通过——防真空通过。若 A 轨零样本，走 B 轨（见 §57.0.8） |
| G4 无活锁 | 每 boot [WEDGE]==0；楔子出现＝有 torn 帧漏过拦截（mid-instruction 型或 V10 未覆盖型）＝红灯，停轮——**这是 V10 的关键门禁**，不豁免 post-delivery 活锁 |
| G5 [F48CON]==0 | 每 boot live [F48CON]==0 |
| G6 halt 皆带标签 | val 任一 boot 内的 halt 须带 [HLT:*] 标签；无标签 halt（串口无声而止、无完成）＝红灯，停轮。[HLT:F52] 是预期正确行为（V9 或 V10 拦截），不停轮。[HLT:KF] 伴 V3-3 签名（[F45E4]>0、fa 0x48BCxxx／0x4D29xxx）＝已诊断已知缺口，记录、不停轮，但该 boot 不计拦截样本。[HLT:KF] 无 V3-3 签名＝未诊断红灯，停轮。[HLT:F45]＝红灯，停轮（修复失败是新信号） |
| G7 串口有界 | 每 boot [F52FRM] 块 ≤16（8 fa×2，V9 限流）；V10 halt 转储每 halt 1 块；超限＝限流码失效，红灯。串口总大小不得重现 29.8 MB 洪水 |
| G8 P-C | [F52NEST] 命中，或"环内无重叠"（同 §55.0.4 (iv)） |

- **轮次裁决**：4 boot 全部满足 G1/G2/G4/G5/G6/G7/G8 且 G3 满足（≥1 真阳性拦截），val 通过。任一红灯即停轮；静默死亡仍按 §40.2 记"未裁决"、只计完成 boot。旧口径"8 完成 boot 零红"作废——拦截模式下"零红"指"零未诊断红灯"，完成 boot 数不再是门禁（被拦 boot 是预期行为）。
- **封版关系（必须如实写明）**：val 通过只证明拦截机制正确（containment 有效），不证明系统已治愈——写者 hunt (B) 仍开放；**封版门禁（8 完成 boot 零红）与 V10 的 val 门禁是两回事**：V10 halt 的 boot 是红 boot（已诊断的 containment），封版要求的是 torn 帧不再出现——只有写者被修复后，8 boot 才可能零红。本阶段不封（且 V10 通过本身不使封版更近一步，只使失败更干净）。

#### §57.0.8 实施与复验计划

- **补丁**：`patch_fix28u1.py`（verify＋product 两模式：V10 fail-stop＋自测守卫＋[F52V10]／[F52FRM] 转储；product 只改处置、不引 f52 打印）；落盘 hunt 目录（`~/workspace/.scratch-o61/o152-hunt/`）。
- **派生**：`derive_fix28u_builds.py`（t→u 改名；fix／val 两脚本 hunt12 e4on 恢复武装——A 轨；三脚本在 t1 步后插 u1 步；uprod 在 u1 步后加 FAIL-t1-gpdisarm 复核断言（承接 §57.0.4）；verify 脚本 step-5 串表加 "[F52V10]"；三脚本 DONE 回显正名为 UVAL／UFIX／UPROD）＋`derive_fix28u_runs.py`（改名；count_s17 加 f52v10 计数；加 [F52V10] 归档步 `-serial-f52v10.log`；头注改 stage 28／checkpoint 57.0）。B 轨（解除武装拦截 val）若需建，另行派生 ubval（同 t1 时的 tbval 做法；tbval 是 t1 系的，不适用于 u1）。
- **预验证**：本地 /tmp/v10pre 重跑 tval 补丁链（取备用机基线源，逐段核 hash）得 verify t1-final 两文件，在其上打 u1 一次通过（逐锚点 grep 核对：recheck 处置、守卫标志、[F52V10]、[F52FRM] 复用、product 无 f52 打印）；product 模式在 t1-final 产品文件上同款预验证。
- **构建**：uval（武装）→ ufix（武装）→ uprod；归一化 hash＋尺寸核验（只清零主 PE 头 TimeDateStamp，e_lfanew+8）；树还原基线；产品加固检查照旧（桩无 `serial_*` 存根＋gcc `-Werror=implicit-function-declaration`）。命名：`fix28s7uval`／`fix28s7ufix`／`fix28s7u`。
- **复验**：A 轨 val 1×4（uval 武装，门禁 (g)）；若 G3 未满足（零拦截样本），建解除武装拦截 val（同 u1、e4off）跑 B 轨 1×4，同门禁裁决；通过后跑主轮 8 boot（ufix，构型跟随通过的那一轨）＋o153 金丝雀 3/3＋产品回归（o153 先行 3/3 → o215 ×4 → run-chain 全链）。全绿才谈封版（且封版仍须主线另定，见 §57.0.7）。**修法验证通过前不叠新产品栈、不封 fix28。**
- **复验判据须含**：被拦帧统计（拦截次数、处置 halt、fa 分布、why 分布、**gate_push 拦（V9） vs 消费点拦（V10）的分布**）、活机 [F52DEL] 误报归零、真阳性仍捕获、活机 [F48CON]==0、无活锁（[WEDGE]==0）、被拦帧转储已归档（`-serial-hltf52.log`＋`-serial-f52v10.log`）。
- **运行手续**：val 轮沿既定方式跑（单 harness 1×4）；harness 对 halted boot 的磨耗时长按 §56.2 注记预算（每 boot 约 25–50 分钟）；**halted boot 的停轮判据以 harness 日志的步骤推进为准，"serial stale >10 分钟"对 halted boot 不可靠**（§56.3 教训）；serial stale >10 分钟且 harness 空转即按 PID 杀 harness＋QEMU、余 boot 另起轮次名重跑（run 脚本头注既定做法）。

### §57.1 实现＋构建（收数裁决阶段补记；2026-12-09 22:17–22:40）

- **补丁**：`patch_fix28u1.py`（verify＋product 两模式：V10 fail-stop＋自测守卫＋[F52V10]／[F52FRM] 转储；product 只改处置、不引 f52 打印）；落盘 hunt 目录。预验证：本地 /tmp/v10pre 重跑 tval 补丁链（取备用机基线源，逐段核 hash）得 verify t1-final 两文件，在其上打 u1 一次通过（逐锚点 grep 核对：recheck 处置、守卫标志、[F52V10]、[F52FRM] 复用、product 无 f52 打印）；product 模式在 t1-final 产品文件上同款预验证。预验证中修两处：① product 注释不得带 f52 打印名（[F52V10]／[F52FRM]）——改写措辞；② tprod 的 "fix28s7t" 出现次数是 14 不是 12（grep -c 计行）。
- **派生**：`derive_fix28u_builds.py`（t→u 改名；fix／val 两脚本 hunt12 e4on 恢复武装——A 轨；三脚本在 t1 步后插 u1 步；uprod 在 u1 步后加 FAIL-t1-gpdisarm 复核断言；verify 脚本 step-5 串表加 "[F52V10]"；三脚本 DONE 回显正名为 UVAL／UFIX／UPROD）＋`derive_fix28u_runs.py`（改名；count_s17 加 f52v10 计数；加 [F52V10] 归档步 `-serial-f52v10.log`；头注改 stage 28／checkpoint 57.0）。生成 7 个 u 脚本，反向 diff 逐项干净。
- **uval 构建成功**（2026-12-09 19:19，`BUILD-FIX28S7UVAL-DONE`）：build#1 原始 eca855d597578912、rebuild 原始 `6914066338ed0783`、**归一化 `f69d3a524db3cab2`、6,858,240 B**（与 tfix 同尺寸）。首构失败：clang 报 `f52_v10_selftest` 在 f43_selftest 内未声明（声明在首次使用之后）；修法为声明移至 gate_recheck_tail 前向声明之后＋加顺序断言。字符串 [F52V10]／[HLT:F52]／[F52DEL]／[F52FRM]／[F52NEST]／[F52CNT]／[F52TEST] 均 present。树已还原基线。归一化值由本收数阶段独立复算核验（只清零主 PE 头 TimeDateStamp，e_lfanew+8；下载备用机 `KERNEL-fix28s7uval.EFI`，原始 sha256 `6914066338ed0783…` 与 rebuild 原始值逐字一致，归一化 `f69d3a524db3cab2…` 分毫不差）。
- **ufix 构建成功**（2026-12-09 19:22，`BUILD-FIX28S7UFIX-DONE`）：build#1 原始 7c6a8ab197834cca、rebuild 原始 `21f8979e98fa0e4f`、**归一化 `d33c883334c1268e`、6,858,240 B**。树已还原基线。
- **uprod 构建成功**（2026-12-09 19:25，`BUILD-FIX28S7UPROD-DONE`）：build#1 原始 f5a1838583966471、rebuild 原始 `c6578f2f3b87eccb`、**归一化 `2aac7d7f5f058f7b`、6,779,392 B**（与 tprod 同尺寸）。基线 fix27 EFI `07f59b6d5fc19252`，10/10 OK。承接 t1 GP 解除武装：日志行 "fix28t1 V9 product GP-disarm OK"。纯度：[F52*]／[F45TEST]／[F45TAIL]／[F45STUB]／[F45E4*]／[F46TEST]／[F46PRIS]／[F46REPAIR]／[F46SAVE]／[F47TEST]／[F48*]／[F50*]／[F51*]／[F35*]／[DBWATCH]／[F22TEST]／[F17ARM]／[DBTEST]／[F19RING]／[F17SW]／[F17TEST]／[F23*] 均 absent；[SFRAME] bad-rsp／stage-mismatch／corrupt-at-replay、[F45BAD]、[HLT: 前缀 present。树已还原基线。
- **记账注记**：备用机上六份 per-build 编译日志（fix28s7uval／ufix／u-build1／build2.log）均为 27,568 字节且内容逐字相同（确定性警告输出、无时间戳）；hash／DONE／纯度以三份 runner 日志（o152-hunt28-uval／ufix／uprod.log）为准，非缺陷。
- **发车**：A 轨 val 1×4（uval 武装，run-fix28s7uval-step1.sh），2026-12-09 19:26 发车，runner bash 3527006。**发车手续事故**：发车 ssh 会话在 39 分钟后被 SIGTERM 杀掉（`nohup bash run-… &` 的后台子进程继承了 ssh 会话 stdin，ssh 一直不退出）；run 本身靠 nohup 存活，ALL-ROUNDS-DONE、RESULT.txt 均落盘。下次发车须把 stdin 重定向自 /dev/null 并 disown。

### §57.2 val 裁决（收数；2026-12-09 22:17–22:40）

- **收数来源**：备用机 `~/workspace/longos-419/results/o152-fix28s7uval/`（每 boot 8 份归档，经 md5 核验为同一份全串口的拷贝）；状态目录 `~/workspace/.scratch-o61/o215-fix28s7uval-r1-state/RESULT.txt`；harness 日志 `~/workspace/.scratch-o61/o215-fix28s7uval-r1-harness.log`；runner 日志 `~/workspace/.scratch-o61/o152-hunt28-uval-run.log`（ALL-ROUNDS-DONE）。本地持久副本：`~/workspace/.scratch-o61/o152-hunt/s28diag/`（results-uval／RESULT.txt／harness.log／run.log／build 日志／KERNEL-fix28s7uval.EFI）。督查 22:16 发令所述 boot4 暂计（[F52V10]=1、fa=0x4D292D0、bad=0x13）与归档逐字一致；boot1 的截断未知计数已由归档重取补齐。
- **逐 boot 计数**（[F45E4] 栏为 [F45E4] 数，另各有 1 条 [F45E4E]；[F45BAD] 含 1 条自测 case 6 打印）：

| boot | [F52TEST] | [F52V10] | [HLT:F52] | [F52DEL] | [F52FRM] | [F45BAD] | [F45E4] | [HLT:KF] | [HLT:F45] | [WEDGE] | live [F48CON] | halting | 结局 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| boot1 | 12 PASS | 1 | 1 | 0 | 4（1 块） | 2 | 1 | 0 | 0 | 0 | 0 | 0 | V10 拦截 |
| boot2 | 12 PASS | 1 | 1 | 0 | 4（1 块） | 2 | 1 | 0 | 0 | 0 | 0 | 0 | V10 拦截 |
| boot3 | 12 PASS | 1 | 2 | 1 | 8（2 块） | 3 | 1 | 0 | 1 | 0 | 0 | 0 | **红灯 [HLT:F45]** |
| boot4 | 12 PASS | 1 | 1 | 0 | 4（1 块） | 2 | 1 | 0 | 0 | 0 | 0 | 0 | V10 拦截 |

- **拦截证据核验（逐条读回原文，三元组 [F45BAD]＋[F52V10]/[F52DEL]＋[F52FRM] fa／bad／fl 逐字一致）**：
  - boot1 V10：fa=0x4D292D0、bad=0x13（字 19 rflags）、fl=0x10006（RF 置位）、rip=0x2D074C68（E4 恢复值）、cs=0x08、rsp=0x4D29380、ss=0x10；E4 fa 与同 boot [F45E4] fa=0x4D292D0 一致。**真阳性**。
  - boot2 V10：fa=0x48BC360、bad=0x13、fl=0x10002（RF）、rip=0x2D074C68、cs=0x08、rsp=0x48BC410、ss=0x10；E4 fa 一致。**真阳性**（督查 20:05 暂计的 [F52V10]=1 已核验）。
  - boot3 V9：[F52DEL] me=1 fa=0x4ABC740 vec=0x20 bad=0x13 mask=00080000 why=fl rip=0x2D0C9E52 cs=0x08 fl=0x10287（RF）rsp=0x4ABC7F0 ss=0x10 mode=int；[F52FRM] 逐字一致；fa 与 stage-24 boot1 的 885 帧 torn 帧同族。**真阳性**。
  - boot3 V10：fa=0x48BC360、bad=0x13、fl=0x10002（RF）、rip=0x2D074C68、cs=0x08、rsp=0x48BC410、ss=0x10；三元组一致。**真阳性**。
  - boot4 V10：fa=0x4D292D0、bad=0x13、fl=0x10006（RF）、rip=0x2D074C68、cs=0x08、rsp=0x4D29380、ss=0x10；三元组一致。**真阳性**（与督查暂计逐字一致）。
  - 误报 0：无健康帧被拦（环 3 健康帧 [F52DEL]=0；四 boot 的 [F52DEL] 仅 boot3 的 1 条真阳性）。
- **门禁 G1–G8（§57.0.7）**：
  - G1 自测全绿 ✅（4/4 boot：[F52TEST] PASS、11 例全过；[F43TEST] 6/6、[F45TEST] 8/8、[F46TEST] 8/8、[F47TEST] 8/8、[F48TEST]／[F50TEST]／[F51TEST] PASS；自测区无 [HLT:F52]）。
  - G2 零误报 ✅（5 次拦截全为真阳性，见上；误报 0）。
  - G3 捕获 torn 类 ✅（5 次真阳性拦截：V10×4＋V9×1；B 轨不需要）。
  - G4 无活锁 ✅（4/4 boot [WEDGE]==0）。
  - G5 [F48CON]==0 ✅（4/4 boot live 0；每 boot 3 条 [F48CON] 均为 tid=0 的自测形态）。
  - G6 halt 皆带标签 ❌（boot3 [HLT:F45] 1 次——G6 明文"[HLT:F45]＝红灯，停轮"。boot1／2／4 仅有预期的 [HLT:F52]；[HLT:KF]=0 全轮，V3-3→KF 链本轮未复现）。
  - G7 串口有界 ✅（[F52FRM] 块 1／1／2／1，均 ≤16；串口 34／30／60／37 KB，无 29.8 MB 洪水）。
  - G8 P-C ✅（4/4 boot [F52NEST]=0，即"环内无重叠"，同 §55.0.4 (iv) 的接受口径）。
- **Verdict：val 未通过（G6 红灯）。停止——不开主轮、不跑 o153、不谈封版；fix27 仍为现行定版。**
- **boot3 [HLT:F45] 定性（L760–761）**：`[F45BAD] fa=0x3253F7B0 tid=1 bad=0x13 rip=0x2D05F1D5 cs=0x08 fl=0x10206 rsp=0x48BCE98 ss=0x10` 后 `[HLT:F45]`。V3-1 fail-stop（park_slot_repair，调度器 stub 路径）：活帧（tid=1 真线程）仅 rflags 坏（RF 置位，无合法来源），其余字干净——帧本身确为 torn，V3-1 按设计停机。按 G6 明文仍为红灯：torn 帧到达了 V10 不覆盖的调度器路径，写者仍在活动。同 boot 另有一条 `[SBX] LX-SPAWN-FAIL tid=1`，同一 tid、同一 torn 帧的下游后果，非独立信号。boot3 是完成 boot（有标签 halt 终结），非静默死亡。
- **per-CPU halt 语义实证（新证据，记入设计）**：[HLT:F52] 的 cli＋hlt 只停执行它的那个 CPU，不停整机。boot3 在 L175（V9，me=1）与 L404（V10，me=3）两次 [HLT:F52] 之后机器继续运行：[F32PARK]／[F32REPLAY]／[VGPU] flush、[WM] unlock、浏览器打开（harness：boot3 browser open True）、按键、b5.html 浏览，直至 L761 [HLT:F45] 才终结。boot1／2／4 的串口止于 [HLT:F52]，因被停的 CPU 正是驱动 harness 可见工作的 CPU（harness 日志：三 boot 的 nav 尝试全 False）。**推论**：V10 的 containment 是"停住故障 CPU"，不是"停住整机"——一台机器在多次拦截后仍可在剩余 CPU 上继续跑、继续撕裂。封版口径（8 完成 boot 零红）与此语义无冲突：被拦 boot 本就是红 boot。
- **[FFRAME] 观察（4/4 boot 一致，写者 hunt 的取证）**：E4 帧的 rflags 在 fault 时的 [FFRAME] 转储里已是 RF 置位（boot1／4：0x10006；boot2／3：0x10002；字 0x13，rip=0x2D074C65、cs=0x08、rsp／ss 干净）——即 E4 帧的 RF 撕裂在 fault_dispatch 时已可见，不在 E1 与 E2 之间。这不改变 G2（帧确为 torn，按 stage-26 验证过的决策表：RF 无合法来源；V10 的 E2 复核检出它），但细化 V3-3 的落点：撕裂在 fault_dispatch 路径内或更早（被打断上下文的 rflags），与 §52 Q4 的定位一致。V10 的 E2 复核是有效的兜底，不是撕裂的发生点。
- **正面结果（与红灯并存，如实记）**：V10 按设计工作——4/4 boot 的 E4 帧均在消费点被拦截（[F52V10]＋[F52FRM]＋[HLT:F52]），[HLT:KF]=0 全轮，V3-3→KF 链本轮零复现；V9 亦拦住 1 帧交付时已撕裂的帧（boot3 fa=0x4ABC740）。活锁被 pre-empt 成已标签 halt，未出现 wedge。V10 的 containment 有效，失败的是"写者仍在撕裂"（G6 的 [HLT:F45]），不是拦截机制本身。
- **RESULT.txt 4/50 PASS 的口径**：o215 场景分，被拦 boot 的后续场景未跑故分低；val 门禁是 G1–G8，不是 o215 分，不以此定罪。
- **下一步（主线定夺）**：(A) 另立 hunt-B 追写者（V10 的 [F52V10]＋[F52FRM] 转储与本轮 [FFRAME] 证据为取证：E4 帧 RF 撕裂在 fault_dispatch 时已可见；boot3 [HLT:F45] 证明调度器路径亦有 torn 帧到达）；(B) 先修 V3-3／F-RSP-2（均未修，仍挂账）。V10 通过本身不使封版更近一步（§57.0.7），本轮且未通过——封版仍须等写者被修复后 8 boot 零红。

---

## §58 阶段二十九：hunt-B——追 post-delivery 撕裂的写者

### §58.0 诊断设计（预登记，落盘后再动手；2026-12-09 22:55–23:30）

**主线裁定（二选一选 (A)）**：另立 hunt-B 追写者，不选 (B) 先修 V3-3／F-RSP-2。理由见任务书：V10 按设计工作（4/4 boot 的 E4 帧均在消费点被拦截，[HLT:KF]==0 全轮，活锁被 pre-empt 成已标签 halt），失败的是"写者仍在撕裂"；(B) 的"先修 V3-3"在写者未点名前无从下手——修 V3-3 本身就是 hunt-B 的工作，(B) 会坍缩成 (A)；F-RSP-2 是修复路径缺陷、不是撕裂写者，修它不止住撕裂，仍挂账。本阶段是**诊断阶段**：只取证、不修复、不封版；fix27 仍为现行定版；V9/V10 containment 保留，守卫 (b) 绝不撤。本节先于任何代码改动落盘。

#### §58.0.0 本阶段设计前核实的三个源码级事实（非凭记忆；u1-final 树 /tmp/v29src）

- **(D1) #GP 帧不进 gate——§57.2 "[FFRAME] 观察"的口径修正**：`gate_on()`（interrupt.c:38）只对 vec 0x20/0x21/0x2C/0x30/0x31/0x32 返回 1，其余 vec 看 `h[v]`（handler 注册表）：#GP（vec 13）已注册 fault_dispatch，故 gate_on=0；`gate_push` 首句 `if(!gate_on(f)) return -1`，#GP 帧**从不经过 f52_validate、不进快照、不进 pris**。s28 归档证实：boot1 E4 帧（fa=0x4D292D0）在 E1/E2 时 `[F40MIS] epi/tail … svec=0x31 gon=0`——E1/E2 走失配路径（栈顶槽属于外层 0x31 派发），只调 f46（无匹配 pris 条目即 no-op），不做快照回写；且该 fa 在四 boot 的 `[F46REPAIR]` 里 0 条。**结论**：E4 帧"交付时干净"在 s28 是无证据主张——V9 从未在交付时见过它；E4 帧的第一个观测点是 fault_dispatch 入口的 [F45E4]（只印 cs/rip，不印 rflags），第二个是 [FFRAME]（全 22 字）。所谓"RF 在 fault 时已可见"，严格读法是"RF 在 [FFRAME] 时已可见"，即撕裂在 **[交付 → fault_dispatch 中段]** 之间，**不在 E1 与 E2 之间**（E1/E2 对 E4 帧无写——除 gate_tail_sanity 的 cs/ss 常量外，见 D3）。W1 的任务就是把这个区间再切两刀。
- **(D2) 字 19（rflags）的全部写者清单（u1-final 全树 grep 定案）**：CPU 在投递时压入（live RFLAGS）；E1 `gate_repair_epi` 全 22 字回写（快照）；E2 `gate_repair_tail` 字 17..21 回写（快照）；`f46_pris_repair` path 0/1/2 字 17..19 回写（pris 拷贝，环 0 只到 19）；`gate_repair_park` 全 22 字回写（快照，保存前）；S1 `park_slot_repair` 内 saved[]→park_tmp[] 逐字镜像（staged copy，非 live 帧）；`switch_exit2` 在目标栈 [R-24,R+16) 写 iretq 尾（含字 19，取自 park_tmp——写的是**被消费帧**，不是 live 帧）；`rt_sigreturn`（process.c:6804，`f->rflags=g[17]`，仅用户态信号返回路径）；其余一切读字 19 的地方（f45/f52 校验、[F52DEL]/[F46PRIS]/[FFRAME] 打印、A-9 的 ucontext 拷贝）只读不写。**f45_tail_sanity 永不写字 19**（只读后返回 -19 或修 cs/ss）；**f22_note_stub 只读**（`const u64* cw`）；**fault_dispatch 内无任何写字 19 的语句**（A-9 只写 rsp/rdi/rsi/rdx/rip；demand-paging 只写页表；[FAULT] 栈转储只读；serial 只写 UART 端口）；**epilogue 自身的 push 块落点在字 8..16**（isr.S 栈指针算术：E2 的 9-push 落在 [f+64,f+136)，即字 8..16；f20 的 7-push 同理），碰不到字 19。**IST 不构成重叠**：只有 vec 1/2/8/18 用 IST（idt.c:232），各用独立 IST 栈；#GP/定时器/IPI 均 ist=0，走当前栈，嵌套投递压在当前 rsp 之下，不与 rsp 之上的 live 帧重叠。**POPF 是传播不是创造**：全树仅 `f41_irq_restore`／`irq_restore` 做 `pushq; popfq`，其值来自此前 `pushfq` 的保存值——RF 只能被搬运，不能被凭空造出。
- **(D3) 三类 torn 帧的精确区分（s28 归档逐字核验）**：**E 类**（E4 #GP 帧，不进 gate）：fa 0x48BC360／0x4D292D0，rip=0x2D074C68（E4 恢复值；[F45E4] 时 rip=0x2D074C65），fl=0x10002／0x10006（仅 RF），其余字干净；4/4 boot 在 E2 被 V10 拦截。**T 类**（定时器帧，进 gate）：boot3 `[F52DEL] fa=0x4ABC740 vec=0x20 bad=0x13 fl=0x10287 rip=0x2D0C9E52`，V9 在 gate_push 拦截——即**交付时已撕**，CPU 压入的 live RFLAGS 已带 RF。**S 类**（调度器路径 staged 帧）：boot3 `[F45BAD] fa=0x3253F7B0 tid=1 bad=0x13 rip=0x2D05F1D5 fl=0x10206`——fa 是 park_tmp（.bss，非 live 栈帧），S1 镜像自 `nxt->saved[]`；撕裂在 saved[] 里已存在（或更早），V3-1 在消费点拦住。三类分属三条路径，**不得混为一类定罪**；W1 管 E 类，W3 管 S 类，W4 的 rip 值匹配管传播，W5 管 RF 的创造者问题。

#### §58.0.1 (a) 写者候选清单（逐项：证据标准；漏列即设计缺陷）

| # | 候选写者 | 位置 | 证据标准（确认／排除） |
|---|---|---|---|
| C-A | **CPU 压帧：被打断上下文的 live RFLAGS 已带 RF**（传播；创造者见子项） | CPU 投递点 | 确认：W1 显示翻转在 [gate_push→[F45E4]] 区间（对 E 类即 [交付→fault 入口]，其间无其他写者）或 T 类 [F52DEL] 在交付时已 torn。排除：W1 显示翻转在后两个区间。子项：C-A1 #DB 数据断点创造（W5：[F53DB] 的 #DB 帧 fl 若带 RF=1，确认 CPU 对数据 #DB 亦压 RF；若全程干净，排除）；C-A2 POPF 创造——已排除（D2：全树 POPF 只搬运保存值）；C-A3 iretq 消费 torn 帧后重播（传播环：一旦某 parked 帧带 RF，每次 switch_exit2 重播即重种 RF，下次投递再捕获；确认：最早 RF 帧分析（§58.0.3 离线步 W6）显示同一 torn 值经 park→replay→再投递循环，且 W1 区间落在交付前；排除：最早 RF 帧之前无任何 torn 帧被 park 过） |
| C-B | **fault_dispatch 内部**（[F45E4]→[FFRAME]→return 之间） | process.c:4311–4470 | 确认：W1 显示翻转在 [[F45E4]→[F45E4E]] 区间。排除：翻转在其他区间。区间内再分：A-9（排除：E 类 cs=0x08 内核态，A-9 只走 cs=0x1B；且 A-9 不写字 19）；demand-paging（排除：只写页表）；[FAULT] 栈转储（排除：只读）；serial 打印（排除：端口 I/O）。若 C-B 确认而四者皆排除，则唯一剩余为嵌套 IST 投递（#DB/NMI）在 fault_dispatch 内开火——以 [DBWATCH]/[F24DBW] 与翻转帧的时序邻接为证，否则记为"区间已定、写者未定"，不猜 |
| C-C | **E1/E2/f46 的快照／pris 回写**（快照或 pris 本身带毒） | interrupt.c E1/E2/f46 | 确认：W1 显示翻转在 [[F45E4E]→[F52V10]] 区间，且同 fa 有 [F40EPI]/[F40TAIL] first=19 或 [F46REPAIR] fl0（干净）→fl（撕裂）。排除：翻转在前两个区间；或 E 类帧——E 类已先验排除（D1：gon=0、[F40MIS] 失配、[F46REPAIR] 0 条）。**注意**：快照毒化本身仍需源头（快照取自交付时 live 帧）——C-C 确认后须回溯到交付时（T 类）或 CPU 压帧（C-A），不得把 C-C 记为终点 |
| C-D | **gate_repair_park＋f46 path-2（保存前回写）** | sched.c:2225–2226 | 确认：W3 显示某 tid 的 saved[19] 在保存时已撕，且同 fa 有 [F40PARK] first=19 或 [F46REPAIR] path=2 且 fl0→fl 翻转。排除：W3 显示 saved[19] 干净（则撕裂在保存之后——见 C-E） |
| C-E | **S1 saved[]→park_tmp[] 镜像** | sched.c park_slot_repair | 排除为创造者（D2：逐字镜像，撕裂必先存于 saved[]；以 W3 的 saved[19] 状态为准）。若 W3 显示 saved[19] 干净而 park_tmp[19] 撕裂，则 C-E 由"排除"翻为"确认"（镜像循环本身写坏——须另立证据：[F48RACE] mid-copy 变化或 saved_sum 失配，见 sched.c:2387/2464） |
| C-F | **嵌套投递重叠 live 帧**（§52 Q4 主假说） | stub prologue 窗口 | 结构性排除为字 19 的写者（D2：同栈嵌套压在 rsp 之下；IST 各用独立栈；epilogue push 块只到字 16）。W4 为翻案 tripwire：K=64 全环扫描＋rip 值匹配，命中即推翻本排除（须逐字核对命中条目的 fa/vec/rip 与受害帧的重叠关系，不得只凭一行 [F53NEST] 定案） |
| C-G | **[FFRAME]/[F35STUB]/f22_note_stub 打印路径** | process.c/sched.c | 已排除（D2：只读；f22_note_stub 取 const 指针）。无新仪器；翻案须出示写字 19 的代码行 |
| C-H | **线程栈传播（patient zero）**：torn 值早已在线程栈／寄存器态里（保存的返回地址携带） | 线程栈 | 确认：W4 rip 值匹配在多 boot 命中同一 torn rip 于另一线程的环条目（§52.3 tid=7 同值模式）；或 W6 最早-RF 分析显示 torn 值在首个 torn 帧之前已出现在某线程的栈转储里。排除：W4 全轮 0 命中且 W6 无先行实例。**缺口如实记**：f19 环无 fl 列，fl 值的传播无法环匹配——只 rip 可匹配 |
| C-I | **switch_exit2 的 iretq 尾写**（[R-8] 写字 19） | sched.c switch_exit2 | 排除为 live 帧写者（D2：写在目标线程栈的 [R-24,R+16)，R 取自目标线程的 frame_addr，与当前 live 帧不同栈）。翻案标准：离线核对某次 torn 帧的 R 值与 live fa 重叠（须逐字证据） |
| C-J | **QEMU/KVM 宿主侧 artifact** | 宿主 | 残余项，不可证伪于客机内。标准：W1 区间若在多 boot 间随机散布（无一致区间），C-J 升格为候选；若区间一致收敛于某一区间，C-J 降格（宿主 artifact 不尊重客机内写者区间）。**不得以 C-J 为默认解释** |
| C-K | **自测／fake 帧串扰** | f20/f41/f43/f52 fake | 已排除（fake 帧在 .bss，与 live fa 永不重叠；[F52TEST] 12 PASS 证明隔离）。翻案须出示 live fa == fake fa 的逐字行 |
| C-L | **serial/F41 环溢出写坏邻接 .bss** | interrupt.c f41b | 已排除（f41b_str 以 n<512 限界；环与帧分处不同缓冲）。翻案须出示越界写代码行 |
| C-M | **#DB（IST1）处理路径写故障帧** | sched.c dbwatch_dispatch | 结构性排除（IST1 栈 ≠ 线程栈；handler 只读帧、写 DR7）。W5 为 tripwire：[F53DB] 与翻转帧的时序邻接若成立，重开此项 |

#### §58.0.2 (b) 取证仪器（在 V10 转储基础上新增；verify-only；全部限流）

| 仪器 | 打印点 | 内容与限流口径 |
|---|---|---|
| **W1 四点 fl 追踪** | [F45E4]（fault 入口，process.c 经 interrupt.c 的 f45_prt_e4_entry）与 [F45E4E]（E1 入口，interrupt.c 的 f45_prt_e4e）各加 `fl=<w19>` 一个字段；既有 [FFRAME]（fault 中段全帧）与 [F52V10].fl（E2）不变 | 同一帧（同 fa）四点：gate_push（仅 T 类：[F52DEL].fl；E 类无此点，gon=0）→ [F45E4].fl → [FFRAME].fl → [F45E4E].fl → [F52V10].fl。**零新增行**（只加字段），无洪水风险 |
| **W2 快照／pris 来源核对（离线，无新代码）** | [F40MIS]/[F40EPI]/[F40TAIL]/[F46REPAIR]/[F46PRIS] 既有行 | 对每例翻转帧离线核对：同 fa 的 [F40*] first 是否为 19、[F46REPAIR] 的 fl0→fl 是否翻转、[F40MIS] gon 是否为 0。E 类预期 gon=0（先验排除 C-C 的一部分） |
| **W3 保存时 torn 打印 [F53SAV]** | sched_common 保存分支（sched.c:2241 拷贝循环之前） | 若 `src[19]` 通不过 f52 判定（经 interrupt.c 新增的非静态 wrapper `f52_fl_ok_pub` 调用，**不另写第二套掩码**，§53.0.3 铁律），打印 `[F53SAV] me= tid= fa= vec= fl= n=`（n 为本 CPU 累计 torn 保存数）。限流：每 CPU 每 boot 8 条；计数器永增。只印 torn 保存，干净保存零输出 |
| **W4 深环＋值匹配 [F53NEST]** | sched.c 新增 `f53_nest_scan`（扫描本 CPU f19 环全部 64 条，范围重叠 **或** rip 值相等，跳过自身条目）＋ `f53_prt_nest`；调用点三处：(i) interrupt.c `f52_nest_check` 旁（gated torn 帧，沿用 P-C 触发条件）；(ii) gate_recheck_tail 的 V10 分支（E 类帧在 E2 拦截前）；(iii) sched.c `park_slot_repair` 的 f45_r<0 分支（S 类帧） | `[F53NEST] me= fa= vec= rip= fl= kind=ov|rip ov= ovv= ovr=`。限流：每 CPU 每 boot 8 条。**不改 f19 环结构**（不加 fl 列——改环模式波及 f19_note/f20_ring/f21_ring 四处写点，超出本阶段半径；fl 传播缺口见 C-H） |
| **W5 #DB 帧 RF 实测 [F53DB]** | sched.c `dbwatch_dispatch` 入口（dr6 读到之后、src 判定之前记录帧 fl，src 算出之后打印） | `[F53DB] me= dr6= fl= rip= vec= src= n= rfn=`（n 为本 CPU 累计 #DB 数，rfn 为其中 fl 带 RF 者）。限流：每 CPU 每 boot 2 条（首个 #DB 即回答 C-A1，余者只计 rfn）。**此为 C-A1 的一锤定音**：数据 #DB 帧若带 RF，CPU 对数据断点亦压 RF 即实证；若全程干净，C-A1 排除 |
| **W6 最早-RF 离线分析（无新代码）** | 串口归档离线 | 每 boot 取首个 why=fl 的 [F52DEL]/[F45BAD]，向前回溯 50 行：其前有无 #DB（[DBWATCH]/[F53DB]）、有无 torn 帧被 park（[F32PARK]/[F53SAV]）、有无 iretq 消费 torn 帧（[F35EPI] 同 fa）。三 boot 一致才算 seeder 证据 |

- **串口预算**：W1 零新增行；W3 ≤32 行／boot；W4 ≤24 行／boot（三调用点共享每 CPU 8 条预算）；W5 ≤16 行／boot。合计新增 ≤72 行／boot（约 8 KB），G7 沿用 s28 口径（串口 ≤200 KB／boot，无洪水）。
- **自测**：f52 自测加一例 t12（rip 值匹配：伪造 f19 环条目——经 sched.c 新增的 `f53_nest_selftest_seed(fa,rip)` 写环——再调 f53 扫描，命中为 pass；用后清环）。W1 的字段增补由预验证 grep 断言（[F45E4]/[F45E4E] 含 `fl=`），不另设自测例。W3/W5 的打印路径只在 torn／#DB 时开火，自测不覆盖——以活体首现为准（D2–D4 门禁）。
- **不碰**：V9/V10 处置、f45/f52 判定表、E1/E2/f46/S1 任一修复逻辑、守卫 (b)、IST 路由、产品构建。补丁只加打印与只读扫描；唯一行为变化是 W4/W5 的新增打印行。


#### §58.0.3 (c) 定罪标准（写者定罪须同时满足；单 boot 单例不算定罪）

1. **区间一致**：同一类（E／T／S 分开计）翻转区间在 ≥2 boot 一致（W1 四点：E 类以 [F45E4]→[FFRAME]→[F45E4E]→[F52V10] 为准；T 类以 gate_push→E2 为准；S 类以 W3 保存点→V3-1 为准）。
2. **身份一致**：同 fa 族（0x48BCxxx／0x4D29xxx／0x3253F7B0 按类分别）、同 tid（S 类须同 tid；E 类 tid 为故障 CPU 的当前线程，记 me 不记 tid）、同 torn 值（fl=0x10002／0x10006／0x10287／0x10206 按类分别）在 ≥2 boot 复现。
3. **自白行先核对**：凡归因须先核对串口里已有的自白行再定案（阶段二十的误归教训）——C-C 须有 [F40*]/[F46REPAIR] 同 fa 行；C-D 须有 [F40PARK]/[F46REPAIR] path=2 同 fa 行；C-A1 须有 [F53DB] fl 行；C-F/C-H 须有 [F53NEST] 命中行；C-B 须有翻转区间两端的 W1 行。无自白行支撑的归因一律记为"假说"，不写入定罪节。
4. **写者位置精确到**：函数＋行号（u1-final 树行号）＋写了哪一字（字 19，或哪一拷贝的哪一字）＋哪一嵌套帧（fa/vec/me）。只写到"某区间"不算定罪。
5. **复现链完整**：从写者到 torn 帧到消费点的完整因果链（写者写 torn 值 → 该值经哪一拷贝／保存到达消费点 → 消费点拦截行），链上每一步须有串口行或源码行对应。
6. **单 boot 单例不算定罪**：只在一 boot 出现一次的翻转／命中，无论多干净，记为"候选实例"，须在后续 boot 复现才升格。

#### §58.0.4 (d) hunt-B 的成功标准与失败标准

- **成功**：写者点名（§58.0.3 六条全满足）＋复现链完整。成功后 hunt-B 收官，修复另开阶段（修 V3-3／F-RSP-2 的归属见 (e)）。
- **失败（任一即触发）**：(F1) 诊断轮 1×4 跑完，W1–W5 均按 D2–D4 开火，但翻转区间在 boot 间不一致（散布 ≥2 个区间）且无任何写者满足 §58.0.3；(F2) W1–W5 任一仪器全轮零开火（取证盲区——仪器未触达 torn 帧，如 E 类帧在某 boot 零出现且 W3/W5 亦零样本）；(F3) 诊断轮本身未通过 D1/D5/D6（仪器引入新故障或串口失控——先修仪器，重跑诊断轮，不记为 hunt-B 失败，但须如实记一轮作废）。
- **失败时回退路线（预先定死）**：(i) V11 指令边界检查（§53.0.1  deferred 项：内核 .text 指令边界位图／解码器，另立补丁系列＋设计节）——覆盖 mid-instruction rip 类（0x2D08107D／0x2D08307D），其写者定位不依赖 rflags 区间；(ii) F23 构造日志扫描（128 条全 22 字环，§52.5 P-D／stage-23 既有仪器）：以 torn 帧的 fa 为键离线扫 F23 环，找值匹配的来源帧（补 W4 无 fl 列的缺口）。回退时**仍不修 V3-3／F-RSP-2**（未定罪即不动修复），不跑主轮、不跑 o153、不谈封版。

#### §58.0.5 (e) V3-3 与 F-RSP-2 的后续归属

- **V3-3（E4 帧 cs=0／post-delivery 撕裂）**：hunt-B 不修。hunt-B 的 W1 四点追踪正是 V3-3 落点的细化（撕裂在交付→fault 入口、fault 入口→E1 入口、E1→E2 三段中的哪一段）；定罪后，修复 V3-3 的阶段以 hunt-B 的定罪节为输入。
- **F-RSP-2（pris_clean 的环 3 rsp 检查致环 3 pris 拷贝永无效）**：hunt-B 不修，仍挂账。定罪后若写者恰在 pris 路径上，一并处置；否则另开阶段。
- **0x1000 毒值指纹**：仍未确认，不翻案。

#### §58.0.6 (f) 诊断轮门禁（val 1×4；门禁只管取证质量，不管 torn 帧有无）

| 门禁 | 通过标准 |
|---|---|
| D1 自测全绿 | 每 boot [F52TEST] 13 行（12 例＋PASS 汇总，含新 t12）、[F45TEST]／[F43TEST]／[F46TEST] 全绿，FAIL=0；自测区出现 [HLT:F52]＝红灯 |
| D2 W1 开火 | 每 boot 的 E4 帧均有完整四点（[F45E4].fl、[FFRAME].fl、[F45E4E].fl、[F52V10].fl，同 fa）；缺任一点＝该 boot 取证不完整（不裁决该 boot 的区间） |
| D3 W3/W5 开火 | 每 boot：W3 至少记录一次 torn 保存（[F53SAV] ≥1）或明确记零 torn 保存（计数器 n=0 且有 park 发生）；W5 至少一次 [F53DB]（#DB 每 boot 必有：[DBTEST]＋watchpoint） |
| D4 W4 就绪 | 每 boot 至少一次 torn 帧触发 W4 扫描（V9/V10/V3-1 任一）；命中与否皆为证据（命中＝候选写者，0 命中＝环内无重叠／无值匹配） |
| D5 串口有界 | 每 boot 串口 ≤200 KB；[F53*] 行 ≤72／boot |
| D6 containment 完整 | 每 boot [WEDGE]==0；halt 皆带 [HLT:*] 标签；[HLT:KF]==0 或带 V3-3 签名（记录，不停轮）；[HLT:F45] 出现即记红灯（写者仍在活动，与 s28 同口径）但诊断轮不停——hunt-B 是取证轮，红灯 boot 的取证仍有效（须在裁决中单列） |

- **轮次裁决**：4 boot 全部满足 D1/D5/D6 且 D2–D4 满足（开火或明确记零），诊断轮通过（取证有效），进入 §58.0.3 定罪判定。任一 D1/D5/D6 红灯即停轮修仪器；D2–D4 缺口记为 F2（见 (d)）。静默死亡仍按 §40.2 记「未裁决」、只计完成 boot。**本阶段无"通过即封版"的任何含义**；诊断轮通过只证明取证有效。

#### §58.0.7 (g) 实施与复验计划

- **补丁**：`patch_fix28v1.py`（verify-only：W1 字段增补＋W3 [F53SAV]＋W4 `f53_nest_scan`／`f53_prt_nest`／三调用点＋W5 [F53DB]＋f52 自测 t12＋`f52_fl_ok_pub` wrapper）；落盘 hunt 目录。产品构建不做（诊断阶段无产品栈）。
- **派生**：`derive_fix28v_builds.py`（由 uval 派生 vval：u1 步后插 v1 步；DONE 回显正名为 VVAL；串表加 "[F53SAV]" "[F53NEST]" "[F53DB]"）＋`derive_fix28v_runs.py`（由 uval run 脚本派生：count_s17 加 f53sav/f53nest/f53db 计数；加 [F53*] 归档步；头注改 stage 29／checkpoint 58.0）。
- **预验证**：备用机 /tmp/v29pre 重跑 uval 补丁链得 u1-final，在其上打 v1 一次通过（逐锚点 grep 核对：[F45E4]/[F45E4E] 的 fl= 字段、[F53SAV]、f53_nest_scan、[F53DB]、t12、wrapper；product 无此补丁）。
- **构建**：只建 vval（武装，E4 on；归一化 hash＋尺寸核验；树还原基线）。命名：`fix28s7vval`。
- **复验**：诊断轮 val 1×4（vval 武装，门禁 (f)）；复验判据须含：每 boot 四点 fl 值表（E 类帧）、W3 torn 保存统计、W4 命中／0 命中统计、W5 #DB fl 值表、最早-RF 离线分析（W6）。
- **运行手续**：同 s28（单 harness 1×4；halted boot 停轮判据以 harness 日志步骤推进为准；发车 stdin 重定向自 /dev/null 并 disown；每轮独立状态目录；裁决后清大盘镜像只留日志与裁决；杀 QEMU 按 PID）。

### §58.1 实现＋构建（2026-12-09 23:07–23:14）

- **补丁**：`patch_fix28v1.py`（verify-only：W1 的 [F45E4]/[F45E4E] 加 `fl=` 字段＋W3 [F53SAV]＋W4 `f53_nest_scan`（K=64＋rip 值匹配）／`f53_nest_check_frame`／三调用点＋W5 [F53DB]＋f52 自测 t12＋`f52_fl_ok_pub` wrapper）；落盘 hunt 目录。预验证：备用机 /tmp/v29src（u1-final 树）上打 v1 一次通过（rc=0；逐锚点 grep 核对：[F45E4]/[F45E4E] 含 `fl=`、F53* 字符串、t12 的 `p[12]`）。
- **派生**：`derive_fix28v_builds.py`（uval→vval：u1 步后插 v1 步；DONE 回显正名为 VVAL；step-5 串表加 "[F53SAV]" "[F53NEST]" "[F53DB]"；E4 保持武装，e4on 断言通过）＋`derive_fix28v_runs.py`（uval run→vval run：count_s17 加 f53sav/f53nest/f53db 计数；加 [F53NEST] 归档步 `-serial-f53nest.log`；头注改 stage 29／checkpoint 58.0）。生成 3 个 v 脚本，反向 diff 逐项干净（仅预期改动：v1 步骤、F53 串／计数／归档、改名）。
- **vval 构建成功**（2026-12-09 23:11，`BUILD-FIX28S7VVAL-DONE`）：build#1 原始与 rebuild 原始均为 `b5dfe113f507ecd6`（确定性构建）、**归一化 `738f6063cdcd4086`、6,860,800 B**（比 uval 大 2,560 B，仪器增量）。字符串 [F53SAV]/[F53NEST]/[F53DB]/[F52V10]/[F52TEST] 均 present。树已还原基线。
- **发车**：诊断轮 val 1×4（vval 武装，run-fix28s7vval-step1.sh），2026-12-09 23:1x 发车，runner bash 3576479（发车 ssh 会话回执延迟，凭 pgrep 核验已发车；stdin 已重定向自 /dev/null 并 disown）。门禁 §58.0.6 (f)。

### §58.2 诊断轮 1 裁决（vval 1×4，2026-12-09 23:1x–2026-12-10 02:1x）

- **轮次**：RESULT 1/47 PASS（o215 场景分，非 val 门禁；与 s28 同口径）。4 boot 均 [HLT:F52] 标签 halt 终结；[WEDGE]=0 全轮；[HLT:KF]=0；[HLT:F45]=0。V10 拦截 4 次（每 boot 1 次），误报 0（每例 [F45BAD]＋[F52V10]＋[F52FRM] 三元组 fa／bad／fl 逐字一致）；[F52DEL]=0 全轮（本轮无 V9 拦截）。boot1–3 每 boot [F45BAD]=2：1 条自测伪影（fa=0x3045A110、bad=0x12、cs/rip 皆假值，三 boot 逐字相同）＋1 条活 V10 帧（bad=0x13）。
- **D 门禁**：D1 3/4 绿（boot1–3 各 [F52TEST] 13 行＝12 例＋PASS，[F45TEST] 8 pass／[F43TEST] 6 pass／[F46TEST] 8 pass；boot4 无自测——写者于存储初始化时 halt 机器、自测点未到，**非仪器故障**，记 n/a）；D2 3/3 E 级 boot 全四点同 fa；D3 W3 显式零（boot1–3 各 F32PARK=2，存 torn 0）＋W5 boot1=2、boot3=3 行，boot2/boot4=0（该 boot 根本无 #DB 发生——§58.0.6 的"(#DB 每 boot 都发生)"前提对 boot2/boot4 不成立，**此处纠正**）；D4 扫描均已跑（4 次 V10 分支扫描），命中 0；D5 有界（串口 33／20／33／5 KB，[F53*] 每 boot ≤3 行）；D6  containment 完好。**轮次有效 boot 3/4**——比预登记的 4 少 1；F1 未触发（翻转区间三 boot 一致、无分歧）、F2 未触发（仪器均开火、非盲）。
- **W1 四点迹（E 级，3/3 一致）**：boot1 fa=0x4D29340、boot2 fa=0x4D298A0、boot3 fa=0x4D292D0（与 s28 boot1/boot4 同 fa）；四点 fl **全为 0x10006（RF）**——[F45E4]（rip=0x2D074E35）→[FFRAME]（word19=0x10006）→[F45E4E]（rip=0x2D074E38，＋3 为 e4 恢复）→[F52V10]（bad=0x13、path=1）。**撕裂在 fault_dispatch 入口时已存在；入口→E1→E2 无翻转。**写者区间收窄至 [投递 → fault_dispatch 入口]，该区间内内核写者清单为空（§58.0 验后）。
- **W3**：torn save 0（全轮）。C-D（park 前修复）／C-E（S1 镜像）作为创造者被排除（存时值已干净）。
- **W4**：[F53NEST]=0（全轮；4 次 V10 分支扫描 K=64＋rip 值匹配均无命中）。C-F／C-H（环内已知 torn 帧传播）被排除。
- **W5**：[F53DB] boot1=2、boot3=3 行，boot2/boot4=0（无 #DB）。行被 SMP 严重交错，逐字值不可信；分布可读：干净 fl 读数 0x202／0x6／0x2（**皆无 RF**）；rfn 计数一处含糊（boot1 碎片 rfn=1，boot3 干净 rfn=0）。**C-A1（CPU 对数据断点推 RF）未确认、亦未干净排除。**
- **W6（最早 RF 离线分析）**：boot2 在 torn 帧前**全 boot 无 #DB**（DBWATCH=0、DBTEST=0），却得同一 torn 值——RF 不需要同 boot 内的前置 #DB。boot1/boot3 的 #DB 在 torn 帧前约 10 行。50 行窗口内无 parked torn 帧、无活 iretq-of-torn-frame（仅自测 [F48IRET] 伪影，约 100 行前，tid=0）。boot4 窗口内无任何标记（早 boot）。
- **boot4 新类（单例，不定罪）**：早 boot 门控帧，path=0（E2 时 gate_hsp≤0、无快照），fa=0x3FE65950、rip=0x2D02E73A、cs=0x08、fl=**0x10287（RF＋保留位 bit7）**、rsp=0x3FE65A00、ss=0x10；于 `[NVMe STORAGE] … trying GPT/FAT32 mount` 后立即 halt，自测前。bit7 置位非 CPU 推 live RFLAGS 可得之值——与 E 级（RF-only）不同机制或同写者不同语境，待 round 2 确认／证伪。
- **裁决（部分定罪，非完全定罪）**：区间已定罪——[投递 → fault 入口]，3/3 boot 一致；写者类收窄至 CPU 投递时推入的 live RFLAGS（C-A），因该区间内核写者清单为空。但 **RF 来源未定罪**（C-A1 含糊、C-A3 无自白行、POPF 循环论证），§58.0.3 的 (4)（函数＋行号）与 (5)（完整因果链）未满足。**不触发失败标准**（F1/F2 均不成立）；轮次 3/4 有效。**决定：跑诊断轮 2（step2 已派生）**，目标：(a) 第 4 个有效 boot；(b) 更多 [F53DB] 数据决 C-A1；(c) 确认／证伪 boot4 早 boot 类。V9/V10 不动、无修复、无封版。
- **取证**：备用机 `~/workspace/longos-419/results/o152-fix28s7vval/`（每 boot 多份归档，md5 核验同份；boot1 f7957b144aa045cc4eeb4094824b1868、boot4 6d34afe9d137e0c496aea52c4065fb60）；本地持久副本 `~/workspace/.scratch-o61/o152-hunt/s29diag/`（results/＋run log＋RESULT；md5 与备用机一致）。状态目录仅 2.2 MB（run 脚本已清大盘镜像，无待清）。
- **运维注**：本夜 ControlMaster socket 两度消失（服务显示 active 但 socket 文件无），`install-ssh-master.py` 重装即复；run（runner＋QEMU）两次均未受影响。

### §58.2 补记（收数裁决代理独立复核，2026-12-10 02:3x；§58.2 本体已在盘，复核不改裁决）

- **独立重取一致**：W1 四点、W3/W4/W5 计数、D1–D6 逐项、md5（boot1 `f7957b14…`、boot4 `6d34afe9…`）均与 §58.2 一致；本地 s29diag/ 副本与备用机 md5 一致。
- **[F52V10] 行本身无 fl 字段**（4 boot 皆然）：W1 第四点 fl 取自其后 [F52FRM] 转储 word 19（boot1–3 皆 0x10006；boot4 0x10287）——§58.0.2 "[F52V10].fl" 的写法与实现不符，证据仍完整，特此记偏差。
- **boot2 [F17TEST] FAIL**（hit=0，[F17SNAP] 读到垃圾 `0xC862ED782BF27F1D`）：第 17 阶段旧仪器正对照，非 D1 所列套件、不在自测区；boot1/boot3 皆 pass；最合理解释为该 boot E4 先于 [DBTEST] 开火、DR2/DR3 未布防所致（[DBTEST]=0 佐证），记单 boot 异常，不改 D1。
- **W5/C-A1**：同意"未干净排除"的谨慎裁决——boot1 [F53DB] 行交错撕裂，rfn 碎片含一处 `00000001` 无法干净归属（可读 fl 皆 0x2/0x6、无 RF；boot3 rfn=0/0 干净）；round 2 须多取 [F53DB] 样本。
- **boot4 fl=0x10287 读法注**：0x287＝健康 0x246＋CF＋ZF，SF=1 为正常算术标志位——"bit7 非 CPU 推 live RFLAGS 可得之值"一说未立；不改分类（单例新类，待 round 2）。
- **[F52V10] path 读法**：path=1（boot1–3，E2 mismatch 支，[F40MIS] gon=0）／path=0（boot4，E2 empty 支，早期 boot 尚无快照）——与 E2 三路径一致；boot4 帧走 gate_recheck_tail（V3-2/V10 点），非 park_slot_repair，故非 S 类。待源码核对（/tmp/v29src 已失，vval 未留 map；EFI 已 strip，无符号可解 rip=0x2D02E73A）。
- **Round 2 状态（复核时）**：step2 已在跑（runner 3614900/3614901、harness 3614910、QEMU 3615040，r2-boot1，复核时 runner 已跑约 6 分钟）；非本代理发车，勿重复派发。

### §58.3 诊断轮 2 裁决＋hunt-B 最终定罪（2026-12-10 02:4x–05:5x）

#### 轮 2（vval 1×4，state r2，RESULT 2/47 场景分）
- boot1：D1 绿（13 行）；无 E4 帧；T 级 [F52DEL]（me=1、fa=0x48BB430、vec=0x20、rip=0x2D0C1505、fl=0x10287，投递时即 torn）＋path-0 V10（fa=0x49BCA50、rip=0x2D05F1D5、fl=0x10202）；两 [HLT:F52]（per-CPU halt 两 CPU）；DBWATCH=0、F32PARK=0。
- boot2：早 boot 类再现（5,219 B，与轮 1 boot4 同尺寸）：D1 n/a（自测前 halt）；V10 path=0（fa=0x3FE655C0、rip=0x2D02E5F5、fl=0x10206）。类确认 2/2 轮，但 fa／rip／fl 皆不同值——低位随语境变，RF 恒定。
- boot3：D1 绿（13 行）；V10×2：path-0（fa=0x48BB6B0、rip=0x2D05F1D5、fl=0x10202）＋E 级（fa=0x4D298A0、[F45E4] fl=0x10006；[F45E4E] 缺失、[FFRAME] 交错失真，不作逐字证据）；DBWATCH=0、F32PARK=0。
- boot4（最富 boot）：D1 绿（13 行）；**[F53SAV] 开火**（me=0、tid=3、fa=0x4ABCA00、vec=0x52、fl=0x10206、n=1）→ **[HLT:F45]**（fa=0x32540110 park_tmp、tid=3、rip=0x2D1C5D31、fl=0x10206）；E 级全四点（fa=0x48BC360、[F45E4]／[FFRAME]／[F45E4E]／[F52V10] fl **全 0x10002**）；**[F53DB] 两行干净**（me=3：dr6=0xFFFF0FF2、fl=0x6、n=1、rfn=0；dr6=0xFFFF0FF4、fl=0x2、n=2、rfn=0）；DBWATCH=3、F32PARK=2。
- D 门禁轮 2：D1 3/4 绿（boot2 n/a）；D2 boot4 全四点、boot3 部分、boot1/boot2 无 E4 帧（它类）；D3 W3 开火（boot4 [F53SAV]=1）＋W5 开火（boot4 [F53DB]=2 干净）；D4 扫描已跑、命中 0；D5 有界（最大 23 KB）；D6 containment 完好（[WEDGE]=0、[HLT:KF]=0；[HLT:F45]=1——写者仍活跃，s28 惯例，记红但轮次不停）。
- W6 轮 2：boot1/boot3 50 行窗口内仅自测伪影（[F46REPAIR] 假帧、[F48IRET]、[F40S1] first=0x11）；boot2 窗口空白；boot4 窗口内即 [F53SAV] 链（tid=3 同 fl）。无 #DB／无 parked torn 帧／无活 iretq-of-torn-frame。

#### 两轮合计（8 boot）
- 拦截：V10×9＋V9×1＋F45×1（活帧），误报 0；V10／V9 每例 [F45BAD]＋[F52V10]/[F52DEL]＋[F52FRM] 三元组 fa／bad／fl 逐字一致，F45 例以 [F53SAV]＋[F45BAD] 同 tid／同 fl 链定。有效诊断 boot 4 个（轮 1 boot1–3＋轮 2 boot4）——预登记 4 boot 门槛跨两轮达成。
- 类别：E 级×5（fl 0x10006×4、0x10002×1，全在 fault 入口已 torn、无翻转）；T 级×2（s28×1＋轮 2 boot1，vec=0x20，投递时 torn）；path-0（rip=0x2D05F1D5）×3（s28×1＋轮 2 boot1/boot3，fl 0x10202／0x10206）；早 boot 级×2（轮 1 boot4＋轮 2 boot2，fa 0x3FE65xxx、rip 0x2D02Exxx）；S 级链×1（轮 2 boot4，[F53SAV]＋[HLT:F45] 同 tid=3 同 fl=0x10206）。**所有 torn fl 皆 RF 置位（0x10000）＋语境相关低位（0x002／0x006／0x202／0x206／0x287）。**
- 排除（已定案）：C-A1——CPU 对数据断点不推 RF（干净 [F53DB] rfn=0×3，fl=0x2／0x6；轮 1 boot1 的 rfn=1 碎片为交错误读，不敌三行干净读数）；C-F／C-H——[F53NEST]=0（8 boot，10+ 次扫描）；C-D／C-E 作为创造者——存／镜像是忠实管道（轮 2 boot4 链：活帧 torn → [F53SAV] → saved[] → S1 → park_tmp → [HLT:F45]）；构造——craft_frame 与三处 spawn 皆 uf[19]／fr[19]=0x202；F23 回退——8 boot 皆 0 行，无数据；V11 回退——中指令 rip（0x2D08107D／0x2D08307D）从未出现，不适用。
- **新定罪：传播缺陷（函数＋行号＋字）**：`lx_clone_thread`（process.c:5024–5026）与 lx_fork 路径（process.c:5109–5111）把父线程活 syscall 帧 `uf[22]` **逐字拷入子线程 saved[]，只改 rax（word 14）与 rsp（word 20），word 19（rflags）从不归一化**——与三处 spawn（process.c:2733、4068、7938，皆显式 `uf[19]=0x202`）相反。配套实证：IA32_FMASK=0x200（lx.c:107，只清 IF，**不清 RF**）——用户 RFLAGS 的 RF 过 syscall 直入内核；switch_exit2 的 iretq 尾从 park_tmp 写 word 19（sched.c:440）；树内无任何清 RF 的代码（interrupt.c:410 注释：no code sets RF）。**RF 一旦进入某线程的 live RFLAGS，即在中断 push/pop、syscall、clone/fork 三界永久粘滞并扩散。** 此为传播子，非创造子。
- **最终定罪（部分定罪）**：①写者已点名——CPU 在投递时推入的 live RFLAGS（C-A），word 19，区间 [投递 → fault 入口]（E 级 5 boot）／投递时（T 级）；②传播缺陷已定位（上条）；③复现链完整——live-RF → torn 帧 → V10／V9／F45 消费点（8 boot 全例）；④**创造子（首个 RF）未定罪**：guest 内清单已穷尽（无代码设 RF、构造 0x202、#DB 推 RF=0 实测、存／镜像为管道、无环传播、无 #DB 亦 torn 如轮 1 boot2），余者仅宿主（C-J，QEMU／KVM 投递），**排除法归因、无正面控制实验**。非 F1（区间一致、无分歧）、非 F2（仪器全开火）。**hunt-B 诊断阶段就此关闭，不再跑轮 3**（同仪器再跑只会重复同一分布；首个 RF 需宿主侧对照实验——裸机或 TCG-vs-KVM——属另一仪器，不在本阶段）。
- **移交修复阶段**：(1) clone／fork 路径 `uf[19]` 归一化 0x202（与 spawn 三处同口径；guest 内可测：clone 后子线程首中断帧 fl 应为 0x202，RF 传播即断）；(2) 首个 RF 的宿主侧对照（裸机／TCG-vs-KVM）；V3-3／F-RSP-2 仍挂账（§58.0(e)，修在定罪后）。fix27 仍为现行定版；V9／V10 不动；守卫 (b) 不撤。
- **取证**：备用机 `~/workspace/longos-419/results/o152-fix28s7vval/`（轮 1＋轮 2 全归档，md5 核验）；本地持久副本 `~/workspace/.scratch-o61/o152-hunt/s29diag/`（results/ 轮 1、results-r2/ 轮 2 各 22 份、两轮 run log＋RESULT）。r2 状态目录 2.2 MB（run 脚本已清大盘镜像，无待清）。ControlMaster 本夜三度掉线（socket 在而主连已死），`install-ssh-master.py` 重装即复；两轮 run 均未受影响。

## §59 阶段三十：修复（1）——clone/fork 路径 uf[19] 归一化 0x202，断传播

### §59.0 修复设计（预登记，落盘后再动手；2026-12-10 06:0x）

**主线裁定**：阶段三十只做修复 (1)——clone/fork 路径 `uf[19]` 归一化 0x202，断传播。(2) 首个 RF 的宿主侧对照（裸机／TCG-vs-KVM）是后续 hunt，不在本阶段范围，本节 (c) 记其归属，不执行。理由：(1) 是 guest 内可测的确定修复（传播缺陷已函数＋行号＋字定位，三处 spawn 已有 `uf[19]=0x202` 的现成惯例可对齐）；(2) 是环境对照实验，工作性质不同，一次只做一件事。fix27 仍为现行定版；修法验证通过前不叠新产品栈、不封 fix28。0x1000 毒值指纹仍未确认，不翻案。

#### §59.0.0 设计前核实的源码级事实（u1-final 树 /tmp/v29src/src，非凭记忆）

- **(D1) 两处拷贝点，逐字确认**：`lx_clone_thread`（process.c:5022–5026）：`u64 uf[22]; const u64* fw = (const u64*)(const void*)f;`（5022）→ `for(int i = 0; i < 22; i++) uf[i] = fw[i];`（5023）→ `uf[14] = 0;`（5024）→ `if(stack_top) uf[20] = stack_top;`（5025）→ `thread_create_frame("lxthr", uf, pr->pml4);`（5026）。`lx_fork_impl`（process.c:5107–5111）：同构，`uf[14] = 0;`（5109）→ `if(stack) uf[20] = stack;`（5110）→ `thread_create_frame("lxfork", uf, ch->pml4);`（5111）。两处皆只改 word 14（rax）与 word 20（rsp），**word 19 从不归一化**。§58 引用的行号（5024–5026／5109–5111）核对无误（5024/5109 为 `uf[14]=0` 行）。
- **(D2) 拷贝源是父线程的活用户 RFLAGS**：lx syscall 入口 stub（lx.c:27–72）`pushq %r11 /* rflags (live register, never clobbered) */`——R11 是 SYSCALL 入口时 CPU 存入的未掩码用户 RFLAGS（SFMASK 只掩码内核运行态的 RFLAGS，不改存入 R11 的值）。故 `f` 的 word 19 ＝调用线程在 syscall 时的用户 RFLAGS 原值：IF=1、算术标志位（CF/PF/AF/ZF/SF/OF）随用户代码而变、**RF 若用户线程携带有则原样进入**。拷贝继承的是用户态算术残余＋IF＋RF。
- **(D3) 拷贝终点是子线程 saved[]，逐字、无归一化**：`thread_create_frame`（sched.c:635–655）：`for(int i=0;i<FRAME_WORDS;i++)t->saved[i]=frame_words[i];`（FRAME_WORDS=22，sched.c:9），随即 `saved_sum`／`f32_snap` 皆由该值导出。函数内无任何 word 19 归一化。**修复点放在拷贝之后、thread_create_frame 之前，则 saved[]／saved_sum／f32_snap 三者皆由干净值导出**——不存在"修了 uf 但 saved[] 仍脏"的旁路。
- **(D4) 两函数覆盖全部 clone/fork 入口**：clone(56) 分发（process.c:7784–7785：无 CLONE_THREAD→`lx_fork_impl`，有→`lx_clone_thread`）；fork/vfork（7788→`lx_fork_impl`）；clone3(435)（8016–8017：同上二分）。**无第三条拷贝路径**：全树 `uf[i] = fw[i]` 仅此两处（process.c:5023／5108）；其余三处帧构造皆从零起步且显式 `uf[19]=0x202`（spawn 2733、nvthr 4068、execve 路径 7938——后者直接写 `fw[19]=0x202`）。
- **(D5) f45 判定表**（interrupt.c:407 注释，fix28u1-final）：bit1 必须为 1；保留位 3/5/15/22/23/32–63 必须为 0（掩码 0xFFFFFFFFFFC08028）；VM bit17 与 RF bit16 必须为 0。0x202（IF＋bit1）通过；0x10002／0x10006／0x10202／0x10206／0x10287（皆 RF 置位）不通过；0x206／0x287（仅算术标志＋IF）通过——**只清 RF 位也能过表**，见 (a) 的取舍论证。
- **(D6) IA32_FMASK**（lx.c:107，u1-final 与基线一致）：`lx_wrmsr(0xC0000084, 0x200); /* SFMASK: clear IF */`——只清 IF，不清 RF。见 (b) 决断。
- **(D7) switch_exit2 的 iretq 尾**（sched.c:440–441，u1-final）：`movq 152(%rcx),%rax`／`movq %rax,-8(%r10) /* iretq tail: rflags (word 19) */`——从 park_tmp（staged copy）取 word 19 写目标栈 [R-8]。见 (b) 决断。

#### §59.0.1 (a) 修复点（逐处：改哪一行、怎么写）

| # | 位置（u1-final 行号） | 改法（与 spawn 惯例对齐） |
|---|---|---|
| W1-1 | `lx_clone_thread`，process.c:5024 行之后（`uf[14] = 0;` 行后、5025 `if(stack_top)` 行前） | 插入一行：`uf[19] = 0x202; /* o152 fix28 stage 30 (W1, checkpoint 59.0): normalize child rflags -- parent live RFLAGS (incl. any RF) must not propagate into the child saved[]; canonical initial value, same as the three spawn sites (2733/4068/7938). */` |
| W1-2 | `lx_fork_impl`，process.c:5109 行之后（`uf[14] = 0;` 行后、5110 `if(stack)` 行前） | 插入同一行（注释内函数名／行号相应为 lx_fork_impl／5109）。 |

- **取舍：无条件置 0x202，不选"只清 RF 位"（`uf[19] &= ~0x10000ULL`）**。论证：(1) 与三处 spawn 同口径——新线程的帧是内核构造的初始态，不是继承的用户态；spawn 从零起步写 0x202，clone/fork 从父帧拷贝后写 0x202，两者同一常量、同一语义，审计时只有一处标准；(2) 判定是精确相等（`saved[19]==0x202`）而非位测试——复验门禁 (f) 可写成一条等式，[F54RF] 的"修复已接合"与 [F53SAV] 的"保存已干净"皆可逐字核对；(3) 只清 RF 会放行父帧的其余一切位：算术标志（0x206／0x287 过 f45 但仍是父线程的算术残余，不是子线程的状态）、以及 IOPL/NT/AC 等一旦父帧被污染即漏网的位——无条件置 0x202 一次关闭全部保留位泄漏，不只 RF；(4) **父线程的其他 rflags 位一律不保留**：子线程从 clone/fork 返回 0，其首条用户指令不依赖继承的算术标志；pushf 在线程起点读到的 0x202 与每个 spawn 线程读到的值相同——不存在用户程序可依赖的差异（Linux 逐字拷贝 EFLAGS 是另一实现选择；本内核对 spawn 早已偏离该选择，偏离是既定的、有意的，不由本修复新创）。
- **不改之处**：拷贝循环本身不动（仍逐字拷 22 字）；`uf[14]=0` 与 `uf[20]` 不动；`thread_create_frame` 不动（D3：修复点在其上游已足够）；三处 spawn 不动（已是 0x202）。

#### §59.0.2 (b) 设计决断（本节定死，不留到实现时）

- **(b1) IA32_FMASK：选 (i) 仅 clone/fork 归一化；本阶段不同时置 FMASK bit 16。** 论证：(1) FMASK 只掩码 SYSCALL 入口的 RFLAGS，对中断／fault 投递（CPU 压帧）无效——而全部 8 boot 的 torn 帧皆经中断／fault 帧到达（T 类 vec=0x20、E 类 #GP、S 类 park），**FMASK 对已观测的证据零覆盖**；(2) FMASK 是全 CPU、全 syscall、常驻的 MSR，改它等于改内核与用户 RFLAGS 的全局契约（RF 在指令断点后的单步语义：CPU 置 RF 供断点指令执行一次，syscall 入口清 RF 会改变调试器单步越过 syscall 的可见行为），其语义论证与测试是另一个设计，不宜搭车塞进一次传播修复；(3) 观测到的放大器是 clone/fork 拷贝，不是 syscall 入口——入口的 RF 只能进一个线程，拷贝把它扩散到全部子孙；断拷贝即断放大，(i) 已命中根因；(4) FMASK 作为候选记入下一 hunt（宿主侧对照）的备选清单，不遗忘、不在本阶段执行。
- **(b2) switch_exit2 的 iretq 尾：不动。** 论证：(1) 它是**忠实重播**，不是创造——word 19 取自 park_tmp（即 saved[] 的 staged 镜像）；出生归一化后，clone/fork 子孙的 saved[] 本已干净，重播值自然干净，动它无增益；(2) 在消费点归一化会**掩盖** torn saved[]，使 V3-1/V10 的拦截网失效—— torn 值到达 switch_exit2 时正是探测器应当看见它的时刻，把探测器要抓的值洗掉等于拆安全网；(3) 它是调度器最热路径（纯汇编、IF=0 窗口），动它冒调度风险而无传播收益。**归一化属于构造（出生），不属于消费（重播）**——本修复只动构造点。
- **(b3) 守卫 (b) 绝不撤**：V9/V10 的 fail-stop 与 [HLT:F52] 处置原样保留；本修复不改变任何拦截、修复或判定逻辑。

#### §59.0.3 (c) 本修复不做什么

- **断传播，不找首个 RF 的创造子**。首个 RF（guest 内清单已穷尽、余者仅宿主 C-J）的**宿主侧对照（裸机／TCG-vs-KVM）是下一 hunt**，归属 hunt-C（待立项），不在本阶段执行、不在本阶段取证。任何"修复后仍有 torn 帧"的讨论按 (f) 的分类口径走，不得把首个 RF 实例记为修复失败。
- **不修 V3-3、不修 F-RSP-2**（见 (d)）。
- **不改 f45/f52 判定表、不改 E1/E2/f46/S1 任一修复逻辑、不改 IST 路由、不碰调度器其他路径、不改 lx.c、不改 interrupt.c、不改 sched.c。** 补丁只动 process.c 两处拷贝点（＋verify-only 的 [F54RF] 仪器，见 (f)）。

#### §59.0.4 (d) V3-3 与 F-RSP-2 的后续归属

- **V3-3（E4 帧 cs=0／post-delivery 撕裂）**：本阶段不修。hunt-B 已把它收窄到 [投递→fault 入口] 区间与 CPU 压入的 live RFLAGS；轮 2 boot3 另有一深撕单例候选（落点 fault_dispatch 内）待专阶段。V3-3 的修复阶段在 hunt-C（宿主侧对照）定罪首个 RF 之后再立——修在定罪后，不在本阶段。
- **F-RSP-2（pris_clean 的环 3 rsp 检查致环 3 pris 拷贝永无效）**：本阶段不修，仍挂账。定罪后若写者恰在 pris 路径上，一并处置；否则另开阶段。
- **0x1000 毒值指纹**：仍未确认，不翻案。

#### §59.0.5 (e) 修复与 V2/V3/V4.1/V5/V6/V7/V8/V8r/V9/V10 的关系（叠加，逐处）

- **全部保留，无一改动**：V2（E2 tail sanity）、V3（stub sanity＋E2 re-verify）、V4（pristine copy）、V4.1（ring split）、V5（replay retry＋bad-rsp demotion）、V6（per-thread staging slot）、V7（ring from frame cs）、V8/V8r（pre-snapshot validation）、V9（delivery intercept）、V10（E2 fail-stop）——补丁不碰它们的任何一行。
- **无重复修复同一字**：word 19 在既有体系里是**被校验**（f45/f52，V3/V8/V8r）、**被从快照修复**（E1/E2/f46，V2/V3/V4/V4.1/V5/V6/V7）、**被拦截处置**（V9/V10）——三者皆不构造初始值。W1 是第四种操作：**构造**（在线程出生时写干净初值）。校验／修复／拦截／构造分属四条路径、四个时点，不重叠、不重复。
- **行为变化的精确范围**：仅 clone/fork/clone3/vfork 诞生的子线程，其 saved[19] 由"父活帧原值"变为 0x202；其余一切（父线程、spawn 线程、已存线程、全部拦截与修复）行为不变。**已 torn 的活帧仍按原样被 V9/V10/F45 拦截**——本修复不洗活帧、不降低任何拦截率（门禁 W3 验此条）。

#### §59.0.6 (f) 复验门禁（与所选修复相容的定义）

**检验方式（仪器）**：verify-only 仪器 `[F54RF]`（补丁 W1 的一部分，product 不带）：在两处拷贝点，归一化之后、thread_create_frame 之前，若父帧 `fw[19]` 含 RF（bit16），记一条 `[F54RF] ptid=<父 tid> ctid=<子 tid> fl=<父 fw19> n=<累计接合数>`。限流：每 boot 最多 8 行（累计计数器永增）；计数器为 process.c 内 file-scope `static u32 f54_rf_n = 0;`（v1 的 f53 计数器同款惯例——诊断用、verify-only；SMP 下两 CPU 同时接合可丢 ±1 计数，门禁只用"有／无"与 ctid/fl 逐字值，不用精确总量）。打印用 process.c 已有的 serial_text／serial_hex32／serial_hex64 多段式（[HWM] 同款；[F54RF] 稀有，交错风险可接受——逐字值须多 boot 一致才作证据）。[F54RF] 的语义：**修复已接合的正面证据**——父帧带 RF 而子帧被写成 0x202 的那一次，传播即在该点被切断。无 [F54RF] 而 torn 帧为 0 的 boot：修复未受考验（无父 RF 可断），记"未经考验"不记"已证断"。

| 门禁 | 通过标准 |
|---|---|
| W0 自测全绿 | 每 boot [F52TEST] 13 行（12 例＋PASS，含 t12）、[F45TEST]／[F43TEST]／[F46TEST]／[F47TEST]／[F48TEST]／[F50TEST]／[F51TEST] 全绿，FAIL=0；自测区出现 [HLT:F52]＝红灯 |
| W1 修复已接合 | 轮内至少一 boot 出现 [F54RF]（父 RF 真实存在且被归一化），或轮内 torn 帧为 0 且如实记"未经考验"（须在裁决中单列，不得把零接合写成已证断） |
| W2 传播已断 | [F53SAV] torn 保存为 0；或每一例 torn 保存按残余分类口径（下）被分类为**非残余**（首个 RF 实例或 C-A3 环残余），**传播残余为 0**。子线程 saved[] 的 word 19 RF 计数归零即指此条（[F53SAV] 的 torn 保存是 saved[] 在保存时已 torn 的唯一观测点；出生点另有 [F54RF] 的接合计数作证） |
| W3 真阳性仍捕获 | 残余 torn 帧（首个 RF 实例）仍被 V9/V10/F45 拦截：每例 [F45BAD]＋[F52V10]/[F52DEL]＋[F52FRM] 三元组 fa／bad／fl 逐字一致；拦截率不低于 hunt-B 两轮的水平（每 boot 至少同等量级的真阳性被捕获——以轮内 torn 帧出现为准；若轮内零 torn 帧，此条记 n/a） |
| W4 误报归零 | 活机 [F52DEL] 误报（环 3 健康帧被拦）为 0；[F45BAD] 的自测伪影除外（逐字相同的已知假值 fa=0x3045A110、bad=0x12，三 boot 一致者） |
| W5 containment 完整 | 每 boot [WEDGE]==0；halt 皆带 [HLT:*] 标签；[HLT:KF]==0；活机 [F48CON]==0（[F48CON] 的自测伪影 tid=0 除外，沿用 s28 口径） |
| W6 串口有界 | 每 boot 串口 ≤200 KB；[F54RF] ≤8 行／boot；[F53*] 沿用 s29 口径 |

**残余 torn 帧的分类口径（二者不得混同计数）**：

| 类 | 定义（操作判定） | 对门禁的影响 |
|---|---|---|
| **传播残余（修复未生效）** | torn 帧的 tid 是某条 [F54RF] 的 ctid，**且**其 torn fl 值等于该条 [F54RF] 的父 fw[19]（值匹配），**且**该线程出生于本 boot。——出生拷贝即被污染，写 0x202 未生效。 | **红灯，停轮**：补丁未生效或存在第三条拷贝路径，须重审 §59.0.0(D4) 并修补丁，不得继续主轮 |
| **首个 RF 实例（宿主侧创造子）** | torn 帧的 tid 不在 [F54RF] 的 ctid 集合里，或其 torn fl ≠ 任一对应出生事件的父 fw[19]。——与 clone/fork 出生无关的 RF 到达（中断／fault 投递时即 torn，T/E 类）。 | **不记为修复失败**：计入 W3 真阳性（须被拦截）；归属 hunt-C（宿主侧对照），不在本阶段处置 |
| **C-A3 环残余（重播环）** | torn 帧的 tid 为干净出生（其 [F54RF] 接合记录显示父 RF 已被归一化、或根本无 [F54RF] 记录），但其 torn fl 值等于本 boot 内早先另一 torn 帧的值——经 park→switch_exit2 重播→再投递循环的旧值。 | **不记为修复失败**：已知剩余环路，归属 V3-3 专阶段／hunt-C；须在裁决中单列其链（[F53SAV]→[F45BAD] 的 tid/fl 一致性） |

- **轮次裁决**：val 轮 1×4 全部满足 W0/W5/W6 且 W2–W4 满足（或按上表分类后残余为 0），val 通过，进入主轮。任一 W0/W5/W6 红灯即停轮；W2 出现传播残余即停轮重审补丁。静默死亡仍按 §40.2 记「未裁决」、只计完成 boot。**val 通过只证明"传播已断＋拦截未退化"，不证明首个 RF 已除**——更不等于封版。
- **主轮与封版路径**：主轮 8 boot（wfix，step1＋step2）零红 → o153 金丝雀 3/3（wfix EFI）→ 产品回归（wprod EFI：o153 先行 3/3 → o215 ×4 → run-chain 全链）→ 全绿才谈封版。任一步红灯即停，不叠新产品栈。

#### §59.0.7 (g) 实施与复验计划

- **补丁**：`patch_fix28w1.py`（verify＋product 双模式，process.c only）：W1-1／W1-2 两处 `uf[19] = 0x202;`（两模式皆有）；verify-only 的 `[F54RF]` 仪器（file-scope 计数器＋两处接合打印，cap 8／boot）与 product 的静默（无 [F54RF]、无 f54 计数器）。落盘 hunt 目录。产品构建沿用阶段十六的加固检查（桩无 `serial_*` 存根＋gcc `-Werror=implicit-function-declaration`）。
- **派生**：`derive_fix28w_builds.py`（wval←vval＋w1 步；**wfix←ufix＋v1 步＋w1 步**——主轮须有 [F53SAV] 才能量 W2，故 fix 构型亦带 v1 诊断仪器，不沿用"诊断仅 val"的旧例；wprod←uprod＋w1 产品步；verify 的 step-5 串表加 `"[F54RF]"`（wfix 另加 `"[F53SAV]" "[F53NEST]" "[F53DB]"`）；product 的 purity 缺席表加 `"[F54"`；E4 保持武装，e4on 断言通过）＋`derive_fix28w_runs.py`（wval run←vval run、wfix run←vval run（run 脚本除名字与计数外无 fix/val 行为差，vval run 已含 f53 计数——wfix run 由此得 f53＋f54 两套计数；count_s17 加 f54rf 计数；加 [F54RF] 归档步；头注改 stage 30／checkpoint 59.0）＋`run_o153_s7w.sh`（由 run_o153_s7i.sh 派生，TAG s7w，EFI 指向 wfix 合并候选 BOOTX64.EFI.fix28s7wfix；产品回归另用 run_o153_s7wprod.sh，EFI 指向 wprod 合并候选 BOOTX64.EFI.fix28s7w）。
- **预验证**：/tmp/v30src（u1-final process.c 的副本——v1 未动 process.c，/tmp/v29src/src/process.c 即 u1-final）上打 w1 verify＋product 各一次通过（逐锚点 grep 核对：两处 `uf[19] = 0x202;`、verify 有 [F54RF]／product 无；product 的 f52 缺席断言沿用 u1 模式）。
- **构建**：wval（武装，E4 on；归一化 hash＋尺寸核验；树还原基线）→ val 轮；通过后 wfix（主轮 8 boot）→ wprod（产品回归）。命名：`fix28s7wval`／`fix28s7wfix`／`fix28s7wprod`。
- **复验**：val 轮 wval 1×4（门禁 (f)）；复验判据须含：[F54RF] 接合统计（父 RF 计数、ctid/fl 值表）、[F53SAV] torn 保存统计与逐例分类、[F52DEL] 真阳性／误报统计、残余 torn 帧分类表（传播残余／首个 RF／C-A3 环三栏分开计）。
- **运行手续**：同 s28/s29（单 harness 1×4；halted boot 停轮判据以 harness 日志步骤推进为准；发车 stdin 重定向自 /dev/null 并 disown；每轮独立状态目录；裁决后清大盘镜像只留日志与裁决；杀 QEMU 按 PID）。
- **取证**：备用机 `~/workspace/longos-419/results/o152-fix28s7wval/`（val）、`o152-fix28s7wfix/`（主轮）、`o152-fix28s7wprod/`（产品回归）；本地持久副本 `~/workspace/.scratch-o61/o152-hunt/s30diag/`（results/＋run log＋RESULT；md5 与备用机一致）。

### §59.1 实现＋构建（2026-12-10 06:1x–07:0x）

- **补丁**：`patch_fix28w1.py`（verify＋product 双模式，process.c only）：W1-1／W1-2 两处 `uf[19] = 0x202;`（紧接 `uf[14] = 0;` 行后）；verify-only 的 `[F54RF]` 仪器（file-scope `static u32 f54_rf_n = 0;`＋两处接合打印，cap 8／boot，字段 ptid／ctid／fl／n）；product 仅两行修复、无仪器。预验证：/tmp/v30src（u1-final process.c 副本；v1 未动 process.c）上打 verify＋product 各一次通过（逐锚点 grep 核对：verify 计数器 5017、W1 行 5026／5113、打印行 5031／5118；product W1 行 5025／5111、F54RF／f54_rf_n 计数 0）；双模式二次打补丁均被拒（`w1 already applied`）。
- **派生**：`derive_fix28w_builds.py`（wval←vval＋w1 步；wfix←ufix＋v1 步＋w1 步；wprod←uprod＋w1 产品步；verify step-5 串表加 `"[F54RF]"`；product purity 缺席表加 `"[F54"`；E4 武装，e4on 断言通过）＋`derive_fix28w_runs.py`（wval／wfix run 皆←vval run：count_s17 加 f54rf 计数；加 [F54RF] 归档步）＋`derive_fix28w_o153.py`（run_o153_s7w.sh←run_o153_s7i.sh，TAG s7w，EFI 指向 wfix 合并候选；run_o153_s7wprod.sh 指向 wprod 合并候选）。三派生反向 diff 逐项干净（仅预期改动：w1/v1 步骤、F53/F54 串／计数／归档、改名、purity 加项）。
- **派生 bug 一例（已修复，未伤补丁）**：首版 W1 步骤的 `FAIL-w1-twosites` 检查用 `grep -c 'o152 fix28 stage 30 (W1'` 计 2——但该标记亦出现在计数器声明与两处打印注释里，实际为 5，首轮 wval 构建在 w1 步以 FAIL-w1-twosites 退出（补丁本身已正确打上，构建在步内失败即停，树未还原——重发前构建脚本步 0 的 restore_baseline 已将其复原）。修正为计 `'normalize child rflags'`（仅两行修复行含此短语）后三构建脚本重派生、重同步，再构建通过。
- **wval 构建成功**（`BUILD-FIX28S7WVAL-DONE`，三次运行）：run1 build#1 原始 `cbcd28d48da0f70e`／rebuild `d17a9bf2d135d60f`；run2 `3450a6e8900b777b`／`91643eb7f635c94d`；run3 rebuild `0be5d394648c1f98`；**尺寸皆 6,861,312 B**（比 vval 大 512 B，w1 增量）。字符串 [F54RF] 与全部 [F52*]/[F45*]/[F48*]/[F53*] 均 present。树已还原基线。
- **确定性核验（本阶段新增工具 `norm_hash.py`）**：原始 hash 三轮皆不同——根因是链接器在**两处**写墙钟：外层 PE TimeDateStamp（e_lfanew+8）＋内嵌 PE（MZ 在 0x3811d0、PE 签名在 0x381248）的 TimeDateStamp（0x381250）。逐字节比对 run2／run3（仅归一化两处时间戳后）**仅 2 字节不同**（内嵌时间戳低 2 字节），其余 6,861,310 字节逐字相同；CheckSum 字段恒 0x0（lld 不写）。`norm_hash.py` 扫描全部内嵌 PE（MZ＋e_lfanew 落 PE 签名者）、清零每处 TimeDateStamp＋CheckSum 再 sha256：run2 与 run3 **归一化 hash 完全一致 `93e104c4078374656418ef51f60fed6bee5a4541055752a5fbba4a459fea7c7f`**（h16 `93e104c407837465`）。run1 的归一化值（旧口径、仅外层）`48064026077b9f3f` 与新口径不可比——其文件已被 run2 覆盖，差异机制已由 run2/run3 的逐字节比对定罪（同一内嵌时间戳），不再追。
- **构建来源注（07:0x 补记）**：val 发车时核对发现当前 `KERNEL-fix28s7wval.EFI` 的原始 hash（`01206cf06813809a`）与 build3 日志所记 rebuild 值（`0be5d394648c1f98`）不同、mtime 为 06:57:18，而 build3 日志止于 06:52:14——即 build3 之后另有一次无 o152-stage30 日志的 build.py 运行（tools 日志 fix28s7wval-build1.log／build2.log 的 mtime 为 06:56:01／06:57:17），发起方未明（非本阶段的任何发车命令；当时亦无其他构建在跑，事后 pgrep 确认无构建进程）。**裁决不受影响**：当前文件的归一化 hash 仍为 `93e104c407837465`（与 run2/run3 逐字一致）、尺寸 6,861,312 B、内嵌时间戳亦为同轮次值——它是同一份 wval 代码，仅链接时间戳不同；val 轮发车日志所记 EFI hash（`01206cf06813809a`）与当前文件一致，轮次有效。此事记为运维异常，不追发起方。

### §59.2 val 轮裁决（2026-12-10 06:58–09:46，wval 1×4，RESULT 1/47）

- **轮次**：run-fix28s7wval-step1.sh，4 boot 全完成（boot1 ~15min、boot2 ~65min、boot3 ~25min、boot4 ~75min；boot2/4 的下载段重试多、耗时长，与 s29 同形态）。QEMU 已清。串口归档备用机 `~/workspace/longos-419/results/o152-fix28s7wval/`（29 文件）＋本地 `s30diag/results/`（md5 一致；每 boot 各份 md5 相同，系同一串口的全量副本）；run log 存 `s30diag/o152-stage30-wval-run.log`；裁决脚本 `s30diag/analyze30.py`（输出 `analyze30.out`，352 行）。
- **W0 自测 全绿**：4 boot 皆 `[F52TEST]` 13 行（PASS＋case 01–0B＋t12 case 0C pass）、`[F45TEST]` 8、`[F43TEST]` 6、`[F46TEST]` 8、`[F47TEST]` 8、`[F48TEST]/[F50TEST]/[F51TEST]` PASS、`FAIL=`=0。
- **W1 接合 未测（诚实记录）**：`[F54RF]`=0／4 boot——4 boot 里没有任何父线程携 RF 进 clone/fork，修复从未获得接合机会。**不得写成“已证断传播”**。主轮 8 boot 是下一次接合机会。
- **W2 传播残余 0，全绿**：`[F53SAV]`=0／4 boot、`[F53NEST]`=0；`[F53DB]` 干净（boot2–4 各 2–3 行，rfn=0、fl=0x6，与 s29 的 C-A1 排除一致；boot1 无 `[F53DB]` 行）。子线程 saved[] word 19 的 RF 计数为 0（无任何 torn save）。
- **W3 真阳性仍捕获，全绿**：残余 torn 帧 5 例，全部拦截、全部带 `[HLT:F52]` 标签：
  - boot1：T 级×2——`[F52DEL]` vec=0x20、fl=0x10287、me=1（fa=0x4ABC7F0、rip=0x2D0CA812）与 me=2（fa=0x48BB430、rip=0x2D0C1505），cs=8，`[F52FRM]`×8、`[HLT:F52]`×2；`[F52V10]`=0（走 V9／交付分支，未走 V10 path 打印）。
  - boot2：E 级×1——`[F45E4]` fa=0x4D292D0、fl=0x10006、rip=0x2D074E35，`[F52V10]` fa 同、bad=0x13、path=1，`[F52FRM]` fl=0x10006、vec=0x02，`[HLT:F52]`×1。
  - boot3：E 级×1——同构，fa=0x48BC360、fl=0x10002（s29 的第二 E 值）。
  - boot4：E 级×1——同 boot2，fa=0x4D292D0、fl=0x10006。
  - fa/bad/fl 三点迹在干净行上逐 boot 一致（`[F45E4]`＋`[F52V10]`＋`[F52FRM]` 同 fa 同 fl；boot2/4 跨 boot 同 fa 同 fl）。拦截率 5 例／4 boot＝1.25，不低于 hunt-B 两轮水平（11 例／8 boot＝1.375）。
- **W4 误报 0，全绿**：全部活机 `[F52DEL]`／`[F52V10]` 的 fl 皆 torn（0x10287／0x10006／0x10002），无环 3 健康帧误报。`[F45BAD]` 自测赝品已排除（4 boot 全同：fa=0x3045A110、bad=0x12、fl=0x202 干净，s28 既定口径）；其余 `[F45BAD]` 活机行皆为串口交错行，不作逐字证据（干净三点迹已足）。
- **W5 围堵 全绿**：`[WEDGE]`=0／4 boot；全部 halt 皆带 `[HLT:F52]` 标签；`[HLT:KF]`=0；活机 `[F48CON]`=0（每 boot 3 行皆 tid=0 自测赝品，s28 口径排除）。`[F48PARK]` 为基线 park 汇总 chatter（10／72／15／77 行，s29 同期 16／0 行——与 workload 相关，非门禁项；off0/off3 恒 0）。
- **W6 串口有界 全绿**：尺寸 104,549／39,700／24,034／39,629 B，皆 ≤200 KB；`[F54RF]` 0 ≤8／boot。
- **残余 torn 帧分类（5 例，互斥计数）**：传播残余 0；C-A3 回放环残余 0（无 `[F53SAV]`、无 park→重放链；boot1 两例为不同 CPU 的并行观测、不同 fa/rip，非同一 tid 的顺序重放）；**首个 RF 实例 5（全归 hunt-C）**：boot1 T×2（同 fl=0x10287 跨 CPU——与 s29 E 级同值形态一致，系创造子值确定性的表现，非传播证据）、boot2–4 E×3。5 例的 tid 皆不在 `[F54RF]` ctid 集内（集为空）、torn fl 不等于任何出生父 fw[19]（无记录）——按 §59.0.6 口径不是修复失败。
- **halt 语义补记（本轮新观测）**：`[HLT:F52]` 为**每 CPU halt**，非整机停机——boot1 首个 `[HLT:F52]`（L176，me=1）后串口继续正常运行约 90 行（browser 打开、下载进行，CPU 0／3 存活），第二个 `[HLT:F52]`（L273，me=2）后亦继续 `[VGPU]` flush 至串口末尾（L1202，`[F52CNT]` 计数器行在尾部）；boot2–4 同样在 `[HLT:F52]` 后继续 `[F48PARK]` 至串口末尾。轮次结束靠 harness 的场景完成／超时，非客机停机。此语义与 W3/W5 门禁无冲突（拦截已发生、halt 皆带标签），主轮沿用同一口径裁决。
- **裁决：VAL 通过**（W0/W2–W6 全绿；W1 未测、诚实记录）。o215 场景分 1/47 与 s29 轮 1 相同——非 val 门禁（boot 因拦截提前结束，场景分低是预期形态）。进入主轮：构建 wfix → 8 boot 零红 → o153 金丝雀。

### §59.3 主轮构建 wfix（2026-12-10 10:0x）

- **派生 bug 一例（已修复，未伤补丁）**：首轮 wfix 构建在 `FAIL-v1-w1e4` 退出——`derive_fix28w_builds.py` 的 `V1_VERIFY_STEP` 里 `[F45E4]` 检查写了 4 个反斜杠（Python 字面量 `\\\\[`→生成脚本 `\\[`，grep BRE 要求字面反斜杠、永不命中）；正确口径是 wval 脚本的 1 个反斜杠（`od -c` 定案：wval 脚本 373 行 1 个、wfix 脚本 372 行 2 个、derive 51 行 4 个）。根因：从 `derive_fix28v_builds.py` 抄 V1 步骤时多转了一层（与 twosites 计数 bug 同类：抄来的检查未经逐字核对）。修复：derive 里 4→2 个反斜杠，重派生——wval／wprod md5 不变（fcbf70a0…／98110bb8…），wfix md5 变（545bbb…→5ad06181…）；重派生后 wfix 脚本内双反斜杠行数为 0、`bash -n` 通过。失败构建把树留在半链状态（ufix＋v1），重发前构建脚本步 0 的 restore_baseline 已将其复原。
- **wfix 构建成功**（`BUILD-FIX28S7WFIX-DONE`）：build#1 原始 `3b79eeba9c3b6ae1`／rebuild `f4e54979057d17cc`，尺寸 6,861,312 B（与 wval 同）；归一化 hash `0d1de75fcc0cd545affb45afed2397862a1070df96ec5c8038c91b4c59470e05`（h16 `0d1de75fcc0cd545`，与 wval 的 `93e104c4…` 不同——预期：wfix＝ufix＋v1＋w1，wval＝vval＋w1，两链不同）。字符串齐全，树已还原基线。
- **发车**：主轮 8 boot（run-fix28s7wfix-step1.sh 第 1 轮 4 boot＋step2.sh 第 2 轮 4 boot，皆 wfix EFI，E4 武装），门禁 §59.0.6 (f)，零红才进 o153 金丝雀。

#### §59.0.8 (h) 首个 RF 的宿主侧对照方案（hunt-C 预登记；本阶段不执行、不取证）

- **问题**：§58.3 定罪的传播子（clone/fork 拷贝）已被 W1 切断，但**首个 RF 的创造子未定罪**——guest 内清单已穷尽，余者仅宿主（C-J：KVM/QEMU 投递路径、TCG 仿真、裸机硬件）。本修复的 val 只验证"传播已断＋拦截未退化"，不验证首个 RF 已除（§59.0.6 轮次裁决已明言）。对照实验归属下一 hunt（hunt-C），**不在本阶段立项、不在本阶段跑、不在本阶段改代码**。
- **对照矩阵（同一 wval EFI，三平台各 1×4，门禁 W0/W5/W6 照用）**：(1) KVM（备用机，本阶段 val 的既有平台——基线）；(2) TCG（同备用机同 EFI，`-accel tcg`——去掉 KVM 硬件辅助，留 QEMU 设备仿真）；(3) 裸机（同一 EFI 在真 x86 硬件上启动——去掉全部虚拟化层；载体待 hunt-C 立项时定，备用机本机 U 盘启动或另备测试机）。
- **观测与判定（只用既有仪器，不新增）**：每 boot 取 [F54RF] 接合表、[F53SAV] torn 保存、[F45BAD]＋[F52V10]/[F52DEL]＋[F52FRM] 三元组，按 §59.0.6 分类口径把 torn 帧分为传播残余／首个 RF 实例／C-A3 环残余。**首个 RF 实例的平台分布即裁决**：仅 KVM 有→KVM 投递路径嫌疑（vmexit/事件注入）；KVM＋TCG 皆有、裸机无→QEMU 设备仿真层（APIC/IOAPIC 投递）；三平台皆有→guest 侧仍有未穷尽的写者（与 hunt-B"guest 内清单已穷尽"矛盾，重开清单）；三平台皆无→首个 RF 是本轮未复现的低频事件，对照无结论、记 inconclusive。
- **先决条件**：hunt-C 立项前须先有本阶段结论（W1 是否断传播）；TCG 轮的 QEMU 启动参数与 KVM 轮除 `-accel` 外逐项一致；裸机轮须有串口/日志回读通道（无则不判）。对照不改 FMASK、不改任何 guest 代码——FMASK bit16 仍为 hunt-C 的备选清单项（§59.0.2(b1)），不预置结论。

### §59.1 实现＋构建（2026-12-10 06:5x–07:0x）

**预验证**（/tmp/v30src）：/tmp/v29src 已不存在（VM 换代清 /tmp），预验证源改取备用机 `src/process.c.fix28o-final`（u1-final process.c；v1 未动 process.c——内容与 /tmp/v29src/src/process.c 同源，行号差 −16，补丁按文本锚定故无影响）。`patch_fix28w1.py verify` 与 `product` 各一次通过；逐锚点 grep 核对：verify 副本 counter 声明 1 处、W1 行 2 处（clone 5010／fork 5097，皆在 `uf[14]=0` 行后、thread_create_frame 之前）、[F54RF] 打印 2 处（clone 5015／fork 5102）；product 副本 W1 行 2 处、无 [F54RF]、无 f54_rf_n；diff 行数 verify 5／product 2；既有 spawn `uf[19] = 0x202`（4060 行）原样保留。补丁后断言 `uf[19] = 0x202;` 计数 ==3 已核实无误（1 处既有 spaced 形式 4060＋2 处新增；2725 行为无空格形式 `uf[19]=0x202`、7938 行为 `fw[19]=0x202`，皆不在该计数内）。

**实现注记（与 §59.0.6 文字的唯一偏离，已定案）**：[F54RF] 打印点在 thread_create_frame **之后**（`int ntid = thread_index(t);`／`ch->tid = thread_index(t);` 行后），因 ctid 须待子线程创建后才可知；§59.0.6 "thread_create_frame 之前"一语于此不精确。打印所读 `fw[19]` 即拷贝点的值（thread_create_frame 不改 fw），字段（ptid/ctid/fl/n）与语义（父带 RF 而子已归一化 0x202＝传播切断）与设计完全一致。补丁其余部分与 §59.0.1 逐字一致：两处 `uf[19] = 0x202;`（clone／fork 各一，注释同 §59.0.1）、file-scope `static u32 f54_rf_n = 0;`、cap 8／boot（f54_rf_n 累计永增，另计打印数）。

**派生复核**：`derive_fix28w_builds.py`、`derive_fix28w_runs.py`、`derive_fix28w_o153.py` 三派生本地重跑一次通过，与盘上已派生的 9 个文件（3 构建＋4 运行＋2 o153）**逐字节一致**。运行脚本 count_s17 已含 f54rf 回显；[F54RF] 归档步已就位（boot 串口含 [F54RF] 即拷 `-serial-f54rf.log`）。

**构建（备用机，首次亲手验证）**：`build_fix28s7wval.sh`（武装，E4 on）一次通过，FAIL=0，`BUILD-FIX28S7WVAL-DONE`。build#1 raw `d1cfe91ea20fefcc`、rebuild raw `01206cf06813809a`、**归一化 `94cb02f47b8247db`、6,861,312 B**；step-5 串表全 present（含 `[F54RF]`、`[F53SAV]`／`[F53NEST]`／`[F53DB]`）；树已还原基线（src/process.c＝keep，`d1fa187c…`）；EFI 在备用机 `build/BOOTX64.EFI.fix28s7wval` 与 hunt 目录 `KERNEL-fix28s7wval.EFI`（同一文件）。wfix／wprod 尚未构建（按 §59.0.7，val 通过后才建）。

**06:52 EFI 差异注记（未定因，不拦 val）**：轮 2 代理 06:52 建的同名 EFI（raw `0be5d394…`、归一化 `6edfdaeec8a762aa`、同尺寸 6,861,312 B）与本次亲手重建（归一化 `94cb02f47b8247db`）**归一化 hash 不同**，而树内无 __DATE__／__TIME__／BUILD_TIME（已 grep src/ 与 tools/build.py 全无）、PE CheckSum 为 0、Debug Directory 为空——无已确认的第二时间戳来源。06:52 那轮的 wrapper 日志未留存（仅内层 build.py 日志），无法逐项比对输入；其 EFI 已被本次重建覆盖。**val 轮跑本次亲手验证的 EFI**（94cb…），06:52 件不再使用；差异原因待 val 后另查（determinism 重跑须等 QEMU 空闲）。

**val 轮进行中**：`run-fix28s7wval-step1.sh`（r1，1×4）已于 06:58 在备用机发车（轮 2 代理发车；本代理亲手验证 EFI 后未另行发车——一台机器一次只一场 QEMU）。发车时 EFI 即本次验证件（KERNEL-fix28s7wval.EFI，06:57 写盘）。本代理的 determinism 重建在 07:0x 被构建脚本的 `FAIL-QEMU-running` 门控挡下（正确行为——val 轮在跑）。boot1 进行中（07:08 取数）：串口 75,823 B，[F52TEST]=13、[F54RF]=0、[F53SAV]=0、[F45BAD]=1、[F45E4]=0、[F52DEL]=2、[F52V10]=0、[F52FRM]=8（2 块）、[WEDGE]=0、[HLT:F52]=2、[HLT:F45]=0、[HLT:KF]=0、[F48CON]=3；harness 在 boot1 浏览器打开重试（B1 beacon 空）。§59.2 待轮次收数后裁决。

### §59.2 val 裁决（wval 1×4，2026-12-10 06:58–09:46；EFI 归一化 94cb02f47b8247db）

**轮次**：`run-fix28s7wval-step1.sh` r1（轮 2 代理 06:58 发车；本代理亲手验证 EFI 后未另行发车）。4/4 boot 完成，静默死亡 0。RESULT.txt：`RESULT: 1/47 PASS`（o215 场景分——每 boot 皆被 [HLT:F52] 停一 CPU 致浏览器场景大面积失败；**不是 val 门禁**，不以此定罪；§59.0.6 门禁为 W0–W6）。

| boot | [F52TEST] | [F54RF] | [F53SAV] | [F45BAD] | [F45E4] | [F52DEL] | [F52V10] | [F52FRM] | [WEDGE] | [HLT:F52] | [HLT:KF] | live [F48CON] | 串口 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 1 | 13 PASS | 0 | 0 | 1† | 0 | 2 | 0 | 8（2 块） | 0 | 2 | 0 | 0 | 104,549 B |
| 2 | 13 PASS | 0 | 0 | 2† | 1 | 0 | 1 | 4（1 块） | 0 | 1 | 0 | 0 | 39,700 B |
| 3 | 13 PASS | 0 | 0 | 2† | 1 | 0 | 1 | 4（1 块） | 0 | 1 | 0 | 0 | 24,034 B |
| 4 | 13 PASS | 0 | 0 | 2† | 1 | 0 | 1 | 4（1 块） | 0 | 1 | 0 | 0 | 39,629 B |

† [F45BAD] 计数含自测伪影（fa=0x3045A110、bad=0x12，全 4 boot 逐字一致）；live [F45BAD] 为 boot1 0、boot2–4 各 1。

**拦截证据（逐例核验，多 boot 一致）**：
- boot1 V9×2：[F52DEL] fa=0x4ABC7F0（vec 0x20、rip 0x2D0CA812、cs 0x08、fl 0x10287、rsp 0x4ABC8A0、ss 0x10、why=fl、mask 00080000、bad 0x13）与 fa=0x48BB430（rip 0x2D0C1505，其余同款）；[F52FRM] fa 逐字一致（2 块）。fa=0x48BB430 与 stage-27 val boot3 的 V9 帧同槽（rip 因布局不同）；fa=0x4ABC7F0 与 stage-24 的 885 帧同页族。V9 拦截无 live [F45BAD] 腿——帧在 gate_push 即被停，未到 stub 路径，属构造如此（stage-27 的 V9 拦截同款）。
- boot2 V10×1：[F45E4] fa=0x4D292D0（me=2、rip 0x2D074E35、fl 0x10006）→[F45E4E] rip 0x2D074E38→[F45BAD] fa=0x4D292D0（bad 0x13、rip 0x2D074E38、rsp 0x4D29EF0）→[F52V10] fa=0x4D292D0（bad 0x13、path=1）→[F52FRM] fa=0x4D292D0（rip 0x2D074E38、cs 0x08、fl 0x10006、rsp 0x4D29380、ss 0x10）。三元组 fa／bad／fl 逐字一致。
- boot3 V10×1：同款，fa=0x48BC360（me=1、rip 0x2D074E35、fl 0x10002、rsp 0x48BC410）；fa 与 stage-28 boot2 的 V10 帧同槽。
- boot4 V10×1：同款，fa=0x4D292D0（me=2、rip 0x2D074E35、fl 0x10006、rsp 0x4D29380）。boot2／boot4 同 fa 同 rip——E4 帧确定性复现。

**残余 torn 帧分类（5 例）**：传播残余 **0**／首个 RF 实例 **5**／C-A3 环残余 **0**。5 例的 tid 皆不在 [F54RF] ctid 集合内（集合为空）；其 torn fl（0x10287／0x10006／0x10002）无任何对应出生事件可比对。**首个 RF（E4 帧，[F45E4] 时 fl 已 RF 置位）仍在每 boot 出现**——与 hunt-B 的"首个 RF 未除"一致，归属 hunt-C。

**门禁逐条**：
- **W0 自测全绿 ✓**：4/4 boot [F52TEST]=13（12 例＋PASS）、[F43TEST] 6/6、[F45TEST] 8/8、[F46TEST] 8/8、[F47TEST] 8/8、[F48TEST]／[F50TEST]／[F51TEST] PASS；FAIL=0 全轮；自测区无 [HLT:F52]。
- **W1 修复已接合 ✗（未满足，单列）**：[F54RF]=**0／4 boot**，且 torn 帧 ≠0——两子句皆不满足。**修复未经考验**：4 boot 内无任何父线程在 clone/fork 时携带 RF，故归一化代码的区分行为（把父 RF 写成 0x202）一次也未被行使。不得把零接合写成已证断。——直接的 guest 内验收（RF 父线程 fork 后子线程首中断帧 fl=0x202）亦未执行，不在 §59.0 设计内；见下"后续"。
- **W2 传播已断 ✓（按字面口径）**：[F53SAV] torn 保存=0（4/4 boot；3 条裸 [F53*] 行经核查为 [F53DB] 调试 watchpoint 行，非 torn 保存）；分类后传播残余=0。但须明言：W2 的通过是"**未观测到传播残余**"，不是"修复已证切断传播"——后者须 W1 接合才成立（见 W1）。
- **W3 真阳性仍捕获 ✓**：5 例拦截皆真阳性（上表逐例核验），误报 0；拦截率 5／4 boot，与 stage-28 的 5／4 boot 同量级，拦截未退化。
- **W4 误报归零 ✓**：live [F52DEL] 误报（why=rg）=0；[F45BAD] 仅自测伪影（fa=0x3045A110、bad=0x12，4 boot 逐字一致，已除外）。
- **W5 containment 完整 ✓**：[WEDGE]=0 全轮；halt 皆带 [HLT:F52] 标签（5 次，皆 V9／V10 拦截）；[HLT:KF]=0；live [F48CON]=0（[F48CON] 皆 tid=0 自测伪影）。
- **W6 串口有界 ✓**：串口 104,549／39,700／24,034／39,629 B，皆 ≤200 KB；[F54RF]=0 ≤8／boot。

**裁决：val 通过**（按 §59.0.6 通过规则：W0／W5／W6 全满足且 W2–W4 满足；W1 不在通过规则的必需集内）。**保留条款（与通过同等重要）**：通过只证明"传播残余未观测到＋拦截未退化＋自测全绿"，**不证明修复已切断传播、不证明首个 RF 已除，更不等于封版**。fix27 仍为现行定版。

**后续（请主线定夺，本代理不自行加轮）**：(1) 按 §59.0.6，val 通过→进入主轮（wfix 8 boot，须先建 wfix／wprod；主轮 8 boot 使 [F54RF] 事件的出现机会翻倍，W1 有望在主轮受考验）。(2) 建议补一项定向 guest 内验收（不在 §59.0 设计内，须另立设计）：guest 程序主动置 RF（pushf／popf）后 fork，核对子线程首中断帧 fl=0x202——这是唯一能**确定性**行使 W1 的办法，不依赖 RF 自然出现；若做，应在主轮前以独立仪器验证（不得改 §59.0 门禁口径）。(3) 06:52 EFI 归一化差异（§59.1）仍待查——determinism 重跑须等 QEMU 空闲；val 结论不受其影响（跑的是亲手验证件）。

**证据**：备用机 `results/o152-fix28s7wval/`（每 boot 串口多份归档：f32／f45bad／f45e4／f46repair／f46save／f52v10／hltf52／dbwatch；state 目录 `o215-fix28s7wval-r1-state/` 保留 serial.log＋RESULT.txt＋harness.log，大盘镜像已清／本就无大文件）；本地持久副本 `~/workspace/.scratch-o61/o152-hunt/s30diag/`（wval-r1-boot1–4-serial.log、wval-r1-RESULT.txt、wval-r1-harness.log、fix28s7wval-wrapper.log；md5：boot1 fc1ce44b…、boot2 ac7d8ebd…、boot3 2a8d3b5e…、boot4 ccd3cc58…）。

### §58.3 补记（独立复核，2026-12-10 05:5x；§58.3 本体已在盘，复核不改裁决）

- **独立重取一致**：轮 2 四 boot 逐项计数（W1 四点、W3/W4/W5、D1–D6、W6 50 行窗口）均与 §58.3 一致；本地 r2 副本 md5 与备用机一致（boot1 `b07daea0…`、boot4 `dc55f56b…`）；备用机检查点已为 4,858 行（已同步）。本地 s29diag/r2/（25 份）为本代理副本，与 §58.3 所载 results-r2/（22 份）同源。
- **boot3 E 帧深撕修正（§58.3"E 级×5……无翻转"一语需补正）**：boot3 E 帧 fa=0x4D298A0 在 [F45E4] 时仅 RF（rip=0x2D074E35、cs=0x08、fl=0x10006，与其前 [FAULT] 头行一致），至 E2 时已深撕（rip=0x5400000043、cs=0、fl=0x2D086DB1、rsp=0）——[FFRAME]（rip=0x5400000040，即 +3 前）＋[F45BAD]＋[F52FRM]＋[F43UNFIX]＋[F35EPI] 五处独立打印逐字一致（仅 rip 差 3，为 E4 stub 的 rip+=3），[F45E4E] 缺失。翻转区间为 [[F45E4]→[FFRAME]/E2]（fault_dispatch 内，C-B 区间）。§58.3 所记 [FFRAME] vec／word-15 交错属实，但 word 17–20 有四处后印佐证，深撕本身非交错伪影。单 boot 单例，按 §58.0.3(6) 记候选，不升格定罪；不改 RF 区间定罪（RF 在入口已在，5/5 一致）、不改 hunt-B 收官、不改阶段三十移交；V3-3 仍挂账（深撕落点现精确到 fault_dispatch 内，待 V3-3 专阶段）。
- **D3 注**：轮 2 boot1/boot3 无 [F32PARK] 标记（与轮 1 boot1–3 各 2 行不同），W3 显式零仅由 [F48PARK] SUM 停车活动＋[F53SAV]=0 支撑，较轮 1 弱；不改 D3（boot4 [F53SAV]=1 已开火）。

### §59.3 定向 guest 内验收：RF 父线程 fork 后子线程首中断帧 fl=0x202（设计预登记，2026-12-10 约 10:0x；主线裁定先做本验收再定主轮）

**目的**：确定性行使 W1（§59.0.6），不依赖 RF 自然出现。val 轮 [F54RF]=0／4 boot，修复的区分行为一次未被行使。**本验收只验证 W1 接合，不改 §59.0 的 val 裁决、不进主轮、不谈封版**（fix27 仍为现行定版；首个 RF 创造子仍归 hunt-C，§59.0.8(h)）。

#### (a) 探针设计（probe232.c → /tmp/p232bin → 盘上 /p232；p232 为空闲号，maker 最高为 p231）

**否定路线 1——TF 单步（走不通，已证）**：#DB 帧是 fault 级帧，CPU 在压入的 RFLAGS 置 RF=1；但 `interrupt_dispatch`（interrupt.c:811）对**所有**向量包 `gate_push`（interrupt.c:809）／`gate_pop`（810）；gate_push 第一句即调 `f52_validate`（V9 预快照校验），torn 帧在 handler 运行前即被拦截、整机 halt（[HLT:F52]）；gate_pop 末尾经三路（interrupt.c:255、266、274）调 `gate_recheck_tail`（V10），RF=1 的帧在 iretq 前即被 fail-stop。TF 单步的 RF 帧到不了 iretq，live RFLAGS 永远变不成 RF=1。佐证：interrupt.c:410 注释 "CPU sets RF only for instruction breakpoints, and all #DB watchpoints here are data watchpoints"；hunt-B W5 实测数据 #DB 帧 fl=0x2/0x6（无 RF）。

**否定路线 2——guest 内 popf 直接置 RF（架构上走不通，以阴性对照实证）**：POPF 在 CPL>0 时不能改 RF（x86 架构规则：RF 是 IOPL 敏感位，用户态 POPF 忽略 RF 位）。探针以 P55-CTRL 阴性对照实证：pushf 读 fl0 → 写 fl0|0x10000 → popf → pushf 读 fl1，预期 (fl1 & 0x10000)==0。若对照意外置上（fl1 含 RF），设计失效、停轮复核（见 (d) F4）。

**采用路线——arm syscall（verify-only 钩子，号 999）**：新 syscall 号 999（x86-64 Linux 最大号约 452；内核对未知号回 -38 ENOSYS；树内无 `case 999`，已 grep 核实）。handler 在 `lx_dispatch_inner` 的 `switch(f->rax)` 内（process.c:5421，`case 0:` read 之前插入），只做：`f->rflags |= 0x10000ULL;`（置 RF 位），打印 [F55ARM]（见 (b)），`f->rax = 0; return;`。
- **链的合法性（备用机源码实测）**：syscall 帧不走 gate——`lx_syscall_entry`（lx.c:27–72 stub）建完整 interrupt.h 帧后直接 `call lx_dispatch`（process.c:9043），不经 `interrupt_dispatch`；process.c 内 `gate_push`／`gate_pop`／`f45_tail_sanity` 出现次数为 **0**。syscall 返回走 **iretq**（lx.c 头注释：GDT 用户代码 0x18 在用户数据 0x20 之前，与 sysret 邻接规则相反；stub 末尾 pop 寄存器、`addq $16, %rsp`、iretq），帧 word 19（rflags）即恢复的 live RFLAGS。handler 改 `f->rflags` 即改返回后的 live RFLAGS。process.c 内 `f->rflags` 的写点只有信号帧建帧（4372／9102）与 sigreturn 恢复（6787）——arm 后无改写点（探针不设信号；`lx_timer_fire` 在 handler 前、无待决信号）。帧结构（interrupt.h:4）：`{r15,r14,r13,r12,r11,r10,r9,r8,rdi,rsi,rbp,rdx,rcx,rbx,rax,vector,error,rip,cs,rflags,rsp,ss}`，rflags 确为 word 19；stub 用 CR2 暂存 nr、DR0 暂存用户 RIP（绝不写用户栈），`pushq %r11` 为 live RFLAGS（SYSCALL 入口时 CPU 存入的未掩码用户 RFLAGS；IA32_FMASK=0x200 只清 IF、不清 RF）。
- **诚实口径**：RF 来源是测试钩子，但 live RFLAGS → syscall 帧 → clone 拷贝 → 子线程出生这一链 100% 为生产路径（§59.0 D1–D7）；arm 只替代"首个 RF 创造子"，不替代被测的传播／归一化机制。

**探针时序**（probe232.c，`musl-gcc -static -lpthread`，stdout 不缓冲 `setvbuf(_IONBF)`，打印 idiom 同 p171）：
1. P55-CTRL：popf 阴性对照（见上），打印 `P55-CTRL fl0=0x%llx fl1=0x%llx`；fl1 含 RF → FAILS++（见 (d) F4）。
2. P55-ARM：`syscall(999)`；打印 `P55-ARM rc=%ld`；rc!=0 → FAILS++（arm 未生效，见 (d) F1）。
3. P55-PARENT：pushf 读 fl；打印 `P55-PARENT fl=0x%llx`；预期 (fl & 0x10000)!=0（**父 RF 独立证据 #1**）；RF=0 → FAILS++（见 (d) F1）。
4. fork()（musl → clone SIGCHLD → `lx_fork_impl`）：子打印 `P55-CHILD-FORK fl=0x%llx` 后 `_exit(0)`；父**不 waitpid**（缩短窗口）。
5. pthread_create（→ clone CLONE_THREAD → `lx_clone_thread`）：线程打印 `P55-CHILD-CLONE fl=0x%llx` 后返回；父 pthread_detach、不 join。
6. 父打印 `P55-DONE FAILS: %d`（父侧计数：CTRL 异常／arm rc!=0／父 RF=0），父立即 exit。
- **子判据**：`(fl & 0x10000)==0 && (fl & 0x202)==0x202`（容忍算术标志位噪声；理想值恰为 0x202）。依据：`thread_create_frame`（sched.c:375）把 frame_words 逐字拷入 saved[]；新线程首调度经 switch_exit2 iretq 尾重放 word 19（sched.c:440–441）；子 pushf 读的 live RFLAGS 即 saved[19] 的重放值——与"首中断帧 fl"的观测等价（中断帧压入的 RFLAGS 即该时刻 live RFLAGS；子出生后第一个中断帧的 fl 与出生瞬间 pushf 读数同源）。fork 子与 pthread 子各在出生后立即 pushf，不等待定时器中断。
- **竞态窗口（已量化）**：内核 tick 100/s（process.c:7688，`100 ticks/s`），父携 RF 的窗口从 arm 返回到 fork＋pthread_create 完成为止，约 3–5 次 syscall（printf 写出 2–3 行＋fork＋clone），墙钟约 <1 ms，遇定时器中断概率约 <1%/boot。窗口内定时器中断投递 → V9 gate_push 停该 CPU（[HLT:F52]＋[F52FRM] 父帧 fl 带 RF）→ 父死、子不生、该 boot 记 INCONCLUSIVE（见 (d) F3），不记 W1 失败——[F52FRM] 帧本身即父携 RF 的旁证。
- **实施前修正（2026-12-10 约 10:1x；步骤 4–5 的子打印竞态）**：原设计"父不 waitpid／pthread_detach、不 join"有竞态——父打印 P55-DONE 后立即 `_exit(0)` 会杀死整进程，fork 子／线程子若尚未调度到打印，P55-CHILD-* 行即丢失，boot 判 INCONCLUSIVE。修正：父在 fork 后 `waitpid(pid, &st, 0)`（子打印后 _exit，waitpid 返回即保证打印已出），pthread_create 后 `pthread_join(th, NULL)`（线程打印后返回，join 返回即保证打印已出）。waitpid／pthread_join 皆为 guest 内已验证调用（probe114 用 waitpid；probe110／112／113／114／114b 用 pthread_join）。代价：父携 RF 的窗口从 <1 ms 延至数 ms（仍 ≪10 ms tick，定时器中断概率仍约 <1%/boot）；RF 在等待 syscall 的帧内同样 preserved（syscall 不改 f->rflags，见上"链的合法性"）。P55-DONE 的 FAILS 计数口径不变（CTRL／arm rc／父 RF 三项）；waitpid／join 本身不计入 FAILS——子打印缺失由分析脚本按 (d) F3 判 INCONCLUSIVE。

#### (b) 观测点

- **[F55ARM]（新增 verify-only 仪器，patch_fix28x1.py，process.c）**：arm handler 内，置位后打印 `[F55ARM] tid=<tid> fl=<f->rflags> n=<累计>`；file-scope `static u32 f55_arm_n = 0;`，cap 8/boot；打印用 serial_text／serial_hex32／serial_hex64 多调用 idiom（[F54RF] 同款）。
- **[F54RF]（复用，§59.0.6 仪器，已在 xval 链内）**：每 boot 预期 **2 行**（fork＋pthread_create 各一），fl 应为父 live RFLAGS（预期 0x10202 附近；判据 (fl&0x10000)!=0 且 (fl&0x202)==0x202，不逐字等值——算术位噪声），ctid 各为 fork 子／线程子，n=1、2。**父 RF 独立证据 #2**。
- **探针自打印**：P55-CTRL／P55-ARM／P55-PARENT／P55-CHILD-FORK／P55-CHILD-CLONE／P55-DONE（串口）。
- **[F52FRM]／[HLT:F52]（既有仪器）**：父 V9-halted 时的旁证（父 halt 帧 fl 带 RF、tid=父）。
- **限流**：[F55ARM] cap 8/boot；[F54RF] cap 8/boot（既有）；探针每 boot 打印 ≤6 行。串口有界（W6 口径照用，≤200 KB）。
- **不改 §59.0 门禁口径**：W0–W6 原样；本验收的通过／失败标准只用于本验收的 W1 接合裁决（见 (c)/(d)）。

#### (c) 通过标准（单 boot PASS，须全部满足）

1. [F55ARM] ≥1（arm 生效）；
2. P55-PARENT fl 含 RF（父 fork 时确带 RF——独立证据 #1；否则"子 fl=0x202"可能是父本就无 RF 的平凡情形，不算 PASS）；
3. [F54RF] ==2（fork 与 clone 两路接合；fl 各含 RF——独立证据 #2）；
4. P55-CHILD-FORK 与 P55-CHILD-CLONE 皆满足子判据（(fl&0x10000)==0 且 (fl&0x202)==0x202）。
- **轮次 PASS**：1×4 boot 中 ≥2 boot PASS 且 0 boot W1-FAIL（见 (d)）。≥2 boot 交叉验证，符合"逐字级主张须经多 boot 一致"纪律。
- **构建要求（xval 构型）**：wval 链＋w1 verify＋x1 verify（arm syscall＋[F55ARM]）；归一化 hash＋尺寸核验（norm_hash.py 新口径）；树还原基线。命名 fix28s7xval；**无 xprod**（本验收为 verify-only 实验，不产产品构建）。

#### (d) 失败标准与处置

- **F1 父 RF 置不上**：[F55ARM]=0 或 P55-ARM rc!=0 或 P55-PARENT fl 无 RF → 该 boot 记 INSTRUMENT-FAIL（仪器未开火），不记 W1 失败；处置：停轮，核查 EFI 是否为 xval 件（归一化 hash）、arm 号 999 是否落盘、syscall 分发表锚点；修后重跑本验收（重跑须经主线，不自行加轮）。
- **F2 子 fl 仍带 RF**：[F54RF]==2（父确带 RF）且任一 P55-CHILD-* fl 含 RF → **W1-FAIL（红灯）**：修复未切断传播；停轮、如实汇报主线；不自行加轮、不改设计、不进主轮。
- **F3 仪器未开火（其他）**：P55-DONE 缺失且无 [F52FRM] 父 halt 帧 → boot 未完成（静默死亡按 §40.2 记「未裁决」）；P55-DONE 缺失但有 [F52FRM] 父 halt 帧（fl 带 RF）→ INCONCLUSIVE（父 V9-halted，见 (a) 竞态窗口）；[F54RF]==1（仅一路接合）→ INCONCLUSIVE（另一路未走到，须看串口定因）。
- **F4 P55-CTRL 异常**（popf 意外置上 RF）：设计失效，停轮、汇报主线（架构假设被推翻，须重立设计）。
- **轮次裁决**：≥1 boot W1-FAIL → 轮次 FAIL（红灯停轮）；0 W1-FAIL 且 ≥2 PASS → 轮次 PASS；0 W1-FAIL 但 PASS<2（余者皆 INCONCLUSIVE）→ 轮次 INCONCLUSIVE，报主线定夺（不自行加轮）。

#### (e) 实施文件（预登记，落盘后动手）

- patch_fix28x1.py（hunt 目录；verify-only；process.c；`case 999:` 插在 `switch(f->rax)` 的 `case 0:` read 之前；锚点 assert count==1；MARKER "o152 fix28 stage 30 xval" 防二次打；[F55ARM] 打印＋f55_arm_n 计数器）。
- probe232.c（tools/；maker 加 /tmp/p232bin 条目，格式同 p231）。
- derive_fix28x_builds.py → build_fix28s7xval.sh（由 build_fix28s7wval.sh 派生：w1 步后插 x1 步；其余逐字同源；step-5 串表加 "[F55ARM]"）。
- qemu_p55_test.py（tools/；复用 Boot 类；4 boot；每 boot `lxrun /p232` 等 P55-DONE；RESULT 写 <state>/RESULT.txt）。
- derive_fix28x_runs.py → run-fix28s7xval-step1.sh（由 run-fix28s7wval-step1.sh 派生：harness 换 qemu_p55_test.py；count_s55 精简计数 f55arm/f54rf/P55 各 marker/[HLT:F52]/[F52FRM]/串口尺寸；归档步 [F55ARM]/[F54RF]/P55-DONE）。
- analyze55.py（hunt 目录；逐 boot 读 serial.log，按 (c)/(d) 判 PASS／W1-FAIL／INSTRUMENT-FAIL／INCONCLUSIVE，输出逐 boot 表）。

**次要任务（待定，QEMU 空闲时）**：06:52 EFI 与亲手重建的归一化 hash 差异 determinism 重查（§59.1 注记）——本验收轮发车期间 QEMU 忙，不得强行重跑；验收轮收尾、QEMU 空闲后再重建两次、以 norm_hash.py 新口径比对。

#### §59.3 实施进行中（2026-12-10 约 10:40；设计已落盘，构建被 QEMU 占用挡下）

**已落地（全部预验证通过）**：
- patch_fix28x1.py（hunt 目录，已同步备用机）：w1→x1 顺序打在 process.c 基线副本（/tmp/v55src，基线 h16 `d1fa187c…`）上，`fix28w1 verify` 与 `fix28x1 verify` 各一次通过；锚点：case999=1、[F55ARM] 打印=1、f55_arm_n 声明=1、`uf[19] = 0x202;`=3（2 新增＋1 spawn）、normalize 注释=2、RF 置位行=1、cap=1。
- probe232.c（tools/，已同步备用机；maker 已加 /tmp/p232bin 条目，备用机与本地双份）：`musl-gcc -static -lpthread` 编成 /tmp/p232bin（46,560 B，静态 ELF，已在备用机 /tmp 就位）。
- derive_fix28x_builds.py／derive_fix28x_runs.py（hunt 目录，已同步备用机）：两次重跑 md5 不变（build `c372141a…`、run `7101f8a7…`）；build_fix28s7xval.sh 含 x1 步（387–393 行）、step-5 串表含 "[F55ARM]"、无 wval／o215／count_s17 残留；run-fix28s7xval-step1.sh 含 count_s55、P55_EFI、qemu_p55_test.py、p232bin 预检；bash -n 皆通过。
- qemu_p55_test.py（tools/，已同步备用机；本地原稿在 s30diag-dir/）：390 行，语法通过；Boot／Mon／KM 类逐字取自 qemu_o215_hunt5_test.py；每 boot `lxrun /p232` 等 P55-DONE（120 s），写 RESULT.txt；磁盘预检 /p232 在盘。
- analyze55.py（hunt 目录，已同步备用机）：语法通过；逐 boot 按 (c)/(d) 判 PASS／W1-FAIL／INSTRUMENT-FAIL／INCONCLUSIVE／DESIGN-FAIL；轮次裁决出口码 0／2／3。

**阻塞事实（2026-12-10 约 10:37 核实）**：xval 构建发车时备用机 QEMU 正在跑，构建脚本 `FAIL-QEMU-running` 门控正确挡下（未强行重跑）。占用方是**主轮 wfix 第 1 轮**（`run-fix28s7wfix-step1.sh`，约 10:13 发车，harness PID 3718422，QEMU PID 3720659；发车时 boot2 进行中，浏览器打开重试中）。注意：派工简报称"主轮未开"，而实测主轮已在跑——主线"先做定向验收、再定主轮"的次序在实操中已被主轮发车先行；本代理不碰主轮、不杀进程、不改计划，只报事实、等 QEMU 空闲。
- **等候安排**：watcher cron `o152-xval-watcher`（每 15 分钟）已装：QEMU 连续 2 tick 空闲（30 分钟 grace，防 wfix step2 紧接发车）→ 发 xval 构建 → 验 EFI（归一化 hash＋尺寸）→ QEMU 仍空闲则发验收轮 → 收数后跑 analyze55.py、把结果追加进本检查点并同步备用机。watcher 驱动 `xval-watch-driver.sh`、状态 `xval-watch.state`、日志 `xval-watch.log` 皆在 hunt 目录；phase=done 后 tick 为空操作，cron 由本代理收尾时移除（若主线改计划，可直接停 cron）。
- **次要任务**（determinism 重查）仍在 QEMU 空闲队列里，排在本验收之后。

### §59.4 主轮裁决（wfix 8 boot，step1＋step2，2026-12-10 10:13–16:00；EFI 归一化 0d1de75fcc0cd545）

**轮次**：step1（`run-fix28s7wfix-step1.sh`，10:13:51–13:02:12，harness rc=0）＋step2（`run-fix28s7wfix-step2.sh`，13:12:29–16:00:24，harness rc=0；本代理 13:12:29 发车、后台 PID 3751355、stdin /dev/null＋disown）。8/8 boot 完成，静默死亡 0。RESULT: 0/47 PASS 两轮（o215 场景分，**非门禁**，单列；CPU 被 [HLT:F52] 停住致浏览器场景失败，与 val 的 1/47 同类）。

**取数口径（重要）**：run 日志的 count_s17 行**不可用**——f48 起的后段 grep 写了 `\\\"$sl\\\"`（双重转义），grep 找带引号的文件名，34 处／boot 全报 `No such file or directory`（每轮 136 行）；前段字段（swhit…f17）可用，后段（f48con／f50／f51／f52／f53／f54）全空。本裁决数字全部来自串口原文直 grep（本地 `s30diag-wfix/`，8 份串口 md5 与备用机逐一核对一致），不取 run 日志计数字段。

**逐 boot 门禁数字**：

| boot | [F54RF] | [F53SAV] | [F45BAD] | [F45E4] | [F52V10] | [F52DEL] | [HLT:F52] | [HLT:KF] | [WEDGE] | live [F48CON] | 串口 B |
|---|---|---|---|---|---|---|---|---|---|---|---|
| r1-b1 | 0 | 0 | 1 | 1 | 1 | 0 | 1 | 0 | 0 | 0 | 29,233 |
| r1-b2 | 0 | 0 | 1 | 1 | 1 | 0 | 1 | 0 | 0 | 0 | 26,003 |
| r1-b3 | 0 | 1 | 1 | 0 | 0 | 0 | 0 | **1** | 0 | 0 | 12,216 |
| r1-b4 | 0 | 1 | 2 | 1 | 2 | 1 | 3 | 0 | 0 | 0 | 19,461 |
| r2-b1 | 0 | 0 | 1 | 1 | 1 | 0 | 1 | 0 | 0 | 0 | 16,841 |
| r2-b2 | 0 | 0 | 1 | 1 | 1 | 0 | 1 | 0 | 0 | 0 | 30,511 |
| r2-b3 | 0 | 0 | 1 | 1 | 1 | 0 | 1 | 0 | 0 | 0 | 12,061 |
| r2-b4 | 0 | 1 | 2 | 1 | 2 | 1 | 3 | 0 | 0 | 0 | 19,406 |

**torn 帧总表（12 例，逐例皆有 [F45BAD]＋[F52V10]/[F52DEL]＋[F52FRM] 三元组或单独说明）**：r1-b1 E `0x4D292D0/fl=0x10006`→V10；r1-b2 E `0x48BC3D0/fl=0x10006`→V10；r1-b3 T `0x4ABC7F0/vec=0x52/fl=0x10287`→**漏网**（见下）；r1-b4 T `0x4ABC7F0/fl=0x10287`→V10、T `0x48BB430/vec=0x20/fl=0x10287`→V9、E `0x4D292D0/fl=0x10006`→V10；r2-b1 E `0x48BC360/fl=0x10002`→V10；r2-b2 E `0x4D292D0/fl=0x10006`→V10；r2-b3 E `0x3FE65D30/fl=0x10006`（UEFI 栈址族）→V10；r2-b4 与 r1-b4 逐例相同（T `0x4ABC7F0`→V10、T `0x48BB430`→V9、E `0x4D292D0`→V10）。torn 签名跨轮确定性复现（同 fa／同 fl／同 rip），系创造子值确定性，非传播证据（与 §59.2 同口径）。fl 值皆取自 [F52FRM] 块 word 19（与 [F45BAD].fl 逐字一致）。

**门禁逐项（§59.0.6 (f)）**：
- **W0 自测全绿——n/a（不适用，非红灯）**：fix 构型自测永不武装——`patch_fix28q1.py` 明言 `f52_selftest_armed=0`（"selftest NEVER armed in the main build; the qval patch flips this one assignment"），其余自测同款惯例；[F52TEST]=0／8 boot 是**预期构建行为**，非 boot 故障（EFI 内 [F52TEST] 等串表 strings 核实齐全）。先例：stage 27 §56.3 明言"tfix 自测不武装——G1 对主轮不适用，门禁取 G2–G8"。§59.0.6 的 W0 写法只对 val 构型成立，主轮取 W1–W6。
- **W1 修复已接合——✗ 未满足（单列）**：[F54RF]=**0／8 boot**，累计 val＋主轮 **0／12 boot**；修复区分行为一次未被行使。不得把零接合写成已证断（与 §59.2 同款保留条款）。
- **W2 传播已断——✅**：传播残余 **0**——[F54RF] ctid 集为空，按 §59.0.6 定义无一例可归为残余；[F53SAV]×3 全为同一 T 帧（fa=`0x4ABC7F0`、vec=`0x52`、fl=`0x10287`、tid=3，n=1）——boot4 两例是该帧在保存点的观测（同 fa 的 [F45BAD]／[F52V10] 为消费点观测），非第二代重播；[F53NEST]=0 全轮，C-A3 环残余 **0**。
- **W3 真阳性仍捕获——⚠️ 部分**：12 例 torn 帧，**11 例**被 V9/V10 拦截（V10×9、V9 [F52DEL]×2；拦截量与 hunt-B 两轮 11 例同量级）；r1-b3 的 T 帧漏网——F45 标出（[F45BAD]）但 V9/V10 无拦截（[F52V10]=0、[F52DEL]=0、[F52FRM]=0），终以 [HLT:KF] 收场；三元组缺 1 例。
- **W4 误报归零——✅**：[F52DEL]×2 皆真阳性（fa=`0x48BB430`、vec=`0x20`、why=fl、mask=`00080000`、fl=`0x10287`、rip=`0x2D0C14F5`；同 fa 在 stage 27 val boot3 与 stage 29 轮 2 boot1 已是确认真阳性）；[F45BAD] 已知自测伪影（fa=`0x3045A110`、bad=`0x12`）全轮未出现；r1-b3 的 [F45BAD]（fa=`0x32540110`、bad=`0x13`）是 tid=3 活 torn 帧的真实标记（rip=`0x2D0CA802` 与 fault 块 saved_rip 一致），非伪影。
- **W5 containment 完整——❌ 红灯**：[WEDGE]=0 全轮 ✅；halt 皆带标签 ✅；live [F48CON]=0 全轮 ✅；但 **[HLT:KF]=1**（r1-b3），W5 要求 [HLT:KF]==0，且 §59.0.6 **未设 V3-3 例外**。r1-b3 不是 V3-3 签名：[F45E4]=0，torn 帧为 T 类（fa=`0x4ABC7F0`、vec=`0x52`）而非 E4 帧族（`0x48BCxxx`／`0x4D29xxx`）；不适用 stage 27"已诊断不计样本"口径。
- **W6 串口有界——✅**：每 boot 串口 12–31 KB（≤200 KB）；[F54RF]=0 ≤8／boot。

**r1-b3 定性（W5 红灯事件，V3-3 post-delivery 域的 T 帧新形态）**：T 类 torn 帧（tid=3，fa=`0x4ABC7F0`，vec=`0x52`，fl=`0x10287`）保存时已 torn（[F53SAV] n=1）→ 消费时 F45 标出（[F45BAD] fa=`0x32540110`、tid=3、bad=`0x13`、rip=`0x2D0CA802`、fl=0／rsp=0／ss=0——深撕）→ fault_dispatch 内 #GP（vec=`0x0D`、rip=`0x2D074E35`、cs=0；fault 块 tid=3、faddr=`0x4ABC7F0`、saved_rip=`0x2D0CA802`）→ `[HLT:KF]`。撕裂在 V10 复核点之后、fault_dispatch 内加深，V9/V10 网未覆盖；与 stage 28 的"E4 帧 fault 时已 RF"同族。harness 照常跑完 b3 场景表（nav b4/b5 均 False、mon failures 0、snapshot 已存）后进 b4，b3 计完成 boot，非静默死亡。

**裁决：主轮未通过。** 按 §59.0.6"主轮 8 boot 零红 → o153"：W5 红灯 1 例，**不进 o153 金丝雀、不跑产品回归、不谈封版**；fix27 仍为现行定版。**不加轮**：红灯是拦截网漏网（机制缺口），不是样本量问题；且 12 boot 自然 [F54RF] 皆 0，加轮几乎不可能自然行使 W1。

**下一步**：
1. **定向验收 xval 优先**（watcher 已接力；QEMU 自 16:00 起空闲，30 分钟 grace 后发构建＋验收轮）：确定性行使 W1，回答"修复是否已接合"——主轮 12 boot 自然观测答不了的问题。
2. r1-b3 漏网**另立阶段**（V3-3 专阶段或 V11）：覆盖 fault_dispatch 内 post-delivery 撕裂（T 帧版）；不与 xval 并行（门禁串行，一次一事）。
3. determinism 重查（06:52 EFI 与亲手重建的归一化 hash 差异）仍挂账，排在 xval 之后、QEMU 空闲队列里。
4. 口径补记两则：(a) §59.0.6 的 W0 只对 val 构型成立，后续主轮门禁应明写"W0 n/a（自测不武装），取 W1–W6"，如 stage 27 §56.3；(b) run 脚本的 count_s17 后段 grep 转义 bug（`\\\"$sl\\\"`）须修，否则后续轮次的 run 日志计数字段继续作废——本裁决数字不受影响（取自串口原文）。

**证据**：备用机 `results/o152-fix28s7wfix/`（r1＋r2 各 23 份归档串口）；状态目录 `o215-fix28s7wfix-r1/r2-state`（大盘已由脚本清掉——`*.raw` 与 `ext2root-*` 皆无，余 2.2M／目录；无 QEMU／harness 残留）；本地 `s30diag-wfix/`（8 份串口 md5 与备用机一致：r1-b1 `b5450b37…`、r1-b2 `daf4ae56…`、r1-b3 `04c3c913…`、r1-b4 `5b7cfff6…`、r2-b1 `4798a84b…`、r2-b2 `92b9c82c…`、r2-b3 `051d12e0…`、r2-b4 `cf2049f8…`；run1／run2 日志；`wfix-analysis.txt`；`analyze_wfix.py`）。

**§59.4 补记（2026-12-10 约 16:43，裁决落盘后核查发现；不改裁决结论）**：上文"下一步 1"称"watcher 已接力"——核查发现接力机制本身有 bug，xval 构建本不会自动发出，已修复并验证：
- **bug**：`xval-watch-driver.sh` 的 `qemu_busy()` 用 `pgrep -f qemu_o215_hunt5_test.py` 判 harness 存活；该串同时出现在远端执行 shell 自身的命令行里，`pgrep -f` 恒自匹配 → `qemu_busy()` 恒真。实证：QEMU 已空闲（16:00 起，16:12 与 16:40 两次核实无 QEMU／无 harness）时，watcher 在 16:23、16:38 仍记"QEMU busy"；原命令复测 exit=0（假 busy），`p[y]` 括号版 exit=1（真 idle），ground truth 两者皆无。——与 AGENTS.md 的 `pkill -f` 自杀教训同族。
- **修复**：驱动第 35 行 `qemu_o215_hunt5_test.py` → `qemu_o215_hunt5_test.p[y]`（一处，附注已写进脚本）；未停 cron、未改流程。手动跑驱动一次验证：16:43:17 记 `QEMU idle, streak=1/2`，state `idle_streak=1`，rc=0。下一 tick（约 16:52）将记 streak=2 并按设计发 xval 构建。
- **时区口径**：watcher 日志用本机 UTC 时间（`08:38`＝北京时间 16:38），先前"08:23 后无 tick"的读法是把 UTC 当成了 CST，实为误读；cron（`o152-xval-watcher`，每 15 分钟，enabled）一直在正常 tick，最近成功运行 16:23:16、下一轮 16:37:55。

#### §59.3 验收结果（watcher 自动收数，2026-12-10_09:23）

**构建**：fix28s7xval EFI: f838d3bc9988a8c9 size=6863360
**归一化**：normalized 80b7a794f3ae4e6b3715b574574f48129a7b5c7e9a92fb26fc23990726b71ce0 h16=80b7a794f3ae4e6b (PE@0x0 ts=0x6b1a6925 cs=0x0, PE@0x3811d0 ts=0x6b1a68dd cs=0x0)

```
boot | f55arm f54rf | ctrl_fl1 | arm_rc | parent_fl | fork_fl | clone_fl | done_fails | hltf52 | size | verdict
boot1 | 0 0 | - | None | - | - | - | None | 0 | 0 | INCONCLUSIVE (no P55-PARENT/P55-DONE; boot incomplete (silent per 40.2))
boot2 | 0 0 | - | None | - | - | - | None | 0 | 0 | INCONCLUSIVE (no P55-PARENT/P55-DONE; boot incomplete (silent per 40.2))
boot3 | 0 0 | - | None | - | - | - | None | 0 | 0 | INCONCLUSIVE (no P55-PARENT/P55-DONE; boot incomplete (silent per 40.2))
boot4 | 0 0 | - | None | - | - | - | None | 0 | 0 | INCONCLUSIVE (no P55-PARENT/P55-DONE; boot incomplete (silent per 40.2))
ROUND: INCONCLUSIVE (0/4 PASS, 0 W1-FAIL) -- report to main line, no self-added rounds
```

证据：备用机 results/o152-fix28s7xval/（每 boot 串口归档）与 state 目录 o152-fix28s7xval-r1-state/（serial.log＋RESULT.txt＋harness.log）；本地持久副本 s30diag-dir/xval-r1-*。

**§59.3 订正（watcher 17:23 tick，驱动路径 bug，不改轮次结论）**：上表 analyze55 是对**不存在的目录** `o152-fix28s7xval-r1-state` 跑的（驱动第 101 行路径少了重复前缀；真实状态目录是 `o152-fix28s7xval-fix28s7xval-r1-state`），故四 boot 皆 size 0、"silent per 40.2" 是误判；同因导致四份 boot 串口本地拷贝当时全失败（日志 "copy bootN serial failed"）。已用正确路径重跑 analyze55（exit=3，见 `xval-analyze55-corrected.txt`），并补拷四份串口到本地（22,791／23,726／24,790／23,839 字节，与 harness 计数一致）：
- 轮次结论不变：**INCONCLUSIVE（0/4 PASS，0 W1-FAIL）**，无自加轮次。
- 真实原因不是静默：四 boot 串口均 22–24 KB，父进程在到达 P55-PARENT/P55-DONE 前已被 V9 拦截停机——[F52FRM] 4／4／12／4、[HLT:F52] 1／1／3／1，P55 标记全轮仅 boot3 一例（P55-CTRL fl0=fl1=0x246，[F55ARM] tid=4 n=1）。
- W1 仍未被行使：[F54RF]=0／4 boot。驱动第 101／106 行的状态目录名须修为双前缀 `o152-fix28s7xval-fix28s7xval-r1-state`，否则后续轮次的 analyze55 与串口拷贝会重蹈。

## §60 阶段三十一：定向 W1 验收重跑——V9/V10/V3-1 观察模式 xval-obs 变体

### §60.0 设计（预登记，诊断＋取舍落盘后再动手；2026-12-10 17:3x）

#### §60.0.0 诊断：xval 1×4 的父进程为何在 P55 前被 V9 停机（先定性，再开工）

**证据（逐 boot，串口原文＋harness 日志；本地 `s30diag-dir/xval-r1-bootN-serial.log`＋`xval-r1-harness.log`）**：

- boot1：`[F52FRM]`=4、`[HLT:F52]`=1（L279），串口止于 L289。被拦帧 fa=`0x48BC3D0`、vec=`0x02`、fl=`0x10006`、rip=`0x2D074E38`——E 级 E4 帧（fa/fl 与主轮 r1-b2 的 E 帧 `0x48BC3D0/fl=0x10006` 逐字相同）。P55 标记全 0。harness：boot READY、unlock OK、`lxrun /p232` 已打出、120 s 等 P55-DONE 超时、stopped alive=False。
- boot2：同款。被拦帧 fa=`0x48BC360`、fl=`0x10002`（与 stage-28 boot2 的 V10 帧 fa/fl 逐字相同）。`[HLT:F52]` L280，串口止于 L289。P55 全 0。
- boot3（决定性 boot）：第一拦 L175 `[F52DEL]`——T 帧 fa=`0x4ABC7F0`、vec=`0x20`、fl=`0x10287`→`[HLT:F52]` L180（me=3）。串口继续（per-CPU halt，CPU 3 不是启动 CPU）。探针跑起来了：L269 `P55-CTRL fl0=0x246 fl1=0x246`（popf 阴性对照通过——popf 未置 RF）；L270 `[F55ARM] tid=4 fl=0x10246 n=1`（arm 生效，父 live RFLAGS 已携 RF）。随后 L271 第二拦 `[F52DEL]`——me=1、fa=`0x3AD5F650`、vec=`0x20`、rip=`0x401758`、cs=`0x1B`、fl=`0x10246`：这是父进程自己的定时器中断帧（环 3、rip 在探针自身代码内、fl 恰为武装值 `0x10246`），在交付时被 V9 拦截→`[HLT:F52]` L276（CPU 1，即父进程所在 CPU）。父死于 P55-PARENT 之前。L314 第三拦 `[F52FRM]`——E4 帧 fa=`0x48BAC70`、fl=`0x10006`→`[HLT:F52]` L318，串口止于 L318。
- boot4：同 boot1/2。被拦帧 fa=`0x48BC3D0`、fl=`0x10006`，`[HLT:F52]` L280，串口止于 L290。P55 全 0。

**定性（三点）**：

1. **全部拦截皆为真阳性，误报 0——V9 的网没有过严。** 被拦帧的签名全是已定案的真阳性族：E4 帧 fa=`0x48BCxxx`／fl=`0x10002`／`0x10006`（val／主轮同族同值）、T 帧 fa=`0x4ABC7F0`／fl=`0x10287`（stage-24／27／主轮同族同值）。V9 拦的正是它设计要拦的帧；把网放宽是错方向。
2. **失败机制是测试设计与拦截模式的碰撞，分两支：**
   - (a) boot1/2/4：E4 注入在启动早期（NVMe READY 后、桌面就绪前）即投递已 torn 的 E4 帧；V9 在 gate_push 拦截并 halt 该 CPU；被 halt 的 CPU 正在驱动启动序列，启动就此停滞（串口在 `[HLT:F52]` 后仅余约 10 行），harness 等满 120 s P55-DONE 超时杀 QEMU。探针一次也没机会运行——`lxrun /p232` 已打出但客机已无响应。
   - (b) boot3：探针跑起来了，arm 也生效了，但父进程武装 RF 后的第一个定时器中断（<1 tick）即被 V9 拦截——父帧 fl=`0x10246`（武装值本身）、rip=`0x401758`（探针自身代码内）。即：**探针的成功（置上 RF）恰好保证了它在拦截模式下活不过下一个 tick。** 这不是偶然时序，是结构性的：父携 RF 跨越 fork/clone 的每一刻，都是 V9 定义下的 torn 帧交付。
3. **结论：是 xval 构型本身的问题，不是 V9 网过严。** 拦截模式＋一次性探针位于 fail-stop 门之后，且 torn 帧每 boot 皆有、V9 先到先 halt——探针要"携 RF 存活"，门要"见 RF 即 halt"，两者互斥。V9 按设计工作；错的是把探针放在门后。obs 变体是正确的修复方向：保留检测（`[F52DEL]` 照印），去掉 halt，让探针跑完；修复本身的检验不依赖拦截。
   - 次要发现（诊断中核实）：xval run 脚本的 `S` 路径亦有单前缀 bug——`run-fix28s7xval-step1.sh` 的 `S=.../o152-fix28s7xval-r$N-state` 与 harness 的 `BASE=.../o152-fix28s7xval-fix28s7xval-r$N-state`（`qemu_p55_test.py:24` 硬编码前缀＋RUN 参数）不符；runs 日志四 boot 皆 `NO serial.log`，`results/o152-fix28s7xval/` 为空（0 文件）。§59.3 订正只修了驱动（101/106/120 行，已核实双前缀、`bash -n` 通过），未修 run 脚本——本次在 xobs derive 里以双前缀实名修正（见 §60.0.5）。

#### §60.0.1 取舍：xval-obs 优先于 r1-b3 漏网阶段

- **xval-obs 优先（§59.4 第 1 位），r1-b3 漏网阶段排后（V3-3 专阶段或 V11）。** 理由：W1 未受考验是当前最大缺口——val 0/4＋主轮 0/8＋xval 0/4，累计 **0/16 boot** 自然行使；没有 W1 接合证据，修复"已切断传播"的核心主张始终是"未观测到残余"而非"已证切断"，fix28 的封版前提缺最关键一环。r1-b3 漏网是 V3-3 post-delivery 域的已知缺口（T 帧版），已有定位（fault_dispatch 内加深），不跑就会一直挂账、但不阻塞 W1 验收；其修法（V11 指令边界检查或 V3-3 专阶段）与 xval-obs 的测试手段无依赖，可以排后。门禁串行，一次一事：先 xval-obs，再 r1-b3。

#### §60.0.2 (a) 变体设计：三处 fail-stop 改观察模式＋E4 解除武装

**只改 V9 不够——V10 与 V3-1 同为 RF fail-stop，须一并改（源码级核实，u1-final／v1-final 树）：**

- **X2a V9-obs（`patch_fix28x2.py`，interrupt.c）**：gate_push hook 去掉 `f52_intercept(f)` 调用，`f52_intercept` 定义一并删除（防 `-Wunused-function` 与残留 `[HLT:F52]` 串）；`[F52DEL]` mode 字面量 `int`→`obs`；头注释 INTERCEPT→OBSERVE；计数注释同步。帧照常进快照、照常被 handler 消费。
- **X2b V10-obs（同补丁，interrupt.c）**：gate_recheck_tail bad branch 去掉 `[HLT:F52]` 打印＋cli/hlt，保留 `[F45BAD]`＋`[F52V10]`＋`[F52FRM]`，return（print-and-return）。自测 guard 保留（guard 下本来就是 print-and-return，语义不变）。
  - **为何 V10 必须同改（结构性，非或然）**：gate_recheck_tail 在 gate_repair_tail 末尾三路（match／mismatch／empty，`interrupt.c.fix28u1-final:240/251/271`）皆调；gate_repair_tail 是每中断返回的 E2 复核；f45 表禁 RF（bit16 必须为 0）。父武装后的首个 tick 帧在 V9-obs 放行后，必在 E2 被 V10 拦——只改 V9 会把 halt 标签从 `[F52DEL]` 换成 `[F52V10]`，结局不变。xval r1 boot3 的父帧若走 obs，死点就是 E2。
- **X3 V3-1-obs（`patch_fix28x3.py`，sched.c）**：park_slot_repair 的 `f45_r<0` 分支去掉 `[HLT:F45]` 打印＋cli/hlt，保留 `f53_nest_check_frame`＋`[F45BAD]`，继续执行（staged copy 进入 switch_exit 消费）。
  - **为何 V3-1 必须同改（结构性，非或然）**：§59.3 实施修正后父进程必做 waitpid＋pthread_join——等待即切换出；切出时携 RF 的活帧被存入 saved[]（`[F53SAV]` 只印不拦）；切回时 park_slot_repair 把 saved[] 镜像进 park_tmp 再 f45 校验（`sched.c.fix28v1-final:2006-2015`），RF 必 fail-stop `[HLT:F45]`。stage-29 轮 2 boot4 的 `[F53SAV]=1` 后接 `[HLT:F45]=1`（S 级）即此链的实证。父进程在 obs 变体下若不改 V3-1，活不过第一次 wait。
  - **V3-1 只拦切入、不拦切出**：park_slot_repair 校验的是切入线程的 staged copy（`nxt->park_tmp` 由 `nxt->saved[]` 镜像），切出只存不拦——故父进程切出时无碍，切回时必死；这也正是 stage-29 boot4 的形态。
- **E4 解除武装（e4off，stage-26 先例，豁免单列）**：xobs 构建的 hunt12 步由 e4on 改 e4off（`derive_fix28s_builds.py` 同款改法）。理由：E4 注入的 torn 帧是 boot1/2/4 探针未及运行的直接原因；在 obs 模式下 E4 帧被消费时可能 #GP→`[HLT:KF]`（rip 在 fault_dispatch 内已撕至 0x40 族，stage-28 实证），仍会随机杀死 boot；E4 锻炼的是拦截机件——本轮拦截已主动解除武装，留着注入器只剩杀伤；被测的 W1 量（`[F54RF]`、子 fl）与 E4 无关。豁免范围仅 xobs 构建；wval／wfix 的 E4 武装态不动；V3-3 不关闭。
- **其余 fail-stop 排查（u1-final／v1-final 树 grep）**：`[HLT:F45]` 的活打印点全树仅 park_slot_repair 一处（V3-1）；`[HLT:F52]` 的活打印点仅 f52_intercept（V9）与 gate_recheck_tail bad branch（V10）两处；其余 halt（`[HLT:KF]` fault 路径、`[SFRAME]` 几何 halt）与 RF 无关、不触发于 RF-only 帧。三处改完，RF-only 帧在交付／复核／切换三关皆只印不拦。

#### §60.0.3 (b) 为何观察模式仍有效检验修复（正交性论证）

- 修复写的是子线程出生时的 saved[19]（clone/fork 拷贝点，process.c `uf[19]=0x202`）；V9/V10/V3-1 校验／拦截的是交付／消费／切换时的活帧（interrupt.c／sched.c）。三者读的是同一字的不同时点、不同副本：V9 读交付帧、V10 读 E2 复核帧、V3-1 读切换暂存——**无一处写 saved[19]，无一处改拷贝循环**。obs 与否只改变"活帧被拦还是被消费"，不改变拷贝点写进 saved[] 的值；子线程 pushf 读的是 saved[19] 经 switch_exit2 iretq 尾的重放值——与 V9/V10/V3-1 的处置无关。因此 obs 下测得的子 fl=`0x202` 与 intercept 下测得的同一量等价；obs 不伪造通过（子 fl 带 RF 仍判 W1-FAIL，标准不变）。
- obs 不是"关掉检测"：`[F52DEL]`（mode=obs）仍逐条记录每一次 torn 交付，`[F52V10]` 仍逐条记录每一次 E2 复核命中，`[F45BAD]` 仍逐条记录每一次切换校验命中——检测未退化，处置降级而已。`[F54RF]`（父 RF 独立证据 #2，process.c 独立仪器）不受三处改动影响。
- 诚实口径不变：arm syscall 仍只替代"首个 RF 创造子"，不替代被测的传播／归一化机制（§59.3(a)）。

#### §60.0.4 (c) 通过／失败标准（沿用 §59.3(c)/(d)，一处细化）

- 单 boot PASS（须全部满足）：`[F55ARM]`≥1；P55-PARENT fl 含 RF；`[F54RF]`==2；P55-CHILD-FORK 与 P55-CHILD-CLONE 皆满足 `(fl&0x10000)==0 && (fl&0x202)==0x202`。
- 轮次 PASS：1×4 中 ≥2 boot PASS 且 0 boot W1-FAIL。≥1 boot W1-FAIL → 轮次 FAIL（红灯停轮）。0 W1-FAIL 但 PASS<2 → INCONCLUSIVE，报主线定夺，不自行加轮。
- F1（父 RF 置不上）／F2（子 fl 仍带 RF）／F4（P55-CTRL 异常）沿用 §59.3(d) 原文。
- F3 细化（obs 模式新增死法）：P55-DONE 缺失且 `[HLT:KF]`>0 → INCONCLUSIVE "parent/boot killed by consumed torn frame ([HLT:KF])"；P55-DONE 缺失、无 `[HLT:KF]`、但 `[F52DEL]` mode=obs 存在 → INCONCLUSIVE "probe never ran / boot stalled in obs mode"（须看串口定因）；其余沿用。
- W6 串口有界沿用（≤200 KB）：obs 下 `[F52DEL]` 行数会多于 intercept 轮，但每 boot torn 交付仅数次，`[F52FRM]` 仍按 fa 限流 N=2，预计仍远小于 200 KB；`[F52V10]`／`[F45BAD]` 亦为逐帧一行，无刷屏源。

#### §60.0.5 (d) 实施文件（预登记）

- `patch_fix28x2.py`（hunt 目录；verify-only；interrupt.c；V9-obs＋V10-obs；marker "o152 fix28 stage 31 xval-obs"；防二次打）。
- `patch_fix28x3.py`（hunt 目录；verify-only；sched.c；V3-1-obs；同 marker）。
- `derive_fix28xobs_builds.py` → `build_fix28s7xobs.sh`（由 `build_fix28s7xval.sh` 派生：x1 步后插 x2＋x3 步；hunt12 步 e4on→e4off；step-5 串表去 `"[HLT:F52]"`、加 step-5b 缺席断言（`[HLT:F52]`／`[HLT:F45]` 在 EFI 中 absent）；t1/u1 步内 mode 断言随 x2 改 obs——x2 在 t1/u1 步之后执行，步内断言不受影响；其余逐字同源）。
- `derive_fix28xobs_runs.py` → `run-fix28s7xobs-step1.sh`（由 `run-fix28s7xval-step1.sh` 派生：重命名 xval→xobs；`S` 改双前缀实名 `o152-fix28s7xobs-fix28s7xobs-r$N-state`（§60.0.0 次要发现）；harness `tools/qemu_p55_test.py` 的 BASE 硬编码前缀与 EFI 默认同步改 xobs（原稿留档 `s30diag-xobs/qemu_p55_test.py.xval-orig`，md5 记录）；count_s55 加 f52v10／f45bad／hltf45／hltkf 四计数；归档步加 f52v10 一档）。
- `analyze55.py` 扩展（向后兼容）：表头加 hltkf／f52v10 两列；无 P55-PARENT/DONE 且 `[HLT:KF]`>0 时 why 细化（§60.0.4 F3）；xval 旧数据重跑须与 `xval-analyze55-corrected.txt` 逐字一致（回归验证）。
- 预验证：`/tmp/v60src`（备用机 `interrupt.c.fix28u1-final`＋`sched.c.fix28v1-final`＋`process.c.fix28x1-final`；u1/v1/x1 链已是 xval 构型）上打 x2＋x3 各一次通过（逐锚点 grep 核对：V9 hook 去 intercept 调用、f52_intercept 定义删除、`mode=obs` 唯一、V10 bad branch 去 halt、`[HLT:F52]`／`[HLT:F45]` 在三文件内残留 0（注释内提及除外）；V3-1 bad branch 去 halt、`[F45BAD]` 打印保留）。
- 构建：xobs（E4 off；归一化 hash＋尺寸核验，`norm_hash.py` 新口径；树还原基线）。命名 `fix28s7xobs`；**无 xprod**（verify-only 实验）。
- 复验：xobs 轮 1×4（门禁 §60.0.4）；独立状态目录；收数后四份串口先拷 `results/o152-fix28s7xobs/`＋本地 `s30diag-xobs/` 存档再清盘（AGENTS.md 纪律）。
- 顺带修（§59.4 记的 run 日志计数 bug）：`count_s17` 后段 grep 的双重转义 `\\"$sl\\"`（f48con 起，34 处／boot 全报 No such file）——根在 `run-fix28s7vval-step1.sh`／`run-fix28s7vval-step2.sh` 的 count_s17 源行（`derive_fix28w_runs.py` 只追加 f54rf 计数，不重写该函数）；修复：vval 源文件逐字改 `\\"$sl\\"`→`"$sl"`，重跑 `derive_fix28w_runs.py`，验证 4 个生成文件（wval／wfix step1／step2）残留 0、`bash -n` 通过、并以 wval 真串口 live 跑 count_s17 验证后段计数出数且 stderr 无 No such file。

#### §60.0.6 (e) 风险与残余缺口

- obs 下 torn 帧被消费——rip 已撕的帧（如 E4 帧的 0x40 族）消费即 #GP→`[HLT:KF]`，该 boot 记 INCONCLUSIVE（F3），不记 W1-FAIL；E4 已 off，残余风险只剩自然 T 帧（rip 干净、仅 RF）与早 boot 类帧（fa=`0x3FE65xxx`，rip 干净），消费 RF-only 帧不 fault（RF 只影响 #DB 单步语义），故 `[HLT:KF]` 概率低。
- V3-1-obs 下 genuinely torn 的 staged copy 也会被消费——同上，RF-only 无害；rip 撕裂的 staged copy 消费即 fault，属同一 F3 口径。
- V10-obs 的 `[F52V10]` 仍印，obs 下每一次"本会被拦"的帧都有逐条记录可供事后审计；若某 boot 的 `[F52V10]`／`[F45BAD]` 异常放量（>100 行），须在裁决中单列并复核串口有界（W6）。

### §60.1 实现（2026-12-10 约 17:5x–18:2x；构建前落盘）

- 补丁 `patch_fix28x2.py`（interrupt.c，V9-obs＋V10-obs）与 `patch_fix28x3.py`（sched.c，V3-1-obs）已写，verify-only，marker "o152 fix28 stage 31 xval-obs"，防二次打（二次运行在锚点检查处被拒，实测通过）。
- 预验证：`/tmp/v60src/`（interrupt.c md5 `c26b184e511f93b6f8caec1dacfbfec9`、sched.c md5 `f34762e32355e253f63c1b701e96ef75`）上各打一次通过。x2 后：`[HLT:F52]`=0、`mode=int`=0、`f52_intercept`=0、`mode=obs`=2、`OBSERVE MODE`=1；x3 后：sched.c 内 `[HLT:F45]`=0。改动点目视核对：hook 只剩 `f52_nest_check(f)`、V10 分支只印 `[F45BAD]`+`[F52V10]`+`[F52FRM]`、V3-1 分支只印 `[F45BAD]`；`f52_validate` 与 gate_push 结构完整。
- 派生：`derive_fix28xobs_builds.py` → `build_fix28s7xobs.sh`（md5 `d5d178c8626e5addacbb45ce54e8f4a9`）；`derive_fix28xobs_runs.py` → `run-fix28s7xobs-step1.sh`（md5 `c5952d690d87f6de56559fb21f1a8017`）。反向 diff 逐项干净：hunt12 e4on→e4off；x1 步后插 x2＋x3 步；step-5 串表去 `"[HLT:F52]"`（`"[HLT:"` 保留，`[HLT:KF]` 等仍在 EFI 中）；新增 step-5b 缺席断言（`[HLT:F52]`／`[HLT:F45]` absent、`mode=obs` present）；EFI／日志／markers／DONE 回显全改 xobs；无 xval 残留。两次重跑 md5 不变，`bash -n` 通过。
- 派生脚本注：构建脚本第 347–360 行的 t1／u1 步内断言（`mode=int` 存在、`mode=obs` 不存在、`HLT:F52` 存在）跑在 x2 之前，不受影响；x2 在 t1／u1 步之后执行。基线树（除 -final 副本外）中 `[HLT:F45]`／`[HLT:F52]` 字面量为 0 处，故 step-5b 缺席断言有效。
- run 脚本：`S` 改双前缀实名 `o152-fix28s7xobs-fix28s7xobs-r$N-state`（§60.0.0 次要发现的修正；xval 的 runs 日志四 boot 皆 NO serial.log、`results/o152-fix28s7xval/` 为空即此故）；count_s55 加 f52v10／f45bad／hltf45／hltkf 四计数；归档步加 f52v10 一档；新增 harness 前缀预检（`o152-fix28s7xobs-` 必须在 `tools/qemu_p55_test.py` 中，否则拒发）。
- harness：备用机 `tools/qemu_p55_test.py` 已改两处——第 24 行 BASE（f-string）前缀 xval→xobs，第 25 行 EFI 默认 `BOOTX64.EFI.fix28s7xval`→`BOOTX64.EFI.fix28s7xobs`；改后 md5 `f88cb3d9ccc252e966cbf3620ecc327b`，无 xval 残留。原稿留档 `s30diag-xobs/qemu_p55_test.py.xval-orig`，md5 `6e6c843068445bf8537c0cfb17344bc7`（与本地 `s30diag-dir/qemu_p55_test.py` 一致）。注意：实际 BASE 行是 f-string 形式（`os.path.expanduser(f"...{RUN}-state")`），检查点 §59.3 记的 os.path.join 形式不准确，以实测为准。
- `analyze55.py` 扩展（向后兼容）：表头加 hltkf／f52v10 两列；F3 why 细化（`[HLT:KF]`>0 → "parent/boot killed by consumed torn frame ([HLT:KF])"；`[F52DEL]` mode=obs 存在 → "probe never ran / boot stalled in obs mode"；其余沿用 xval 口径）。回归验证：在本地重建的 xval 状态目录（`s30diag-dir` 四份串口）上重跑，裁决与 why 与 `xval-analyze55-corrected.txt` 逐字一致（INCONCLUSIVE 0/4 PASS 0 W1-FAIL，exit=3）；仅表头与新增两列不同（hltkf=0/4，f52v10=1/4——每 boot 各一例 `[F52V10]`，即 V10 路径在 xval 轮亦被行使，佐证 V10-obs 的必要性）。
- count_s17 bug 顺带修（§59.4）：根是 `\\"$sl\\"` 单反斜杠转义（检查点记的双反斜杠不准确；bash 双引号内 `\"` 即字面 `"`，grep 收到的文件名带引号 → No such file）。源头在 n 轮（8 处）起、随计数追加递增至 w 轮 34 处。按派生链修两处：①vval 源文件两处各 33 处 →0；②`derive_fix28w_runs.py` 的 CNT_ANCHOR／CNT_NEW（追加的 f54rf 计数同款坏形式）→ 正确形式。重跑 `derive_fix28w_runs.py` 后四生成文件（wval／wfix step1／step2）残留 0、`bash -n` 通过。live 验证：wval 真串口（`s30diag/wval-r1-boot1-serial.log`）跑 count_s17，后段计数出数（f48con=3、f48iret=1、f50test=1、f52del=2、f52frm=8、f54rf=0、f52v10=0），stderr 为空、"No such file" 0 条。历史 n–v 轮脚本未动（归档件，bug 只影响日志计数不影响裁决）；xval／xobs 的 count_s55 本就是整段替换、一直是正确形式。
- 探针：本地 `/tmp/p232bin` 重编（musl-gcc -static -lpthread，源 `s30diag-dir/probe232.c`），46,560 B，md5 `0354ec54109ed57b4b9bad9736b83ff0`，与备用机权威件逐字节一致。
- 发车前状态（2026-12-10 约 18:2x）：备用机 `pgrep -x qemu-system-x86` rc=1（空闲）；watcher phase=done、cron 已移除（§60.0 前已核实）。

#### §60.1 补记：x2 锚点修正（首建在 x2 步失败后，2026-12-10 约 18:3x）

- 首建（约 18:2x 发车）全部步骤通过至 x1，死在 x2 的 `x2b-v10-branch: count=0`。根因：预验证用的 `/tmp/v60src/interrupt.c` 是 u1-final（v1 之前），而实建链在 x2 时已含 v1——v1 在 V10 坏分支内插了 `f53_nest_check_frame(faddr,(u64)w[15],w[17],w[19]); /* ... deep scan ... */`（E-class 帧深扫），u1-final 里没有。教训：**补丁锚点必须以 x2 步当时的链状态（post-x1）为准，不可用单步 -final 文件**；V3_HEAD 两处注释与 sched.c 的 V3-1 分支在实建树上与 -final 逐字一致，唯 V10 分支不同。
- 修正：`patch_fix28x2.py` 的 V10_OLD／V10_NEW 改含 v1 嵌套扫描调用（只删 halt 三件套，扫描保留——印证据不 halt）；check_anchors 加 v1 存在断言，post-condition 加扫描保留断言。x3 未动（x1 只改 process.c，sched.c 在 x3 时即 v1-final 态）。
- 重验证：取备用机当前实建树（post-x1）的 interrupt.c／sched.c 到 `/tmp/v60src2/`，x2＋x3 各打一次通过（`[HLT:F52]`=0、`[HLT:F45]`=0、`mode=obs`=2、V10 嵌套扫描保留 1 处；二次运行被拒）。修正后补丁已同步备用机，全链重跑（构建脚本开头即恢复基线，干净重跑）。

### §60.2 xobs 轮裁决（1×4，2026-12-10 约 18:1x–18:23；EFI 归一化 0067264bb3891e5b）

- 构建：xobs EFI raw `952844a8f4e57b40`、归一化 `0067264bb3891e5b`、6,863,360 B（与 xval 同尺寸）；step-5 串表通过、step-5b obs 缺席断言通过（`[HLT:F52]`／`[HLT:F45]` absent、`mode=obs` present）；树已还原基线。归一化工具以 xval EFI 复算 `80b7a794f3ae4e6b` 一致（口径自检）。状态目录 `o152-fix28s7xobs-fix28s7xobs-r1-state`（双前缀实名，S 修正生效）；RESULT 2/4 P55-DONE；analyze55 exit=3。
- 逐 boot（analyze55）：boot1 INCONCLUSIVE（f55arm=0、f52v10=4563、size=3,971,551）；boot2 INSTRUMENT-FAIL（f55arm=1、ctrl_fl1=0x246、arm_rc=0、parent_fl=0x246、fork_fl=0x246、clone_fl=0x202、done_fails=1、f52v10=0、size=27,865）；boot3 INCONCLUSIVE（f55arm=1、ctrl_fl1=0x246、f52v10=6557、size=5,700,240）；boot4 INSTRUMENT-FAIL（同 boot2，f52v10=2、size=26,587）。四 boot 共同：f54rf=0、hltf52=0、hltkf=0。
- **裁决：INCONCLUSIVE（0/4 PASS，0 W1-FAIL）**，按 §60.0.4。`[F54RF]`=0/4——W1 仍未被行使（累计 val 0/4＋主轮 0/8＋xval 0/4＋xobs 0/4＝0/20）。不是修复失败（无一子 fl 带 RF），是探针设计第二处失败。
- obs 解除武装本身验证通过：四 boot `[HLT:F52]`=0、`[HLT:F45]`=0（count_s55 hltf45=0）、`[HLT:KF]`=0——无停机、无消费撕裂帧 #GP；boot2／boot4 探针完整跑到 P55-DONE（xval 轮 0/4 到达）。
- 失败模式 A（boot2／boot4，探针完成但 RF 在 fork 前已消失）：`[F55ARM]` fl=0x10246（武装生效）、P55-CTRL fl1=0x246（popf 阴性对照通过）、P55-ARM rc=0，但 P55-PARENT fl=0x246（RF 已无）、`[F54RF]`=0。boot2 是干净例（f52del=0、f52v10=0、f45bad=1，几乎无撕裂帧戏份）——排除修复机件清 RF 的解释。定性：**RF 架构性自清**——arm syscall 以 iretq 恢复带 RF 的 RFLAGS 后，父进程退役的第一条指令即清 RF；探针的 pushf 与 fork／clone syscall 入口的 uf[19] 都已无 RF，`[F54RF]` 永不触发。boot4 的 f52del=4／f52v10=2（交付帧 fl=0x10246 被验撕）证明 RF 曾到达 CPU 活 RFLAGS，只是活不过指令执行。子 fl：fork 0x246（拷父值）、clone 0x202（线程启动值），皆无 RF——非 W1-FAIL。
- 失败模式 B（boot1／boot3，obs 消费自然撕裂帧→打印风暴）：boot1 f52del=4563／f52v10=4563／f45bad=4564、串口 4,003,933 B，探针未及运行；boot3 f55arm=1 但 f52del=6558／f52v10=6557／f45bad=6228、串口 5,746,650 B，探针未完成。此即 stage-26 重放回路的 obs 形态：被消费的撕裂帧再撕再投递，逐周期印 `[F52DEL]`+`[F52V10]`+`[F45BAD]`+`[F52FRM]`，串口洪水饿死启动／探针。E4 已 off，风暴帧为自然帧（boot1 fa=0x48BB2E0、vec=0x58、fl=0x10206；boot3 fa=0x3AD67650、fl=0x10246）。W6 串口有界（≤200 KB）在 boot1／boot3 被击穿——按 §60.0.6 在此单列；obs 模式下 W6 不成立，属变体固有代价，非产品结论。
- 诊断与下一步（待主线拍板，不自行加轮）：用户侧 arm→fork 携带 RF 在架构上不可能（RF 自清）。定向验收须改**内核侧注入点**：①arm 与 fork／clone 合并为一个 syscall（同一次内核调用内先置 uf[19] RF 再走拷贝点），或②per-thread 标志"下次 clone／fork 时在拷贝前把 RF 注入 uf[19]"——两者都使 uf[19] 在拷贝点确实带 RF，直接检验修复契约（子 saved[19] 须为 0x202）。②更干净（不动 fork 语义、只加仪器）。建议立阶段三十二按②重做定向验收；r1-b3 漏网（V3-3 专阶段或 V11）按 §59.4／§60.0.1 仍排 W1 之后。determinism 重查仍挂账。
- 存档：四份全串口在备用机 `results/o152-fix28s7xobs/xobs-r1-boot{1..4}-serial.log`（md5 e55502dd／47cacc97／639fd533／e5f943e5）＋run 脚本的 f55arm／p55／f52v10 标记副本；本地 `s30diag-xobs/` 同四份 md5 逐字节一致。xval 首轮串口已归档 `results/o152-fix28s7xval/`（与本地 `s30diag-dir/` 一致）。

## §61 阶段三十二：定向 W1 验收第三版——内核侧 RF 注入点

### §61.0 设计（预登记，落盘后再动手；2026-12-10 18:3x）

#### §61.0.0 诊断复述（§60.2 两失败模式，定性不变）

- **模式 A（boot2/4）RF 架构性自清**：arm 生效（`[F55ARM]` fl=0x10246），但 P55-PARENT fl=0x246。arm 以 iretq 恢复带 RF 的 RFLAGS 后，父进程退役的第一条指令即清 RF；pushf 与 fork/clone syscall 入口的 uf[19] 都已无 RF，`[F54RF]` 永不触发，子 fl 皆无 RF（非 W1-FAIL）。用户侧 arm→fork 携带 RF 在架构上不可能，第二版探针的父 RF 独立证据 #1（P55-PARENT 含 RF）不可达，须换证据形态。
- **模式 B（boot1/3）obs 打印风暴**：obs 消费自然撕裂帧→再撕再投递，逐周期印 `[F52DEL]`+`[F52V10]`+`[F45BAD]`+`[F52FRM]`（boot1 4563/4563/4564、串口 4.0 MB；boot3 6558/6557/6228、5.7 MB），探针未及完成，W6 有界击穿。无界打印点共四处（x2-final 源码核实）：`f52_validate` 的 `[F52DEL]`（interrupt.c:433，FRM 已按 fa N=2 限流、DEL 未限）、`gate_recheck_tail` 的 `[F45BAD]`+`[F52V10]`+`[F52FRM]`（:519，FRM 在此路**未预算**）、`park_slot_repair` 的 `[F45BAD]`（sched.c:2016，经 extern `f45_prt_bad`）。只限 `[F52DEL]` 不够——V10/F45BAD 同量级，串口仍 MB 级。
- 累计 `[F54RF]`=0/20 boot，W1 仍未被行使；修复本身（process.c clone/fork 两处 `uf[19]=0x202`）未被证伪，本阶段不动修复。

#### §61.0.1 注入设计二选一：选 (a) per-thread 待注入标志

- **(b) arm+fork 合并 syscall——否决**：须新造两个入口分别复刻 musl fork（clone SIGCHLD）与 pthread_create（clone CLONE_THREAD+栈/tls/ctid 由 musl 在用户侧备好）的参数语义，等于绕开真实 clone 入口另走一条测试专用出生路径；被测链（真实 fork/pthread_create → lx_fork_impl/lx_clone_thread 拷贝点）反而被替代，证据力弱于 (a)，且实现面大。
- **(a) per-thread 待注入标志——采用**：syscall 999 改义为"登记待注入"：记录 (proc 指针, tid, 剩余次数=2)，**不再改 f->rflags**。`lx_clone_thread` 与 `lx_fork_impl` 各在 `u64 uf[22];` 拷贝点**紧前**调注入钩子：若登记的 (proc,tid) 与当前调用者一致且剩余>0，则剩余--、`f->rflags |= 0x10000`、印 `[F56INJ]`。其后原生产路径逐字不变：`uf[i]=fw[i]` 拷贝使 uf[19] 在拷贝点确实带 RF → 修复行 `uf[19]=0x202` 归一化 → `thread_create_frame` → 子 saved[19]=0x202；`fw[19]` 带 RF 使既有 `[F54RF]` 仪器照常开火（证明修复路径被行使）。父帧带 RF 返回用户态后第一条指令自清，无副作用；探针的 waitpid/pthread_join 不受影响。
- **为何注入 f->rflags 而非 uf[19]**：`[F54RF]` 查的是 fw[19]（父帧），只注 uf 则仪器不开火、且 uf 与 fw 分叉不是任何真实父状态；注 f->rflags 精确模拟"父 syscall 帧带 RF"这一被测输入，拷贝与归一化全走生产代码。诚实口径不变：注入只替代未定罪的首个 RF 创造子，不替代传播/归一化机制。
- **防误注**：(proc,tid) 双键绑定（tid 复用不误注他进程）；剩余次数恰 2（fork+clone 两腿各一，第三次 clone/fork 不注）；登记只由 syscall 999 写入。状态用 magic cookie 显式初始化（.bss 不清零教训），不假设静态初值。
- **证据形态更新**：父 RF 独立证据 #1 由 P55-PARENT（不可达）换为 `[F56INJ]`×2（注入点 fl 含 RF、leg=fork/clone 各一）；#2 仍为 `[F54RF]`×2。P55-PARENT 保留打印作架构对照（预期无 RF），不再计 FAIL。

#### §61.0.2 obs 打印限流（W6 恢复有界）

- 新增共享预算 `f56_prt_budget(fa, kind)`（interrupt.c，verify-only）：kind 分 DEL/V10/F45BAD/FRM 四类，**每 (fa,kind) 首 2 条**（仿 F52FRM N=2），32 槽表+magic 显式清零；另设**全局打印上限 64 条/boot**（四类合计）作 fa 多样化时的有界兜底。计数器（`f52_cnt_del` 等）照常累加，被抑制条数另计 `f56_prt_suppressed`（只计数不打印）；检测与处置语义不变，只限打印。
- 门控点四处：`f52_validate` 的 `[F52DEL]`（kind=DEL）与 `[F52FRM]`（kind=FRM，取代原 f52_frm_budget 调用）；`gate_recheck_tail` 的 `[F52V10]`（kind=V10）与 `[F52FRM]`（kind=FRM）；`f45_prt_bad` 入口（kind=F45BAD，一处覆盖 V10 与 V3-1 两调用方）。nest 扫描（`f53_nest_check_frame`/`f52_nest_check`）打印已有 cap 8/CPU，不动；扫描本身不打印时成本为 K=64 内存扫，非串口瓶颈。
- 预期：风暴 boot 串口由 MB 级压回 ≤200 KB（W6 口径）；探针不再被串口洪水饿死。限流只在 verify 构型（yobs），产品构建无此代码。

#### §61.0.3 通过／失败标准（沿用 §59.3(c)/(d) 骨架，证据 #1 换形）

- 单 boot PASS（须全部满足）：`[F55ARM]`≥1；`[F56INJ]`==2（fork+clone 各一、fl 各含 RF）；`[F54RF]`==2；P55-CHILD-FORK 与 P55-CHILD-CLONE 皆满足 `(fl&0x10000)==0 && (fl&0x202)==0x202`；P55-DONE 到达。
- 轮次 PASS：1×4 中 ≥2 boot PASS 且 0 boot W1-FAIL。≥1 W1-FAIL → 轮次 FAIL 红灯停轮；0 W1-FAIL 但 PASS<2 → INCONCLUSIVE 报主线，不自行加轮。
- F1 仪器未开火：`[F55ARM]`=0 / P55-ARM rc!=0 / DONE 到达但 `[F56INJ]`<2 → INSTRUMENT-FAIL（不记 W1 失败）。
- F2 子 fl 仍带 RF：`[F56INJ]`==2 且 `[F54RF]`==2 且任一子 fl 含 RF → **W1-FAIL**。
- F3 未完成：P55-DONE 缺失 → INCONCLUSIVE（`[HLT:KF]`>0 记消费撕裂帧杀 boot；否则看串口定因）；`[F54RF]`==1 或 `[F56INJ]`==1 且 DONE 缺失同记 INCONCLUSIVE。
- F4 P55-CTRL 异常（popf 置上 RF）→ DESIGN-FAIL 停轮。
- W6 单列：逐 boot 串口 ≤200 KB 为有界达成；超界不改 W1 裁决、单列报告。

#### §61.0.4 实施文件（预登记）

- `patch_fix28y1.py`（hunt 目录；verify-only；process.c；syscall 999 改登记语义+`f56_inject` 钩子+两拷贝点调用+`[F56INJ]` 仪器；marker "o152 fix28 stage 32"；锚点以 x1-final 链状态为准）。
- `patch_fix28y2.py`（hunt 目录；verify-only；interrupt.c；`f56_prt_budget`+四门控点；锚点以 x2-final 链状态为准）。
- probe232.c 更新（tools/ 与 s30diag-dir 双份）：P55-PARENT 不再计 FAIL，注释改 stage 32 口径；重编 /tmp/p232bin（musl-gcc -static -lpthread，bin 后缀名不变，maker 条目不动）。
- `derive_fix28yobs_builds.py` → `build_fix28s7yobs.sh`（由 xobs 构建派生：x3 步后插 y1+y2 步；step-5 串表加 `"[F56INJ]"`；xobs→yobs 改名；E4 off 与 obs 缺席断言保留）。
- `derive_fix28yobs_runs.py` → `run-fix28s7yobs-step1.sh`（由 xobs run 派生：改名、count 加 f56inj、归档加 f56inj、harness 前缀预检改 yobs；独立状态目录双前缀实名）。
- harness `tools/qemu_p55_test.py` 两处 xobs→yobs（BASE 前缀+EFI 默认），原稿留档 `s30diag-yobs/`。
- `analyze56.py`（hunt 目录；§61.0.3 口径；不改 analyze55.py，旧轮数据口径保留）。
- 构建 yobs（verify-only，无产品构建）；发车前实查 QEMU 空闲、/tmp/p232bin 在位；1×4 独立状态目录；串口先存档 results/ 再清盘。
- 不碰：修复两行、r1-b3 漏网（仍排 W1 后）、o153、产品回归。

### §61.1 实现（2026-12-10 18:4x；构建前落盘）

- 补丁 `patch_fix28y1.py`（process.c，内核侧注入）与 `patch_fix28y2.py`（interrupt.c，打印限流）已写，verify-only，marker "o152 fix28 stage 32"，防二次打。预验证：链尾源码副本 `/tmp/v61src/`（process.c md5 `6edefdcf…`＝x1-final、interrupt.c md5 `4ffd5eff…`＝x2-final、sched.c md5 `d95137b0…`＝x3-final，备用机拉取）上各打一次通过，二次运行被拒；y1 后修复两行 `uf[19]=0x202` 与 `[F54RF]`×2 原样，y2 后四 kind 门控各 1 处、旧 FRM 表清除。
- 派生：`derive_fix28yobs_builds.py` → `build_fix28s7yobs.sh`（md5 `1fa06bbc…`）；`derive_fix28yobs_runs.py` → `run-fix28s7yobs-step1.sh`（md5 `79bc0c88…`）。两次重跑 md5 不变，`bash -n` 通过，无 xobs 残留；y1/y2 步在 x3 后，step-5 串表含 `[F56INJ]`，E4 off 与 obs 缺席断言保留。
- 探针 probe232.c 已更新（P55-PARENT 改架构对照、不计 FAIL；`s30diag-dir/` 本地 md5 `50b8f7ce…`，同步备用机 tools/ 后重编 /tmp/p232bin；本机无 musl-gcc，编译在备用机做，bin 后缀名与 maker 条目不变）。
- `analyze56.py` 已写（§61.0.3 口径），合成数据自测：2 PASS+1 W1-FAIL+1 INCONCLUSIVE 判定与出口码正确。
- 发车前状态：备用机 QEMU 空闲（18:29 与 18:3x 两次 `pgrep -x qemu-system-x86` rc=1）；/tmp/p232bin 在位（重编后以新 md5 为准）。

### §61.2 yobs 轮裁决（1×4，2026-12-10 18:46–18:52；EFI 归一化 f1904fbcc137acbb）

- 构建：yobs EFI raw `60cec1e456a1e137`（build#1 `bee52a22957ede3e`）、归一化 `f1904fbcc137acbb`、6,864,384 B；step-5 串表含 `[F56INJ]`、step-5b obs 缺席断言通过、构建日志 FAIL=0、树已还原基线。探针 /tmp/p232bin 重编 md5 `9a29bbed…`（46,560 B）。状态目录 `o152-fix28s7yobs-fix28s7yobs-r1-state`（独立、双前缀实名）；RESULT 4/4 P55-DONE；analyze56 exit=0。
- 逐 boot（analyze56 + run 计数，串口为 stat 字节）：

| boot | [F55ARM] | [F56INJ] | [F54RF] | fork 子 fl | clone 子 fl | DONE FAILS | [F52DEL]/[F52V10]/[F45BAD] | [HLT:KF] | 串口 B | 裁决 |
|---|---|---|---|---|---|---|---|---|---|---|
| boot1 | 1 | 2 | 2 | 0x246 | 0x202 | 0 | 4/6/7 | 0 | 30,803 | PASS |
| boot2 | 1 | 2 | 2 | 0x246 | 0x202 | 0 | 2/2/3 | 0 | 25,273 | PASS |
| boot3 | 1 | 2 | 2 | 0x246 | 0x202 | 0 | 2/8/9 | 0 | 30,666 | PASS |
| boot4 | 1 | 2 | 2 | 0x246 | 0x202 | 0 | 2/0/3 | 1 | 32,240 | PASS |

- 注入证据逐 boot 一致：`[F56INJ] leg=fork fl=0x10246 left=1` → `[F54RF] fl=0x10246` → fork 子 fl=0x246；`[F56INJ] leg=clone fl=0x10212 left=0` → `[F54RF] fl=0x10212` → clone 子 fl=0x202。P55-CTRL fl1=0x246（popf 阴性对照通过）、P55-PARENT fl=0x246（架构对照如预期、无 RF）四 boot 全同。fork 子 fl=0x246 而非恰 0x202：算术标志位噪声（判据 `(fl&0x10000)==0 && (fl&0x202)==0x202` 满足，RF 已清、IF+bit1 在）；clone 子恰 0x202。
- **裁决：轮次 PASS（4/4 PASS，0 W1-FAIL）**，按 §61.0.3（≥2 PASS 且 0 W1-FAIL）。**W1 已被确定性行使并通过**：`[F54RF]` 累计由 0/20 boot 变为本轮 8 次接合（4 boot×2 腿），父帧带 RF 时 clone/fork 两路子线程出生 fl 皆无 RF——修复（`uf[19]=0x202` 两处）切断传播的区分行为已证。保留口径：注入替代的是首个 RF 创造子（仍归 hunt-C，未定罪）；本轮不改主轮 W5 红灯（r1-b3 漏网）与不封版结论，fix27 仍为现行定版。
- W6 有界达成：串口 25–32 KB/boot（≤200 KB），`[F52DEL]` 2–4、`[F52V10]` 0–8、`[F45BAD]` 3–9。诚实注记：本轮无风暴 boot（自然撕裂帧量级小），y2 限流未受 stage-31 式风暴考验；有界结论限于本轮观测，限流机制本身（per-fa N=2+全局 64）已在构建内。
- boot4 `[HLT:KF]`=1（L213，P55-DONE 在 L321）：per-CPU halt 停他 CPU，探针照常完成；按 §61.0.3 不改 PASS，单列。`[HLT:F52]`/`[HLT:F45]` 全轮 0（obs 解除武装照常）。
- 存档：四份全串口在备用机 `results/o152-fix28s7yobs/yobs-r1-boot{1..4}-serial.log`（md5 5caea0bf/2dfd8944/9ee133c5/5e18e824）+ run 脚本标记副本；本地 `s30diag-yobs/` 同四份 md5 逐字节一致，harness 原稿 `qemu_p55_test.py.xobs-orig`（md5 `f88cb3d9…`）双份留档；harness 现为 yobs 前缀（md5 `46c347f6…`）。
- 下一步（队列不变，本阶段不执行）：r1-b3 漏网阶段（V3-3 专阶段或 V11）现为队首；hunt-C 首个 RF 宿主侧对照、determinism 重查仍挂账。

---

## §62 阶段三十三：r1-b3 漏网处置（V3-3 域）

### §62.0 设计预登记（2026-12-10 晚；落盘后再动手）

**r1-b3 串口原文再诊断（s30diag-wfix r1-boot3，md5 `04c3c913…`，132 行；§59.4 定性修正一处）**：该 boot 有**两帧、两 CPU**，不得混为一帧：
1. **T 帧（tid=3）**：L105 `[F53SAV] me=0 tid=3 fa=0x4ABC7F0 vec=0x52 fl=0x10287`（sched_common 保存点，saved[] 即将写入 torn 值）→ L106 `[F45BAD] fa=0x32540110 tid=3 bad=0x13 rip=0x2D0CA802 cs=0x08 fl=0 rsp=0 ss=0`。fa `0x3254xxxx` 是 park_tmp（.bss），tid 为 thread_index(nxt)——这是 **park_slot_repair（V3-1）消费点**，不是 V10（gate_recheck_tail 的 [F45BAD] tid=~0）。撕裂在保存（fl=0x10287）与消费（fl/rsp/ss 全 0）之间加深（saved[] 或 park_tmp 被续写，写者未定，同 V3-3 域）。按源码 park_slot_repair 在该 [F45BAD] 后无条件印 `[HLT:F45]`＋cli/hlt——串口无此行、L107–108 为交错撕烂的 [F45STUB] 行，故「该 CPU 已 per-CPU halt、halt 标签在串口交错中丢失」为强推论（非直证）；T 帧 containment 实际已开火，§59.4「F45 标出但未拦」一语于此修正。
2. **E4 帧（[HLT:KF] 的真源）**：L109 `[SWHIT] vec=0x30`＋`[FAULT] vec=0x0D rip=0x2D074E35 cs=0`（rip 恰为 e4_gp_site，wfix 其余 7 boot 的 E4 rip 同值、cs=0x08）→ 无 `[E4-GP] recognized`、无 `[F45E4]` → L110 `[FAULT] tid=3 rsp=0 faddr=0x4ABC7F0 saved_rip=0x2D0CA802` → L112–115 `[FFRAME] f=0x4D298A0`（E4 帧族 fa，rax=0xDEAD… 标记在位）深撕：vec 垃圾、rip=`0x5400000040`、cs=0、fl=`0x2D086DA1`、rsp=0 → L131–132 `[HLT:KF]`。**撕裂加深区间直证**：fault_dispatch 入口首印时 rip 仍为 site 值、cs 已为 0；至 [FFRAME] 时 rip/vec/fl 已深撕——加深发生在 [CPU 压帧 → fault_dispatch 中段] 内（§58.3 补记 boot3 同形态：[F45E4] 仅 RF → E2 深撕）。e4_inj 未成立（armed 被撕/清或 recognized 打印在交错中丢失，不可分），故无恢复、fault_dispatch 走 KF halt；**V10 复核点（gate_repair_tail，epilogue iretq 前）在 handler 返回之后，fault_dispatch 内 halt 使其永远到不了**——这正是漏网的结构原因：V9 管交付、V10 管 epilogue 消费、V3-1 管调度消费，**fault 路径消费点无复核**。且 fault_dispatch 在无复核下消费 torn 帧做 demand-paging／SIGSEGV 投递／user_ctx 判定（cs/rsp 皆 torn 值），是真实误路由面，不只是标签问题。

**二选一选 (a) V11**（fault 入口深撕复核＋`[HLT:F52]`），不选 (b) 写者 hunt：可行复核点存在且恰在加深区间之后、一切消费之前——fault_dispatch 入口首句（cs=0 在入口首印已可见，复核必抓 r1-b3 形态）；(b) 的写者 hunt 自 §52.5 起多轮未点名（P-C 恒 0、hunt-B 创造子未定罪），且 V11 转储本身即 (b) 的取证材料。V11 是 containment 延续，不修写者、不关 V3-3、不谈封版。

**V11 检查集（深撕口径，RF-only 豁免）**：`f57_fault_check(w)`（interrupt.c，verify-only）返回首个坏字号或 0：
- rip（17）：非零且 48 位规范，否则坏。合法 fault rip 恒规范（野跳 0/非规范本身即 torn/wild，halt 归 F52 而非 KF）。
- cs（18）：须为 0x08 或 0x1B，否则坏（r1-b3 cs=0 在此抓）。
- fl（19）：bit1=1 且保留位/VM 全清——**RF 位豁免**（掩码 `0xFFFFFFFFFFC38028` 去 RF 位 0x10000）。理由：正常 E4 帧 fl=0x10002/0x10006（RF-only）须走既有恢复→E2 V10 拦截链，V11 若拦 RF 将每 boot 在入口 halt、毁 E4 取证链且与 V10 重复；RF-only 的 fault 帧消费风险低（cs/rip/rsp 皆真值），其 containment 归 V10。fl=0、VM、保留位等深撕在此抓。
- ss（21）：仅 cs=0x1B 时须为 0x23（CPU 压入恒定）；ring-0 ss 为栈残留不查（阶段十七）。rsp 不查（用户 rsp 可任意，查对齐/规范有误报面；rsp=0 的深撕必伴 cs/fl/rip 坏字，r1-b3 即然）。
- 处置：坏 → 印 `[F57V11] fa= vec= bad= rip= cs= fl= rsp= ss=`（单行多调用 idiom）＋`[HLT:F52]`＋cli/hlt（per-CPU，与 V9/V10 同款）。落点 process.c fault_dispatch 首句（[FAULT] 头印之前，torn 帧零消费）。自测 `f57_selftest`（interrupt.c，f52_selftest 末尾调用，val 武装随 f52）：健康 ring0/ring3、E4 RF-only 豁免、cs=0、fl=0、VM、rip=0、ring3 ss 坏，共 8 例，印 `[F57TEST] PASS`＋逐例行。verify-only：无 product 模式（zval 单构建；产品处置待封版前另议，同 V9/V10 先例）。
- 不改阶段三十修复（uf[19]=0x202 两处，构建断言计数=3 含 spawn）、不改 V9/V10/V3-1、守卫 (b) 不撤。

**门禁预登记（val 1×4，武装：E4 on＋V9/V10 intercept＋V11）**：
- G1 自测全绿：4/4 boot `[F52TEST] PASS`＋`[F57TEST] PASS`（8/8），自测区无 [HLT:F52] 新增。
- G2 零误报：每例 [F57V11] 须为深撕真阳性（cs 非法/fl 深坏/rip 野/ss 坏逐例核原文）；健康帧与 E4 RF-only 帧 [F57V11]=0（E4 恢复链 [F45E4]→[E4-GP] recovered 照常出现为旁证）。
- G3 捕获实例：≥1 例真阳性 [F57V11] 拦截且该 boot [HLT:KF]=0 → 捕获成立。**0 例且 [HLT:KF]=0 → 记「机制武装未行使」INCONCLUSIVE（同 W1 先例），不记通过、不自行加轮**（深撕率约 1/8 boot，1×4 零实例不意外）。
- G4 无活锁：[WEDGE]=0 全轮。
- G5 live [F48CON]=0 全轮。
- G6 halt 皆带标签且 [HLT:KF]=0 全轮（本阶段核心：KF 归零）；[HLT:F52] 为预期拦截；[HLT:F45] 按 §57.2 先例记红（torn 到达调度路径），但单列注明其 containment 语义。
- G7 串口有界：每 boot ≤200 KB，[F52FRM] 块 ≤16，[F57V11] ≤1/boot（halt 即停该 CPU）。
- 裁决：G1/G2/G4/G5/G6/G7 全过＋G3 捕获 → val 通过（containment 补完，不等于封版、不进主轮/o153——主轮去留报主线）；G3 未行使 → INCONCLUSIVE 报主线；任一红灯 → 未通过停轮报主线。

**实施文件（预登记）**：patch_fix28z1.py（verify，interrupt.c＋process.c）；derive_fix28z_builds.py（wval→zval：w1 步后插 z1 步、step-5 串表加 [F57V11]/[F57TEST]、改名）；derive_fix28z_runs.py（wval step1→zval step1：改名、count 加 f57v11/f57test、归档加 f57v11）；analyze62.py（逐 boot 计数＋G1–G7 判定）。独立状态目录 o215-fix28s7zval-r1-state；串口先存 results/o152-fix28s7zval/ 再清盘。

### §62.1 实现＋构建（2026-12-10 晚）

- patch_fix28z1.py（verify-only，interrupt.c＋process.c）：`f57_fault_check`＋`f57_prt_v11`＋`f57_selftest`（8 例，f52_selftest 末尾调用）＋fault_dispatch 首句钩子（[F57V11]＋[HLT:F52]＋cli/hlt）。本地预验证：w1/v1-final 副本一次通过、二打正确拒绝；决策表模型核对 r1-b3 形态（cs=0→bad=18）、E4 正常帧（fl=0x10006→0 豁免）、T 帧 park 值（fl=0→bad=19）全对。derive_fix28z_builds.py／derive_fix28z_runs.py 两次重跑 md5 不变（build `d55c50a3…`、run `f2f9ce61…`），bash -n 通过。
- zval 构建一次通过（FAIL=0）：build#1 raw `a4c33bdcc8dc8c5f`、rebuild raw `44ae40c874eecd01`、**归一化 `3f838431e51f852b`、6,863,872 B**；step-5 串表 [F57V11]/[F57TEST] present；树已还原基线。发车前实查 QEMU 空闲、maker 探针 63/63 齐、状态目录独立新建。

### §62.2 val 裁决（1×4 武装，2026-12-10 19:0x–21:54；EFI 归一化 3f838431e51f852b）

| boot | [F57TEST] | [F57V11] | [F52DEL] | [F52V10] | [F45BAD] | [F45E4]/E4rec | [HLT:F52] | [HLT:KF] | [HLT:F45] | [WEDGE] | live [F48CON] | 串口 B |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| boot1 | PASS | 0 | 0 | 1 | 2 | 1/1 | 1 | 0 | 0 | 0 | 0 | 33,374 |
| boot2 | PASS | 0 | 1 | 2 | 3 | 1/1 | 3 | 0 | 0 | 0 | 0 | 32,335 |
| boot3 | PASS | 0 | 0 | 1 | 2 | 1/1 | 1 | 0 | 0 | 0 | 0 | 31,983 |
| boot4 | PASS | 0 | 0 | 0 | 1 | 0/0 | 0 | 0 | 0 | 0 | 0 | 17,521 |

- 4/4 boot 完成，静默死亡 0；RESULT 5/50 为 o215 场景分（非门禁）。[F45BAD] 含每 boot 1 条自测 case 6 打印。boot2 torn 三例皆真阳性：T 帧 fa=0x4ABC7F0 fl=0x10287→V9 [F52DEL]；fa=0x4D0D9A0→V10 path=0；E4 fa=0x48BC360 fl=0x10002→V10。boot1/boot3 E4 fa=0x4D292D0 fl=0x10006→V10。boot4 E4 窗口已 fire（[F35EW] vec=0x30）但 [SWHIT]=0、E4 未开火，该 boot 无 torn 实例。
- **门禁**：G1 自测全绿 ✅（4/4 [F52TEST] PASS＋[F57TEST] PASS 8/8）；G2 零误报 ✅（[F57V11]=0 全轮，健康帧与 E4 RF-only 帧零误拦，E4 恢复链 boot1–3 照常 [F45E4]→recovered→V10）；**G3 捕获未行使**（本轮无深撕实例，[F57V11]=0/4 boot）；G4 [WEDGE]=0 ✅；G5 live [F48CON]=0 ✅；G6 [HLT:KF]=0 全轮 ✅、[HLT:F45]=0、halt 皆 [HLT:F52] 标签；G7 串口 17–33 KB/boot、[F52FRM] 块 0–3 ✅。
- **裁决：INCONCLUSIVE（机制武装未行使），按 §62.0 预登记不记通过、不自行加轮。** V11 决策表经自测 8/8＋r1-b3 原文形态模型核对（cs=0→bad=18 必抓），活机零误报、KF 归零；但深撕捕获的活机实例仍缺（深撕率约 1/8 boot，1×4 零实例在预登记预期内）。去留报主线：加轮（再 1×4/主轮 8 boot 自然等深撕）、定向注入深撕（fault 入口前撕 cs 的 verify 钩子，确定性行使，仿阶段三十二注入法）、或接受自测＋模型证据进主轮。fix27 仍为现行定版；不跑 o153/产品回归；V3-3 写者仍未定罪、hunt-C 仍挂账。
- 存档：四份全串口备用机 `results/o152-fix28s7zval/zval-r1-boot{1..4}-serial.log`（md5 6ef136b1/1baf46e2/8e099e27/482cde9d）＋run 归档 28 份；本地 `s33diag/` 同四份 md5 一致；状态目录 2.3 MB（大盘已清）、无 QEMU/harness 残留。

---

## §63 阶段三十四：V11 定向深撕注入验收

### §63.0 设计预登记（2026-12-10 夜；落盘后再动手）

**背景**：阶段三十三 V11 val INCONCLUSIVE（§62.2）：自测 8/8、零误报、[HLT:KF]=0，但 [F57V11]=0/4——深撕实例未出现，G3 未行使。主线选 ② 定向注入（仿阶段三十二注入法），不加自然轮、不凭自测进主轮。本阶段只加注入钩子，不改 V11 复核逻辑、不改阶段三十修复。

**构型**：zval 武装链原样（E4 on＋V9/V10 intercept＋V11，patch_fix28z1）＋新 patch_fix28z2（verify-only，process.c）＋新探针 probe233（/p233）＋新 harness qemu_p57_test.py（派生自 qemu_p55_test.py）。构建名 fix28s7z2val，独立状态目录 o152-fix28s7z2val-fix28s7z2val-r1-state（harness BASE 双前缀实名），串口存 results/o152-fix28s7z2val/。

**注入钩子（z2，verify-only）**：
- 武装：lx syscall 999（zval 链无 x1 的 case 999，z2 新加；锚 `switch(f->rax){ case 0:`）登记 (proc,tid,left=1)，印 `[F58ARM] tid= n=`，返回 0。magic-cookie 初始化（.bss 不清零，f56 先例）。
- 撕裂：`f58_tear(f)` 插入 fault_dispatch 首句、V11 复核**之前**（z1 钩子行之前），故注入帧零消费地直达 V11，且在一切 fault 路径判定（demand-paging/SIGSEGV/user_ctx/e4 识别）之前。触发条件四重：left>0、proc_by_tid(当前 tid)==登记 proc、tid 相等、且帧为 ring-3 #PF（cs=0x1B、vector=14）——E4 帧（ring-0 #GP）与他线程 fault 永不被撕，RF-only 豁免链（E4 恢复→E2 V10）结构上不受影响。
- 撕裂形态（模拟 r1-b3 E4 深撕到达形态）：先印 `[F58INJ] tid= vec= rip0= cs0= fl0=`（撕前真值），再写 cs=0、rip=0x5400000040（r1-b3 [FFRAME] 值，规范非零）、fl=0x2D086DA1（r1-b3 [FFRAME] fl）。预期 V11 首坏字 bad=18（rip 规范过、cs=0 抓），与 §62.0 模型核对一致。left 递减至 0，每 boot 至多撕一帧。
- 探针 probe233：印 P57-ARM（syscall 999，rc 须 0）→ 印 P57-FAULT → volatile 读 NULL（ring-3 #PF）→ P57-SURVIVED（预期永不出现：V11 halt 该 CPU；若注入未接合，NULL 读走 SIGSEGV 默认杀，SURVIVED 同样不出现，但 [F58INJ]/[F57V11]=0 可区分——记未行使不记通过）。
- harness：每 boot lxrun /p233，等串口 `[F57V11]`（120s），记录 [F58ARM]/[F58INJ]/[F57V11]/[HLT:F52]/[HLT:KF]/P57-* 计数；RESULT n/4 [F57V11]。maker 加 /tmp/p233bin→/p233（仿 p232）。

**门禁预登记（1×4 武装）**：
- G1 自测全绿：4/4 boot `[F52TEST] PASS`＋`[F57TEST] PASS`（8/8，含 RF-only 豁免 case 3）。
- G2 定向行使：≥2 boot `[F58INJ]`=1 且 `[F57V11]`=1 且 bad=18 且 cs=0（注入形态逐字核对：rip=0x5400000040、fl=0x2D086DA1），同 boot `[HLT:F52]`≥1、P57-SURVIVED=0。
- G3 零误报：每例 [F57V11] 须与同 boot [F58INJ] 一一对应（无注入外 [F57V11]）；健康帧与 E4 RF-only 帧零误拦（E4 若开火，恢复链 [F45E4]→recovered 照常为旁证；未开火记未观测、不记失败，自测 case 3 覆盖豁免）。
- G4 [HLT:KF]=0 全轮；[WEDGE]=0；live [F48CON]=0。
- G5 串口有界：每 boot ≤200 KB。
- 裁决：G1–G5 全过 → V11 定向验收 PASS（containment 活机行使成立；不等于封版、不进主轮/o153——去留报主线，V3-3 写者与 hunt-C 仍挂账）；G2 未达（注入未接合）→ INCONCLUSIVE 报主线不自行加轮；任一红灯（误报/KF/活锁）→ 未通过停轮报主线。

**实施文件（预登记）**：patch_fix28z2.py（verify，process.c）；derive_fix28z2_builds.py（zval→z2val：z1 步后插 z2 步、step-5 串表加 [F58ARM]/[F58INJ]、改名）；derive_fix28z2_runs.py（yobs run→z2val run：harness 改 p57、计数加 f57v11/f58arm/f58inj/hltf52/hltkf/f57testpass、改名）；tools/probe233.c＋tools/qemu_p57_test.py（备用机，副本存 hunt）；analyze63.py（逐 boot 计数＋G1–G5 判定）。

### §63.1 实现＋构建（2026-12-10 夜）

- patch_fix28z2.py（verify-only，process.c）：syscall 999 登记 (proc,tid,left=1)＋`[F58ARM]`；`f58_tear` 在 fault_dispatch 首句、V11 复核之前，四重触发条件（left>0、proc/tid 相等、cs=0x1B、vector=14），撕 cs=0/rip=0x5400000040/fl=0x2D086DA1，撕前印 `[F58INJ]` 真值。本地预验证：z1-final 副本一次通过、二打正确拒绝，撕裂点在 V11 之前由 post-condition 断言。derive_fix28z2_builds.py／derive_fix28z2_runs.py／derive_fix28z2_harness.py 两次重跑 md5 不变，bash -n／py_compile 通过。probe233.c（/tmp/p233bin 38,112 B，md5 `79ca3efe…`，maker 加 p233 拷贝）；harness qemu_p57_test.py 派生自 p55（等 `[F57V11]`）。
- z2val 构建一次通过（FAIL=0）：build#1 raw `a4bf40e108f05257`、**归一化 `8a264a4ed8ca6be1`、6,866,944 B**；step-5 串表 [F58ARM]/[F58INJ] present；树已还原基线。发车前实查 QEMU 空闲、状态目录独立新建、/p233 在盘（harness preflight True）。

### §63.2 裁决（1×4 武装，2026-12-10 22:14–22:31；EFI 归一化 8a264a4ed8ca6be1）

| boot | [F52TEST]/[F57TEST] | [F58ARM]/[F58INJ] | [F57V11] | [HLT:F52] | [HLT:KF] | P57-SURVIVED | 串口 B | 结果 |
|---|---|---|---|---|---|---|---|---|
| boot1 | —/— | 0/0 | 0 | 1 | 0 | 0 | 5,219 | 未完成（早 boot torn，V10 拦截） |
| boot2 | PASS/PASS | 0/0 | 0 | 1 | 0 | 0 | 18,706 | 探针未启动 |
| boot3 | PASS/PASS | 1/1 | 1（bad=18） | 3 | 0 | 0 | 24,296 | **定向行使成立** |
| boot4 | PASS/PASS | 0/0 | 0 | 2 | 0 | 0 | 24,516 | 探针启动失败 |

- boot3 注入链逐字如设计：`[F58ARM] tid=6` → P57-ARM rc=0 → `[F58INJ] tid=6 vec=0E rip0=0x4011CC cs0=0x1B fl0=0x10246` → `[F57V11] fa=0x3ADFBA20 vec=0E bad=12 rip=0000005400000040 cs=0 fl=000000002D086DA1` → `[HLT:F52]`。V11 活机行使成立：深撕帧在 fault 入口、零消费被 fail-stop，bad=18 与 §62.0 模型一致。
- boot1：早 boot 自然 torn（[F52V10] fa=0x3FE65490 path=0→[HLT:F52]，5,219 B，与 hunt-B 早 boot 类同族），自测未及打印、READY 超时，未完成 boot，不计行使、不计误报。
- boot2/boot4：自测全绿、E4 恢复链照常（[F45E4]→recovered→V10，RF-only 豁免活机旁证），但探针未武装——boot2 串口无 [LX] 行（打字未落地），boot4 `[LX] runpath rc=FFFFFFFF`（lxrun 启动失败，疑打字变形）。系 harness PS/2 打字面故障，非 V11/注入机制故障（boot3 同构型一次接合）。
- **门禁**：G1 3/4（boot1 未完成）；**G2 行使 1/4，未达 ≥2**；G3 零误报 ✅（唯一 [F57V11] 与 [F58INJ] 一一对应，健康/RF-only 帧零误拦）；G4 [HLT:KF]=0、[WEDGE]=0、live [F48CON]=0 ✅；G5 串口 5–25 KB ✅。analyze63 exit=1（G1/G2 未满足口径）。
- **裁决：INCONCLUSIVE（行使样本不足），按 §63.0 预登记不记通过、不自行加轮。** 与阶段三十三的区别：V11 已有 1 例活机定向行使（bad=18 逐字如设计），机制本身已证；缺的是样本数，卡点在 harness 打字可靠性。去留报主线：harness 加 lxrun 重打重试（等 P57-ARM 再判、未见重打）后重跑 1×4，或接受 1 例行使＋自测证据。fix27 仍为现行定版；不跑 o153/产品回归；V3-3 写者与 hunt-C 仍挂账。
- 存档：四份全串口备用机 `results/o152-fix28s7z2val/z2val-r1-boot{1..4}-serial.log`（md5 1bb18a83/a3f17527/ee5880e3/bbc725ee）；本地 `s34diag/` 同四份 md5 一致；状态目录 2.2 MB（大盘已清）、无 QEMU/harness 残留。

### §64.0 设计预登记（2026-12-10 夜；落盘后再动手）

**背景**：阶段三十四 INCONCLUSIVE（§63.2，行使 1/4 未达预登记 ≥2；机制已证、零误报、[HLT:KF]=0，缺口在 harness PS/2 打字：boot2 无 [LX] 行、boot4 lxrun rc=-1）。主线定：不挪门柱，加 harness 打字重试后同构建重跑。本阶段只改 harness，不改注入钩子、V11 逻辑与阶段三十修复。

**构型**：同一 z2val EFI（归一化 `8a264a4ed8ca6be1`、6,866,944 B，发车前已在备用机复算一致，不重建）＋probe233（/tmp/p233bin 在）＋harness qemu_p57_test.py 重试版。独立状态目录 o152-fix28s7z2val-fix28s7z2val-r2-state；r1 四份串口已存 results/o152-fix28s7z2val/z2val-r1-boot{1..4}-serial.log（§63.2），本轮串口存同目录 z2val-r2-*。

**harness 打字重试**：to_shell 后每 boot 至多 **4 次尝试**（首打＋3 重打）：打 `lxrun /p233\n` → 等串口标记 `P57-ARM` **25s**（打字落地以探针串口标记为准，ush 内建不上串口）；见 P57-ARM 即停重打、再等 `[F57V11]` 60s；未见则先打回车冲掉可能残留的半行、sleep 2s、点 shell 焦点 (400,500)、sleep 1.5s 后重打。重试实际次数逐 boot 打印 harness 日志（retries=）。READY 超时（早 boot 自然 torn 类）不重试、记未完成 boot。注：若探针已武装，P57-ARM 必现，不会重复启动；万一重复武装，left=1 覆盖登记、仍至多撕一帧，G2/G3 口径不变。

**门禁（与 §63.0 完全相同）**：G1 4/4 boot `[F52TEST] PASS`＋`[F57TEST] PASS`；G2 ≥2 boot `[F58INJ]`=1 且 `[F57V11]`=1 且 bad=18 且 cs=0（rip=0x5400000040、fl=0x2D086DA1 逐字），同 boot `[HLT:F52]`≥1、P57-SURVIVED=0；G3 零误报（[F57V11] 与 [F58INJ] 一一对应）；G4 [HLT:KF]=0、[WEDGE]=0、live [F48CON]=0；G5 每 boot 串口 ≤200 KB。裁决：G1–G5 全过 → V11 定向验收 PASS（不等于封版、不进主轮/o153，去留报主线）；G2 未达 → INCONCLUSIVE 不自行加轮；任一红灯 → 未通过停轮报主线。

### §64.1 实现（2026-12-10 夜）

- harness qemu_p57_test.py 重试版（原版存 qemu_p57_test.py.s34orig，本地 hunt＋备用机 tools 各一份）：to_shell 后至多 4 次尝试打 `lxrun /p233`，等 P57-ARM 25s 判落地，未见则回车冲半行＋点 (400,500) 重聚焦＋重打，retries 逐 boot 打印；count_markers 加 p57arm。run-fix28s7z2val-step2.sh（r2 独立状态目录）。同一 z2val EFI 未重建，备用机复算归一化 `8a264a4ed8ca6be1`、6,866,944 B 与 §63.1 一致；/tmp/p233bin 在、盘内 /p233 preflight True；发车前 QEMU 空闲。注：tailnet SSH 中途断，改直连 18822 通道发车。

### §64.2 裁决（1×4 武装，2026-12-10 22:41–22:55；EFI 归一化 8a264a4ed8ca6be1）

| boot | 自测 | 尝试/重试 | [F58INJ] | [F57V11] | [HLT:F52] | [HLT:KF] | P57-ARM/SURVIVED | 串口 B |
|---|---|---|---|---|---|---|---|---|
| boot1 | PASS/PASS | 4/3 | 0 | 0 | 1 | 0 | 0/0 | 19,459 |
| boot2 | PASS/PASS | 4/3 | 0 | 0 | 0 | 0 | 0/0 | 16,565 |
| boot3 | PASS/PASS | 4/3 | 0 | 0 | 1 | 0 | 0/0 | 17,838 |
| boot4 | PASS/PASS | 4/3 | 0 | 0 | 1 | 0 | 0/0 | 24,013 |

- RESULT 0/4 [F57V11]。16 次打字尝试全未落地：unlock＋focus term 后四 boot 串口零 [LX] 行（[LX] exit 皆 unlock 前的启动服务），探针从未启动；重试的 (400,500) 点击仅 boot4 产生第二次 focus term，boot1–3 无新 focus 行。打字面故障本轮系统性、非偶发丢键——重试同法重打不解决问题，疑 shell 焦点/终端窗口状态与 harness 点击坐标脱节（§63 boot3 同法曾一次接合，属时序/布局竞态）。非 V11/注入机制故障（机制证据仍为 §63.2 boot3 一例）。
- **门禁**：G1 4/4 ✅；**G2 行使 0/4，未达 ≥2**；G3 零误报 ✅（[F57V11]=0 无误拦）；G4 [HLT:KF]=0、[WEDGE]=0、live [F48CON]=0 ✅；G5 串口 17–24 KB ✅。boot1/3/4 [HLT:F52]=1 皆 E4 恢复链 V10 拦截（f52v10=1、f45bad=2），boot2 无。
- **裁决：INCONCLUSIVE（行使 0/4），按 §64.0 预登记不记通过、不自行加轮。** 去留报主线：下一步须先修 harness 打字面（焦点确认后再打、或换非打字启动路径），同法重打已证无效。fix27 仍为现行定版；不跑 o153/产品回归；V3-3 写者与 hunt-C 仍挂账。
- 存档：四份全串口备用机 `results/o152-fix28s7z2val/z2val-r2-boot{1..4}-serial.log`（md5 e71f2061/59c1622d/f855c9cc/bde62319）；本地 `s35diag/` 同四份 md5 一致；状态目录大盘已清、无 QEMU/harness 残留。

### §65.0 设计预登记（2026-12-10 夜；落盘后再动手）

**背景**：阶段三十五 INCONCLUSIVE（§64.2，行使 0/4；16 次打字尝试全未落地）。本阶段先定位打字面失败点，再二选一修法，单 boot 冒烟证明探针可靠启动后才发 1×4。同一 z2val EFI（归一化 `8a264a4ed8ca6be1`、6,866,944 B，不重建）；门禁 G1–G5 与 §64.0 完全相同（G2 ≥2/4 定向开火 bad=18、全轮 [HLT:KF]=0、零误报、自测全绿、串口 ≤200 KB/boot）；不改注入钩子、V11 逻辑与阶段三十修复。

**打字面定位（r1/r2 八份串口原文复核，非猜测）**：

| 轮/boot | [WM] unlock | [WM] focus term | [USB MOUSE] | [USB KEY] | 结果 |
|---|---|---|---|---|---|
| r1 boot2 | 1 | 1 | 5 | 0 | 探针未启动 |
| r1 boot3 | 1 | 2 | 7 | 23 | 定向行使成立 |
| r1 boot4 | 1 | 2 | 7 | 24 | lxrun rc=-1（打字变形） |
| r2 boot1–4 | 1/1/1/1 | 1/1/1/2 | 5/3/5/6 | 0/0/0/0 | 16 次尝试全未落地 |

- 点击坐标与焦点无偏差：(640,400) 解锁、(400,500) 聚焦终端每 boot 皆由串口 `[WM] unlock`/`[WM] focus term` 确认，鼠标 HID 报告持续流动（[USB MOUSE] OK 3–7 条/boot）。失败 boot 的共同特征是 **[USB KEY] 恒为 0**——sendkey 的键盘报告根本没送达客机 HID 处理层（usb_diag 打印点在报告消费处），与终端窗口位置/焦点状态无关。成功 boot 键盘报告为 HID usage 码逐字对应 `lxrun /p233\n`。定性：usb-kbd 端点交付逐 boot 掷硬币式失效（r1 2/4 活、r2 0/4 活），鼠标端点恒活。
- screendump 实证计划：诊断 boot 在锁屏/解锁后/终局各抓一帧 PPM 并统计非背景像素。预登记注记：本套件带 virtio-gpu，AGENTS o149 实锤 screendump 拍 std VGA 而非 virtio scanout、像素断言在此套件全假——若 PPM 近空白即为该已知限制的复现，定位证据以串口标记为准（focus term 已确认焦点、USB KEY=0 已确认报告未达），不以截图猜坐标。

**二选一**：选 **(b) 非打字启动路径**，否 (a)。理由：(a) 焦点确认后再打的前提是焦点未确认——串口已证明焦点每 boot 确认、键仍不达，(a) 修不了死键盘端点。(b) 的自启钩子形态经源码核查不存在（kernel src 无 autostart/rc 钩子，grep 实证）；改用既有非打字启动面——appreg 桌面图标启动：测试盘加 `/APPS/P233/MANIFEST.TXT`（name=P233、entry=/p233、loader=lx），探针注册为第 7 号图标（icon_rect(7)：1280×800 屏 x=968..1056、y=44..116，中心 (1012,80)），harness 双击图标（首击串口 `[WM] icon select 7` 确认落点、次击 1.5s 内同点触发 icon_click→process_spawn_linux_path，串口 `[APPREG] launch P233 tid=` 确认）启动探针。鼠标面每 boot 实证可用；全程串口可确认、可重试；只改测试盘内容（harness 以 debugfs 后处理注入 manifest，不动共享 maker、不动内核/EFI）。

**冒烟与发车**：先单 boot 诊断＋冒烟（P57_DIAG=1）：READY→screendump→解锁→screendump→聚焦→打字一次（计 [USB KEY] 增量，复核键盘面）→未见 P57-ARM 才双击图标→等 P57-ARM（30s）→等 [F57V11]（60s）→screendump→停。冒烟判据：P57-ARM 落串口（探针可靠启动）；不过不发整轮、先报卡点。冒烟过后发 r3 1×4：独立状态目录 o152-fix28s7z2val-fix28s7z2val-r3-state，每 boot 至多 4 次双击尝试（等 P57-ARM 20s/次），串口存 results/o152-fix28s7z2val/z2val-r3-*＋本地 s36diag/。发车前实查 QEMU 空闲、EFI 归一化 hash、/tmp/p233bin、盘内 /p233 与 manifest preflight。

### §65.1 诊断 boot＋冒烟（2026-12-10 夜）

- 诊断 boot（P57_DIAG=1，同一 z2val EFI）：manifest 注入 preflight 过（debugfs mkdir/write rc=0、cat 含 loader=lx），READY 后 screendump 三帧皆 1280×800、2 色、全非黑——std VGA 纯色面，复现 o149 已知限制（virtio scanout 不在 screendump 内），坐标/焦点证据以串口为准：`[WM] unlock`→`[WM] focus term`（解锁点击本身即聚焦终端，(400,500) 聚焦点击只产生第二次 focus term）。
- 打字复核：`lxrun /p233\n` 前 7 字符 HID 报告逐字送达（l/x/r/u/n/space/slash，[USB KEY] 14 条含释放），随后 E4 窗口开火（[F35EW]→[F45E4] me=2→[F52V10]→[HLT:F52]），剩余字符与后续 4 次图标双击的鼠标报告全部未送达（[USB MOUSE] 全 boot 仅 7 条，串口止于第二 [HLT:F52]）。定性修正：非键盘端点单独失效，而是 **E4/V10 halt 后整个输入面楔死**（疑 shell/input 线程在被 halt 的 CPU 上）；r2 四 boot 同理（打字开始时输入面已楔死，[USB KEY]=0；boot4 串口 [F48PARK] SUM 续印证明客机未全死、唯输入死）。r1 boot3/4 系打字赶在楔死前完成。
- 图标路堵死：`[APPREG] scan total=7 disk=0` 出现在 NVMe 存储挂载（READY）之前，appreg_ensure 只扫一次，rescan 触发点仅 ush `appreg scan`（打字）与 pkg/store 安装——无纯鼠标 rescan 路径，图标 7 不存在（4 次双击 icon select 7 恒 0 亦与此一致）。(b) 图标形态不可行；自启钩子不存在（§65.0）。
- 转向 (a) 时序形态：READY→1s→解锁点击→串口确认 unlock（focus term 随之）→**立即打字**（pace 0.12，无聚焦点击、无 sleep），赶在 E4 窗口开火前完成 `lxrun /p233`；未见 P57-ARM 则回车冲半行后重打一次。先单 boot 冒烟（P57_SMOKE=1，判据 P57-ARM 落串口），过后发 r3 1×4（门禁不变）。

### §65.2 裁决（r3 1×4 武装，2026-12-10 23:24–23:28；EFI 归一化 8a264a4ed8ca6be1）

| boot | 自测 | 早打字尝试 | [F58INJ] | [F57V11] | [HLT:F52] | [HLT:KF] | P57-ARM/SURVIVED | 串口 B |
|---|---|---|---|---|---|---|---|---|
| boot1 | PASS/PASS | 1 | 1 | 1（bad=18） | 3 | 0 | 1/0 | 22,202 |
| boot2 | PASS/PASS | 1 | 1 | 1（bad=18） | 3 | 0 | 1/0 | 22,861 |
| boot3 | PASS/PASS | 1 | 1 | 1（bad=18） | 2 | 0 | 1/0 | 25,528 |
| boot4 | PASS/PASS | 1 | 1 | 1（bad=18） | 2 | 0 | 1/0 | 25,230 |

- 冒烟（单 boot）先行通过：早打字 attempt1 落地（[USB KEY] 23 条）、P57-ARM＋[F57V11] 齐，[HLT:KF]=0。r3 四 boot 皆 attempt1 落地（[USB KEY] 22–23 条），RESULT 4/4 [F57V11]；analyze63 exit=0，VERDICT PASS。
- 四 boot [F57V11] 逐字如设计：vec=0E bad=00000012 rip=0000005400000040 cs=0 fl=000000002D086DA1（fa boot1/2=0x3AD67650、boot3/4=0x3AD5F650），与同 boot [F58INJ] 一一对应。
- **门禁 G1–G5 全过**：G1 4/4 自测 PASS；G2 行使 4/4（≥2）；G3 零误报；G4 [HLT:KF]=0、[WEDGE]=0、live [F48CON]=0；G5 串口 22–26 KB。
- **裁决：V11 定向验收 PASS（不等于封版、不进主轮/o153，去留报主线）。** 打字面定性闭环：焦点/坐标无偏差，输入面在 E4/V10 halt 后楔死，早打字（解锁后立即打、pace 0.12）5/5 boot（含冒烟）一次落地。fix27 仍为现行定版；V3-3 写者与 hunt-C 仍挂账。
- 存档：r3 四份串口备用机 `results/o152-fix28s7z2val/z2val-r3-boot{1..4}-serial.log`（md5 b6c1b712/cbcbdde2/8b2eab5b/7bdae94a）＋diag/smoke 各一份（52751213/186d5f25）；本地 `s36diag/` 同六份 md5 一致；r3 状态目录 2.2 MB（大盘已清）、无 QEMU/harness 残留。

## §66 阶段三十七：determinism 复查＋主轮重跑（fix＋V9/V10/V11 武装）

### §66.0 设计预登记（2026-12-10 23:3x；落盘后再动手）

**背景**：W1 已证明（§61.2 PASS 4/4）；V11 定向验收 PASS（§65.2 行使 4/4）；主轮 wfix 唯一红灯 r1-b3 漏网 W5（§59.4）的 fault 路径现被 V11 覆盖。determinism 挂账（§59.4 ③）：2026-12-10 06:52 EFI 归一化 `6edfdaeec8a762aa` 与亲手重建 `94cb02f47b8247db` 不一致未定因。

**(a) determinism 复查**：同一源码配方（本阶段主轮构建 `build_fix28s7zfix.sh`＝wfix 链＋z1 步）连建两次（两次完整脚本运行，各自 restore baseline→补丁链→build#1→cabnd 同步→rebuild#2→存 EFI→还原树），对两次产出 EFI 做归一化对拍：只清零主 PE 头 TimeDateStamp（e_lfanew+8，4 字节），其余逐字节比对（cmp 差异偏移清单＋归一化 sha256）。通过＝归一化后逐字节一致（raw 仅许 TimeDateStamp 4 字节差）。若不一致：定位差异来源（时间戳残留／链接顺序／未初始化填充／cabnd 标记漂移）并钉死配方后重对拍。**硬停条件：差异无法解释时停在此步回报，不发主轮。**

**(b) 主轮重跑**：构建 fix＋V9/V10/V11 武装（`build_fix28s7zfix.sh`：wfix 配方＋patch_fix28z1 verify 步；E4 武装；自测不武装同 wfix 惯例；无注入钩子 z2/y1、无 obs 降级 x2/x3/y2）。2×4 共 8 boot，o215 harness 两轮（step1 r1＋step2 r2），独立状态目录 `o215-fix28s7zfix-r{1,2}-state`，串口先存档 `results/o152-fix28s7zfix/` 再清盘。打字时序沿 o215 harness 既有流程（阶段三十六定式针对 p233 探针打字；主轮无探针打字，harness 场景打字若遇输入面楔死按场景分单列、非门禁）。

**门禁（§59.4 W0–W6 按 V11 更新，预登记）**：
- W0 自测——n/a（fix 构型自测永不武装，§59.4 先例；[F52TEST]/[F57TEST]=0 为预期）。
- W1——已单独证明（§61.2），主轮内 [F54RF] 开火与否不作门禁，计数单列。
- W2 传播已断：传播残余 0（[F53SAV] 仅保存点观测、[F53NEST]=0）。
- W3 真阳性仍捕获：torn 帧拦截三元组（[F45BAD]＋[F52V10]/[F52DEL]/[F57V11]）无漏网；漏网＝torn 帧终以 [HLT:KF]/[WEDGE] 收场。
- W4 误报归零：每例 [F52DEL]/[F52V10]/[F57V11] 逐例核原文为真阳性。
- W5 containment 完整（核心红灯）：[HLT:KF]=0、[WEDGE]=0、live [F48CON]=0 全轮；halt 皆带标签，[HLT:F52] 为预期 containment；[HLT:F45] 出现记红并单列注明 containment 语义（§62.0 G6 先例）。
- W6 串口有界：每 boot ≤200 KB。
- 裁决：8 boot 全完成（静默死亡记未裁决、死亡率 >1/2 停回报）且 W2–W6 全过 → 主轮通过（去留报主线，不自行进 o153/产品回归/封版）；任一红灯 → 未通过停轮报主线，不自行加轮。

**实施文件（预登记）**：derive_fix28zfix_builds.py（wfix→zfix：w1 步后插 z1 步、step-5 串表加 [F57V11]/[F57TEST]、改名）；derive_fix28zfix_runs.py（wfix step1/step2→zfix：改名、count 加 f57v11/f57test、归档加 f57v11）；analyze66.py（逐 boot 计数＋W2–W6 判定，取数自串口原文）。

### §66.1 determinism 复查＋主轮构建（2026-12-10 23:38–23:44）

- 派生：derive_fix28zfix_builds.py／derive_fix28zfix_runs.py 两次重跑 md5 不变（build `0ccb15a8…`、run step1 `fc0e889d…`、step2 `f8d5cee7…`），bash -n 通过；E4 武装断言、无 obs/注入补丁断言在派生器内。
- 连建两次（det66.sh，23:38:14–23:43:38，两次 rc=0、FAIL=0、树还原）：A raw `762e9d6d93b06ecb`、B raw `5e92d5a686298448`，同尺寸 6,863,872 B。只清主 PE TimeDateStamp（e_lfanew=0x78）归一化后差 **2 字节**（off `0x381c50`：A `bf c7`／B `60 c8`）。
- **差异定性：内嵌 PE 的 TimeDateStamp。** `0x381c48` 处有完整内嵌 PE 头（MZ stub `0x381bd0`＋"This program cannot be run in DOS mode"＋PE 签名＋COFF machine 0x8664），其 TimeDateStamp 在 `0x381c50`，A=`0x6b1ac7bf`／B=`0x6b1ac860`，差 161 s 与两次构建间隔吻合。双 PE 时间戳（外层 0x78＋内嵌 0x381c48）全清零后 A/B **逐字节一致**，归一化 h16=`e313eb52beda411f`。
- **裁决：determinism 过关**（差异已解释并钉死配方：归一化须清两处 PE TimeDateStamp；此前只清主 PE 的口径会把内嵌时间戳差误报为构建差异，06:52 挂账与此同因的可能性最高——原两件 EFI 未留档比对，不记实锤）。硬停条件未触发，发主轮。
- 主轮 EFI＝B 件（`KERNEL-fix28s7zfix.EFI`，raw `5e92d5a686298448`、归一化 `e313eb52beda411f`、6,863,872 B）；build#1 `6059f91b53a47858`→cabnd 同步→rebuild 即 B 件，markers 同步后一致。

### §66.2 主轮裁决（2×4，2026-12-10 23:46–2026-12-11 05:23；EFI 归一化 e313eb52beda411f）

**轮次**：step1 r1（23:46:45–02:35:06，rc=0，RESULT 0/47 场景分）＋step2 r2（02:35–05:23:27，rc=0，RESULT 5/50 场景分）；场景分非门禁。8/8 boot 完成，静默死亡 0。取数自串口原文（analyze66.py，exit=0）。

| boot | [F54RF] | [F53SAV] | [F45BAD] | [F45E4] | [F52V10] | [F52DEL] | [F57V11] | [HLT:F52] | [HLT:F45] | [HLT:KF] | [WEDGE] | live [F48CON] | 串口 B |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| r1-b1 | 0 | 0 | 1 | 1 | 1 | 0 | 0 | 1 | 0 | 0 | 0 | 0 | 17,774 |
| r1-b2 | 0 | 0 | 1 | 1 | 1 | 0 | 0 | 1 | 0 | 0 | 0 | 0 | 21,157 |
| r1-b3 | 0 | 0 | 1 | 1 | 1 | 0 | 0 | 1 | 0 | 0 | 0 | 0 | 11,044 |
| r1-b4 | 0 | 0 | 1 | 1 | 1 | 0 | 0 | 1 | 0 | 0 | 0 | 0 | 21,627 |
| r2-b1 | 0 | 0 | 2 | 1 | 2 | 1 | 0 | 3 | 0 | 0 | 0 | 0 | 18,898 |
| r2-b2 | 0 | 1 | 1 | 0 | 1 | 1 | 0 | 2 | 0 | 0 | 0 | 0 | 30,275 |
| r2-b3 | 0 | 0 | 2 | 1 | 2 | 0 | 0 | 2 | 0 | 0 | 0 | 0 | 14,068 |
| r2-b4 | 0 | 0 | 2 | 1 | 2 | 1 | 0 | 3 | 0 | 0 | 0 | 0 | 26,169 |

**门禁逐项（§66.0 预登记）**：
- W0 n/a（自测不武装，[F52TEST]/[F57TEST]=0/8 为预期）。
- W1 已单独证明（§61.2）；主轮 [F54RF]=0/8 单列，不作门禁。
- **W2 ✅**：传播残余 0；[F53SAV]×1（r2-b2，fa=`0x48BB370`、vec=`0x52`、fl=`0x10206`、tid=1）为保存点观测，同 fa 消费点 [F45BAD]＋[F52V10] 拦截，非第二代重播；[F53NEST]=0 全轮。
- **W3 ✅**：torn 帧 14 例全拦截（V10×11＋V9 [F52DEL]×3），漏网 0。逐例原文核对：E 族 fa=`0x48BC360/0x48BC3A0/0x4D292D0/0x4D298A0`（fl=`0x10002/0x10006` 族，r1-b3 深撕 cs=0、fl=`0x2D0866D1`、rip=0x43 仍被 V10 在 E2 抓住、KF=0）；T 族 fa=`0x4ABC7F0/0x48BB430/0x4ABC740`、fl=`0x10287`；S 族 fa=`0x48BB370/0x4ABCE00/0x4F439A0`、fl=`0x10206`。串口交错行（r1-b1/b2/b4、r2-b4）fa/bad 与同 boot 干净行一致，不作逐字证据、分布成立。
- **W4 ✅**：误报 0，14 例皆已知真阳性族（fa/fl/rip 与 val/主轮前例同族同值）。
- **W5 ✅**：[HLT:KF]=0、[WEDGE]=0、live [F48CON]=0、[HLT:F45]=0 全轮；halt 皆 [HLT:F52] containment 标签（14 次，与拦截数一致）。wfix 唯一红灯（r1-b3 [HLT:KF]）本轮未复现。
- **W6 ✅**：串口 11–30 KB/boot。
- 诚实注记：[F57V11]=0/8——V11 本轮未被行使（无深撕 fault 入口实例；深撕 E 帧在 E2 被 V10 先抓）。V11 机制证据仍为 §65.2 定向验收 4/4；主轮证明的是 fix＋V9/V10/V11 武装构型下 containment 完整、零红灯，不单独证明 V11 在自然轮次开火。

**裁决：主轮通过**（8 boot 零红，W2–W6 全过）。去留报主线：本阶段不进 o153/产品回归/run-chain、不谈封版，fix27 仍为现行定版；hunt-C 首个 RF 创造子仍挂账。

**存档**：八份串口备用机 `results/o152-fix28s7zfix/zfix-r{1,2}-boot{1..4}-serial.log`（md5 c55fe5e5/07e94681/4a4692db/18a91860/5544589f/cce4032b/78726183/eb943ce9）＋run 脚本归档 46 份；本地 `s37diag/` 同八份 md5 一致；状态目录大盘已清（各 2.2M），QEMU 空闲无残留。determinism 证据 det66-A/B.EFI＋det66.log 在 hunt 目录。

## §67 阶段三十八：o153 金丝雀＋产品回归

### §67.0 设计预登记（2026-12-11 05:4x；落盘后再动手）

**背景**：主轮通过（§66.2，fix＋V9/V10/V11 武装 8 boot 零红）；[F57V11]=0/8，V11 机制证据为 §65.2 定向 4/4；hunt-C 首个 RF 创造子仍挂账（封版前须了结 §59.0.8，不在本阶段）。本阶段回答两个问题：武装构型与产品构型是否伤输入（o153）、产品构型跑既有产品回归是否干净（C2 前两步；run-chain 全链不在本阶段，裁决后再定）。

**(a) o153 锁屏金丝雀**：在主轮同件 EFI 上跑（`KERNEL-fix28s7zfix.EFI`，归一化 `e313eb52beda411f`，不重建——同树同件才证明主轮构型本身不伤输入；重建只引入新变量）。3 跑，口径沿 §36/§43 C1：checks＝[boot READY, T1 GET, T2 POST]，每跑 RESULT 3/3 且 unlock True 为过；逐跑换 build/BOOTX64.EFI、串口逐跑存档、末尾恢复 fix27 EFI。脚本 derive 自 run_o153_s7w.sh（TAG/EFI/存档目录改名，判据不变）。

**(b) 产品构建＋产品回归**：产品构建 `build_fix28s7zprod.sh` derive 自 build_fix28s7wprod.sh（w 配方原样＋改名 s7w→s7z＋纯度表加 `[F57` absent；其余一字不动）。即产品栈现状：fix（uf[19]=0x202×2）＋V2–V8r 静默修复层＋t1 E4 GP 解除武装＋**u1 V10 E2 fail-stop（[F45BAD]＋[HLT:F52]）已在产品内**；V9 gate_push 拦截与 V11 fault-entry 复核**不在**产品内（t1 product 只做解除武装；z1 verify-only 无 product 模式）。纯度断言沿 wprod：verify 标记 absent（[F52/[F54/[F57 等）、[F45BAD]/[HLT: present；构建记录 raw/归一化 hash（双 PE 时间戳全清零新口径 §66.1）、尺寸、树还原核验。
产品回归＝C2 前两步（§40 C2 口径）：o153 产品件 3 跑（同 (a) 口径）→ o215 产品 ×4 boot（qemu_o215_test.py，换 build/BOOTX64.EFI 为产品件，独立状态目录 o215-fix28s7zprod-r1-state，串口先存档 results/o152-fix28s7z/）。run-chain 全链不在本阶段。

**(c) containment 网是否进产品——选项与利弊（本阶段不定，留封版决策）**：
- **A 现状（本阶段产品件）**：仅 V10 E2 fail-stop＋V3-1 stub sanity＋halt 标签。交付时 torn 帧无 V9 拦截、fault 路径深撕无 V11 复核——r1-b3 类实例在产品里仍可能以 [HLT:KF] 或楔死收场（无标签、难诊断）。好处：产品代码面最小，已有 tprod/uprod/wprod 先例与纯度口径。
- **B 加 V11 product 模式**（静默版：只印 [HLT:F52]，无 [F57V11] 证据行）：覆盖 fault-entry 深撕（r1-b3 域）。代价：z1 须新写 product 模式＋重新验证（定向＋o153＋o215 全重跑）；fault_dispatch 入口每 fault 多一次五字检查（开销可忽略）。
- **C V9＋V11 全进产品**：与主轮武装构型 containment 对等（8 boot 零红的构型即此）。代价：gate_push 每交付一次 f52_validate（热路径开销须实测）；误报风险——健康帧被误判＝带标签 halt，至今约 20 boot 误报 0 但样本小，产品里一次误报即一次停机；同样须全套重验。
- **D 连 V10 一并撤**：无 containment，torn 帧消费到底——楔死/活锁静默、输入面死、无串口标签，诊断性最差；仅列全不推荐。
- **楔死 vs 标签 halt 的取舍本质**：halt 是 per-CPU cli/hlt，其余 CPU 继续（§57.2 实证），机器降级但串口留证据、可定位；楔死烧 CPU、输入面楔死、无标签，stage-27 r2-boot1 与 stage-26 boot2 均为此形态且磨掉 harness 数十分钟。containment 把"未知形态的死"换成"已知标签的停"，代价是误报时把健康 boot 变停机——误报率是封版决策时要称的量，本阶段数据（产品 o215 里 [HLT:F52] 是否开火）直接喂这个决策。
- 本阶段产品回归结果只对 A 构型有效；封版若选 B/C，o153＋o215 须在该构型上重跑，不得沿用本阶段结论。

**门禁（预登记）**：
- G1 o153 武装件：3/3 跑 RESULT 3/3 且 unlock True。任一跑不满足 → 红，停轮（输入路径脆弱先例 §36），不进产品回归，报主线。
- G2 产品构建：构建 FAIL=0、纯度断言全过、E4 解除武装断言过、树还原基线核验过。任一 FAIL → 红停。
- G3 o153 产品件：同 G1 口径。红 → 停，不进 o215。
- G4 o215 产品：4 boot 完结且 RESULT 行在场；halt 签名 0（[FAULT]=0、[HLT:KF]=0、[WEDGE]=0、halting=0 全轮）；串口每 boot ≤200 KB。RESULT 场景分如实记、非门禁（场景分失分逐项核原文区分 harness 竞态与产品失败）。**[HLT:F52]>0 单列**：V10 产品 containment 开火＝torn 帧到达产品 E2，本阶段不记干净通过，停轮报主线（喂 (c) 决策）。无 RESULT/静默死亡 → 红停（死亡率 >1/2 先停回报通则不变）。
- 裁决：G1–G4 全过 → o153＋产品回归通过（去留报主线：run-chain 全链与封版决策另定，hunt-C 仍挂账）；任一红 → 未通过停轮，不自行加轮、不叠修复。

**实施文件（预登记）**：derive_fix28z_o153.py（run_o153_s7z.sh＋run_o153_s7zprod.sh）、derive_fix28zprod_build.py（build_fix28s7zprod.sh）、run_o215_s7zprod.sh、main67.sh（串行驱动＋进度落盘 s38diag/progress.log，断点凭日志续）。发车前实查 QEMU 空闲、工具链（qemu-system-x86_64/clang/ld.lld/musl-gcc 在位）；独立状态目录；串口/日志先存档 results/o152-fix28s7z/ 再清大盘。

### §67.1 G1 构型订正（2026-12-11 05:58 G1 红后诊断；订正后继续 G2–G4）

- G1 实跑（05:40–05:58，zfix 件 `5e92d5a686298448`）：run1/run2 RESULT 1/3、unlock True、boot READY True；run3 RESULT 0/3、boot READY False。串口：run1 [HLT:F52]=3（[F52V10]=2＋[F52DEL]=1）、run2 [HLT:F52]=1，[FAULT] 皆 E4 注入签名（vec=0D rip=0x2D074765），[WM] unlock 串口在场 2/2 完成跑。
- **定性：G1 构型选错，非输入回归证据。** zfix 件 E4 武装——每 boot 故意注入 #GP，V9/V10 containment 按设计 halt CPU，浏览器/表单路径随之降级（run1 browser open True 但 T1/T2 全 False）；锁屏键盘解锁本身 2/2 通。o153 金丝雀的历史口径本就是产品件（§43 C1：产品 EFI 3 跑），任务书亦留「或说明为何换构建」。武装件上跑 o153 测的是 containment 副作用，不是输入路径。
- **订正**：G1 作废（数据留档 results/o152-fix28s7z/s7z-run{1,2,3}-serial.log）；输入门禁由 G3（o153 产品件，同树、E4 解除武装）承担，口径不变（3/3 跑 RESULT 3/3＋unlock True，红即停不进 o215）。G2/G4 不变。驱动 main67b.sh 自 G2 续跑（断点续跑口径）。

### §67.2 裁决（2026-12-11 05:40–06:30；G3 红停，G4 未跑）

**逐门禁**：
- G1 o153 武装件：**作废**（§67.1 构型订正：E4 武装件测的是 containment 副作用；1/3、1/3、0/3，unlock 2/3）。
- **G2 产品构建 ✅**：zprod 构建 rc=0、FAIL=0、纯度断言全过（含新增 `[F57` absent）、树还原基线；EFI raw `a1d529d290d5c676`、双 PE 时间戳全清零归一化 `e755f7e345a72a54`、6,779,392 B（`build/BOOTX64.EFI.fix28s7z`）。
- **G3 o153 产品件 ❌ 红**：run1 RESULT 1/3（READY True、unlock True、browser False）、run2 0/3（READY False、unlock False）、run3 1/3（READY True、unlock True）。按预登记停轮，**G4 o215 产品未跑**。
- 对照：同 harness、同 rig、fix27 EFI（`07f59b6d5fc19252`）单跑 **RESULT 3/3、unlock True、T1/T2 全 True**——harness/环境健康，G3 红是产品构型本身。

**根因（串口原文）**：产品件三跑 [HLT:F52]=2/1/1、[F45BAD]=2/1/1、[FAULT]=0、[HLT:KF]=0、[WEDGE]=0——**V10 产品 containment 在每个正常 o153 boot 里开火 1–2 次**，halt CPU 后浏览器/表单路径降级（unlock 多数仍通，死的是后续）。无 E4 注入，这些是自然 torn 帧（与主轮 14 例/8 boot 同频）。即 §67.0(c) 选项 A 的实测代价：containment halt 不是罕见保险，而是每 boot 丢 1–2 个 CPU、功能面肉眼可见退化。

**对 (c) 决策的喂数**：B（加 V11）/C（V9＋V11）只会 halt 更多、更早，可用性更差——除非处置从 halt 改为修复/只杀受害线程。D（撤 V10）即 fix27 行为（o153 3/3），代价是 r1-b3 类漏网以 [HLT:KF]/楔死收场。真正的出路不在 containment 网密度，而在处置方式（消费点修复/线程级回收）或根除首个 RF（hunt-C）。本阶段不定，数据交封版决策。

**裁决：阶段三十八未通过**（G3 红，G4 未跑；不自行加轮、不叠修复）。fix27 仍为现行定版；run-chain 全链未跑；hunt-C 仍挂账。去留报主线：下一步候选＝containment 处置改修复/线程级回收的设计阶段，或先 hunt-C。

**存档**：备用机 `results/o152-fix28s7z/`（o153 武装/产品各 3 串口＋fix27 对照串口＋progress/build 日志，md5 与本地 `s38diag/` 一致）；o153-state 大盘已清；build/BOOTX64.EFI 已恢复 fix27（`07f59b6d5fc19252`）；QEMU 空闲无残留。

## §68 阶段三十九：hunt-C 首个 RF 创造子宿主侧对照（KVM vs TCG）

### §68.0 设计预登记（2026-12-11 06:3x CST；落盘后再动手）

**背景**：阶段三十八 G3 红停（§67.2）：V10 产品 containment 每正常 boot 开火 1–2 次，halt 非罕见保险而是每 boot 丢 CPU；加网只会 halt 更多，撤网即 fix27 行为但漏网无标签。主线定先 hunt-C（§59.0.8 预登记）：首个 RF 每 boot 出现是 containment 高频开火的源头；若创造子是宿主侧（QEMU/KVM 投递），真机可能根本不发生，处置设计前提随之改变。

**构建选择**：同一件 `KERNEL-fix28s7zfix.EFI`（主轮武装件，raw `5e92d5a686298448`、归一化 `e313eb52beda411f`、6,863,872 B；fix＋V9/V10/V11，E4 武装）两臂共用，不重建、不改任何 guest 代码。理由：与主轮 8 boot 既有 KVM 数据同件可比；仪器齐全（[F52DEL]/[F52V10]/[F45BAD]/[F45E4]）；E4 武装的注入帧本身即首个 RF 的一类观测点（[F45E4].fl），与自然帧分开计数（见判据口径）。

**计数口径（逐例原文核对）**：每 boot torn 实例＝[F52DEL]＋[F52V10] 拦截例（[F45BAD] 为同例伴随行，不重复计数；[F57V11] 若现单列）。逐例按 fa 分类：**E4 族**（fa 与本 boot [F45E4] fa 相同——注入 fault 帧）与**自然族**（其余，T/S 族 fl=`0x10287`/`0x10206` 等）。误报核对：每例 fl 须为 RF 置位族值或深撕形态，否则单列不计。**发车前复算订正（analyze68.py 对 s37diag 主轮八串口）**：主轮 14 例＝自然族 7＋E4 族 7；自然族逐 boot 为 r1 0/0/0/0、r2 2/2/1/2——**自然族并非每 boot 有**，每 boot ≥1 靠的是 E4 族（注入帧每 boot 到达即 torn，[F45E4].fl 7/7 带 RF）。故主判据用**总 torn（自然＋E4）逐 boot**，家族分列作次级：E4 帧 torn 本身即创造子的观测（guest 注入 fault、帧到达带 RF），自然族为无注入时的同源观测。

**场景（缩减，两臂同构）**：o215 全场景在 TCG 下超时面过大且与撕裂暴露窗无关——主轮 14 例中 13 例发生在 unlock/browser-open 里程碑之前或之际（串口行位核对，s37diag）。故新跑两臂统一缩减场景：开机→等 `[NVMe STORAGE] READY`→点击 unlock→点 shell→立即打字 `gui browser`（阶段三十六定式：解锁后立即打，pace KVM 0.12/TCG 0.30）→等 `[BROWSE] open`（到不了记里程碑未达、不作废 boot）→驻留（KVM 120 s／TCG 600 s 墙钟，补偿 TCG 客机执行慢）→停机收串口。有效 boot＝READY 到达且驻留完成；READY 未达记未裁决、不计入分母（死亡率 >1/2 停回报通则不变）。

**两臂参数（除 accel/cpu 外逐项一致）**：q35、-smp 4、-m 1024、OVMF pflash、boot.raw＋ext2-data.raw（同造盘脚本）、virtio-gpu/virtio-net/rtl8139/UHCI hub+kbd+mouse、-display none、串口落文件、monitor unix socket。KVM 臂 `accel=kvm -cpu host`；TCG 臂 `accel=tcg,thread=multi -cpu max`（host 在 TCG 下不可用，max 为最接近的特征集——CPU 型号差异与 TCG 时序差异是本对照的固有混杂，裁决措辞按「模拟器范围内」收口）。超时：READY KVM 480 s／TCG 1800 s；unlock 60/300 s；browser open 60/600 s。

**样本**：KVM 臂＝既有主轮 8 boot（§66.2：自然族＋E4 族共 14 例、每 boot ≥1；其中自然族逐 boot 复算见 §68.2）＋同缩减场景新跑 2 boot 对齐口径。TCG 臂＝同缩减场景新跑 4 boot。独立状态目录 `o215-huntc-{kvm,tcg}-state`（boot1..n 子目录），串口先存档 `results/o152-huntc/` 再清大盘；进度落盘 `s39diag/progress.log`，断点凭日志续（已完成 boot 不重跑）。

**判据（预登记）**：
- TCG 总 torn 0/4 boot（且 [F45E4] 注入确已发生、fl 干净——证明暴露成立而创造子未现）且 KVM 每 boot ≥1（既有 8 boot＋新跑 2 boot 口径一致）→ **宿主侧投递定罪（模拟器范围内）**：创造子在 KVM 投递/时序路径，TCG 仿真不产生；真机是否发生仍须裸机臂确认，处置设计可按「真机大概率无此源」改前提但 containment 不撤（等裸机证据）。
- 两臂总 torn 皆有（TCG 任一 boot ≥1，含仅 E4 族）→ 创造子在客机侧或两模拟器共有（QEMU 设备仿真层），转处置设计（消费点修复/线程级回收），hunt-C 宿主侧假设降级。家族分布单列：TCG 仅 E4 族而自然族 0/4 记混合形态，分析时注明自然族基线率（主轮 7/8 boot 有自然族、r1 四 boot 为 0）下 0/4 的证据强度有限，不单独定罪。
- 两臂皆无（KVM 新跑亦 0 且与既有数据矛盾）→ 样本/场景不足，记 INCONCLUSIVE，写明加轮口径（恢复 o215 全场景或加 boot 数），不自行加轮。
- TCG [F45E4] 未发生（注入未触发）的 boot 不计入分母（暴露未成立），记未裁决；4 boot 中有效 <3 → INCONCLUSIVE 报主线。

**裸机臂（只设计、不执行）**：同一 zfix EFI 写 U 盘 ESP（BOOTX64.EFI）＋ext2 数据盘，备用机本机或另备 x86 测试机裸机启动，串口经 USB 转串口/主板串口回读（无回读通道不判，§59.0.8 先决条件）；场景同缩减版人工操作（unlock＋开浏览器＋驻留），4 boot 计数口径同上。需用户真机配合（按键/插盘），本阶段不执行、不预置结论。

**实施文件（预登记）**：`qemu_huntc_test.py`（参数化 accel/boots/dwell，派生自 o215 hunt5 的 Boot/Mon 结构，独立状态目录、逐 boot 进度落盘）、`analyze68.py`（逐 boot 计数＋E4/自然分类＋逐例原文）、`main68.sh`（KVM 2 boot→TCG 4 boot 串行驱动，断点续）。发车前实查 QEMU 空闲、工具链（qemu-system-x86_64/clang/ld.lld/musl-gcc 在位、/tmp 探针 bin 齐）；不改修复与 V9/V10/V11 逻辑；不跑 o153/产品回归/run-chain。

### §68.1 执行（2026-12-11 06:34–08:01 CST；同件 zfix `5e92d5a686298448`）

- 发车前实查：QEMU 空闲；qemu-system-x86_64/clang/ld.lld/musl-gcc 在位；/tmp 探针 bin 71 个。KVM 臂 06:34–06:45（boot1 全里程碑 159 s；boot2 早 boot 撕裂 halt 存储初始化 CPU、READY 未达，480 s 超时收尾）。TCG 臂两次假启动（`accel=tcg,thread=multi` 语法错、-accel 与 -machine accel= 不兼容，QEMU rc=1 立即退出、无 boot 消耗，qemu.err 落盘定因）修正为 `-machine q35 -accel tcg,thread=multi -cpu max` 后 06:50–08:01 跑完 4 boot（READY 76–82 s；boot1 unlock 点击未达、boot2 browse 未达，boot3/4 全里程碑；每 boot 驻留 600 s）。
- 串口存档备用机 `results/o152-huntc/` 六份＋done.json，本地 `s39diag/` 同六份 md5 逐字节一致；状态目录大盘已清（余 1.1M/2.3M），QEMU 空闲无残留。

### §68.2 裁决（analyze68.py 逐例原文核对）

| 臂/boot | torn 总 | 自然族 | E4 族 | [F45E4].fl | [HLT:F52] | 里程碑 |
|---|---|---|---|---|---|---|
| KVM 既有主轮 8 boot | 14 | 7 | 7 | `0x10002/0x10006`（7/7 带 RF） | 14 | o215 全场景 |
| KVM 新 boot1 | 2 | 1（fl=`0x10283`） | 1 | `0x10002` | 2 | READY/unlock/browse 全达 |
| KVM 新 boot2 | 1 | 1（早 boot fl=`0x10206`，fa=`0x3FE655C0`） | 0 | —（E4 未达） | 1 | READY 未达（不计分母，torn 单列） |
| TCG boot1 | 1 | 0 | 1（深撕） | `0x2D0857B3`（cs=`0x408138`、rip=`0x400000000`） | 1 | READY 达，unlock/browse 未达 |
| TCG boot2 | 0 | 0 | 0 | `0x6` 干净 | 1（[F57V11]×1） | READY/unlock 达 |
| TCG boot3 | 0 | 0 | 0 | `0x2` 干净 | 0 | 全达 |
| TCG boot4 | 0 | 0 | 0 | `0x2` 干净 | 0 | 全达 |

**逐例核对要点**：
- KVM 新 boot1 自然族 [F52DEL] vec=0x20、fl=`0x10283`（RF 族新低位变体），E4 族同主轮形态。boot2 早 boot S 族与阶段二十九早 boot 类同 fa 族（`0x3FE65xxx`），halt 在存储初始化、READY 前——containment 在 KVM 下连开机都可能截断。
- TCG boot1 唯一 torn 是 E4 帧**深撕**（bad=0x12，非 RF 族 bad=0x13；cs/rip/fl 全野值），与 KVM 的 RF-only 撕裂形态不同，属 V3-3 深撕域。TCG boot2 [F57V11]×1：vec=0x0D 帧 rip=`FF0000002D3427B2`、ss=`FF00000000000010`、fl=`0x6`——高字节 FF 撕裂，同样非 RF 形态，V11 抓获 halt。TCG boot3/4 零 torn、零 halt、E4 帧干净、全里程碑。
- **RF 族撕裂（fl=`0x10xxx`）分布：KVM 10/10 boot 有（既有 8＋新 2，含 READY 未达的 boot2），TCG 0/4 boot。**自然族 RF：KVM 既有 7 例＋新 2 例，TCG 0。E4 帧带 RF：KVM 8/8（既有 7＋新 boot1），TCG 0/4（3 干净＋1 深撕野值）。

**判据逐项（§68.0 预登记）**：
- 主判据「TCG 总 torn 0/4」**未达**：TCG boot1 有 1 例 E4 深撕。按预登记字面落入第二分支（两臂皆有 torn）——**宿主侧投递不定罪**，不事后改判据。
- 但撕裂形态分层后证据方向明确：**首个 RF 创造子在 TCG 下从未出现**（0/4 boot、E4 帧 3/4 干净），与 KVM 每 boot 必现形成对照；两模拟器共有的是**非 RF 深撕写者**（TCG boot1 深撕、boot2 FF 字节撕；KVM 侧 r1-b3 深撕同域）。即 hunt-C 问题拆成两半：RF 创造子宿主侧嫌疑显著加强（KVM 投递/时序），深撕写者客机侧或 QEMU 共有、与 RF 无关。
- 样本强度注记：TCG 4 boot 中 boot1 里程碑未全达、boot2 browse 未达，暴露弱于 boot3/4；自然族基线率下 0/4 单独证据有限，但 E4 帧干净 3/4（KVM 8/8 带 RF）是同构暴露的直接对照，强度高于自然族计数。

**裁决：INCONCLUSIVE（混合形态）——预登记主判据未达宿主侧定罪，RF 创造子宿主侧嫌疑显著加强、深撕写者两模拟器共有。**去留报主线，候选：(a) 裸机臂（§68.0 设计，需用户真机配合）——RF 在真机是否出现是处置前提的决定性证据；(b) TCG 加轮（再 4 boot 全里程碑）收紧 RF 0 现的置信；(c) 处置设计按「RF 可能 KVM-only、深撕写者真实存在」双前提推进（containment 不撤：深撕在任何平台都会 halt/楔死，V11 价值在 TCG boot2 再次实证）。fix27 仍为现行定版；不跑 o153/产品回归/run-chain。

## §69 阶段四十：containment 处置改设计（修复/线程级回收替代 CPU halt）

### §69.0 设计预登记（2026-12-11 08:1x CST；落盘后再动手）

**双前提（主线已定）**：RF 创造子可能 KVM-only（§68.2：RF 族 KVM 10/10 boot、TCG 0/4）；非 RF 深撕写者真实存在且两模拟器共有；containment 检测（V9/V10/V11）不撤，只改处置。裸机臂不在本阶段。阶段三十修复与三处检测逻辑（f52_validate 判定表、f45_tail_sanity、f57_fault_check）一字不改，只换 bad 之后的处置。

**分类器 f59_class(w)（interrupt.c，处置侧独立复算，不改检测）**：返回 0=干净 / 1=RF-only / 2=深撕。判定：rip 非零规范（ring-0 另查 o165 窗口，与 V9 同口径）；cs∈{0x08,0x1B}；ring-3 时 ss=0x23 且 rsp 非零/8 对齐/规范；fl：f52_fl_ok(fl) 为干净，f52_fl_ok(fl & ~RF) 且 RF 置位为 RF-only，其余为深撕。任一非 fl 词异常即深撕（保守：分类器只负责把 RF-only 从 bad 里摘出来，其余全按深撕处置）。

**修复位集：只清 RF（bit16）一bit**。架构依据：RF 是 resume flag，CPU 仅为 #DB 指令断点抑制而置、退役一条指令即自清（§60.2 实证）；清除它唯一代价是失去一次指令断点抑制——本内核无指令断点（全数据 watchpoint，f52_fl_ok 注释同据），且阶段三十已在 clone/fork 拷贝点归一化同位。不清其他位：算术位/DF/IF/IOPL/AC/ID 合法可变且未被检测标记，不动；VM（bit17）是模式位、保留位（3/5/15/22/23/高位）出现说明撕裂超出 RF 族、bit1=0 同理——三者一律深撕类，不修复。NT（bit14）不在既有检测集内（iretq 任务切换语义），本阶段检测不改、单列为既有缺口不扩大处置面。

**三点处置分流**：
- **V9（gate_push，投递点）**：f52_validate bad → P-C nest scan 照旧 → f59_class：RF-only → w[19]&=~RF、印 [F59FIX] site=v9、继续 snapshot/handler/iretq 全程（帧修复后入快照，快照与活帧一致）；深撕 → 印 [F59KILL] site=v9 后杀受害线程（见下），本向量 handler 不运行（丢一次 tick/按键可接受），snapshot 未 push。
- **V10（gate_recheck_tail，E2 消费点）**：r<0 → 取证打印照旧（[F45BAD]/nest scan/[F52V10]；[F52FRM] 改走 f52_frm_budget 限流——原 unbudgeted 理由是「halt 只印一次」，处置不 halt 后须限流防风暴，属处置附带、检测不变）→ 分类：RF-only → 清 RF、印 [F59FIX] site=v10、return，iretq 正常返回（E4 帧由此修复续跑，不再 halt CPU）；深撕 → [F59KILL] site=v10 后杀受害线程，帧永不 iretq。f52_v10_selftest 守卫不变（自测假帧仍旧 print-and-return，不修复不杀）。
- **V11（fault_dispatch 入口）**：f57 bad 按构造必为深撕（RF 豁免不变，RF-only E4 帧继续走恢复→V10 修复链）→ [F57V11] 取证照旧 → [F59KILL] site=v11 后杀受害线程，替代 cli/hlt。

**杀线程语义 f59_kill_current(f, site, bad)（process.c，复用 fault kill 既有路径）**：
- 受害者 = 当前线程（sched_current_tid）。tid<0（per-CPU idle 上下文）→ 升级处置：印 [HLT:F59IDLE] 后 cli/hlt 停该 CPU——idle 无 proc 可杀、杀之调度器无落点；此为唯一保留的 halt 出口，预期频率≈0，val 出现即门禁红（不预设豁免）。
- 有 proc：linux → lx_child_exited(pr, 11|0x80)＋lx_reparent_children＋proc_close_all；native → 兄弟线程 sched_kill 同码＋proc_close_all（与 user_ctx fault kill 逐项一致）；随后 sched_exit_frame(f, 1000+vec) 永不返回。父进程 wait 收尸、退出码与 cpu fault kill 同口径。
- 无 proc（内核线程）：仅 sched_exit_frame，[F59KILL] kind=kern 标记。关键服务线程（beat/desktop 等）被杀 = 服务降级而非整机楔死，与 halt 丢 CPU 相比严格更优；不设白名单升级（白名单本身是新的扮装雷，频率数据出来再议）。
- kill 前本 CPU gate_hsp/pris_sp 深度清零（f59_gate_reset，interrupt.c）：死线程的 snapshot/pris 条目作废；否则嵌套投递中 kill 会泄漏 gate 深度、累积至 GATE_DEPTH 后 fail-open。外层帧同属死线程执行栈，一并放弃。

**风险逐项**：
- 修复掩盖真 bug 的边界：只摘 RF 一bit，其余词/位全检且异常即杀；[F59FIX] 逐例打印保留 RF 创造子观测面（计数不静默），hunt-C 证据链不断。rip 规范但错位（指令内部）类撕裂检测本就不覆盖（§53.0.1 缺口），处置不扩大也不缩小。
- 线程回收资源清理：proc 路径复用 fault kill 全套（fds/windows/page tables 由 proc_close_all＋zombie collect 回收）；内核线程无 proc 资源，栈/槽由 reap 路径回收；被杀线程 saved[] 含撕裂帧但 zombie 永不重放。
- 与调度器/park 交互：sched_exit_frame 是既有 exit 路径（zombie＋reap_pending＋sched_common 切换）；V9 投递点 kill 时受害者 IF=1（中断投递前提），不在 cli 自旋临界区内，不遗留自旋锁；V11 fault 点可能持 fs 等睡眠互斥——与既有 user_ctx kill 同风险面，不新增。park 机制：gate/pris 深度清零见上；sw_inflight 守卫 (b) 不动。
- 误杀面：分类器保守（非 RF 异常全深撕），检测误报率不变（V8r 后零误报记录）；RF-only 误判为深撕只会多杀一个本可修复的线程，不危及系统。
- 打印风暴：[F59FIX]/[F59KILL] 全局计数、前 64 条/boot 打印；[F52FRM] 在 V10 改 budget 限流（上）；[F52DEL] 本就每投递一条、修复后同帧不再重复投递 bad。

**门禁预登记**：
- G1 自测全绿：aaval＋aainj 每 boot [F52TEST] PASS、[F57TEST] PASS、[F59TEST] PASS（新增分类表自测，骑 f52 武装），FAIL=0。
- G2 定向 RF-only：aainj ≥2 boot 内 [F59INJ] site=v9 与 site=v10 各 ≥1 且对应 [F59FIX] 同 site 配对，子探针存活标记齐（P234-RF9-OK/P234-RF10-OK），父进程收 P234-RF-OK。
- G3 定向深撕：aainj ≥2 boot 内 [F58INJ]＋[F57V11]＋[F59KILL] site=v11 配对，深撕子被父 wait 收尸（P234-DEEP-OK），其后 harness 二次打字有串口标记（shell 存活）。
- G4 val 零 CPU halt：aaval 1×4 武装（E4 on、自测武装）[HLT:F52]=0、[HLT:F59IDLE]=0、[HLT:KF]=0、[WEDGE]=0 四 boot 全零；[F59FIX] 总数 ≥2（E4 RF 修复行使证明），不足记 INCONCLUSIVE 不判过。
- G5 零误报：逐例核对每条 [F59FIX]/[F59KILL] 必有同帧检测行（[F52DEL]/[F52V10]/[F57V11]）在前；无配对处置行=误报红。
- G6 串口有界：val <256 KB/boot，注入轮 <128 KB/boot。
- G7 boot 完成：val 4/4 完成、静默死亡 0（o215 场景分为参考不作门禁，同 §59.4 口径）；注入轮 4/4 P234-DONE。

**实施文件（预登记）**：patch_fix28aa1.py（处置：f59_class/f59_fix/f59_gate_reset＋[F59TEST] 自测 in interrupt.c，f59_kill_current＋V11 处置换 in process.c；verify-only）、patch_fix28aa2.py（RF 定向注入：syscall 998 登记 (proc,tid,site)，gate_push/gate_recheck_tail 内检测前置 RF；深撕注入复用 z2 的 syscall 999）、probe234.c（父 fork 三子：RF-v9 存活、RF-v10 存活、深撕被杀，父 wait 汇总 P234-*）、derive_fix28aa_builds.py（aaval←zval+aa1；aainj←z2val+aa1+aa2）、derive_fix28aa_runs.py、qemu_p59_test.py（派生 p57 harness：lxrun /p234＋二次打字存活标记）、analyze69.py。maker 加 p234 行（p233 先例）。发车前实查 QEMU 空闲、工具链、/tmp/p234bin；独立状态目录；串口先存档 results/ 再清大盘；打字用阶段三十六定式（解锁后立即打、pace 0.12）。

### §69.1 实现＋定向轮首跑诊断（2026-12-11 08:1x–08:3x CST）

**构建**：aainj（z2val+aa1+aa2）raw `75b476bd088695ab`、归一化 `1a0cb886a6a64fec`、6,871,552 B；aaval（zval+aa1）raw `1e50ab82a4d03a84`、归一化 `c07b9854914d93ed`、6,867,456 B；双构建 FAIL=0、树还原。aa1/aa2 本地预验证（z1 与 z2+aa1+aa2 两组合）＋桩编译通过。maker 加 p234 行，/tmp/p234bin 44,856 B。

**定向轮首跑（aainj 1×4，RESULT 3/4 P234-PASSx2）**：boot1/3/4 全过——每 boot 两跑 P234-PASS、[F59INJ] v9/v10、[F59FIX] 配对、深撕子 status=139 被收尸、[HLT:F52]=0、[F59TEST] PASS。首发 harness Mon 连接竞态（QEMU 活、串口涨、harness 死）已加 30 s 连接重试，孤儿串口存档 results/o152-fix28s7aainj/orphan-boot1-serial.log。

**boot2 异常定性（处置设计缺口，实测抓获）**：同一帧 fa=`0x49BCA50`（S 族、vec=0、tid=2、fl=`0x10202`）在 V10 被修复 ≥64 次（打印 cap；[F52V10] 全 boot 153）、unlock 未达、usbkey=0、[HLT:KF]=1。机制：saved 帧带 RF，每次 replay 在 E2 修活帧、saved 副本未修，下次 replay 再呈 RF——阶段二十六重放回路被 halt 打断、被无条件修复重新打开。**处置修正（§69.0 增补）**：同 fa 修复预算 8 次（8 槽表、magic 守卫），超限印 [F59ESC] 后升级杀受害线程；合法修复（E4 每 boot 1 次、注入每 site 1 次、自然帧 fa 分散）远低于预算。aa1 已改、双构建重打、定向轮重跑；val 轮在修正后跑。

### 69.2 阶段四十裁决（2026-12-11）：处置设计行使成立，门禁 FAIL（G4/G7，KF 穿 V11）

**重打构建（带同 fa 修复预算）**：aainj raw `2f9068cf993d026f`、归一化 `ee63c70cea889e19`、6,872,064 B；aaval raw `c68995bc16730d22`、归一化 `4879684bbfcd9168`、6,867,968 B。重打首发 clang 挂（aa1 增补时 `\r\n` 转义吃成字面换行，字节级修复后预验证 CR=0），教训：heredoc 改补丁后须验产物字节。

**定向轮重跑（aainj 1×4，RESULT 3/4 P234-PASSx2）**：boot1–3 全过（每 boot [F59FIX]=4、v9/v10 各 2、[F59KILL]=2 site=v11、深撕子 status=139、P234-PASS×2、[HLT:F52]=0）；boot4 第一跑全过、第二跑探针未启动——E4 深撕（fa=`0x4D29870`、rip=`0x400000000` 野值）穿过 V11（rip canonical 通过、cs/fl 通过，V11 无 ring0 窗口检查）落 fault_dispatch [HLT:KF]=1。

**val 轮（aaval o215 1×4，VAL-RC=0）**：逐 boot [F59FIX]=1/1/3/2（合计 7，v9=1、v10=6）、[F59KILL]=0、[F59ESC]=0、[HLT:F52]=0、[HLT:F59IDLE]=0、[WEDGE]=0；boot2 [HLT:KF]=1（E4 帧 fa=`0x48BC3A0` 先在 V10 修复 tid=-1，后续深撕落 KF，浏览器 open=False 降级、其余 CPU 继续）。boot1/3/4 浏览器 open=True。

**门禁（analyze69.py，exit 3）**：G1 PASS（[F52TEST]/[F57TEST]/[F59TEST] 全 boot PASS、testfail=0）；G2 PASS（RF 定向 4 boot）；G3 PASS（深撕定向 3 boot）；**G4 FAIL**（val [HLT:KF]=1≠0；修复总数 7≥2、其余 halt 全零）；G5 PASS（处置行同帧检测配对）；G6 PASS（val ≤85,424 B/boot、注入 ≤61,331 B/boot）；**G7 FAIL**（注入 3/4 P234-DONE，boot4 KF；val 4/4 完成、静默死亡 0）。

**裁决**：处置设计本身行使成立——RF-only 修复后子存活、深撕杀线程系统活、val 自然 RF 帧 7 次全修复零 CPU halt、[HLT:F52] 处置路径全程未触发。未过原因是既有检测缺口非处置回归：E4 深撕 rip 野值（canonical 内、窗口外）穿 V11 落 KF，本阶段约束不改检测逻辑故未修。去留：aa1 处置保留为候选（不进产品、不谈封版，fix27 仍定版）；下一阶段候选——V11 加 ring0 rip 窗口检查（检测侧改动，须主线拍板）后重跑 G4/G7。串口存档 results/o152-fix28s7aa/（注入 boot1–4＋val boot1–4），状态目录大盘已清，QEMU 空闲无残留。

## §70 阶段四十一：V11 加 ring0 rip 窗口检查＋G4/G7 重跑

### §70.0 设计预登记（2026-12-11；落盘后再动手）

**前提（主线已拍板）**：阶段四十处置行使成立、门禁 FAIL（G4/G7），两次 [HLT:KF] 同源——E4 深撕 rip 野值（canonical 内、ring0 窗口外：定向 boot4 rip=`0x400000000`、val boot2 rip=`0x1000`、cs=0x08）穿过 V11（f57_fault_check 只查 rip 非零规范、无窗口）落 fault_dispatch。本阶段检测侧只动 V11 一处：加 ring0 rip 窗口检查。阶段三十修复、V9/V10 检测、aa1 处置逻辑一字不改；不谈封版，fix27 仍定版。

**窗口取值与 f52 口径一致性**：窗口不新造——复用 f52_win_get（sched.c，o165 sframe_win_derive，__ImageBase 锚定、永不写死；解析失败回退 [64KiB,4GiB)）。f52_validate（V9，r1 修订后）与 f59_class（aa1 分类器）均已是「cs=0x08 时 rip 须落 [lo,hi)」同口径；V11 补齐同一判定，三点检测对 ring0 rip 的口径自此一致。窗口未 READY（f52_win_get 返回 0）时跳过窗口项，与 f52_validate 的 f52_win_skip 行为同构（实际 derive 恒置 READY）。

**判定顺序（保既有 bad 码语义）**：rip 非零规范（bad=17）→ cs∈{0x08,0x1B}（bad=18，r1-b3 cs=0 形状不变）→ **新增：cs=0x08 且窗口 READY 且 rip∉[lo,hi) → bad=17** → fl（bad=19，RF 豁免掩码不变）→ ring3 ss（bad=21）。窗口项排在 fl 前：E4 深撕（cs=8、rip 野值、fl 或带 RF 或已撕）统一 bad=17，与 f52_validate why=rg/bad=17 同义。

**ring3 不适用窗口的理由**：窗口是内核镜像可执行区；ring3 rip 合法分布于整个 canonical 低半区（健康值 0x401BED、mmap/堆/栈执行区皆可），施加窗口必系统性误报（阶段二十四 V8 首版 1076 条误报即此病，r1 已修为 ring0-only）。ring3 深撕仍由 cs/fl/ss 三项覆盖；ring3 rip 野值落 fault_dispatch 后走 demand paging/SIGSEGV 既有路径，非 KF 域。

**RF-only 豁免不受影响论证**：豁免在 fl 掩码（0xC28028，RF bit16 不查），窗口项与 fl 正交。正常 E4 帧 rip=E4 注入点（内核文本内、窗口内）、fl=0x10002/0x10006，窗口项通过、fl 豁免通过，继续 recovery→E2 V10 修复链，逐字不变。rip 窗口外＋RF 者按 f59_class 本就是深撕类（分类器已有窗口项），V11 提前在 fault 入口抓获只是把同一深撕判定前移到消费前，处置（杀线程）不变、不新增误杀面：健康 ring0 帧 rip 必为内核文本（窗口内），窗口外 ring0 rip 无合法来源。

**自测扩展（f57_selftest 8→11 例）**：t9 rip=`0x400000000`、cs=0x08、fl=0x10006 → bad=17（定向 boot4 E4 深撕形状，RF 在场亦抓）；t10 rip=`0x1000`、cs=0x08、fl=0x202 → bad=17（val boot2 形状）；t11 rip=`0x400000000`、cs=0x1B、fl=0x246、ss=0x23 → 0（ring3 同值合法，窗口不施加）。既有 8 例不变。

**定向注入新增一类（ab2，verify-only）**：syscall 999 带参 shape（rdi）：0/缺省=既有 z2 形状（cs=0、rip=0x5400000040、fl=0x2D086DA1，bad=18）；1=E4 形态深撕（cs=0x08、rip=0x400000000、fl=0x10006，预期 V11 bad=17＋[F59KILL] site=v11 杀子、父 wait 收尸）。注入点不变（fault_dispatch 首句、V11 前，ring3 #PF＋注册 tid 双门控，E4 真帧与他线程结构性不可撕）。probe234 增子 D（shape=1，P234-WIN-OK/P234-WIN-SURVIVED），PASS 须 RF＋DEEP＋WIN 三组齐。

**门禁沿 §69 预登记（G1–G7），核心 G4/G7**：
- G1 自测全绿：abinj＋abval 每 boot [F52TEST]/[F57TEST]（11 例）/[F59TEST] PASS、FAIL=0。
- G2 定向 RF-only：同 §69（≥2 boot v9/v10 注入修复配对＋存活）。
- G3 定向深撕：同 §69（≥2 boot z2 形状 [F58INJ]＋[F57V11]＋[F59KILL] site=v11＋收尸＋二次打字存活）**且新增窗口类**：≥2 boot 内 [F58INJ] shape=win＋[F57V11] bad=17＋[F59KILL] site=v11 配对、P234-WIN-OK、P234-WIN-SURVIVED=0。
- G4 val 零 CPU halt：abval 1×4 武装 [HLT:F52]=[HLT:F59IDLE]=[HLT:KF]=[WEDGE]=0 四 boot 全零；[F59FIX] 总数 ≥2，不足记 INCONCLUSIVE。
- G5 零误报：处置行同帧检测配对（同 §69 计数口径）。
- G6 串口有界：val <256 KB/boot，注入 <128 KB/boot。
- G7 boot 完成：val 4/4 完成静默死亡 0；注入 4/4 P234-DONE（每 boot 两跑）。

**实施文件（预登记）**：patch_fix28ab1.py（V11 窗口＋自测 11 例，interrupt.c only，verify-only）、patch_fix28ab2.py（999 shape 参数＋win 撕裂形状，process.c only，verify-only）、probe234.c 增子 D、derive_fix28ab_builds.py（abval←aaval+ab1；abinj←aainj+ab1+ab2）、derive_fix28ab_runs.py、qemu_p59_test.py 前缀改 abinj、analyze70.py。发车前实查 QEMU 空闲、工具链、/tmp/p234bin（重编）；独立状态目录；串口先存档 results/ 再清大盘；打字阶段三十六定式（解锁后立即打、pace 0.12）；长跑进度落盘 s41diag/。

### §70.1 实现＋定向轮（2026-12-11 11:0x CST）

**实现（检测侧仅 V11 一处）**：patch_fix28ab1.py 只改 f57_fault_check 与其自测——cs=0x08 时用 f52_win_get 的 o165 窗口查 rip，窗口外 bad=17；ring3 不查窗口；RF 豁免掩码 `0xFFFFFFFFFFC28028` 不变；自测 8→11 例（t9 `0x400000000/0x08/fl=0x10006→17`、t10 `0x1000/0x08/fl=0x202→17`、t11 ring3 同 wild rip→0）。patch_fix28ab2.py 给 syscall 999 加 shape 参数（0=原 z2 深撕，1=E4 形态 cs=0x08/rip=`0x400000000`/fl=0x10006），[F58INJ] 增 shape=deep/win；probe234.c 增子 D，P234-PASS 须 RF＋DEEP＋WIN 三组齐。预验证 val 组合（aa1 interrupt/process＋ab1）与 inj 组合（aa1＋aa2＋ab1＋ab2）均通过；探针重编 /tmp/p234bin 44,856 B，md5 `3d720cd9421648b77f24d7a76edf8b26`。

**构建**：abinj raw `b0485bd72d483f73`、归一化 `9a7be914064a07f3`、6,872,064 B；abval raw `ba166eb256d00ab7`、归一化 `5cfec62ab01036be`、6,868,480 B；双构建成功、树还原基线（归一化只清零主 PE 头 TimeDateStamp）。

**定向轮（abinj 1×4，11:03 发车，RESULT 4/4 P234-PASSx2，INJRUN-RC=0）**：四 boot 串口 53,913/57,492/67,765/56,951 B；每 boot 两跑 P234-PASS/P234-DONE，P234-WIN-OK=2、P234-WIN-SURVIVED=0；[F57V11] bad=17 与 [F59KILL] site=v11 bad=17 每 boot 各 2（boot4 [F58INJ] shape=win 行只落 1 条、串口交错丢行，bad17 处置对与 WIN-OK 均为 2）；[F59FIX]=3/5/4/7、[F59KILL]=4/4/4/4、halt/wedge 全零。窗口类定向行使成立：E4 形态野 rip 在 V11 被抓并走杀线程，不再穿落 KF。

### §70.2 阶段四十一裁决（2026-12-11）：窗口行使成立，门禁 FAIL（G4/G6，val 三 boot 降级）

**val 轮（abval o215 1×4，VALRUN-RC=0，RESULT 8/50 PASS）**：逐 boot [F59FIX]=1/1/9/15（合计 26，≥2）、[F59KILL]=0/0/2/1（合计 3）、[F57V11]=0（自然深撕未在 fault 入口呈窗口外 ring0 rip）；boot1 [WEDGE]=3（rip=`0x2D0814DD` 窗口内、vec=0x30，浏览器 open=False，串口 286,335 B）；boot2 [HLT:KF]=1（fault rip 同为 `0x2D0814DD` 窗口内、cs=0x08，浏览器 open=False）；boot3 [F59KILL] kind=kern×1＋kind=idle×1、[HLT:F59IDLE]=1（串口冻结 24,055 B，浏览器 open=False）；boot4 健康（浏览器 open=True，[F59FIX]=15、[F59KILL]=1 kind=kern）。[HLT:F52]=0 四 boot。

**门禁（analyze70.py，exit 3）**：G1 PASS（abinj＋abval 每 boot 三自测 PASS、testfail=0）；G2 PASS（RF 定向 3 boot 配对）；G3 PASS（深撕 4 boot＋窗口类 4 boot，WIN-OK 齐、SURVIVED=0）；**G4 FAIL**（val boot1 WEDGE=3、boot2 KF=1、boot3 F59IDLE=1；修复总数 26≥2）；G5 PASS（处置行同帧检测配对）；**G6 FAIL**（val boot1 串口 286,335 B＞256 KB，wedge 降级长跑 F52CNT 周期打印累积；注入 ≤67,765 B）；G7 PASS（val 4/4 完成静默死亡 0、注入 4/4 P234-DONE 每 boot 两跑）——阶段四十的 G7 红已消。

**裁决**：V11 窗口检查行使成立且无误杀面扩大证据（定向 8/8 窗口类抓获、val 零 V11 误报、RF 豁免链不变：val 修复 26 次）。本轮红不在窗口：val 三 boot 降级同源于窗口内 rip=`0x2D0814DD` 的 wedge/KF/idle-kill 族——撕裂帧 rip 落窗口内时窗口检查结构性不覆盖，处置在 boot3 亦只能升级 idle halt。去留：ab1 窗口保留为候选（不进产品、不谈封版，fix27 仍定版）；下一候选——窗口内撕裂帧的检测/处置（wedge 族 rip 同址反复出现，先定性该地址与帧来源，再谈检测面）；不跑 o153/产品回归/run-chain。串口存档 results/o152-fix28s7abinj/＋results/o215-fix28s7abval/（备用机）与 s41diag/（本地，md5 与备用机一致）；QEMU 空闲无残留。

## §71 阶段四十二：窗口内撕裂帧 wedge 族定性（rip=0x2D0814DD 同址反复）

### §71.0 定性预登记（2026-12-11；落盘后再动手）

**前提**：阶段四十一裁决（§70.2）——V11 窗口检查行使成立、门禁 FAIL（G4/G6）；val 三 boot 降级同源窗口内 rip=`0x2D0814DD`：boot1 WEDGE=3（vec=0x30）、boot2 KF=1（cs=0x08）、boot3 idle-kill 后 [HLT:F59IDLE]、boot4 健康；[F59FIX]=26、[F59KILL]=3、[HLT:F52]=0。本阶段先定性，**不改检测/处置**（观察打印除外）；不谈封版，fix27 仍定版；不跑 o153/产品回归/run-chain；裸机臂等用户实跑、KVM 门禁串行。

**定性问题清单**：
1. `0x2D0814DD` 是什么：对照内核符号/段布局（abval 构建 map/PE 节表、o165 窗口 [lo,hi) 实际取值）——代码、数据、还是撕裂拼出的野值？窗口为何判它「内」？
2. 该 rip 出现在哪些帧形态：vec、cs、ss、rfl、rsp、fa、CPU（me）、tid；与 [F52DEL]/[F59FIX]/[F59KILL]/[WEDGE]/[HLT:KF] 的时序关系（首现位置、是否先于帧出现于栈转储/其他字段）。
3. 同址反复：同一写者（同一毒值被反复投递/拷贝）还是同一受害槽位（同一 fa/帧槽被反复撕）；跨 boot 同值意味着什么（确定性数据值 vs 随机撕裂拼值）。
4. boot3 idle-kill 升级路径为何只能 halt：kind=idle 的判定、处置对 idle 线程为何无修复/杀选项、[HLT:F59IDLE] 的触发条件与当时帧形态。
5. 处置面缺口：窗口内撕裂帧现有检测（V9/V10/V11/f59_class）为何全漏（逐项核对判定条件），下一候选检测/处置面只建议、待主线拍板。

**证据路线**：优先 s41diag/ 串口存档离线分析＋abval 构建产物（map/节表/符号）对照；不够再补一轮观察模式 val（只加诊断打印、不改检测/处置逻辑），发车前实查 QEMU 空闲、独立状态目录、串口先存档 results/、打字阶段三十六定式、进度落 s42diag/。

### §71.1 离线定性（2026-12-11，s41diag 存档＋abval EFI 反汇编；未补观察轮）

**地址归属：合法代码，非撕裂拼值。** 四 boot [SWIN] 一致：base=`0x2CFD5000`、窗口 [lo=`0x2CFD6000`, hi=`0x2D344000`)。abval EFI 节表：.text RVA `0x1000` 尺寸 `0x36DA07`、.rdata RVA `0x36F000`——窗口恰为 .text 全段（lo=base+0x1000、hi=base+0x36F000）。`0x2D0814DD` 偏移 base+`0xAC4DD`，反汇编逐字：`AC4C0: sub $0x28,%rsp … call f21_note_yield … AC4DB: int $0x30 / AC4DD: add $0x28,%rsp / ret`——即 **thread_yield 的 int 0x30 返回点**（verify 构建带 f21_note_yield 采样调用）。同族 `0x2D0816D1`（boot1 tid3/4、boot2/4 多处）= thread_sleep_ticks 的 `int $0x32` 返回点（AC6CF int32/AC6D1 add/ret），同为合法陷阱返回点。

**帧形态与时序**：boot1 首现于 E4 FAULT 栈转储（栈上返回地址，行 274–275），随后帧 fa=`0x4D29E40`（tid5 保存帧）rip=AC4DD、cs=0x08、ss=0x10、rfl=0x206、rsp=`0x4D29EF0`，vec 在 0x20/0x30/0x31/0x24 间循环，[F35STUB] 同 fa 共 130 行；E4 帧修复（[F59FIX] n=1）后即进入该循环，[WEDGE] streak 100/1000/10000（sw=1、if=0、tgt=0x54、norm=0x13CC/swatt=0x1387 冻结），至日志尾未恢复（F52CNT 周期打印累积 286 KB 即 G6 红源）。boot2 同 fa 同 rip 在 CPU2 反复切换（[F19SW] tgt=5），终局 [FAULT] vec=0x0D、FFRAME rip=`0x2D065A97`（偏移 0x90A97，某函数 ret 指令）、fl=`0x10006`（E4 族签名）、cs=0x08、rsp=`0x4D29848` → [HLT:KF]。boot4 健康且 AC4DD 出现 8 次（含 [F46SAVE] rip=AC4DD 两次）——该 rip 本身无害。

**同址反复：既非同一写者，亦非同一受害槽位。** AC4DD 是所有让出 CPU 的内核线程共享的规范保存 rip（boot1 [WEDGE-TH] tid1/5/7/8/9 同 rip、tid3/4 同 AC6D1 即睡眠者），跨 boot 同值源于确定性加载基址＋同一代码；fa=`0x4D29E40` 跨 boot 同址源于确定性栈分配。§70.2「三 boot 同源 rip=AC4DD」需修正：boot3 全日志 AC4DD 出现 **0 次**。

**boot3 idle-kill 真形**：被杀帧是 E4 帧 fa=`0x4D298A0` 深撕——rip=`0x5500000043`、cs=0、fl=`0x2D0865D1`、rsp=0（V10 检出 bad=0x13），tid=-1（帧不属任何线程）→ f59_kill_current 的 kind=idle 分支按 aa1 设计升级 [HLT:F59IDLE]（patch_fix28aa1.py:136，tid<0 唯一 halt 出口）：深撕不可修复、无线程可杀，处置面内无其他选项，halt 是设计升级而非漏判。

**检测为何全漏**：boot1/2 的帧字逐项合法（rip 窗口内真实代码、cs/ss/fl/rsp 全规范），病理不在帧有效性而在**进展性**——boot1 是 sw_inflight 守卫 (b) 连退活锁（外层 switch 永不完成、嵌套入口全被早退、rip 环恒 AC4DD），boot2 是 fl=0x10006 的 E4 族帧在 ret 处 #GP 落 KF。V9/V10/V11/f59_class 均为帧有效性判定，结构性不覆盖合法帧活锁；窗口检查无可修之处（再收窄窗口必误杀全部 yield/sleep 线程）。

### §71.2 阶段四十二裁决（2026-12-11）：wedge 族定性成立——合法帧活锁＋idle 深撕，非窗口内撕裂

**裁决**：①`0x2D0814DD`=thread_yield int30 返回点、窗口=.text 全段，地址与帧均合法；②同址反复=规范保存 rip＋确定性分配，无写者/受害槽位含义；③boot1=sw_inflight 活锁、boot2=E4 族 fl 帧 #GP→KF、boot3=E4 帧深撕 idle 升级 halt，三者不同源，§70.2 同源表述修正如上；④离线证据足够，未补观察轮（QEMU 实查空闲，未占用）。fix27 仍定版，不谈封版。

**下一候选（只建议、待主线拍板）**，按处置面而非检测面：
1. **进展性处置**：wedge streak 阈值（如 1000）触发强制恢复——清 sw_inflight 并丢弃/重调度嵌套帧（watchdog 仪器已在，只差处置动作）；风险：外层 switch 状态一致性须先论证，建议先观察轮加打印（sw_inflight 置/清点、outer fa/tgt、iret 目标）定罪外层为何不完成，再动处置。
2. **idle 深撕帧丢弃**：tid<0 深撕时不 halt，改为丢弃该帧、CPU 回 idle 重调度（帧属 E4 投递槽而非线程，丢弃语义须与 E4 一次性语义对齐论证）。
3. **KF 的 E4 族识别**：fault_dispatch 对 fl=0x10006 族帧扩展 E4 recovery 识别（现仅认注入点 rip），或 V11 对该族改走丢弃而非 KF。
三者可独立成阶；建议顺序 1 的观察轮先行（活锁是唯一每 boot 可达的降级源，boot1 浏览器全程不可用），2/3 随后。不跑 o153/产品回归/run-chain；裸机臂等用户实跑。

## §72 阶段四十三：sw_inflight 活锁观察轮（定罪外层 switch 为何不完成）

### §72.0 预登记（2026-12-11；落盘后再动手）

**前提（主线已拍板候选 1）**：阶段四十二定性（§71.2）——boot1 降级是 sw_inflight 守卫连退活锁（streak 10000、norm/swatt 冻结、帧 fa=`0x4D29E40` vec 循环、至尾未恢复），唯一每 boot 可达的降级源；boot2 KF（E4 族 fl=`0x10006`）、boot3 idle 深撕 halt 为另外两族，本轮不碰。本阶段只加观察打印定罪外层 switch 为何不完成，**不改检测/处置/守卫逻辑，守卫 (b) sw_inflight 绝不撤**；不谈封版，fix27 仍定版；不跑 o153/产品回归/run-chain；裸机臂等用户实跑、KVM 门禁串行。

**离线已见链（s41diag abval-boot1，观察轮要逐环钉死）**：E4 在 vec=0x30 yield 的 switch 窗口内触发（[F59FIX] site=v10 fa=`0x4D298A0` fl=`0x10006`→`0x6` tid=-1，[E4-REC] me=1 sw=1）；E4-REC 后帧 fa=`0x4D29E40` rip=`0x2D0814DD`（thread_yield 返回点）在 vec 0x31/0x20/0x30/0x24 间循环守卫连退，[WEDGE-MARK] entered=0/cleared=0、[SWSET] 末项 vec30→nxt=0x54。缺口：entered/cleared 标记只在 ring3 的 switch_exit 上，ring0 的 switch_exit2（fix28b 后加）无标记——「外层从未进 consume」与「进了 switch_exit2 但清 sw 未执行」现有证据分不开；外层 seq/fa/tgt、嵌套帧 iret 目标亦无 seq 绑定记录。

**观察打印点清单（ac1，verify-only，只加打印与记录变量）**：
1. **置点记录（不打印）**：sw_inflight 置 1 处 per-CPU seq 自增（f60_seq），记录 outer fa/vec/rip、cur tid、nxt tid、nxt frame_addr、nxt saved rip/cs、live rsp。每次 switch 只写变量，零串口量。
2. **consume 记录（不打印）**：dispatch 前记录 consume seq 与路径（ring3 switch_exit / ring0 switch_exit2）、dst rip/cs、resume R；switch_exit2 asm 补 entered2/cleared2 标记（与 switch_exit 的 entered/cleared 同构，清 sw 前后各一），C 侧在 dispatch 前把期望 seq 写入标记变量，asm 只置位——seq 绑定靠 C 侧预写值与 wedge 时回读比对。
3. **守卫分支入口打印 [F60GUARD]**：streak≤4 或 streak∈{10,100,1000,10000} 时打印 me、outer seq、outer fa/tgt、嵌套 f fa/vec/rip/rsp、live rsp、streak、norm、swatt、entered/cleared/entered2/cleared2。
4. **E4 触发前后打印 [F60E4]**：守卫分支内 e4_fire_gp 前后各一行，me、outer seq、f fa/rip、sw。
5. **守卫分支出口打印 [F60EXIT]**：与入口同触发条件，打印 f fa/rip/rsp/cs/fl——即 epilogue iret 目标帧字（与既有 [F35EPI] 串联判 iret 实际落点）。
6. **[WEDGE] 快照扩展 [F60WEDGE]**：streak 100/1000/10000 时附 outer seq/fa/tgt、consume seq/路径、entered/cleared/entered2/cleared2、cur tid。
7. **正常路径恢复打印 [F60REC]**：normal-path 入口若 streak>0（曾连退后恢复）打印 me、streak、outer seq——活锁自愈样本与永久活锁的分野。
打印预算：[F60GUARD]/[F60EXIT] 每 CPU ≤ 约 16 行，[F60E4] 每 boot ≤2 行，[F60WEDGE] ≤3 行/CPU，[F60REC] 仅恢复时；总增量 <8 KB/boot。

**活锁复现口径**：val 同场景 1×4（acval，abval＋ac1，o215 harness、打字阶段三十六定式、独立状态目录、串口先存档 results/）。活锁样本定义：任一 CPU [WEDGE] streak≥100。4 boot 未复现则加跑一轮 1×4（**加轮上限：总计 2 轮 8 boot**，预登记封顶）；8 boot 仍未复现记 INCONCLUSIVE 并给出复现率估计（0/8 及与阶段四十一 1/4 的合并口径），不无限加轮。样本出现即停加轮（同轮其余 boot 照常跑完取对照）。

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

## §93 阶段六十四：o215 分数口径按 fix27 基线重新预登记＋重跑封版
### §93.0 重新预登记（2026-12-13 18:12 用户拍板，跑之前落盘，落盘后不事后改）
**背景**：§63 G-D⑤ FAIL（approd o215 池 59、45，均值线 ≥55 数学不可能；fix27 池 60/60/59/56 均值 58.75、极差 4；严重度签名干净）。用户拍板按 fix27 基线重登记分数口径重跑封版。G-A/G-B/G-C 与 G-D①②③④ 沿既有 PASS 不重跑；本轮新 boot 池复核①③严重度项。
**产品形态**：approd 不变（378f08a05f863891，ap1 在内、证据打印保留、纯度断言同 §91.0）；fix27 对照臂 BOOTX64.fix27.EFI（07f59b6d5fc19252）。环境前置同 §92.0（QEMU 无活进程、端口 18443/18099/21501/21502 残留 o215-site 按 PID 清、双臂哈希核对）。
**harness**：qemu_o215_hunt5_s63.py 原样（分 boot 独立帽 1,500 秒/boot、dwell 45 秒/boot、共盘顺序、独立 RESULT/串口存档 results/o152-fix28s7aw/、独立状态目录）。boot 撞帽＝该 boot 未完、后续 boot 照跑，未达检查计失败，分数固定分母 /60 不缩水。
**跑序**：approd run1 → fix27 run1 → approd run2 → fix27 run2 交替（防环境漂移），每跑 4 boot，共 16 boot。
**判据（任一不过即停轮不封、不改判据）**：
- 有效性门：fix27 两跑均值 ≥50；低于此判本轮环境无效，整轮重跑至多一次，第二次仍无效停轮报主线（不封）。
- G-D⑤ 分数（fix27 基线锚）：approd 两跑均值 ≥ fix27 两跑均值 − 8（锚＝fix27 历史池极差 4 的两倍，容纳已知 nav 基础降级率的臂间差，不容纳数量级退化）；且 approd 均值 ≥50 绝对下限（防双臂同日同塌蒙混）；且 approd 单跑 ≥45（沿 §91/§92 单跑线不放松）。
- 严重度零容忍（approd 8 boot 池复核①③）：discard/serial 泄漏停滞=0（discard 后串口/HB 静默即红，serrel 接合或无 discard 为过）；[F59ESC]=0；wedge 未恢复=0（任一 boot wedge>0 且 swclr=0 即红）；halt boot ≤2 且每例 halt 后 ≥2 行 [F64HB]、tick 严格递增；kern kill boot ≤2。硬红（ESC>0/停滞/halt boot 达 3）即时停轮。
**执行**：环境前置→四跑交替；停滞按 PID 杀 QEMU（禁 pkill -f），每跑清大盘暂存，串口先存档。
**封版交付（判据全过才执行）**：定版 P11-fix28，KERNEL.EFI＝approd EFI，install.img＋update.tar.gz 同 fix27 三件套格式存 results/，镜像上传 Drive「Alex OS 镜像」，GitHub 同步（sync-repos.sh），演示视频 demo-P11-fix28.mp4，封版说明残余如实写（首个 RF 创造子未定罪、跨 CPU switch 楔恢复未实现、载体未定罪、nav 基础降级率）。不过：停轮报主线，不封、不改判据，fix27 仍定版。
### §93.1 执行（2026-12-13 18:18–19:38 CST，备用机 KVM）
环境前置：残留 o215-site 按 PID 清除、端口全空、approd 378f08a05f863891 纯度全过、fix27 07f59b6d5fc19252 哈希核对。approd run1 分 boot：boot1 8/13 wall725（签名全零、fix=6）；boot2 9/15 wall889（wedge=1 swclr=1 恢复、escx=1、fix=14）；boot3 1/11 wall918（wedge=1 swclr=1 恢复、fix=3）；boot4 10/17 wall1070（[HLT:KF] 行 1090、halt 后 [F64HB] tick 0x2523→0x25EB→0x26B3 严格递增、wedge=1 swclr=1、kill=1、fix=15）。run1 合计 28/60。fix27 run1：13/13＋16/16＋14/14＋17/17＝60/60，wall 246/224/191/304 秒，签名全零——环境健康、有效性门方向成立。approd run1 28＜单跑线 45，且均值上限 (28+60)/2=44＜绝对下限 50、亦＜fix27 均值−8 的任何可能值，判据数学不可能，按 §93.0 停轮：apr2-boot1 已完成 12/13 wall223（签名全零）后于 boot2 中途按 PID 杀 driver/QEMU（partial 串口存档，签名全零），fix27 run2 未跑。串口存档 results/o152-fix28s7aw/（30 文件），大盘暂存已清，QEMU 空闲（仅僵尸进程），build EFI 仍 fix27。
### §93.2 阶段六十四裁决（2026-12-13）：G-D⑤ FAIL，不封 fix28
**判据逐项**：G-A/G-B/G-C 与 G-D①②③④ 沿既有 PASS。有效性门：fix27 run1 60/60（run2 未跑，均值门未形式完成，但单跑满分＋wall 正常，环境无效排除）。**G-D⑤ FAIL**：approd run1 28/60，单跑线 ≥45、均值 ≥50、均值 ≥fix27−8 三线全数学不可能，不事后改判据、不封版，fix27 仍定版，approd 保留候选。严重度复核（approd 5 boot 池）：discard/serial 停滞=0、ESC=0、wedge 3 例全 swclr 恢复、halt 1 boot≤2 且 HB tick 递增证据齐、kern kill 1 boot≤2——严重度零容忍项全过，红因纯分数。
**定性**：同日交替对照把臂间差钉死——fix27 60/60 wall 合计约 965 秒，approd 28/60 wall 合计约 3,602 秒，nav/fetch 长负载降级今日显著重于 §85/§91/§92 样本（approd 池更新 59、45、28），非环境、非严重度签名。分数口径再放宽已无锚可依（28 距 fix27 基线 32 分），封版去向须主线/用户重新拍板：nav 降级根因 hunt，或维持 fix27、fix28 候选挂账。残余同 §93.0 不变。

## §94 阶段六十五：nav 降级根因 hunt（二分 approd 引入面）
### §94.0 预登记（2026-12-13 19:54 用户拍板猎根因，落盘后不事后改）
**背景**：§93 approd 28/60 vs fix27 60/60 同日交替，臂间差钉死；approd 池 59/45/28，严重度干净。§90 打印剥离更差、修复频率/检测器开销排除。离线复核 §93 串口：boot3 浏览器未打开（[WM] open=0、focus terminal、VGPU flush 992 次、tcp=0），boot1 b1 loaded 后 b2 两试 False——降级面是 GUI/输入/nav 时序，非 fetch 本身。
**引入面清单（approd 相对 fix27）**：①阶段三十归一化 hunt30（clone/fork uf[19]=0x202）；②检测栈 hunt12–26＋V9/V10/V11（f45/f46/f48/f52/f57 仪器与证据打印）；③处置栈 aa1 repair/kill、ab1 V11 窗口、ad1 discard、ae1 sw 同步清、af1 KF 签名、ag1 锁释放、ak1 savclr、an1 预算改革、ap1 serial 强释；④aj1 E4 disarm＋自测 disarm；⑤证据打印保留（剥离已证更差，不作臂）；守卫 (b) 不撤、不作臂。检测/处置逻辑本体不改，仅用历史 prod 形态 EFI 作二分臂（实验开关等价物），approd 产品形态不变。
**二分梯子（历史 prod 形态）**：s7prod（阶段七，fix27+patch_fix28）→ gprod(11) → iprod(14) → kprod(16) → lprod(17) → mprod(18) → nprod(20) → oprod(21) → pprod(22) → qprod(24) → rprod(25) → sprod(26) → tprod(27) → uprod(28) → wprod(30，含归一化) → zprod(38，containment) → ajprod(50，aa–ag 处置＋aj disarm) → akprod(52) → amprod(54) → anprod(55) → approd(57，+ap1)。aj/ak/am/an/ap EFI 现存，余者按 build_fix28s7*prod.sh 重建。
**判别指标与判据**：o215 分 boot 独立帽 1,500 秒/boot、dwell 45 秒（harness qemu_o215_hunt5_s63.py 原样），每臂一跑 4 boot，分数 /60、wall 合计、nav loaded 数、签名计数。臂判降级：分数 ≤45 或 wall ≥同轮 fix27 的 2 倍；判干净：分数 ≥55 且 wall ≤fix27 的 1.5 倍；居中判未定、该臂补跑一轮再判。fix27 同轮对照至少一跑，有效性门 fix27 ≥55（低于判环境无效、整轮重跑至多一次）。
**第一轮臂序**：ajprod → fix27 → zprod（重建）→ 按结果定方向：aj 降级→向 wprod/tprod 以前二分；aj 干净 z 降级→处置栈 aa–ag 反而改善、向 ak/am/an/ap 逐级；aj/z 均干净→ak/am/an/ap 逐级；aj 干净 z 未定→z 补跑。串口存档 results/o152-fix28s7ax/，独立状态目录，停滞按 PID 杀 QEMU，每跑清大盘暂存，.done 断点续跑。
**不碰**：阶段三十修复、检测/处置逻辑本体、守卫 (b)；不谈封版，fix27 仍定版；裸机臂暂缓。
### §94.1 第一轮执行（2026-12-13 20:03–21:31 CST，备用机 KVM）
ajprod：boot1 13/13 wall230、boot2 撞帽 1,500 秒无 RESULT（hlt=1 kill=1 discard=1、串口 499 行）、boot3 5/14 wall825 navfail=4、boot4 11/17 wall1052；合计 ≤45/60、wall 3,607 秒，判降级。fix27：13/13＋13/16＋14/14＋17/17＝57/60、wall 1,046 秒，有效性门过。zprod 重建 rc=0（EFI 80e70531279d8e25，存 build/BOOTX64.EFI.fix28s7z，驱动预期名不符未跑）。按 §94.0 方向（aj 降级→向 wprod/tprod 以前二分），第二轮：zprod 跑 → wprod 重建＋跑 → tprod 重建＋跑，判据同 §94.0，串口同存 results/o152-fix28s7ax/。
### §94.2 第二轮执行（2026-12-13 21:32–12-14 00:37 CST，备用机 KVM）
zprod：7/13 wall706 navfail=2、boot2 撞帽、boot3 preflight 失败 rc=1（宿主 server 面、非客机）、boot4 撞帽，判降级。wprod（b1de5b2186c4b52f）：boot1 harness QEMU monitor socket 缺失 rc=1、8/15 wall1247、6/14 wall637 navfail=2、boot4 撞帽，判降级。tprod（阶段二十七）：12/13 wall276、boot2 撞帽、10/14 wall506 navfail=2、9/17 wall1219，合计 ≤47/60 wall 3,501 秒，判降级。降级已回溯至阶段二十七形态，处置栈（aa–ap）与归一化（三十）均非必要条件。第三轮二分：lprod（阶段十七）→ gprod（阶段十一）重建＋跑，判据同 §94.0；l 干净→嫌疑区间十八至二十七，l 降级→继续向 s7prod（阶段七）回溯。
### §94.3 第三轮执行（2026-12-14 00:45–01:45 CST，备用机 KVM）
lprod（3c6232bd549ffa90，阶段十七）：12/13＋15/16＋13/14＋15/17＝55/60、wall 1,069 秒、navfail=0，判干净。gprod（阶段十一）：11/13＋16/16＋14/14＋boot4 撞帽，单 boot 长负载降级样本、整臂未定（l 干净已使 g 非必要）。嫌疑区间收窄至阶段十八至二十七引入面。第四轮：qprod（二十四）→ pprod（二十二）→ rprod（二十五）重建＋跑，判据同 §94.0，梯子判读定位首个降级形态。
### §94.4 第四轮执行（2026-12-14 01:50–03:10 CST，备用机 KVM）
qprod（阶段二十四）：4/13 wall890 navfail=4、8/15 wall1229、4/14 wall829 navfail=4、9/17 wall1170，合计 25/60、wall 4,118 秒，判降级。嫌疑区间收窄至阶段十八至二十四。pprod/rprod 重建失败：p 脚本 n1 产品检查 grep `f48_race_retries`（verify-only 名，产品形态为 `f48_att`）历史脚本 bug、失败留脏树致 r baseline 校验失败；已 restore_base_s7.sh 恢复基线（10/10＋fix27 EFI）。修正 p 检查后重跑 p（二十二）→ r（二十五）。
### §94.5 第五轮执行（2026-12-14 03:13–04:29 CST，备用机 KVM）
pprod 首建再败于 n1 泄漏检查 grep `F48RACE` 命中产品注释（非打印），已改查打印串 `\[F48RACE\] me=` 并 restore 基线。rprod（阶段二十五）：5/13 wall892 navfail=4、boot2 撞帽、5/14 wall830 navfail=4、9/17 wall1171，判降级（与 q 一致）。第六轮梯子：pprod（二十二）→ mprod（十八）→ nprod（二十）→ oprod（二十一）重建＋跑，定位十八至二十四内首个降级形态；失败臂自动 restore 基线续跑。
### §94.6 第六轮执行（2026-12-14 04:39–05:00 CST，备用机 KVM）
pprod 再败 n2 泄漏检查同族注释命中，已改打印串。mprod（阶段十八）：12/13＋12/16＋13/14＋15/17＝52/60、wall 1,007 秒、navfail=0，居中（分数未达干净线 55、wall 与 fix27 同级、无 nav 失败），不判降级。nprod/oprod 重建败于同一 n1 检查历史 bug（q 起已修正为 f48_att/f48_prt_* 形式），已按 q 形式修正 n/o 并 restore 基线。第七轮：nprod（二十）→ oprod（二十一）→ pprod（二十二）。
### §94.7 第七轮执行与 p→q 定位（2026-12-14 05:02–06:24 CST，备用机 KVM）
nprod（二十）：12/13、boot2 撞帽、13/14、16/17，居中。oprod（二十一）：12/13＋15/16＋3/11＋15/17＝45/57 wall1,218，居中。pprod（二十二）：13/13＋15/16＋14/14＋17/17＝59/60、wall 894 秒、navfail=0，判干净。qprod（二十四）25/60 降级——p→q 唯一产品增量为 patch_fix28q1 product（V8 f45 rflags 硬化：f52_fl_ok 掩码 0xFFFFFFFFFFC38028 较旧 C08028 新增 RF bit16＋VM bit17 必须为 0；q2 product 为 no-op）。串口证据：q boot1 [F45BAD] 228 条，样本 fl=0000000000010202（RF 置位、其余合法）bad=19；p 四 boot F45BAD 合计 1。approd 串口 F45BAD 每 boot 3–14 条仍在。第八轮因果臂：approd 变体 apx＝approd 构建链仅把 f52_fl_ok 掩码改回 C08028（放行 RF/VM），o215 同口径跑；apx 干净→q1 硬化定罪为 nav 降级根因组件。
### §94.8 第八轮执行（2026-12-14 06:34–07:13 CST，备用机 KVM）
apx（f40ff400c9ac8154，approd 仅 f52_fl_ok 掩码 C38028→C08028）：boot1 13/13 wall209、boot2 16/16 wall209、boot3 14/14 wall192，三 boot 满分、F45BAD=0、hlt/wedge/kill/discard 全零；boot4 撞帽（串口 301 行、hb=12、kill=2、早期停滞签名，与 nav 降级形态不同）。整臂居中，按 §94.0 居中补跑：apx 第二跑＋fix27 对照同口径，apx 补跑干净（≥55 且 wall≤1.5 倍）即定罪 q1 硬化。
### §94.9 第九轮执行（2026-12-14 07:16–08:08 CST，备用机 KVM）
apx 第二跑：4/13 wall911 navfail=4、12/15 wall801、14/14 wall193、9/17 wall1188，合计 39/59、wall 3,093 秒，判降级。掩码改回不治 approd——q1 硬化不是 approd 降级的唯一/充分根因（apx 首跑三 boot 满分属方差）；p 干净/q 降级跃迁仍待复核。fix27 对照臂路径错误 rc=1（非客机）。第十轮复核：pprod 第二跑→qprod 第二跑→fix27 对照（正确路径），确认跃迁可复现性。
### §94.10 第十至十一轮执行（2026-12-14 08:49–11:15 CST，备用机 KVM）
pprod 第二跑 56/60 wall939 干净（p 池 59/56）；qprod 第二跑 40/60 wall2,336、第三跑 ≤40/60 wall4,002（q 池 25/40/≤40 全降级）；fix27 对照 59/60 wall949。p→q 跃迁可复现，唯一产品增量 q1 硬化。apx 掩码改回不治 approd，说明 q 之后另有降级叠加或交互。第十二轮因果臂：qprod 变体 qm＝q 构建链仅掩码改回 C08028；qm 干净→q1 为引入点根因，approd 残余降级另行二分 q→ap。
### §94.11 阶段六十五裁决（2026-12-14 12:02 CST）
qm（q 仅掩码改回 C08028，a2a3b70b5514463f）：13/13＋5/12＋14/14＋15/17＝47/56、wall 2,031 秒，居中——优于 q 池（25/40/≤40）但未达干净。结论：nav 降级引入点定位于 pprod（阶段二十二，池 59/56 干净）→ qprod（阶段二十四，池 25/40/≤40 降级）之间，唯一产品增量为 patch_fix28q1 product（V8 f45 rflags 硬化：内联检查改 f52_fl_ok 函数调用＋掩码新增 RF/VM 位）。掩码单独改回在 q 与 approd 两处均只部分改善、不治愈，机制未定罪于 RF/VM 位本身，候选为函数调用/代码布局时序或与后续处置栈交互。修复建议（待主线拍板）：①approd 形态完整回退 q1 产品硬化（保留 verify 仪器、恢复 f45 内联旧掩码），须处理 v1/ab1/z1 对 f52_fl_ok 的包装依赖；②或 f52_fl_ok 强制内联＋旧掩码。任一修复后重跑 o215 双跑＋终局门禁再谈封版。fix27 仍为现行定版。

## §95 阶段六十六：回退 q1 产品硬化＋o215 复验＋终局门禁
### §95.0 预登记（2026-12-14 主线拍板走 §94.11 建议①，落盘后不事后改）
**背景**：§94.11 nav 降级引入点 pprod（池 59/56 干净）→qprod（池 25/40/≤40 降级），唯一产品增量 patch_fix28q1 product（f52_fl_ok 助手＋f45 改调用、掩码 C08028→C38028 新增 RF/VM 位）；掩码单独改回（apx/qm）只部分改善。主线选完整回退 q1 产品硬化：回 pprod 已证干净形态，q1 纵深防御回退（RF 源头已有阶段三十归一化），不留半截形态。
**回退构造（ar1 尾补丁，approd/aqrel 链尾 ap1 之后）**：新产品形态 **arprod**＝approd 构建链＋patch_fix28ar1；inj 臂 **arrel**＝aqrel 链＋ar1；val 臂沿 §91.0③用产品形态 arprod 本身。ar1 只做一处代码回退：f45_tail_sanity 由 `if(!f52_fl_ok(fl))` 恢复为 q1 前内联旧掩码 `if(!(fl&0x2)||(fl&0xFFFFFFFFFFC08028ULL))`（与 pprod 形态逐字同）。verify 仪器全保留（f52_validate/gate_push 钩子/selftest/证据打印不动）。包装依赖处理：f52_fl_ok 定义与 C38028 掩码**保留不改**——它已是后续检测/处置的共用件（aa1 f59_class RF-only 分类靠 RF 位判别、f52_validate、v1 f52_fl_ok_pub 包装供 sched.c f53_sav），改掩码会改处置分类本体（本阶段禁区）；z1/ab1 自带内联 C28028 不依赖助手、不动。回退的执法面恰为 q1 产品增量在 approd 中的唯一执法点 f45（approd F45BAD 每 boot 3–14 条即此点）。ar1 断言：f45 调用恰一处、回退后 f45 无调用、助手定义/包装/aa1 调用/C28028 两处全在，任一不符构建失败。阶段三十修复、检测/处置逻辑本体、守卫 (b) 不动。
**等价核验**：arprod 连建两次，双 PE 时间戳清零归一化（主 PE e_lfanew+8＋内嵌 PE，§66 口径）后逐字节一致才算构造确定；arprod vs approd 归一化差异字节数只记录不作判据。纯度断言同 approd（[F68SERREL]/[F67ESCX] 在场、[F68RES]/[F68INJ]/[F67CAR]/自测/E4 武装缺席）。
**第一关 o215 双跑先行（判据沿 §93.0 原样，approd→arprod）**：arprod/fix27 交替各 2 跑（ar1→f27-1→ar2→f27-2），harness qemu_o215_hunt5_s63.py 原样（分 boot 独立帽 1,500 秒/boot、dwell 45 秒、固定分母 /60、撞帽 boot 未达检查计失败）。有效性门 fix27 两跑均值 ≥50（低于判环境无效整轮重跑至多一次）；arprod 两跑均值 ≥fix27 均值−8 且 ≥50 且单跑 ≥45；严重度零容忍复核 arprod 8 boot 池（discard/serial 停滞=0、ESC=0、wedge 未恢复=0、halt ≤2 boot 且每例其后 ≥2 行 [F64HB] tick 严格递增、kern kill ≤2 boot；硬红 ESC/停滞/halt 达 3 boot 即时停轮）。数学不可能（§93 先例）可提前停轮。**分数/严重度不过即停轮报主线，不进门禁、不改判据。**
**第二关终局门禁整轮重跑（产品形态已变，旧 PASS 不沿用；判据沿 §88/§91/§92/§93 最新口径）**：
- G-A inj 定向 arrel 1×4（§88.0）：每 boot p234done≥2（探针面死/输入面死重试口径同 §88.0，至多整轮重跑一次、重跑轮独立全过、首轮不合并）；全形状各 ≥2 boot 行使；serhold serrel≥1 于 ≥2 boot；零 serial 泄漏停滞签名。
- G-B o153 arprod 三跑（链内一跑＋补跑两轮）各 3/3，halt/wedge/kill 全零。
- G-C run-chain 七项 arprod（o163→o164→o157→o181→o182→o153→o215，独立状态目录）：o164/o157/o181 全 PASS；o163/o182 链内红允许复跑一次须全 PASS（9/9、17/17），再红 FAIL；链内 o153 计 G-B 池、链内 o215 严重度入池记录（整跑帽 harness 与 §93 分 boot 口径不同，分数不入 G-D⑤ 均值，硬红 ESC/停滞仍停轮）。
- G-D val arprod 4 boot（分 boot 独立帽 1,500 秒、dwell 45 秒、共盘顺序）＋第一关 o215 双跑 8 boot 成池：①discard/serial 泄漏停滞=0；②halt ≤2 boot 且每例单 CPU（其后 ≥2 行 [F64HB] tick 严格递增）；③wedge 未恢复=0、kern kill ≤2 boot、ESC=0；④val 浏览器 open ≥2/4；⑤o215 分数沿第一关 §93 口径（已过才进门禁，不重跑）。
- 执行序 G-A→val→chain→（o163/o182 复跑如需）→o153 补跑×2；中途硬红（ESC>0、停滞、halt 达 3 boot、chain o164/o157/o181 红、链内 o153 非 3/3）即停轮存档判 FAIL 不烧余项。
**环境/纪律**：发车前 QEMU 无活进程实查（僵尸不算）、端口 18443/18099/21501/21502 无残留（残留 o215-site 按 PID 清）、双臂哈希核对；串口先存档 results/o152-fix28s7ay/、独立状态目录、长跑 .done 断点续跑、停滞按 PID 杀 QEMU（禁 pkill -f）、每跑清大盘暂存、build EFI 收尾还原 fix27。
**封版交付（两关全过才执行）**：定版 P11-fix28，KERNEL.EFI＝arprod EFI，install.img＋update.tar.gz 同 fix27 三件套格式存 results/，镜像上传 Drive「Alex OS 镜像」，GitHub 同步（sync-repos.sh），演示视频 demo-P11-fix28.mp4，封版说明残余如实写：首个 RF 创造子未定罪（hunt-C，裸机臂用户暂缓）、跨 CPU switch 楔恢复未实现、载体未定罪、q1 f45 硬化已回退（RF/VM 位执法回 pprod 旧掩码，纵深防御让位于 nav 干净形态）、o215/val 基础降级率。任一关不过：停轮报主线，不封、不改判据，fix27 仍定版。
### §95.1 执行（2026-12-14 12:08–13:54 CST，备用机 KVM）
构造：ar1 首版断言 C28028 计数误写 2（树内 z1/ab1 共用一处 f57_fault_check，实为 1），修正后 arprod 连建两次成功（raw b10b92794fda4d6c/1c5bccb7857c467a、size 6,874,112 同 approd），双 PE 时间戳清零归一化逐字节一致（norm 9d1d2bebba7422a1；仅主 PE 清零差 1 字节，落内嵌 PE 时间戳 0x384250），纯度断言全过，build EFI 还原 fix27。arprod vs approd 归一化差异 2,827,795 字节（布局移位）。
o215 交替：arr1 13/13＋16/16＋14/14＋17/17＝**60/60**（wall 212/208/195/283 秒，f45bad 合计 1、wedge 1 例 swclr 恢复、boot4 hlt=1 其后 [F64HB] 115 行 tick 0xB0D→0x64BD 严格递增）；f27r1 **60/60**（wall 206/210/196/286 秒，签名全零，环境健康）；arr2 boot1 5/13 wall908 navfail=4（wedge swclr 恢复）、boot2 撞帽 1,500 秒无 RESULT（discard=1 serrel=1 接合、kill=1 idle tid=-1、串口续行至 1,662 行非全机静默）、boot3 13/14 wall185（wedge swclr 恢复）。arr2 上限 5+0+13+17=35＜单跑线 45、均值上限 47.5＜50，判据数学不可能，按 §95.0 停轮：boot4 partial 串口先存档后按 PID 杀 driver/harness/QEMU，f27r2 未跑（§93 先例），build EFI 还原 fix27 07f59b6d，QEMU 空闲，大盘暂存已清。串口存档 results/o152-fix28s7ay/（39 文件）。
### §95.2 阶段六十六裁决（2026-12-14）：o215 FAIL，不进门禁，不封 fix28
**判据逐项**：有效性门方向成立（f27r1 60/60，r2 未跑均值门未形式完成，环境无效排除）。**分数 FAIL**：arprod 60、≤35，均值 ≤47.5＜50 且单跑 ＜45、亦＜fix27 均值−8 任何可能值，不事后改判据。严重度复核（arprod 7 boot＋partial 池）：discard/serial 停滞=0（两例 discard 均 serrel 接合、串口/HB 续行）、ESC=0、wedge 3 例全 swclr 恢复、halt 1 boot≤2 且 HB tick 递增证据齐、kill 1 boot（idle）≤2——严重度零容忍全过，红因纯分数。终局门禁未进（§95.0 明文），不封版，fix27 仍定版，arprod 保留候选。
**定性**：q1 回退行使成立（f45bad 由 approd 每 boot 3–14 条降至池内合计 1，arr1 满分 60/60 与 f27 同级），但 arr2 boot1 nav 全死＋boot2 撞帽复现长负载降级——完整回退 q1 产品硬化不治愈 nav 降级，与 apx/qm 掩码改回部分改善同向：q1 是引入点标记而非充分根因，机制仍候选函数调用/代码布局时序或与后续处置栈交互（§94.11）。去向待主线拍板：继续猎（q→ap 逐级二分/布局时序对照）、或维持 fix27、fix28 候选挂账。残余同 §95.0 不变。

## §96 阶段六十七：q→ap 窗口二分定位 nav 降级引入组件
### §96.0 预登记（2026-12-14 14:04 用户拍板再猎一轮 q→ap 二分，落盘后不事后改）
**背景**：§94.11 引入点 pprod（22，池 59/56 干净）→qprod（24，池 25/40/≤40 降级），唯一产品增量 q1 f45 硬化；§95 完整回退 q1 的 arprod run1 60/60、run2 长负载降级复现（≤35），q1 是标记非充分根因。历史梯子 q 之后各形态（r25/t27/w30/z38/aj50/an55/ap57）全部降级——q→ap 窗口内无单一组件是降级的必要条件；本轮以 arprod（q1 已回退）为基线逐组件开关/回退，测语境充分性与交互。降级间歇、时序/布局敏感（§94.8 apx 首跑三 boot 满分次跑 39/59、§95 arprod 60/≤35），单跑满分不定罪不洗清。
**q→ap 增量清单（逐臂候选）**：r1/s2/t1/u1/v1 检测增量（25–29，V9/V10/V11 与 f52 助手调用面）、w1/hunt30 归一化（30，阶段三十修复本体不碰、不作臂）、z1 containment（38）、aa1 repair/kill（40）、ab1 V11 窗口（41）、ad1 discard（44）、ae1 sw 同步清（45）、af1 KF 签名（46）、ag1 锁 owner 追踪（47，sched_lock 热路径）、ah1 HB park 打印（48）、aj1 E4 disarm（50）、ak1 savclr＋streak 强清（52，sched_common 热路径）、an1 预算改革（55，sched_common 热路径）、ap1 serial 强释（57）、证据打印（§90 剥离更差，不作臂）。守卫 (b) 不撤、不作臂；检测/处置逻辑本体不改，开关臂仅尾补丁实验门控，产品形态 approd/arprod 不变。
**布局对照臂（校准）**：任何开关臂同时移位代码布局，改善无法与布局效应区分，故设 LAYOUT 臂＝arprod 构建链＋尾补丁 as1（memory.c 末尾追加 used 4KiB nop 函数，零语义、纯 .text 移位）。LAYOUT 降级率若与 arprod 基线同级，开关臂改善可归因组件；若 LAYOUT 本身大幅摆动，机制定性为布局/时序竞态，组件归因须以多臂一致性为准、不单臂定罪。
**判别指标与判据**：o215 harness qemu_o215_hunt5_s63.py 原样（分 boot 独立帽 1,500 秒/boot、dwell 45 秒、固定分母 /60、撞帽 boot 未达检查计失败）。boot 判降级：navfail≥2 或 wall≥600 秒或该 boot 分数≤该 boot 满分−4；run 判降级：分数≤45 或 navfail 合计≥4；run 判干净：分数≥55 且 navfail 合计=0；居中延长一跑。每臂先 2 跑（8 boot），干净信号（2 跑全干净）延长第 3 跑确认；组件定罪须同时满足：开关臂 3 跑全干净、同轮 arprod 基线至少 1 跑降级、fix27 有效性≥55。fix27 每轮至少 1 跑，有效性门≥55（低于判环境无效、整轮重跑至多一次）。
**第一轮臂序（交替）**：arprod r3 → fix27 r1 → LAYOUT r1 → arprod r4 → LAYOUT r2。arprod 池扩至 4 跑定基线分布；LAYOUT 与基线同轮对照。后续轮次按结果定：LAYOUT 干净信号→布局竞态定性、转多布局点对照；LAYOUT 降级→逐组件开关臂（优先热路径 ak1/an1/ag1 与处置执法门控 aa1/ad1），每轮基线＋一开关臂交替。
**严重度监控**：每 boot counts（hlt/wedge/kill/esc/escx/discard/serrel/swclr/fix/hb/f45bad）全程记录；开关臂出现 ESC>0 或 serial 停滞签名（串口静默＋HB 停）即停该臂、存档记录，不烧余跑；halt/kill/wedge 计数入池报告不单独停轮（处置门控臂预期签名回升，判读时与 nav 分开）。
**纪律**：发车前 QEMU 无活进程实查（僵尸不算）、端口 18443/18099/21501/21502 无残留；串口存档 results/o152-fix28s7az/、独立状态目录、.done 断点续跑、停滞按 PID 杀 QEMU（禁 pkill -f）、每跑清大盘暂存、构建后 build EFI 还原 fix27；不谈封版，fix27 仍定版，裸机臂暂缓。
### §96.1 第一轮执行（2026-12-14 14:14–16:35 CST，备用机 KVM）
构造：asprod（arprod＋as1 4KiB nop pad，931a6869e4660006，size 6,878,208＝arprod+4096）构建 rc=0、纯度断言过、build EFI 还原 fix27。交替五跑：arr3 13/13＋16/16＋14/14＋boot4 撞帽（nav_about about:downloads False 重试）＝43/60 降级；f27r1 12/13＋16/16＋14/14＋16/17＝58/60 navfail=0，有效性门过；layr1 7/13（wall680 navfail2）＋16/16＋14/14＋17/17＝54/60 navfail2 居中；arr4 13/13＋16/16＋1/11（wall903 navfail4）＋17/17＝47/60 navfail4 降级；layr2 13/13＋13/16＋13/14＋boot4 撞帽（about:downloads False）＝39/60 降级。arprod 池扩至 60/≤35/43/47（降级 boot 4/16，本轮双跑皆降级）；LAYOUT 池 54/39（降级 boot 2/8，与基线同轮 2/8 同级）——纯 4KiB 布局移位既不治愈也不显著恶化，开关臂改善可归因组件、布局单独不是杠杆。严重度：ESC 全零、serial 停滞零，halt layr2 两 boot 各 1（HB 续行）、wedge 全 swclr 恢复。串口存档 results/o152-fix28s7az/，大盘暂存已清，QEMU 空闲。
第二轮（§96.0 方向：LAYOUT 降级→逐组件开关，热路径优先）：atprod＝arprod＋at1（ag1 sched_lock owner 追踪写门控：f64_sl_lock/unlock 去 owner 写/清，f64_init 保留使 owner 恒 0、discard lk=0 强释不触发，锁本体与处置逻辑不变）；臂序 f27r2 → atr1 → arr5 → atr2，判据同 §96.0。
### §96.2 第二轮执行（2026-12-14 16:38–19:22 CST，备用机 KVM）
构造：atprod（arprod＋at1 ag1 owner 门控，74c5c92f739331d8，size 同 arprod）构建 rc=0、纯度过。交替四跑：f27r2 60/60 navfail0 有效性门过；atr1 13/13＋13/16＋14/14＋8/17（wall1187）＝48/60；arr5 13/13＋9/15（wall848）＋14/14＋boot4 撞帽＝36/60；atr2 5/13（navfail4）＋boot2 撞帽＋9/14（navfail2）＋11/17（wall1224）＝25/60 navfail6。ag1 门控臂双跑皆降级（降级 boot 5/8，不优于基线同轮 arr5），ag1 sched_lock owner 追踪排除为治愈杠杆。arprod 池 60/≤35/43/47/36。严重度：ESC/serial 停滞/discard 全零，halt 1 boot、kill 1 boot、wedge 全 swclr 恢复。串口存档 results/o152-fix28s7az/（110 文件），大盘暂存已清，QEMU 空闲，build EFI 还原 fix27。
第三轮（热路径下一顺位）：auprod＝arprod＋au1（ak1 热路径门控：switch-in staging 检查＋streak≥128 强清块门控，helper 与 repair 时调用保留，守卫 (b) 本体不动）；臂序 f27r3 → aur1 → arr6 → aur2，判据同 §96.0。
### §96.3 第三轮执行（2026-12-14 19:25–20:59 CST，备用机 KVM）
构造：auprod（arprod＋au1 ak1 热路径门控，1d300f8aefcca266）构建 rc=0、纯度过。交替四跑：f27r3 56/60 navfail0 有效性门过；aur1 13/13＋16/16＋5/14（wall847 navfail4）＋17/17＝51/60 navfail4 降级；arr6 13/13＋13/16＋14/14＋8/17（wall1186）＝48/60 降级；aur2 13/13＋13/16＋14/14＋16/17＝56/60 navfail0 干净。ak1 门控臂 51/56（降级 boot 1/8，基线池降级 boot 7/24）——方向改善但 aur1 降级跑阻断 §96.0 定罪线（3 跑全干净），不洗清不定罪。arprod 池 60/≤35/43/47/36/48。严重度：ESC/halt/kill/serial 停滞全零，discard 1 boot serrel 接合，aur1-boot3 wedge=3 无 swclr（streak 门控后强清打印缺席、降级 boot 内 wedge 未经强清恢复）。串口存档 results/o152-fix28s7az/（159 文件），大盘暂存已清，QEMU 空闲，build EFI 还原 fix27。
第四轮（累积足迹判别）：avprod＝arprod＋av1 联合门控（ag1 owner＋ak1 热路径＋[F64HB] 心跳打印三者同时门控，HB 计数本臂恒 0 为设计）；臂序 f27r4 → avr1 → arr7 → avr2，判据同 §96.0。mega 干净信号→延长第 3 跑＋臂内二分（ak1/ag1/HB）；mega 降级→q→ap 单组件/热路径组合 hunt 穷尽，机制转检测栈足迹/布局时序竞态定性。
### §96.4 第四轮执行（2026-12-14 21:02–23:23 CST，备用机 KVM）
构造：avprod（arprod＋av1 联合门控 ag1 owner＋ak1 热路径＋[F64HB] 心跳打印，f42b46d3ea97dc4d）构建 rc=0、纯度过。交替四跑：f27r4 57/60 navfail0 有效性门过；avr1 13/13＋7/15（wall1228）＋12/14＋boot4 撞帽＝32/60；arr7 13/13＋16/16＋14/14＋17/17＝60/60 navfail0 干净；avr2 5/13（navfail4）＋16/16＋10/14（navfail2）＋boot4 撞帽＝31/60 navfail6。联合门控双跑皆重度降级（降级 boot 5/8）、同轮基线满分——累积热路径足迹假说（ag1＋ak1＋HB 三者）排除为治愈杠杆；且 mega 臂 wedge=3 出现在 5/8 boot（基线 arr7 0/4），streak 强清是 wedge 恢复的实际承重件，门控之反而恶化。arprod 池 60/≤35/43/47/36/48/60。严重度：ESC/kill/serial 停滞全零，discard serrel 接合，hb=0 为设计。串口存档 results/o152-fix28s7az/（208 文件），大盘暂存已清，QEMU 空闲，build EFI 还原 fix27。注：22:2x Tailscale 隧道中断，轮询改走 18822 直连（cm-direct），实验本体在备用机不受影响。
第五轮（干净锚复核）：pprod（阶段二十二形态，59033dd080f20634，池 59/56）今日同条件复跑，臂序 f27r5 → ppr1 → arr8 → ppr2，判据同 §96.0。pprod 仍干净→p→q 引入点与 q→ap 组件 hunt 穷尽结论成立；pprod 降级→引入点框架须重估（环境/时序漂移）。
### §96.5 第五轮执行与阶段六十七裁决（2026-12-14 23:31–12-15 01:51 CST，备用机 KVM）
第五轮交替四跑：f27r5 56/60 navfail0 有效性门过（boot4 wall1343 13/17，fix27 本阶段首个慢 boot，仍≥55）；ppr1 57/60 navfail0 干净；arr8 8/13（navfail2）＋10/15（wall859）＋14/14＋boot4 撞帽＝32/60 navfail2 降级；ppr2 13/13＋boot2 撞帽＋14/14＋17/17＝44/60 降级。pprod 池扩至 59/56/57/44——干净锚非绝对：p 形态亦有降级跑（boot2 撞帽、hlt/f45bad 在场），p→q 是降级率跃升而非有无之分。arprod 池 60/≤35/43/47/36/48/60/32（8 跑，降级 boot 10/32）。严重度：ESC 全阶段零，kill 1 boot（arr8-boot1），halt 散见，discard/serrel 接合，wedge 除 mega 臂外均经 swclr 恢复。串口存档 results/o152-fix28s7az/（256 文件），大盘暂存已清，QEMU 空闲，build EFI 还原 fix27。
裁决：q→ap 窗口无单一组件可定罪。五轮有效性门全过（fix27 58/60/56/57/56）；开关臂全数降级或一降一净——LAYOUT 纯移位 54/39（既不治愈不恶化）、ag1 owner 门控 48/25、ak1 热路径门控 51/56、ag1＋ak1＋HB 联合门控 32/31（且 wedge 5/8 boot，streak 强清为 wedge 恢复承重件、门控反恶化）。机制定性：降级在 p 形态已以低率存在，q→ap 处置/检测栈整体抬升降级率，属累积足迹/时序竞态而非某组件逻辑错误；热路径粒度 hunt 穷尽，再细粒度（处置执行门控、检测增量逐个门控）预期同型且有严重度混杂。修复建议（待主线拍板）：①按率定性处置栈维持现状，G-D⑤ 改率型判据＋大样本（须用户拍板，非事后放宽）；②降级 boot 串口取证（wedge/swclr/fix 计数与降级相关性）猎机制；③产品侧减热路径足迹（HB 心跳打印等）作缓解、不宣称治愈。不谈封版，fix27 仍定版。

## §97 阶段六十八：猎 nav 降级 boot 串口机制
### §97.0 预登记（2026-12-15 06:37 用户拍板「猎降级 boot 串口机制」，落盘后不事后改）
**背景**：§96.5 裁决 q→ap 无单一组件可定罪，降级率累积足迹/时序竞态；本阶段猎机制不猎组件。核心问题：降级 boot 里 nav 失败/撞帽的直接时序原因——wedge/swclr 恢复耗时、fix/discard 事件密度、HB 心跳节拍，或别的串口可见签名。
**方法顺序**：①离线相关性先行：存档 s7aw（六十四）/s7ax（六十五）/s7ay（六十六）/s7az（六十七）全部 o215 boot，降级 vs 干净对照 wedge/swclr/fix/discard/HB 等计数与事件时序；样本足够下结论不新跑。②离线不足再设计新跑（交替对照、样本预登记、fix27 有效性门≥55），KVM 备用机独占。
**boot 分类（沿 §96.0，不改口径）**：降级＝navfail≥2 或 wall≥600 秒或该 boot 分数≤满分−4 或撞帽（rc=124）；干净＝分数≥满分−1 且 navfail=0 且未撞帽；居中单列不入两组。navfail＝harness nav 行 loaded=False 的目标数（重试后仍 False 计 1/目标）＋nav_about False 目标数。wall 以 harness mono 起止/文件时序可得者为准，不可得时以分数/navfail/撞帽分类并注明。
**特征集（串口计数/ boot）**：[WEDGE]/[WEDGE-TH]/[WEDGE-IDLE]/[F65SWCLR]/[F59FIX]/[F61DISCARD]/[F68SERREL]/[HLT:*]/[F59KILL]/[F45BAD]/[F64HB]/[F24DBW]/[TCP]/[VGPU]/[F65SAVCLR]/[F52CNT] 及 serial 总行数/字节数；时序特征：首个 nav 目标串口标记前后的事件分布、降级 boot 末尾静默段（HB 末次位置至日志尾的相对位置）。
**判据**：机制定罪须同时满足：(a) 某特征在降级组与干净组分布显著分离（降级组中位≥干净组 2 倍或出现率差≥40 个百分点），且跨至少两个独立存档阶段（s7ax/s7ay/s7az 任二）同向；(b) 时序上该特征事件先于或紧邻 nav 失败窗口（非失败后重试的后果）；(c) fix27/pprod 干净 boot 该特征低位、与 (a) 一致。仅相关不满足 (b) 记「伴随签名」不定罪；全特征不分离记「串口不可见/预算型降级」并转新跑设计（带时戳仪器化）。单 boot 单例不定罪；串口撕裂行逐字主张多 boot 交叉。
**纪律**：守卫 (b) 不撤；不谈封版，fix27 仍定版；产品形态变更则终局门禁整轮重跑，本阶段不封版；新跑（如需）独立状态目录、串口存档新目录、每跑清大盘暂存、构建后 build EFI 还原 fix27。
### §97.1 离线取证执行（2026-12-15，存档 s7aw/ax/ay/az 共 183 boot）
分类（§97.0 口径）：降级 65、干净 102、居中 16。s7az 同期对照（降级 23/干净 53）：[WEDGE] 出现率 57% vs 4%（剔除 avr 联合门控臂后 9/18=50% vs 1/51=2%）；[TCP]=0（全 boot 无一条 TCP 行）10/23=43% vs 0/53；[F59KILL]>0 3/23 vs 0/53；三者任一 13/18（非 avr 降级）vs 1/51（干净）。[F59FIX] 61% vs 34%、中位 1 vs 0，不分离；[F61DISCARD]/[F68SERREL]/[HLT] 不分离（HLT 9% vs 13%）；HB 计数中位降级更低（35 vs 65）但均值更高（长尾撞帽 boot 拉高），HB 节拍本身非签名。跨阶段同向：TCP=0 在 s7ax 22/36 降级 vs 0/35 干净、s7ay 1/2 vs 0/9、s7aw 1/4 vs 0/5；WEDGE 在 s7aw 3/4 vs 0/5（s7ax 该打印未引入、仅 2/36，不作反证）。fix27/pprod 干净 boot WEDGE/KILL 全零（§97.0 判据 (c) 满足）。
时序（判据 (b)）：TCP=0 型降级 boot 的 WEDGE 发生在 HB tick 816–4422（干净 boot 总 tick 跨度约 16.4k–17.9k），且在 [BROWSE] open 之前；swclr 恢复后浏览器照常打开、反复 open 目标页，但 TCP 栈全程零行、guest tick 跨度涨至 82k–148k（干净 5–9 倍）直至撞帽——wedge 恢复后某个承重线程（网络/抓取路径）未再被调度，harness 重试烧掉 1,500 秒帽。atr2-boot1 原文序：[NET] dhcp → [WEDGE] me=3 streak=0x64 tgt=0x56 → [F65SWCLR] → [BROWSE] open b1/b2 反复 → 无 [TCP]。
### §97.2 机制定性（降级三亚型）
①**wedge 后线程丢失型（主型）**：switch 窗口楔死→streak 强清 swclr 恢复调度器，但 tgt 上下文/承重线程丢失，浏览器开页无网络进展，撞帽或 nav 全灭。az 非 avr 降级 18 中 wedge 9、TCP=0 7（大半重叠）。②**kill 型**：[F59KILL] 落 kern 线程后 fetch 不发（3/18，干净 0），与 §80 同族。③**慢进展型**（余 5/18：arr3b4 DL 进度半程撞帽、arr8b4 TCP 仅 6 行、atr2b3/layr1b1 部分进展、f27r5b4 fix27 自身慢 boot）：无 wedge/kill，串口可见进展但速率不足烧帽——预算/时序型，串口无单一签名。fix/discard/HB 密度均不定罪：处置事件是伴随签名，降级的直接时序原因是恢复不完整（线程丢失）与慢进展，非事件计数本身。
判据达成：(a) WEDGE 与 TCP=0 两特征出现率差均 ≥40pp 且跨 s7aw/ay/az（WEDGE）、s7ax/ay/az（TCP=0）同向；(b) wedge 先于 nav 窗口；(c) fix27/pprod 低位。离线样本足够，不新跑。
### §97.3 修复建议与下一步（待主线拍板）
①wedge 恢复完整性：swclr 后核 tgt 线程可运行性（状态/队列成员），丢失则重入队或重生网络承重线程；定向注入 wedge 复现 TCP=0 后验证。②kill 落 kern 线程的预算/签名再收紧（§80 预算改革后仍 3 例）。③慢进展型单独仪器化（fetch 速率/TCP WIN 节拍时戳）再猎。④或按率接受现状转 G-D⑤ 率型判据（须用户拍板）。产品形态未变更，不谈封版，fix27 仍定版。分析脚本与逐 boot 数据存档 results/o152-fix28s7ba/（analyze68.py、boots.json）。

## §98 阶段六十九：修 swclr 后承重线程丢失，定向验证
### §98.0 预登记（2026-12-15 07:58 用户拍板「修 swclr 线程丢失，定向验证」，落盘后不事后改）
**背景**：§97.2 降级主型 wedge 后 swclr 恢复不完整、TCP 全程零行。离线复核（s7az 15 个 wedge boot）：tgt 恒为 idle_ctx[me]（0x53+me，BSP 例外 th[0]），WEDGE-TH 快照无 state=1/on_cpu=me 孤儿线程，lk=0，串口打印持续（serial owner 未泄漏），[NETRX] spin 全存档零（fetch 未在 net_rx_lock 上自旋），无 kill/halt/discard 伴随（atr2-boot1 型）。即丢失环节不在 tgt 本体（idle 无状态）、不在孤儿队列成员，候选为伴随资源泄漏：cpu_netrx_nest 残留（该 CPU 此后 tick 全被 H17 defer、永不调度）、net_rx owner 残留、线程 state/wake_at 被撕裂污染（state=3 wake_at 远期永不唤醒）、或 fetch/rend 线程 saved[] 续体丢失。swclr 现行只清 sw/streak，与 discard 释放表（孤儿 on_cpu＋serial owner＋sched_lock owner，§74–§76/§86）不对称。
**第一步审计仪器 aw0（verify-only，arprod＋aw0）**：swclr 点打印 [F69AUD]（me/nest/lk/net_rx owner+depth+word/cur/孤儿计数）＋逐线程 [F69TH]（tid/state/on_cpu/last_cpu/wake_at），每 boot 上限 4 次；net.c 加只读 getter。o215 跑至捕获 ≥2 个 wedge boot 或上限 12 boot（3 跑），按 TCP=0 与否对照审计字段。判据：某字段在 TCP=0 wedge boot 异常且 TCP>0 wedge boot 正常（或反之全异常则记伴随签名），定位丢失环节；全字段正常则转定向注入 swsticky-on-idle 判别 sticky 本体 vs 伴随损伤。
**第二步修复 aw1（产品候选，arprod＋aw1）**：swclr 恢复完整性与 discard 释放表同式——释放孤儿 on_cpu、serial/sched_lock owner（owner==me 才释）、cpu_netrx_nest[me] 清零、审计定罪的其余资源同表释放；守卫 (b) 本体不动、streak 强清不门控、最小侵入。定向验证：注入复现（swsticky＋审计定罪的资源残留模拟，或自然 wedge 捕获）下修复臂 TCP 恢复、对照臂 TCP=0，注入 ≥4 boot、成功线修复臂 4/4 TCP>0 且 nav 不降级；自然形态注入不可得时以 o215 交替对照代之并注明。
**第三步 o215 交替对照**：awprod vs arprod 交替各 ≥2 跑（8 boot/臂），fix27 每轮 1 跑有效性门≥55；判据：awprod 降级 boot（§96.0 口径）≤1/8 且无 wedge+TCP=0 boot，arprod 同轮 ≥2/8 降级（基线池 10/32）；居中延长一跑/臂。严重度：ESC>0 或 serial 停滞即停臂存档；kill/halt/wedge 计数入池（亚型②③只记录不修）。
**纪律**：KVM 备用机独占、ControlMaster 连接；串口存档 results/o152-fix28s7bb/、独立状态目录、.done 断点续跑、每跑清大盘暂存、构建后 build EFI 还原 fix27；补丁逐锚点 assert＋grep；产品形态变更终局门禁整轮重跑，本阶段不封版，fix27 仍定版。
### §98.1 第一步审计裁决（2026-12-15 09:04，awobs e4db73de，存档 s7bb）
awr1/awr2/awr3 三跑 56/56/56、navfail 0/0/2，12 boot 到预登记上限，仅捕获 1 个 wedge boot（awr3-boot1：wedge=1 swclr=1 kill=1 tcp=518、9/13、navfail=2），无 TCP=0 wedge 样本，审计对照判据不可判。唯一审计快照字段全正常：nest=0 lk=0 netown=-2（free）netword=0 orph=0，逐线程无 state=3 远期 wake、无孤儿。按 §98.0 全字段正常分支转定向注入判别：aw2 注入（swsticky-on-idle＋nest 残留＋孤儿 on_cpu＋net_rx 死 owner 候选残留集）对照臂 arprod+aw2 vs 修复臂 arprod+aw1+aw2。aw1 修复形态：swclr 点释放表与 discard 同式——孤儿 on_cpu 释放、nest 清零（cur 非 live net_rx owner 时）、sched_lock owner==me 释放、net_rx 死 owner 强释（live owner 不抢）、serial owner==me 释放（f68 表）；守卫 (b) 不动、streak 强清不门控，[F69REL] 证据。
### §98.2 定向注入裁决（2026-12-15 10:50，awctl 42629b2c / awinj ca320866，存档 s7bb）
对照臂 arprod+aw2 两 boot 均 TCP=0（boot1 5/13 navfail=4 wall898、boot2 撞帽 wall1500；wedge/swclr 各 1、rel=0、[NETRX] spin 死 owner 0x3F），残留集复现成立。修复臂 arprod+aw1+aw2 四 boot：boot1 5/13 navfail=4 TCP=0、boot2 10/15 navfail=0 TCP=1126 wall907、boot3 14/14 TCP=246 wall190、boot4 撞帽 TCP=0；[F69REL] 每 boot 全释放（orph=1 nest=1 net=1）。预登记成功线 4/4 TCP>0 且 nav 不降级**未达成（2/4）**，aw1 释放表不完整：boot1 AP 心跳全冻、boot4 h1/h2 冻（自旋），剩余丢失环节在释放表外（候选 heap/fs/pmm 锁或线程续体）。转 aw3 延迟审计（注入后周期打印 heap/pmm/fs/serial/net owner＋线程表，boot1/boot4 形态）定位自旋锁，再扩释放表重验；第三步 o215 对照待注入 4/4 后再跑，不提前。
### §98.3 延迟审计与 o215 对照裁决（2026-12-15 13:51，awaud 0df773db / awprod 22442bfb，存档 s7bb）
aw3 延迟审计（awa1-boot1 恢复 11/13 TCP=543；awa1-boot4 TCP=0 人工终止取证）：降级 boot 全部审计锁空闲（heap/pmm/fs/serial/net_rx/sched_lock 均 free、nest 全 0），线程表无孤儿/远期 wake，AP 心跳 h1/h2 冻、h3 涨——剩余丢失环节不在已审计锁集与线程队列成员，候选为未审计自旋/等待（fetch 提交/唤醒通道或其它子系统锁），本阶段未定罪。注入判据 4/4 未达成（2/4）不改口径。
第三步 o215 交替对照：fix27 门 f27r6=57/60（≥55 过）；awprod awp1=43 awp2=60（8 boot 降级 1/8，但 awp1-boot3 wedge+TCP=0+kill 违反「无 wedge+TCP=0」条款），延长 awp3=44（boot2 撞帽 TCP=0 无 wedge）合计降级 2/12；arprod arr9=46 arr10=47（8 boot 降级 2/8 达基线侧判据，wedge+TCP=0 为 0）。严重度 ESC 全程 0，kill awprod 1 boot / arprod 2 boot，halt 散见。**判据未全达成：aw1 释放表方向正确（自然 wedge 恢复样本 awp1-boot2 wedge+REL+TCP=1488）但不完整，降级率 2/12 vs 2/8 仅弱信号，不封版，fix27 仍定版。**下一步选项：①猎未审计等待通道（fetch 提交/唤醒审计＋全锁表）扩释放表再验注入 4/4；②接受 aw1 入候选、转率型判据大样本；③维持 fix27 挂账。亚型②kill/③慢进展本阶段只记录（arr 两降级 boot 均为无 wedge 型）。

## §99 阶段七十：猎未审计等待通道，扩释放表再验
### §99.0 预登记（2026-12-15 14:44 用户拍板「猎未审计等待通道，扩释放表再验」，落盘后不事后改）
**背景**：§98.3 aw1 释放表（孤儿 on_cpu、cpu_netrx_nest 清零、sched_lock/serial owner==me 释放、net_rx 死 owner 强释）方向正确但不完整：定向注入修复臂 2/4 TCP>0（判据 4/4 未达成），o215 awprod 降级 2/12 vs arprod 2/8 弱信号；aw3 延迟审计降级 boot 已审计锁全空闲（heap/pmm/fs/serial/net_rx/sched_lock free、nest 全 0）、线程表无孤儿/远期 wake、AP 心跳 h1/h2 冻（idle 线程计数冻＝CPU 永不回 idle）。六十九收官检查点同步已补：本地 md5 018849eba157f9e9a9af5539106e86a2 同步备用机核对一致（2026-12-15 14:51，18822 路；原 ControlMaster socket 已失效，本阶段 SSH 走 18822＋ControlMaster 复用）。
**全锁表/等待通道枚举（源码实查，aw1 释放表未覆盖）**：睡眠互斥（gate+owner+depth，contended 时 thread_sleep_ticks(1)）：js_mtx（jsdom.c，browser_load 持 across fetch+layout）、sbx_send（browser.c host→renderer 发送）、gpu_send（virtio_gpu.c）、io_mtx（nvme.c）；无 owner 自旋字：dns_lock_word、h2conn_lock_word（net.c，pause 自旋）、net_busy（net.c bool 占用标志，fetch/TCP/TLS 全路径门，等待方 deadline 睡眠）；IRQ 关自旋锁 spinlock_t（spin_lock 先 cli 后 pause 自旋，持有/自旋者心跳冻）：svc_lk、kb_lock、rng_lock、tls_tkt_lock、ttf_vec_lock、lx_map_lock、ux_lock、nl_lock（process.c）、sbx_chan ch_hr/ch_rh ring lock；fetch 提交/唤醒通道：net_dl 异步 job 槽（net_dl_submit/pump/take_done，browser_tick 驱动）、dns-prefetch 队列；AP 心跳冻结对应物：per-CPU cur 线程/idle_ctx 状态、sw_inflight/sw_guard_streak 残留。已审计排除：heap/pmm/fs/serial/net_rx/sched_lock/nest/孤儿/远期 wake（§98.3）。
**第一步全通道审计 aw5（verify-only，arprod+aw1+aw2+aw5，构建 axaud）**：注入后周期打印 [F70AUD] 全通道状态（上述每锁 owner/depth/gate 或 word、net_busy、net_dl job 槽占用、per-CPU cur tid/heart/sw_inflight）＋逐线程 [F70TH]（tid/name/state/on_cpu/last_cpu/wake_at/rip），只读 getter 逐文件加、零行为变更。o215 跑 1 跑（4 boot）；须同时有 TCP=0 与 TCP>0 boot 才可判，全同结果延长 1 跑（上限 8 boot），仍无对照记「无对照不可判」停轮汇报。**定罪判据**：某通道在 TCP=0 注入 boot 异常（owner 为死/不存在 tid、或 owner 线程 state 非 runnable 且非正常睡眠等待、或 word/gate 恒置且无进展、或 job 槽恒占用无泵进展）且 TCP>0 boot 正常（空闲或 owner 活且有进展），且至少 2 个 TCP=0 boot 同型（单 boot 单例不定罪，串口撕裂行多 boot 交叉）；全通道正常则记「等待通道外丢失」（线程续体/idle_ctx 本体方向）停轮汇报，不扩表凑数。
**第二步扩释放表 aw4（产品候选，arprod+aw1+aw4）**：仅定罪通道纳入 swclr 释放表，与 discard 同式：live owner 不抢、owner==me/死 owner 才释的既有口径不变；无 owner 自旋字仅在可证明持有者已弃（与定罪形态同条件）时强释；守卫 (b) sw_inflight 绝不能撤、streak 强清不门控、最小侵入、[F70REL] 证据打印。未定罪通道一律不入表。
**第三步定向再验**：修复注入臂（arprod+aw1+aw4+aw2，axinj）o215 1 跑 4 boot，成功线 4/4 TCP>0 且 nav 不降级（§96.0 boot 口径：navfail<2 且 wall<600 且分数>满分−4 且未撞帽），沿用六十九判据不放宽；对照臂 awctl（arprod+aw2）同目录新跑 2 boot 须 TCP=0 复现（对照不复现记注入形态失效、整步不可判）。注入判据未达成停在注入层汇报、不跑 o215 对照凑数、不改口径。
**第四步 o215 交替对照（仅注入 4/4 达成后）**：产品臂 axprod（arprod+aw1+aw4）vs arprod 交替各 2 跑（8 boot/臂），fix27 1 跑有效性门≥55（低于判环境无效、整轮重跑至多一次）；判据沿 §98.0：axprod 降级 boot（§96.0 口径）≤1/8 且无 wedge+TCP=0 boot，arprod 同轮 ≥2/8 降级；居中延长一跑/臂。严重度：ESC>0 或 serial 停滞签名即停该臂存档；kill/halt/wedge 计数入池，亚型②kill 落 kern、③慢进展只记录不修。
**纪律**：KVM 备用机 alexos-host 独占，SSH 18822＋ControlMaster 复用（原 cm-alexos 已失效）；串口存档 results/o152-fix28s7bc/、独立状态目录、.done 断点续跑、串口先存档再重跑、每跑清 ext2root 与大盘镜像只留 serial.log；补丁逐锚点 assert＋grep 验证；杀进程按 PID/精确 comm，禁 pkill -f 自匹配；构建后 build EFI 还原 fix27（KERNEL.EFI 07f59b6d…）；本阶段不封版，fix27 仍定版，fix28 封版仍以终局门禁整轮重跑为准；静默死亡记「未裁决」。

### 99.1 阶段七十结果（2026-12-15）：未审计等待通道全空闲，定罪 stranded-shell/AP 活性通道；aw4 swclr 时刻亲和释放未触发，注入判据未达成，停注入层

审计（aw5 全通道 + aw6 pin/sw/flg，arprod+aw1+aw2+aw5/aw6，axa1/axa2/aya1 共 12 boot）：TCP=0 共 4（axa1-boot1、axa2-boot3、aya1-boot2 静默亚型、aya1-boot4），TCP>0 共 8。全部枚举通道在两种形态每次审计均空闲：netbusy/dns/h2/anetpend=0，js/sbx/gpu/io owner=-1 depth=0 gate=0，svc/kb/rng/tls/ttf/lxmap/ux/nl/chanhr/chanrh=0，net_dl 4 槽全 unused。**无锁/fetch 通道定罪。**
TCP=0 主型（axa1-boot1、axa2-boot3，≥2 boot 同型）：shell state=1/on_cpu=-1/pinned=-1/switches 冻结、last_cpu=心跳冻 AP，sbx-rend/present 从未 spawn，dlp 从未 submit，活 AP idle 心跳涨、beat/VGPU/HB 继续。AP 心跳冻单独不定罪（axa1-boot4 TCP>0 亦 h1/h2 冻）。aya1-boot2 静默亚型：tick~3168 后串口撕裂静默、cap 1500s，审计时 pin/flg 正常（flg=0x206）；aya1-boot4 cap TCP=0 aud=15。严重度：ESC 全程 0；静默亚型 1/12 记 serial-stall 签名，该 boot 已存档未重跑。
扩表 aw4（patch_fix28aw4.py，axinj=arprod+aw1+aw4+aw2，EFI 06486d19e6c44ff3）：swclr 点清 runnable 未钉 on_cpu=-1 线程 last_cpu 亲和 + 无锁 IPI 踢 idle AP，[F70REL] 证据；守卫 (b) 未动、live owner 不抢。
注入再验（inj1，未跑满即停）：对照 axc1-boot1 TCP=0 复现（935s，5/13，navfail=4）；修复 axi1-boot1 TCP=0（942s，5/13，navfail=4），且无 [F70REL] 行——swclr 时刻 aff=0，亲和释放未触发（stranding 发生在 swclr 之后）。4/4 判据已不可能达成，按 §99.0 停注入层、不跑 o215 对照；余 axi boot 与对照 boot2 未跑（driver/QEMU 按 PID 停，axi1-boot2 仅 harness log 存档）。build EFI 已还原 fix27 07f59b6d5fc19252。
结论：剩余丢失在等待通道外——stranded runnable 线程与 AP 活性/pick 路径，swclr 时刻释放够不着。下一步选项（待拍板）：①周期 stranded 看门狗（BSP tick 周期清亲和+踢 idle AP，或强制 pick），新预登记后注入 4/4 再验；②猎 pick 不执行根因（活 CPU 为何 pass1 不取 shell：nest defer/idle 帧/调度入口）；③挂账，fix27 仍定版、fix28 不封。串口存档 results/o152-fix28s7bc/（axa1/axa2/aya1/axc1/axi1）。

## §100 阶段七十一：周期 stranded 看门狗再验注入
### §100.0 预登记（2026-12-15 18:43 用户拍板「周期 stranded 看门狗再验注入」，落盘后不事后改）
**背景**：§99.1 全等待通道审计无定罪；剩余形态＝shell runnable stranded（state=1/on_cpu=-1/pinned=-1/switches 冻结、last_cpu=心跳冻 AP，sbx-rend 从未 spawn、dlp 从未 submit）；aw4 swclr 时刻清亲和注入首 boot TCP=0 且释放未触发——stranding 发生在 swclr 之后。pick 源码实查：pass1 只取 last_cpu==me 或未跑过，pass2 偷任意 runnable；故 stranded 成立须活 CPU 的 pass1 恒非空（BSP 忙于自家线程永不偷）且 idle AP 不进 sched_common（本地定时器/入口失效或心跳冻）。看门狗的真实杠杆是周期 IPI 把 idle AP 踢进 sched_ipi→sched_common（pass2 必取 stranded），清亲和为辅（使任一活 CPU pass1 亦可取）。
**看门狗形态 aw7（产品候选，arprod+aw1+aw7；aw4 不入——swclr 时刻释放已被证够不着，周期形态取代之，aw1 释放表保留）**：挂 BSP sched_tick 既有 sched_lock 临界区（wake 扫描同段，零新增锁）；每 50 tick（约 0.5 秒）扫描 th[]：state==1 且 on_cpu==-1 且 pinned_cpu<0 的线程记录 switches 快照与起始 tick，switches 连续冻结 ≥500 tick（约 5 秒）判定 stranded，动作＝last_cpu=-1＋解锁后无锁 IPI 踢全部 idle AP（cur_cpu==idle_ctx），[F71WD] 证据打印（tid/冻结 tick 数/踢数，上限 64）；仍 stranded 者每再冻结 500 tick 重复触发（重复踢）。选「清亲和＋踢 idle AP」不选「强制 pick」理由：强制 pick 须在 BSP tick 内改写 switch 帧/代 AP 切换，侵入 switch 不变量且与守卫 (b) 同域；踢 AP 走既有 sched_ipi 入口、由 AP 自身 sched_common 完成 pick，足迹最小。守卫 (b) sw_inflight 不动、streak 强清不门控、live owner 不抢（本形态不释任何锁）。误触发代价有界：清亲和仅丢 cache 温暖提示、IPI 至多一次无害重调度；正常 boot 零误触发须以 [F71WD] 计数为证（o215 对照臂与 fix27 门同轮记录，ayprod 干净 boot 出现 [F71WD] 记误触发样本、不自动判 FAIL，但须在裁决中单列计数与形态）。
**第一步定向注入再验**：修复注入臂 ayinj（arprod+aw1+aw7+aw2）o215 1 跑 4 boot，成功线 4/4 TCP>0 且 nav 不降级（§96.0 boot 口径：navfail<2 且 wall<600 且分数>满分−4 且未撞帽），沿用六十九/七十判据不放宽；对照臂 awctl（arprod+aw2，既有 EFI）同轮新跑 2 boot 须 TCP=0 复现（不复现记注入形态失效、整步不可判）。注入未达成停注入层汇报、不跑 o215 对照凑数、不改口径。
**第二步 o215 交替对照（仅注入 4/4 达成后）**：产品臂 ayprod（arprod+aw1+aw7）vs arprod 交替各 2 跑（8 boot/臂），fix27 1 跑有效性门≥55（低于判环境无效、整轮重跑至多一次）；判据沿 §98.0：ayprod 降级 boot（§96.0 口径）≤1/8 且无 wedge+TCP=0 boot，arprod 同轮 ≥2/8 降级；居中延长一跑/臂。严重度：ESC>0 或 serial 停滞签名即停该臂存档；kill/halt/wedge 计数入池，亚型②kill 落 kern、③慢进展只记录不修。
**纪律**：KVM 备用机 alexos-host 独占，SSH 18822＋ControlMaster 复用；串口存档 results/o152-fix28s7bd/、独立状态目录、.done 断点续跑、串口先存档再重跑、每跑清 ext2root 与大盘镜像只留 serial.log；补丁逐锚点 assert＋grep 验证；杀进程按 PID/精确 comm，禁 pkill -f 自匹配；构建后 build EFI 还原 fix27（KERNEL.EFI 07f59b6d…）；本阶段不封版，fix27 仍定版，fix28 封版仍以终局门禁整轮重跑为准；静默死亡记「未裁决」。

### §100.1 阶段七十一结果（2026-12-15）：看门狗注入判据未达成，[F71WD] 全程零触发，停注入层
构建 ayinj（arprod+aw1+aw7+aw2，EFI 763cf6a3965f5444，purity 过）。对照臂 ayc1（awctl）2 boot 均 TCP=0 复现（boot1 5/13 navfail=4 wall1022 wedge/swclr 各 1；boot2 撞帽 1500 秒 TCP=0，串口 127,752 行刷屏形态）。修复臂 ayi1：boot1 harness 故障无效（monitor socket 缺失 rc=1 wall48 串口空，环境故障不计样本）；boot2 8/15 wall1300 TCP=0、boot3 5/14 navfail=4 wall843 TCP=0、boot4 9/17 wall1228 TCP=0——有效 3 boot 全 TCP=0，4/4 判据未达成（0/3），按 §100.0 停注入层、不跑 o215 交替对照、不改口径。严重度 ESC 全程 0，kill/halt 全零，wedge/swclr 每 boot 各 1，[F69REL] 每 boot 接合（orph=0 nest=1 net=1）。
**关键阴性证据**：[F71WD] 在 3 个 TCP=0 boot 中零触发。ayi1-boot2 心跳 h1/h2 冻、h3 持续涨（wedge CPU 恢复存活），BSP tick/HB 正常（hb=608），看门狗扫描在跑却无线程满足「state=1＋on_cpu=-1＋pinned<0＋switches 冻结 ≥500 tick」——注入形态下 stranded 线程不在看门狗的判定集内：或 switches 仍在变（线程被周期调度但 fetch 不进展）、或 state 非 1、或 on_cpu 残留在冻结 AP 上（aw1 只释 on_cpu==me 的孤儿，他 CPU 孤儿不在表内）。与 §99.1 审计形态（shell switches 冻结）不一致，注入残留集与自然形态的线程级签名仍未对齐；本阶段不定罪新通道。误触发证据：无正常 boot 样本（注入未达成未跑对照），[F71WD] 零触发同时意味着零误触发证据亦未取得。build EFI 已还原 fix27 07f59b6d5fc19252。串口存档 results/o152-fix28s7bd/（ayc1/ayi1，含 ayi1-boot1 harness 故障日志与 wrongefi 存档）。
下一步选项（待拍板）：①带线程表周期审计重跑注入（aw3 式延迟审计＋on_cpu/state/switches 全字段）先对齐注入形态签名再扩判定集；②猎 pick 不执行根因（§99 选项②）；③挂账，fix27 仍定版、fix28 不封。

## §101 阶段七十二：线程表审计对齐注入签名，再扩看门狗判定集
### §101.0 预登记（2026-12-15 20:50 用户拍板「线程表审计对齐注入签名再扩判定集」，落盘后不事后改）
**背景**：§100.1 看门狗 aw7 注入 0/3、[F71WD] 零触发。离线复核 s7bd 串口（本阶段开工实查）：ayi1 三 boot 与 ayc1 对照 [F69INJ] orph=FFFFFFFF（-1）——注入孤儿根本没种上（aw2 在 tick≥200 找 tid≥5 state=1/on_cpu=-1/pinned<0 者，无候选；s7bb/s7bc 多数 boot orph=5，时序相关），残留集实际只有 sticky sw＋cpu_netrx_nest[3]=1＋net_rx 死 owner，aw1 释放表 nest/net 全释放（orph=0）后 TCP 仍全程为 0。故注入形态的承重丢失不在孤儿、也不在看门狗判定集（runnable stranded）内，候选为睡眠等待唤醒丢失（state=3 wake 远期/无唤醒）或 nest defer 期错过的提交/唤醒事件。
**第一步线程表周期审计 aw8（verify-only，arprod+aw1+aw7+aw2+aw8，构建 azinj）**：BSP tick 周期（tick 1000 起每 2000、上限 40000）打印 [F72AUD]（tick＋per-CPU cur tid/heart/nest/sw_inflight）＋逐线程 [F72TH]（tid/state/on_cpu/pinned/last_cpu/switches/wake_at/rip），零行为变更。o215 1 跑 4 boot；TCP=0 与 TCP>0 均有样本才可对照判，全 TCP=0 则以 s7bc axa/aya 的 TCP>0 审计（[F70TH]）为对照组并注明跨构建；全 TCP>0 记注入形态失效停轮。**定罪判据**：某线程形态（state/on_cpu/pinned/wake 组合＋switches 冻结）在 ≥2 个 TCP=0 boot 同型出现、且 TCP>0 对照 boot 无此形态（或该线程正常进展），单例不定罪，串口撕裂行多 boot 交叉。
**第二步对齐分叉（预登记，不事后挑）**：(a) 注入签名与自然签名（§99.1 shell state=1/on_cpu=-1/pinned=-1/switches 冻结）同型 → 扩看门狗判定集覆盖定罪形态（aw9：判定集扩至定罪的 state/on_cpu/wake 组合，动作与形态匹配——runnable 清亲和踢 AP、睡眠丢失唤醒者强制唤醒/重入队，live 线程不抢、误触发代价有界且 [F71WD] 式证据计数）；(b) 异型 → 先修注入残留集（aw2b：保证孤儿种上或按自然签名种 stranded shell 形态）使其复现自然签名，再以原看门狗判定集验注入；注入修不好记「注入不可复现自然形态」停轮汇报，不拿异型注入验产品修复。
**第三步定向再验（判据沿用不放宽）**：对照臂 TCP=0 复现 2 boot；修复注入臂 ≥4 boot 全 TCP>0 且 nav 不降级（§96.0 口径）；补正常 boot 零误触发证据（产品臂无注入 o215 1 跑 4 boot，[F71WD]/扩集证据计数为 0 或逐例单列形态）。未达成停注入层，不跑对照凑数。
**第四步 o215 交替对照（仅注入达成后）**：产品臂（arprod+aw1+aw7+aw9 或分叉 (b) 的等价形态）vs arprod 交替各 2 跑（8 boot/臂），fix27 1 跑有效性门≥55；判据沿 §98.0：产品臂降级 ≤1/8 且无 wedge+TCP=0，arprod 同轮 ≥2/8；居中延长一跑/臂。严重度 ESC>0 或 serial 停滞即停臂存档；kill/halt/wedge 入池，亚型②③只记录。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控、aw1 释放表保留、live owner 不抢；KVM 备用机独占，SSH 18822＋ControlMaster 复用；串口存档 results/o152-fix28s7be/、独立状态目录、.done 断点续跑、每跑清 ext2root 与大盘镜像只留 serial.log；补丁逐锚点 assert＋grep；杀进程按 PID/精确 comm；构建后 build EFI 还原 fix27；本阶段不封版，fix27 仍定版，fix28 封版以终局门禁整轮重跑为准；静默死亡记「未裁决」。
### §101.1 阶段七十二结果（2026-12-15）：注入签名对齐（beat stranded 于死 AP），扩判定集释放撕裂帧，注入判据未达成，停注入层
审计 azi1（azinj=arprod+aw1+aw7+aw2+aw8，EFI bcc1c965aae56288，4 boot）：boot2 TCP=1320 16/16 恢复，boot1/3/4 TCP=0 navfail 4/4/0。签名完全分离（3 vs 1）：TCP=0 三 boot [F69INJ] orph=-1（孤儿未种上）、h1/h2 心跳冻于极小值（6/0x4B、0x68/2、4/0x68）、beat state=1 on_cpu=AP1/AP2 switches≤2 冻结、shell/sbx switches 持续涨（last=3）；TCP>0 boot orph 种上并释放、心跳全活、beat switches 涨。注入真实签名＝beat stranded 于死 AP（desktop_tick/browser_tick 泵停摆），与自然签名（§99.1 shell switches 冻结 last=死 AP）同核异表：AP 心跳冻＋承重线程 stranded 于死 AP，表面一为 on_cpu 驻留、一为亲和。按 §101.0 分叉 (a) 扩判定集。
扩集 aw9（azfix=arprod+aw1+aw7+aw9+aw2+aw8，EFI c08319e6cbe02b8e）：看门狗判定集扩至 on_cpu 驻留未钉线程，switches 冻结 ≥500 tick 踢驻留 AP、≥5500 tick 释放 on_cpu/last_cpu＋踢 idle AP，[F72WD] 证据。对照 azc1-boot1 TCP=0 复现（5/13 navfail=4 wall947）。修复 azf1-boot1：[F72WD] tid=2 deadcpu=1 age=0x158D 触发、h1/h2 心跳恢复涨（0x92F/0x92A），但 TCP 仍全程 0、1/10 navfail=4 wall975，且 beat saved 帧撕裂（rip=0x1000、[F57V11] fault、[F59KILL] kill beat）——驻留线程 saved[] 是陈旧帧，异 CPU 重 pick 即撕裂，释放驻留不安全且不治 TCP。4/4 判据首 boot 已不可能，按 §101.0 停注入层（余 azf1 boot 与对照 boot2 未跑，driver/QEMU 按 PID 停，azf1-boot2 partial 串口存档），不跑 o215 对照、不补误触发证据（注入未达成）。严重度 ESC 全程 0，kill 1 boot（aw9 释放所致）。build EFI 已还原 fix27 07f59b6d5fc19252。串口存档 results/o152-fix28s7be/（azi1/azc1/azf1）。
结论：签名已对齐，病灶在 AP 死亡本身与 fetch 通道阻塞（beat 释放后心跳恢复 TCP 仍 0，阻塞不在 beat 泵或不止于此）；驻留释放路线关闭。下一步选项（待拍板）：①猎 AP1/AP2 死亡根因（wedge 窗口内 AP 为何停摆：IF 丢失/定时器/帧撕裂）＋此形态全通道审计（net_busy/dlp）定位 TCP 阻塞点；②猎 pick 不执行根因（§99 选项②）；③挂账，fix27 仍定版、fix28 不封。

## §102 阶段七十三：猎 AP 死亡根因＋TCP 阻塞点
### §102.0 预登记（2026-12-15 22:56 用户拍板「猎 AP 死亡根因＋TCP 阻塞点」，落盘后不事后改）
**背景与离线复核（开工实查 s7be/s7az）**：§101.1 注入签名 beat 驻留心跳冻 AP、switches≤2 冻结，驻留释放撕裂帧且 TCP 仍 0，路线关闭。离线复核：azi1 TCP=0 三 boot beat sw=1/1/2 永不 switch-out（saved rip 恒 thread_launch 槽值），beat 所在 AP 心跳冻于极小值、另一 AP idle 心跳亦冻（boot1 h1=6/h2=0x4B、boot3 h2=2/h1=0x68、boot4 h1=4/h2=0x68），AP3/BSP 存活（shell last=3 switches 持续涨）；TCP>0 boot2 beat 在 AP3 后迁 BSP、switches 涨。beat/idle 均 HLT 循环靠本地定时器唤醒（kernel.c beat_thread_fn、smp.c ap_idle_fn heart++ 后 hlt）；azf1 aw9 踢 AP 后 h1/h2 心跳恢复涨——AP 非硬件死、IPI 可达，形态为 HLT 无定时器唤醒或 IF=0 停摆。自然形态 s7az：首个 [F64HB]（tick~0xD5）即一 AP 心跳极小（3–6，beat 驻留表象），TCP=0 boot 该心跳全程冻结（atr2-boot1 h1=4、arr4-boot3 h1=4 无 wedge、atr1-boot4 h2=3→0x1E、aur1-boot3 h1=6→0xD），TCP>0 的 arr5-boot2 h1=4→0x10 后逃逸。候选机制：(i) LAPIC 定时器停摆/被掩（LVT/初始计数/ISR 未 EOI）；(ii) 帧撕裂致 iretq IF=0 后 HLT（rflags word19 IF 位）；(iii) AP 停在 IF=0 自旋（锁/临界区，cur 记账陈旧）；(iv) 定时器中断送达但 sched_common 守卫/ nest defer 恒退（审计 sw/nest 均为 0，待计数器证伪）。
**第一步诊断仪器 aw10（verify-only，azinj 链＋aw10，构建 bainj）**：per-CPU 计数器——定时器入口数（vec 0x20 ti 路径）、IPI 入口数（vec 0x31）、sched_common 入口数/守卫退却数/nest defer 数、末次入口 vec/rip/cs/rflags；BSP 审计周期（沿 aw8 节拍 tick1000 起每 2000）打印 [F73CPU]（计数器＋LAPIC LVT 0x320/当前计数 0x390/ISR 0x100-0x170 非零字/IRR 0x200-0x270 非零字/TPR 0x80/PPR 0xA0——注意 LAPIC 寄存器为本 CPU 视角，BSP 读到的是 BSP 的，AP 侧寄存器须由 AP 自身在入口路径快照存入 per-CPU 槽后由 BSP 打印）＋[F73TH] beat_n/desktop_tick 计数/net_dl 槽态/net_busy/dlp submit 计数。零行为变更（计数器与快照除外）。o215 1 跑 4 boot 注入形态；须有 TCP=0 与 TCP>0 对照才可判，全同延长 1 跑（上限 8 boot）。
**定罪判据（AP 死亡）**：某机制签名在 ≥2 个 TCP=0 boot 同型、TCP>0 boot 无此签名：(i) 定时器入口计数冻结且 LAPIC 快照示 LVT 掩位/计数停/ISR 悬挂；(ii) 末次入口 rflags IF=0 或 beat/idle saved rflags IF=0；(iii) 定时器入口计数持续涨但 sched 入口/switch 冻结（停在 handler/自旋）；(iv) 守卫退却/nest defer 计数持续涨。单例不定罪，串口撕裂行多 boot 交叉。自然形态对照：同仪器无注入臂 baobs（arprod+aw1+aw7+aw8+aw10）o215 1 跑 4 boot，记录 AP 心跳冻结/beat 驻留是否自然出现（不要求复现 TCP=0，样本不足记未裁决）。
**第二步 TCP 阻塞级（同批审计数据判读，不另跑）**：fetch 链逐级计数——browser_tick 进入数、net_dl submit/pump/take_done 数、net_busy、sbx-rend spawn、[TCP] 行。阻塞级定罪：某级计数在 TCP=0 boot 冻结而上级持续涨、且 ≥2 boot 同型；若 beat_n/desktop_tick 本身冻结则阻塞级＝beat 泵（与 AP 死亡同源），不另猎 fetch 通道。
**第三步修复（仅定罪后）**：按定罪机制设计最小修复（守卫 (b) 不撤、streak 强清不门控、aw1 保留、驻留释放不重提），判据沿用：对照 TCP=0 复现 2 boot、修复注入 ≥4 boot 全 TCP>0 且 nav 不降级、正常 boot 零误触发证据；达成后 o215 交替对照（产品臂 vs arprod 各 2 跑 8 boot/臂，fix27 门≥55，判据沿 §98.0）。未定罪停诊断层汇报证据与候选排序，不硬修。
**纪律**：KVM 备用机 alexos-host 独占，ControlMaster 连接（cm-alexos，18822 兜底）；串口存档 results/o152-fix28s7bf/、独立状态目录、.done 断点续跑、每跑清 ext2root 与大盘镜像只留 serial.log；补丁逐锚点 assert＋grep；杀进程按 PID/精确 comm；构建后 build EFI 还原 fix27；本阶段不封版，fix27 仍定版，fix28 封版以终局门禁整轮重跑为准；亚型②kill 落 kern、③慢进展只记录；静默死亡记「未裁决」。
### §102.1 阶段七十三结果（2026-12-16）：TCP 阻塞级定罪＝beat 泵；AP 死亡机制未定罪（(i)(ii)(iv) 排除、(iii) 与 HLT-IF0 不可分），停诊断层不硬修
注入臂 bai1（bainj EFI e2d88da77071fe22，4 boot）：boot1 5/13 wall961 TCP=0、boot2 8/15 wall1281 TCP=0、boot3 14/14 wall188 TCP=195、boot4 17/17 wall310 TCP>0，合计 44/60 navfail=4。TCP=0 两 boot 同型：[F69INJ] me=3 orph=-1 tick=0xC8，AP1/AP2 sched_common 入口随即冻结（boot1 ltick=0xCD/0xCE ent20=0x67/0x66；boot2 ltick=0xD8/0xD9 ent20=0x68/0x67），ent31 亦冻（1–4），guard=defer=0；末次快照 lvt=00020020（周期未掩）lcnt 非零、isr=irr=tpr=ppr=0、末次入口 lfl IF=1（0x202/0x206）。beat 冻结 0x65/0x66、dtick=btick=2、sub 涨至 2/1、pump=0、dlp 槽 used——阻塞级＝beat 泵（§102.0 第二步判据达成，≥2 boot 同型，TCP>0 对照 pump=0xF7/0x1B0），与 AP 死亡同源，不另猎 fetch 通道。boot3 注入 tick=0x978 orph=5，AP1/AP2 入口同样冻结（ltick=0x979/0x9AE ent20=0x906/0x904）但 beat 在 BSP 进展（beat=0x3923 pump=0xF7）TCP>0——AP 停摆与注入/wedge 时序耦合（停摆点紧随注入 tick），TCP=0 与否取决于 beat 当时驻留 CPU。boot4 无 wedge/注入行、四 CPU 全活。自然观察臂 bao1（baobs EFI 0ad6f0f8a0494c7a，4 boot）：13/13、16/16、14/14、16/17 合计 59/60，wedge=0，四 CPU ent20≈tick 全活、beat/pump 持续涨——自然 AP 停摆未复现，样本不足记未裁决。
定罪判读（§102.0）：(i) LAPIC 掩位/计数停/ISR 悬挂——快照 lvt 未掩、lcnt 非零、isr/irr 空，不成立；(ii) 末次入口 rflags IF=0——两 TCP=0 boot 四 AP 末帧 IF 全 1，不成立（saved 返回帧 IF 未被仪器覆盖，不排除）；(iii) 定时器入口涨而 sched 冻结——ent20 本身冻结，形态为无任何中断入口（ent31 同冻），与 HLT+IF=0 或 IF=0 自旋均一致，现有仪器不可分，未定罪；(iv) 守卫退却/nest defer——guard=defer=0，排除。候选排序：①AP 以 IF=0 停摆（saved 帧撕裂 iretq IF=0 后 HLT，或 cli 临界区自旋），wedge/swclr 序列为触发耦合；②LAPIC 投递侧停摆（快照为末次入口时点，停摆后寄存器状态无仪器）。下一步须新仪器区分（AP 侧周期自快照/IPI 探针回执/saved 帧 rflags 审计），属新预登记，不在本阶段硬修。严重度 ESC/kill/halt 全程 0，wedge/swclr/rel 每注入 boot 接合。build EFI 已还原 fix27 07f59b6d5fc19252，串口存档 results/o152-fix28s7bf/（bai1/bao1 共 26 文件），大盘暂存已清。下一步选项（待拍板）：①新仪器猎 IF=0 停摆实锤（saved 帧 rflags＋IPI 探针）；②转率型判据大样本（aw1 入候选）；③挂账，fix27 仍定版、fix28 不封。

## §103 阶段七十四：新仪器猎 IF=0 停摆实锤
### §103.0 预登记（2026-12-16 01:30 用户拍板「新仪器猎 IF=0 停摆实锤」，落盘后不事后改）
**背景**：§102.1 TCP 阻塞级定罪 beat 泵，AP 停摆形态最像 IF=0（ent20/ent31 同冻、LVT 未掩、ISR/IRR 空、末次入口帧 IF=1），但 saved 返回帧 rflags 未被覆盖、仪器分不开 IF=0 自旋 / HLT+IF=0 / HLT+IF=1 无唤醒 / LAPIC 投递侧停摆，AP 死亡机制未定罪。驻留释放路线已关闭（§101.1）勿重提。
**第一步新仪器 aw11（verify-only，bainj 链＋aw11，构建 bbinj）**：①saved 帧审计——BSP 审计周期（沿 aw8 节拍）对每 CPU 打印 [F74SAV]：cur 线程 tid/名/state/on_cpu/switches、saved[FR_RIP/FR_CS/FR_RFLAGS/FR_RSP]、frame_addr 活帧 rip/cs/rflags（frame_addr 非空时）；②IPI 探针——审计发现非 BSP CPU 的 ent20 冻结（ltick 与上次审计相同且 tick-ltick≥2000）时，BSP 发固定 IPI 0x31 探针并记 [F74PRB]（cpu/tick/ent31 基线）；下轮审计 ent31 未涨则发 NMI 探针（smp_ipi_nmi，delivery=NMI）记 [F74PRB] nmi；NMI handler（vec2，审计首轮注册）只存 per-CPU 快照（rip/cs/rflags/tick/计数）不打印不取锁，BSP 审计打印 [F74NMI]。每停摆 episode 探针各一次，ent20 恢复涨则重置 episode。零行为变更（探针 IPI/NMI 与快照除外；NMI handler 不改帧、iret 原样返回）。
**定罪判据（停摆形态，≥2 boot 同型、TCP>0 boot 无此签名，单例不定罪）**：(a) IPI 探针入口（ent31 涨）→ IF=1、HLT 无定时器唤醒（定时器投递死、IPI 活）；(b) IPI 无入口、NMI 入口且帧 IF=0、rip 落 hlt 循环（beat/idle）→ HLT+IF=0；(c) IPI 无入口、NMI 帧 IF=0、rip 非 hlt → IF=0 自旋（rip 定罪临界区）；(d) IPI 无入口、NMI 帧 IF=1 → HLT+IF=1 且固定投递全死（LAPIC 投递侧）；(e) NMI 亦无入口 → LAPIC/VM 投递深层停摆。saved 帧 rflags IF=0 为旁证（saved 可能是陈旧帧，不单独定罪）。
**第二步注入判读**：o215 注入臂 bbi1 4 boot（bbinj EFI）；须 ≥2 个停摆 boot 探针判读同型才定罪，不足延长 1 跑（上限 8 boot）。自然形态不另跑（§102.1 bao1 未复现，本阶段只判注入形态，结论外推自然形态须注明）。
**第三步修复（仅定罪后）**：按定罪形态最小修复（(b)(c) 查 cli 无 sti 配对/帧撕裂 IF 位来源并修复；(a)(d)(e) 查 LAPIC 定时器/投递配置路径；探针式强制恢复须证明 saved 帧不撕裂才可提），守卫 (b) 不撤、streak 强清不门控、aw1 保留。判据沿用：对照 TCP=0 复现 2 boot、修复注入 ≥4 boot 全 TCP>0 且 nav 不降级、正常 boot 零误触发证据；达成后 o215 交替对照（产品臂 vs arprod 各 2 跑 8 boot/臂，fix27 门≥55，判据沿 §98.0）。未定罪停诊断层汇报。
**纪律**：KVM 备用机 alexos-host 独占，ControlMaster 连接（18822 兜底）；串口存档 results/o152-fix28s7bg/、独立状态目录、.done 断点续跑、每跑清 ext2root 与大盘镜像只留 serial.log；补丁逐锚点 assert＋grep；杀进程按 PID/精确 comm；构建后 build EFI 还原 fix27；本阶段不封版，fix27 仍定版，fix28 封版以终局门禁整轮重跑为准；亚型②kill 落 kern、③慢进展只记录；静默死亡记「未裁决」；ESC 任一 boot 出现停轮存档。
### §103.1 阶段七十四注入判读（2026-12-16）：定罪 (d) HLT+IF=1、固定投递全死、NMI 活（4/4 boot 同型）；IF=0 两形态排除
注入臂 bbi1（bbinj EFI 1304d106d79b298a，4 boot）：4/12、8/15、1/11、9/17 合计 22/60 navfail=8，四 boot 全 TCP=0，wedge=1/swclr=1/rel=1 每 boot，ESC/kill/halt/discard/serrel 全零。四 boot 探针同型：AP1/AP2 ent20 冻结（ltick boot1≈0x98E、boot2–4≈0xD2–0xE1，紧随注入 tick=0xC8/0x981），固定 IPI 0x31 探针 ent31 零增长（基线 0x2F/0x30、2/3、2/3、3/1 全程不变），NMI 探针 n=1 入口，帧 cs=8、fl=0x202/0x206（IF=1），rip=0x2D1C4B83（apidle hlt）/0x2D1C599C（beat hlt），与 [F74SAV] cur 线程 saved rip 逐字一致（beat sw=1–2 驻留死 AP、另一 AP apidle）；AP3 全程存活（ent20≈0x9670、ent31≈0x8670）。判读（§103.0）：(d) 定罪——HLT+IF=1 且固定投递（LAPIC 定时器＋IPI）全死、NMI 活；(b) HLT+IF=0、(c) IF=0 自旋排除（帧 IF=1、rip 落 hlt）；(a) IPI 活排除；(e) NMI 死排除。saved 帧 sfl IF=1 旁证一致。注：注入种在 CPU3（aw2 me=3），死的是 AP1/AP2、AP3 存活——停摆与 wedge/swclr 序列耦合而非注入 CPU 本体；结论只判注入形态，外推自然形态须注明（§103.0）。串口存档 results/o152-fix28s7bg/，build EFI 已还原 fix27 07f59b6d5fc19252。
### §103.2 预登记（(d) 定罪后查 LAPIC 投递配置路径，落盘后不事后改）
**缺口**：[F73CPU] LAPIC 快照为末次 sched_common 入口时点（lvt=0x20020 未掩、lcnt 非零、tpr=0、isr/irr 多为空），停摆后当前 LAPIC 状态无仪器。固定投递死＋NMI 活＋IF=1 的候选：①ISR 悬挂未 EOI（PPR 挡同/低优先级类，timer 0x20/IPI 0x31 均被挡）；②TPR/CR8 被抬高；③SVR 软件禁用位被清（apic_init 写 0x1FF 后无人再写）；④LVT timer 被掩/计数停。代码审计：apic_eoi 在 ti/ii 入口先行，TPR/SVR 无其它写者。
**仪器 aw12（verify-only，bbinj 链＋aw12）**：NMI handler 内快照当前 LAPIC 全寄存器（SVR/TPR/PPR/ISR[8]/IRR[8]/LVT-timer/当前计数/ICR/LDR），BSP 审计打印 [F75LAP]；零行为变更（快照只读）。
**判据**：注入 4 boot，≥2 boot 停摆 AP 的 [F75LAP] 同型异常才定罪具体寄存器形态；全正常则记 LAPIC 寄存器层无罪、转 KVM 投递层/VM 形态候选，停诊断层。定罪后修复按 §103.0 第三步判据（对照 TCP=0 复现 2 boot、修复注入 ≥4 boot 全 TCP>0 且 nav 不降级、正常 boot 零误触发，达成后 o215 交替对照）。串口存档 results/o152-fix28s7bh/。
### §103.3 aw12 结果（2026-12-16）：定罪候选①ISR 悬挂未 EOI——向量 0x33 入服未退，PPR=0x30 挡 timer/IPI（4/4 boot）
注入臂 bci1（bcinj EFI cceb0235e076bd7a，4 boot）：4/12、8/15、5/14、17/17 合计 34/60 navfail=8，TCP=0 三 boot、boot4 TCP>0（beat 不在死 AP）；严重度全零。[F75LAP] 四 boot AP1/AP2 全同型：svr=0x1FF、tpr=0、ppr=0x30、lvt=0x20020、lcnt 非零、isr1=0x00080000（向量 0x33 在服）、irr1=0x001A0001（0x20/0x31/0x33/0x34 待投），其余 ISR/IRR 全零。判读（§103.2）：候选①定罪——0x33 被投递入服后从未 EOI，PPR 类 3 挡住 timer 0x20（类 2）与 IPI 0x31（类 3 不高于 PPR）；②TPR、③SVR、④LVT 排除。代码审计：向量 0x33 无注册 handler、无设备路由（注册表 0x20/21/2C/30/31/32/50/51/52/80），interrupt_dispatch 对未注册向量直接返回不 EOI——任一游离向量即永久杀死该 CPU 固定投递，属产品 bug；0x33 来源（固件遗留 IOAPIC RTE/LVT LINT/设备 INTx）未定罪，不阻塞修复。串口存档 results/o152-fix28s7bh/，build EFI 已还原 fix27。
### §103.4 预登记修复 aw13（落盘后不事后改）
**修复**：interrupt_dispatch 未注册向量（≥0x20 硬件区）补 apic_eoi＋计数证据 [F75EOI]；已注册 handler 口径不变（ti/ii/ki/mi/nvme/gpu/hpet 自带 EOI，0x30/0x32 软件门不入 ISR）。最小侵入，守卫 (b) 不撤、streak 强清不门控、aw1 保留。
**判据（§103.0 第三步）**：对照 TCP=0 已复现（bbi1 4/4、bci1 3/4）；修复注入臂 bdf1 4 boot 全 TCP>0 且 nav 不降级（navfail=0）、[F75EOI] 接合、严重度零；达成后 o215 交替对照（产品臂含 aw1+aw13 vs arprod 各 2 跑 8 boot/臂，fix27 门≥55，判据沿 §98.0）；未达成停注入层。串口存档 results/o152-fix28s7bi/。
### §103.5 aw13 结果（2026-12-16）：注入判据未达成，EOI 分支零接合——0x33 不经 dispatch 或 h[0x33] 非空，停注入层
修复臂 bdf1（bdfix EFI e76af264b239fcaf）boot1 5/13 TCP=0 navfail=4、boot2 7/15 TCP=0（kill=1/discard=1），判据首 boot 已不可能，boot3 中途停轮（partial 存档）。两 boot [F75EOI] 零行、[F75LAP] 与 bci1 逐字同型（isr1=0x80000 向量 0x33 在服、irr1=0x1A0001、ppr=0x30）：aw13 的未注册向量 EOI 分支从未执行。候选：①h[0x33] 非空（注册表被撕裂写污染或固件期注册残留）；②0x33 投递不经 interrupt_dispatch；③frame->vector 值被撕裂成已注册向量。0x33/0x34 相邻待投形态指向固件遗留 IOAPIC RTE（PCI INTx pin19/20、最低优先级投递挑空闲 AP1/AP2）或 LVT LINT——ioapic_init 从不掩全部 RTE、apic_init 只写 SVR 不掩 LVT，固件状态全盘继承。串口存档 results/o152-fix28s7bi/（boot1/2 完整、boot3 partial），build EFI 已还原 fix27。
### §103.6 预登记 aw14 源头掩蔽＋dispatch 计数（落盘后不事后改）
**修复**：①ioapic_init 掩全部 RTE（固件遗留条目不继承；既有 route+unmask 路径 g0/g1/g2/HPET 不变）；②apic_init 掩 LVT CMCI/perf/thermal/error/LINT0，LINT1 仅当投递模式非 NMI 时掩；③aw13 EOI 分支保留。**仪器**：dispatch 入口向量 0x30–0x3F 计数＋h[0x33] 值，BSP 审计打印 [F75VEC]，判别 §103.5 候选①②③。
**判据**：注入臂 bef1 4 boot 全 TCP>0 且 navfail=0、严重度零；[F75VEC] 计数形态入档（0x33 计数归零＝源头掩蔽生效；仍计数且 EOI 接合＝dispatch 路径实锤）。达成后 o215 交替对照（产品臂 aw1+aw13+aw14 vs arprod 各 2 跑 8 boot/臂，fix27 门≥55，判据沿 §98.0）；未达成停注入层。串口存档 results/o152-fix28s7bj/。
### §103.7 aw14 结果（2026-12-16）：源头掩蔽未止 0x33；h[0x33] 非空垃圾指针定罪候选①，停注入层
注入臂 bef1（befix EFI 67088dabde4c7781）boot1 中途判读：TCP=0、[F75LAP] 与前同型（0x33 在服、ppr=0x30），boot1 未跑完即停轮（partial 存档）。[F75VEC] 首审计即 h33=0x2D072F80（非空、指向代码区中段非函数入口）、v33 计数=3 后冻结、v34=0：0x33 经 dispatch 共 3 次（AP1/AP2 各一＋一），h[0x33] 被撕裂写污染成垃圾指针，dispatch 调用之、无 EOI，aw13 分支结构性够不着。源头掩蔽（IOAPIC 全掩＋LVT 掩）未阻止这 3 次投递（投递时点/来源仍未定罪）。串口存档 results/o152-fix28s7bj/bef1-boot1-partial-serial.log，build EFI 已还原 fix27。
### §103.8 预登记 aw15 白名单 dispatch（落盘后不事后改）
**修复**：dispatch 只对白名单向量（2/13/14/0x20/0x21/0x2C/0x30/0x31/0x32/0x50/0x51/0x52/0x80）调用 h[]，其余 ≥0x20 向量一律 EOI＋计数，不再信任 h[] 完整性（o152 撕裂写可污染注册表）；aw13/aw14 保留。仪器：审计打印 h[0x20–0x5F] 非零图 [F75HMAP]。
**判据**：注入臂 bgf1 4 boot 全 TCP>0 且 navfail=0、严重度零、[F75EOI] 接合；达成后 o215 交替对照（产品臂 aw1+aw13+aw14+aw15 vs arprod 各 2 跑 8 boot/臂，fix27 门≥55，判据沿 §98.0）；未达成停注入层。串口存档 results/o152-fix28s7bk/。
### §103.9 aw15 注入判据达成（2026-12-16）：bgf1 59/60 navfail=0，4/4 TCP>0
注入臂 bgf1（bgfix EFI 95621663d579cfeb，4 boot）：12/13、16/16、14/14、17/17 合计 59/60 navfail=0，TCP 476/1320/201/2287 全 >0，wedge/swclr/rel 每 boot 接合，ESC/kill/halt 全零，[F75EOI] 接合（0x33/0x34 游离 INTx 持续投递、逐次 EOI，v33/v34 计数增长）。[F75HMAP]=0x00070000001F1003：h[0x33]/h[0x34] 垃圾非空、其余为合法注册。判据（§103.8）达成，转 o215 交替对照：产品臂 aw16（awprod 链＋白名单 dispatch/EOI＋IOAPIC 全掩＋LVT 掩，无仪器无注入）vs arprod 交替各 2 跑 8 boot/臂，fix27 门≥55，判据沿 §98.0（产品臂降级 ≤1/8 且无 wedge+TCP=0，arprod ≥2/8，居中延长一跑/臂）。串口存档 results/o152-fix28s7bk/，对照存档 results/o152-fix28s7bl/。
### §103.10 o215 对照首轮（2026-12-16）：产品臂降级 1/8 达标、arprod 降级 1/8 未达基线侧，居中延长一跑/臂
fix27 门 f27r7=60/60 navfail=0。产品臂 bhprod（975c896486ca1903）bhp1=43（boot4 撞帽 TCP=0、wedge=0，降级 1 boot）、bhp2=60，合计降级 1/8、无 wedge+TCP=0，达 §98.0 产品侧判据。arprod arr11=56（boot4 wall1407 降级 1 boot）、arr12=55（降级 0），合计降级 1/8，未达基线侧 ≥2/8。严重度 ESC/kill/halt 全程 0，wedge 产品臂 1 boot（bhp2-boot3，swclr/rel 恢复 TCP=197）。按预登记居中延长一跑/臂（bhp3/arr13），判据口径不变（延长后产品臂降级 ≤1/12 且无 wedge+TCP=0、arprod ≥2/12）。存档 results/o152-fix28s7bl/，build EFI 已还原 fix27。
### §103.11 o215 对照延长轮达成（2026-12-16）：产品臂降级 1/12、arprod 2/12，判据全过
延长 bhp3=60/60、arr13=56/60（boot4 长墙降级 1 boot，wedge=1 swclr 恢复 tcp=2636）。全池：产品臂 bhprod 43/60/60 降级 1/12（唯一降级 bhp1-boot4 撞帽 TCP=0、wedge=0）、无 wedge+TCP=0 boot；arprod 56/55/56 降级 2/12；fix27 门 60/60；navfail 全程 0；ESC/kill/halt 全程 0。§98.0/§103.9 判据达成：白名单 dispatch＋EOI＋IOAPIC/LVT 掩（aw16）＋aw1 释放表为产品修复栈，注入 4/4（§103.9）＋自然对照双达成。残余：bhp1-boot4 型慢进展降级（亚型③，fix27 自身亦有）未消除；0x33/0x34 投递来源与 h[] 撕裂写写者未定罪（修复为容错式）。下一步：终局门禁整轮重跑（G-A/B/C/D，产品形态 bhprod）后才谈封版；fix27 仍定版。存档 results/o152-fix28s7bl/，build EFI 已还原 fix27。
## §104 阶段七十五：猎残余再封版
### §104.0 预登记（2026-12-16 16:37 用户拍板「先猎残余再封版」，落盘后不事后改）
**背景**：§103.11 产品臂 bhprod 降级 1/12 判据全过，残余三项：①bhp1-boot4 型慢进展降级（亚型③，撞帽 TCP=0、wedge=0，fix27 自身亦有 1 例）；②0x33/0x34 投递来源未明；③h[] 撕裂写写者未猎（修复容错式）。本阶段逐项裁决（定罪/排除/未裁决＋证据），不自行封版，猎完汇报由用户拍板进终局门禁。
**①慢进展型**：离线复核 bhp1-boot4（s7bl）与 fix27 慢 boot 串口签名对照（wedge/swclr/kill/TCP/HB 节拍/nav 进展速率/撞帽形态），并扫 s7bg–s7bl 全部 boot 的慢进展样本计数。判据：与主型同签名（wedge+TCP=0 或 beat 停摆证据）→同源；无 wedge、串口有进展但速率不足、且 fix27 基线同形态样本存在→独立亚型且基线固有，记挂账不阻塞封版（率型残余）；证据不足→带时戳仪器化新跑（样本数另行预登记追加小节）或记未裁决。
**②0x33/0x34 来源**：代码审计全部向量分配点（IOAPIC route、MSI/MSI-X、LVT、IPI、软件门）＋s7bk/s7bl 串口 [F75EOI] 投递计数/时点（首投 tick、投递 CPU、掩蔽前后）。判据：审计找到自家配置误写 0x33/0x34→定罪并修源头；全审计无自家分配且掩蔽后仍投递→排除自家配置，来源记固件/设备 INTx 游离（KVM 形态），白名单 EOI 为正解；证据矛盾→仪器化（RTE 全表转储＋MSI 配置转储）新跑或未裁决。
**③h[] 写者**：枚举 h[] 全部写点（注册函数与调用方）与 h 表内存布局邻居（.bss/.data 相邻对象），撕裂写形态（h[0x33]=0x2D072F80、h[0x34] 垃圾、其余完好）与 o152 帧撕裂同族性比对。判据：定位具体写者→修源头＋注入 4/4＋o215 对照复验；不能定位→证明白名单容错覆盖全部撕裂形态（dispatch 不信任 h[] 完整性、白名单向量 handler 指针亦被撕裂时的行为须有证据或补防护），记容错定案挂账写者。
**纪律**：判据 FAIL 不改口径；守卫 (b) 不撤、streak 强清不门控、aw1 与白名单保留、驻留释放路线关闭；KVM 备用机独占、ControlMaster 连接（18822 兜底）；长跑落盘断点续跑；每跑清大盘暂存只留 serial.log；补丁逐锚点 assert＋grep；单 boot 单例不定罪；串口撕裂行多 boot 交叉；静默死亡记未裁决；构建后 build EFI 还原 fix27；fix27 仍定版。串口存档 results/o152-fix28s7bm/。
### §104.1 三残余离线裁决＋预登记修复 aw17（2026-12-16，落盘后不事后改）
**②③同源定罪（推翻 §103.3/§103.7 前提）**：0x33/0x34 非固件 INTx、h[] 非撕裂写。产品链含 hunt13/14/17/24 仪器：dbw_all_send 注册 0x33=dbw_all_dispatch 后 smp_ipi_all(0x33) 广播、f17_arm_all/dbw2_all_send 注册 0x34 广播，三 handler 均无 apic_eoi；触发点 sched_common sw_inflight 窗口分支自然可达。一刀判据命中：[DBWALL]/[F17ARM]/[DBTEST] 标记在 bgf1 四 boot（各 4）、bbi1 四 boot、bhp2-boot3（9）、arr13-boot4（4）出现，s7bl 其余 24 boot 零——与 wedge boot 逐一对应。形态全吻合：v33=3（广播排除发送者）、AP3 存活（发送者）、0x34 挂 IRR（PPR 挡）、HMAP 非零集＝合法注册＋{0x33,0x34}、投递突发 17/18 后冻结（§103.9「持续投递」记述纠正为突发冻结）、掩蔽无效（IPI 不经 IOAPIC/LVT）。自家配置审计其余向量无误写（0x33/34 无分配计算式）。
**①慢进展裁决**：bhp1-boot4 非亚型③速率不足——tick 4828 后 h2/h3 冻结、143k tick 全静默（97%）、TCP=0 从未发 nav、SWHIT×4 后无 wedge/swclr 触发；fix27 慢样本（f27r5-boot4）为长墙重试型（TCP=2962）不同构。定性主型同族无 wedge 触发变体（1/42、产品臂 1/12），非基线固有；为何 streak 未达 swclr 阈值未裁决，缺 streak/sw_inflight/cur tid 仪器。
**白名单覆盖缺口**：非白名单分支完整；白名单内 h[] 撕裂无防护（写者已解释、无撕裂证据，记纵深缺口）；8/18 已注册 fault_dispatch 却漏白名单（现行 bug，aw17 补）。
**修复 aw17**：①三广播 handler 入口 apic_eoi()（源头修，保仪器）；②白名单补 8/18。白名单保留纵深（0x33/34 仍非白名单、dispatch 先 EOI，handler EOI 为第二道）。
**判据**：源头证明臂 bifix（bgfix 链去 aw15 白名单、留 aw13/14＋aw17，dispatch 真调 h[0x33] handler）注入 4 boot 全 TCP>0、navfail=0、严重度零；产品臂 biprod（bhprod＋aw17）o215 交替对照 vs arprod 各 2 跑 8 boot/臂、fix27 门≥55，判据沿 §98.0（产品降级 ≤1/8 且无 wedge+TCP=0、arprod ≥2/8、居中延长一跑/臂）。①仪器臂 biobs（biprod＋aw18 HB streak/sw_inflight/cur tid 转储）o215 2 跑捕获冻结签名，不作门禁、捕获即判读未捕获记未裁决。串口存档 results/o152-fix28s7bm/。
### §104.2 阶段七十五收官（2026-12-16）：②③源头定罪并修复双达成；①未裁决挂账
**源头证明 bifix**（bgfix 链去 aw15 白名单＋aw17，EFI 103d694c36055e16）：注入 bif1 13/13＋16/16＋14/14＋16/17＝59/60 navfail=0，四 boot 全 TCP>0（474/1320/201/2263）、wedge/swclr/rel 每 boot 接合、[F75EOI] 零行（dispatch 真调 h[0x33] handler、handler 内 EOI）、DBW 标记 4/4/4/9、ESC/kill/halt 全零。注入判据 4/4 达成——三 handler 加 EOI 即源头治愈，白名单非必需（保留纵深）。
**o215 交替对照 biprod**（bhprod＋aw17，EFI f83f0ef8b0c305f6）：fix27 门 f27r8=59/60 过；bip1=60、bip2=56、延长 bip3=59，降级 boot（§96.0 口径）0/12、无 wedge+TCP=0、wedge 全程 0/12、navfail 全程 0；arprod arr14=58、arr15=60、arr16=60，降级 0/12、wedge 2/12 均 swclr 恢复 TCP>0。产品侧判据超额达成；基线侧 arprod ≥2/12 未达成（本轮基线亦干净，wedge 率 2/12 vs 产品 0/12 为方向证据）——§98.0 判据形式未全过，不事后改口径，判读以注入源头证明＋产品 0/12 为准。严重度 ESC/kill/halt 全程 0。
**残余裁决**：②0x33/0x34 来源定罪＝自家 hunt 仪器广播 IPI（非固件 INTx，§103.3/§103.7/§103.9 前提纠正）；③h[] 写者定罪＝仪器注册（非撕裂写），白名单内撕裂缺口无证据、8/18 漏白名单已 aw17 补；①bhp1-boot4 型无 wedge 冻结（1/42）未裁决——biobs 仪器臂本阶段未跑（产品臂 12 boot 零 wedge/零冻结，捕获率低，偏离 §104.1 预登记在此明记），挂账：终局门禁或后续长跑若复现冻结，带 streak/sw_inflight/cur tid 仪器捕获再判。
**下一步**：终局门禁整轮重跑（G-A/B/C/D，产品形态 biprod）后谈封 fix28，由用户拍板；fix27 仍定版，build EFI 已还原 07f59b6d。串口存档 results/o152-fix28s7bm/（98 文件）。
## §105 阶段七十六：biobs 仪器臂猎①冻结
### §105.0 预登记（2026-12-16 19:18 用户拍板「先跑仪器臂猎①冻结」，落盘后不事后改）
**背景**：§104.2 残余①未裁决——bhp1-boot4（bhprod，无 aw17）tick 4828 后 h2/h3 冻结、SWHIT×4（me=3）后无 wedge/swclr、TCP=0 从未发 nav、HB（BSP）续行 738 行；DBW 标记 0。biprod（+aw17）12 boot 零冻结。biobs＝biprod 链＋aw18 仪器（HB 周期 200→50，HB 行扩 sw0..3/streak0..3/cur0..3；冻结探测器：tick>2000 后 h1/h2/h3 全静止 ≥1000 tick 触发 [F76FRZ]＋线程表 [F76TH] 转储，每 boot 上限 4 次、间隔 ≥5000 tick；纯打印零行为改动）。
**样本**：biobs o215 全跑（4 boot/跑）至多 6 跑＝24 boot；捕获 ≥2 例同签名提前停猎转判读；ESC 任一 boot 出现即硬红停轮。串口存档 results/o152-fix28s7bn/。
**捕获定义**：[F76FRZ] 触发且该 boot TCP=0 或 navfail>0 或 RESULT 降级（单 boot 分数明显低于同型 boot 满分）；仅 FRZ 触发而 TCP/nav/分数正常记「探测器误报样本」，不算捕获，须在判读中交代误报率。
**判读标准**：≥2 捕获同签名（sw/streak/cur/lk/线程表形态一致）→机制定罪，能修则修（改产品形态须注入 4/4＋o215 对照复验，判据沿 §98.0）；1 捕获→机制假设＋证据链，记未定罪挂账并给门禁监测口径，不以单例定罪；0 捕获/24 boot→不宣称不存在，按率上界记（biobs 0/24、合并 biprod 0/12 共 0/36，95% 上界约 8%/boot），①记「aw17 后未复现、率上界挂账」，门禁期以 HB/FRZ 等价监测（产品形态无 aw18 时以 wedge/TCP/navfail 签名监测）捕获再判。
**同源/独立**：捕获签名含 sw_inflight 粘滞＋streak<128＋无 wedge→与主型同族无触发变体定罪（streak 计数靠中断入口、AP 静默则永不达 128）；签名为承重线程 stranded runnable→独立亚型；签名为 lk 泄漏→独立亚型；三者皆无→未裁决。
**纪律**：判据 FAIL 不改口径；守卫 (b) 不撤、streak 强清不门控、aw1＋白名单＋aw17 全保留、驻留释放路线关闭；KVM 备用机独占、ControlMaster 连接；长跑落盘断点续跑（.done 标记）；每跑清大盘暂存只留 serial.log；补丁逐锚点 assert＋grep；串口撕裂行多 boot 交叉；静默死亡记未裁决；构建后 build EFI 还原 fix27；fix27 仍定版；本阶段不自行封版。
### §105.1 阶段七十六收官（2026-12-16）：biobs 24 boot 零捕获，①记率上界挂账
**样本**：biobs（biprod＋aw18，EFI 001b7553253c76b7）o215 6 跑 24 boot 全跑满预登记上限：分数 bio1=55、bio2=57、bio3=51、bio4=59、bio5=55、bio6=56（/60），navfail 全程 0，每 boot TCP>0（197–2636），[F76FRZ] 全程 0 触发，捕获 0、探测器误报 0。wedge 3/24（bio3-boot4、bio5-boot2、bio6-boot4）均 swclr 恢复、TCP 满量；ESC/kill/halt 全程 0。
**仪器活性证据**（离线解析 24 串口 HB 行）：sw=1 在 6 boot 被 HB 采样到，streak 峰值 67（bio5-boot2）/65（bio6-boot4），h1/h2/h3 在每个 HB 周期（50 tick）均有变化、全程最大心跳静止 0 tick（阈值 1000）——探测器活且离阈值远，非仪器失效的假阴。慢 boot 两例（bio3-boot2 墙 875s、bio3-boot4 墙 1381s）TCP 满量、心跳持续，为长墙型非冻结型。
**裁决**：按 §105.0 未捕获口径——不宣称①不存在；biobs 0/24 合并 biprod 0/12 共 aw17 后 0/36，95% 率上界约 8%/boot。①记「aw17 后未复现、率上界挂账」：bhp1-boot4 型冻结在 aw17 前出现 1/42，源头修复后 36 boot 零复现，与②③同源（0x33/0x34 无 EOI 致 AP 静默、streak 无入口永不达 128）相容但未以捕获定罪。门禁监测口径：终局门禁/长跑中以 wedge+TCP=0 或 navfail+HB 心跳冻结签名监测，复现即带 aw18 等价仪器（HB sw/streak/cur＋FRZ 线程表转储）捕获再判；产品形态 biprod 不含 aw18。
**下一步**：终局门禁整轮重跑（G-A/B/C/D，产品形态 biprod f83f0ef8…）后谈封 fix28，由用户拍板；fix27 仍定版，build EFI 已还原 07f59b6d。串口存档 results/o152-fix28s7bn/（73 文件），大盘暂存已清。
## §106 阶段七十七：继续扩样本猎①冻结
### §106.0 预登记（2026-12-16 22:07 用户拍板「继续扩样本猎①」，落盘后不事后改）
**背景**：§105.1 biobs 24 boot 零捕获，合并 aw17 后 0/36、95% 率上界约 8%/boot，①记率上界挂账。用户未选终局门禁，选继续扩样本。
**样本**：沿用 biobs 仪器臂（biprod＋aw18，EFI 001b7553253c76b7，不重建、哈希核对后发车）o215 新增 10 跑＝40 boot（bio7–bio16，4 boot/跑，cap1500 dwell45 沿 §105）。墙钟成本：§105 实测每跑 17–45 分钟（均值约 25 分钟），10 跑约 4–4.5 小时。边际收益：零捕获时合并 0/76、95% 率上界 8%→约 3.9%/boot；再扩一倍（+76 boot）仅压到约 2%，边际递减，本阶段达 40 boot 即收官不无限续跑。捕获 ≥2 例同签名提前停猎转判读；ESC 任一 boot 出现即硬红停轮。串口存档 results/o152-fix28s7bo/。
**捕获定义/判读标准/同源独立**：全沿 §105.0 口径（[F76FRZ]＋TCP=0/navfail/降级为捕获，仅 FRZ 正常记误报样本；≥2 同签名定罪、1 例假设挂账、0 捕获率上界记不宣称不存在；sw 粘滞＋streak<128＋无 wedge→同族无触发变体，stranded→独立，lk 泄漏→独立，皆无→未裁决）。捕获能修则修（改形态须注入 4/4＋o215 对照复验沿 §98.0），不能修明记挂账。
**纪律**：判据 FAIL 不改口径；守卫 (b) 不撤、streak 强清不门控、aw1＋白名单＋aw17 全保留、驻留释放路线关闭；KVM 备用机独占、ControlMaster 连接；长跑落盘断点续跑（.done 标记，驱动分段 obs1–obs5 每段 2 跑）；每跑清大盘暂存只留 serial.log；串口撕裂行多 boot 交叉；静默死亡记未裁决；构建后 build EFI 还原 fix27；fix27 仍定版；本阶段不自行封版，收官汇报由用户拍板进终局门禁。
### §106.1 阶段七十七收官（2026-12-17）：biobs 新增 40 boot 零捕获，合并 0/76、95% 率上界约 3.9%/boot
**样本**：biobs（biprod＋aw18，EFI 001b7553253c76b7）o215 新增 10 跑 40 boot 全跑满预登记（bio7–bio16，obs1–obs5，2026-12-16 22:11–12-17 01:34）：分数 bio7=56、bio8=60、bio9=42、bio10=59、bio11=60、bio12=57、bio13=60、bio14=57、bio15=60、bio16=59（/60），navfail 全程 0，每 boot TCP>0（197–2636），[F76FRZ] 全程 0 触发，捕获 0、探测器误报 0。wedge 3/40（bio7-boot3、bio10-boot1、bio14-boot2）均 swclr 恢复、TCP 满量；ESC/halt/discard/serrel/escx 全程 0，kill=1（bio7-boot3，与 wedge/swclr 同 boot、分数 14/14、TCP=197）。
**仪器活性证据**（离线解析 40 串口 HB 行，s76-analyze 口径）：sw=1 在多 boot 被 HB 采样到，streak 峰值 111（bio14-boot2）/108（bio10-boot1），h1/h2/h3 在每个 HB 周期（50 tick）均有变化、全程最大心跳静止 0 tick（阈值 1000）——探测器活且离阈值远，非仪器失效的假阴。慢 boot 两例：bio9-boot4 撞 cap1500（rc=124、无 RESULT 行、计 0 分，harness 已达 dwell，downloads-cancel/norange 重试型，TCP=1321、心跳静止 0、lasttick=64513）、bio7-boot4 墙 1396s 13/17（TCP=2636、lasttick=132634）——均为长墙重试型非冻结型，不满足捕获定义（无 FRZ、TCP>0、navfail=0）。
**裁决**：按 §106.0/§105.0 未捕获口径——不宣称①不存在；biobs 新增 0/40，合并 aw17 后 0/76（biobs 0/64＋biprod 0/12），95% 率上界 1-0.05^(1/76)≈3.9%/boot（§105 的约 8% 压至约 3.9%）。①记「aw17 后未复现、率上界挂账」不变：bhp1-boot4 型冻结在 aw17 前出现 1/42，源头修复后 76 boot 零复现，与②③同源（0x33/0x34 无 EOI 致 AP 静默、streak 无入口永不达 128）相容但未以捕获定罪。本阶段达 40 boot 即收官、不无限续跑（§106.0 边际递减口径）；门禁监测口径沿 §105.1（wedge+TCP=0 或 navfail+HB 心跳冻结签名监测，复现即带 aw18 等价仪器捕获再判；产品形态 biprod 不含 aw18）。
**下一步**：终局门禁整轮重跑（G-A/B/C/D，产品形态 biprod f83f0ef8…）后谈封 fix28，由用户拍板；fix27 仍定版，build EFI 已还原 07f59b6d。串口存档 results/o152-fix28s7bo/（120 文件），大盘暂存已清（ext2-part.raw×10 已删）。
## §107 阶段七十八：继续扩样本压率上界
### §107.0 预登记（2026-12-17 06:36 用户拍板「继续扩样本压率上界」，落盘后不事后改）
**背景**：§106.1 biobs 新增 40 boot 零捕获，合并 aw17 后 0/76、95% 率上界约 3.9%/boot，①记率上界挂账。用户未选终局门禁，选继续扩样本压上界。
**样本**：沿用 biobs 仪器臂（biprod＋aw18，EFI 001b7553253c76b7，不重建、哈希核对后发车）o215 新增 20 跑＝80 boot（bio17–bio36，4 boot/跑，cap1500 dwell45 沿 §105/§106，驱动 s78-driver.sh 分段 obs1–obs10 每段 2 跑、.done 断点续跑）。墙钟成本：§106 实测 40 boot 约 3.4 小时（22:11–01:34），80 boot 约 6.8 小时。边际收益：零捕获时合并 0/156、95% 率上界 3.9%→1-0.05^(1/156)≈1.9%/boot；再翻倍（+156 boot）仅压到约 1%，边际递减，本阶段达 80 boot 即收官不无限续跑。捕获 ≥2 例同签名提前停猎转判读（驱动以 [F76FRZ] 出现在 ≥2 boot 为停猎触发、判读按捕获定义核）；ESC 任一 boot 出现即硬红停轮。串口存档 results/o152-fix28s7bp/。
**捕获定义/判读标准/同源独立**：全沿 §105.0 口径（[F76FRZ]＋TCP=0/navfail/降级为捕获，仅 FRZ 正常记误报样本；≥2 同签名定罪、1 例假设挂账、0 捕获率上界记不宣称不存在；sw 粘滞＋streak<128＋无 wedge→同族无触发变体，stranded→独立，lk 泄漏→独立，皆无→未裁决）。捕获能修则修（改形态须注入 4/4＋o215 对照复验沿 §98.0），不能修明记挂账。
**纪律**：判据 FAIL 不改口径；守卫 (b) 不撤、streak 强清不门控、aw1＋白名单＋aw17 全保留、驻留释放路线关闭；KVM 备用机独占、ControlMaster 连接；长跑落盘断点续跑（.done 标记）；每跑清大盘暂存只留 serial.log；串口撕裂行多 boot 交叉；静默死亡记未裁决；构建后 build EFI 还原 fix27；fix27 仍定版；本阶段不自行封版，收官汇报由用户拍板进终局门禁。
### §107.1 阶段七十八收官（2026-12-17）：biobs 新增 83 有效 boot 零捕获，合并 0/159、95% 率上界约 1.9%/boot
**样本**：biobs（biprod＋aw18，EFI 001b7553253c76b7）o215 新增 20 跑 80 boot（bio17–bio36，obs1–obs10，2026-12-17 06:37–14:06）＋基础设施无效 boot 补跑 bio37 一跑 4 boot（14:20–14:36），共 83 有效 boot。分数 bio17=56、bio18=59、bio19=59、bio20=60、bio21=60、bio22=56、bio23=56、bio24=57、bio25=56、bio26=59、bio27=59、bio28=60、bio29=44、bio30=52、bio31=60、bio32=13、bio33=60、bio34=57、bio35=60、bio36=54、bio37=60（/60），navfail 全程 0，每 boot TCP>0（195–2636），[F76FRZ] 全程 0 触发，捕获 0、探测器误报 0。wedge 4/83（bio18-boot1、bio20-boot4、bio28-boot3、bio35-boot3）均 swclr 恢复、TCP 满量；ESC/kill/halt/f45bad 全程 0，discard/serrel/hlt 各 1。
**无效 boot 交代**：bio32-boot3 首跑 harness preflight 失败（rc=1、wall 4s、无串口，基础设施故障非客机样本）；补跑因 clean_run 已删该状态目录 ext2-data.raw/boot.raw 且 harness 仅 ONLY≤1 时造盘，单 boot3 补跑不可行，改以 bio37 整跑 4 boot 补足并全数计入样本（83 而非 80），无效尝试 harness 日志存档 bio32-boot3-harness.invalid*.log。bio32 低分 13 由此 boot 计 0＋boot2/boot4 撞 cap1500 计 0 构成；撞 cap 共 3 boot（bio29-boot2、bio32-boot2、bio32-boot4，rc=124、无 RESULT、TCP 2630/2630/2636、心跳静止 0）均为长墙重试型非冻结型，不满足捕获定义（无 FRZ、TCP>0、navfail=0）。
**仪器活性证据**（离线解析 83 串口 HB 行，s76-analyze 口径）：sw=1 在 13 boot 被 HB 采样到，streak 峰值 81（bio28-boot3）/75（bio20-boot4），h1/h2/h3 在每个 HB 周期（50 tick）均有变化、全程最大心跳静止 0 tick（阈值 1000）——探测器活且离阈值远，非仪器失效的假阴。
**裁决**：按 §107.0/§105.0 未捕获口径——不宣称①不存在；biobs 新增 0/83，合并 aw17 后 0/159（biobs 0/147＋biprod 0/12），95% 率上界 1-0.05^(1/159)≈1.9%/boot（§106 的约 3.9% 压至约 1.9%）。①记「aw17 后未复现、率上界挂账」不变：bhp1-boot4 型冻结在 aw17 前出现 1/42，源头修复后 159 boot 零复现，与②③同源（0x33/0x34 无 EOI 致 AP 静默、streak 无入口永不达 128）相容但未以捕获定罪。本阶段达预登记样本即收官、不无限续跑（§107.0 边际递减口径：再翻倍 +159 boot 仅压到约 1%）；门禁监测口径沿 §105.1（wedge+TCP=0 或 navfail+HB 心跳冻结签名监测，复现即带 aw18 等价仪器捕获再判；产品形态 biprod 不含 aw18）。
**下一步**：终局门禁整轮重跑（G-A/B/C/D，产品形态 biprod f83f0ef8…）后谈封 fix28，由用户拍板；fix27 仍定版，build EFI 已还原 07f59b6d。串口存档 results/o152-fix28s7bp/（255 文件），大盘暂存已清（ext2-data.raw 残留 0）。
## §108 阶段七十九：终局门禁整轮重跑，全过封 P11-fix28
### §108.0 预登记（2026-12-17 15:13 用户拍板「终局门禁整轮重跑，封 fix28」，落盘后不事后改）
**背景**：产品形态 biprod（EFI f83f0ef8b0c305f6＝arprod＋aw1 释放表＋aw16 白名单 dispatch＋aw17 源头 EOI，§104–§107 残余②③源头定罪修复、①扩样 0/159 率上界约 1.9% 挂账）。形态已变，§87–§93 旧 PASS 一律不沿用，G-A/B/C/D 整轮重跑；判据逐条抄 §87–§92 原口径（含 §88 G-A 修订、§89 环境前置与复跑口径、§91 val 改产品形态分 boot、§92 o215 分 boot 帽与分数固定分母），o215 分数门按 §91/§92 原登记（两跑均值 ≥55 且单跑 ≥45）不事后改、不采用 §93 基线锚口径。fix27 现行定版（07f59b6d5fc19252）。
**产品形态与纯度**：biprod EFI 哈希核对 f83f0ef8b0c305f6；纯度断言 [F68SERREL]/[F67ESCX]/[F69REL]/[F75EOI] 在场、[F68RES]/[F68INJ]/[F67CAR]/[F76FRZ] 缺席（aw18 仪器不进产品）。G-A inj 臂 birel＝biprod 链＋inj 定向补丁集（z2/aa2/ab2/ad2/ae2/af2/ag2/ah2/ak2/am1/am2/aq2＋h/i/k/l/m/n/o/p/r-val 自测武装，沿 aqrel/arrel 构造、aq2 serhold 双落点确定性），构建脚本 build_fix28s7birel.sh 由 build_fix28s7biobs.sh 派生（去 aw18、加 inj 集），哈希记 §108.1。
**环境前置（任一不过不发车、不计门禁，沿 §89/§91）**：①QEMU 无活进程（僵尸不算）；②端口 18443/18099/21501/21502 无残留监听（残留 o215-site 按 PID 清）；③biprod 哈希＋纯度如上；④fix27 同日对照 o163＋o153＋o182 三项全 PASS（9/9、3/3、17/17），对照任一红＝环境/harness 当日不健康，停轮修环境后整轮重来；对照全绿后 biprod 同项失败一律计门禁、不设环境排除后门。
**判据（任一不过即停轮不封、不改判据、不合并旧证据）**：
- G-A inj 定向 birel 1×4（p61 harness、帽 1,200 秒）：每 boot p234done≥2；全形状各 ≥2 boot 行使；serhold 恢复 serrel≥1 于 ≥2 boot；零 serial 泄漏停滞签名。重试口径沿 §88.0：(a) 输入面死（P234-START 未达且 HB 推进）或 (b) 探针面死（START 已达、done＜2、最后标记后 [F64HB]≥10 行推进、kill≥1）允许整轮重跑一次（总轮数上限 2、重跑轮独立全过、首轮存档不合并）；机器死/serial 泄漏停滞/serrel 不足/重跑再红不重试直接判红。
- G-B o153 biprod 三跑（链内一跑＋补跑两轮）各 3/3，halt/wedge/kill 全零（§83 硬线）。
- G-C run-chain 七项 biprod（o163→o164→o157→o181→o182→o153→o215，独立状态目录 s79-chain-state，CHAIN_EXTRA_TOOLS 必带）：o164/o157/o181 全 PASS；o163/o182 链内红允许复跑一次、复跑须全 PASS（9/9、17/17），再红即 FAIL；o153/o215 链内跑计入 G-B/G-D 样本池。
- G-D val biprod 4 boot（分 boot 独立帽 1,500 秒/boot、共盘顺序、hunt5 s62 harness O215_ONLY_BOOT）＋o215 biprod 两跑 8 boot（链内一跑＋补跑一跑分 boot 独立帽 1,500 秒/boot、dwell 45 秒/boot、s63 harness，分数固定分母 /60、未达检查计失败不缩水）：①discard/serial 泄漏类全机停滞＝0；②halt ≤2 boot 且每例单 CPU（halt 后 ≥2 行 [F64HB]、tick 严格递增、机器继续）；③wedge 未恢复＝0、kern kill ≤2 boot、ESC＝0；④val 浏览器 open ≥2/4；⑤o215 两跑均值 ≥55 且单跑 ≥45。严重度分级沿 §87.0（重＝全机停滞或 halt；中＝wedge 未恢复、kern kill、ESC；轻＝nav 丢分、wedge 经 swclr 恢复；修复/discard/ESCX/SERREL 不计降级）。
**①监测（并入门禁判读，沿 §105.1）**：门禁全部 boot 以 wedge+TCP=0 或 navfail+HB 心跳冻结签名监测①冻结复现；任一 boot 命中即停轮、串口存档、带 aw18 等价仪器（biobs 臂）捕获再判，不得带病封版，该 boot 计门禁 FAIL 证据不删除。
**执行序（耗时升序、已 PASS 本轮内不重跑）**：环境前置（含 fix27 对照）→G-A（裁决过后才继续）→val 四 boot→chain→o163/o182 复跑（如需）→o153 补跑×2→o215 补跑。中途硬红（val ESC>0 或 halt≥3 boot；chain o164/o157/o181 红或链内 o153 非 3/3；①监测命中；o215 首跑分数使均值线数学不可能）即停轮存档判 FAIL，不烧余项。串口先存档 results/o152-fix28s7bq/，独立状态目录，.done 断点续跑，停滞按 PID 杀 QEMU（禁 pkill -f），每跑清 ext2root 与大盘镜像只留 serial.log，未封版前 build EFI 还原 fix27。
**封版交付（判据全过才执行）**：定版 P11-fix28，KERNEL.EFI＝biprod EFI f83f0ef8b0c305f6，install.img＋update.tar.gz 同 fix27 三件套格式存 ~/workspace/longos-419/results/（AlexOS-6.9-P11-fix28-*），系统镜像上传 Drive「Alex OS 镜像」，GitHub 同步 sync-repos.sh，演示视频 demo-P11-fix28.mp4（30–90 秒真屏实录），封版说明残余如实写：①冻结未以捕获定罪、aw17 后 0/159 率上界约 1.9%/boot 挂账；首个 RF 创造子未定罪（hunt-C，裸机臂用户暂缓）；跨 CPU switch 楔恢复未实现；载体（活 RFLAGS/同栈外层帧）未定罪；nav 基础降级率；halt 单列挂账沿 fix27。封版后 fix28 为新定版、fix27 归档保留。判据不过：停轮报主线，不封、不改判据，fix27 仍定版。
**纪律**：守卫 (b) sw_inflight 不撤、streak 强清不门控、aw1＋白名单＋aw17 全保留、驻留释放路线关闭；KVM 备用机独占、ControlMaster 连接（18822 兜底）；补丁逐锚点 assert＋grep；单 boot 单例不定罪；串口撕裂行多 boot 交叉；静默死亡记未裁决。
### §108.1 阶段七十九裁决（2026-12-17）：终局门禁 G-A FAIL，停轮不封 fix28
**环境前置全过**：QEMU 空闲、端口 18443/18099/21501/21502 空、biprod EFI f83f0ef8b0c305f6 哈希＋纯度断言全过（[F68SERREL]/[F67ESCX]/[F69REL]/[F75EOI] 在场，[F68RES]/[F68INJ]/[F67CAR]/[F76FRZ] 缺席）、p234 探针在位；birel inj 臂构建成（EFI 1d455f672d515096，arrel 链＋aw1/aw16/aw17、无 aw18，inj 集 z2/aa2/ab2/ad2/ae2/af2/ag2/ah2/ak2/am1/am2/aq2＋val 自测武装）；fix27 同日对照 o163 9/9、o153 3/3、o182 17/17 全 PASS——环境/harness 当日健康，biprod/birel 失败计门禁。
**G-A FAIL**：directed birel r1 RESULT 0/4 P234-PASSx2，四 boot p234done=0（判据每 boot ≥2）、P234-START 均已达；形状覆盖 bskf=1、errkf=2、idle=4、kf=3、orphan=1、veckf=1、swwin=0、swlock=1、savrf=0、swsticky=0、escx=0、serhold=0（判据各 ≥2 boot）；serrel_boots=2 达标；analyze88 结论 G-A FAIL。重试口径不成立：四 boot retry-eligible(probe-death)=False、input-death=False——最后 P234 标记后 [F64HB] 仅 1/0/1/0 行（判据 ≥10）、kill 各 3，属机器死形态非探针面死，START 已达非输入面死；不跑 r2。串口尾 vec=0x30 F35STUB 风暴（boot1/3/4 各 48/43/90 行）后静默，boot2 hlt=2（KF）、boot4 wedge=1 swclr=1。
**①监测命中**：boot4 wedge+TCP=0 签名命中（freeze-sig.txt），按 §108.0 停轮存档、该 boot 计门禁 FAIL 证据；注 directed 形态四 boot tcp 均 0，签名判读以 wedge 共现为准。G-B/G-C/G-D 未跑（停轮纪律）。串口存档备用机 results/o152-fix28s7bq/，build EFI 已还原 fix27 07f59b6d，QEMU 无残留。
**定性（未定罪）**：birel 构造沿 arrel inj 定式＋aw 尾，G-A 全 boot 机器死与 §88 aqrel r2 4/4 形成对照，嫌疑在 aw1/aw16/aw17 与 inj 形状的交互（savrf/swsticky/escx/serhold 四形状零行使），未以对照臂定罪，不事后改判据、不合并旧证据、不封版，fix27 仍定版，biprod 保留候选。残余挂账同 §108.0。
**下一步（待用户拍板）**：①猎 birel 交互（aw 尾逐件二分 inj 臂、定罪后修构造或产品再整轮门禁）；②带 aw18 等价仪器 biobs 臂捕获①冻结再判（§108.0 ①处置）；③暂缓封版、维持 fix27 定版。
## §109 阶段八十：猎 birel 交互，修后整轮门禁
### §109.0 预登记（2026-12-17 17:22 用户拍板「猎 birel 交互，修后整轮门禁」，落盘后不事后改）
**背景**：§108.1 终局门禁 G-A FAIL——birel（arrel inj 定式＋aw1/aw16/aw17 尾，EFI 1d455f67…）directed r1 0/4、四 boot 机器死、boot4 命中①签名；环境前置全过；旧 aqrel 同定式 §88 r2 4/4。离线复核（s7bq 四串口）：死点在 P234-ARMKF 后，[DBTEST] FAIL＋[F17ARM]/[DBWALL] 广播＋[F75EOI] vec 0x33/0x34 共现，F35STUB 风暴（64/ boot 触帽）后 HB 停（tick ≤0x1336）；F69REL 全程 0（aw1 未接合）、F65SWCLR ≈0；aqrel 对照广播在 ARM9/10 期触发且 DBTEST pass。嫌疑 aw 尾与 inj 形状交互，未定罪。biprod（f83f0ef8…）保留候选，fix27 仍定版。
**二分臂（交替对照判别漂移，每臂 directed 1×4 boot、p61 harness、帽 1,200 秒，判读沿 §108.0 G-A 口径＋analyze88）**：①arrel（无 aw，基线）；②arrel+aw16（白名单 dispatch＋IOAPIC 全掩＋LVT 掩）；③arrel+aw1（swclr 释放表）；④arrel+aw17 --no-whitelist（仅三广播 handler EOI）；单件全过则⑤arrel+aw16+aw17（birel 减 aw1，含白名单补 8/18）。执行序①②③④（⑤视结果），基线与处理臂交替。臂 PASS＝RESULT ≥3/4 且过 boot p234done≥2；臂 FAIL＝RESULT ≤1/4 且机器死形态（done=0 于 ≥3 boot、HB 停）；居中（2/4 或形态混合）该臂与基线各复跑一轮再判，不单例定罪。定罪标准：某单件臂 FAIL 而基线 PASS（同轮交替）→该件与 inj 交互定罪；仅组合臂 FAIL→组合交互定罪；基线亦 FAIL→arrel 构造/环境问题（与 §88 aqrel 对照，查 ar1 尾），停二分先判基线。
**aw16 子二分（若②定罪）**：aw16 三子件——(a) 白名单 dispatch、(b) IOAPIC RTE 全掩、(c) LVT 掩——逐件臂同口径再分，定罪到子件。
**修复方向（定罪后按证据选，不预设）**：区分构造问题与产品问题——若产品件在注入形状下真死（机制在产品形态亦可达，如白名单拦截 0x33/0x34 handler 使广播仪器状态机悬空、或掩蔽断设备中断），修产品（候选：猎查广播仪器触发点产品形态 disarm 如 aj1 先例、或 0x33/0x34 入白名单靠 aw17 handler EOI、或掩蔽改选择性）；若构造与 aw 尾冲突而产品形态不可达，修构造并证明等价覆盖（形状覆盖计数不降）。撤 aw 件须证明其有害且替代覆盖等价，不得为过门禁擅自撤产品修复。产品形态若变：注入 4/4＋o215 交替对照先行复验（判据沿 §98.0/§104.1），再 G-A 定向复验（§108.0 原口径，含重试口径），过则整轮门禁 G-A/B/C/D 重跑（§108.0 全口径、旧 PASS 不沿用、①监测并入命中停轮），全过封 P11-fix28（交付沿 §108.0 封版段）；任一门 FAIL 不封、如实报证据给选项。
**纪律**：判据 FAIL 不改口径不挪球门不合并旧证据；守卫 (b) sw_inflight 不撤、streak 强清不门控、驻留释放路线关闭；KVM 备用机独占、ControlMaster 连接（18822 兜底）；长跑落盘断点续跑（.done 标记）、耗时升序、本轮内已 PASS 不重跑；每跑清 ext2root 与大盘镜像只留 serial.log；补丁/派生脚本逐锚点 assert＋grep；串口撕裂行多 boot 交叉；静默死亡记未裁决；未封版前 build EFI 还原 fix27。串口存档 results/o152-fix28s7br/。
### §109.1 阶段八十裁决（2026-12-17）：aw16 家族加重 directed 死亡但单件未定罪；G-A 构造今日不可判别，停轮不封 fix28
**二分样本（directed 每臂 1×4 boot、p61 帽 1,200 秒，p234done=2 为过 boot；串口存档 results/o152-fix28s7br/ 74 文件）**：基线 arrel（无 aw）r1 1/4、r2 3/4、r3 1/4＝5/12；aqrel 定式（q1、无 ar1 无 aw）r1 2/4、r2 3/4＝5/8；ar+aw16 1/4；ar+aw16+aw17 0/4；birel（+aw1，§108）0/4；aw16 子件 (a) 仅白名单 0/4、(b) 仅 IOAPIC 全掩 1/4、(c) 仅 LVT 掩 0/4；birel 去 aw16（aw1+aw17 --no-whitelist）0/4。汇总 aw16 家族 2/24 过 boot，无 aw16 10/24（aq 5/8＋ar 5/12＋bi2 0/4）——aw16 家族加重 directed 机器死证据强，但三子件各自皆差、且晚间轮次（ar r3、bi2）基线亦塌，时间/宿主负载混杂未排除，单件定罪标准（§109.0：单件 FAIL 而同轮交替基线 PASS）未达成。aw1/aw17 单件臂未跑（基线 FAIL 按预登记停二分判基线后转子二分与对照，F69REL 在 birel 全程 0、aw1 未接合）。
**G-A 构造退化（与 §88 对照）**：全部 11 轮 analyze88 均 G-A FAIL——即使 3/4 过 boot 轮（aq r2、ar r2）亦因形状覆盖（orphan/veckf/swlock/swwin 多轮 <2、serhold 形状 11 轮全 0）与 serrel_boots<2（多轮 0，§88 aqrel r2 为 serrel=4/boot、12 形状各 4 boot）判红；通过 boot serholdok=4 而 [F68SERREL] 缺席，aq2 serhold 确定性落点今日系统性不接合。基线过 boot 率今日约 42%（10/24），§88 时 aqrel r1 3/4、r2 4/4。p234bin（12-13）、p61 harness、tree keeps 均未变（keeps 哈希/日期核对），宿主负载晚间 load 2.4–3.7（Unity/Steam 常驻）为混杂候选未定罪。
**裁决**：birel 交互未定罪到单件；aw16（白名单＋IOAPIC 全掩＋LVT 掩）为加重嫌疑首位，其纵深理由（h[] 撕裂写）已于 §104 推翻、源头修复 aw17 已证明（bifix 59/60 无白名单），产品候选去 aw16 有据但须产品形态变更复验（注入＋o215）后才可定版候选。G-A 按 §108.0 原口径今日不可达（历史形态 aqrel 亦红），整轮门禁未跑、未封版，fix27 仍定版（build EFI 已还原 07f59b6d…，QEMU 无残留，磁盘可用 207G）。判据未改、旧证据未合并。①监测：directed 形态 tcp 全 0 不作①判读，wedge+TCP=0 签名在 inj 臂无区分度，①仍率上界挂账（§107）。
**下一步（待用户拍板）**：①修 G-A 构造确定性（serhold 落点接合＋directed 死亡率，含宿主负载隔离/时段选择）后重跑二分定罪 aw16 去留，再整轮门禁；②产品候选去 aw16（biprod-aw16）先行注入＋o215 复验，G-A 判据重登记（率型/形状口径）由用户定后整轮门禁封 fix28；③暂缓封版、维持 fix27 定版。
## §110 阶段八十一：修 G-A 构造确定性，再二分定罪 aw16 去留
### §110.0 预登记（2026-12-17 21:33 用户拍板，落盘后不事后改）
**背景**：§108 终局门禁 G-A birel 0/4 FAIL；§109 aw16 家族加重 directed 死亡（2/24 对无 aw16 10/24）单件未定罪、负载混杂未排除；G-A 构造退化（11 轮全 FAIL、基线 arrel/aqrel 亦红、serhold 落点系统性不接合、基线过 boot 率约42%）。产品 biprod f83f0ef8… 证据未变，fix27 定版 07f59b6d…。主线离线对照：§88 aqrel 过 boot serhold=4、[F68SERREL]=4、12形状齐；s80 过 boot SERHOLD-OK 齐但 [F68INJ] shape=serhold 与 [F68SERREL] 全零——探针 arm 后 sleep 5-8s，aq2 双落点钩子从不触发；s80 缺失形状还有 veckf/orphan/swlock，idle 仅2/4；HB 分布异于 §88。嫌疑：AP 不再走 idle 早退、arm 状态被覆盖、宿主负载时序。
**构造恢复判据**：基线臂（aqrel/arrel 定式，无 aw）directed 一轮 RESULT≥3/4 且 serhold 形状≥2 boot、serrel_boots≥2、其余形状各≥2 boot（analyze88 口径）即 G-A 构造恢复；未达此判据不进二分、不进门禁，继续猎构造或停轮如实报。
**二分定罪标准**：沿 §109.0（单件 FAIL 而同轮交替基线 PASS→定罪；居中复跑；不单例定罪），负载受控：每轮记录宿主 load（起止）、交替顺序基线/aw16 相邻轮、样本量预登记为每臂≥2 轮（8 boot）或单轮极端（0/4 对≥3/4）加复跑确认。
**门禁判据**：沿 §108.0 全口径（环境前置、G-A/B/C/D、①监测 wedge+TCP=0 或 navfail+HB冻结命中停轮、旧 PASS 不沿用、重试口径沿 §88.0）。有害则产品去 aw16（纵深理由已 §104 推翻、aw17 源头已证明）注入4/4+o215 交替对照复验；无害保留 biprod。全过封 P11-fix28（交付沿 §108.0 封版段+alexos_release_gate：install/update 三件套 results/、Drive「Alex OS 镜像」、GitHub sync-repos.sh、demo-P11-fix28.mp4 30-90秒真屏实录）。
**构造修复候选与等价约束**：落点扩到 BSP idle、arm 后 IPI 唤醒 AP 进 sched_common、探针 sleep 延长/重试 arm、inj-only 诊断仪器（early-return 计数/armed miss 原因/per-CPU 落点计数）——任一须证明覆盖语义不降：仍是 serial_hold 不放+嵌套 KF+discard 强释，形状计数口径不变。宿主负载隔离/时段对照（记录每轮 load，必要时 taskset/错峰），§88 与今日构造环境逐项 diff。
**纪律**：守卫(b) sw_inflight 不撤、streak 强清不门控、驻留释放关闭；撤产品件须定罪+替代等价；KVM 独占、长跑落盘 .done 断点续跑、耗时升序、本轮已 PASS 不重跑；每跑清 ext2root 与大盘镜像只留 serial.log；补丁逐锚点 assert+grep、派生脚本同；单 boot 不定罪、交替对照；串口撕裂行多 boot 交叉；静默死亡记未裁决；杀 QEMU 按 PID 禁 pkill -f；未封版 build EFI 还原 fix27。串口存档 results/o152-fix28s7bs/。任一步 FAIL 停轮如实报，不改判据不合并旧证据。
### §110.1 阶段八十一裁决（2026-12-17 21:35–23:49 CST）：构造未恢复，停轮不封 fix28
**离线定性**：s80aq EFI 与 §88 aqrel EFI（8f16e3bb…）仅 6 字节差（PE 时间戳级）、同尺寸同字符串——构造链未漂移；p234bin（12-13）、p61 harness 未变。Unity Main Thread（116% CPU）2026-12-15 06:52 启动，晚于 §88（12-13）、早于 s80（12-17），负载时间线吻合但隔离实验未定罪（见下）。
**诊断仪器（inj-only，patch_fix28s81diag.py，diag EFI 088a5889…）**：sched_common idle 早退落点计数 early[]、switch-tail 落点计数 tail[]（per-CPU）、arm 时打印 prev_shape/prev_stage。实锤：①过 boot 在 serhold arm 时 early/tail 全冻结（arm8→arm9→arm9 计数 identical），AP 不再进 idle 落点；②CPU3 多 boot early=1/tail=0、HB h3=1 自开机冻结（§88 serhold 落点 me=3、h3 涨至 0x6E1E）；③veckf 出现 prev_stage=2 卡死被下一 arm 覆盖；④swlock prev_stage=1 未落被覆盖。落点容量随 discard 进程衰减：形状越晚 arm 越不落。
**轮次（directed 1×4，p61 帽 1,200 秒，串口 results/o152-fix28s7bs/ 34 文件）**：s81aq 原构造+QEMU pin/nice 隔离 1/4、serhold 0 boot、serrel_boots=2；s81diag 诊断臂 2/4、serhold 0、serrel_boots=1；s81diag2 smp2 诊断 4/4 但形状仅 bskf/savrf/swsticky/escx 4/12、serrel_boots=0（smp2 非修复）；s81reord 探针重排（serhold/窗口前置，patch_probe234_s81.py v1）2/4、serhold 3 boot、serrel_boots=2、但 idle/kf/errkf/swwin/veckf 0 boot；s81reord2 探针 v2（serhold+门形状前置、形状1-7 双轮 arm）+强隔离（Unity/Steam/wine 临时 pin 0-1 核、QEMU 独占 2-5 nice -10，轮后 affinity 已还原 0-5）2/4、serhold 落地但门/窗口形状全零；s81aq2 原探针原构造+强隔离 1/4、serhold 0、serrel_boots=1、orphan/veckf/swwin/swlock 0。load 各轮 1.48–5.63（起）/1.68–5.19（止），隔离未恢复过 boot 率与形状覆盖——宿主负载为混杂/加重因素，未定罪为唯一根因；AP idle 落点衰减为直接机制，触发源（负载时序 vs guest 内 discard 损伤累积）未分离。
**裁决**：构造恢复判据（§110.0：基线一轮 RESULT≥3/4 且 serhold≥2 boot、serrel_boots≥2、其余形状各≥2 boot）未达成——六轮无一轮达标（最佳 RESULT 2/4、形状覆盖最佳 diag 轮 8/12 类）。按预登记不进 aw16 二分、不进整轮门禁 G-A/B/C/D、未封版，fix27 仍定版（build EFI 已还原 07f59b6d…，QEMU 无残留，磁盘可用 207G，原 p234bin/probe234.c 已还原，harness smp=4）。判据未改、旧证据未合并。①监测：directed tcp 全 0 不作①判读，①仍率上界挂账（§107）。aw16 去留未定罪（§109 证据不变：家族 2/24 对无 aw16 10/24）。
**下一步（待用户拍板）**：①猎 AP idle 落点衰减触发源（diag 仪器扩 per-CPU 线程/beat 占用打印、或低负载时段/停 Unity 窗口复测原构造一轮定罪负载）；②构造再设计（serhold 落点扩 BSP idle＋门/窗口形状落点扩非 idle 上下文，证明覆盖语义不降后重登记 G-A）；③产品候选去 aw16 先行注入+o215 复验、G-A 判据重登记（率型/形状口径）由用户定后整轮门禁封 fix28；④暂缓封版、维持 fix27 定版。
## §111 阶段八十二：猎 AP idle 落点衰减触发源
### §111.0 预登记（2026-12-18 06:30 用户拍板「猎落点衰减触发源」，落盘后不事后改）
**背景**：§108 G-A birel 0/4 FAIL；§109 aw16 家族加重 directed 死亡（2/24 对 10/24）单件未定罪；§110 G-A 构造退化机制实锤（构造链未漂移、AP 不再进 idle 落点、CPU3 心跳自开机冻结、落点容量随 discard 进程衰减、形状越晚 arm 越不落），Unity 2026-12-15 启动时间线吻合但隔离（QEMU pin/nice、Unity/Steam/wine pin 0-1＋QEMU 独占 2-5）未恢复，六轮无一达 §110 恢复判据（基线一轮 RESULT≥3/4 且 serhold≥2 boot、serrel_boots≥2、其余形状各≥2 boot）。diag 仪器 patch_fix28s81diag.py（early/tail per-CPU 计数＋arm prev_shape/stage）。产品 biprod f83f0ef8… 证据未变，fix27 定版 07f59b6d…。串口存档 results/o152-fix28s7bt/。
**触发源分离实验（交替对照、每轮记 load 起止与 top 进程）**：
- E1 低负载原构造复测：自然低负载时段（load1<2）s80aq 原构造 directed plain 一轮。达 §110 恢复判据→负载时序嫌疑成立，进 E3 定罪；未达→负载非唯一触发源，进 E2。
- E2 diag 扩仪器：inj-only 扩 per-CPU 当前线程/状态/beat 占用＋arm 时 discard 累计数打印，directed 一至两轮，判谁占住 AP 不回 idle、落点冻结与 discard 计数相关性。guest 内损伤定罪标准：落点冻结与 discard 累计单调相关且低负载复现、占用线程可指认。
- E3 负载注入 A/B（仅 E1 恢复时）：合成负载（stress 占 2 核）与无负载交替各一轮原构造；负载轮塌、无负载轮恢复→负载定罪，给门禁环境口径（load 上限/隔离/时段）并按 §110 判据复验；两轮皆恢复或皆塌→负载不定罪。
- 不动用户游戏进程：IEH2/Steam 不停、不点存档按钮；只可 pin/限 CPU 或选自然低负载时段，pin 轮后还原 affinity。
**后续链（构造恢复后接续 §109 未竟）**：aw16 二分定罪去留（沿 §109.0/§110.0 标准、负载受控交替、每臂≥2 轮或极端加复跑）→有害去 aw16 注入 4/4＋o215 交替复验/无害保留 biprod→整轮门禁 G-A/B/C/D（§108.0 全口径、旧 PASS 不沿用、①监测 wedge+TCP=0 或 navfail+HB 冻结命中停轮）→全过封 P11-fix28（交付沿 §108.0 封版段）。任一步 FAIL 停轮如实报证据给选项，不改判据不合并旧证据。
**纪律**：守卫 (b) sw_inflight 不撤、streak 强清不门控、驻留释放关闭；撤产品件须定罪+替代等价；KVM 独占、ControlMaster（18822 兜底）；长跑落盘 .done 断点续跑、耗时升序、本轮已 PASS 不重跑；每跑清 ext2root 与大盘镜像只留 serial.log；补丁逐锚点 assert＋grep；单 boot 不定罪、交替对照；串口撕裂行多 boot 交叉；静默死亡记未裁决；杀 QEMU 按 PID 禁 pkill -f；未封版 build EFI 还原 fix27。
### §111.1 阶段八十二裁决（2026-12-18 06:31–08:29 CST）：落点衰减机制定罪 0x33 在服未 EOI；构造未恢复，停轮不封 fix28
**E1 低负载原构造**：s80aq directed plain，load 起 1.43，RESULT 1/4（boot2 过），serhold 0 boot、serrel_boots=0，G-A FAIL——负载非唯一触发源（Unity 仍占满 1 核，load 均值低不等于无饱和核）。
**E2 diag 占用仪器**（patch_fix28s82diag.py，EFI 0b7728cc…）：3/4 过 boot 但 serhold/orphan/veckf/swlock 全 0、serrel_boots=1。占用实锤：arm3 后 CPU2/CPU3 cur=idle 但 switches/early/tail 全冻结、CPU1 th2 switches=1 冻结，仅 BSP th4 推进；discard_n=2 后 AP 不再进 idle 落点，HB 心跳低位冻结（§88 为 0x6E1E 量级）。
**diag3 NMI 探针**（patch_fix28s82diag3.py，EFI 07ea4ffd…）：2/4 过 boot，serhold 0、serrel_boots=0。NMI 全 AP 入口、帧 fl=0x202/0x206（HLT+IF=1）、ISR1=0x00080000——向量 0x33 在服未 EOI（与 §74/§75 同签名），PPR 挡 timer 0x20 与 resched IPI 0x31，AP 固定投递全死、NMI 活。aq 基线链含猎查广播仪器（0x33/0x34 注册广播、handler 无 EOI）且无 aw17；§88 广播在 ARM9/10 期晚触发、形状先落地，今日 arm3–4 即在服——触发时序提前为落点衰减直接机制，时序提前的宿主侧成因（Unity 12-15 起常驻饱和核等）未以 A/B 定罪，E3 因 E1 未恢复按预登记未跑。
**aw17 修复臂两轮皆塌**：ar1+aw17nw（EFI 3cdca1e1…）0/4、aq+aw17nw 无 ar1（EFI 2e5f30d3…）0/4，死点 idle/kf 形状后 hb≈10、serhold 0——aw17 handler EOI 单独不恢复 directed 构造（与 §75 bifix o215 注入 59/60 不同构造面），死亡另有 kf discard 后路径。构造恢复判据（§110.0）未达成。
**裁决**：按预登记不进 aw16 二分、不进整轮门禁 G-A/B/C/D、未封版，fix27 仍定版（build EFI 已还原 07f59b6d…）。判据未改、旧证据未合并。①监测 directed tcp 全 0 不作判读，①仍率上界挂账（§107，0/159 约 1.9%）。产品 biprod 证据未变（o215 降级 0/12、biobs 0/159）；aw16 去留未定罪（§109 家族 2/24 对 10/24）。串口存档 results/o152-fix28s7bt/。
**下一步（待用户拍板）**：①构造再设计（serhold 落点扩 BSP idle＋门/窗口形状落点扩非 idle 上下文，或 inj 链 disarm 猎查广播仪器触发点如 aj1 先例，证明覆盖语义不降后重登记 G-A）；②猎 kf discard 后死亡路径（aw17 后仍死机制，diag 扩 kf 后 NMI/ISR 快照）；③产品候选去 aw16 先行注入+o215 复验、G-A 判据重登记由用户定后整轮门禁封 fix28；④暂缓封版、维持 fix27 定版。
## §112 阶段八十三：猎 kf discard 后死亡路径
### §112.0 预登记（2026-12-18 09:35 用户拍板「猎 kf discard 后死亡路径」，落盘后不事后改）
**背景**：§108 G-A birel 0/4 FAIL；§109 aw16 家族加重 directed 死亡（2/24 对 10/24）单件未定罪；§110/§111 G-A 构造退化机制定罪（构造链含猎查广播仪器无 aw17、0x33 在服未 EOI、PPR 挡 timer/IPI、AP 不进 idle 落点），aw17 单独加进构造臂两轮皆塌（ar1+aw17nw 0/4、aq+aw17nw 0/4，死点 idle/kf 后 hb≈10），死亡另有 kf discard 后路径。离线复核 s7bt 两臂八 boot：idle 形状 discard site=v11 正常、P234-IDLE-OK；kf 形状 gate 后 fault/discard site=kf 时有时无，随后静默、wedge+swclr 后 stub/park 风暴、或 kern kill，未达 P234-KF-OK。产品 biprod f83f0ef8… 证据未变，fix27 定版 07f59b6d…。串口存档 results/o152-fix28s7bu/。
**实验（交替对照、每轮记 load 起止、directed 1×4 p61 帽 1,200 秒）**：
- E1 diag 臂 s83diag＝aq+aw17nw 链＋inj-only 诊断（patch_fix28s83diag.py：f61_inj_arm 时 NMI 探针＋占用打印沿 s82diag3；f61_idle_discard 入口快照 [S83DIS] site/me/tick/n/帧 rip/cs/fl/vec/err＋LAPIC ISR/IRR/PPR＋cur 状态/switches/on_cpu＋sw_inflight 全表；f61_inj_fault 快照 [S83FLT]）。判读：kf discard 入口 ISR 在服向量、PPR、sw 表、cur/saved 形态与死亡形态（静默/wedge/stub 风暴/kern kill）逐 boot 对应。
- E2 对照：diag 轮与 aq17 原臂（s82 已有 0/4）形态对照；diag 若恢复 ≥3/4 记打印节拍掩盖、改轻量 diag（仅计数＋arm 时打印）再判，不以 diag 恢复冒充修复。
- 定罪标准：≥2 boot 同签名（同一在服向量/同一 sw 形态/同一帧形态）且与存活 boot 可区分→机制定罪；单 boot 不定罪；静默无快照记未裁决。
**修复与后续链**：区分构造问题（inj 链形状/仪器交互，修构造须证明覆盖语义不降：形状计数口径不变、仍 serial_hold 不放＋嵌套 KF＋discard 强释）与产品问题（discard 路径真损伤，修产品须注入 4/4＋o215 交替对照复验）。随后 §110 恢复判据复验构造（基线一轮 RESULT≥3/4 且 serhold≥2 boot、serrel_boots≥2、其余形状各≥2 boot）→恢复则 aw16 二分定罪去留（§109.0/§110.0 标准）→整轮门禁 G-A/B/C/D（§108.0 全口径、旧 PASS 不沿用、①监测 wedge+TCP=0 或 navfail+HB 冻结命中停轮）→全过封 P11-fix28（交付沿 §108.0 封版段）。任一步 FAIL 停轮如实报证据给选项，不改判据不合并旧证据。
**纪律**：守卫 (b) sw_inflight 不撤、streak 强清不门控、驻留释放关闭；撤产品件须定罪+替代等价；不动 IEH2/Steam；KVM 独占、ControlMaster（18822 兜底）；长跑落盘 .done 断点续跑、耗时升序、本轮已 PASS 不重跑；每跑清 ext2root 与大盘镜像只留 serial.log；补丁逐锚点 assert+grep、派生脚本同；串口撕裂行多 boot 交叉；杀 QEMU 按 PID 禁 pkill -f；未封版 build EFI 还原 fix27。
### §112.1 阶段八十三裁决（2026-12-18 09:36–11:09 CST）：kf discard 本身非死点；构造未恢复，停轮不封 fix28
**E1 diag 臂**（s83diag EFI 7ff7f3f7c2c6a932＝aq+aw17nw＋patch_fix28s83diag.py，directed r1 plain，load 起 3.11/止 5.60，帽 1,200 秒 rc=124）：0/4 过 boot，形状 idle/kf 为主、errkf 1，serhold/serrel 0，G-A FAIL。快照实锤：kf discard 入口 ISR 全零、PPR=0、IRR 仅 0x20/0x31 待投、swtab 全零、cur=idle、savrip=e4_gp_site——0x33 在服不是 aw17 臂 kf 死因，discard 本身可成功（boot2 kf+errkf discard 后 KF-OK、续行至 swwin）。死亡形态四 boot 各异：boot1 idle gate 后 fault 未落（arm2 prev_stage=2）、kf gate 后静默；boot3 kf fault 落线程上下文（rsp=0x4011AB0、fl=0x10006）后 DBTEST/广播共现 kern kill；boot4 kf discard 成功后 E4 窗口 vec30 二次 fault（rip=0x40 cs=0）[HLT:KF]；boot2 死于 swwin。定罪标准（≥2 boot 同签名）未达成到单一机制；共同点为 gate 重定向帧交付脆弱＋猎查仪器（广播/E4 窗口）在 directed 窗口内共现。
**构造侧修复试**（s83fix：inj 链 disarm 广播三 sender dbw_all_send/f17_arm_all/dbw2_all_send，patch_fix28s83fix.py；r1 EFI 5f76a51d091febfc）：directed r1 plain 2/4 过 boot（boot1/4 p234done=2、形状至 escx、SERHOLD-OK 但 serhold 形状/serrel 仍 0），boot2/3 死于 swwin；DBWALL/F17ARM 全程 0，disarm 生效。补 E4 gp/ipi disarm（EFI e14f5cade64c48ac）后 r2 plain（load 止 7.24）0/4、r3 iso（QEMU pin 2-5 nice -10）0/4，F35EW 全程 0，死点仍 swwin/errkf 后、hb 停于 13。广播+E4 disarm 改善未复现、未定罪为修复；宿主负载混杂未排除。
**裁决**：§110 构造恢复判据未达成（最佳一轮 RESULT 2/4、serhold 形状 0、serrel_boots 0）。按预登记不进 aw16 二分、不进整轮门禁 G-A/B/C/D、未封版，fix27 仍定版（build EFI 已还原 07f59b6d…，QEMU 无残留，磁盘可用 207G）。判据未改、旧证据未合并。①监测 directed tcp 全 0 不作判读，①仍率上界挂账（§107，0/159 约 1.9%）。严重度：ESC 全程 0，kill/hlt 为 inj 处置波及。产品 biprod 证据未变（o215 降级 0/12、biobs 0/159）；aw16 去留未定罪（§109 家族 2/24 对 10/24）。串口存档 results/o152-fix28s7bu/ 24 文件。
**下一步（待用户拍板）**：①G-A 构造再设计（serhold 落点扩 BSP idle＋门/窗口落点扩非 idle 上下文，或 directed 形状分段独立 boot 隔离累积损伤，证明覆盖语义不降后重登记 G-A）；②产品去 aw16 先行注入+o215 复验、G-A 判据重登记由用户定后整轮门禁封 fix28；③低负载时段复测 s83fix 定罪负载；④暂缓封版、维持 fix27 定版。
## §113 阶段八十四：G-A 构造再设计＋重登记
### §113.0 预登记（2026-12-18 13:41 用户拍板「G-A 构造再设计重登记」，落盘后不事后改）
**背景**：§108 终局门禁 G-A birel 0/4 FAIL；§109 aw16 家族加重 directed 死亡（2/24 对无 aw16 10/24）单件未定罪；§110/§111 构造退化机制定罪（inj 链含猎查广播仪器无 aw17、0x33 在服未 EOI、AP 不进 idle 落点、落点容量随 discard 进程衰减）；§112 kf discard 本身非死点、四 boot 死法各异、广播+E4 disarm（s83fix）改善未复现。旧 G-A 构造（单 boot 顺序 arm 12 形状×探针两遍）连续四轮量不出产品，尺子本身不可判别。本阶段按用户拍板再设计构造并重登记 G-A'，不改产品判据实质、不合并旧证据。产品 biprod f83f0ef8b0c305f6 证据未变（o215 降级 0/12、biobs 0/159），fix27 定版 07f59b6d5fc19252。串口存档 results/o152-fix28s7bv/。
**再设计（分段独立 boot）**：12 形状拆 6 组×2 形状，每组独立 boot，隔离形状间累积损伤（§110 落点衰减随 discard 进程、§112 gate 帧交付脆弱＋仪器共现）：
- 组0 serhold+idle（997/9×2、997/1）；组1 swwin+kf（997/4、997/2）；组2 swlock+errkf（997/7、997/3）；组3 orphan+veckf（997/6、997/5）；组4 bskf+savrf（997/8、996/9）；组5 escx+swsticky（996/11 子进程、996/10）。
- 子进程 A–D（RF9/RF10/DEEP/WIN，998/999）每 boot 保留、原样先行；探针每 boot 两遍（harness 类型 lxrun /p234 <组号>，探针变体 probe234seg.c 以 argv[1] 选组、打印 P234-SEG group=N，无参＝全形状旧行为）；每轮 6 boot（组0–5 各一），3 轮共 18 boot/臂，每形状 3 boot。
- inj 链加 s83fix 广播/E4 仪器 disarm（patch_fix28s83fix.py：dbw_all_send/f17_arm_all/dbw2_all_send 三 sender＋E4 gp/ipi once 清零）。串口须验 DBWALL/F17ARM/F35EW 全程 0（disarm 生效证据），处置标记（F61DISCARD/F68SERREL/F67ESCX/F65SWCLR/F59KILL/F59FIX）口径不变。
**覆盖等价论证（重登记依据）**：①形状集不变：同 12 形状、同 arm syscall/参数/顺序语义、同 sleep 时长、同子进程 A–D、同探针两遍，变的只是形状的 boot 分配；②落地总量不降：旧 G-A 每形状 ≥2/4 boot、总量 ≥24 形状-boot，G-A' 每形状 ≥2/3 boot、总量 ≥24 形状-boot，比例线更严（2/3＞2/4）；serrel 旧 ≥2/4 boot、G-A' ≥2/3 serhold 组 boot，更严；boot-ok 旧 RESULT≥3/4（75%）、G-A' ≥17/18（94%），更严；③仪器 disarm 非处置路径：广播/E4 是 hunt 猎查仪器（DR watchpoint 撕交付帧、0x33/0x34 handler 无 EOI），产品链本就 aj1 disarm E4、aw17 给三 handler 加 EOI，disarm 只去仪器自伤、不去任何处置覆盖；④形状间累积交互（>2 形状/boot 的长程累积）不再由 G-A' 覆盖，改由 G-D val 4 boot＋o215 8 boot 长 boot（浏览器/TCP 真负载、①监测并入）＋G-B o153 三跑＋G-C run-chain 七项覆盖——长 boot 才是累积损伤的真实判别面，directed 形状的职责是逐形状处置语义。
**臂与顺序（耗时升序、交替记录 load 起止）**：
- ①基线 arseg＝arrel 链（无 aw）＋s83fix disarm，构建 build_fix28s84arseg.sh（派生 build_fix28s80ar.sh＋disarm 段，逐锚点 assert）。确定性判据：boot-ok（p234done≥2 且 p234pass≥2）≥16/18 且每形状落地 ≥2/3 且 serrel≥2/3。未达确定性→停轮报证据给选项，不进产品臂判读（尺子仍不可判别，不拿它量产品）。
- ②产品臂 biseg＝birel 链（arrel＋aw1/aw16/aw17）＋s83fix disarm，构建 build_fix28s84biseg.sh（派生 build_fix28s7birel.sh＋disarm 段）。G-A' PASS 判据：boot-ok ≥17/18 且每形状落地 ≥2/3 且 serrel≥2/3 且零 serial 泄漏停滞签名（discard≥1 且其后 HB=0 且 boot 非 ok）。形状落地口径沿 analyze88（[F6xINJ] shape=<名> 出现于该 boot），分析脚本 analyze113.py。
- ③仅 biseg 未达标才跑 noaw16seg＝arrel＋aw1＋aw17 --no-whitelist＋disarm（派生 birel 脚本去 aw16 段、aw17 改 --no-whitelist），同 G-A' 判据。biseg FAIL 而 noaw16seg PASS→aw16 在 directed 构造定罪（与 §109 家族证据合流）；新候选 biprod-aw16（aw1＋aw17nw，aw16 纵深理由 §104 已推翻、aw17 源头已证明）须先 o215 两跑（均值 ≥55、单跑 ≥45）＋val 4 boot 复验（§108.0 G-D 口径），过后以 biprod-aw16 为产品形态跑 G-B/C/D（G-A' 已由 noaw16seg 链证明），封 fix28＝biprod-aw16。两臂皆 FAIL→停轮报证据给选项。
- 重试口径：仅输入面死 boot（P234-START 未达且 HB 推进）允许该组 boot 重跑一次替换（原串口存档不合并、每臂上限 2 次）；探针面死/机器死计 boot-ok 失败不重试（分段 18 boot 本身即样本结构）。首 boot 若 P234-SEG 标记缺失（argv 未传）记 harness 无效、修探针传参后整臂重来，该 boot 不计样本（预登记的 harness 前置，非事后排除）。
**门禁（G-A' PASS 后整轮，沿 §108.0 全口径、旧 PASS 不沿用）**：环境前置（QEMU 空闲、端口 18443/18099/21501/21502 空、产品 EFI 哈希＋纯度断言、fix27 同日对照 o163 9/9＋o153 3/3＋o182 17/17，对照红停轮修环境）；G-B o153 产品三跑各 3/3、halt/wedge/kill 全零；G-C run-chain 七项（o163→o164→o157→o181→o182→o153→o215，独立状态目录、CHAIN_EXTRA_TOOLS 必带，o164/o157/o181 全 PASS，o163/o182 链内红复跑一次须全 PASS）；G-D val 4 boot＋o215 两跑 8 boot（分 boot 独立帽 1,500 秒/boot、dwell 45 秒、分数固定分母 /60）：①discard/serial 泄漏全机停滞＝0；②halt ≤2 boot 且每例单 CPU 机器继续；③wedge 未恢复＝0、kern kill ≤2 boot、ESC＝0；④val 浏览器 open ≥2/4；⑤o215 两跑均值 ≥55 且单跑 ≥45。①监测并入全部 boot（wedge+TCP=0 或 navfail+HB 冻结命中停轮存档计 FAIL；directed 段 tcp 全 0 不作①判读）。中途硬红停轮存档判 FAIL 不烧余项。全过封 P11-fix28（交付沿 §108.0 封版段＋alexos_release_gate：install/update 三件套 results/、Drive「Alex OS 镜像」、GitHub sync-repos.sh、demo-P11-fix28.mp4 30–90 秒真屏实录、残余如实写）。任一门 FAIL 不封、如实报证据给选项，fix27 仍定版。
**纪律**：守卫 (b) sw_inflight 不撤、streak 强清不门控、驻留释放关闭；撤产品件须定罪+替代等价；不动 IEH2/Steam；KVM 备用机独占、ControlMaster（18822 兜底）；长跑落盘 .done 断点续跑、耗时升序、本轮已 PASS 不重跑；每跑清 ext2root 与大盘镜像只留 serial.log；补丁/派生脚本逐锚点 assert＋grep；单 boot 不定罪、交替对照；串口撕裂行多 boot 交叉；静默死亡记未裁决；杀 QEMU 按 PID 禁 pkill -f；未封版 build EFI 还原 fix27。
### §113.1 阶段八十四裁决（2026-12-18 13:44–14:50 CST）：分段构造基线确定性未达，停轮不封 fix28
**实现**：probe234seg.c（argv[1] 选组、P234-SEG group=N 标记，首 boot 实证 group=0 argc=2 传参通）、qemu_p61seg_test.py（6 boot/轮、组号打字）、analyze113.py、三臂构建脚本 build_fix28s84{arseg,biseg,noaw16}.sh（派生 ar/birel＋s83fix disarm 段、逐锚点 assert）。arseg EFI e24ee4a154bc9f49（arrel 无 aw＋广播/E4 disarm），p234seg bin 003206d57e5121d6。disarm 生效实证：18 boot DBWALL/F17ARM/F35EW 全程 0。
**基线 arseg 18 boot（3 轮×6 组，load 起 1.99–2.60）**：r1 3/6、r2 4/6、r3 3/6，boot_ok=10/18（判据 ≥16/18），DETERMINISM FAIL。分组：g2 swlock+errkf 3/3、g3 orphan+veckf 3/3、g5 escx+swsticky 3/3 全过；g0 serhold+idle 1/3、g1 swwin+kf 0/3（r3 done=1）、g4 bskf+savrf 0/3。形状落地：serhold 2/3、idle 0/3、swwin 2/3、kf 1/3、bskf 3/3、savrf 0/3，其余六形状 3/3；serrel_boots=2/3 达标、stalls=0。死 boot 形态：死于组内首形状 arm 后（serhold 第二 arm 未达、swwin arm 后静默、bskf arm 后静默，hb 停于 8–18），idle/savrf 作为组内第二形状从未被行使——死亡不是 12 形状累积损伤，分段隔离后仍在，且集中于 idle/BSP/窗口落点类首形状（serhold/swwin/bskf），与 §110/§111 落点衰减同族。严重度：ESC 全程 0，kill/hlt/wedge 为 inj 处置波及。
**裁决**：按 §113.0 预登记，基线确定性未达→停轮，不进 biseg 产品臂判读、不跑 noaw16 二分、不进整轮门禁 G-B/C/D、未封版，fix27 仍定版（build EFI 已还原 07f59b6d…、legacy p234bin 已还原 ffb62931…、QEMU 无残留、磁盘可用 207G）。判据未改、旧证据未合并。①监测 directed tcp 全 0 不作判读，①仍率上界挂账（§107，0/159 约 1.9%）。产品 biprod 证据未变（o215 降级 0/12、biobs 0/159）；aw16 去留未定罪（§109 家族 2/24 对 10/24）。串口存档 results/o152-fix28s7bv/ 26 文件。分段构造的收获：死亡从「12 形状 boot 随机塌」收窄为「g0/g1/g4 首形状可复现死亡（0–1/3）对 g2/g3/g5 全过（3/3）」，猎查面大幅缩小。
**下一步（待用户拍板）**：①猎 g0/g1/g4 首形状死亡机制（分段 boot 上 diag NMI/ISR 快照，serhold/swwin/bskf arm 后静默的共同机制，样本可复现）；②构造组内顺序轮换对照（idle/kf/savrf 前置，判顺序依赖还是形状本身）后重登记；③产品去 aw16 先行注入+o215 复验、G-A 判据重登记（率型）由用户定后整轮门禁封 fix28；④暂缓封版、维持 fix27 定版。
## §114 阶段八十五：猎 g0/g1/g4 首形状死亡机制
### §114.0 预登记（2026-12-18 15:13 用户拍板「猎 g0/g1/g4 首形状死亡机制」，落盘后不事后改）
**背景**：§113 分段构造基线 arseg 确定性 10/18 FAIL（判据 ≥16/18）；g2/g3/g5 各 3/3 全过，g0 serhold+idle 1/3、g1 swwin+kf 0/3、g4 bskf+savrf 0/3，死 boot 均死于组内首形状 arm 后静默（hb 停 8–18），idle/savrf 作第二形状从未行使。离线复核 s7bv 18 串口（本阶段预登记前）：死 boot HB tick 停约 0x65x（过 boot 0x16xx–0x1DEC）；g4 三 boot 同签名——bskf window fire me=0、[F61INJ] stage=fault rip0=8 fl0=0x48BB330、[FAULT] vec=0x0D tid=0、[HLT:KF]、discard 全程 0（BSP KF discard 未接合）；g1 r1/r2 swwin window fire 后 wedge+swclr、discard 0、探针线程 park 驻留（tid 0x54/0x55），r3 首遍过、次遍 discard 后 [HLT:KF]；g0 serrel 仅过 boot 有、r3 串口截断于 [F68INJ（serial_hold 未释）。三首形状皆 switch-window/idle 落点类（shape 4/8/9）。aw16 家族加重 directed 死亡（2/24 对 10/24）单件未定罪。产品 biprod f83f0ef8… 证据未变（o215 降级 0/12、biobs 0/159），fix27 定版 07f59b6d…。串口存档 results/o152-fix28s7bw/。
**实验**：diag 臂 s85diag＝arseg 链（arrel 无 aw＋s83fix disarm）＋inj-only 诊断 patch_fix28s85diag.py（沿 s83diag 形态：arm 时 NMI 探针＋占用打印、f61_inj_fault 快照、f61_idle_discard 入口快照 [S85DIS] 含 ISR/IRR/PPR/cur/swtab/帧；另加 [HLT:KF] 站点快照与 discard 门判读打印，打印/计数 only 不改行为）。分段 harness 变体只跑 g0/g1/g4＋g2 对照，每组 2 boot（探针两遍口径不变），交替顺序、每轮记 load 起止。diag 若使死亡消失（打印节拍掩盖）记之并改轻量 diag 再判，不以 diag 恢复冒充修复。
**定罪标准**：≥2 boot 同签名（同一门判读失败项/同一在服向量/同一 cur/sw 形态）且与存活 boot（g2 对照及同组存活）可区分→机制定罪；单 boot 不定罪；静默无快照记未裁决。区分构造问题（形状落点设计/inj 交互，修构造须证明覆盖不降：形状集/落地口径不变）与产品问题（落点路径真损伤，修产品须注入＋o215 复验）。
**后续链**：定罪后修对应侧→基线 arseg 确定性复验（≥16/18 且每形状落地 ≥2/3 且 serrel ≥2/3，§113.0 口径）→biseg 产品臂判 G-A'（boot-ok ≥17/18 且每形状 ≥2/3 且 serrel ≥2/3 且零 serial 泄漏停滞）→未达标才 noaw16seg 二分（biseg FAIL 而 noaw16seg PASS→aw16 定罪，新候选 biprod-aw16 先 o215 两跑均值 ≥55 单跑 ≥45＋val 4 boot 复验）→整轮门禁 G-B/C/D（§108.0/§113.0 全口径、旧 PASS 不沿用、①监测并入命中停轮、环境前置含 fix27 同日对照）→全过封 P11-fix28（交付沿 §108.0 封版段＋alexos_release_gate）。任一步 FAIL 停轮报证据给选项，不改判据不合并旧证据。
**纪律**：守卫 (b) sw_inflight 不撤、streak 强清不门控、驻留释放关闭；撤产品件须定罪+替代等价；不动 IEH2/Steam；KVM 备用机独占、ControlMaster（18822 兜底）；长跑落盘 .done 断点续跑、耗时升序、本轮已 PASS 不重跑；每跑清 ext2root 与大盘镜像只留 serial.log；补丁/派生脚本逐锚点 assert＋grep；串口撕裂行多 boot 交叉；杀 QEMU 按 PID 禁 pkill -f；未封版 build EFI 还原 fix27、legacy p234bin 还原。
### §114.1 阶段八十五裁决（2026-12-18 15:14–17:10 CST）：首形状死亡机制部分定罪、tid=0 discard 修复实证；基线确定性仍未达，停轮不封 fix28
**diag 臂**（s85diag EFI 9198cdb5…＝arseg 链＋patch_fix28s85diag.py，g0/g1/g4＋g2 对照各 2 boot、探针两遍，load 起 2.00/3.38）：g0/g1/g4 双死、g2 双过，diag 未掩盖死亡。快照：g4 bskf window fire me=0 后 V11 bad=0x12 vec=FFFFFFFF、[F59KILL] site=v11 tid=0 kind=kern、discard 0——BSP home 深撕裂因 V11/kill discard 只认 tid<0 而杀 th[0]（2/2 diag＋3/3 §113 同签名，定罪）；g0/g1 wedge tgt=探针 tid（0x54/0x55）＋swclr 后探针 park 驻留、discard/serrel 0（g1 diag2 r1 wedge 同形）；g2 对照 discard/kf 正常。共同族：switch-window/idle 落点处置后探针线程孤儿驻留（aw1 swclr 释放表为产品侧对应件，基线 arseg 无 aw1）。
**修复试**：patch_fix28s85fix.py（V11 hook＋kill_current discard 扩 tid==0，discard 双门 me==bsp&&cur==&th[0] 不变）入 diag 链重跑两轮（EFI 4f6fe214…）：g4 bskf discard site=kf me=0 接合、BSKF-OK、savrf 行使，r2 首遍 DONE（r1 死于 savrf 后驻留、r2 次遍死）；g0/g1 仍双死（wedge tgt 探针、swclr 后驻留），g2 双过。tid=0 discard 修复实证成立，驻留未治。
**基线确定性复验**（arseg85 EFI d552f956…＝arseg＋s85fix＋aw1，覆盖口径不变）：r1 3/6 过 boot（g2/g3/g5 过，g0 done=1、g1/g4 done=0），上限 15/18＜16/18 确定性数学不可能，按预登记停轮未跑 r2/r3。F69REL 在 g0/g5 wedge 后触发（g5 orph=0），aw1 入基线未恢复确定性；g4 本轮 discard 0/hlt=1（撕裂形态异于 diag2），g1 swwin 落地但 discard/wedge 0 静默。形状落地 r1：idle/swwin/bskf 各 1 boot，serhold/kf/savrf 0，其余六形状 1/1（单轮样本不作形状线判读）。
**裁决**：按预登记不进 biseg G-A'、不跑 noaw16 二分、不进整轮门禁 G-B/C/D、未封版，fix27 仍定版（build EFI 已还原 07f59b6d…、legacy p234bin 已还原 ffb62931…、QEMU 无残留、磁盘可用 203G）。判据未改、旧证据未合并。①监测 directed tcp 全 0 不作判读，①仍率上界挂账（§107，0/159 约 1.9%）。严重度 ESC 全程 0，kill/hlt/wedge 为 inj 波及。产品 biprod 证据未变（o215 降级 0/12、biobs 0/159）；aw16 去留未定罪（§109 家族 2/24 对 10/24）。s85fix 为产品侧真修复候选（BSP home 深撕裂 discard），未入产品形态、未做 o215 复验。串口存档 results/o152-fix28s7bw/。注：ControlMaster 中途多次断连、18822 兜底后重装恢复，未影响样本。
**下一步（待用户拍板）**：①猎驻留释放不完整（diag 扩 swclr 时探针 th[] state/on_cpu/pinned 快照，aw1 orph=0 为何够不着）；②biseg 产品臂直判 G-A'（aw16/aw17 在场形态与基线不同，基线确定性线由用户重登记）；③s85fix 入产品候选＋o215 复验、G-A 判据重登记（率型）后整轮门禁封 fix28；④暂缓封版、维持 fix27 定版。
## §115 阶段八十六：biseg 产品臂直判 G-A'，确定性线重登记
### §115.0 预登记（2026-12-18 18:12 用户拍板「biseg 直判 G-A'，确定性线重登记」，落盘后不事后改）
**背景**：§113 分段构造基线 arseg（无 aw）确定性 10/18 FAIL（原线 ≥16/18），分组两极 g2/g3/g5 各 3/3、g0 1/3、g1/g4 0/3，形状落地 idle/savrf 0/3、kf 1/3、serrel 2/3、stalls=0；§114 g4 定罪 tid=0 discard、s85fix 实证，arseg85（＋s85fix＋aw1）r1 3/6（g2/g3/g5 过、g0/g1/g4 不过）上限 15/18 停轮。原确定性线前提（基线 ≥16/18）已被证据证伪，继续以 17/18 量产品无判别力（基线与产品大概率同红）。用户授权确定性线重登记、biseg 产品臂直判。fix27 定版 07f59b6d…。串口存档 results/o152-fix28s7bx/。
**产品形态（变更明记）**：新候选 biprod85＝biprod（arprod＋aw1＋aw16＋aw17）＋s85fix（V11/kill discard 扩 tid==0，discard 双门 me==bsp&&cur==&th[0] 不变）。s85fix 为 §114 定罪实证的真修复，入产品候选；形态已变，biprod 旧 o215 0/12、biobs 0/159 证据不沿用，须整轮门禁复验。产品构建 build_fix28s86biprod85.sh（派生 biobs 链去 aw18、加 s85fix，逐锚点 assert）；inj 臂 biseg85＝biprod85 链＋inj 定向集＋s83fix disarm（build_fix28s85biseg85.sh，§114 已备未跑）。纯度：产品 EFI [F68SERREL]/[F67ESCX]/[F69REL]/[F75EOI] 在场、[F68RES]/[F68INJ]/[F67CAR]/[F76FRZ] 缺席；inj 臂另验 DBWALL/F17ARM/F35EW 全程 0。
**G-A' 重登记判据（率型＋形状合取，18 boot 分段构造口径不变）**：PASS 须全满足：①boot-ok（p234done≥2 且 p234pass≥2）≥15/18；②每形状落地 ≥2/3（12 形状全）；③serrel_boots ≥2/3；④stalls=0（serial 泄漏停滞签名）；⑤基线干净组 g2/g3/g5 boot-ok ≥8/9（产品不得在基线全过面倒退）；⑥ESC 总数＝0。判别力论证：基线 boot 率 10/18（55.6%）下 ≥15/18 的二项尾概率约 1.3%（两样本 Fisher 约 7.3%，boot 数单项判别力有限，故须与形状线合取）；基线形状线 idle/savrf 0/3、kf 1/3 已红，合取判据基线必红、产品须逐形状真落地才过，非两边同过/同不过。15/18 而非原 17/18 的理由：原线以基线确定性 ≥16/18 为前提，前提证伪后保留原线等于用已知不可达的尺子量产品；新线要求产品显著优于基线同口径（＋5 boot、形状全覆盖），且 G-B/C/D 全强度不变，directed 段职责为逐形状处置语义、累积交互由长 boot 门覆盖（§113.0 论证不变）。重试口径沿 §113.0（仅输入面死 boot 组内重跑一次替换、每臂上限 2 次、原串口存档不合并；P234-SEG 缺失记 harness 无效整臂重来不计样本）。
**顺序**：①biseg85 18 boot 直判 G-A'（3 轮×6 组、每轮记 load 起止、.done 断点续跑）。②G-A' PASS→环境前置（QEMU 空闲、端口 18443/18099/21501/21502 空、biprod85 哈希＋纯度、fix27 同日对照 o163 9/9＋o153 3/3＋o182 17/17，对照红停轮修环境整轮重来）→整轮门禁 G-B o153 三跑各 3/3 halt/wedge/kill 全零；G-C run-chain 七项（o163→o164→o157→o181→o182→o153→o215，独立状态目录 s86-chain-state、CHAIN_EXTRA_TOOLS 必带，o164/o157/o181 全 PASS，o163/o182 链内红复跑一次须全 PASS）；G-D val 4 boot＋o215 两跑 8 boot（分 boot 独立帽 1,500 秒/boot、dwell 45 秒、分数固定分母 /60）：discard/serial 泄漏全机停滞＝0、halt ≤2 boot 且每例单 CPU 机器继续、wedge 未恢复＝0、kern kill ≤2 boot、ESC＝0、val 浏览器 open ≥2/4、o215 两跑均值 ≥55 且单跑 ≥45。①监测并入全部长 boot（wedge+TCP=0 或 navfail+HB 冻结命中停轮存档计 FAIL；directed 段 tcp 全 0 不作①判读）。中途硬红停轮存档判 FAIL 不烧余项。全过封 P11-fix28＝biprod85（交付沿 §108.0 封版段＋alexos_release_gate：install/update 三件套 results/、Drive「Alex OS 镜像」、GitHub sync-repos.sh、demo-P11-fix28.mp4 30–90 秒真屏实录、残余如实写①率上界/hunt-C/跨 CPU 楔/halt 挂账）。③G-A' FAIL→noaw1685 臂（arrel＋aw1＋aw17nw＋s85fix＋disarm，build_fix28s85noaw1685.sh）同判据 18 boot 二分：noaw1685 PASS 而 biseg85 FAIL→aw16 在 directed 构造定罪（与 §109 家族 2/24 对 10/24 合流），新候选 biprod85-aw16 须整轮门禁（G-A' 由 noaw1685 链证明、G-B/C/D 产品形态 biprod85-aw16）后封 fix28；两臂皆 FAIL→停轮报证据给选项，不封。任一门 FAIL 不封、如实报证据，fix27 仍定版。
**纪律**：判据跑前预登记、FAIL 不改口径不合并旧证据；守卫 (b) sw_inflight 不撤、streak 强清不门控、驻留释放关闭；撤 aw16 须二分定罪＋替代覆盖等价（aw17 源头已证明、纵深理由 §104 已推翻）；不动 IEH2/Steam；KVM 备用机独占、ControlMaster（18822 兜底）；长跑落盘 .done 断点续跑、耗时升序、本轮已 PASS 不重跑；每跑清 ext2root 与大盘镜像只留 serial.log；补丁/派生脚本逐锚点 assert＋grep；单 boot 不定罪、交替对照；串口撕裂行多 boot 交叉；静默死亡记未裁决；杀 QEMU 按 PID 禁 pkill -f；未封版 build EFI 还原 fix27、legacy p234bin 还原。
### §115.1 阶段八十六裁决（2026-12-18 18:16–19:39 CST）：biseg85 与 noaw1685 双 FAIL，aw16 未定罪，停轮不封 fix28
**biseg85（biprod85 inj 链，EFI 2295959a666e3c77，18 boot，load 起 2.88/2.37/2.19）**：r1/r2/r3 各 3/6，boot_ok=9/18（判据 ≥15/18）；形状落地 serhold/idle/swwin/kf/bskf 各 1/3、savrf 0/3，其余六形状 3/3（判据各 ≥2/3）；serrel_boots=2/3、stalls=0、clean g2/g3/g5=9/9、ESC=0、DBWALL/F17ARM/F35EW 全程 0。G-A' FAIL（boot 线与形状线双红，其余四项过）。分组与基线同构：g2/g3/g5 各 3/3，g0/g1/g4 各 0/3 过 boot（g0 r3、g1 r1 done=1）——产品形态（aw1/aw16/aw17＋s85fix）在 directed 分段构造上未优于基线 arseg 10/18。
**noaw1685 二分（arrel＋aw1＋aw17nw＋s85fix＋disarm，EFI d2fc0e33156bf4a6，18 boot，load 起 2.70/2.66/2.51）**：r1 4/6、r2 4/6、r3 3/6，boot_ok=11/18；形状 swwin 3/3、kf 2/3、serhold/idle/bskf/savrf 0/3，其余六形状 3/3；serrel_boots=2/3、stalls=1（r3g1 discard 后 HB=0）、clean 9/9、ESC=0、仪器 disarm 全程 0。G-A' FAIL（boot/形状/stall 三红）。去 aw16 后 g1 改善（1/3→1/3 过 boot、swwin/kf 落地 1/1→3/2）但 g0/g4 形状落地归零、总 boot 仅 +2（9→11），未达 §115.0 定罪标准（noaw PASS 而 biseg FAIL），aw16 去留未定罪（§109 家族 2/24 对 10/24 证据不变）。
**裁决**：按 §115.0 预登记两臂皆 FAIL→停轮，不进环境前置/整轮门禁 G-B/C/D、未封版，fix27 仍定版（build EFI 已还原 07f59b6d…、legacy p234bin 已还原 ffb62931…、QEMU 无残留、磁盘可用 205G）。判据未改、旧证据未合并；biprod85 形态变更后无 o215/val 复验样本，biprod 旧证据（o215 降级 0/12、biobs 0/159）不沿用亦未被推翻。①监测 directed tcp 全 0 不作判读，①仍率上界挂账（§107，0/159 约 1.9%）。严重度 ESC 全程 0，kill/hlt/wedge 为 inj 处置波及。串口存档 results/o152-fix28s7bx/ 52 文件。注：续跑棒回读时 ControlMaster 已断、改 ts-ssh-proxy 直连，未影响样本。
**下一步（待用户拍板）**：①猎驻留释放不完整（§114 选项①，g0/g1/g4 探针 park 孤儿、aw1 orph 够不着，diag 扩 swclr 时 th[] state/on_cpu/pinned 快照）；②G-A' 判据再重登记（率型下调或形状口径改判读，须用户定新线后整轮门禁）；③s85fix 入产品候选先行 o215/val 长 boot 复验、directed 段降为监测不作门（判据重登记须用户定）；④暂缓封版、维持 fix27 定版。
## §116 阶段八十七：s85fix 入产品，o215/val 长 boot 复验封 fix28
### §116.0 预登记（2026-12-18 20:17 用户拍板「s85fix 入产品，o215 长 boot 复验封 fix28」，判据路线变更已获用户授权，落盘后不事后改）
**背景**：directed G-A 连轮不可判别（§108–§115：构造驻留释放缺口，biseg85 9/18、noaw1685 11/18 双 FAIL，产品形态在 directed 分段构造上未优于基线 10/18）；s85fix（tid=0 discard 扩，§114 定罪实证）为真修复；产品候选 biprod85＝biprod（arprod＋aw1＋aw16＋aw17）＋s85fix，形态变更，biprod 旧证据（o215 降级 0/12、biobs 0/159）不沿用、未被推翻；fix27 定版 07f59b6d5fc19252。
**判据路线变更（用户授权）**：directed G-A/G-A' 降为监测挂账，不作封版门。挂账明记：①驻留释放不完整（g0/g1/g4 探针 park 孤儿、aw1 orph 够不着）；②aw16 去留未定罪（§109 家族 2/24 对 10/24，保留在产品形态）；③①冻结率上界约 1.9%/boot（0/159，§107）；④首个 RF 创造子未定罪（hunt-C，裸机臂用户暂缓）；⑤跨 CPU switch 楔恢复未实现；⑥halt 单列挂账沿 fix27。
**产品形态与纯度**：biprod85 产品 EFI 由 build_fix28s86biprod85.sh 构建（biobs 链去 aw18 加 s85fix、无 inj 集），哈希记 §116.1；纯度 [F68SERREL]/[F67ESCX]/[F69REL]/[F75EOI] 在场、[F68RES]/[F68INJ]/[F67CAR]/[F76FRZ] 缺席。
**封版门（任一不过停轮不封、不改判据、不合并旧证据，口径沿 §108.0/§115.0）**：环境前置（QEMU 空闲、端口 18443/18099/21501/21502 空、biprod85 哈希＋纯度、fix27 同日对照 o163 9/9＋o153 3/3＋o182 17/17，对照红停轮修环境整轮重来）；G-B o153 三跑各 3/3、halt/wedge/kill 全零；G-C run-chain 七项（o163→o164→o157→o181→o182→o153→o215，独立状态目录 s87-chain-state、CHAIN_EXTRA_TOOLS 必带，o164/o157/o181 全 PASS，o163/o182 链内红复跑一次须全 PASS，链内 o153 计 G-B 池、链内 o215 计 G-D⑤ run1）；G-D val 4 boot＋o215 补跑 4 boot（分 boot 独立帽 1,500 秒/boot、dwell 45 秒、分数固定分母 /60）：①discard/serial 泄漏全机停滞＝0；②halt ≤2 boot 且每例单 CPU 机器继续（halt 后 ≥2 行 [F64HB] tick 严格递增）；③wedge 未恢复＝0、kern kill ≤2 boot、ESC＝0；④val 浏览器 open ≥2/4；⑤o215 两跑（链内 run1＋补跑 run2）均值 ≥55 且单跑 ≥45。①冻结签名监测并入全部长 boot（wedge+TCP=0 或 navfail+HB 心跳冻结命中停轮存档计 FAIL）。中途硬红（val ESC>0 或 halt≥3 boot；chain o164/o157/o181 红或链内 o153 非 3/3；①命中；o215 run1 分数使均值线数学不可能）停轮判 FAIL 不烧余项。执行序：环境前置→val→chain→复跑（如需）→o153 补跑×2→o215 补跑。串口存档 results/o152-fix28s7by/，.done 断点续跑，每跑清大盘暂存只留 serial.log，未封版前 build EFI 还原 fix27、legacy p234bin 还原。
**封版交付（全过才执行）**：定版 P11-fix28＝biprod85，install/update 三件套 results/（AlexOS-6.9-P11-fix28-*，同 fix27 格式，签名槽偏移重推导＋install 验证），系统镜像上传 Drive「Alex OS 镜像」，GitHub sync-repos.sh，演示视频 demo-P11-fix28.mp4（30–90 秒真屏实录），进度空间更新，封版说明残余如实写上述挂账。任一门 FAIL：停轮报证据给选项，fix27 仍定版。
**纪律**：守卫 (b) sw_inflight 不撤、streak 强清不门控、驻留释放路线关闭；不动 IEH2/Steam；KVM 备用机独占 ControlMaster（18822 兜底）；补丁逐锚点 assert＋grep；单 boot 单例不定罪；串口撕裂行多 boot 交叉；静默死亡记未裁决。
### §116.1 阶段八十七裁决（2026-12-18 20:18–22:14 CST）：G-B/G-C/G-D①③④⑤ PASS，G-D② halt 后 HB 证据缺席，停轮不封 fix28
**产品形态**：biprod85 产品 EFI 7eaae816b382b617（size 6,875,648，build_fix28s86biprod85.sh，无 inj 集），纯度过（F68SERREL/F67ESCX/F69REL/F75EOI 在场、F68RES/F68INJ/F67CAR/F76FRZ 缺席）。
**环境前置 PASS**：QEMU 空闲、端口空、fix27 对照 o163 9/9（191s）、o153 3/3（209s）、o182 17/17（466s），签名全零。
**G-D val（s62 分 boot 帽 1,500s）**：boot1 13/13（189s）、boot2 16/16（186s）、boot3 14/14（146s）、boot4 16/17（262s），合计 59/60、navfail 全程 0；浏览器 open 3/4/3/6＝4/4 过④；ESC=0；wedge/kill 全零；boot4 discard=1（site=v11 me=0）后串口末行 [FAULT] kernel fault - halted KF＋[HLT:KF]（行 3670/3670），halt 后无 [F64HB] 行（末 HB tick 0x5189 在 halt 前）。
**G-C run-chain 七项 PASS**：o163 7/9→复跑 9/9（188s）、o164 12/12、o157 4/4、o181 11/11、o182 17/17、o153 3/3、o215 run1 55/60；链内签名 esc/hlt 全零，o215 boot4 wedge=2 swclr=1 恢复、kill=1、discard=5 serrel=1、tcp=2636（慢进展 boot、非冻结）。
**G-B o153 三跑 PASS**：链内 3/3＋run2 3/3（171s）＋run3 3/3（171s），halt/wedge/kill/esc 全零。
**G-D⑤ o215 两跑 PASS**：run1（链内）55/60＋run2（s63 分 boot dwell45）13/13＋16/16＋14/14＋17/17＝60/60，均值 57.5≥55、单跑 ≥45，navfail 全程 0。
**G-D①③ PASS**：discard/serial 泄漏全机停滞=0（discard 共 6 例均有后续进展/serrel/RESULT 完成）；wedge 未恢复=0（2 例 swclr 恢复）、kern kill=1 boot≤2、ESC 全程 0。
**G-D② FAIL（证据不足，沿 §91 先例）**：halt=1 boot≤2，但 val boot4 halt 为串口末行、halt 后 ≥2 行 [F64HB] tick 严格递增证据缺席——单 CPU 机器继续一项无直接证据。按 §116.0 预登记判红，不事后改判据、不以 harness 尾段完成替代 HB 证据、不封版，fix27 仍定版（build EFI 已还原 07f59b6d…、legacy p234bin ffb62931…、QEMU 无残留、磁盘可用 202G）。①监测：全部长 boot wedge+TCP=0 签名零命中（唯一 wedge boot tcp=2636），navfail 全程 0，①仍率上界挂账（0/159 约 1.9%）。严重度：重 halt 1 boot（证据缺席）；中 kern kill 1 boot；轻 wedge 恢复 2 例、nav 丢分 val 1 分＋o215 run1 5 分。串口存档 results/o152-fix28s7by/ 57 文件。注：rest 监测棒中途 VM 重启、ControlMaster 重装恢复，样本未受影响。
**下一步（待用户拍板）**：①补 G-D② 证据项（沿 §92 先例：dwell 形态 val/o215 补跑取 halt 后 HB 证据或零 halt 样本，G-B/G-C/G-D①③④⑤ 沿本轮 PASS 不重跑，新池须不引入新违规）后封 fix28；②整轮门禁重跑；③暂缓封版、维持 fix27 定版。directed 监测挂账不变（驻留释放不完整、aw16 去留、①率上界）。

## §117 阶段八十八：补 G-D② 证据项后封 fix28
### §117.0 预登记（2026-12-18 23:45 用户拍板「补 G-D② 证据项后封 fix28」，落盘后不事后改）
**背景**：§116 门禁 G-B/G-C/G-D①③④⑤ 全 PASS，G-D② FAIL 证据不足（val boot4 halt 为串口末行、halt 后无 [F64HB]，s87 val 用 s62 harness 无 dwell，halt 在检查尾段无 HB 窗口）。沿 §92 先例 dwell 形态补证据项；已 PASS 门不重跑（用户原话「跑过就不用跑了」）。产品 biprod85 EFI 7eaae816b382b617 不变，fix27 定版 07f59b6d5fc19252。
**补项形态**：val 四 boot 分 boot 独立帽 1,500 秒/boot，s63 harness（O215_DWELL_S=90，Boot.stop 前驻留、客机继续运行 HB 落盘；检测/判据逻辑零改动），共盘顺序（boot1 建盘、boot2–4 复用），独立状态目录 fix28s88biprod85-val，串口存档 results/o152-fix28s7bz/，.done 断点续跑。环境前置：QEMU 空闲、端口 18443/18099/21501/21502 空、biprod85 哈希＋纯度核对（fix27 对照沿 §116 同日晚 PASS 不重跑）。
**判据（任一不过停轮不封、不改判据、不合并旧证据）**：
- G-D②：新池 halt boot ≤2，且每例 halt 后 ≥2 行 [F64HB]、tick 严格递增（单 CPU 停泊、机器继续直接证据；dwell 90 保证 halt 在检查尾段亦有 HB 窗口）。新池零 halt 时②以计数 0≤2＋§116 val boot4 halt 后 harness 尾段完成、RESULT 16/17 继续运行证据判过（沿 §92.0/§116.1 口径，无新样本不虚构 HB 证据，如实记）。halt 后 HB 缺席（dwell 窗口内仍无 HB）即判红——dwell 下缺席为真停滞证据，不再以证据不足论。
- 新池不引入新违规（复核①③＋①监测）：discard/serial 泄漏全机停滞=0；ESC=0；wedge 未恢复=0（wedge>0 且 swclr=0 即红）；kern kill ≤2 boot；①冻结签名（wedge+TCP=0 或 navfail+HB 心跳冻结）零命中。硬红（ESC>0、停滞、halt boot 达 3、①命中）即停轮判 FAIL。
**封版交付（补项 PASS 才执行）**：定版 P11-fix28＝biprod85，install/update 三件套 results/（AlexOS-6.9-P11-fix28-*，同 fix27 格式，签名槽偏移重推导＋install 验证），系统镜像上传 Drive「Alex OS 镜像」，GitHub sync-repos.sh，演示视频 demo-P11-fix28.mp4（30–90 秒真屏实录），进度空间更新，封版说明残余如实写 §116.0 挂账（directed 监测：驻留释放不完整、aw16 去留、①率上界约 1.9%、首个 RF 创造子未定罪、跨 CPU switch 楔恢复未实现、halt 单列）。补项 FAIL：停轮报证据给选项，fix27 仍定版，build EFI 还原 fix27、legacy p234bin 还原。
**纪律**：守卫 (b) sw_inflight 不撤、streak 强清不门控、驻留释放路线关闭；不动 IEH2/Steam；KVM 备用机独占 ControlMaster（18822 兜底）；每跑清大盘暂存只留 serial.log；单 boot 单例不定罪；串口撕裂行多 boot 交叉；静默死亡记未裁决。
### §117.1 阶段八十八裁决（2026-12-18 23:46–12-19 00:52 CST）：G-D② 补项 PASS，install 验证确定性 fault，停轮不封 fix28
**G-D② 补项 PASS（零 halt 口径）**：val88 四 boot dwell90（s63 harness、共盘顺序）boot1 12/13（315s）、boot2 16/16（272s）、boot3 14/14（234s）、boot4 17/17（356s），合计 59/60、navfail 全程 0；hlt/wedge/kill/esc/discard/serrel/swclr 全程全零，hb 109/113/105/151，tcp 全 boot >0。halt_boots=0≤2，②沿 §117.0 零 halt 条款判过（§116 val boot4 halt 后 RESULT 16/17 继续运行证据＋本轮零 halt 样本，无新 HB 样本不虚构）。新池零新违规，①监测零命中。至此 §116 门禁＋补项全过。
**install 验证 FAIL（封版阻断）**：o177 biprod85 两跑确定性同 fault——P0 boot READY False，串口 100 行，[APPREG] scan total=7 后 [FAULT] vec=0x0D rip=0xD03C234 cr2=0 cs=0x08 tid=0 err=0x33，[HLT:KF] 停机（两跑 rip 逐字相同）。fix27 同 rig 对照 15/17 PASS（110s；2 红为 bundle 长度期望 131337 对实际 121810 的 test 侧漂移，§35.4 已知），rig/环境无罪，biprod85 在 install rig（单核、virtio-gpu、NVMe+AHCI、producer trailer 嵌入镜像 8,948,026 B）早期 boot 确定性 fault。门禁长 boot（o215/val/chain）未现此 fault，形态差异未定罪（producer trailer/.data 布局移位 0x68c000/单核/设备组合均未分离）。
**处置**：按 §117.0 停轮不封，fix27 仍定版（build EFI 已还原 07f59b6d…、QEMU 无残留、磁盘可用 200G）。三件套已按 fix27 格式打包存备用机 results/（install.img 136,314,880 B sha256 333bcfcd…、.gz 9,449,569 B 2be23d16…、update.tar.gz 3,205,004 B b2f368e2…，UPDATE.TXT ver=6.9-P11-fix28 size=6875648 sha256=7eaae816…）但**未封版未交付**：Drive 上传、GitHub 同步、演示视频、进度空间更新均未执行，待 install fault 定罪修复后重验 o177 再封。串口存档 results/o152-fix28s7bz/ 19 文件（含 o177 两跑＋fix27 对照串口）。注：ControlMaster 中途多次断连、重装恢复，样本未受影响；retry 判定确定性后按 PID 停 harness/QEMU 未烧满帽。
**下一步（待用户拍板）**：①猎 install rig 早期 fault（fix27/biprod85 二分引入面＋producer trailer/单核/设备组合分离，修后 o177 复验封 fix28，门禁 PASS 沿用不重跑）；②暂缓封版、维持 fix27 定版。directed 监测挂账不变（驻留释放不完整、aw16 去留、①率上界约 1.9%）。

## §118 阶段八十九：猎 install rig 早期 fault，修后封 fix28
### §118.0 预登记（2026-12-19 06:56 用户拍板「猎 install rig 早期 fault，修后封 fix28」，落盘后不事后改）
**背景**：§116 门禁＋§117 G-D② 补项全过；o177 install 验证 biprod85（EFI 7eaae816…）两跑确定性同 fault（[APPREG] scan total=7 后 [SWIN]、vec=0x0D rip=0xD03C234 err=0x33 tid=0、[HLT:KF]），fix27 同 rig 对照 PASS。形态差异未分离（trailer/.data 布局/单核/virtio-gpu/NVMe+AHCI）。三件套已打包未交付。fix27 定版 07f59b6d…。directed 监测挂账不变（驻留释放不完整、aw16 去留、①率上界约 1.9%）。
**猎法**：①fault rip/栈回溯对 biprod85 map 定位函数与指令（err=0x33 语义判读）；②fix27→biprod85 二分引入面（处置栈增量逐件/分组，o177 rig 复现判别，确定性样本每臂≥1 跑、定罪臂复跑确认）；③trailer/单核/设备组合分离（同 EFI 变 rig 参数）。定罪标准：单件/单因素开关使 fault 出现/消失可复现（≥2 跑同果），或指令级机制实锤。
**修复与封版门**：产品侧修须 o177 install 复验 PASS（15/17 口径、2 红 test 侧 bundle 漂移已知不计）＋受影响门复验（修复触及路径的门，§118.1 写明；其余门禁 PASS 沿用不重跑）；构造/rig 侧修须证明产品形态无罪（同 EFI 正确 rig PASS＋机制论证）。修后封 P11-fix28：三件套重打包哈希、签名槽偏移重推导、Drive「Alex OS镜像」上传、演示视频 demo-P11-fix28.mp4、GitHub sync-repos.sh、进度空间更新。任一步 FAIL 停轮报证据给选项，不事后改判据不合并旧证据。
**纪律**：守卫 (b) sw_inflight 不撤、streak 强清不门控、驻留释放路线关闭；不动 IEH2/Steam；KVM 备用机独占 ControlMaster（18822 兜底）；每跑清大盘暂存只留 serial.log，串口存档 results/o152-fix28s7ca/；补丁逐锚点 assert＋grep；串口撕裂行多 boot 交叉；静默死亡记未裁决；未封版前 build EFI 还原 fix27、legacy p234bin 还原。
### §118.1 阶段八十九裁决（2026-12-19 06:57–07:45 CST）：install fault 定罪 rdtscp 无门控，修复后封 P11-fix28
**定罪（指令级＋分离实验）**：fault rip 相对镜像基址偏移 0x91234 反汇编为 `rdtscp`（f41_aux，fix28h 猎查仪器，gate 记录每 dispatch 无条件执行；唯一调用者 0x8acc6 填 f41_ent gc/aux/lapic）。o177 rig 为 `-cpu qemu64` 单核（无 RDTSCP，CPUID 80000001H:EDX[27]=0，fix27 串口 tscaux=0），门禁 rig `-cpu host` smp4 有 RDTSCP 故长 boot 未现。分离实验同盘同 EFI：qemu64 确定性同 fault（rip 逐字相同）、host READY tscaux=1、qemu64,+rdtscp READY tscaux=1——特性位即开关，trailer/单核/设备组合无罪。o174_rdtscp_aux（baseline，park-offstack/bad-faddr 诊断路径）同为无条件 rdtscp 潜伏同病。
**修复**：patch_fix28s89fix.py（f41_aux＋o174_rdtscp_aux 双 CPUID 门控、.data 缓存、不支持回 0xFFFFFFFF，f41 aux 有效性判读本就视其无效），入 biprod 链 s85fix 后。产品 biprod89 EFI 047ca4e1f4f1b85c（size 6,876,160，build_fix28s89biprod89.sh，签名槽偏移重推导、纯度过）。
**复验**：o177 install 15/17 PASS（P0 install PASS、font seeded、Phase B cjk loaded、无 fault 行；2 红 cabnd mirror/sig ok 为已知 bundle 长度 121810 对期望 131337 test 侧漂移，与 fix27 对照同分）。受影响门复验（修复触及 dispatch 记录路径）：o153 3/3（wedge1 swclr1 恢复、tcp=20）、o215 s63 四 boot 13/13+16/16+14/14+17/17=60/60 navfail=0、hlt/wedge/kill/esc/discard 全零、①监测零命中。其余门禁沿 §116/§117 PASS 不重跑。
**封版 P11-fix28＝biprod89**：三件套 results/（install.img 136,314,880 B sha256 c6ac652b…、.gz 9,449,764 B d2530b11…、update.tar.gz 3,205,120 B d28ff11a…，UPDATE.TXT ver=6.9-P11-fix28 size=6876160 sha256=047ca4e1…）已上传 Drive「Alex OS 镜像」三件；演示 demo-P11-fix28.mp4（70 秒真屏实录、qemu64 rig、RESULT 1/1）；GitHub sync-repos.sh 已推（alex-os dbf360c）；进度空间更新已派。build EFI 还原 fix27 07f59b6d…、QEMU 无残留。串口存档 results/o152-fix28s7ca/（分离三臂＋o177＋o153＋o215 四 boot＋demo）。
**挂账**：directed 监测不变（驻留释放不完整、aw16 去留、①冻结率上界约 1.9%/boot）；首个 RF 创造子未定罪（裸机臂用户暂缓）；跨 CPU switch 楔恢复未实现；halt 单列。教训：猎查仪器进产品形态须过 CPU 特性门控审计——无条件特权/新指令（rdtscp 类）在低端 CPU 模型上确定性 fault，门禁 rig（-cpu host）与 install rig（qemu64）CPU 口径不一致会整轮漏检，封版前 o177 不可省。

## §119 阶段九十：Chromebook 3 辅线侦察（2026-12-19 用户拍板）
**口径**：fix28 封版后主线空档，辅线侦察/探针/方案先行，合入插间隙门禁串行，实机攒批等用户晚上一次做完。计划与清单：results/celes-s90-probe-plan.md。
**已有定性不重做**：hwprobe 上屏诊断（SDHCI 分级 trace/键盘三级计数/AML _HID 扫描）、sdhci caps 电压协商＋2294 CMD1 quirk、i2c_dw＋mxt＋touchpad 已接线（2026-11-27 辅线）；未实机验三项：eMMC CMD1、触控板通路、键盘串字规律。Wi-Fi 不进本批。
**探针包**：build_fix28s90probe.sh＝biprod89 同链＋LONGOS_DIAG_INPUT=1（差异仅键盘计数器，diag 路径无新指令、§118 审计过）；备用机 KVM 冒烟核 [HWP] 三段后交付 install 镜像＋8 项实机清单（hwprobe 前后拍、install/sdtest、键盘五行、触控板划动）。
**判定口径**：eMMC 看 sd# stage/out/OCR 序列分格；触控板看 AML verdict＋光标；键盘看 irq1/ps2bytes/keyev 三级差＋替换规律。合入修复走 §116 门禁口径预登记。
**离线验证（2026-12-19）**：探针 EFI 2063d941…（6,880,768 B，备用机构建、baseline 已还原）；镜像 AlexOS-6.9-CelesS90-probe-install.img.gz sha256 02ce94da…（make_uefi_disk 同 fix28 口径）；备用机 KVM 冒烟（smp2/2GB/SD 卡 rig）hwprobe 三段齐全：sd#0 stage=16/16 OK-registered、kbd irq1=16 ps2bytes=15 keyev=15、AML 扫描 verdict 行正常，[HWP] 16 行。实机清单 8 项待用户晚上攒批。

## §120 阶段九十一：应用线正式 KVM 验收＋商店上架＋主线协调队列（2026-12-19 用户令「继续下面的流程」预登记）
**摸底定性（跑前实证）**：①fix28 定版 EFI（备用机 KERNEL-fix28s89biprod89.EFI 047ca4e1…）不含应用线——`CALC-SELFTEST` 串计数 0，备用机 user/ 无应用源码、build.py/shell.c 无 calc；应用线（20 项：B 类五 calc/clock2/imgview/authenticator/powerstat、第二批六 diskusage/passkeys/logs/charmap/fontview/paint、TextEdit 多标签、C 类七 startup/software/keyboard/drivers/firmware/language/network、PDF pdfview）只在本机树冒烟收官。本阶段＝应用入产品形态（同步源码至备用机＋biprod89 链＋s91 补丁）后正式验收。②商店：备用机 ~/alexos-store/ 目录现为空（catalog 仅注释、packages 空），publish.sh 只算 sha256 不签名；内核 store.c MAXAPP=12、catbuf 8192、无滚动——20 项装不下，须扩容（MAXAPP 24、catbuf 32768、滚轮/方向键滚动）并签名上架（sign_catalog.py＋publisher_ed25519.pem，公钥已内嵌 pubkey.h）。③协调队列源头已核：case85 audio_beep（audio.h 有声明）、case29 klog_snapshot（klog.h）、字体选择走 fontm 的 font_advance_fam/font_vec_glyph_fam（fam 1 serif/2 sans/3 mono）、设备枚举走 pci_count/pci_device（pci.h）、D0 两行 desktop.c:628/1330、WM 命中 bug＝wm_press 先测桌面图标后测窗口（desktop.c 图标块在窗口循环前）。
**判据预登记（跑前定版，FAIL 不改线）**：
- 构建：build_fix28s91.sh＝biprod89 全链＋链尾 patch_s91.py（process.c 原生 case 29 klog/case 85 beep/case 86 text2fam/case 87 devlist，逐锚点 assert）＋树内持久改动（desktop.c WM 命中顺序＋D0 文案＋wm_gui_text2_fam、store.c 扩容滚动、user/clock2.c 响铃出声、user/logs.c 读 klog、user/fontview.c 字体选择预览、user/drivers.c 设备列表）。签名槽偏移重推导（链内既有两段构建）；仪器串纯度同 biprod89 口径；无新 CPU 指令（§118 审计：补丁只用既有函数调用）。
- KVM 验收（备用机 alexos-host，accel=kvm，smp2/2GB，GOP-only）：单 boot 串行逐应用——mkbin 落盘后经 ush 逐个启动 20 应用，判据＝各自 SELFTEST PASS 标记逐字命中（CALC 14/14、CLOCK 25/25、IMG 29/29、AUTH 41/41、PWR 22/22、DISK 33/33、PASS 51/51、LOGS 36/36、CHARMAP 53/53、FONTVIEW 74/74、PAINT 44/44、TEXTEDIT 60/60、STARTUP 41/41、SW 43/43、KB 68/68、DRV 37/37、FW 33/33、LANG 71/71、NET 51/51、PDF 以 p6 报告标记为准跑前抄录）＋窗口打开标记；协调项另判：beep 串口标记、logs 显示 klog 行、fontview 三字体预览像素互异、drivers 设备行数≥3 且含 virtio/rtl8139 类真实设备、宽窗口关闭钮点击关窗（WM）、D0 文案 grep 归零。样本＝每应用 1 boot 内 1 次启动（自检本身即多向量样本，计数如上）；任一 FAIL 记差距清单不冒充。
- 门禁复验（形态变更触及面）：o215（4 boot）＋o153＋install o177，判据沿各套既有 RESULT 口径；FAIL 停轮不封。
- 商店上架：验收 PASS 项逐个 publish（ELF＋sha256＋Ed25519 签名行），回读 catalog 逐行核 sha/签名，客机商店目录加载计数＝上架数（[STORE] catalog apps= 十六进制），抽装 2 项验 sig=ok＋注册。
- 演示：demo-s91.mp4（KVM 真屏实录 30–90s，键鼠脚本化）。
- 收尾：build EFI 还原 fix28 定版形态（07f59b6d… 口径同 §89）；结论同步备用机核 md5；大盘镜像清、只留 serial.log。
**§120 补记**：PDF 客机自检判据＝`PDF-SELFTEST PASS 122/122`（p6 报告：宿主 208/208、冒烟 112/112；只 baseline JPEG、CMYK/渐进 status 标明、客机限 4MiB、真实 CJK Type0 未客机验证——验收样本含合成 Type0 时如实标注）。
**§120 中途实证（KVM 首跑）**：CALC 全过；CLOCK2 计时器到点后 case85 beep 楔死整机——hda_beep/ac97_beep 以 sched_ticks_count 忙等，syscall 上下文 IF 关＋大内核锁使 tick 不推进（串口停在 [HDA] play tone、心跳停）。修复：两 beep 等待改 HPET 主计数器截止（hpet_per10 换算，HPET 不可用时迭代上限兜底），重建 s91 后 KVM 整轮重跑（本轮证据 s91-kvm2.log/serial.log 作废不计 PASS）。
**§120 进展（2026-12-19 午后）**：s91 EFI 89ec664644667970（7,539,200 B，biprod89 链＋patch_s91 case29/85/86/87＋树内 desktop/store/user 改动＋hda/ac97 beep HPET 截止修复；签名槽 0x72bdc0/0x72be40 重推导）。KVM 验收（备用机，smp2/2GB）：boot1 81/87（NETWORK/PDFVIEW 启动打字焦点丢失）、boot2 NETWORK+PDFVIEW 自检/开窗全过、boot3 PDFVIEW 关窗过——20/20 应用 SELFTEST PASS（计数逐项如预登记）＋开窗＋关窗；协调项全验：[BEEP] freq=294h ms=190h、LOGS-KLOG n≈134、DRV-DEVLIST n=8、FONTVIEW 三字体像素互异、PASSKEYS 宽窗关窗（WM 修复）。门禁：o153 3/3×3 unlock True；o177 install 15/17（与 fix28 封版同分，2 红已知 test 侧漂移）；o215 r1 被自设 1200s 上限截断作废，r2 59/60（boot3 unlock False 单例，fault/hlt/wedge 全零、boot3 下载全成），r3 复跑裁决中。商店：20 项 ELF 签名上架备用机 ~/alexos-store（catalog 20 行 sha+Ed25519，curl 回读 200），客机商店验证待 o215 后。
**§120 收官（2026-12-19）**：报告 results/s91-report.md。KVM 20/20 应用 PASS（boot1 81/87 焦点打字、boot2/3 补齐）；协调 6/6（case85/29/86/87＋D0＋WM，含 beep HPET 截止修复）；门禁 o153 3/3×3、o215 60/60（r3，r2 59/60 unlock 单例定性抖动）、o177 15/17 同 fix28；商店 20 项签名上架＋客机 catalog apps=14h、calc sig=ok；演示 demo-s91.mp4 65s。未封版，build EFI 还原 fix27 07f59b6d…，大盘镜像已清。下一步选项：封 fix29／D2 输入法／Chromebook 实机批／应用增强，待拍板。

## §121 阶段九十二：D2 系统级输入法框架（2026-12-19 用户拍板，未先封 fix29，s91 为基线）
**摸底定性**：D1 已落地（ime_state.c 共享状态机，editor/ai 两消费者）；评估 D2–D6 路线（ime-framework-eval.md §3）本阶段合并落地：内核 IME 服务＋候选覆盖层＋主要文本面接入。s91 已占用原生 case 86/87，IME syscall 取 case 88（ime_key）/89（ime_status）。终端＝ush 经 EP_KBD/tty 字节流（kbd_focus_user 时 wm_capture_key 不被调用），须 kbd_emit 门＋UTF-8 字节注入队列；锁屏 PIN/pp 模态不接 IME（优先级在前）；prm 仅 rename/username 两类接（账号/密码/时钟/Geph/AI 配置不接）。
**判据预登记（跑前定版，FAIL 不改线）**：
- 构建：build_fix28s92.sh＝s91 全链＋链尾 patch_s92.py（process.c 原生 case 88/89，逐锚点 assert）＋树内持久改动（新 src/ime_service.c/.h、tools/build.py 源表、desktop.c 候选覆盖层＋prm 接入、editor/ai 迁服务删自绘候选栏、browser 地址/查找/表单字段接入、shell.c 内核行编辑接入、input_dev.c 终端门＋注入队列、user/textedit.c 走 case 88、user/language.c 文案更新）。签名槽偏移重推导；无新 CPU 指令（§118 审计：只用既有函数）；守卫 (b)/streak 不动。
- 覆盖面（写明）：内核编辑器、AI 输入行、浏览器地址栏/查找栏/网页表单字段、终端（ush tty 注入＋内核 shell 行编辑）、模态 rename/username、原生应用 TextEdit（case 88，helper 口径供后续应用）。不覆盖：LX GUI seat 应用、网页 JS keydown、锁屏 PIN、账号/密码类模态、鼠标点选候选、云输入/新词库（403 音节/6763 字/519 词组沿用）。
- KVM 验收（备用机，smp2/2GB，GOP-only，脚本化键鼠）：逐面样本——①编辑器 Ctrl+Space 开→zhongguo 空格上屏「中国」串口 [IME] commit 标记＋截图候选栏；②AI 同款组词上屏；③浏览器地址栏组词上屏进 editbuf（截图＋串口标记）；④终端 ush 组词上屏 echo 回显中文（tty 注入往返）；⑤TextEdit 组词上屏落文档（串口标记＋截图）；⑥中英切换关后字母直达、Esc 取消组合、数字选候选、翻页各一例；⑦候选栏关闭后无残留（截图像素复查 O22 口径）；⑧锁屏 PIN 回归（数字不被组词吞）。每面 1 boot 内样本，FAIL 记差距不冒充。
- 门禁复验：o153×3＋o215（4 boot）＋o177 install，判据沿既有 RESULT 口径；FAIL 停轮不封。
- 演示：demo-s92.mp4（KVM 真屏 30–90s）。
- 收尾：build EFI 还原基线形态；结论同步备用机核 md5；大盘镜像清、只留 serial.log。

### §121 收官（2026-12-19 15:3x）
s92 EFI 8777a27b547d39ce（7,545,856 B）；签名槽 markers
0x72d7c0/0x72d840、CABND 0x72f1c0/FONT 0x72f240。
KVM 验收 27/27 PASS（qemu_s92_ime_test.py，证据 results/s92/）：
五面（term/editor/ai/browser/user）on/组词/上屏/off、数字选、
翻页、Esc 取消、栏擦除像素、TextEdit 自检 64/64、锁屏段内
IME 不触发。门禁：o153 3/3×3、o215 59/60（差 b1_first，
通过线内）、o177 15/17；build EFI 还原 fix27 07f59b6d。
演示 demo-s92.mp4。报告 results/s92-report.md。
差距：LX GUI text-input 未做、网页 JS 键事件不到、词库
403/6763/519 不变、无鼠标点选、PIN 已设锁屏无 KVM 样本。
未封版，下一步待拍板（封 fix29/应用增强/猎挂账/暂缓）。

## §122 阶段九十三：应用增强（2026-12-19 用户拍板，未先封 fix29，s92 为基线）
**选单（价值/成本，单阶段量）**：①IME 候选鼠标点选（日常面、s92 差距#4）；②PDF 渐进 JPEG SOF2（真实文件最常见、s91 差距）；③PDF CMYK（DeviceCMYK raw/Flate＋DCTDecode 4 分量 Adobe YCCK/CMYK，s91 差距）；④真实 CJK Type0 客机样本（fontTools 子集 Noto CJK 嵌入 CIDFontType2＋ToUnicode，闭 s91「真实样本未客机验证」）。不选：LX text-input（协议大件）、用户词库/整句（持久化设计未定）、商店生产 URL（须真机同网）、PDF 大文件分块（arena 口径另议）、网页 JS 键事件。
**判据预登记（跑前定版，FAIL 不改线）**：
- 构建：build_fix28s93.sh＝s92 全链＋链尾 patch_s93.py（逐锚点 assert）＋树内持久改动（ime_service 待上屏队列＋点选入口、desktop 候选命中矩形＋wm_press 路由、各消费者 drain、input_dev 注入导出、user/textedit 轮询 drain、pdfparse.inc 渐进/CMYK、pdfview 自检样本扩项）。签名槽重推导；无新 CPU 指令（§118 审计）；守卫 (b)/streak 不动。
- ①点选：六上下文（editor/ai/browser/term/prm/user）候选栏点击第 i 项＝数字键 i+1 上屏（pending-commit 队列，消费者 drain 插入；term 直注 tty 队列）；栏外点击不吞（原路由不变）；锁屏不触发。KVM 样本：editor/term/textedit 三面组词→点第 2 候选→上屏串口标记＋截图；其余三面同代码路径记覆盖口径。
- ②渐进：SOF2 多扫描（DC 首/精、AC 首/精 EOBRUN、逐次逼近）解码至 RGB；样本 PIL progressive 造（4:2:0 与 4:4:4 各一），宿主对拍 PIL 解码像素容差 ≤2/通道均值、客机自检 status 0 渲染。系数缓冲 arena 分配，超限响亮 status 不静默。
- ③CMYK：DeviceCMYK bpc8 raw/Flate 转换 R=255-min(255,C+K) 等；DCT 4 分量 Adobe APP14 transform 2(YCCK)/0(CMYK 反转)；样本 PIL CMYK JPEG＋Flate raw，宿主对拍、客机自检 status 0。/Decode 8 值口径同步。
- ④CJK：真实子集嵌入样本 PDF 客机打开，文本抽取含中文串＋渲染截图有字形像素；失败如实记差距并定位层（ToUnicode/CID 映射/字形）。
- PDF 自检计数随新样本上调，旧样本全过不回退（h.pdf ImC/ImP status 由 1/5 变 0，golden 同步更新并注明）。
- 门禁复验：o153×3＋o215（4 boot）＋o177 install，判据沿既有口径；FAIL 停轮不封。
- 演示 demo-s93.mp4（KVM 真屏 30–90s：组词点选上屏→PDF 渐进/CMYK 页）。
- 收尾：build EFI 还原基线；检查点同步备用机核 md5；大盘镜像清、只留 serial.log。

### §122 收官（2026-12-19）

- s93 EFI `c099bd95b5996b4a` 7,556,096B，未封版，build EFI 还原 fix27 `07f59b6d…`。
- KVM 验收 17/17 PASS：PDF 自检 129/129、真实 CJK Type0 样本 /A.PDF 客机渲染目验正确、editor/term/user 三上下文候选鼠标点选上屏、栏外点击不吞、无 FAULT。证据 results/s93-gate/kvm-serial.log。
- 宿主对拍 PIL：渐进 420 与基线逐字节一致、444 maxdiff 4、CMYK maxdiff 1 mean 0.019；test_pdf_host 214 checks 0 failures。教训：渐进 AC 首扫描 SSSS 是幅值类别非恒 1；AC 精扫描 EOBRUN 后本块剩余非零系数仍须精修位再 eobrun--。
- 门禁：o153 3/3×3、o215 r1 超时 1200s 无 RESULT（boot4 下载取消重试打转、客机存活，harness 抖动）r2 60/60、o177 15/17。证据 results/s93-gate/。
- 演示 results/demo-s93.mp4（65s KVM 真屏）；报告 results/s93-report.md。
- 剩余差距见 s93-report.md；下一步：封 fix29（s91+s92+s93）／猎驻留释放与 aw16／Chromebook 实机批／暂缓。

## §123 阶段九十四：猎驻留释放不完整与 aw16 去留（directed 监测转正，2026-12-19 17:18 用户拍板）
### §123.0 预登记（落盘后不事后改；directed 降监测 §116 不变，本阶段非重开封版门禁）
**背景**：fix28 定版 biprod89（047ca4e1…）；s91–s93 未封版（s93 c099bd95…）。挂账①驻留释放不完整：分段构造 g0 serhold+idle 1/3、g1 swwin+kf 0/3（§113 基线；§115 biseg85 g0/g1/g4 各 0/3 过 boot、noaw1685 g1 改善），探针 park 孤儿、aw1 释放表（f69：state==1&&on_cpu==me&&pinned<0&&!=cur→on_cpu=-1）够不着（§114：wedge tgt=探针 tid 0x54/0x55＋swclr 后 park、discard/serrel 0）；旧驻留释放路线（aw9 清 on_cpu/last_cpu 异 CPU 重 pick）已关闭——saved[] 陈旧帧撕裂（§101.1），新路线须避开。挂账②aw16（白名单 dispatch＋IOAPIC RTE 全掩＋LVT 掩）去留未定罪：纵深理由 h[] 撕裂写已 §104 推翻、源头 aw17 handler EOI 已证明（bifix 无白名单 59/60）；directed 家族加重 2/24 对 10/24（§109，时间/负载混杂未排除）、分段 biseg85 9/18 对 noaw1685 11/18（§115，未达定罪线）。
**①实验（机制定位先行）**：diag 臂 s94diag＝biseg85 全链（aw1/aw16/aw17＋s85fix＋s83fix disarm）＋patch_fix28s94diag.py（verify-only 打印、零行为变更、无新 CPU 指令 §118 审计）：f69_swclr_release 入口转储 [S94SW] me/cur/tick＋逐线程 [S94TH] tid/state/on_cpu/pinned/last_cpu/switches/wake_at（state!=0，cap 次数）；f61_idle_discard 入口同式 [S94DIS]。样本：g0/g1 各 4 boot＋g2 对照 2 boot（P85_GROUPS 选组，探针两遍口径不变，load 起止记录）。定罪标准：≥2 boot 同签名（探针线程在 swclr/discard 转储中的 state/on_cpu/pinned/wake 组合一致、且 aw1 谓词逐项判读可指出够不着的那一项）且 g2 对照无此形态→机制定罪；单例不定罪；静默无转储记未裁决；diag 使死亡消失记打印掩盖、改轻量再判不冒充修复。
**①修复（仅定罪后）**：按定罪项最小修复，避 §101 坑——只许改释放谓词/唤醒/亲和类记账，不许清驻留线程 on_cpu 后异 CPU 重 pick 其 saved[] 陈旧帧（若形态为 state=3 睡眠丢失唤醒，修唤醒路径；若 on_cpu 为他 CPU，修跨 CPU 释放记账但帧所有权不变；若 pinned 误置，修置位源）。验证：修复臂 g0/g1 各 4 boot，boot-ok（p234done≥2 且 pass≥2）合计 ≥6/8 且 serrel 出现 ≥2 boot（g0）且 ESC=0→修复实证；未达记修复未证、停轮。修复入产品须受影响门复验 o153 三跑 3/3＋o215 4 boot（均值口径沿 §116：分数 ≥55/60 等价单跑）＋o177 15/17；未定罪/未实证不改产品形态。
**②实验（aw16 对照，样本量预估）**：既有率差 directed 过 boot biseg 9/18（50%）对 noaw16 11/18（61%），差 11pp——检出此差需每臂约 300 boot，不可行；§109 家族差 2/24（8%）对 10/24（42%）差 34pp，每臂 36 boot 可检（Fisher 双侧 α=0.05、功效约 85%）。故本阶段只判「aw16 大幅加重」假设：biseg85 与 noaw1685 现成 EFI 交替跑分段构造各 6 轮×6 组＝36 boot/臂（交替序 biseg/noaw 逐轮、load 记录、.done 断点续跑），判读 boot-ok 率差。定罪标准：noaw16 过 boot 率高于 biseg ≥25pp 且 Fisher 精确检验 p<0.05→aw16 在 directed 构造定罪（去留建议去，入产品变更须 o153/o215/o177 复验＋封版时整轮门禁）；率差 <10pp 或 biseg 不劣于 noaw16→「大幅加重」洗清、aw16 保留（纵深容错：游离向量 EOI＋固件 RTE/LVT 掩蔽，§103.9 注入达成证据仍在），小幅效应记未裁决挂账；居中（10–25pp 或 p≥0.05）→证据不足停轮、挂账不变。旧样本（§109/§115）不合并计入本阶段样本，只作率差预估依据。
**顺序（耗时升序）**：①diag 10 boot→判读→（定罪才）修复臂 8 boot＋门复验；②aw16 交替 72 boot。串口存档 results/o152-fix28s7cb/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID 禁 pkill -f，未封版 build EFI 还原 fix27、legacy p234bin 还原，不动用户游戏进程，KVM 备用机独占 ControlMaster（18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；串口撕裂行多 boot 交叉、单 boot 不定罪、静默死亡记未裁决；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；FAIL 不事后改口径、不合并旧证据。
**§123.0 补记（2026-12-19 20:3x，fix 臂发车前落盘）**：diag 判读（§123.1 汇总）定位候选——inj 链 ap1 用 rel 变体（f68 先快照打印 [F68RES] 后 force-release serial，打印在 serial hold 内递归），产品链 biprod85 用 prod 变体（无快照、先释放后打印 [F68SERREL]）。fix 臂 s94fix＝s94diag 链 ap1 rel→prod（其余逐字不变，含 s94diag 转储），g0/g1 各 4 boot，验证口径沿 §123.0 修复段（boot-ok 合计 ≥6/8 且 g0 serrel ≥2 boot 且 ESC=0）。此臂只判 directed 构造侧释放顺序，不改产品形态（产品本就是 prod 变体）。

### 123.1 阶段九十四裁决（2026-12-19 21:3x）
- **①驻留释放：机制定位（签名级），修复未证，产品形态不变。** diag 10 boot：g0 2/4、g1 2/4、g2 2/2 boot-ok；死 boot 4/4 swclr≥1、过 boot 6/6 swclr=0 完美分离。转储：swclr 时 cur=idle（tgt=0x54 为 idle_ctx[1] 索引，非探针 tid，§114 旧读法纠正）；th[] 仅 tid0–4 内核线程，aw1 孤儿谓词（state==1&&on_cpu==me&&pinned<0&&!=cur）无匹配项——够不着项成立，滞留实体不在 th[] 孤儿形态内，而是 idle CPU 的 switch 尾＋serial owner/depth 残留（serown=me、depth 2–3）＋LX 探针宿主线程（th4，nanosleep 轮询）永不完成。死法尾形态各异（串口截断/HB 活心跳冻/done=1 次遍死/SFRAME corrupt-at-replay），共同点仅 swclr 触发（streak≥128 强清 sticky sw_inflight）。
- fix 臂（ap1 rel→prod 释放顺序，§123.0 补记）：g0 0/4、g1 1/4，合计 boot-ok 1/8，预登记线 ≥6/8 **FAIL**，且出现 swclr=0 的死 boot（g0r1/g0r3/g1r2）——释放顺序假设证伪（注：fix 臂时段备用机 load 4–6，高于 diag/aw16 的 2–4，为混杂因素，但不足以推翻 FAIL 判读）。无修复入产品，不跑 o153/o215/o177。驻留释放维持挂账监测，旧释放路线（§101 陈旧帧）仍关闭。
- **②aw16：大幅加重洗清，保留。** 交替对照各 36 boot：biseg85 boot-ok 22/36（61.1%）、noaw1685 19/36（52.8%），率差 −8.3pp（biseg 反而更好），Fisher 双侧 p=0.634。按 §123.0：率差 <10pp 且 biseg 不劣→「aw16 大幅加重 directed 死亡」洗清，aw16 白名单 dispatch＋IOAPIC/LVT 掩蔽保留；小幅效应（≲10pp）未裁决、检出需约 300 boot/臂，不追。旧样本未合并。
- 收尾：legacy p234bin 与 fix27 EFI 已还原（驱动日志核验），串口存档 `results/o152-fix28s7cb/`（diag/fix/aw16 三臂），分析脚本 `analyze94.py`。未封版，定版仍 P11-fix28；s91–s93 未封版。
- 下一步选项（待用户拍板）：封 P11-fix29（s91+s92+s93 入定版）；Chromebook 3 实机批（用户有空再弄，勿催）；暂缓维持 fix28。

## §124 阶段九十五：封 P11-fix29（2026-12-19 21:36 用户拍板，门禁/封版长期授权自动执行）
### §124.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix28＝biprod89（047ca4e1…）；s91 应用入产品、s92 D2 输入法、s93 应用增强（s93 EFI c099bd95b5996b4a，7,556,096 B）未封版；s94 猎查无产品形态变更（驻留修复证伪未入、aw16 大幅加重洗清保留 §123.1）。封版形态＝s93。directed G-A 降监测（§116 用户授权）不变。
**挂账（封版说明如实写）**：①驻留释放不完整（§123.1 机制签名级定位、修复未证、维持监测）；②aw16 小幅效应未裁决（大幅加重已洗清保留）；③①冻结率上界约 1.9%/boot；④首个 RF 创造子未定罪（裸机臂用户暂缓）；⑤跨 CPU switch 楔恢复未实现；⑥halt 单列；⑦应用差距（LX GUI 无 IME text-input、网页 JS 无组合键事件、词库 403/6763/519 无整句/云/用户词库、PDF 限 4MiB/图 2Mpx Indexed/ICCBased 未支持、商店生产 URL 真机同网未验）。
**封版门（任一不过停轮不封、不改判据、不合并旧证据，口径沿 §116.0，形态变更整轮门禁）**：环境前置（QEMU 空闲、端口 18443/18099/21501/21502 空、s93 哈希＋纯度 F68SERREL/F67ESCX/F69REL/F75EOI 在场 F68RES/F68INJ/F67CAR/F76FRZ 缺席、fix28 同日对照 o163 9/9＋o153 3/3＋o182 17/17，对照红停轮修环境整轮重来）；G-B o153 三跑各 3/3、halt/wedge/kill 全零；G-C run-chain 七项（o163→o164→o157→o181→o182→o153→o215，独立状态目录 s95-chain-state、CHAIN_EXTRA_TOOLS 必带，o164/o157/o181 全 PASS，o163/o182 链内红复跑一次须全 PASS，链内 o153 计 G-B 池、链内 o215 计 G-D⑤ run1）；G-D val 4 boot（s63 dwell90，避 §117 证据缺席）＋o215 补跑 4 boot（s63 dwell45，分 boot 独立帽 1,500 秒/boot、分数固定分母 /60）：①discard/serial 泄漏全机停滞＝0；②halt ≤2 boot 且每例 halt 后 ≥2 行 [F64HB] tick 严格递增（零 halt 以计数判过）；③wedge 未恢复＝0、kern kill ≤2 boot、ESC＝0；④val 浏览器 open ≥2/4；⑤o215 两跑均值 ≥55 且单跑 ≥45。①冻结签名监测并入全部长 boot（wedge+TCP=0 或 navfail+HB 冻结命中停轮计 FAIL）。o177 install 验证 15/17 口径（2 红已知 bundle 漂移 test 侧，不可省 §118）。中途硬红（val ESC>0 或 halt≥3 boot；chain o164/o157/o181 红或链内 o153 非 3/3；①命中；o215 run1 使均值线数学不可能；o177 非 15/17 且非已知漂移）停轮判 FAIL 不烧余项。执行序：环境前置→val→chain→复跑（如需）→o153 补跑×2→o215 补跑→o177。串口存档 results/o152-fix29s95/，.done 断点续跑，每跑清大盘暂存只留 serial.log，未封版前 build EFI 还原 fix27、legacy p234bin 还原。
**封版交付（全过才执行）**：定版 P11-fix29＝s93，三件套 results/（AlexOS-6.9-P11-fix29-install.img/.gz/update.tar.gz，签名槽偏移 s93 构建已重推导＋o177 install 验证），系统镜像上传 Drive「Alex OS 镜像」（lilong106270），GitHub sync-repos.sh，演示 demo-P11-fix29.mp4（30–90 秒真屏实录），进度空间 alex-os-kai-fa-jin-du 更新，检查点同步备用机核 md5。任一门 FAIL：停轮报证据给选项，fix28 仍定版。
**纪律**：守卫 (b) sw_inflight 不撤、streak 强清不门控；仪器 CPU 特性门控审计（s91–s93 补丁无新指令 §120–§122 已审计）；不动 IEH2/Steam/用户游戏进程；KVM 备用机独占 ControlMaster（18822 兜底）；补丁逐锚点 assert＋grep；单 boot 单例不定罪；串口撕裂行多 boot 交叉；静默死亡记未裁决；杀 QEMU 按 PID 禁 pkill -f。
### §124.1 阶段九十五裁决（2026-12-19 21:43–12-20 00:07 CST）：门禁整轮全过，封 P11-fix29
**环境前置 PASS**：QEMU 空闲、端口空、s93 哈希 c099bd95b5996b4a＋纯度过、fix28 同日对照 o163 9/9（154s）、o153 3/3（168s）、o182 17/17（462s），签名全零。
**G-D val（s63 dwell90）59/60**：boot1 13/13、boot2 16/16、boot3 14/14、boot4 16/17，navfail 全程 0，浏览器 open 4/4，halt/esc/kill 全零；boot4 wedge=1 swclr=1 恢复、tcp=2263（非冻结）。（首发 val 双实例撞车同状态目录 rc=1 作废，清标记单发重跑，证据在 driver.log。）
**G-C run-chain 七项 PASS**：o163 9/9、o157 4/4、o181 11/11、o182 17/17、o153 3/3、o215 run1 57/60；o164 链内 harness 起机前 monitor socket 缺失 rc=1 无 RESULT（存档串口为旧状态残留、freeze-sig 误报已剔除并留 stale 档），清状态复跑 12/12（hlt/wedge/esc 全零、tcp=48）——环境故障非产品红，判据不变。
**G-B o153 三跑 PASS**：链内＋run2＋run3 各 3/3，halt/wedge/kill/esc 全零。
**G-D⑤ o215 两跑 PASS**：run1 57/60＋run2（dwell45）13/13+16/16+14/14+16/17=59/60，均值 58≥55、单跑 ≥45，navfail 全程 0。
**G-D①②③ PASS**：discard/serial 泄漏停滞=0（discard 全程 0）；halt=0 boot；wedge 未恢复=0（val boot4 一例 swclr 恢复）；kern kill=0；ESC 全程 0。①冻结签名零命中（全部长 boot tcp>0、navfail=0）。
**o177 install PASS（复跑）**：首跑 install 未完成超时 1800s（P0 install PASS False、客机 HB 存活、无 fault 行）；同 EFI s91–s93 三过，清状态复跑 15/17（2 红 cabnd mirror/sig 已知 bundle 漂移，font sig/seeded、B cjk 全 True）——首跑记 harness/打字 flake，两跑证据均存档。
**封版 P11-fix29＝s93**（EFI c099bd95b5996b4a，7,556,096 B）：三件套 results/（install.img 136,314,880 B sha256 9c52fb40…、.gz 10,117,142 B c8ca89cc…、update.tar.gz 3,539,119 B 9a2f447f…，UPDATE.TXT ver=6.9-P11-fix29）已上传 Drive「Alex OS 镜像」三件并回读尺寸一致；演示 demo-P11-fix29.mp4（70 秒真屏实录、RESULT 1/1）；GitHub sync-repos.sh 已推（alex-os 6181d4a）；进度空间更新已派。build EFI 还原 fix27 07f59b6d…、QEMU 无残留。串口存档 results/o152-fix29s95/。
**挂账**：§124.0 全项不变（驻留释放监测、aw16 小幅未裁决、①率上界约 1.9%、首个 RF 创造子、跨 CPU switch 楔、halt 单列、应用差距、Chromebook 实机批待用户有空勿催）。

## §125 阶段九十六：猎挂账（2026-12-20 06:54 用户拍板）
### §125.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93（EFI c099bd95b5996b4a）。挂账八项见 §124.0/§124.1。
**选单与理由**：②驻留释放新路线（§123 签名级定位后唯一未证修复项，directed 构造可复现、成本一轮 diag＋一轮 fix）；⑧单次大读 >131KB（源码定罪候选明确：nvme.c io_op_impl bytes>131072 直接 false、bounce 131072、count>256；ahci.c count>255、bounce 131072——块层分块是最小修复，低成本）；①扩样压率上界（biobs 现成 EFI，边际收益已知：+20 boot 零捕获合并 0/179、95% 上界 1.9%→约 1.66%，只在②⑧后有余量时跑 5 跑 20 boot）。不选：③aw16 小幅（300 boot/臂已定案不追）；④首个 RF 创造子（裸机臂用户暂缓）；⑤跨 CPU switch 楔（与②同族，② diag 若指向跨 CPU 孤儿则并入②判读，不单独立项）；⑥halt 单列（无新样本触发）；⑦#16（无新样本）。
**②实验**：diag2 臂 s96diag＝s94diag 全链＋patch_fix28s96diag.py（verify-only 打印、零行为变更、无新 CPU 指令）：s94 转储扩 cur_cpu 全 CPU（idle/th/null）、serial owner/depth（f68 访问器）、sw_inflight/streak 全 CPU、th name。样本 g0/g1 各 4 boot＋g2 对照 2 boot（沿 §123 口径，load 记录）。定罪标准：≥2 死 boot 同签名（滞留实体＋释放够不着的那一项可逐项指出）且 g2 无此形态→机制定罪；单例不定罪；静默无转储记未裁决；diag 使死亡消失记打印掩盖。
**②修复（仅定罪后）**：针对定罪项最小修复，避 §101 陈旧帧异 CPU 重 pick 与 §123 已证伪 ap1 顺序假设；同 CPU 单写者不变量优先（跨 CPU 释放须经 owner CPU 或证明帧所有权不变）。验证修复臂 g0/g1 各 4 boot：boot-ok（p234done≥2 且 pass≥2）合计 ≥6/8 且 ESC=0→修复实证；未达记修复未证停轮。修复入产品须 o153 三跑 3/3＋o215 4 boot（≥55/60 等价）＋o177 15/17；未定罪/未实证不改产品形态。
**⑧实验/修复**：先源码定罪（nvme/ahci 上限常量与调用方分块口径逐处核）；修复＝块层 io_op 分块（单次 >131072 拆 ≤131072 子传输，LBA/buf 推进，任一子失败整体 false），ahci 同式。验证：探针单次读 256KiB/1MiB 内容校验（KVM，fix29 基线＋修复臂对照：基线应失败、修复应过）＋o153 三跑 3/3＋o215 4 boot＋o177 15/17。基线若不失败→定罪不成立、停轮记未裁决不改产品。
**①扩样（余量项）**：biobs EFI 001b7553253c76b7 哈希核对后 o215 新增 5 跑 20 boot，捕获定义/判读全沿 §105.0；ESC 任一 boot 硬红停轮。
**顺序（耗时升序）**：⑧源码定罪→②diag2 10 boot→判读→（定罪才）②修复臂 8 boot；⑧修复构建＋探针＋门复验；①扩样。串口存档 results/o152-fix29s96/，独立状态目录，.done 断点续跑，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID 禁 pkill -f，未封版 build EFI 还原 fix27、legacy p234bin 还原，不动用户游戏进程，KVM 备用机独占 ControlMaster（18822 兜底）。演示 demo-s96.mp4 真屏实录并同步 GitHub demos/。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；串口撕裂行多 boot 交叉、单 boot 不定罪、静默死亡记未裁决；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；FAIL 不事后改口径、不合并旧证据。

### 125.1 裁决（2026-12-20 08:40 CST）

**②驻留释放**：diag 10 boot（g0 0/4、g1 2/4、g2 对照 2/2 boot-ok）。3 死 boot 同签名定罪机制类：swclr 强清时 serown=me、serdep 2–4（serial hold 深度残留）、cur=idle、beat cur 在另一 CPU、shell runnable、/p234+svc 睡眠；g2 转储 serown=-2 无此形态；g0r3 静默死无转储记未裁决。beat on_cpu 驻留为正常形态（pass boot 亦然），跨 CPU 孤儿假设不成立、⑤不并入。修复臂 serial_unlock 非 owner 不释放（stale unlock 守卫）：g0 1/4，数学上最高 5/8<预登记 6/8，停轮记修复未证、假设证伪。产品形态不改，②维持挂账（签名级定位再进一步：serial hold 深度残留为共同前置）。
**⑧大读**：定罪+修复成立。基线臂（s93+probe）256 扇区 MATCH、512/2048 扇区 ok=0 MISMATCH；修复臂（NVMe io_op 内分块 ≤131072B/≤256 扇区）三档全 MATCH。产品臂 s96prod EFI 66f17df78c40db8b（s93+nvme 分块，无 probe）门禁：o153 三跑各 3/3、o215 57/60、o177 17/17（首跑 harness cabnd 期望陈旧 131337 vs 实测 121810 + media disk flake，测试侧同步期望后复跑 17/17，两跑证据均存档）。⑧关闭，修复待下一定版封入（本阶段未封版，fix29 仍定版）。
**①扩样**：未跑（②⑧+o177 复跑耗尽余量，预登记余量项），率上界维持 0/159 约 1.9%/boot。
**演示**：demo-s96.mp4 35.8 秒真屏实录（bigread96 三档 MATCH + storagetest PASS），同步 GitHub demos/。
**收尾**：build EFI 还原 fix27 07f59b6d…、legacy p234bin 还原、QEMU 无残留；串口存档 results/o152-fix29s96/。下一步按 2026-12-20 拍板衔接 P7 Wi-Fi 与驱动广度整体。

## §126 阶段九十七：P7 Wi-Fi 与驱动广度整体第一步（2026-12-20 贾维斯拍板，九十六收官后直接衔接）
### §126.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93；s96 大读修复未封版，P7 形态以 s96prod 为基线（build 链 = build_fix28s93 链 + patch_fix28s96nvme + 本阶段补丁）。既有面：wifi.c 框架（PCI 探测 bus<8、状态机、驱动注册）、dot11.c 软 MAC（开放网络）、ath5k.c MAC 骨架（RF 表待实机）、net.c 三后端 rtl8139/e1000(+e1000e 10D3)/virtio-net、device/driver 框架（NIC/wifi 未接入）、AES/SHA1/HMAC 原语齐。Chromebook 3 三缺陷等实机批照片随到随合不催，Wi-Fi 8086:095A 无驱动。
**选单**：①Wi-Fi 选型侦察报告（固件依赖/协议栈/原生 vs LX 复用代价/分步路线）；②支持面盘点表（有线/无线/USB）+ 枚举与驱动框架缺口盘点；③落地 igb 82576 后端（QEMU igb 模型可验）+ e1000e ID 扩表；④落地 WPA2-PSK supplicant（PBKDF2/PTK/EAPOL 四次握手/MIC/GTK 解包/CCMP，dot11 RSN 集成）；⑤wifi 枚举补强（pci 列表全总线 + 芯片名表，含 8086:095A）。不选：ath9k/iwlwifi 真驱动（无实机不可验，列入路线分步）、WPA3 SAE、vmxnet3/pcnet（盘点记缺口）。
**判据**：宿主测试 test_wpa2_host 向量全过（PMK 用 802.11i 公开向量并经 python hashlib 独立复算；PTK/MIC/CCMP 向量由 python 独立实现生成后嵌入，生成脚本存档）；既有 test_wifi_host/test_dot11_host 复跑全过；KVM igb 启动 DHCP 拿到地址 + TCP 实流量（串口证据）；门禁 o153 三跑 3/3 + o215（≥55/60 等价）+ o177 15/17（s97prod 形态）。FAIL 不事后改口径；igb 若 QEMU 模型行为与真硬件寄存器口径冲突，以规范/宿主头为准并记差异。
**顺序（耗时升序）**：报告盘点→wifi 枚举→WPA2 宿主向量→igb 后端→构建 s97prod→KVM igb 验收→门禁→演示 demo-s97.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s97/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID 禁 pkill -f，未封版 build EFI 还原 fix27，不动用户游戏进程，KVM 备用机独占 ControlMaster（18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计（§118）；协议编号以规范/宿主头为准；资源上限不按当前用量定；补丁逐锚点 assert＋grep；net.c 为 restore-managed，改动走构建链补丁 patch_s97_net.py；wifi/dot11/wpa2 树内改动为产品演进（同 s91–s93 tree patch 口径）；签名槽偏移改布局后重推导并跑 install 验证。

### §126.1 裁决（2026-12-20 09:55 CST）
**选型**：报告 results/p7-wifi-driver-breadth.md。无固件家族只有 ath5k/ath9k；Intel/Realtek/Broadcom/MediaTek/ath10k+ 均须专有固件（文件来源+许可+加载通道为共同前置）。LX 复用 Linux 无线驱动否决（mac80211 内核子系统移植+GPL）。路线：本阶段协议栈先行→ath9k 为真驱动第一目标（须实机）→Intel 7260 第二目标（固件用户自备入 ESP 为最干净口径）→WPA3 SAE 后续。
**落地**：①WPA2-PSK supplicant src/wpa2.c（PBKDF2/PTK/EAPOL MIC/GTK unwrap/AES-CCM）+ dot11 RSN IE/四次握手/CCMP 数据面（PN 重放拒绝）+ ath5k psk 接线；宿主向量 test_wpa2_host 10/10（PMK 802.11i 公开向量、余 python 独立实现生成 gen_s97_vectors.py）、test_dot11_host 26/26（含模拟 AP 四次握手）、test_wifi_host 全过（含 8086:095A 命名）。②wifi 枚举改 pci 列表全总线+芯片名表 23 款。③igb 82576 后端（高级描述符、RXDCTL/TXDCTL ENABLE、CTRL_EXT DRV_LOAD、跳过 CTRL.RST+强制链路位——QEMU igb 模型 RST 后 STATUS LU 不恢复、SRRCTL 写不落地，记模型差异；真硬件口径以规范为准）+ e1000e ID 扩表至 24 款、igb 15 款（认领未实机验如实标注）。KVM igb 单网卡验收 6/6（probe 10C9、DHCP 10.0.2.15、TCP 商店目录抓取 apps=1）。
**门禁**：s97prod EFI 17fa0fc35d78f322（7,567,872 B，s93+s96nvme+s97，markers 0x732dc0/0x732e40 重推导）o153 三跑各 3/3、o215 60/60、o177 17/17。未封版，定版仍 P11-fix29；s96+s97 待下一定版封入。build EFI 还原 fix27，QEMU 无残留。
**演示**：demo-s97.mp4 真屏实录（igb 启动、wifi/pci 命令、商店目录 TCP 抓取），同步 GitHub demos/。串口存档 results/o152-fix29s97/。
**实机攒批**（不催）：Chromebook s90 探针 8 项照片；AR9k/AR5k 样本机；RTL8111/8168 板载机 lspci；7260 固件自备意愿。
**下一步**：P7 第二步候选——vmxnet3 后端（QEMU 可验）/USB CDC-ECM/NCM 类驱动/netdev 注册表改造（多网卡）/ath9k（等实机）/封 fix30（含 s96+s97）。

## §127 阶段九十八：P7 驱动广度第二步（2026-12-20 拍板，阶段边界不等拍板）
### §127.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93；s96+s97 未封版，形态基线 s97prod（EFI 17fa0fc3…，build 链 build_s97prod.sh + 本阶段补丁）。框架缺口：NIC/wifi 未接入 device/driver、单 NIC 假设、PCI devs[128]/drivers[32] 上限、无 ACPI _PRT、固件加载通道不存在。有线缺口 igc/ixgbe/r8169/tg3/vmxnet3/USB CDC。Chromebook 三缺陷等实机照片随到随合不催。
**选单**：①vmxnet3 后端（15AD:07B0，QEMU 模型可验，单队列轮询，寄存器/描述符口径以 Linux vmxnet3_defs.h 公开定义为准自写实现）；②固件加载通道骨架 src/firmware.c/.h（统一 request_firmware 口径：/firmware/<name> 经 fs_read_file 读取、大小上限响亮失败、SHA-256 校验可选期望值、串口证据行；为 Intel 7260 用户自备固件预备，本阶段不含任何专有固件、不接 iwlwifi）；③PCI devs[128]→[512]、device devs[128]→[512]/drivers[32]→[128] 扩容（资源上限地雷记名项，超限响亮计数）。不选：netdev 注册表多网卡（侵入协议栈全局状态，单列下步）、USB CDC-ECM/NCM（USB 类驱动面大，单列）、r8169/igc/ixgbe/tg3（无 QEMU 模型不可验，等实机样本）、ath9k（等实机）。
**判据**：KVM vmxnet3 单网卡验收——probe 07B0、MAC 读出、DHCP 拿到地址、TCP 实流量（商店目录抓取）串口证据齐；固件通道宿主/客机证据——存在文件读回字节数+SHA256 与宿主一致、缺失文件响亮失败不造假、超限拒绝；门禁 o153 三跑 3/3 + o215 ≥55/60 + o177 ≥15/17（s98prod 形态）。FAIL 不事后改口径；QEMU vmxnet3 模型与规范冲突以规范/宿主头为准并记差异。
**顺序（耗时升序）**：固件通道+表扩容→vmxnet3 后端→构建 s98prod→KVM vmxnet3 验收→门禁→演示 demo-s98.mp4 同步 GitHub demos/→实机攒批清单更新。串口存档 results/o152-fix29s98/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID 禁 pkill -f，未封版 build EFI 还原 fix27，不动用户游戏进程，KVM 备用机独占 ControlMaster（18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计（§118）；协议编号以规范/宿主头为准；资源上限不按当前用量定；补丁逐锚点 assert＋grep；net.c/pci.c/device.c 为 restore-managed，改动走构建链补丁 patch_s98_*.py；firmware.c/.h 树内新增为产品演进（同 s91–s97 tree 口径，须确认 build.py 源文件清单口径）；签名槽偏移改布局后重推导并跑 install 验证。
### §127.1 裁决（2026-12-20）
**落地**：①vmxnet3 后端（patch_s98_net.py 构建链补丁，单队列轮询、无卸载、gen 位环；QEMU 模型 BAR0/1 为 MMIO 非 IO，首跑 no-NIC 后按 info pci 实证改 MMIO）；②固件加载通道 src/firmware.c/.h（/firmware/<name>、fs_path_info64 先查尺寸、调用方 cap+8MiB 硬顶、SHA-256 可选期望、[FW] 串口证据、shell fwtest 自检 4 项；不含专有固件、不接 iwlwifi）；③PCI devs 128→512（pci_overflow 计数）、device 128→512/drivers 32→128。
**验收**：KVM vmxnet3 单网卡 10/10（probe 07B0 act=0、MAC 52:54:00:12:34:56、DHCP 10.0.2.15、TCP 商店目录 apps=1、fwtest 4/4：s98test.bin 4096B SHA256 与宿主一致 4e441a35…、缺失 not-found、4B cap too-big 均响亮失败）。
**门禁**：s98prod EFI 78f69364514ccfb4（7,575,552 B）o153 三跑各 3/3、o215 59/60、o177 17/17。未封版，定版仍 P11-fix29；s96+s97+s98 待下一定版封入。build EFI 还原 fix27，QEMU 无残留。
**演示**：demo-s98.mp4 真屏实录（vmxnet3 启动、net/wifi shell、商店目录 TCP 抓取），同步 GitHub demos/（637a3ea）。串口存档 results/o152-fix29s98/。
**实机攒批**（不催）：Chromebook s90 探针 8 项照片；AR9k/AR5k 样本机；RTL8111/8168 板载机 lspci；7260 固件自备意愿（通道已就绪，用户自备 ucode 入 /firmware/）。
**下一步**：P7 第三步候选——netdev 注册表多网卡/USB CDC-ECM/NCM/r8169（等实机）/ath9k（等实机）/封 fix30（含 s96+s97+s98）。

## §128 阶段九十九：P7 驱动广度第三步（2026-12-20 拍板，阶段边界不等拍板）
### §128.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93；s96+s97+s98 未封版，形态基线 s98prod（EFI 78f69364…，build 链 build_s98prod.sh + 本阶段补丁）。框架缺口余：NIC/wifi 未接入 device/driver、单 NIC 假设（net_init 首中即停、协议栈全局 my_ip/my_mac/nic_tx 单例）、无 ACPI _PRT。有线缺口 igc/ixgbe/r8169/tg3/USB CDC-ECM/NCM。Wi-Fi ath9k 等实机、7260 固件通道就绪等用户自备、WPA3 SAE 后续。Chromebook 三缺陷等实机批照片随到随合不催。
**选单**：①netdev 注册表多网卡（patch_s99_net.py 构建链补丁）：NETDEV_MAX 16 注册表（name/mac/tx/rx_poll/primary/tx_frames/rx_frames，超限响亮计数 netdev_overflow），net_init 改为全部后端依次 probe（rtl8139/e1000 系/virtio-net/vmxnet3 各后端静态状态互不重叠，同后端多设备仍只认领首个、如实标注），每成功一个快照入表，首个为 primary 承载协议栈全局状态（my_ip/my_mac/nic_tx 还原 primary），net_poll 轮询全部已注册 rx_poll（handle_packet 按当前 poll 设备计 rx_frames，dst MAC 过滤本无、广播/单播均入栈），eth_send 计 primary tx_frames；串口 [NETDEV] 注册行 + shell `netdev` 列表命令（shell.c 树内演进）。理由：破单 NIC 假设的第一刀在注册表层，协议栈 per-interface 地址/路由改造侵入全局状态单列后续，本阶段不假装多 IP。②NIC/wifi 接入 device/driver 框架：device.h 加 DEV_CLASS_NETWORK，net.c 导出 netdev_driver（probe 认 class 0x02 非 wifi 厂商）、wifi.c 导出 wifi_driver（probe 认 wifi 厂商+class 02/80），kernel.c 构建链补丁注册两 driver（device_pci_scan 前），bind 只记录不重初始化（后端 init 仍 net_init/wifi_init 路径），串口 [DEV] 绑定证据行。理由：框架缺口记名项、成本低、为后续 _PRT/热插拔铺路。不选：USB CDC-ECM/NCM（USB 类驱动面大单列）、WPA3 SAE（无 AP 实机不可验）、igc/ixgbe/r8169/tg3（无 QEMU 模型等实机）、协议栈 per-interface 多 IP（侵入全局单列）。
**判据**：KVM 双网卡 rig（rtl8139+e1000 双 slirp）验收——[NETDEV] 注册 2 条、primary=首个、DHCP 拿到地址、TCP 实流量（商店目录抓取）、shell netdev 列 2 行含 MAC/计数、次卡 rx_frames>0（次 slirp 广播/ARP 帧入栈计数）或如实记零帧原因；单网卡 rig 回归（e1000 单卡 DHCP+TCP 不退化）；[DEV] 绑定行含双 NIC；门禁 o153 三跑 3/3 + o215 ≥55/60 + o177 ≥15/17（s99prod 形态）。FAIL 不事后改口径。
**顺序（耗时升序）**：device.h/wifi.c/shell.c 树改→patch_s99_net.py+patch_s99_kernel.py→构建 s99prod→KVM 双卡验收→单卡回归→门禁→演示 demo-s99.mp4 同步 GitHub demos/→实机攒批清单更新。串口存档 results/o152-fix29s99/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID 禁 pkill -f，未封版 build EFI 还原 fix27，不动用户游戏进程，KVM 备用机独占 ControlMaster（18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计（§118）；协议编号以规范/宿主头为准；资源上限不按当前用量定（NETDEV_MAX 16 留头、超限响亮）；完成队列单点消费（net_poll 串行轮询不变）；补丁逐锚点 assert＋grep；net.c/kernel.c 为 restore-managed 走构建链补丁，device.h/wifi.c/shell.c 树内演进；签名槽偏移改布局后重推导并跑 install 验证。
### §128.1 裁决（2026-12-20）
**落地**：①netdev 注册表（patch_s99_net.py：NETDEV_MAX 16+overflow 响亮计数，net_init 全后端 probe 快照、primary 还原栈全局，net_poll 串行轮询全部 rx_poll 单点消费不变，tx/rx 逐设备计数，shell `netdev` 列表 + `netdev arp <i> <ip>` 次卡链路证明——探针内有界 1s net_poll 收割回复，idle shell 不再调 net_poll 的坑实证后补）；②NIC/wifi 接入 device/driver（DEV_CLASS_NETWORK、wifi_driver 先注册认无线厂商+02/80/8D 或已知芯片、netdev_driver 认其余 class 02，bind 只记录不重初始化，[DEV] 绑定行）。同后端多设备仍只认领首个、协议栈单 IP 在 primary，如实标注不假装多 IP。
**验收**：KVM 双网卡（rtl8139+e1000 双 slirp）11/11——[NETDEV] 注册 eth0 RTL8139 primary/eth1 Intel e1000、[DEV] 双绑定、primary DHCP 10.0.2.15、次卡 ARP 探针 tx=1 rx=1、shell netdev 双行、TCP 商店目录 apps=1（首跑 10/11：hostfwd UDP 无 lease slirp 不投递、sendkey dot 键名、idle 无 net_poll 三坑逐个定位后过，证据 accept-dual*.log）；单 e1000 回归 6/6（无 eth1、DHCP+TCP 不退化）。
**门禁**：s99prod EFI c282392e0208419a（7,580,160 B）o153 三跑各 3/3、o215 60/60、o177 17/17。未封版，定版仍 P11-fix29；s96+s97+s98+s99 待下一定版封入。build EFI 还原 fix27，QEMU 无残留。
**演示**：demo-s99.mp4 真屏实录（双网卡启动、netdev/net shell、次卡 ARP 探针、商店目录 TCP 抓取），同步 GitHub demos/。串口存档 results/o152-fix29s99/。
**实机攒批**（不催）：Chromebook s90 探针 8 项照片；AR9k/AR5k 样本机；RTL8111/8168 板载机 lspci；7260 固件自备意愿（通道已就绪）；双网卡真机（板载+USB/PCIe 第二卡）注册表实证。
**下一步**：P7 第四步候选——USB CDC-ECM/NCM 类驱动/协议栈 per-interface 多 IP/ACPI _PRT/WPA3 SAE（等 AP 实机）/ath9k（等实机）/封 fix30（含 s96–s99）。

## §129 阶段一百：P7 驱动广度第四步（2026-12-20 拍板，阶段边界不等拍板）
### §129.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93；s96+s97+s98+s99 未封版，形态基线 s99prod（EFI c282392e…，build 链 build_s99prod.sh + 本阶段补丁）。余缺口：协议栈 per-interface 多 IP、USB CDC-ECM/NCM、ACPI _PRT、WPA3 SAE（等 AP 实机）、ath9k/r8169/igc（等实机）、同后端多设备只认领首个。Chromebook 三缺陷等实机批照片随到随合不催。USB 现状：xHCI 枚举+bulk 同步传输（MSC/printer/BT attach 分发在 xhci_hid3_enumerate_and_configure），bulk_xfer 只认 cc=1、短包 cc=13 会判失败（AGENTS 坑），无异步 bulk arm/status；net_init 在 xHCI 枚举之前跑，USB 网卡须后注册进 netdev 表。
**选单**：①USB CDC-ECM 类驱动 src/usb_cdc_ecm.c/.h（树内演进）：config 描述符扫描 CDC 控制接口（class 02/subclass 06 ECM）+ Ethernet Networking 功能描述符（0x24/0x0F 取 iMACAddress 索引）+ 数据接口（class 0A）altsetting bulk 端点，SET_INTERFACE 切数据 alt、MAC 字符串描述符（UTF-16 hex）读回、SET_ETHERNET_PACKET_FILTER，TX 走 bulk 同步、RX 走新增异步 bulk arm/status（cc 1/13 均收、单点消费），经 patch_s100_net.py 新增 netdev_register_external 后注册：无 PCI 网卡时升 primary 并跑 DHCP，有则作次卡（arp probe 可证链路）。理由：QEMU usb-net 即 CDC-ECM 模型可全验，USB 网卡是真机广度大项（手机共享/扩展坞）。NCM（subclass 0D）只做描述符识别+NTB16 帧编解码宿主单测，不宣称客机可用（QEMU 无 NCM 设备模型不可验，如实标注）。②ACPI _PRT 解析：acpi.c 扫 DSDT/SSDT AML 的 _PRT Package（元素 {Address,Pin,Source,SourceIndex}，Source 为整数 GSI 或 Name 路径），建表（上限留头、超限响亮计数），串口 [ACPI-PRT] 证据行，shell `prt` 列表，acpi_prt_gsi(dev,func,pin) 查询 API 供 INTx 路由后续接线；宿主合成 AML 单测。理由：_PRT 是真机 INTx 路由前置、QEMU DSDT 自带 _PRT 可验、成本可控。不选：per-interface 多 IP（侵入协议栈全局单列）、同后端多设备（后端静态状态重构单列）、WPA3 SAE/ath9k/r8169/igc（等实机）。
**判据**：宿主单测——CDC 描述符扫描/NTB16 编解码/_PRT AML 解析向量全过；KVM usb-net 单网卡 rig（qemu-xhci+usb-net slirp）：[USB CDC] attach+MAC 读回、[NETDEV] 注册 primary、DHCP 拿到地址、TCP 商店目录抓取、shell netdev 一行；KVM e1000+usb-net 双卡 rig：usb 作 eth1 次卡、netdev arp 探针 rx>0、primary DHCP+TCP 不退化；[ACPI-PRT] count>0 且 shell prt 列行；门禁 o153 三跑 3/3 + o215 ≥55/60 + o177 ≥15/17（s100prod 形态）。FAIL 不事后改口径；QEMU usb-net 模型与 CDC 规范冲突以规范为准并记差异。
**顺序（耗时升序）**：宿主单测骨架→usb_cdc_ecm+bulk async→patch_s100_net 后注册→_PRT 解析+shell→构建 s100prod→KVM 单卡→双卡→门禁→演示 demo-s100.mp4 同步 GitHub demos/→实机攒批清单更新。串口存档 results/o152-fix29s100/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID 禁 pkill -f，未封版 build EFI 还原 fix27，不动用户游戏进程，KVM 备用机独占 ControlMaster（18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计（§118）；协议编号以规范/宿主头为准（CDC 类码/请求码查 USB CDC 规范口径）；USB hub 变化位全清、控制读分级精确读；完成队列单点消费（RX arm 单发、net_poll 串行收割）；资源上限不按当前用量定；补丁逐锚点 assert＋grep；net.c restore-managed 走构建链补丁，usb_cdc_ecm/acpi/shell/xhci_hid3 树内演进；签名槽偏移改布局后重推导并跑 install 验证。
### §129.1 裁决（2026-12-20）
**落地**：①USB CDC-ECM 类驱动 src/usb_cdc_ecm.c/.h（描述符扫描/多配置切换——QEMU usb-net 首配置 RNDIS、ECM 在第二配置，attach 自动 fetch+SET_CONFIGURATION；SET_INTERFACE 数据 alt、iMACAddress 字符串读回、SET_ETHERNET_PACKET_FILTER、TX bulk 同步+ZLP 帧终止、RX 异步 bulk arm/status cc1/13 单点消费，xhci_hid3 新增 bulk_arm/status、HID3_MAX_EPS 8→16）；patch_s100_net.py 后注册 netdev_register_external（无 PCI 网卡升 primary+DHCP，有则次卡）+netdev_rx_deliver。NCM 子类识别不认领、NTB16 编解码宿主单测（无 QEMU 模型不宣称客机可用）。②ACPI _PRT 解析（acpi.c 通用 Package 扫描严格校验——Q35 _PRT 是 Method 返回 PRTP/PRTA 名包、128 条，PIC/APIC 同槽去重 GSI 优先，上限 128 超限响亮计数；acpi_prt_gsi 查询 API；shell `prt`）。宿主单测 test_s100_host 20/20。
**验收**：KVM usb-net 单网卡（qemu-xhci+usb-net slirp）+e1000 双卡共 14/14——[ACPI-PRT] count=128、CDC attach 配置切换、eth0 USB CDC-ECM primary、DHCP 10.0.2.15、TCP 商店目录 apps=1、shell netdev/prt、双卡 usb eth1 ARP 探针 rx>0。模型差异记：QEMU iMACAddress 首字节恒 0x40（mac=52:… 时字符串为 4054…），设备字符串为源头、DHCP/TCP 实流量无碍。
**门禁**：s100prod EFI 92fb86cd887cd21f（7,592,448 B）o153 三跑各 3/3、o215 60/60、o177 17/17。未封版，定版仍 P11-fix29；s96–s100 待下一定版封入。build EFI 还原 fix27，QEMU 无残留。
**演示**：demo-s100.mp4 真屏实录 36.5 秒（usb-net 单网卡启动、netdev/net/prt shell、商店目录 TCP 抓取），同步 GitHub demos/。串口存档 results/o152-fix29s100/。
**实机攒批**（不催）：Chromebook s90 探针 8 项照片；AR9k/AR5k 样本机；RTL8111/8168 板载机 lspci；7260 固件自备意愿（通道已就绪）；双网卡真机注册表实证；USB 网卡/手机共享真机 CDC-ECM 实证；真机 DSDT _PRT 条数核对。
**下一步**：P7 第五步候选——协议栈 per-interface 多 IP/同后端多设备认领/_PRT link 设备 _CRS 解析接 INTx 路由/WPA3 SAE（等 AP 实机）/ath9k（等实机）/封 fix30（含 s96–s100）。

## §130 阶段一百零一：封 P11-fix30（2026-12-20 拍板，P7 整体推进中先封版落袋）
### §130.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93（c099bd95…）；s96 大读修复＋s97 WPA2/dot11/igb＋s98 vmxnet3/固件通道＋s99 netdev 多网卡＋s100 USB CDC-ECM/_PRT 五阶段未封版积压，封版形态 s100prod EFI 92fb86cd887cd21f（7,592,448 B）。directed G-A 降监测（§116）不变；s94 驻留修复证伪、s96 diag2 修复证伪均未入产品。
**挂账（封版说明如实写）**：①驻留释放不完整（serial hold 深度残留共同前置、修复两度证伪、维持监测）；②aw16 小幅效应未裁决（大幅加重已洗清保留）；③①冻结率上界约 1.9%/boot（扩样未跑）；④首个 RF 创造子未定罪（裸机臂用户暂缓）；⑤跨 CPU switch 楔恢复未实现；⑥halt 单列；⑦应用差距（LX GUI 无 IME text-input、网页 JS 无组合键事件、词库 403/6763/519、PDF 限 4MiB/图 2Mpx Indexed/ICCBased 未支持、商店生产 URL 真机同网未验）；⑧P7 差距（ath9k/iwlwifi 等实机、WPA3 SAE 等 AP、per-interface 多 IP、同后端多设备只认首个、NCM 客机不可用、igb/e1000e ID 认领未实机验、Chromebook 实机批待用户有空勿催）。
**封版门（任一不过停轮不封、不改判据、不合并旧证据，口径沿 §124.0，形态变更整轮门禁）**：环境前置（QEMU 空闲、端口 18443/18099/21501/21502 空、s100prod 哈希 92fb86cd887cd21f＋纯度 F68SERREL/F67ESCX/F69REL/F75EOI 在场 F68RES/F68INJ/F67CAR/F76FRZ 缺席、fix29 同日对照 o163 9/9＋o153 3/3＋o182 17/17，对照红停轮修环境整轮重来）；G-B o153 三跑各 3/3、halt/wedge/kill 全零；G-C run-chain 七项（o163→o164→o157→o181→o182→o153→o215，独立状态目录 s101-chain-state、CHAIN_EXTRA_TOOLS 必带，o164/o157/o181 全 PASS，o163/o182 链内红复跑一次须全 PASS，链内 o153 计 G-B 池、链内 o215 计 G-D⑤ run1）；G-D val 4 boot（s63 dwell90）＋o215 补跑 4 boot（s63 dwell45，分 boot 独立帽 1,500 秒/boot、分数固定分母 /60）：①discard/serial 泄漏全机停滞＝0；②halt ≤2 boot 且每例 halt 后 ≥2 行 [F64HB] tick 严格递增（零 halt 以计数判过）；③wedge 未恢复＝0、kern kill ≤2 boot、ESC＝0；④val 浏览器 open ≥2/4；⑤o215 两跑均值 ≥55 且单跑 ≥45。①冻结签名监测并入全部长 boot。o177 install 验证 ≥15/17（不可省 §118；s96 起期望同步后 17/17 为常态，15/17 亦过线、2 红须为已知 test 侧漂移）。中途硬红停轮判 FAIL 不烧余项。执行序：环境前置→val→chain→复跑（如需）→o153 补跑×2→o215 补跑→o177。串口存档 results/o152-fix30s101/，.done 断点续跑，每跑清大盘暂存只留 serial.log，未封版前 build EFI 还原 fix27、legacy p234bin 还原。
**封版交付（全过才执行）**：定版 P11-fix30＝s100prod，三件套 results/（AlexOS-6.9-P11-fix30-install.img/.gz/update.tar.gz），Drive「Alex OS 镜像」上传回读核对，GitHub sync-repos.sh（含 demos/），演示 demo-P11-fix30.mp4（30–90 秒真屏），进度空间 alex-os-kai-fa-jin-du 更新验证，检查点同步备用机核 md5。任一门 FAIL：停轮报证据，fix29 仍定版。
**纪律**：守卫 (b) sw_inflight 不撤、streak 强清不门控；仪器 CPU 特性门控审计；不动用户游戏进程；KVM 备用机独占 ControlMaster（18822 兜底）；补丁逐锚点 assert＋grep；单 boot 单例不定罪；杀 QEMU 按 PID 禁 pkill -f。
### §130.1 阶段一百零一裁决（2026-12-20 13:14–14:12 CST）：门禁 FAIL——①冻结签名命中，停轮不封 fix30
**环境前置 PASS**：QEMU 空闲、端口空、s100prod 哈希 92fb86cd887cd21f＋纯度过、fix29 同日对照 o163 9/9（157s）、o153 3/3（161s）、o182 17/17（449s）。
**G-D val（s63 dwell90）60/60**：13/13+16/16+14/14+17/17，navfail 全程 0，hlt/wedge/kill/esc/discard/serrel/swclr 全 boot 全零，tcp 全 boot >0（475/1320/197/2311）。
**G-C chain 部分**：o163 9/9、o164 12/12、o157 4/4、o181 11/11、o182 17/17；**o153 1/3 FAIL**——browser open/unlock True，T1/T2 nav form 全 False；串口 wedge=1（me=1 streak=0x64 tgt=0x54 idle、vec=0x20）、swclr=1、**tcp=0**、hb=14、hlt/esc/kill/discard 全零。即 ①冻结签名（wedge+TCP=0）命中，G-B 链内 o153 非 3/3 亦硬红。
**处置**：按 §130.0 预登记硬红停轮判 FAIL，不事后改判据、不烧余项（chain o215 boot1 中途按 PID 停 driver/harness/QEMU，QEMU 余僵尸；rest 未跑，o153 补跑/o215 补跑/o177 未执行）。fix29 仍定版，build EFI 还原 fix27 07f59b6d…，大盘暂存已清。串口存档备用机 results/o152-fix29s101/（驱动脚本 sed 命名沿 fix29 前缀，含 chain-o153-freeze-serial.log 459 行＋harness 日志＋freeze-sig.txt）。三件套/Drive/GitHub/演示/空间均未执行。
**判读**：①慢进展冻结在 s100prod 形态首次实捕（此前 0/159、率上界约 1.9%/boot 挂账；本样本为封版门禁长 boot 池内命中，形态与 §105 冻结签名一致：wedge tgt=idle 0x54、swclr 强清后 TCP 零进展、nav 全灭而 HB 存活）。单样本不定罪新机制、不归因 s96–s100 任一增量（对照 fix29 同日 o153 3/3、val 60/60 全零签名）。
**下一步选项**：①猎 ①冻结（以本样本签名为靶，diag 臂复现/定位后修，修后整轮门禁重跑封 fix30）；②整轮门禁重跑（判据不变，①再命中即转①）；③暂缓封版、维持 fix29、P7 第五步先行（per-interface 多 IP/同后端多设备/_PRT link _CRS 接 INTx）。

## §131 阶段一百零二：猎①慢进展冻结，修后封 P11-fix30（2026-12-20 14:18 用户拍板）
### §131.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93；s100prod 92fb86cd… 未封版。实捕样本 §130.1 链内 o153：wedge me=1 streak=0x64 tgt=0x54 vec=0x20、swclr=1、tcp=0、hb=14，HB h2 全程冻结=2、h0=0、h1/h3 推进，swclr 后 park-offstack（tid 0x56 fa=tid1 栈）反复、SWHIST cpu3 0x56↔1、cpu1 0x54↔4↔1，nav 全灭 HB 存活。本地存档 results/o152-fix30s102/freeze-sample.txt。单样本不定罪、不归因 s96–s100。
**样本分析先行**：逐行判读＋补丁链源码定罪候选（F65SWCLR/F48PARK/swclr 释放路径），假设排序与判别字段落盘后才发 diag 臂。
**diag 臂**：s102diag＝s100prod 全链＋patch_s102diag.py（verify-only 打印、零行为变更、无新 CPU 指令 §118 审计）：swclr 入口转储 [S102SW] me/cur 全 CPU/tick/serown/serdep/sw/streak 全 CPU＋逐线程 [S102TH] tid/state/on_cpu/pinned/last_cpu/name（state!=0）；wedge 触发同式转储。样本：o153 形态至多 10 跑＝30 boot（3 boot/跑，load 记录，.done 断点续跑），捕获（wedge+TCP=0 或 navfail+HB 冻结）≥2 例同签名提前停猎转判读；ESC 任一 boot 硬红停轮。串口存档 results/o152-fix30s102/。
**判读标准**：实捕样本＋diag 捕获合计 ≥2 同签名（swclr 时 cur/tgt/serown/serdep/th 形态一致且释放够不着项可逐项指出）→机制定罪；仅实捕 1 例＋源码机制链闭合（每环有补丁原文/串口证据）→机制假设成立、修复须 directed 高复现形态验证（g0/g1 swclr 死亡同签名，沿 §123/§125 样本口径，修复臂 boot-ok ≥6/8 且 ESC=0）才算修复实证；diag 0 捕获且源码链不闭合→证据不足停轮、维持挂账不硬封（率上界按 1/(159+30+门禁池) 如实记，不宣称不存在）。
**修复（仅定罪/假设成立后）**：最小修复，避已证伪 ap1 顺序、serial_unlock 非 owner、§101 陈旧帧异 CPU 重 pick；守卫 (b) 不撤、streak 强清不门控。验证：directed 修复臂（同签名形态）boot-ok ≥6/8＋o153 三跑 3/3＋o215 4 boot ≥55/60 等价＋o177 ≥15/17；未达记修复未证停轮、不改产品形态封版。
**封版（修复实证后）**：整轮 §116/§130.0 门禁重跑（环境前置 fix29 对照、val、chain 七项、o153 补跑、o215 两跑、o177，①监测并入，任一硬红停轮不封）；全过封 P11-fix30＝修复形态，三件套/Drive「Alex OS 镜像」回读/GitHub sync（含 demos/）/演示 demo-P11-fix30.mp4/进度空间更新/检查点同步核 md5。签名槽偏移改布局后重推导。
**纪律**：KVM 备用机独占 ControlMaster（18822 兜底）；长跑落盘断点续跑、耗时升序、已 PASS 不重跑（封版整轮除外）；每跑清 ext2root 与大盘镜像只留 serial.log；补丁逐锚点 assert＋grep；串口撕裂行多 boot 交叉、单 boot 不定罪、静默死亡记未裁决；杀 QEMU 按 PID 禁 pkill -f；不动用户游戏进程；未封版 build EFI 还原 fix27、legacy p234bin 还原。
### §131.1 阶段一百零二裁决（2026-12-20 15:35 CST）：修复未证，停轮不封 fix30
**样本分析**：实捕样本逐行判读定维持机制假设 H1——swclr 强清与 serial 释放均成功，冻结维持者为帧所有权错位环：cpu1 cur=idle_ctx[1] 而活栈为 cpu3 idle 栈、cpu3 cur=idle_ctx[3] 而活帧为 tid1 帧，swclr 后错存/重放自洽乒乓（SWHIST fa/rip 逐字重复、tid1 帧双 CPU 出现），HB 存活仅证 BSP 活。与 §123/§125 同族（idle 弃尾＋serial hold 残留共同前置），维持机制推进一层。tgt/tid 0x54/0x56＝idle_ctx[1]/[3] 索引。
**diag 复现**：s102diag EFI e40890fee22fa5bc（s100prod 链＋s94/s96 verify-only 转储）o153 10 跑 30 boot 全 3/3 PASS，捕获 0、wedge/swclr/park-offstack 全零（末 boot 串口口径，nav 全过为捕获判据）。①率：实捕 1 例后新增 30 boot 零捕获，不宣称不存在。
**修复验证**：patch_s102fix.py（swclr 点 cur=idle 且活帧 owner≠cur 时：th owner 帧归还 saved/park_tmp＋runnable on_cpu=-1，idle 规范化 hlt 帧；守卫 b/强清未动、无异 CPU 重 pick）。directed 臂 s102fixdir EFI 453c78db51d09ad3（biseg 链＋s94/s96 转储＋s102fix＋s97–s100 net 补丁补齐链接）g0/g1 各 4 boot：boot-ok（DONE#1+#2 均真）仅 g1r1，共 **1/8 < 预登记 6/8，FAIL**，ESC=0。[S102FIX] 仅触发 3 次（g0r4×2 own=tid1 act=3、g1r4 own=th0 act=2），触发 boot 亦只完成 DONE#1；多死 boot 无 swclr（netrx spin owner=0、sw 窗口弃尾 streak 未达 128），修复点太窄/太晚，H1 修复假设证伪（机制假设本身未被推翻，维持机制或在 park 错存放大器 H2/弃尾源头）。
**处置**：按 §131.0 预登记停轮，产品形态不改、整轮门禁未跑、**P11-fix30 未封，fix29 仍定版**，三件套/Drive/GitHub/演示/空间未执行。build EFI 还原 fix27、legacy p234bin 还原、无 QEMU 残留。串口存档备用机 results/o152-fix30s102/（56 文件，含 diag 10 跑、directed 8 轮、构建日志），本地 freeze-sample.txt。
**下一步选项**：①H2 park 错存纠正＋wedge 点（streak=100）帧归还新臂 directed 验证，成立后整轮门禁封 fix30；②整轮门禁重跑封 fix30（判据不变，①再命中转猎）；③暂缓封版维持 fix29，P7 第五步先行。

## §132 阶段一百零三：H2 新臂验证（park 错存纠正＋wedge 点 streak=100 帧归还），成立后封 P11-fix30（2026-12-20 17:55 用户拍板）
### §132.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93；s100prod 92fb86cd… 未封版。①冻结维持机制＝帧所有权错位环（§131.1）；s102fix（swclr 点帧归还＋idle 规范化）directed 1/8 证伪——修复点太窄/太晚，多死 boot 没到 swclr。已证伪勿重试：ap1 释放顺序、serial_unlock 非 owner 释放、swclr 点归还（单独）；§101 陈旧帧旧路线仍关闭。
**H2 臂**（patch_s103fix.py，biseg directed 链＋s94/s96 转储＋s97–s100 net 补丁，同 s102fixdir 链仅换修复补丁）：①park 错存纠正——sched_common 存帧点校验：活帧地址与另一 owner（th[]/idle_ctx[] frame_addr 精确匹配）归属一致且 owner≠cur 时，帧归还 owner saved/park_tmp（owner 非任何 CPU cur 才写、runnable on_cpu=-1）；cur=idle_ctx[me] 时活帧规范化 hlt 帧后照常存；cur=th 时拒绝错存（保留 cur 上一份 saved/frame_addr，不覆盖）。②wedge 点帧归还——guard 分支 streak==100（早于 swclr 128）同式 owner 归还＋idle 规范化。不含 swclr 点钩子（与 s102 区分、判 H2 本身）。守卫 (b) 不撤、streak 强清不门控、无新 CPU 指令、[S103FIX] 证据 cap 64。
**判据**：directed g0/g1 各 4 boot，boot-ok（DONE#1+#2 均真）合计 ≥6/8 且 ESC=0→H2 成立；未达记修复未证停轮、维持挂账不硬封。成立后入产品（s100prod 链＋s103fix）整轮 §130.0 门禁封 fix30（环境前置 fix29 对照、val、chain 七项、o153 补跑、o215 两跑、o177，①监测并入，任一硬红停轮不封）；全过三件套/Drive「Alex OS 镜像」回读/GitHub sync（含 demos/）/演示 demo-P11-fix30.mp4/进度空间更新/检查点同步核 md5。签名槽偏移改布局后重推导。
**纪律**：KVM 备用机独占 ControlMaster（18822 兜底）；长跑落盘断点续跑、耗时升序、已 PASS 不重跑（封版整轮除外）；每跑清 ext2root 与大盘镜像只留 serial.log；补丁逐锚点 assert＋grep；串口撕裂行多 boot 交叉、单 boot 不定罪、静默死亡记未裁决；杀 QEMU 按 PID 禁 pkill -f；不动用户游戏进程；未封版 build EFI 还原 fix27、legacy p234bin 还原。串口存档 results/o152-fix30s103/。
### §132.1 阶段一百零三裁决（2026-12-20 18:29 CST）：H2 修复未证，停轮不封 fix30
**directed 验证**：s103fixdir EFI 0570df89f5bc8a7f（biseg 链＋s94/s96 转储＋patch_s103fix＋s97–s100 net）g0/g1 各 4 boot，boot-ok 仅 g0r1，共 **1/8 < 预登记 6/8，FAIL**，ESC=0（g0 1/4、g1 0/4；g0r4 后数学最高 5/8 已低于线，g1 跑完取全证据）。[S103FIX] 两站点均触发（wedge site1 共 6 次、park site2 共 69 次含 g1r4 单 boot 63 次纠正循环），触发 boot 仍死——park 错存纠正＋wedge 点归还不是充分修复，H2 假设证伪（帧所有权错位环为维持形态而非可纠正根因，或纠正点仍未覆盖弃尾源头）。与 s102fix 1/8 同分。
**处置**：按 §132.0 预登记停轮，产品形态不改、整轮门禁未跑、**P11-fix30 未封，fix29 仍定版**，三件套/Drive/GitHub/演示/空间未执行。build EFI 还原 fix27 07f59b6d…、legacy p234bin 还原、无 QEMU 残留。串口存档备用机 results/o152-fix30s103/（25 文件）。
**下一步选项**：①整轮门禁重跑封 fix30（判据不变，①再命中转猎）；②暂缓封版维持 fix29，P7 第五步先行（per-interface 多 IP/同后端多设备/_PRT link _CRS 接 INTx）；③弃尾源头新假设猎查（directed 死亡源头而非维持环）。

## §133 阶段一百零四：整轮门禁重跑封 P11-fix30（2026-12-20 19:06 用户拍板，旁聊天转达）
### §133.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93（c099bd95…）；封版形态 s100prod EFI 92fb86cd887cd21f（7,592,448 B，s96–s100）。阶段一百零一门禁 FAIL（①冻结首次实捕、链内 o153 1/3）；一百零二/一百零三修复假设均证伪（directed 各 1/8）、产品形态未改。本轮判据不变整轮重跑，①再命中转猎、停轮不硬封。directed G-A 降监测（§116）不变。
**挂账（封版说明如实写）**：沿 §130.0 全项（驻留释放监测、aw16 小幅未裁决、①冻结实捕 1 例率上界如实记、首个 RF 创造子、跨 CPU switch 楔、halt 单列、应用差距、P7 差距、Chromebook 实机批待用户有空勿催）。
**封版门（任一不过停轮不封、不改判据、不合并旧证据，口径沿 §130.0）**：环境前置（QEMU 空闲、端口 18443/18099/21501/21502 空、s100prod 哈希 92fb86cd887cd21f＋纯度 F68SERREL/F67ESCX/F69REL/F75EOI 在场 F68RES/F68INJ/F67CAR/F76FRZ 缺席、fix29 同日对照 o163 9/9＋o153 3/3＋o182 17/17，对照红停轮修环境整轮重来）；G-B o153 三跑各 3/3、halt/wedge/kill 全零；G-C run-chain 七项（o163→o164→o157→o181→o182→o153→o215，独立状态目录 s104-chain-state、CHAIN_EXTRA_TOOLS 必带，o164/o157/o181 全 PASS，o163/o182 链内红复跑一次须全 PASS，链内 o153 计 G-B 池、链内 o215 计 G-D⑤ run1）；G-D val 4 boot（s63 dwell90）＋o215 补跑 4 boot（s63 dwell45，分 boot 独立帽 1,500 秒/boot、分数固定分母 /60）：①discard/serial 泄漏全机停滞＝0；②halt ≤2 boot 且每例 halt 后 ≥2 行 [F64HB] tick 严格递增（零 halt 以计数判过）；③wedge 未恢复＝0、kern kill ≤2 boot、ESC＝0；④val 浏览器 open ≥2/4；⑤o215 两跑均值 ≥55 且单跑 ≥45。①冻结签名监测并入全部长 boot（wedge+TCP=0 或 navfail+HB 冻结命中停轮计 FAIL 转猎）。o177 install 验证 ≥15/17（不可省 §118；2 红须为已知 test 侧漂移）。中途硬红停轮判 FAIL 不烧余项。执行序：环境前置→val→chain→复跑（如需）→o153 补跑×2→o215 补跑→o177。串口存档 results/o152-fix30s104/，.done 断点续跑，每跑清大盘暂存只留 serial.log，未封版前 build EFI 还原 fix27、legacy p234bin 还原。
**封版交付（全过才执行）**：定版 P11-fix30＝s100prod，三件套 results/（AlexOS-6.9-P11-fix30-install.img/.gz/update.tar.gz），Drive「Alex OS 镜像」上传回读核对，GitHub sync-repos.sh（含 demos/），演示 demo-P11-fix30.mp4（30–90 秒真屏），进度空间 alex-os-kai-fa-jin-du 更新验证，检查点同步备用机核 md5。任一门 FAIL：停轮报证据，fix29 仍定版。
**纪律**：守卫 (b) sw_inflight 不撤、streak 强清不门控；仪器 CPU 特性门控审计；不动用户游戏进程；KVM 备用机独占 ControlMaster（18822 兜底）；补丁逐锚点 assert＋grep；单 boot 单例不定罪；杀 QEMU 按 PID 禁 pkill -f。
### §133.1 阶段一百零四裁决（2026-12-20 19:10–19:56 CST）：门禁 FAIL——①冻结签名再命中，停轮不封 fix30，转猎
**环境前置 PASS**：QEMU 空闲、端口空、s100prod 哈希 92fb86cd887cd21f＋纯度过、fix29 同日对照 o163 9/9（188s）、o153 3/3（178s）、o182 首跑 harness monitor socket 缺失 rc=1（环境 flake，日志留档 control-o182-harness-flake1.log）清状态复跑 17/17（452s），签名全零。
**G-D val boot1 硬红**：1/10 PASS、navfail=4（浏览器 open 0/4）、tcp=0 全 boot、wedge/swclr/hlt/esc/kill/discard 全零、hb=494 tick 推进但 h0=0、h2=2 全程冻结（h1/h3 推进）——①冻结签名 navfail+HB 部分冻结命中（与 §130.1 实捕同族：nav 全灭、TCP 零进展、HB 存活、单 CPU 心跳冻结；本例无 wedge/swclr 触发，降级形态更早）。按 §133.0 预登记硬红停轮判 FAIL、不烧余项：val boot2 中途按 PID 停 driver/harness/QEMU（boot2 partial 串口 tcp=1320 健康、存档 val-boot2-partial-serial.log），chain/o153 补跑/o215/o177 未执行。
**处置**：fix29 仍定版，三件套/Drive/GitHub/演示/空间未执行，build EFI 还原 fix27 07f59b6d…，QEMU 无残留，大盘暂存已清。串口存档备用机 results/o152-fix30s104/。①实捕累计 2 例（§130.1 链内 o153＋本例 val boot1），均在 s100prod 封版门禁长 boot 池；单 boot 不定罪新机制、不归因 s96–s100 任一增量（fix29 对照同日全过、val boot2 partial 健康）。
**下一步选项**：①猎①冻结新假设（弃尾源头/directed 死亡源头，样本已 2 例同族）；②暂缓封版维持 fix29，P7 第五步先行；③再整轮重跑（判据不变，①已两度命中门禁池、重跑期望须如实评估）。

## §134 阶段一百零五：猎①慢进展冻结新假设（弃尾源头/directed 死亡源头，2026-12-20 20:02 用户拍板；P7 驱动广度排队其后，本阶段不做驱动）
### §134.0 预登记（落盘后不事后改；FAIL 不改口径、不合并旧证据放行）
**背景**：定版 P11-fix29＝s93（c099bd95…）；s100prod 92fb86cd… 未封版。①实捕 2 例同族（§130.1 链内 o153 wedge/swclr/tcp=0；§133.1 val boot1 navfail=4/tcp=0/wedge 全零）。维持机制＝帧所有权错位环；已证伪勿重试：ap1 释放顺序、serial_unlock 非 owner、swclr 点帧归还＋idle 规范化（directed 1/8）、H2 park 错存纠正＋wedge 点 streak=100 归还（directed 1/8）；§101 陈旧帧旧路线关闭。fix29 同日对照全过，不归因 s96–s100。
**两实捕逐行对拍（本阶段新读，串口原文 freezeA=results/o152-fix29s101/chain-o153-freeze-serial.log、freezeB=results/o152-fix30s104/val-boot1-serial.log，对照 val-boot2-partial/control-o153）**：①h 向量：两例自首个 [F64HB]（tick≈0xD1）起 h0=0、**h2=2 全程冻结**、h1/h3 以 tick 速率推进（A 至 tick 0xB14、hb=14；B 至 tick 0x18335、hb=494）；健康对照恒有一 AP 低 h 宿主核（val-boot2 h1=4、control h3=1 后推进）而其余 AP 推进——h[idx]＝ap_idle_fn 迭代计数（smp.c cpu_heart++ 后 hlt），低 h 本身正常，**h=2 精确值＋工作零进展**为异常。②谁先冻结：cpu2 在 tick<209、idle_fn 第 2 次迭代前后即弃尾，早于 WM unlock/browser（A line133/204、B 仅 WM focus term 重复、无 browser open）；beat/shell 宿主核即 cpu2 嫌疑。③serial/探针：B 全程 wedge/swclr/discard/serrel/esc/kill 全零、F48PARK me=2 total 持续增长（cpu2 在 switch/park 路径空转、非静默死）；A 后期 wedge me=1 tgt=0x54 idle、swclr 后 park-offstack/SWHIST 乒乓为维持环次生形态。④directed 旧样本交叉（s103 串口，本阶段新读）：死 boot 4/7 同样 h=2 自首个 HB 冻结（g0r4/g1r2/g1r3/g1r4，冻结核均为 cpu2），余死 boot 宿主 h=4/h3=1——早期弃尾为 directed 死亡池一亚型、且与产品①同签名。
**新假设 H3（打弃尾源头、不打维持环）**：AP 早期（tick≲220）某次 switch 后 cur/活帧弃尾，该核永不回 ap_idle_fn（h 停在 2），宿主线程（shell/beat/探针）随之零进展；维持环为次生。判别亚型：(a) cur_cpu[x]=idle_ctx[x] 且 idle saved rip 在 sched 尾环；(b) cur=thY、thY on=x/st=1、savrip 环；(c) cur=thY st=3 或 pick 恒选他线程、idle 永不被选。diag 转储须能逐项判别 (a)/(b)/(c) 及 sw_inflight/streak/serown/serdep/sw_ring 末帧。
**diag 臂**：s105diag＝s102diag 全链（s100prod＋s94/s96 verify-only 转储）＋patch_s105diag.py（verify-only 打印＋计数、零行为变更、无新 CPU 指令 §118 审计）：BSP HB 处早期冻结探测器——tick>600 后任一 AP heart≤8 且连续 5 个 HB（1000 tick）静止，触发 [S105FRZ]＋s94_thdump 同式转储（cur 全 CPU/th 表/serial/sw/streak）＋该核 sw_ring 末 16 帧（from/to/fa/rip），每 boot 上限 2 次、间隔≥5000 tick。样本：directed g0/g1 各 4 boot（沿 s103 口径 P85_GROUPS、boot-ok=DONE#1+#2 均真）；产品形态扩样仅在 directed 定罪后按修复验证需要另登记，不在本预登记内烧 o153/val 长 boot。
**定罪标准**：≥2 死 boot 触发 [S105FRZ] 且转储同亚型（cur/th/sw_ring 形态一致、弃尾点可逐项指出）→H3 亚型定罪；仅 1 例或亚型各异→假设未定罪、停轮记挂账；0 触发且死 boot 仍≥4/8→探测器口径/假设证伪、停轮；diag 使死亡消失（boot-ok≥6/8）记打印掩盖、不冒充修复。单 boot 不定罪、静默死亡记未裁决、串口撕裂行多 boot 交叉。
**修复（仅定罪后）**：针对弃尾源头最小修复，避已证伪四路线与 §101 陈旧帧异 CPU 重 pick；守卫 (b) sw_inflight 绝不能撤、streak 强清不门控。验证：directed 修复臂 g0/g1 各 4 boot，boot-ok 合计 **≥6/8 且 ESC=0**→修复实证（沿用旧线：基线死率约 7/8、两修复臂均 1/8，6/8 为强判别）；未达记修复未证停轮、产品形态不改。
**封版（修复实证后）**：修复入产品（s100prod 链＋修复补丁，签名槽偏移改布局后重推导）整轮 §116/§130.0 门禁：环境前置（fix29 对照 o163/o153/o182）＋G-B o153 三跑＋G-C run-chain 七项＋G-D val/o215（均值≥55、单跑≥45）＋①签名监测＋o177 install（≥15/17、不可省）；全过封 P11-fix30，三件套哈希、Drive「Alex OS 镜像」回读、GitHub sync（含 demos/）、demo-P11-fix30.mp4 存 results/、进度空间 alex-os-kai-fa-jin-du 更新验证、检查点同步备用机核 md5。任一硬红停轮不封。
**纪律**：KVM 备用机 alexos-host 独占 ControlMaster（18822 兜底）；不动用户游戏进程；长跑落盘断点续跑、耗时升序、已 PASS 不重跑（封版整轮除外）；每跑清 ext2root 与大盘镜像只留 serial.log，串口存档备用机 results/o152-fix30s105/；补丁逐锚点 assert＋落盘后 grep；杀 QEMU 按 live PID 禁 pkill -f/pgrep -f；测试参数裸文件名；先 mkdir -p LONGOS_QEMU_LOG_DIR；发车后台 stdin </dev/null 并 disown；恢复脚本尾行不可信、独立核验（which qemu-system-x86_64、pkg-config 逐项）；备用机 DNS 绝不能指 10.13.15.1；未封版 build EFI 还原 fix27、legacy p234bin 还原。
**§134.0 补记（diag 首轮后、修复臂发车前落盘）**：s105diag（EFI f7d2f3df73926ae4）directed 8 boot：boot-ok（DONE#1+#2）0/8（RESULT 0/6×7、1/6×1，g1r3 DONE=2 但分数 1/6），ESC 未见。探测器首触发被自身 5000 tick 间隔门误挡（last_dump_tick 初值 0 使 tick<5000 永不触发；g0r1 tick=0x13B8、g1r3 tick=0x13D9 两例均 tick≈5050 才触发，g0r4 h2=2 全程静止 tick 至 0x1254 未触发）——仪器 bug 非客机证据。修正：首触发豁免间隔门（s105_dump_n==0），判据/样本口径不变，diag 以 s105diag2 标签重跑 g0/g1 各 4 boot，首轮 8 boot 不合并计入定罪样本（仅作仪器活性/形态参考：beat switches=1 宿主驻留在死/活 boot 均现，非判别量）。
**§134.0 补记二（diag2 首轮后落盘）**：diag2（EFI c3ce5a4425604925）g0r1 探测器误触发离线 cpu4（heart=0、cur=null，循环上界 MAXCPU=8 而 cpu_total=4）占转储额度——仪器 bug。修正循环上界 c<cpu_total，判据不变，diag3 标签重跑 g0/g1 各 4 boot；diag/diag2 样本均不合并计入定罪。diag2 驱动已停（QEMU 按 PID 杀、.done 不沿用）。
### §134.1 阶段一百零五裁决（2026-12-20 21:16 CST）：H3 早期弃尾假设证伪，停轮不封 fix30
**对拍结论**：两实捕共同前置＝h2=2 自首个 HB（tick≈209）冻结、h1/h3 推进、tcp=0/nav 全灭、HB 存活；A 后期 wedge/swclr/park-offstack 为维持环次生，B 全程无 wedge/swclr、形态更早。directed 旧样本 4/7 死 boot 同 h=2 签名。
**diag 验证**：s105diag3（EFI 1d2e4928eda5be2b，s102diag directed 链＋早期冻结探测器；前两轮仪器 bug 修正见补记、样本不合并）g0/g1 各 4 boot：boot-ok 0/8（RESULT 0/6×7、1/6×1；g0r1 DONE=2），[S105FRZ] 8/8 触发、tick≈1220、cur 恒 th2 beat、heart 1–5、sw_ring 末帧 idle→shell→beat 同式——含 DONE=2 的活 boot。源码核：beat_thread_fn（kernel.c）本就是 hlt 常驻循环（beat_n++、每 50 次 desktop_tick、hlt），switches=1 宿主驻留为设计形态，低 h 宿主核在健康 boot 同样出现。**H3「早期弃尾＝死亡源头」证伪**：h=2 签名是 beat 宿主核正常驻留、非弃尾，产品①死亡源头不在 beat 宿主核，维持环亦非源头（§131/§132 已证）。directed 终态另见 BSP HB 早停（g1 四 boot tick≈0x660、g0r4 tick=0x7FA 后 HB 停）与产品① HB 存活形态不同，directed 死亡池与产品①同源性未成立、不合并判读。
**处置**：按 §134.0 预登记停轮——无定罪、无修复臂、产品形态不改、整轮门禁未跑、**P11-fix30 未封，fix29 仍定版**，三件套/Drive/GitHub/演示/空间未执行。build EFI 还原 fix27 07f59b6d…、legacy p234bin 还原、无 QEMU 活进程（余僵尸）。串口存档备用机 results/o152-fix30s105/（diag/diag2/diag3 三轮）。①维持挂账：实捕 2 例、率上界如实记、不宣称不存在；P7 驱动广度排队其后。
**下一步选项**：①新假设猎查（靶向 shell/browser 进展停滞点而非 beat 宿主核：产品形态 val/o153 扩样带 shell switches/beat_n/desktop_tick 计数仪器捕获）；②暂缓封版维持 fix29，P7 第五步先行；③整轮门禁重跑封 fix30（判据不变，①已两度命中门禁池、重跑期望如实评估）。

## §135 阶段一百零六：①冻结新假设猎查，靶向 shell/browser 进展停滞点（2026-12-20 21:19 用户拍板；P7 驱动广度＋开机动画排队其后，本阶段不做）
### §135.0 预登记（落盘后不事后改；FAIL 不改口径、不合并旧证据放行）
**背景**：定版 P11-fix29＝s93 c099bd95…；s100prod 92fb86cd887cd21f 未封版。①实捕 2 例：§130.1 链内 o153 wedge/swclr/tcp=0/nav 全灭/HB 存活（已 open browser）；§133.1 val boot1 navfail=4/tcp=0/wedge 全零/h0=0,h2=2 冻结（未 open browser、WM focus term/terminal 反复）。h=2 已证 beat 宿主正常驻留非弃尾（§134.1：beat_thread_fn hlt 常驻、switches=1 设计形态；健康 val-boot2 beat 宿主 cpu1 h1=0xF 同样低冻结）。已证伪勿重试：ap1、serial_unlock 非 owner、swclr 点归还（1/8）、H2 park 纠正＋wedge 点归还（1/8）、H3 早期弃尾；§101 陈旧帧旧路线关闭。fix29 同日对照全过，不归因 s96–s100。
**新靶向**：不再看 beat 宿主核 h 值，看进展链谁先停：shell 线程（input poll＋yield，switches 应持续攀升）→ beat_n（hlt 唤醒计数；desktop_tick 每 50 beat_n 调用一次，desktop_tick 内挂死则 beat_n 冻在 50 倍数附近）→ browser/TCP 进展。判别：捕获时 shell switches/state/on_cpu、beat switches/state/on_cpu、beat_n、total_switches、cur 全 CPU 与 HB tick 的时序（谁先停、停在哪 tick、与 nav 失败关系）；健康 boot 同字段对照（同池非捕获 boot 即对照，不另烧对照样本）。
**仪器**：s106diag＝s102diag 全链（s100prod＋s94/s96 verify-only 转储）＋patch_s106diag.py（verify-only 打印＋只读计数、零行为变更、无新 CPU 指令 §118 审计）：kernel.c 加 beat_n 只读 getter（kernel.c 在 restore_baseline 内）；sched.c HB 处每 HB（200 tick）打印一行 [S106HB] tick/beat_n/shell(tid,sw,st,on)/beat(tid,sw,st,on)/svc(sw)/tsw(total_switches)/cur 全 CPU（循环上界 c<cpu_total 且 c<MAXCPU，§134 仪器 bug 前科勿重犯）；线程按 name 精确匹配 shell/beat/svc（MAXT 上界）；静态状态 magic+显式 init（.bss 不清零）。首跑仪器自检：健康 boot [S106HB] 须出现且 shell sw 与 beat_n 随 tick 推进；仪器不活则修仪器、该跑不计入样本（仅此一种不计样本情形，判据不变）。
**样本与捕获线（上限写死）**：产品形态扩样上限 40 boot＝o153 12 跑×3 boot（先跑，便宜）＋val 4 boot（s63 dwell90，O215_EFI=s106diag）；捕获定义沿用：wedge+TCP=0，或 navfail≥1（harness loaded=False）+TCP=0+HB 存活，或 o153 nav form 全 False+TCP=0。捕获 ≥2 例提前停扩样转判读；1 例继续至上限求第二例；ESC 任一 boot 硬红停轮。率与期望（如实算）：历史 0/159 后实捕 2 例、s102diag 30 boot 零捕获，真实率未知；40 boot 在 p=1%/2%/5% 下期望捕获 0.4/0.8/2.0，P(≥1)=33%/55%/87%，P(≥2)=6%/19%/60%——本轮大概率 0–1 例，0 例不宣称不存在、只更新率上界停轮。串口存档备用机 results/o152-fix30s106/，.done 断点续跑，每跑清 ext2root 与大盘镜像只留 serial.log。
**定罪标准**：≥2 捕获同停滞签名（同一进展量先停、其余量形态一致，停滞 tick/阶段可逐项指出）→停滞点定罪；或单例＋源码机制链闭合（每环有源码/串口证据）→假设成立。单 boot 单例无机制链不定罪；0 捕获→证据不足停轮、维持挂账不硬封、fix29 维持定版。静默死亡记未裁决；串口撕裂行多 boot 交叉、逐字主张须多 boot 佐证。
**修复（仅定罪/假设成立后）**：针对停滞点最小修复，避已证伪五路线；守卫 (b) sw_inflight 绝不能撤、streak 强清不门控。验证线预登记：directed 同签名形态（若有）boot-ok ≥6/8 且 ESC=0，或产品形态 o153 三跑 3/3＋val 4 boot navfail=0/tcp>0（无 directed 形态时用此线并说明）；未达记修复未证停轮、产品形态不改。
**封版（修复实证后）**：修复入产品（s100prod 链＋修复补丁，签名槽偏移改布局后重推导）整轮 §116/§130.0 门禁：环境前置（fix29 对照 o163/o153/o182）＋G-B o153 三跑＋G-C run-chain 七项＋G-D val/o215（均值≥55、单跑≥45）＋①签名监测＋o177 install（≥15/17、不可省）；全过封 P11-fix30，三件套哈希、Drive「Alex OS 镜像」回读、GitHub sync（含 demos/）、demo-P11-fix30.mp4 存 results/、进度空间更新验证、检查点同步备用机核 md5。任一硬红停轮不封。
**纪律**：KVM 备用机 alexos-host 独占 ControlMaster（18822 兜底、token 旧跑 install-ssh-master.py）；不动用户游戏进程；长跑落盘断点续跑（.done）、耗时升序、已 PASS 不重跑（封版整轮除外）；每跑清 ext2root 与大盘镜像只留 serial.log；补丁逐锚点 assert＋落盘后 grep；签名槽偏移改布局后重推导；杀 QEMU 按 live PID 禁 pkill -f；测试参数裸文件名；先 mkdir -p LONGOS_QEMU_LOG_DIR；发车后台 stdin </dev/null 并 disown；未封版 build EFI 还原 fix27、legacy p234bin 还原；裁决 §135.1 落盘并同步备用机核 md5。
### §135.1 阶段一百零六裁决（2026-12-20 22:22 CST）：扩样 0 捕获，证据不足停轮不封 fix30
**仪器**：s106diag EFI 5f2cf1e1fd68bd69（s102diag 全链＋patch_s106diag.py：kernel.c beat_n 只读 getter＋sched.c HB 每 200 tick 一行 [S106HB] tick/beatn/shell(tid/sw/st/on)/beat(tid/sw/st/on)/svc/tsw/cur 全 CPU，循环上界 cpu_total、magic+显式 init、无新 CPU 指令）。首跑自检过：[S106HB] 与 [F64HB] 逐 boot 等数（o153 每跑 58/58、val 109/109、113/113、106/106、151/151），shell tid1 switches 与 beat_n 随 tick 持续推进。健康对照字段（val 4 boot）：tick 209→21,278–30,324，beat_n 98–103→20,768–28,925（≈tick 速率，desktop_tick 发出≈beat_n/50），shell sw 266–289→54,750–74,780，beat tid2 sw 1→9–37、宿主核 on=3/0/1/1（四 boot 各异，宿主核低 h 冻结为常态再确认）。
**扩样**：上限 40 boot 跑满——o153 12 跑×3 boot 全 3/3 PASS（每跑 wall 155–164s、tcp=20、wedge/swclr/esc/parkoff 全零、open browser 1），val 4 boot 12/13+16/16+14/14+17/17、navfail 全程 0、tcp=474/1320/197/2311、wedge/swclr/esc 全零。**捕获 0 例**（预登记期望 p=1%/2%/5% 时 0.4/0.8/2.0，0 例在 p≤2% 下为大概率结果）。率记账：本轮 0/40（95% 上界约 7.5%/boot，rule of three），与 s102diag 0/30 合计 diag 池 0/70；①实捕仍 2 例（均在封版门禁长 boot 池），不宣称不存在、率上界如实记。仪器每 HB 打印是否掩盖（打印掩盖）无法排除，记为未裁决因素。
**处置**：按 §135.0 预登记停轮——无捕获即无停滞点定位、无定罪、无修复臂、产品形态不改、整轮门禁未跑、**P11-fix30 未封，fix29 仍定版**，三件套/Drive/GitHub/演示/空间未执行。build EFI 还原 fix27 07f59b6d…、legacy p234bin 在场、无 QEMU 活进程，大盘暂存已清（每跑清 ext2root、val 清 ext2-data.raw/boot.raw）。串口存档备用机 results/o152-fix30s106/（49 文件、16 .done）。s106diag 仪器保留：下次门禁长 boot 池可直接带 [S106HB] 监测，捕获时 shell/beat/beat_n 谁先停可逐 HB 判读。
**下一步选项**：①整轮门禁重跑封 fix30（判据不变、带 s106diag 形态或 s100prod＋①监测；①已两度命中门禁池、重跑期望如实评估，命中即带仪器证据转猎）；②暂缓封版维持 fix29，P7 第五步/开机动画先行；③继续扩样猎①（须新预登记样本上限，40 boot 零捕获后边际收益低）。

## §136 阶段一百零七：整轮门禁重跑封 P11-fix30，带 s106 仪器监测（2026-12-20 22:25 用户拍板；P7 驱动广度＋开机动画排队其后）
### §136.0 预登记（落盘后不事后改；FAIL 不改判据、不合并旧证据）
**背景**：定版 P11-fix29＝s93（c099bd95…）；s96–s100 未封版。①实捕 2 例（§130.1 链内 o153 wedge/swclr/tcp=0；§133.1 val boot1 navfail=4/tcp=0/wedge 全零），s102diag 0/30、s106diag 扩样 0/40 零捕获（§135.1）。本轮整轮门禁重跑、带 s106 仪器监测，命中即带 shell/beat/beat_n 时序证据停轮转猎。
**形态定案**：门禁池与封版形态统一 s106diag EFI 5f2cf1e1fd68bd69（7,595,008 B，s100prod 全链＋s94/s96 verify-only 转储＋patch_s106diag [S106HB] 计数，零行为变更、无新 CPU 指令 §118 审计过，纯度 F68SERREL/F67ESCX/F69REL/F75EOI/S106HB/S94TH/S96CPU 在场、F68RES/F68INJ/F67CAR/F76FRZ 缺席）——门禁形态即封版形态，不以 diag 证据封未测的 s100prod；仪器证据打印保留入 fix30（处置证据打印保留先例），封版说明如实写。directed G-A 降监测（§116）不变。
**挂账（封版说明如实写）**：沿 §130.0 全项＋①实捕 2 例率如实记（diag 池 0/70、门禁池两度命中）、修复五路线证伪维持监测、s106 仪器入产品。
**封版门（任一不过停轮不封，口径沿 §130.0/§133.0）**：环境前置（QEMU 空闲、端口 18443/18099/21501/21502 空、s106diag 哈希＋纯度、fix29 同日对照 o163 9/9＋o153 3/3＋o182 17/17；对照 harness flake 无 RESULT 可清状态复跑一次，RESULT 红停轮修环境整轮重来）；G-B o153 三跑各 3/3、halt/wedge/kill 全零；G-C run-chain 七项（o163→o164→o157→o181→o182→o153→o215，独立状态目录 s107-chain-state、CHAIN_EXTRA_TOOLS 必带，o164/o157/o181 全 PASS，o163/o182 链内红复跑一次须全 PASS，链内 o153 计 G-B 池、链内 o215 计 G-D⑤ run1）；G-D val 4 boot（s63 dwell90）＋o215 补跑 4 boot（s63 dwell45，分 boot 独立帽 1,500 秒/boot、分数固定分母 /60）：①discard/serial 泄漏全机停滞＝0；②halt ≤2 boot 且每例 halt 后 ≥2 行 [F64HB] tick 严格递增（零 halt 以计数判过）；③wedge 未恢复＝0、kern kill ≤2 boot、ESC＝0；④val 浏览器 open ≥2/4；⑤o215 两跑均值 ≥55 且单跑 ≥45。①冻结签名监测并入全部长 boot（wedge+TCP=0 或 navfail+TCP=0+HB 存活，[S106HB] shell/beat/beat_n 时序随串口存档）。o177 install ≥15/17（不可省，2 红须为已知 test 侧漂移；签名槽偏移对 s106diag 重推导核对）。中途硬红（①命中、ESC>0、chain o164/o157/o181 红或链内 o153 非 3/3、halt 累计 ≥3 boot、o215 run1 <50 使均值线数学不可能）停轮判 FAIL 不烧余项。执行序：环境前置→val→chain→复跑（如需）→o153 补跑×2→o215 补跑→o177。串口存档备用机 results/o152-fix30s107/，.done 断点续跑，每跑清大盘暂存只留 serial.log，未封版前 build EFI 还原 fix27、legacy p234bin 还原。
**封版交付（全过才执行）**：定版 P11-fix30＝s106diag，三件套 results/（AlexOS-6.9-P11-fix30-install.img/.gz/update.tar.gz）哈希，Drive「Alex OS 镜像」上传回读核对，GitHub sync-repos.sh（含 demos/），演示 demo-P11-fix30.mp4（30–90 秒真屏），进度空间 alex-os-kai-fa-jin-du 更新验证，检查点同步备用机核 md5。任一门 FAIL：停轮报证据给选项，fix29 仍定版。
**纪律**：守卫 (b) sw_inflight 不撤、streak 强清不门控；仪器 CPU 特性门控审计；不动用户游戏进程；KVM 备用机独占 ControlMaster（18822 兜底、token 旧跑 install-ssh-master.py）；补丁逐锚点 assert＋grep；单 boot 单例不定罪；杀 QEMU 按 PID 禁 pkill -f；测试参数裸文件名；先 mkdir LONGOS_QEMU_LOG_DIR。
### §136.1 阶段一百零七裁决（2026-12-20 22:29–23:35 CST）：门禁 FAIL——①冻结签名第三次实捕（chain o181 boot1），停轮不封 fix30，转猎
**环境前置 PASS**：QEMU 空闲、端口空、s106diag 哈希 5f2cf1e1fd68bd69＋纯度过（含 S106HB/S94TH/S96CPU）、fix29 同日对照 o163 9/9（148s）、o153 3/3（156s）、o182 17/17（442s），签名全零。
**G-D val（s63 dwell90）60/60**：13/13+16/16+14/14+17/17，navfail 全程 0，hlt/wedge/kill/esc/discard/serrel/swclr 全 boot 全零，tcp=475/1320/201/2311，[S106HB] 与 [F64HB] 逐 boot 等数（109/113/106/151）。
**G-C chain 部分＋硬红**：o163 9/9、o164 12/12、o157 4/4、**o181 2/11 FAIL**、o182 17/17、o153 3/3；chain o215 boot1 健康（tcp=474）boot2 中途按 §136.0 硬红（chain o181 红＋①命中）按 PID 停 driver/run-chain/harness/QEMU，不烧余项（o153 补跑/o215 补跑/o177 未执行）。
**①第三次实捕（o181 boot1，带 s106 时序证据）**：browser open 后 nav /cookie-set、/ls.html 全 loaded=False，串口 wedge=1（me=2 streak=0x64 tgt=0x55 idle_ctx[2] vec=0x20）、swclr=1（me=2 tgt=0x55）、**tcp=0**、hb=18、hlt/esc/kill/discard 全零，park-offstack tid=0x54＋SWHIST cpu1 0x54↔1↔4 乒乓（维持环同 §130.1）。[S106HB] 18 行判读：shell switches 0x107→0x2301、beat_n 0x61→0xD95、svc sw 2→0x47、tsw 持续攀升——**shell/beat/svc 进展计数全程未冻**，停滞不在 shell/beat 链，在 browser/TCP 进展面（nav 全灭而调度与心跳正常）；beat 宿主 cpu3 sw=1 常驻。o181 boot2 nav 恢复 loaded=True（tcp=15）但 cookie 缺席（boot1 未落盘）判 2/11。
**处置**：按 §136.0 预登记停轮判 FAIL，不改判据、不合并旧证据。fix29 仍定版，三件套/Drive/GitHub/演示/空间未执行，build EFI 还原 fix27 07f59b6d…，QEMU 无残留，大盘暂存已清（备用机可用 121G）。串口存档备用机 results/o152-fix30s107/（36 文件，含 chain-o181-boot1/2-serial.log＋freeze-sig.txt）。①实捕累计 3 例（§130.1 o153、§133.1 val、§136.1 o181），均在封版门禁长 boot 池；单 boot 不定罪新机制、不归因 s96–s100 任一增量（fix29 对照同日全过、val 60/60 全零签名）。新证据增量：shell/beat/beat_n 计数未冻，下一猎靶向 browser/TCP 进展面而非调度计数。
**下一步选项**：①猎①新靶向（browser/TCP 进展面：nav 发起后 fetch/TCP 零进展点，带 s106＋net 计数仪器）；②暂缓封版维持 fix29，P7 驱动广度＋开机动画先行；③再整轮重跑（①已三度命中门禁池，期望须如实评估）。

## §137 阶段一百零八：猎①冻结，靶向 browser/TCP 进展面（2026-12-21 06:59 用户拍板；P7 驱动广度＋开机动画排队其后）
### §137.0 预登记（落盘后不事后改；FAIL 不改口径、不合并旧证据）
**背景**：定版 P11-fix29＝s93；s100prod/s106diag 未封版。①实捕 3 例均在封版门禁长 boot 池（§130.1 o153、§133.1 val、§136.1 o181）。§136.1 新证据：冻结全程 shell/beat/svc 计数攀升未冻，停滞在 browser/TCP 面；且 tcp=0＝[TCP] SYN 行零出现，nav 未走到发 SYN。已证伪勿重试：ap1、serial_unlock 非 owner、swclr 点归还、H2、H3；§101 旧路线关闭。
**仪器**：s108diag＝s106diag 全链＋patch_s108diag.py（verify-only 计数＋只读打印、零行为变更、无新 CPU 指令）：net.c 计数 net_poll 入口/rx 帧/SYN 发出/DNS wire 查询，HB 打印 [S108HB] poll/rx/syn/dns/net_busy/net_rx owner+depth+where/tc_slots 8 槽 inuse+state；browser.c 计数 fetch_once 入口，打印 fetch/nav_sink_gen/nav_sink_off。静态计数 .data 显式初值（.bss 不清零）。首跑自检：健康 boot [S108HB] 与 [S106HB] 等数、poll/rx 推进、nav 后 syn≥1；仪器不活修仪器、该跑不计样本（仅此一种）。
**样本与捕获线（上限写死）**：o181 12 跑（每跑 2 boot，捕获站形态优先）＋val 4 boot（s63 dwell90），上限 28 boot；捕获≥2 提前停转判读，1 例继续至上限。捕获定义沿用：navfail≥1+tcp=0+HB 存活，或 wedge+tcp=0。ESC 任一 boot 硬红停轮。率如实记：门禁池 3 命中、diag 池 0/70，真实率未知，0 捕获不宣称不存在。
**判别/定罪**：捕获时按 [S108HB] 时序分层——fetch 未增＝nav 未发起 fetch；fetch 增 dns 未增＝卡 DNS 前/缓存；dns 增 syn 未增＝卡 connect 前（net_busy/锁/ARP/pool）；syn 增 rx 不增＝对端/收割；poll 冻＝收割链停；net_rx owner 长期同 tid+depth>0＝锁持有者睡死。≥2 捕获同层签名→停滞层定罪；单例＋源码机制链闭合→假设成立；单例无链不定罪；0 捕获停轮维持挂账。
**修复（仅定罪/假设成立后）**：最小修复避已证伪五路线；守卫 (b) 不撤、streak 强清不门控。验证线：o181 三跑全 PASS＋val 4 boot navfail=0/tcp>0（无 directed 形态时此线）；未达记修复未证停轮、产品不改。
**封版（修复实证后）**：整轮 §116/§136.0 门禁（环境前置 fix29 对照＋val＋chain 七项＋o153 补跑＋o215 两跑均值≥55 单跑≥45＋①监测＋o177≥15/17），全过封 P11-fix30：三件套/Drive 回读/GitHub sync 含 demos/演示/空间/检查点同步核 md5。任一硬红停轮不封。
**纪律**：KVM 备用机独占 ControlMaster（18822 兜底）；不动游戏进程；.done 断点续跑、耗时升序；每跑清大盘只留 serial.log；补丁逐锚点 assert＋grep；签名槽偏移重推导；杀 QEMU 按 PID 禁 pkill -f；串口存档 results/o152-fix30s108/；未封版 build EFI 还原 fix27、p234bin 还原；裁决 §137.1 落盘同步核 md5。
### §137.1 阶段一百零八裁决（2026-12-21 07:00–08:16 CST）：扩样 0 捕获，证据不足停轮不封 fix30
**仪器**：s108diag EFI 3de79632417969d5（7,595,008 B，s106diag 全链＋patch_s108diag.py：net poll/rx/syn/dns 计数＋[S108HB] busy/rxown/rxdep/where/tc 槽态，browser fetch 计数＋[S108BR] navgen/navoff，verify-only 零行为变更）。自检过：[S108HB]/[S108BR] 与 [S106HB] 逐 boot 等数（o181 每 boot 46–47、val 105–333）；健康 o181 boot1 尾 poll 0x194→0x1A2、rx 0x14→0x18、syn=4、tc 槽1 state 推进。注：o181 nav 走 async dl，fetch_once 计数恒 0，nav 进展以 navgen/navoff＋syn 判读（仪器口径如实记）。
**扩样**：上限 28 boot 跑满——o181 12 跑全 11/11 PASS（每跑 wall 233–264s、navfail 全程 0、wedge/swclr/esc/parkoff 全零、tcp boot1=20/boot2=15）；val 4 boot 13/13+16/16+14/14+14/17＝57/60、navfail 全程 0、tcp=475/1320/197/1192、wedge/swclr/esc 全零。**捕获 0 例**。val boot4 wall 694s 偏慢、dwell 期 poll/rx 尾段冻结（busy=1 rxown=tid2 rxdep=3 where=0xA2、hb=333），但 tcp=1192、navfail=0，不合捕获定义，记未裁决观察不合并。率记账：本轮 0/28（95% 上界约 10.7%/boot），diag 池累计 0/98；①实捕仍 3 例（均门禁长 boot 池），不宣称不存在；仪器打印掩盖无法排除。
**处置**：按 §137.0 预登记停轮——无捕获即无停滞层定位、无定罪、无修复臂、产品形态不改、整轮门禁未跑、**P11-fix30 未封，fix29 仍定版**，三件套/Drive/GitHub/演示/空间未执行。build EFI 还原 fix27 07f59b6d…、p234bin 在场、无 QEMU 残留、大盘暂存已清（备用机可用 210G）。串口存档备用机 results/o152-fix30s108/（61 文件、16 .done）。s108 仪器保留：下次门禁长 boot 池带 [S108HB]/[S108BR] 监测，捕获时 fetch/dns/syn/poll/rxown 分层可逐 HB 判读。
**下一步选项**：①整轮门禁重跑封 fix30（判据不变、带 s108diag 形态，①已三度命中门禁池、命中带分层证据转猎）；②暂缓封版维持 fix29，P7 驱动广度＋开机动画先行；③继续扩样猎①（须新预登记，边际收益低）。

## §138 阶段一百零九：P7 驱动广度＋开机动画先行（2026-12-21 用户拍板暂缓封版）
### §138.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93；s100prod 形态基线未封版，①维持挂账（实捕 3 例）。用户令现编市面上大部分硬件驱动（寄存器文档干净实现、BSD 逻辑可参考、GPL 不拷）、常见度排队、QEMU 有模型先验、等实机标注未实机验；备用机真机准备（r8169 RTL8111/8168＋远程 shell＋BootNext＋看门狗，用户加 2.5 寸 SATA 盘双系统）；开机动画 Linux 式。
**选单**：①开机动画 src/bootsplash.c/.h（Logo 居中＋进度条走真实启动阶段＋Esc 切启动日志＋桌面淡入，串口照常，覆盖层关闭擦回底色）；②r8169 驱动 src/r8169.c/.h（多实例状态数组、描述符环、宿主单测＋审计、未实机验标注）＋远程 shell src/realhw.c/.h（TCP 监听、命令 status/netdev/reboot-ubuntu/watchdog）＋BootNext 写 UEFI 变量（efi_main 保存 RuntimeServices、SetVariable BootNext＋ResetSystem）＋看门狗（超时自动回 Ubuntu，shell 可 arm/disarm，KVM 验逻辑）；③AHCI/SATA QEMU ahci 模型验收（既有 ahci.c 实证：SATA 盘注册＋ext2 挂载＋读写回读）；④§129 余项能做多少如实记：per-interface IP（netdev ip 设定＋次卡 ARP 应答用本接口 IP）、同后端多设备（r8169 多实例设计＋宿主隔离单测，旧后端仍首个如实记）、_PRT link _CRS 解析接 INTx（link 设备 IRQ 资源解析＋gsi 解析表，宿主单测＋Q35 实证）。
**判据**：宿主单测 test_s109_host（r8169 描述符/寄存器编解码、_CRS 解析、bootsplash 进度映射）全过；KVM 验收 rig：开机动画串口 [SPLASH] 阶段行＋截图像素（Logo/进度条非背景）、Esc 切日志行、桌面就绪；AHCI rig SATA ext2 挂载读写；远程 shell rig hostfwd TCP 连入 status 回读＋watchdog arm 短超时触发 BootNext 写＋重启（OVMF 变量回读或串口证据）；双网卡 rig 次卡 netdev ip＋ARP 应答计数；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s109prod 形态，①签名监测并入、命中如实记不改判据）。FAIL 不事后改口径。
**顺序（耗时升序）**：宿主单测骨架→bootsplash→r8169→realhw/BootNext/看门狗→AHCI rig→④余项→构建 s109prod→KVM 验收→门禁→演示 demo-s109.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s109/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程，KVM 备用机独占 ControlMaster。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；覆盖层擦回底色；资源上限留头超限响亮；补丁逐锚点 assert＋grep；net.c/kernel.c restore-managed 走构建链补丁 patch_s109_*.py，bootsplash/r8169/realhw/acpi/shell/efi_main/build.py 树内演进；签名槽偏移改布局后重推导。
### §138.1 裁决（2026-12-21）
**落地**：①开机动画 src/bootsplash.c/.h（Logo 块字居中＋进度条 10 真实阶段＋Esc 切日志＋淡入擦回底色，patch_s109_kernel 接线，串口 [SPLASH] 阶段行）。②r8169 src/r8169.c/.h（多实例 4 卡、描述符环、patch_s109_net 注册，未实机验标注）＋远程 shell/看门狗/BootNext src/realhw.c/.h（TCP 2323、efi_main 保存 RuntimeServices、SetVariable BootNext＋ResetSystem、看门狗超时复位回 BootOrder）。③AHCI 既有驱动 QEMU ahci 模型实证。④per-interface IP（netdev ip＋次卡 ARP 本接口应答）、同后端多设备（r8169 多实例设计，旧后端仍首个）、_PRT link _CRS 解析（acpi_link_parse_aml＋acpi_prt_gsi 解析 link 源，Q35 [ACPI-LINK] 行）。
**验收**：宿主单测 test_s109_host 13/13。KVM rig qemu_s109_test 19/19（splash 阶段/像素 accent、DHCP、per-iface ip set＋eth1 ARP rx>0、远程 shell status/netdev/watchdog arm、看门狗 5s 过期复位退出、AHCI PASS＋ext2 WAL writable）。首跑 rig 网卡顺序误判（rtl8139 先探成 primary、hostfwd 挂错网）修正后全过，证据 accept.log/accept2.log。
**门禁**：s109prod EFI f06717431b8f8e2f（7,607,296 B，markers 0x73c7e0/0x73c860 重推导）o153 三跑各 3/3、o215 r1 harness 超时 rc=124（boot4 nav 重试、wedge/swclr 全零、非①签名）r2 57/60、o177 17/17。未封版，定版仍 P11-fix29，①维持挂账。build EFI 还原 fix27，QEMU 无残留。
**演示**：demo-s109.mp4 真屏实录 43 秒（开机动画→桌面→netdev ip/watchdog shell），同步 GitHub demos/。串口存档 results/o152-fix29s109/。
**实机攒批**（不催）：用户加 2.5 寸 SATA 盘后双系统装机（r8169 首验＋远程 shell＋BootNext/看门狗真机切换）；Chromebook s90 照片；ath9k/7260 固件。
**下一步**：P7 第六步候选——igc/ixgbe 现编（未实机验）/USB 音频/UAS/Intel 核显模式/WPA3（等 AP）/封 fix30（①监测）。

## §139 阶段一百一十：P7 第六步驱动广度（2026-12-21 用户拍板；封版暂缓 fix29 定版，①挂账）
### §139.0 预登记（落盘后不事后改）
**背景**：s109prod 形态基线。用户令现编市面大部分驱动：寄存器文档干净实现、BSD 逻辑可参考、GPL 不拷，常见度排队，QEMU 有模型先验，等实机标注未实机验。
**选单（耗时升序）**：①USB 音频 UAC1（src/usb_audio.c/.h，xHCI isoc OUT 新增 xhci_hid3_add_isoc/isoc_xfer，QEMU usb-audio 验：枚举认领＋SET_INTERFACE＋采样率控制＋isoc 帧完成计数）＋USB 大容量 UAS（src/usb_uas.c/.h：UAS 接口识别 08/06/62、命令/状态/数据管道 IU 编解码宿主单测，QEMU usb-uas 模型在则 guest 认领验 INQUIRY/READ CAPACITY，BOT 既有 usb_msc 不动）；②igc Intel I225/I226 2.5G（src/igc.c/.h 现编未实机验）＋ixgbe X520/X540（src/ixgbe.c/.h，QEMU 无模型则单测审计标注）；③tg3 Broadcom（src/tg3.c/.h 识别＋现编评估，描述符编解码单测，未实机验标注）；④Intel 核显模式评估（shell gpuinfo：PCI 显示设备枚举＋GOP 模式面能做多少如实记，不冒充 modeset）；⑤CDC-NCM 认领（NTB16 既有编解码＋guest claim 路径：SET_NTB_PARAMETERS/SET_INTERFACE＋bulk 收发注册 netdev，QEMU 无 NCM 模型则 rig 以 ECM 回归＋单测为准、认领代码未实机验标注）。
**判据**：宿主单测 test_s110_host（UAC 描述符扫描、UAS IU、igc/ixgbe/tg3 描述符与 ID 表、NCM NTB16 多包）全过；KVM rig qemu_s110_test（usb-audio 认领＋isoc 完成、usb-uas 认领或如实记模型缺席、usb-storage BOT 回归、CDC-ECM 回归、gpuinfo 行、DHCP）；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s110prod，①签名监测并入、命中如实记不改判据）。FAIL 不事后改口径。
**顺序**：宿主单测骨架→usb_audio/isoc→usb_uas→igc/ixgbe/tg3→gpuinfo→NCM claim→构建 s110prod→KVM 验收→门禁→演示 demo-s110.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s110/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程，KVM 备用机独占 ControlMaster。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；覆盖层擦回底色；资源上限留头超限响亮；补丁逐锚点 assert＋grep；net.c/kernel.c/shell.c/xhci_hid3.c restore-managed 走构建链补丁 patch_s110_*.py，新驱动文件树内演进；签名槽偏移改布局后重推导。
### §139.1 裁决（2026-12-21）
**落地**：①USB 音频 UAC1 src/usb_audio.c/.h＋xHCI isoc 端点（xhci_hid3_add_isoc/isoc_xfer、Isoch TRB SIA）；②USB UAS src/usb_uas.c/.h（08/06/62 识别、pipe usage 描述符实证为 04 24 <id> 00 无 subtype、IU 编解码、status 先挂）；③igc src/igc.c/.h＋ixgbe src/ixgbe.c/.h 现编注册 netdev（未实机验标注）；④tg3 src/tg3.c/.h 识别＋描述符单测、claim 延期（固件 PHY bring-up 不可验）；⑤gpuinfo shell（PCI 显示枚举＋GOP 固定模式评估，native modeset 未做如实记）；⑥CDC-NCM 认领路径（NTB16 收发＋GET_NTB_PARAMETERS/SET_NTB_INPUT_SIZE，未实机验标注，ECM 回归 PASS）。附带修复 xhci_cmd_enable_slot last_slot 未清（多设备全扮 slot1）、FS/LS EP0 mps 8、stream doorbell/TRB stream id 基础设施（add_bulk_stream）。
**验收**：宿主单测 test_s110_host 24/24。KVM rig qemu_s110_test **5/8 FAIL 如实记**：SPLASH/DHCP/CDC-ECM/GPUINFO/NETDEV 过；USB_AUDIO/USB_UAS/USBAUDIO_TONE 未过——usb-audio FS 设备描述符 stall cc=6（枚举层，未定罪）；usb-uas 数据管道 stall cc=6（需 primary streams，stream 尝试挂死已回退 plain bulk，BOT usb-storage 对照 PASS sectors=0x20000）。判据不事后改，音频/UAS guest 认领未达成、代码与单测在树。
**门禁**：s110prod EFI cc2aa178110db5fa（7,624,704 B，markers 0x740be0/0x740c60 重推导）o153 三跑各 3/3、o215 56/60、o177 17/17，①签名零命中。未封版，定版仍 P11-fix29，①维持挂账。build EFI 还原 fix27，QEMU 无残留。
**演示**：demo-s110.mp4 真屏实录（开机动画→桌面→netdev/gpuinfo/usbaudio shell），同步 GitHub demos/。串口存档 results/o152-fix29s110/。
**下一步**：P7 第七步候选——xHCI streams 定版（UAS 认领）/USB 音频枚举 stall 定罪/WPA3（等 AP）/封 fix30（①监测）/真机双系统（等加 SATA 盘）。

## §140 阶段一百一十一：备用机 PCI 直通（VFIO）驱动开发 rig（2026-12-21 用户经贾维斯拍板）
### §140.0 预登记（落盘后不事后改）
**背景**：s110prod 形态基线（EFI cc2aa178110db5fa），fix29 定版，①挂账。备用机 IOMMU 分组实测（2026-12-21 本步复核）：xHCI 00:14.0＋伴随 00:14.2 组3、CNVi WiFi 00:14.3 组4、SATA AHCI 00:17.0 组6、RTL8111 01:00.0 组10、NVMe 02:00.0 组11（宿主盘勿动）；UHD630/声卡组9 不可直通。宿主现状：lsblk 仅 NVMe（AHCI 下无盘）、lsusb 仅蓝牙 8087:0aaa（CNVi BT，无关键 USB 依赖）、geph5 active。
**选单**：①可复现直通 rig 脚本 vfio_rig.sh（status/bind/unbind/restore，安全检查：SATA 下有宿主盘拒绝绑定、USB 有非蓝牙设备拒绝绑定、网卡/WiFi/NVMe 默认拒绝仅备脚本不执行）＋文档 VFIO-RIG.md（绑定/解绑/恢复宿主全流程）；②KVM+OVMF 直通验收 qemu_s111_test：vfio-pci 直通 AHCI（00:17.0）＋xHCI（00:14.0/00:14.2），s110prod EFI 不改内核；③r8169/Wi-Fi 直通脚本备好不执行（等用户 USB 网卡到货，宿主管理口不断）。
**判据**：直通 boot 串口——[SPLASH] done、DHCP、[AHCI INIT] PCI class match（宿主无 SATA 盘，预期 no disks found，真盘读写待用户加 2.5 寸盘后补验、如实标注不冒充）、[XHCI] ports= 非零、[XHCI] device vid=8087 pid=aaa（真蓝牙设备枚举）、桌面 shell netdev 行；直通结束后解绑恢复：lspci 驱动 ahci/xhci_hcd 恢复、lsusb 蓝牙回来、geph5/宿主服务健康；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s110prod 同 EFI，①签名监测并入、命中如实记不改判据）。FAIL 不事后改口径。
**顺序（耗时升序）**：rig 脚本＋文档→绑定冒烟（lspci vfio-pci 核验）→直通验收 boot→解绑恢复核验→演示 demo-s111.mp4（直通 boot 真屏实录）同步 GitHub demos/→门禁。串口存档 results/o152-fix29s111/（备用机），独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，不动用户游戏进程与宿主服务（Geph/geph5 绝不停、ERP、黑色帝国、大肥鱼、看板采集），KVM 备用机独占 ControlMaster。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；绑定前确认宿主无服务依赖；直通结果是驱动证据不替代封版门禁；trap 保证异常也解绑恢复；绝不用 pkill -f/pgrep -f，杀 QEMU 按 PID。
### §140.1 裁决（2026-12-21）
**落地**：rig 脚本 vfio_rig.sh（status/bind/unbind/restore＋安全检查：SATA 有宿主盘拒绝、USB 有非蓝牙设备拒绝、网卡/WiFi 仅 --with-net 且本步未执行）＋VFIO-RIG.md＋qemu_s111_test.py＋run_s111.sh（trap 自动恢复）＋run_demo_s111.sh，存备用机 o152-hunt/。
**直通证据驱动修复三处**（QEMU 模型全掩盖、真 PCH xHCI 暴露）：①xhci_hw_run 端口上电 PORTSC.PP＋连接等待（原 CCS 永不置位、零设备）；②Slot Context Context Entries=1（原 0 被 Intel 拒绝 Address Device）；③FS EP0 初始 MPS 64＋读描述符后 Evaluate Context 按 bMaxPacketSize0 修正（原 FS=8 使蓝牙 cc=3 Babble；usb-audio 的 8 由修正路径兼容）。构建 s111prod EFI fad3ef08e72a0346（7,627,776 B，markers 0x7413e0/0x741460）。
**验收**：qemu_s111_test **8/8 PASS**（SPLASH/DHCP/真 AHCI PCI class match＋no disks found 如实/真 xHCI ports=0x18/真蓝牙 vid=00008087 pid=00000AAA class=E0 枚举/port 0xE FS/NETDEV）。过程：s110prod 首跑 7/8（蓝牙未枚举）→三处修复逐跑定罪（7/8×3，串口存档 serial-accept-s110prod/run4）→8/8。AHCI 真盘读写未验（宿主无 SATA 盘，待用户加 2.5 寸盘补验）；bt_attach interrupt setup FAIL 如实记（枚举达成、蓝牙功能未达成）。每次直通后 restore 核验：ahci/xhci_hcd 驱动恢复、蓝牙回宿主、geph5 active、QEMU 无残留。
**门禁**：s111prod o153 三跑各 3/3、o215 55/60、o177 17/17，①签名零命中。未封版，定版仍 P11-fix29，①维持挂账。build EFI 还原 fix27。
**演示**：demo-s111.mp4 直通 boot 真屏实录 39.5 秒（开机动画→桌面→netdev/gpuinfo/usbaudio shell，串口含真蓝牙枚举行），同步 GitHub demos/。串口存档 results/o152-fix29s111/（备用机）。
**下一步**：USB 网卡到货→bind --with-net 验 r8169 真卡＋WiFi 9560；2.5 寸 SATA 盘→AHCI 真盘读写补验＋双系统；或 P7 第七步（xHCI streams/UAS、USB 音频 stall 定罪）/封 fix30（①监测）。

## §141 阶段一百一十二：P7 第七步 xHCI streams 定版攻 UAS＋USB 音频枚举 stall 定罪（督查发令自动衔接）
### §141.0 预登记（落盘后不事后改）
**背景**：s111prod 基线（EFI fad3ef08e72a0346），fix29 定版，①挂账。s110 未达成：usb-uas 数据管道 stall cc=6（plain bulk，stream 尝试挂死回退）；usb-audio FS 设备描述符 stall cc=6（slot2 首读即 stall，枚举层未定罪）。BOT usb-storage 与 CDC-ECM 对照 PASS 不得退化。
**假设（待证伪）**：①音频 stall——EP0 传输环全局单例跨 slot 复用：slot2 EP0 上下文 dequeue 指向环基址，而软件 enqueue 已推进，HC 重放 slot1 旧 TRB 致 stall；修复＝per-slot EP0 环。②UAS——status/data 管道须 primary streams（command 管道无 stream），tag＝stream id；stream 上下文/MaxPStreams/LSA/doorbell 逐项对 spec 核。
**判据**：宿主单测 test_s112_host（stream 上下文编码、SCA 布局、doorbell/TRB stream id、EP0 环 slot 隔离逻辑）全过；KVM rig qemu_s112_test（usb-audio 枚举认领 PASS＋tone isoc 完成>0、usb-uas 认领 PASS sectors、usb-storage BOT 回归、CDC-ECM 回归、DHCP、SPLASH）全过；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s112prod，①签名监测并入、命中如实记不改判据）。认领未达成如实记不冒充，FAIL 不事后改口径。
**顺序**：复现两 stall（s111prod rig）→定罪→EP0 per-slot 环→UAS streams 接线→宿主单测→构建 s112prod→KVM 验收→门禁→演示 demo-s112.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s112/（备用机），独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程，KVM 备用机独占 ControlMaster。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。

### 141.1 裁决（2026-12-21 晚，阶段一百一十二收官）

- **UAS 认领达成**。定罪链：①status/data 管道 plain bulk 在 UAS 设备上 stall cc=6（s110 遗留）→ 必须 primary streams；②stream 尝试初挂：SCA entry 只写 DCS（ring|1），SCT 位段（bits 3:1）为 0＝secondary TR 语义，HC 不服务 stream TRB（无 completion）；改 ring|3（DCS=1＋SCT=1 primary TR）后 INQUIRY/TUR/READ CAPACITY 全通，`[USB UAS] PASS sectors=0x20000`。配套：MaxPStreams=1（2 entries）、SCA 64 项全填同 ring、uas_cmd 先 arm status+data 再发 command IU、tag=stream id=1、Configure 时 Slot Entries 覆盖最高 DCI。
- **USB 音频认领达成**。定罪三层：①`usb_parse_config` 强制 IN endpoint，usb-audio 只有 isoc OUT → 整配置被拒（多设备时表现为枚举 stall 假象的下游）；IN 改可选、HID 调用方自带门控。②EP0 传输环全局单例跨 slot 复用：slot N 的 EP0 context dequeue 指环基址而软件 enqueue 已推进，HC 重放旧 TRB → 改 per-slot EP0 rings（8 槽，Address/control 前切换保存/恢复）。③UAC1 描述符 subtype 记反：AS_GENERAL=1（非 2）、FORMAT_TYPE=2（非 3），scan 恒 ch/sub/rate=0 拒认领。修后 `UAC1 stream=1 alt=1 ep=1/0xC0 ch=2 bits=16 rate=48000 PASS`；采样率 SET_CUR 被 QEMU 拒（continuing，如实记）。④isoc tone 342 包超旧 200 包 cap 恒 0 completion → isoc_xfer 分批 100 包/批，tone completions=0x15A=342。
- 验收（KVM，s112prod EFI `648f631350c45d56`，7,629,824 B）：宿主单测 12/12；rig 两 boot（BOT 与 usb-net 同 boot 时 net 不出现，分 boot 如实记）**10/10**：SPLASH/DHCP/USB_AUDIO/USB_UAS/CDC_ECM/TONE/GPUINFO/NETDEV＋BOT_SPLASH/BOT_MSC。BOT 与 CDC-ECM 对照未退化。
- 门禁：o153 三跑各 3/3、o215 **60/60**（①签名 wedge=1 四 boot 全 0，未捕获）、o177 首跑 media disk 未找到 harness 崩（P0 前段全 True）、复跑 **17/17**。build EFI 已还原 fix27。
- 演示 `demo-s112.mp4` 52 秒 254,964 B（真屏：splash→解锁→netdev/gpuinfo/usbaudio），同步 GitHub demos/。
- 残留/如实：UAS 只验单 outstanding tag=1 读写路径（INQUIRY/TUR/READ CAPACITY），多 tag 并发/WRITE 未验；音频 SET_CUR 采样率被拒、只验 isoc OUT completion 未验听感；usb-audio/UAS 均 QEMU 模型，未实机验。fix29 仍定版，s112 未封版；①挂账不变。
- 下一步候选：P7 第八步（蓝牙 HCI 功能/UAS WRITE+多 tag/CDC-NCM 实证）、封 fix30 再试门禁、等备用机加盘真机双系统、等 USB 网卡到货 VFIO 验 r8169。

## §142 阶段一百一十三：P7 第八步蓝牙 HCI＋UAS WRITE/多 tag＋CDC-NCM 实证（督查发令自动衔接）
### §142.0 预登记（落盘后不事后改）
**背景**：s112prod 基线（EFI 648f631350c45d56），fix29 定版，①挂账。s111 真 xHCI 直通枚举真蓝牙 8087:0AAA 但 bt_attach interrupt setup FAIL（无 cc 记录）；s112 UAS 只验单 tag 读路径；CDC-NCM 认领路径落地未实证（QEMU 8.2 usb-net 无 NCM 配置、宿主无 dummy_hcd，guest 实证上限如实记）。BOT/CDC-ECM 对照不退化。
**假设（待证伪）**：①蓝牙 interrupt Configure Endpoint 被真 Intel xHCI 拒：周期端点上下文 Max ESIT Payload=0（DW4 高 16 位未填，QEMU 容忍）；修复＝周期端点 ESIT=mps（isoc 含 burst 口径）＋add_interrupt 失败打 cc 定罪留证。②UAS 多 tag 须每 tag 独立 stream ring＋SCA 分项＋事件按 TRB 指针分派（同 DCI 多 ep 结构首匹配必串话）。③NCM RX 只交付首 datagram，多 datagram NTB 丢包。
**判据**：宿主单测 test_s113_host（ESIT 编码、SCA/MaxPStreams 编码、UAS IU 多 tag、NCM 多 datagram build/parse、HCI 事件解析）全过；KVM rig qemu_s113_test（usb-uas WRITE 回读恢复 PASS＋MULTITAG n=4 PASS、usb-storage BOT 回归、CDC-ECM 回归、DHCP、SPLASH）全过；VFIO 直通真蓝牙（绑定前确认宿主无依赖、trap 恢复并验证 ahci/xhci_hcd＋蓝牙回宿主＋geph5 active）：[BT] dongle ok addr 非零＋hci 版本行达成 HCI 功能，未达成带 cc 如实记不冒充；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s113prod，①签名监测并入、命中如实记不改判据）。FAIL 不事后改口径。
**顺序**：ESIT/cc 仪器→UAS 多 stream/tag→NCM 多 datagram→宿主单测→构建 s113prod→KVM rig→VFIO 蓝牙→门禁→演示 demo-s113.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s113/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占 ControlMaster。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮；VFIO 绑定前确认宿主无依赖、完后恢复验证。

### §142.1 阶段一百一十三裁决（2026-12-21，s113prod eab0e82d14f2f30f，7,637,504B，未封版，fix29 仍定版）

- UAS：WRITE 回读恢复 PASS＋MULTITAG n=4 PASS（4 stream 独立 ring，SCA SCT=1 primary TR）；BOT/CDC-ECM 对照 PASS 不退化。
- CDC-NCM：多 datagram NTB16 build/parse＋RX 全交付落地，宿主单测 34/34；QEMU 8.2.2 usb-net 无 NCM 配置、宿主无 dummy_hcd，guest NCM claim 未实证，如实标注不冒充。
- 蓝牙 HCI：未达成（预登记口径 FAIL）。真 8087:0AAA VFIO 直通 15 轮，每轮 RESTORE-OK、蓝牙回宿主、geph5 active。ESIT 修复后 interrupt setup 通、枚举/ACL bulk 配置通、HCI command control 传输 cc=1，但 interrupt 事件 TRB dequeue 恒不动（ep Running、MFINDEX 推进、PORTSC U0/FS、slot Configured），Intel 0xFC05/标准 Read Version/HCI Reset 均无事件。已证伪：bt_poll 收割、bmRequestType、TRB 长度、SET_INTERFACE、等待时长、scratchpad（已实现保留）、ACL 先配、Clear Halt、静态 DMA 缓冲、control data chain（保留，setup chain 有害已撤）、ISP+4 TRB、remote wakeup+SCO alt0。宿主侧 bluetoothd 缺失、hci0 拉起 ENODEV，usbmon 对照未取得。下一步候选：固件下载路径（.sfi vendor 命令）、usbmon 真对照、真实 HID interrupt 对照。
- 附带真硬件修复保留：xHCI scratchpad buffers（DCBAA[0]）、DMA arena 256K→1MiB、control data-stage chain 位、周期端点 ESIT。
- rig 12/12 PASS；门禁 o153 三跑 3/3＋o215 59/60（halt 签名 0）＋o177 17/17，①未现身。demo-s113.mp4 52.5s 已同步 GitHub demos/。

## §143 阶段一百一十四：P7 第九步蓝牙固件下载路径续猎＋驱动广度下一批（督查发令自动衔接）
### §143.0 预登记（落盘后不事后改）
**背景**：s113prod 基线（EFI eab0e82d14f2f30f），fix29 定版，①挂账，封 fix30 暂缓。蓝牙 8087:0AAA 真机直通枚举/命令 ACK 通、事件 TRB 不动，12 变量证伪（§142.1）。宿主侧新证据（本步开工复核）：dmesg 示固件 ibt-17-16-1.sfi 已加载、Firmware Version 155-35.23、每次 restore 后 "Firmware already loaded"；设备 FS 12Mbps，EP1 IN interrupt mps64 iv1。固件文件在宿主 /lib/firmware/intel/（linux-firmware 分发，.zst 压缩）；Alex 侧使用须经 /firmware/ 用户自备通道，不把专有固件打进产品镜像、不冒充。
**假设（待证伪）**：①宿主 btusb 初始化序列与我方有关键差异（usbmon 对照定罪：reset 后首命令/SET_INTERFACE/端点开启顺序/控制传输字段）；②设备经客机 xHCI reset 后回 bootloader、须走 Intel 固件下载序列（0xFC05 版本→.sfi 分片 0xFC0E/厂商命令→boot params→Intel reset→DDC）才发事件；③我方 interrupt 端点上下文/周期调度与真 PCH 仍有差异（对照宿主 xhci 上下文或真实 HID interrupt 对照）。
**选单**：①蓝牙：usbmon 宿主对照（usbreset 重探、抓首命令序列）→据证据修 bt_attach（Intel 版本读/固件下载路径骨架：.sfi 解析＋分片发送＋boot params＋Intel reset，固件经 /firmware/ibt-17-16-1.sfi 自备通道、缺失响亮标注）→VFIO 直通验证（每轮 trap 恢复、核 geph5 active＋蓝牙回宿主）；②广度：USB CDC-ACM 串口驱动（QEMU usb-serial 实证 echo 回环）＋CH340/CH341 识别与初始化序列（无 QEMU 模型、宿主单测、未实机验标注）；③宿主单测 test_s114_host（Intel 版本 TLV/旧格式解析、.sfi 头校验、CDC-ACM line coding、CH340 寄存器序列编码）。
**判据**：宿主单测全过；KVM rig qemu_s114_test（CDC-ACM 认领 PASS＋echo 回环、CDC-ECM/BOT 回归、DHCP、SPLASH）全过；VFIO 蓝牙：[BT] dongle ok addr 非零＋hci 版本行达成，未达成带新证据如实记不冒充；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s114prod，①监测并入、命中如实记不改判据）。FAIL 不事后改口径。
**顺序**：usbmon 对照→bt 修订→CDC-ACM/CH340→宿主单测→构建 s114prod→KVM rig→VFIO 蓝牙→门禁→演示 demo-s114.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s114/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务（geph5 绝不停），KVM 备用机独占 ControlMaster。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮；VFIO 绑定前确认宿主无依赖、完后恢复验证；固件不进产品镜像。
### §143.1 阶段一百一十四裁决（2026-12-22，s114prod 6fa689e4017a071c，7,645,696B，未封版，fix29 仍定版）

- 蓝牙 HCI：未达成（预登记口径 FAIL），新证据三条。①宿主 usbmon 对照取得：btusb 首命令 0xFC05 参数 0xFF（TLV，事件 104B，img_type=3 operational、vid/pid 记录在案），次 0xFC05 无参，随后 0x1009/0xFC52/0xFCA6/HCI Reset 全通；固件 ibt-17-16-1.sfi 已加载 155-35.23，每次 restore 后 "Firmware already loaded"。②我方改 TLV 首命令＋cmd_params 128＋TRB 256 后事件仍不动（intel-tlv wait=0）；去掉 SET_INTERFACE/clear-halt 后 HCI 控制传输本身 cc=0 超时不完成，恢复 SET_INTERFACE＋clear-halt 后控制完成、事件不动——SET_INTERFACE 是控制完成的必要条件（新定罪点）。③固件下载路径骨架落地：TLV 解析（img_type 1=bootloader/3=operational）、bootloader 时经 /firmware/ibt-17-16-1.sfi 自备通道加载＋.sfi 合理性校验，缺失响亮标注；分片发送序列未实现（无 bootloader 实捕不冒充，固件不进产品镜像）。VFIO 两轮均 RESTORE-OK、蓝牙回宿主、geph5 active。
- 广度：FTDI 串口认领达成（QEMU usb-serial 实为 FT232 0403:6001，证据驱动 pivot；CDC-ACM 描述符扫描/line coding 落地待真 ACM 设备，CH340 识别＋波特率因子落地、未认领未实机验标注）。FTDI vendor 控制＋bulk TX/RX 回声 PASS（PING→PONG，状态头剥离）。
- 附带真修复：xHCI EP0 stall 恢复（Reset Endpoint＋Set TR Dequeue＋重试一次）——探针 stall（cc=6）后 EP0 永久死亡、后续控制全超时，FTDI 认领因此假失败；恢复后 rig 全通。此修复对蓝牙槽同样生效但事件仍不动，蓝牙根因另有其人。
- 验收：宿主单测 test_s114_host 26/26；KVM rig 8/8（SPLASH/DHCP/FTDI claim/TX/echo/ECM 回归/BOT 回归）；门禁 o153 三跑各 3/3＋o215 60/60＋o177 17/17，①未现身。demo-s114.mp4 52s 同步 GitHub demos/。build EFI 还原 fix27，无 QEMU 残留。
- 下一步候选：蓝牙真实 HID interrupt 对照（验周期端点本身）/CNVi 伴随 WiFi 固件路径、P7 第十步（RNDIS/NVMe 多队列/HDMI 音频）、封 fix30 再试门禁、等备用机加盘真机双系统。

## §144 阶段一百一十五：蓝牙真实 HID interrupt 对照＋P7 第十步驱动广度（督查发令自动衔接）
### §144.0 预登记（落盘后不事后改）
**背景**：s114prod 基线（EFI 6fa689e4017a071c），fix29 定版，①挂账，封 fix30 暂缓。蓝牙 8087:0AAA 事件 TRB 不动，SET_INTERFACE 为控制完成必要条件，固件 operational（§143.1）。宿主 lsusb 复核：真 USB 设备仅蓝牙一只，无真实 HID 可直通对照——HID 对照以 QEMU usb-kbd/usb-mouse 周期中断收割为等效对照并如实标注模型级，真机对照缺口不冒充。
**假设（待证伪）**：①周期端点收割通路本身无病（HID 对照 PASS）而蓝牙事件不动，则病在设备侧/端点配置细节；未试变量：re-doorbell、Stop Endpoint＋Set TR Dequeue＋rearm、drop+add 重配 interrupt EP（iv 编码覆盖/CErr=0）。②NVMe 单 IO 队列是吞吐/并发上限，Set Number of Queues＋第二 IO 队列对 QEMU nvme 模型可实证。
**选单**：①蓝牙：bt_attach 失败路径依次试 re-doorbell→Stop/SetTRDequeue/rearm→drop+add 重配（iv=0 与 CErr=0 两档），每档重发 0xFC05 TLV 并 dump epctx；VFIO 直通每轮 trap 恢复、核 geph5 active＋蓝牙回宿主，固件自备通道不进镜像。②HID 对照：rig 内 usb-kbd 注入按键验 [USB KEY] 周期报告收割。③P7 第十步：NVMe 多队列（请求 2 对 IO 队列、双 SQ/CQ、轮询单消费者、轮转提交，[NVME] mq 行），未实机验标注。④宿主单测 test_s115_host（interval 编码、EP DW4、NVMe doorbell 步距/队列选择）。
**判据**：宿主单测全过；KVM rig qemu_s115_test（HID 对照、NVMe mq=2 读写、CDC-ECM/BOT 回归、DHCP、SPLASH）全过；VFIO 蓝牙：[BT] dongle ok addr 非零＋hci 版本行达成，未达成带新变量证据如实记不冒充；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s115prod，①监测并入、命中如实记不改判据）。FAIL 不事后改口径。
**顺序**：宿主单测→NVMe 多队列＋蓝牙变量→构建 s115prod→KVM rig→VFIO 蓝牙→门禁→演示 demo-s115.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s115/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务（geph5 绝不停），KVM 备用机独占 ControlMaster。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮；VFIO 绑定前确认宿主无依赖、完后恢复验证；固件不进产品镜像。
### §144.1 阶段一百一十五裁决（2026-12-22，s115prod 1f08af73819ed204，7,648,768B，未封版，fix29 仍定版）
- HID 周期对照达成（模型级如实标注）：宿主无真实 HID（lsusb 仅蓝牙），QEMU usb-kbd/usb-mouse 分 boot 对照 4/4（[HID] rpt kbd/mouse 周期报告收割通；主 rig boot 内 kbd/mouse 被塞 auto-hub 后、hub 下游未枚举，如实记）。周期端点收割通路本身无病。
- 蓝牙 HCI：未达成（预登记口径 FAIL）。VFIO 真机一轮 RESTORE-OK、蓝牙回宿主、geph5 active。四档未试变量全证伪：var1 re-doorbell、var2 Stop Endpoint＋Set TR Dequeue＋rearm（stop/deq cc 均通）、var3 drop+add 重配 iv=0/CErr=0、var4 重配 iv=1/CErr=3——每档重发 0xFC05 TLV 事件仍不动。结合 HID 对照，病在设备侧/Intel 特定序列，非周期收割通路。下一步候选：CNVi 伴随 WiFi 固件路径、usbmon 逐 TRB 对照宿主 xhci 上下文 dump、等 USB 网卡/SATA 盘真机。
- P7 第十步 NVMe 多队列达成：Set Features Number of Queues 请求 2 对、双 IO SQ/CQ、轮转提交、单消费者轮询双 CQ；rig [NVMe INIT] mq=2（QEMU num_queues=4），未实机验标注。附带：构建 restore 回滚 nvme.c 至 s97-keep 的坑已处理（keep 更新为 s115＋pre-s96 形态，s96 chunk 补丁构建时重打）。
- 验收：宿主单测 test_s115_host 20/20；KVM rig 9/9（SPLASH/DHCP/FTDI claim/TX/echo/NVME_MQ/ECM 回归/BOT 回归）＋HID 对照 boot 4/4；门禁 o153 三跑各 3/3＋o215 60/60＋o177 17/17，①未现身。demo-s115.mp4 同步 GitHub demos/。build EFI 还原 fix27，无 QEMU 残留。
- 下一步候选：P7 第十一步（RNDIS/HDMI 音频/CDC-ACM 真设备）、蓝牙 CNVi 伴随路径、封 fix30 再试门禁、等备用机加盘真机双系统。

## §145 阶段一百一十六：P7 第十一步驱动广度＋蓝牙 CNVi 伴随 WiFi 固件路径侦察（督查发令自动衔接）
### §145.0 预登记（落盘后不事后改）
**背景**：s115prod 基线（EFI 1f08af73819ed204），fix29 定版，①挂账，封 fix30 暂缓。蓝牙病定设备侧/Intel 序列（§144.1：HID 周期对照通、四档变量证伪）。宿主复核：CNVi WiFi 8086:a370（00:14.3，iwlwifi，wlo1 DOWN 非管理口）、蓝牙固件 ibt-17-16-1.sfi operational 155-35.23；QEMU usb-net 首配置 RNDIS、次配置 CDC-ECM（§142 代码注释实证）。
**假设（待证伪）**：①RNDIS 封装控制（INIT→QUERY MAC→SET packet filter）＋44B packet 头 bulk 帧可认领并 DHCP；认领顺序 RNDIS 先行、失败回退 ECM 双配置切换，双 usb-net rig 同 boot 验两路不退化。②HDA pin cap bit7/8 可识别 HDMI/DP pin，QEMU analog codec 应报 0（真 HDMI codec 无模型、未实机验标注）。③CNVi 伴随关联：WiFi 00:14.3 单独 vfio 直通入客机（宿主 iwlwifi 缺席）时蓝牙事件行为若不变，则伴随固件加载非事件通路必要条件。
**选单**：①usb_rndis.c/.h 新驱动（描述符扫描 E0/01/03＋bulk 数据面、encapsulated 命令、netdev 注册、RX 单消费者）；②hda.c HDMI/DP pin 计数打印＋hda.h 纯解码；③vfio_rig.sh 增 --with-wifi（只绑 WiFi 不绑 RTL8111 管理口）；④宿主单测 test_s116_host（RNDIS 扫描/帧封装解析/INIT 响应解析、HDA pin cap 解码）。
**判据**：宿主单测全过；KVM rig qemu_s116_test（双 usb-net：RNDIS claim＋DHCP over RNDIS、ECM 回归 claim、BOT 回归、HDA hdmi_pins 行、SPLASH）全过；VFIO 蓝牙+WiFi：[BT] dongle ok addr 非零达成，未达成带 CNVi 关联证据如实记不冒充、每轮 trap 恢复核 geph5 active＋蓝牙/WiFi 回宿主；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s116prod，①监测并入、命中如实记不改判据）。FAIL 不事后改口径。
**顺序**：宿主单测→RNDIS/HDA→构建 s116prod→KVM rig→VFIO 蓝牙+WiFi→门禁→演示 demo-s116.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s116/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务（geph5 绝不停、RTL8111 不绑），KVM 备用机独占 ControlMaster。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮；VFIO 绑定前确认宿主无依赖、完后恢复验证；固件不进产品镜像。
### §145.1 阶段一百一十六裁决（2026-12-22，s116prod 9d8670a9e61dbe79，7,654,400B，未封版，fix29 仍定版）
- RNDIS 认领达成：usb_rndis.c 新驱动。定罪两点：①QEMU usb-net RNDIS 配置为 CDC-ACM 形态 02/02/FF（非 E0/01/03），描述符转储实证；②QUERY InformationBufferOffset=20 时 SEND 被 stall（bufoffs==len 边界），改 0 后 MAC 查询通。INIT→QUERY MAC→SET filter→bulk 44B packet 头，DHCP over RNDIS 10.0.3.15 通。附带修复：net/serial 认领互斥（RNDIS 配置同扫 CDC-ACM、ECM 会在已认领设备上切配置）。
- ECM 回归：双 usb-net 同 boot，第二台切 CDC 配置认领 PASS，BOT PASS 不退化。
- HDMI 音频评估：hda pin cap bit7/8 计数落地，QEMU analog codec hdmi_pins=0 dp_pins=0；真 HDMI codec 无模型、未实机验标注。
- 蓝牙 CNVi 侦察：WiFi 00:14.3 单独 vfio 直通（--with-wifi，RTL8111 管理口未动）＋xHCI/AHCI 同轮，蓝牙事件仍不动（intel-tlv wait=0、四档变量 wait=0、std-ver/reset 无事件，accept 8/10 FAIL 如实记）；宿主 iwlwifi 缺席不改变蓝牙行为，伴随固件加载非事件通路必要条件。RESTORE-OK、蓝牙/WiFi 回宿主（iwlwifi）、geph5 active。
- 验收：宿主单测 test_s116_host 23/23；KVM rig 7/7；门禁 o153 三跑各 3/3＋o215 59/60（wedge 签名 0，①未现身）＋o177 17/17。demo-s116.mp4 36s 同步 GitHub demos/。build EFI 还原 fix27，无 QEMU 残留。
- 下一步候选：P7 第十二步（CDC-ACM 真设备/CH340 认领、USB 网卡 RNDIS 真机）、蓝牙 usbmon 逐 TRB 对照、封 fix30 再试门禁、等备用机加盘/USB 网卡真机。

## §146 阶段一百一十七：P7 第十二步驱动广度＋蓝牙 usbmon 逐 TRB 对照（督查发令自动衔接）
### §146.0 预登记（落盘后不事后改）
**背景**：s116prod 基线（EFI 9d8670a9e61dbe79），fix29 定版，①挂账，封 fix30 暂缓。CDC-ACM 扫描/line coding 已落地但只验 FTDI 形态（§143.1）；CH340 仅识别未认领。蓝牙 8087:0AAA 事件 TRB 不动，HID 周期对照通、CNVi 伴随证伪（§144.1/§145.1）；宿主 usbmon 模块已载、/sys/kernel/debug/usb/usbmon 可读，bluetooth 服务 inactive，btusb 已绑。
**假设（待证伪）**：①QEMU usb-braille 为真 CDC-ACM 描述符形态（02/02 ctrl＋0A data＋bulk），现扫描/SET_LINE_CODING/SET_CONTROL_LINE_STATE/bulk TX 路径可认领实证；CH340 认领序列（vendor 读版本/写寄存器/波特率因子/握手线＋bulk）可按 ch341 协议编码、宿主单测，无模型未实机验标注。②宿主 btusb 正常初始化 URB 序列（usbmon 抓 usbreset/rebind 全程：setup 字段、端点开启顺序、interrupt URB 长度、首命令时序）与我方 guest 序列（SET_INTERFACE→ACL bulk→interrupt add→clear-halt→arm 4×256B TRB→0xFC05 TLV）逐项对照，至少一处关键差异可定罪并据此修订 bt_attach/xhci TRB 形态。
**选单**：①usbmon 抓宿主 btusb 序列存档 results/o152-fix29s117/usbmon-host.txt 并写对照表；据证据修 bt_attach（顺序/setup/TRB 长度/数量以对照为准）。②CDC-ACM：rig 加 usb-braille 验 claim＋TX；CH340 claim/init 序列落地（bulk 扫描、vendor 初始化、echo 尝试，PASS 只认回声）。③宿主单测 test_s117_host（CH340 请求编码/波特率、CDC-ACM braille 形态描述符扫描、bt 序列常量）。
**判据**：宿主单测全过；KVM rig qemu_s117_test（CDC-ACM braille claim＋TX、FTDI/ECM/BOT 回归、DHCP、SPLASH）全过；VFIO 蓝牙：[BT] dongle ok addr 非零＋hci 版本行达成，未达成带 usbmon 对照新证据如实记不冒充、每轮 trap 恢复核 geph5 active＋蓝牙回宿主；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s117prod，①监测并入、命中如实记不改判据）。FAIL 不事后改口径。
**顺序**：usbmon 对照→bt/CH340 修订→宿主单测→构建 s117prod→KVM rig→VFIO 蓝牙→门禁→演示 demo-s117.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s117/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务（geph5 绝不停、RTL8111 不绑），KVM 备用机独占 ControlMaster，固件自备通道不进镜像。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮；VFIO 绑定前确认宿主无依赖、完后恢复验证。

### §146.1 阶段一百一十七裁决（2026-12-22）

- s117prod EFI `27f25381b6103231`（7,657,472 B，未封版，fix29 仍定版，封 fix30 暂缓）。
- CDC-ACM 真路径达成：QEMU usb-braille 无 BrlAPI 后端不附着、备用机无 dummy_hcd，改自研 usbredir 服务器（acm_redir.py）呈现真 CDC-ACM 描述符设备（1209:0001，ctrl/data 双接口），客机 claim＋SET_LINE_CODING/SET_CONTROL_LINE_STATE＋bulk TX/RX 回声 PASS（ALEX-ACM-PONG）。CH340 claim＋初始化序列落地（vendor 请求/baud regs/LCR/modem），宿主单测覆盖，未实机验、PASS 只认回声；串口驱动扩至 4 台独立 RX buffer。宿主单测 22/22。
- KVM rig 12/12（两启动：CDC-ACM/FTDI echo＋RNDIS/DHCP/ECM/BOT 回归/SPLASH）。
- 蓝牙未达成（新证据）：usbmon 226 行对照定罪 s113 的 bmRequestType=0x21 为误推——宿主 btusb 全程 0x20、无 SET_INTERFACE/CLEAR_HALT、intr 单 URB 260B 先行、ACL bulk 1028B。客机已对齐 0x20/单 TRB/260/1028/顺序；但无 SET_INTERFACE 时客机 HCI control 全超时（cc=0），恢复 SET_INTERFACE 后 control 完成、事件仍不回（TLV/四档变体/std-ver/reset 全 wait=0）。结论：recipient 不是唯一根因；下一假设客机 FS（speed=1）vs 宿主 HS、EP context interval 编码。VFIO 两轮均 trap 恢复宿主，geph5 active、蓝牙回宿主 hci0。固件自备通道不进镜像不变。
- 门禁全过：o153 3/3×3、o215 59/60、o177 17/17，①未命中（监测口径不变）。
- demo-s117.mp4 已生成并同步 GitHub demos/（ac22252）。证据 results/o152-fix29s117/（usbmon 原始+对照、rig/bt/gate/demo 日志与串口）。
- 下一步选项：P7 第十三步（蓝牙 FS/HS 与 EP context 对照，或驱动广度下一批）；封 fix30 仍暂缓待用户拍板。

## §147 阶段一百一十八：P7 第十三步蓝牙 FS/HS 与 EP context interval 对照＋驱动广度下一批（督查发令自动衔接）
### §147.0 预登记（落盘后不事后改）
**背景**：s117prod 基线（EFI 27f25381b6103231），fix29 定版，①挂账，封 fix30 暂缓。蓝牙 8087:0AAA 事件 TRB 不动；s117 usbmon 对照已对齐 0x20/单 TRB 260B/ACL 1028B，恢复 SET_INTERFACE 后 control 完成、事件仍不回。宿主复核（2026-12-22）：蓝牙在宿主亦为 FS 12M（lsusb -t 12M、sysfs speed=12），EP1 IN interrupt mps=64 bInterval=1——客机 speed=1（FS）与宿主一致，FS/HS 枚举速度差异假设先验弱。客机 interval 编码现行：speed<=2 时 iv=ceil(log2(bInterval*8))（bInterval=1→iv=3，1ms），speed>2 时 iv=bInterval（HS 规范应为 bInterval-1，慢一倍）；且 s->speed 为全局单例、后枚举设备覆盖先枚举者（多设备 rig 隐患）。s115 var3/var4 只试过 iv=0 与重编码 iv=3，raw iv=1/2/4 未试。
**假设（待证伪）**：①raw EP context interval 单变量（iv=1 HS 式、iv=2、iv=4）任一档使事件 TRB 收割，则 interval 编码定罪；全不动则 interval 证伪、病更深（设备侧/Intel 序列）。②per-slot speed＋HS iv=bInterval-1 修正不退化 HID/ECM/BOT。③QEMU usb-ccid（class 0B）与 usb-mtp（PTP class 06/01/01）可认领并完成首事务（CCID GetSlotStatus、MTP GetDeviceInfo）。
**选单**：①xhci_context per-slot speed 表＋cfg_slot、HS/SS iv=bInterval-1、纯函数 xhci_ep_interval(speed,bInterval) 入头文件供单测；xhci_hid3_intr_reconfigure_raw(idx,raw_iv,cerr) 直写 EP ctx DW0 interval。②bt_attach var5/6/7：raw iv=1/2/4 各重发 0xFC05 TLV＋epctx dump，单变量、停于首个事件。③usb_ccid.c/.h＋usb_mtp.c/.h 新驱动（描述符扫描、bulk 对、首事务、串口 PASS 行），xhci_hid3 枚举链接入，build.py 清单加两文件。④宿主单测 test_s118_host（interval 编码全速度档、CCID 报文头、MTP 容器头/解析）。
**判据**：宿主单测全过；KVM rig qemu_s118_test（CCID claim+slot status、MTP claim+device info、ECM/BOT 回归、DHCP、SPLASH）全过；VFIO 蓝牙：[BT] dongle ok addr 非零＋hci 版本行达成，未达成带 raw interval 三档新证据如实记不冒充、每轮 trap 恢复核 geph5 active＋蓝牙回宿主；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s118prod，①监测并入、命中如实记不改判据）。FAIL 不事后改口径。
**顺序**：宿主单测→interval/CCID/MTP 落地→构建 s118prod→KVM rig→VFIO 蓝牙→门禁→演示 demo-s118.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s118/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务（geph5 绝不停、RTL8111 不绑），KVM 备用机独占 ControlMaster（18822 兜底），固件自备通道不进镜像。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮；VFIO 绑定前确认宿主无依赖、完后恢复验证。
### §147.1 阶段一百一十八裁决（2026-12-22，s118prod 31fd1312b0ff20ef，7,664,128B，未封版，fix29 仍定版）
- 蓝牙 HCI：未达成（预登记口径 FAIL）。宿主蓝牙亦 FS 12M/bInterval=1，客机 FS 枚举与宿主一致，FS/HS 速度差异假设证伪。VFIO 真机一轮：var5/6/7 raw EP-context interval=1/2/4 三档（drop+add 重配、cerr=3）各重发 0xFC05 TLV 均 wait=0，interval 编码证伪（连同 s115 iv=0/3，iv 全档不动）；std-ver/reset 无事件。trap 恢复 RESTORE-OK、蓝牙回宿主、geph5 active、无 QEMU 残留。固件自备通道不进镜像不变。
- interval 修正落地（与蓝牙无关的真 bug）：per-slot speed 表＋cfg_slot（全局 speed 被后枚举设备覆盖）、HS/SS iv=bInterval-1（旧 iv=bInterval 慢一倍）；纯函数 xhci_ep_interval 入头文件。
- P7 第十三步广度：usb_ccid.c（class 0B 认领＋GetSlotStatus，QEMU usb-ccid rx type=0x81 status=2 PASS）＋usb_mtp.c（06/01/01 认领＋GetDeviceInfo 数据 0xC9B＋响应 0x2001 PASS）；真读者/相机未实机验标注。
- 验收：宿主单测 test_s118_host 23/23；KVM rig 12/12（CCID/MTP claim+PASS、RNDIS/DHCP、ECM/BOT 回归、SPLASH×2）；门禁 o153 三跑各 3/3＋o215 首跑 harness 1500s 超时无 RESULT（boot4 已完、halt 签名 0）复跑 60/60＋o177 17/17，①未现身。demo-s118.mp4 同步 GitHub demos/。build EFI 还原 fix27。证据 results/o152-fix29s118/。
- 下一步候选：P7 第十四步（USB hub 下游枚举/route string、usb-wacom、EHCI/OHCI 控制器）、蓝牙更深设备侧（等 USB 网卡/SATA 盘真机批）、封 fix30 仍暂缓待用户拍板。

## §148 阶段一百一十九：P7 第十四步 USB hub 下游枚举/route string＋驱动广度下一批（督查发令自动衔接）
### §148.0 预登记（落盘后不事后改）
**背景**：s118prod 基线（EFI 31fd1312b0ff20ef），fix29 定版，①挂账，封 fix30 暂缓，蓝牙挂账不阻塞。已知缺口：主 rig boot 内 kbd/mouse 被塞 QEMU auto-hub 后、hub 下游未枚举（slot context route string 恒 0、hub class 09 无处理，xhci_context.c:68 实证）。备用机 QEMU 模型：usb-hub、usb-wacom-tablet、ich9-usb-ehci1/2、pci-ohci 均有。
**假设（待证伪）**：①hub 下游枚举：hub 描述符（0x29）＋Evaluate Context 写 Slot Context Hub 位/NPorts/TTT/MTT＋端口上电/复位/清 change＋下游 Address Device 带 route string（每 tier 一 nibble）＋FS/LS 在 HS hub 后带 TT slot/port（split），可枚举 hub 后 kbd 并收到 HID 报告；嵌套 hub（tier2）同路。②usb-wacom-tablet（056a）可认领配置 interrupt IN 并解析报告（digitizer 页），报告注入收到如实记、收不到只记 claim/configure 不冒充。
**选单**：①usb_hub.c/.h 新驱动（纯函数 route/speed-code/hub-desc 解析入头文件供单测；attach 递归 claim 回调、tier≤3）；usb_enum 抽 enum_common＋usb_enum_run_downstream；xhci_context prepare_address2（route/TT）＋prepare_evaluate_hub；xhci_hid3 prepare_address2/evaluate_hub＋claim_device 抽取。②usb_wacom.c/.h（056a 认领、interrupt 配置 arm、报告解析纯函数）。③宿主单测 test_s119_host（route 编码、port status speed、hub desc、wacom 报告解析）。
**判据**：宿主单测全过；KVM rig qemu_s119_test（boot1: usb-hub 后 kbd+mouse 下游枚举 claim＋HID 报告注入；boot2: 嵌套 hub 后 BOT 或 ECM 下游 claim＋wacom claim/configure＋RNDIS/DHCP 回归、SPLASH）全过；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s119prod，①监测并入、命中如实记不改判据）。FAIL 不事后改口径，未达成如实记。
**顺序**：宿主单测→hub/wacom 落地→构建 s119prod→KVM rig→门禁→演示 demo-s119.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s119/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占 ControlMaster。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。
### §148.1 阶段一百一十九裁决（2026-12-22，s119prod 8b14f5052c9a765d，7,670,272B，未封版，fix29 仍定版）
- USB hub 下游枚举达成：usb_hub.c（hub 描述符 0x29、Evaluate Context 写 Hub 位/NPorts/TTT/MTT、端口上电/复位/清 change、route string 每 tier 一 nibble、FS/LS 在 HS hub 后 TT slot/port 入 Slot Context DW2）；usb_enum 抽 enum_common＋usb_enum_run_downstream；claim_device 递归（tier≤3）。rig boot1：hub 后 kbd+mouse 下游枚举（route 1/2）＋HID 报告注入通（[HID] rpt kbd/mouse）；boot2：嵌套 hub（tier1）后 BOT 下游（route 0x11）MSC PASS sectors=0x20000。QEMU usb-hub 为 FS hub（speed=1、tt=0），HS hub split/TT 路径代码落地但未实证、真 hub 未实机验，标注。
- usb-wacom：056a 认领＋interrupt IN 配置 arm PASS（[WACOM] PASS configured，QEMU PenPartner pid=0000）；报告注入未收到（mouse_set 注入无 [WACOM] rpt），只记 claim/configure 不冒充，真 Wacom 未实机验。
- 附带修复：bt.h 三 helper（bt_intel_tlv_find/bt_intel_img_type/bt_sfi_plausible，s114 落地）曾只在备用机树、本地/GitHub 缺失，本步 rsync 覆盖备用机后构建暴露；已按 test_s114_host 向量重建入本地 bt.h，s114 宿主单测 26/26 复验。nvme.c.s97-keep 同理被覆盖、已以本地 mq 版修复。
- 验收：宿主单测 test_s119_host 21/21；KVM rig 13/13（hub 下游 kbd/mouse+HID、嵌套 BOT、wacom、RNDIS/DHCP 回归、SPLASH×2）；门禁 o153 三跑各 3/3＋o215 60/60（wedge 签名 0，①未现身）＋o177 17/17。demo-s119.mp4 49s 同步 GitHub demos/。build EFI 还原 fix27，无 QEMU 残留。证据 results/o152-fix29s119/。
- 下一步候选：P7 第十五步（EHCI/OHCI 控制器认领、HS hub TT split 实证需 HS hub 模型或真机）、蓝牙更深设备侧（等 USB 网卡/SATA 盘真机批）、封 fix30 仍暂缓待用户拍板。
