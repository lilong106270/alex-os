串口行被吞修复（备好待合入；等 O36-7 全量回归结论落地后才动 src/ 并重建）

根因（2026-10-24 16:2x 查实）：
- [SCHED] preemptive 标记在 kernel.c:137 打印，此时 smp_init 已拉起 AP、
  shell/beat 线程已创建，多个 CPU 可同时调用 serial_putc。
- serial.c 的 serial_putc 无任何锁：两核同时 poll LSR 都见 THR 空、同时
  outb，后写字节顶掉先写字节；两行字符互相穿插，harness 在日志里找不到
  连续的 "[SCHED] preemptive" 子串 → BOOT_READY 假阴性（o10/o14 等反复中招）。
- klog_putc 的环形缓冲同样无锁（顺带被此修复串行化）。

修复（serial.c.new 为整文件替换版）：
- 静态自旋锁 + cli/sti 保存恢复，只在 serial 层内部使用（叶子锁：持锁期间
  不调用任何其他子系统，klog_putc 不反调 serial，无锁序问题）。
- serial_putc：逐字加锁 → 防字节顶掉。
- serial_text / serial_hex32 / serial_hex64：整段一次加锁 → 行原子性，
  标记行不再被打散。
- 同 CPU 重入死锁的排除：持锁段只碰 UART 寄存器与调用方的字符串（内核
  镜像/静态区，恒映射），自身不会触发 fault；持锁期间本地中断已关，
  中断处理不会在本 CPU 上重入；其他 CPU 的 fault 至多自旋等持锁者写完
  （微秒~毫秒级有界）。无需 owner 跟踪。

验证（合入后）：
1. 连开 10 次 QEMU（probe 或 o12 风格启动），每次串口日志里
   "[SCHED] preemptive" 必须完整出现。
2. 复跑 o10、o14、o12、o13（BOOT_READY 历史中招户）全绿。
3. 顺带看 [LX] 回执行与 shell 横幅不再穿插。
