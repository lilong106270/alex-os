# o172 收官报告 — 选择器补全 ＋ var() ＋ @media ＋ 容量扩容

日期：2026-11-08（P11 浏览器主线，布局段第 5 步；o167 分步序）
裁决：**验收 68/68 PASS（run12 干净整轮）＋门禁四套全过**（o153 3/3、o157 4/4、o163 9/9、o164 12/12），四套＋验收串口零 FAULT/SFRAME/park-offstack/halting。
终版构建：`e52e9982be510b47bfebf5c541e72a83031724fe8f820bba3f596da35178bdea`（BOOTX64.EFI 5,473,280 B）。相对 usb_diag 门控构建 3b06b51a… 的差异仅 src/browser.c 的 :not 修复＋删调试行；usb_diag 门控（USB_DIAG_OVERLAY 0）已包含在本构建内。

## 1. 本步范围（o167 定版口径）

- 组合子四族：后代、子 `>`、相邻 `+`、通用兄弟 `~`，沿盒树祖先链/兄弟链真匹配。
- 复合选择器：多 class 链、tag#id 等组合，specificity 逐项累加（id 100 / class 10 / tag 1），级联按 (specificity, 源序) 全局排序。
- 属性选择器七算子：`[attr]`、`=`、`~=`、`|=`、`^=`、`$=`、`*=`。
- 结构性伪类：:first-child/:last-child/:nth-child(an+b)/:first-of-type/:last-of-type/:nth-of-type/:nth-last-*/:empty/:root/:not(简单选择器)。
- 动态伪类（:hover 等）：**只记账不生效**（[SEL] dyn-part 计数），不假装。
- var()：--name 自定义属性沿盒树继承；var(--name) / var(--name, fallback)；未定义无 fallback 则声明无效；嵌套/循环深度守卫 8，超限记账（varbad/varcyc）。
- @media 基础：min/max-width 类特性按视口宽（基准＝根内容宽，验收实测 784）过滤；screen/all 启用；print 等类型跳过记账（medtype）；未知特性整块跳过＋记账（medunk）。
- @import：原位拉取合并（imp_fetch 缓冲），拉不到记账（impmiss）。
- 容量：MAXEL 96→1024（browser.c:457）、MAXPATCH 48→256（browser.c:484）、jsdom MAXELC 同步 1024（jsdom.c:205）。

## 2. 实现要点

- 选择器引擎重写：ssel_t（kind/op/name/val/na/nb/sub）×SEL_MAXSS 6 组 scomp_t（SEL_MAXCOMP 4 段、comb 记组合子）；sel_parse_complex 解析、ss_match/comp_match/sel_match_chain 右向左匹配（祖先链＋兄弟上下文骑在元素解析期 ctx 内）。
- 解析期上下文：ctxstk[40]/famstk 与元素栈 1:1 镜像（sdat 采集属性、cix/tix/nsib/ntib/empty 字段），pop 时按 g_fixup_needed 门控做 ctx_fixup_last/ctx_fixup_types（:last-* / of-type 计数收尾修正）。
- 级联改链式签名 style_for/cascade_pass/apply_raw/ctx_build_cust；计数器重置点从 layout() 移到 css_parse_block（修过一轮真 bug：跨页计数污染）。
- var() 延后求值：pd_raw 存声明原文、用时展开，避免解析期顺序依赖。
- JS 侧 querySelector 的 sel_match 改走共享引擎，与 CSS 级联同一套匹配语义。
- 串口诊断：[SEL] 计数行（desc/child/adj/sib/attr/pseudo/dyn-part/notx-part/bad/elover/var/varfb/varbad/varcyc/medon/medoff/medtype/medunk/imp/impmiss）＋[EL] 元素转储，供验收逐项对数。

## 3. 两个功能 bug 的定案

### 3.1 :empty 永不命中（run5/run7 的 #mt FAIL）

原实现把非自闭合标签一律 force-clear empty 标志，:empty 对任何元素都不命中。修复落在 sdat/ctx 侧：元素记录 empty 初值 true（browser.c:2392），收尾按 `d.empty = er->text[0] == 0` 定值（:2563），子元素/文本出现时对父 ctx 与 famstk 顶置 empty=false（:2581-2588）。run12 实证：#mt（`<div id="mt"></div>`）bg=7829367（0x777777）✔，#nm（非空对照）bg 保持缺省 ✔。

### 3.2 :not() 永不命中（run5/run7 的 #n1 FAIL，本步续跑定案）

根因在 sel_parse_complex 解析 :not 时的槽位别名错误：调用 ss_parse_one 时 `ss == &comp->ss[comp->nss]`，该槽正是给 :not 条目本身预留的；PS_NOT 分支原以 `int slot = comp->nss` 把内层选择器写进**同一槽**——内层条目覆盖了 :not 条目本身，随后 `ss->op = PS_NOT; ss->sub = slot + 1` 落在一
...[truncated 2705 chars]