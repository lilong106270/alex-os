# JS JIT — 第 5 步收官报告（2026-11-21）

浏览器主线队列：沙箱 B-1 ✅ → IPC 骨架 ✅ → 渲染器 LX 化 ✅ → 加固 ✅ → **JS JIT ✅** → GPU 加速 → 开发者平台 v1。

## 结论

阶段 1 推荐的候选 A（内核 QuickJS 改 -O2）已实现并验收通过。完整基线 JIT（候选 B）不做：成本 3–6k 行发射器＋长期正确性测试，且无真实页面瓶颈证据（20 站 19/20 正常加载；重型页先撞 96 KiB 栈上限——另一差距项）。

## 实现清单（仅一处改动）

- `tools/build.py` QFLAGS 加 `-O2`（行 124）。只影响 quickjs.c/cutils.c/libregexp.c/libunicode.c/libbf.c/qjs_shim.c/jsdom.c＋qjsm/*.c；全核 KFLAGS 不动；渲染器已 -O2，不动。
- 构建产物 EFI 从 6,303,744 B 缩至 5,850,624 B（-453 KiB）。签名槽随布局重推导：CABND 0x00590c90／FONT 0x00590d10（marker 搜索各恰 1 命中），cabnd.h 已更新，install 实测验证通过。

## 基准前后对比（固定 N＋host 计时，µs/iter，QEMU/TCG）

|  bench  |  -O0  |  -O2（2 轮均值） | 加速比 |
|---------|-------|----------------|--------|
| arith   | 8.88  | 4.15           | 2.14×  |
| float   | 13.08 | 4.77           | 2.74×  |
| call    | 3.52  | 1.51           | 2.33×  |
| prop    | 5.52  | 1.77           | 3.12×  |
| array   | 2.01  | 0.50           | 4.02×  |
| string  | 73.9  | 51.7           | 1.43×  |
| closure | 4.02  | 1.51           | 2.66×  |
| alloc   | 145.8 | 101.7          | 1.43×  |
| json    | 2385  | 1837           | 1.30×  |

- **字节码类 2.1–4.0×，分配/GC 类 1.3–1.4×，几何均 ~2.2×。**与宿主原生 -O0→-O2（2.2–4.1×，几何均 ~2.9×）同向、量级一致。校验和跨环境一致。
- 分配类收益低的原因：JS 的 malloc 经 qjs_shim.c 直通内核 kmalloc，而 kmalloc 仍 -O0（KFLAGS 无 -O）。memory.c 单独加 -O2 的实验已做、无干净信号（json 不动、alloc 仅 1.28× 且在轮间噪声内），已回退，记后续候选。

## 验收结果（最终 EFI b9154012…，5,850,624 B）

- **门禁六套 loopback 56/56**：o153 3/3、o157 4/4、o163 9/9、o164 12/12、o181 11/11（halt 签名 0）、o182 17/17。
- **install o177 17/17 PASS**：cabnd sig ok＋font sig ok、两 payload sha512 与宿主一致、Phase B 运行时从 seeded /FONT 加载 CJK 字体、两相位无 fault 行。
- **B-1 回归 4/4 boots-ok**：t0 正常；t1/t3u/t4 崩溃页触发＋救援导航/心跳均 True，halt 0。看门狗崩溃分类与崩溃页机制完好。
- **LX 对照无系统性退化**：渲染器字节未动（323adaf1…）；新旧 EFI 的 LX 轮摆动双向、属轮间噪声（±~1.5×）。
- **halt 全 0**：全部基准轮、B-1、门禁、install 均无 halt；#16 全程 0 复现。

## 测量方法论（本步的两个修正，留给后续）

- 客机 `Date.now()`（RTC gettimeofday）会跳变（前后向均有，单轮内两次 FLAG-CLOCK 实证），guest-ms 口径不可信。已改 host 计时：页内每项打印 `JITBENCH-BEGIN`，驱动以 50ms 轮询串口文件记 host monotonic 到达时间；N 固定（删自适应翻倍）。旧 guest-ms 基线表与旧 LX 均值表作废，以本报告终表为准。
- LX 渲染器内 `Date.now()` 约 1 秒粒度（guest ms 全为 0/1000），LX 侧 guest 计时一律不可用。

## 新记差距（不阻塞，记入 GOAL.md 差距清单）

1. kmalloc 仍 -O0：JS 分配类只快 1.3–1.4×；memory.c -O2 实验无干净信号，待 host 计时 harness 干净重测或随全核 -O2 评估。
2. LX 字节码慢于 loopback -O2（array 5.8×、call/prop ~2×），机制未定案，双 EFI 均有、属既有特性；LX 分配类反快 4–8×（musl malloc vs 内核 kmalloc）。
3. 旧 LX 均值表因 1 秒时钟量化作废；今后 LX 基准一律用 host 计时。

## 现行产物

- 内核 EFI `b91540123296c008393ba6ff3e467991ed97de1d7f1c293c0692371d6774f508`、5,850,624 B；渲染器 /tmp/sbxrend `323adaf1…`（1,984,808 B，musl -static，未动）。
- 检查点：`~/workspace/.scratch-o61/js-jit/checkpoint.md`；基准页/驱动：`~/workspace/.scratch-o61/js-jit/site/jit-bench.html`、`jit-bench-run.py`；门禁状态：`~/workspace/.scratch-o61/js-jit/gate-chain-o2/`。

## 下一步

按既定队列开 GPU 加速。界面现代化随 P11 收官包（GPU 之后、实机批相邻），不插队。
