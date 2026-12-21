# Alex OS 进度（自动同步自 hunt 检查点尾部，2026-12-21）

**样本与捕获线（上限写死）**：产品形态扩样上限 40 boot＝o153 12 跑×3 boot（先跑，便宜）＋val 4 boot（s63 dwell90，O215_EFI=s106diag）；捕获定义沿用：wedge+TCP=0，或 navfail≥1（harness loaded=False）+TCP=0+HB 存活，或 o153 nav form 全 False+TCP=0。捕获 ≥2 例提前停扩样转判读；1 例继续至上限求第二例；ESC 任一 boot 硬红停轮。率与期望（如实算）：历史 0/159 后实捕 2 例、s102diag 30 boot 零捕获，真实率未知；40 boot 在 p=1%/2%/5% 下期望捕获 0.4/0.8/2.0，P(≥1)=33%/55%/87%，P(≥2)=6%/19%/60%——本轮大概率 0–1 例，0 例不宣称不存在、只更新率上界停轮。串口存档备用机 results/o152-fix30s106/，.done 断点续跑，每跑清 ext2root 与大盘镜像只留 serial.log。
**定罪标准**：≥2 捕获同停滞签名（同一进展量先停、其余量形态一致，停滞 tick/阶段可逐项指出）→停滞点定罪；或单例＋源码机制链闭合（每环有源码/串口证据）→假设成立。单 boot 单例无机制链不定罪；0 捕获→证据不足停轮、维持挂账不硬封、fix29 维持定版。静默死亡记未裁决；串口撕裂行多 boot 交叉、逐字主张须多 boot 佐证。
**修复（仅定罪/假设成立后）**：针对停滞点最小修复，避已证伪五路线；守卫 (b) sw_inflight 绝不能撤、streak 强清不门控。验证线预登记：directed 同签名形态（若有）boot-ok ≥6/8 且 ESC=0，或产品形态 o153 三跑 3/3＋val 4 boot navfail=0/tcp>0（无 directed 形态时用此线并说明）；未达记修复未证停轮、产品形态不改。
**封版（修复实证后）**：修复入产品（s100prod 链＋修复补丁，签名槽偏移改布局后重推导）整轮 §116/§130.0 门禁：环境前置（fix29 对照 o163/o153/o182）＋G-B o153 三跑＋G-C run-chain 七项＋G-D val/o215（均值≥55、单跑≥45）＋①签名监测＋o177 install（≥15/17、不可省）；全过封 P11-fix30，三件套哈希、Drive「Alex OS 镜像」回读、GitHub sync（含 demos/）、demo-P11-fix30.mp4 存 results/、进度空间更新验证、检查点同步备用机核 md5。任一硬红停轮不封。
**纪律**：KVM 备用机 alexos-host 独占 ControlMaster（18822 兜底、token 旧跑 install-ssh-master.py）；不动用户游戏进程；长跑落盘断点续跑（.done）、耗时升序、已 PASS 不重跑（封版整轮除外）；每跑清 ext2root 与大盘镜像只留 serial.log；补丁逐锚点 assert＋落盘后 grep；签名槽偏移改布局后重推导；杀 QEMU 按 live PID 禁 pkill -f；测试参数裸文件名；先 mkdir -p LONGOS_QEMU_LOG_DIR；发车后台 stdin </dev/null 并 disown；未封版 build EFI 还原 fix27、legacy p234bin 还原；裁决 §135.1 落盘并同步备用机核 md5。
### §135.1 阶段一百零六裁决（2026-12-20 22:22 CST）：扩样 0 捕获，证据不足停轮不封 fix30
**仪器**：s106diag EFI 5f2cf1e1fd68bd69（s102diag 全链＋patch_s106diag.py：kernel.c beat_n 只读 getter＋sched.c HB 每 200 tick 一行 [S106HB] tick/beatn/shell(tid/sw/st/on)/beat(tid/sw/st/on)/svc/tsw/cur 全 CPU，循环上界 cpu_total、magic+显式 init、无新 CPU 指令）。首跑自检过：[S106HB] 与 [F64HB] 逐 boot 等数（o153 每跑 58/58、val 109/109、113/113、106/106、151/151），shell tid1 switches 与 beat_n 随 tick 持续推进。健康对照字段（val 4 boot）：tick 209→21,278–30,324，beat_n 98–103→20,768–28,925（≈tick 速率，desktop_tick 发出≈beat_n/50），shell sw 266–289→54,750–74,780，beat tid2 sw 1→9–37、宿主核 on=3/0/1/1（四 boot 各异，宿主核低 h 冻结为常态再确认）。
**扩样**：上限 40 boot 跑满——o153 12 跑×3 boot 全 3/3 PASS（每跑 wall 155–164s、tcp=20、wedge/swclr/esc/parkoff 全零、open browser 1），val 4 boot 12/13+16/16+14/14+17/17、navfail 全程 0、tcp=474/1320/197/2311、wedge/swclr/esc 全零。**捕获 0 例**（预登记期望 p=1%/2%/5% 时 0.4/0.8/2.0，0 例在 p≤2% 下为大概率结果）。率记账：本轮 0/40（95% 上界约 7.5%/boot，rule of three），与 s102diag 0/30 合计 diag 池 0/70；①实捕仍 2 例（均在封版门禁长 boot 池），不宣称不存在、率上界如实记。仪器每 HB 打印是否掩盖（打印掩盖）无法排除，记为未裁决因素。
**处置**：按 §135.0 预登记停轮——无捕获即无停滞点定位、无定罪、无修复臂、产品形态不改、整轮门禁未跑、**P11-fix30 未封，fix29 仍定版**，三件套/Drive/GitHub/演示/空间未执行。build EFI 还原 fix27 07f59b6d…、legacy p234bin 在场、无 QEMU 活进程，大盘暂存已清（每跑清 ext2root、val 清 ext2-data.raw/boot.raw）。串口存档备用机 results/o152-fix30s106/（49 文件、16 .done）。s106diag 仪器保留：下次门禁长 boot 池可直接带 [S106HB] 监测，捕获时 shell/beat/beat_n 谁先停可逐 HB 判读。
**下一步选项**：①整轮门禁重跑封 fix30（判据不变、带 s106diag 形态或 s100prod＋①监测；①已两度命中门禁池、重跑期望如实评估，命中即带仪器证据转猎）；②暂缓封版维持 fix29，P7 第五步/开机动画先行；③继续扩样猎①（须新预登记样本上限，40 boot 零捕获后边际收益低）。

## §136 阶段一百零七：整轮门禁重跑封 P11-fix30，带 s106 仪器监测（2026-12-20 22:25 用户拍板；P7 驱动广度＋开机动画排队其后）
### §136.0 预登记（落盘后不事后改；FAIL 不改判据、不合并旧证据）
**背景**：定版 P11-fix29＝s93（c099bd95…）；s96–s100 未封版。①实捕 2 例（§130.1 链内 o153 wedge/swclr/tcp=0；§133.1 val boot1 navfail=4/tcp=0/wedge 全零），s102diag 0/30、s106diag 扩样 0/40 零捕获（§135.1）。本轮整轮门禁重跑、带 s106 仪器监测，命中即带 shell/beat/beat_n 时序证据停轮转猎。
**形态定案**：门禁池与封版形态统一 s106diag EFI 5f2cf1e1fd68bd69（7,595,008 B，s100prod 全链＋s94/s96 verify-only 转储＋patch_s106diag [S106HB] 计数，零行为变更、无新 CPU 指令 §118 审计过，纯度 F68SERREL/F67ESCX/F69REL/F75EOI/S106HB/S94TH/S96CPU 在场、F68RES/F68INJ/F67CAR/F76FRZ 缺席）——门禁形态即封版形态，不以 diag 证据封未测的 s100prod；仪器证据打印保留入 fix30（处置证据打印保留先例），封版说明如实写。directed G-A 降监测（§116）不变。
**挂账（封版说明如实写）**：沿 §130.0 全项＋①实捕 2 例率如实记（diag 池 0/70、门禁池两度命中）、修复五路线证伪维持监测、s106 仪器入产品。
**封版门（任一不过停轮不封，口径沿 §130.0/§133.0）**：环境前置（QEMU 空闲、端口 18443/18099/21501/21502 空、s106diag 哈希＋纯度、fix29 同日对照 o163 9/9＋o153 3/3＋o182 17/17；对照 harness flake 无 RESULT 可清状态复跑一次，RESULT 红停轮修环境整轮重来）；G-B o153 三跑各 3/3、halt/wedge/kill 全零；G-C run-chain 七项（o163→o164→o157→o181→o182→o153→o215，独立状态目录 s107-chain-state、CHAIN_EXTRA_TOOLS 必带，o164/o157/o181 全 PASS，o163/o182 链内红复跑一次须全 PASS，链内 o153 计 G-B 池、链内 o215 计 G-D⑤ run1）；G-D val 4 boot（s63 dwell90）＋o215 补跑 4 boot（s63 dwell45，分 boot 独立帽 1,500 秒/boot、分数固定分母 /60）：①discard/serial 泄漏全机停滞＝0；②halt ≤2 boot 且每例 halt 后 ≥2 行 [F64HB] tick 严格递增（零 halt 以计数判过）；③wedge 未恢复＝0、kern kill ≤2 boot、ESC＝0；④val 浏览器 open ≥2/4；⑤o215 两跑均值 ≥55 且单跑 ≥45。①冻结签名监测并入全部长 boot（wedge+TCP=0 或 navfail+TCP=0+HB 存活，[S106HB] shell/beat/beat_n 时序随串口存档）。o177 install ≥15/17（不可省，2 红须为已知 test 侧漂移；签名槽偏移对 s106diag 重推导核对）。中途硬红（①命中、ESC>0、chain o164/o157/o181 红或链内 o153 非 3/3、halt 累计 ≥3 boot、o215 run1 <50 使均值线数学不可能）停轮判 FAIL 不烧余项。执行序：环境前置→val→chain→复跑（如需）→o153 补跑×2→o215 补跑→o177。串口存档备用机 results/o152-fix30s107/，.done 断点续跑，每跑清大盘暂存只留 serial.log，未封版前 build EFI 还原 fix27、legacy p234bin 还原。
**封版交付（全过才执行）**：定版 P11-fix30＝s106diag，三件套 results/（AlexOS-6.9-P11-fix30-install.img/.gz/update.tar.gz）哈希，Drive「Alex OS 镜像」上传回读核对，GitHub sync-repos.sh（含 demos/），演示 demo-P11-fix30.mp4（30–90 秒真屏），进度空间 alex-os-kai-fa-jin-du 更新验证，检查点同步备用机核 md5。任一门 FAIL：停轮报证据给选项，fix29 仍定版。
**纪律**：守卫 (b) sw_inflight 不撤、streak 强清不门控；仪器 CPU 特性门控审计；不动用户游戏进程；KVM 备用机独占 ControlMaster（18822 兜底、token 旧跑 install-ssh-master.py）；补丁逐锚点 assert＋grep；单 boot 单例不定罪；杀 QEMU 按 PID 禁 pkill -f；测试参数裸文件名；先 mkdir LONGOS_QEMU_LOG_DIR。
### §136.1 阶段一百零七裁决（2026-12-20 22:29–23:35 CST）：门禁 FAIL——①冻结签名第三次实捕（chain o181 boot1），停轮不封 fix30，转猎
**环境前置 PASS**：QEMU 空闲、端口空、s106diag 哈希 5f2cf1e1fd68bd69＋纯度过（含 S106HB/S94TH/S96CPU）、fix29 同日对照 o163 9/9（148s）、o153 3/3（156s）、o182 17/17（442s），签名全零。
**G-D val（s63 dwell90）60/60**：13/13+16/16+14/14+17/17，navfail 全程 0，hlt/wedge/kill/esc/discard/serrel/swclr 全 boot 全零，tcp=475/1320/201/2311，[S106HB] 与 [F64HB] 逐 boot 等数（109/113/106/151）。
**G-C chain 部分＋硬红**：o163 9/9、o164 12/12、o157 4/4、**o181 2/11 FAIL**、o182 17/17、o153 3/3；chain o215 boot1 健康（tcp=474）boot2 中途按 §136.0 硬红（chain o181 红＋①命中）按 PID 停 driver/run-chain/harness/QEMU，不烧余项（o153 补跑/o215 补跑/o177 未执行）。
**①第三次实捕（o181 boot1，带 s106 时序证据）**：browser open 后 nav /cookie-set、/ls.html 全 loaded=False，串口 wedge=1（me=2 streak=0x64 tgt=0x55 idle_ctx[2] vec=0x20）、swclr=1（me=2 tgt=0x55）、**tcp=0**、hb=18、hlt/esc/kill/discard 全零，park-offstack tid=0x54＋SWHIST cpu1 0x54↔1↔4 乒乓（维持环同 §130.1）。[S106HB] 18 行判读：shell switches 0x107→0x2301、beat_n 0x61→0xD95、svc sw 2→0x47、tsw 持续攀升——**shell/beat/svc 进展计数全程未冻**，停滞不在 shell/beat 链，在 browser/TCP 进展面（nav 全灭而调度与心跳正常）；beat 宿主 cpu3 sw=1 常驻。o181 boot2 nav 恢复 loaded=True（tcp=15）但 cookie 缺席（boot1 未落盘）判 2/11。
**处置**：按 §136.0 预登记停轮判 FAIL，不改判据、不合并旧证据。fix29 仍定版，三件套/Drive/GitHub/演示/空间未执行，build EFI 还原 fix27 07f59b6d…，QEMU 无残留，大盘暂存已清（备用机可用 121G）。串口存档备用机 results/o152-fix30s107/（36 文件，含 chain-o181-boot1/2-serial.log＋freeze-sig.txt）。①实捕累计 3 例（§130.1 o153、§133.1 val、§136.1 o181），均在封版门禁长 boot 池；单 boot 不定罪新机制、不归因 s96–s100 任一增量（fix29 对照同日全过、val 60/60 全零签名）。新证据增量：shell/beat/beat_n 计数未冻，下一猎靶向 browser/TCP 进展面而非调度计数。
**下一步选项**：①猎①新靶向（browser/TCP 进展面：nav 发起后 fetch/TCP 零进展点，带 s106＋net 计数仪器）；②暂缓封版维持 fix29，P7 驱动广度＋开机动画先行；③再整轮重跑（①已三度命中门禁池，期望须如实评估）。

## §137 阶段一百零八：猎①冻结，靶向 browser/TCP 进展面（2026-12-21 06:59 用户拍板；P7 驱动广度＋开机动画排队其后）
### §137.0 预登记（落盘后不事后改；FAIL 不改口径、不合并旧证据）
**背景**：定版 P11-fix29＝s93；s100prod/s106diag 未封版。①实捕 3 例均在封版门禁长 boot 池（§130.1 o153、§133.1 val、§136.1 o181）。§136.1 新证据：冻结全程 shell/beat/svc 计数攀升未冻，停滞在 browser/TCP 面；且 tcp=0＝[TCP] SYN 行零出现，nav 未走到发 SYN。已证伪勿重试：ap1、serial_unlock 非 owner、swclr 点归还、H2、H3；§101 旧路线关闭。
**仪器**：s108diag＝s106diag 全链＋patch_s108diag.py（verify-only 计数＋只读打印、零行为变更、无新 CPU 指令）：net.c 计数 net_poll 入口/rx 帧/SYN 发出/DNS wire 查询，HB 打印 [S108HB] poll/rx/syn/dns/net_busy/net_rx owner+depth+where/tc_slots 8 槽 inuse+state；browser.c 计数 fetch_once 入口，打印 fetch/nav_sink_gen/nav_sink_off。静态计数 .data 显式初值（.bss 不清零）。首跑自检：健康 boot [S108HB] 与 [S106HB] 等数、poll/rx 推进、nav 后 syn≥1；仪器不活修仪器、该跑不计样本（仅此一种）。
**样本与捕获线（上限写死）**：o181 12 跑（每跑 2 boot，捕获站形态优先）＋val 4 boot（s63 dwell90），上限 28 boot；捕获≥2 提前停转判读，1 例继续至上限。捕获定义沿用：navfail≥1+tcp=0+HB 存活，或 wedge+tcp=0。ESC 任一 boot 硬红停轮。率如实记：门禁池 3 命中、diag 池 0/70，真实率未知，0 捕获不宣称不存在。
**判别/定罪**：捕获时按 [S108HB] 时序分层——fetch 未增＝nav 未发起 fetch；fetch 增 dns 未增＝卡 DNS 前/缓存；dns 增 syn 未增＝卡 connect 前（net_busy/锁/ARP/pool）；syn 增 rx 不增＝对端/收割；poll 冻＝收割链停；net_rx owner 长期同 tid+depth>0＝锁持有者睡死。≥2 捕获同层签名→停滞层定罪；单例＋源码机制链闭合→假设成立；单例无链不定罪；0 捕获停轮维持挂账。
**修复（仅定罪/假设成立后）**：最小修复避已证伪五路线；守卫 (b) 不撤、streak 强清不门控。验证线：o181 三跑全 PASS＋val 4 boot navfail=0/tcp>0（无 directed 形态时此线）；未达记修复未证停轮、产品不改。
**封版（修复实证后）**：整轮 §116/§136.0 门禁（环境前置 fix29 对照＋val＋chain 七项＋o153 补跑＋o215 两跑均值≥55 单跑≥45＋①监测＋o177≥15/17），全过封 P11-fix30：三件套/Drive 回读/GitHub sync 含 demos/演示/空间/检查点同步核 md5。任一硬红停轮不封。
**纪律**：KVM 备用机独占 ControlMaster（18822 兜底）；不动游戏进程；.done 断点续跑、耗时升序；每跑清大盘只留 serial.log；补丁逐锚点 assert＋grep；签名槽偏移重推导；杀 QEMU 按 PID 禁 pkill -f；串口存档 results/o152-fix30s108/；未封版 build EFI 还原 fix27、p234bin 还原；裁决 §137.1 落盘同步核 md5。
### §137.1 阶段一百零八裁决（2026-12-21 07:00–08:16 CST）：扩样 0 捕获，证据不足停轮不封 fix30
**仪器**：s108diag EFI 3de79632417969d5（7,595,008 B，s106diag 全链＋patch_s108diag.py：net poll/rx/syn/dns 计数＋[S108HB] busy/rxown/rxdep/where/tc 槽态，browser fetch 计数＋[S108BR] navgen/navoff，verify-only 零行为变更）。自检过：[S108HB]/[S108BR] 与 [S106HB] 逐 boot 等数（o181 每 boot 46–47、val 105–333）；健康 o181 boot1 尾 poll 0x194→0x1A2、rx 0x14→0x18、syn=4、tc 槽1 state 推进。注：o181 nav 走 async dl，fetch_once 计数恒 0，nav 进展以 navgen/navoff＋syn 判读（仪器口径如实记）。
**扩样**：上限 28 boot 跑满——o181 12 跑全 11/11 PASS（每跑 wall 233–264s、navfail 全程 0、wedge/swclr/esc/parkoff 全零、tcp boot1=20/boot2=15）；val 4 boot 13/13+16/16+14/14+14/17＝57/60、navfail 全程 0、tcp=475/1320/197/1192、wedge/swclr/esc 全零。**捕获 0 例**。val boot4 wall 694s 偏慢、dwell 期 poll/rx 尾段冻结（busy=1 rxown=tid2 rxdep=3 where=0xA2、hb=333），但 tcp=1192、navfail=0，不合捕获定义，记未裁决观察不合并。率记账：本轮 0/28（95% 上界约 10.7%/boot），diag 池累计 0/98；①实捕仍 3 例（均门禁长 boot 池），不宣称不存在；仪器打印掩盖无法排除。
**处置**：按 §137.0 预登记停轮——无捕获即无停滞层定位、无定罪、无修复臂、产品形态不改、整轮门禁未跑、**P11-fix30 未封，fix29 仍定版**，三件套/Drive/GitHub/演示/空间未执行。build EFI 还原 fix27 07f59b6d…、p234bin 在场、无 QEMU 残留、大盘暂存已清（备用机可用 210G）。串口存档备用机 results/o152-fix30s108/（61 文件、16 .done）。s108 仪器保留：下次门禁长 boot 池带 [S108HB]/[S108BR] 监测，捕获时 fetch/dns/syn/poll/rxown 分层可逐 HB 判读。
**下一步选项**：①整轮门禁重跑封 fix30（判据不变、带 s108diag 形态，①已三度命中门禁池、命中带分层证据转猎）；②暂缓封版维持 fix29，P7 驱动广度＋开机动画先行；③继续扩样猎①（须新预登记，边际收益低）。

## §138 阶段一百零九：P7 驱动广度＋开机动画先行（2026-12-21 用户拍板暂缓封版）
### §138.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93；s100prod 形态基线未封版，①维持挂账（实捕 3 例）。用户令现编市面上大部分硬件驱动（寄存器文档干净实现、BSD 逻辑可参考、GPL 不拷）、常见度排队、QEMU 有模型先验、等实机标注未实机验；备用机真机准备（r8169 RTL8111/8168＋远程 shell＋BootNext＋看门狗，用户加 2.5 寸 SATA 盘双系统）；开机动画 Linux 式。
**选单**：①开机动画 src/bootsplash.c/.h（Logo 居中＋进度条走真实启动阶段＋Esc 切启动日志＋桌面淡入，串口照常，覆盖层关闭擦回底色）；②r8169 驱动 src/r8169.c/.h（多实例状态数组、描述符环、宿主单测＋审计、未实机验标注）＋远程 shell src/realhw.c/.h（TCP 监听、命令 status/netdev/reboot-ubuntu/watchdog）＋BootNext 写 UEFI 变量（efi_main 保存 RuntimeServices、SetVariable BootNext＋ResetSystem）＋看门狗（超时自动回 Ubuntu，shell 可 arm/disarm，KVM 验逻辑）；③AHCI/SATA QEMU ahci 模型验收（既有 ahci.c 实证：SATA 盘注册＋ext2 挂载＋读写回读）；④§129 余项能做多少如实记：per-interface IP（netdev ip 设定＋次卡 ARP 应答用本接口 IP）、同后端多设备（r8169 多实例设计＋宿主隔离单测，旧后端仍首个如实记）、_PRT link _CRS 解析接 INTx（link 设备 IRQ 资源解析＋gsi 解析表，宿主单测＋Q35 实证）。
**判据**：宿主单测 test_s109_host（r8169 描述符/寄存器编解码、_CRS 解析、bootsplash 进度映射）全过；KVM 验收 rig：开机动画串口 [SPLASH] 阶段行＋截图像素（Logo/进度条非背景）、Esc 切日志行、桌面就绪；AHCI rig SATA ext2 挂载读写；远程 shell rig hostfwd TCP 连入 status 回读＋watchdog arm 短超时触发 BootNext 写＋重启（OVMF 变量回读或串口证据）；双网卡 rig 次卡 netdev ip＋ARP 应答计数；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s109prod 形态，①签名监测并入、命中如实记不改判据）。FAIL 不事后改口径。
**顺序（耗时升序）**：宿主单测骨架→bootsplash→r8169→realhw/BootNext/看门狗→AHCI rig→④余项→构建 s109prod→KVM 验收→门禁→演示 demo-s109.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s109/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程，KVM 备用机独占 ControlMaster。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；覆盖层擦回底色；资源上限留头超限响亮；补丁逐锚点 assert＋grep；net.c/kernel.c restore-managed 走构建链补丁 patch_s109_*.py，bootsplash/r8169/realhw/acpi/shell/efi_main/build.py 树内演进；签名槽偏移改布局后重推导。
### §138.1 裁决（2026-12-21）
**落地**：①开机动画 src/bootsplash.c/.h（Logo 块字居中＋进度条 10 真实阶段＋Esc 切日志＋淡入擦回底色，patch_s109_kernel 接线，串口 [SPLASH] 阶段行）。②r8169 src/r8169.c/.h（多实例 4 卡、描述符环、patch_s109_net 注册，未实机验标注）＋远程 shell/看门狗/BootNext src/realhw.c/.h（TCP 2323、efi_main 保存 RuntimeServices、SetVariable BootNext＋ResetSystem、看门狗超时复位回 BootOrder）。③AHCI 既有驱动 QEMU ahci 模型实证。④per-interface IP（netdev ip＋次卡 ARP 本接口应答）、同后端多设备（r8169 多实例设计，旧后端仍首个）、_PRT link _CRS 解析（acpi_link_parse_aml＋acpi_prt_gsi 解析 link 源，Q35 [ACPI-LINK] 行）。
**验收**：宿主单测 test_s109_host 13/13。KVM rig qemu_s109_test 19/19（splash 阶段/像素 accent、DHCP、per-iface ip set＋eth1 ARP rx>0、远程 shell status/netdev/watchdog arm、看门狗 5s 过期复位退出、AHCI PASS＋ext2 WAL writable）。首跑 rig 网卡顺序误判（rtl8139 先探成 primary、hostfwd 挂错网）修正后全过，证据 accept.log/accept2.log。
**门禁**：s109prod EFI f06717431b8f8e2f（7,607,296 B，markers 0x73c7e0/0x73c860 重推导）o153 三跑各 3/3、o215 r1 harness 超时 rc=124（boot4 nav 重试、wedge/swclr 全零、非①签名）r2 57/60、o177 17/17。未封版，定版仍 P11-fix29，①维持挂账。build EFI 还原 fix27，QEMU 无残留。
**演示**：demo-s109.mp4 真屏实录 43 秒（开机动画→桌面→netdev ip/watchdog shell），同步 GitHub demos/。串口存档 results/o152-fix29s109/。
**实机攒批**（不催）：用户加 2.5 寸 SATA 盘后双系统装机（r8169 首验＋远程 shell＋BootNext/看门狗真机切换）；Chromebook s90 照片；ath9k/7260 固件。
**下一步**：P7 第六步候选——igc/ixgbe 现编（未实机验）/USB 音频/UAS/Intel 核显模式/WPA3（等 AP）/封 fix30（①监测）。

## §139 阶段一百一十：P7 第六步驱动广度（2026-12-21 用户拍板；封版暂缓 fix29 定版，①挂账）
### §139.0 预登记（落盘后不事后改）
**背景**：s109prod 形态基线。用户令现编市面大部分驱动：寄存器文档干净实现、BSD 逻辑可参考、GPL 不拷，常见度排队，QEMU 有模型先验，等实机标注未实机验。
**选单（耗时升序）**：①USB 音频 UAC1（src/usb_audio.c/.h，xHCI isoc OUT 新增 xhci_hid3_add_isoc/isoc_xfer，QEMU usb-audio 验：枚举认领＋SET_INTERFACE＋采样率控制＋isoc 帧完成计数）＋USB 大容量 UAS（src/usb_uas.c/.h：UAS 接口识别 08/06/62、命令/状态/数据管道 IU 编解码宿主单测，QEMU usb-uas 模型在则 guest 认领验 INQUIRY/READ CAPACITY，BOT 既有 usb_msc 不动）；②igc Intel I225/I226 2.5G（src/igc.c/.h 现编未实机验）＋ixgbe X520/X540（src/ixgbe.c/.h，QEMU 无模型则单测审计标注）；③tg3 Broadcom（src/tg3.c/.h 识别＋现编评估，描述符编解码单测，未实机验标注）；④Intel 核显模式评估（shell gpuinfo：PCI 显示设备枚举＋GOP 模式面能做多少如实记，不冒充 modeset）；⑤CDC-NCM 认领（NTB16 既有编解码＋guest claim 路径：SET_NTB_PARAMETERS/SET_INTERFACE＋bulk 收发注册 netdev，QEMU 无 NCM 模型则 rig 以 ECM 回归＋单测为准、认领代码未实机验标注）。
**判据**：宿主单测 test_s110_host（UAC 描述符扫描、UAS IU、igc/ixgbe/tg3 描述符与 ID 表、NCM NTB16 多包）全过；KVM rig qemu_s110_test（usb-audio 认领＋isoc 完成、usb-uas 认领或如实记模型缺席、usb-storage BOT 回归、CDC-ECM 回归、gpuinfo 行、DHCP）；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s110prod，①签名监测并入、命中如实记不改判据）。FAIL 不事后改口径。
**顺序**：宿主单测骨架→usb_audio/isoc→usb_uas→igc/ixgbe/tg3→gpuinfo→NCM claim→构建 s110prod→KVM 验收→门禁→演示 demo-s110.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s110/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程，KVM 备用机独占 ControlMaster。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；覆盖层擦回底色；资源上限留头超限响亮；补丁逐锚点 assert＋grep；net.c/kernel.c/shell.c/xhci_hid3.c restore-managed 走构建链补丁 patch_s110_*.py，新驱动文件树内演进；签名槽偏移改布局后重推导。
### §139.1 裁决（2026-12-21）
**落地**：①USB 音频 UAC1 src/usb_audio.c/.h＋xHCI isoc 端点（xhci_hid3_add_isoc/isoc_xfer、Isoch TRB SIA）；②USB UAS src/usb_uas.c/.h（08/06/62 识别、pipe usage 描述符实证为 04 24 <id> 00 无 subtype、IU 编解码、status 先挂）；③igc src/igc.c/.h＋ixgbe src/ixgbe.c/.h 现编注册 netdev（未实机验标注）；④tg3 src/tg3.c/.h 识别＋描述符单测、claim 延期（固件 PHY bring-up 不可验）；⑤gpuinfo shell（PCI 显示枚举＋GOP 固定模式评估，native modeset 未做如实记）；⑥CDC-NCM 认领路径（NTB16 收发＋GET_NTB_PARAMETERS/SET_NTB_INPUT_SIZE，未实机验标注，ECM 回归 PASS）。附带修复 xhci_cmd_enable_slot last_slot 未清（多设备全扮 slot1）、FS/LS EP0 mps 8、stream doorbell/TRB stream id 基础设施（add_bulk_stream）。
**验收**：宿主单测 test_s110_host 24/24。KVM rig qemu_s110_test **5/8 FAIL 如实记**：SPLASH/DHCP/CDC-ECM/GPUINFO/NETDEV 过；USB_AUDIO/USB_UAS/USBAUDIO_TONE 未过——usb-audio FS 设备描述符 stall cc=6（枚举层，未定罪）；usb-uas 数据管道 stall cc=6（需 primary streams，stream 尝试挂死已回退 plain bulk，BOT usb-storage 对照 PASS sectors=0x20000）。判据不事后改，音频/UAS guest 认领未达成、代码与单测在树。
**门禁**：s110prod EFI cc2aa178110db5fa（7,624,704 B，markers 0x740be0/0x740c60 重推导）o153 三跑各 3/3、o215 56/60、o177 17/17，①签名零命中。未封版，定版仍 P11-fix29，①维持挂账。build EFI 还原 fix27，QEMU 无残留。
**演示**：demo-s110.mp4 真屏实录（开机动画→桌面→netdev/gpuinfo/usbaudio shell），同步 GitHub demos/。串口存档 results/o152-fix29s110/。
**下一步**：P7 第七步候选——xHCI streams 定版（UAS 认领）/USB 音频枚举 stall 定罪/WPA3（等 AP）/封 fix30（①监测）/真机双系统（等加 SATA 盘）。

## §140 阶段一百一十一：备用机 PCI 直通（VFIO）驱动开发 rig（2026-12-21 用户经贾维斯拍板）
### §140.0 预登记（落盘后不事后改）
**背景**：s110prod 形态基线（EFI cc2aa178110db5fa），fix29 定版，①挂账。备用机 IOMMU 分组实测（2026-12-21 本步复核）：xHCI 00:14.0＋伴随 00:14.2 组3、CNVi WiFi 00:14.3 组4、SATA AHCI 00:17.0 组6、RTL8111 01:00.0 组10、NVMe 02:00.0 组11（宿主盘勿动）；UHD630/声卡组9 不可直通。宿主现状：lsblk 仅 NVMe（AHCI 下无盘）、lsusb 仅蓝牙 8087:0aaa（CNVi BT，无关键 USB 依赖）、geph5 active。
**选单**：①可复现直通 rig 脚本 vfio_rig.sh（status/bind/unbind/restore，安全检查：SATA 下有宿主盘拒绝绑定、USB 有非蓝牙设备拒绝绑定、网卡/WiFi/NVMe 默认拒绝仅备脚本不执行）＋文档 VFIO-RIG.md（绑定/解绑/恢复宿主全流程）；②KVM+OVMF 直通验收 qemu_s111_test：vfio-pci 直通 AHCI（00:17.0）＋xHCI（00:14.0/00:14.2），s110prod EFI 不改内核；③r8169/Wi-Fi 直通脚本备好不执行（等用户 USB 网卡到货，宿主管理口不断）。
**判据**：直通 boot 串口——[SPLASH] done、DHCP、[AHCI INIT] PCI class match（宿主无 SATA 盘，预期 no disks found，真盘读写待用户加 2.5 寸盘后补验、如实标注不冒充）、[XHCI] ports= 非零、[XHCI] device vid=8087 pid=aaa（真蓝牙设备枚举）、桌面 shell netdev 行；直通结束后解绑恢复：lspci 驱动 ahci/xhci_hcd 恢复、lsusb 蓝牙回来、geph5/宿主服务健康；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s110prod 同 EFI，①签名监测并入、命中如实记不改判据）。FAIL 不事后改口径。
**顺序（耗时升序）**：rig 脚本＋文档→绑定冒烟（lspci vfio-pci 核验）→直通验收 boot→解绑恢复核验→演示 demo-s111.mp4（直通 boot 真屏实录）同步 GitHub demos/→门禁。串口存档 results/o152-fix29s111/（备用机），独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，不动用户游戏进程与宿主服务（Geph/geph5 绝不停、ERP、黑色帝国、大肥鱼、看板采集），KVM 备用机独占 ControlMaster。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；绑定前确认宿主无服务依赖；直通结果是驱动证据不替代封版门禁；trap 保证异常也解绑恢复；绝不用 pkill -f/pgrep -f，杀 QEMU 按 PID。
### §140.1 裁决（2026-12-21）
**落地**：rig 脚本 vfio_rig.sh（status/bind/unbind/restore＋安全检查：SATA 有宿主盘拒绝、USB 有非蓝牙设备拒绝、网卡/WiFi 仅 --with-net 且本步未执行）＋VFIO-RIG.md＋qemu_s111_test.py＋run_s111.sh（trap 自动恢复）＋run_demo_s111.sh，存备用机 o152-hunt/。
**直通证据驱动修复三处**（QEMU 模型全掩盖、真 PCH xHCI 暴露）：①xhci_hw_run 端口上电 PORTSC.PP＋连接等待（原 CCS 永不置位、零设备）；②Slot Context Context Entries=1（原 0 被 Intel 拒绝 Address Device）；③FS EP0 初始 MPS 64＋读描述符后 Evaluate Context 按 bMaxPacketSize0 修正（原 FS=8 使蓝牙 cc=3 Babble；usb-audio 的 8 由修正路径兼容）。构建 s111prod EFI fad3ef08e72a0346（7,627,776 B，markers 0x7413e0/0x741460）。
**验收**：qemu_s111_test **8/8 PASS**（SPLASH/DHCP/真 AHCI PCI class match＋no disks found 如实/真 xHCI ports=0x18/真蓝牙 vid=00008087 pid=00000AAA class=E0 枚举/port 0xE FS/NETDEV）。过程：s110prod 首跑 7/8（蓝牙未枚举）→三处修复逐跑定罪（7/8×3，串口存档 serial-accept-s110prod/run4）→8/8。AHCI 真盘读写未验（宿主无 SATA 盘，待用户加 2.5 寸盘补验）；bt_attach interrupt setup FAIL 如实记（枚举达成、蓝牙功能未达成）。每次直通后 restore 核验：ahci/xhci_hcd 驱动恢复、蓝牙回宿主、geph5 active、QEMU 无残留。
**门禁**：s111prod o153 三跑各 3/3、o215 55/60、o177 17/17，①签名零命中。未封版，定版仍 P11-fix29，①维持挂账。build EFI 还原 fix27。
**演示**：demo-s111.mp4 直通 boot 真屏实录 39.5 秒（开机动画→桌面→netdev/gpuinfo/usbaudio shell，串口含真蓝牙枚举行），同步 GitHub demos/。串口存档 results/o152-fix29s111/（备用机）。
**下一步**：USB 网卡到货→bind --with-net 验 r8169 真卡＋WiFi 9560；2.5 寸 SATA 盘→AHCI 真盘读写补验＋双系统；或 P7 第七步（xHCI streams/UAS、USB 音频 stall 定罪）/封 fix30（①监测）。

## §141 阶段一百一十二：P7 第七步 xHCI streams 定版攻 UAS＋USB 音频枚举 stall 定罪（督查发令自动衔接）
### §141.0 预登记（落盘后不事后改）
**背景**：s111prod 基线（EFI fad3ef08e72a0346），fix29 定版，①挂账。s110 未达成：usb-uas 数据管道 stall cc=6（plain bulk，stream 尝试挂死回退）；usb-audio FS 设备描述符 stall cc=6（slot2 首读即 stall，枚举层未定罪）。BOT usb-storage 与 CDC-ECM 对照 PASS 不得退化。
**假设（待证伪）**：①音频 stall——EP0 传输环全局单例跨 slot 复用：slot2 EP0 上下文 dequeue 指向环基址，而软件 enqueue 已推进，HC 重放 slot1 旧 TRB 致 stall；修复＝per-slot EP0 环。②UAS——status/data 管道须 primary streams（command 管道无 stream），tag＝stream id；stream 上下文/MaxPStreams/LSA/doorbell 逐项对 spec 核。
**判据**：宿主单测 test_s112_host（stream 上下文编码、SCA 布局、doorbell/TRB stream id、EP0 环 slot 隔离逻辑）全过；KVM rig qemu_s112_test（usb-audio 枚举认领 PASS＋tone isoc 完成>0、usb-uas 认领 PASS sectors、usb-storage BOT 回归、CDC-ECM 回归、DHCP、SPLASH）全过；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s112prod，①签名监测并入、命中如实记不改判据）。认领未达成如实记不冒充，FAIL 不事后改口径。
**顺序**：复现两 stall（s111prod rig）→定罪→EP0 per-slot 环→UAS streams 接线→宿主单测→构建 s112prod→KVM 验收→门禁→演示 demo-s112.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s112/（备用机），独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程，KVM 备用机独占 ControlMaster。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮。

### 141.1 裁决（2026-12-21 晚，阶段一百一十二收官）

- **UAS 认领达成**。定罪链：①status/data 管道 plain bulk 在 UAS 设备上 stall cc=6（s110 遗留）→ 必须 primary streams；②stream 尝试初挂：SCA entry 只写 DCS（ring|1），SCT 位段（bits 3:1）为 0＝secondary TR 语义，HC 不服务 stream TRB（无 completion）；改 ring|3（DCS=1＋SCT=1 primary TR）后 INQUIRY/TUR/READ CAPACITY 全通，`[USB UAS] PASS sectors=0x20000`。配套：MaxPStreams=1（2 entries）、SCA 64 项全填同 ring、uas_cmd 先 arm status+data 再发 command IU、tag=stream id=1、Configure 时 Slot Entries 覆盖最高 DCI。
- **USB 音频认领达成**。定罪三层：①`usb_parse_config` 强制 IN endpoint，usb-audio 只有 isoc OUT → 整配置被拒（多设备时表现为枚举 stall 假象的下游）；IN 改可选、HID 调用方自带门控。②EP0 传输环全局单例跨 slot 复用：slot N 的 EP0 context dequeue 指环基址而软件 enqueue 已推进，HC 重放旧 TRB → 改 per-slot EP0 rings（8 槽，Address/control 前切换保存/恢复）。③UAC1 描述符 subtype 记反：AS_GENERAL=1（非 2）、FORMAT_TYPE=2（非 3），scan 恒 ch/sub/rate=0 拒认领。修后 `UAC1 stream=1 alt=1 ep=1/0xC0 ch=2 bits=16 rate=48000 PASS`；采样率 SET_CUR 被 QEMU 拒（continuing，如实记）。④isoc tone 342 包超旧 200 包 cap 恒 0 completion → isoc_xfer 分批 100 包/批，tone completions=0x15A=342。
- 验收（KVM，s112prod EFI `648f631350c45d56`，7,629,824 B）：宿主单测 12/12；rig 两 boot（BOT 与 usb-net 同 boot 时 net 不出现，分 boot 如实记）**10/10**：SPLASH/DHCP/USB_AUDIO/USB_UAS/CDC_ECM/TONE/GPUINFO/NETDEV＋BOT_SPLASH/BOT_MSC。BOT 与 CDC-ECM 对照未退化。
- 门禁：o153 三跑各 3/3、o215 **60/60**（①签名 wedge=1 四 boot 全 0，未捕获）、o177 首跑 media disk 未找到 harness 崩（P0 前段全 True）、复跑 **17/17**。build EFI 已还原 fix27。
- 演示 `demo-s112.mp4` 52 秒 254,964 B（真屏：splash→解锁→netdev/gpuinfo/usbaudio），同步 GitHub demos/。
- 残留/如实：UAS 只验单 outstanding tag=1 读写路径（INQUIRY/TUR/READ CAPACITY），多 tag 并发/WRITE 未验；音频 SET_CUR 采样率被拒、只验 isoc OUT completion 未验听感；usb-audio/UAS 均 QEMU 模型，未实机验。fix29 仍定版，s112 未封版；①挂账不变。
- 下一步候选：P7 第八步（蓝牙 HCI 功能/UAS WRITE+多 tag/CDC-NCM 实证）、封 fix30 再试门禁、等备用机加盘真机双系统、等 USB 网卡到货 VFIO 验 r8169。

## §142 阶段一百一十三：P7 第八步蓝牙 HCI＋UAS WRITE/多 tag＋CDC-NCM 实证（督查发令自动衔接）
### §142.0 预登记（落盘后不事后改）
**背景**：s112prod 基线（EFI 648f631350c45d56），fix29 定版，①挂账。s111 真 xHCI 直通枚举真蓝牙 8087:0AAA 但 bt_attach interrupt setup FAIL（无 cc 记录）；s112 UAS 只验单 tag 读路径；CDC-NCM 认领路径落地未实证（QEMU 8.2 usb-net 无 NCM 配置、宿主无 dummy_hcd，guest 实证上限如实记）。BOT/CDC-ECM 对照不退化。
**假设（待证伪）**：①蓝牙 interrupt Configure Endpoint 被真 Intel xHCI 拒：周期端点上下文 Max ESIT Payload=0（DW4 高 16 位未填，QEMU 容忍）；修复＝周期端点 ESIT=mps（isoc 含 burst 口径）＋add_interrupt 失败打 cc 定罪留证。②UAS 多 tag 须每 tag 独立 stream ring＋SCA 分项＋事件按 TRB 指针分派（同 DCI 多 ep 结构首匹配必串话）。③NCM RX 只交付首 datagram，多 datagram NTB 丢包。
**判据**：宿主单测 test_s113_host（ESIT 编码、SCA/MaxPStreams 编码、UAS IU 多 tag、NCM 多 datagram build/parse、HCI 事件解析）全过；KVM rig qemu_s113_test（usb-uas WRITE 回读恢复 PASS＋MULTITAG n=4 PASS、usb-storage BOT 回归、CDC-ECM 回归、DHCP、SPLASH）全过；VFIO 直通真蓝牙（绑定前确认宿主无依赖、trap 恢复并验证 ahci/xhci_hcd＋蓝牙回宿主＋geph5 active）：[BT] dongle ok addr 非零＋hci 版本行达成 HCI 功能，未达成带 cc 如实记不冒充；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s113prod，①签名监测并入、命中如实记不改判据）。FAIL 不事后改口径。
**顺序**：ESIT/cc 仪器→UAS 多 stream/tag→NCM 多 datagram→宿主单测→构建 s113prod→KVM rig→VFIO 蓝牙→门禁→演示 demo-s113.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s113/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务，KVM 备用机独占 ControlMaster。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮；VFIO 绑定前确认宿主无依赖、完后恢复验证。

### §142.1 阶段一百一十三裁决（2026-12-21，s113prod eab0e82d14f2f30f，7,637,504B，未封版，fix29 仍定版）

- UAS：WRITE 回读恢复 PASS＋MULTITAG n=4 PASS（4 stream 独立 ring，SCA SCT=1 primary TR）；BOT/CDC-ECM 对照 PASS 不退化。
- CDC-NCM：多 datagram NTB16 build/parse＋RX 全交付落地，宿主单测 34/34；QEMU 8.2.2 usb-net 无 NCM 配置、宿主无 dummy_hcd，guest NCM claim 未实证，如实标注不冒充。
- 蓝牙 HCI：未达成（预登记口径 FAIL）。真 8087:0AAA VFIO 直通 15 轮，每轮 RESTORE-OK、蓝牙回宿主、geph5 active。ESIT 修复后 interrupt setup 通、枚举/ACL bulk 配置通、HCI command control 传输 cc=1，但 interrupt 事件 TRB dequeue 恒不动（ep Running、MFINDEX 推进、PORTSC U0/FS、slot Configured），Intel 0xFC05/标准 Read Version/HCI Reset 均无事件。已证伪：bt_poll 收割、bmRequestType、TRB 长度、SET_INTERFACE、等待时长、scratchpad（已实现保留）、ACL 先配、Clear Halt、静态 DMA 缓冲、control data chain（保留，setup chain 有害已撤）、ISP+4 TRB、remote wakeup+SCO alt0。宿主侧 bluetoothd 缺失、hci0 拉起 ENODEV，usbmon 对照未取得。下一步候选：固件下载路径（.sfi vendor 命令）、usbmon 真对照、真实 HID interrupt 对照。
- 附带真硬件修复保留：xHCI scratchpad buffers（DCBAA[0]）、DMA arena 256K→1MiB、control data-stage chain 位、周期端点 ESIT。
- rig 12/12 PASS；门禁 o153 三跑 3/3＋o215 59/60（halt 签名 0）＋o177 17/17，①未现身。demo-s113.mp4 52.5s 已同步 GitHub demos/。

## §143 阶段一百一十四：P7 第九步蓝牙固件下载路径续猎＋驱动广度下一批（督查发令自动衔接）
### §143.0 预登记（落盘后不事后改）
**背景**：s113prod 基线（EFI eab0e82d14f2f30f），fix29 定版，①挂账，封 fix30 暂缓。蓝牙 8087:0AAA 真机直通枚举/命令 ACK 通、事件 TRB 不动，12 变量证伪（§142.1）。宿主侧新证据（本步开工复核）：dmesg 示固件 ibt-17-16-1.sfi 已加载、Firmware Version 155-35.23、每次 restore 后 "Firmware already loaded"；设备 FS 12Mbps，EP1 IN interrupt mps64 iv1。固件文件在宿主 /lib/firmware/intel/（linux-firmware 分发，.zst 压缩）；Alex 侧使用须经 /firmware/ 用户自备通道，不把专有固件打进产品镜像、不冒充。
**假设（待证伪）**：①宿主 btusb 初始化序列与我方有关键差异（usbmon 对照定罪：reset 后首命令/SET_INTERFACE/端点开启顺序/控制传输字段）；②设备经客机 xHCI reset 后回 bootloader、须走 Intel 固件下载序列（0xFC05 版本→.sfi 分片 0xFC0E/厂商命令→boot params→Intel reset→DDC）才发事件；③我方 interrupt 端点上下文/周期调度与真 PCH 仍有差异（对照宿主 xhci 上下文或真实 HID interrupt 对照）。
**选单**：①蓝牙：usbmon 宿主对照（usbreset 重探、抓首命令序列）→据证据修 bt_attach（Intel 版本读/固件下载路径骨架：.sfi 解析＋分片发送＋boot params＋Intel reset，固件经 /firmware/ibt-17-16-1.sfi 自备通道、缺失响亮标注）→VFIO 直通验证（每轮 trap 恢复、核 geph5 active＋蓝牙回宿主）；②广度：USB CDC-ACM 串口驱动（QEMU usb-serial 实证 echo 回环）＋CH340/CH341 识别与初始化序列（无 QEMU 模型、宿主单测、未实机验标注）；③宿主单测 test_s114_host（Intel 版本 TLV/旧格式解析、.sfi 头校验、CDC-ACM line coding、CH340 寄存器序列编码）。
**判据**：宿主单测全过；KVM rig qemu_s114_test（CDC-ACM 认领 PASS＋echo 回环、CDC-ECM/BOT 回归、DHCP、SPLASH）全过；VFIO 蓝牙：[BT] dongle ok addr 非零＋hci 版本行达成，未达成带新证据如实记不冒充；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s114prod，①监测并入、命中如实记不改判据）。FAIL 不事后改口径。
**顺序**：usbmon 对照→bt 修订→CDC-ACM/CH340→宿主单测→构建 s114prod→KVM rig→VFIO 蓝牙→门禁→演示 demo-s114.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s114/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务（geph5 绝不停），KVM 备用机独占 ControlMaster。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮；VFIO 绑定前确认宿主无依赖、完后恢复验证；固件不进产品镜像。
### §143.1 阶段一百一十四裁决（2026-12-22，s114prod 6fa689e4017a071c，7,645,696B，未封版，fix29 仍定版）

- 蓝牙 HCI：未达成（预登记口径 FAIL），新证据三条。①宿主 usbmon 对照取得：btusb 首命令 0xFC05 参数 0xFF（TLV，事件 104B，img_type=3 operational、vid/pid 记录在案），次 0xFC05 无参，随后 0x1009/0xFC52/0xFCA6/HCI Reset 全通；固件 ibt-17-16-1.sfi 已加载 155-35.23，每次 restore 后 "Firmware already loaded"。②我方改 TLV 首命令＋cmd_params 128＋TRB 256 后事件仍不动（intel-tlv wait=0）；去掉 SET_INTERFACE/clear-halt 后 HCI 控制传输本身 cc=0 超时不完成，恢复 SET_INTERFACE＋clear-halt 后控制完成、事件不动——SET_INTERFACE 是控制完成的必要条件（新定罪点）。③固件下载路径骨架落地：TLV 解析（img_type 1=bootloader/3=operational）、bootloader 时经 /firmware/ibt-17-16-1.sfi 自备通道加载＋.sfi 合理性校验，缺失响亮标注；分片发送序列未实现（无 bootloader 实捕不冒充，固件不进产品镜像）。VFIO 两轮均 RESTORE-OK、蓝牙回宿主、geph5 active。
- 广度：FTDI 串口认领达成（QEMU usb-serial 实为 FT232 0403:6001，证据驱动 pivot；CDC-ACM 描述符扫描/line coding 落地待真 ACM 设备，CH340 识别＋波特率因子落地、未认领未实机验标注）。FTDI vendor 控制＋bulk TX/RX 回声 PASS（PING→PONG，状态头剥离）。
- 附带真修复：xHCI EP0 stall 恢复（Reset Endpoint＋Set TR Dequeue＋重试一次）——探针 stall（cc=6）后 EP0 永久死亡、后续控制全超时，FTDI 认领因此假失败；恢复后 rig 全通。此修复对蓝牙槽同样生效但事件仍不动，蓝牙根因另有其人。
- 验收：宿主单测 test_s114_host 26/26；KVM rig 8/8（SPLASH/DHCP/FTDI claim/TX/echo/ECM 回归/BOT 回归）；门禁 o153 三跑各 3/3＋o215 60/60＋o177 17/17，①未现身。demo-s114.mp4 52s 同步 GitHub demos/。build EFI 还原 fix27，无 QEMU 残留。
- 下一步候选：蓝牙真实 HID interrupt 对照（验周期端点本身）/CNVi 伴随 WiFi 固件路径、P7 第十步（RNDIS/NVMe 多队列/HDMI 音频）、封 fix30 再试门禁、等备用机加盘真机双系统。

## §144 阶段一百一十五：蓝牙真实 HID interrupt 对照＋P7 第十步驱动广度（督查发令自动衔接）
### §144.0 预登记（落盘后不事后改）
**背景**：s114prod 基线（EFI 6fa689e4017a071c），fix29 定版，①挂账，封 fix30 暂缓。蓝牙 8087:0AAA 事件 TRB 不动，SET_INTERFACE 为控制完成必要条件，固件 operational（§143.1）。宿主 lsusb 复核：真 USB 设备仅蓝牙一只，无真实 HID 可直通对照——HID 对照以 QEMU usb-kbd/usb-mouse 周期中断收割为等效对照并如实标注模型级，真机对照缺口不冒充。
**假设（待证伪）**：①周期端点收割通路本身无病（HID 对照 PASS）而蓝牙事件不动，则病在设备侧/端点配置细节；未试变量：re-doorbell、Stop Endpoint＋Set TR Dequeue＋rearm、drop+add 重配 interrupt EP（iv 编码覆盖/CErr=0）。②NVMe 单 IO 队列是吞吐/并发上限，Set Number of Queues＋第二 IO 队列对 QEMU nvme 模型可实证。
**选单**：①蓝牙：bt_attach 失败路径依次试 re-doorbell→Stop/SetTRDequeue/rearm→drop+add 重配（iv=0 与 CErr=0 两档），每档重发 0xFC05 TLV 并 dump epctx；VFIO 直通每轮 trap 恢复、核 geph5 active＋蓝牙回宿主，固件自备通道不进镜像。②HID 对照：rig 内 usb-kbd 注入按键验 [USB KEY] 周期报告收割。③P7 第十步：NVMe 多队列（请求 2 对 IO 队列、双 SQ/CQ、轮询单消费者、轮转提交，[NVME] mq 行），未实机验标注。④宿主单测 test_s115_host（interval 编码、EP DW4、NVMe doorbell 步距/队列选择）。
**判据**：宿主单测全过；KVM rig qemu_s115_test（HID 对照、NVMe mq=2 读写、CDC-ECM/BOT 回归、DHCP、SPLASH）全过；VFIO 蓝牙：[BT] dongle ok addr 非零＋hci 版本行达成，未达成带新变量证据如实记不冒充；门禁 o153 三跑 3/3＋o215 ≥55/60＋o177 ≥15/17（s115prod，①监测并入、命中如实记不改判据）。FAIL 不事后改口径。
**顺序**：宿主单测→NVMe 多队列＋蓝牙变量→构建 s115prod→KVM rig→VFIO 蓝牙→门禁→演示 demo-s115.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s115/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID，未封版 build EFI 还原 fix27，不动用户游戏进程/宿主服务（geph5 绝不停），KVM 备用机独占 ControlMaster。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；资源上限留头超限响亮；VFIO 绑定前确认宿主无依赖、完后恢复验证；固件不进产品镜像。
### §144.1 阶段一百一十五裁决（2026-12-22，s115prod 1f08af73819ed204，7,648,768B，未封版，fix29 仍定版）
- HID 周期对照达成（模型级如实标注）：宿主无真实 HID（lsusb 仅蓝牙），QEMU usb-kbd/usb-mouse 分 boot 对照 4/4（[HID] rpt kbd/mouse 周期报告收割通；主 rig boot 内 kbd/mouse 被塞 auto-hub 后、hub 下游未枚举，如实记）。周期端点收割通路本身无病。
- 蓝牙 HCI：未达成（预登记口径 FAIL）。VFIO 真机一轮 RESTORE-OK、蓝牙回宿主、geph5 active。四档未试变量全证伪：var1 re-doorbell、var2 Stop Endpoint＋Set TR Dequeue＋rearm（stop/deq cc 均通）、var3 drop+add 重配 iv=0/CErr=0、var4 重配 iv=1/CErr=3——每档重发 0xFC05 TLV 事件仍不动。结合 HID 对照，病在设备侧/Intel 特定序列，非周期收割通路。下一步候选：CNVi 伴随 WiFi 固件路径、usbmon 逐 TRB 对照宿主 xhci 上下文 dump、等 USB 网卡/SATA 盘真机。
- P7 第十步 NVMe 多队列达成：Set Features Number of Queues 请求 2 对、双 IO SQ/CQ、轮转提交、单消费者轮询双 CQ；rig [NVMe INIT] mq=2（QEMU num_queues=4），未实机验标注。附带：构建 restore 回滚 nvme.c 至 s97-keep 的坑已处理（keep 更新为 s115＋pre-s96 形态，s96 chunk 补丁构建时重打）。
- 验收：宿主单测 test_s115_host 20/20；KVM rig 9/9（SPLASH/DHCP/FTDI claim/TX/echo/NVME_MQ/ECM 回归/BOT 回归）＋HID 对照 boot 4/4；门禁 o153 三跑各 3/3＋o215 60/60＋o177 17/17，①未现身。demo-s115.mp4 同步 GitHub demos/。build EFI 还原 fix27，无 QEMU 残留。
- 下一步候选：P7 第十一步（RNDIS/HDMI 音频/CDC-ACM 真设备）、蓝牙 CNVi 伴随路径、封 fix30 再试门禁、等备用机加盘真机双系统。
