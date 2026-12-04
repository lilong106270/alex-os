# P10 收官回归 NAS 首轮判读（triage）

- 判读时间：2026-11-07（第二趟）
- 证据来源：NAS nas-out/p10close-state/chain.log（全文）、每项 <test>.log 全文（经收集 job
  job-011-triage-collect 打包、pkgrepo HTTP 通道取回本地判读）
- 首轮总账：RUN 68 / DONE 68，chain 判据下仅 qemu_o102_test.py 落 .pass（RESULT: 5/5 PASS）

## 结论先行

**A（预算假阴）＝0，C（产品真故障）＝0，D＝0。67 项全是 B（NAS 环境问题），且没有任何一项
真正跑到 QEMU：** 跑完 68 项的那条链每项只用 1–3 秒（chain 时间戳实测），全部死在测试
开始的造盘/预置物环节，串口日志清单为 0（QEMU 从未启动，与此互证）。部署回报里担心的
「NAS 慢速打穿墙钟预算」形态并未发生——失败与速度无关，是镜像缺件。

## 分类计数

| 类 | 数 | 说明 |
|---|---|---|
| PASS | 1 | qemu_o102_test.py（不走 make_ext2_root，环境原样跑通） |
| B1 | 66 | make_ext2_root.py 在 NAS 镜像里缺宿主库，第一步拷库即死（见下） |
| B2 | 1 | qemu_o99_test.py 缺预置物 o99-srv/v2/KERNEL.EFI（同步包未带 .scratch-o61） |
| A | 0 | 无任何项进入 QEMU 墙钟等待阶段 |
| C | 0 | 无任何串口/功能失败证据（根本没跑到功能层） |

## B1 根因（实证）

maker（make_ext2_root.py）把约 120 个宿主 .so 拷进测试盘，在清单第 28 位
`libcurl.so.4` 处报 FileNotFoundError（/lib/x86_64-linux-gnu/libcurl.so.4 不存在），
harness 随即 CalledProcessError 退出。逐字证据（qemu_dhcp_test.py.log，o90/o150 同）：

```
File "/work/project/fix/longos419/tools/make_ext2_root.py", line 108, in build_rootdir
  put(f"lib/x86_64-linux-gnu/{lib}", f"{host_lib}/{lib}")
FileNotFoundError: [Errno 2] No such file or directory: '/lib/x86_64-linux-gnu/libcurl.so.4'
```

定性：预制镜像 alexos-longrun-fixed:v1 的包单漏了 curl 闭包（libcurl4t64 及其依赖链），
而 run-chain-nas 的发车自检只核 4 个库（gtk/EGL/Qt6Core/Qt6WaylandClient），没覆盖
maker 的完整拷库清单，所以带病发车。libcurl 之后的清单项在该镜像里是否齐全未经验证，
补跑前由 setup job 全量盘点（约 120 个 .so＋tools 二进制＋copytree 目录）并补齐。
子形态：63 项自身日志带完整 maker 回溯；o140/o141/o142 是 harness 自报
「RESULT: 0/N PASS (disk build failed)」；o100/o101/o137 的日志未回显 maker 报错
（仅 CalledProcessError），根因推定同 B1，补跑后复核。

## B2 与潜伏 B3

- B2：o99 读 $LONGOS_O99_SRV（默认 ~/workspace/.scratch-o61/o99-srv）下的
  {v2,bad}/KERNEL.EFI，同步包不含 .scratch-o61，NAS 侧不存在。测试本体只读
  KERNEL.EFI 并按实际字节自写 UPDATE.TXT。修复：NAS 侧合成——v2＝项目树当前构建
  build/BOOTX64.EFI，bad＝同构建单字节翻转本（与原本地对的语义一致：v2 正常版、
  bad 损坏版；原本地对未随包上 NAS，此点如实记录）。
- B3（潜伏，未及触发）：o150/o151/o153/o154/o155/o156/o157 依赖
  ~/workspace/.scratch-o61/o150-site/server.py（本地测试站），NAS 侧同样不存在——
  maker 修好后会立刻咬人。一并修复：server.py 经 nas-assets 随树携带，补跑 job
  开头自 staging 到容器内 scratch 路径。

## chain.log 形态备注（判读口径）

chain.log 全文 5 个 chain start：前 3 个（11:18/11:48/12:39）死于 PREFLIGHT
（tool missing: qemu-system-x86_64，老容器工具链未成）；第 4 个（21:08:23 起，
老容器 UTC 时钟）与第 5 个（13:08:32 起，fix 容器 CST 时钟）几乎同秒起跑交错写同一
日志：第 5 条链当场 PREFLIGHT 阵亡，第 4 条链在约 104 秒内把 68 项全部「跑完」
（每项死于 maker，1–3 秒/项）。每项在全日志中恰有一条最终 DONE，逐项裁决无歧义；
但 RUN/DONE 的链归属因交错不可逐项切分，本判读以每项自身 <test>.log 为准绳。

## 逐项判读表

| 测试 | rc | 类 | 证据一句话 |
|---|---|---|---|
| qemu_dhcp_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_mousetab_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_netcfg_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o81_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o82_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o83_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o84_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o85_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o86_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o87_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o88_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o89_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o93_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o94_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o95_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o96_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o97_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o98_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o99_test.py | 1 | B2 | 读不到预置 KERNEL.EFI（~/workspace/.scratch-o61/o99-srv/v2/），同步包未带该目录 |
| qemu_o100_test.py | 1 | B1 | maker CalledProcessError，自身日志未回显 maker 报错（推定同 libcurl 根因，补跑复核） |
| qemu_o102_test.py | 0 | PASS | RESULT: 5/5 PASS，.pass 已落 |
| qemu_o106_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o107_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o110_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o111h_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o121_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o122_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o123_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o123b_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_pwcut_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o124_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o125_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o126_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o127_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o128p159_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o129_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o130_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o131_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o132_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o133_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o134_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o135_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o136narrow_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_p6b6a_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_p6b6b_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_p6b6c_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o144_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o145_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o146_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o147_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o148_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o149_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o150_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o151_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o153_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o154_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o155_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o156_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o157_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o142_test.py | 1 | B1 | harness 自报 disk build failed（maker 失败） |
| qemu_o137_test.py | 1 | B1 | maker CalledProcessError，自身日志未回显 maker 报错（推定同 libcurl 根因，补跑复核） |
| qemu_o138_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o140_test.py | 1 | B1 | harness 自报 disk build failed（maker 失败） |
| qemu_o139_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o141_test.py | 1 | B1 | harness 自报 disk build failed（maker 失败） |
| qemu_o101_test.py | 1 | B1 | maker CalledProcessError，自身日志未回显 maker 报错（推定同 libcurl 根因，补跑复核） |
| qemu_o91_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |
| qemu_o90_test.py | 1 | B1 | maker FileNotFoundError: /lib/x86_64-linux-gnu/libcurl.so.4 → CalledProcessError |

## 补跑安排（第二段）

- 对象：67 项 B 类全量（A/C 均为 0，无排除项）；状态目录沿用 p10close-state，
  o102 凭 .pass 自动跳过——补跑 job 清单直接不含 o102。
- 修法（NAS 副本口径，本地树未动）：
  1. job-012-setup 在 fix 容器内：全量盘点 maker 所需宿主文件 → apt 补齐缺件
     （curl 闭包等，源不可用时整行换 http 清华源，与 v1 建镜像同法）→ 复盘点归零；
     staging o99-srv（nas-assets）与 o150-site；给 NAS 副本 nas-entrypoint.sh 加
     libcurl 哨兵行（未来重建容器可自愈）。
  2. job-013-rerun：开头自带 staging＋库齐全自检（防容器重启丢件），通过后以
     原始预算（不放宽）跑 run-chain-nas——本轮无 A 类证据，不做无依据的预算放宽；
     若补跑出现「串口已完成、harness 判超时」的新形态，另行判读再放宽。
- 预计节奏：67 项首次真跑，按本地数小时 × NAS 1.5–3 倍，过夜窗口计。

## 第二段执行记录（2026-11-07 晚，同趟完成）

1. **job-012-setup**（fix 容器内，21:39:52–21:40:19）：
   - 全量盘点（maker 清单 140 个 .so＋58 个 tools＋关键文件/目录）：**仅缺 3 样**——
     libcurl.so.4、curl、openssl（二进制）。curl 闭包其余成员（nghttp2/ssh/krb5/ldap 等）
     早被镜像内其他包带齐，故 maker 恰好停在清单里第一个真缺件上。
   - apt 直通（镜像内已是 http 清华源）：装 curl＋libcurl4t64＋openssl（＋libssl3t64
     小升级），复盘点 **missing=0**。
   - o99 staging：nas-assets/o99-srv/v2/KERNEL.EFI＝当前树构建（sha256 91f13545…，
     5,295,104 B），bad＝同构建偏移 100000 处单字节翻转本（e5b013e9…）。
   - o150-site：server.py（10,592 B，开发 VM 原件）推送入 nas-assets/o150-site/ 并
     staging 到容器 scratch 路径。
   - NAS 副本 nas-entrypoint.sh 已加哨兵行：libcurl.so.4 缺失时 need 追加
     「curl libcurl4t64」（本地树未动）。
2. **job-013-rerun**（21:41 起）：清单＝67 项 B 类（原序，o102 不含），状态目录沿用
   p10close-state；开头 prologue 自 staging＋libcurl 自检（不过 exit 91），
   LONGOS_O99_SRV 指向 nas-assets/o99-srv。**未放宽任何预算**（无 A 类依据）。
3. **补跑确认**（21:48 时点）：新 chain start 21:41:59、prologue ok、PREFLIGHT 零；
   首项 qemu_dhcp_test.py 用时 3 分 45 秒 **DONE rc=0「DHCP RESULT: 2/2 PASS」**
   （首轮同项 1 秒死于 maker——修复端到端实证）；第二项 qemu_mousetab_test.py 真跑
   2 分 13 秒后 rc=1 NO-RESULT（已进入功能层的新失败形态，整轮结束后另行判读，
   不在本趟定罪）；第三项 qemu_netcfg_test.py 已 RUN。
4. 预计节奏：已完成项约 2–4 分钟/项，67 项按数小时至过夜计；结果续落
   p10close-state（.pass 累积），次日回收 chain.log 与 done/ 对账。

## 补跑判读（第三趟，2026-11-07 晚）

- 判读时点：2026-11-07 22:42（CST）。证据来源：NAS chain.log 21:41 段全文、
  已完成项 <test>.log 全文、串口日志（dhcp 全量＋o84 全量快照＋mousetab/netcfg
  头尾抽样），经一次性容器快照→pkgrepo/triage3 HTTP 通道取回本地判读。

### 置顶结论

1. **补跑未跑完**：job-013-rerun 仍在跑（STATUS 原文「running job: job-013-rerun」、
   无 exitcode）。21:41 段计数：RUN 7 / DONE 6，第 7 项 qemu_o84_test.py 自
   22:01:10 起已跑 ≥41 分钟未出裁决（本地同项为分钟级，时长异常，见下）。
   本节只裁决已完成的 6 项，其余 61 项（o84 进行中＋60 项未跑）待整轮结束后另行回收判读。
2. **C 类候选：无。** 已完成 6 项中没有任何一项出现产品功能失败或串口 fault 证据。
3. **但有一项产品侧诊断问题须主线关注（非功能故障）**：NAS 引导环境下内核镜像
   加载基址在 0x14xxxxxx 区（与本地 0x34xxxxxx 不同），落在 o157b 给 SFRAME 哨兵
   标定的合法 RIP 窗口 [0x34000000,0x35000000) 之外——于是 **[SFRAME] bad-save
   在 NAS 每次引导都误报洪水**：dhcp（PASS 项）串口里也有 121 行；桌面类客机
   串口 98% 以上是 bad-save 行（o84 快照 8680 行中 8577 行），单项串口涨到
   9.6–17.1 MB。伴随实证：各批 RIP 在同一引导内稳定复现、无 park-offstack、
   无 halting、无 home-corrupt，客机功能正常（dhcp PASS、o84 可交互）——定性为
   **哨兵窗口按本地加载基址写死导致的环境性误报**，不是帧损坏。但它①按切换率
   刷串口、白烧客机 CPU（串口锁），显著拖慢客机，是后续项墙钟预算的现实风险；
   ②真 bad-save 若在 NAS 出现会被淹没。修复方向（主线定）：窗口改由实际加载
   基址/anchor 推导，不要写死区间。
4. **孤儿 QEMU**：harness 在 connect 处崩溃后，其拉起的 QEMU 成孤儿继续在容器内
   运行刷串口——快照后 30 分钟复测，o81/o82/o83 的串口仍在增长（mousetab/netcfg
   已停增，应已退出或被回收）。孤儿与正规项共用 2 GB 容器内存/CPU，是后续项的
   资源干扰因素，也可能与 o84 的时长异常有关（未定罪，仅记录相关性）。

### 本轮逐项裁决（已完成 6 项＋进行中 1 项）

| 测试 | 用时 | rc | 类 | 证据一句话 |
|---|---|---|---|---|
| qemu_dhcp_test.py | 3m45s | 0 | PASS | DHCP RESULT: 2/2 PASS，.pass 已落（累计 .pass＝2，含首轮 o102） |
| qemu_mousetab_test.py | 2m13s | 1 | B4 | 造盘成功后 harness 在 Mon(sock) connect 报 FileNotFoundError 当场崩；串口证明客机已完整引导——harness 抢连未就绪的 monitor socket、无等待/重试（重点判读项，详见下） |
| qemu_netcfg_test.py | 2m50s | 1 | B4 | 同 mousetab：boot() 内 Mon(mon_sock) connect FileNotFoundError；客机串口 17.1 MB、已引导 |
| qemu_o81_test.py | 3m31s | 1 | B4 | 同上：Boot.__init__ connect FileNotFoundError；串口（o70-hkwmi7eh）15.5 MB |
| qemu_o82_test.py | 2m37s | 1 | B4 | 同上（o70-21vyor8c，12.9 MB） |
| qemu_o83_test.py | 3m56s | 1 | B4 | 同上（o70-dr08a8q7，9.6 MB） |
| qemu_o84_test.py | ≥41m | — | 进行中 | 已越过 connect（日志 MOUNTED: True），22:42 仍无 DONE；时长远超本地口径，待整轮结束后判读 |

其余 60 项（o85 起至 o90）截至判读时点未 RUN，无裁决。

### mousetab 重点判读（rc=1 定性）

- 失败点不在功能层、不在墙钟等待：补跑轮日志后半段（与首轮 B1 的 libcurl 回溯
  拼在同一文件里，须按段看）显示造盘完整成功（dpkg-deb 两包＋ext2-data.raw
  1,074,807,296 B），随后 `mon = Mon(sock)` → `self.s.connect(path)` 抛
  FileNotFoundError，harness 以未捕获异常退出（chain 记 NO-RESULT-LINE）。
- 客机侧无辜：同轮串口（longos419-p6b6b-pdyytd5x）从 [SLOTBOOT] 起完整引导到
  桌面运行，tail 为 bad-save 误报洪水，无 fault/halt。
- 对照组：dhcp 的 harness 不走这条即时 connect 路径（串口轮询型）→ PASS；
  o84 用同族 Boot 类却抢连成功（MOUNTED: True）→ 同一竞态的不同结局，
  证明这是**时序竞态**而非确定性环境缺件：NAS 高负载下 QEMU 进程起得慢、
  monitor socket 文件尚未创建，harness 无等待/重试即连，必崩。
- 分类：**B4（新增子类：NAS 环境下 harness 启动竞态）**。与 A 类的区别：根本没
  走到 wait_for 预算阶段；与 C 类的区别：产品未被真正测到，无任何功能失败证据。
- 修法建议（主线定，本趟未动）：harness 的 Mon/Boot connect 前加「等 socket
  文件出现＋connect 重试」循环（本地链同样受益）；或在 run-chain 层统一包装。

### 分类计数与累计总账

- 补跑本轮（67 项）：已裁决 6＝PASS 1＋B4 5；进行中 1（o84）；未跑 60。
  A（预算假阴）＝0，C（产品真故障）＝0。
- 68 项累计现况：**PASS 2**（o102 首轮＋dhcp 补跑）；**B4 待重跑 5**
  （mousetab/netcfg/o81/o82/o83，修 harness 竞态后重投）；**未决 61**
  （o84 进行中＋60 未跑，等本轮跑完回收）。
- 节奏修正：已完成项 2–4 分钟/项主要是造盘时间；o84 单项已 ≥41 分钟，
  先前「数小时跑完」的估计不再可靠——剩余 61 项按过夜窗口继续跑，
  次日回收 chain.log 与 done/ 做第二段判读（重点：o84 结局、B4 之后是否出现
  A 类预算形态、bad-save 洪水对长项的影响）。

## 第四趟·补跑总账（2026-11-08 上午，回收受阻——待补）

- 回收时间窗：2026-11-08 约 06:35–06:55（CST）。本趟凭证为当次单次密码，
  仅经 stdin 喂登录脚本，未落任何文件。
- **回收未完成：NAS 管理接口在本窗口内完全不可达。** 实证（三次独立尝试，
  间隔约 5 分钟与 9 分钟各复测一次）：
  - fnOS WS 登录（fnos_signed.py，经出口代理到 lilong106270.xin:1234）三次
    均在 WS 握手阶段 25 秒超时，密码从未被 NAS 验过——不是密码错误，是连接
    根本建立不起来；
  - 同通道对照：经同一代理访问公网（如 baidu）2.3 秒正常 200，证明沙箱
    出口代理本身健康，问题在 NAS 方向；
  - 直连尝试：沙箱无局域网直连路由，192.168.101.172:18092/:18091 均立即
    失败（与既往口径一致，非新证据）。
- 定性（暂定，勿当终判）：与既往记录的「NAS 管理接口高负载整体超时」形态
  一致（2026-11-07 云手机线与本线各多次实测）；另一个不能排除的可能是补跑
  仍在跑且孤儿 QEMU 未清、NAS 持续高负载。本窗口内无法区分两者，也无法
  取得任何计数证据。
- **因此本节不产出总账数字**：补跑完成状态、o84 最终裁决、68 项累计账、
  mousetab 定性更新、o165 自证适用性，均待 NAS 恢复可达后凭 chain.log /
  .pass / 串口原文补回收——不凭第三趟中途账外推终局。
- 已备好待命动作（通道一通即可执行，方法学已在本地定版）：
  1. triage4_probe（p10fix-helpers/triage4_probe.py）：STATUS 位掩码＋
     job-013 exitcode＋.pass 计数＋chain 段 RUN/DONE 计数（退出码通道回读）；
  2. job-014-triage4-collect（脚本 p10fix-helpers/triage4_collect_job.sh）：
     在 fix 容器内产出 triage4-evidence（chain.log 全文＋逐项日志＋按时间窗
     关联的串口摘要＋全串口 [SWIN]/bad-save 扫描＋失败项串口尾部 200KB），
     经局域网 HTTP 18092 取回逐项判读；
  3. 取回后删除 NAS 侧 triage4/ 导出目录（与前三趟口径一致）。
- o165 自证的前置结论（本地证据，与 NAS 回收无关，可先行落定）：补跑
  job-013 于 2026-11-07 21:41 开跑，NAS 同步树为当日 10:33 的包
  （alexos-tree-20261107-1033.tar.gz），均早于 o165 落地（本地报告
  o165-report.md，19:08 UTC＝次日 03:08 CST）——补跑全程跑的是 o165 修复前
  构建，串口无 [SWIN] 行属预期，o165 在 NAS 侧自证**不适用、待下一轮 NAS
  回归核验**（o165 报告 NAS 口径预期一节同此口径）。mousetab 定性在无新
  证据前维持第三趟结论（B4 harness 启动竞态）。
