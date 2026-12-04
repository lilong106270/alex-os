# O41-3 报告：JavaScript + DOM（QuickJS 移植）

日期：2026-10-24
范围：用户 2026-10-24 07:37 指令「浏览器适配市面上所有网页包括动态」的第三期；
路线为用户 08:59 拍板的「外壳自研 + JS 套 QuickJS」。

## 3a 引擎移植（o43 冒烟 13/13）

- QuickJS 2024-01-13 源码 vendoring 进内核（quickjs.c / cutils / libregexp /
  libunicode / libbf + 许可证），唯一源码补丁为关闭 CONFIG_ATOMICS
  （单线程嵌入、无 OS 线程）。构建开 CONFIG_BIGNUM（BigInt/BigFloat）。
- `src/qjsinc/` 垫片头 + `src/qjs_shim.c`：malloc 家族包 kmalloc、
  snprintf/printf 到串口、time（RTC, UTC)、errno、128 位除法助手、
  `__chkstk`（写入 isr.S)、musl libm 子集 56 文件移植到 `src/qjsm/`
  （宿主机差分 124,056 次对比 bad=0)。
- 浮点格式化/解析改走 libbf 精确十进制转换：strtod = bf_atof +
  bf_get_float64(BF_RNDN)；%e/%f/%g = bf_ftoa(FIXED|FORCE_EXP / FRAC)；
  fesetround/fegetround 做真实现（存模式 + MXCSR/x87 舍入位），满足
  QuickJS CONFIG_PRINTF_RNDN 的 dtoa 往返校验。(2.5).toFixed(0)="2"、
  Math.pow(2,0.5).toFixed(6)="1.414214" 均正确。
- SELFIMG_CAP 4MiB → 8MiB（EFI 涨至约 4.6MB）。

### 顺带修复的两个既有 bug（超出浏览器范围）

1. **内核 kmalloc 潜伏堆损坏**（`src/memory.c`)：split 分支切分空闲块时
   漏写 `b->size = need`，被切块释放时按原大尺寸入账，释放范围覆盖邻居
   存活块 → 后续分配与存活块重叠。此前分配不密集未暴露，被 QuickJS 数千
   次 alloc/free 引爆（js_new_shape 的 104B 块压住空串 atom 结构体）。
   修复后引擎全链路跑通。本报告的全量回归即为该修复的复验。
2. **GBK/Big5 转码索引多减 1**（`src/browser.c` prepare_doc):两张码表
   按 (lead-0x81)*191 + (trail-0x40) 排布（含 0x7F 槽），旧公式对
   trail>0x7F 再减 1，导致大半汉字错位一格（「中文标题」解成无关汉字）。
   与 Python gbk/big5 编解码全表对拍（GBK 21,791 条全对、Big5 解码方向
   0 差异）后修正公式与表头注释。o41 的 GBK_TITLE/BIG5_TITLE 自此恢复。
3. **长页面段表耗尽丢链接**（`src/browser.c`，O41-2 引入）:line_append
   给每个词都分配一个样式段，MAXSEG=1024 在约 45 段普通文本后耗尽，
   此后文本无色无链接（渲染只画有段的区段）——71KB 大页尾部的链接
   因此不可见（o41 BIG_END_LINK)。修复：渲染加整行默认色基底遍，
   段只作「链接/显式颜色/粗体」的覆盖层，普通词不再占段。

## 3b DOM 绑定（o43 动态页 13 项，全套 26/26）

架构：不建完整 DOM 树。layout() 解析时登记元素注册表（tag/id/class/
onclick/行范围/文本/计算样式，上限 96）；脚本（外链 + 行内，按文档序）
在布局后执行；JS 写入进补丁表（按 id 键，无 id 元素按布局代次+下标），
下一次 layout 在元素开启处应用补丁（样式合并、文本替换、HTML 片段
递归重解析、display 显隐），实现「改写 → 重排 → 上屏」。

绑定面（src/jsdom.c + browser.c DOM API):
- document: getElementById / querySelector / querySelectorAll（单个
  tag/.class/#id 选择器）/ title 读写 / body / documentElement。
- 元素：textContent、innerHTML（片段重解析，上限深度 3)、id、className、
  tagName、getAttribute/setAttribute(id/class/onclick)、style 直写属性
  (color/backgroundColor/display/fontSize/fontWeight/textAlign)、
  addEventListener('click')、removeEventListener、onclick 属性与属性
  处理器（this = 元素，event.target/preventDefault 可用）。
- 全局：console.log/info/warn/error、print、navigator.userAgent、
  location.href 读/写（延迟导航，链深上限）、location.reload/assign、
  setTimeout/setInterval/clearTimeout/clearInterval（下限 10ms)。
- 定时器泵：browser_render 每次绘制时泵 + desktop_tick 心跳线程每
  ~500ms 调 browser_tick（浏览器窗口空闲时定时器也能触发）。
- 元素 JS 对象跨重排按 id 重新解析（补丁重排后下标会变，id 稳定）。

验收（tools/qemu_o43_test.py 动态夹具）:lib.js 外链执行且读到
document.title；行内脚本改 #msg 文本并读回 after；#hd 样式由 CSS 红
覆盖为 #00ff00 并像素验绿；querySelector('#msg').tagName=P、
querySelectorAll('p').length=2;setTimeout 400ms 改字 + 恢复显示，
截图行带由 3 增至 4；计数器按钮经真实鼠标路径点两次，onclick 触发、
textContent 变 count: 1 / count: 2 且按钮区域像素确有重绘。

## 诚实边界

- 布局仍是流式排版，无盒模型/浮动/flex/grid，脚本改的是内容与
  行内样式，不是任意盒子几何；querySelector 只支持单个简单选择器。
- display:none 元素的子树不登记（其后代 id 查不到）；隐藏元素的
  textContent 读回为空（子内容未解析）。
- innerHTML 读回返回文本内容（非源码）;createElement/appendChild
  等增删节点未做（补丁模型只能改写既有元素）。
- 定时器精度受访客机 tick 与心跳泵频率限制（约 500ms 量级）。
  注：browser_tick 必须放在 desktop_tick 最前面——排在 bt_poll/
  wifi_poll 之后时，心跳线程预算被两者的硬件等待吃掉，空闲页的
  定时器曾拖到首次点击才触发；前置后 o43 连跑 3 次全过。
- 事件只有 click；表单提交、Cookie、localStorage 属 O41-4 长尾，未做。
- QuickJS 的 JS_Eval 要求输入尾后一字节为 NUL——页面切片在 jsdom_eval
  内按需拷贝补零（本次调试定位点，勿再忘）。

## 回归（2026-10-24，results/o36-regression.log）

全量套件分三段跑完（中途三次被平台重启打断，均从断点续跑、
同一日志追加、无截断）：

- 初始段：persistence / install / power / o2–o7，rc=0。
- 尾段 1（o8–o21)：除 o13d（10/11）、o14（11/12）、o18（6/12）
  外全部 rc=0；三项均为开机标记串口行被并发写吞的已知假阴性，
  单独复跑分别为 11/11、12/12、12/12 全过，裁定为抖动非退化。
- 尾段 2（o22–o42)：全部 rc=0。
- 尾段 3（o22–o43＋host＋host-bt/wifi/imap/tls/dot11/ime＋
  probe boot/ls/write/nav/web/persist)：38 个 rc=0、零失败，
  其中 o41 13/13、o42 15/15、o43 26/26。

结论：kmalloc 修复、GBK/Big5 公式修复、段表修复在全系统范围
内无退化；O41-3（三期）正式收官。浏览器线至此：内容层（1 期）
＋CSS/图片（2 期）＋JS/DOM（3 期）全部完成。
