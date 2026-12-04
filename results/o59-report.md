# O59 报告 — 安卓路线 A-2：bionic 探路（2026-10-25 夜–10-26 凌晨）

## 结论

**真安卓原生程序已在 Alex OS 上跑通**：从用户云手机同款 redroid 13 镜像
（erstt/redroid:13.0.0_ndk_ChromeOS，Docker Hub 官方层）原样取出
`/system/bin/toybox`、bionic linker64 与 15 个系统库，未做任何改动，
在 Alex OS 里 `lxrun /system/bin/toybox echo` 输出 `ANDROID-TOYBOX-OK`，
退出码 0。**验收 o59 4/4 PASS**（证据 o59-run11.log、o59-serial.log）。

mksh（/system/bin/sh，仅依赖 libc.so）同样能启动、初始化完成并干净
退出 0（探针 o59b 4/5）；交互式使用还差 tty 读阻塞语义（见边界）。

## 测试资产

- 取材：Docker Registry API 直拉镜像层（838MB），取
  `system/apex/com.android.runtime/bin/linker64`、APEX bionic
  `libc/libdl/libm`、`system/lib64` 其余闭包库、`/system/bin/{sh,toybox}`。
  注：APEX 内的 `ld-android/libbase/libc++` 是指向 /system/lib64 的
  符号链接，取真实文件。
- 造盘 `tools/make_android_disk.py`：GPT/FAT32/WAL，**带真 LFN 条目**
  （Android 文件名小写且超 8.3），目录 /system/bin、/system/lib64。
  分区须 131072 扇区（262144 时 guest 挂载校验不过，原因未深究，
  与既有造盘工具保持一致后通过）。
- 验收 `tools/qemu_o59_test.py`；探针 `tools/qemu_o59b_probe.py`。

## 撞墙顺序与内核补强（全在 process.c / vfs.c）

1. **进程入口栈对齐**：旧偏置 -1544 让入口 rsp ≡ 8 (mod 16)，bionic
   `__linker_init` 的 movaps 帧 #GP。改为真 ABI：rsp ≡ 0 (mod 16)
   指向 argc（-1536）。连带纠正 o48 自检样本 lxmisc.c——它当年把
   错误约定写成断言（退出码 11），现改为 _start 自行 -8 后进 C，
   断言真 ABI；o48 复跑 4/4。
2. **CPU 型号（测试侧）**：qemu64 缺 POPCNT，linker prelink 阶段死；
   o59 改 `-cpu max`。真机 N3050 本有该指令，非产品问题。
3. **/proc/self/exe**：proc_t 新增 `lx_path[128]`（spawn 时记录）；
   stat/fstatat/stat 路径命中该路径时伪造应答；新增 readlink(89)/
   readlinkat(267)，含 /proc/self/fd/N → vfs 路径（新增
   `vfs_fd_path()` 访问器）。
4. **statfs/fstatfs(137/138)**：linker 逐库查 fs 类型；返回 EXT4
   魔数＋合理的块/文件计数。
5. **sched 族(144–149)**：getscheduler 等良性应答，清掉 bionic 的
   "Function not implemented" 警告。
6. **Scudo 巨额预留 → 懒预留＋按需分页**：bionic 的 scudo 分配器
   启动即预留 8,650,752KB（≈8.25GiB）。内核新增：匿名 mmap ≥4MiB
   只登记保留区（每进程 16 个），不给物理页；#PF 命中保留区且为
   not-present 时 materialize 一页零页并恢复执行（fault_dispatch
   钩子）。mmap 竞技场移到 USER_BASE+1GiB，lx VA 上限放宽到
   +64GiB（`lx_range_ok`）；装载器自身的 256MiB 窗口不变。
7. **umask(95)**：每进程掩码（初值 0022）；不实现时 bionic
   FORTIFY 会以 "invalid mask -1" 中止 toybox。
8. **getcwd(121)**：返回进程 cwd——mksh 启动必需。

## 回归

lx 子集全绿：o38/o44/o45/o46/o47/o49/o50/o54/o58 rc=0（批跑），
o48 样本纠正后单跑 4/4，o59 确认跑 4/4。o48 批跑首轮 BOOT_READY
假阴性为既有时序抖动，单跑即过（与历史裁定一致）。

## 诚实边界

- 保留区页一律以可写 materialize，mprotect 的只读语义未在保留区
  落实；munmap 不回收保留区登记（scudo 主预留不会释放，可接受）。
- 保留区物理页走 proc_new_frame，超 MAX_PROC_FRAMES 登记上限的
  帧退出时泄漏（既有设计），长跑大内存安卓程序前需正视。
- /linkerconfig/ld.config.txt 缺失仅警告，linker 用内建默认路径
  （/system/lib64）工作；未铺 ld.config 与 APEX 命名空间。
- mksh 交互：sh 以非 tty 模式读 stdin，我们的键盘 fd 读立即返回
  EOF 语义，sh 读完即退。交互式安卓程序需 tty 读阻塞＋行规程，
  列为 A-3 议题。
- 尚无 Binder、属性区（__system_properties）、ART——APK 本体运行
  仍在前方，本步只证明原生二进制链路。
