# O62 报告 — 安卓路线 A-5：__system_properties 属性区（里程碑 O58）

**结论：o62 验收 4/4 PASS（2026-10-26）。** 真 getprop（redroid 镜像 toolbox 分发）
在 Alex OS 里读出我们发布的属性：单键查询 `ro.product.model` →
`Alex OS Android Layer`；全量转储 14 条齐全（`[ro.build.version.sdk]: [33]`、
`[persist.sys.timezone]: [Asia/Shanghai]` 等）。证据 results/o62-serial.log。

## 方案

宿主生成器 tools/make_prop_area.py 按 bionic 的 prop_area 二进制格式造一张
只读属性表（14 条：ro.build.version.sdk=33 / release=13、ro.product.*、
ro.debuggable=1 等），make_android_disk.py 在 ANDROID_DISK_PROPS=1 时把它作为
普通文件放进 Android 盘的 /dev/__properties__，并把 toolbox 以 getprop 之名
放入 /system/bin。内核侧唯一改动：lx 的 stat 属主由 1000 改报 root（0/0）。

## 三道坎（全部靠读 AOSP android13-release 源码原件定案，非猜测）

1. **走哪条路**：SystemProperties::Init 先 stat 目标：是目录→Serialized/Split，
   是文件→ContextsPreSplit（单区 map_prop_area）。我们的 /dev/__properties__
   是文件 → PreSplit，路径正确（内核探针实证：每进程 stat+open 各两次、
   无 property_info 访问）。
2. **属主门**：prop_area::map_fd_ro 在 mmap 前校验 fstat：uid≠0 或 gid≠0 或
   组/他人可写 → 直接拒。我们的 stat 历来报 uid/gid=1000，于是 open 成功后
   静默放弃（探针所见"有 open、无 mmap"与此严丝合缝）。改报 root 后通过——
   这也是安卓的真实表示（系统文件皆 root 所有）。
3. **格式两处反直觉**（第一版生成器全错，宿主自查却"自洽"——教训）：
   - 全部偏移**相对 data_**（128B 头之后），不是文件基址；根节点在 data+0；
   - 兄弟 BST 的比较器 cmp_prop_name 是**先比段长、再比字典序**，不是纯字典序。
   按源码重写生成器后，宿主侧用同一算法走通 14/14，来宾一次通过。

## 回归与边界

- o59 4/4、o60 6/6 不变（stat 属主改动无副作用）。
- 属性为**静态只读快照**：没有 property_service、没有运行时 setprop，
  persist.* 不落盘；AreaSerial 恒定，__system_property_wait 不会被唤醒
  （没有写入者，语义自洽）。appcompat_override 第二属性集未做。
- Split/Serialized 方案（/property_contexts + 多上下文区）未采用：PreSplit
  单区对当前程序面足够；真 ART/多域程序若需要再升级。
