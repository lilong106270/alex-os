# LongOS 4.19 — L4–L8「把 Linux 该有的功能做进去」完成报告

日期：2026-10-21（接 G4–G6 图形版 Linux 之后，用户指令「继续做下去，把所有 linux 系统该有的功能都做进去」）

## 做了什么

### L4 文件系统大文件写入
- 根因：原 `fat32_write_file` 把数据扇区＋双份 FAT＋目录项塞进单个 ≤8 扇区 WAL 事务，文件超过约 2.5KB 必失败。
- 新实现：先精确计算本次写入的扇区足迹（数据扇区＋实际变更的 FAT 扇区×副本数＋目录扇区）。**足迹 ≤8 时单事务原子提交**——崩溃恢复后要么旧文件完好、要么新文件完整，与原有实现的保证一致，宿主机故障注入测试逐点验证（见下）。足迹超限才走分阶段回退（扩链→数据分批→目录项→释放尾簇），每个阶段边界文件系统结构合法。
- 验证：新探针 `bigwrite`——6000 字节三次追加写入后回读校验（长度＋图案）通过，写后 storagetest PASS。

### L5 系统调用扩展＋每进程 cwd
- 新增 RTC 驱动（CMOS，端口 0x70/0x71，处理 UIP/BCD/12-24 小时制/世纪寄存器）。
- syscall 12–24：stat、mkdir、unlink、rmdir、rename、chdir、getcwd、kill（退出码 128+sig）、uname（LongOS/longos/4.19/x86_64）、time（RTC）、sysinfo（内存/uptime/进程数）、getdents（按路径＋序号枚举目录）、lseek；另加 33 procinfo（按 tid 枚举线程）。
- `proc_t` 增加每进程 cwd（相对路径解析含 `.`/`..`/重复斜杠归一），spawn 子进程继承父 cwd。
- 内核 shell 新增 `date`、`kill <tid>` 命令。

### L6 管道与重定向
- 统一端点模型：每进程 fd 0–10 都是端点（键盘/tty/vfs 文件/管道读端/管道写端），继承与 dup 共享端点、vfs 端点在子进程侧改为复制一份独立 vfs fd（`vfs_dup_fd`）——否则父进程 spawn 后关自己的 fd 会把子进程的 stdin 一起关掉。
- 管道：4 根×4KB 环形缓冲＋读者/写者引用计数；空读返回 -3（would-block，用户态轮询）、无写者返回 0（EOF）、无读者写返回 -1。syscall 30 pipe、31 spawn2（rcx 打包三个标准 fd 的映射）、32 dup2。
- 途中修掉一个老 bug：vfs 的 TRUNC 标志原先在**每次** write 时都截断，多段写（重定向 echo、cp 分块）会把先写的内容清掉；改为首次写时截断并清标志。

### L7 用户态工具集＋sh 重写
- `user/sh.c` 全量重写：空格分词、按 `|` 切最多 4 段、`<`/`>`/`>>` 重定向 token、尾随 ` &` 后台。外部命令走 spawn2 接线管道/文件；内置命令：help、echo、exit、wait、pwd、cd、ls、mkdir、rm、rmdir、touch、cp、mv、ps、kill、uname、date、free、sleep。启动自动执行 `/USHRC.TXT`（逐行执行，跳空行与 `#` 注释）。
- 用户程序：hello、bad、spin（新增可选步数参数 `spin <n>`）、cat（无参时 stdin→stdout 过滤模式）、upper（大写过滤器）、big、gui。

### L8 用户态 GUI 接口
- WM 增加 2 个用户窗口槽（所有者 tid、动态标题、参与 z 序/拖动/关闭/最小化），内容由进程自己绘制；窗口被遮挡/移动后给所有者发 expose 事件请求重绘；进程退出统一回收窗口。
- syscall 40–44：gui_open / gui_rect / gui_text / gui_event（expose/click）/ gui_close，绘制在内核侧按窗口内容区裁剪。
- `user/gui.c` 演示程序：开窗、画色块与文字、点击计数（点击处标记）、600 tick 或按 q 自动关闭并报告点击数。

### 总验收途中发现并修掉的三个真 bug
1. **键盘符号层缺失**：key_ascii（用户态）与 asc（内核 shell）只有字母数字和 -/./，标点的 Shift 层（`>`、`|`、`&` 等）全部丢失；已补全美式布局双层映射。探针的按键名映射同步修正（原先把符号当 QEMU 按键名直发，被静默丢弃——这是 linux 探针第一轮重定向/管道全红的真因）。
2. **用户程序误用 SSE**：编译器曾为结构体拷贝生成 `movaps`，而内核不保存 XMM 状态、用户栈也不保证 16 字节向量对齐，ring-3 一执行就 #GP。用户程序统一加 `-mno-sse -mno-sse2 -mno-mmx`。
3. **spawn 登记竞态（偶发整机 halt）**：新线程在 `process_spawn` 登记完 proc 之前就可能被抢占运行，若此时触发 CPU fault，fault_dispatch 因查不到 proc 而误判内核故障、整机停机（user 探针在套件中偶发复现，单独重跑又通过）。修法：线程创建为挂起态（调度 state 4），proc 先登记（used/tid）后才 `sched_thread_release` 放行；同时 fault_dispatch 对用户态 fault 永不走整机 halt，未登记也只退出该线程。

## 验收证据（最终构建）
- 官方两段式：`QEMU NVMe PERSISTENCE TEST: PASS`（/tmp/lq-final2）。
- 宿主机套件 4/4 PASS：WAL、FAT32+WAL/VFS（增长 18＋收缩 16＋创建 18＋mkdir 16＋unlink 14 个故障切点、13 个撕裂扇区用例、损坏日志 fail-closed）、VFS（新增 fs_list 桩）、FAT32 挂载校验。
- 探针全绿：ring3、fault、spawn、user×3（竞态修复后连跑三次）、ush、battery（22 命令＋双见证）、mouse、gui（WM 10/10）、bigwrite、keytest、lsbin、linux（18 项：USHRC/pwd/cd/ls/cp/重定向/追加/管道/输入重定向/uname/date/free/ps/spin 200 &＋kill＋wait 137）、guiapp（开窗＋点击 1 次＋自动关闭）。
- 截屏：`results/gui-ring3-app.png`（ring-3 窗口实景）、`results/kernel-date.png`（内核 date 输出，UTC 与宿主机一致）。
- 全量 diff 已刷新：55 个文件、3810 行（`results/longos419-full.diff`）。

## 已知边界（如实）
- vfs 暂存上限 16384 字节，单文件写入仍以 16KB 为界；超 8 扇区足迹的写走分阶段路径：结构始终一致，但内容原子性只对单事务尺寸内的写有保证。
- 管道为轮询模型（would-block -3），没有阻塞读/唤醒；管道数 4、缓冲 4KB。
- kill 的受害线程 32KB 内核栈不回收（reap 槽归属所致），每次 kill 漏一份。
- 线程上限 8、并发进程 ≤5、spawn 镜像缓冲为静态区等既有边界未变。
- 用户窗口 2 个；无 backing store，被遮挡内容靠 expose 事件由程序重绘；GUI 事件只有 expose/click，键盘仍归 tty 焦点所有者。
- sh 只支持空格分词（无引号/转义/通配），运算符两侧需要空格；ls 会列出 FAT 目录自带的 ./ 与 ../ 行。
