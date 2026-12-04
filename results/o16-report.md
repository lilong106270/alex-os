# O16 报告：拼音输入法（编辑器）（2026-10-22）

用户令："继续更新版本" → 按 O15 收官菜单第一项开工：拼音输入法。
至此 LongOS 的中文链路补完：显示（O12）→ 输入（本轮）。

## 做了什么

**1. 词库（tools/build_pinyin.py 生成 src/pinyin_dict.h）**
- 数据源：Unihan kMandarin 读音（unicode.org 官方 Unihan.zip），
  去声调、ü 记作 v；只保留字库（cjk_font.h 的 cjk_cp）覆盖的字。
- 结果：403 个无调音节、6,763 个候选字（字库中 133 个符号类字
  无读音，不入词库）；二进制数据约 17KB。
- 候选排序：内嵌高频字表（约 700 字，粗略频率序）优先，其余按
  码点——常用字落在第一页。生成时断言抽查：你=ni 好=hao 中=zhong
  国=guo 我=wo 的=de 是=shi 汉=han 语=yu 龙=long 全对。

**2. 引擎（src/ime.c）**
- ime_resolve：最长音节前缀匹配（二分查音节表）。"zhongguo"
  先解出 zhong，选字后余下 guo 自动续解——连续输入不用手动分词。
- 候选分页读取（每页 8 个）。

**3. 编辑器集成（src/editor.c）**
- Ctrl+Space 开关；开着时字母进组合串，窗口底部状态栏上方出
  候选栏：组合拼音 + 1.~8. 候选 + 页码（如 (1/6)）。
- 数字 1-8 / 空格 / 回车选字，- / = 与 PgUp/PgDn 翻页，Esc 取消，
  组合中 Backspace 改拼音。选字以 UTF-8 插入缓冲，串口留痕
  "[IME] commit U+XXXX"；状态栏显示 [IME 拼音] 标记。
- 顺带把编辑器的删除/左右移动改成 UTF-8 字符感知：退格删整字
  （不再删半个字节留下乱码），方向键按字移动。

## 验收（tools/qemu_o16_test.py，10/10 PASS，约 42 秒）

- edit /IME.TXT → 点击聚焦 → Ctrl+Space 开（[IME] on）
- 打 "ni"：候选栏像素断言（栏底色像素 +1500 以上）
- 按 1 → 你（U+4F60）；打 "hao" 空格 → 好（U+597D）
- 打 "zhongguo" 空格两次 → 中（U+4E2D）、国（U+56FD）连续分词
- 退格一次删掉整个"国"：F2 保存字节数 12 → 9 为证
- Ctrl+Space 关（[IME] off）

截图：results/longos-ime-o16.png（打 "ni" 时的候选栏）。

## 全量回归

20 套 QEMU（新增 o16）+ 宿主机 7/7 + 探针 6 场景全绿。
过程波折：首轮回归跑到第 8 套时 VM 被运行时替换（工具链丢失），
按清华源快法重装后续跑剩余 12 套 + 宿主机 + 探针；o13/o16 在
满载下各出一次 BOOT_READY 串口假阴性（其余 9/10 全过），单独
复跑均 10/10 PASS。

EFI 628,736B（词库 +21KB）；全量 diff 135 文件 / 22,676 行；
安装镜像已刷新。

## 诚实的边界

- IME 只在编辑器里可用；路径栏/查找栏、内核 shell、ush 不接
  （文件名是 8.3 ASCII，接了也用不上；文本编辑是主战场）。
- 单字候选，无词组联想（如"中国"要 zhong、guo 各选一次，
  本轮验收就是这么打的）；无用户词频学习，排序是静态高频表。
- 多音字只收 Unihan 的首选读音（如"行"只在 xing 下，hang 找不到）。
- 编辑器的行列显示仍按字节近似：含中文的行光标列与横向滚动
  位置会有偏差（渲染正确、定位近似）；组合串上限 30 字母。
- 声调不输、全拼 only，无简拼/双拼。

## 产物

- 报告：results/o16-report.md；截图：results/longos-ime-o16.png
- 回归日志：results/o16-regression.log
- 介质：results/LongOS-4.19-install.img（已刷新）；diff：results/longos419-full.diff
- 代码：src/ime.c/.h、src/pinyin_dict.h、src/editor.c、
  tools/build_pinyin.py、tools/qemu_o16_test.py
