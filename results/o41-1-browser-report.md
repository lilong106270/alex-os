# O41-1 — 浏览器升级一期：真实网页内容层

日期：2026-10-24。验收：QEMU o41 **13/13**；回归 o39 7/7、probe browser 全绿。

## 背景与目标
用户指令："给浏览器升级，可适配市面上所有的网页显示，包括动态。"
路线分期（一期本报告）：内容层 → 二期 CSS+图片 → 三期 JavaScript+DOM。
一期目标：真实站点的内容页能完整抓下来、正确解码、可读渲染。

## 交付
- **抓取**：页缓冲 16KiB → 512KiB；HTTP 改走流式 net_http_get_cb（不再受
  16KiB 接收缓冲限制）；HTTPS 内部缓冲同步扩到 512KiB；浏览器层跟随
  301/302/303/307/308 重定向（≤6 跳，相对/绝对/协议相对 Location 均可）；
  net 层新增 last status / Location / charset 捕获与 Accept-Language 请求头。
- **解码**：UTF-8 原生渲染（控制台已有 UTF-8→CJK 字形管线，旧版却把非
  ASCII 全替成 '?'）；GBK/GB2312/GB18030 与 Big5 经生成码表（各 24,066 项，
  python codec 生成）转 UTF-8，charset 来源支持 HTTP 头与 <meta>。
- **排版**：显示宽度感知换行（CJK=2 列、ASCII/2 字节序列=1 列），硬拆长词
  不切断 UTF-8 序列；显示列表 240 行×104 字节 → 2048 行×208 字节，链接
  96、段 1024；链接命中/下划线按像素宽度计算（中文行也对齐）。
- **HTML**：实体全面化（数字十进制/十六进制＋约 70 个命名实体）；新增
  pre（逐字保留）、blockquote 缩进、td/th 分隔符、input/textarea/select
  文本控件、img 显示 alt 并记录 imgrefs（src+行号，二期图片用）、
  video/audio/iframe 占位、form/section 等块级断行；注释正确跳过。
- 本轮修掉的自写 bug：layout 的 <head> 跳过把 <title> 捕获一并吞掉
  （head 不再整段跳过，meta/link 本就惰性）。

## 验收实况（o41，本地夹具服务器 10.0.2.2:8124）
UTF-8 中文页：状态 200、标题与正文中文完整渲染（截图人工核验）；
GBK 页（仅 meta 声明）：标题转码为 UTF-8 中文正确；Big5 繁体页同；
302 重定向跟随并落在目标页；71,564 字节大页全量载入、滚到底部末链
可见；实体页的数字实体链接（中文 ENT LINK）渲染；表格/表单页正常。

## 诚实边界
- 尚无 CSS：页面按文档流纯文本排版（无颜色/字号/多栏/浮动），新闻站
  能读但不"像"原页——二期处理。
- 尚无图片（仅 alt 文本与引用记录）与 JavaScript（三期）：动态站点的
  JS 渲染内容目前看不到，noscript/服务端渲染内容可见。
- charset 仅 GBK 系与 Big5；Shift_JIS/EUC-KR 未做。gzip 未做（请求不声明
  Accept-Encoding，正规服务器回未压缩）。表单只显示不提交；Cookie 未做。
- 验收为本地夹具；真实外网站点（经 WireGuard/Geph 出口）的端到端浏览
  未在本期单独验，网络栈与 O33/O39 的真实 TLS 互通已在往期证明。
