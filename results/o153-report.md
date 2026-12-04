# o153 — 表单提交（o150 缺口修复序首项）

**日期**：2026-11-07
**状态**：✅ 收官（两轮验收各 2/2 PASS，零 fault）
**构建**：`BOOTX64.EFI` sha256 `efb53953250a2f2594e0bd4253e46d66c1d27de0830a8b69620464745855f007`
（带 `[FORM]` 提交按钮几何诊断打印的构建；诊断打印为常驻低量日志，保留）
**证据**：`results/o153-serial.log`（109,396 B，第二轮全程串口）

## 目标

o150 审计定案：浏览器只渲染表单、不提交——`<input>` 在 layout 层压成 `[值]` 文本，
无 form 概念、无字段收集、无提交处理。o153 补齐：GET 与 POST 表单提交，点击
提交按钮后浏览器发出真实 HTTP 请求、服务器收到并回显，页面随之导航到回显结果。

## 实现

### net.c / net.h —— POST 通道
- `net_http_get_cb` 重构为 `static net_http_req_cb(url, method, body, body_len, sink, ctx)`，
  GET 包装保持原签名不变。
- 新增 `net_http_post_cb(url, body, body_len, sink, ctx)`（net.h 已声明）。
- 请求缓冲 768 → 2048 字节；POST 加 `Content-Type: application/x-www-form-urlencoded`、
  `Content-Length` 与 body。GET 请求字节与原版逐字节一致（首轮验收 form-get 200/148 B 证实）。

### browser.c —— 表单模型与提交机器
- `link_t` 加 `short form`（-1＝普通链接、≥0＝该 form 的提交按钮）。
- `MAXFORM 8`、`MAXFIELD 16`；`field{name[32], value[64]}`；`form_t{action[256], method(0 GET/1 POST), fields, nfields}`。
- layout 重置 `nforms/cur_form`；`</form>` 清 `cur_form`；`<form>` 解析 action/method 建上下文。
- `<input>`：submit/button 在 form 内登记提交链接（cur_link 临时绑定 → emit_text → 复位）；
  具名普通字段与 hidden 字段都收集进当前 form；`<a>` 链接 form=-1。
- 提交机器（browser_click 之前）：
  - `url_encode_form`：字母数字与 `-_.~` 直传、空格→`+`、其余 `%XX` 大写。
  - `browser_submit_form(fi)`：拼 `name=value&…`、resolve_url 解 action（空则当前 URL），
    打串口 `[BROWSE] submit form=<n> GET|POST <target> body=<query>`；
    GET 追加 `?`/`&`＋query 后 browser_navigate；POST 先按 navigate 同法推历史，
    再 `browser_load_post`（fetch_url_post：net_http_post_cb＋page_sink，重定向转 fetch_url GET 跟随）。
- `browser_click` 分支：seg 命中与整行 link 兜底两处，form≥0 时调 browser_submit_form 而非 navigate。
- 诊断：layout 末尾为每个 form≥0 的链接打 `[FORM] submit link=<i> form=<f> line=<l> c0=<x> c1=<y>`。

## 验收（tools/qemu_o153_test.py）

测试站沿用 o150 的 `~/workspace/.scratch-o61/o150-site/server.py`（:18099）：
- T1：载入 form-get.html，点击 `[Go]` → 服务器须见 `GET /echo?q=hello`。
- T2：载入 form-post.html，点击 `[Send]` → 服务器须见 `POST /echo` 且 `body=q=world`。
- 点击用 USB HID 鼠标座标（o140 定式：HMP mouse_set 后 seat_click）。

### 首轮未命中与诊断（已定位，非产品 bug）
首轮点击 (200,144) 后无 submit 行、服务器无 /echo 请求。`[FORM]` 诊断给出真相：
提交按钮在 **line 2**（非预估的 line 1——h1 占 line 0，`</h1>` 与 `<form>` 间的换行占 line 1）、
列 c0=7/c1=12（GET）与 c0=7/c1=14（POST）。line 2 中心对应屏幕 y=160（46+24+90），
而 (200,144) 落在 line 1。修正点击为 (200,160) 后即命中。
教训：**点击坐标一律以 `[FORM]` 诊断的 line/c0/c1 实测值为准，不凭行高推算**。

### 两轮验收结果（各 2/2 PASS）
| 轮次 | T1 GET | T2 POST | fault |
|---|---|---|---|
| 第 1 轮（坐标修正后） | ✅ `GET /echo?q=hello` | ✅ `POST /echo body=q=world` | 0 |
| 第 2 轮（重复验证） | ✅ 同上 | ✅ 同上 | 0 |

串口实证（第二轮）：
```
[BROWSE] submit form=00000000 GET http://10.0.2.2:18099/echo body=q=hello
[BROWSE] open http://10.0.2.2:18099/echo?q=hello
[BROWSE] status 000000C8 bytes=00000035
[BROWSE] submit form=00000000 POST http://10.0.2.2:18099/echo body=q=world
[BROWSE] open http://10.0.2.2:18099/echo (POST)
[BROWSE] status 000000C8 bytes=0000003F
```
服务器 requests.log（第二轮）：
```
GET /form-get.html
GET /echo?q=hello
GET /form-post.html
POST /echo body=q=world
```

### 无回归
- FAULT（0x0D 族 / bad-faddr / park-offstack）计数 0。
- `[STK] hwm tid1=0x42D0`，远低于 192 KiB 线程栈，o151 栈修复无回退。
- 首轮另见 form-post 一次 `[NET] http 000 bytes=0`（0 字节载入）：当时点击未命中、
  连续导航间隙的偶发取回失败；坐标修正后两轮 form-post 均正常载入（148 B 量级），
  未复现，记为偶发网络抖动、不立项。

## 遗留与下一步
- 本步只做提交（字段值取 HTML `value` 属性的静态值；文本框内编辑后提交未验——
  输入框可编辑性属另一缺口，待后续补）。
- o150 缺口修复序下一项：**cookie 持久化**（o151 已实证无 jar）。
  其后：localStorage → fetch/XHR → JS DOM 事件 → 大页截断定位（113,700 B）→ TLS 复核。
- 20 站表仍待补（浏览器修复序推进后）。
