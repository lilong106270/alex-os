# o144 — P9 第一步：UTS namespace 落地（2026-11-06）

P9（平台能力/容器）开篇。盘点＋设计在
~/workspace/.scratch-o61/o144-inventory.md。

## 盘点结论（施工前现状）

- clone3 对全部 CLONE_NEW* 一律 EINVAL；**legacy clone
  则静默忽略 NEW* 标志**——调用方以为隔离了、其实没有，
  是比 ENOSYS 更糟的撒谎面。
- unshare/setns/sethostname/setdomainname 全 ENOSYS；
  uname 的 nodename 写死 "alexos"；/proc/sys/kernel/
  hostname 写死，与读它的进程无关。

## 实现（src/process.c，单文件）

- 真 namespace 对象：`lx_uts_t { ref, nodename[65],
  domainname[65] }`，全局池 16，0 号为初始 ns
  （"alexos"，钉住、get/put 为 no-op）。magic cookie
  初始化（本启动链不保证 .bss 清零，o139 纪律）。
  proc_t 加 `lx_uts` 下标；spawn 显式置 0；两处僵尸
  释放尾（lx_release_zombie 与 wait4 内联版）各补
  lx_uts_put。
- 语义与 Linux 一致（这是本步的验收核心，不是
  "每进程一份字符串"的假隔离）：
  - fork/普通 clone：共享父对象（ref++）——同 ns 进程
    改名互相可见，探针 shared-mutation-visible 实证；
  - clone/clone3 带 CLONE_NEWUTS：子进程拿到**内容
    拷贝**的新对象（继承旧名、之后独立）；
  - unshare(CLONE_NEWUTS)：当前进程脱离到私有拷贝；
  - sethostname/setdomainname：写当前对象（共享者
    可见）；len>64 EINVAL；不查 CAP_SYS_ADMIN（权限
    执法整簇是 o120 长尾，记录在案、不假装有）。
- 顺带收口：legacy clone 对未实现 namespace 改为
  诚实 EINVAL（原静默忽略）；CLONE_THREAD|NEWUTS
  EINVAL；clone3 的 NEWUTS 豁免；unshare 其余 NEW*
  EINVAL、资源分离位（VM/FS/FILES 等）在本模型为
  no-op 成功。uname 与 /proc/sys/kernel/hostname 改
  读调用者所在 ns。
- 边界：UTS 在本模型是每进程组一份（lxthr 线程共享
  proc），Linux 的每任务 nsproxy 细分未做；setns
  仍 ENOSYS（需 /proc/<pid>/ns fd 机制，后续项）；
  池满时 NEWUTS 子进程回退与父共享（不炸 fork、
  不落到初始 ns）。

## 验收

探针 p172（tools/probe172.c，18 项）：宿主基线 16/18
——唯二 FAIL 是有意分歧项（未实现 namespace 的
EINVAL 政策；特权宿主上 NEWNET 本可成功）。
**客机 18/18 PASS**（qemu_o144_test.py）：sethostname、
proc hostname、fork 继承、unshare 拷贝隔离、父不受
影响、legacy clone NEWUTS、clone3 NEWUTS、共享改名
可见、两条 EINVAL 政策、unshare(0)、超长 EINVAL、
domainname 往返。
回归：mousetab 3/3、o87 8/8、o126 clone3 套件
ok=30 fail=0（旗标逻辑改动未伤 clone3）、o129
FAILS: 0、p6b6a 18/18。
干净构建 5,240,832 B，sha256
`76a1c78f9418160878e2e808fc705fea6a77ff4ce9b621d4152fee0170a63f9e`。

## 附带发现（非本步引入，记入差距清单）

探针初版 clone3 子进程用 exit(60) 退出，父进程
waitpid 永久挂起：case 60 对已登记的 lxthr 一律走
线程退出路径，主线程 exit 后进程不完成退出
（lx_child_exited 不被调用）。真实程序走 exit_group
不受影响（musl/glibc 的 exit/_exit 皆然），LTP 亦未
踩中。定性为 A-4 时代既有语义缺口，立条目
「exit(60) 主线程语义：最后线程退出应完成进程退出」
待后续处理；本步探针改用 exit_group 后全过。
