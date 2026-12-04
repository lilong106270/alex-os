# o106 — SCM_RIGHTS 扩容：memfd 可传＋命名流套接字通道（P6a 第一步，O101）

日期：2026-11-02。验收：tools/qemu_o106_test.py，**6/6 PASS**（首跑）。
探针 tools/probe133.c（musl 静态，宿主基线 P133-OK）。

## 背景

P6a（图形前置）的传输层缺口在 o98 时就写明了：SCM_RIGHTS 只支持
socketpair 端点、且只能传 socketpair 端本身。Wayland 的实际形态是：
客户端连**命名** AF_UNIX 流套接字，把 **memfd**（共享内存池）用
SCM_RIGHTS 交给合成器。两条都不通，图形协议无从谈起。

## 改动（src/process.c）

审计先行：命名流连接的数据面本来就走 upair（o93：accept 交出
EP_UNIX 端），o98 的 fd 队列就挂在 upair 上——所以通道侧只差
「可传 fd 的种类」一层。手术集中在队列条目与引用计数：

1. **队列条目加 kind 标签**：upair_t 新增 fdq_kind[2][8]
   （0＝upair 端，o98 原样；1＝memfd 槽号，存 fdq_pair 字段）。
2. **sendmsg 校验放宽**：被传 fd 允许 EP_UNIX（原样）与 EP_MEMFD
   （kind=1）；其余种类仍 EINVAL（探针实测管道 fd 被拒 errno=22）。
3. **入队引用**：kind 0 沿用 upairs[pair].refs[end]++；
   kind 1 用 lx_mfds[slot].refs++。
4. **出队/丢弃对称释放**：recvmsg 交付、无控制缓冲丢弃、缓冲太小、
   ep_alloc 失败四条路径全部按 kind 分流；memfd 侧走新抽出的
   lx_mfd_unref()（与 ep close 的释放逻辑同源）。
5. **交付构造**：kind 1 在接收方装出 EP_MEMFD 端点（vfd=槽号，
   队列持有那一份引用直接转交，不二次 incref，与 o98 约定一致）。

保留的 v1 语义：每次 recvmsg 最多交付 1 个 fd（o98 既定，
nginx channel 模型不受影响）；EP_UX 数据报带控制消息仍 EINVAL
（Wayland 是流式，不在本次范围）。

## 验收（probe133）

父进程在 /tmp/wsock133 建命名流监听，子进程 connect：
- 父 memfd_create＋ftruncate 4096，pwrite 图样
  "POOL-PATTERN-0123456789"；
- 父经 accept 端 sendmsg 传 memfd（附字节 'K'）；
- 子 recvmsg 取 fd，pread 图样逐字节验；
- 子 pwrite 回 "CHILD-WAS-HERE"@2048，经数据面发 'D'；
- 父在自己的 memfd 上 pread 回验——**同一 backing store 双向贯通**；
- 负例：socketpair 上试图传管道 fd → 被拒 errno=22（打印留痕）。

串口实证：`P133 NEG pipe-pass: rejected errno=22`＋`P133-OK`。

## 残留（P6a 后续）

- memfd 仍是 kmalloc 字节缓冲 backing（8 槽）：read/write 语义共享
  已通，但 **mmap MAP_SHARED 跨进程同帧**未通——Wayland 池的核心
  要求，列 o107（memfd 改页帧 backing＋共享 mmap）。
- 一次传多个 fd 时仍逐个 recvmsg 交付（v1 语义）。
- 可传种类再扩（普通文件/管道）不在 Wayland 关键路径，按需再议。

## 回归守卫（收官补跑，2026-11-02 14:17）

- qemu_o98_test.py：9/9 PASS（o98 原传 fd 语义不回归）
- qemu_o93_test.py：16/16 PASS（命名套接字不回归）
- qemu_o105_test.py（SOAK_SECS=60，o106 内核）：6/6 PASS
  （本次 SOAK_PASS 亦为真：60 秒窗内乒乓轮次过线）
