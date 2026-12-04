# LongOS 4.19 — 从验收内核到完整系统：完成报告

日期：2026-10-20（接手后同日晚间）
工作树：`~/workspace/longos-419/fix/longos419/`（原版 `source/` 未动）
全量差异：`results/longos419-full.diff`（26 个文件，1170 行）
探针台：`~/workspace/longos-419/probes/probe.py`（ring3 / battery 两个场景，持久保存）

## 起点

接手时它是一个"验收内核"：能启动、能读写 NVMe/FAT32/WAL 并通过官方两段式持久化验收，输入层也已修通。但作为一个系统它缺了核心四件套——内存只统计没有分配器、页表是 OVMF 的、shell 跑在中断上下文里、没有用户态。用户指令："继续推进，做成完整的系统"。

## 五个阶段（每阶段结束都保持官方验收全绿）

### 阶段 1：页帧分配器＋内核堆
- memory.c 重写：位图 PMM，只分配 EFI type 7（Conventional）页，天然避开内核镜像、EFI 栈与内存图本身；位图放在第一个够大的 type-7 区开头。连续 first-fit 分配/释放。
- 内核堆：first-fit 空闲链表（地址序插入＋合并），按 ≥256KB 帧块向 PMM 增长；kmalloc/kzalloc/kfree，16 字节对齐。
- 自检进启动流程：`[PMM] total=0001FE77 free=… selftest PASS`（510MB）。
- shell `mem` 命令改报真实数字（原来是一句写死的假字符串）。

### 阶段 2：自有页表接管 CR3
- 新增 paging.c：内核自建 PML4，2MB 大页恒等映射——RAM 区 WB、[ram_top, 36GB) UC（PCI hole＋LAPIC/IOAPIC）、**[768GB, 1TB) UC 窗口**、显存强制 UC。
- 关键实测：QEMU/OVMF Q35 的 64 位 PCI hole 在 768GB，NVMe BAR 就在 0xC000000000；第一版只映射到 36GB 时在读 NVMe CAP 处三重故障，扩窗后通过。`[PAGING] own page tables active`。
- 启动从此不再依赖 EFI 页表（ExitBootServices 后完全自主）。

### 阶段 3：抢占式调度器＋内核线程
- 新增 sched.c：轮转调度，上下文 = 中断帧的完整 22 个 word（r15..ss），存回 TCB、写回目标线程自己的栈帧地址、iretq 完成切换；`int 0x30` 为 yield 系统软中断；退出线程的栈在 yield 路径回收。
- kernel_main 末尾建线程：idle（引导上下文）、shell（轮询输入＋yield）、beat（心跳计数画在控制台角落，常驻可见并发证据）。
- shell 从此跑在线程上下文而非键盘中断里；新增 `ps` 命令（线程名/状态/切换计数）。
- 踩坑记录：伪造帧必须填满 22 word——只填 20 时 iretq 会把 rsp/ss 槽位也弹出（本机 QEMU 实测行为），栈指针落到 0 附近三重故障。

### 阶段 4：用户态（ring 3）
- GDT 扩容：用户代码段 0x18／数据段 0x20（DPL3）＋TSS（16KB 内核栈 RSP0）；IDT 0x80 门改 DPL3 中断门。
- 新增 process.c：ELF64 加载器（校验 magic/EXEC/x86-64，只装 PT_LOAD）；进程私有 PML4——内核表项整体拷贝共享、用户槽位（基址 0x400000000000，PML4 索引 128）私有，4KB 页 U/RW 映射＋16MB 处 4 页用户栈；退出后整表帧回收。
- 系统调用（int 0x80，rax=号，rcx/rdx/rsi 传参）：0 exit、1 write（帧缓冲 tty＋串口镜像）、2 read_key、3 ticks。用户指针做范围校验。
- 启动/退出走帧机制：user_launch 汇编跳板保存被调用者寄存器后跳进统一的 switch_exit；exit 系统调用切回内核 CR3 并把中断帧改写为返回 user_resume。定时器抢占用户进程安全（内核映射在两套页表里一致）。
- 示例程序 user/hello.c（裸 _start、无 libc、大代码模型）：build.py 用 ld.lld 链成 ELF 并生成内嵌头；shell `mkhello` 把它写入磁盘 /HELLO.ELF，`run /HELLO.ELF` 再从磁盘经 ELF 加载器跑起来——完整的"存→读→装→跑"闭环。
- 实测（探针 ring3 场景）：串口捕获 "Hello from ring 3!"、ticks 返回真实计数、按键回显、q 退出（代码 42）、退出后 shell 继续响应 storagetest PASS。

### 阶段 5：shell 审计＋收尾
- 冒烟电池（探针 battery 场景）：help/version/time/mem/ps/ls/write/cat/stat/touch/mv/rm/mkdir/cd/pwd/echo/sync/open/read/close/clear 共 22 条连跑，之后 storagetest 与目录操作双见证 PASS，无一命令卡死或崩溃。
- 修复一个阶段 4 撞出的潜伏 bug：vfs_open 对磁盘路径带 O_TRUNC 无条件返回 -30(EROFS)（TRUNC 只实现了内存盘路径），导致 shell 的 `write` 命令在磁盘上从来没通过——改为磁盘路径的 TRUNC 由 vfs_write 的暂存逻辑落地（n=0 语义本已实现）。
- 版本号统一：内核橫幅/串口原写 4.14、shell 写 4.19，统一为 **LongOS 4.19**。

## 验收证据（最终构建）
- 官方两段式 NVMe 持久化验收：PASS（退出码 0）——每个阶段结束各跑一遍，全程未红。
- 宿主机测试 tools/test_storage_host.sh：4/4 PASS。
- 探针 ring3：HELLO/ECHO/BYE/退出后 shell 存活全 True。
- 探针 battery：双见证 PASS。

## 已知边界（下一程可选项，非缺陷隐瞒）
1. **用户程序出错未隔离**：ring 3 里触发 #PF/#GP 会三重故障重启（异常门尚未接管）。修法已有案：给 13/14 号异常补带错误码的桩＋"杀进程"处理，走 exit 同路返回 shell。
2. **run 是同步的**：进程跑在 shell 线程里直到退出；跑飞的程序（不读键的死循环）只能重启。进程真正成为调度实体（独立 TCB＋按 CR3 切换）是自然的下一步。
3. 系统调用只有 4 个（exit/write/read_key/ticks）；文件类 syscall（open/read 文件给用户程序）未做。
4. 用户程序目前只有内嵌的 hello 一个；mkhello→run 是演示闭环，不是应用分发机制。
5. `beat` 线程与 shell 的 tty 区域（y≈430 起）是开发期可视化，正式版可收起。

## 构建与运行
```
python3 tools/build.py            # 产出 build/BOOTX64.EFI（内嵌 HELLO.ELF）
tools/test_storage_host.sh        # 宿主机 4 项
LONGOS_QEMU_LOG_DIR=/tmp/x sh tools/qemu_nvme_persistence_test.sh   # 官方验收
python3 ../probes/probe.py ring3  # 用户态端到端探针
python3 ../probes/probe.py battery
```
注意：本机 VM 会被不定期替换，clang/lld/qemu/ovmf 需重装（apt-get install -y clang lld qemu-system-x86 ovmf），源码与产物在 ~/workspace 下不受影响。
