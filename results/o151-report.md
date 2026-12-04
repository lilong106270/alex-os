# o151 报告：浏览器路径非确定性内存损坏——根因定案并修复

日期：2026-11-07（hunt 跨 11-06 晚至 11-07 凌晨）
状态：**收官**。o150 审计的两轮内核 #GP/挂死已定案、已修复、已复验。
最终构建：BOOTX64.EFI 5,261,312 B，sha256 `ad0f916adde9047e…`

## 根因（定案，有量化证据）

**内核线程栈只有 32 KiB，而 QuickJS 被配置为 256 KiB 的 C 栈预算——预算永远不会触发，解释器/浏览器调用链的 C 递归直接冲出 32 KiB 栈底，静默写花物理上相邻的 PMM 帧（别的线程的栈/堆块），此后任意一次间接调用都可能跳进被写花的数据里。**

证据链：
1. 症状谱：完整页面流程下间歇 #GP（RIP＝JS 堆对象地址 0x36E5FBCA、0x4007EC9 等）、#PF、JS_Eval 挂死；故障线程恒为浏览器所在的 tid1/tid2；裸 QuickJS 压力（20 轮全新 runtime×100 迭代）、桥接 ctx 内压力（20×100）全干净——引擎本体与桥接引用计数（DupValue 配平逐处核过）无罪。
2. 四组值级守卫（JS_CallInternal 的 class_id/call 校验、js_call_c_function 入口 cproto/函数指针校验、js_c_function_data_call、JS_AutoInitProperty 的 id/表项校验）全部落码后，故障依旧且守卫全程沉默——被调用的指针在检查时是好的，坏的是别处被写花的内存。
3. 决定性实验：给内核线程栈加 0xA5 涂装＋`sched_stack_hwm()` 高水位扫描（sched.c，保留为常驻 canary）。复现环中读到 **tid1 HWM 先 0x6F60（28.5 KiB）后恰好 0x8000＝32,768＝整栈涂装被吃光**，tid2 随后同样 0x8000；tid3（svc）仅 0x1048。溢出实锤。
4. 修复后实测真实峰值：tid1 **0x16FA0≈94 KiB**、tid2 **0x140C8≈82 KiB**——负载真实需要约 90 KiB 的 C 栈，是原 32 KiB 的近 3 倍。

为什么间歇、为什么只在完整流程：栈深取决于进入 eval 的链路（直接导航 vs 脚本导航跟随 nav-follow 链、定时器泵、location.href→ToCString→regexp replace 的嵌套深度），冲出量每次不同，写花的是随机相邻帧，爆点自然随机。

## 修复（已落码）

| 改动 | 内容 |
|---|---|
| `src/sched.c` | `STACK_FRAMES` 8→48：内核线程栈 32 KiB→**192 KiB** |
| `src/jsdom.c` | `JS_SetMaxStackSize` 256 KiB→**96 KiB**（两处）：与物理栈自洽；深递归页面今后得到干净的 `InternalError: stack overflow` 而非写花内核 |
| `src/sched.c` | 线程创建时整栈 0xA5 涂装＋`sched_stack_hwm(tid)`（常驻 canary，保留） |
| `src/jsdom.c` | begin_page 打印 `[STK] hwm tid1/tid2/tid3`（保留，作长期水位监测） |

## 一并保留的防御纵深（o151 期间落码，均无误报）

- QuickJS 四组间接调用守卫（class 分发 / cfunc 入口 / cfunc-data / autoinit）：指针越界时抛 JS 异常并打印现场，不再野跳。期间修正一处自身误报：cproto 合法上限是 `JS_CFUNC_iterator_next`(12)，初版按 8 拦曾误杀合法 getter_magic(10)。
- `jsdom.c` 的 JS 锁 js_mtx（与 fs_lock 同构）：eval/pump/nav/on_click 全入口串行化（审计中发现 on_click 原为最后一个无锁入口，已补）。
- qjs_shim free() 的块头 magic＋32B 红区校验、memory.c kfree 双重释放检测：全程未触发（与"写花者是栈帧推送、非堆溢出"的结论自洽），保留作 canary。
- process.c fault dump 栈回溯加宽到 64 qword（保留，取证有用）。
- 已移除：o151 隔离压力两相（JSTRESS/JSTRESS2，已完成其排除使命）、[L151] bgp 标记保留、ev/ev-done 标记保留（挂死定位用）。

## 复验（最终构建）

1. 复现环 `[vK, dom, vI]×6` 两场：第一场 18 次导航全完成、零 JS 路径故障、零 InternalError 误伤（96 KiB 预算下原脚本全部正常跑完，beacon 数值正确：stress 系列 acc=10200）；HWM tid1 85 KiB / tid2 82 KiB，均在 192 KiB 内。第二场同环全 18 载完成（其尾部另有一例域外故障，见下节）。
   （注：64 KiB 预算的中间构建曾把正常页面的 replace 深链误判 stack overflow——96 KiB 为实测调定值：脚本真实需求 <94 KiB 总深，含创建点深度后仍有充裕余量。）
2. **o150 完整审计复跑（tools/qemu_o150_test.py）：全程跑完，`[FAULT] vec` 计数＝0**，RESULT 9/11——这是该审计首次不被内核故障打断地跑完全程。

## o150 审计补验结果（原"未验到"四项就此结案）

| 项 | 结果 |
|---|---|
| cookie | **无 cookie jar**（实测）：cookie-set 后 cookie-echo 无 Cookie 头——源码级判断被活体证实 |
| 真实站点 | **example.com 加载成功**（DNS/TCP/HTTP/解析全程通） |
| 大页上限 | ~616,037 B 的页面只载入 **113,700 B** 即截断——截断点远低于 512 KiB 页面上限，位于 fetch/接收路径；精确定位留待浏览器能力补齐线 |
| 原生鼠标点击页内按钮 | 本轮一发未见 beacon（无"[BROWSE] open beacon"）——**未证实可通**：单发坐标命中与点击通路不可区分，记"疑似不通、待后续步用命中标记复验"，不下硬结论 |

其余审计项与 o150 结论一致：静态页＋JS 可跑、setTimeout 可用、302 可跟、表单 GET 点击有导航但数据未达/POST 不提交、localStorage 与 fetch 为 ReferenceError、JS `.click()` 为 TypeError。

## 域外新故障（另立差距条目，不属 o151）

最终构建复验两场各捕获一例 **非 JS 路径** 故障，形态同族：调度器 sleep/yield 帧重放在非 JS 线程上恢复出 JS 堆值 RIP——
- 例一（results/o151-final-serial.log）：tid1（shell），载入间歇期，RIP=0x1000，栈含 thread_yield/thread_launch/shell_thread_fn 帧。
- 例二（results/o151-final2-serial.log）：tid4＝svc 的 **sleeper 服务进程**，全 18 载完成后，RIP=0x36E52578（JS 堆对象址）、RSP=0x4010FA0（其 lx syscall 栈）、栈含 sched_sleep_frame/sched_sleep_trap 返回地址——睡醒重放的帧里 RIP 已是 JS 堆数据。

发生率约每 10–20 分钟重负载一例，受害者是恰好在 sleep/yield 重放窗口的线程。与 P8 demo 第一拍"前台长时活动后内核 fault"疑似同族。此 bug 独立成项（o152 候选）：嫌疑面为 sched_common 帧保存/重放与 lx_kstack 生命周期/睡眠帧构造，证据已存档（上述两份 serial＋o151-hangdump-final1.txt）。

## 后续队列衔接

- o152（新）：调度器帧重放损坏 hunt（上节）。
- 其后回到 o150 缺口修复序：表单提交 → cookie 持久化 → localStorage → fetch/XHR → JS DOM 事件 → 大页截断定位 → TLS 复核。
