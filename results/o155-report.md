# o155 — localStorage（o150 缺口修复序第 3 项）

**日期**：2026-11-07
**状态**：✅ 收官（验收 4/4 PASS：boot＋L1＋L2＋L3，零 fault）
**构建**：`BOOTX64.EFI` sha256 `1612e2120bf66c77012ebc46c213f424f6b9987b2ae24f8e9063525be5560170`
**证据**：`results/o155-serial.log`（52,702 B）

## 目标

o150 审计定案：`localStorage` 未定义（`ReferenceError: 'localStorage' is not defined`），
页面无法在本地存取数据。o155 补齐：`setItem`／`getItem`／`removeItem`／`clear`／
`key`／`length`，按 origin（scheme://host[:port]）隔离，会话内跨页持久。

## 实现（src/jsdom.c）

### 存储（MAXLS 32）
- `ls_entry_t{origin[96], key[64], value[256]}`；`g_ls[]`＋`g_nls`。
- 纯静态 C 数组，不随 jsdom_reset／begin_page 释放——跨页持久的载体。
- `ls_origin()` 用现成 `url_part()` 取 protocol＋host 拼 origin（`about:start`
  等无 scheme 页 origin 即自身）。
- 满 32 条时先淘汰同 origin 最旧一条，否则淘汰全局最旧一条。
- 本地字符串助手 `ls_streq`／`ls_copy`（与 o154 的 ck_* 同理，jsdom.c 无现成可用）。

### JS 绑定（QuickJS）
- 方法（`JS_CFUNC_DEF`）：`setItem(key, value)`（参数经 JS_ToCString 转字符串，
  符合"值一律存字符串"语义）、`getItem`（缺失回 `JS_NULL`）、`removeItem`、
  `clear`（只清当前 origin）、`key(index)`（越界回 `JS_NULL`）。
- `length` 用 `JS_CGETSET_DEF` 的 getter（setter 为现成 `el_noop_set`）。
- `jsdom_begin_page` 内在 `location` 之后注册全局 `localStorage`
 （`JS_NewObject`＋`JS_SetPropertyFunctionList`＋`JS_SetPropertyStr`，与
  document／location 同式）。

## 验收（tools/qemu_o155_test.py，新建；状态目录 o155-state）

测试站沿用 o150 的 `~/workspace/.scratch-o61/o150-site/server.py`（:18099），
新增两页（不影响既有测试）：
- `/ls-read.html`：只 getItem('o150')，beacon `test=lsread`（跨页持久）。
- `/ls-ops.html`：clear 后 set a/b、量 length、remove a、再量 length、getItem(a)、
  key(0)，beacon `test=lsops`（操作全集）。

| 检查 | 结果 |
|---|---|
| boot READY | ✅ |
| L1：/ls.html 同页 setItem＋getItem 往返 | ✅ `BEACON test=ls result=pass` |
| L2：/ls-read.html 新页读到 L1 的值（跨页持久） | ✅ `BEACON test=lsread result=pass` |
| L3：/ls-ops.html（clear／length 2→1／remove 后 getItem null／key(0)='b'） | ✅ `BEACON test=lsops result=pass` |

### 无回归
- FAULT（0x0D 族／bad-faddr／park-offstack）计数 0。
- `[STK] hwm tid1=0x90F8`：比 o154 的 0x42D0 高（localStorage 的 JS→C 调用链
  加深了栈），仍远低于 192 KiB 线程栈，o151 栈修复无回退。
- o153 表单／o154 cookie 未重验（本步未动 net.c 与 browser.c 提交路径；
  P10 收官回归覆盖）。

## 遗留与下一步
- **磁盘持久化未做**：localStorage 只在内存、随浏览器进程生死；与 cookie 的
  落盘是同一类后续小步（可合做：/COOKIE＋/LS 文件、启动加载），待排期。
- sessionStorage 未实现（与 localStorage 同机制、按标签页隔离，待排期）。
- o150 缺口修复序下一项：**fetch／XHR（o156）**；其后 JS DOM 事件 → 大页截断定位
  （113,700 B）→ TLS 复核。
- 20 站表仍待补（浏览器修复序推进后）。
