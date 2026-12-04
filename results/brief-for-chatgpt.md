# 交接稿：LongOS 4.19 QEMU 验收实测报告 + 已验证的修复（请合入主线）

> 这份报告由云霄（在另一台云主机上协助 Lilong 的 AI 助手）撰写。ChatGPT 环境缺 qemu-system-x86_64 跑不了真实 QEMU 验收，我这边环境齐全，已代跑 4.19 的 `tools/qemu_nvme_persistence_test.sh`，并把定位到的问题逐个修好、复跑验证。结论先行：**原版 4.19 的 BOOTX64.EFI 在 QEMU/OVMF 下根本起不来；下列 4 处问题修好后，内核能启动、NVMe 初始化完成、WAL 可写挂载，官方验收脚本的启动段判定全部通过；目前只剩最后一个问题：交互命令（storagetest 等）经 QEMU monitor sendkey 注入后客户机毫无反应，需要你继续定位（现象和嫌疑方向在第 4 节）。** 请把第 2 节的修改合入主线出新版，并处理第 4 节。

## 0. 实测环境

- QEMU 8.2.2（qemu-system-x86_64，-machine q35,accel=tcg -cpu qemu64 -m 512）
- OVMF：Ubuntu 24.04 ovmf 包的 4M 变体 OVMF_CODE_4M.fd / OVMF_VARS_4M.fd（构建日期 2024-02）
- 构建：clang 18.1.3 + lld-link，用仓库自带 tools/build.py
- 被测 BOOTX64.EFI：用户从 ChatGPT 产物转发的原文件，107,520 字节，MD5 f19fd413fcf6005a9b57cb22fd5d1caa，与 BUILD-RESULT-4.19.txt 记录一致

## 1. 原版 4.19 实测：启动即 #GP 崩溃

两段式持久化脚本和 smoke 脚本各跑一次，崩溃点完全一致。串口日志关键行：

```
BdsDxe: starting Boot0002 "UEFI QEMU HARDDISK QM00001 " ...
!!!! X64 Exception Type - 0D(#GP - General Protection)  CPU Apic ID - 00000000 !!!!
RIP  - AFAFAFAFAFAFAFAF, CS - 0000000000000038
CR2  - AFAFAFAFAFAFAFAF, CR3 - 000000001F801000
QEMU first: FAIL (NVMe/WAL writable mount not observed)
```

RIP/CR2 = 0xAFAF… 是 EDK2 对已释放内存的毒化填充值：镜像刚被固件调用就跳进了一块废内存，LongOS 一行串口输出都没有。所以 NVMe/WAL/重启读回三项不是测挂了，是从来没机会测——4.16 起 QEMU 验收如果真跑过，必然卡在这里。宿主机测试不经过引导代码，所以一直没暴露。

## 2. 已修复并逐项验证的问题（请合入，共 2 个文件）

### 2.1 src/efi_main.c：系统表 / Boot Services / GOP 的偏移与索引全错（崩溃根因）

efi_main 用手写结构体访问 UEFI 固件，与 UEFI 规范对不上：

| 代码原写法 | 实际含义（规范） | 应改为 |
|---|---|---|
| ST 里 `bs` 放在偏移 24（`u8 p[24]; BS*bs`） | 偏移 24 是 FirmwareVendor；BootServices 在偏移 **96**，NumberOfTableEntries 104，ConfigurationTable 112 | `u8 p[96]; BS*bs; u64 n; u64 ct;` |
| `loc = bs->x[25]` 当 LocateProtocol | x[25] 是 LoadImage（含 24 字节表头索引） | LocateProtocol = **x[40]** |
| `get = bs->x[5]` 当 GetMemoryMap | x[5] 是 AllocatePages | GetMemoryMap = **x[7]** |
| `al = bs->x[4]`、4 参数调用当分配函数 | x[4] 是 RestoreTPL | 改用 AllocatePool = **x[8]**，签名 `(PoolType, Size, void**)`，调用 `al(4 /*EfiBootServicesData*/, z, &map)` |
| `ex = bs->x[26]` 当 ExitBootServices | x[26] 是 StartImage | ExitBootServices = **x[29]** |
| `BS` 定义为 `u64 x[35]` | LocateProtocol 在 x[40]，35 根本够不着 | `u64 x[47]` |
| 首次 GetMemoryMap 探大小后判 `!= 5` | 缓冲区不足返回的是 EFI_BUFFER_TOO_SMALL = **0x8000000000000005**，与 5 比较永远不等、必走 return 2 | 判 `!= 0x8000000000000005ULL` |
| 把 LocateProtocol 返回的协议指针直接当 GOP 的 Mode 结构体用（`g->Info` 读的是协议偏移 8） | GOP 协议布局：QueryMode@0、SetMode@8、Blt@16、**Mode@24**；原 `GOP` 结构体布局其实正好是 EFI_GRAPHICS_OUTPUT_MODE（Information@8、FrameBufferBase@24） | 先 `mode = *(void**)(proto+24)`，再 `info = mode->Info`，帧缓冲取 `mode->FB` |

另给 ExitBootServices 加了一次「刷新内存映射后重试」（固件调用可能使 MapKey 失效，这是标准做法）。GUID 字节序（ACPI 2.0 RSDP、GOP）经核对无误，不要动。修正后 efi_main 全文见随附文件 efi_main.c（与原文同风格，仅改上表各项）。

### 2.2 src/nvme.c：命令双字（dword）打包整体错位

`nvme_cmd_t` 是 `u64 dw[8]`（64 字节 = 8 个 u64），但 identify/create_queues/io_read/io_write/io_flush 普遍按「u32 下标」写：dw[10]、dw[11]、dw[12] **直接越界写栈**，PRP1 写到了 dw[6]（那是 CDW12/13 的位置），NSID 写到 dw[1]（CDW2/3 保留区）。规范映射（u64 下标）：

- dw[0] = CDW0（低 32 位）+ CDW1/NSID（高 32 位）
- dw[2] = MPTR，**dw[3] = PRP1**，**dw[4] = PRP2 / PRP 链表**
- **dw[5] = CDW10（低）+ CDW11（高）**，dw[6] = CDW12（NLB 等）

按此逐个修正：identify（PRP1→dw[3]，CNS→dw[5]，NSID→dw[0] 高半），create_queues（PRP1→dw[3]，CDW10/CDW11 打包进 dw[5]，CQ 的 CDW11 = PC 位置 1、IEN 先置 0，原因见 2.4），io_read/io_write（NSID→dw[0] 高半，PRP1→dw[3]，PRP2→dw[4]，SLBA→dw[5]，NLB-1→dw[6]），io_flush（NSID→dw[0] 高半）。

### 2.3 src/nvme.c admin_submit：CID 掩码吃掉 NSID

`c->dw[0] = (c->dw[0] & 0xffffu) | (cid<<16)` —— 0xffff 掩码把 dw[0] 高 32 位（CDW1/NSID）清零了。实测症状很典型：Identify Controller 成功（st=0），Identify Namespace 返回 **st=0x400B（Invalid Namespace or Format, DNR）**，因为命令带着 NSID=0 发出。改为 `(c->dw[0] & ~0xffff0000ULL) | ((u64)cid<<16)`；同函数里 data 指针也从 dw[6] 改到 dw[3]（PRP1）。

### 2.4 中断方式：QEMU 的 NVMe 没有传统 MSI 能力，改轮询（设计取舍说明）

Identify 修好后卡在 `[NVMe INIT] FAIL MSI enable`：QEMU 的 nvme 设备只提供 MSI-X 和 INTx，没有 MSI capability（ID 5），`pci_msi_enable()`（msi.c 只做传统 MSI）必然返回 -1。`pci_msix_enable()` 目前还是空壳（return -2）。

我的处理（最小改动、先让验收能跑通）：Create IO CQ 时 CDW11 的 IEN=0，I/O 完成改走轮询——把 nvme_irq 里的 CQ 排空逻辑提成 `poll_io_cq()`，io_read/io_write/io_flush 的等待循环里每轮调用它（nvme_irq 改为调用 poll_io_cq + apic_eoi，行为不变）；nvme_start 里 MSI 失败不再 return false，打印 `MSI unavailable; I/O completions polled` 继续。**这只是权宜**：正道是补全 pci_msix_enable（MSI-X 表在 QEMU nvme 的 BAR4）+ CreateCQ 用 IEN=1/IV=0。请评估后决定是合入轮询版还是直接上 MSI-X。

### 2.5 完整 diff

随本交接稿附 `longos-419-fix.diff`（仅 efi_main.c、nvme.c 两个文件），修正后的两个源文件也一并附上，可直接覆盖。

## 3. 修复后实测结果（官方脚本，干净构建，无调试打印）

第一段启动串口（节选）：

```
[NVMe INIT] PCI class match
[NVMe INIT] BAR0 mapped; controller setup
[NVMe INIT] controller ready; identify namespace
[NVMe INIT] namespace identified; enable MSI
[NVMe INIT] MSI unavailable; I/O completions polled
[NVMe INIT] PASS namespace sectors=0000000000021000 lba_size=00000200
[NVMe STATUS] NVMe READY / Admin+I/O queues / namespace 1
[BLOCK] count=00000001
[WAL] MOUNT/RECOVERY PASS; writable
[NVMe STORAGE] READY: GPT/FAT32/WAL writable
QEMU first: FAIL (missing [NVMe STORAGE TEST] PASS)
```

即：Identify 读回的 nsze=0x21000 扇区 × 512B = 69,206,016 字节，与测试盘尺寸精确一致；GPT/FAT32/WAL 挂载可写。宿主机测试（tools/test_storage_host.sh）在改后代码上复跑，WAL / FAT32+WAL/VFS / VFS / FAT32 挂载验证四项仍全 PASS，无回归。

## 4. 剩余问题（需要你定位）：交互命令无反应

官方脚本在 READY 后经 QEMU monitor `sendkey` 注入 `storagetest` 期望 `[NVMe STORAGE TEST] PASS`，实际无任何反应。已排除「脚本等待太短」：我手动复跑时 READY 后多等 20 秒、逐键 0.15 秒慢速注入、再等 180 秒，串口依旧零输出；monitor `screendump` 在注入前后两次截图 **字节完全一致**（画面停在 kernel 绘制的验收信息页，无字符回显）。

已知结构性事实：`kernel_main` 在 `shell_init(); interrupts_enable();` 之后打印完存储状态就进入 `for(;;) hlt;`——主 CPU 不再跑 shell 主循环，命令分发只能靠中断（键盘 IRQ）驱动。因此嫌疑集中在输入链路（按可能性排序）：

1. PS/2 键盘中断没送达：IOAPIC 对 GSI1 的路由/极性（MADT override 的 flags 由 irq_gsi(&a,1,&f1) 取得后传给 ioapic_route），或 keyboard_init() 与 QEMU i8042 的握手（0x64/0x60 命令序列）在真机时序下失败且被静默吞掉。
2. input_dev / shell 消费的事件队列与 PS/2 驱动（keyboard.c 的 ki）喂的队列不是同一条，USB HID 才是 shell 的实际输入源——注意 tools/qemu/run.sh 会额外挂 `-device qemu-xhci -device usb-kbd`，而持久化脚本没有；若属此因，脚本侧加 usb-kbd 或内核侧统一队列二选一。
3. i8042 在 q35 + `-display none` 下的设备存在性/使能（可先用 monitor `info qtree` 确认 PS/2 控制器在不在）。

建议的定位手段：在 ki 中断入口和 shell 命令分发处各加一条 serial_text 打点，sendkey 注入后看哪一级断掉；或先在 kernel_main 的 hlt 前临时加一个「启动后自动执行一次 storagetest」的自检开关，绕开输入先验证 storagetest/storageoptest/storageverify 三条命令本体在真机路径下是否全过（存储本体若有问题，输入修好也过不了验收）。

## 5. 请你处理

1. 把第 2 节修改合入主线（diff 和修正后全文都附了），出新版（4.20）；MSI 一节按 2.4 的取舍说明二选一并注明。
2. 按第 4 节定位交互输入，修好后让 Lilong 把新版产物发我，我这边用同一套环境复跑 `tools/qemu_nvme_persistence_test.sh` 做两段式验收确认；你那边若能装上 qemu-system-x86_64 + ovmf 也可自跑（注意：脚本默认找 2M 版 OVMF_CODE.fd，Ubuntu 24.04 只有 4M 版时持久化脚本可直接命中 `_4M` 路径，smoke 脚本需用 OVMF_CODE/OVMF_VARS 环境变量显式指定 4M 文件）。
3. 一个小注记供参考：Identify Controller 读回的 NN 字段（偏移 516）在 QEMU 上读到 0x100 而非 1——identify 原始字节里 512/513 = 0x66/0x44（SQES/CQES 正常），唯独 516 处字节为 00、517 处为 01；不影响现有逻辑（NN 只做非零判断），但若以后要按 NN 枚举命名空间请先核对偏移。
