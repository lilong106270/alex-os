# o135：munmap 标记帧回收小项 — 收官报告（2026-11-04）

## 结论

补完。o128 起的记名未修项至此清零。munmap 的帧
循环经 proc_va_ptr 翻译，非 present 的标记页直接
被跳过：帧拖到进程退出才回收，且 stale PTE 残留。
现 munmap 先处理标记 PTE：注册帧 unmap＋释放＋
出注册表，memfd 共享帧只 unmap 不释放。验收：
probe170 20 项全过；回归 probe168 0 FAIL、o87
8/8、6b 12/12。

## 机制与改动（src/process.c，tools/patch_o135.py）

- 根因：proc_va_ptr 对非 present 叶条目回 NULL，
  帧循环 `if(!ptr) continue` 把标记页整个跳过。
  副作用有二：帧泄漏到进程退出；stale 标记 PTE
  让第二次 munmap 误判有覆盖而返回成功（coverage
  检查把 bit9 算覆盖），并对已释放的 VA 段重跑
  lx_va_free。
- 改动只在 munmap 的帧循环顶部：lx_pte_of（纯走表、
  不分配，逐页调用安全）见标记条目即按现有
  present 分支逐行镜像处理——注册帧：lx_unmap_page
  ＋pmm_free_frames＋注册表剔除＋fr_freed 计数；
  在 memfd 共享记录内：只 unmap 不释放（槽帧属
  memfd，另有映射者）。
- 不动：存活标记页的 mprotect 恢复、o134 的投递前
  弹槽与 LX_SIGDEPTH 16。无新 double-free 风险：
  fork 的 lx_copy_table 跳过非 present 条目，标记帧
  从不与子进程共享。

## 验收：probe170（tools/probe170.c＋qemu_o135_test.py）

20 项全过：匿名双 munmap（第二次回 ENOMEM）、
部分 unmap 后剩余页 mprotect 恢复读值正常、300 轮
64 页标记 churn＋大页触摸、文件背景双 munmap
ENOMEM 与文件内容无损、memfd SHARED 在 munmap
后重映射内容不变（槽帧未被误 free）、存活标记页
恢复对照。p170 已加入造盘探针钩子。
注：帧回收本身无用户态计数接口可直接观测；
黑盒证据是 PTE 已清（二次 munmap 回 ENOMEM），
帧释放与注册表剔除与 present 分支逐行同款，代码
层可审。注册表上限现为 262144，耗尽式探针已不
可行，故未采用。

## 本步探针自纠两则

1. 首版 churn-big-touch 向 PROT_READ 页写数据，
   无 handler 直接被杀（串口定罪）；改为读触摸。
2. T 宏把条件算两遍，带副作用的 munmap 被调两次，
   第二次回 ENOMEM 致计数器虚增 5（打印仍是第一
   次的 PASS）；宏改为单次求值后 DONE fails=0。
   同款宏在 probe168/169 里条件无副作用或幂等，
   结论不受影响。
