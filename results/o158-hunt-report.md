# o158-hunt 报告：调度器帧重放损坏疑似复发 hunt 与修复

- 日期：2026-11-07
- 构建：`c828ebcf…`（修复后）
- 证据：`results/tls-halt-serial.log`（故障）、`results/o158-hunt-verify-serial.log`（修复后验证）

## 故障

TLS 复核探针 probe2（HTTP example.com 轮）中系统停机：

```
[SMP-DIAG] park-offstack me=1 tidx=0x42 rip=0x3440D835 fa=0x3FE66300 sb=0x45E1000
[SFRAME] home-corrupt tid=0 faddr=0x3FE66300 rip=0x3440D835 live_rip=0x3440D835 live_rsp=0x3FE663B0 saved_rsp=0x3FE663B0 state=1
[SFRAME] halting
```

## 定案

- **RIP 解析（Python 精算，cur.map 对拍）**：本构建 anchor 0x34534080、
  jsdom VA 0x140231120 → load_base 0x34302F60；rip 0x3440D835 →
  VA **0x14010A8D5 ＝ kernel_main+0xae5 分毫不差**——与 o152 run25 的
  park-offstack 签名（kernel_main+0xae5、fa=0x3FE66300 UEFI 栈）完全一致。
  即：某 AP 在执行 BSP 的 idle 代码 kernel_main，帧停在共享 UEFI 栈上，
  停放期间有字被改写，home-corrupt 在重放前当场抓住并停机（ fail-safe 正确）。
- **机制**：o152 同族。AP 某 tick 把 `cpu_index()` 读成 0（BSP），
  home 取 th[0]、切到 kernel_main；在下一 tick 读数恢复后，
  kernel_main 帧被存进自己的 idle_ctx——即 park-offstack 签名。
- **o152 修复的漏洞**：o152 把 cpu_index 改走 RDTSCP/TSC_AUX，但
  `sched_cpu_set_tscaux()` 仍以 BSP 写出的全局 `cpu_tscaux_ok` 为门——
  AP 若读到该标志为 0（跨 CPU 可见性/时序），即跳过 WRMSR，
  TSC_AUX 恒 0；`cpu_index()` 的 rdtscp 路径见 aux=0 即静默 return 0，
  不打任何诊断（cpu_index-miss 只覆盖 LAPIC 回退分支）。即 o152 的
  「静默扮 BSP」以另一形态复活。

## 修复（src/sched.c，两处）

1. `sched_cpu_set_tscaux()` 不再依赖全局标志，改走每 CPU 自身的
   CPUID（`rdtscp_supported()`）：每 CPU 各自判定支持并写 TSC_AUX，
   无跨 CPU 依赖、无可见性竞态。
2. `cpu_index()` 的 rdtscp 路径：aux==0 时不再直接 return 0——
   以 LAPIC（ground truth）核对是否为真 BSP（`apic_id() ==
   cpu_lapic[bsp_idx]`）；不符则打 `[SMP-DIAG] tscaux-zero-mismatch`
  （限前 8 次）并落到 LAPIC 查表返回真序号。aux!=0 仍走快路径，
   无额外开销。

## 验证

- TLS 本地 HTTPS 复测（probe4，修复构建）：握手 ok、65 字节全载，零 fault。
- o152 同款 hanghunt 复现环（`[vK,dom,vI]×6`＝18 载）：
  **loads_ok=18/18、sframe_halt=False、faulted=False、RESULT 4/4 PASS**，
  串口零 SFRAME、零 fault、零 tscaux-zero-mismatch。
  证据 `results/o158-hunt-verify-serial.log`（649,225 B）。
- 差距清单：o158 条目销账（修复已验证）；P8 demo 第一拍 fault 是否
  同族仍保留待复核（未变）。

## 下一步

o159 virgl 3D 探路（已开工，探针已备好）→ 视频解码评估 → 20 站表 → P10 收官。
