# O28 报告 — 声音（Intel HD Audio）

日期：2026-10-23。版本保持 6.8（O27 已升）。EFI 701,440 字节。

## 交付内容

**HDA 驱动（新 `src/hda.c` / `src/hda.h`，build.py 已加）**
- 自带 PCI 配置读写，按类码（04/03）定位控制器（QEMU ich9-intel-hda
  8086:293E），BAR0 MMIO，PCI command 置 MEM+BME。
- 控制器复位（GCTL CRST）后查 STATESTS codec 存在；verb 通路只用
  Immediate Command 接口（ICOI 0x60 写 / ICII 0x64 读 / ICIS 0x68 状态）；
  延时一律忙等（早期 init 时 tick 未启动、且 interrupts_enable 在
  kernel_main 末段，tick 等待会死锁 — 本轮两次实证后定的纪律）。
- 拓扑遍历：根节点 → AFG（param 0x05 == 1）→ widget 类型找 DAC（0）
  与带输出能力的 Pin（4）。QEMU 实测 codec id 0x1AF40012、DAC nid 2、
  Pin nid 3。
- 输出通路：AFG/DAC/Pin 上电 D0、Pin 连接选择条目 0、OUT_EN、EAPD
  （若有）、DAC 格式 48kHz/16bit/2ch、转换器流 1 声道 0。
- 播放 `hda_beep(freq, ms)`：合成整秒波形（恰 freq 个周期，三角波软化）
  填 192,000B 静态 PCM 缓冲；BDL 2 条目各半圈；流描述符 SRST 序列后
  写 BDPL/CBL/LVI/FORMAT、SDCTL 流标签、RUN；按 tick 等待后停流并打印
  LPIB 最大值作 DMA 流动证据。
- 集成点：kernel.c 在 apic_timer_start 后 `hda_init()`；内核 shell 新命令
  `beep`（880Hz/500ms）与 `vol [N]`（查/设音量）。

**音量（真百分比曲线）**
- DAC 输出放大器 SET_AMP（双声道，0% 另置静音位）。
- **关键修正**：增益步数按编解码器自身能力缩放 — init 时读 DAC 的
  amp capabilities（param 0x12）取 offset 字段（0 dB 步值）为满量程
  `amp_max`，增益 = pct × amp_max / 100。详见下方故障 2。

**设置中心「声音」页（侧栏索引 3，原 3–10 页顺移为 4–11）**
- 状态行（hda_present）、音量行＋200px 量条、点音量行循环
  0→25→50→75→100、测试音按钮（hda_beep 880/600ms）、说明行；
  日志 "volume N" / "sound test"；`/SYS.CFG` 新键 `vol=`，cfg_load 时
  应用到驱动。

## 验收（tools/qemu_o28_test.py，24/24 PASS）

QEMU 注入 `-device ich9-intel-hda + hda-output + -audiodev wav` 抓包。
- 串口：codec ok 行、9 次播放全部 LPIB > 0x10000、音量阶梯日志、关机。
- 像素：声音页、量条墨迹。
- **WAV 证据**（回归日志存档）：五个可闻段 RMS =
  [8986 (@100), 2184 (@25 = 24%), 4469 (@50 = 50%), 6658 (@75 = 74%),
  8981 (@100)]，静音段为数字零，DFT 峰值频率 **880 Hz** 精确命中。
  段间以静音播放分隔（停流不写文件，背靠背播放会在抓包里粘连 —
  验收方法本身的坑，已在测试注释中写明）。
- 持久化：音量 25 二轮开机经 cfg_load 恢复（"[HDA] volume 00000019"）。

全量回归（regress_o28.sh → results/o28-regression.log）：主体 36 套
rc=0；o10/o17 的 BOOT_READY 假阴性（串口行被并发写吞，已知模式）复跑
16/16、8/8 裁定；o26 首跑 44/49 系真测试 bug — 声音页插入后侧栏索引
顺移，其二轮开机段三处索引漏改，已修复跑 49/49。**判定全绿。**

## 两个故障的定位过程（如实记录）

1. **播放流 LPIB 恒 0**：寄存器回读（SDCTL RUN+STRM、CBL、LVI、BDPL）
   与 codec 状态回读（流/声道 0x10、pinctl 0x40、功率 D0、格式 0x0011）
   全部正确，引擎无错误位、就是不动。最终读 QEMU 源码
   （hw/audio/intel-hda.c）确认：其流描述符窗口为 **4 入 + 4 出固定
   布局**（`output = reg->stream >= 4`），输出流是 #4 号窗（基址
   0x100），此前一直写 #0 输入窗。改 `out_sd = 0x80 + 4*0x20` 后
   LPIB 立刻流动、WAV 出声。教训已入注释。
2. **音量曲线翻转**（50% 最响、100% 反而小、25% 无声）：读 QEMU
   hda-codec.c 确认其放大器只有 **74 级**（QEMU_HDA_AMP_STEPS 0x4A，
   混音量 = gain×255/74）；按 127 级驱动使 8 位音量回绕（95 级 → 327
   截断为 71）。改按编解码器报告的满量程缩放后曲线成真百分比（见上）。

## 如实边界

- 仅播放输出，无录音/输入流；无 WAV/MP3 文件播放（beep 为合成音，
  播放管线可复用）。
- 拓扑遍历只在 QEMU ich9 编解码器（0x1AF40012）上验证；多 DAC/多 Pin、
  jack 检测未做。
- 输出流窗口按 QEMU 的 4+4 布局选 #4；真实硬件应按 GCAP 的输入流
  计数推导 — 已列为待办，未假装通用。
- 设置页音量步进为 25 一档（shell `vol N` 可任意值）；采样率固定
  48kHz（宿主抓包重采样至 44.1kHz，不影响来宾侧）。

## 产物

- 源码：fix/longos419/src/hda.c、hda.h；集成 kernel.c / shell.c /
  desktop.c（声音页＋cfg vol=）；build.py 已加 hda.c。
- 验收：tools/qemu_o28_test.py（24 项）；受影响老测试已改侧栏索引
  （o21 关于、o23/o24 安全、o26 一轮＋二轮全部 ≥3 页）。
- 镜像：results/LongOS-6.8-install.img 已刷新（EFI 701,440B）；
  全量 diff results/longos419-full.diff（28,716 行，300 文件条目）。
- 回归日志：results/o28-regression.log（含裁定附记）。
