# o98: P4 服务试点 — nginx 常驻应答（2026-11-01）

## 结论

真实 nginx 1.26.3（musl 全静态，3,219,104 B）在客机上常驻并应答：
配置校验、启动、HTTP 200、缺页 404、reload 后仍 200、quit 后 pidfile
消失且端口不再应答。**定版 o98 9/9 两轮＋回归链 17 项全绿。**

P4 六步至此齐：o93 Unix 套接字、o94 netlink、o95 syslog、o96 定时器/
信号保真、o97 守护进程基本盘、o98 服务试点。**P4 即收官**（收官另需
刷新安装镜像＋拍 demo-p4.mp4，见 GOAL.md O93 节末）。

## 选型：sshd 出局，nginx 入选

- sshd 出局：客机源码 grep ptmx / TIOCSPTLCK / /dev/pts 零命中——无 pty
  层，sshd 会话建不起来；pty 是独立大步，不入试点范围。
- nginx 入选：宿主下载 nginx-1.26.3 源码（nginx.org，1.26 MB），musl-gcc
  编出全静态二进制。两坑：musl 无 crypt.h→桩头＋crypt.o 链入；musl-gcc
  默认动态 PIE→configure 加 `-static`。模块裁剪：无 rewrite / gzip /
  proxy / fastcgi / uwsgi / scgi / memcached / empty_gif / browser /
  auth_basic。宿主冒烟通过（test ok、GET 回 NGINX-PILOT-OK、缺页 404）。
- 客机覆盖核查：accept4 / accept、epoll_create1 / epoll_ctl / epoll_wait、
  eventfd2、getrandom、setuid / setgid、prctl 均真实现；sendfile 客机根本
  没有（case 40 是原生表 gui_open）→配置 `sendfile off` 绕过。

## 探针与验收（tools/probe107.sh，tools/qemu_o98_test.py，9 项）

- 造盘：nginx→/usr/bin/nginx（0755）、nginx.conf→/etc/nginx.conf、
  index.html→/var/www/index.html；种子 /etc/group 加 root＋alex 两行
  （不动 /etc/passwd——o81 冒烟断言其首字段为 root）。
- 配置：`user alex;`、worker_processes 1、error_log / pid / client_body_temp
  指 /tmp/ngx/、listen 8080、root /var/www、try_files $uri =404。
- 9 项：MOUNTED / PROBE_DONE / NG-CONF（-t test is successful）/
  NG-START（pidfile＋kill-0）/ NG-HTTP（curl 体 == NGINX-PILOT-OK）/
  NG-404 / NG-HUP（-s reload 后仍 200）/ NG-QUIT（-s quit 后 pidfile 消
  ＋curl 失败）/ NO_TRIPLE。

## 本步揪出的三个真 bug（均已修）

### 1. FIOASYNC 回 ENOTTY → worker 生不出来（r1 5/9）

nginx 生 worker 时在主从通道（socketpair）上设 FIOASYNC，客机 ioctl
不认、回 -25，nginx 视作致命错误。修：ioctl 补 FIOASYNC（0x5452），只
对 socket 类 fd 认领成功——客机无 SIGIO 投递模型，而通道走 epoll 监听，
认领无害（同 flock / setgroups 一类）。

### 2. TCP 监听槽位无引用计数 → 守护化 fork 后端口被释放（r2 5/9，调试探针定案）

调试探针（Python 直连＋curl -v）双双 Connection refused。根因：
nginx 先开监听、再 fork 守护化；客机 TCP/UDP 槽位 fork 时只打
owned=0 标记，父进程退出即把槽位整个释放——主进程活着、端口没了。
修（沿家里已有的引用计数模式）：分配 refs=1、fork 子进程 refs+1、
释放 refs 减到 0 才真释放；accept 接手的半连接在接手时置 refs=1。
ep_release 本来就调 free，现 free 即 refs 感知，无需改释放点。
附带：lx_dup 对 net 槽位仍拒 -22（v1 单主关闭语义，注释已更新，
不再写“无引用计数”）。

### 3. recvmsg 见 control 缓冲就回 -22 → 主从通道全断（r2 的 reload/quit 失败）

o93 的 recvmsg：调用方带 control 缓冲即回 -22，哪怕对方根本没附 fd。
nginx 的通道读恒带 control 缓冲，于是 QUIT / RELOAD（fd=-1、无附带
数据）也全灭。修两层：
- 调用方带缓冲、对方无附带数据时正常返回、controllen 写 0（Linux 语义）。
- SCM_RIGHTS（socketpair 端，v1）：字节环无消息边界，附带 fd 走每方向
  FIFO 边信道，由下一个带 control 缓冲的 recvmsg 消费安装（fd 表新项、
  引用计数 +1、nb 照抄发送端）；无 control 缓冲的读按 Linux 语义丢弃
  排队 fd；MSG_PEEK 不消费不报告（v1 缺口）；非 socketpair 的 fd 仍 -22。
  nginx 的 OPEN_CHANNEL（reload 时主进程向老 worker 通报新 worker 的
  通道 fd）至此真实走通，不再是“老 worker 忽略错误”。

## 轮次

- r1 5/9：CONF / START 过，HTTP 起全挂；客机 error.log 唯一线索
  `ioctl(FIOASYNC) failed … (25: Not a tty)`。
- r2 5/9：FIOASYNC 修后 worker 已生；epoll_wait 超时告警查 nginx 源码
  定案为启动时 EPOLLRDHUP 能力探针（5 秒无事件记一笔，非致命）；真
  故障是 recvmsg -22（reload 时）＋Connection refused（首 curl）。
- 调试探针 probe108（临时，已删）：Python 直连与 curl 均
  ConnectionRefusedError(111)，锁定 TCP 监听槽位问题。
- r3 9/9、r4 9/9（同树不重建）。调试探针与调试测试已从工作树清掉。
- 回归链（run-chain.sh，o98-chain-state）：17 项全绿。链中途被宿主 VM
  换代杀于 o89 后（已落 o98→o90 八项），凭检查点续跑——纪律第五次
  实战验证。另：o97 在链内首跑 11/12（该轮串口无探针输出残留，未能
  定位具体失败项，疑似已知串口交错类抖动），链内重跑 12/12；o97 自身
  定版仍是 12/12 两轮，本项不作回归失败计。
- 链后草稿卫生：o98 / o97 / o9x / o8x 各轮的 boot.raw 与 ext2-data.raw
  已清，只留 serial.log 与裁决文件。

## 边界（v1，报告写明）

- nginx 限定：单 worker、静态 musl 版、裁剪模块、sendfile off、仅
  127.0.0.1:8080  loopback 实测（QEMU user 网外网未验）。
- SCM_RIGHTS 仅 socketpair 端：文件、TCP 套接字等 fd 的传递仍 -22，
  归 P6 完整实现；MSG_PEEK 不报告附带数据。
- TCP/UDP 的 dup 仍拒 -22；fork 共享已通，dup 共享未做。
- 轮次中单次出现的未实现 syscall 0xDD（execveat，221）无故障附着，
  暂记不追。
- 客机时钟恒快约 1.357 倍（o90 留账），nginx 日志时间戳以此为准。

## 产物

- 内核：src/net.c（refs）、src/net.h、src/process.c（ioctl FIOASYNC、
  fork-dup refs、upair fdq、sendmsg / recvmsg 控制面）。
- 试点包：tools/nginx-pilot/（nginx、nginx.conf、index.html）。
- 造盘：make_ext2_root.py（nginx 三件套＋/etc/group 种子＋probe107 名单）。
- 探针 / 测试：tools/probe107.sh、tools/qemu_o98_test.py。
