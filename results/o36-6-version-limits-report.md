# O36-6 内核版本推进 + 进程/线程上限 + 全量回归 —— 已收官（2026-10-23）

## 版本与上限
- LONGOS_VERSION 6.8 → **6.9**（version.h 单点；同日系统改名 Alex OS，见下）。
- 线程表 MAXT 8 → **32**（sched.c，定义驱动全表扫描）；进程表 MAXPROCS 8 → **16**（process.c）。
- 验收 qemu_o36f_test.py 6/6：版本行实证、内核 shell `spawntest` 一次并发 20 个内核线程全数完成回执（made=20 done=20，旧上限第 9 个即失败）、storagetest/HPET 时钟/关机全过。spawntest 保留为常驻诊断命令。

## 全量回归（results/o36-regression.log）
- regress_o36.sh：49 个 QEMU 套件（o35 全套 + o36/o36b/o36c/o36d/o36e/o36f/o38/o39/o40）+ 宿主组（storage/WAL/VFS + bt/wifi/imap/tls/dot11/ime）+ 6 探针。
- 结果：**49/49 rc=0、探针 6/6、宿主全 PASS**。全日志唯一 ": False" 是 o19 首跑的 BOOT_READY 串口行被并发写吞（同启动功能检查全过），单独复跑 rc=0，裁定已知假阴性。
- 中途两次 VM 换代中断，按断点续跑纪律（尾段脚本只追加同一日志、不清零）拼完。
- 真问题一件（已修）：O40 把 ath5k_poll 钩进 wifi.c 后，宿主 wifi 测试缺桩链接失败（内核不受影响）；已按该测试文件既有打桩模式补 ath5k_poll 空桩，单独复跑 WIFI HOST TEST: PASS。

## 改名 Alex OS 的落地验证
- 源码改名（LONGOS_NAME="Alex OS" 单点真源，含 uname/顶栏/浏览器页/UA/分区名/卷标/OEM）在回归进行期间只改源码不动二进制；回归收官后重构建（EFI 818,688 B），o36f 断言更新为 [ACCEPTANCE] Alex OS 6.9 并 6/6 通过，验证子集 persistence/install/o12 亦全 PASS（o12 像素检查对新名无碍）。
- 安装镜像刷新：results/AlexOS-6.9-install.img（136,314,880 B，取自安装测试产出的已装盘镜像）；全量 diff 刷新为 38,901 行。

## O36 总收官（除 O36-7 打印机为独立追加站）
O36-1 virtio-rng、O36-2 e1000e、O36-3 AC97、O36-4 virtio-gpu、O36-5 HPET+MSI-X、O36-6 版本/上限/回归——全部 QEMU 实证收官。O36-7 打印机按既定方案（LPT → IPP/PWG Raster → 9100/PCL → USB 打印机类）随后展开；O37 界面扁平化排在其后。
