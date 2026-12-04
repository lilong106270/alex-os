# o134：SIGSEGV 投递槽上限小项 — 收官报告（2026-11-04）

## 结论

补完。o133 探针定罪的机制：handler 经 siglongjmp
逃出时不走 rt_sigreturn，sigstk 槽位永不回落，4 槽
攒满后后续投递一律被拒（fault 路径杀进程，异步
路径静默丢信号）。修法两者兼施：投递前按栈纪律
弹掉被遗弃的槽＋深度 4→16。验收：probe169 全过；
回归 probe164、probe168 0 FAIL、o87 8/8、6b 12/12。

## 机制与方案

- 槽位在 lxthr_t：`frame sigstk[4]`＋mask/sp 数组＋
  sigsp 计数；fault_dispatch（SIGSEGV）与 lx_dispatch
  边界（异步信号）两处投递共用它，rt_sigreturn 一次
  只弹一格。两处上限同为 4，漏槽同族（异步路径满
  槽时是 `lx_pend_clear` 丢信号，比 fault 路径更静默）。
- 栈纪律回落（lx_sig_unwind_stale，投递前执行）：
  线程栈向下生长，活 handler 的栈必在帧的下方；当
  当前 rsp 已升回帧的上方，该 handler 必已在没有
  rt_sigreturn 的情况下离场（longjmp/swapcontext），
  槽位作废，从顶向下逐个弹。真嵌套的 fault 发生在
  handler 栈内（rsp 在帧下方），永不误弹。
- 保守边界：只认主栈帧（帧 sp 落在被中断 rsp 下
  1 KiB 内）；altstack 帧地址与主栈不可比，见之即
  停（其下的主栈槽一并保留，宁漏勿错）。Go 的
  SA_ONSTACK 路径（SIGURG）因此不受影响。
- 深度同步放宽到 16（LX_SIGDEPTH，数组与两处
  上限同改），覆盖真深度嵌套；rt_sigreturn 不动。

## 验收：probe169（tools/probe169.c＋qemu_o134_test.py）

单进程、无 fork 绕过，5 项全过：
- A：同一 PROT_NONE 页 20 轮读＋写 fault，40 次
  投递全活（旧上限第 5 次即死），事后 mprotect
  恢复读值正常；
- B：真嵌套——外层 handler 触第二页致内层投递，
  内外两层均经 restorer 正常返回，depth 恰为 2，
  两页恢复后可读（回落逻辑未误伤真嵌套）；
- C：异步 SIGUSR1 handler 同样 longjmp 逃逸，20
  轮 kill＋边界投递全活（同族异步路径一并修复）。
p169 已加入造盘探针钩子。

## 残留（不在本步）

- munmap 标记帧回收（o133 副产物第 2 项），后续
  独立小项。
- 位图 first-fit 窄窗次要异常（todo pending，单独排期）。
