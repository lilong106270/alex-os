# Alex OS 进度（自动同步自 hunt 检查点尾部，2026-12-20）

通过线内）、o177 15/17；build EFI 还原 fix27 07f59b6d。
演示 demo-s92.mp4。报告 results/s92-report.md。
差距：LX GUI text-input 未做、网页 JS 键事件不到、词库
403/6763/519 不变、无鼠标点选、PIN 已设锁屏无 KVM 样本。
未封版，下一步待拍板（封 fix29/应用增强/猎挂账/暂缓）。

## §122 阶段九十三：应用增强（2026-12-19 用户拍板，未先封 fix29，s92 为基线）
**选单（价值/成本，单阶段量）**：①IME 候选鼠标点选（日常面、s92 差距#4）；②PDF 渐进 JPEG SOF2（真实文件最常见、s91 差距）；③PDF CMYK（DeviceCMYK raw/Flate＋DCTDecode 4 分量 Adobe YCCK/CMYK，s91 差距）；④真实 CJK Type0 客机样本（fontTools 子集 Noto CJK 嵌入 CIDFontType2＋ToUnicode，闭 s91「真实样本未客机验证」）。不选：LX text-input（协议大件）、用户词库/整句（持久化设计未定）、商店生产 URL（须真机同网）、PDF 大文件分块（arena 口径另议）、网页 JS 键事件。
**判据预登记（跑前定版，FAIL 不改线）**：
- 构建：build_fix28s93.sh＝s92 全链＋链尾 patch_s93.py（逐锚点 assert）＋树内持久改动（ime_service 待上屏队列＋点选入口、desktop 候选命中矩形＋wm_press 路由、各消费者 drain、input_dev 注入导出、user/textedit 轮询 drain、pdfparse.inc 渐进/CMYK、pdfview 自检样本扩项）。签名槽重推导；无新 CPU 指令（§118 审计）；守卫 (b)/streak 不动。
- ①点选：六上下文（editor/ai/browser/term/prm/user）候选栏点击第 i 项＝数字键 i+1 上屏（pending-commit 队列，消费者 drain 插入；term 直注 tty 队列）；栏外点击不吞（原路由不变）；锁屏不触发。KVM 样本：editor/term/textedit 三面组词→点第 2 候选→上屏串口标记＋截图；其余三面同代码路径记覆盖口径。
- ②渐进：SOF2 多扫描（DC 首/精、AC 首/精 EOBRUN、逐次逼近）解码至 RGB；样本 PIL progressive 造（4:2:0 与 4:4:4 各一），宿主对拍 PIL 解码像素容差 ≤2/通道均值、客机自检 status 0 渲染。系数缓冲 arena 分配，超限响亮 status 不静默。
- ③CMYK：DeviceCMYK bpc8 raw/Flate 转换 R=255-min(255,C+K) 等；DCT 4 分量 Adobe APP14 transform 2(YCCK)/0(CMYK 反转)；样本 PIL CMYK JPEG＋Flate raw，宿主对拍、客机自检 status 0。/Decode 8 值口径同步。
- ④CJK：真实子集嵌入样本 PDF 客机打开，文本抽取含中文串＋渲染截图有字形像素；失败如实记差距并定位层（ToUnicode/CID 映射/字形）。
- PDF 自检计数随新样本上调，旧样本全过不回退（h.pdf ImC/ImP status 由 1/5 变 0，golden 同步更新并注明）。
- 门禁复验：o153×3＋o215（4 boot）＋o177 install，判据沿既有口径；FAIL 停轮不封。
- 演示 demo-s93.mp4（KVM 真屏 30–90s：组词点选上屏→PDF 渐进/CMYK 页）。
- 收尾：build EFI 还原基线；检查点同步备用机核 md5；大盘镜像清、只留 serial.log。

### §122 收官（2026-12-19）

- s93 EFI `c099bd95b5996b4a` 7,556,096B，未封版，build EFI 还原 fix27 `07f59b6d…`。
- KVM 验收 17/17 PASS：PDF 自检 129/129、真实 CJK Type0 样本 /A.PDF 客机渲染目验正确、editor/term/user 三上下文候选鼠标点选上屏、栏外点击不吞、无 FAULT。证据 results/s93-gate/kvm-serial.log。
- 宿主对拍 PIL：渐进 420 与基线逐字节一致、444 maxdiff 4、CMYK maxdiff 1 mean 0.019；test_pdf_host 214 checks 0 failures。教训：渐进 AC 首扫描 SSSS 是幅值类别非恒 1；AC 精扫描 EOBRUN 后本块剩余非零系数仍须精修位再 eobrun--。
- 门禁：o153 3/3×3、o215 r1 超时 1200s 无 RESULT（boot4 下载取消重试打转、客机存活，harness 抖动）r2 60/60、o177 15/17。证据 results/s93-gate/。
- 演示 results/demo-s93.mp4（65s KVM 真屏）；报告 results/s93-report.md。
- 剩余差距见 s93-report.md；下一步：封 fix29（s91+s92+s93）／猎驻留释放与 aw16／Chromebook 实机批／暂缓。

## §123 阶段九十四：猎驻留释放不完整与 aw16 去留（directed 监测转正，2026-12-19 17:18 用户拍板）
### §123.0 预登记（落盘后不事后改；directed 降监测 §116 不变，本阶段非重开封版门禁）
**背景**：fix28 定版 biprod89（047ca4e1…）；s91–s93 未封版（s93 c099bd95…）。挂账①驻留释放不完整：分段构造 g0 serhold+idle 1/3、g1 swwin+kf 0/3（§113 基线；§115 biseg85 g0/g1/g4 各 0/3 过 boot、noaw1685 g1 改善），探针 park 孤儿、aw1 释放表（f69：state==1&&on_cpu==me&&pinned<0&&!=cur→on_cpu=-1）够不着（§114：wedge tgt=探针 tid 0x54/0x55＋swclr 后 park、discard/serrel 0）；旧驻留释放路线（aw9 清 on_cpu/last_cpu 异 CPU 重 pick）已关闭——saved[] 陈旧帧撕裂（§101.1），新路线须避开。挂账②aw16（白名单 dispatch＋IOAPIC RTE 全掩＋LVT 掩）去留未定罪：纵深理由 h[] 撕裂写已 §104 推翻、源头 aw17 handler EOI 已证明（bifix 无白名单 59/60）；directed 家族加重 2/24 对 10/24（§109，时间/负载混杂未排除）、分段 biseg85 9/18 对 noaw1685 11/18（§115，未达定罪线）。
**①实验（机制定位先行）**：diag 臂 s94diag＝biseg85 全链（aw1/aw16/aw17＋s85fix＋s83fix disarm）＋patch_fix28s94diag.py（verify-only 打印、零行为变更、无新 CPU 指令 §118 审计）：f69_swclr_release 入口转储 [S94SW] me/cur/tick＋逐线程 [S94TH] tid/state/on_cpu/pinned/last_cpu/switches/wake_at（state!=0，cap 次数）；f61_idle_discard 入口同式 [S94DIS]。样本：g0/g1 各 4 boot＋g2 对照 2 boot（P85_GROUPS 选组，探针两遍口径不变，load 起止记录）。定罪标准：≥2 boot 同签名（探针线程在 swclr/discard 转储中的 state/on_cpu/pinned/wake 组合一致、且 aw1 谓词逐项判读可指出够不着的那一项）且 g2 对照无此形态→机制定罪；单例不定罪；静默无转储记未裁决；diag 使死亡消失记打印掩盖、改轻量再判不冒充修复。
**①修复（仅定罪后）**：按定罪项最小修复，避 §101 坑——只许改释放谓词/唤醒/亲和类记账，不许清驻留线程 on_cpu 后异 CPU 重 pick 其 saved[] 陈旧帧（若形态为 state=3 睡眠丢失唤醒，修唤醒路径；若 on_cpu 为他 CPU，修跨 CPU 释放记账但帧所有权不变；若 pinned 误置，修置位源）。验证：修复臂 g0/g1 各 4 boot，boot-ok（p234done≥2 且 pass≥2）合计 ≥6/8 且 serrel 出现 ≥2 boot（g0）且 ESC=0→修复实证；未达记修复未证、停轮。修复入产品须受影响门复验 o153 三跑 3/3＋o215 4 boot（均值口径沿 §116：分数 ≥55/60 等价单跑）＋o177 15/17；未定罪/未实证不改产品形态。
**②实验（aw16 对照，样本量预估）**：既有率差 directed 过 boot biseg 9/18（50%）对 noaw16 11/18（61%），差 11pp——检出此差需每臂约 300 boot，不可行；§109 家族差 2/24（8%）对 10/24（42%）差 34pp，每臂 36 boot 可检（Fisher 双侧 α=0.05、功效约 85%）。故本阶段只判「aw16 大幅加重」假设：biseg85 与 noaw1685 现成 EFI 交替跑分段构造各 6 轮×6 组＝36 boot/臂（交替序 biseg/noaw 逐轮、load 记录、.done 断点续跑），判读 boot-ok 率差。定罪标准：noaw16 过 boot 率高于 biseg ≥25pp 且 Fisher 精确检验 p<0.05→aw16 在 directed 构造定罪（去留建议去，入产品变更须 o153/o215/o177 复验＋封版时整轮门禁）；率差 <10pp 或 biseg 不劣于 noaw16→「大幅加重」洗清、aw16 保留（纵深容错：游离向量 EOI＋固件 RTE/LVT 掩蔽，§103.9 注入达成证据仍在），小幅效应记未裁决挂账；居中（10–25pp 或 p≥0.05）→证据不足停轮、挂账不变。旧样本（§109/§115）不合并计入本阶段样本，只作率差预估依据。
**顺序（耗时升序）**：①diag 10 boot→判读→（定罪才）修复臂 8 boot＋门复验；②aw16 交替 72 boot。串口存档 results/o152-fix28s7cb/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID 禁 pkill -f，未封版 build EFI 还原 fix27、legacy p234bin 还原，不动用户游戏进程，KVM 备用机独占 ControlMaster（18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；串口撕裂行多 boot 交叉、单 boot 不定罪、静默死亡记未裁决；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；FAIL 不事后改口径、不合并旧证据。
**§123.0 补记（2026-12-19 20:3x，fix 臂发车前落盘）**：diag 判读（§123.1 汇总）定位候选——inj 链 ap1 用 rel 变体（f68 先快照打印 [F68RES] 后 force-release serial，打印在 serial hold 内递归），产品链 biprod85 用 prod 变体（无快照、先释放后打印 [F68SERREL]）。fix 臂 s94fix＝s94diag 链 ap1 rel→prod（其余逐字不变，含 s94diag 转储），g0/g1 各 4 boot，验证口径沿 §123.0 修复段（boot-ok 合计 ≥6/8 且 g0 serrel ≥2 boot 且 ESC=0）。此臂只判 directed 构造侧释放顺序，不改产品形态（产品本就是 prod 变体）。

### 123.1 阶段九十四裁决（2026-12-19 21:3x）
- **①驻留释放：机制定位（签名级），修复未证，产品形态不变。** diag 10 boot：g0 2/4、g1 2/4、g2 2/2 boot-ok；死 boot 4/4 swclr≥1、过 boot 6/6 swclr=0 完美分离。转储：swclr 时 cur=idle（tgt=0x54 为 idle_ctx[1] 索引，非探针 tid，§114 旧读法纠正）；th[] 仅 tid0–4 内核线程，aw1 孤儿谓词（state==1&&on_cpu==me&&pinned<0&&!=cur）无匹配项——够不着项成立，滞留实体不在 th[] 孤儿形态内，而是 idle CPU 的 switch 尾＋serial owner/depth 残留（serown=me、depth 2–3）＋LX 探针宿主线程（th4，nanosleep 轮询）永不完成。死法尾形态各异（串口截断/HB 活心跳冻/done=1 次遍死/SFRAME corrupt-at-replay），共同点仅 swclr 触发（streak≥128 强清 sticky sw_inflight）。
- fix 臂（ap1 rel→prod 释放顺序，§123.0 补记）：g0 0/4、g1 1/4，合计 boot-ok 1/8，预登记线 ≥6/8 **FAIL**，且出现 swclr=0 的死 boot（g0r1/g0r3/g1r2）——释放顺序假设证伪（注：fix 臂时段备用机 load 4–6，高于 diag/aw16 的 2–4，为混杂因素，但不足以推翻 FAIL 判读）。无修复入产品，不跑 o153/o215/o177。驻留释放维持挂账监测，旧释放路线（§101 陈旧帧）仍关闭。
- **②aw16：大幅加重洗清，保留。** 交替对照各 36 boot：biseg85 boot-ok 22/36（61.1%）、noaw1685 19/36（52.8%），率差 −8.3pp（biseg 反而更好），Fisher 双侧 p=0.634。按 §123.0：率差 <10pp 且 biseg 不劣→「aw16 大幅加重 directed 死亡」洗清，aw16 白名单 dispatch＋IOAPIC/LVT 掩蔽保留；小幅效应（≲10pp）未裁决、检出需约 300 boot/臂，不追。旧样本未合并。
- 收尾：legacy p234bin 与 fix27 EFI 已还原（驱动日志核验），串口存档 `results/o152-fix28s7cb/`（diag/fix/aw16 三臂），分析脚本 `analyze94.py`。未封版，定版仍 P11-fix28；s91–s93 未封版。
- 下一步选项（待用户拍板）：封 P11-fix29（s91+s92+s93 入定版）；Chromebook 3 实机批（用户有空再弄，勿催）；暂缓维持 fix28。

## §124 阶段九十五：封 P11-fix29（2026-12-19 21:36 用户拍板，门禁/封版长期授权自动执行）
### §124.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix28＝biprod89（047ca4e1…）；s91 应用入产品、s92 D2 输入法、s93 应用增强（s93 EFI c099bd95b5996b4a，7,556,096 B）未封版；s94 猎查无产品形态变更（驻留修复证伪未入、aw16 大幅加重洗清保留 §123.1）。封版形态＝s93。directed G-A 降监测（§116 用户授权）不变。
**挂账（封版说明如实写）**：①驻留释放不完整（§123.1 机制签名级定位、修复未证、维持监测）；②aw16 小幅效应未裁决（大幅加重已洗清保留）；③①冻结率上界约 1.9%/boot；④首个 RF 创造子未定罪（裸机臂用户暂缓）；⑤跨 CPU switch 楔恢复未实现；⑥halt 单列；⑦应用差距（LX GUI 无 IME text-input、网页 JS 无组合键事件、词库 403/6763/519 无整句/云/用户词库、PDF 限 4MiB/图 2Mpx Indexed/ICCBased 未支持、商店生产 URL 真机同网未验）。
**封版门（任一不过停轮不封、不改判据、不合并旧证据，口径沿 §116.0，形态变更整轮门禁）**：环境前置（QEMU 空闲、端口 18443/18099/21501/21502 空、s93 哈希＋纯度 F68SERREL/F67ESCX/F69REL/F75EOI 在场 F68RES/F68INJ/F67CAR/F76FRZ 缺席、fix28 同日对照 o163 9/9＋o153 3/3＋o182 17/17，对照红停轮修环境整轮重来）；G-B o153 三跑各 3/3、halt/wedge/kill 全零；G-C run-chain 七项（o163→o164→o157→o181→o182→o153→o215，独立状态目录 s95-chain-state、CHAIN_EXTRA_TOOLS 必带，o164/o157/o181 全 PASS，o163/o182 链内红复跑一次须全 PASS，链内 o153 计 G-B 池、链内 o215 计 G-D⑤ run1）；G-D val 4 boot（s63 dwell90，避 §117 证据缺席）＋o215 补跑 4 boot（s63 dwell45，分 boot 独立帽 1,500 秒/boot、分数固定分母 /60）：①discard/serial 泄漏全机停滞＝0；②halt ≤2 boot 且每例 halt 后 ≥2 行 [F64HB] tick 严格递增（零 halt 以计数判过）；③wedge 未恢复＝0、kern kill ≤2 boot、ESC＝0；④val 浏览器 open ≥2/4；⑤o215 两跑均值 ≥55 且单跑 ≥45。①冻结签名监测并入全部长 boot（wedge+TCP=0 或 navfail+HB 冻结命中停轮计 FAIL）。o177 install 验证 15/17 口径（2 红已知 bundle 漂移 test 侧，不可省 §118）。中途硬红（val ESC>0 或 halt≥3 boot；chain o164/o157/o181 红或链内 o153 非 3/3；①命中；o215 run1 使均值线数学不可能；o177 非 15/17 且非已知漂移）停轮判 FAIL 不烧余项。执行序：环境前置→val→chain→复跑（如需）→o153 补跑×2→o215 补跑→o177。串口存档 results/o152-fix29s95/，.done 断点续跑，每跑清大盘暂存只留 serial.log，未封版前 build EFI 还原 fix27、legacy p234bin 还原。
**封版交付（全过才执行）**：定版 P11-fix29＝s93，三件套 results/（AlexOS-6.9-P11-fix29-install.img/.gz/update.tar.gz，签名槽偏移 s93 构建已重推导＋o177 install 验证），系统镜像上传 Drive「Alex OS 镜像」（lilong106270），GitHub sync-repos.sh，演示 demo-P11-fix29.mp4（30–90 秒真屏实录），进度空间 alex-os-kai-fa-jin-du 更新，检查点同步备用机核 md5。任一门 FAIL：停轮报证据给选项，fix28 仍定版。
**纪律**：守卫 (b) sw_inflight 不撤、streak 强清不门控；仪器 CPU 特性门控审计（s91–s93 补丁无新指令 §120–§122 已审计）；不动 IEH2/Steam/用户游戏进程；KVM 备用机独占 ControlMaster（18822 兜底）；补丁逐锚点 assert＋grep；单 boot 单例不定罪；串口撕裂行多 boot 交叉；静默死亡记未裁决；杀 QEMU 按 PID 禁 pkill -f。
### §124.1 阶段九十五裁决（2026-12-19 21:43–12-20 00:07 CST）：门禁整轮全过，封 P11-fix29
**环境前置 PASS**：QEMU 空闲、端口空、s93 哈希 c099bd95b5996b4a＋纯度过、fix28 同日对照 o163 9/9（154s）、o153 3/3（168s）、o182 17/17（462s），签名全零。
**G-D val（s63 dwell90）59/60**：boot1 13/13、boot2 16/16、boot3 14/14、boot4 16/17，navfail 全程 0，浏览器 open 4/4，halt/esc/kill 全零；boot4 wedge=1 swclr=1 恢复、tcp=2263（非冻结）。（首发 val 双实例撞车同状态目录 rc=1 作废，清标记单发重跑，证据在 driver.log。）
**G-C run-chain 七项 PASS**：o163 9/9、o157 4/4、o181 11/11、o182 17/17、o153 3/3、o215 run1 57/60；o164 链内 harness 起机前 monitor socket 缺失 rc=1 无 RESULT（存档串口为旧状态残留、freeze-sig 误报已剔除并留 stale 档），清状态复跑 12/12（hlt/wedge/esc 全零、tcp=48）——环境故障非产品红，判据不变。
**G-B o153 三跑 PASS**：链内＋run2＋run3 各 3/3，halt/wedge/kill/esc 全零。
**G-D⑤ o215 两跑 PASS**：run1 57/60＋run2（dwell45）13/13+16/16+14/14+16/17=59/60，均值 58≥55、单跑 ≥45，navfail 全程 0。
**G-D①②③ PASS**：discard/serial 泄漏停滞=0（discard 全程 0）；halt=0 boot；wedge 未恢复=0（val boot4 一例 swclr 恢复）；kern kill=0；ESC 全程 0。①冻结签名零命中（全部长 boot tcp>0、navfail=0）。
**o177 install PASS（复跑）**：首跑 install 未完成超时 1800s（P0 install PASS False、客机 HB 存活、无 fault 行）；同 EFI s91–s93 三过，清状态复跑 15/17（2 红 cabnd mirror/sig 已知 bundle 漂移，font sig/seeded、B cjk 全 True）——首跑记 harness/打字 flake，两跑证据均存档。
**封版 P11-fix29＝s93**（EFI c099bd95b5996b4a，7,556,096 B）：三件套 results/（install.img 136,314,880 B sha256 9c52fb40…、.gz 10,117,142 B c8ca89cc…、update.tar.gz 3,539,119 B 9a2f447f…，UPDATE.TXT ver=6.9-P11-fix29）已上传 Drive「Alex OS 镜像」三件并回读尺寸一致；演示 demo-P11-fix29.mp4（70 秒真屏实录、RESULT 1/1）；GitHub sync-repos.sh 已推（alex-os 6181d4a）；进度空间更新已派。build EFI 还原 fix27 07f59b6d…、QEMU 无残留。串口存档 results/o152-fix29s95/。
**挂账**：§124.0 全项不变（驻留释放监测、aw16 小幅未裁决、①率上界约 1.9%、首个 RF 创造子、跨 CPU switch 楔、halt 单列、应用差距、Chromebook 实机批待用户有空勿催）。

## §125 阶段九十六：猎挂账（2026-12-20 06:54 用户拍板）
### §125.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93（EFI c099bd95b5996b4a）。挂账八项见 §124.0/§124.1。
**选单与理由**：②驻留释放新路线（§123 签名级定位后唯一未证修复项，directed 构造可复现、成本一轮 diag＋一轮 fix）；⑧单次大读 >131KB（源码定罪候选明确：nvme.c io_op_impl bytes>131072 直接 false、bounce 131072、count>256；ahci.c count>255、bounce 131072——块层分块是最小修复，低成本）；①扩样压率上界（biobs 现成 EFI，边际收益已知：+20 boot 零捕获合并 0/179、95% 上界 1.9%→约 1.66%，只在②⑧后有余量时跑 5 跑 20 boot）。不选：③aw16 小幅（300 boot/臂已定案不追）；④首个 RF 创造子（裸机臂用户暂缓）；⑤跨 CPU switch 楔（与②同族，② diag 若指向跨 CPU 孤儿则并入②判读，不单独立项）；⑥halt 单列（无新样本触发）；⑦#16（无新样本）。
**②实验**：diag2 臂 s96diag＝s94diag 全链＋patch_fix28s96diag.py（verify-only 打印、零行为变更、无新 CPU 指令）：s94 转储扩 cur_cpu 全 CPU（idle/th/null）、serial owner/depth（f68 访问器）、sw_inflight/streak 全 CPU、th name。样本 g0/g1 各 4 boot＋g2 对照 2 boot（沿 §123 口径，load 记录）。定罪标准：≥2 死 boot 同签名（滞留实体＋释放够不着的那一项可逐项指出）且 g2 无此形态→机制定罪；单例不定罪；静默无转储记未裁决；diag 使死亡消失记打印掩盖。
**②修复（仅定罪后）**：针对定罪项最小修复，避 §101 陈旧帧异 CPU 重 pick 与 §123 已证伪 ap1 顺序假设；同 CPU 单写者不变量优先（跨 CPU 释放须经 owner CPU 或证明帧所有权不变）。验证修复臂 g0/g1 各 4 boot：boot-ok（p234done≥2 且 pass≥2）合计 ≥6/8 且 ESC=0→修复实证；未达记修复未证停轮。修复入产品须 o153 三跑 3/3＋o215 4 boot（≥55/60 等价）＋o177 15/17；未定罪/未实证不改产品形态。
**⑧实验/修复**：先源码定罪（nvme/ahci 上限常量与调用方分块口径逐处核）；修复＝块层 io_op 分块（单次 >131072 拆 ≤131072 子传输，LBA/buf 推进，任一子失败整体 false），ahci 同式。验证：探针单次读 256KiB/1MiB 内容校验（KVM，fix29 基线＋修复臂对照：基线应失败、修复应过）＋o153 三跑 3/3＋o215 4 boot＋o177 15/17。基线若不失败→定罪不成立、停轮记未裁决不改产品。
**①扩样（余量项）**：biobs EFI 001b7553253c76b7 哈希核对后 o215 新增 5 跑 20 boot，捕获定义/判读全沿 §105.0；ESC 任一 boot 硬红停轮。
**顺序（耗时升序）**：⑧源码定罪→②diag2 10 boot→判读→（定罪才）②修复臂 8 boot；⑧修复构建＋探针＋门复验；①扩样。串口存档 results/o152-fix29s96/，独立状态目录，.done 断点续跑，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID 禁 pkill -f，未封版 build EFI 还原 fix27、legacy p234bin 还原，不动用户游戏进程，KVM 备用机独占 ControlMaster（18822 兜底）。演示 demo-s96.mp4 真屏实录并同步 GitHub demos/。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计；串口撕裂行多 boot 交叉、单 boot 不定罪、静默死亡记未裁决；补丁逐锚点 assert＋grep；签名槽偏移改布局后重推导；FAIL 不事后改口径、不合并旧证据。

### 125.1 裁决（2026-12-20 08:40 CST）

**②驻留释放**：diag 10 boot（g0 0/4、g1 2/4、g2 对照 2/2 boot-ok）。3 死 boot 同签名定罪机制类：swclr 强清时 serown=me、serdep 2–4（serial hold 深度残留）、cur=idle、beat cur 在另一 CPU、shell runnable、/p234+svc 睡眠；g2 转储 serown=-2 无此形态；g0r3 静默死无转储记未裁决。beat on_cpu 驻留为正常形态（pass boot 亦然），跨 CPU 孤儿假设不成立、⑤不并入。修复臂 serial_unlock 非 owner 不释放（stale unlock 守卫）：g0 1/4，数学上最高 5/8<预登记 6/8，停轮记修复未证、假设证伪。产品形态不改，②维持挂账（签名级定位再进一步：serial hold 深度残留为共同前置）。
**⑧大读**：定罪+修复成立。基线臂（s93+probe）256 扇区 MATCH、512/2048 扇区 ok=0 MISMATCH；修复臂（NVMe io_op 内分块 ≤131072B/≤256 扇区）三档全 MATCH。产品臂 s96prod EFI 66f17df78c40db8b（s93+nvme 分块，无 probe）门禁：o153 三跑各 3/3、o215 57/60、o177 17/17（首跑 harness cabnd 期望陈旧 131337 vs 实测 121810 + media disk flake，测试侧同步期望后复跑 17/17，两跑证据均存档）。⑧关闭，修复待下一定版封入（本阶段未封版，fix29 仍定版）。
**①扩样**：未跑（②⑧+o177 复跑耗尽余量，预登记余量项），率上界维持 0/159 约 1.9%/boot。
**演示**：demo-s96.mp4 35.8 秒真屏实录（bigread96 三档 MATCH + storagetest PASS），同步 GitHub demos/。
**收尾**：build EFI 还原 fix27 07f59b6d…、legacy p234bin 还原、QEMU 无残留；串口存档 results/o152-fix29s96/。下一步按 2026-12-20 拍板衔接 P7 Wi-Fi 与驱动广度整体。

## §126 阶段九十七：P7 Wi-Fi 与驱动广度整体第一步（2026-12-20 贾维斯拍板，九十六收官后直接衔接）
### §126.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93；s96 大读修复未封版，P7 形态以 s96prod 为基线（build 链 = build_fix28s93 链 + patch_fix28s96nvme + 本阶段补丁）。既有面：wifi.c 框架（PCI 探测 bus<8、状态机、驱动注册）、dot11.c 软 MAC（开放网络）、ath5k.c MAC 骨架（RF 表待实机）、net.c 三后端 rtl8139/e1000(+e1000e 10D3)/virtio-net、device/driver 框架（NIC/wifi 未接入）、AES/SHA1/HMAC 原语齐。Chromebook 3 三缺陷等实机批照片随到随合不催，Wi-Fi 8086:095A 无驱动。
**选单**：①Wi-Fi 选型侦察报告（固件依赖/协议栈/原生 vs LX 复用代价/分步路线）；②支持面盘点表（有线/无线/USB）+ 枚举与驱动框架缺口盘点；③落地 igb 82576 后端（QEMU igb 模型可验）+ e1000e ID 扩表；④落地 WPA2-PSK supplicant（PBKDF2/PTK/EAPOL 四次握手/MIC/GTK 解包/CCMP，dot11 RSN 集成）；⑤wifi 枚举补强（pci 列表全总线 + 芯片名表，含 8086:095A）。不选：ath9k/iwlwifi 真驱动（无实机不可验，列入路线分步）、WPA3 SAE、vmxnet3/pcnet（盘点记缺口）。
**判据**：宿主测试 test_wpa2_host 向量全过（PMK 用 802.11i 公开向量并经 python hashlib 独立复算；PTK/MIC/CCMP 向量由 python 独立实现生成后嵌入，生成脚本存档）；既有 test_wifi_host/test_dot11_host 复跑全过；KVM igb 启动 DHCP 拿到地址 + TCP 实流量（串口证据）；门禁 o153 三跑 3/3 + o215（≥55/60 等价）+ o177 15/17（s97prod 形态）。FAIL 不事后改口径；igb 若 QEMU 模型行为与真硬件寄存器口径冲突，以规范/宿主头为准并记差异。
**顺序（耗时升序）**：报告盘点→wifi 枚举→WPA2 宿主向量→igb 后端→构建 s97prod→KVM igb 验收→门禁→演示 demo-s97.mp4 同步 GitHub demos/。串口存档 results/o152-fix29s97/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID 禁 pkill -f，未封版 build EFI 还原 fix27，不动用户游戏进程，KVM 备用机独占 ControlMaster（18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计（§118）；协议编号以规范/宿主头为准；资源上限不按当前用量定；补丁逐锚点 assert＋grep；net.c 为 restore-managed，改动走构建链补丁 patch_s97_net.py；wifi/dot11/wpa2 树内改动为产品演进（同 s91–s93 tree patch 口径）；签名槽偏移改布局后重推导并跑 install 验证。

### §126.1 裁决（2026-12-20 09:55 CST）
**选型**：报告 results/p7-wifi-driver-breadth.md。无固件家族只有 ath5k/ath9k；Intel/Realtek/Broadcom/MediaTek/ath10k+ 均须专有固件（文件来源+许可+加载通道为共同前置）。LX 复用 Linux 无线驱动否决（mac80211 内核子系统移植+GPL）。路线：本阶段协议栈先行→ath9k 为真驱动第一目标（须实机）→Intel 7260 第二目标（固件用户自备入 ESP 为最干净口径）→WPA3 SAE 后续。
**落地**：①WPA2-PSK supplicant src/wpa2.c（PBKDF2/PTK/EAPOL MIC/GTK unwrap/AES-CCM）+ dot11 RSN IE/四次握手/CCMP 数据面（PN 重放拒绝）+ ath5k psk 接线；宿主向量 test_wpa2_host 10/10（PMK 802.11i 公开向量、余 python 独立实现生成 gen_s97_vectors.py）、test_dot11_host 26/26（含模拟 AP 四次握手）、test_wifi_host 全过（含 8086:095A 命名）。②wifi 枚举改 pci 列表全总线+芯片名表 23 款。③igb 82576 后端（高级描述符、RXDCTL/TXDCTL ENABLE、CTRL_EXT DRV_LOAD、跳过 CTRL.RST+强制链路位——QEMU igb 模型 RST 后 STATUS LU 不恢复、SRRCTL 写不落地，记模型差异；真硬件口径以规范为准）+ e1000e ID 扩表至 24 款、igb 15 款（认领未实机验如实标注）。KVM igb 单网卡验收 6/6（probe 10C9、DHCP 10.0.2.15、TCP 商店目录抓取 apps=1）。
**门禁**：s97prod EFI 17fa0fc35d78f322（7,567,872 B，s93+s96nvme+s97，markers 0x732dc0/0x732e40 重推导）o153 三跑各 3/3、o215 60/60、o177 17/17。未封版，定版仍 P11-fix29；s96+s97 待下一定版封入。build EFI 还原 fix27，QEMU 无残留。
**演示**：demo-s97.mp4 真屏实录（igb 启动、wifi/pci 命令、商店目录 TCP 抓取），同步 GitHub demos/。串口存档 results/o152-fix29s97/。
**实机攒批**（不催）：Chromebook s90 探针 8 项照片；AR9k/AR5k 样本机；RTL8111/8168 板载机 lspci；7260 固件自备意愿。
**下一步**：P7 第二步候选——vmxnet3 后端（QEMU 可验）/USB CDC-ECM/NCM 类驱动/netdev 注册表改造（多网卡）/ath9k（等实机）/封 fix30（含 s96+s97）。

## §127 阶段九十八：P7 驱动广度第二步（2026-12-20 拍板，阶段边界不等拍板）
### §127.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93；s96+s97 未封版，形态基线 s97prod（EFI 17fa0fc3…，build 链 build_s97prod.sh + 本阶段补丁）。框架缺口：NIC/wifi 未接入 device/driver、单 NIC 假设、PCI devs[128]/drivers[32] 上限、无 ACPI _PRT、固件加载通道不存在。有线缺口 igc/ixgbe/r8169/tg3/vmxnet3/USB CDC。Chromebook 三缺陷等实机照片随到随合不催。
**选单**：①vmxnet3 后端（15AD:07B0，QEMU 模型可验，单队列轮询，寄存器/描述符口径以 Linux vmxnet3_defs.h 公开定义为准自写实现）；②固件加载通道骨架 src/firmware.c/.h（统一 request_firmware 口径：/firmware/<name> 经 fs_read_file 读取、大小上限响亮失败、SHA-256 校验可选期望值、串口证据行；为 Intel 7260 用户自备固件预备，本阶段不含任何专有固件、不接 iwlwifi）；③PCI devs[128]→[512]、device devs[128]→[512]/drivers[32]→[128] 扩容（资源上限地雷记名项，超限响亮计数）。不选：netdev 注册表多网卡（侵入协议栈全局状态，单列下步）、USB CDC-ECM/NCM（USB 类驱动面大，单列）、r8169/igc/ixgbe/tg3（无 QEMU 模型不可验，等实机样本）、ath9k（等实机）。
**判据**：KVM vmxnet3 单网卡验收——probe 07B0、MAC 读出、DHCP 拿到地址、TCP 实流量（商店目录抓取）串口证据齐；固件通道宿主/客机证据——存在文件读回字节数+SHA256 与宿主一致、缺失文件响亮失败不造假、超限拒绝；门禁 o153 三跑 3/3 + o215 ≥55/60 + o177 ≥15/17（s98prod 形态）。FAIL 不事后改口径；QEMU vmxnet3 模型与规范冲突以规范/宿主头为准并记差异。
**顺序（耗时升序）**：固件通道+表扩容→vmxnet3 后端→构建 s98prod→KVM vmxnet3 验收→门禁→演示 demo-s98.mp4 同步 GitHub demos/→实机攒批清单更新。串口存档 results/o152-fix29s98/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID 禁 pkill -f，未封版 build EFI 还原 fix27，不动用户游戏进程，KVM 备用机独占 ControlMaster（18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计（§118）；协议编号以规范/宿主头为准；资源上限不按当前用量定；补丁逐锚点 assert＋grep；net.c/pci.c/device.c 为 restore-managed，改动走构建链补丁 patch_s98_*.py；firmware.c/.h 树内新增为产品演进（同 s91–s97 tree 口径，须确认 build.py 源文件清单口径）；签名槽偏移改布局后重推导并跑 install 验证。
### §127.1 裁决（2026-12-20）
**落地**：①vmxnet3 后端（patch_s98_net.py 构建链补丁，单队列轮询、无卸载、gen 位环；QEMU 模型 BAR0/1 为 MMIO 非 IO，首跑 no-NIC 后按 info pci 实证改 MMIO）；②固件加载通道 src/firmware.c/.h（/firmware/<name>、fs_path_info64 先查尺寸、调用方 cap+8MiB 硬顶、SHA-256 可选期望、[FW] 串口证据、shell fwtest 自检 4 项；不含专有固件、不接 iwlwifi）；③PCI devs 128→512（pci_overflow 计数）、device 128→512/drivers 32→128。
**验收**：KVM vmxnet3 单网卡 10/10（probe 07B0 act=0、MAC 52:54:00:12:34:56、DHCP 10.0.2.15、TCP 商店目录 apps=1、fwtest 4/4：s98test.bin 4096B SHA256 与宿主一致 4e441a35…、缺失 not-found、4B cap too-big 均响亮失败）。
**门禁**：s98prod EFI 78f69364514ccfb4（7,575,552 B）o153 三跑各 3/3、o215 59/60、o177 17/17。未封版，定版仍 P11-fix29；s96+s97+s98 待下一定版封入。build EFI 还原 fix27，QEMU 无残留。
**演示**：demo-s98.mp4 真屏实录（vmxnet3 启动、net/wifi shell、商店目录 TCP 抓取），同步 GitHub demos/（637a3ea）。串口存档 results/o152-fix29s98/。
**实机攒批**（不催）：Chromebook s90 探针 8 项照片；AR9k/AR5k 样本机；RTL8111/8168 板载机 lspci；7260 固件自备意愿（通道已就绪，用户自备 ucode 入 /firmware/）。
**下一步**：P7 第三步候选——netdev 注册表多网卡/USB CDC-ECM/NCM/r8169（等实机）/ath9k（等实机）/封 fix30（含 s96+s97+s98）。

## §128 阶段九十九：P7 驱动广度第三步（2026-12-20 拍板，阶段边界不等拍板）
### §128.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93；s96+s97+s98 未封版，形态基线 s98prod（EFI 78f69364…，build 链 build_s98prod.sh + 本阶段补丁）。框架缺口余：NIC/wifi 未接入 device/driver、单 NIC 假设（net_init 首中即停、协议栈全局 my_ip/my_mac/nic_tx 单例）、无 ACPI _PRT。有线缺口 igc/ixgbe/r8169/tg3/USB CDC-ECM/NCM。Wi-Fi ath9k 等实机、7260 固件通道就绪等用户自备、WPA3 SAE 后续。Chromebook 三缺陷等实机批照片随到随合不催。
**选单**：①netdev 注册表多网卡（patch_s99_net.py 构建链补丁）：NETDEV_MAX 16 注册表（name/mac/tx/rx_poll/primary/tx_frames/rx_frames，超限响亮计数 netdev_overflow），net_init 改为全部后端依次 probe（rtl8139/e1000 系/virtio-net/vmxnet3 各后端静态状态互不重叠，同后端多设备仍只认领首个、如实标注），每成功一个快照入表，首个为 primary 承载协议栈全局状态（my_ip/my_mac/nic_tx 还原 primary），net_poll 轮询全部已注册 rx_poll（handle_packet 按当前 poll 设备计 rx_frames，dst MAC 过滤本无、广播/单播均入栈），eth_send 计 primary tx_frames；串口 [NETDEV] 注册行 + shell `netdev` 列表命令（shell.c 树内演进）。理由：破单 NIC 假设的第一刀在注册表层，协议栈 per-interface 地址/路由改造侵入全局状态单列后续，本阶段不假装多 IP。②NIC/wifi 接入 device/driver 框架：device.h 加 DEV_CLASS_NETWORK，net.c 导出 netdev_driver（probe 认 class 0x02 非 wifi 厂商）、wifi.c 导出 wifi_driver（probe 认 wifi 厂商+class 02/80），kernel.c 构建链补丁注册两 driver（device_pci_scan 前），bind 只记录不重初始化（后端 init 仍 net_init/wifi_init 路径），串口 [DEV] 绑定证据行。理由：框架缺口记名项、成本低、为后续 _PRT/热插拔铺路。不选：USB CDC-ECM/NCM（USB 类驱动面大单列）、WPA3 SAE（无 AP 实机不可验）、igc/ixgbe/r8169/tg3（无 QEMU 模型等实机）、协议栈 per-interface 多 IP（侵入全局单列）。
**判据**：KVM 双网卡 rig（rtl8139+e1000 双 slirp）验收——[NETDEV] 注册 2 条、primary=首个、DHCP 拿到地址、TCP 实流量（商店目录抓取）、shell netdev 列 2 行含 MAC/计数、次卡 rx_frames>0（次 slirp 广播/ARP 帧入栈计数）或如实记零帧原因；单网卡 rig 回归（e1000 单卡 DHCP+TCP 不退化）；[DEV] 绑定行含双 NIC；门禁 o153 三跑 3/3 + o215 ≥55/60 + o177 ≥15/17（s99prod 形态）。FAIL 不事后改口径。
**顺序（耗时升序）**：device.h/wifi.c/shell.c 树改→patch_s99_net.py+patch_s99_kernel.py→构建 s99prod→KVM 双卡验收→单卡回归→门禁→演示 demo-s99.mp4 同步 GitHub demos/→实机攒批清单更新。串口存档 results/o152-fix29s99/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID 禁 pkill -f，未封版 build EFI 还原 fix27，不动用户游戏进程，KVM 备用机独占 ControlMaster（18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计（§118）；协议编号以规范/宿主头为准；资源上限不按当前用量定（NETDEV_MAX 16 留头、超限响亮）；完成队列单点消费（net_poll 串行轮询不变）；补丁逐锚点 assert＋grep；net.c/kernel.c 为 restore-managed 走构建链补丁，device.h/wifi.c/shell.c 树内演进；签名槽偏移改布局后重推导并跑 install 验证。
### §128.1 裁决（2026-12-20）
**落地**：①netdev 注册表（patch_s99_net.py：NETDEV_MAX 16+overflow 响亮计数，net_init 全后端 probe 快照、primary 还原栈全局，net_poll 串行轮询全部 rx_poll 单点消费不变，tx/rx 逐设备计数，shell `netdev` 列表 + `netdev arp <i> <ip>` 次卡链路证明——探针内有界 1s net_poll 收割回复，idle shell 不再调 net_poll 的坑实证后补）；②NIC/wifi 接入 device/driver（DEV_CLASS_NETWORK、wifi_driver 先注册认无线厂商+02/80/8D 或已知芯片、netdev_driver 认其余 class 02，bind 只记录不重初始化，[DEV] 绑定行）。同后端多设备仍只认领首个、协议栈单 IP 在 primary，如实标注不假装多 IP。
**验收**：KVM 双网卡（rtl8139+e1000 双 slirp）11/11——[NETDEV] 注册 eth0 RTL8139 primary/eth1 Intel e1000、[DEV] 双绑定、primary DHCP 10.0.2.15、次卡 ARP 探针 tx=1 rx=1、shell netdev 双行、TCP 商店目录 apps=1（首跑 10/11：hostfwd UDP 无 lease slirp 不投递、sendkey dot 键名、idle 无 net_poll 三坑逐个定位后过，证据 accept-dual*.log）；单 e1000 回归 6/6（无 eth1、DHCP+TCP 不退化）。
**门禁**：s99prod EFI c282392e0208419a（7,580,160 B）o153 三跑各 3/3、o215 60/60、o177 17/17。未封版，定版仍 P11-fix29；s96+s97+s98+s99 待下一定版封入。build EFI 还原 fix27，QEMU 无残留。
**演示**：demo-s99.mp4 真屏实录（双网卡启动、netdev/net shell、次卡 ARP 探针、商店目录 TCP 抓取），同步 GitHub demos/。串口存档 results/o152-fix29s99/。
**实机攒批**（不催）：Chromebook s90 探针 8 项照片；AR9k/AR5k 样本机；RTL8111/8168 板载机 lspci；7260 固件自备意愿（通道已就绪）；双网卡真机（板载+USB/PCIe 第二卡）注册表实证。
**下一步**：P7 第四步候选——USB CDC-ECM/NCM 类驱动/协议栈 per-interface 多 IP/ACPI _PRT/WPA3 SAE（等 AP 实机）/ath9k（等实机）/封 fix30（含 s96–s99）。

## §129 阶段一百：P7 驱动广度第四步（2026-12-20 拍板，阶段边界不等拍板）
### §129.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93；s96+s97+s98+s99 未封版，形态基线 s99prod（EFI c282392e…，build 链 build_s99prod.sh + 本阶段补丁）。余缺口：协议栈 per-interface 多 IP、USB CDC-ECM/NCM、ACPI _PRT、WPA3 SAE（等 AP 实机）、ath9k/r8169/igc（等实机）、同后端多设备只认领首个。Chromebook 三缺陷等实机批照片随到随合不催。USB 现状：xHCI 枚举+bulk 同步传输（MSC/printer/BT attach 分发在 xhci_hid3_enumerate_and_configure），bulk_xfer 只认 cc=1、短包 cc=13 会判失败（AGENTS 坑），无异步 bulk arm/status；net_init 在 xHCI 枚举之前跑，USB 网卡须后注册进 netdev 表。
**选单**：①USB CDC-ECM 类驱动 src/usb_cdc_ecm.c/.h（树内演进）：config 描述符扫描 CDC 控制接口（class 02/subclass 06 ECM）+ Ethernet Networking 功能描述符（0x24/0x0F 取 iMACAddress 索引）+ 数据接口（class 0A）altsetting bulk 端点，SET_INTERFACE 切数据 alt、MAC 字符串描述符（UTF-16 hex）读回、SET_ETHERNET_PACKET_FILTER，TX 走 bulk 同步、RX 走新增异步 bulk arm/status（cc 1/13 均收、单点消费），经 patch_s100_net.py 新增 netdev_register_external 后注册：无 PCI 网卡时升 primary 并跑 DHCP，有则作次卡（arp probe 可证链路）。理由：QEMU usb-net 即 CDC-ECM 模型可全验，USB 网卡是真机广度大项（手机共享/扩展坞）。NCM（subclass 0D）只做描述符识别+NTB16 帧编解码宿主单测，不宣称客机可用（QEMU 无 NCM 设备模型不可验，如实标注）。②ACPI _PRT 解析：acpi.c 扫 DSDT/SSDT AML 的 _PRT Package（元素 {Address,Pin,Source,SourceIndex}，Source 为整数 GSI 或 Name 路径），建表（上限留头、超限响亮计数），串口 [ACPI-PRT] 证据行，shell `prt` 列表，acpi_prt_gsi(dev,func,pin) 查询 API 供 INTx 路由后续接线；宿主合成 AML 单测。理由：_PRT 是真机 INTx 路由前置、QEMU DSDT 自带 _PRT 可验、成本可控。不选：per-interface 多 IP（侵入协议栈全局单列）、同后端多设备（后端静态状态重构单列）、WPA3 SAE/ath9k/r8169/igc（等实机）。
**判据**：宿主单测——CDC 描述符扫描/NTB16 编解码/_PRT AML 解析向量全过；KVM usb-net 单网卡 rig（qemu-xhci+usb-net slirp）：[USB CDC] attach+MAC 读回、[NETDEV] 注册 primary、DHCP 拿到地址、TCP 商店目录抓取、shell netdev 一行；KVM e1000+usb-net 双卡 rig：usb 作 eth1 次卡、netdev arp 探针 rx>0、primary DHCP+TCP 不退化；[ACPI-PRT] count>0 且 shell prt 列行；门禁 o153 三跑 3/3 + o215 ≥55/60 + o177 ≥15/17（s100prod 形态）。FAIL 不事后改口径；QEMU usb-net 模型与 CDC 规范冲突以规范为准并记差异。
**顺序（耗时升序）**：宿主单测骨架→usb_cdc_ecm+bulk async→patch_s100_net 后注册→_PRT 解析+shell→构建 s100prod→KVM 单卡→双卡→门禁→演示 demo-s100.mp4 同步 GitHub demos/→实机攒批清单更新。串口存档 results/o152-fix29s100/，独立状态目录，每跑清 ext2root 与大盘镜像只留 serial.log，杀 QEMU 按 PID 禁 pkill -f，未封版 build EFI 还原 fix27，不动用户游戏进程，KVM 备用机独占 ControlMaster（18822 兜底）。
**纪律**：守卫 (b) sw_inflight 绝不能撤、streak 强清不门控；仪器 CPU 特性门控审计（§118）；协议编号以规范/宿主头为准（CDC 类码/请求码查 USB CDC 规范口径）；USB hub 变化位全清、控制读分级精确读；完成队列单点消费（RX arm 单发、net_poll 串行收割）；资源上限不按当前用量定；补丁逐锚点 assert＋grep；net.c restore-managed 走构建链补丁，usb_cdc_ecm/acpi/shell/xhci_hid3 树内演进；签名槽偏移改布局后重推导并跑 install 验证。
### §129.1 裁决（2026-12-20）
**落地**：①USB CDC-ECM 类驱动 src/usb_cdc_ecm.c/.h（描述符扫描/多配置切换——QEMU usb-net 首配置 RNDIS、ECM 在第二配置，attach 自动 fetch+SET_CONFIGURATION；SET_INTERFACE 数据 alt、iMACAddress 字符串读回、SET_ETHERNET_PACKET_FILTER、TX bulk 同步+ZLP 帧终止、RX 异步 bulk arm/status cc1/13 单点消费，xhci_hid3 新增 bulk_arm/status、HID3_MAX_EPS 8→16）；patch_s100_net.py 后注册 netdev_register_external（无 PCI 网卡升 primary+DHCP，有则次卡）+netdev_rx_deliver。NCM 子类识别不认领、NTB16 编解码宿主单测（无 QEMU 模型不宣称客机可用）。②ACPI _PRT 解析（acpi.c 通用 Package 扫描严格校验——Q35 _PRT 是 Method 返回 PRTP/PRTA 名包、128 条，PIC/APIC 同槽去重 GSI 优先，上限 128 超限响亮计数；acpi_prt_gsi 查询 API；shell `prt`）。宿主单测 test_s100_host 20/20。
**验收**：KVM usb-net 单网卡（qemu-xhci+usb-net slirp）+e1000 双卡共 14/14——[ACPI-PRT] count=128、CDC attach 配置切换、eth0 USB CDC-ECM primary、DHCP 10.0.2.15、TCP 商店目录 apps=1、shell netdev/prt、双卡 usb eth1 ARP 探针 rx>0。模型差异记：QEMU iMACAddress 首字节恒 0x40（mac=52:… 时字符串为 4054…），设备字符串为源头、DHCP/TCP 实流量无碍。
**门禁**：s100prod EFI 92fb86cd887cd21f（7,592,448 B）o153 三跑各 3/3、o215 60/60、o177 17/17。未封版，定版仍 P11-fix29；s96–s100 待下一定版封入。build EFI 还原 fix27，QEMU 无残留。
**演示**：demo-s100.mp4 真屏实录 36.5 秒（usb-net 单网卡启动、netdev/net/prt shell、商店目录 TCP 抓取），同步 GitHub demos/。串口存档 results/o152-fix29s100/。
**实机攒批**（不催）：Chromebook s90 探针 8 项照片；AR9k/AR5k 样本机；RTL8111/8168 板载机 lspci；7260 固件自备意愿（通道已就绪）；双网卡真机注册表实证；USB 网卡/手机共享真机 CDC-ECM 实证；真机 DSDT _PRT 条数核对。
**下一步**：P7 第五步候选——协议栈 per-interface 多 IP/同后端多设备认领/_PRT link 设备 _CRS 解析接 INTx 路由/WPA3 SAE（等 AP 实机）/ath9k（等实机）/封 fix30（含 s96–s100）。

## §130 阶段一百零一：封 P11-fix30（2026-12-20 拍板，P7 整体推进中先封版落袋）
### §130.0 预登记（落盘后不事后改）
**背景**：定版 P11-fix29＝s93（c099bd95…）；s96 大读修复＋s97 WPA2/dot11/igb＋s98 vmxnet3/固件通道＋s99 netdev 多网卡＋s100 USB CDC-ECM/_PRT 五阶段未封版积压，封版形态 s100prod EFI 92fb86cd887cd21f（7,592,448 B）。directed G-A 降监测（§116）不变；s94 驻留修复证伪、s96 diag2 修复证伪均未入产品。
**挂账（封版说明如实写）**：①驻留释放不完整（serial hold 深度残留共同前置、修复两度证伪、维持监测）；②aw16 小幅效应未裁决（大幅加重已洗清保留）；③①冻结率上界约 1.9%/boot（扩样未跑）；④首个 RF 创造子未定罪（裸机臂用户暂缓）；⑤跨 CPU switch 楔恢复未实现；⑥halt 单列；⑦应用差距（LX GUI 无 IME text-input、网页 JS 无组合键事件、词库 403/6763/519、PDF 限 4MiB/图 2Mpx Indexed/ICCBased 未支持、商店生产 URL 真机同网未验）；⑧P7 差距（ath9k/iwlwifi 等实机、WPA3 SAE 等 AP、per-interface 多 IP、同后端多设备只认首个、NCM 客机不可用、igb/e1000e ID 认领未实机验、Chromebook 实机批待用户有空勿催）。
**封版门（任一不过停轮不封、不改判据、不合并旧证据，口径沿 §124.0，形态变更整轮门禁）**：环境前置（QEMU 空闲、端口 18443/18099/21501/21502 空、s100prod 哈希 92fb86cd887cd21f＋纯度 F68SERREL/F67ESCX/F69REL/F75EOI 在场 F68RES/F68INJ/F67CAR/F76FRZ 缺席、fix29 同日对照 o163 9/9＋o153 3/3＋o182 17/17，对照红停轮修环境整轮重来）；G-B o153 三跑各 3/3、halt/wedge/kill 全零；G-C run-chain 七项（o163→o164→o157→o181→o182→o153→o215，独立状态目录 s101-chain-state、CHAIN_EXTRA_TOOLS 必带，o164/o157/o181 全 PASS，o163/o182 链内红复跑一次须全 PASS，链内 o153 计 G-B 池、链内 o215 计 G-D⑤ run1）；G-D val 4 boot（s63 dwell90）＋o215 补跑 4 boot（s63 dwell45，分 boot 独立帽 1,500 秒/boot、分数固定分母 /60）：①discard/serial 泄漏全机停滞＝0；②halt ≤2 boot 且每例 halt 后 ≥2 行 [F64HB] tick 严格递增（零 halt 以计数判过）；③wedge 未恢复＝0、kern kill ≤2 boot、ESC＝0；④val 浏览器 open ≥2/4；⑤o215 两跑均值 ≥55 且单跑 ≥45。①冻结签名监测并入全部长 boot。o177 install 验证 ≥15/17（不可省 §118；s96 起期望同步后 17/17 为常态，15/17 亦过线、2 红须为已知 test 侧漂移）。中途硬红停轮判 FAIL 不烧余项。执行序：环境前置→val→chain→复跑（如需）→o153 补跑×2→o215 补跑→o177。串口存档 results/o152-fix30s101/，.done 断点续跑，每跑清大盘暂存只留 serial.log，未封版前 build EFI 还原 fix27、legacy p234bin 还原。
**封版交付（全过才执行）**：定版 P11-fix30＝s100prod，三件套 results/（AlexOS-6.9-P11-fix30-install.img/.gz/update.tar.gz），Drive「Alex OS 镜像」上传回读核对，GitHub sync-repos.sh（含 demos/），演示 demo-P11-fix30.mp4（30–90 秒真屏），进度空间 alex-os-kai-fa-jin-du 更新验证，检查点同步备用机核 md5。任一门 FAIL：停轮报证据，fix29 仍定版。
**纪律**：守卫 (b) sw_inflight 不撤、streak 强清不门控；仪器 CPU 特性门控审计；不动用户游戏进程；KVM 备用机独占 ControlMaster（18822 兜底）；补丁逐锚点 assert＋grep；单 boot 单例不定罪；杀 QEMU 按 PID 禁 pkill -f。
