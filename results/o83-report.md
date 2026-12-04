# O77／o83 —— P3 第二步：dpkg postinst（chroot＋#! 执行）（2026-10-28 收官）

带维护者脚本的包在 `dpkg --root` 下装通：postinst 在 chroot 内以 /bin/sh 真跑，写入落进目标根、外层不可见。验收 qemu_o83_test.py 定版 **7/7 两轮**（MOUNTED／PROBE6_DONE／DPKGI2_OK／POSTINST_IN_ROOT／STATUS_OK／OUTER_ISOLATED／NO_TRIPLE）；回归 o82 8/8、o81 4/4（冒烟 35/35 不受 chroot 改动影响）。

## 内核三件

1. **chroot(161)＋lx_root**：proc_t 新增 `lx_root[128]`（卷面路径，默认 "/"），spawn 初始化、fork 逐字段复制。`resolve_into` 统一把 guest 路径拼成 root＋guest——open/exec/stat 全家自动获得 chroot 语义；dirfd 路径本就是卷面路径，不重复拼。配套修正：chdir 改存 guest 视图（否则卷面路径落进 cwd 会在下次解析时双重前缀）；fchdir 把 fd 的卷面路径反向剥 root 再存 cwd；chroot 本体验目录（不存在 ENOENT、非目录 ENOTDIR）、root 尾斜杠规范化。
2. **binfmt_script**：execve 读目标文件头，非 ELF 时解析 `#!`：按 Linux 规则重组 argv 为 [解释器， 可选单参数， 脚本原名， 原 argv[1..]]，apath 切到解释器（guest 路径，chroot 自动生效），最多嵌套 4 层；既非 ELF 又非脚本回真 **ENOEXEC**（bash 据此自己接管解释——此前一律在装载失败处把进程拆掉）。
3. **PT_INTERP 走 resolve_into**：动态解释器路径是 guest 路径，此前按卷面路径直开——chroot 下会串到根外的同名 ld（内容相同不易察觉的错）。spawn 路径 root 恒 "/" 不受影响。

## 验收夹具

alex-hello2（造盘时宿主 dpkg-deb 构建，带 postinst：`echo POSTINST-RAN-42 > /usr/share/alex-hello/postinst-ran`）。探针在 /troot2 铺最小 chroot 底座（bin/sh＝bash 本体、lib64/ld、四库、dpkg 骨架目录）后 `dpkg --root=/troot2 -i`：

```
Setting up alex-hello2 (1.0) ...
DPKGI2 rc=0
cat /troot2/usr/share/alex-hello/postinst-ran → POSTINST-RAN-42
Status: install ok installed
外层根查同路径 → No such file or directory（隔离实证）
```

## 边界

- chroot 后 cwd 若在新 root 之外，保持原 guest 路径（与 Linux 的悬空 cwd 近似；dpkg 随即 chdir("/")，不受影响）。
- chroot 内绝对符号链接仍按卷面路径解析（未做 root 内重根），探针底座用真文件规避；真实包若在 chroot 内跟随绝对链接会串根，留待实例驱动。
- execve 仍不传调用方 envp：postinst 拿不到 DPKG_* 环境变量（本夹具未依赖）。
- sync_file_range(277) 仍 ENOSYS（dpkg 容忍）。
