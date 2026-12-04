# O51 报告 — Geph connect 实跑二关（2026-10-24 收官）

## 结论

官方 Geph 二进制（geph4-client v4.99.32，musl 静态 PIE）在 Alex OS 内以
`lxrun /GEPH.BIN connect --credential-cache /CACHE auth-password --username probe --password probe`
（虚拟凭据）完整启动：tokio 运行时、sqlite 凭据数据库、主逻辑、SOCKS5 监听全部起来，
行为与宿主机基准一致——停在 "waiting for connection token" 等待 broker 用假凭据回话。

验收：官方 `tools/qemu_o51_test.py` **6/6 PASS**（BOOT_READY / GEPH_START / CONNECT_MODE /
DATABASE / SOCKS5 / NO_TRIPLE），串口未实现调用清零。全量回归全绿（o14 首轮
BOOT_READY＋CLOCK_CLOSED 两项时序假阴性，单跑复跑 12/12 裁定非退化）；
宿主存储测试全 PASS。

o51 依赖外部产物 ~/workspace/geph-build/geph-stripped，不并入 regress_o36.sh，
保留为手动探针（fast 变体 tools/qemu_o51_fast.py 缩短等待窗口，同一检查集）。

## 本关补齐/修复（按发现顺序）

1. **socketpair(53)**：AF_UNIX SOCK_STREAM 对（EP_UNIX，4 对上限，4KiB/向环形缓冲，
   nb 继承 type 的 NONBLOCK 位）。tokio 信号驱动的自管道靠它，缺失时 tokio 直接 panic。
2. **真 dup 族**：dup(32)/dup2(33)/dup3(292)＋fcntl F_DUPFD/F_DUPFD_CLOEXEC 真实现，
   epoll/eventfd/timerfd/UNIX 对端引用计数。原 fcntl 对未知命令一律回 0 假成功，
   mio 的 Selector::try_clone 拿到假 fd → 后续 epoll_ctl 回 EBADF → tokio 运行时
   构建 panic（async-compat "cannot start tokio-1 runtime: Bad file descriptor"）。
   TCP/UDP socket 暂不支持 dup（无引用计数，返 EINVAL）。
3. **stat 族**：stat(4)/lstat(6)、newfstatat(262) 路径形态、statx(332) 最小实现、
   access(21)/faccessat(269)；fstat 改为回填真实 mode/size/ino（原实现 size 恒 0）。
4. **错号纠正**：timerfd_settime 真号 **286**（原实现与自家测试同用 297，互相
   掩盖——真实二进制只认 286，表现为疯狂重试刷串口）；timerfd_gettime(287) 新增；
   sched_getaffinity 真号 **204**（原 123 保留兼容自家测试）、sched_setaffinity(203) 接受。
5. **路径分段长度链 64 → 128**：process.c normalize_abs 分段缓冲、fat32 的
   resolve_parent/leaf/lfn_state/lfn_add/lfn_finish/lfn_name_valid（52→120）、
   fat32_create_file 的 LFN 条目上限 4→10、fat32_dirent_t.name 64→128。
   Geph 缓存文件名 73 字符（cache-＋64 位哈希＋.db）此前在路径规范化时被从
   第 63 字符处切开塞入假 '/'，且 FAT 的 LFN 上限只有 52 字符。
6. **tx_find_slots 双重计数 bug（真 bug）**：找空槽位的内层预数循环与外层主循环
   重复计数同一段尾部空槽，7 个空槽误报 8 个 → 长文件名条目写到扇区末尾，
   其短条目落到 tx_image 扇区外（+512 偏移）丢失，文件建成却永远查不到
   （sqlite 报 CANTOPEN 的真身）。宿主复现（fat32 主机测试架）秒级锁定；
   改为老实线性扫描后放不下诚实报 ENOSPC。
7. **tx_flip_terminators**：LFN 条目落到多扇区目录的后续扇区时，把它之前的
   0x00 目录结束标记翻成 0xE5（已删），否则目录扫描在标记处停下、条目不可达。
   与建档同一 WAL 事务提交。
8. **openat 回真 errno**：原 lx openat 把所有 vfs 失败都吞成 ENOENT，
   改为透传（诊断定位靠它）。
9. **探路环境**：make_geph_disk.py 预建 /CACHE 目录（8 簇链，短名）——
   FAT mkdir 不支持长名/点开头目录，Geph 默认的 /.config/geph4-credentials
   落不了地；探路与后续集成走 `--credential-cache /CACHE`。

## 诊断残留（有意保留）

process.c 内留有三处 gated 串口诊断：/CACHE 路径的 open/unlink 全程打印、
fd 型 mmap 尝试打印。真凭据阶段排障要用，集成收官时再撤。

## 诚实边界与下一步

- 本关是虚拟凭据探路：broker 真连接（fronted HTTPS 取令牌）未验，
  需要用户真实 Geph 凭据——凭据落盘方式（数据盘 config 文件）待与用户确认。
- QEMU slirp 的 UDP 出网在本沙箱被 EPERM 挡（环境限制）；TCP 路径先行。
- dup 对 TCP/UDP socket 未支持；LFN mkdir 未支持（长名目录仍建不了，
  靠短名目录＋--credential-cache 绕行）；目录增长对 LFN 仍 fail-closed
  （/CACHE 靠预分配 8 簇）。
- 下一步（集成阶段）：真凭据接入 → 设置 → 网络开关＋顶栏状态指示
  （形态已于 2026-10-24 由用户定：界面随时可拨、即时切换不重启）。
