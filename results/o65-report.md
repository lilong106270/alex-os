# A-8 阶段 1：/dev/binder 最小驱动（里程碑 O61，编号 o65）验收报告

日期：2026-10-26　版本：Alex OS 6.9

## 路线拆分

Binder＋ART 一并报给用户后按阶段拆分：A-8 阶段 1＝Binder 内核面最小集（本报告）；A-8 阶段 2＝真 libbinder 对齐（Parcel 对象翻译/引用计数/线程池）＋拉起 redroid 的真 servicemanager；A-9＝ART 探路（app_process 跑 dex）；真 APK（需 framework 服务）在其后单独评估。

## 验收结果：o65 6/6 PASS（首跑）

探针 tools/bindertest.c（musl 静态，手写原始 binder 协议）：父进程＝客户端、fork 出的子进程＝上下文管理器（handle 0），一次同步事务问答。

| 项 | 结果 | 串口证据 |
|---|---|---|
| MOUNTED | ✓ | 安卓盘挂载 |
| VER_OK | ✓ | `BINDER-VER-OK`（BINDER_VERSION 回 8） |
| PONG_OK | ✓ | `MGR-GOT code=7 data=PING-1234` → `CLIENT-REPLY len=9 data=PONG-5678` → `BINDER-PONG-OK` |
| ALL_OK | ✓ | `MGR-SERVED rc=0`、`BINDER-ALL-OK`（子进程被 wait4 正常回收） |
| RUN_RC0 | ✓ | lxrun rc=0 |
| NO_TRIPLE | ✓ | — |

证据：results/o65-run1.log、results/o65-serial.log。

## 交付内容（全在 src/process.c）

- **EP_BINDER（fd 类型 12）**：open("/dev/binder") 特判（与 /dev/tty 同路）；mmap 该 fd＝登记接收缓冲（普通页急切映射，记录 bnd_va/bnd_len）；ioctl 全量分发到 `lx_binder_ioctl`。
- **ioctl 面**：BINDER_VERSION（回 8）、SET_MAX_THREADS/THREAD_EXIT（接受）、SET_CONTEXT_MGR（单例，占用回 EBUSY）、WRITE_READ（BC/BR 流处理）。
- **BC 处理**：TRANSACTION（解析 64B txn、数据在发送方 CR3 下直读、入队）、REPLY（按 bnd_cur 完成已投递事务）、FREE_BUFFER（释放接收槽、顺带回收 oneway 记录）、INCREFS/ACQUIRE/RELEASE/DECREFS 与 *_DONE、死亡通知请求（接受、阶段 1 不投递）、ENTER/REGISTER/EXIT_LOOPER。
- **BR 投递**（`bnd_emit`）：BR_TRANSACTION（数据拷入接收方 bnd_va、sender pid/euid 填充）、BR_TRANSACTION_COMPLETE、BR_REPLY（数据拷入原发送方缓冲）、BR_FAILED_REPLY（句柄非 0／Parcel 带对象／数据超限／无管理器）、BR_DEAD_REPLY（等待中目标进程消失，阻塞循环内检测）。
- **阻塞语义**：WRITE_READ 读阶段无事件时协作阻塞（looper 或有未结同步事务者），net_poll＋thread_yield，与既有阻塞读同一模式。
- **生命周期**：fork 复制缓冲登记（bnd_cur 清 -1、busy 清零）；execve 与 spawn 重置全部 binder 状态；proc_t 新增 bnd_va/bnd_len/bnd_cur/bnd_looper/bnd_buf_busy。
- **造盘**：make_android_disk.py 加 ANDROID_DISK_BINDER 开关（同 getprop 的路子），把 bindertest 放进 /system/bin。

## 诚实边界（阶段 2 议程）

- 仅 handle 0 可达：其他句柄一律 FAILED_REPLY——没有「对象→句柄」注册表（servicemanager 的 addService/getService 靠它）。
- Parcel 内嵌 binder 对象（flat_binder_object）不翻译：offsets_size≠0 直接失败。
- 每进程仅一笔未结投递（bnd_cur 单槽）；无线程池（BR_SPAWN_LOOPER 不发）、无嵌套事务栈。
- 引用计数命令只收不记账；死亡通知只收不投递。
- 单笔数据上限 8192B；接收缓冲单槽（busy 时投递等待）。
- /dev/binder 的 stat 未特判（无文件节点，vfs stat 走不到；ProcessState 不 stat，libbinder 阶段如需再补）。

## 回归

抽查（2026-10-26）：o59 4/4、o54 20/20 全绿；o64 首跑 6/7（PIPE_TR 项以 FIPS 形式复现了 A-7 的并发 exec 读坏页，见 o64 报告追记）、原样复跑 7/7。A-8 的改动面（open/mmap/ioctl/fork/exec 状态）未引入新失败；该复现是 A-7 残留竞态的低频发作，与本次改动无因果（同一构建复跑即过）。
