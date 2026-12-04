# O52 报告 — Geph 系统集成（2026-10-25 收官）

## 结论

Geph 已从"命令行探路"变成系统功能：设置 → 网络页有 Geph 区（开关＋
状态＋账号密码表单），顶栏有状态点，开关即时生效不重启。凭据存
/GEPH.CFG（本机数据卷明文，与 /ACCOUNTS.TXT 同一诚实口径），串口
日志只记状态迁移、永不含凭据。

验收：官方 `tools/qemu_o52_test.py` **20/20 PASS**，全程走真实界面：
填凭据（两步表单、密码掩码）→ 拨开 → 客户端起来、SOCKS5 就绪、
顶栏点变绿（截图逐像素验色）→ 拨关 → 进程组以 143（128+SIGTERM）
干净退出 → 重启后凭据仍在、一键再启动。全量回归全绿（o10/o13/o15
首轮时序假阴性，单跑 16/16、10/10、10/10 裁定；宿主测试全 PASS；
探针 6/6）。o51 探针复跑 6/6。

o52 依赖外部产物 geph-stripped，与 o51 一样不并入 regress_o36.sh。

## 实现

- **src/geph.c / geph.h**：凭据存取（/GEPH.CFG 的 user=/pass=）＋
  监督器状态机（OFF/STARTING/ON/EXITED）。启动＝以
  `/GEPH.BIN connect --credential-cache /CACHE auth-password ...`
  生成 lx 进程（detached，process_spawn_linux_path）；ON 的判定是
  真的——net_tcp_any_listen(9909) 查到 SOCKS5 监听槽才算，不做
  假连接探测；geph_poll 挂在 wm_poll 的 1 Hz 节拍上收尸与探状态，
  状态变化才重绘。
- **process.c**：spawn_linux_path 从 process_run_linux_path 析出，
  新增 process_spawn_linux_path（只生成不等待）与
  process_kill_linux（按主 tid 终止整个 lx 进程组：先杀克隆线
  程，再关 fd 表，再杀主线程；属主仍用 process_wait 收尸）。
- **desktop.c**：网络页 Geph 区（开关行＋状态文字＋账号行＋
  "设置账号密码"按钮，走 prm 表单链 kind 9/10）；顶栏托盘在网络
  点左侧加 Geph 状态点（灰=关、金=启动中、绿=已连接、红=已退出）。
- **net.c**：net_tcp_any_listen(u16) 只读扫描监听槽。

## 本关修掉的真 bug（自找的）

process_kill_linux 第一版照搬 exit_group 的"清子线程 ctid"写法，
在**桌面线程的地址空间**里解引用子线程的用户指针——调用即内核
页故障（cr2 是 Geph 用户区地址）整机挂住，o52 首跑实锤。外部终
止与 exit_group 的根本区别：前者跑在外来 CR3 下，被害进程的用户
页根本没映射。修复：外部终止绝不解引用任何用户指针（ctid 清零
服务于 pthread join 的等待者，而等待者同在被终止之列，跳过安
全）；exit_group 在进程自身上下文里的做法不变。

另有一轮复跑白跑的教训：VM 换代后 musl-gcc 缺失、构建静默失败，
而构建命令接了管道把退出码吞了，测的仍是旧二进制——构建退出码
必须直接检查（已是既定纪律，仍栽了一次）。

## 诚实边界与下一步

- 本关用虚拟凭据（probe/probe）验通了机制全程；**真实 broker
  认证与 SOCKS5 真实流量未验**——需要用户在设置页填入真实 Geph
  账号密码后拨开开关验证（凭据不经助手之手）。
- /GEPH.BIN 须位于数据卷根目录（本关用 make_geph_disk.py 制盘；
  安装镜像刷新时应把二进制一并打包，那是部署环节的事）。
- /CACHE 凭据缓存目录仍须预建（FAT mkdir 不支持长名目录）。
- prm 表单可输入字符集有限（字母数字及 .-_@），含其它符号的密码
  暂时输不进去；需要时再扩表单字符集。
- 顶栏 Geph 点与网络点并列在托盘区，1024 宽下不与任务按钮冲突。
