# o120 — P7 第二步：LTP 全量扫描，刷新 syscall 差距清单

2026-11-04 收官。扫描面：LTP 名单 303 名（剔除伪测试 `order.txt` 后 302 测），
名单源 o104-final-tally.json 的 keys；harness tools/qemu_o120_test.py（分批）＋
qemu_o120diag_test.py（单测原文）；客机 runner tools/probe109.sh。
最终 tally：`~/workspace/.scratch-o61/o120-final-tally.json`，
非 PASS 清单：`~/workspace/.scratch-o61/o120-nonpass.json`。

## 头条发现：此前的通过数含「空心 PASS」，不可直接比

LTP 子进程的结果经一块 mmap 共享的 ipc 区汇总给主进程（结果计数＋
存活心跳）。本步修复前有两处缺陷叠加，使汇总通道整体失效：

1. **fork 把 MAP_SHARED 页深拷贝成私有页**——子进程的写入父进程永远
   看不见（o90 注释自认的背离，本步定罪并修复）。
2. **FUTEX_WAKE 恒回 0**——`tst_checkpoint_wake` 不改 futex 值、只靠
   WAKE 的返回值计数唤醒；轮询值的等待者与计数唤醒者双双超时。

通道失效时子进程报的结果到不了主进程，主进程以「零结果」退出 0——
即空心 PASS。本步多例实证（creat07、open01、readlink03 的原文含
TFAIL 而 rc=0）。**o104 的「PASS 234」与本步首轮的「PASS 230」都是
上界，含未知数量的空心 PASS；o120 的最终计数是通道修好后的诚实数，
与旧数不可直接作增量对比。**可验证的真实增益是逐个点名的测试族
（见下表），不是总数差。

## 本步修复（12 项，全部逐项验收）

| # | 修复 | 验收 |
|---|------|------|
| 1 | readlink/readlinkat errno 次序（EINVAL/ENAMETOOLONG/ENOENT/ENOTDIR 分流） | readlink03 六例中 5 例 TPASS（余 ELOOP 例，见差距清单） |
| 2 | fallocate 在 ext2 上改真稀疏扩长（原 >256MB 假 ENOSPC） | 设备簇的 `Failed to create test_dev.img: ENOSPC` TWARN 消失，推进到下一关（loop 设备） |
| 3 | mkfifo/mknod FIFO 真实现（ext2 类型 5 节点＋共享 pipe 注册表＋open 分向） | fcntl07/fcntl07_64 rc 2→PASS |
| 4 | runner 从 /ltp 运行＋PATH（tst_resource 兜底找助手） | creat07 资源拷贝恢复 |
| 5 | **fork 的 MAP_SHARED 一致性**：lx_shm/VMA-shr 页在 lx_copy_table 原样继承 PTE（父帧孤儿化，每共享页首次共享漏 1 帧，有界） | 新探针 probe146（文件/匿名两式）客机双 OK（修前子进程 store 父进程不可见、等待满 5s 超时） |
| 6 | **futex WAKE 计数语义**：按字物理地址登记等待者＋唤醒信用，WAKE/WAIT/WAIT_BITSET 全接 | **waitpid06–13 全部 rc 2→0；pipe02 rc 2→0**；级联楔死（fork01/mmap01/write01/fork09 批内污染）随之消失 |
| 7 | open 模式掩码 0777→07777（sticky/suid/sgid 不再被吞） | open01 rc 0（O_CREAT 01444 保住 S_ISVTX） |
| 8 | fd 访问模式执法：read/write/pread/pwrite 对 EP_VFS 查 vfs flags（O_WRONLY 读→EBADF 等） | creat01 rc 0 |
| 9 | NULL 缓冲＋长度 0 合法化（LX 守卫与 vfs !buf 判定） | write02 rc 0、probe148 客机 PASS |
| 10 | read/write 先判 EBADF 后判 EFAULT | read02 坏 fd 例转正 |
| 11 | MAP_ANONYMOUS 彻底忽略 fd 参数 | read02 setup 的 PROT_NONE 坏地址页 mmap 成功 |
| 12 | **lx_buf_denied**：read/write 拷贝前按 PTE 现行保护＋VMA/保留区记录拦截 PROT_NONE 缓冲回 EFAULT（原先内核态拷贝直接 fault 整机 halt） | read02 rc 0；全程 kernel fault 0 次 |

回归抽查：o87 8/8、o100 17/17 在最终内核复跑通过；probe147（LTP
ipc 图案：子目录文件＋页内偏移 futex＋两代 fork）客机 PASS。

## 最终诚实计数（302 测）

- **PASS 146**、FAIL 64、BROK 65、CONF 15、rc6 3（TCONF 变体）、
  rc36 2（TCONF 变体）、看门狗杀 7。
- 相对 o104 可点名验证的增益（11）：fcntl07、fcntl07_64、pipe02、
  waitpid06–13；另 open01、creat01、read02、write02、kill02/06/08、
  write01、fork01、mmap01 在最终 tally 中为 PASS（o104 口径下同为
  PASS，但其中若干在当时是空心 PASS，本步是首次真实通过）。

## 差距清单（刷新版，按归属）

### A. 环境/测试基建（非内核语义）
- **设备簇约 33 测**（rename01/03/04/05/06/07/08/10/11/12/13/15、
  chmod06/09、chown04、fsync01/04、getdents01/02、link08、mkdir03/09、
  mmap16、open12/14、stat04/04_64、unlink09/10、access04、rmdir02 等）：
  fallocate 关已过，现卡「无 loop 设备、无 LTP_DEV 直供盘」。路线：
  第二块盘＋LTP_DEV 环境变量直供；随后还需宾客 mkfs 与 mount(2)。
  mount tmpfs 的 ENOSYS TINFO 同属此簇。
- **fork09**：框架 30s 超时被杀（无内核 fault、无楔死后续测试）——
  疑 TCG 慢速，未定案，标待查。

### B. 未实施的子系统/语义（内核长尾主项）
- **权限与属主执法**：symlink03（目录无写权限仍建链成功，应 EACCES）、
  stat01/01_64/03/03_64（st_uid 与 nobody 语义）、chown02/03/05、
  chmod05/07、access01/02、mkdir02/04/05、rmdir03、unlink07/08、
  creat04–09 族、open02/06/07/08/13 族中同因者——LX 层基本不查
  euid/目录权限，集中一簇，建议作为 P7 一个专题步整体设计
  （含 creat07 的 ETXTBSY：执行中文件可写）。
- **/proc 缺项**：getpid01 需 /proc/sys/kernel/pid_max——并入 P7
  第三步（/proc、/sys 补全）。
- **fcntl 锁族**：fcntl17/17_64、38–40（CONF，OFD 锁自跳/死锁链）、
  fcntl27（F_SETLEASE 应失败而成功）、fcntl30/34/36/37（BROK）、
  fcntl33（rc6）、fcntl35（rc36）、fcntl05/12/13（FAIL）、
  fcntl14/14_64（看门狗杀，与 o104 同）——锁语义整体待专题。
- **时钟**：clock_gettime02 两宗——非法 clock id 未回 EINVAL；
  CPU-time 时钟在忙等比较下不前进、测试自旋楔死整批（批次杀手，
  优先级高）。leapsec01 rc6、clock_gettime04 BROK 同族待查。
- **信号/睡眠细节**：nanosleep01/02（EINTR 唤醒语义）、mmap05
  （PROT_NONE 访问的 SIGSEGV 交付路径）、kill03/05/11/12、pipe13。
- **mmap 族**：mmap04/06/08/12/13/14/17/20/23/24、munmap03/04、
  mmap18——多为 guard/对齐/FIXED 细节，待逐个读原文归因。
- **路径上限**：readlink03 的 ELOOP 例需 474 字符路径——LX 内部
  路径缓冲 128 字符是根因（连带 ELOOP 与真 EFAULT 不分），
  提升上限＋walk 错误区分在 P7 清单内。
- **其余单点**：fork08（子进程 fd 偏移/ECHILD）、fork10/13、
  waitpid01/04（status 细节）、getcwd03、link04、lseek02/11、
  poll02/03、pipe06/07/11/12/15、fsync02/03、truncate02/03 族、
  rename09、dup204/207、open10/11。

### C. 合法自跳（CONF 15，不算缺陷）
clock_gettime03、fork05、getcwd04、kill13、mmap22、open16、
fcntl17/38/39/40 家族（OFD 探针自检跳过，归 B 的锁族专题一并看）。

## 边界（本步不动）
- FIFO 的 open 阻塞 rendezvous 语义未做（现为不阻塞近似）；
  futex 仍为 tick 轮询（本步补了计数语义，无真等待队列）；
  lx_buf_denied 只挂 read/write 两个拷贝口（readv/writev/sendfile
  等同类口未覆盖，内核态拷贝 fault 的通用恢复机制未建）。
- fork 共享页的帧孤儿泄漏：每共享页每父进程首次共享漏 1 帧，
  有界但存在；真引用计数留待内存专题。

## 下一步（P7 序）
ioctl 保真 → /proc、/sys 补全（getpid01 随此销）→ pty 层 →
挂账项（三级间接块、HPET 校准、clone3、FIFO 阻塞 open、路径上限、
权限执法专题、fcntl 锁专题、clock_gettime02 楔死、LTP_DEV 基建）。
