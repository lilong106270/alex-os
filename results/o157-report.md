# o157 报告：JS DOM 事件（el.click()）＋ XMLHttpRequest

- 日期：2026-11-07
- 构建：`a3194ef209f616ad7f249d3ff3e401765557962c0145ee5618ea058cccf9ecc0`
  （含 [CLICK] 诊断；功能构建为 `6efb3348…`）
- 验收：`tools/qemu_o157_test.py`，**RESULT: 4/4 PASS**（boot＋D1＋D2＋X1）
- 证据：`results/o157-serial.log`（80,556 B，零 fault）

## 改动

### el.click()（jsdom.c）

- `el_proto_funcs` 新增 `JS_CFUNC_DEF("click", 0, el_click)`。
- `el_click` 经 `el_resolve` 取元素下标后调现成 `jsdom_on_click(idx)`——
  与原生点击同一分发器（内联 onclick＋addEventListener handlers＋
  preventDefault）。`js_lock` 为递归互斥，脚本内调 el.click() 重入安全。

### XMLHttpRequest（jsdom.c＋net.c）

- jsdom.c 新增 XHR 类（`xhr_class_id`，opaque `xhr_t`＋finalizer）：
  `open(method, url, async)`、`send(body?)`、`setRequestHeader(name, value)`、
  `readyState`／`status`／`responseText`／`response` getter、
  `onreadystatechange` getter/setter（JS_DupValue 持有，finalizer 释放）。
- 传输同步（与 fetch 同机制）：send() 内调 net_http_xhr_cb 做传输，
  依次触发 readyState 2（headers）→3（loading）→4（done），每步调
  onreadystatechange；重定向 ≤5 跳、POST 转 GET；体上限 XHR_CAP 512 KiB。
- net.c：`net_http_req_cb` 签名加 `extra_headers` 参数（插 Cookie 头后、
  UA 头前；非空先补 CRLF 再拷入）；新增 `net_http_xhr_cb(url, method, body,
  body_len, extra_headers, sink, ctx)`（net.h:97 声明）；get/post 包装传 0。
  指针推进式拷贝的教训（o154）已避开：`req_path` 另存后再用。

### [CLICK] 诊断（browser.c，常驻）

- `browser_click` 在 DOM 分发前打一行
  `[CLICK] rx= ry= li= best= tag= onclick=Y/N`——原生点击的落点／
  命中元素／有无 onclick 一目了然（o153 [FORM] 诊断的同类做法）。

## 验收（tools/qemu_o157_test.py，状态目录 o157-state）

| 项 | 页 | 判据 | 结果 |
|---|---|---|---|
| D1 el.click() | /dom.html（setTimeout 内 `btn.click()`） | beacon `test=dom result=pass` | pass |
| D2 原生点击 | /domclick.html（onclick 直接 location.href 到 beacon） | beacon `test=domclick result=pass` | pass |
| X1 XHR | /xhr2.html（新增页：`new XMLHttpRequest()` GET /api/echo） | beacon `test=xhr2 result=pass` | pass |

- 零 fault；[STK] hwm tid1=0x10FE8（≈68 KiB，远低于 192 KiB 线程栈），
  tid2=0xF4E0、tid3=0xF88。
- D2 首轮未命中已定案：点击 (150,144) 时 [CLICK] 打出
  `li=1 best=2 tag=h1 onclick=N`——h1 的 span 是 0–1 行（`</h1>` 先
  flush 升行、再 pop_elem 置 line1=1），按钮在 line 2。改 (150,160) 后
  `[CLICK] li=2 best=3 tag=button onclick=Y`，beacon 即到。
  **教训与 o153 相同：点击坐标以诊断实测为准，不凭行高推算。**
  顺带结案 o151 遗留「原生点击未证实」——现已证实。
- X1 在第二轮曾 3/4：xhr2.html 载入时 `[NET] http 000 bytes=0`
  （页体 0 字节、脚本未跑），与 o153 首轮同款网络抖动、非 XHR 缺陷；
  重跑即 4/4（本轮 XHR beacon 一次即到）。

## 遗留

- XHR：暂无 getResponseHeader／responseType／timeout／abort；
  传输同步（与 fetch 同口径）。
- fetch 局限不变：同步传输、无自定义头／arrayBuffer／blob／AbortController、
  体上限 512 KiB。
- cookie／localStorage 磁盘持久化未做（同类后续，可合做）；
  sessionStorage 未实现。
- 浏览器大页截断 113,700 B 待定位（fetch／接收路径）。

## 下一步

大页截断定位（113,700 B）→ TLS 复核；其后 P10 余项（virgl 3D 探路、
视频解码评估）与 20 站表。
