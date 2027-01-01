# Alex OS 进度（自动同步自 hunt 检查点尾部，2027-01-01）

**背景**：定版 P11-fix29＝s93（EFI c099bd95b5996b4a）；①确认实捕累计 221 例（至 s264）。s264 整轮门禁环境前置四轮后 PASS、val 59/60、chain 七项全过、o215 均值 56.5、o177 17/17，G-B o153 run3 kill=1 违反全零口径未封。本轮新池整轮重跑，不合并旧证据放行、双结果均记。directed G-A 降监测（§116 用户授权）不变。宿主网络不动、Realtek 不绑。
**候选形态**：s265prod＝s262prod EFI e5bbaff3a9e456bd（8,055,808B，s257prod 链＋iwl9560_face 双 CPU 全节加载面；s246 kill 持锁释放修复、s256 r8169 保全、s237 net_rx_lock 身份修复均在内，s263/s264 纯仪器/门禁不入、无产品变更）。纯度：F68SERREL/F67ESCX/F69REL/F75EOI 在场，F68RES/F68INJ/F67CAR/F76FRZ 缺席。
**挂账（封版说明如实写）**：①慢进展冻结确认实捕累计 221 例（创造子整体未定罪，挂账监测）；驻留释放不完整；aw16 洗清保留；蓝牙 HCI 事件不回；9560 ucode alive/scan/WPA2 未达成；r8169 RX 不交付（DHCP/ping 未达成）；首个 RF 创造子未定罪；跨 CPU switch 楔恢复未实现；halt 单列；#16 并入 hunt；SBX 降级块状、DAC 2× 拉伸、Gmail 登录收发差距；P7 多数面未实机验；Chromebook 3 实机批待用户有空勿催。
**封版门（任一不过停轮不封、不改判据、不合并旧证据，口径沿 §116.0/§291.0）**：环境前置（QEMU 空闲、端口 18443/18099/21501/21502 空、s265 哈希＋纯度如上、fix29 同日对照 o163 9/9＋o153 3/3＋o182 17/17，对照红停轮修环境整轮重来双记）；G-B o153 三跑各 3/3、halt/wedge/kill 全零（wedge 恢复通过如实记）；G-C run-chain 七项（o163→o164→o157→o181→o182→o153→o215，独立状态目录 s265-chain-state、CHAIN_EXTRA_TOOLS 必带，o164/o157/o181 全 PASS，o163/o182 链内红复跑一次须全 PASS，链内 o153 计 G-B 池、链内 o215 计 G-D⑤ run1）；G-D val 4 boot（s63 dwell90）＋o215 补跑 4 boot（s63 dwell45，分 boot 独立帽 1,500 秒/boot、分数固定分母 /60）：①discard/serial 泄漏全机停滞＝0；②halt ≤2 boot 且每例 halt 后 ≥2 行 [F64HB] tick 严格递增（零 halt 以计数判过）；③wedge 未恢复＝0、kern kill ≤2 boot、ESC＝0；④val 浏览器 open ≥2/4；⑤o215 两跑均值 ≥55 且单跑 ≥45。①冻结签名监测并入全部长 boot（wedge+TCP=0 或 navfail+HB 冻结或 [NETRX] spin 锁泄漏命中停轮计 FAIL，221 起如实增记）。o177 install 验证不可省（口径 ≥15/17，2 红已知 bundle 漂移 test 侧）。中途硬红（val ESC>0 或 halt≥3 boot；chain o164/o157/o181 红或链内 o153 非 3/3；①命中；o215 run1 使均值线数学不可能；o177 非 ≥15/17 且非已知漂移）停轮判 FAIL 不烧余项。执行序：环境前置→val→chain→复跑（如需）→o153 补跑×2→o215 补跑→o177。串口存档 results/o152-fix30s265/，.done 断点续跑，每跑清大盘暂存只留 serial.log，未封版前 build EFI 还原 fix27。driver s265-driver.sh（由 s262-driver.sh 派生、diff 仅阶段名/状态/证据目录/EFI 名）。
**封版交付（全过才执行）**：定版 P11-fix30＝s265prod，三件套 results/（AlexOS-6.9-P11-fix30-install.img/.gz/update.tar.gz，签名槽偏移重推导＋o177 install 验证，UPDATE.TXT ver=6.9-P11-fix30），系统镜像上传 Drive「Alex OS 镜像」并回读核验，GitHub sync-repos.sh，演示 demo-s265.mp4（30–90 秒真屏实录）同步 demos/，检查点同步备用机核 sha。任一门 FAIL：停轮如实记未封，fix29 仍定版，三件套不打包，演示仍录，build EFI 还原 fix27（07f59b6d5fc19252）。
**纪律**：守卫 (b) sw_inflight 不撤、streak 强清不门控；不动宿主网络/服务/游戏存档，Realtek 不绑，geph5 绝不停；KVM 备用机独占 ControlMaster；单 boot 单例不定罪；串口撕裂行多 boot 交叉；静默死亡记未裁决；杀 QEMU 按 PID 禁 pkill -f。
### §294.1 裁决（2027-01-01 收官）：pre 对照全过、val 59/60、chain o157 1/4 硬红停轮，未封 fix30，fix29 仍定版，①累计 222
**候选**：s265prod EFI e5bbaff3a9e456bd（8,055,808B，§294.0 形态，纯度核过）。
**环境前置 PASS（一轮）**：fix29 对照 o163 9/9、o153 3/3、o182 17/17，对照串口 halt/wedge/kill/esc/spin 全零。
**G-D val（s63 dwell90）**：boot1 13/13、boot2 16/16、boot3 14/14、boot4 16/17，合计 59/60，navfail 全程 0，浏览器 open 4/4 过④，esc_total=0、halt_boots=0、wedge/spin 全零；boot4 kill=2（同一 boot，kern kill ≤2 boot 内）、discard=1 且 tcp=2683 有后续进展，过①②③口径、不计①。
**G-C chain 硬红 FAIL**：o163 9/9、o164 12/12、o157 1/4、o181 11/11、o182 16/17（harness halt signatures=1）、o153 3/3、o215 run1 60/60。o157 红属 §294.0 中途硬红（o164/o157/o181 红），按预登记停轮不烧余项：rest 未跑（o182 复跑、o153 run2/3、o215 r2、o177 均未执行），G-B 仅链内一跑 3/3（halt/wedge/kill 全零）未齐三跑，G-D⑤ 仅 run1 60/60 未齐两跑，o177 未验。chain 其余串口 wedge/kill/esc/spin 全零，链内 o215 四 boot halt/wedge/kill/esc/discard/spin 全零。
**①计数 +1，累计 221→222**：o157 boot READY/unlock 后 browser open=False、D1/D2/X1 nav 全 False、beacon 全 None，串口 [F45BAD] fa=5 tid=55 bad=0x11 rip/cs/fl/rsp/ss 全零＋[F45STUB] 风暴，[F64HB] 末 tick=41C 后停——navfail+HB 冻结签名命中，计①一例；创造子未定罪，单例不硬凑修复。
**未封 P11-fix30，fix29 仍定版**；三件套未打包未传 Drive。build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，宿主网络未动、Realtek 未绑。
**演示**：demo-s265.mp4 235,600B、69 秒真屏实录（READY/unlock True，省略门禁 chain 段以串口/harness 为准，sha256 c5c25cc372b06fbc）回传本机 results/ 并哈希核对一致，同步 GitHub demos/。证据备用机 results/o152-fix30s265/（45 文件含 pre/val/chain 七项串口与 harness、demo）。
**下一步候选**：猎① o157 browser-open/F45 面（本轮形态）／整轮门禁再重跑封 fix30（新池）／9560 alive 续猎／r8169 RX 续猎（夜窗）。

## §295 阶段二百六十六：猎① o157 browser-open/F45 面（s265 ①+1，自动衔接）
### §295.0 预登记（落盘后不事后改）
**背景**：fix29 定版，①确认实捕累计 222 例（至 s265）。s265 chain o157 1/4：READY/unlock 后 browser open=False、nav 全 False、beacon 全 None，串口 [F45BAD] fa=5 tid=55 bad=0x11 rip/cs/fl/rsp/ss 全零＋[F45STUB] 风暴、[F64HB] 末 tick=41C 后停，navfail+HB 冻结计①。宿主网络不动、Realtek 不绑、geph5 不停。已证伪勿重试 ap1/serial_unlock/swclr/H2/H3；sw_inflight 不撤、streak 强清不门控。
**仪器（verify-only）**：s263diag 形态＋patch_s266diag.py 注入 sched.c park_slot_repair：f45_tail_sanity 前若 dst[17]==0||dst[18]==0 打印 [S266] zerotail tid/nd/first/dst15/17/18/19/21/saved17/18/21。判读：saved 尾亦零→saved[] 本身被写零/未初始化（创造子在 save/park 段）；saved 健康而 dst 零且 nd>0→park_tmp 镜像段；nd=0 且 saved 健康 dst 零不可能（镜像已修）出现即仪器/竞态证据。健康 boot 零现为仪器活（另以 [S263]/[S258] 齐现佐证）。扰动池不计样本存 attempt。
**样本与判据**：diag 池 o157 上限 6 跑＋o215 上限 2 跑＋o153 上限 6 跑（.done 断点续跑，每跑清大盘只留 serial.log，证据 results/o152-fix29s266/），o177 17/17 口径。捕获定义沿 s265（browser-open/nav 未达或 F45BAD/zerotail 或 halt/wedge/nav 停滞同 boot），①命中增记（222 起）；捕获≥2 同形态→卡点层定罪，单例＋源码机制链闭合→假设成立，0 捕获如实记率不硬凑。修复仅定罪后最小修复。ESC 硬红停轮。演示 demo-s266.mp4 同步 GitHub demos/，省略项注明，未封版 build EFI 还原 fix27。
**纪律**：不动宿主网络/服务/存档，geph5 绝不停；KVM 备用机独占 ControlMaster；补丁逐锚点 assert＋grep；杀 QEMU 按 PID 禁 pkill -f。
### §295.1 裁决（2027-01-01 收官）：zerotail 捕获 1 例 saved 尾亦零、o157 形态未复现、捕获停滞 3 例、创造子未定罪，①累计 225
**池**（s266diag EFI 002ce3adf1239967，8,072,704B；s263 形态＋[S266] zerotail）：o157 六跑 4/4×5＋3/4（run4 wedge=1/parkoff=6、dlp=4）；o215 r1 59/60、r2 48/59（boot3 dlp=0 早期停滞、boot2 wedge=1）；o153 run1–4/6 各 3/3、run5 1/3（browser open=False、nav 全 False、dlp=0）。o177 首跑 media disk 未现崩溃、复跑 17/17 双记。ESC/spin/kill 全池 0。
**仪器判读**：[S266] zerotail 全池 1 例（o153 run1，tid=56、nd=0、first=-1，串口撕裂但 saved 尾值全零段可见，F45BAD 零现、该跑 3/3）——按预登记判读 saved[] 本身尾零、创造子在 save/park 段，非 park_tmp 镜像段；单例未定罪。s265 o157 browser-open/F45BAD 形态本池未复现（o157 zerotail/F45BAD 全零）。[S263]/[S258] 健康 boot 齐现，仪器活；[S266] 留树。
**①计数 +3，累计 222→225**：o157 run4 wedge、o215 r2 boot3 早期停滞、o153 run5 navfail。创造子未定罪，不硬凑修复，①维持挂账。
**演示**：demo-s266.mp4 192,582B 真屏实录（unlock True，省略 9560/r8169 直通未绑定，验收以串口证据为准）回传本机 results/，同步 GitHub demos/。证据备用机 results/o152-fix29s266/；build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active，宿主网络未动、Realtek 未绑。未封版，fix29 仍定版。
**下一步候选**：整轮门禁再重跑封 fix30（新池）／猎① zerotail save/park 段续池（[S266] 在树）／9560 alive 续猎／r8169 RX 续猎（夜窗）。

## §296 阶段二百六十七：整轮门禁封 fix30 新池（自动衔接）
### §296.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93（EFI c099bd95b5996b4a）；①确认实捕累计 225 例（至 s266）。s265 整轮门禁 val 59/60、chain o157 1/4 硬红停轮未封；s266 猎① zerotail 捕获 1 例、停滞 3 例、创造子未定罪。本轮新池整轮重跑，不合并旧证据放行、双结果均记。directed G-A 降监测（§116 用户授权）不变。宿主网络不动、Realtek 不绑、geph5 不停。
**候选形态**：s267prod＝s265prod EFI e5bbaff3a9e456bd（8,055,808B，s257prod 链＋iwl9560_face 双 CPU 全节加载面；s246 kill 持锁释放修复、s256 r8169 保全、s237 net_rx_lock 身份修复均在内，s266 纯仪器不入、无产品变更）。纯度：F68SERREL/F67ESCX/F69REL/F75EOI 在场，F68RES/F68INJ/F67CAR/F76FRZ 缺席。
**挂账（封版说明如实写）**：①慢进展冻结确认实捕累计 225 例（创造子整体未定罪，挂账监测）；驻留释放不完整；aw16 洗清保留；蓝牙 HCI 事件不回；9560 ucode alive/scan/WPA2 未达成；r8169 RX 不交付（DHCP/ping 未达成）；首个 RF 创造子未定罪；跨 CPU switch 楔恢复未实现；halt 单列；#16 并入 hunt；SBX 降级块状、DAC 2× 拉伸、Gmail 登录收发差距；P7 多数面未实机验；Chromebook 3 实机批待用户有空勿催。
**封版门（任一不过停轮不封、不改判据、不合并旧证据，口径沿 §116.0/§294.0）**：环境前置（QEMU 空闲、端口 18443/18099/21501/21502 空、s267 哈希＋纯度如上、fix29 同日对照 o163 9/9＋o153 3/3＋o182 17/17，对照红停轮修环境整轮重来双记）；G-B o153 三跑各 3/3、halt/wedge/kill 全零（wedge 恢复通过如实记）；G-C run-chain 七项（o163→o164→o157→o181→o182→o153→o215，独立状态目录 s267-chain-state、CHAIN_EXTRA_TOOLS 必带，o164/o157/o181 全 PASS，o163/o182 链内红复跑一次须全 PASS，链内 o153 计 G-B 池、链内 o215 计 G-D⑤ run1）；G-D val 4 boot（s63 dwell90）＋o215 补跑 4 boot（s63 dwell45，分 boot 独立帽 1,500 秒/boot、分数固定分母 /60）：①discard/serial 泄漏全机停滞＝0；②halt ≤2 boot 且每例 halt 后 ≥2 行 [F64HB] tick 严格递增（零 halt 以计数判过）；③wedge 未恢复＝0、kern kill ≤2 boot、ESC＝0；④val 浏览器 open ≥2/4；⑤o215 两跑均值 ≥55 且单跑 ≥45。①冻结签名监测并入全部长 boot（wedge+TCP=0 或 navfail+HB 冻结或 [NETRX] spin 锁泄漏命中停轮计 FAIL，225 起如实增记）。o177 install 验证不可省（口径 ≥15/17，2 红已知 bundle 漂移 test 侧）。中途硬红（val ESC>0 或 halt≥3 boot；chain o164/o157/o181 红或链内 o153 非 3/3；①命中；o215 run1 使均值线数学不可能；o177 非 ≥15/17 且非已知漂移）停轮判 FAIL 不烧余项。执行序：环境前置→val→chain→复跑（如需）→o153 补跑×2→o215 补跑→o177。串口存档 results/o152-fix30s267/，.done 断点续跑，每跑清大盘暂存只留 serial.log，未封版前 build EFI 还原 fix27。driver s267-driver.sh（由 s265-driver.sh 派生、diff 仅阶段名/状态/证据目录/EFI 名）。
**封版交付（全过才执行）**：定版 P11-fix30＝s267prod，三件套 results/（AlexOS-6.9-P11-fix30-install.img/.gz/update.tar.gz，签名槽偏移重推导＋o177 install 验证，UPDATE.TXT ver=6.9-P11-fix30），系统镜像上传 Drive「Alex OS 镜像」并回读核验，GitHub sync-repos.sh，演示 demo-s267.mp4（30–90 秒真屏实录）同步 demos/，检查点同步备用机核 sha。任一门 FAIL：停轮如实记未封，fix29 仍定版，三件套不打包，演示仍录，build EFI 还原 fix27（07f59b6d5fc19252）。
**纪律**：守卫 (b) sw_inflight 不撤、streak 强清不门控；不动宿主网络/服务/游戏存档，Realtek 不绑，geph5 绝不停；KVM 备用机独占 ControlMaster；单 boot 单例不定罪；串口撕裂行多 boot 交叉；静默死亡记未裁决；杀 QEMU 按 PID 禁 pkill -f。
### §296.1 裁决（2027-01-01 收官）：pre 对照全过、val 60/60、chain o182 NO-RESULT＋o215 run1 43/57 硬红停轮，未封 fix30，fix29 仍定版，①累计 227
**候选**：s267prod EFI e5bbaff3a9e456bd（8,055,808B，§296.0 形态，纯度核过）。
**环境前置 PASS（一轮）**：fix29 对照 o163 9/9、o153 3/3、o182 17/17，对照串口 halt/wedge/kill/esc/spin 全零。
**G-D val（s63 dwell90）**：boot1 13/13、boot2 16/16、boot3 14/14、boot4 17/17，合计 60/60，navfail 全程 0，esc_total=0、halt_boots=0、kill/spin 全零；boot4 wedge=1 swclr=1 恢复、tcp=2683，过①②③口径、不计①。
**G-C chain 硬红 FAIL**：o163 9/9、o164 12/12、o157 4/4、o181 11/11（kill=1、discard=1）、o182 NO-RESULT-LINE（rc=1，wedge+tcp0 冻结签名）、o153 3/3（halt/wedge/kill 全零）、o215 run1 43/57（boot1 halt+wedge+tcp0、boot3 halt、boot2/4 健康）。o215 run1 43 使 G-D⑤ 均值线数学不可能（(43+60)/2=51.5<55 且单跑 <45），属 §296.0 中途硬红，停轮不烧余项：rest 未跑（o182 复跑、o153 run2/3、o215 r2、o177 均未执行），G-B 仅链内一跑未齐三跑，o177 未验。
**①计数 +2，累计 225→227**：chain o182 wedge+TCP=0、chain o215 boot1 wedge+TCP=0（halt 同 boot），冻结签名命中两例；创造子未定罪。
**未封 P11-fix30，fix29 仍定版**；三件套未打包未传 Drive。build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，宿主网络未动、Realtek 未绑。
**演示**：demo-s267.mp4 229,569B、68 秒真屏实录（unlock True，省略门禁 chain 段以串口/harness 为准，sha256 f41557e99a3eb347）回传本机 results/ 并哈希核对一致，同步 GitHub demos/。证据备用机 results/o152-fix30s267/（36+ 文件含 pre/val/chain 七项串口与 harness、demo）。
**下一步候选**：猎① zerotail save/park 段续池／整轮门禁再重跑封 fix30（新池）／9560 alive 续猎／r8169 RX 续猎（夜窗）。

## §297 阶段二百六十八：猎① zerotail save/park 续池（自动衔接）
### §297.0 预登记（落盘后不事后改）
**背景**：fix29 定版，①确认实捕累计 227 例（至 s267）。s266 zerotail 全池 1 例 saved 尾亦零、nd=0，指向 save/park 段、非 park_tmp 镜像段，单例未定罪；s267 整轮门禁 chain o182/o215 冻结签名 2 例硬红停轮未封 fix30。本轮续池猎 zerotail 创造子。宿主网络不动、Realtek 不绑、geph5 不停。已证伪勿重试 ap1/serial_unlock/swclr/H2/H3；sw_inflight 不撤、streak 强清不门控。
**仪器（verify-only）**：复用 s266diag EFI 002ce3adf1239967（8,072,704B，[S266] zerotail 在 park_slot_repair f45_tail_sanity 前，dst[17]==0||dst[18]==0 打印 tid/nd/first/d15/17/18/19/21/s17/18/21），无新产品变更。判读沿 §295.0：saved 尾亦零→save/park 段；saved 健康 dst 零 nd>0→park_tmp 镜像段；健康 boot zerotail 零现＋[S263]/[S258] 齐现为仪器活。
**样本与判据**：diag 池 o215 上限 2 跑＋o153 上限 6 跑（.done 断点续跑，每跑清大盘只留 serial.log，证据 results/o152-fix29s268/），o177 17/17 口径。捕获定义沿 s266（zerotail/F45BAD 或 browser-open/nav 未达或 halt/wedge/nav 停滞同 boot），①命中增记（227 起）；zerotail ≥2 同形态→卡点层定罪，单例＋源码机制链闭合→假设成立，0 捕获如实记率不硬凑。修复仅定罪后最小修复。ESC 硬红停轮。演示 demo-s268.mp4 同步 GitHub demos/，省略项注明，未封版 build EFI 还原 fix27。
**纪律**：不动宿主网络/服务/存档，geph5 绝不停；KVM 备用机独占 ControlMaster；杀 QEMU 按 PID 禁 pkill -f。
### §297.1 裁决（2027-01-01 收官）：zerotail 捕获 1 例 dst 全零 nd=1、停滞 3 例、创造子未定罪，①累计 230
**池**（s266diag EFI 002ce3adf1239967 复用）：o215 r1 rc=124（boot4 nav 停滞、dlp=0；boot1 wedge=1 swclr=1 恢复）、r2 rc=124（boot2 nav 停滞）；o153 六跑 3/3×5＋run3 1/3（wedge=1、browser open=False、dlp=0）；o177 17/17。ESC/spin/kill 全池 0，F45BAD 全池 0。
**仪器判读**：[S266] zerotail 全池 1 例（o215 r2 boot2，tid=0x54、nd=1、first=0x16，d15/17/18/19/21 全零，s17 非零前缀 000000002CF 后串口撕裂、s18/s21 未读到）——与 s266 例（nd=0、saved 尾亦零）形态不同：本例 dst 槽全零而 saved17 非零，按预登记指向 park_tmp 镜像/dst 槽段而非 saved 本身；两例形态不一致，创造子未定罪。健康 boot zerotail 零现、[S258] alive 齐现，仪器活。
**①计数 +3，累计 227→230**：o215 r1 boot4 nav 停滞、o215 r2 boot2 nav 停滞（zerotail 同 boot）、o153 run3 wedge/navfail。创造子未定罪，不硬凑修复，①维持挂账。
**演示**：demo-s268.mp4 200,808B 真屏实录（unlock True，省略 9560/r8169 直通未绑定，验收以串口证据为准）回传本机 results/，同步 GitHub demos/。证据备用机 results/o152-fix29s268/ 30+ 文件；build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active，宿主网络未动、Realtek 未绑。未封版，fix29 仍定版。
**下一步候选**：整轮门禁再重跑封 fix30（新池）／猎① zerotail 双形态续池（dst 全零 vs saved 尾零分离）／9560 alive 续猎／r8169 RX 续猎（夜窗）。

## §298 阶段二百六十九：整轮门禁封 fix30 新池（自动衔接）
### §298.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93（EFI c099bd95b5996b4a）；①确认实捕累计 230 例（至 s268）。s267 整轮门禁 chain o182/o215 冻结签名 2 例硬红停轮未封；s268 猎① zerotail 双形态各 1 例、停滞 3 例、创造子未定罪。本轮新池整轮重跑，不合并旧证据放行、双结果均记。directed G-A 降监测（§116 用户授权）不变。宿主网络不动、Realtek 不绑、geph5 不停。
**候选形态**：s269prod＝s267prod EFI e5bbaff3a9e456bd（8,055,808B，s257prod 链＋iwl9560_face 双 CPU 全节加载面；s246 kill 持锁释放修复、s256 r8169 保全、s237 net_rx_lock 身份修复均在内，s266/s268 纯仪器不入、无产品变更）。纯度：F68SERREL/F67ESCX/F69REL/F75EOI 在场，F68RES/F68INJ/F67CAR/F76FRZ 缺席。
**挂账（封版说明如实写）**：①慢进展冻结确认实捕累计 230 例（创造子整体未定罪，挂账监测）；驻留释放不完整；aw16 洗清保留；蓝牙 HCI 事件不回；9560 ucode alive/scan/WPA2 未达成；r8169 RX 不交付（DHCP/ping 未达成）；首个 RF 创造子未定罪；跨 CPU switch 楔恢复未实现；halt 单列；#16 并入 hunt；SBX 降级块状、DAC 2× 拉伸、Gmail 登录收发差距；P7 多数面未实机验；Chromebook 3 实机批待用户有空勿催。
**封版门（任一不过停轮不封、不改判据、不合并旧证据，口径沿 §116.0/§296.0）**：环境前置（QEMU 空闲、端口 18443/18099/21501/21502 空、s269 哈希＋纯度如上、fix29 同日对照 o163 9/9＋o153 3/3＋o182 17/17，对照红停轮修环境整轮重来双记）；G-B o153 三跑各 3/3、halt/wedge/kill 全零（wedge 恢复通过如实记）；G-C run-chain 七项（o163→o164→o157→o181→o182→o153→o215，独立状态目录 s269-chain-state、CHAIN_EXTRA_TOOLS 必带，o164/o157/o181 全 PASS，o163/o182 链内红复跑一次须全 PASS，链内 o153 计 G-B 池、链内 o215 计 G-D⑤ run1）；G-D val 4 boot（s63 dwell90）＋o215 补跑 4 boot（s63 dwell45，分 boot 独立帽 1,500 秒/boot、分数固定分母 /60）：①discard/serial 泄漏全机停滞＝0；②halt ≤2 boot 且每例 halt 后 ≥2 行 [F64HB] tick 严格递增（零 halt 以计数判过）；③wedge 未恢复＝0、kern kill ≤2 boot、ESC＝0；④val 浏览器 open ≥2/4；⑤o215 两跑均值 ≥55 且单跑 ≥45。①冻结签名监测并入全部长 boot（wedge+TCP=0 或 navfail+HB 冻结或 [NETRX] spin 锁泄漏命中停轮计 FAIL，230 起如实增记）。o177 install 验证不可省（口径 ≥15/17，2 红已知 bundle 漂移 test 侧）。中途硬红（val ESC>0 或 halt≥3 boot；chain o164/o157/o181 红或链内 o153 非 3/3；①命中；o215 run1 使均值线数学不可能；o177 非 ≥15/17 且非已知漂移）停轮判 FAIL 不烧余项。执行序：环境前置→val→chain→复跑（如需）→o153 补跑×2→o215 补跑→o177。串口存档 results/o152-fix30s269/，.done 断点续跑，每跑清大盘暂存只留 serial.log，未封版前 build EFI 还原 fix27。driver s269-driver.sh（由 s267-driver.sh 派生、diff 仅阶段名/状态/证据目录/EFI 名）。
**封版交付（全过才执行）**：定版 P11-fix30＝s269prod，三件套 results/（AlexOS-6.9-P11-fix30-install.img/.gz/update.tar.gz，签名槽偏移重推导＋o177 install 验证，UPDATE.TXT ver=6.9-P11-fix30），系统镜像上传 Drive「Alex OS 镜像」并回读核验，GitHub sync-repos.sh，演示 demo-s269.mp4（30–90 秒真屏实录）同步 demos/，检查点同步备用机核 sha。任一门 FAIL：停轮如实记未封，fix29 仍定版，三件套不打包，演示仍录，build EFI 还原 fix27（07f59b6d5fc19252）。
**纪律**：守卫 (b) sw_inflight 不撤、streak 强清不门控；不动宿主网络/服务/游戏存档，Realtek 不绑，geph5 绝不停；KVM 备用机独占 ControlMaster；单 boot 单例不定罪；串口撕裂行多 boot 交叉；静默死亡记未裁决；杀 QEMU 按 PID 禁 pkill -f。
### §298.1 裁决（2027-01-01 收官）：pre 对照全过、val 59/60、chain o181 8/11＋o215 boot4 nav 停滞硬红停轮，未封 fix30，fix29 仍定版，①累计 232
**候选**：s269prod EFI e5bbaff3a9e456bd（8,055,808B，§298.0 形态，纯度核过）。
**环境前置 PASS（一轮）**：fix29 对照 o163 9/9、o153 3/3、o182 17/17，对照串口 halt/wedge/kill/esc/spin 全零。
**G-D val（s63 dwell90）**：boot1 13/13、boot2 16/16、boot3 14/14、boot4 16/17，合计 59/60，navfail 全程 0，esc_total=0、halt_boots=0、wedge/kill/discard/spin 全零，tcp 全 boot >0，过①②③口径、不计①。
**G-C chain 硬红 FAIL**：o163 9/9、o164 12/12、o157 4/4、o181 8/11（boot2 nav /cookie-echo 与 /ls-read.html loaded=False、beacon none，nav 停滞）、o182 17/17（wedge=1 swclr=1 恢复、tcp=15）、o153 3/3（halt/wedge/kill 全零）、o215 run1 boot4 nav_about about:downloads 停滞 48 次重试无进展（wedge=1 swclr=1、discard=2、串口尾 fault 撕裂行），harness 47 分钟无 RESULT 按硬红停轮手动终止并存档。o181 非全 PASS 属 §298.0 中途硬红，rest 未跑（o153 run2/3、o215 r2、o177 均未执行），G-B 仅链内一跑未齐三跑，o177 未验。
**①计数 +2，累计 230→232**：chain o181 boot2 nav 停滞、chain o215 boot4 nav 停滞；创造子未定罪。
**未封 P11-fix30，fix29 仍定版**；三件套未打包未传 Drive。build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，宿主网络未动、Realtek 未绑。
**演示**：demo-s269.mp4 232,448B、67 秒真屏实录（unlock True，省略门禁 chain 段以串口/harness 为准，sha256 7553fcbe39c9391f）回传本机 results/ 并哈希核对一致，同步 GitHub demos/。证据备用机 results/o152-fix30s269/ 38 文件（含 pre/val/chain 串口与 harness、demo）。
**下一步候选**：猎① o181/o215 nav 停滞面续池／整轮门禁再重跑封 fix30（新池）／9560 alive 续猎／r8169 RX 续猎（夜窗）。

## §299 阶段二百七十：夜间 r8169 RX 续猎（防失联顺序）
### §299.0 预登记（落盘后不事后改）
**背景**：fix29 定版，①确认实捕累计 232 例（至 s269）。s242/s256 定罪 TX 通 RX 不交付：tcpdump 见客机 DHCP Request 上线＋路由器 Reply 广播回，客机 rxopts OWN 永不清除、IntrStatus 无 ROK、MPC=0；PHY 自协商 1G 达成。已试未解：TxEn-before-TxConfig、RxConfig E70F、MAR 全 FF、CPlusCmd 清零、IntrMask FFFF、不 ChipCmd reset、AN 重启、全保全（链路不起）、保全 TxConfig（TX OWN 不清，定罪 TxConfig 必须写 03000700）、保全 CPlus 0060/RxCfg CF0F/MAR、禁 EEE 广告。疑 8168H PHY firmware（rtl8168h-2）/EPHY/MAC OCP 配置序列缺失（VFIO FLR 清宿主配置），数据表转录口径已拍板（逻辑自写、守许可证）。
**防失联顺序（任一不满足不绑）**：①USB 口 enxec1ac3604139 IPv4 192.168.101.42 metric200、默认路由仍 enp1s0、经 USB TCP 通、geph5/tailscaled active；②自动回滚定时器挂次日 06:30、脚本未绑定干跑 ROLLBACK-OK；③绑 01:00.0 vfio-pci 直通 boot，绑定期间管理走 USB/Tailscale，.18 迁 USB 保 18822/服务；④验完当晚恢复：driver=r8169、enp1s0 UP .18、geph5 active、WG 通、ERP/黑色帝国 HTTP200、DNS 非 10.13.15.1、定时器撤销，不留绑定过夜、白天前解除。
**本轮变体（逐轮单变量，证据 attemptN，tcpdump USB 口 DHCP 双向）**：A 诊断转录——s270diag（s266diag 链＋r8169 [S270] 仪器：init 前后 MMIO 0x00-0xFF 与 PHY 0-31 转储，基线配置不变）与绑定前宿主 ethtool -d/PHY 对拍，判 FLR 后差异面；B 宿主 MMIO 精确回写——按 A 差异回写 Config1-7/CPlusCmd/RxConfig/RMS/MaxTx 等宿主原值（TxConfig 仍写 03000700、环/MAC/IntrMask 除外），单变量判 RX；C 若 B 仍不交付，CPlusCmd 清零＋IntrMask FFFF＋RxConfig E70F 组合（此前仅单项试过）；D 若仍不交付，MAC OCP/GPHY OCP 只读转储判读（0xB8 OCPDR，reg<<15）与宿主对拍，差异寄存器回写一轮。判读：rxopts OWN 清除或 ROK 或 DHCP ip=192.168.101.x→RX 交付达成（定罪面=该轮单变量）；tcpdump Reply 在线而 OWN 不清→RX MAC/DMA/PHY 段仍未定罪如实记；Reply 不在线→TX/链路回退如实记。
**判据**：R1 USB 冗余、R2 回滚干跑+挂载、R3 init mac 宿主 MAC+1G、R4 DHCP 家里网段、R5 ping 网关 reply、R6 当晚恢复全项。宿主恢复后门禁池 s270diag o215 上限2跑+o153 上限6跑+o177（①232 起增记，ESC 硬红停轮）。演示 demo-s270.mp4 同步 GitHub demos/，省略注明，未封版 build EFI 还原 fix27。证据 results/o152-fix29s270/。
**纪律**：geph5 绝不停、不动存档；补丁 assert+grep；杀 QEMU 按 PID 禁 pkill -f；绑定期间管理走 USB/Tailscale；单 boot 单例不定罪。
### §299.1 裁决（2027-01-01 收官）：A 轮仪器扰动链路未起、Realtek 楔住 R6 未达成、B/C/D 未执行，①累计 235
**防失联**：R1 达成——USB 口 192.168.101.42 metric200、默认路由 enp1s0、经 USB ERP 200、geph5/tailscaled active。R2 达成——回滚脚本未绑定干跑 ROLLBACK-OK、s270-rollback.timer 挂 2027-01-02 06:30 Persistent（收官时仍 armed，未撤销）。绑定期间 .18 迁 USB，geph5 全程 active。
**A 轮诊断转录**（s270diag EFI 0eeeb5bd722c333a，8,073,216B，s266diag 链＋r8169 [S270] MMIO/PHY/MAC-OCP 转储，证据 attempt1/）：pre 转储与宿主 ethtool -d 对拍——MMIO 多数保全（TxCfg 57100F80、CPlus 0060、Config1-7 38CF0010/01021160 与宿主一致），差异：RxCfg 0002CF00（宿主 0002CF0E，接受位被清）、RMS@0xDA 0x4000（宿主 0xC640）；PHY BMCR 1840/BMSR 7989 link down；MAC OCP 只读探针（0xB8，reg<<15，D412/E040-E06A）全回 FFFF，协议未通。仪器扰动：dump＋AN 等待使 init 超 rig 180 秒帽，phy1=04 链路未起（s256 同序列 phy F3 1G），txdiag opts1 B0000156 OWN 不清、tcpdump 无 DHCP 帧，rig 1/6，R3/R4/R5 未达成（本轮不计 RX 判读，TX/链路回退如实记）。疑 MAC OCP 探针写楔住 MAC（见 R6），PHY 页转储亦为嫌疑，未分离定罪。
**R6 未达成（硬伤）**：验完回滚 driver after 空、enp1s0 不存在，r8169 探针报 rtl_rxtx_empty_cond == 0；手动回滚、FLR reset、PCI remove/rescan、vfio 重绑再回滚均未恢复，01:00.0 无驱动。宿主现靠 USB 口 .42+.18 metric200 在线：geph5/tailscaled active、ERP 经 .42/.18 均 HTTP200、DNS 非 10.13.15.1、无 QEMU 残留；18822 转发经 USB .18。恢复大概率需宿主重启（9560 s236 先例），重启属需用户拍板事项，未擅自重启；回滚定时器保留 06:30 再试。B/C/D 变体因 NIC 楔住未执行，不硬凑。r8169.c 已还原 s269 版（[S270] 仪器留 r8169.c.s270diag-keep，OCP 探针禁用），未封版 fix29 仍定版，build EFI 还原 fix27（07f59b6d5fc19252）。
**门禁池**（s270diag）：o215 r1 rc=124（boot1 dlp=0 discard=1，boot2-4 dlp 齐）、r2 47/57（boot1 wedge/spin20/parkoff8 dlp=0，boot2 kill1/badsave1）；o153 六跑全 3/3；o177 17/17；ESC 全池 0。①计数 +3（o215 r1 boot1、r2 boot1、r2 boot2），累计 232→235，创造子未定罪。
**演示**：demo-s270.mp4 247,374B、68.5 秒真屏实录（READY/unlock True，省略 r8169 直通段以串口/tcpdump 为准，sha256 c5bc11560825d85d）回传本机 results/ 哈希一致，同步 GitHub demos/。证据备用机 results/o152-fix29s270/ 39 文件（含 attempt1/）。
**下一步候选**：用户拍板重启备用机解楔后复核 enp1s0/geph5/WG/ERP，再续 r8169 RX（B 宿主 MMIO 精确回写，禁用 OCP 探针）／猎①续池／整轮门禁封 fix30／9560 alive。

## §300 阶段二百七十一：整轮门禁封 fix30 新池（§116 口径预登记）
### §300.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93（EFI c099bd95b5996b4a）；①确认实捕累计 235 例（至 s270）。s269 整轮门禁 chain o181 8/11＋o215 boot4 nav 停滞硬红停轮未封；s270 夜间 r8169 A 轮仪器扰动、Realtek 楔住 R6 未达成。备用机 2027-01-01 21:45 已重启，Realtek enp1s0 热重启仍楔住无驱动（待用户冷断电），宿主靠 USB 网卡 192.168.101.42/.18 在线，geph5 active。本轮新池整轮重跑，不合并旧证据放行、双结果均记。directed G-A 降监测（§116 用户授权）不变。纪律：宿主网络不动、Realtek 不绑不直通、geph5 不停、OCP 探针禁用。
**候选形态**：s271prod＝s269prod EFI e5bbaff3a9e456bd（8,055,808B，s257prod 链＋iwl9560_face 双 CPU 全节加载面；s246 kill 持锁释放修复、s256 r8169 保全、s237 net_rx_lock 身份修复均在内，s266/s268/s270 纯仪器不入、无产品变更）。纯度：F68SERREL/F67ESCX/F69REL/F75EOI 在场，F68RES/F68INJ/F67CAR/F76FRZ 缺席。环境：重启清 /tmp，探针库按 maker 清单重编 82 件（p231 补 fmp4.c、p234bin 24be8c0f 与历史一致、wlkeymap 64755B、fmp4 样本恢复，sbxrend opt-in 缺席如常）。
**挂账（封版说明如实写）**：①慢进展冻结确认实捕累计 235 例（创造子整体未定罪，挂账监测）；驻留释放不完整；aw16 洗清保留；蓝牙 HCI 事件不回；9560 ucode alive/scan/WPA2 未达成；r8169 RX 不交付（DHCP/ping 未达成、宿主 Realtek 楔住待冷断电）；首个 RF 创造子未定罪；跨 CPU switch 楔恢复未实现；halt 单列；#16 并入 hunt；SBX 降级块状、DAC 2× 拉伸、Gmail 登录收发差距；P7 多数面未实机验；Chromebook 3 实机批待用户有空勿催。
**封版门（任一不过停轮不封、不改判据、不合并旧证据，口径沿 §116.0/§298.0）**：环境前置（QEMU 空闲、端口 18443/18099/21501/21502 空、s271 哈希＋纯度如上、fix29 同日对照 o163 9/9＋o153 3/3＋o182 17/17，对照红停轮修环境整轮重来双记，harness 环境故障清状态复跑双记）；G-B o153 三跑各 3/3、halt/wedge/kill 全零（wedge 恢复通过如实记）；G-C run-chain 七项（o163→o164→o157→o181→o182→o153→o215，独立状态目录 s271-chain-state、CHAIN_EXTRA_TOOLS 必带，o164/o157/o181 全 PASS，o163/o182 链内红复跑一次须全 PASS，链内 o153 计 G-B 池、链内 o215 计 G-D⑤ run1）；G-D val 4 boot（s63 dwell90）＋o215 补跑 4 boot（s63 dwell45，分 boot 独立帽 1,500 秒/boot、分数固定分母 /60）：①discard/serial 泄漏全机停滞＝0；②halt ≤2 boot 且每例 halt 后 ≥2 行 [F64HB] tick 严格递增（零 halt 以计数判过）；③wedge 未恢复＝0、kern kill ≤2 boot、ESC＝0；④val 浏览器 open ≥2/4；⑤o215 两跑均值 ≥55 且单跑 ≥45。①冻结签名监测并入全部长 boot（wedge+TCP=0 或 navfail+HB 冻结或 [NETRX] spin 锁泄漏命中停轮计 FAIL，235 起如实增记）。o177 install 验证不可省（口径 ≥15/17，2 红已知 bundle 漂移 test 侧）。中途硬红（val ESC>0 或 halt≥3 boot；chain o164/o157/o181 红或链内 o153 非 3/3；①命中；o215 run1 使均值线数学不可能；o177 非 ≥15/17 且非已知漂移）停轮判 FAIL 不烧余项。执行序：环境前置→val→chain→复跑（如需）→o153 补跑×2→o215 补跑→o177。串口存档 results/o152-fix30s271/，.done 断点续跑，每跑清大盘暂存只留 serial.log，未封版前 build EFI 还原 fix27。driver s271-driver.sh（由 s269-driver.sh 派生、diff 仅阶段名/状态/证据目录/EFI 名）。
**封版交付（全过才执行）**：定版 P11-fix30＝s271prod，三件套 results/（AlexOS-6.9-P11-fix30-install.img/.gz/update.tar.gz，签名槽偏移重推导＋o177 install 验证，UPDATE.TXT ver=6.9-P11-fix30），系统镜像上传 Drive「Alex OS 镜像」并回读核验，GitHub sync-repos.sh，演示 demo-s271.mp4（30–90 秒真屏实录）同步 demos/，检查点同步备用机核 sha。任一门 FAIL：停轮如实记未封，fix29 仍定版，三件套不打包，演示仍录，build EFI 还原 fix27（07f59b6d5fc19252）。
**纪律**：守卫 (b) sw_inflight 不撤、streak 强清不门控；不动宿主网络/服务/游戏存档，Realtek 不绑不直通，geph5 绝不停，OCP 探针禁用；KVM 备用机独占 ControlMaster；单 boot 单例不定罪；串口撕裂行多 boot 交叉；静默死亡记未裁决；杀 QEMU 按 PID 禁 pkill -f。
### §300.1 裁决（2027-01-01 收官）：pre 两轮后全过、val boot2 nav 停滞帽超时硬红停轮，未封 fix30，fix29 仍定版，①累计 236
**候选**：s271prod EFI e5bbaff3a9e456bd（8,055,808B，§300.0 形态，纯度核过）。宿主重启后 Realtek enp1s0 仍楔住无驱动、USB 192.168.101.42/.18 在线、geph5 active，全程未绑 Realtek、未动宿主网络、OCP 探针未用；/tmp 探针库重编 82 件（p234bin 24be8c0f、wlkeymap 64755B）。
**环境前置两轮（双记）**：第一轮 fix29 对照 o163 1/9（635s，hlt=1 wedge=1 tcp=0 discard=3，宿主重启后 load 曾 10.26、IEH2 进程未动）、o153 3/3、o182 9/17（1001s），对照红整轮重来（证据 results/o152-fix30s271/attempt1/；该轮 control freeze-sig 如实存档，环境轮不计①累计）；第二轮 o163 9/9（164s）、o153 3/3（167s）、o182 17/17（454s）全 PASS，签名全零。
**G-D val 硬红 FAIL**：boot1 13/13（297s，navfail=0，halt/wedge/kill/esc/discard/spin 全零，tcp=542）；boot2 READY/unlock/browser open 均 True 后 nav_fire big.bin [DLP] submit 缺席、about:downloads [DL] show 反复 False，串口 22:41 后冻结（hb=12、tcp=0、halt/wedge/kill/esc/spin 全零），1,500 秒帽超时 rc=124 无 RESULT。属 §300.0 中途硬红（①命中），停轮不烧余项：boot3 刚启动即手动终止（串口存档 val-boot3-stopped-serial.log）、boot4/chain/rest/o177 均未执行，G-B/G-C/G-D⑤/o177 未验，val 无总分（boot2 无 RESULT 不硬凑分母分）。
**①计数 +1，累计 235→236**：val boot2 nav 停滞（DLP submit 缺席＋HB 冻结）；创造子未定罪。
**未封 P11-fix30，fix29 仍定版**；三件套未打包未传 Drive。build EFI 已还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active 未动，宿主网络未动、Realtek 未绑。
**演示**：demo-s271.mp4 238,286B、67.5 秒真屏实录（READY/unlock True，省略门禁 val 段以串口/harness 为准，sha256 ad3aea3a29b5acda）回传本机 results/ 并哈希核对一致，同步 GitHub demos/。证据备用机 results/o152-fix30s271/（22 项＋attempt1/ 10 项，含 pre 两轮/val boot1-2 串口与 harness、demo）。
**下一步候选**：猎① val boot2 DLP-submit/nav 停滞面续池／整轮门禁再重跑封 fix30（新池）／9560 alive 续猎／r8169 RX 续猎（待 Realtek 冷断电恢复后、夜窗）。

## §301 阶段二百七十二：猎① nav/DLP submit 缺席面（自动衔接）
### §301.0 预登记（落盘后不事后改）
**背景**：fix29 定版，①确认实捕累计 236 例（至 s271）。s271 val boot2：browser open True 后 nav_fire big.bin [DLP] submit 缺席、about:downloads [DL] show 反复 False，串口仅 [BROWSE] open about:start、无 nav 的 BROWSE open、hb=12 后冻结，wedge/kill/esc/spin 全零。prod 形态仪器已剥离，断段未定：key-enter 派发→browser_navigate→browser_load_inner（BROWSE open）→[S237] stage1-4→net_dl_submit→[DLP] submit。宿主 Realtek 仍楔住靠 USB 在线，本轮宿主网络不动、Realtek 不绑、geph5 不停、OCP 探针禁用。已证伪勿重试 ap1/serial_unlock/swclr/H2/H3；sw_inflight 不撤、streak 强清不门控。
**仪器（verify-only，复用 s266diag EFI 002ce3adf1239967）**：[S261] key-enter/nav-enter/nav-loaded、[S244] step、[S237] stage1-4、[S258] alive/hbstate/stale、[S266] zerotail、[S263] stage/send/host/perform 在树。判读：key-enter 缺席→输入派发段；key-enter 现 nav-enter 缺席→browser_key 尾段；nav-enter 现 BROWSE open 缺席→load_inner 入口段；BROWSE open 现 stage1 缺席→about/file 分支或 redraw 前段；stage3 现 stage4/DLP 缺席→net_dl_submit 段；stage4 tag 现 DLP 缺席→net_dl_pump/DLP 段；全齐且 DLP 齐为仪器活。扰动池不计样本存 attempt。
**样本与判据**：diag 池 o215 上限 2 跑＋o153 上限 6 跑（.done 断点续跑，每跑清大盘只留 serial.log，证据 results/o152-fix29s272/），o177 17/17 口径。捕获定义：nav 停滞/DLP submit 缺席/HB 冻结同 boot，①命中增记（236 起）；捕获≥2 同断段→卡点层定罪，单例＋源码机制链闭合→假设成立，0 捕获如实记率不硬凑。修复仅定罪后最小修复。ESC 硬红停轮。演示 demo-s272.mp4 同步 GitHub demos/，省略项注明，未封版 build EFI 还原 fix27。
**纪律**：不动宿主网络/服务/存档，geph5 绝不停；KVM 备用机独占 ControlMaster；杀 QEMU 按 PID 禁 pkill -f；单 boot 单例不定罪。
### §301.1 裁决（2027-01-02 收官）：nav/DLP 断段定位下载后 nav 派发段、创造子未定罪，①累计 238
**池**（复用 s266diag EFI 002ce3adf1239967，[S261]/[S237]/[S258]/[S266] 仪器）：o215 r1 rc=124、r2 rc=124（均 boot2 nav 停滞帽超时）；o153 六跑全 3/3；o177 17/17；ESC/spin/discard 全池 0。
**捕获 2 例同形态**（o215 r1/r2 boot2，计数几乎逐项相同）：key-enter=1、nav-enter=1、BROWSE open=2、stage1-4 齐、[DLP] submit=1（big.bin nav tag=0）、DL progress 8/9，随后 about:downloads-cancel/show 反复 False、[DL] show=0、后续 key-enter 缺席、hb=38 后冻结，wedge/kill/esc/spin 全零（r1 串口尾 [F45STUB] fa=5 风暴，r2 无）。按 §301.0 判读：DLP submit 本身未缺席（s271 prod 形态为 submit 前已冻结、与本池断段不同），本池卡点层定罪为下载进行中/后后续 nav 输入派发段（key-enter 不再到达 browser），创造子未定罪，不硬凑修复，①维持挂账。健康 boot 仪器全齐（o153 dlp=3/stage1=3、[S258] alive 齐、stale 全池 0），仪器活。r2 boot1 wedge=1 swclr 恢复＋kill=1/badsave=1 但 boot 完成，不计①。
**①计数 +2，累计 236→238**。未封版，fix29 仍定版；build EFI 还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active，宿主网络未动、Realtek 未绑。
**演示**：demo-s272.mp4 240,171B 真屏实录（READY/unlock True，省略池段以串口为准，sha256 9b109f71a71a4e72）回传本机 results/ 哈希一致，同步 GitHub demos/。证据备用机 results/o152-fix29s272/ 32 文件。
**下一步候选**：猎① 下载后 nav 派发段续池（browser_tick/dl_settle 与输入派发互斥面）／整轮门禁再重跑封 fix30／9560 alive／r8169 RX（待 Realtek 冷断电）。

## §302 阶段二百七十三：整轮门禁新池封 fix30（自动衔接）
### §302.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93；①确认实捕累计 238 例（至 s272）。s271 门禁 val boot2 nav 停滞硬红未封；s272 猎①卡点层定罪下载后 nav 派发段、创造子未定罪。本轮新池整轮重跑，不合并旧证据、双结果均记。宿主网络不动、Realtek 不绑、geph5 不停、OCP 探针禁用。
**候选**：s273prod＝s271prod EFI e5bbaff3a9e456bd（8,055,808B，无产品变更，纯仪器不入）。纯度 F68SERREL/F67ESCX/F69REL/F75EOI 在场，F68RES/F68INJ/F67CAR/F76FRZ 缺席。
**封版门（口径沿 §116.0/§300.0，任一不过停轮不封）**：环境前置（QEMU 空闲、端口空、哈希纯度、fix29 对照 o163 9/9＋o153 3/3＋o182 17/17，对照红整轮重来双记）；G-B o153 三跑各 3/3、halt/wedge/kill 全零；G-C chain 七项 o163→o164→o157→o181→o182→o153→o215（o164/o157/o181 全 PASS，o163/o182 链内红复跑须全 PASS，链内 o153 计 G-B、o215 计 G-D⑤ run1）；G-D val 4 boot＋o215 两跑均值≥55 单跑≥45、halt≤2 且 HB 递增、wedge 未恢复 0、kill≤2、ESC 0、val open≥2/4；①签名监测（wedge+TCP=0/navfail+HB 冻结/spin）命中停轮计 FAIL，238 起增记；o177 ≥15/17 不可省。中途硬红停轮不烧余项。执行序 pre→val→chain→o153 补跑→o215 补跑→o177。证据 results/o152-fix30s273/，.done 断点续跑，未封 build EFI 还原 fix27。driver s273-driver.sh 由 s271 派生。
**交付**：全过封 P11-fix30 三件套传 Drive「Alex OS镜像」回读核验、GitHub 同步、demo-s273.mp4；任一 FAIL 如实记未封、fix29 仍定版、演示仍录同步。
### §302.1 裁决（2027-01-02 收官）：chain o181 8/11＋o163 冻结签名硬红，未封 fix30，fix29 仍定版，①累计 240
**环境前置一轮 PASS**：fix29 对照 o163 9/9、o153 3/3、o182 17/17，签名全零。候选 s273prod e5bbaff3a9e456bd 纯度核过。
**G-D val 56/60**：13/13、16/16、10/14（boot3 navfail=2、halt=1 且 halt 后无 [F64HB] 递增证据，G-D②证据缺席）、17/17；esc/spin/discard 全零，boot1 wedge=1 swclr 恢复 tcp=539。
**G-C chain 硬红**：o163 3/9（wedge=1 tcp=0 ①冻结签名、kill=1）、o164 12/12、o157 4/4、o181 8/11（boot2 nav loaded=False、wedge/kill 各1）、o182 17/17、o153 3/3、o215 run1 59/60。o181 红属预登记硬红；rest 部分执行后停轮（rerun-o163 8/9 kill=1、o153-run2 3/3，o153-run3 中途终止、o215r2/o177 未验），不合并旧证据。
**①+2，累计 238→240**：chain o163 wedge+TCP=0、chain o181 nav 停滞；创造子未定罪。
**未封 P11-fix30，fix29 仍定版**；三件套未打包未传 Drive。build EFI 还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active，宿主网络未动、Realtek 未绑。
**演示**：demo-s273.mp4 197,023B 真屏实录（READY/unlock True，省略门禁段以串口为准，sha256 e73ce56a4a71d5d2）回传本机 results/。证据备用机 results/o152-fix30s273/ 43+ 文件。
**下一步候选**：猎① chain o163/o181 冻结面续池／整轮门禁再重跑／9560 alive／r8169 RX（待冷断电）。

## §303 阶段二百七十四：猎① chain o163/o181 冻结面（自动衔接）
### §303.0 预登记（落盘后不事后改）
**背景**：fix29 定版，①确认实捕累计 240 例（至 s273）。s273 chain o163 3/9 wedge+TCP=0 冻结签名、o181 8/11 boot2 nav 未达，硬红未封 fix30。宿主 Realtek 仍楔住靠 USB 在线，本轮宿主网络不动、Realtek 不绑、geph5 不停、OCP 探针禁用。已证伪勿重试 ap1/serial_unlock/swclr/H2/H3；sw_inflight 不撤、streak 强清不门控。
**仪器（verify-only，复用 s266diag EFI 002ce3adf1239967）**：[S261] key/nav、[S244] step、[S237] stage1-4、[S258] alive/hbstate/stale、[S266] zerotail、[S247] focus、[S251] sum 在树。判读：wedge+TCP=0→冻结签名；nav loaded=False 且 key-enter 缺席→输入派发段；key 现 nav 缺席→browser_key 尾段；nav 现 BROWSE/stage 缺席→load_inner/DLP 段；全齐为仪器活。
**样本与判据**：diag 池 o215 上限 2 跑＋o153 上限 6 跑（.done 断点续跑，每跑清大盘只留 serial.log，证据 results/o152-fix29s274/），o177 17/17 口径。捕获定义：wedge+TCP=0／nav 停滞／HB 冻结同 boot，①命中增记（240 起）；捕获≥2 同断段→卡点层定罪，单例＋源码机制链闭合→假设成立，0 捕获如实记率不硬凑。修复仅定罪后最小修复。ESC 硬红停轮。演示 demo-s274.mp4 同步 GitHub demos/，省略项注明，未封版 build EFI 还原 fix27。
**纪律**：不动宿主网络/服务/存档，geph5 绝不停；KVM 备用机独占 ControlMaster；杀 QEMU 按 PID 禁 pkill -f；单 boot 单例不定罪。
### §303.1 裁决（2027-01-02 收官）：chain o163/o181 冻结面未复现同签名、nav/DL 停滞 2 例，创造子未定罪，①累计 242
**池**（复用 s266diag EFI 002ce3adf1239967）：o215 r1 rc=124、r2 rc=124；o153 六跑 3/3×5＋run5 2/3（kill/badsave 但完成，不计①）；o177 17/17；ESC/spin 全池 0。wedge+TCP=0 冻结签名本池零现（wedge 2 例 tcp 均非零、swclr 恢复）。
**捕获 2 例**：r1 boot4 downloads-cancel-2 idx 反复 False、norange.bin 重复 submit，hb=485 持续递增至帽超时（非冻结，DL cancel 索引面）；r2 boot2 第二次 big.bin [DLP] submit 两次 False，wedge=1/discard=1/parkoff=8、tcp=1170、hb=247 后停滞。两例断段不一致（cancel 索引 vs submit 缺席），不满足≥2 同断段定罪，创造子未定罪，不硬凑修复，①维持挂账。健康 boot 仪器全齐（dlp/stage1/key-enter/nav-enter 齐、stale 全池 0），仪器活。
**①计数 +2，累计 240→242**。未封版，fix29 仍定版；build EFI 还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active，宿主网络未动、Realtek 未绑。
**演示**：demo-s274.mp4 230,786B 真屏实录（READY/unlock True，省略池段以串口为准，sha256 d3562417d9b10dc4）回传本机 results/ 哈希一致，同步 GitHub demos/。证据备用机 results/o152-fix29s274/ 35 文件。
**下一步候选**：整轮门禁再重跑封 fix30／猎① DL cancel 索引面续池／9560 alive／r8169 RX（待 Realtek 冷断电）。
