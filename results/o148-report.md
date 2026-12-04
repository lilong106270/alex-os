# o148 — virtio-gpu 损伤区刷新（2026-11-06，P10 首步）

## 做了什么

- **console.c 加损伤跟踪**：静态损伤包围盒（min/max），每个帧缓冲写入原语标记自己触及的矩形——console_clear（全屏）、console_fill_rect、console_put_pixel、console_text（按串宽×16 高估算，宁大勿小）。`console_take_dirty()` 取出并清空。console_init 重指向时标全屏，首次刷新恒为整帧。
- **virtio_gpu.c 改矩形刷新**：`virtio_gpu_flush()` 取损伤盒；为空则整拍跳过（skip 计数）；否则 TRANSFER_TO_HOST_2D + RESOURCE_FLUSH 只传该矩形，串口打印 `[VGPU] dmg x y w h bytes= skip=` 供验收读数。
- **字段布局实证**：2D 命令的 rect 在 24 字节头之后**居首**（TRANSFER：rect@24、offset(u64)@40、resource_id@48；FLUSH：rect@24、resource_id@40）——由 o36/o41 以来的工作代码反推确认（SET_SCANOUT、RESOURCE_FLUSH 的原始写序全部吻合）。注释已写入 flush_rect 上方，防后人按"resource 居首"的记忆改错（同族前科 o36 的 0x02xx）。

## 验收（tools/qemu_o148_test.py）

首跑 2/4：机制本身对，但测试把分辨率写死成 1024×768——virtio-gpu 实际给的是 **1280×800**，且判据把"省带宽"也算进了本步。修正测试（分辨率从客机 scanout 行读、判据只测机制）后复跑 **4/4 PASS**：

- boot READY ✓
- 空闲 15 秒：30 条 dmg 行全部为子帧矩形，最大 702,240 / 1,024,000 像素（69%）
- 打字后：28 条，最大 1,002,288（98%），均 ≤ 整帧且有子帧矩形
- GHELLO SHOWN ✓（桌面正确性不回归）

## 诚实边界

- **省带宽还没兑现**：空闲时损伤盒仍达整帧的 69–98%——合成器每拍把终端窗口的大片区域重绘（与顶栏时钟条并集成一个包围盒）。损伤机制已就位且正确，真正的节省在 o149：找出并消除每拍的大面积重绘源（终端窗口内容区为头号嫌疑）。
- 损伤盒更新无锁（单字 u64 存储在 x86-64 上原子）：并发扩展理论上可能丢一侧更新、take-清零可能清掉刷新中途落下的标记——两者都会在下一拍的整屏重绘中自愈，注释已写明；o149 做合成器损伤感知时一并收紧。
- console_text 的损伤宽度按字节估算（多字节字符逐字节计 16px），宁大勿小，不影响正确性。

## 附带修复（同批构建）

应用户看 demo-p9 的反馈，O36 时代的 USB 屏幕诊断盖板（src/usb36_diag.c，把 "[USB …] OK" 直接写进帧缓冲、绕过 WM 永不擦除）在发布构建里已关：`D36_OVERLAY 0`，五个绘制函数全部 no-op，符号保留、调用方不动，USB 调试时改 1 即复活。本步验收用的构建已含此改动（o148 测试全程无盖板干扰）。
