# O36-7 打印机驱动报告（2026-10-24）

## 做了什么

打印子系统 `src/print.c` / `src/print.h`，shell 入口 `print <text>` /
`printtest` / `printipp <ip>[:port] [path]` / `print9100 <ip>` /
`printusb`。一页 A4、300dpi、1bit 单色；正文用 font8x16 字形 ×4
缩放（32×64 像素/字，约 7.7pt），行 68 字、页 50 行。

- **条带光栅化**：一次只算 64 行（一条文本带）进 310 字节/行 × 64
  行静态缓冲，整页 1.1MB 位图永不进内存；多页按 50 行分页。
- **PCL 5 文本**（LPT 与 9100 共用）：ESC E、10cpi 选择、行尾
  CRLF、末页 FF。并口走 SPP（0x378 数据 / 0x379 状态 /
  0x37A 控制，STROBE 脉冲，BUSY 轮询有界超时）。
- **PWG Raster**（IPP 主力，PWG 5102.4）：`RaS2` + 1796 字节大端
  页头 + PackBits 行。页头字段按 pwgraster（PWG 5102.4 实现）
  源码对过全部偏移：PwgRaster / White / Stationery / auto、
  HWResolution 300×300、PageSize 21000×29700（1/100mm A4）、
  Width 2480 / Height 3508、BitsPerColor 1 / BitsPerPixel 1 /
  BytesPerLine 310、ColorOrder Chunky / ColorSpace Black /
  NumColors 1、ImageBox 全页、PrintQuality Normal、
  PageSizeName `iso_a4_210x297mm`，其余保留字段归零。
- **IPP**：HTTP POST + IPP/1.1 Print-Job（0x0002）封包，
  Content-Type `image/pwg-raster`，两遍流（先计长度再发送，
  因 IPP 需 Content-Length）；回包状态 0x0000 判成功。
- **9100**：裸 TCP 直发 PCL。
- **USB 打印机类**（`src/usb_printer.c`）：沿 usb_msc.c 的路子扫
  配置描述符找 class 7 / subclass 1 / protocol 1 或 2 接口，
  bulk OUT（有则 bulk IN）经 xhci bulk 路径发送；枚举时与
  usb_msc_attach 并列挂接。

## 验收（QEMU，全部一次通过后又各复跑确认）

| 套件 | 内容 | 结果 |
|---|---|---|
| o36g | `-parallel file:` 抓并口输出，与 PCL 参考逐字节比对 | 4/4 |
| o36i | Python TCP 夹具抓 9100 字节流，与 PCL 参考逐字节比对 | 3/3 |
| o36h | Python IPP 夹具：验 HTTP/IPP 封包、PWG 页头全部字段、PackBits 解包后 3508 行位图与宿主侧 font.h 参考光栅逐字节相等 | 8/8 |

三套件已并入 `regress_o36.sh`（o36g/o36h/o36i，排在 o43 之后）。

## 调试期修掉的真 bug（各一个）

1. **PWG PackBits 字面块上限**：初版按 255 字节分块、计数字节
   257-n；但 PWG 里 count < 128 是重复、count ≥ 128 才是字面，
   所以字面块上限是 129 字节（计数字节 128..255）。初版流被
   任何合规解码器读成重复段、位图全错。已改为 ≤129 字节分块，
   o36h 位图比对随即全等。
2. **IPP 回包解析阈值**：初版要求 got ≥ 12 才解析状态，但 IPP
   回包头只有 8 字节（version 2 + status 2 + id 4），夹具的
   9 字节回包被当成“无回包”走 best-effort 分支。已改为 ≥ 8。
3. **夹具侧两次计数错误**（非客机问题）：字形表解析把行尾注释
   里的 `/* 0x20 */` 也算成一字节（17 vs 16），以及把 95 行字形
   （0x20..0x7E 共 95 个，C 数组 [96] 的末行由编译器补零）
   误当成 96 行；均已修正，o36h 的位图比对因此是真比对。

另：shell.c 的 printipp 行曾因编辑器转义混入 `d=\"/ipp/print\"`
（反斜杠在字符串外）导致编译失败，已改为正常引号；同期
shell.c 里合法的 `\"`（asc 的字符常量）不受影响。

## 诚实边界

- **没有真打印机验证**：三套件验证的是线序正确性（PCL 逐字节、
  PWG 页头字段 + 整页位图逐字节），不是某台真机出纸。IPP
  的 PageSize 单位（1/100mm）取自 PWG 惯例，未经真机确认。
- **USB 类是框架**：QEMU 没有打印机设备模型，attach/send 从未
  在真机上跑过；`printusb` 在无设备时报 "no printer"。首台
  真机需确认端点建立与 bulk 发送。
- **纯 GDI 打印机不在范围**：只用厂商私有协议的低价 USB
  打印机无法驱动（立项时已说明）。
- 仅 ASCII 文本页；CJK 光栅、图形混排、双面/份数未做。
- 全量回归：`regress_o36.sh` 全套 61 项已跑完（2026-10-24 16:34，
  REGRESS_RC=0，ALL DONE）。唯一两个 rc=1 是 o10（15/16）与 o14（11/12），
  失败项均只有串口就绪标记（BOOT_READY / BOOT2）——单独复跑裁定：
  o14 复跑 12/12 全过；o10 复跑中 BOOT_READY 为真、仅 BOOT2 超时，
  而同轮 USH2/CONTENT/KERNEL_BACK 全真（第二次开机功能完整，标记行
  在串口日志中整体缺失）。两者均为已知的 SMP 串口无锁竞态假阴性，
  与打印机改动无关；根因修复（serial 层整行加锁）已备稿
  （~/workspace/longos-419/serial_lock_fix/），紧随本轮合入。
  打印机三项 o36g/o36h/o36i 在全量内 rc=0。
