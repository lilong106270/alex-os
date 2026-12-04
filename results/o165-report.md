# o165 报告：SFRAME bad-save 窗口 anchor 化

- 日期：2026-11-08
- 结论：**收官**。bad-save 合法窗口不再写死，改为从已加载镜像自身运行时推导；本地回归 12/12 PASS、五项异常计数全 0；变基址自证（选项②偏移法）成立。
- 终版构建 sha256：`7341c5a6…`（build/BOOTX64.EFI；回归跑的正是这一版）。

## 改动（仅 src/sched.c）

- 新增 `sframe_win_derive()`：基址取链接器符号 `__ImageBase` 的运行时值（UEFI 加载器对它的基址重定位使任何环境下读到的都是实际加载地址）；窗口＝镜像内全部 **可执行节区**（IMAGE_SCN_MEM_EXECUTE）的跨度，由运行时解析自身 PE 头得到（本构建即 .text：RVA 0x1000、VS 0x24F461 页对齐）。无任何写死地址。
- 惰性求值＋缓存：首次 ring-0 帧保存时在 sched_lock 内求值一次。缓存状态字放 .data 并以 magic cookie 守卫（`SF_WIN_UNSET/SF_WIN_READY`，o152 cpu_tscaux_ok 同款——本启动链不保证 .bss 清零）；lo/hi 先存、cookie 后翻转，读者只在 READY 时读。
- PE 头解析失败（自家加载器下不应发生）时降级为「只查明显非法」：RIP < 64 KiB 或 ≥ 4 GiB，并一次性打印 `FALLBACK` 标记——不回退到任何写死区间。
- 求值时一次性打印 `[SWIN] window lo=… hi=… base=…`（前缀特意避开 SFRAME 字样，免得误触各 harness 的洁净判据），NAS/实机回收时可直接核对窗口是否跟随当地基址。
- bad-save 打印本体、home_sum、bad-faddr、park-offstack 等其余诊断语义逐字未动。

## 变基址自证（选项②：本地 OVMF 的加载基址改不动，走诊断偏移法）

- 诊断构建：derive 存入窗口时人为 +0x2000000（32 MiB），其余与终版同源。单引导取证（results/o165-diag-serial.log）：
  - `[SWIN]` 打印 lo=0x342DA000、hi=0x3452A000、base=0x342D9000——lo/hi 与本构建 PE 的 .text 跨度逐项吻合（打印的是未偏移的解析值；偏移只作用于存入 sf_win_lo/hi 的校验值）。
  - bad-save 随即对合法帧开火：**1828 条**，样本 RIP=0x343EF76B（tid 0）——该 RIP 既在真实 .text 内、也在旧写死窗口 [0x34000000,0x35000000) 内；它被报，唯一解释是校验消费的正是被偏移的推导窗口。旧窗口或未偏移窗口都不会报。
- 诊断偏移已彻底撤销（终版 sched.c 中 `O165-DIAG` 计数 0）。

## 回归（终版构建，tools/qemu_o164_test.py，单引导四轮：桌面＋浏览器 TLS 1.3/1.2）

- **RESULT: 12/12 PASS**，四轮 clean 判据全过。
- 全量串口计数：bad-save 0、SFRAME 0、park-offstack 0、halting 0、[FAULT] 0。
- 基址双锚对拍：串口 `[SWIN] base=0x342D9000`；同场 `[L151] begin anchor=0x34516CD0` 减本轮现生成 map 的 jsdom_begin_page RVA（0x23DCD0）＝ **0x342D9000，分毫不差**——`__ImageBase` 锚机制经独立锚点＋map 精算证实。
- 证据：results/o165-round{1..4}-serial.log（终版场快照）、results/o165-diag-serial.log（自证场）。

## 全树同类写死假设排查

- `0x34000000/0x35000000` 在 src/ 内仅剩注释与 libm 浮点常数（qjsm/pow_data.c），无第二处基址窗口。
- src/ 内无 `0x140000000`（链接基址）引用；sched/process/kernel/interrupt 四个核心文件内无其它以写死大地址作范围比较的校验——bad-faddr/park-offstack/kcan 均为相对线程栈的相对量校验，与加载基址无关。process.c 的 USER_BASE/LX_ARENA_BASE 是用户态布局常量（用户程序链接 VA），非内核基址假设。
- NAS 口径预期：NAS 的 UEFI 把镜像装在 0x14xxxxxx，窗口将自动落到 [0x14xxxxxx+0x1000, +0x250000) 一带，bad-save 洪水应消失；下次 NAS 回归回收时以 `[SWIN]` 行与 bad-save 计数核验销账。
