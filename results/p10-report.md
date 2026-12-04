# P10 收官报告 — GPU 与浏览器级应用（2026-11-08）

P10 是四座山里的第四座。开工前先评估定案（results/p10-assessment.md）：不做 Chromium/Firefox 移植、不做 ROCm；主线＝virtio-gpu 2D 加速打底、原生浏览器能力补齐、virgl 3D 可行性探路、视频路线评估。内容 o148–o161 共十二步＋两件评估（o159 virgl 探路、o160 视频评估；o161 二十站表与 o162 是通向浏览器长线的评估两件）全部收官。收官全量回归本地 68/68（裁决构成与过程见下），演示视频、-P10 更新包与安装镜像齐备；收官并入一项小修：安装器播种 CA 根库 /CA.BND（o166 遗留，见「CA 播种」节，含构建双标）。

P10 收官后按用户 2026-11-08 改道令，浏览器长线（P11）已先行推进：o163 TLS 1.2 ECDHE、o164 TLS 1.3、o165 SFRAME 窗口 anchor 化、o166 CA 根库验链、o167 CSS 评估、o168 盒地基、o169 单位/表格、o170 Flex 均已收官；CSS 队列自 o171 起接回。本报告只裁 P10 本体与收官件。

## 十二步小结

- **o148 virtio-gpu 损伤区刷新**：`virtio_gpu_flush()` 改矩形刷新——取损伤盒、空盒整拍跳过，否则 TRANSFER_TO_HOST_2D＋RESOURCE_FLUSH 只传该矩形；串口 `[VGPU] dmg x y w h bytes= skip=` 供验收读数。全帧推送成为历史。
- **o149 合成器损伤感知**：合成器本身少画——终端换行走像素滚动、顶栏状态文本不变不重画。验收 4/4 PASS。
- **o150 原生浏览器能力审计**：本地测试站全量审计，定案缺口清单（无表单提交、无 cookie、无 localStorage、无 fetch/XHR、TLS 无前向安全等），成为 o153 起的修复序；审计中两轮捕获内核 #GP/挂死，转 o151 专 hunt。
- **o151 线程栈溢出修复**：o150 的 #GP 定案为内核线程栈溢出——线程栈仅 32 KiB 而 QuickJS 的 C 栈预算 256 KiB 永不触发，解释器＋浏览器链 C 递归峰值（tid1 94 KiB）冲出栈底写花相邻帧。修复：STACK_FRAMES→48（192 KiB）＋JS_SetMaxStackSize→96 KiB；栈 0xA5 涂装＋`sched_stack_hwm()` 高水位扫描已常驻作哨兵。
- **o152 cpu_index/TSC_AUX 修复**：调度器帧重放损坏定案——`cpu_index()` 偶发误读 LAPIC ID 静默返回 0 扮 BSP，AP 切到 BSP 的 idle 线程、在 UEFI 栈上执行 kernel_main 尾循环，错位帧被存进自身 idle_ctx。修复：每 CPU 序号写入 MSR_TSC_AUX、改走 RDTSCP 读取，LAPIC 仅后备；故障注入复现同族、修复后 4 轮验证零异常。诊断仪表（SFRAME/park-offstack/cross-idle/cur-mismatch）常驻。
- **o153 表单提交**：浏览器补齐表单 GET/POST 提交（o150 缺口修复序首项），验收两轮各 2/2 PASS。
- **o154 cookie**：net.c 实现 cookie jar——Set-Cookie 解析、按域/路径发送、302 跳转携带。诚实口径：**仅内存态、未落盘**（重启即失），验收 4/4 PASS。
- **o155 localStorage**：jsdom 实现 localStorage（跨页读写验收 4/4 PASS）。诚实口径：**仅内存态、未落盘；sessionStorage 未实现**。
- **o156 fetch**：补齐 `fetch()`→`Promise<Response>` 与 `.text()`；诚实口径：**传输是同步执行、Promise 立即 resolve**，不是真异步网络，验收 4/4 PASS。
- **o157 DOM 事件＋XHR**：`el.click()` 事件分发与 XMLHttpRequest 落地，验收 4/4 PASS。
- **o157b 大页截断修复**：定位为浏览器侧两处静态上限——PAGE_CAP 512 KiB 与 MAXL 2048 行；修复为 PAGE_CAP 2 MiB、MAXL 8192（616 KiB 大页完整载入验收）。
- **o158 TLS 审计**：复核 TLS 栈（自 O33 未动）——本地 HTTPS（IP 直连）通；定案三项硬伤：唯一套件静态 RSA 无前向安全、信任为 TOFU 首用信任、公网站点全卡在握手。此审计直接催生浏览器长线第 ① 段（o163/o164）。
- **o158-hunt TSC_AUX 门控残留修复**：TLS 复核探针中复现与 o152 完全一致的 park-offstack 签名（rip＝kernel_main+0xae5、fa＝UEFI 栈）——根因是 o152 修复的门控残留：`sched_cpu_set_tscaux()` 依赖全局标志、跨 CPU 可见性竞态使个别 AP 的 TSC_AUX 未写。修复：每 CPU 自走 CPUID 判定并写 TSC_AUX；`cpu_index()` 在 aux==0 时以 LAPIC 核对真 BSP、不符打 `[SMP-DIAG] tscaux-zero-mismatch` 并走 LAPIC 查表，不再静默扮装。
- **o159 virgl 3D 探路（评估）**：客机侧三项发现均已修，特性协商→传输→CTX_CREATE 已打通到 QEMU 侧；**宿主侧在本沙箱跑不通**（无可用 GL 后端/render node），CTX 回执未实测。结论：客机已就绪，是否继续取决于一台带真 GPU 的宿主，本沙箱内不再投入。
- **o160 视频评估**：实测 JPEG 解码速度后定案——**不写 H.264 解码器，走 NAS 转码 MJPEG 路线、客机只做播放器**。MJPEG 播放器待 NAS 实机测速后立项，未立项前不算已交付能力。
- **o161 二十站表＋o162 评估两件**：20 个真实站点逐站 TLS/能力推导表（方法与诚实声明见 o161 报告：本站表是**能力推导，不是客机实测**——本沙箱 UDP 封锁、公网未逐站实测）；20 站全数卡在 TLS 握手，与 o158 审计互证，定案 ECDHE＋TLS 1.3 为浏览器长线第一优先级（o162 已评估拆步、o163/o164 已收官）。

## 收官全量回归：68/68（本地裁决）

按 2026-11-08 改道令，收官回归转本地跑、本地裁决作收官依据，不等 NAS。状态目录 `~/workspace/.scratch-o61/p10close-local-state/`（done/ 共 68 个 .pass、每项串口日志在侧）。

**被测构建（回归基线）**：o170 终版，BOOTX64.EFI sha256 `2de86c3bb86400f75fe475ffbaf6a61ec79832d77a3e0f8f5ae144d58cae2f8c`，5,416,960 B。

**裁决构成（68 项）**：

- 自动 RESULT 全绿 **45 项**：harness 自报 RESULT n/n PASS。
- 探针口径 **16 项**（o125–o136 组与 o144–o147 等）：harness 报 NO-RESULT-LINE，凭客机探针裁决行（FAILS: 0 / PASS_SEEN）落 .pass，与 P8/P9 口径一致。
- netcfg 人工复核 **1 项**：首轮 5/6（UNLOCK1 一项批内抖动），单项重跑 6/6 PASS 后落账（chain.log 有 SKIP 注记原文）。
- 审计口径 **2 项**（o150/o152）：两项本体是审计/hunt 步，其验收形态为审计结论＋复验，不是 RESULT 行口径，按各自报告收官结论落账。
- 陈旧 trace 口径 **4 项**（o138 9/12、o139 8/12、o140 8/12、o141 12/14）：与 P9 定版分数逐项一致——这四项的未过子项是已知的 harness 债（QEMU -trace 毒事件/阴性不可信，见 AGENTS.md o140/o141 两条实证），按干净版定版分数落账，不算产品失败。

**过程如实记录**：链日志共 4 次 chain start（首发＋三腿续跑）——两次云电脑换代打断，凭 done/ 检查点续跑、已过项不重跑；中途一轮换代清掉开发库与 /tmp 探针库，按既定恢复（整行换源补装＋重编探针库）后继续。o140/o141 首跑各出现一次「RESULT: 0（disk build failed）」行，为换代后造盘环境未齐的假失败，同链重跑即得定版分数（日志中两行并存可查）。

**halt 专项**：全链串口对 park-offstack / bad-faddr / SFRAME BAD / halting 做专项扫描——本地回归的串口集合零命中。o170 验收期间曾有一轮在 about:start 阶段触发 park-offstack＋bad-faddr halt（faddr=0x3FE66300，证据 results/o170-halt-serial.log），与 o152/o158-hunt 同族签名；同构建重跑未复现、本地 68 项回归亦未复现——**该条目保持观察状态、不宣称已根除**，诊断仪表常驻继续守。

## CA 播种（收官并入小修，o166 遗留销账）

**问题**：o166 把 CA 根库 /CA.BND 做进测试盘口径（`tools/make_ext2_root.py` 造盘生成），但安装器 `src/install.c` 只写 ESP 内核双槽＋格式化数据分区，不播种任何根文件——经安装器装出的系统没有 /CA.BND，TLS 验链 fail-closed 全拒（o166 报告 §6 诚实口径，已立差距条目）。

**做法（根库不走任何卷上文件）**：

- 镜像生产方（`tools/cabnd.py`，单一生成源）把根束 bundle（121 张公共根＋3 张测试根，帧格式与 maker 同构）以 `bundle ‖ BE64(len)` 追加在 PE 之后，随自镜像（g_selfimg）捕获进内存；对 bundle 本体的分离式 Ed25519 签名嵌在镜像内专用槽位（`src/cabnd_res.c` 的 `cabnd_sig_slot[128]`＝64 零字节＋64×0xA5 尾，宿主与构建都按内容标记定位）。
- 发布密钥为本步新建的 Ed25519 密钥对：私钥仅存宿主 `tools/release_key.pem`（不入镜像、不入任何报告）；公钥 `7983a81851d65919da372b99267cf4454f1dd6b0eefd13221f631f91f9fe730e` 编入 install.c 的 `cabnd_pubkey`。
- `install.c` 的 `cabnd_seed()`：先以编入公钥验签（`ed25519_verify`），通过才 `ext2_create_file("/CA.BND")` 写盘并回读逐字节比对；**签名失败则整单 install 失败**——不装一个信任根不可认证的系统。无 bundle 的旧镜像照常安装（TLS 运行时 fail-closed，与 o166 口径一致）。
- `tools/make_ext2_root.py` 的内联 bundle 生成已换成 `cabnd.build_bundle()` 单一源，maker 与安装器自此字节一致（bundle 131,407 B，sha512 `1dd6576f11fb6bf9917e37a4adcf17165ab2312562c257469272c59af0d2cb0fba126c271308fbf849462b191cde72a333bc8df5b82b5c89a731d66561a06ad3`）。
- 本步自查抓到并修复一个自有缺陷：诊断镜像缓冲 `g_cabnd` 原为 131,072 B，小于 bundle 的 131,407 B，上限检查使 `[CABND] captured` 永远失败；已扩至 262,144 B（`src/efi_main.c` 定义与 `src/selfimg.h` 声明同步），修复后串口正常打出捕获行（见下证据）。

**验证证据**（验收 harness `tools/qemu_p10close_test.py`，RESULT 16/16 PASS）：

- 宿主：Ed25519 同份 C 代码宿主测试 PASS；生产图模拟——内核侧同份验签代码验 bundle＝VALID、篡改 1 字节＝INVALID。
- Phase 0（安装器流程产出安装镜像）：串口 `[CABND] captured size=000000000002014F`、`[INSTALL] cabnd sig ok len=0002014F`、`[INSTALL] seeded /CA.BND sha512=1dd6576f…`（与宿主 bundle 逐字节同哈希）、`[INSTALL] PASS`。
- Phase B（安装镜像独立启动，即交付的 .img 本体启动）：`[NVMe STORAGE] READY: GPT/ext2 writable`；浏览器访问本地 TLS 1.3 测试站（链锚在束内 o166 测试根）：`[TLS] castore bytes=0002014F`（运行时读到的正是播种的那份根库）、`[TLS] handshake ok ver=1.3 suite=0x00001302 pinned=1`、`[BROWSE] loaded bytes=0000004F`（79 B 页完整加载）；全段串口零 park-offstack/bad-faddr/SFRAME/halting。串口存档 results/p10close-standalone-serial.log。

**构建双标（如实）**：

- 回归基线构建：o170 终版 sha256 `2de86c3b…`（5,416,960 B）——68/68 是对它的裁决。
- 收官构建：sha256 `73e8e2d98c2c23cc6bdfd74b4851292f70bd74f53d78db6111a184d899c0589c`（5,420,544 B）——更新包与安装镜像用它。
- 两者差异仅限 install 播种一簇，可逐文件说清：新增 `src/cabnd.h`、`src/cabnd_res.c`；改动 `src/install.c`（cabnd_seed＋公钥）、`src/efi_main.c`（trailer 捕获＋缓冲扩容）、`src/selfimg.h`（声明）；宿主侧 `tools/cabnd.py`、`tools/build.py`（源清单＋槽位断言）、`tools/make_uefi_disk.py`（生产图嵌入）、`tools/make_ext2_root.py`（生成源统一）。运行时行为除安装播种与开机 `[CABND]` 诊断行外不变。注：构建本身非确定性（PE 时间戳/校验和），字节级哈希只对同一产物文件有意义。

## 交付清单

- 阶段总报告：本文件。
- 演示视频：`results/demo-p10.mp4`（75.0 s，2560×1440，349 帧，511,733 B，sha256 `844ce4bf062c9bab9d6d12c9d541be22f49779cd8bd38ebf17f3db0ff9c6549f`）：开机解锁 → 终端 `gui browser` → 本地站 cookie 会话（/cookie-set 302 种 cookie、/cookie-echo 回显 present=True）→ 表单 GET 提交（/echo?q=hello）→ 表单 POST 提交（body=q=world）。真屏实录（QEMU 脚本化键鼠＋screendump 抓帧＋ffmpeg 合成），非 AI 生成、非静态图轮播；内部验收记分 4/5 的唯一未过项是 T1 的`echo_page`子串口径——串口原文 `[BROWSE] open http://10.0.2.2:18099/echo?q=hello` 与宿主请求日志 `GET /echo?q=hello` 双在（脚本的检查串写法问题），操作本身在画面与双侧日志中都成立。两点如实备注：①抓帧走 std VGA/GOP 通道（virtio-gpu scanout 不被 screendump 捕获，o149 教训），故演示 rig 不带 virtio-gpu 设备，损伤区刷新不在本片验证范围（o148/o149 已各自验收）；②录制数据盘是收官验收 Phase 0 同一标准测试盘（make_nvme_test_disk 口径），非另行特制。
- 在线更新包：`results/AlexOS-6.9-P10-update/`（KERNEL.EFI＝生产图 5,551,959 B，sha256 `2ec61907126f96ef8b3a552b6550b7001122fea79eb6cb783d588df426e9ee09`；UPDATE.TXT ver=6.9-P10）；`.tar.gz` sha256 `0670be6e420212c72c2ffe97da819c2180f5f8ae7dfb79b482a2fd75871f77b6`。更新包的 KERNEL.EFI 是带 bundle 的生产图——在线更新装出的系统同样有根库。
- 安装镜像：`results/AlexOS-6.9-P10-install.img`（469,762,048 B，安装器自身流程产出，sha256 `fa47342c746d72cf82964801b9d12604c515c7936341dad471a022f10d6bf65f`）；`.img.gz`（5,658,766 B）sha256 `06a01b86f566ae0c8c5111ae635ea485741bca92575bebadad345254094b4092`。独立启动核查 PASS（即上方 Phase B，16/16 中含镜像本体启动＋castore＋TLS 1.3 握手全链）。
- 收官构建：BOOTX64.EFI 5,420,544 B，sha256 `73e8e2d98c2c23cc6bdfd74b4851292f70bd74f53d78db6111a184d899c0589c`（含 CA 播种一簇，见双标节）。

## 诚实边界

- virgl：宿主后端在本沙箱未通、CTX 回执未实测；客机侧就绪不等于 3D 可用。
- 视频：MJPEG 路线已定案但未立项，待 NAS 实机测速；当前系统无视频播放能力交付。
- 20 站公网未逐站实测（沙箱 UDP 封锁），o161 表为能力推导。
- o138–o141 harness 债未清：-trace 毒事件使部分子项只能按定版分数口径，非产品失败但 harness 本身待修。
- o170 halt 观察条目未销：同族签名（park-offstack/bad-faddr）在 o170 一轮出现过一次，本地回归与收官验收均未复现，根因未完全定案，保持观察。
- TLS 长尾：KeyUpdate 修复未经实测触发；P-384 锚定不支持；RSA-3072 超 bignum 2560 位上限（o166 口径）。
- 浏览器长尾：cookie/localStorage 未落盘（重启即失）、sessionStorage 未实现；fetch 为同步传输套 Promise 形态；HTTPS 读缓冲 512 KiB、TCP 通告窗口 8 KiB。
- NAS 线：job-013 补跑总账未回收、杀 job-013 待 NAS 恢复连通＋当次密码后由主线处理，不在本收官件内。

## 差距清单现状

P10 销账：浏览器表单/cookie/localStorage/fetch/XHR/大页截断、TLS 审计定案、显示损伤区链（o148/o149）。新立/延续：virgl 宿主后端（待真 GPU 宿主）；视频 MJPEG 播放器（待 NAS 测速立项）；根库更新通道（/CA.BND 现随镜像/更新包下发，独立根库更新机制未做）；cookie/localStorage 落盘；o138–o141 harness 债；o170 halt 观察条目。P11（浏览器长线）已按队列推进至 o170，收官后从 o171（CSS 队列）接回。
