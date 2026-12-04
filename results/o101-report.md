# o101 — 双低地址 lx 进程互扰复检（P5 第一步，O96）

日期：2026-11-01。验收：tools/qemu_o101_test.py，9/9 PASS 两轮（14:51、14:53），
回归链 21 项全绿（2026-11-01 17:38，含 o102 合并链）。

## 背景

2026-10-24 挂账：两个低地址（经典 0x400000 布局）lx 进程同时存活时互相
干扰栈映射——内核侧回填读回正确、用户态读到垃圾；单进程全对。当时结论
"多进程 lx 场景未过关，Geph 单进程不受影响；动 clone/多进程前先修页表
共享层"，列为 P5 硬化第一笔账。P2/P3 期间多进程语料（shell 管道、git、
dpkg、nginx 主从）已大量双进程运行未见复现，需要一个定案复检。

## 侦察

先读码排假设：
- staging 页表污染说排除：paging_cr3() 返回 paging.c 保存的 cr3_phys
  （开机自建、仅 slot 0 身份区＋slot 384 PCI 洞），exec 拷贝 kpml4 从它
  出发，slots 253/254 恒空，不存在进程间污染通道。
- 懒预留页物化（fault_dispatch）走 per-proc 的 lx_rsv 表，无跨进程别名。
- brk 逐页 proc_new_frame＋map_user 新帧，无共享帧池复用。

## 探针

tools/mp101.c（musl 静态 ET_EXEC，入口 0x401164）＋tools/probe108.sh：
- worker 模式：32KiB 栈缓冲＋64KiB .bss＋1MiB 堆各填种子图案，每 100ms
  全量复验，共 30 轮（≈3s），串扰即打 BADSTACK/BADBSS/BADHEAP＋轮次。
- 双实例并发：种子 0x21 与 0x99 两 worker 同时跑（同一二进制、同一虚拟
  布局、低地址带重叠）。
- fork 模式：父（0x11）fork 子（0x77），COW 语义下互写互验，输出
  FORKVERDICT parent/child 错误计数。

## 结果

两轮均 9/9：双并发零串扰（无 BAD* 标记，两侧 VERDICT bad=0），fork 模式
parent=0 child=0，无三重故障。

## 结论（如实口径）

该缺陷在当前树上**复现不出**。最可能的解释（推断，非实证）：其后落地的
两项修复顺带治愈——A-7 fork 页表深拷贝的 PG_U 规则（无 PG_U 条目原样
共享、不再深拷贝内核子树）与 execve 逐镜像重置地址空间；另有 fs 栈互斥
串行化消除了并发读盘的陈旧缓冲通道。此结论由 o101 测试常驻回归链守门，
若复现，探针会以 BAD* 标记当场抓住。
