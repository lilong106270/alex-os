# O78／o84 —— P3 第三步：apt 离线源（2026-10-28 收官）

未改装 Ubuntu 24.04 apt（apt-get/apt-cache/apt-config，libapt-pkg 闭包 13 库）从客机内 file:// 扁平仓库装包到底：`apt-get -o Dir=/troot3 update` rc=0，`apt-get -o Dpkg::Use-Pty=false install -y alex-hello2` rc=0，解包＋postinst＋状态落盘全程走 apt 编排。验收 qemu_o84_test.py 定版 **7/7 两轮**（MOUNTED／PROBE7_DONE／APTUPD_OK／APTINS_OK／POSTINST_IN_ROOT／STATUS_OK／NO_TRIPLE）；回归 o83 7/7、o82 8/8、o81 4/4（冒烟 35/35 不受影响）。

## 仓库与探针

造盘时现场生成 /repo：两夹具包进 pool/，Packages 索引按 dpkg-deb --field＋文件 Size/SHA256 现算，Release 为最小集且 **Date 字段必备**（缺失 apt 报 Invalid 'Date' entry）。探针 probe87.sh：/troot3 底座（bin/sh＝bash 本体、lib64/ld、四库、dpkg 骨架、apt 目录树）→ sources.list 写 `deb [trusted=yes] file:///repo ./` → update → install → 验标记与状态。

## 破墙序列

1. **dpkg 架构表**：apt 启动读 /usr/share/dpkg 表，缺失即 `E: Error reading the CPU table` rc=100——入盘 cputable/tupletable/ostable/abitable 四张实存表（本基础镜像没有 triplettable，照 libapt-pkg 字符串全收会直接 FileNotFoundError 挂掉造盘）。
2. **管道容量死锁**：update 在 Release 抓取后卡死；worker 调试定案 apt 的 601 Configuration（约 10.7KB）塞不进 4096B 管道，method 单次读不满、双方互等。已改 **PIPE_CAP 65536**（pipe_t.buf 改 kmalloc 动态分配，两处创建点；附带事实：管道表仅 4 槽，满了 pipe() 回 EMFILE）。
3. **readlink 错误码**：update 收尾 `flAbsPath ... failed - realpath`——lx readlink 对“存在但非链接”一律回 ENOENT，glibc realpath 靠 EINVAL/ENOENT 分流。已改：先 vfs_stat_nofollow，存在→**EINVAL**、缺失→ENOENT。此后 APTUPD rc=0 两轮复现。
4. **pty 缺口绕行**：install 取包后 `Can not write log (Is /dev/pts mounted?) - posix_openpt`——apt 给 dpkg 开 pty 写日志，lx 无 /dev/ptmx。libapt-pkg 有现成开关 **Dpkg::Use-Pty**，探针加 `-o Dpkg::Use-Pty=false`（容器跑 apt 的标准关法）；pty 本体记为真缺口（后续 Python 的 pty 场景也会要），不挡 o84。

## 根因定案：管道读端就绪判定不认 EOF

绕行后 install 在 Unpacking 处确定性卡死（干净树复现、VM 换代无关）：unpack 那趟 dpkg 正常退出 0（盘面 status 已是 `install ok unpacked`），configure 那趟从未被发起；Unpacking 后全系统唯一活动是 apt 在 pselect6 上空转（finalD 轮 38,459 次回 0）。根因在 `lx_fd_readable`：对 EP_PIPE_R 只判 `cnt > 0`（有数据），漏了 Linux 的 EOF 语义——写端全关时读端同样算可读，读者要被唤醒去 read 到 0；而 `pipe_read` 本身早就正确处理 EOF（writers 为 0 时回 0），断的是 poll 侧预言机。修复（一行，process.c lx_fd_readable）：`cnt > 0 || writers == 0`；select／pselect／poll／ppoll 共用同一预言机，一并受益。同类隐患备忘（未修）：EP_UNIX（socketpair）的可读判定同样只有 cnt>0、无 EOF 项。

## 终验前最后两缺口

- **/bin/sh 缺失**：configure 阶段 dpkg 报 `unable to execute postinst: No such file`——postinst 文件在位，但其 shebang `#!/bin/sh` 在客机根上无此文件（根目录根本没有 /bin；o83 能过是因 chroot 底座手工放了 bin/sh）。造盘改为把 bash **实拷贝**一份为 /bin/sh（不用符号链接，不依赖链接解析）。
- **msync**：apt 收尾 `Unable to synchronize mmap - msync (38)`——lx case 26 接成返回 0（本站文件映射本就是私有拷贝，无内容可回写，与 mprotect/madvise 的接法一致）。
- **探针口径修正**：apt 的 `Dir=` 只管 apt 自身目录，不管 dpkg 的根——宿主 `Debug::pkgDPkgPM=1` 实证 apt 的两条 dpkg 命令行（`dpkg --status-fd 9 --no-triggers --unpack --auto-deconfigure <deb>`；`dpkg --status-fd 9 --configure --pending`）均无 --root/--admindir，宿主 apt 同样把包装进宿主根。故 probe87 终验改到系统根（cat /usr/share/alex-hello/postinst-ran、grep /var/lib/dpkg/status），troot3 仅保留为 apt 自身状态目录；宿主实验污染已 purge 清理。

## 边界

- pty（/dev/ptmx＋pts 对）仍未实现，apt 靠 Dpkg::Use-Pty=false 绕行；Python 步的 pty 场景大概率要补最小实现。
- apt 的 `_apt` 沙箱用户缺失告警（W: No sandbox user）属良性；update 期间的 `[FAULT] vec=0E` 懒 mmap 逐页 demand-paging 打印属良性。
- install 前仍有一处 `[LX] exit code=0000007F`（127）未溯源：apt 的某个 PATH 探子命令找不到，未挡主链。
- 带进 P3 下一步的边界（与此前一致）：stat uid/gid 仍写死 1000；vfs_open O_CREAT 父目录缺失时误回 ENOSPC；execve 不传 envp；chroot 内绝对符号链接未重根；ext2 无日志（P5）、三级间接未做。
