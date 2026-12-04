# o128 报告：P7 挂账清扫⑤ fcntl 锁族（2026-11-04 收官）

## 结论

o120 挂账的 fcntl 锁语义整簇全部定罪。目标测试：fcntl05、12、13、
14、17、24、25、26、27、32、33 全 PASS；fcntl35 为测试自带的
合法 TCONF（OFD 探针自跳，不处理）。回归：o87 8/8、6b 12/12。

## 定罪方法：单跑优先，批内 FAIL 先复核

本步定型的工作法：diag harness（tools/qemu_o128diag2_test.py）以
`[LX] runpath` 计数为完成判据——早期的 "[LX] exit code=" 判据会被
LTP 子进程的 exit 行骗过，导致 fcntl35/fcntl14 根本没跑成。
批内 FAIL 一律单跑/小批复核后再定罪（fcntl17 的批次失败即属此类，
单跑复现后才确认为真问题）。

## 修复清单（均在 src/process.c，VFS 一处在 src/vfs.h）

1. **fcntl05 → PASS（6/6）**：F_GETLK 无冲突时内核只改写 l_type
   为 F_UNLCK、其余字段原样保留；旧代码把 l_pid 清 0。改为无冲突
   分支只写 l_type。
2. **fcntl12 → PASS**：子进程开满 fd 表后期望 F_DUPFD 回 EMFILE；
   全局 vfs 表（VFS_MAX_FD 1024，与单进程 ep 表同额、却被父/系统
   进程共享）先耗尽，open 先失败、ep 尚有空位。VFS_MAX_FD
   1024→4096（＝RLIMIT_NOFILE 硬顶；fd_t 约 180B，静态 BSS 约
   720KB 可接受）。
3. **fcntl13 → PASS（4/4）**：两层问题。①校验次序：lx_fcntl_lock
   重排为指针 EFAULT → l_type/l_whence EINVAL → 文件类型 EBADF
   （case 72 的已关闭 fd EBADF 仍在最前，与内核 fget→copy 序一致）。
   ②PROT_NONE 读穿：tst_get_bad_addr 是数值在域内的 PROT_NONE
   页，旧码读出全零 flock 当合法。入口加
   `lx_buf_denied(pr, uva, 32, false)`、GETLK 写回前加 writable 检查。
4. **fcntl27 → PASS（2/2）**：F_SETLEASE F_RDLCK 期望 EAGAIN——内核
   i_writecount 规则：调用者自己的写模式打开（O_RDWR/O_WRONLY）
   已使 writecount≥1。lx_fcntl_lease 加自持检查：type==0（RDLCK）
   且本 fd acc 为 WRONLY/RDWR → -11 EAGAIN（o104 旧注释「无访问
   模式门」是错的，已被此修推翻）。
5. **fcntl14 → PASS（长跑实证）**：不是楔死，是组合生成用例上千个
   （diag2 中 600s 内约 3462 个子进程 exit、零 FAIL）；给 2000s
   上限后在 diag3 跑完（整轮 1740s），TPASS=2、0 FAIL。o120 的
   看门狗杀是 runner 60s 上限的假象。
6. **fcntl35 → 合法 TCONF**：OFD 探针自跳，o120 §C 同族，不处理。
7. **PROT_NONE 标记编码推广（本步最深一修，probe159 定性）**：
   旧表示法三套不一致——大匿名映射（≥1024 页）走 lazy rsv（prot
   记 rsv_prot）；mprotect 到 NONE 的已物化页用 PTE bit9（0x200）
   标记＋清 present；**小匿名 mmap（<1024 页）走 eager 路径，把
   PROT_NONE 映射成 present+U+只读页**——客机自己能读（probe159
   实测 user READ 成功、WRITE 才 fault）、内核 copy-in 也读出零。
   修法：①mmap eager 匿名分支在 map_user_prot 后，若
   `(f->rdx & 7)==0 && !me && !mm && !bmap`，把 PTE 翻成标记编码
   （清 present/W、置 0x200、invlpg；帧保留供 mprotect 恢复）；
   ②lx_buf_denied 页循环顶部加两道当前-prot 真值：**rsv 优先**
   （覆盖该页的 rsv 条目 prot 缺需 bit → denied；mprotect 保持
   rsv_prot 同步）与**标记检查**（PTE 带 0x200 且非 present →
   双向 denied）。修后 probe159：user READ/WRITE 均 fault（SIGSEGV）
   ✓、fcntl13 4/4 ✓、mprotect01–04 全 TPASS（老 API 格式逐行核过
   串口）无回归 ✓。
8. **fcntl33 → PASS（7/7）：租约打破协议补齐**。本步分三段破案：
   - setup 要读＋回写 /proc/sys/fs/lease-break-time：已加合成文件
     id **18**（path 映射→18，内容由 `lx_lease_break_time = 45`
     生成）；标量 write 的 EP_SYNTH 分支特判 id 18 可写（解析十
     进制写入该变量），其余 synth 文件写回 -22。
   - 但 fclose(w) 仍 EBADF：probe158/160/161 逐层隔离——raw
     open/read/write/close 全正常、stdio fopen/fscanf/fclose(r)
     正常、**musl 的 fflush 单独失败 EBADF，而对同一 fd 的直接
     write 成功**。机制：musl __stdio_write 用 writev（glibc 同
     款路径），而 **writev（case 19/20）的写分支没有 EP_SYNTH
     分支**——PIPE_W/SOCK_TCP/PTY/MEMFD/TTY/NULL/VFS 之外落
     `else → -9 EBADF`（读分支有 EP_SYNTH 走 synth_read）。
     修法：抽 `lx_synth_write` 小 helper 供 write 与 writev 共用。
   - setup 过后 7 个冲突用例先是 SIGIO 收不到（TFAIL "failed to
     receive SIGIO within 5s"）：租约实现只有 grant/deny，从无
     打破通知。补 `lx_lease_break_wait`（open/openat/creat/
     truncate/ftruncate 入口挂钩）：冲突打开/截断先给持有者发
     SIGIO、阻塞等待持有者释放，超时（lease_break_time 秒）后
     内核强制打破租约放行；O_PATH 打开不碰内容、永不打破。
   - 随后 3 个 F_WRLCK 用例报 "fcntl() downgraded lease when not
     read-only"：内核打破语义是——只读打破才允许持有者把写租约
     降级为读租约，写打开/截断打破时降级必须失败（EAGAIN）、
     只能全释放。lx_lease_t 加 brk_acc/brk_trunc 记录待打破者的
     诉求，降级路径按此裁决。
9. **fcntl17 → PASS（Block 1）：F_UNLCK 绝不能走冲突检测**。
   收尾批次里 fcntl17 报 "Alarm expired, deadlock not detected"：
   单跑复现；probe162（简单双进程环）证明死锁检测本身正常；
   probe163（fcntl17 block-1 克隆）抓到真凶——C1 的 F_UNLCK 回
   **EAGAIN**：旧代码把 type==2 也送进 SETLK 等待循环的冲突
   检测，解锁范围（0→∞）与另两个进程持有的写锁重叠即判冲突、
   非阻塞路径回 -11，锁纹丝不动；测试的 "child 1 unlocked"
   打印不查返回值，把失败静默过去，于是 child3 永远等 child1、
   2↔3 的环永不形成、10 秒 alarm 炸掉。修法：type==2 在等待循环
   前直接走 lk_apply 纯移除。附带教训：解锁路径与加锁路径必须
   分流，任何"先查冲突再执行"的通用循环都要先问操作本身会不会
   冲突。

## 验收

- fcntl05 6/6、fcntl13 4/4、fcntl27 2/2、fcntl33 7/7、fcntl17
  Block 1、fcntl24/25/26/32（1/1/1/9 TPASS）、fcntl14 长跑完成
  （0 FAIL）、fcntl35 合法 TCONF。
- probe159（PROT_NONE 编码）、probe161（stdio writev 冲 synth）、
  probe162（简单死锁环 EDEADLK）、probe163（延迟死锁环）全过。
- 回归：o87 8/8、6b 12/12（均在最终二进制上重跑；中途一次 6b
  3/12 是云 VM 换代后 /tmp 探针库未重建的环境假象，重建探针后
  恢复 12/12，与本次修改无关）。

## 残留边界（记名，不在本步展开）

- 文件/memfd 背景的 fresh PROT_NONE mmap 仍用旧编码（与
  probe159 修的匿名分支同族小缺口）。
- lease-break-time 仅存变量、驱动真实租约超时，未接破超时后的
  租约降级细节（读打破降级为读租约、写打破全释放已按测试裁决，
  其余组合未穷举）。
- 其余 syscall 写穿硬化清扫（o127 记名）仍待专门一步；本步的
  fcntl/clock 两处已覆盖。
- sb 字段错位（incompat 读写在 sb+100 而非 96）仍留后续独立小项。
