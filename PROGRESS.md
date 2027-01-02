# Alex OS 进度（自动同步自 hunt 检查点尾部，2027-01-02）

**捕获 2 例**：r1 boot4 downloads-cancel-2 idx 反复 False、norange.bin 重复 submit，hb=485 持续递增至帽超时（非冻结，DL cancel 索引面）；r2 boot2 第二次 big.bin [DLP] submit 两次 False，wedge=1/discard=1/parkoff=8、tcp=1170、hb=247 后停滞。两例断段不一致（cancel 索引 vs submit 缺席），不满足≥2 同断段定罪，创造子未定罪，不硬凑修复，①维持挂账。健康 boot 仪器全齐（dlp/stage1/key-enter/nav-enter 齐、stale 全池 0），仪器活。
**①计数 +2，累计 240→242**。未封版，fix29 仍定版；build EFI 还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active，宿主网络未动、Realtek 未绑。
**演示**：demo-s274.mp4 230,786B 真屏实录（READY/unlock True，省略池段以串口为准，sha256 d3562417d9b10dc4）回传本机 results/ 哈希一致，同步 GitHub demos/。证据备用机 results/o152-fix29s274/ 35 文件。
**下一步候选**：整轮门禁再重跑封 fix30／猎① DL cancel 索引面续池／9560 alive／r8169 RX（待 Realtek 冷断电）。

## §304 阶段二百七十五：整轮门禁新池封 fix30（自动衔接）
### §304.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93；①确认实捕累计 242 例（至 s274）。s273 门禁 chain o163 冻结签名＋o181 8/11 硬红未封；s274 猎①冻结面未复现同签名、nav/DL 停滞 2 例断段不一致、创造子未定罪。本轮新池整轮重跑，不合并旧证据、双结果均记。宿主网络不动、Realtek 不绑、geph5 不停、OCP 探针禁用。
**候选**：s275prod＝s273prod EFI e5bbaff3a9e456bd（8,055,808B，无产品变更，纯仪器不入）。纯度 F68SERREL/F67ESCX/F69REL/F75EOI 在场，F68RES/F68INJ/F67CAR/F76FRZ 缺席。
**封版门（口径沿 §116.0/§302.0，任一不过停轮不封）**：环境前置（QEMU 空闲、端口空、哈希纯度、fix29 对照 o163 9/9＋o153 3/3＋o182 17/17，对照红整轮重来双记）；G-B o153 三跑各 3/3、halt/wedge/kill 全零；G-C chain 七项 o163→o164→o157→o181→o182→o153→o215（o164/o157/o181 全 PASS，o163/o182 链内红复跑须全 PASS，链内 o153 计 G-B、o215 计 G-D⑤ run1）；G-D val 4 boot＋o215 两跑均值≥55 单跑≥45、halt≤2 且 HB 递增、wedge 未恢复 0、kill≤2、ESC 0、val open≥2/4；①签名监测（wedge+TCP=0/navfail+HB 冻结/spin）命中停轮计 FAIL，242 起增记；o177 ≥15/17 不可省。中途硬红停轮不烧余项。执行序 pre→val→chain→o153 补跑→o215 补跑→o177。证据 results/o152-fix30s275/，.done 断点续跑，未封 build EFI 还原 fix27。driver s275-driver.sh 由 s273 派生。
**交付**：全过封 P11-fix30 三件套传 Drive「Alex OS镜像」回读核验、GitHub 同步、demo-s275.mp4；任一 FAIL 如实记未封、fix29 仍定版、演示仍录同步。
### §304.1 裁决（2027-01-02 收官）：环境前置三轮对照均红停轮，未封 fix30，fix29 仍定版，①累计 242 不变
**环境前置三轮（对照红整轮重来双记，attempt1/2/3 存档）**：首轮先遇 18099 残留 fixture（s273 chain 遗留 root pid57998，按 PID 清）后跑，fix29 对照 o163 3/9（discard=2 tcp=0 hb=10）、o153 3/3、o182 16/17；次轮 o163 7/9（discard=1 tcp=24）、o153 3/3、o182 17/17；三轮 o163 9/9（tcp=33 签名全零）、o153 3/3、o182 16/17。三轮无一全 PASS，按 §304.0 对照红停轮，不进 val/chain/rest，不合并旧证据、不改判据。候选 s275prod e5bbaff3a9e456bd 纯度核过，未实际入池。
**①计数不变，累计 242**（本轮仅 fix29 对照跑，候选未跑；对照 discard 如实记上，不计①增记）。
**未封 P11-fix30，fix29 仍定版**；三件套未打包未传 Drive。build EFI 还原 fix27（07f59b6d5fc19252），无 QEMU 残留，端口清，geph5 active，宿主网络未动、Realtek 未绑。
**演示**：demo-s275.mp4 195,675B 真屏实录（READY/unlock True，省略门禁段以串口为准，sha256 51456641a7d82ad5）回传本机 results/。证据备用机 results/o152-fix30s275/ 32 文件（attempt1/2/3＋demo）。
**下一步候选**：整轮门禁再重跑封 fix30（环境前置先行）／猎① DL cancel 索引面续池／9560 alive／r8169 RX（待 Realtek 冷断电）。

## §305 阶段二百七十六：猎① DL cancel 索引面续池（自动衔接）
### §305.0 预登记（落盘后不事后改）
**背景**：fix29 定版，①确认实捕累计 242 例（至 s275，s275 环境前置三轮红停轮未增记）。s274 r1 boot4 downloads-cancel-2 反复 False、norange.bin 重复 submit、hb 持续递增至帽超时（非冻结，DL cancel 索引面）；r2 boot2 big.bin submit 两次 False 后停滞。宿主 Realtek 仍楔住靠 USB 在线，本轮宿主网络不动、Realtek 不绑、geph5 不停、OCP 探针禁用。已证伪勿重试 ap1/serial_unlock/swclr/H2/H3；sw_inflight 不撤、streak 强清不门控。
**源码判读（browser.c dl_cancel_action）**：cancel URL 解析十进制 idx，`idx>=DL_MAX||!dls[idx].used` 或 `status!=DL_ST_IN_PROGRESS` 时静默 return、不打 [DL] cancel idx=；成功才置 CANCELLED 并打 idx（hex32）。故 cancel False 分两路：槽位/used 不符 vs 记录已非 IN_PROGRESS（已完成/已取消/未起泵），须以同 boot [DL] rec/show n/DLP submit tag 与 progress 对拍区分，不凭 False 单独定罪。串口交错可使 idx 行与下一 hex 打印拼接、测试正则解析出巨数（如 s274 idx=8589934592 实为 00000002+00000000 拼接），此类解析假象不计产品故障、不计①。
**仪器（verify-only，复用 s266diag EFI 002ce3adf1239967）**：[S261] key/nav、[S244] step、[S237] stage1-4、[S258] alive/hbstate/stale、[S266] zerotail、[S247] focus、[S251] sum 在树。判读：cancel False 且 rec/show 证目标槽 used 且应 IN_PROGRESS→cancel 段；cancel False 且记录已 done/cancelled→时序/完成竞速面；submit 重复且 tag 递增→重复提交段；nav loaded=False 且 key-enter 缺席→输入派发段；wedge+TCP=0→冻结签名；全齐为仪器活。
**样本与判据**：diag 池 o215 上限 2 跑＋o153 上限 6 跑（.done 断点续跑，每跑清大盘只留 serial.log，证据 results/o152-fix29s276/），o177 17/17 口径。捕获定义：DL cancel False 致帽超时／nav 停滞／HB 冻结／wedge+TCP=0 同 boot，①命中增记（242 起）；捕获≥2 同断段→卡点层定罪，单例＋源码机制链闭合→假设成立，0 捕获如实记率不硬凑。修复仅定罪后最小修复。ESC 硬红停轮。演示 demo-s276.mp4 同步 GitHub demos/，省略项注明，未封版 build EFI 还原 fix27。
**纪律**：不动宿主网络/服务/存档，geph5 绝不停；KVM 备用机独占 ControlMaster；杀 QEMU 按 PID 禁 pkill -f；单 boot 单例不定罪。
### §305.1 裁决（2027-01-02 收官）：DL cancel 索引面本池零复现、cancel 四例首试全通，创造子未定罪，①累计 242 不变
**池**（复用 s266diag EFI 002ce3adf1239967）：o215 r1 60/60、r2 60/60（均 rc=0）；o153 六跑 3/3×5＋run4 2/3（T2 form-post nav False、boot 完成非冻结，如实记不计①；run6 kill=1/badsave=1/s246rel=1 但 3/3 完成不计①）；o177 17/17；wedge/spin/esc/discard 全池 0，stale 全池 0。
**DL cancel 判读**：两跑 boot2 cancel-0 与 boot4 cancel-3 均 attempt=1 True、idx 与 expect 逐一吻合（0/0、3/3），串口 [DL] cancel idx=00000000/00000003 干净无拼接巨数；s274 cancel-2 反复 False 形态本池零复现。按 §305.0，0 捕获如实记率（cancel 4/4 首试通），不硬凑修复、不定罪，①维持挂账累计 242 不变。健康 boot 仪器全齐（dlp/stage1/key/nav 齐），仪器活。
**未封版，fix29 仍定版**；build EFI 还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active，宿主网络未动、Realtek 未绑。
**演示**：demo-s276.mp4 203,043B 真屏实录（READY/unlock True，省略池段以串口为准，sha256 c225de4ada5aba67）回传本机 results/ 哈希一致，同步 GitHub demos/。证据备用机 results/o152-fix29s276/ 37 文件。
**下一步候选**：整轮门禁再重跑封 fix30／猎① form-post nav 面续池／9560 alive／r8169 RX（待 Realtek 冷断电）。

## §306 阶段二百七十七：整轮门禁新池封 fix30（自动衔接）
### §306.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93；①确认实捕累计 242 例（至 s276）。s275 环境前置三轮对照均红停轮未封；s276 猎① DL cancel 索引面零复现、cancel 四例首试全通、创造子未定罪。本轮新池整轮重跑，不合并旧证据、双结果均记。宿主网络不动、Realtek 不绑、geph5 不停、OCP 探针禁用。
**候选**：s277prod＝s273prod EFI e5bbaff3a9e456bd（8,055,808B，无产品变更，纯仪器不入）。纯度 F68SERREL/F67ESCX/F69REL/F75EOI 在场，F68RES/F68INJ/F67CAR/F76FRZ 缺席。
**封版门（口径沿 §116.0/§304.0，任一不过停轮不封）**：环境前置（QEMU 空闲、端口空、哈希纯度、fix29 对照 o163 9/9＋o153 3/3＋o182 17/17，对照红整轮重来双记，上限三轮）；G-B o153 三跑各 3/3、halt/wedge/kill 全零；G-C chain 七项 o163→o164→o157→o181→o182→o153→o215（o164/o157/o181 全 PASS，o163/o182 链内红复跑须全 PASS，链内 o153 计 G-B、o215 计 G-D⑤ run1）；G-D val 4 boot＋o215 两跑均值≥55 单跑≥45、halt≤2 且 HB 递增、wedge 未恢复 0、kill≤2、ESC 0、val open≥2/4；①签名监测（wedge+TCP=0/navfail+HB 冻结/spin）命中停轮计 FAIL，242 起增记；o177 ≥15/17 不可省。中途硬红停轮不烧余项。执行序 pre→val→chain→o153 补跑→o215 补跑→o177。证据 results/o152-fix30s277/，.done 断点续跑，未封 build EFI 还原 fix27。driver s277-driver.sh 由 s275 派生 sed s/s275/s277/g。
**交付**：全过封 P11-fix30 三件套传 Drive「Alex OS镜像」回读核验、GitHub 同步、demo-s277.mp4；任一 FAIL 如实记未封、fix29 仍定版、演示仍录同步。
### §306.1 裁决（2027-01-02 收官）：chain o181 6/11 硬红，未封 fix30，fix29 仍定版，①累计 243
**环境前置 PASS（一轮）**：fix29 对照 o163 9/9、o153 3/3、o182 17/17，签名全零。候选 s277prod e5bbaff3a9e456bd 纯度核过。
**G-D val 54/60**：13/13、15/16（discard=3、tcp=1488）、14/14、12/17（boot4 downloads-cancel-0 两试 False、kill=2、discard=3、hb=467 递增、tcp=2962，boot 完成非冻结）；navfail 全程 0，browser open 4/4，halt/wedge/esc/spin 全零，kill 合计 2 在限内。
**G-C chain 硬红 FAIL**：o163 9/9、o164 12/12、o157 4/4、o181 6/11（boot1 nav /ls.html loaded=False、beacon none，boot2 beacon mismatch:null，halt signatures=9）、o182 17/17、o153 3/3（halt/wedge/kill 全零）、o215 run1 59/60。o181 非全 PASS 属 §306.0 中途硬红，rest 未跑（o153 run2/3、o215 r2、o177 均未执行），G-B 仅链内一跑未齐三跑，G-D⑤ 仅 run1 59/60 未齐两跑，o177 未验。chain 串口 wedge/esc/spin 全零。
**①+1，累计 242→243**：chain o181 boot1 nav 停滞（loaded=False＋beacon none）；创造子未定罪。val boot4 cancel-0 False 如实记，HB 递增非冻结签名、不另计①。
**未封 P11-fix30，fix29 仍定版**；三件套未打包未传 Drive。build EFI 还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active，宿主网络未动、Realtek 未绑。
**演示**：demo-s277.mp4 236,086B、67.5 秒真屏实录（READY/unlock True，省略门禁段以串口为准，sha256 80c86ac38946265c）回传本机 results/ 哈希一致，同步 GitHub demos/。证据备用机 results/o152-fix30s277/ 37 文件。
**下一步候选**：猎① o181 nav/ls 面续池／整轮门禁再重跑封 fix30／9560 alive／r8169 RX（待 Realtek 冷断电）。

## §307 阶段二百七十八：猎① chain o181 nav 面（自动衔接）
### §307.0 预登记（落盘后不事后改）
**背景**：fix29 定版（P11-fix29＝s93），①确认实捕累计 243 例（至 s277）。s277 整轮门禁 G-C chain o181 6/11 硬红未封 fix30：boot1 nav /ls.html loaded=False、beacon none，boot2 beacon mismatch:null，halt signatures=9，wedge/esc/spin 全零；创造子未定罪。宿主 Realtek（enp1s0）仍楔住待冷断电、靠 USB 网卡在线，本轮宿主网络不动、Realtek 不绑、geph5 不停、OCP 探针禁用。已证伪勿重试 ap1/serial_unlock/swclr/H2/H3；sw_inflight 不撤、streak 强清不门控。
**仪器（verify-only，复用 s266diag EFI 002ce3adf1239967，仪器在树）**：[S261] key-enter/nav-enter/nav-loaded、[S244] step、[S237] stage1-4、[S258] alive/hbstate/stale、[S266] zerotail、[S247] focus、[S251] sum 在树。o181 nav 断段逐段判读表：①key-enter 缺席→输入派发段；②key-enter 现、nav-enter 缺席→browser_key 尾段；③nav-enter 现、[BROWSE] open 缺席→load_inner 入口段；④[BROWSE] open 现、[BROWSE] loaded 缺席→fetch/loaded 段；⑤loaded 现、beacon 缺席或 mismatch→JS 执行/beacon 回程段；⑥stage 现、[DLP] submit 缺席→net_dl_submit/DLP 段；全齐且 nav 全通为仪器活。串口交错拼接的解析假象不计产品故障、不计①。
**样本与判据**：diag 池 o215 两跑＋o153 六跑＋o177 一跑（.done 断点续跑，每跑清大盘只留 serial.log，串口先存档再重跑，测试参数裸文件名，证据备用机 results/o152-fix29s278/），o177 17/17 口径。捕获定义：nav 停滞（loaded=False/beacon none 或 mismatch 致项失败）伴 HB 冻结或帽超时、或 wedge+TCP=0、或 spin，同 boot 计①命中增记（243 起）；单项 nav False 但 boot 完成且 HB 递增者如实记、不计①。捕获≥2 同断段→卡点层定罪；单例＋源码机制链闭合→假设成立；0 捕获如实记率。不硬凑修复，修复仅定罪后最小修复；FAIL 不改判据、不合并旧证据。ESC 硬红停轮。演示 demo-s278.mp4（30–90 秒真屏实录，READY/unlock 核验，省略池段注明以串口为准）存本机 results/ 并同步 GitHub alex-os（demos/＋检查点），未封版 build EFI 还原 fix27。
**纪律**：不动宿主网络/服务/存档，geph5 绝不停；备用机 KVM 正式跑、本机只冒烟；同一时刻只跑一场 QEMU；杀 QEMU 按 PID 禁 pkill -f；单 boot 单例不定罪；无残留。
### §307.1 裁决（2027-01-02 收官）：o181 nav 段本池未复现、cancel 索引面 1 例帽超时，创造子未定罪，①累计 244
**池**（复用 s266diag EFI 002ce3adf1239967，备用机 KVM）：o215 r1 rc=124（boot4 帽超时）、r2 59/60（失分 B4 halt signatures=1，boot3 kill/badsave，非 nav）；o153 六跑全 3/3（run5 kill/badsave 但完成，不计①）；o177 17/17；ESC/spin/stale 全池 0。wedge 1 例（r1 boot1，swclr 恢复、boot 完成、nav loaded 全通，不计①）。
**捕获 1 例**（o215 r1 boot4）：B6 dl idx base=2（r2 同位 base=3、cancel-3 首试 True），norange.bin [DLP] submit 后 about:downloads-cancel-2 两轮四试全 False、[DL] cancel idx= 缺席，norange 下载自行跑完（finished 3145728B），后续 nav_fire 重提 False，hb=313 持续递增至帽超时（非冻结）。按 §307.0 判读表逐段：key-enter=12/nav-enter=17/nav-loaded=17/[BROWSE] open=18 全在场，断段不在 o181 nav ①–⑤段（输入派发/browser_key/load_inner/fetch-loaded/beacon 本池健康 boot 全通，o181 loaded=False/beacon none 形态零复现），断在 dl_cancel_action 静默 return 段（idx 槽位/状态不符，base=2 与实际记录序错位一格）。本池同断段仅 1 例，不满足≥2 同断段定罪，不合并 s274 旧证据、不硬凑修复，创造子未定罪，①维持挂账。
**①计数 +1，累计 243→244**（nav_about cancel 反复 False 致帽超时，同 s274 计数口径）。未封版，fix29 仍定版；build EFI 还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active，宿主网络未动、Realtek 未绑。
**演示**：demo-s278.mp4 235,350B、66.0 秒真屏实录（READY/unlock True，省略池段以串口为准，sha256 8a59acdcb445a2ac）回传本机 results/ 哈希一致，同步 GitHub demos/。证据备用机 results/o152-fix29s278/ 36 文件。
**下一步候选**：整轮门禁再重跑封 fix30／猎① DL cancel idx base 错位面续池／9560 alive／r8169 RX（待 Realtek 冷断电）。

## §308 阶段二百七十九：整轮门禁新池封 fix30（自动衔接）
### §308.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93；①确认实捕累计 244 例（至 s278）。s277 整轮门禁 chain o181 6/11 硬红未封；s278 猎① o181 nav 段零复现、cancel 索引面 1 例帽超时、创造子未定罪。本轮新池整轮重跑，不合并旧证据、双结果均记。宿主网络不动、Realtek 不绑、geph5 不停、OCP 探针禁用。
**候选**：s279prod＝s277prod EFI e5bbaff3a9e456bd（8,055,808B，无产品变更，纯仪器不入）。纯度 F68SERREL/F67ESCX/F69REL/F75EOI 在场，F68RES/F68INJ/F67CAR/F76FRZ 缺席。
**封版门（口径沿 §116.0/§306.0，任一不过停轮不封）**：环境前置（QEMU 空闲、端口空、哈希纯度、fix29 对照 o163 9/9＋o153 3/3＋o182 17/17，对照红整轮重来双记，上限三轮）；G-B o153 三跑各 3/3、halt/wedge/kill 全零；G-C chain 七项 o163→o164→o157→o181→o182→o153→o215（o164/o157/o181 全 PASS，o163/o182 链内红复跑须全 PASS，链内 o153 计 G-B、o215 计 G-D⑤ run1）；G-D val 4 boot＋o215 两跑均值≥55 单跑≥45、halt≤2 且 HB 递增、wedge 未恢复 0、kill≤2、ESC 0、val open≥2/4；①签名监测（wedge+TCP=0/navfail+HB 冻结/spin）命中停轮计 FAIL，244 起增记；o177 ≥15/17 不可省。中途硬红停轮不烧余项。执行序 pre→val→chain→o153 补跑→o215 补跑→o177。证据 results/o152-fix30s279/，.done 断点续跑，未封 build EFI 还原 fix27。driver s279-driver.sh 由 s277 派生 sed s/s277/s279/g。
**交付**：全过封 P11-fix30 三件套传 Drive「Alex OS镜像」回读核验、GitHub 同步、demo-s279.mp4；任一 FAIL 如实记未封、fix29 仍定版、演示仍录同步。
### §308.1 裁决（2027-01-02 收官）：chain o164/o181 硬红，未封 fix30，fix29 仍定版，①累计 244 不变
**环境前置 PASS（一轮）**：fix29 对照 o163 9/9、o153 3/3、o182 17/17，签名全零。候选 s279prod e5bbaff3a9e456bd 纯度核过。
**G-D val 58/60**：13/13、14/16（boot2 halt=1 且 halt 后无 [F64HB] 行、discard=2、tcp=1488）、14/14、17/17；navfail 全程 0，browser open 4/4，wedge/esc/spin/kill 全零，halt_boots=1。boot2 halt 后 HB 递增证据缺席，G-D② 该项不过如实记（非中途硬红口径）。
**G-C chain 硬红 FAIL**：o163 6/9（round3-static-rsa nav=False、halt=2 但 HB tick 递增至尾、tcp=24）、o164 11/12（round2-13-ec-1301 https bytes=[]）、o157 4/4、o181 10/11（halt signatures=1，loaded=False 零）、o182 17/17、o153 3/3（halt/wedge/kill 全零）、o215 run1 57/60。o164/o181 非全 PASS 属 §308.0 中途硬红，rest 未跑（o163 复跑、o153 run2/3、o215 r2、o177 均未执行），G-B 仅链内一跑未齐三跑，G-D⑤ 仅 run1 57/60 未齐两跑，o177 未验。chain 串口 wedge/esc/spin 全零，freeze-sig 无。
**①不增记，累计仍 244**：wedge+TCP=0/spin 签名零现；o163 nav=False 伴 HB tick 持续递增非冻结，val boot2 halt 后无 HB 行但 boot 完成，同既往口径不计①；创造子未定罪。
**未封 P11-fix30，fix29 仍定版**；三件套未打包未传 Drive。build EFI 还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active，宿主网络未动、Realtek 未绑。
**演示**：demo-s279.mp4 239,447B、68.5 秒真屏实录（READY/unlock True，省略门禁段以串口为准，sha256 7d6582d881034773）回传本机 results/ 哈希一致，同步 GitHub demos/。证据备用机 results/o152-fix30s279/ 36 文件。
**下一步候选**：猎① chain o163/o164 https 面续池／整轮门禁再重跑封 fix30／9560 alive／r8169 RX（待 Realtek 冷断电）。

## §309 阶段二百八十：猎① chain o163/o164 https 面（自动衔接）
### §309.0 预登记（落盘后不事后改）
**背景**：fix29 定版（P11-fix29＝s93），①确认实捕累计 244 例（至 s278/s279）。s279 整轮门禁未封 fix30：环境前置 PASS，G-D val 58/60，G-C chain o163 6/9（round3-static-rsa nav=False、halt=2 但 HB tick 递增至尾非冻结、tcp=24）、o164 11/12（round2-13-ec-1301 https bytes=[]）、o181 10/11 硬红停轮，①不增记、创造子未定罪。宿主 Realtek（enp1s0）仍楔住待冷断电、靠 USB 网卡在线，本轮宿主网络不动、Realtek 不绑、geph5 绝不停、OCP 探针禁用。已证伪勿重试 ap1/serial_unlock/swclr/H2/H3；sw_inflight 不撤、streak 强清不门控。
**仪器（verify-only，复用 s266diag EFI 002ce3adf1239967，仪器在树）**：[S261] key-enter/nav-enter/nav-loaded、[S244] step、[S237] stage1-4、[S258] alive/hbstate/stale、[S266] zerotail、[S247] focus、[S251] sum 在树；https 面串口判据以 o163/o164 源码为准（qemu_o163_test.py／qemu_o164_test.py：每轮 nav https://10.0.2.2:18443/，等 [BROWSE] loaded bytes=，查 [TLS] handshake ok suite=／ver=1.3 suite= 与 [NET] https ok bytes=／[NET] https fail）。
**o163/o164 https 断段判读表（逐段）**：①key-enter 缺席→输入派发段；②key-enter 现、nav-enter 缺席→browser_key 尾段；③nav-enter 现、[BROWSE] open 缺席→load_inner 入口段；④[BROWSE] open 现、[TLS] handshake ok 缺席（或 [NET] https fail 在场）→TLS 握手/fetch 段（o163 round3 static-RSA 0x003C、o164 round2 TLS1.3 EC 0x1301 分别记 suite 面，不混同）；⑤[TLS] handshake ok 现、[NET] https ok bytes= 缺席或 bytes=[]→https 响应/bytes 回程段；⑥[NET] https ok 现、[BROWSE] loaded bytes= 缺席→loaded 交付段；⑦loaded 现、beacon 缺席或 mismatch（仅带 beacon 的项）→JS 执行/beacon 回程段；⑧stage 现、[DLP] submit 缺席→net_dl_submit/DLP 段；全齐且 nav/https 全通为仪器活。串口交错拼接的解析假象（如 hex 打印拼接巨数）不计产品故障、不计①。
**样本与判据**：diag 池 o215 两跑＋o153 六跑＋o177 一跑（.done 断点续跑，每跑独立状态目录、清大盘只留 serial.log，串口先存档再重跑，测试参数裸文件名，证据备用机 results/o152-fix29s280/），o177 17/17 口径。捕获定义：https/nav 停滞（nav=False／https bytes=[]／loaded=False／beacon none 或 mismatch 致项失败）伴 HB 冻结或帽超时、或 wedge+TCP=0、或 spin，同 boot 计①命中增记（244 起）；单项 nav/https False 但 boot 完成且 HB 递增者如实记、不计①（同 s279 口径）。捕获≥2 同断段→卡点层定罪；单例＋源码机制链闭合→假设成立；0 捕获如实记率。单例不硬凑修复，修复仅定罪后最小修复；FAIL 不改判据、不合并旧证据。ESC 硬红停轮。演示 demo-s280.mp4（30–90 秒真屏实录，READY/unlock 核验，省略池段注明以串口为准）存本机 ~/workspace/longos-419/results/ 并同步 GitHub alex-os（demos/＋检查点，~/workspace/git/sync-repos.sh；alex-phone-os 被拒未强推如实记），未封版 build EFI 还原 fix27。
**纪律**：不动宿主网络/服务/存档，geph5 绝不停；备用机 alexos-host KVM 正式跑（SSH 显式钥匙＋ControlMaster＋ts-ssh-proxy）、本机只冒烟；同一时刻只跑一场 QEMU；杀 QEMU 按 PID 禁 pkill -f；单 boot 单例不定罪；无残留。
### §309.1 裁决（2027-01-02 收官）：o163/o164 https 形态本池零复现、nav 冻结与 cancel 索引面各 1 例，创造子未定罪，①累计 246
**池**（复用 s266diag EFI 002ce3adf1239967，备用机 KVM）：o215 r1 rc=124、r2 rc=124；o153 六跑全 3/3；o177 17/17；ESC/spin/stale 全池 0。https 面计数全池为零（[TLS] handshake ok／[NET] https ok／[NET] https fail 均 0，diag 池不触 https），s279 o163 round3-static-rsa nav=False 与 o164 round2-13-ec-1301 https bytes=[] 形态本池零复现，不硬凑定罪。
**捕获 2 例**：①o215 r1 boot3 unlock=False、[BROWSE] open 在场但 key-enter/nav-enter/nav-loaded 全缺席，b4/b5 两轮 nav loaded=False、beacon []、halt signatures=36、kill=1/discard=3，[F64HB] tick 递增但 h0–h3 计数连续 370 行冻结——按 §309.0 判读表断在①输入派发段（key-enter 缺席），navfail+HB 冻结签名。②o215 r2 boot4 B6 dl idx base=2、norange.bin submit 后 about:downloads-cancel-2 两试 False、[DL] cancel idx= 缺席（show n=4），后续 nav_about 反复后串口尾 [FAULT] kernel fault halted KF，hb=207 至帽超时——断在 dl_cancel_action 静默 return 段。两例断段不一致，不满足≥2 同断段定罪，不合并 s274/s278 旧证据、不硬凑修复，创造子未定罪，①维持挂账。另实记不计①：r2 boot1 b2 nav loaded=False/beacon []、wedge=1 经 swclr 恢复、HB 计数递增且 boot 完成；r1 boot4 cancel-3 首试 True、HB 递增，rc=124 为 boot3 停滞吃掉帽时后健康 boot 尾段超时；wedge 共 2 例均 swclr 恢复。健康 boot 仪器全齐（key/nav/loaded/stage 齐），仪器活。
**①计数 +2，累计 244→246**。未封版，fix29 仍定版；build EFI 还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active，宿主网络未动、Realtek 未绑。
**演示**：demo-s280.mp4 186,061B、66.5 秒真屏实录（READY/unlock True，省略池段以串口为准，sha256 aedf5bc94227a05e）回传本机 results/ 哈希一致，同步 GitHub demos/。证据备用机 results/o152-fix29s280/ 35 文件。
**下一步候选**：整轮门禁再重跑封 fix30／猎① 输入派发 key 缺席面续池／9560 alive／r8169 RX（待 Realtek 冷断电）。

## §310 阶段二百八十一：整轮门禁新池封 fix30（自动衔接）
### §310.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93；①确认实捕累计 246 例（至 s280）。s279 整轮门禁 chain o164/o181 硬红未封；s280 猎① https 形态零复现、nav 冻结与 cancel 索引面各 1 例、创造子未定罪。本轮新池整轮重跑，不合并旧证据、双结果均记。宿主网络不动、Realtek 不绑、geph5 不停、OCP 探针禁用。
**候选**：s281prod＝s279prod EFI e5bbaff3a9e456bd（8,055,808B，无产品变更，纯仪器不入）。纯度 F68SERREL/F67ESCX/F69REL/F75EOI 在场，F68RES/F68INJ/F67CAR/F76FRZ 缺席。
**封版门（口径沿 §116.0/§308.0，任一不过停轮不封）**：环境前置（QEMU 空闲、端口空、哈希纯度、fix29 对照 o163 9/9＋o153 3/3＋o182 17/17，对照红整轮重来双记，上限三轮）；G-B o153 三跑各 3/3、halt/wedge/kill 全零；G-C chain 七项 o163→o164→o157→o181→o182→o153→o215（o164/o157/o181 全 PASS，o163/o182 链内红复跑须全 PASS，链内 o153 计 G-B、o215 计 G-D⑤ run1）；G-D val 4 boot＋o215 两跑均值≥55 单跑≥45、halt≤2 且 HB 递增、wedge 未恢复 0、kill≤2、ESC 0、val open≥2/4；①签名监测（wedge+TCP=0/navfail+HB 冻结/spin）命中停轮计 FAIL，246 起增记；o177 ≥15/17 不可省。中途硬红停轮不烧余项。执行序 pre→val→chain→o153 补跑→o215 补跑→o177。证据 results/o152-fix30s281/，.done 断点续跑，未封 build EFI 还原 fix27。driver s281-driver.sh 由 s279 派生 sed s/s279/s281/g。
**交付**：全过封 P11-fix30 三件套传 Drive「Alex OS镜像」回读核验、GitHub 同步、demo-s281.mp4；任一 FAIL 如实记未封、fix29 仍定版、演示仍录同步。
### §310.1 裁决（2027-01-02 收官）：chain 七项全过但 G-B halt 非零、G-D⑤ r2 39/60，未封 fix30，fix29 仍定版，①累计 247
**环境前置 PASS（一轮）**：fix29 对照 o163 9/9、o153 3/3、o182 17/17，签名全零。候选 s281prod e5bbaff3a9e456bd 纯度核过。
**G-D val 59/60**：12/13（boot1 B1 duration None 失一分，nav/beacon 全通）、16/16、14/14、17/17（boot4 halt=1，halt 后 [F64HB] 23 行）；navfail 全程 0，browser open 4/4，wedge/esc/spin 全零，kill 合计 1（boot3）在限内，halt_boots=1。
**G-C chain 七项全 PASS**：o163 9/9、o164 12/12、o157 4/4、o181 11/11（halt signatures=0）、o182 17/17、o153 3/3、o215 run1 60/60。chain 串口 wedge/esc/spin 全零，freeze-sig 无。
**G-B FAIL**：o153 三跑均 3/3（链内＋run2＋run3），run2/run3 halt/wedge/kill 全零，但链内 o153 串口 hlt=2（两例 [FAULT] kernel fault - halted KF／[HLT:KF]，discard=1），违反 §310.0 halt/wedge/kill 全零口径，不改判据。
**rest**：o215 r2 boot1 8/13（b2 nav loaded=False×2、beacon []、halt signatures=5、wedge=1 经 swclr 恢复、boot 完成）、boot2 rc=124 帽 1,500 秒超时无 RESULT（big.bin submit 后 cancel-0 两试 False、about:downloads show 反复 False，hb tick 递增至 0x1531）、boot3 14/14、boot4 17/17；r2 按固定分母计 39/60，G-D⑤ 两跑 60＋39 均值 49.5＜55 且 r2 单跑＜45，FAIL。o177 17/17。
**①+1，累计 246→247**：o215 r2 boot2 cancel/show 反复 False 致帽超时（同 s274/s278/s280 计数口径）；r2 boot1 navfail 伴 wedge 恢复且 boot 完成、chain o153 halt KF 两例但 3/3 完成，同既往口径不另计①。创造子未定罪。
**未封 P11-fix30，fix29 仍定版**；三件套未打包未传 Drive。build EFI 还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active，宿主网络未动、Realtek 未绑。
**演示**：demo-s281.mp4 192,918B、67.5 秒真屏实录（READY/unlock True，省略门禁段以串口为准，sha256 cefd2a79fac5be14）回传本机 results/ 哈希一致，同步 GitHub demos/。证据备用机 results/o152-fix30s281/ 56 文件。
**下一步候选**：猎① DL cancel/show 面续池／整轮门禁再重跑封 fix30／9560 alive／r8169 RX（待 Realtek 冷断电）。

## §311 阶段二百八十二：猎① DL cancel/show 面续池（自动衔接）
### §311.0 预登记（落盘后不事后改）
**背景**：fix29 定版（P11-fix29＝s93），①确认实捕累计 247 例（至 s281）。s281 整轮门禁未封 fix30：chain 七项全过但 G-B 链内 o153 halt 非零、G-D⑤ o215 r2 39/60（boot2 big.bin submit 后 cancel-0 两试 False、about:downloads show 反复 False、hb 递增至帽超时），①+1。s278/s280 同族 cancel-2 反复 False 帽超时各 1 例。宿主 Realtek（enp1s0）仍楔住待冷断电、靠 USB 网卡在线，本轮宿主网络不动、Realtek 不绑、geph5 绝不停、OCP 探针禁用。已证伪勿重试 ap1/serial_unlock/swclr/H2/H3；sw_inflight 不撤、streak 强清不门控。
**源码判读（browser.c）**：dl_cancel_action 解析十进制 idx（槽位非 tag），`idx>=DL_MAX||!dls[idx].used` 或 `status!=DL_ST_IN_PROGRESS` 静默 return、不打 [DL] cancel idx=，成功才置 CANCELLED 打 idx（hex32），随后 show_downloads_page() 打 [DL] show n=ndl。ndl 是 used 计数（提交/nav 记录创建与 nav 页记录删除时重数），show 循环 `for i=ndl-1..0` 按计数当槽位上界：槽位有洞（nav-temp 记录删除/重启 drop）时高槽记录可能不显示、show n 与实际槽位错位。o215 B6 以 show n 当 idx_base（假设槽位 0 起连续、下一槽==计数），B3 固定 expect 0；故 cancel/show False 分四路判读：①idx 槽未 used（洞/错位）；②idx 槽 used 但已非 IN_PROGRESS（已完成/已取消/完成竞速）；③nav_about 本身未达（key/nav-enter 缺席、show n 缺席）；④cancel 成功但 [DOWNLOAD] cancelled 缺席（pump 取消回程段）。须以同 boot [DL] rec idx/status、show n、DLP submit tag、progress/finished 对拍区分，不凭 False 单独定罪。串口交错拼接解析假象不计产品故障、不计①。
**仪器（verify-only，复用 s266diag EFI 002ce3adf1239967，仪器在树）**：[S261] key/nav、[S244] step、[S237] stage1-4、[S258] alive/hbstate/stale、[S266] zerotail、[S247] focus、[S251] sum 在树。判读表：key-enter 缺席→输入派发段；key 现 nav-enter 缺席→browser_key 尾段；nav 现 show/cancel 行缺席→load_inner/about 路由段；show n 在场而 cancel idx 缺席→dl_cancel_action 静默 return 段（再按上四路分）；cancel idx 在场而 cancelled 缺席→pump 回程段；wedge+TCP=0→冻结签名；全齐且 cancel/show 全通为仪器活。
**样本与判据**：diag 池 o215 两跑＋o153 六跑＋o177 一跑（.done 断点续跑，每跑独立状态目录、清大盘只留 serial.log，串口先存档再重跑，测试参数裸文件名，证据备用机 results/o152-fix29s282/），o177 17/17 口径。捕获定义：cancel/show 反复 False 致帽超时、或 nav 停滞伴 HB 冻结/帽超时、或 wedge+TCP=0、或 spin，同 boot 计①命中增记（247 起）；单项 False 但 boot 完成且 HB 递增者如实记、不计①。捕获≥2 同断段→卡点层定罪；单例＋源码机制链闭合→假设成立；0 捕获如实记率（cancel 首试通率）。不硬凑修复，修复仅定罪后最小修复；FAIL 不改判据、不合并旧证据。ESC 硬红停轮。演示 demo-s282.mp4（30–90 秒真屏实录，READY/unlock 核验，省略池段注明以串口为准）存本机 ~/workspace/longos-419/results/ 并同步 GitHub alex-os（demos/＋检查点，~/workspace/git/sync-repos.sh；alex-phone-os 被拒未强推如实记），未封版 build EFI 还原 fix27。
**纪律**：不动宿主网络/服务/存档，geph5 绝不停；备用机 alexos-host KVM 正式跑（SSH 显式钥匙＋ControlMaster＋ts-ssh-proxy）、本机只冒烟；同一时刻只跑一场 QEMU；杀 QEMU 按 PID 禁 pkill -f；单 boot 单例不定罪；无残留。
### §311.1 裁决（2027-01-02 收官）：cancel/show 本体两例首试通、r2 boot2 上游 unlock/browser 未开停滞 1 例，创造子未定罪，①累计 248
**池**（复用 s266diag EFI 002ce3adf1239967，备用机 KVM）：o215 r1 rc=0 55/60、r2 rc=124（boot2 帽超时无 RESULT，boot3/boot4 未及）；o153 六跑全 3/3；o177 17/17；ESC/spin/stale 全池 0。
**DL cancel/show 判读**：r1 boot2 cancel-0 首试 True、show n=1 在场，但串口交错把 [DL] cancel idx= 与 [F64HB] park= 拼接，测试正则解析出巨数 idx=108697032327168 致 expect 0 判负——按 §311.0 属解析假象、不计产品故障、不计①（r1 失分主因，boot 完成、HB 递增）；r1 boot4 show n=3、idx_base=3、cancel-3 首试 True、show n=4，干净吻合。cancel/show 本体本池 2/2 首试通，s281 boot2 cancel-0/show 反复 False 的 dl_cancel_action 静默 return 形态未以同断段复现，不合并旧证据定罪。
**捕获 1 例**（o215 r2 boot2）：unlock=False、browser open=False、big.bin [DLP] submit 两试 False，其后 cancel-0/show 反复 False 均为下游无浏览器面；串口 key-enter/nav-enter/nav-loaded/[BROWSE] open 全 0，wedge=1（me=3 streak=64）swclr=1、park-offstack=8，[F64HB] h2 冻结于 2、tick 递增至 0x145E 至帽超时。按 §311.0 判读表断在输入派发/unlock-browser-open 上游段，非 dl_cancel_action 段。本池同断段仅 1 例，不满足≥2 同断段定罪，不硬凑修复，创造子未定罪，①维持挂账。健康 boot 仪器全齐（key/nav/loaded/stage 齐），仪器活。
**①计数 +1，累计 247→248**（nav/cancel/show 反复 False 致帽超时，同 s274/s278/s280/s281 计数口径）。未封版，fix29 仍定版；build EFI 还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active，宿主网络未动、Realtek 未绑（enp1s0 不存在、USB 网卡在线）。
**演示**：demo-s282.mp4 238,433B、68.5 秒真屏实录（READY/unlock True，省略池段以串口为准，sha256 29612e94beafe304）回传本机 results/ 哈希一致，同步 GitHub demos/。证据备用机 results/o152-fix29s282/ 33 文件。
**下一步候选**：整轮门禁再重跑封 fix30／猎① unlock/browser-open 输入派发面续池／9560 alive／r8169 RX（待 Realtek 冷断电）。

## §312 阶段二百八十三：整轮门禁新池封 fix30（自动衔接）
### §312.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93；①确认实捕累计 248 例（至 s282）。s281 整轮门禁 chain 七项全过但 G-B 链内 o153 halt 非零、G-D⑤ o215 r2 39/60 未封；s282 猎① cancel/show 本体两例首试通、r2 boot2 上游 unlock/browser 未开停滞 1 例、创造子未定罪。本轮新池整轮重跑，不合并旧证据、双结果均记。宿主网络不动、Realtek 不绑、geph5 不停、OCP 探针禁用。
**候选**：s283prod＝s281prod EFI e5bbaff3a9e456bd（8,055,808B，无产品变更，纯仪器不入）。纯度 F68SERREL/F67ESCX/F69REL/F75EOI 在场，F68RES/F68INJ/F67CAR/F76FRZ 缺席。
**封版门（口径沿 §116.0/§310.0，任一不过停轮不封）**：环境前置（QEMU 空闲、端口空、哈希纯度、fix29 对照 o163 9/9＋o153 3/3＋o182 17/17，对照红整轮重来双记，上限三轮）；G-B o153 三跑各 3/3、halt/wedge/kill 全零；G-C chain 七项 o163→o164→o157→o181→o182→o153→o215（o164/o157/o181 全 PASS，o163/o182 链内红复跑须全 PASS，链内 o153 计 G-B、o215 计 G-D⑤ run1）；G-D val 4 boot＋o215 两跑均值≥55 单跑≥45、halt≤2 且 HB 递增、wedge 未恢复 0、kill≤2、ESC 0、val open≥2/4；①签名监测（wedge+TCP=0/navfail+HB 冻结/spin）命中停轮计 FAIL，248 起增记；o177 ≥15/17 不可省。中途硬红停轮不烧余项。执行序 pre→val→chain→o153 补跑→o215 补跑→o177。证据 results/o152-fix30s283/，.done 断点续跑，未封 build EFI 还原 fix27。driver s283-driver.sh 由 s281 派生 sed s/s281/s283/g。
**交付**：全过封 P11-fix30 三件套传 Drive「Alex OS镜像」回读核验、GitHub 同步、demo-s283.mp4；任一 FAIL 如实记未封、fix29 仍定版、演示仍录同步。
### §312.1 裁决（2027-01-02 收官）：chain o181/o153 硬红，未封 fix30，fix29 仍定版，①累计 248 不变
**环境前置 PASS（一轮）**：fix29 对照 o163 9/9、o153 3/3、o182 17/17，签名全零。候选 s283prod e5bbaff3a9e456bd 纯度核过。
**G-D val 56/60**：13/13、16/16（boot2 halt=1，halt 后 [F64HB] 57 行递增）、10/14（boot3 b5 nav loaded=False×2、audio beacon []，HB tick 递增、boot 完成）、17/17；browser open 4/4，wedge/esc/spin/kill 全零，halt_boots=1。
**G-C chain 硬红 FAIL**：o163 7/9（round1/2 https bytes=[]、nav 均 True）、o164 12/12、o157 4/4、o181 10/11（boot2 lsread beacon none、serial hlt=1 且其后 HB 在场）、o182 17/17、o153 1/3（T1 form-get/T2 form-post nav 均 False、tcp=0、HB tick 递增至 0xB05、boot 完成）、o215 run1 54/60（boot4 nav_fire norange.bin submit 两试 False）。o181 非全 PASS＋o153 非 3/3 属 §312.0 中途硬红，rest 未跑（o163 复跑、o153 run2/3、o215 r2、o177 均未执行），G-B 仅链内一跑 1/3，G-D⑤ 仅 run1 54/60 未齐两跑，o177 未验。chain 串口 wedge/esc/spin 全零，freeze-sig 无。
**①不增记，累计仍 248**：wedge+TCP=0/spin 签名零现；val/chain 各 nav/beacon False 均伴 HB tick 持续递增且 boot 完成、非冻结/帽超时，同 s279 口径不计①；创造子未定罪。
**未封 P11-fix30，fix29 仍定版**；三件套未打包未传 Drive。build EFI 还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active，宿主网络未动、Realtek 未绑（enp1s0 不存在、USB 网卡在线）。
**演示**：demo-s283.mp4 234,641B、67.0 秒真屏实录（READY/unlock True，省略门禁段以串口为准，sha256 1695cc00d0f1eca6）回传本机 results/ 哈希一致，同步 GitHub demos/。证据备用机 results/o152-fix30s283/ 37 文件。
**下一步候选**：猎① chain o153 form nav/tcp=0 面续池／整轮门禁再重跑封 fix30／9560 alive／r8169 RX（待 Realtek 冷断电）。

## §313 阶段二百八十四：猎① chain o153 form nav/tcp=0 面续池（自动衔接）
### §313.0 预登记（落盘后不事后改）
**背景**：fix29 定版（P11-fix29＝s93），①确认实捕累计 248 例（至 s283）。s283 整轮门禁未封 fix30：G-D val 56/60、chain o181 10/11＋o153 1/3 硬红停轮；o153 T1 form-get/T2 form-post nav 均 False、tcp=0、HB tick 递增至 0xB05、boot 完成，①不增记。宿主 Realtek（enp1s0）仍楔住待冷断电（用户定 1月4号）、靠 USB 网卡在线，本轮宿主网络不动、Realtek 不绑、geph5 绝不停、OCP 探针禁用。已证伪勿重试 ap1/serial_unlock/swclr/H2/H3；sw_inflight 不撤、streak 强清不门控。
**源码/测试判读**：o153 nav() 点地址栏（300,85）打 URL+回车，40 秒等 [BROWSE] loaded bytes=；False 且 tcp=0 分三路：①key 输入未达 browser（地址栏点击/打字派发段，[S261] key-enter 缺席）；②key 达而 nav-enter 缺席（browser_key 尾段）；③nav-enter 在场而 [TCP]/loaded 缺席（load_inner/网络发起段）；④loaded 在场而 submit 缺席（表单点击/submit 段）。s283 prod 无 diag 仪器（S261 全 0、BROWSE open=1、submit=0、tcp=0），本池 s266diag 仪器在树可分段。串口交错拼接解析假象不计产品故障、不计①。
**仪器（verify-only，复用 s266diag EFI 002ce3adf1239967）**：[S261] key/nav、[S244] step、[S237] stage、[S258] alive/hbstate/stale、[S266] zerotail、[S247] focus、[S251] sum。判读表同上四路；wedge+TCP=0→冻结签名；全齐且 o153 3/3 为仪器活、目标形态零复现如实记率。
**样本与判据**：diag 池 o215 两跑＋o153 六跑＋o177 一跑（.done 断点续跑，每跑独立状态目录、清大盘只留 serial.log，证据备用机 results/o152-fix29s284/），o177 17/17 口径。捕获定义：nav 停滞伴 HB 冻结/帽超时、或 wedge+TCP=0、或 spin、或 cancel/show/nav 反复 False 致帽超时，同 boot 计①命中增记（248 起）；单项 False（form nav False/tcp=0）但 boot 完成且 HB 递增者如实记断段、不计①。捕获≥2 同断段→卡点层定罪；单例不定罪；0 捕获如实记。form nav False 同断段≥2 例（不计①口径）亦记层定位。不硬凑修复，修复仅定罪后最小修复；FAIL 不改判据、不合并旧证据。ESC 硬红停轮。演示 demo-s284.mp4（30–90 秒真屏实录，READY/unlock 核验，省略池段注明以串口为准）存本机 ~/workspace/longos-419/results/ 并同步 GitHub alex-os，未封版 build EFI 还原 fix27。
**纪律**：不动宿主网络/服务/存档，geph5 绝不停；备用机 KVM 正式跑；同一时刻只跑一场 QEMU；杀 QEMU 按 PID 禁 pkill -f；无残留。
### §313.1 裁决（2027-01-02 收官）：o153 form nav/tcp=0 本池零复现，捕获上游输入派发停滞 1 例，创造子未定罪，①累计 249
**池**（复用 s266diag EFI 002ce3adf1239967，备用机 KVM）：o215 r1 rc=124（boot2 帽超时无 RESULT，boot3/boot4 未及）、r2 rc=0 56/60；o153 六跑全 3/3；o177 17/17；ESC/spin/stale 全池 0。
**form nav/tcp=0 判读**：o153 六跑 key-enter=2、nav-enter=3、nav-loaded=3、browseloaded=4 全齐，T1/T2 nav 与 submit 全通，s283 chain o153 form-get/form-post nav False＋tcp=0 形态本池零复现（0/6），仪器活；不合并旧证据定罪，form 段无罪证据仅限本池率。
**捕获 1 例**（o215 r1 boot2）：READY/unlock/browser open 均 True，但 big.bin DLP submit 两试 False、cancel-0/show 反复 False 至帽超时；串口 key-enter/nav-enter/nav-loaded/browseloaded 全 0、tcp=0、submit=0，s248bad=2，[F64HB] tick 递增至 0xA51、h2 2→26 非冻结。按 §313.0 判读表断在输入派发段（key 未达 browser），与 s282 r2 boot2 同层（该例 unlock/open 亦 False），但不合并旧证据、本池同断段仅 1 例，不满足≥2 同断段定罪，不硬凑修复，创造子未定罪，①维持挂账。o153 run5 kill=1/badsave=1/s246rel=1 但 3/3 完成，如实记不计①。
**①计数 +1，累计 248→249**（nav/cancel/show 反复 False 致帽超时，同 s274/s278/s280/s281/s282 计数口径）。未封版，fix29 仍定版；build EFI 还原 fix27（07f59b6d5fc19252），无 QEMU 残留，geph5 active，宿主网络未动、Realtek 未绑（enp1s0 不存在、USB 网卡在线）。
**演示**：demo-s284.mp4 225,920B、67.5 秒真屏实录（READY/unlock True，省略池段以串口为准，sha256 48ea28f24f6829d4）回传本机 results/ 哈希一致，同步 GitHub demos/。证据备用机 results/o152-fix29s284/ 33 文件。
**下一步候选**：整轮门禁再重跑封 fix30／猎①输入派发 key 未达面续池／9560 alive／r8169 RX（待 Realtek 冷断电，1月4号）。
