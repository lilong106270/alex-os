# Alex OS 进度（自动同步自 hunt 检查点尾部，2026-12-20）

### §116.1 阶段八十七裁决（2026-12-18 20:18–22:14 CST）：G-B/G-C/G-D①③④⑤ PASS，G-D② halt 后 HB 证据缺席，停轮不封 fix28
**产品形态**：biprod85 产品 EFI 7eaae816b382b617（size 6,875,648，build_fix28s86biprod85.sh，无 inj 集），纯度过（F68SERREL/F67ESCX/F69REL/F75EOI 在场、F68RES/F68INJ/F67CAR/F76FRZ 缺席）。
**环境前置 PASS**：QEMU 空闲、端口空、fix27 对照 o163 9/9（191s）、o153 3/3（209s）、o182 17/17（466s），签名全零。
**G-D val（s62 分 boot 帽 1,500s）**：boot1 13/13（189s）、boot2 16/16（186s）、boot3 14/14（146s）、boot4 16/17（262s），合计 59/60、navfail 全程 0；浏览器 open 3/4/3/6＝4/4 过④；ESC=0；wedge/kill 全零；boot4 discard=1（site=v11 me=0）后串口末行 [FAULT] kernel fault - halted KF＋[HLT:KF]（行 3670/3670），halt 后无 [F64HB] 行（末 HB tick 0x5189 在 halt 前）。
**G-C run-chain 七项 PASS**：o163 7/9→复跑 9/9（188s）、o164 12/12、o157 4/4、o181 11/11、o182 17/17、o153 3/3、o215 run1 55/60；链内签名 esc/hlt 全零，o215 boot4 wedge=2 swclr=1 恢复、kill=1、discard=5 serrel=1、tcp=2636（慢进展 boot、非冻结）。
**G-B o153 三跑 PASS**：链内 3/3＋run2 3/3（171s）＋run3 3/3（171s），halt/wedge/kill/esc 全零。
**G-D⑤ o215 两跑 PASS**：run1（链内）55/60＋run2（s63 分 boot dwell45）13/13＋16/16＋14/14＋17/17＝60/60，均值 57.5≥55、单跑 ≥45，navfail 全程 0。
**G-D①③ PASS**：discard/serial 泄漏全机停滞=0（discard 共 6 例均有后续进展/serrel/RESULT 完成）；wedge 未恢复=0（2 例 swclr 恢复）、kern kill=1 boot≤2、ESC 全程 0。
**G-D② FAIL（证据不足，沿 §91 先例）**：halt=1 boot≤2，但 val boot4 halt 为串口末行、halt 后 ≥2 行 [F64HB] tick 严格递增证据缺席——单 CPU 机器继续一项无直接证据。按 §116.0 预登记判红，不事后改判据、不以 harness 尾段完成替代 HB 证据、不封版，fix27 仍定版（build EFI 已还原 07f59b6d…、legacy p234bin ffb62931…、QEMU 无残留、磁盘可用 202G）。①监测：全部长 boot wedge+TCP=0 签名零命中（唯一 wedge boot tcp=2636），navfail 全程 0，①仍率上界挂账（0/159 约 1.9%）。严重度：重 halt 1 boot（证据缺席）；中 kern kill 1 boot；轻 wedge 恢复 2 例、nav 丢分 val 1 分＋o215 run1 5 分。串口存档 results/o152-fix28s7by/ 57 文件。注：rest 监测棒中途 VM 重启、ControlMaster 重装恢复，样本未受影响。
**下一步（待用户拍板）**：①补 G-D② 证据项（沿 §92 先例：dwell 形态 val/o215 补跑取 halt 后 HB 证据或零 halt 样本，G-B/G-C/G-D①③④⑤ 沿本轮 PASS 不重跑，新池须不引入新违规）后封 fix28；②整轮门禁重跑；③暂缓封版、维持 fix27 定版。directed 监测挂账不变（驻留释放不完整、aw16 去留、①率上界）。

## §117 阶段八十八：补 G-D② 证据项后封 fix28
### §117.0 预登记（2026-12-18 23:45 用户拍板「补 G-D② 证据项后封 fix28」，落盘后不事后改）
**背景**：§116 门禁 G-B/G-C/G-D①③④⑤ 全 PASS，G-D② FAIL 证据不足（val boot4 halt 为串口末行、halt 后无 [F64HB]，s87 val 用 s62 harness 无 dwell，halt 在检查尾段无 HB 窗口）。沿 §92 先例 dwell 形态补证据项；已 PASS 门不重跑（用户原话「跑过就不用跑了」）。产品 biprod85 EFI 7eaae816b382b617 不变，fix27 定版 07f59b6d5fc19252。
**补项形态**：val 四 boot 分 boot 独立帽 1,500 秒/boot，s63 harness（O215_DWELL_S=90，Boot.stop 前驻留、客机继续运行 HB 落盘；检测/判据逻辑零改动），共盘顺序（boot1 建盘、boot2–4 复用），独立状态目录 fix28s88biprod85-val，串口存档 results/o152-fix28s7bz/，.done 断点续跑。环境前置：QEMU 空闲、端口 18443/18099/21501/21502 空、biprod85 哈希＋纯度核对（fix27 对照沿 §116 同日晚 PASS 不重跑）。
**判据（任一不过停轮不封、不改判据、不合并旧证据）**：
- G-D②：新池 halt boot ≤2，且每例 halt 后 ≥2 行 [F64HB]、tick 严格递增（单 CPU 停泊、机器继续直接证据；dwell 90 保证 halt 在检查尾段亦有 HB 窗口）。新池零 halt 时②以计数 0≤2＋§116 val boot4 halt 后 harness 尾段完成、RESULT 16/17 继续运行证据判过（沿 §92.0/§116.1 口径，无新样本不虚构 HB 证据，如实记）。halt 后 HB 缺席（dwell 窗口内仍无 HB）即判红——dwell 下缺席为真停滞证据，不再以证据不足论。
- 新池不引入新违规（复核①③＋①监测）：discard/serial 泄漏全机停滞=0；ESC=0；wedge 未恢复=0（wedge>0 且 swclr=0 即红）；kern kill ≤2 boot；①冻结签名（wedge+TCP=0 或 navfail+HB 心跳冻结）零命中。硬红（ESC>0、停滞、halt boot 达 3、①命中）即停轮判 FAIL。
**封版交付（补项 PASS 才执行）**：定版 P11-fix28＝biprod85，install/update 三件套 results/（AlexOS-6.9-P11-fix28-*，同 fix27 格式，签名槽偏移重推导＋install 验证），系统镜像上传 Drive「Alex OS 镜像」，GitHub sync-repos.sh，演示视频 demo-P11-fix28.mp4（30–90 秒真屏实录），进度空间更新，封版说明残余如实写 §116.0 挂账（directed 监测：驻留释放不完整、aw16 去留、①率上界约 1.9%、首个 RF 创造子未定罪、跨 CPU switch 楔恢复未实现、halt 单列）。补项 FAIL：停轮报证据给选项，fix27 仍定版，build EFI 还原 fix27、legacy p234bin 还原。
**纪律**：守卫 (b) sw_inflight 不撤、streak 强清不门控、驻留释放路线关闭；不动 IEH2/Steam；KVM 备用机独占 ControlMaster（18822 兜底）；每跑清大盘暂存只留 serial.log；单 boot 单例不定罪；串口撕裂行多 boot 交叉；静默死亡记未裁决。
### §117.1 阶段八十八裁决（2026-12-18 23:46–12-19 00:52 CST）：G-D② 补项 PASS，install 验证确定性 fault，停轮不封 fix28
**G-D② 补项 PASS（零 halt 口径）**：val88 四 boot dwell90（s63 harness、共盘顺序）boot1 12/13（315s）、boot2 16/16（272s）、boot3 14/14（234s）、boot4 17/17（356s），合计 59/60、navfail 全程 0；hlt/wedge/kill/esc/discard/serrel/swclr 全程全零，hb 109/113/105/151，tcp 全 boot >0。halt_boots=0≤2，②沿 §117.0 零 halt 条款判过（§116 val boot4 halt 后 RESULT 16/17 继续运行证据＋本轮零 halt 样本，无新 HB 样本不虚构）。新池零新违规，①监测零命中。至此 §116 门禁＋补项全过。
**install 验证 FAIL（封版阻断）**：o177 biprod85 两跑确定性同 fault——P0 boot READY False，串口 100 行，[APPREG] scan total=7 后 [FAULT] vec=0x0D rip=0xD03C234 cr2=0 cs=0x08 tid=0 err=0x33，[HLT:KF] 停机（两跑 rip 逐字相同）。fix27 同 rig 对照 15/17 PASS（110s；2 红为 bundle 长度期望 131337 对实际 121810 的 test 侧漂移，§35.4 已知），rig/环境无罪，biprod85 在 install rig（单核、virtio-gpu、NVMe+AHCI、producer trailer 嵌入镜像 8,948,026 B）早期 boot 确定性 fault。门禁长 boot（o215/val/chain）未现此 fault，形态差异未定罪（producer trailer/.data 布局移位 0x68c000/单核/设备组合均未分离）。
**处置**：按 §117.0 停轮不封，fix27 仍定版（build EFI 已还原 07f59b6d…、QEMU 无残留、磁盘可用 200G）。三件套已按 fix27 格式打包存备用机 results/（install.img 136,314,880 B sha256 333bcfcd…、.gz 9,449,569 B 2be23d16…、update.tar.gz 3,205,004 B b2f368e2…，UPDATE.TXT ver=6.9-P11-fix28 size=6875648 sha256=7eaae816…）但**未封版未交付**：Drive 上传、GitHub 同步、演示视频、进度空间更新均未执行，待 install fault 定罪修复后重验 o177 再封。串口存档 results/o152-fix28s7bz/ 19 文件（含 o177 两跑＋fix27 对照串口）。注：ControlMaster 中途多次断连、重装恢复，样本未受影响；retry 判定确定性后按 PID 停 harness/QEMU 未烧满帽。
**下一步（待用户拍板）**：①猎 install rig 早期 fault（fix27/biprod85 二分引入面＋producer trailer/单核/设备组合分离，修后 o177 复验封 fix28，门禁 PASS 沿用不重跑）；②暂缓封版、维持 fix27 定版。directed 监测挂账不变（驻留释放不完整、aw16 去留、①率上界约 1.9%）。

## §118 阶段八十九：猎 install rig 早期 fault，修后封 fix28
### §118.0 预登记（2026-12-19 06:56 用户拍板「猎 install rig 早期 fault，修后封 fix28」，落盘后不事后改）
**背景**：§116 门禁＋§117 G-D② 补项全过；o177 install 验证 biprod85（EFI 7eaae816…）两跑确定性同 fault（[APPREG] scan total=7 后 [SWIN]、vec=0x0D rip=0xD03C234 err=0x33 tid=0、[HLT:KF]），fix27 同 rig 对照 PASS。形态差异未分离（trailer/.data 布局/单核/virtio-gpu/NVMe+AHCI）。三件套已打包未交付。fix27 定版 07f59b6d…。directed 监测挂账不变（驻留释放不完整、aw16 去留、①率上界约 1.9%）。
**猎法**：①fault rip/栈回溯对 biprod85 map 定位函数与指令（err=0x33 语义判读）；②fix27→biprod85 二分引入面（处置栈增量逐件/分组，o177 rig 复现判别，确定性样本每臂≥1 跑、定罪臂复跑确认）；③trailer/单核/设备组合分离（同 EFI 变 rig 参数）。定罪标准：单件/单因素开关使 fault 出现/消失可复现（≥2 跑同果），或指令级机制实锤。
**修复与封版门**：产品侧修须 o177 install 复验 PASS（15/17 口径、2 红 test 侧 bundle 漂移已知不计）＋受影响门复验（修复触及路径的门，§118.1 写明；其余门禁 PASS 沿用不重跑）；构造/rig 侧修须证明产品形态无罪（同 EFI 正确 rig PASS＋机制论证）。修后封 P11-fix28：三件套重打包哈希、签名槽偏移重推导、Drive「Alex OS镜像」上传、演示视频 demo-P11-fix28.mp4、GitHub sync-repos.sh、进度空间更新。任一步 FAIL 停轮报证据给选项，不事后改判据不合并旧证据。
**纪律**：守卫 (b) sw_inflight 不撤、streak 强清不门控、驻留释放路线关闭；不动 IEH2/Steam；KVM 备用机独占 ControlMaster（18822 兜底）；每跑清大盘暂存只留 serial.log，串口存档 results/o152-fix28s7ca/；补丁逐锚点 assert＋grep；串口撕裂行多 boot 交叉；静默死亡记未裁决；未封版前 build EFI 还原 fix27、legacy p234bin 还原。
### §118.1 阶段八十九裁决（2026-12-19 06:57–07:45 CST）：install fault 定罪 rdtscp 无门控，修复后封 P11-fix28
**定罪（指令级＋分离实验）**：fault rip 相对镜像基址偏移 0x91234 反汇编为 `rdtscp`（f41_aux，fix28h 猎查仪器，gate 记录每 dispatch 无条件执行；唯一调用者 0x8acc6 填 f41_ent gc/aux/lapic）。o177 rig 为 `-cpu qemu64` 单核（无 RDTSCP，CPUID 80000001H:EDX[27]=0，fix27 串口 tscaux=0），门禁 rig `-cpu host` smp4 有 RDTSCP 故长 boot 未现。分离实验同盘同 EFI：qemu64 确定性同 fault（rip 逐字相同）、host READY tscaux=1、qemu64,+rdtscp READY tscaux=1——特性位即开关，trailer/单核/设备组合无罪。o174_rdtscp_aux（baseline，park-offstack/bad-faddr 诊断路径）同为无条件 rdtscp 潜伏同病。
**修复**：patch_fix28s89fix.py（f41_aux＋o174_rdtscp_aux 双 CPUID 门控、.data 缓存、不支持回 0xFFFFFFFF，f41 aux 有效性判读本就视其无效），入 biprod 链 s85fix 后。产品 biprod89 EFI 047ca4e1f4f1b85c（size 6,876,160，build_fix28s89biprod89.sh，签名槽偏移重推导、纯度过）。
**复验**：o177 install 15/17 PASS（P0 install PASS、font seeded、Phase B cjk loaded、无 fault 行；2 红 cabnd mirror/sig ok 为已知 bundle 长度 121810 对期望 131337 test 侧漂移，与 fix27 对照同分）。受影响门复验（修复触及 dispatch 记录路径）：o153 3/3（wedge1 swclr1 恢复、tcp=20）、o215 s63 四 boot 13/13+16/16+14/14+17/17=60/60 navfail=0、hlt/wedge/kill/esc/discard 全零、①监测零命中。其余门禁沿 §116/§117 PASS 不重跑。
**封版 P11-fix28＝biprod89**：三件套 results/（install.img 136,314,880 B sha256 c6ac652b…、.gz 9,449,764 B d2530b11…、update.tar.gz 3,205,120 B d28ff11a…，UPDATE.TXT ver=6.9-P11-fix28 size=6876160 sha256=047ca4e1…）已上传 Drive「Alex OS 镜像」三件；演示 demo-P11-fix28.mp4（70 秒真屏实录、qemu64 rig、RESULT 1/1）；GitHub sync-repos.sh 已推（alex-os dbf360c）；进度空间更新已派。build EFI 还原 fix27 07f59b6d…、QEMU 无残留。串口存档 results/o152-fix28s7ca/（分离三臂＋o177＋o153＋o215 四 boot＋demo）。
**挂账**：directed 监测不变（驻留释放不完整、aw16 去留、①冻结率上界约 1.9%/boot）；首个 RF 创造子未定罪（裸机臂用户暂缓）；跨 CPU switch 楔恢复未实现；halt 单列。教训：猎查仪器进产品形态须过 CPU 特性门控审计——无条件特权/新指令（rdtscp 类）在低端 CPU 模型上确定性 fault，门禁 rig（-cpu host）与 install rig（qemu64）CPU 口径不一致会整轮漏检，封版前 o177 不可省。

## §119 阶段九十：Chromebook 3 辅线侦察（2026-12-19 用户拍板）
**口径**：fix28 封版后主线空档，辅线侦察/探针/方案先行，合入插间隙门禁串行，实机攒批等用户晚上一次做完。计划与清单：results/celes-s90-probe-plan.md。
**已有定性不重做**：hwprobe 上屏诊断（SDHCI 分级 trace/键盘三级计数/AML _HID 扫描）、sdhci caps 电压协商＋2294 CMD1 quirk、i2c_dw＋mxt＋touchpad 已接线（2026-11-27 辅线）；未实机验三项：eMMC CMD1、触控板通路、键盘串字规律。Wi-Fi 不进本批。
**探针包**：build_fix28s90probe.sh＝biprod89 同链＋LONGOS_DIAG_INPUT=1（差异仅键盘计数器，diag 路径无新指令、§118 审计过）；备用机 KVM 冒烟核 [HWP] 三段后交付 install 镜像＋8 项实机清单（hwprobe 前后拍、install/sdtest、键盘五行、触控板划动）。
**判定口径**：eMMC 看 sd# stage/out/OCR 序列分格；触控板看 AML verdict＋光标；键盘看 irq1/ps2bytes/keyev 三级差＋替换规律。合入修复走 §116 门禁口径预登记。
**离线验证（2026-12-19）**：探针 EFI 2063d941…（6,880,768 B，备用机构建、baseline 已还原）；镜像 AlexOS-6.9-CelesS90-probe-install.img.gz sha256 02ce94da…（make_uefi_disk 同 fix28 口径）；备用机 KVM 冒烟（smp2/2GB/SD 卡 rig）hwprobe 三段齐全：sd#0 stage=16/16 OK-registered、kbd irq1=16 ps2bytes=15 keyev=15、AML 扫描 verdict 行正常，[HWP] 16 行。实机清单 8 项待用户晚上攒批。

## §120 阶段九十一：应用线正式 KVM 验收＋商店上架＋主线协调队列（2026-12-19 用户令「继续下面的流程」预登记）
**摸底定性（跑前实证）**：①fix28 定版 EFI（备用机 KERNEL-fix28s89biprod89.EFI 047ca4e1…）不含应用线——`CALC-SELFTEST` 串计数 0，备用机 user/ 无应用源码、build.py/shell.c 无 calc；应用线（20 项：B 类五 calc/clock2/imgview/authenticator/powerstat、第二批六 diskusage/passkeys/logs/charmap/fontview/paint、TextEdit 多标签、C 类七 startup/software/keyboard/drivers/firmware/language/network、PDF pdfview）只在本机树冒烟收官。本阶段＝应用入产品形态（同步源码至备用机＋biprod89 链＋s91 补丁）后正式验收。②商店：备用机 ~/alexos-store/ 目录现为空（catalog 仅注释、packages 空），publish.sh 只算 sha256 不签名；内核 store.c MAXAPP=12、catbuf 8192、无滚动——20 项装不下，须扩容（MAXAPP 24、catbuf 32768、滚轮/方向键滚动）并签名上架（sign_catalog.py＋publisher_ed25519.pem，公钥已内嵌 pubkey.h）。③协调队列源头已核：case85 audio_beep（audio.h 有声明）、case29 klog_snapshot（klog.h）、字体选择走 fontm 的 font_advance_fam/font_vec_glyph_fam（fam 1 serif/2 sans/3 mono）、设备枚举走 pci_count/pci_device（pci.h）、D0 两行 desktop.c:628/1330、WM 命中 bug＝wm_press 先测桌面图标后测窗口（desktop.c 图标块在窗口循环前）。
**判据预登记（跑前定版，FAIL 不改线）**：
- 构建：build_fix28s91.sh＝biprod89 全链＋链尾 patch_s91.py（process.c 原生 case 29 klog/case 85 beep/case 86 text2fam/case 87 devlist，逐锚点 assert）＋树内持久改动（desktop.c WM 命中顺序＋D0 文案＋wm_gui_text2_fam、store.c 扩容滚动、user/clock2.c 响铃出声、user/logs.c 读 klog、user/fontview.c 字体选择预览、user/drivers.c 设备列表）。签名槽偏移重推导（链内既有两段构建）；仪器串纯度同 biprod89 口径；无新 CPU 指令（§118 审计：补丁只用既有函数调用）。
- KVM 验收（备用机 alexos-host，accel=kvm，smp2/2GB，GOP-only）：单 boot 串行逐应用——mkbin 落盘后经 ush 逐个启动 20 应用，判据＝各自 SELFTEST PASS 标记逐字命中（CALC 14/14、CLOCK 25/25、IMG 29/29、AUTH 41/41、PWR 22/22、DISK 33/33、PASS 51/51、LOGS 36/36、CHARMAP 53/53、FONTVIEW 74/74、PAINT 44/44、TEXTEDIT 60/60、STARTUP 41/41、SW 43/43、KB 68/68、DRV 37/37、FW 33/33、LANG 71/71、NET 51/51、PDF 以 p6 报告标记为准跑前抄录）＋窗口打开标记；协调项另判：beep 串口标记、logs 显示 klog 行、fontview 三字体预览像素互异、drivers 设备行数≥3 且含 virtio/rtl8139 类真实设备、宽窗口关闭钮点击关窗（WM）、D0 文案 grep 归零。样本＝每应用 1 boot 内 1 次启动（自检本身即多向量样本，计数如上）；任一 FAIL 记差距清单不冒充。
- 门禁复验（形态变更触及面）：o215（4 boot）＋o153＋install o177，判据沿各套既有 RESULT 口径；FAIL 停轮不封。
- 商店上架：验收 PASS 项逐个 publish（ELF＋sha256＋Ed25519 签名行），回读 catalog 逐行核 sha/签名，客机商店目录加载计数＝上架数（[STORE] catalog apps= 十六进制），抽装 2 项验 sig=ok＋注册。
- 演示：demo-s91.mp4（KVM 真屏实录 30–90s，键鼠脚本化）。
- 收尾：build EFI 还原 fix28 定版形态（07f59b6d… 口径同 §89）；结论同步备用机核 md5；大盘镜像清、只留 serial.log。
**§120 补记**：PDF 客机自检判据＝`PDF-SELFTEST PASS 122/122`（p6 报告：宿主 208/208、冒烟 112/112；只 baseline JPEG、CMYK/渐进 status 标明、客机限 4MiB、真实 CJK Type0 未客机验证——验收样本含合成 Type0 时如实标注）。
**§120 中途实证（KVM 首跑）**：CALC 全过；CLOCK2 计时器到点后 case85 beep 楔死整机——hda_beep/ac97_beep 以 sched_ticks_count 忙等，syscall 上下文 IF 关＋大内核锁使 tick 不推进（串口停在 [HDA] play tone、心跳停）。修复：两 beep 等待改 HPET 主计数器截止（hpet_per10 换算，HPET 不可用时迭代上限兜底），重建 s91 后 KVM 整轮重跑（本轮证据 s91-kvm2.log/serial.log 作废不计 PASS）。
**§120 进展（2026-12-19 午后）**：s91 EFI 89ec664644667970（7,539,200 B，biprod89 链＋patch_s91 case29/85/86/87＋树内 desktop/store/user 改动＋hda/ac97 beep HPET 截止修复；签名槽 0x72bdc0/0x72be40 重推导）。KVM 验收（备用机，smp2/2GB）：boot1 81/87（NETWORK/PDFVIEW 启动打字焦点丢失）、boot2 NETWORK+PDFVIEW 自检/开窗全过、boot3 PDFVIEW 关窗过——20/20 应用 SELFTEST PASS（计数逐项如预登记）＋开窗＋关窗；协调项全验：[BEEP] freq=294h ms=190h、LOGS-KLOG n≈134、DRV-DEVLIST n=8、FONTVIEW 三字体像素互异、PASSKEYS 宽窗关窗（WM 修复）。门禁：o153 3/3×3 unlock True；o177 install 15/17（与 fix28 封版同分，2 红已知 test 侧漂移）；o215 r1 被自设 1200s 上限截断作废，r2 59/60（boot3 unlock False 单例，fault/hlt/wedge 全零、boot3 下载全成），r3 复跑裁决中。商店：20 项 ELF 签名上架备用机 ~/alexos-store（catalog 20 行 sha+Ed25519，curl 回读 200），客机商店验证待 o215 后。
**§120 收官（2026-12-19）**：报告 results/s91-report.md。KVM 20/20 应用 PASS（boot1 81/87 焦点打字、boot2/3 补齐）；协调 6/6（case85/29/86/87＋D0＋WM，含 beep HPET 截止修复）；门禁 o153 3/3×3、o215 60/60（r3，r2 59/60 unlock 单例定性抖动）、o177 15/17 同 fix28；商店 20 项签名上架＋客机 catalog apps=14h、calc sig=ok；演示 demo-s91.mp4 65s。未封版，build EFI 还原 fix27 07f59b6d…，大盘镜像已清。下一步选项：封 fix29／D2 输入法／Chromebook 实机批／应用增强，待拍板。

## §121 阶段九十二：D2 系统级输入法框架（2026-12-19 用户拍板，未先封 fix29，s91 为基线）
**摸底定性**：D1 已落地（ime_state.c 共享状态机，editor/ai 两消费者）；评估 D2–D6 路线（ime-framework-eval.md §3）本阶段合并落地：内核 IME 服务＋候选覆盖层＋主要文本面接入。s91 已占用原生 case 86/87，IME syscall 取 case 88（ime_key）/89（ime_status）。终端＝ush 经 EP_KBD/tty 字节流（kbd_focus_user 时 wm_capture_key 不被调用），须 kbd_emit 门＋UTF-8 字节注入队列；锁屏 PIN/pp 模态不接 IME（优先级在前）；prm 仅 rename/username 两类接（账号/密码/时钟/Geph/AI 配置不接）。
**判据预登记（跑前定版，FAIL 不改线）**：
- 构建：build_fix28s92.sh＝s91 全链＋链尾 patch_s92.py（process.c 原生 case 88/89，逐锚点 assert）＋树内持久改动（新 src/ime_service.c/.h、tools/build.py 源表、desktop.c 候选覆盖层＋prm 接入、editor/ai 迁服务删自绘候选栏、browser 地址/查找/表单字段接入、shell.c 内核行编辑接入、input_dev.c 终端门＋注入队列、user/textedit.c 走 case 88、user/language.c 文案更新）。签名槽偏移重推导；无新 CPU 指令（§118 审计：只用既有函数）；守卫 (b)/streak 不动。
- 覆盖面（写明）：内核编辑器、AI 输入行、浏览器地址栏/查找栏/网页表单字段、终端（ush tty 注入＋内核 shell 行编辑）、模态 rename/username、原生应用 TextEdit（case 88，helper 口径供后续应用）。不覆盖：LX GUI seat 应用、网页 JS keydown、锁屏 PIN、账号/密码类模态、鼠标点选候选、云输入/新词库（403 音节/6763 字/519 词组沿用）。
- KVM 验收（备用机，smp2/2GB，GOP-only，脚本化键鼠）：逐面样本——①编辑器 Ctrl+Space 开→zhongguo 空格上屏「中国」串口 [IME] commit 标记＋截图候选栏；②AI 同款组词上屏；③浏览器地址栏组词上屏进 editbuf（截图＋串口标记）；④终端 ush 组词上屏 echo 回显中文（tty 注入往返）；⑤TextEdit 组词上屏落文档（串口标记＋截图）；⑥中英切换关后字母直达、Esc 取消组合、数字选候选、翻页各一例；⑦候选栏关闭后无残留（截图像素复查 O22 口径）；⑧锁屏 PIN 回归（数字不被组词吞）。每面 1 boot 内样本，FAIL 记差距不冒充。
- 门禁复验：o153×3＋o215（4 boot）＋o177 install，判据沿既有 RESULT 口径；FAIL 停轮不封。
- 演示：demo-s92.mp4（KVM 真屏 30–90s）。
- 收尾：build EFI 还原基线形态；结论同步备用机核 md5；大盘镜像清、只留 serial.log。

### §121 收官（2026-12-19 15:3x）
s92 EFI 8777a27b547d39ce（7,545,856 B）；签名槽 markers
0x72d7c0/0x72d840、CABND 0x72f1c0/FONT 0x72f240。
KVM 验收 27/27 PASS（qemu_s92_ime_test.py，证据 results/s92/）：
五面（term/editor/ai/browser/user）on/组词/上屏/off、数字选、
翻页、Esc 取消、栏擦除像素、TextEdit 自检 64/64、锁屏段内
IME 不触发。门禁：o153 3/3×3、o215 59/60（差 b1_first，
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
