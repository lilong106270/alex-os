# o121 — P7 第三步（前半）：ioctl 保真

2026-11-04 收官。验收探针 tools/probe149.c（/p149），harness
tools/qemu_o121_test.py：**客机全项 PASS（fails=0）**；回归抽查
o100 17/17、o87 8/8、P6b-6b（GTK）12/12。

## 落地内容（LX ioctl，src/process.c case 16）

此前除 binder/memfd 专用口与少数 tty 项外，ioctl 一律 ENOTTY。
本步补：

- **SIOC 接口族（sockets only）**：SIOCGIFCONF 枚举 lo＋eth0；
  按名查询 SIOCGIFADDR / SIOCGIFBRDADDR / SIOCGIFNETMASK /
  SIOCGIFFLAGS / SIOCGIFHWADDR / SIOCGIFMTU / SIOCGIFINDEX，
  值取 net 层实时状态（net_my_ip / net_netmask / net_my_mac，
  与既有 netlink 接口表同口径）；未知网卡名 ENODEV；
  非 socket fd ENOTTY。ifconfig 类工具自此可读到真实接口表。
- **终端尺寸成对**：TIOCSWINSZ 存每进程尺寸，TIOCGWINSZ 回读
  （默认 80×24）；TIOCGWINSZ 收紧为 tty-only（此前任何 fd 都
  回 80×24）。附 TIOCOUTQ（恒 0，控制台无待发队列）。
- **termios 回读**：TCSETS/W/F 存 36B blob（每进程，fork 继承），
  TCGETS 优先回读所存值（此前 accept-and-forget：设了 raw 模式
  读回 cooked 值）。行规程本身仍未建模（键盘层仍 cooked），
  属 pty 步（o123）范围。
- **FIOCLEX / FIONCLEX**：直接操作 ep 的 cx 标志（与 exec 的
  close-on-exec 同一字段）。
- **SIOCATMARK**（TCP）：恒 0（无紧急数据标记）。

## 有意不做（记名挂账）
- 块设备 ioctl（BLKGETSIZE64 等）：LX 侧不存在块设备 fd 可
  服务，与 LTP_DEV 测试基建（需 /dev 节点＋第二块盘）一并排。
- TIOCGPTN / TIOCSPTLCK 等 pty 口：o123 pty 层一并做。
- SIOC 的写侧（SIOCSIFADDR 等改地址）：ush `net set` 已是既定
  入口，ioctl 写侧无消费者，不做。

## 下一步
o122：/proc、/sys 补全（o120 清单点名：cpuinfo、mounts、
filesystems、sys/kernel 子项含 pid_max——getpid01 随此销；
/sys 最小骨架 class/block、net、devices）。
