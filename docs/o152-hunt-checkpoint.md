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
