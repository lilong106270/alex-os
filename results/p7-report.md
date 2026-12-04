# P7 阶段收官 — 数据安全 / 内核长尾（2026-11-05）

P7 = 四座山第①座：数据安全与内核长尾。组成 o119–o136
共 18 步，全部收官。全量回归 **49/49**（P7 收官链，中途
VM 换代多次打断、凭检查点断点续跑；另 ACPI S5 关机＋重启
单独跑 PASS，不入链计数）。演示视频 results/demo-p7.mp4
（2560×1440，80.0s，真屏实录：解锁→GTK 窗口点击/按键→
终端 p171 两遍全过→update 双槽状态→net 状态）。
更新包按新命名后缀 -P7（见末节）。

## 组成（各步报告在 results/）

- **o119**：ext2 数据安全基线，掉电注入 18/18。
- **o120**：LTP 全量扫描最终诚实计数（302 测：PASS 146 /
  FAIL 64 / BROK 65 / CONF 15 / TCONF 变体 5 / 看门狗杀 7），
  差距清单刷新版（见下节“长尾处置”）。
- **o121**：ioctl 保真。
- **o122**：/proc、/sys 补全（getpid01 的 pid_max 随此销）。
- **o123**：pty 层（＋o123b/o123c）。
- **o124**：大文件三级间接块。
- **o125**：HPET tick 校准。定案：PIT ch0 与 HPET timer0 共用
  GSI2，固件留 PIT 自由运行，每秒约 35.5 个多余脉冲被记成
  HPET 滴答；调度器重同步改为只认计数器折算。复验
  mono/host=1.0005。
- **o126**：clone3（30 项全过）。
- **o127**：时钟语义。非法 clock id 回 EINVAL（校验先于碰
  指针）；CPU 时间改接 uticks/kticks 真账；403/404 time64
  落地；另揪出真楔子：PROT_NONE 页作结果指针时旧代码在内
  核态写穿 fault、整机 halt，时钟路径已补 lx_buf_denied
  硬化（此即 o129 清扫的头）。
- **o128**：fcntl 锁族（fcntl05/12/13/27、fcntl33 完整租约
  打破协议、fcntl14 长跑、fcntl24/25/26/32、fcntl35）。
- **o129**：写穿硬化清扫（process.c 中 "o129: PROT_NONE"
  计数 148 处）。
- **o130**：超级块字段错位（incompat 读 sb+96，ro_compat
  在 sb+100）。
- **o131**：signalfd 口径（289 保持 sizemask==8；282 按
  flags 校验）。
- **o132**：rt_* size 校验位置（rt_sigaction/procmask 在
  r10，rt_sigsuspend 在 rsi）。
- **o133**：文件/memfd PROT_NONE 旧编码翻标记编码（binder
  保持排除，见长尾）。
- **o134**：SIGSEGV 投递槽上限（深度 4→16，先 unwind 陈旧
  帧）。
- **o135**：munmap 标记帧回收。
- **o136**：位图 first-fit 窄窗次要异常定性为观测假象、非
  缺陷，无内核改动（probe171 8 项全过）。

## 收官期主插曲：o90 的 0xF1 崩溃（定罪与修复）

收官链跑到 o90（客机 Debian Go 1.22.2）时，Go 探针连续
fault、cr2=0xF1，串口自 12:16 CST 起静默约 2.5 小时，
harness 空等 6 小时超时；更早一轮被换代杀掉的 o90 串口里
也有 34 行 F1——确定性复现，非偶发。

定罪（反汇编＋三轮插桩，均已回滚）：崩溃 rip 在 Go 的
sigaltstack 包装器——syscall 131 返回错误即 `movl $0xf1,0xf1`
自杀。根因是 mmap 从不注销被新映射覆盖的保留区：Go 先
mmap 64MB PROT_NONE 惰性保留区，再 MAP_FIXED 把前 4MB 变
RW；陈旧的 rsv_prot=0 条目继续盖住活 RW 页，而
lx_buf_denied 是 rsv 优先判定，于是把 g0 栈上的 stack_t
出参误判为 PROT_NONE，sigaltstack 回 EFAULT，Go 自杀。
不是 munmap 回归，不是 rsv 表满。

修复（o90fix，已落盘）：mmap 在新映射安装前，先
lx_rsv_split 于两端、再删除被完全覆盖的 rsv 条目（与
mprotect/munmap 同款 split-then-remove 纪律）。验证轮与
收官链重跑：o90 **6/6 PASS**，串口 0 次 F1。
新增不变量：mmap 安装新映射前必须注销被覆盖的 rsv 条目，
否则陈旧 rsv_prot 会盖住活页。lx_rsv_split 表满（512）时
静默不切分的隐患仍在，未触发过，记名待查。

## 收官链裁决（49/49 的构成，如实记录）

链 = 标准 31 项（dhcp、mousetab、netcfg、o81–o89、
o93–o100、o102、o106、o107、o110、o111h、p6b6a/6b/6c、
o101、o91、o90）＋ P7 各步 18 项。

- 首轮 9 项 rc=1（o121–o128p159）：根因是探针 bin 缺失——
  rebuild-probes.sh 的拷贝清单只到 p146，p147–p163 编了
  却没拷进 /tmp，而 make_ext2_root 的钩子缺失静默跳过。
  清单已修为覆盖全部现存数字探针，重跑后全过。**非内核
  问题。**
- 12 项为手工落标（rc=0 但 harness 不打印
  `RESULT: x/x PASS` 行，链的落标规则认不出）：o125
  （串口 P155 PASS，mono/host=1.0005）、o126（PASS
  ok=30 fail=0）、o127（见下）、o128p159（P159 DONE，
  exit 0）、o129–o136narrow 8 项（P164/P166/P167/P168/
  P169/P170/P171 均为 DONE fails=0，o130 为 O130 PASS）。
  每项的 .pass 文件内均注明了串口证据。
- o127 首轮 FAIL 是 harness 计数写错：它等 2 个、3 个
  Summary 块，但这版 LTP 只产出 1 个（02，10 TPASS）
  和 1 个（01，两个变体合一，16 TPASS），与宿主基线
  一致（o127 报告已写明）。按报告口径改了 harness
  后重跑 **PASS**（72 秒）。
- o90/o91 压尾：o91 6/6、o90 6/6（o90fix 后）。

## 演示视频注记

demo-p7.mp4 第二录为交付版（第一录 p171 段空等 180 秒，
已废弃）。第二录经逐帧核对：GHELLO 窗口展示/点击/按键、
p171 两遍全过（P171 DONE fails=0，8 项 PASS 行在屏）、
update（cur=A pend=-）、net（up, ip 10.0.2.15，dhcp/auto）
均在屏。片中有两处 "command not found" 的打字残行——
PS/2 sendkey 打字会丢/错键（首键常变形成 "7lxrun"，
中段丢键成 "lxrun /u"），是测试工装的已知抖动，非系统
缺陷；同一原因还逼出 demo 脚本的一处误判：它曾拿
"[LX] interp loaded" 当加载判据，而静态探针根本不打印
这行——已改为以探针自己的首行输出（"P171 "）为准。
教训已记入 AGENTS.md。

## o120 差距清单剩余长尾的处置口径

**以下全部留作后续长尾清单，不假装已清。** 本阶段未做
新的 LTP 全量重扫；各步验收只覆盖各自的探针与回归项。

已销（本阶段内逐项验收）：ioctl、/proc 与 /sys 缺项
（含 getpid01）、pty、大文件三级间接块、HPET 校准、
clone3、clock_gettime02 两宗、fcntl 锁族主体、写穿硬化
148 处、sb 字段、signalfd、rt_* size、文件/memfd
PROT_NONE 翻标记、SIGSEGV 投递槽、munmap 标记回收。

留作后续长尾（按 o120 清单原归属）：

- **权限与属主执法整簇**：LX 层基本不查 euid/目录权限
  （含 ETXTBSY：执行中文件可写）。
- **路径内部缓冲 128 上限**（ELOOP 与真 EFAULT 不分）。
- **FIFO 阻塞 open**（现为不阻塞近似）。
- **pidfd（434）仍无**。
- **时钟同族余项**：leapsec01、clock_gettime04。
- **信号/睡眠细节余项**：nanosleep EINTR 唤醒、kill 族等。
- **mmap 族余项**：guard/对齐/FIXED 细节、munmap03/04 等。
- **binder mmap 的 PROT_NONE 旧编码**（o133 排除项，随
  安卓线）。
- **设备测试基建簇**（约 33 测需 LTP_DEV＋第二块盘＋宾客
  mkfs＋mount(2)；mount tmpfs 现 ENOSYS）。
- **fork 共享页帧孤儿泄漏**（有界，真引用计数留内存专题）。
- **fork09 框架超时未定案**（疑 TCG 慢速）。
- **o90fix 遗留**：lx_rsv_split 表满（512）静默不切分。
- o120 tally 的其余 FAIL/BROK 项（未逐项复核的，仍按
  o120 计数为准，不另报新数）。

## 交付物

- 在线更新包：`results/AlexOS-6.9-P7-update/`（KERNEL.EFI
  ＋ UPDATE.TXT，ver=6.9-P7）与
  `results/AlexOS-6.9-P7-update.tar.gz`。
  KERNEL.EFI = o90fix 后最终构建（5,202,432 B）：
  sha256 `71df3654ceff93dbbea5edc99a2508ca92b80990bc0bd236cf9009912f155962`。
  tar.gz sha256
  `ad2f7ecadf4c666c44648a17040f834fe78d29d01e5e8eab6caa6892420d4099`。
- 安装镜像：`results/AlexOS-6.9-P7-install.img`
  （469,762,048 B，双分区，已用安装器自身流程重做，
  覆盖掉此前 136,314,880 B 的错版）与
  `AlexOS-6.9-P7-install.img.gz`（5,201,447 B）。
  img sha256
  `489288ae8092cb21438d1d3b97f211f76789be32218bbd3d5ade92bf046cb72d`；
  gz sha256
  `b18458911f72436e47a8dfd8ac06982a2c0fd22c627c32371ca3602a6547b371`。
  独立启动核查 PASS（镜像副本单独启动：ext2 挂载成功，
  storagetest PASS，无三重故障）。
- 演示视频：`results/demo-p7.mp4`（80.0s，2560×1440，
  1,115,311 B）。

## 下一步

P7 收官。按 2026-11-05 长期授权，收官后不等发令直接
开 **P8（o137）**：硬件驱动广度。首项定为 virtio 现代
协商层＋virtio-net（NAS 虚拟机被迫换 E1000 的根因），
随后 virtio-input、EHCI HID 中断传输、UHCI、USB hub
类＋CDC-ACM、SDHCI/eMMC。NAS 实机与 Chromebook 复测仍
等系统完全成型后统一测。
