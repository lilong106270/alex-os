# o156 — fetch（o150 缺口修复序第 4 项；XHR 另立）

**日期**：2026-11-07
**状态**：✅ 收官（验收 4/4 PASS：boot＋F1＋F2＋F3，零 fault）
**构建**：`BOOTX64.EFI` sha256 `d37234a26e56c5a674de4520ef14f769c6829b8aff6798d811bb332cb073b045`
**证据**：`results/o156-serial.log`（139,710 B）

## 目标

o150 审计定案：`fetch` 未定义（`ReferenceError: 'fetch' is not defined`），
页面无法发异步请求。o156 补齐 `fetch(url[, options])` → `Promise<Response>`，
含 `.text()`／`.json()`、status／ok、重定向跟随。XHR 不在本步（见遗留）。

## 实现（src/jsdom.c）

### Response 类
- `resp_t{body, len, status}`，opaque 挂在 QuickJS class（`resp_class_id`，
  finalizer 释放 body；与 el_class_id 同式）。
- `.text()` → 已决 Promise<string>（`JS_NewPromiseCapability`＋立即 resolve；
  `.then` 回调由 jsdom_eval 后的 pump_jobs() 驱动，与既有 Promise 机制一致）。
- `.json()` → `JS_ParseJSON`，解析失败时 reject（取 `JS_GetException` 作拒因）。
- `status`（int）与 `ok`（200–299）为实例创建时写的普通属性。

### fetch(url, options)
- `browser_resolve()` 解相对 URL（现成导出，o156 未动 browser.c）。
- options：`{method, body}`（字符串；method 默认为 GET，POST 走
  `net_http_post_cb`，其余走 `net_http_get_cb`）。
- **传输本身是同步的**（net_http_*_cb 在浏览器线程阻塞完成，与浏览器自身
  fetch_once 同机制）；Promise API 是真的——调用方拿到的就是 Promise，
  `.then` 链正常跑。真异步（后台线程取回）是更大的改动，不在本步冒充。
- 重定向跟随 ≤5 跳（301／302／303／307／308，POST 遇重定向转 GET，与浏览器
  自身 loader 同口径）；网络失败时 reject 一个 Error（message 字段）。
- 体上限 512 KiB（FETCH_CAP，与 PAGE_CAP 同量）；超限 sink 回 false、
  请求按失败处理。

## 验收（tools/qemu_o156_test.py，新建；状态目录 o156-state）

测试站沿用 o150 的 `~/workspace/.scratch-o61/o150-site/server.py`（:18099），
新增两页（不影响既有测试）：
- `/fetch-post.html`：fetch('/echo', {method:'POST', body:'q=world'}) → text 含 `body=q=world`。
- `/fetch-redir.html`：fetch('/redirect')（302→/static.html）→ text 含 `Static`。

| 检查 | 结果 |
|---|---|
| boot READY | ✅ |
| F1：/xhr.html fetch('/api/echo') → .text() 含 echo-ok | ✅ `BEACON test=xhr result=pass` |
| F2：/fetch-post.html fetch POST body=q=world | ✅ `BEACON test=fetchpost result=pass`（服务器亦见 `POST /echo body=q=world`） |
| F3：/fetch-redir.html fetch 跟随 302 到 /static.html | ✅ `BEACON test=fetchredir result=pass` |

### 无回归
- FAULT（0x0D 族／bad-faddr／park-offstack）计数 0。
- `[STK] hwm tid1=0xD0E0`：比 o155 的 0x90F8 高（fetch 在 JS 调用内做同步网络 I／O，
  C 栈更深），仍远低于 192 KiB 线程栈，o151 栈修复无回退。
- o153 表单／o154 cookie／o155 localStorage 未重验（本步未动 net.c 与 browser.c；
  P10 收官回归覆盖）。

## 遗留与下一步
- **XHR 未实现**：o150 队列原文是"fetch／XHR"，本步只做了 fetch（测试页
  xhr.html 测的正是 fetch）。XMLHttpRequest（open／send／readyState／
  onreadystatechange／responseText）是下一小步（o157 候选）。
- fetch 的局限（均已如实记，不冒充）：传输同步（慢服务器会卡住浏览器线程
  直至取回完成）；不支持自定义请求头（options.headers 暂忽略）；无
  arrayBuffer／blob／formData；无 AbortController；body 超 512 KiB 按失败处理。
- o150 缺口修复序下一项：**JS DOM 事件（o157 候选：el.click()＋XHR）**；其后
  大页截断定位（113,700 B）→ TLS 复核。
- 20 站表仍待补（浏览器修复序推进后）。
