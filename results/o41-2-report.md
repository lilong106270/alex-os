# O41-2 浏览器二期：CSS 子集 + 图片（2026-10-24 收官）

验收：QEMU **o42 15/15**；回归 o41 13/13、o39 7/7、probe browser 6/6 全绿。o42 已并入 regress_o36.sh。

## 做了什么
- **图片解码器 `src/img.c`**（全新）：PNG（全色彩类型/全滤波/自写 zlib inflate）、GIF（LZW/透明/隔行）、JPEG 基线（4:4:4/4:2:2/4:2:0/灰度，浮点 IDCT）。宿主机差分测试对 PIL：PNG/GIF 逐像素精确，JPEG 平滑图 maxdiff≤5。
- **CSS 引擎**（browser.c 内）：`<style>` 块 + `<link rel=stylesheet>` 外部表（流式抓取、64KB 池）；选择器 tag/.class/#id；声明 color/background/font-weight/font-size/text-align/display:none/margin/padding-left；命名色 35 种 + #rgb/#rrggbb/rgb()；级联 UA < tag < class < id < 内联。
- **布局/渲染重写**：流式布局产出行盒（行背景、对齐、字号倍率、逐段颜色/粗体/链接、图片行）；渲染器自绘字形游程填充（粗体双画、scale-2 放大、链接下划线、图片最近邻采样+透明露底）。
- 段落间距回到一期节奏（块间一个空行）；起始页恢复原文案与三条链接、file:// 支持、HTTPS 状态文案（TOFU/已验证）。

## 踩过的坑（均已修）
- 大局部数组触发 __chkstk 未定义 → 改 static（代码库既有纪律）。
- 闭合标签先弹栈再刷行 → 行级样式（字号/对齐/背景）丢失；改为先刷行后弹栈。
- 块开启无条件刷行 → 段落间堆出两个空行且起始页链接错位；改为"有内容才刷行"。
- 测试侧：截图须等三张图抓完；文本带合并改按行距判定。

## 诚实边界
- CSS：无盒模型宽度/浮动/定位/flex/grid，class 复合选择器只取其一，图片不支持 PNG 隔行与渐进 JPEG，GIF 只取首帧。
- 布局仍是流式（无 DOM 树）——三期 QuickJS 的 DOM 绑定以"按 id 补丁重排"方式实现（见 O41-3 计划）。
