# o90 收官报告 — P3 第九步：Go 工具链落地（2026-10-30）

## 结论

未改装 Ubuntu 24.04 **go 1.22.2** 在 Alex OS 客机 ext2 根上完整跑通：
`go version`、小项目 `go list`、hello 项目全量 `go list`、
`go build` 编出静态 hello 并运行输出 **GO-HELLO-42**。

验收 **6/6 两轮**在带诊断树上先行达标（r12/r13，2026-10-30 20:21 起），
随后拆净全部诊断、在最终树上重构建，再验 **6/6 两轮**（clean1/clean2），
回归链 o89 6/6、o88 6/6、o87 8/8、o86 7/7、o85 6/6、o84 7/7、o83 7/7、
o82 8/8、o81 4/4（冒烟全套）在两棵树上各全绿一遍。

## 造盘

- 宿主清华源装 golang-go 得 go1.22.2（/usr/lib/go-1.22）；go/compile/link/asm
  均为静态 ET_EXEC，无 libc 依赖。
- 落盘：bin/go、pkg/tool 五件、pkg/include、VERSION、go.env、45 个标准库
  源码目录（去 *_test.go 与 testdata）；探针置 GOROOT=/usr/lib/go-1.22、
  GOCACHE/GOPATH/HOME 指 /tmp、GOENV=off、CGO_ENABLED=0、GOPROXY=off。
- 测试卷 256MiB→**512MiB**：rootdir 已涨到 193MB，go build 的缓存
  （约 27MB）＋WORK 临时区（约 30MB）把旧卷吃干、go 以 exit 1 静默死。

## 真修复（全部留在定版树）

### 性能线（2026-10-29 测速定案：文件元数据极慢才是主因）

- **ext2 块缓存**（XCACHE_N 512 直接映射，wr_block 写后失效）：此前每次
  NVMe 命令约 1 秒、stat/open 走 4–5 块，客机单次 stat 约 7.5 秒。
- **ext2 inode 缓存**（ICACHE_N 256，wr_block 后整表 flush）：热 stat
  约 9.4ms/次。
- **getdents 单次遍历**＋**ep_t.pipe 由 u8 改 int**：pipe 兼作 getdents
  游标，目录超 255 条时回绕造成 readdir 死循环（GOROOT/src/runtime
  630 条目录是首个受害者；修复后约 5 秒读完）。
- **fs_lock 死锁主夺锁**：owner 线程已死（state 0/2）时等待者夺锁，
  避免被 SIGKILL 的持锁者把全局 fs 锁永久带走。

### tiny/gotest 停驻定案（总根源：信号备用栈）

现象：go 进程以按进程概率楔死在第一个 os.Open 序列的相邻 syscall 上，
楔点漂移、客机零 fs 活动。排除链：tick 不流动（楔死期照涨）、CR3 串扰、
fs_lock 全局楔死、GC、clone 槽竞态、信号到达链、futex WAKE、调度睡眠
唤醒——逐一证伪。决定性实验：`GODEBUG=asyncpreemptoff=1` 微测 6/6 全过，
锁定 **SIGURG 异步抢占**与内核信号处理互作用；宿主 strace 实证 Go 的
SIGURG 处理器带 **SA_ONSTACK** 且每线程预先 `sigaltstack(ss_sp, 32768)`，
而内核此前对 sigaltstack(131) 是「accept 不实现」，处理器被在被打断的
协程栈上建帧、协程状态损坏、运行时弄丢该 goroutine。

- **sigaltstack 真实现**（per-线程 alt_sp/alt_size/alt_flags）：带
  SA_ONSTACK(0x08000000) 的信号改在备用栈顶建帧（已在备用栈上则不用）。
- **SA_RESTART 型信号不打断等待**：lx_eintr_pending 改为逐 bit 检查——
  带处理器且 sa_flags 含 SA_RESTART(0x10000000) 的 pending 信号不构成
  EINTR（Go 的 SIGURG 正带此标志；中间形态的 blanket 剔除 SIGURG 已废）。
- 信号状态每线程化（lxthr_t 的 sigmask/sigpend_t/stash/sigsp）为前置
  修复：进程级掩码会让一个线程的 handler 挡住全进程信号，SIGURG 送不到
  futex 线程曾致 Go world-stop 死锁；tkill/tgkill 改写线程 pend。

### 正轮连破的墙（按出现顺序）

1. **fd 上限三层对齐 1024**：proc_t.ep[32]→[1024]、ep_alloc 扫描上限、
   全文件约 65 处 fd 守卫、vfs.h VFS_MAX_FD 64→1024。症状 EMFILE。
2. **clone 线程/进程判据改 CLONE_THREAD(0x10000)**：此前以 CLONE_VM(0x100)
   判线程，Go ForkExec 的 clone(CLONE_VM|CLONE_VFORK|SIGCHLD) 被误建为
   线程，wait4 永远 ECHILD。
3. **execve argv 全链扩容**：compile 的约 180 令牌/8KB 命令行被 o89 上限
   截断，字母序后半定义文件没送达，症状是 runtime 包 `undefined: mspan`
   （盘上源码与宿主逐文件一致、go list 清单 161 文件一致，排除造盘问题）。
   改：读侧 joined 改 static 32KB、指针上限 1024、单令牌 1000B；建栈改
   四页布局（向量 512 槽、字符串预算 10000B、总预算 12160B）。
4. **测试卷 512MiB**（见造盘）。
5. **MAP_SHARED 文件映射真回写**：Go 1.22 链接器以
   ftruncate(全尺寸)＋mmap(RW, MAP_SHARED)＋写＋munmap 落盘，此前
   MAP_SHARED 按私有实现、数据随映射丢弃，产物是 1.9MB 全零空壳。
   实现：proc_t 登记表 lx_shm_*[32]（只登记 MAP_SHARED＋PROT_WRITE——
   链接器的约 30 个 PROT_READ 输入映射曾占满初版 8 槽表、饿死唯一的
   输出映射）；flush 钩子四处：munmap、msync（原 accept 改真 flush）、
   execve 入口、proc_close_all 开头（必须抢在关 fd 之前——初版钩子只挂
   proc_free_frames、回写全打在死 fd 上）。probe98 直测三场景全过后
   正轮 6/6。边界：memfd 共享写仍按私有；fork 子进程映射实为私有
   （帧深拷贝），已注记。

### 收官同修

- **wait4 loop 1 无界自旋**：`while(sched_state_of(ctid)!=2) thread_yield();`
  改为睡眠等待且 state 0（已被别处收尸）也算完成，与同函数线程收集
  循环口径一致。

## 诊断弯路（如实记，各一次）

- 构建失败被 shell 链掩盖、两轮测试跑了旧内核（v21 事故）——此后改完
  源码先前台单跑 build.py 验 BUILD SUCCESS 再发测试。
- [SL] 全局信号环被并发冲刷＋tid 回收复用，把 cat 的记录误读为 gotest；
  改按-tid 环 tring 后才得干净数据。
- 微测探针以 20 行为完成线造成一次假楔（实际需 21 行）。
- 客机内 gcc 编测试程序走不通（盘内头文件闭包薄）——测试程序一律宿主
  musl 静态编、经捎带位入盘。

## 已知未修 / 边界

- **HPET tick 恒快 1.357 倍**：period 寄存器为标准值、resync 后仍快，
  原因未深究；一切 tick 基睡眠按比例偏短，Go 验收不受影响，留待后续。
- faccessat2(439) 单次返回语义未完全定性（现与 21/269 同实现，验收通过）。
- clone3、pty 未实现；DNS/HTTPS 不验；git-remote-http 需 libcurl-gnutls；
  stat uid/gid 写死 1000；chroot 内绝对链接未重根；ext2 无日志（P5）；
  三级间接未做；socketpair 可读判定无 EOF 项。
- /gotest 微测二进制经造盘捎带位入根——保留（后续步的回归探针仍用它）。

## 交付

- 报告：results/o90-report.md（本文件）
- 安装镜像：results/AlexOS-6.9-install.img（＋.gz）已刷新为 o90 最终树，
  独立启动验证通过。
- GOAL.md O84 节、MEMORY.md 已同步。

**下一步：P3 第十步 Rust（编号 o91）——先侦察宿主 rustc 闭包与造盘体积。**
P3 整体收官时交 demo-p3.mp4（场景含 apt 离线装包/python3/git/curl/gcc，
Go/Rust 落地后带上）。
