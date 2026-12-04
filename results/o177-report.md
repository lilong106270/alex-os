# o177 报告：CJK 矢量子集

## 1. 结论

- CJK 矢量子集落地：Noto Sans CJK SC 子集（6,908 字形／1,950,544 B）走 install 播种 `/FONT`，缺失回退位图；复用 o176 的 TTF 解析＋光栅化＋字形缓存（双 face）。
- 终版构建 **`df010ab0aab40db3cab3f92ecd1110d3115b4734b11f1984c1fef493dba26c12`**（5,595,648 B；含 install 播种＋双签名槽；A5 marker 0x553890、5A marker 0x553910，与钉死偏移一致）。旧验收构建 62f19b75…（5,592,576 B）仅用于播种前的验收轮次，报告以终版构建的重跑为准。
- 验收（终版构建）：vec run4 **78/78 PASS**；门控回退（FONT_VECTOR=0，门控构建 9a96be8a…）**74/74 PASS**；缺失文件回退 nofont run7 **78/78 PASS**；install 流程验收 run2 **17/17 PASS**；硬门禁十一套全绿（见 §6）；20 站静态抽测立档（见 §7，串口校正后 **A6/B11/C0/未判3**，零 halt）。
- 播种前轮次（供参考，不作收官依据）：vec run2 78/78 PASS（构建 62f19b75…）；门控 74/74 PASS（构建 66e47564…）；nofont run5 69/75——6 FAIL 全非产品问题（5 项 harness 期望 bug：VEC 混淆，见 §5；1 项点击取数瞬时抖动，server 有请求、客机读 0 字节，vec/gate 同检查均过）。
- 同族 halt 第 7 例（run1 夭折，[SWHIST] 洪水 57MB，`results/o177-halt-serial.log`）＋第 8 例（run3，终版构建，637 行干净 halt，`results/o177-run3-halt-serial.log`）：park-offstack，S1 均排除；第 8 例 RIP 解析为 kernel_main+0xae5（与 o152 run25、o158-hunt 签名分毫不差）。门禁链中又添第 9 例（见 §6/§9：SFRAME home-corrupt，RIP=ap_idle_fn+0x33，第二检测器首燃；单跑复核 55/55 未复现）。
- **播种实施中发现 CABND_SIG_OFF 陈旧**：P10 值 0x00528e90 自 P11 起已失效（o177 vec 构建的 A5 marker 在 0x552c90）；build.py 只断言 marker 存在、且 P11 各步未跑 install，故无人发现。已用 link map＋marker 字节搜索双法钉死（CABND_SIG_OFF=0x00553890、FONT_SIG_OFF=0x00553910，逐字一致）；若按旧值出包，cabnd_seed 验签必败、整单 install 中止。install 验收 17/17 已实测销账。另订正：1950544 B = 0x1DC350（旧摘要误写 0x1DC710）。

## 2. 子集生成（关键发现三处）

- Noto Sans CJK 是 CFF 体（OTTO，无 glyf）：宿主侧 Cu2QuPen 转换（max_err=1.0 字体单位），内核解析器不动。转换坑三处：Cu2QuPen 参数名是位置参数 max_err（非 maxErr 关键字）；TTFont.recalcBBoxes 是布尔标志非方法；保存的 TTF 须显式建 loca 表，否则 glyf 反编译报 KeyError 'loca'。
- GSUB 闭包：`--layout-features=''` 前 12,710 字形／3,748,388 B → 后 6,908 字形／1,950,544 B；生产镜像合计约 7.67MB＜8MiB。
- cmap format 4 段数：全量 3,567 段，o176 上限 256 全灭 → 扩至 8192。
- 宿主扫表：试点 300/300、全量 6,897/6,897 ALL PASS（advance 对拍 fontTools、零空字形）；几何 @16px maxw=16 maxh=18 max_bottom=23（行盒下 7px）；@24px 探针 bottom=30（溢出 6 行）。样本：国 U+56FD adv16=16、ink=139、gray16=115；中 U+4E2D ink=86；— U+2014 adv=14；· U+00B7 adv=16；！U+FF01 adv=16。
- 生成器 `tools/gen_noto_cjk_subset.py`；子集 `tools/NotoSansCJKsc-subset.ttf`（1,950,544 B＝0x1DC350，6,908 字形）。字符集＝`tools/build_cjk_font.py` 的 charset()（GB2312 可编码汉字 U+4E00–U+9FFF＋CJK 标点 U+3000–303F＋全角形 U+FF01–FF5E＋19 个常用符号），6,897 码点（位图表 kept 6,896，差 1 个是 U+3000 表意空格——位图生成器空字形丢弃、charset 保留）。

## 3. 代码改动

- src/ttf.c：双 face（ttf_face_t；Latin 内嵌＋CJK 文件懒加载；缓存键 (face,cp,px)；cmap4 段上限 8192；复合子变换继承 upem）。CJK 懒加载：首个 CJK 矢量请求时 `fs_read_file(TTF_CJK_PATH, buf, TTF_CJK_CAP=4MiB)`，缺失/解析失败/无堆时各记一行串口并永久 FAILED（不再重试，回退稳定）；加载成功记 `"[FONT] cjk loaded bytes=… glyphs=…"`。magic cookie 仍在 .data 显式初始化（防 .bss 不清零）。
- src/ttf.h：TTF_CJK_PATH `"/FONT/NotoSansCJKsc-subset.ttf"`、TTF_CJK_CAP 4MiB、ttf_cjk_* API。
- src/fontm.c：分派 Latin→CJK→位图（cp<0x800 先 Latin 再 CJK，cp>=0x800 先 CJK）；销账 o175 评估 §4 第 5 项（Latin-1 符号两路径统一）。
- tools/make_ext2_root.py：测试盘拷 /FONT（缺失只警告，harness 预检另行硬失败）。
- install 播种（本步新增）：生产者布局 `[PE][CA bundle][font][24B 目录 "ALEXSEED"+BE64(ca_len)+BE64(font_len)]`（tools/cabnd.py embed2；字体缺失时警告＋旧 CA-only trailer 回退，已宿主侧验证）；第二签名槽 font_sig_slot（64 零＋64 0x5A，src/cabnd_res.c），与 CA 共用发布密钥 Ed25519；src/install.c 加 seed_parse（新旧双格式解析，防 u64 溢出）＋font_seed（非致命：签失败/超限/mkdir/写/校验失败均大声跳过、继续安装，运行时回退位图；只有目录本身损坏才 abort，由先跑的 cabnd_seed 捕获）；src/efi_main.c try_capture_cabnd 新格式解析；tools/build.py 断言 0x5A marker。生产者验证：镜像 7,677,622 B ≤ 8 MiB（余 710,986）；CA/字体双签名对发布公钥均 VERIFY；字体字节与源文件逐字同。当前 CA bundle 为 131,406 B（P10 时 131,407 B——宿主证书集微变，121 公共根＋3 测试根数量未变）。
- 偏移钉死（见 §1）：CABND_SIG_OFF=0x00553890、FONT_SIG_OFF=0x00553910（map RVA 0x555090/0x555110，.data 段；marker 字节搜索逐字一致；"slot RVA = pubkey RVA + 32" 在现布局不成立，已订正 cabnd.h 注释）。
- harness：tools/qemu_o177_test.py（三模式 vec/gate/nofont）＋o177-site :18095；o173-sites 补清端口＋预检（o176 §9 第 5 项销账）；halt early-abort；预检改为服务启动重试 3 次＋造盘失败时关服务；server stderr 落盘；nofont SPLIT 口径修复（LATIN_VEC = MODE != "gate"；CJK 阶梯行改为纯 CJK；"0x1DC710" 标签改为 "0x1DC350"）。
- o177-site server.py 的 SO_REUSEADDR 修复（见 §5 末）：allow_reuse_address 须为 TCPServer 子类的类属性，构造后在实例上设置已晚于 bind——这是 nofont 预检连败的真因。
- o169 测试重标（见 §6）：`tools/qemu_o169_test.py:333` 的 #ib2 期望 cw=40→53、w=40→53（矢量 advance 手算值，附 o176 注释）。

## 4. 验收（终版构建 df010ab0…；播种前 run2 数字仅供参考）

- vec run4：**RESULT: 78/78 PASS**（run4.log；串口 1,258 行、零 halt 签名；[STK] tid1 峰值 0x9710，与 o175/o176/run2 逐字同）。[FONT] cjk loaded bytes=001DC350 glyphs=00001AFC（1,950,544 B／6,908 字形）；CJK 阶梯墨跨 9px=6行/12px=12/16px=16/24px=22/32px=31，几何与拉丁阶梯逐字同；CJK 中灰 32px=397、16px=177（CJK-only 行后重标；run2 含 Latin 后缀时为 598/258）；字符页 r1=946/r2=506/r3=354/r4=81（子集外→'?'，不崩）/r5=85/r6=679；spill 6/6 行；wrap h=72（16 字/行×3 行，与列算术一致）、右沿溢出 -18px；缓存 hits 23,473→34,248、miss=416、bytes=30,717 ≤1MiB；cs beacon `24px_serif_11px_24px_19px`；mix #m 墨 560/中灰 288；点击 #lk w=93、#ck w=64，CJK 链接原生点击导航至 /cjk.html（bytes 0x1D9；run2 0x201，差 40 B＝去掉的阶梯后缀字节，吻合）。
- vec run3（终版构建，halt 中止）：**62/76 PASS**——62 项全绿（含全部字体检查），14 FAIL 全为 halt 后的级联（cjkwrap/cache/cs/mix/click 导航被 halt early-abort 拦截＋全局 zero-fault 检查如实 FAIL）。见 §9。
- 播种前 run2（构建 62f19b75…，5,592,576 B）：78/78 PASS；串口 1,336 行、零 halt；[STK] tid1 峰值 0x9710；CJK 阶梯墨跨与 run4 逐字同；字符页与 run4 逐字同；spill 6/6 行；wrap h=72、溢出 -18px；缓存 hits 37,288、miss=416、bytes=30,717；点击 #lk w=93、#ck w=64，导航 bytes 0x201。run2 的 CJK 阶梯行含 Latin 后缀（" 32px"），run3 起改为纯 CJK 行——中灰数值以 run4 为准。

## 5. 门控与缺失回退（终版构建）

- 门控重跑（终版树，FONT_VECTOR=0，门控构建 9a96be8a…）：**RESULT: 74/74 PASS**（gate-run.log；串口 1,152 行、零 [FONT] 行、零 halt 签名；[STK] 峰值 0x9710）。关键对照值：拉丁阶梯墨跨与 o176 门控轮逐字同；CJK 阶梯墨跨 (9,0,8)/(12,0,11)/(15,1,15)/(24,0,23)/(32,0,31)，中灰全 0；字符页 r1=1639/r2=501/r3=265/r4=81（与矢量同）/r5=85/r6=983；spill=0 行；wrap h=72、溢出 -18px（与矢量同）；mix #m 墨 997、中灰 0；点击 #lk w=88（位图值）、#ck w=64，CJK 链接点击导航 bytes 0x1D9。74 vs 矢量 78 的差额正是矢量专属 4 项检查（cjk loaded 行、[FONT] vec 行、cache 3 项→gate 的"无 vec 行"1 项），口径一致。门控驱动脚本 `~/workspace/.scratch-o61/o177/gate-run.sh`（教训：make_uefi_disk.py 默认 slotboot 为 <efi-dir>/SLOTBOOT.EFI，门控 EFI 在 o177/ 目录时首跑因此 FileNotFoundError——脚本已补 cp）。
- nofont run7（终版构建 df010ab0）：**RESULT: 78/78 PASS**（nofont-run7.log；串口 1,244 行、零 halt 签名；[STK] 峰值 0x9710）。SPLIT 实证完整：[FONT] cjk unavailable (no file, bitmap fallback) 打印一次；CJK 阶梯中灰 0/0（位图）vs Latin 32px 中灰 501（矢量 Latin）；字符页 r1=1639/r2=501/r3=265/r4=81/r5=85/r6=983（位图值，与门控轮逐字同）；cache 统计在位 hits=25,059；#lk w=93（矢量 Latin）、#ck w=64；点击导航 bytes 0x1D9（run5 的 bytes=0 抖动未复现）。字体文件已确认恢复在位。
- nofont run5（播种前，构建 62f19b75…）：69/75——6 FAIL 全非产品问题：5 项 harness 期望 bug（VEC 混淆：Latin 32px 中灰 501、CJK 32/16px 中灰 201/81 均含矢量 Latin 后缀或 Latin 本身矢量、cache 页 [FONT] vec 行实有、#lk w=93 矢量值），已修（LATIN_VEC＋纯 CJK 行）；1 项点击导航 bytes=0 瞬时抖动（server.log 有 /cjk.html 请求且回 200+body，客机 [NET] http 000 bytes=0；vec run2 与门控同检查均过）。[STK] tid1 峰值 0x9768（vec/gate 0x9710，+0x58，正常波动）。
- nofont 预检连败真因（run6，2026-11-09 03:45）：**EADDRINUSE，非换代抖动**。server-stderr.log 三份 traceback 均为 `OSError: [Errno 98] Address already in use`（bind 127.0.0.1:18095）。根因：server.py 把 allow_reuse_address 设在 TCPServer 构造之后（bind 已跑完、无 SO_REUSEADDR）；服务器每响应后关闭 HTTP/1.0 连接，accepted socket 在服务端进 TIME_WAIT（本地口 18095，约 60 秒），紧接上一轮（门控刚结束）启动的新 server 无法 bind。**此前 nofont 尝试 1-3 的"启动即死"同源**（门控轮刚结束、60 秒窗口内），checkpoint 前文"换代窗口抖动"的定性订正。修复：server.py 改为 TCPServer 子类、allow_reuse_address 作类属性；已实证：起 server→打 5 请求→杀→0.5 秒后重起，存活且探针通（REBIND-OK）。run6 另证：fuser -k 清不掉 TIME_WAIT（它是内核态、无属主进程）。nofont run7 随后 78/78 全绿。
- nofont run1-4 环境史（补充）：run4 造盘遇 libEGL.so.1 瞬时缺失（VM 换代，uptime 4 分钟）＋server 泄漏（死在 QEMU try/finally 之前）；已加固 harness（启动重试 3 次、造盘失败关服务）并全量恢复工具链/探针库（recover.sh RECOVERY-DONE；dev 库因 libzstd-dev 钉冲突按 o174-o176 前例跳过 gtk/Qt，xkbcommon 1.6.0 在位；探针 58/58＋wlkeymap 64755 PROBES-OK）。

## 6. 硬门禁（十一套，全绿）

```
o153  3/3 PASS      o163  9/9 PASS      o157  4/4 PASS      o164 12/12 PASS
o173 55/55 PASS     o169 44/44 PASS     o175 31/31 PASS    o170 74/74 PASS
o171 43/43 PASS     o176 48/48 PASS     o172 68/68 PASS
```

链经过三段才跑完（均如实记录）：

1. 首链（04:05–04:40）：o153/o163/o157/o164 全绿；o173 **35/50**——同族 halt 第九例（见 §9），grid3＋pixel 15 项级联 FAIL；链在 o169 进行中被 SIGTERM 杀死（34.3 分钟处，整棵进程树；约 04:40 VM 换代所致，非测试失败）。
2. 子代理续跑（04:44–04:46）：链内 recover.sh 恢复工具链（RECOVERY-DONE），但 maker 拷库与 /tmp 探针库换代全丢，o169/o175/o170/o171/o172 在 2–6 秒内 rc=1 NO-RESULT-LINE（全死在 make_ext2_root.py 拷库）；o173 的 "35/50" 是 3 秒内重读的陈旧日志；o176 "0/0 PASS (site preflight failed)" 被链误写 .pass（**假 .pass**；疑 o173 测试死在 maker 段时泄漏 :18094 server，o176 server 随后 bind 不上）。链 04:46:55 结束。
3. 恢复后重跑（04:54–05:41，链未被杀）：清 4 个泄漏 server.py、删假 o176 .pass、补 maker 库（xkbcommon-dev＋wayland-protocols＋e2fsprogs＋libdouble-conversion3＋libegl1/libopengl0/libglx0/libglvnd0/libb2-1/libmd4c0/libqt6core6t64，另补 Qt6 运行库；libqt6waylandclient6t64 不存在，正确名 libqt6waylandclient6 无 t64）、重建探针库（/tmp/p*bin 59 个，缺 pixprobebin，与前例一致；wlkeymap 64755 PROBES-OK；maker 冒烟 RC=0）。结果：o173 **55/55 PASS**（halt 第九例未复现）；o175 31/31、o170 74/74、o171 43/43、o176 48/48（真跑）、o172 68/68；o169 43/44，唯一短缺见下。

- o169 唯一短缺及重标：FAIL `#ib2 geometry {'cw': 40, 'w': 40, 'd': 2} {'cw': (53, 40), 'w': (53, 40)}`——inline-block shrink-to-fit "HELLO"，期望 40 是位图时代值（5×8）。手算矢量 advance：DejaVu upem=2048，H=1540→12、E=1294→10、L=1141→9、L→9、O=1612→13（内核逐字 round(adv·px/upem)），合计 **53**，与实测逐字同。单跑复核（未改期望）再得 43/44、同一 #ib2=53，53 确定性得证，zero-fault PASS。结论：**期望陈旧（o169 未进 o176 的九套门禁，矢量字体后首次重跑），非产品回归。**按 o175 前例改 `tools/qemu_o169_test.py:333` 期望为 cw=53、w=53（附 o176 注释），重跑得 **RESULT: 44/44 PASS**，零 FAIL、零 halt。硬门禁十一套至此全绿。
- 教训记档两则：①run-chain.sh 的 toolchain 自检只覆盖编译工具链，不覆盖 maker 拷库与 /tmp 探针库——换代后链内 recover.sh 不足以让测试真跑；重跑前须另核 maker 清单＋探针库。②链的 DONE 判据把 0/0 当 PASS 写 .pass，是链 bug（0/0 不应落 .pass），重跑前须手工删假 .pass。

## 7. 20 站静态抽测（立档）

工具 `tools/qemu_o173_sites_test.py`（本地镜像口径，o173-sites :18093；终版构建；37 分钟跑完）。原始 SITE 行：

```
t01 baidu.com        bytes=730302 layout=(90630, 208)  grade=A
t02 taobao.com       bytes=730302 layout=(1510, 2)     grade=B
t03 jd.com           bytes=548    layout=(13340, 4)    grade=B
t04 bilibili.com     bytes=28587  layout=(0, 1)        grade=B
t05 zhihu.com        bytes=46039  layout=(71580, 98)   grade=A
t06 weibo.com        bytes=9486   layout=(0, 4)        grade=B
t07 qq.com           bytes=126610 layout=(165090, 459) grade=A
t08 alipay.com       bytes=6770   layout=(1500, 2)     grade=B
t09 12306.cn         bytes=1480   layout=(0, 2)        grade=B
t10 douyin.com       bytes=2397   layout=(0, 3)        grade=B
t11 google.com       bytes=222096 layout=(3660, 107) fdeg=8 grid=1 parts=1 grade=B
t12 mail.google.com  bytes=1150000 layout=(6140, 101)  grade=A
t13 github.com       bytes=107    layout=(0, 4)        grade=B
t14 youtube.com      bytes=966039 layout=(0, 2)        grade=B
t15 wikipedia.org    bytes=122421 layout=(37920, 923)  grade=A
t16 stackoverflow.com bytes=5624  layout=(0, 5)        grade=B
t17 goofish.com      bytes=11255  layout=(10520, 5)    grade=B
t18 aliyun.com       bytes=156172 layout=(65880, 305)  grade=A
t19 sanmina.com      bytes=0      layout=None          grade=C
t20 oracle.com       bytes=541175 layout=(340000, 799) fdeg=0 gdeg=6 grid=5 parts=2 grade=B
SITES-DONE halt-sentinels: []
```

原始计数 A6/B13/C1，零 halt 签名。串口校正（方法同 o173：按串口 `[BROWSE] open/loaded` 与 `[LAYOUT]` 行逐站归属）：

- **t02 未判**：导航打字把 URL 打成 t01（PS/2 送键丢键旧病），串口只有两次 t01 open、无 t02 open；其 SITE 行是第二次 t01 的局部度量（1,510ms、2 盒——725KB 大页在 4 秒窗口内未及铺完），不是淘宝页。
- **t19 未判（非 C）**：sanmina 页实际加载成功——串口 `[NET] http 200 bytes=541175`、`[BROWSE] status 000000C8 bytes=000841F7`、`[LAYOUT] ms=00053020 boxes=0000031F`（340,000ms、799 盒）；SITE 行的 bytes=0 是 harness 的 nav() 150 秒预算被 340 秒布局撑爆、两次尝试均超时后报 0。页本身已渲染，不是产品失败。
- **t20 未判**：SITE 行的 bytes=541175、layout=(340000, 799) 与 t19 页逐字同，实为 t19 页误归属；串口无 t20 open 行，oracle 页本轮未加载。
- **t14 注**：youtube 镜页加载 966,039 B 但只铺出 2 盒（o173 轮为 207 盒）；页体由脚本搭建，4 秒度量窗口内脚本未及建完所致的可能性大（字体改动不改变盒数，盒数只与 DOM/脚本有关）。等级仍为 B，不作产品故障定性。
- **校正后计数：A6 / B11 / C0 / 未判3**（t02、t19、t20）。A 站：t01、t05、t07、t12、t15、t18（盒数 98–923，无降级）；B 站：t03、t04、t06、t08、t09、t10、t11（fdeg=8）、t13、t14、t16、t17。对比 o173 校正后（A8/B11/C0/未判1）：A 少 2——t02 由 A 变未判（导航未发生）、t14 由 A 变 B（盒数 207→2，见上注）；其余等级分布与 o173 轮一致。布局耗时见证 TCG 慢速：t01 90,630ms、t19 340,000ms（725KB/541KB 大页全量布局均完成）。
- 串口全文 3,711 行，`park-offstack|bad-faddr|SFRAME|halting|[FAULT]` 零命中（`[FAULT] vec=0000000E` 风暴为既有加载器现象，不计入）。

## 8. 安装验收（tools/qemu_o177_install_test.py；终版构建）

- install run1：**16/17 PASS**——Phase 0 全 11 项过（boot READY、自镜像捕获、新 trailer 下 cabnd 131,406 B、install PASS、CA 签名 ok＋播种 sha512==宿主、**字体签名 ok＋播种 sha512==宿主**、零 fault）；Phase B 仅 "runtime cjk loaded" False。定性：**检查时机 bug，非产品故障**——CJK 面是懒加载，在页面加载后的后续渲染遍（beat tick）才触发；run4 串口证实 cjk loaded 行在 loaded 行之后数行才出现；run1 的检查在 loaded 行后立即读段、随后 b.stop() 杀机，根本没给渲染遍机会。另：run1 的期望串 "0x1DC710" 双错（值应为 0x1DC350，且 serial_hex32 不带 0x 前缀）。
- install run2：**RESULT: 17/17 PASS**（install-run2.log）。Phase B 改为加载后轮询 30 秒等 `"[FONT] cjk loaded bytes=001DC350 glyphs=00001AFC"`。install 流程验收（含新 trailer 解析、CA＋字体双签、播种回读、安装后运行时读播种文件）全绿。**CABND_SIG_OFF 陈旧问题至此经 install 流程实测销账。**

## 9. 遗留与差距

- 同族 halt 第 7 例（run1）＋第 8 例（run3，终版构建）：S1 均排除（park-x）；S2（帧家损坏/跨 CPU 别名）仍为 live 假设。第 8 例 RIP = kernel_main+0xae5，与 o152 run25、o158-hunt 签名分毫不差；fa=0x3FE66300 与 o173-run1 致命帧、o176 第六例逐字节同。o177 代码不在故障路径（故障时无 [FONT] 行、故障线程为 AP 空闲帧）。sw_dump 无速率限制——单次 park-offstack 可淹掉串口通道（run1 达 57MB，仪表债）。run1 新表现：故障后客机再无正常输出、串口只剩 [SWHIST] cpu=0 倾泻（约 600 行/秒），未干净 halt、无 "[SFRAME] halting"；run3 为干净 halt（637 行）。
- **同族 halt 第 9 例（门禁链 o173 初跑，2026-11-09 04:24–04:38）**：grid1（首载 bytes=0 瞬时抖动、重载过）＋grid2 检查全过；halt 在 grid2 加载后的输入序列中，grid3＋pixel 15 项全为级联 FAIL。串口已存档 `results/o177-o173gate-halt-serial.log`（544 行）。与前八例不同：**无 park-offstack、无 bad-faddr、无 park-x、无 SWHIST**；触发的是 **SFRAME home-corrupt** 检查：`[SFRAME] home-corrupt tid=00000000 faddr=0000000004296F10 rip=00000000338E5C23 live_rsp=0000000004296FC8 saved_rsp=0000000004296FC8 state=00000001` → `[SFRAME] halting`。RIP 解析（终版构建 map，anchor jsdom_begin_page 0x33A0D5E0）：**ap_idle_fn+0x33**；帧内保存 RIP = ap_idle_fn+0x0。faddr 0x4296F10 是 AP 空闲栈区（非前八例的 0x3FE66300 UEFI 栈）。o177 代码不在故障路径。裁决：同族第九例（调度器帧家损坏），第二检测器（SFRAME home-corrupt）首燃；park-x 的 S1/S2 口径不直接适用（无 park-x 行可读），S2 仍为 live 假设。单跑复核 o173 **55/55 PASS**，第九例未复现。
- CABND_SIG_OFF 陈旧问题已在本步修掉并钉死（见 §1/§3），但教训记档：build.py 只断言 marker 存在、不验偏移；凡改布局后须重推导偏移（map＋字节搜索双法一致）并跑 install 流程验证——P11 各步均未跑 install 才是它潜伏至今的原因。
- 更新包路径不播种 /FONT（与 /CA.BND 同款缺口）：预 o177 安装的系统升级后仍无矢量 CJK，回退位图；P11 收官包时再议。
- CJK 行高：Noto 自然行距 1.448em vs 浏览器行高 1em——默认行距下最 tall 字形溢出行盒下沿 7px@16px，由 o176 两遍背景渲染兜住（spill 页实证 6/6 行存活）。
- 列式换行近似（o176 §9 第 1 项）仍在：拉丁 w24 溢出 +105px；CJK 因 advance==px 精确（本轮实测 -18px），不扩大范围。
- o175 评估 §4 其余项、o173 像素检查簇索引滚动脆弱、SWHIST 环深 16 不足——均不在本步范围。
- o177 新增记账：harness 的 server.py 曾缺 SO_REUSEADDR（已修，见 §5）；install 测试的 Phase B 检查须等懒加载渲染遍（已修，见 §8）；run-chain.sh 的 DONE 判据把 0/0 当 PASS 写 .pass（见 §6）；20 站 harness 的 nav() 150 秒预算会被超大页的数百秒布局撑爆致误报 0 字节（t19，见 §7），且 PS/2 打字丢键会致整站未判（t02，见 §7）；客机 TCP 瞬时丢包第三次出现（grid1 首载 bytes=0、run5 点击、run4 cjkchars 首载；均重载即过，见 §6/§9）。
- o169 #ib2 重标已并入测试（见 §6）：期望 40→53 是矢量字体口径变化的正常跟进，非产品回归；o169 此后以 53 为基线。
