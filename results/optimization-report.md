# LongOS 4.19 — N 轮优化报告（N1–N4 + 总验收）

日期：2026-10-21。工作树 `fix/longos419/`，基线为 M 轮（浏览器/商店/终端）完成态。
用户指令：「继续迭代更新，优化」。

## N1 — tty 行级锁 + kill 栈回收

**动机**：M 轮 `linux` 探针曾出现两项假红，根因是并发进程的 tty 输出在字符级交错
（如 `spin[pidline-0\n 4]`），探针按整行正则匹配落空。

**实现**（`process.c`、`sched.c`）：
- 行归属：`tty_owner`（tid）从首字占行到 `'\n'`；非归属进程的输出进各自
  `proc_t.pbuf[148]`，归属行结束后由 `tty_flush_pending` 整行冲刷。
- 临界区：`tty_write_proc` 按行分段执行（pushf/cli…popf），`tty_flush_pending`、
  `tty_proc_gone` 同样包临界区，关闭一切“操作中途被时钟抢占”的窗口；
  分段使单次关中断时长约一行，大文件 cat 不憋时钟。
- 溢出只倒完整行：pending 满（归属者长占未结行，如不带换行的提示符）时，
  只倒出到最后一个 `'\n'` 的完整行，半行留缓冲（见下“根因长跑”）。
- `proc_close_all` 调 `tty_proc_gone`：临终遗言（缓冲残行）直发 + 释放归属。
- 内核消息（fault/kill 通知）仍直调 tty_putc，允许插队。
- kill 栈回收：单槽 reap 改 8 槽环形队列（`reap_q/reap_push/reap_drain`）；
  `sched_kill` 把受害线程 stack_base 排队回收（旧版每次 kill 漏 32KB）。

**根因长跑（值得记一笔）**：行锁第一版仍有约 1/25 行损坏，先后排除/修复了
三个缝——冲刷中途归属清空（加 TTY_FLUSHING 哨兵）、认领顺序（先 claim 再倒
backlog)、操作原子性（临界区）——损坏仍在。最后用内核内排放环日志
（字符+来源路径+tid，事后十六进制导出重建）抓到真凶：**归属者握着不带
换行的提示符可长占一行数秒，后台进程 pending 在 ~3 秒涨过 148 上限，
旧的溢出转储把半行也倒出**，半行的后半截被之后正常 flush 拼上，看起来
就像“交错”。改成只倒完整行后，mix（单 spin＋前台打字）24 行、mix2
（双 spin＋cat）60 行损坏均为 0。

## N2 — TCP 分块传输解码（chunked）

`net.c: net_http_get` 收完响应后：切头/体（补 LF-only `\n\n` 回退）；
扫描 `Transfer-Encoding`（大小写不敏感），含 chunked 则**就地解码**
（解码只缩短，前向拷贝 wp≤rp 安全；十六进制尺寸+扩展、trailer 丢弃、
截断 chunk 容错）。fetch/浏览器/商店从此能读分块编码的服务器。
探针 `chunk`：宿主机原始套接字服务器在 7/100/101 字节切点分块+trailer，
guest 落盘后全文完整、无尺寸行残留。

## N3 — 鼠标滚轮

- `mouse.c`：初始化加 IntelliMouse 敲门序列（采样率 200/100/80 + 读 ID），
  ID=3/4 进入 4 字节包模式；第 4 字节低半字节符号扩展累加 `acc_wheel`。
  串口实证 `[MOUSE] wheel knock id=3 wheel=on`。
- `desktop.c: wm_poll` 取轮 → 按 z 序命中路由：浏览器→`browser_wheel`，
  编辑器→`editor_wheel`，tty 面板→`tty_scroll`，每次路由打串口日志。
- 符号以实测为准：QEMU wheel-down → dz=+1、wheel-up → dz=−1（与最初
  假设相反，三处映射据此定稿）。
- 探针 `wheel`：QMP input-send-event 发滚轮事件，浏览器长页滚动前后
  截图确有变化（results/wheel-before.png / wheel-after.png），tty 路由亦过。

## N4 — 编辑器撤销 + 查找（顺带键盘层补全）

- 前置修复（`keyboard.c`）：PS/2 路径此前**完全不追踪 Ctrl**——新增
  lctrl/rctrl 状态与 `cur_mods()`；修饰键位统一 HID 布局；补 E0 导航键
  （方向/Home/End/PgUp/PgDn/Delete/Insert/KP-Enter/KP-/）。四个消费者的
  Shift 掩码由 `&3` 改 `&0x22`，否则 Ctrl 被误判为 Shift。
- `editor.c`：撤销 = 24 槽快照环（全文 8192B+光标），编辑前压栈；
  连续打字合并为一次快照（光标移动/回车/删除断开）；Ctrl+Z 恢复。
  查找 = Ctrl+F 在路径栏开查询行，Enter 环绕查找并状态栏报位置，F3 重复；
  其余 Ctrl 组合吞掉防误插字。
- 探针 `edit2`：写“alpha beta gamma”→打 xyz→Ctrl+Z→保存（16B 整段撤销）；
  Ctrl+F 查 beta（光标跳到偏移 6）→改 X→保存，cat 得 “alpha Xbeta gamma”。

## 总验收（2026-10-21 中午）

- 探针 **23/23 全绿**：原 19 场景（ring3 fault spawn user ush battery
  mouse gui bigwrite keytest lsbin linux guiapp net fetch browser store
  term shot 不计）+ 新场景 mix / mix2 / chunk / wheel / edit2。
- 官方两段式 QEMU NVMe 持久化测试 **PASS**；宿主机 **全 PASS**
  （FAT32+WAL/VFS、VFS、挂载校验）。
- diff：`results/longos419-full.diff`（63 文件，5917 行，vs 原版树）。

## 诚实的边界（本轮后）

- tty 行级锁下：被 kill 进程的缓冲半行在他人行中途由 proc_gone 直发，
  极端时序下仍可能嵌一行（kill 本身即破坏性事件，未再深究）。
- 编辑器：无重做（redo）、查找无高亮、文件上限 8KB、快照环占 24×8KB 静态内存。
- 滚轮：仅 IntelliMouse 4 字节协议；2 按钮老鼠标无滚轮（协议使然）。
- chunked 解码在 16KB 接收缓冲内就地进行；超大分块响应仍受 16KB 上限约束。
- 既有边界不变：无 TLS；单连接 TCP；DNS 本沙箱无传输（解析器完整）；
  浏览器无 CSS/JS/图片；终端为固定面板（非窗口）；单文件写上限 16KB；
  线程上限 8；sh 无引号/转义/通配；无中文字体。
