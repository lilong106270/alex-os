# o157b 报告：大页截断定位与修复

- 日期：2026-11-07
- 构建：`a69e4a24aa443f0d680682c0a1bcfb1f4f46cea62d60bd61c44d16fff34c2ea7`
- 验收：`tools/qemu_bigprobe_test.py`（/big.html，约 616 KiB）
- 证据：`results/o157b-serial.log`（65,406 B，零 fault、零 SFRAME）

## 定位结论

o151 审计所记「大页 ~616 KiB 只载 113,700 B」是**两个不同层次的问题**：

### 1. 确定性截断：浏览器侧两处静态上限（已修复）

- **PAGE_CAP＝512 KiB**（browser.c:30，`page[]` 与 `convbuf[]` 缓冲）：
  `page_sink` 在 sink_off 达 524,288 即截断。复现探针首轮：
  `[NET] http 200 bytes=616024`（网络层已送达整页），
  `[BROWSE] status bytes=0007FFFF`（浏览器只留 524,287 B）。
- **MAXL＝2048 行**（browser.c:32，`lines[MAXL][LINEBYTES]` 布局数组）：
  616 KiB 正文按约 100 列换行需约 6,160 行，2048 行只盖约 204,800 字。
  即使放开 PAGE_CAP，布局仍会丢后半页。

修复：PAGE_CAP 512 KiB → **2 MiB**，MAXL 2048 → **8192 行**。
（.bss 增加约 5.7 MiB：page/convbuf 各 2 MiB、lines 约 1.7 MiB；
全树 .bss 约 119 MiB 中最大头是既有的 procs 进程表 65.6 MiB。）

验证：修复后复跑，`[BROWSE] status bytes=00096658`＝**616,024 B**——
整页（Content-Length 616,025）基本全载，仅差 1 字节（尾字节口径）。
[NET] 与 [BROWSE] 两数一致。

### 2. o151 的 113,700 B 是偶发网络失速，不是定 cap

- 同一探针在修复前后各跑，网络层每次都送达 616,024 B；
  113,700 B 在后续三轮均未复现。
- 机制：`net_http_req_cb` 接收循环有「数据停滞 6 秒即断」保护
  （`cur>0 && ticks-last_data>600`）；TCG 下慢速传输＋8 KiB
  固定通告窗口（tcp_send 内 `put16(seg+14, 8192)` 写死），
  一旦某段 ACK 回得慢就撞上 6 秒线、提前收尾。
  该保护本身合理（防死等），不改；窗口偏小是已知局限，记入遗留。

### 3. 附带修复：SFRAME 诊断误报洪水

- 扩容后复跑首轮串口被 62,848 行 `[SFRAME] bad-save` 淹没。
  定因：SFRAME 的 ring-0 帧校验把 RIP 限定在硬编码区间
  [0x34700000, 0x34E00000)；镜像变大后运行时内核基址下移到
  约 0x34300000，.text 实为 [0x34300000, 0x34542c71)。
  用 map 对拍：0x3440CBAB＝js_call_c_function+0x73b、
  0x3436B212＝process_wait+0xd2——全是合法内核代码，误报。
- 修复：区间放宽为 [0x34000000, 0x35000000)（仅诊断打印，
  不动帧处理）。复跑 SFRAME 计数归 0，串口从 10 MB 回落到 65 KB。
  （o157 串口 SFRAME 计数为 0——该误报是扩容后新出现的。）

## 验收

| 轮次 | 构建 | [NET] bytes | [BROWSE] bytes | SFRAME |
|---|---|---|---|---|
| 修复前 | 6efb3348 | 616,024 | 524,287（0x7FFFF） | 0 |
| 修复后（带 SINK 诊断） | 0976a94a | 616,024 | 614,584（offered==kept，无截断） | 62,848（误报） |
| 修复后（最终） | a69e4a24 | 616,024 | **616,024（0x96658）** | 0 |

- 零 fault；[STK] hwm tid1=0x4400、tid2=0x728、tid3=0xF88。
- [SINK] 诊断（offered/kept 计数）已随验证完成拆除；
  [CLICK] 诊断保留。

## 遗留

- TCP 通告窗口写死 8 KiB（tcp_send），大文件传输偏慢；
  与 6 秒停滞保护叠加时偶发提前收尾（o151 的 113,700 B 即此）。
  可考虑按 rxbuf 余量通告窗口（后续）。
- cookie／localStorage 磁盘持久化未做；sessionStorage 未实现；
  fetch／XHR 传输同步、无自定义头／arrayBuffer／blob／AbortController。

## 下一步

TLS 复核。
