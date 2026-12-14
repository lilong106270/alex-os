# Alex OS 进度（自动同步自 hunt 检查点尾部，2026-12-15）


### §89.2 阶段六十裁决（2026-12-13）：G-D FAIL，不封 fix28
**判据逐项**：G-A 沿 §88 PASS 不重跑；G-B/G-C 未成跑（停轮）；G-D FAIL——val 3,600 秒帽再撞、4 boot 未跑完，按 §89.0 明文判红，不事后改判据、不封版，fix27 仍定版。
**定性**：fetch 同源假说修正——三处失败非出网/代理/TLS 服务器面（目标全宿主本地服务），fix27 同日对照全绿排除环境；approd/apval 长负载 nav 时序降级是真实差异（val nav loaded=False 遍布而 fix27 对照 o163/o153/o182 全达；o163 approd 今日 fetch 三轮全达但 7/9）。严重度签名仍干净（val hlt/wedge/kill/esc 全零），降级是功能面不是处置附带损伤。val 单 boot 时长约 15 分钟、4 boot 超 60 分钟帽，帽与降级 boot 时长结构性不匹配（§57/§88/§89 三撞）。
**去留/建议（待主线拍板）**：①val 分 boot 独立跑（每 boot 单独帽/单独判据）后整轮重跑终局；②nav 降级定性（apval/approd 与 fix27 的 nav 时序差异源：处置打印/修复频率/调度扰动）；③接受严重度证据改判据封版。残余挂账同 §89.0 不变。

## §90 阶段六十一：nav 时序降级定性
### §90.0 预登记（2026-12-13；落盘后不事后改）
**离线基线（§89 存档 s61diag）**：val apval 四 boot nav 全 False、零 [TCP]（submit 后 fetch 不发），每 boot 恰 1 次早期 kf discard（browser 前）、fix=11/3/1/4、hlt/wedge/kill 全零；串口 146–184KB/boot，其中 [F64HB] 71KB（boot1）。approd chain-o163 串口 85.5KB、fix=24、discard=4、kill=1，fetch 三轮全达但 7/9；fix27 control-o163 51KB、fix/discard/kill 全零、9/9。serial.c：serial_text 全程 cli＋全局自旋锁＋逐字 THR 轮询 outb（VM exit），打印量即时序扰动面。
**候选成因**：C1 处置证据打印量（串口写阻塞/锁争用）；C2 修复频率本身；C3 discard/kill 调度扰动；C4 检测器开销（本阶段不许改检测，只间接判别：打印剥离后检测原样）。
**对照设计**：三臂 fix27／approd（378f08a0）／aqprod（approd＋aq1 打印剥离：serial_text 丢弃 [F* 证据打印，白名单 [F61DISCARD]/[F59KILL]/[F59ESC]/[F68SERREL] 保留计数面，[F64HB] 落点关；检测/处置逻辑零改动）。o153×3/臂＋o163×2/臂，三臂轮转交替防环境漂移，单跑帽 900 秒；另 approd hunt5 单 boot 观察帽 1,200 秒（只判 boot1 nav）。指标：RESULT、墙钟、串口字节、fix/discard/kill/hlt/wedge 计数、nav loaded 行。
**判别规则**：aqprod≈fix27 且 approd 差 → C1 定罪；aqprod≈approd 且差于 fix27 → C1 排除，余 C2/C3/C4 以 fix/discard 计数与失败相关性判别；三臂无差 → 本负载不可复现，嫌疑转 val verify 变体（HB/自测武装）专属。停滞杀 QEMU 纪律沿 §81；每轮独立状态目录、串口先存档 results/o152-fix28s7at/、清大盘暂存。
### §90.1 执行（2026-12-13 11:18–12:28 CST，备用机 KVM）
aqprod 构建 6878522b（approd＋aq1）。o153：fix27 3/3×3 wall 160–168s；approd 3/3×3 wall 159–171s fix=3/29/20 discard/kill 全零（r2 hlt=1）；aqprod 1/3（unlock False、串口 8KB、tcp=0）、1/3（wedge=1 kill=1 tcp=0）、3/3。o163：fix27 9/9×2；approd 9/9×2 fix=2/16；aqprod 5/9（wall 466s loaded=1）、9/9。val1 approd hunt5 帽 1,200：boot1 nav b1/b2 均 loaded=True try1（fix=11 discard=0 tcp=537），boot2 wedge=1 tcp=0 帽内未完。串口存档 results/o152-fix28s7at/（49 文件），QEMU 空闲，build EFI 已还原 fix27。
### §90.2 阶段六十一裁决（2026-12-13）：C1 反转排除，降级为 val verify 变体专属＋长负载 wedge
**定罪**：C1 打印量不是 nav 降级成因，方向相反——剥离打印显著变差（aqprod 失败 3/5 跑 vs approd 0/5、fix27 0/5），证据打印的串口节拍在掩盖撕裂竞态，剥离暴露 wedge/kill/输入面死。C2 修复频率排除（approd fix=29 仍 3/3，计数与 nav 成败无相关）。C4 检测器开销排除（aqprod 检测原样却更差）。C3 discard 未单独定罪：approd 全程 discard=0 且 nav 全达，apval 每 boot 1 次早期 kf discard 后 nav 全死，但与 verify 变体（HB 周期 50＋自测/E4 武装）混杂。approd 产品形态在 o153/o163/val boot1 与 fix27 无差；残余是长负载 boot2 wedge（val1 boot2 wedge=1 tcp=0）与 apval 变体专属 nav 死。
**产品形态建议（待主线拍板）**：①证据打印保留、不剥离（剥离进产品被本轮证伪）；②val 分 boot 判据：每 boot 独立帽 1,500 秒独立判（nav loaded＋严重度计数），4 boot 分开跑不共帽，boot2+ wedge 单列严重度不与 nav 混判；③终局门禁 val 臂改用 approd 产品形态而非 apval verify 变体（verify 变体降级不代表产品）。fix27 仍定版，不封 fix28。

## §91 阶段六十二：终局门禁重跑（val 臂改产品形态）

### §91.0 重新预登记（2026-12-13；主线拍板 §90.2 三建议全采，落盘后不事后改）
**背景**：§61 定罪 C1 打印量反转排除（证据打印串口节拍掩盖撕裂竞态，剥离反暴露 wedge/kill，aqprod 不进产品）；approd 产品形态 o153/o163/val boot1 与 fix27 无差；nav 降级为 apval verify 变体专属＋长负载 wedge。主线拍板：①证据打印保留不剥离；②val 分 boot 独立帽 1,500 秒独立判、boot2+ wedge 单列严重度；③终局门禁 val 臂改 approd 产品形态（378f08a05f863891），不用 apval verify 变体。
**产品形态**：approd 不变（ap1 在内、证据打印保留、纯度断言含 [F68SERREL]/[F67ESCX]、无 [F68RES]/[F68INJ]/[F67CAR]/自测/E4 武装）。环境前置：QEMU 无活进程（僵尸不算）、端口 18443/18099/21501/21502 无残留监听、approd 哈希核对；fix27 同日对照沿 §89/§90（12-13 当日全绿）不重跑。
**val 分 boot 形态**：hunt5 harness 副本 qemu_o215_hunt5_s62.py 加 O215_ONLY_BOOT 开关（检测/判据逻辑零改动）：四 boot 分开四次调用、共用同一 ext2 盘顺序执行（DL.DB 跨 boot 语义不变，boot1 建盘、boot2–4 复用），每 boot 独立帽 1,500 秒、独立 RESULT 与串口存档、独立判。boot 未完撞帽＝该 boot 判未完，后续 boot 照跑（独立判的本意）；撞帽时 HB 冻结/全机静默记停滞（重），HB 推进记 nav 降级（轻），离线按串口尾序定级。
**判据（任一不过即停轮不封、不改判据）**：
- G-A 沿 §88 PASS 不重跑（跑过就不用跑了）。
- G-B o153 approd 三跑（链内一跑＋补跑两轮）各 3/3，halt/wedge/kill 全零（§83 硬线不变）。
- G-C run-chain 七项 approd（o163→o164→o157→o181→o182→o153→o215，独立状态目录 s62-chain-state）：o164/o157/o181 全 PASS；o163/o182 链内红允许复跑一次、复跑须全 PASS（9/9、17/17），再红即 FAIL；o153/o215 链内跑计入 G-B/G-D 样本池。
- G-D val approd 4 boot＋o215 approd 8 boot（链内 4＋补跑 4），严重度分级沿 §87.0（重＝全机停滞或 halt；中＝wedge 未恢复、kern kill、ESC；轻＝nav 丢分、wedge 经 swclr 恢复；修复/discard/ESCX/SERREL 不计降级；boot2+ wedge 单列不与 nav 混判）：①discard/serial 泄漏类全机停滞＝0；②halt ≤2 boot 且每例单 CPU（HB 其后推进、机器继续）；③wedge 未恢复＝0、kern kill ≤2 boot、ESC＝0；④val 浏览器 open ≥2/4；⑤o215 两跑均值 ≥55 且单跑 ≥45。
**执行**：val 四 boot→chain→（o163/o182 复跑如需）→o153 补跑×2→o215 补跑×1；串口先存档 results/o152-fix28s7au/，单跑帽 val 1,500 秒/boot、o215 2,100 秒、其余 1,800 秒、chain 总帽 7,200 秒，独立状态目录，停滞按 PID 杀 QEMU（禁 pkill -f），每轮清大盘暂存。中途硬红（val ESC>0 或 halt≥3 boot；chain o164/o157/o181 红或链内 o153 非 3/3）即停轮存档判 FAIL，不烧余项。
**封版交付（判据全过才执行）**：定版 P11-fix28，KERNEL.EFI＝approd EFI，install.img＋update.tar.gz 同 fix27 三件套格式存 results/，镜像上传 Drive「Alex OS 镜像」，GitHub 同步（sync-repos.sh），演示视频 demo-P11-fix28.mp4，封版说明残余如实写：首个 RF 创造子未定罪（hunt-C，裸机臂用户暂缓）、跨 CPU switch 楔恢复未实现（§78，释放表已备）、载体（活 RFLAGS/同栈外层帧）未定罪、verify 变体 nav 降级（apval 专属、产品形态无此症）、o215 基础降级率。判据不过：停轮报主线，不封、不改判据，fix27 仍定版。
### §91.1 执行（2026-12-13 12:33–14:28 CST，备用机 KVM）
环境前置：21501/21502 残留 o215-site 服务（§61 val1 孤儿，root pid）按 PID 清除后端口全空；approd 哈希 378f08a05f863891、纯度断言全过。val approd 分 boot 四调用（hunt5 副本 O215_ONLY_BOOT、共盘顺序、帽 1,500 秒/boot）：boot1 12/13 wall176s（hlt=1 KF 于检查尾段、wedge=1 swclr=1、fix=4、discard/kill/esc 全零、浏览器 open、nav b1/b2 loaded）；boot2 16/16 wall183s（全净、fix=16）；boot3 4/14 wall799s（nav b4/b5 两试全 loaded=False、wedge=1 swclr=1、hlt/kill/esc 全零、浏览器 open）；boot4 12/17 wall837s（B6 重下无进展、wedge=1 swclr=1、fix=19、浏览器 open）。val 浏览器 4/4。chain approd（13:07–13:47）：o163 9/9、o164 12/12、o157 4/4、o181 11/11、o182 17/17、o153 3/3、o215 59/60，链串口 hlt/wedge/kill/esc/discard 全零（fix 合计 99、escx o215 boot2/3=1/10），o163/o182 无需复跑。o153 补跑 run2/run3 均 3/3（hlt/wedge/kill 全零、fix=11/24）。o215 补跑 run2 rc=124 撞 2,100 秒帽（boot4 B6 中途、无 RESULT）：boot1 全净 fix=6；boot2 discard=3 serrel=1（自然接合、无停滞）、B3 sha 不符；boot3 nav b4/b5 全死、wedge=1 swclr=1；boot4 撞帽未完。串口存档 results/o152-fix28s7au/（37 文件），build EFI 已还原 fix27 07f59b6d，QEMU 空闲，大盘暂存已清。
### §91.2 阶段六十二裁决（2026-12-13）：G-B/G-C PASS，G-D FAIL，不封 fix28
**判据逐项**：G-A 沿 §88 PASS。**G-B PASS**（o153 三跑各 3/3、halt/wedge/kill 全零）。**G-C PASS**（o163/o164/o157/o181/o182 全 PASS 零复跑）。**G-D FAIL**：①discard/serial 泄漏停滞=0 过（run2 boot2 discard+serrel 自然接合无静默）；②halt=1 boot≤2，但 boot1 KF 后 HB 推进证据缺席（末 HB 在 halt 前、halt 后仅 wedge dump＋swclr、harness 尾段完成）——单 CPU 机器继续一项证据不足；③wedge 未恢复=0（val 三例＋o215 run2 一例全 swclr 恢复）、kern kill=0、ESC=0 过；④val 浏览器 4/4 过；**⑤o215 两跑均值/单跑 FAIL**——链跑 59/60，补跑撞帽无 RESULT 分数，均值≥55 且单跑≥45 无从成立，按预登记判红，不事后改判据、不封版，fix27 仍定版，approd 保留候选。
**定性**：val 臂改产品形态后 verify 变体专属 nav 全死未复现（boot1/2 nav 全达、浏览器 4/4、四 boot 全部帽内独立完成——分 boot 独立帽口径成立）；但 nav 降级在 approd 长负载仍现（val boot3 全死、boot4 B6 无进展、o215 run2 boot3 全死＋boot2 B3 sha 不符），与 §85 基础降级率同族，严重度签名干净（kill/esc 全零、wedge 全恢复、discard 释放接合）。o215 单跑时长在降级 boot 下超 2,100 秒帽是本轮直接红因（§57/§88/§89 帽结构性不匹配的 o215 版）。
**去留/建议（待主线拍板）**：①o215 补跑改分 boot 独立帽（同 val 口径）后仅重跑 G-D⑤＋②证据项，G-B/G-C 沿本轮 PASS 不重跑；②或重新预登记 o215 帽/分数口径整轮重跑；③接受严重度证据改判据封版。残余挂账同 §91.0 不变（首个 RF 创造子未定罪、跨 CPU 楔恢复未实现、载体未定罪、verify 变体 nav 降级、o215 基础降级率）。

## §92 阶段六十三：G-D 余项重跑（o215 分 boot 帽）

### §92.0 重新预登记（2026-12-13；主线拍板 §91.2 建议①，落盘后不事后改）
**背景**：§62 G-B/G-C PASS（o153 三跑 3/3、chain 七项全绿零复跑、签名全零）；G-D FAIL 两处——②halt=1 boot 单 CPU 继续 HB 证据不足、⑤o215 补跑撞 2,100 秒整跑帽无 RESULT。主线拍板：o215 改分 boot 独立帽，仅重跑 G-D⑤＋②证据项，G-A/G-B/G-C 沿既有 PASS 不重跑；G-D①③④ 沿 §91 PASS，但 §63 新 boot 池须不引入新违规（①discard/serial 泄漏停滞=0、③wedge 未恢复=0/kern kill≤2 boot/ESC=0 在新池复核）。
**产品形态**：approd 不变（378f08a05f863891，ap1 在内、证据打印保留、纯度断言同 §91.0）。环境前置同 §91.0（QEMU 无活进程、端口 18443/18099/21501/21502 无残留监听——残留 o215-site 按 PID 清、approd 哈希核对）。
**harness**：qemu_o215_hunt5_s62.py 副本 qemu_o215_hunt5_s63.py 仅加 O215_DWELL_S（Boot.stop 前驻留秒数，客机继续运行、串口 HB 继续落盘；检测/判据逻辑零改动）。每 boot 独立调用、共盘顺序（boot1 建盘、boot2–4 复用 DL.DB）、独立 RESULT/串口存档 results/o152-fix28s7av/、独立状态目录。boot 撞帽＝该 boot 未完、后续 boot 照跑，未达检查计失败。
**判据（任一不过即停轮不封、不改判据）**：
- G-D② halt 证据：先跑 val boot1 场景（approd、O215_ONLY_BOOT=1、帽 1,500 秒、dwell 90 秒）至多 3 次独立状态目录，取得 halt 样本即停该项；其后 o215 两跑 8 boot 同池。§63 池 halt boot 总数 ≤2，且每例 halt 后须有 ≥2 行 [F64HB]、tick 严格递增（单 CPU 停泊、机器继续的直接证据；dwell 保证 halt 在检查尾段亦有 HB 窗口）。val 三次＋o215 8 boot 全无 halt 时，②以计数 0≤2＋§91 样本 halt 后 wedge dump/swclr/RESULT 继续运行证据判过（无新样本不虚构 HB 证据，如实记）。中途 halt boot 达 3 或 ESC>0 或 discard 停滞即硬红停轮。
- G-D⑤ o215 approd 两跑（每跑 4 boot 分 boot 独立帽 1,500 秒/boot、dwell 45 秒/boot）：单跑分数＝四 boot RESULT 分子之和/60 固定分母（未达检查计失败，不因分母缩水抬分；与 §91.0⑤均值≥55 且单跑≥45 等价且不宽松），两跑均值 ≥55 且单跑 ≥45。
**执行**：环境前置→val boot1 dwell（≤3）→o215 run1 四 boot→o215 run2 四 boot；停滞按 PID 杀 QEMU（禁 pkill -f），每轮清大盘暂存，串口先存档。
**封版交付（G-D 全过才执行）**：定版 P11-fix28，KERNEL.EFI＝approd EFI，install.img＋update.tar.gz 同 fix27 三件套格式存 results/，镜像上传 Drive「Alex OS 镜像」，GitHub 同步（sync-repos.sh），演示视频 demo-P11-fix28.mp4，封版说明残余如实写（同 §91.0：首个 RF 创造子未定罪、跨 CPU switch 楔恢复未实现、载体未定罪、verify 变体 nav 降级、o215 基础降级率）。不过：停轮报主线，不封、不改判据，fix27 仍定版。
### §92.1 执行（2026-12-13 14:41–15:46 CST，备用机 KVM）
环境前置：残留 o215-site（pid 758687）按 PID 清除、端口全空、approd 378f08a05f863891 纯度全过、s63 harness（dwell 唯一改动）编译过。val boot1 dwell 三次：13/13、13/13、13/13（wall 307/285/289 秒，hlt/wedge/kill/esc/discard 全零，fix=9/6/4，hb=108/108/109），无 halt 样本。o215 run1 分 boot：boot1 5/13 wall944（b1/b2 nav 两试全 loaded=False、wedge=1 swclr=1 恢复、escx=1、fix=10）；boot2 16/16 wall261（kill=1 kern tid=0、fix=19）；boot3 14/14 wall195（[HLT:F45] 行 133、fix=10）；boot4 10/17 wall1492（cancel nav 两试 False、discard=1 serrel=1 自然接合无停滞、escx=20、fix=64）。run1 合计 45/60——单跑线 ≥45 恰达，但均值 ≥55 即使 run2 满分 60 亦仅 52.5，数学上不可能，按 §92.0「任一不过即停轮」于 run2 boot1 中途停轮（driver/harness/QEMU 按 PID 杀，partial 串口存档，签名全零）。串口存档 results/o152-fix28s7av/（23 文件），大盘暂存已清，QEMU 空闲，build EFI 仍 fix27 07f59b6d。
### §92.2 阶段六十三裁决（2026-12-13）：G-D② PASS、⑤ FAIL，不封 fix28
**判据逐项**：G-A/G-B/G-C 沿既有 PASS。**G-D② PASS**：§63 池 halt=1 boot≤2（o215r1-boot3 [HLT:F45]），halt 后 [F64HB] 81 行、tick 616→16884 严格递增、该 boot RESULT 14/14——单 CPU 停泊、机器继续直接证据成立，§91 证据缺口补齐。G-D① PASS（discard=1 serrel=1 无停滞）；③ PASS（wedge 1 例 swclr 恢复、kern kill 1 boot≤2、ESC=0）；④沿 §91 PASS。**G-D⑤ FAIL**：o215 run1 45/60，均值线数学不可能，不事后改判据、不封版，fix27 仍定版，approd 保留候选。
**定性**：分 boot 独立帽口径成立（每 boot 帽内独立完成、RESULT 齐全，boot4 wall1492 贴帽完成）；红因是分数本身——boot1 nav 全死丢 8 分＋boot4 cancel nav 死丢 7 分，与 §85/§91 基础降级率同族，严重度签名干净（esc=0、wedge 全恢复、discard 释放接合、halt 单 CPU 继续）。o215 approd 分数样本池更新：59（§62 链）、45（§63 run1），均值判据在当前降级率下不可达。
**去留/建议（待主线拍板）**：①接受严重度证据、重新预登记 o215 分数口径（如单跑线/严重度加权）后重跑；②nav 降级根因 hunt（boot1 b1/b2 全死形态与 wedge 时序对照）；③维持 fix27 定版、fix28 处置栈作候选挂账。残余同 §91.0 不变。

## §93 阶段六十四：o215 分数口径按 fix27 基线重新预登记＋重跑封版
### §93.0 重新预登记（2026-12-13 18:12 用户拍板，跑之前落盘，落盘后不事后改）
**背景**：§63 G-D⑤ FAIL（approd o215 池 59、45，均值线 ≥55 数学不可能；fix27 池 60/60/59/56 均值 58.75、极差 4；严重度签名干净）。用户拍板按 fix27 基线重登记分数口径重跑封版。G-A/G-B/G-C 与 G-D①②③④ 沿既有 PASS 不重跑；本轮新 boot 池复核①③严重度项。
**产品形态**：approd 不变（378f08a05f863891，ap1 在内、证据打印保留、纯度断言同 §91.0）；fix27 对照臂 BOOTX64.fix27.EFI（07f59b6d5fc19252）。环境前置同 §92.0（QEMU 无活进程、端口 18443/18099/21501/21502 残留 o215-site 按 PID 清、双臂哈希核对）。
**harness**：qemu_o215_hunt5_s63.py 原样（分 boot 独立帽 1,500 秒/boot、dwell 45 秒/boot、共盘顺序、独立 RESULT/串口存档 results/o152-fix28s7aw/、独立状态目录）。boot 撞帽＝该 boot 未完、后续 boot 照跑，未达检查计失败，分数固定分母 /60 不缩水。
**跑序**：approd run1 → fix27 run1 → approd run2 → fix27 run2 交替（防环境漂移），每跑 4 boot，共 16 boot。
**判据（任一不过即停轮不封、不改判据）**：
- 有效性门：fix27 两跑均值 ≥50；低于此判本轮环境无效，整轮重跑至多一次，第二次仍无效停轮报主线（不封）。
- G-D⑤ 分数（fix27 基线锚）：approd 两跑均值 ≥ fix27 两跑均值 − 8（锚＝fix27 历史池极差 4 的两倍，容纳已知 nav 基础降级率的臂间差，不容纳数量级退化）；且 approd 均值 ≥50 绝对下限（防双臂同日同塌蒙混）；且 approd 单跑 ≥45（沿 §91/§92 单跑线不放松）。
- 严重度零容忍（approd 8 boot 池复核①③）：discard/serial 泄漏停滞=0（discard 后串口/HB 静默即红，serrel 接合或无 discard 为过）；[F59ESC]=0；wedge 未恢复=0（任一 boot wedge>0 且 swclr=0 即红）；halt boot ≤2 且每例 halt 后 ≥2 行 [F64HB]、tick 严格递增；kern kill boot ≤2。硬红（ESC>0/停滞/halt boot 达 3）即时停轮。
**执行**：环境前置→四跑交替；停滞按 PID 杀 QEMU（禁 pkill -f），每跑清大盘暂存，串口先存档。
**封版交付（判据全过才执行）**：定版 P11-fix28，KERNEL.EFI＝approd EFI，install.img＋update.tar.gz 同 fix27 三件套格式存 results/，镜像上传 Drive「Alex OS 镜像」，GitHub 同步（sync-repos.sh），演示视频 demo-P11-fix28.mp4，封版说明残余如实写（首个 RF 创造子未定罪、跨 CPU switch 楔恢复未实现、载体未定罪、nav 基础降级率）。不过：停轮报主线，不封、不改判据，fix27 仍定版。
### §93.1 执行（2026-12-13 18:18–19:38 CST，备用机 KVM）
环境前置：残留 o215-site 按 PID 清除、端口全空、approd 378f08a05f863891 纯度全过、fix27 07f59b6d5fc19252 哈希核对。approd run1 分 boot：boot1 8/13 wall725（签名全零、fix=6）；boot2 9/15 wall889（wedge=1 swclr=1 恢复、escx=1、fix=14）；boot3 1/11 wall918（wedge=1 swclr=1 恢复、fix=3）；boot4 10/17 wall1070（[HLT:KF] 行 1090、halt 后 [F64HB] tick 0x2523→0x25EB→0x26B3 严格递增、wedge=1 swclr=1、kill=1、fix=15）。run1 合计 28/60。fix27 run1：13/13＋16/16＋14/14＋17/17＝60/60，wall 246/224/191/304 秒，签名全零——环境健康、有效性门方向成立。approd run1 28＜单跑线 45，且均值上限 (28+60)/2=44＜绝对下限 50、亦＜fix27 均值−8 的任何可能值，判据数学不可能，按 §93.0 停轮：apr2-boot1 已完成 12/13 wall223（签名全零）后于 boot2 中途按 PID 杀 driver/QEMU（partial 串口存档，签名全零），fix27 run2 未跑。串口存档 results/o152-fix28s7aw/（30 文件），大盘暂存已清，QEMU 空闲（仅僵尸进程），build EFI 仍 fix27。
### §93.2 阶段六十四裁决（2026-12-13）：G-D⑤ FAIL，不封 fix28
**判据逐项**：G-A/G-B/G-C 与 G-D①②③④ 沿既有 PASS。有效性门：fix27 run1 60/60（run2 未跑，均值门未形式完成，但单跑满分＋wall 正常，环境无效排除）。**G-D⑤ FAIL**：approd run1 28/60，单跑线 ≥45、均值 ≥50、均值 ≥fix27−8 三线全数学不可能，不事后改判据、不封版，fix27 仍定版，approd 保留候选。严重度复核（approd 5 boot 池）：discard/serial 停滞=0、ESC=0、wedge 3 例全 swclr 恢复、halt 1 boot≤2 且 HB tick 递增证据齐、kern kill 1 boot≤2——严重度零容忍项全过，红因纯分数。
**定性**：同日交替对照把臂间差钉死——fix27 60/60 wall 合计约 965 秒，approd 28/60 wall 合计约 3,602 秒，nav/fetch 长负载降级今日显著重于 §85/§91/§92 样本（approd 池更新 59、45、28），非环境、非严重度签名。分数口径再放宽已无锚可依（28 距 fix27 基线 32 分），封版去向须主线/用户重新拍板：nav 降级根因 hunt，或维持 fix27、fix28 候选挂账。残余同 §93.0 不变。

## §94 阶段六十五：nav 降级根因 hunt（二分 approd 引入面）
### §94.0 预登记（2026-12-13 19:54 用户拍板猎根因，落盘后不事后改）
**背景**：§93 approd 28/60 vs fix27 60/60 同日交替，臂间差钉死；approd 池 59/45/28，严重度干净。§90 打印剥离更差、修复频率/检测器开销排除。离线复核 §93 串口：boot3 浏览器未打开（[WM] open=0、focus terminal、VGPU flush 992 次、tcp=0），boot1 b1 loaded 后 b2 两试 False——降级面是 GUI/输入/nav 时序，非 fetch 本身。
**引入面清单（approd 相对 fix27）**：①阶段三十归一化 hunt30（clone/fork uf[19]=0x202）；②检测栈 hunt12–26＋V9/V10/V11（f45/f46/f48/f52/f57 仪器与证据打印）；③处置栈 aa1 repair/kill、ab1 V11 窗口、ad1 discard、ae1 sw 同步清、af1 KF 签名、ag1 锁释放、ak1 savclr、an1 预算改革、ap1 serial 强释；④aj1 E4 disarm＋自测 disarm；⑤证据打印保留（剥离已证更差，不作臂）；守卫 (b) 不撤、不作臂。检测/处置逻辑本体不改，仅用历史 prod 形态 EFI 作二分臂（实验开关等价物），approd 产品形态不变。
**二分梯子（历史 prod 形态）**：s7prod（阶段七，fix27+patch_fix28）→ gprod(11) → iprod(14) → kprod(16) → lprod(17) → mprod(18) → nprod(20) → oprod(21) → pprod(22) → qprod(24) → rprod(25) → sprod(26) → tprod(27) → uprod(28) → wprod(30，含归一化) → zprod(38，containment) → ajprod(50，aa–ag 处置＋aj disarm) → akprod(52) → amprod(54) → anprod(55) → approd(57，+ap1)。aj/ak/am/an/ap EFI 现存，余者按 build_fix28s7*prod.sh 重建。
**判别指标与判据**：o215 分 boot 独立帽 1,500 秒/boot、dwell 45 秒（harness qemu_o215_hunt5_s63.py 原样），每臂一跑 4 boot，分数 /60、wall 合计、nav loaded 数、签名计数。臂判降级：分数 ≤45 或 wall ≥同轮 fix27 的 2 倍；判干净：分数 ≥55 且 wall ≤fix27 的 1.5 倍；居中判未定、该臂补跑一轮再判。fix27 同轮对照至少一跑，有效性门 fix27 ≥55（低于判环境无效、整轮重跑至多一次）。
**第一轮臂序**：ajprod → fix27 → zprod（重建）→ 按结果定方向：aj 降级→向 wprod/tprod 以前二分；aj 干净 z 降级→处置栈 aa–ag 反而改善、向 ak/am/an/ap 逐级；aj/z 均干净→ak/am/an/ap 逐级；aj 干净 z 未定→z 补跑。串口存档 results/o152-fix28s7ax/，独立状态目录，停滞按 PID 杀 QEMU，每跑清大盘暂存，.done 断点续跑。
**不碰**：阶段三十修复、检测/处置逻辑本体、守卫 (b)；不谈封版，fix27 仍定版；裸机臂暂缓。
### §94.1 第一轮执行（2026-12-13 20:03–21:31 CST，备用机 KVM）
ajprod：boot1 13/13 wall230、boot2 撞帽 1,500 秒无 RESULT（hlt=1 kill=1 discard=1、串口 499 行）、boot3 5/14 wall825 navfail=4、boot4 11/17 wall1052；合计 ≤45/60、wall 3,607 秒，判降级。fix27：13/13＋13/16＋14/14＋17/17＝57/60、wall 1,046 秒，有效性门过。zprod 重建 rc=0（EFI 80e70531279d8e25，存 build/BOOTX64.EFI.fix28s7z，驱动预期名不符未跑）。按 §94.0 方向（aj 降级→向 wprod/tprod 以前二分），第二轮：zprod 跑 → wprod 重建＋跑 → tprod 重建＋跑，判据同 §94.0，串口同存 results/o152-fix28s7ax/。
### §94.2 第二轮执行（2026-12-13 21:32–12-14 00:37 CST，备用机 KVM）
zprod：7/13 wall706 navfail=2、boot2 撞帽、boot3 preflight 失败 rc=1（宿主 server 面、非客机）、boot4 撞帽，判降级。wprod（b1de5b2186c4b52f）：boot1 harness QEMU monitor socket 缺失 rc=1、8/15 wall1247、6/14 wall637 navfail=2、boot4 撞帽，判降级。tprod（阶段二十七）：12/13 wall276、boot2 撞帽、10/14 wall506 navfail=2、9/17 wall1219，合计 ≤47/60 wall 3,501 秒，判降级。降级已回溯至阶段二十七形态，处置栈（aa–ap）与归一化（三十）均非必要条件。第三轮二分：lprod（阶段十七）→ gprod（阶段十一）重建＋跑，判据同 §94.0；l 干净→嫌疑区间十八至二十七，l 降级→继续向 s7prod（阶段七）回溯。
### §94.3 第三轮执行（2026-12-14 00:45–01:45 CST，备用机 KVM）
lprod（3c6232bd549ffa90，阶段十七）：12/13＋15/16＋13/14＋15/17＝55/60、wall 1,069 秒、navfail=0，判干净。gprod（阶段十一）：11/13＋16/16＋14/14＋boot4 撞帽，单 boot 长负载降级样本、整臂未定（l 干净已使 g 非必要）。嫌疑区间收窄至阶段十八至二十七引入面。第四轮：qprod（二十四）→ pprod（二十二）→ rprod（二十五）重建＋跑，判据同 §94.0，梯子判读定位首个降级形态。
### §94.4 第四轮执行（2026-12-14 01:50–03:10 CST，备用机 KVM）
qprod（阶段二十四）：4/13 wall890 navfail=4、8/15 wall1229、4/14 wall829 navfail=4、9/17 wall1170，合计 25/60、wall 4,118 秒，判降级。嫌疑区间收窄至阶段十八至二十四。pprod/rprod 重建失败：p 脚本 n1 产品检查 grep `f48_race_retries`（verify-only 名，产品形态为 `f48_att`）历史脚本 bug、失败留脏树致 r baseline 校验失败；已 restore_base_s7.sh 恢复基线（10/10＋fix27 EFI）。修正 p 检查后重跑 p（二十二）→ r（二十五）。
### §94.5 第五轮执行（2026-12-14 03:13–04:29 CST，备用机 KVM）
pprod 首建再败于 n1 泄漏检查 grep `F48RACE` 命中产品注释（非打印），已改查打印串 `\[F48RACE\] me=` 并 restore 基线。rprod（阶段二十五）：5/13 wall892 navfail=4、boot2 撞帽、5/14 wall830 navfail=4、9/17 wall1171，判降级（与 q 一致）。第六轮梯子：pprod（二十二）→ mprod（十八）→ nprod（二十）→ oprod（二十一）重建＋跑，定位十八至二十四内首个降级形态；失败臂自动 restore 基线续跑。
### §94.6 第六轮执行（2026-12-14 04:39–05:00 CST，备用机 KVM）
pprod 再败 n2 泄漏检查同族注释命中，已改打印串。mprod（阶段十八）：12/13＋12/16＋13/14＋15/17＝52/60、wall 1,007 秒、navfail=0，居中（分数未达干净线 55、wall 与 fix27 同级、无 nav 失败），不判降级。nprod/oprod 重建败于同一 n1 检查历史 bug（q 起已修正为 f48_att/f48_prt_* 形式），已按 q 形式修正 n/o 并 restore 基线。第七轮：nprod（二十）→ oprod（二十一）→ pprod（二十二）。
### §94.7 第七轮执行与 p→q 定位（2026-12-14 05:02–06:24 CST，备用机 KVM）
nprod（二十）：12/13、boot2 撞帽、13/14、16/17，居中。oprod（二十一）：12/13＋15/16＋3/11＋15/17＝45/57 wall1,218，居中。pprod（二十二）：13/13＋15/16＋14/14＋17/17＝59/60、wall 894 秒、navfail=0，判干净。qprod（二十四）25/60 降级——p→q 唯一产品增量为 patch_fix28q1 product（V8 f45 rflags 硬化：f52_fl_ok 掩码 0xFFFFFFFFFFC38028 较旧 C08028 新增 RF bit16＋VM bit17 必须为 0；q2 product 为 no-op）。串口证据：q boot1 [F45BAD] 228 条，样本 fl=0000000000010202（RF 置位、其余合法）bad=19；p 四 boot F45BAD 合计 1。approd 串口 F45BAD 每 boot 3–14 条仍在。第八轮因果臂：approd 变体 apx＝approd 构建链仅把 f52_fl_ok 掩码改回 C08028（放行 RF/VM），o215 同口径跑；apx 干净→q1 硬化定罪为 nav 降级根因组件。
### §94.8 第八轮执行（2026-12-14 06:34–07:13 CST，备用机 KVM）
apx（f40ff400c9ac8154，approd 仅 f52_fl_ok 掩码 C38028→C08028）：boot1 13/13 wall209、boot2 16/16 wall209、boot3 14/14 wall192，三 boot 满分、F45BAD=0、hlt/wedge/kill/discard 全零；boot4 撞帽（串口 301 行、hb=12、kill=2、早期停滞签名，与 nav 降级形态不同）。整臂居中，按 §94.0 居中补跑：apx 第二跑＋fix27 对照同口径，apx 补跑干净（≥55 且 wall≤1.5 倍）即定罪 q1 硬化。
### §94.9 第九轮执行（2026-12-14 07:16–08:08 CST，备用机 KVM）
apx 第二跑：4/13 wall911 navfail=4、12/15 wall801、14/14 wall193、9/17 wall1188，合计 39/59、wall 3,093 秒，判降级。掩码改回不治 approd——q1 硬化不是 approd 降级的唯一/充分根因（apx 首跑三 boot 满分属方差）；p 干净/q 降级跃迁仍待复核。fix27 对照臂路径错误 rc=1（非客机）。第十轮复核：pprod 第二跑→qprod 第二跑→fix27 对照（正确路径），确认跃迁可复现性。
### §94.10 第十至十一轮执行（2026-12-14 08:49–11:15 CST，备用机 KVM）
pprod 第二跑 56/60 wall939 干净（p 池 59/56）；qprod 第二跑 40/60 wall2,336、第三跑 ≤40/60 wall4,002（q 池 25/40/≤40 全降级）；fix27 对照 59/60 wall949。p→q 跃迁可复现，唯一产品增量 q1 硬化。apx 掩码改回不治 approd，说明 q 之后另有降级叠加或交互。第十二轮因果臂：qprod 变体 qm＝q 构建链仅掩码改回 C08028；qm 干净→q1 为引入点根因，approd 残余降级另行二分 q→ap。
### §94.11 阶段六十五裁决（2026-12-14 12:02 CST）
qm（q 仅掩码改回 C08028，a2a3b70b5514463f）：13/13＋5/12＋14/14＋15/17＝47/56、wall 2,031 秒，居中——优于 q 池（25/40/≤40）但未达干净。结论：nav 降级引入点定位于 pprod（阶段二十二，池 59/56 干净）→ qprod（阶段二十四，池 25/40/≤40 降级）之间，唯一产品增量为 patch_fix28q1 product（V8 f45 rflags 硬化：内联检查改 f52_fl_ok 函数调用＋掩码新增 RF/VM 位）。掩码单独改回在 q 与 approd 两处均只部分改善、不治愈，机制未定罪于 RF/VM 位本身，候选为函数调用/代码布局时序或与后续处置栈交互。修复建议（待主线拍板）：①approd 形态完整回退 q1 产品硬化（保留 verify 仪器、恢复 f45 内联旧掩码），须处理 v1/ab1/z1 对 f52_fl_ok 的包装依赖；②或 f52_fl_ok 强制内联＋旧掩码。任一修复后重跑 o215 双跑＋终局门禁再谈封版。fix27 仍为现行定版。

## §95 阶段六十六：回退 q1 产品硬化＋o215 复验＋终局门禁
### §95.0 预登记（2026-12-14 主线拍板走 §94.11 建议①，落盘后不事后改）
**背景**：§94.11 nav 降级引入点 pprod（池 59/56 干净）→qprod（池 25/40/≤40 降级），唯一产品增量 patch_fix28q1 product（f52_fl_ok 助手＋f45 改调用、掩码 C08028→C38028 新增 RF/VM 位）；掩码单独改回（apx/qm）只部分改善。主线选完整回退 q1 产品硬化：回 pprod 已证干净形态，q1 纵深防御回退（RF 源头已有阶段三十归一化），不留半截形态。
**回退构造（ar1 尾补丁，approd/aqrel 链尾 ap1 之后）**：新产品形态 **arprod**＝approd 构建链＋patch_fix28ar1；inj 臂 **arrel**＝aqrel 链＋ar1；val 臂沿 §91.0③用产品形态 arprod 本身。ar1 只做一处代码回退：f45_tail_sanity 由 `if(!f52_fl_ok(fl))` 恢复为 q1 前内联旧掩码 `if(!(fl&0x2)||(fl&0xFFFFFFFFFFC08028ULL))`（与 pprod 形态逐字同）。verify 仪器全保留（f52_validate/gate_push 钩子/selftest/证据打印不动）。包装依赖处理：f52_fl_ok 定义与 C38028 掩码**保留不改**——它已是后续检测/处置的共用件（aa1 f59_class RF-only 分类靠 RF 位判别、f52_validate、v1 f52_fl_ok_pub 包装供 sched.c f53_sav），改掩码会改处置分类本体（本阶段禁区）；z1/ab1 自带内联 C28028 不依赖助手、不动。回退的执法面恰为 q1 产品增量在 approd 中的唯一执法点 f45（approd F45BAD 每 boot 3–14 条即此点）。ar1 断言：f45 调用恰一处、回退后 f45 无调用、助手定义/包装/aa1 调用/C28028 两处全在，任一不符构建失败。阶段三十修复、检测/处置逻辑本体、守卫 (b) 不动。
**等价核验**：arprod 连建两次，双 PE 时间戳清零归一化（主 PE e_lfanew+8＋内嵌 PE，§66 口径）后逐字节一致才算构造确定；arprod vs approd 归一化差异字节数只记录不作判据。纯度断言同 approd（[F68SERREL]/[F67ESCX] 在场、[F68RES]/[F68INJ]/[F67CAR]/自测/E4 武装缺席）。
**第一关 o215 双跑先行（判据沿 §93.0 原样，approd→arprod）**：arprod/fix27 交替各 2 跑（ar1→f27-1→ar2→f27-2），harness qemu_o215_hunt5_s63.py 原样（分 boot 独立帽 1,500 秒/boot、dwell 45 秒、固定分母 /60、撞帽 boot 未达检查计失败）。有效性门 fix27 两跑均值 ≥50（低于判环境无效整轮重跑至多一次）；arprod 两跑均值 ≥fix27 均值−8 且 ≥50 且单跑 ≥45；严重度零容忍复核 arprod 8 boot 池（discard/serial 停滞=0、ESC=0、wedge 未恢复=0、halt ≤2 boot 且每例其后 ≥2 行 [F64HB] tick 严格递增、kern kill ≤2 boot；硬红 ESC/停滞/halt 达 3 boot 即时停轮）。数学不可能（§93 先例）可提前停轮。**分数/严重度不过即停轮报主线，不进门禁、不改判据。**
**第二关终局门禁整轮重跑（产品形态已变，旧 PASS 不沿用；判据沿 §88/§91/§92/§93 最新口径）**：
- G-A inj 定向 arrel 1×4（§88.0）：每 boot p234done≥2（探针面死/输入面死重试口径同 §88.0，至多整轮重跑一次、重跑轮独立全过、首轮不合并）；全形状各 ≥2 boot 行使；serhold serrel≥1 于 ≥2 boot；零 serial 泄漏停滞签名。
- G-B o153 arprod 三跑（链内一跑＋补跑两轮）各 3/3，halt/wedge/kill 全零。
- G-C run-chain 七项 arprod（o163→o164→o157→o181→o182→o153→o215，独立状态目录）：o164/o157/o181 全 PASS；o163/o182 链内红允许复跑一次须全 PASS（9/9、17/17），再红 FAIL；链内 o153 计 G-B 池、链内 o215 严重度入池记录（整跑帽 harness 与 §93 分 boot 口径不同，分数不入 G-D⑤ 均值，硬红 ESC/停滞仍停轮）。
- G-D val arprod 4 boot（分 boot 独立帽 1,500 秒、dwell 45 秒、共盘顺序）＋第一关 o215 双跑 8 boot 成池：①discard/serial 泄漏停滞=0；②halt ≤2 boot 且每例单 CPU（其后 ≥2 行 [F64HB] tick 严格递增）；③wedge 未恢复=0、kern kill ≤2 boot、ESC=0；④val 浏览器 open ≥2/4；⑤o215 分数沿第一关 §93 口径（已过才进门禁，不重跑）。
- 执行序 G-A→val→chain→（o163/o182 复跑如需）→o153 补跑×2；中途硬红（ESC>0、停滞、halt 达 3 boot、chain o164/o157/o181 红、链内 o153 非 3/3）即停轮存档判 FAIL 不烧余项。
**环境/纪律**：发车前 QEMU 无活进程实查（僵尸不算）、端口 18443/18099/21501/21502 无残留（残留 o215-site 按 PID 清）、双臂哈希核对；串口先存档 results/o152-fix28s7ay/、独立状态目录、长跑 .done 断点续跑、停滞按 PID 杀 QEMU（禁 pkill -f）、每跑清大盘暂存、build EFI 收尾还原 fix27。
**封版交付（两关全过才执行）**：定版 P11-fix28，KERNEL.EFI＝arprod EFI，install.img＋update.tar.gz 同 fix27 三件套格式存 results/，镜像上传 Drive「Alex OS 镜像」，GitHub 同步（sync-repos.sh），演示视频 demo-P11-fix28.mp4，封版说明残余如实写：首个 RF 创造子未定罪（hunt-C，裸机臂用户暂缓）、跨 CPU switch 楔恢复未实现、载体未定罪、q1 f45 硬化已回退（RF/VM 位执法回 pprod 旧掩码，纵深防御让位于 nav 干净形态）、o215/val 基础降级率。任一关不过：停轮报主线，不封、不改判据，fix27 仍定版。
### §95.1 执行（2026-12-14 12:08–13:54 CST，备用机 KVM）
构造：ar1 首版断言 C28028 计数误写 2（树内 z1/ab1 共用一处 f57_fault_check，实为 1），修正后 arprod 连建两次成功（raw b10b92794fda4d6c/1c5bccb7857c467a、size 6,874,112 同 approd），双 PE 时间戳清零归一化逐字节一致（norm 9d1d2bebba7422a1；仅主 PE 清零差 1 字节，落内嵌 PE 时间戳 0x384250），纯度断言全过，build EFI 还原 fix27。arprod vs approd 归一化差异 2,827,795 字节（布局移位）。
o215 交替：arr1 13/13＋16/16＋14/14＋17/17＝**60/60**（wall 212/208/195/283 秒，f45bad 合计 1、wedge 1 例 swclr 恢复、boot4 hlt=1 其后 [F64HB] 115 行 tick 0xB0D→0x64BD 严格递增）；f27r1 **60/60**（wall 206/210/196/286 秒，签名全零，环境健康）；arr2 boot1 5/13 wall908 navfail=4（wedge swclr 恢复）、boot2 撞帽 1,500 秒无 RESULT（discard=1 serrel=1 接合、kill=1 idle tid=-1、串口续行至 1,662 行非全机静默）、boot3 13/14 wall185（wedge swclr 恢复）。arr2 上限 5+0+13+17=35＜单跑线 45、均值上限 47.5＜50，判据数学不可能，按 §95.0 停轮：boot4 partial 串口先存档后按 PID 杀 driver/harness/QEMU，f27r2 未跑（§93 先例），build EFI 还原 fix27 07f59b6d，QEMU 空闲，大盘暂存已清。串口存档 results/o152-fix28s7ay/（39 文件）。
### §95.2 阶段六十六裁决（2026-12-14）：o215 FAIL，不进门禁，不封 fix28
**判据逐项**：有效性门方向成立（f27r1 60/60，r2 未跑均值门未形式完成，环境无效排除）。**分数 FAIL**：arprod 60、≤35，均值 ≤47.5＜50 且单跑 ＜45、亦＜fix27 均值−8 任何可能值，不事后改判据。严重度复核（arprod 7 boot＋partial 池）：discard/serial 停滞=0（两例 discard 均 serrel 接合、串口/HB 续行）、ESC=0、wedge 3 例全 swclr 恢复、halt 1 boot≤2 且 HB tick 递增证据齐、kill 1 boot（idle）≤2——严重度零容忍全过，红因纯分数。终局门禁未进（§95.0 明文），不封版，fix27 仍定版，arprod 保留候选。
**定性**：q1 回退行使成立（f45bad 由 approd 每 boot 3–14 条降至池内合计 1，arr1 满分 60/60 与 f27 同级），但 arr2 boot1 nav 全死＋boot2 撞帽复现长负载降级——完整回退 q1 产品硬化不治愈 nav 降级，与 apx/qm 掩码改回部分改善同向：q1 是引入点标记而非充分根因，机制仍候选函数调用/代码布局时序或与后续处置栈交互（§94.11）。去向待主线拍板：继续猎（q→ap 逐级二分/布局时序对照）、或维持 fix27、fix28 候选挂账。残余同 §95.0 不变。

## §96 阶段六十七：q→ap 窗口二分定位 nav 降级引入组件
### §96.0 预登记（2026-12-14 14:04 用户拍板再猎一轮 q→ap 二分，落盘后不事后改）
**背景**：§94.11 引入点 pprod（22，池 59/56 干净）→qprod（24，池 25/40/≤40 降级），唯一产品增量 q1 f45 硬化；§95 完整回退 q1 的 arprod run1 60/60、run2 长负载降级复现（≤35），q1 是标记非充分根因。历史梯子 q 之后各形态（r25/t27/w30/z38/aj50/an55/ap57）全部降级——q→ap 窗口内无单一组件是降级的必要条件；本轮以 arprod（q1 已回退）为基线逐组件开关/回退，测语境充分性与交互。降级间歇、时序/布局敏感（§94.8 apx 首跑三 boot 满分次跑 39/59、§95 arprod 60/≤35），单跑满分不定罪不洗清。
**q→ap 增量清单（逐臂候选）**：r1/s2/t1/u1/v1 检测增量（25–29，V9/V10/V11 与 f52 助手调用面）、w1/hunt30 归一化（30，阶段三十修复本体不碰、不作臂）、z1 containment（38）、aa1 repair/kill（40）、ab1 V11 窗口（41）、ad1 discard（44）、ae1 sw 同步清（45）、af1 KF 签名（46）、ag1 锁 owner 追踪（47，sched_lock 热路径）、ah1 HB park 打印（48）、aj1 E4 disarm（50）、ak1 savclr＋streak 强清（52，sched_common 热路径）、an1 预算改革（55，sched_common 热路径）、ap1 serial 强释（57）、证据打印（§90 剥离更差，不作臂）。守卫 (b) 不撤、不作臂；检测/处置逻辑本体不改，开关臂仅尾补丁实验门控，产品形态 approd/arprod 不变。
**布局对照臂（校准）**：任何开关臂同时移位代码布局，改善无法与布局效应区分，故设 LAYOUT 臂＝arprod 构建链＋尾补丁 as1（memory.c 末尾追加 used 4KiB nop 函数，零语义、纯 .text 移位）。LAYOUT 降级率若与 arprod 基线同级，开关臂改善可归因组件；若 LAYOUT 本身大幅摆动，机制定性为布局/时序竞态，组件归因须以多臂一致性为准、不单臂定罪。
**判别指标与判据**：o215 harness qemu_o215_hunt5_s63.py 原样（分 boot 独立帽 1,500 秒/boot、dwell 45 秒、固定分母 /60、撞帽 boot 未达检查计失败）。boot 判降级：navfail≥2 或 wall≥600 秒或该 boot 分数≤该 boot 满分−4；run 判降级：分数≤45 或 navfail 合计≥4；run 判干净：分数≥55 且 navfail 合计=0；居中延长一跑。每臂先 2 跑（8 boot），干净信号（2 跑全干净）延长第 3 跑确认；组件定罪须同时满足：开关臂 3 跑全干净、同轮 arprod 基线至少 1 跑降级、fix27 有效性≥55。fix27 每轮至少 1 跑，有效性门≥55（低于判环境无效、整轮重跑至多一次）。
**第一轮臂序（交替）**：arprod r3 → fix27 r1 → LAYOUT r1 → arprod r4 → LAYOUT r2。arprod 池扩至 4 跑定基线分布；LAYOUT 与基线同轮对照。后续轮次按结果定：LAYOUT 干净信号→布局竞态定性、转多布局点对照；LAYOUT 降级→逐组件开关臂（优先热路径 ak1/an1/ag1 与处置执法门控 aa1/ad1），每轮基线＋一开关臂交替。
**严重度监控**：每 boot counts（hlt/wedge/kill/esc/escx/discard/serrel/swclr/fix/hb/f45bad）全程记录；开关臂出现 ESC>0 或 serial 停滞签名（串口静默＋HB 停）即停该臂、存档记录，不烧余跑；halt/kill/wedge 计数入池报告不单独停轮（处置门控臂预期签名回升，判读时与 nav 分开）。
**纪律**：发车前 QEMU 无活进程实查（僵尸不算）、端口 18443/18099/21501/21502 无残留；串口存档 results/o152-fix28s7az/、独立状态目录、.done 断点续跑、停滞按 PID 杀 QEMU（禁 pkill -f）、每跑清大盘暂存、构建后 build EFI 还原 fix27；不谈封版，fix27 仍定版，裸机臂暂缓。
### §96.1 第一轮执行（2026-12-14 14:14–16:35 CST，备用机 KVM）
构造：asprod（arprod＋as1 4KiB nop pad，931a6869e4660006，size 6,878,208＝arprod+4096）构建 rc=0、纯度断言过、build EFI 还原 fix27。交替五跑：arr3 13/13＋16/16＋14/14＋boot4 撞帽（nav_about about:downloads False 重试）＝43/60 降级；f27r1 12/13＋16/16＋14/14＋16/17＝58/60 navfail=0，有效性门过；layr1 7/13（wall680 navfail2）＋16/16＋14/14＋17/17＝54/60 navfail2 居中；arr4 13/13＋16/16＋1/11（wall903 navfail4）＋17/17＝47/60 navfail4 降级；layr2 13/13＋13/16＋13/14＋boot4 撞帽（about:downloads False）＝39/60 降级。arprod 池扩至 60/≤35/43/47（降级 boot 4/16，本轮双跑皆降级）；LAYOUT 池 54/39（降级 boot 2/8，与基线同轮 2/8 同级）——纯 4KiB 布局移位既不治愈也不显著恶化，开关臂改善可归因组件、布局单独不是杠杆。严重度：ESC 全零、serial 停滞零，halt layr2 两 boot 各 1（HB 续行）、wedge 全 swclr 恢复。串口存档 results/o152-fix28s7az/，大盘暂存已清，QEMU 空闲。
第二轮（§96.0 方向：LAYOUT 降级→逐组件开关，热路径优先）：atprod＝arprod＋at1（ag1 sched_lock owner 追踪写门控：f64_sl_lock/unlock 去 owner 写/清，f64_init 保留使 owner 恒 0、discard lk=0 强释不触发，锁本体与处置逻辑不变）；臂序 f27r2 → atr1 → arr5 → atr2，判据同 §96.0。
### §96.2 第二轮执行（2026-12-14 16:38–19:22 CST，备用机 KVM）
构造：atprod（arprod＋at1 ag1 owner 门控，74c5c92f739331d8，size 同 arprod）构建 rc=0、纯度过。交替四跑：f27r2 60/60 navfail0 有效性门过；atr1 13/13＋13/16＋14/14＋8/17（wall1187）＝48/60；arr5 13/13＋9/15（wall848）＋14/14＋boot4 撞帽＝36/60；atr2 5/13（navfail4）＋boot2 撞帽＋9/14（navfail2）＋11/17（wall1224）＝25/60 navfail6。ag1 门控臂双跑皆降级（降级 boot 5/8，不优于基线同轮 arr5），ag1 sched_lock owner 追踪排除为治愈杠杆。arprod 池 60/≤35/43/47/36。严重度：ESC/serial 停滞/discard 全零，halt 1 boot、kill 1 boot、wedge 全 swclr 恢复。串口存档 results/o152-fix28s7az/（110 文件），大盘暂存已清，QEMU 空闲，build EFI 还原 fix27。
第三轮（热路径下一顺位）：auprod＝arprod＋au1（ak1 热路径门控：switch-in staging 检查＋streak≥128 强清块门控，helper 与 repair 时调用保留，守卫 (b) 本体不动）；臂序 f27r3 → aur1 → arr6 → aur2，判据同 §96.0。
### §96.3 第三轮执行（2026-12-14 19:25–20:59 CST，备用机 KVM）
构造：auprod（arprod＋au1 ak1 热路径门控，1d300f8aefcca266）构建 rc=0、纯度过。交替四跑：f27r3 56/60 navfail0 有效性门过；aur1 13/13＋16/16＋5/14（wall847 navfail4）＋17/17＝51/60 navfail4 降级；arr6 13/13＋13/16＋14/14＋8/17（wall1186）＝48/60 降级；aur2 13/13＋13/16＋14/14＋16/17＝56/60 navfail0 干净。ak1 门控臂 51/56（降级 boot 1/8，基线池降级 boot 7/24）——方向改善但 aur1 降级跑阻断 §96.0 定罪线（3 跑全干净），不洗清不定罪。arprod 池 60/≤35/43/47/36/48。严重度：ESC/halt/kill/serial 停滞全零，discard 1 boot serrel 接合，aur1-boot3 wedge=3 无 swclr（streak 门控后强清打印缺席、降级 boot 内 wedge 未经强清恢复）。串口存档 results/o152-fix28s7az/（159 文件），大盘暂存已清，QEMU 空闲，build EFI 还原 fix27。
第四轮（累积足迹判别）：avprod＝arprod＋av1 联合门控（ag1 owner＋ak1 热路径＋[F64HB] 心跳打印三者同时门控，HB 计数本臂恒 0 为设计）；臂序 f27r4 → avr1 → arr7 → avr2，判据同 §96.0。mega 干净信号→延长第 3 跑＋臂内二分（ak1/ag1/HB）；mega 降级→q→ap 单组件/热路径组合 hunt 穷尽，机制转检测栈足迹/布局时序竞态定性。
### §96.4 第四轮执行（2026-12-14 21:02–23:23 CST，备用机 KVM）
构造：avprod（arprod＋av1 联合门控 ag1 owner＋ak1 热路径＋[F64HB] 心跳打印，f42b46d3ea97dc4d）构建 rc=0、纯度过。交替四跑：f27r4 57/60 navfail0 有效性门过；avr1 13/13＋7/15（wall1228）＋12/14＋boot4 撞帽＝32/60；arr7 13/13＋16/16＋14/14＋17/17＝60/60 navfail0 干净；avr2 5/13（navfail4）＋16/16＋10/14（navfail2）＋boot4 撞帽＝31/60 navfail6。联合门控双跑皆重度降级（降级 boot 5/8）、同轮基线满分——累积热路径足迹假说（ag1＋ak1＋HB 三者）排除为治愈杠杆；且 mega 臂 wedge=3 出现在 5/8 boot（基线 arr7 0/4），streak 强清是 wedge 恢复的实际承重件，门控之反而恶化。arprod 池 60/≤35/43/47/36/48/60。严重度：ESC/kill/serial 停滞全零，discard serrel 接合，hb=0 为设计。串口存档 results/o152-fix28s7az/（208 文件），大盘暂存已清，QEMU 空闲，build EFI 还原 fix27。注：22:2x Tailscale 隧道中断，轮询改走 18822 直连（cm-direct），实验本体在备用机不受影响。
第五轮（干净锚复核）：pprod（阶段二十二形态，59033dd080f20634，池 59/56）今日同条件复跑，臂序 f27r5 → ppr1 → arr8 → ppr2，判据同 §96.0。pprod 仍干净→p→q 引入点与 q→ap 组件 hunt 穷尽结论成立；pprod 降级→引入点框架须重估（环境/时序漂移）。
### §96.5 第五轮执行与阶段六十七裁决（2026-12-14 23:31–12-15 01:51 CST，备用机 KVM）
第五轮交替四跑：f27r5 56/60 navfail0 有效性门过（boot4 wall1343 13/17，fix27 本阶段首个慢 boot，仍≥55）；ppr1 57/60 navfail0 干净；arr8 8/13（navfail2）＋10/15（wall859）＋14/14＋boot4 撞帽＝32/60 navfail2 降级；ppr2 13/13＋boot2 撞帽＋14/14＋17/17＝44/60 降级。pprod 池扩至 59/56/57/44——干净锚非绝对：p 形态亦有降级跑（boot2 撞帽、hlt/f45bad 在场），p→q 是降级率跃升而非有无之分。arprod 池 60/≤35/43/47/36/48/60/32（8 跑，降级 boot 10/32）。严重度：ESC 全阶段零，kill 1 boot（arr8-boot1），halt 散见，discard/serrel 接合，wedge 除 mega 臂外均经 swclr 恢复。串口存档 results/o152-fix28s7az/（256 文件），大盘暂存已清，QEMU 空闲，build EFI 还原 fix27。
裁决：q→ap 窗口无单一组件可定罪。五轮有效性门全过（fix27 58/60/56/57/56）；开关臂全数降级或一降一净——LAYOUT 纯移位 54/39（既不治愈不恶化）、ag1 owner 门控 48/25、ak1 热路径门控 51/56、ag1＋ak1＋HB 联合门控 32/31（且 wedge 5/8 boot，streak 强清为 wedge 恢复承重件、门控反恶化）。机制定性：降级在 p 形态已以低率存在，q→ap 处置/检测栈整体抬升降级率，属累积足迹/时序竞态而非某组件逻辑错误；热路径粒度 hunt 穷尽，再细粒度（处置执行门控、检测增量逐个门控）预期同型且有严重度混杂。修复建议（待主线拍板）：①按率定性处置栈维持现状，G-D⑤ 改率型判据＋大样本（须用户拍板，非事后放宽）；②降级 boot 串口取证（wedge/swclr/fix 计数与降级相关性）猎机制；③产品侧减热路径足迹（HB 心跳打印等）作缓解、不宣称治愈。不谈封版，fix27 仍定版。
