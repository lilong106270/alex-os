# P10 评估稿 — GPU 与浏览器级应用（2026-11-06）

P10 是四座山里的第四座。本稿先评估、后施工：盘点现状、按可行性排施工队列。结论先行：**不做 Chromium/Firefox 移植、不做 ROCm**；P10 的主线是 virtio-gpu 2D 加速打底、原生浏览器能力补齐、virgl 3D 可行性探路。

## 现状盘点（以当前树为准）

### 显示栈

- **virtio-gpu 2D scanout**（src/virtio_gpu.c，244 行，o36/o41 时代）：现代 virtio 传输，单资源、B8G8R8A8_UNORM，每次 `virtio_gpu_flush()` 全帧 TRANSFER_TO_HOST_2D + RESOURCE_FLUSH。无 3D/virgl、无多 scanout、无光标平面、无 modesetting/KMS、无 vsync 节拍。桌面合成器是软件绘制（console 帧缓冲），virtio-gpu 只负责把帧推出去。GOP-only 启动仍是像素断言的可靠底线（o41：virtio-gpu 表面曾卡死一整场）。
- **宿主侧已具备 virgl 条件**：本机有 `libvirglrenderer.so.1`（1.8.8）。QEMU 侧需 `virtio-gpu-gl-pci` / `gl=on`，尚未在任何验收里启用过。

### 浏览器

- **自研 browser.c**（1,792 行，o41–o43）：QuickJS（jsdom_eval、定时器泵挂 desktop beat）、HTTP/HTTPS 拉取（TLS 无 PFS、无 1.3）、重定向、512 KiB 页面上限、UTF-8/GBK/Big5、实体全解、CSS 子集（层叠 tag/.class/#id + inline：颜色/背景/粗体/字号缩放/对齐/display:none/边距）、PNG/GIF/JPEG 内联解码。`<form>` 仅当块级标签识别——**无表单提交、无 cookie、无 localStorage、无 XHR/fetch API**（jsdom 的 DOM 覆盖以 o43 定版为准，未核对勿扩写）。
- **缺口**：现代网页的登录/交互基本走不通；视频只有图片解码，没有 H.264 解码管线（云手机那套是网页层，与内核无关）。

### 借鉴清单对照

《Ubuntu 26.10 对 LongOS 借鉴清单》第 12 条（显卡驱动页）、第 13 条（按需编解码）、第 19/21 条（内核新硬件使能、ROCm）均已判"后做"，不在 P10 施工范围；第 93 条 PDF/文档查看器同样无子系统，不在 P10 内。

## 施工队列（按可行性排序）

### 1. virtio-gpu 2D 加速（先做，低风险、可度量）

- **损伤区刷新**：flush 只传脏矩形，不再全帧。验收指标：同屏操作下 TRANSFER 字节数下降、帧率不降。
- **光标平面**：硬件光标（virtio-gpu cursor 资源），终结"重绘盖光标"类问题（o115 under[] 污染同族）。
- **多 scanout**：为双屏/多窗口布局留接口，先探协议、后接线。
- 预计 2–3 步，每步可独立验收。

### 2. 原生浏览器能力补齐（与 1 并行，价值最高）

- 先做**能力审计**：取常用站点前 20（以用户实际访问为准，不臆测），逐项记录"能读/能登/能交互"三档，输出缺口表。
- 按缺口表补：表单提交 → cookie 持久化 → JS DOM 事件/导航 → 再看视频。
- 不设"对标 Chrome"目标；目标是"可读、可登、可简单交互"。

### 3. virgl 3D 可行性探路（评估项，不承诺）

- 前置：宿主 QEMU 开 `virtio-gpu-gl-pci` 的可用性验证；客机侧 virgl 协议最小实现（context 创建、资源传输、fence）。
- 只有探路通过才立施工项；若协议成本超过收益，降级为"软件 GL 子集"评估。

### 4. 视频解码（评估项）

- QEMU 本环境无 virtio-video 暴露；先评估软件 H.264 解码落内核/用户态的成本，或走 NAS 转码的老路。低优先级。

## 明确不做

- Chromium / Firefox / WebKit 移植：需要完整 POSIX 长尾（o120 余项）＋多进程沙箱（PID ns 尚在差距清单）＋GB 级工具链与内存，本机 8GB 环境与当前内核成熟度均不支持。
- ROCm / CUDA / GPU 计算：无 GPU 子系统，属借鉴清单"后做"项。
- 假面板：无后端者一律 EINVAL/no-op 并写进报告（P9 纪律延续）。

## 下一步

按队列开工：第 1 项损伤区刷新为 P10 首步（o148 起编号）；浏览器能力审计与 virgl 探路并行准备。
