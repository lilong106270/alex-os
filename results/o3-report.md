# LongOS 4.19 — O3 轮报告：USB 存储（xHCI MSC/BOT）+ USB 键盘打通

日期：2026-10-21。目标：U 盘本身可读写（不再靠自镜像绕过），且能从 U 盘上的系统把 LongOS 装进内置盘；顺带把只到"雏形"的 USB 键盘补成可用。

## 先摸清的现状（3.6/3.7 遗留的三个真 bug）

1. **枚举在 Enable Slot 就死**：`usb_enum.c` 调 `xhci_cmd_enable_slot(0, ...)`，第一参数传了 NULL（老 API 遗留），submit 直接失败。修：hid3 加 `xhci_hid3_enable_slot()` 转发其内部 cmd 实例。
2. **端点上下文全指一个共享环**：`xhci_context_prepare_endpoint` 把每个端点的出队指针都写成同一条 EP0 共享环、类型写死中断——HID 的私有环从未接上，任何非 EP0 传输都不可能工作。本轮重写 context 层（见下）。
3. **HID 键盘吞功能键**：`hid_boot36_keyboard` 只转发在 ASCII 表 km[] 里有映射的键，Enter/Backspace/F 键（usage 40/42/58+）被静默丢弃——USB 键盘能打字但命令永远执行不了。修：任意新键码即转发，km[] 只管诊断显示。

另有两个本轮新代码里的 bug，验收前自查修掉：
- 传输事件 d2 的低 24 位才是残余长度（高 8 位是完成码），初版把整个 d2 当残余 → 每笔传输都算成 0 字节。
- `xhci_ring_push` 环绕时不翻转 cycle 位 → 任何环在第 255 个 TRB 后永久失联；改成回绕时给 Link TRB 打当前 cycle 并翻转生产者 cycle。

## O3-1 xHCI 基础设施重构

- `xhci_context.c`：输出设备上下文改为每槽位一份（池 8 槽 × 2048B），dcbaa 按槽指向；新增 `xhci_context_begin_config()`（从该槽的输出上下文复制槽上下文）+ `xhci_context_add_endpoint()`（端点自有环、类型按 xHCI 编码：bulk IN=6/OUT=2、interrupt IN=7；MaxPacket/Interval/CErr 俱全）。
- `xhci_hid3.c`：端点注册表通用化（8 槽，中断 + bulk 共用）；bulk 条目记录完成码/残余，`xhci_hid3_bulk_xfer()` 同步分块传输（≤32KB/块、自旋轮询事件环）；枚举改为遍历所有端口、所有设备类型（HID 与 MSC 可同时配置），不再找到第一个键鼠就停。
- 内核选盘修复（`kernel.c`）：原来只试第一块注册盘——AHCI 的 ESP 盘先注册时会把 USB/NVMe 上的真数据卷遮住（只读挂载了事）。改为遍历所有盘，第一个可写（WAL）挂载胜出，只读作兜底。

## O3-2 USB 大容量存储驱动（新文件 usb_msc.c）

- 配置描述符扫描：接口 class 0x08 / subclass 0x06（SCSI）/ protocol 0x50（BOT），取 bulk IN/OUT 端点与最大包长。
- BOT 协议：CBW（签名/标签/长度/方向）→ 数据阶段 → CSW（签名/标签/状态校验）；失败走 Bulk-Only Reset + ClearFeature(HALT) 恢复后报错。
- SCSI：INQUIRY、TEST UNIT READY（失败补 REQUEST SENSE 再试）、READ CAPACITY(10)、READ(10)/WRITE(10)（≤128 扇区/笔）、SYNCHRONIZE CACHE(10) 作 flush。仅接受 512B 扇区设备。
- 注册为块设备后与 NVMe/AHCI 完全同权：GPT/WAL/FAT32、安装器目标列表都认。

## O3-3 USB 键盘收尾

- Enter 门控 bug 修复（见上）。
- PS/2+USB 双键盘去重：VM 控制台普遍双挂键盘，一次击键两条路各送一份（间隔 ≤1 tick=10ms）。`input_dev` 在两个入口（PS/2 直推、USB drain 转换）做同键同修饰 ≤1 tick 去重，基准只在接受时推进，人手最快连击（≥2 tick）不受影响。

## 验收（tools/qemu_o3_test.sh，全绿）

- **A**：系统卷在 U 盘上（usb-storage）：`[USB MSC] PASS` → WAL 可写挂载 → storagetest 通过（读写全程走 MSC）。
- **B**：从 U 盘系统装机：`install` 列表里 U 盘是 system=1、`install 3 confirm` 被硬拒；`install 1 confirm` 装到空白 NVMe PASS——即真机"U 盘启动 → 装进内置盘"的完整流程。
- **C**：装好的 NVMe 盘独立启动，可写 + storagetest PASS。
- **D**（信息性）：挂 usb-kbd 启动，sendkey 的 "storagetest" 经 USB 到达（串口可见每个键码含 Enter 0x28）、去重后命令干净执行并 PASS；poweroff 亦经 USB 送达并执行。

全量回归：官方两段式 PASS、install PASS、power PASS、O2 PASS、O3 PASS、宿主机 4/4、探针全场景零 False（规范 23 个 plus chunk/wheel/edit2/gui/keytest 扩展场景，全量输出逐场景核验）。

产物：安装镜像 `results/LongOS-4.19-install.img` 已刷新（EFI 300,032 字节）。

## 诚实的边界

- MSC 只支持单台设备、单 LUN、无热插拔（启动时枚举）；扇区仅 512B。
- BOT 出错恢复是最小版（Reset + Clear Halt）；xHCI 端点 halt 后严格来说还需 Reset Endpoint + Set TR Dequeue Pointer，真机顽固 stall 设备可能恢复不了。
- USB 键盘去重窗口 1 tick 是启发式：程序化注入（QEMU sendkey 间隔 90ms）与真人击键都不受影响，但若有人以 <10ms 连击同键会被吞一颗。
- USB 鼠标：报告走的还是 hid_boot36_mouse → usb_input 通路，与 PS/2 鼠标并存，未做双鼠去重（相对位移叠加，真机单鼠无此问题）。
- 仍仅 QEMU 验证（qemu-xhci + usb-storage/usb-kbd）；未在真实 U 盘/真机上跑过。
