# o150：原生浏览器能力审计（P10 第二步）

- 日期：2026-11-06；构建：`f0b2d8d4f754d602b784c7cd7bf52e3e9ade2beeab55529ff3b3b7f12365bc8f`
  （o149 构建，未改代码）；审计夹具：本地测试站
  `~/workspace/.scratch-o61/o150-site/server.py`（:18099）＋
  验收脚本 `tools/qemu_o150_test.py`（另有两份复现脚本
  `qemu_o150_repro.py` / `qemu_o150_repro2.py`）。

## 方法

- 客机浏览器走 slirp 到宿主测试站（10.0.2.2:18099）。每个能力页
  用 JS 把 verdict 以 `location.href='/beacon?test=X&result=Y'` 回传
  （脚本跳转走浏览器的 script-nav 路径）；宿主服务端记日志，
  验收脚本读日志打分。表单/cookie 用服务端请求日志作证。
- **这是审计，不是施工**：缺能力是发现，不是失败；判据是"每项
  测试都拿到决定性证据"。但两轮完整审计都在中途被一次内核
  #GP 打断，未测到的项如实记"无证据"，不补编。

## 决定性发现（以报错原文为准）

| 能力 | 结论 | 证据 |
|---|---|---|
| 静态页读取（HTML/CSS/中文） | **有** | /static.html 加载 200，JS beacon `test=js result=ran`（两轮均到） |
| JS 执行（内联脚本） | **有** | 同上；setTimeout 1 秒后回调亦到（dom 页，首轮） |
| 脚本跳转 location.href | **有** | 各页 beacon 均经此路径回传 |
| 302 重定向 | **有** | /redirect → /static.html，JS 再次 beacon `ran`（第二轮） |
| localStorage | **无** | `ReferenceError: 'localStorage' is not defined`（首轮 beacon 原文） |
| fetch / XHR | **无** | `ReferenceError: 'fetch' is not defined`（首轮 beacon 原文） |
| JS 触发点击 el.click() | **无** | `TypeError: not a function`（首轮 beacon 原文） |
| 表单提交（GET/POST） | **无** | 源码：`<input>` 只渲染成 `[值]` 文本，无可聚焦字段、无提交处理；两轮点击提交按钮均无导航、无服务端 /echo 记录 |
| 表单渲染 | 有（仅显示） | 同上，输入框以 `[hello]` / `[Go]` 形式显示 |
| cookie | 源码级无，客机未验 | 源码无 cookie jar；两轮均在 cookie 测试前 fault，未拿到客机证据 |
| 512 KiB 页上限 | 源码级有，客机未验 | PAGE_CAP=524288；>512KiB 的 /big.html 两轮均未跑到 |
| 真实站点（example.com） | 未验 | 两轮均未跑到（首轮机器已停、第二轮同） |
| 原生鼠标点击触发 onclick | 未验 | T7b 两轮均未跑到 |
| TLS（HTTPS） | 未验 | 本轮未测；已知 TLS 无 PFS/1.3（o41–o43 定版） |

"能读 / 能登 / 能交互"三档（按 p10-assessment 口径）：
**能读**——静态页＋简单 JS；**能登**——不能（无表单提交、无
cookie，登录流程走不通）；**能交互**——基本不能（无 fetch、
无 localStorage、JS 点击缺失；原生点击未验）。

## 20 站表：本次未产出，原因如实说明

评估稿要求"常用站点前 20（以用户实际访问为准，不臆测）"。
两点未满足：① 记忆中没有现成的用户访问清单，不能凭空列
20 个站；② 真实站点探测被下面的内核故障挡住。待故障修掉
后（o151），以本地能力表为底、再补真实站点样本，届时再出
20 站表。本步不编造。

## 阻塞性真故障：浏览器加载/脚本路径非确定性 #GP（新立差距项）

- 首轮：dom 页 beacon 导航后 `[FAULT] vec=0000000D rip=0000000004611561
  cr2=0000000000000000`，`kernel fault - halted`，其后表单/cookie/
  大页/真实站点全未跑。
- 第二轮：ls.html 加载后 5 行 `[FAULT] vec=0000000D
  rip=0000000036E532B8 cr2=00000000000000E7`，同上 halted。
  故障后桌面 beat 线程继续刷 VGPU flush（时钟条），浏览器线程
  已死——halt 停的是故障 CPU，其余 CPU 继续。
- 两次 RIP 均不在内核 .text 区（野指针值，两次不同），属堆损坏/
  野指针类故障，非确定性代码路径。
- 复现：①干净 setTimeout 跳转未 fault（qemu_o150_repro.py，
  有效）；② ls.html 连载复现初版**无效**——误挂了极简服务器
  （repro.py 只认 `/` 与 `/target`），5 次"加载"实际都拿到
  同一张首页，抛错脚本一次也没跑过。**修正重跑后首载即
  fault**（qemu_o150_repro2.py + server.py）：`load 1: False`，
  `[FAULT] vec=0000000D rip=0000000036E532B8 cr2=00000000000000E7`——
  与第二轮审计的 fault **RIP 完全相同**。故故障是确定性的，
  触发路径即 ls.html 的"脚本抛错 → catch 里跳转"序列（或其
  加载路径）；首轮 ls 页未 fault 属时序差异。"beat 内跳转"
  嫌疑仍未定罪。证据串口已存 `results/o151-fault-ls-serial.log`。
  o151 已加故障诊断（tid/rbp/rsp/调用栈打印）并继续 hunt。
- **过程失误**：四轮共用同一状态目录 `o150-state`，首轮串口
  原文已被后续复跑覆盖，首轮 RIP 与时序以本报告记录为准。
  以后每轮用独立状态目录（已记 AGENTS.md）。

## 缺口清单（按优先级，故障修复排第一）

1. **浏览器路径 #GP（阻塞）**——修掉之前其余能力无法完整审计。
2. 表单提交（输入可聚焦＋GET/POST 提交）。
3. cookie 持久化（jar＋Set-Cookie 接收入站）。
4. localStorage。
5. fetch / XHR。
6. JS DOM 事件补齐（el.click() 等；原生点击待验）。
7. 512 KiB 页上限复核（大页实测）。
8. TLS 现状复核（无 PFS/1.3 的实际影响面）。

## 诚实边界

- 审计脚本自身两处 bug 已修并复核：①服务端日志把换行替换掉，
  导致首轮 beacon 全漏判（浏览器其实都回传了）；②beacon URL
  含空格致服务端回 400（不影响 verdict 判定，URL 已编码）。
- 第二轮 5/11 的计分含 3 项"空过"（T3/T4 因机器已死而无提交、
  T10 恒真），以本报告的发现表为准，不以计分行定案。
- 未改任何内核代码；本构建哈希与 o149 相同。
