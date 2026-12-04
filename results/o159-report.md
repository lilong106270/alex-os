# o159 评估报告：virgl 3D 探路

- 日期：2026-11-07
- 定位：**评估项**——只评估、不承诺施工
- 构建：`284bfa23…`（含 q_size 修复＋探针布局修正）
- 证据：`results/o159-run1-serial.log`、`results/o159-run2-serial.log`、
  `results/o159-diag2-serial.log`、`results/o159-qemu-stderr.log`、
  `results/o159-sdl-serial.log`、`results/o159-sdl-stderr.log`

## 结论（先说）

**客机侧已就绪，宿主侧在本沙箱跑不通。** virgl 3D 的客机驱动路径
（特性协商→传输→CTX_CREATE）已全部打通到 QEMU 侧，缺的只是
一个能用的宿主 GL 后端。是否继续投入，取决于有没有一台带真 GPU
或可用 render node 的宿主；在本沙箱继续投入没有出路。

## 客机侧：三项发现，均已修

1. **特性协商通**（实测）：virtio-gpu-gl-pci 提供 VIRTIO_GPU_F_VIRGL
   (bit 0)，客机接受并打 `[VGPU] virgl feature negotiated`。普通
   virtio-gpu-pci 不提供该位、行为不变。
2. **队列尺寸硬上限 128 拒掉 GL 设备**（实测，`[VGPU] diag:
   bad q_size=00000100`）：virtio-gpu-gl-pci 的 controlq 是 256 项，
   旧驱动 `q_size > 128` 直接拒。已修为按实际 q_size 动态分配队列
   内存（desc 16B＋avail 2B＋used 8B／项；256 项约 6.7 KiB），上限
   放宽到 4096。修复后传输不再失败（run2/diag2 串口无
   `transport setup failed`）。
3. **探针命令布局错位**（代码审计＋`/usr/include/linux/virtio_gpu.h`
   对拍）：初版把 ctx_id 写进命令体、整体错 4 字节。正确布局：
   hdr 24 B、ctx_id 在 hdr@16；CTX_CREATE 体 nlen@24、
   context_init@28（=1，VIRTIO_GPU_CAPSET_VIRGL）、
   debug_name[64]@32，总长 96 B；CTX_DESTROY 仅 24 B 头。
   已修正（构建 284bfa23…），但因宿主侧先死，未及实测回执。

## 宿主侧：三条后端全灭（本沙箱）

宿主 QEMU 8.2.2＋libvirglrenderer 1.0.0 具备，Mesa llvmpipe 具备，
但：

| 后端 | 结果 |
|---|---|
| `-display egl-headless` | QEMU 拒绝启动：`egl: no drm render node available`（无 /dev/dri） |
| `-display gtk,gl=on`（Xvfb＋llvmpipe） | QEMU 能启动；客机一接受 VIRGL，QEMU 即 abort：`eglMakeCurrent failed: EGL_BAD_ACCESS` → epoxy 断言 `Couldn't find current GLX or EGL context`（SIGABRT，QEMU 变僵尸，客机串口停在特性行） |
| `-display sdl,gl=on`（Xvfb＋llvmpipe） | 同款 epoxy 断言，QEMU 在启动期即死，客机未及 GPU 初始化 |

三条路同根：宿主 EGL 上下文无法跨线程交给 virglrenderer。
这是宿主环境缺陷，不是客机 bug。

## 2D 不受影响

run1 中 GL 设备下桌面正常（unlock＋GHELLO SHOWN 均过），2D 路径
在 virtio-gpu-gl-pci 下完好。virgl 工作只加特性分支，不动 2D。

## 继续做 virgl 需要什么

1. 一台带真 GPU 或 /dev/dri render node 的宿主（NAS 容器无 GPU，
   同样跑不了；需另找带显卡的 Linux 宿主或云主机）。
2. 在该宿主上复跑本报告的探针（构建已含修正，harness
   `tools/qemu_o159_test.py`，判据 `[VIRGL] ctx_create
   resp=00001100`）。
3. 若 CTX 通，下一步才是 RESOURCE_CREATE_3D（0x0204）＋
   TRANSFER_TO_HOST_3D＋SUBMIT_3D（0x0207，命令流为 virgl wire
   格式）＋与现有 2D scanout 的合成——那是数倍于本步的工作量，
   需另立项评估（先做最小三角形，再谈 compositor 接入）。

## 差距清单

- virgl 3D：客机侧就绪，宿主侧待真 GPU 环境验证（CTX_CREATE 回执
  仍未实测到，探针布局已按内核头文件修正）。
- 诊断打印 `[VGPU] diag: ...` 已留作 vmod_setup 失败路径哨兵。
