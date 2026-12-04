# o114 报告：P6b 第 6c 步收官 — Qt6 hello 真程序上屏响应键鼠

日期：2026-11-04。结论：**P6B6C RESULT 12/12 PASS ×2 连跑**（p6b6c-4/5）。harness：tools/qemu_p6b6c_test.py（6b harness 的 Qt 版）；程序：tools/qthello.cpp（Qt 6.4.2 Widgets，窗口 QHELLO＋单按钮），经 /wlrun＋/wlcomp 在客机内运行。造盘新增：Qt6 闭包 15 库＋platforms/libqwayland-generic.so、wayland-shell-integration/libxdg-shell.so、wayland-decoration-client/libbradient.so（同构 qt6 插件路径），wlrun 环境加 QT_QPA_PLATFORM=wayland。

## 本步逼出的三处真问题（全部已修）

1. **configure 死锁（主因）**：wlcomp 只在 surface 空提交时才发 xdg_toplevel.configure（GTK 在 realize 时恰好发空提交，侥幸通过）；而 Qt 的 shm 窗口按 xdg-shell 语义等首个 configure 到达后才画第一帧、才提交——两边互等，窗口永不出现（首跑：TITLE 到、PRESENT 永不到）。修法：get_toplevel 时立即发初始 configure（这本就是 xdg-shell 要求合成器做的事）。另记：Qt 的 "Failed to load client buffer integration" 对 QWidget 程序是红鲱鱼——QWidget 走 RasterSurface，createPlatformWindow 直接建 QWaylandShmWindow，根本不走 EGL 集成；QT_WAYLAND_CLIENT_BUFFER_INTEGRATION=wayland-shm 的尝试无效（该集成无插件形态），已保留在 wlrun 环境但不依赖它。
2. **Qt 拒收 format-0 keymap**：wlcomp 先前发 keymap format 0（无 keymap）＋空 memfd；GTK 容忍（直接用 evdev 码），Qt 报 "unknown keymap format: 0" 后无 keysym，全部按键事件被丢（9/12 那轮：CLICKED 到、KEY 永不到）。修法：宿主用 libxkbcommon 编 pc105+us 真 keymap（64,755 B），造盘以 /wlkeymap  staging，wlcomp 在 get_keyboard 时把文件写入 memfd、发 format 1（xkb_v1）＋真实长度；文件缺失时回落 format 0。
3. **wlcomp 调试打印与座位追踪**仍在（W5 SEAT/PUMP 等），P6 收官前清理时再评估去留；wlcomp configure 尺寸仍 200/120（wtest 遗产），Qt 窗按 configure 缩到 200×120 仍可点按，暂不动。

## 附带
- o113 回归链 27/27 已于 2026-11-04 00:06 收官（含 6b 复核 12/12）；链中途遭云 VM 换代打断一次，凭检查点续跑，只补 6b 与 o90 两项。
- 下一步：P6 收官前 NAS 适配批——①鼠标硬件驱动先定性（trim.vm 指针不画不动、键盘正常；Chromebook 3 键鼠同死；候选：中断投递／设备类别／光标绘制与初始化绑定）②DHCP 单播回复兼容（QEMU 构造单播回复场景验收）③ush net 手动配 IP 入口。
