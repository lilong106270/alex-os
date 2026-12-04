# o99 在线更新器（双槽）报告 — 2026-11-01 收官

## 结论

Alex OS 有了双槽在线更新：新内核先写入备用槽并置为待定（pend），
下次启动由选槽器试启；新内核成功挂载后自提交（cur=本槽），
若试启两次仍未提交（或镜像根本加载不了），选槽器自动回滚到旧槽。
定版验收 20/20 两轮（r4 09:47、r5 10:04），回归链 18 项全绿
（o99→o81，12:08 CHAIN-EXIT 0）。

## 设计

- **选槽器 slotboot**（独立 EFI，6,656 B）安装为 \EFI\BOOT\BOOTX64.EFI；
  内核双槽 \EFI\ALEX\KA.EFI / KB.EFI；状态文件 \EFI\ALEX\STATE
  （固定 128B 文本：cur / pend / tries / boot，空格填充）。
- **布局常量单点真源** `src/slotlayout.h`，slotboot.c、install.c、
  update.c、tools/make_uefi_disk.py 四方共享。KA/KB 的 FAT 链在
  格式化时全长预置，更新只写数据簇＋目录 size＋STATE，永不动链。
- **slotboot 逻辑**：读 STATE → pend 存在且 tries≥2 则回滚
  （清 pend、打 ROLLEDBACK）；否则 tries++ 启 pend；无 pend 启 cur。
  槽位经子镜像 LoadOptions 传 "SLOT=X"。**pend 镜像 LoadImage
  失败 → 立即清 pend 再兜底启 cur**（打 `pend dropped (unloadable)`）。
- **内核侧**（src/update.c）：自捕获改读本槽 K<slot>.EFI；
  update_boot_commit() 挂在挂载完成后、sched_init 前：
  pend==本槽 → 写 STATE 提交，打 `[UPDATE] committed slot=X`。
  `ALEXOS_NOCOMMIT=1` 构建跳过提交（供回滚验收造"坏"镜像）。
  ESP 定位：先试系统盘分区 0，失败则扫全部盘并以 STATE 魔数验明。
- **ush 命令**：`update`（状态）、`update <base-url>`（拉 UPDATE.TXT
  清单 size/sha256/ver → 拉 KERNEL.EFI → 验 size＋sha256 → 写备用槽
  →置 pend；已有 pend 时拒绝）、`update cancel`。
  HTTP 明文 GET 自写，与更新器共用零件供 o100 复用。

## 验收（tools/qemu_o99_test.py，20 项，五次同盘启动）

1. B1：tag=base 启动、暂存 v2 到 B 槽、status 显示 pend=B
2. B2：chosen=B、tag=v2、committed、再暂存 bad 到 A 槽
3. B3：chosen=A tries=1、tag=bad、commit disabled（不提交）
4. B4：tries=2、再次试启 bad
5. B5：ROLLEDBACK、chosen=B、tag=v2；全程 NO_TRIPLE

服务器用动态空闲端口＋绑后探活（吸取残留 http.server 污染 r2 的教训）；
UPDATE.TXT 由测试按夹具现算。夹具必须用当前源码重编
（r3 曾因夹具是修 rxbuf 前的旧构建而假失败）。

## 顺带修的真 bug（全系统受益）

- **net.c TCP 接收是线性缓冲非环形**：rxbuf[16384] 只增不回收，
  任何连接收满 16KiB 永久卡死——旧小请求流程从未踩到，大文件下载
  必挂。net_tcp_read 已加回收：读空复位、满时压缩搬移
  （与拷贝同一无睡眠区段，守 net_poll 无锁调用纪律）。

## 过程事故（如实记录）

- r1 7/20：撞上上述 16KiB 墙，定位并修复。
- r2 被调试残留 http.server（占 8909 端口）污染：客机暂存了调试假
  文件，boot2 时 slotboot LoadImage 失败自动兜底回 A 槽——
  **回滚兜底被这次事故真实验证**。此后测试服务器一律动态端口＋探活。
- 回归链 10:13 被宿主 VM 换代杀于 o99 中途，凭同一状态目录
  检查点续跑全过——断点续跑纪律第六次实战验证。

## 边界（v1 已知项）

- 下载速度约 10.6KB/s（TCG＋slirp＋轮询所致），5MiB 约 8 分钟；
  验收超时已按此给足。
- 仅 HTTP 明文；完整性靠清单 sha256（清单与镜像同源同通道，
  无独立签名）——签名校验留待后续。
- 更新对象只有内核 EFI；用户态/数据卷更新未做。

## 下一步

o100 原生包管理器（与更新器共用下载/校验零件），随后刷新安装
镜像（整合 o99＋o100 出厂），最后拍 demo-p4.mp4。
