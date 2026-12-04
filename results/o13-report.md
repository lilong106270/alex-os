# O13 界面与内容优化轮（2026-10-22）

用户指令："继续像 linux 系统界面和内容优化"。四段逐项实现、逐项验收：

## A 窗口最大化
- win_t 增存档几何（rx/ry/rw/rh）与 maxed 标志；toggle_maximize 仅作用于内置窗口（环 3 窗口不参与），最大化几何为 (4, 28, 屏宽-8, 任务栏上方)。
- 标题栏新增最大化按钮（关闭/最小化左侧 18×16 盒；已最大化时画双框）；双击标题栏同样切换（同窗、≤150 tick、位移 ≤6px——TCG 下客机 tick 比主机墙钟慢约 1.5 倍，阈值按客机时间设计）；最大化时标题按下不拖动。
- Files 条目上限改为按窗口高度派生，最大化后自动多显示。
- 验收 qemu_o13_test.py 10/10（与 B 合并）。

## B 任务栏实时时钟
- 任务栏右端改为 RTC 实时日期时间（YYYY-MM-DD HH:MM:SS），wm_poll 每秒仅重绘时钟区（164px），拖动窗口时暂停以免撕裂。
- 验收含像素断言：时钟区异色像素 2432（全格式字格面积）。

## C 文件管理器导航
- files_content/files_click 共用条目映射：非根目录首行 ".."（金色），目录金字＋尾随 "/"，点目录进入、点 ".." 上行、点文件拼全路径以编辑器打开；命中后提前返回避免焦点被 Files 抢回。
- 连带修两个真问题：①vfs_count/vfs_get 只枚举根目录（Files 以前永远显示根目录，与 cwd 无关）——改走按路径的 vfs_list 并在 WM 层滤掉 "." ".." 条目；②无数据盘时 ESP 只读挂载，mkdir/write 静默失败（验收夹具补 NVMe 数据盘后通过）。
- 验收 qemu_o13c_test.py 6/6（进子目录/返回/点文件开编辑器/关编辑器）。

## D 设置窗口＋主题＋持久化
- 新增内置窗口 W_SETTINGS（枚举插入为 6，环 3 槽位顺移至 7/8，仅 desktop.c 内部引用）；桌面第 7 图标（齿轮）＋开始菜单增至 11 项（设置插在帮助后，o12b 验收坐标同步修正：Files 项 y 559→531，关机项因面板等高抵消不变）＋shell `gui settings`。
- 主题：ACCENT/TITLE_ACT 改为变量（accent_cur/title_cur），4 套预设（青 0x00c8c8/金 0x00c8a028/绿 0x0030c860/紫 0x009060e0 及各自标题色）；设置窗含主题色板与"显示秒"勾选（作用于 B 的 clock_seconds）。
- 持久化 /SYS.CFG（theme=N、seconds=N）：保存走 vfs 写路径；加载走 vfs 读路径（fs_read_file 不接受 "/SYS.CFG" 形式，直读失败——已改）。开机先挂 ESP、数据卷随后接管根目录，首次加载可能扑空：加载改为"读到才闩锁"，render_all 与 wm_poll 的 1Hz 时钟路径各重试一次，成功后整屏按新主题重绘。
- 验收 qemu_o13d_test.py：同盘两启——换金主题（标题像素实测 (110,84,16)）、关秒（时钟亮点 2432→2048）、关机、二启主题与秒设置均恢复（回归中 11/11；单独首跑 10/11，唯一红项 BOOT1_READY 为慢主机串口丢早期行，下游全过、二启同标记正常）。

## 全量回归（2026-10-22 晨）
官方持久化、install、power、O2–O10、O12、O12B、O13、O13C、O13D 共 17 套 QEMU 全 PASS；宿主机存储 6/6；探针 6 场景（boot/user/mix/pipe/guiapp/gui）全量输出 0 个 ": False"。
注：回归首轮 power 曾报失败，根因为 runner 漏传 LONGOS_QEMU_LOG_DIR 时其监视器 socket 路径超过 UNIX 108 字节上限、QEMU 未能启动；以历轮短路径方式复跑 PASS，非产品问题。
EFI 596,480B；安装镜像 results/LongOS-4.19-install.img 已刷新；全量 diff 123 文件 20,548 行（results/longos419-full.diff）；桌面图 results/longos-ui-o13.png。

## 诚实的边界
- 主题只作用于 WM 框架（desktop.c）；Browser/Store 有各自的 ACCENT 定义，不跟随主题。
- 最大化不含环 3 窗口；双击阈值 1.5s 是迁就 TCG 的宽度，真机可收紧。
- 设置仅主题＋时钟秒两项；无数据盘（只读 ESP）时设置只在本会话有效，cfg 写入静默失败。
- 中文仍只有显示没有输入法；字库仅 GB2312；开始菜单无二级菜单/Esc 关闭。
- 实体机首启仍待用户按 results/o11-field-guide.md 执行并回传。
