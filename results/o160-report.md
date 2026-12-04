# o160 评估报告：视频解码

- 日期：2026-11-07
- 定位：**评估项**（P10 评估稿第 4 项，低优先级）
- 构建：`91f13545…`（含 [IMG] decode 计时）
- 证据：`results/o160-serial.log`、测试站 `~/workspace/.scratch-o61/o150-site/mjpeg.html`

## 结论（先说）

**不要写 H.264 解码器。走 NAS 转码 MJPEG 路线，客机只做播放器。**
客机已有软件 JPEG 解码器（img.c，PNG/GIF/JPEG baseline），MJPEG
播放复用它即可；H.264 软解是数量级更大的工作量，在 TCG 下也
根本跑不动。真正的瓶颈是 TCG 的算力，不是解码器本身——实机
（KVM）下同一份代码会快 50–80 倍，MJPEG 才成立。

## 实测：JPEG 解码速度（决定性数字）

浏览器加载 /mjpeg.html（5 帧 640x480 JPEG，约 17 KiB／帧），
`[IMG] decode ms=` 计时（仅 img_decode 本身，10 ms 刻度）：

| 帧 | 解码时间 |
|---|---|
| mjpeg-test-01.jpg | 1250 ms |
| mjpeg-test-10.jpg | 1240 ms |
| mjpeg-test-20.jpg | 1280 ms |

均值 **约 1257 ms／帧 → 0.8 fps**。5 帧中 3 帧在 8 秒窗口内完成
解码（05/15 帧已取回、解码未及完成——串口无其 [IMG] 行）。
640x480＝307,200 像素，Huffman＋IDCT＋色彩转换全是纯 C 标量
运算；TCG 下约 83 倍于原生速度（原生同类解码约 15 ms）。

## 三条路线评估

### A. 手写／移植 H.264 解码器——不推荐
- 工作量：h264bsd 约 15k 行 C、FFmpeg h264 解码器约 20k 行＋
  依赖、libopenh264 100k＋行；另有帧间预测、CABAC、去块滤波，
  复杂度远超现有 JPEG 解码器（686 行）。
- 速度：H.264 每帧算量数倍于 JPEG；JPEG 在 TCG 下已 1.25 秒／帧，
  H.264 软解在 TCG 下是数秒／帧，完全不可用。实机下虽可跑，
  但移植＋验证成本与 P10 剩余价值不匹配。
- 结论：不做。

### B. lx 下跑 ffmpeg——备选，未验证
- 思路：lx 已能跑 Linux 程序，静态 ffmpeg（约 70 MB）理论上可
  在客机内解码，帧再送显示。
- 未验证项：静态 ffmpeg 的 lx 系统调用覆盖（线程、mmap、futex
  等）、70 MB 二进制进测试盘／装机盘的体积、解码帧到帧缓冲的
  通路。每一项都要单独探路。
- 结论：比 A 便宜，但仍是中型探路，不作首选。

### C. NAS 转码 MJPEG＋客机播放器——推荐
- 思路：NAS 上 ffmpeg（Docker 即可跑，需在 NAS 侧装）把视频
  转码成 MJPEG 流；客机用现有 jpeg_decode 逐帧解码显示。
  客机新增工作只有：流式取帧＋帧定时＋显示，解码器零新增。
- 速度：实机（KVM／NAS）下同一份 JPEG 解码约 15–25 ms／帧，
  640x480 MJPEG 约 15–25 fps 可期——**但这是外推，未实测**，
  需在 NAS 实机上量一次才算数。
- 结论：唯一工作量有界、复用已有解码器的路线。下一步是 NAS
  实机测速＋播放器原型，不属 P10 收官必需项。

## 其他
- QEMU 8.2.2 **无 virtio-video 设备**（`-device help` 查无），
  硬件／virtio 视频解码路径在本环境不存在。
- 测试站 server.py 加了静态文件回退（o160），mjpeg.html 与
  .jpg 改走文件直出；[IMG] decode ms 计时已常驻 browser.c。
- 差距清单：视频解码＝MJPEG 播放器（NAS 转码路线），待 NAS
  实机测速后立项；H.264 软解明确不做。
