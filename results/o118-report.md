# o118 — P6 阶段收官（2026-11-04）

P6 = 图形栈：从内核像素呈现 API 到真第三方工具包应用在本机
合成器上运行，外加收官前并入的 NAS 适配批。全量回归
**31/31**（o117-chain，中途 VM 换代一次、凭检查点续跑），
演示视频 results/demo-p6.mp4（2560×1440，80.0s，真屏实录：
解锁→终端→GTK 窗口点击/按键→Qt 窗口点击/按键→net 状态，
一镜到底）。

## 组成（各步报告在 results/ 与设计稿 p6b-design.md）

- **P6a**：SCM_RIGHTS 传 memfd、memfd 改页帧 backing＋
  MAP_SHARED 同帧＋fork 共享（o106/o107）；内核 PRESENT/
  REFRESH 像素呈现（o110）；睡眠冻结与阻塞 send 修复（o111）。
- **P6b**：自研 Wayland 合成器 wlcomp＋启动器 wlrun。
  协议骨架→wl_shm 首帧→xdg-shell→seat→数据设备五步全过；
  6a 真 libwayland 客户端 18/18（逼出五处真协议修正）；
  6b 真 GTK3 hello 12/12（六修，含内核 EOF 可读性、memfd
  槽 8→64、缺页物化页表锁）；6c 真 Qt6 hello 12/12
  （configure 死锁、真 xkb keymap 两修）。
- **NAS 适配批**（P6 收官前置，用户 2026-11-03 令）：
  ①USB 鼠标/平板＋光标重绘（o115）②DHCP 单播回复兼容
  （o116）③ush net 手动 IP＋/NET.CFG 持久化（o117）。

## 收官期插曲（如实记录）

demo 首录时第二个图形会话（Qt）反复起不来，一度疑似
"会话生命周期"缺陷。分段复现后定性：**会话本身可连续
运行**（mini 客户端连跑 3 场全过；GTK→mini 全过），失败
集中在自动化在窗口关闭/焦点交接窗口期内的抢打输入——
键击被过渡期吞掉或点歪（曾开出桌面右键菜单）。demo 加
25s 落定后 GTK→Qt 一镜全过。此定性属"测试工装时序"，
非产品缺陷；期间另有一例 musl 堆 fault 一闪而过（二次
启动时 alloc_slot 读野指针），未再复现、未定性，留观。

## 已知边界（转 P7 差距清单）

- 合成器为单客户端演示级：窗口几何固定 200×120、忽略
  set_window_geometry、用户窗 2 槽、无窗口装饰/移动。
- 平板仅 xHCI 栈；EHCI/UHCI 下未覆盖（待 NAS 侧确认
  trim.vm 控制器类型）。
- futex 仍为轮询实现；TLS 无 PFS/1.3 等既有差距不变。
