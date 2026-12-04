# O63 报告 — 安卓路线 A-6：ld.config 命名空间（里程碑 O59）

**结论：o63 验收 7/7 PASS（2026-10-26，首跑过）。** 自 o59 起每个 bionic 进程
启动必打的 `failed to find generated linker configuration from
"/linkerconfig/ld.config.txt"` 警告彻底消失，库解析改走显式配置，行为不变。

## 方案

tools/ld.config.txt（随仓库维护的配置文件）经 make_android_disk.py 的
ANDROID_DISK_LD=1 模式放入 Android 盘 /linkerconfig/ld.config.txt：

```
dir.system = /system/bin
dir.apex = /apex
[system]
additional.namespaces = runtime
namespace.default.search.paths = /system/lib64
namespace.default.permitted.paths = /system:/apex
namespace.runtime.search.paths = /apex/com.android.runtime/lib64/bionic
namespace.runtime.links = default (libc/libdl/libm)
```

即把此前回退逻辑的隐含行为（一切从 /system/lib64 解析）显式化，再给 APEX
运行时一个独立命名空间。验收（tools/qemu_o63_test.py，盘同时含 A-5 属性区）：
toybox echo 正常、**串口无配置警告**、交互 sh 算出 A6-SH-42、exit 0。
另以 ANDROID_DISK_LD=1 复跑 o62：4/4，属性与配置共存无碍。

## 边界

- 只建模当前程序面用到的两个命名空间（default/runtime）；真实设备的
  sphal/vndk/art/conscrypt 等命名空间按需再加（APK 运行时阶段）。
- /vendor、/product 分区目录未铺；vendor 程序若出现需补 [vendor] 节。
