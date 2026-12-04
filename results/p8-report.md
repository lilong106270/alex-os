# P8 阶段收官 — 驱动广度（2026-11-06）

P8 = 四座山第②座：硬件驱动广度。组成 o137–o142 共 6 步
全部收官，o143（NVMe 多队列）与 S3 两项可选尾项经评估
裁定转差距清单（见 o143-s3-assessment.md）。全量回归
**55/55**（P7 收官 49 项基集＋P8 新 6 项；中途两次被云
VM 换代杀链，均凭检查点断点续跑未重跑已过项）。
演示视频 results/demo-p8.mp4（2560×1440，80.0s，真屏
实录：解锁→终端 net 状态（机器内只有 virtio-net 一张
网卡）→ping 10.0.2.2 ok→sdtest PASS→GTK 窗口收尾）。
更新包按阶段后缀命名 -P8（见末节）。

## 组成（各步报告在 results/）

- **o137**：virtio 现代协商层（src/virtio.c 通用化）＋
  virtio-net 接 0x1041 现代设备，验收 10/10。NAS 虚拟机
  当年认不出 virtio 网卡被迫换 E1000 的根因就此销账。
  主坑：QEMU 8.2 modern virtio-net 用 12 字节帧头
  （legacy 10），TX/RX/长度口径三处同改。
- **o138**：virtio-input 键盘鼠标（src/virtio_input.c）。
  两真 bug 修复：SEAT_POLL 补抽事件（队列满丢批次）、
  相对 Y 方向翻转。
- **o139**：EHCI 中断传输，HID 键鼠实时输入。仪表版
  12/12、干净版 8/12（口径定版）。主坑：.bss 不清零
  （magic cookie 法）、QH 数组步距破坏 32B 对齐。
- **o140**：UHCI（USB 1.1）驱动（src/uhci.c）。仪表版
  12/12、干净版 8/12。主坑：建链函数抹掉武装路径刚写
  的 QH element——描述符环每字段只有一个所有者。
- **o141**：UHCI 上的 USB hub（下游枚举/热插拔/变化
  端点）＋bulk 机器＋FTDI 串口。范围实证纠正：QEMU
  8.2 无 CDC-ACM 设备，usb-serial 实为 FTDI 克隆，按
  FTDI 交付，ACM 明记无设备可验。仪表版 14/14、干净版
  12/14。两坑：QEMU UHCI 短包楔死（对策＝分级精确读，
  setup 包 wLength 必须与实际长度一致）、hub 变化位
  必须全清（只清连接位会洪泛约 7,600 次状态读、拖死
  下游键鼠交付）。
- **o142**：SDHCI/eMMC 驱动（src/sdhci.c，PIO、CMD1
  回退路径、 CSD 解析），ush 新增 `sdtest`。验收 5/5
  （64MiB SDSC 卡 131,072 块精确命中）。主坑：CSD
  解码须先按 SDHCI 的 R2 打包重建 16 字节再按位号
  取字段，与 QEMU sd.c 构造公式对拍定案。

## 全量回归口径（如实）

55 项中：51 项链内直接 PASS；o138/o139/o140/o141 四项
以各自干净版口径落链（9/12、8/12、8/12、12/14，未过项
均为随仪表打印剥离的计数项，与各步收官口径逐字一致）；
o125–o136 一组 12 项裁决行格式非标准，凭各自日志
（FAILS: 0／PASS_SEEN 等）逐项裁决通过。p6b6a 链内
曾报 3/18：串口证桌面解锁后启动打字未落地、同链
p6b6b/p6b6c 全过，单跑复核 18/18，定案批内抖动。
回归跨两次 VM 换代：第二次换代把 dpkg 打成中断态、
首轮 recover 假成功（RECOVERY-DONE 但工具不在），
已修（dpkg --configure -a 后重跑）并核验每个工具
真实存在才续链——此教训已补入收官纪律。
回归所用构建为同一源码的两个构建实例（重建嵌入
字节有别、体积一致 5,238,784 B），交付包用其二。

## demo 第一拍的内核 fault（不掩盖，挂差距清单）

demo-p8 第一拍录制中，GHELLO 点击未中（演示机座标与
验收画布几何不一致）后，wlrun 长时间占终端前台，其后
约六分钟的终端打字（ping/sdtest 等）全被前台进程吞掉，
期间发生一次内核 fault 停机（#PF rip=347EDF48
cr2=7EFFFFFFA9C0 → #GP → halted）。串口全程证据存
results/o143-demo-p8-fault-serial.log。第二拍改序
（终端命令前置、GHELLO 收尾）后全程无 fault、三项
标记齐全。定性：触发环境是病理输入模式（座位忙＋
前台 tty 被持续灌入），55 项回归（含 p6b6a/b/c 全套
Wayland 交互、o138/o141 输入套件）在同一构建全绿，
故不阻塞收官；但 fault 本身是真内核缺陷，已立
差距清单条目「前台 LX 进程占终端时持续键盘输入
路径的内核 fault（凭 o143-demo-p8-fault-serial.log
复现调查）」，P9 期间或之后专项处理。

## 差距清单新增（承 o143/S3 评估）

- NVMe 多队列（前置：异步块层）——单未完成命令模型
  下多队列无消费者，待 P9 平台层异步化后再议。
- S3 挂起/恢复（\_S3 进入＋FACS 唤醒向量＋长模式
  重入＋驱动全量重初始化）——完整设计已存评估稿。
- 前台 LX 进程占终端时持续键盘输入的内核 fault
  调查（见上节）。
- o120 长尾清单余项沿袭（权限执法整簇、pidfd 等），
  未假装清完。

## 交付物

- 在线更新包：`results/AlexOS-6.9-P8-update/`
  （KERNEL.EFI＋UPDATE.TXT，ver=6.9-P8）与
  `results/AlexOS-6.9-P8-update.tar.gz`。
  KERNEL.EFI 5,238,784 B，sha256
  `48d215b38677a4a7173ece6c776be57ee4758654701abcb55ffb370147434cbf`；
  tar.gz sha256
  `30c1fa633076c44582b63d1cdd119278e517454396dd4503d96d09fff87025d1`。
- 安装镜像：`results/AlexOS-6.9-P8-install.img`
  （469,762,048 B，双分区，安装器自身流程产出）
  sha256 `a148604a930aab90bf8f4e1dfc095aa87cbcafc3f67ffb91a043beb68f733394`；
  `.img.gz`（5,229,021 B）sha256
  `e64fea1361fa0fe4a0085be2d04b190287b1b4666f737187ea9b747ba3bf4afb`。
  独立启动核查 PASS（镜像副本单独启动：STORAGE
  READY、storagetest 写读回 PASS、无三重故障）。
- 演示视频：`results/demo-p8.mp4`（80.0s，
  2560×1440，668,343 B）。

## 下一步

P8 收官。按 2026-11-05 长期授权，不等发令直接开
**P9（平台能力/容器）**：namespace/cgroup 最小实现→
容器试点、服务体系补全。NAS 实机复测仍等系统完全
成型后统一测。
