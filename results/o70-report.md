# A-9 ART 探路报告（里程碑 O64，验收编号 o70）

日期：2026-10-27。探针：`tools/qemu_o70_test.py`（盘面 ART＋PROPS＋LD；裸跑 dalvikvm64＋`-Xint` 跑 Hello dex，目标输出 `ART-HELLO-42`）。共 15 轮客机运行＋干净构建确认轮。

## 裁定

**ART 在 Alex OS 上是「可达但未通」：dalvikvm64 与完整 ART 运行时在客机内真实启动，运行时初始化已推进到类链接前段；当前死于一处原生空字段解引用（故障地址 0xD8），在执行任何 Java 字节码之前。未发现设计性死路——每一道墙都是一个有界的内核语义缺口，且多数已在探路途中永久修复。把 ART 推到 Hello 跑通是一个独立子工程（量级估计见文末），不在「能跑绝大多数 Linux 程序」目标的关键路径上；按路线图顺序，A-9 到此落盘，战线转 P1。**

## 实证走通的链条（按运行顺序）

1. **装载与链接**：dalvikvm64（DT_NEEDED 仅 6）＋dlopen 的 libart.so 全闭包（40 库）在 bionic linker 下完整装载、JNI invocation 初始化通过。
2. **启动类路径**：六个 bootclasspath jar 全部被运行时认领（log 实证 "setting boot class path to ..."），boot 镜像不匹配后正常回退无镜像模式。
3. **GC/堆保留**：8MiB 标记栈等大块匿名预留在懒预留表扩容后通过。
4. **线程栈发现**：pthread_getattr_np 经 getrlimit＋合成 /proc/self/maps 走通。
5. **镜像空间回退**："Attempting to fall back to imageless running" 后运行时继续初始化，进入类链接前段——随后在原生代码读 [null+0xD8] 故障。

## 当前死点（未定案部分如实标注）

- 故障形态稳定复现：镜像回退后不久，tid 4（主线程）在库代码内读地址 0xD8 触发 #PF；ART 的 FaultManager 正确拒绝认领（原生代码故障、非隐式空检查点），bionic 崩溃链接管。
- 该故障在真机 Android 上不发生，说明其上游某初始化步骤在客机环境里静默地走了不同分支；**具体指令与所属库未定案**——bionic 的 crash_dump 链已被逐段打通到「枚举 /proc/4/fd 与 /proc/4/task」一步（见下），再往下需要 getdents64（目录枚举）与 ptrace/进程内存读取两个子系统，超出探路界线，未继续。

## 探路途中落地的永久修复（全部进主线，已回归抽查）

| 修复 | 触发点 |
|---|---|
| execve/build_stack 形参 token 上限 63/120→255、joined 512→1024、token 数 10→16 | 215 字符的 -Xbootclasspath 参数被剁碎，BCP 为空 |
| mmap 懒预留表 16→64 槽；munmap(11) 实现预留整段释放＋边缘收缩 | GC 标记栈 mmap ENOMEM |
| getrlimit(97)/setrlimit(160)/prlimit64(302) 实现 | pthread_getattr_np 首步即 ENOSYS |
| /dev/null、/dev/zero 真设备（EP_NULL） | libc 崩溃路径与守护逻辑需要 |
| /proc/self/{stat,cmdline,maps} 按进程合成（EP_SYNTH），后推广到 /proc/<pid>/ 与目录本身、openat 相对路径 | pthread_getattr_np、crash_dump |
| **用户态故障投递 SIGSEGV**：fault_dispatch 在进程装有处理器时按 Linux 语义投递（si_addr/si_code），rt_sigreturn 改为从用户 ucontext 恢复寄存器（处理器可改 rip 跳转） | ART 的整个故障模型（隐式空检查/栈溢出探针）都建立在可捕获 SIGSEGV 上；A-4 时代是「故障即杀进程」 |
| close_range(436) | debuggerd 伪线程清 fd 表 |
| ep_alloc 改为从 0 扫描（原写死 ≥3） | 伪线程 close 完 0..1023 后断言 open("/dev/null")==0 |
| fcntl F_SETPIPE_SZ(1031)/F_GETPIPE_SZ(1032) | 伪线程给崩溃信息管道定容 |
| readv/writev 接入管道＋TCP 套接字（与标量读写同等阻塞语义） | 伪线程用 writev 写崩溃信息；真实程序同样普遍使用 |
| capget(125) 空能力集、capset(126) 接受 | drop_capabilities |
| MAX_PROC_FRAMES 8192→16384 | ART 级进程帧登记需求 |
| 造盘：ART 档补全 dlopen 集合（libdl_android、libartpalette-system、ICU 三库等）；新增 /apex/com.android.runtime/bin 树放 crash_dump64 | 盘面集合≠闭包集合的教训 |

临时诊断（Android logd 串口接收端、execve 失败打印）已在收官时全部拆除，源码 TEMP 计数归零。

## 剩余关口清单（ART 若续推，按序）

1. getdents64(217)＋/proc/<pid>/{fd,task} 枚举 → 完成 tombstone 链，定案 0xD8 读点（同为 P1 语料必需，先行实现有双重收益）。
2. ptrace 子集或 process_vm_readv → crash_dump 读寄存器/内存。
3. /dev/ashmem（libartbase MemMap 的回退路径未验证）。
4. ICU 数据 icudt70l.dat 上盘（Hello 的 println 可能触 ICU 初始化）。
5. ANDROID_DATA=/data 目录与属性补充。
6. 哨兵页（mmap 固定地址 0）——当前仅警告，ART 的显式空检查靠它，解释器模式可绕。
7. 帧登记 16384 对完整 ART 进程仍可能偏紧（run 中出现过 full 警告，仅影响退出回收、不影响运行）。

## 验收与回归

- o70 定版（干净构建确认轮）：**5/6**——MOUNTED、SH_UP、VM_ALIVE、RUN_RC0、NO_TRIPLE 全过，仅 ART_HELLO 未达；串口实证 0xD8 故障在同一 rip（0x400025B32B400）复现且 SIGSEGV 投递成功，[LOG] 计数为 0（临时仪器确已拆除）。
- 回归抽查（同一干净构建）：**o64 7/7、o61 6/6、o68 10/10 全绿**（日志 reg-a9-o64/o61/o68.log；回归链曾被运行环境换代掐在 o70 之前，三套件结果均已落盘）。

## 工期量级（若立项续推 ART）

到「Hello dex 在 -Xint 下跑通」：估计 2–5 周（主要变量是 0xD8 定案与类链接长尾）。到「app_process＋真实 APK 冒烟」：再加 zygote/Binder 图形面，数月量级，与 P6 图形战线部分重叠——不建议在 P1–P5 之前投入。
