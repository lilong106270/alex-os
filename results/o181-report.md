# o181 报告 — cookie / localStorage 落盘

**结论：o181 收官。** cookie 与 localStorage 落盘 `/WEBDATA/`；主验收
persist-basic **11/11**、persist-cap **14/14**、corrupt **10/10**；
o154/o155 原验收与硬门禁 o153/o157/o163/o164 回归全绿；全轮零 halt 签名。
终版构建 `2c7a4ef0…`（5,705,728 B）。

- 终版构建：`2c7a4ef05a3902129155da3676e65dd940132ccc4ab27c0c6c37c977fc11cdcc`
  （5,705,728 B；o179 终版 5,700,608 B，文件 +5,120 B 代码）
- 基线：o179 终版 `d8c93229…`（5,700,608 B，未改代码重编见 §7）
- 工作笔记：`~/workspace/.scratch-o61/o181/checkpoint.md`；补丁集同目录
  （patchA_net.py、patchB_neth.py、patchC_jsdom.py、patch_site.py；
  原文件备份 `net.c` / `jsdom.c` / `net.h`＋`orig.sha256`）
- 验收资产：`tools/qemu_o181_test.py`（三模式 persist-basic / persist-cap /
  corrupt）＋测试站 `~/workspace/.scratch-o61/o181-site/server.py`（:18101）

## 1. 实现内容

改动面：`src/net.c`（cookie 持久化＋`/WEBDATA` 格式助手）、`src/net.h`
（两助手声明）、`src/jsdom.c`（localStorage 持久化）。未动调度器、布局、
取回路径、TLS 与内核其他部分。不新增 `.c` 文件（助手经 `net.h` 供
`jsdom.c` 复用）。

### 1.1 磁盘格式（cookie 与 LS 同格式族）

```
/WEBDATA/COOKIE.JAR   [magic "CKJ1"][u32 ver=1 LE][u32 count LE][count × cookie_t][SHA-256 32B]
/WEBDATA/LS.DB        [magic "LSDB1"][u32 ver=1 LE][u32 count LE][count × ls_entry_t][SHA-256 32B]
```

- SHA-256 覆盖 header＋全部记录（`src/sha256.c` 流式接口）。
- 读入校验 magic / 版本 / count≤128 / 总长精确 / SHA，任一不对即**整文件
  丢弃、回退空态**（`webdata_load` 返回 -1），不崩、不阻塞启动（§5 实测）。
- 写回为单次整文件 `fs_write_file`（存在则截断重写）；写前 `fs_mkdir("/WEBDATA")`。

### 1.2 容量与结构

- `MAXCOOKIE` 32→**128**、`MAXLS` 32→**128**；超限淘汰口径**未改**：
  cookie 满时淘汰最旧 index 0；LS 满时先淘汰同 origin 最旧、否则全局最旧。
- `cookie_t` 224→**328 B**：原 `host[64] path[64] name[32] value[64]`，
  增 `domain[64]`、`expires[32]`（原始串）、`max_age u32`、`has_max_age u32`。
  `ls_entry_t` 不变 **416 B**（`origin[96] key[64] value[256]`）。
- BSS 账（相对 o179 的**增量 +170,072 B**，文件体积不含 BSS）：
  cookie 表 128×328=41,984（+34,816）、LS 表 128×416=53,248（+39,936）、
  序列化暂存 `ck_scratch` 42,028 B＋`ls_scratch` 53,292 B（新增 +95,320）。
  满罐文件尺寸与算术逐字节一致（§4：42,028 / 53,292 B）。

### 1.3 Domain / Expires / Max-Age 口径（定版）

本步只做落盘持久化，**不新增强制过期语义**。`Set-Cookie` 的 `Domain=` /
`Expires=` / `Max-Age=` 解析后**原样存入记录并随文件落盘**（为 o182+
留接口），运行时不按其过期、不按其域过滤——行为与 o154 口径一致
（host 精确相等＋cookie path 是请求 path 前缀）。报告外不再另行说明。

### 1.4 锁纪律（设计前定案，代码与验收均守）

- `http_drain` 全程持 `net_rx_lock` 自旋锁；`http_scan_set_cookie`→
  `net_cookie_store` 在锁内被调用——store **只改内存＋置 dirty，绝不碰磁盘**。
- 写盘（`fs_write_file`，睡眠 `fs_lock`）只在 `net_http_req_cb` 尾部、
  drain 循环结束后、锁已释放时 flush（dirty 才写）。
- 懒加载只在 `net_cookie_header`（请求构造期，锁外）＋`net_http_req_cb`
  入口做；store 内绝不读盘（每次 drain 前同请求必已走 header 加载）。
- LS 的 `js_ls_*` 操作均在浏览器/beat 线程、永不在 `net_rx_lock` 内；
  每操作入口 ensure-load，setItem/removeItem/clear 后立即 save。
- 新增静态状态一律 magic cookie＋显式 init（`.bss` 不清零铁律）：
  `g_lspersist_magic`（"LSPR"）与 cookie 侧同款守卫。

### 1.5 不进 install 播种

`/WEBDATA/` 是运行时数据：装机不播种；在线更新只换 `KERNEL.EFI`，数据盘
不动，无迁移问题。`install` 流程未动（本步无 install 验收项，见 §8）。

## 2. 验收总览

| 轮次 | RESULT | 要点 |
|---|---|---|
| persist-basic | **11/11 PASS** | 1 cookie＋1 LS 键跨重启读回（§3） |
| persist-cap | **14/14 PASS** | 128 条写满、淘汰、第 129 条、跨重启读回（§4） |
| corrupt（第二轮） | **10/10 PASS** | 损坏回退空态＋写回恢复（§5） |
| corrupt（第一轮） | 5/8（作废） | harness 损坏未落盘，非产品问题（§5.1） |
| 回归链 | 6 套全绿 | o154 4/4、o155 4/4、o153 3/3、o157 4/4、o163 9/9、o164 12/12（§6） |
| 20 站抽测 | 未跑 | 本步不改取回/布局，见 §8 |

零 halt 签名贯穿全部验收轮次（哨兵：park-offstack / bad-faddr / [SFRAME] /
cross-idle / cur-mismatch / halting；启动期约 110 行 `[FAULT] vec=0000000E`
风暴为已知良性现象，不计）。

## 3. persist-basic — 11/11 PASS

状态目录 `~/workspace/.scratch-o61/o181-persist-basic-state/`，
日志 `~/workspace/.scratch-o61/o181/run-basic-harness.log`。

- boot1：READY/解锁/浏览器开；`/cookie-set` → `COOKIE-ECHO present=True`；
  `/ls.html` → `BEACON test=ls result=pass`；串口
  `"[WEBDATA] cookie load no file, empty"`＋`"[WEBDATA] ls load no file, empty"` 均在。
- boot2（同一 `ext2-data.raw`）：`/cookie-echo` present=True；
  `/ls-read.html` → `BEACON test=lsread result=pass`；串口
  `"[WEBDATA] cookie load ok n=00000001"`＋`"[WEBDATA] ls load ok n=00000001"`。
- `[STK]` tid1 max：boot1 0x96D8（38,616 B）、boot2 0x95F8（38,392 B）；
  o179 基线 0x97c8（38,856 B），同量级。
- halt 签名 0（两 boot）。

**订正**：本轮 harness 打印的 `B2 STK max: 0x0` 是 harness 正则 bug——串口格式
为 `tid1=00000000000095F8`（无 `0x` 前缀），正则要求 `0x` 故恒 0。0x95F8
系事后从串口以数值 max 重算；正则已修（`tid1=0*([0-9a-fA-F]+)`），后续轮次
打印正常。裁决不受影响（STK 本轮非 PASS/FAIL 门）。

**harness 修**：host 侧 `debugfs ls /WEBDATA` 直读失败——`ext2-data.raw` 是
GPT 整盘（ext2 分区在 LBA 2048 之后）。harness 已修：`part_file()` 先
`dd bs=512 skip=2048` 抽分区再 debugfs，写回用 `seek=2048 conv=notrunc`。

## 4. persist-cap — 14/14 PASS

状态目录 `~/workspace/.scratch-o61/o181-persist-cap-state/`（第二轮），
日志 `~/workspace/.scratch-o61/o181/run-cap2-harness.log`。

- boot1：`/setmany?n=128` 写满；第 129 个 cookie（`/cookie-set`，o150=hello）
  后串口 `"[NET] cookie send ... n=00000080 cl=000001FE Cookie: c1=v1; c2=v2; ..."`
  ——jar 仍 128 条、**c0 已淘汰**（既定口径）；`/ls-many.html` →
  `BEACON test=lsmany result=pass`（128 条 LS 立即写回）。
- 宿主验盘：`/WEBDATA/COOKIE.JAR` **42,028 B**（=12+128×328+32）、
  `LS.DB` **53,292 B**（=12+128×416+32），与 §1.2 算术逐字节一致。
- boot2（同一盘）：`"[WEBDATA] cookie load ok n=00000080"`＋
  `"[WEBDATA] ls load ok n=00000080"`；`/cookie-count` → 服务端实收
  `COOKIE-COUNT n=58`（见 §9.1 的线头发 cap）；`/ls-readmany.html` →
  `BEACON test=lsreadmany result=pass`（128 条 LS 读回全对）。
- `[STK]` tid1 max：boot1 0x9748（38,728 B）、boot2 0x9838（38,968 B）；
  相对 o179 基线 0x97c8 为 **+112 B**，远低于 96 KiB 上限。
- halt 签名 0（两 boot）。

**第一轮作废**：boot2 `browser open: False`（30 秒未见 `[BROWSE] open`；
串口无 `[BROWSE]`、无 `[WEBDATA]`，桌面 VGPU flush 正常）——定性为 PS/2
打字丢键（已知抖动，boot1 同流程一次通过）。已杀停本轮、不计裁决；
harness 已加 `open_browser` 一次重试（重聚焦＋重打 `gui browser`）。
另记：本轮清理时 `pkill -f "o181-site/server.py"` 自匹配杀掉自己 exec shell
（AGENTS.md 已有此条，勿再犯）。

## 5. corrupt — 10/10 PASS（第二轮）

状态目录 `~/workspace/.scratch-o61/o181-corrupt-state/`（第二轮），
日志 `~/workspace/.scratch-o61/o181/run-corrupt2-harness.log`。
损坏源盘为 persist-cap 轮的 `ext2-data.raw`（128 条满罐）。

- 损坏验明落盘：`rm`＋`write` 后 dump 验：两文件均为 **64 B 全 0xAA**、
  旧 magic 已无（`ok=True`）；pre-boot ls：COOKIE.JAR / LS.DB 各 64 B。
- 客机行为：两条 `"[WEBDATA] ... load corrupt, empty"` 均为 True；
  首访 `/cookie-echo` → `COOKIE-ECHO present=False`（无 cookie 发出）；
  `/ls-read.html` → `BEACON test=lsread result=mismatch:null`。
  启动不崩、回退空态。
- 写回恢复：`/cookie-set` 后 `COOKIE-ECHO present=True`（回路验证）；
  `/ls.html` → beacon ls pass；停机后宿主验盘：COOKIE.JAR **372 B**
  （=12+1×328+32）含 `o150`、LS.DB **460 B**（=12+1×416+32）含 `o150`。
- `[STK]` tid1 max 0x15248（见 §7）；halt 签名 0。

### 5.1 第一轮 5/8 作废：harness 损坏未落盘（非产品问题）

第一轮串口原文是 `"[WEBDATA] cookie load ok n=00000080"`——损坏根本没落盘。
根因：**debugfs `write` 覆盖已存在文件时静默无操作**（rc=0、尺寸不变，
pre-boot ls 仍 42,028/53,292 B）。3 项失败为：两条 `load corrupt, empty`
行未出现＋写回后 echo `present=True` 未出现（o150 在 128 条满罐 jar 里排
第 128 位、超出每请求约 58 条的线头发 cap，服务端看不到它——这是 §9.1
已知限制的又一实测，不是写回失败；`/ls.html` 的 beacon ls 仍 pass、halt 0）。
harness 已修：①损坏前先 debugfs `rm` 再 `write`，写回后立即 dump 验字节
（64 B 全 0xAA、无旧 magic，否则 `SystemExit` 不发车）；②写回验证保留
echo 回路检查＋新增停机后宿主验盘（dump 含 `b"o150"`）。

## 6. 回归链（run-chain.sh，CHAIN_EXTRA_TOOLS="go rustc"）

状态目录 `~/workspace/.scratch-o61/o181-regress-state/`，链日志同目录
`chain.log`，`.pass` 六枚齐全。

| 套件 | RESULT | 说明 |
|---|---|---|
| o154（cookie 原验收） | **4/4 PASS** | |
| o155（localStorage 原验收） | **4/4 PASS** | |
| o153（表单提交） | **3/3 PASS** | 硬门禁 |
| o157（JS DOM 事件＋XHR） | **4/4 PASS** | 硬门禁 |
| o163（TLS 1.2 ECDHE） | **9/9 PASS** | 硬门禁 |
| o164（TLS 1.3） | **12/12 PASS** | 硬门禁 |

**链中断与恢复**：链首跑 o154/o155/o153/o157 全绿后，o163 进行中时云 VM
换代重启、链进程被杀、无 QEMU 残留。续跑首试 o163/o164 均 2 秒
NO-RESULT-LINE——`make_ext2_root` 在 `/lib/x86_64-linux-gnu/libEGL.so.1`
报 `FileNotFoundError`：换代把 apt 运行库打没了，链的 `recover.sh` 只补
基础工具链、不补运行库/dev 库。已按既定模板恢复：清华源整行换源
`--reinstall` 运行库集（libegl1/libopengl0/libglx0/libglvnd0/
libqt6core6t64/dbus/gui/widgets/waylandclient/libb2-1/libdouble-conversion3/
libmd4c0/libgomp1/libpcre2-16-0/libicu74）→还原源；再换源、先
`--allow-downgrades` 降 `libzstd1=1.5.5+dfsg2-2build1.1`（+hatch1 钉）
→`--reinstall` dev 库（libgtk-3-dev/libgdk-pixbuf-2.0-dev/qt6-base-dev/
qt6-wayland/libxkbcommon-dev/wayland-protocols/e2fsprogs）→还原源；
pkg-config 核验 gtk 3.24.41 / gdk-pixbuf 2.42.10 / Qt6Widgets 6.4.2 /
xkbcommon 1.6.0 全过。`rebuild-probes.sh` PROBES-OK（wlkeymap 64755），
手工补编 p172–175bin / p174ibin / p175svcbin / p138nfbin，`/tmp/p*bin`
共 60 个，`/tmp/gotest` 在位。续跑后 o163 9/9、o164 12/12（断点续跑：
前四套凭 `.pass` 跳过、未重跑）。

## 7. [STK] 观察：0x15248 定案为既有属性，非 o181 回归

- 现象：corrupt 两轮、diag 两轮的 `[STK]` tid1 max 均为 **0x15248**
  （86,600 B），而 persist-basic（0x96D8 / 0x95F8）、persist-cap
  （0x9748 / 0x9838）与 o179 验收（0x97c8）均在 0x95xx–0x98xx。
  0x15248 为 96 KiB JS 上限的 88%、192 KiB 线程栈的 44%；全轮无故障、
  无功能影响。
- 定位：首次出现均在 `/ls-read.html` 评估窗口内（该页自身 begin 时 STK
  仍 0x4A10、与 persist 轮一致；至下一页 beacon 的 begin 时已是
  0x15248）。隔离诊断（全新盘、无 `/WEBDATA`、仅两页
  `/cookie-echo`＋`/ls-read.html`）同样复现——触发点锁定在「空存储前缀
  两页」，与损坏校验路径无关、与 4 页序列无关。窗口内 o181 代码已逐项
  排除大栈帧：`webdata_load`（全平坦分支）、`ls_load_once` /
  `js_ls_getitem`（最大栈数组 `origin[96]`）、`fs_path_info64` 直通。
- **基线对拍（定案）**：把 `src/net.c`、`jsdom.c`、`net.h` 还原为 o181
  前备份（`orig.sha256` 全 OK），重编基线 EFI（`4c3cf913…`，5,700,608 B，
  与 o179 终版体积逐字节相同；哈希不同只因 PE 时间戳非确定性），同
  diag-b（全新盘、两页）实跑——**基线 STK max 同样 0x15248**，
  WEBDATA 行 []（无 o181 代码，符合预期），halt 0。→ 0x15248 是
  `/ls-read.html` 空存储求值窗口的**既有属性**（o179 验收 0x97c8 采自
  字体页、从未覆盖此页），o181 未引入、未放大。
- 恢复：o181 EFI 原二进制已拷回（sha256 `2c7a4ef0…` 验证 OK），o181
  三源文件已拷回（`o181-current.sha256` 全 OK）。验收二进制未被重编污染。
- 后续：机制未完全隔离（在 QuickJS/jsdom 侧，不在 o181 代码内），记为
  o182 的观察项：下次动 JS 求值路径时复核此数；若越 96 KiB 上限再立项。

## 8. 未做的事（写明）

- **20 站抽测未跑**：本步不改取回/布局（简报定版）；20 站回归留待改动取回
  或布局的步。
- **install 验证未做**：本步不进 install 播种、不动 install 流程。
- **宿主单测**：本步无新增可单测原语（格式校验与淘汰逻辑均在客机验收中
  覆盖），未写 hosttest。

## 9. 已知限制

### 9.1 满罐时每请求 Cookie 头受既有缓冲截断（实测）

请求构造里 Cookie 头走既有 `char ck[512]` 缓冲、`rn < 700` 上限。
128 条满罐时，串口 `"[NET] cookie send ... n=00000080 cl=000001FE"`：
jar 内 128 条完好，但每请求只发出前约 510 字节——服务端实收
`COOKIE-COUNT n=58`（短名 cookie 约 58 条/请求），尾部留罐发不出去。
**这是 o154 时代既有的发送侧上限，不是 o181 引入的存储缺口**；容量验收
凭 jar 计数（`n=00000080`）＋服务端 spot-check 判定，不凭一次请求全发。
后续小步候选：放大请求缓冲或分批发送。

### 9.2 其余

- Domain/Expires/Max-Age 只存不强制（§1.3）。
- sessionStorage 未实现（o180 评估已记）。
- Cookie 仍为 host 精确相等＋path 前缀（o154 口径）；无 Secure/HttpOnly/
  SameSite 语义。
- webfont 注册表 8 槽字节损坏耗尽（o179 run6 候选修法）未动。

## 10. 遗留记账

- §9.1 的请求缓冲放大/分批发送（后续小步）。
- §7 的 0x15248 机制未隔离（o182 观察项）。
- o182 真异步网络（o180 分步序下一项）。
- harness 债（本步顺带修了两处，其余不动）：`open_browser` 已加一次重试；
  `part_file`/`part_writeback`（GPT 抽分区）已成 harness 通用件；STK 正则
  已修；debugfs `write` 覆盖既存文件静默无操作——今后凡 host 侧改盘必先
  `rm` 再 `write`、并 dump 验字节。

## 附录：证据清单

- 终版构建：`2c7a4ef05a3902129155da3676e65dd940132ccc4ab27c0c6c37c977fc11cdcc`
  （5,705,728 B）
- persist-basic：`~/workspace/.scratch-o61/o181-persist-basic-state/{boot1,boot2}/serial.log`
  ＋ `~/workspace/.scratch-o61/o181/run-basic-harness.log` — RESULT: 11/11 PASS
- persist-cap：`~/workspace/.scratch-o61/o181-persist-cap-state/{boot1,boot2}/serial.log`
  ＋ `~/workspace/.scratch-o61/o181/run-cap2-harness.log` — RESULT: 14/14 PASS
- corrupt：`~/workspace/.scratch-o61/o181-corrupt-state/boot1/serial.log`
  ＋ `~/workspace/.scratch-o61/o181/run-corrupt2-harness.log` — RESULT: 10/10 PASS；
  损坏前后 dump：`corrupt-preboot-*.bin`（64 B 全 0xAA）、
  `corrupt-postboot-*.bin`（372 B / 460 B，含 o150）
- STK 诊断：`~/workspace/.scratch-o61/o181/diag-stk.py`、
  `diag-stk-b.py`、日志 `run-diag-stk3.log` / `run-diag-stk-b.log` /
  `run-diag-baseline.log`；基线 EFI `4c3cf913…`
- 回归链：`~/workspace/.scratch-o61/o181-regress-state/chain.log`、
  各 `qemu_o15*.log` / `qemu_o16*.log`、`.pass` 六枚
- 工作笔记：`~/workspace/.scratch-o61/o181/checkpoint.md`（设计＋全部轮次）
