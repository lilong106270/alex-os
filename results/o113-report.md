# o113 报告：P6b 第 6b 步收官 — GTK3 hello 真程序上屏响应键鼠

日期：2026-11-03。结论：**P6B6B RESULT 12/12 PASS ×3 连跑**（p6b6b-15/16/17，零 process killed、零 GHELLO CRASH，每轮约 110s）。harness：tools/qemu_p6b6b_test.py；程序：tools/gtkhello.c（GTK 3.24.41，窗口 GHELLO 单按钮占满）经 /wlrun＋/wlcomp 在客机内运行。回归链（27 项，含经典 21＋o106/o107/o110/o111h/p6b6a/p6b6b）已用全新检查点发车（o113-chain-state），裁决另行跟进。

## 本步逼出的六处真问题（全部已修）

1. **客机缺 xkb 数据**：合成器给 format-0 无 keymap 时 GDK 按 RMLVO 默认规则建 keymap，测试盘缺 /usr/share/X11/xkb → GTK 空指针崩。造盘补 copytree /usr/share/X11/xkb（o113b）。
2. **gdk-pixbuf 嗅探全灭**：Ubuntu 构建带 GDK_PIXBUF_USE_GIO_MIME，格式检测走 g_content_type_guess() 查 /usr/share/mime 数据库，不走 loaders.cache 魔数；测试盘缺该库 → 一切图片 "Unrecognized image file format"，GTK 死于 image-missing.png 加载。造盘补 copytree /usr/share/mime（o113c）。定案靠自写探针 pixprobe.c 逐层排除＋读 gdk-pixbuf 2.42.10 源码。（红鲱鱼：探针自带 1×1 PNG 的 IDAT CRC 本就是错的，宿主同样报错，与本项无关。）
3. **wlcomp 三修**：①registry 广播循环漏 wl_output（g<5 而接口表 6 项）；②seat 只在 wl_display.sync 时采样，GTK 空闲不发 sync → 点击永不达——主循环改 poll(100ms) 超时驱动 seat_round；③缓冲注册上限 4 < 数组 16，GTK 第 5 个缓冲 commit 被判 unknown buffer 并杀掉合成器——上限改 16 且该分支改非致命（WARN＋release＋继续）。
4. **EP_UNIX 的 EOF 不可 poll**：lx_fd_readable 的 EP_UNIX 分支只有 cnt>0，对端关闭后 poll 永不返回可读，wlcomp 等不到客户端断开（SERVER_DONE 假）。改为 `cnt>0 || ends<2 || shut_wr[1-ue] || shut_rd[ue]`，与 upair_read 的 EOF 条件镜像。修后整跑 470s→113s。
5. **memfd 全局槽只有 8**：GTK 会话 churn 大量 memfd（窗口池随 resize 重建＋每次指针 enter 建光标池），耗尽后 memfd_create 回 ENOMEM，GDK 在 gdkdisplay-wayland.c 的 open_shared_memory 报错后继续走、NULL+0x40 解引用被打死（崩溃紧跟按钮按下——enter 先于 press 触发光标面创建）。lx_mfds 8→64（LX_MFD_MAX，七处边界同步）。密封路径本身（MFD_ALLOW_SEALING／F_ADD_SEALS）实现无误。
6. **缺页物化无锁竞态（SMP）**：fault_dispatch 不走 syscall 的串行化，map_user/map_user_prot 三级页表 check-then-create 完全无锁；GTK 多线程启动期两 CPU 同时物化同一新区 → 各建一张中间表，后写者胜出、loser 的表连同已写 PTE 被孤儿化（丢映射／走表走进已复用帧 → 内核态 fault cs=8／进程被误杀，落点随机：启动、点击、退出都中过）。新增叶子自旋锁 lx_map_lock 包住两个 creator 函数本体。修后三连跑全净。

## 6a 复核
p6b6a 复跑 17/18：唯一假项是 harness 的 UNLOCK（桌面解锁 GUI 步骤偶发未命中），17 项协议检查全过、SERVER_DONE 已转正（EOF 修复在 6a 同样生效）。

## 遗留（非阻塞）
- wlcomp 的 seat 追踪调试打印（W5 SEAT/PUMP 等）仍在，6c 或 P6 收官前清理时再评估去留。
- wlcomp configure 尺寸仍 200/120（wtest 遗产）且忽略 xdg set_window_geometry（整缓冲含 CSD 阴影当窗体）；点击坐标已验落在按钮上，6c 前可顺手改 configure 0×0。
- 早期出现过的内核态 fault（vec=0D/cs=8）在 EOF＋页表锁修复后未再复现，继续观察。

下一步：6c（Qt hello，须先装 Qt 闭包）；其后 P6 收官前 NAS 适配批（鼠标定性／DHCP 单播／ush net 手配 IP）。
