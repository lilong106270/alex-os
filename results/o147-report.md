# o147 — P9 第三步：原生服务管理器 svc（2026-11-06）

盘点＋设计在 ~/workspace/.scratch-o61/o147-inventory.md。
盘点结论：系统此前没有任何服务管理——kernel_main 只
建 shell＋beat 两条线程，LX 程序全靠人手 lxrun 或桌面
点开；日志地基（o95 内核 syslog 汇）已有，缺的是
"服务"本身。

## 实现

- src/svc.c（新文件，进 build.py 清单）＋src/svc.h：
  配置 /etc/services.txt（`name ; cmdline ; policy`，
  policy ∈ never|on-failure|always，# 注释）。
  管理线程开机等文件系统就绪后加载，监督循环 50
  ticks 一轮；每服务一条 waiter 线程阻塞 process_wait
  汇报退出；重启冷却 200 ticks（≈2 秒）防热循环；
  生命周期打串口 [SVC] start/exit/spawn-fail/loaded。
  spawn 失败置 want_run=false（不热重试，运维显式
  start），ush 新增 `svc` 命令（状态表＋start/stop/
  restart，经 svc_status_text/svc_control）。

## 路上修的两个真问题

1. **等待所有权（通用修复，process.c）**：svc 的第一版
   里 waiter 永远拿不到退出码（恒 -1）。定罪：父less
   进程退出时一律登记孤儿表，ush shell_poll 驱动的
   process_reap_detached 会抢先 sched_collect 掉僵尸
   主线程并丢弃退出码。lxrun 从未踩中，只因回收者与
   等待者是同一条 shell 线程；任何独立监督线程必输
   这场竞态。修复：spawn 时（spawn_src 释放子线程
   之前、零窗口）登记 wait-ownership，回收扫掠跳过
   owned 僵尸；所有者 collect 后 disown。入口
   process_spawn_linux_path_owned＋process_wait_disown
   （单 spawner 契约，svc 管理线程独占 spawn）。
2. **svc 状态机自堵＋重启语义**：第一版 svc_start 的
   state==1 守卫把冷却后重启堵死；第二版管理循环把
   "已停止（state 0）"误读为"待启动"，on-failure
   服务在 exit 0 后被无限拉起（17 次）。修复：加
   kick 一次性启动意图位——配置加载与 svc start/
   restart 置位、spawn 消费；监督重启只走 waiter 的
   cooldown 通道。顺带把条目全部字段显式初始化
   （.bss 不清零的既定纪律）。

## 验收

测试盘预置两服务（maker 写 /etc/services.txt）：
sleeper（长跑、写存活标记）、flaky（计数文件驱动，
前两次 exit 3、第三次 exit 0，policy=on-failure）。
qemu_o147_test.py：串口故事完整（loaded count=2、
sleeper 启动、flaky exit 3 ×2 各带重启、exit 0 后
停住），**flaky 恰好启动 3 次**；事后 p175 检查
/svc-count==3、sleeper 存活标记在，2/2 PASS。
回归：mousetab 3/3、o87 8/8、o144 FAILS: 0、
o145 FAILS: 0、o146 FAILS: 0、p6b6a 18/18（首链
被 VM 换代杀，凭检查点裁决＋换代后按纪律补 dev 库
与探针库后续跑完成）。
干净构建 5,252,608 B，sha256 `ee1d7def50adb785...`
（以盘上 build 为准）。

## 边界

- 管辖对象是 LX 程序；原生应用（桌面/AI 等）不在
  svc 内。无依赖序、无资源限额（cgroup 在差距
  清单）、无 socket 激活；改配置需重启生效（无
  reload）。ush svc 命令的交互路径（stop/start 的
  屏幕回显）未做客机点按验收——其内核侧 svc_control
  与本次验收的自动监督共用同一状态机，串口故事已
  覆盖 start/stop 语义的等价路径（策略重启＋kick），
  交互点按留下次顺手验。
