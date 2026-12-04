# o133：文件/memfd 背景 fresh PROT_NONE mmap 旧编码 — 收官报告（2026-11-04）

## 结论

补完。o128 自己记名的残留：文件与 memfd 背景的 fresh
PROT_NONE 映射曾按旧编码（present+U+只读）出生，导致
用户态可读穿、lx_buf_denied 对读方向放行（o129 的
syscall 守卫因此对这类缓冲也不回 EFAULT）。现与匿名
分支同款：出生即翻成标记编码（清 present/W、置 PTE
bit9、帧保留、invlpg），mprotect 恢复路径本就认标记。
验收：probe168 36 项全过；回归 probe159、probe164
0 FAIL、o87 8/8、6b 12/12。

## 影响面核对（修前）

- mmap case 9 有三条 eager 路径：主循环（文件 private
  copy-in、memfd private copy-in、binder、/dev/zero）与
  memfd MAP_SHARED 早退路径（直接映射 slot 帧）。
  o128 的翻转只覆盖了主循环里的纯匿名（条件
  `!me && !mm && !bmap`），文件与 memfd 两路全漏。
- 旧编码的读穿是双向的：用户态读出文件内容；
  lx_buf_denied 的 present 分支见 present+U 判读方向
  不拒绝，内核 copy-in 会把文件字节当合法输入读走。
- 写方向旧编码碰巧正确（无 W 位即 fault），但机制
  是错的（只读页 fault 而非 PROT_NONE 语义）。

## 改动（src/process.c，tools/patch_o133.py）

- 主循环翻转条件去掉 `!me && !mm`（binder 保持排除：
  它的接收缓冲是内核侧访问，不在本步范围）。
- memfd MAP_SHARED 早退循环内加同款翻转（含超尺寸
  的共享零页：帧保留，恢复后仍读零页）。
- 不动：大匿名 lazy 预留（rsv_prot=0 已拒绝）、
  mprotect 转 NONE（本就是标记）、binder mmap。

## 验收：probe168（tools/probe168.c＋qemu_o133_test.py）

4 种背景（文件 SHARED／文件 PRIVATE／memfd SHARED／
memfd PRIVATE）× 9 项全过：用户读 fault、用户写
fault、syscall 读方向 EFAULT（向 pipe 写该页）、
syscall 写方向 EFAULT（gettimeofday）、mprotect
PROT_READ 恢复、恢复后内容＝背景字节、恢复后
syscall 读方向对照成功、mprotect RW、RW 写回读回。
p168 已加入造盘探针钩子。

## 本步副产物（均记名，不在本步修）

1. **SIGSEGV 投递槽上限**：fault_dispatch 要求
   `flt->sigsp < 4`，而 handler 经 siglongjmp 逃出时
   不走 rt_sigreturn、槽位永不回落。probe168 首版
   单进程 8 次 fault，第 5 次投递被拒、进程直接 killed
   （串口定罪：4 次 delivered 后第 5 次 process
   killed）。这是客机既有局限（A-9 的 4 层嵌套设计，
   真 Linux 上 handler＋longjmp 不漏槽）：探针侧改
   成每映射 fork 子进程（单进程 ≤2 次投递）绕过；
   客机侧是否放宽留后续独立小项。
2. **munmap 与标记页**：munmap 的帧循环对非 present
   页直接跳过（proc_va_ptr 返回 NULL），标记页的帧
   只在进程退出时回收、munmap 时不回收。此行为
   自 o128 匿名标记起即有，o133 只是同款延伸，
   未扩大新问题，留后续独立小项。
3. **探针库命名缺口**：换代后 /tmp 只有 /tmp/p159
   而无 /tmp/p159bin，造盘钩子要的是 p159bin，
   致 p159 首轮 lxrun rc=-1 假失败。已手工补编
   p159bin 并重跑通过；rebuild-probes.sh 的 p159
   命名待下次换代前对齐。
