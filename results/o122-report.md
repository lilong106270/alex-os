# o122 — P7 第三步（后半）：/proc、/sys 补全

2026-11-04 收官。验收探针 tools/probe150.c（/p150）客机全项
PASS；命名销项 **getpid01 由 BROK 转 TPASS**（o120 清单点名，
靠 /proc/sys/kernel/pid_max）；回归 o87 8/8、P6b-6b 12/12。

## /proc 新增（合成层 EP_SYNTH 扩展）
- 全局文件：cpuinfo（每在线 CPU 一节紧凑 stanza，按
  acpi_cpu_count 上限 8 节，受 1024B 合成缓冲约束）、
  filesystems、version、uptime（tick 换算，两位小数）、
  loadavg、stat（cpu 行＋btime）、net/dev（格式真、计数 0——
  net 层未留计数器）、sys/kernel/{pid_max=32768、hostname
  （与 uname nodename 同源）、osrelease（与 uname release
  同源）}。
- 目录树成形：/proc 根可列（固定名＋self/sys/net 子目录＋
  实时 pid 目录）、/proc/sys、/proc/sys/kernel、/proc/net
  均可 opendir/stat；合成目录机制由「仅 /proc/<pid> 四个
  文件名」泛化为 synth_dir_child 表驱动（getdents/fstat/
  stat/lseek 四处统一走 synth_is_dir）。

## /sys 最小骨架
- class/net/{eth0,lo}/{address,mtu,flags,operstate,type}：
  值与 o121 的 SIOC 回答同口径（MAC 取 net 层实时值；
  lo operstate=unknown、type=772 与真实 Linux 一致）。
- class/block/nvme0n1/{size（fs_part_sectors 新增：分区
  512B 扇区数）, removable, dev=259:0}。
- devices/system/cpu/online（按在线 CPU 数生成区间）。

## 边界（记名）
- /proc/self/fd 未做（动态 fd 目录，消费者主要是调试器与
  少数守护进程，后排）。
- /proc/net/dev 计数恒 0：net 层无 rx/tx 计数器，待网络侧
  补计数后接真值。
- 打开合成目录下文件走绝对路径表；openat 相对合成目录 fd
  仅 /proc/<pid> 支持（原有行为不变）。

## 下一步
o123：pty 层（devpts＋TIOCGPTN/TIOCSPTLCK，验收＝sshd 或
script(1)/OpenSSH 本地回话跑通其一）。
