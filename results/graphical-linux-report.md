# LongOS 4.19 — 图形版 Linux 阶段报告（G4–G6 窗口管理器与图形应用）

日期：2026-10-21（接续《图形界面阶段报告》G1–G3、《类 Linux 演进报告》L1–L3）
证据截屏：`results/gui-desktop-wm.png`（Files 窗口被 System Monitor 压住的层叠状态）、`results/gui-final.png`（ush 退出后焦点回到 Terminal、Files 窗口列出 4 个 ELF 及大小）
全量 diff：`results/longos419-full.diff`（41 文件，2620 行）

## 用户指令
"继续推进完善，我要图形版 linux"——在已有帧缓冲桌面（顶栏＋tty 面板＋鼠标指针）之上，补齐窗口管理与点击语义，做成可实际操作的图形桌面。

## G4 窗口管理器（desktop.c 重写为 WM）
- 窗口状态表（位置/大小/z 序/打开/最小化）＋焦点模型：最上层窗口标题栏高亮，点击任意窗口提升 z 序并聚焦。
- 标题栏**拖动**（按下标题栏跟随指针、松开落位，带 `[WM] drag <app>` 串口标记）、**关闭**（红色 X 盒）、**最小化**（_ 盒）；关闭/最小化/拖动都会擦除旧矩形并重绘桌面 chrome 与其余窗口——被压住的窗口能正确复原（无合成器，靠重绘序）。
- 键盘焦点显示与真实焦点（kbd_user_focus）同步：ush 自行退出后任务栏/图标/tty 边框自动切回 Terminal（shell 在 ush 启停两点调 wm_redraw）。

## G5 桌面外壳与图形应用
- 右侧**图标栏**：Terminal、User Shell、Files（文件夹图形）、System（i 徽章），单击启动/聚焦，状态高亮。
- 底部**任务栏**：LongOS 开始区＋五个应用按钮（活动窗口下划线高亮、最小化置灰）；点活动窗口的任务栏按钮即最小化，再点恢复；开始区打开 Help。
- **Files** 应用：列出 VFS 根目录（名称＋字节数、路径与条目数，数据与 shell 的 ls 同源）。
- **System Monitor** 应用：运行时间、内存 free/total、线程数与切换数、分辨率、文件系统类型、键盘焦点、用户 shell 状态；打开期间由 beat 线程定时刷新数值。
- **Help** 应用：图形会话操作说明。键盘侧另有 `gui` / `gui files|system|help` 命令可重绘/打开应用。

## G6 鼠标点击语义
- mouse.c 补齐按钮状态：IRQ 里按包字节 0 的低 3 位追踪左右中键，按下/抬起边沿排队，线程上下文经 mouse_take_press/release 消费；wm_poll 在输入循环里（mouse_poll 之后）做命中测试：任务栏→图标→窗口（关闭/最小化/标题拖动/正文聚焦）→桌面（点 tty 面板聚焦用户 shell、其余聚焦内核终端）。
- 点 User Shell 图标即启动 ring-3 的 sh 并交键盘焦点（复用 shell_start_user_shell 钩子），与键盘 ush 路径行为一致。

## 验收（最终构建，全绿）
官方两段式 NVMe 持久化 PASS；宿主机 4/4；八个探针全绿——新增 **gui 探针 10/10**：图标打开 Files、标题栏拖动、任务栏打开 System、关闭盒关窗（且命中测试正确穿过下层 Files 窗口）、任务栏聚焦/最小化/恢复 Files、点图标启动 ush 并在其中 echo、exit 后 storagetest 恢复；ring3/fault/spawn/user/ush/battery/mouse 无回归。

## 已知边界
1. 内核 shell 与 user tty 仍是固定表面（不是可拖动窗口）：它们的文本没有回滚缓冲，被窗口盖住的旧输出在窗口移开后不恢复（同早期 X11 无 backing store）；WM 窗口之间则可正确复原。
2. 窗口不可缩放；只有三个内置应用窗口，尚无用户态 GUI 程序接口（GUI 还在内核侧，用户进程只有 tty）。
3. 单击即启动（无双击）；拖动时指针会被重绘盖住、停下后下一次移动才重现。
4. fs 写偏移 bug、进程上限等既有边界不变（见《类 Linux 演进报告》）。
