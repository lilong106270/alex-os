# o154 — cookie 持久化（o150 缺口修复序第 2 项）

**日期**：2026-11-07
**状态**：✅ 收官（验收 4/4 PASS：boot＋C1＋C2＋C3，零 fault）
**构建**：`BOOTX64.EFI` sha256 `65aaad3167c2086b0aa9ff3a276c0e062346474a364bb386272023f4588e2bf6`
**证据**：`results/o154-serial.log`（94,755 B）

## 目标

o150 审计与 o151 复验定案：浏览器无 cookie jar——`/cookie-set` 返回
`Set-Cookie: o150=hello; Path=/` 后，`/cookie-echo` 收不到 Cookie 头，
登录类流程走不通。o154 补齐：内存 jar＋Set-Cookie 入站解析＋出站 Cookie 头，
cookie 在同会话内跨导航持久。

## 实现（全部在 src/net.c）

### Jar（MAXCOOKIE 32）
- `cookie_t{host[64], path[64], name[32], value[64]}`；`g_cookies[]`＋`g_ncookies`。
- `net_cookie_store(host, path, name, value)`：同 host＋path＋name 替换旧值；
  空值＝删除；满 32 条时淘汰最旧（index 0）。
- `net_cookie_header(host, path, out, cap)`：拼 `Cookie: n1=v1; n2=v2`；
  匹配规则＝host 精确相等＋cookie path 是请求 path 的前缀。
- 本地字符串助手 `ck_streq`／`ck_copy`（net.c 原无 strcmp/scopy 可用；
  scopy 是 accounts.c 的 static，不可跨文件）。

### 入站：Set-Cookie 解析
- `http_scan_set_cookie(h, hlen, host, path)`：在 http_drain 解析响应头时，
  与 http_scan_location／charset 并列调用；逐行找 `set-cookie:`（大小写不敏感、
  行首），取首个 `=` 前为 name、其后到 `;` 为 value，扫 `Path=` 属性（默认 `/`），
  存入 jar 并打 `[NET] cookie store <name>=<value> path=<path>`。
- 多个 Set-Cookie 头逐个处理；Domain／Expires／Max-Age 暂忽略（同站会话 cookie；
  见遗留）。

### 出站：Cookie 头
- `net_http_req_cb` 建请求时，Host 行之后、User-Agent 之前插入 Cookie 头；
  每请求打一行 `[NET] cookie send host=<h> path=<p> n=<jar 数> cl=<头长> [Cookie: ...]` 诊断。
- `http_drain_t` 加 `req_host`／`req_path`，供 drain 内的 Set-Cookie 扫描定作用域。
- 重定向（fetch_url 的 hop 循环）每跳都走 net_http_get_cb→net_http_req_cb，
  故 302 后的请求自动带 cookie，无需浏览器层改动。

## 首轮未命中与根因（实锤，非推测）

首轮 C1 失败：jar 已存（`[NET] cookie store o150=hello path=/`），
但重定向请求未带 Cookie，服务器 `COOKIE-ECHO present=False`。
`[NET] cookie send` 诊断给出真相：第二跳 `path=` 为空、n=1、cl=0——
**请求构造循环 `while (*path ...) req[rn++] = *path++;` 把 `path` 指针一路
推进到字符串末尾**，Cookie 代码读到的是已被消费完的空串，前缀检查
（cookie path "/" 长 1 ＞ 请求 path "" 长 0）直接跳过。
修复：`const char *req_path = p;` 在建请求前另存一份，Cookie 发送与 drain
定作用域均改用 req_path。教训：**凡是指针推进式拷贝循环，用到的指针事后
即为空——后续要用必须先另存**（与 o104 的"按当前用量定上限"同族的
"指针被消费"类地雷）。

## 验收（tools/qemu_o154_test.py，新建；状态目录 o154-state）

测试站沿用 o150 的 `~/workspace/.scratch-o61/o150-site/server.py`（:18099）。

| 检查 | 结果 |
|---|---|
| boot READY | ✅ |
| C1：/cookie-set（302→/cookie-echo），cookie 随重定向发出 | ✅ `COOKIE-ECHO present=True` |
| C2：直接再访 /cookie-echo，jar 跨导航持久 | ✅ `COOKIE-ECHO present=True` |
| C3：串口见 `[NET] cookie store o150=hello path=/` | ✅ |

串口实证：
```
[NET] cookie send host=10.0.2.2 path=/cookie-set n=00000000 cl=00000000
[NET] cookie store o150=hello path=/
[NET] cookie send host=10.0.2.2 path=/cookie-echo n=00000001 cl=00000012 Cookie: o150=hello
[NET] cookie send host=10.0.2.2 path=/cookie-echo n=00000001 cl=00000012 Cookie: o150=hello
```
服务器 requests.log：
```
GET /cookie-set
GET /cookie-echo
COOKIE-ECHO present=True
GET /cookie-echo
COOKIE-ECHO present=True
```

### 无回归
- FAULT（0x0D 族／bad-faddr／park-offstack）计数 0。
- `[STK] hwm tid1=0x42D0`，o151 栈修复无回退。
- o153 表单提交未重验（本步未动 browser.c 提交路径；P10 收官回归覆盖）。

## 遗留与下一步
- **磁盘持久化未做**：jar 只在内存、随浏览器进程生死；关浏览器／重启即丢。
  落盘（/COOKIE 文件、启动加载）是明确的后续小步，待排期。
- Domain 属性、Expires／Max-Age 过期淘汰暂未实现（同站会话场景够用；
  跨子域与过期是后续补项）。
- o150 缺口修复序下一项：**localStorage（o155）**；其后 fetch/XHR → JS DOM 事件 →
  大页截断定位（113,700 B）→ TLS 复核。
- 20 站表仍待补（浏览器修复序推进后）。
