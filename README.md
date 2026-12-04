# Alex OS

从零自研的桌面操作系统（版本 6.9），目标是无限接近完整 Ubuntu 的图形化系统：自研内核、调度器、内存管理、USB/存储/网络栈、TLS 1.2/1.3 与密码学、浏览器（自研 HTML/DOM/布局/渲染主体 + QuickJS 引擎）、桌面与应用商店。验收口径：备用机 alexos-host 的 KVM 结果为准，本机 QEMU/TCG 不作收官依据。

> 本仓库是源码与进度的同步镜像（精选文本源码快照，不含构建产物、磁盘镜像与发布私钥）。本地主工作区为 `longos-419/`，目录映射见下。

## 当前进度快照（2026-12-04）

- **现行定版：P11-fix27**（2026-11-29 封版，门禁全链 10/10、KVM 批通过）。
- **fix28 未封**：o152 家族低频 halt 的根因已在 hunt 第 22 阶段定案（见下），结构性修复方案已设计（检查点 §28），待实施＋hunt 复验＋全链门禁后才封版。
- **o152 hunt 已收官（第 22 阶段，2026-12-04）**：毒帧通道定案——`#DB` 在 isr common 桩序言建帧中途同栈嵌套投递，嵌套帧与在建帧重叠（帧距 0x30–0x50 ＜ 整帧 0xB0），序言恢复后 iretq 消费被覆写的毒帧 → #GP → halt。**不存在异常存储写者**（历阶段 DIFF 长期为 0 与此一致）。修复方向：`#DB/NMI/#DF/#MC` 改走独立 IST 栈，从构造上断链（§28 已裁定，实施中）。
- 浏览器差距队列仍是第一主线；流媒体 G1–G5（MSE/dav1d/自研 AAC-LC）已收官；B 站 720P 登录播放、YouTube L1 来源侧均已达成。

详见 [PROGRESS.md](PROGRESS.md) 与 [docs/o152-hunt-checkpoint.md](docs/o152-hunt-checkpoint.md)（hunt 全程检查点原文，源文件为本地 `~/workspace/.scratch-o61/o152-hunt/checkpoint.md`）。

## 仓库内容（与本地目录的映射）

| 仓库路径 | 说明 |
|---|---|
| `fix/longos419/` | 当前开发主树（fix 系列、G 系列、hunt 基线所在树） |
| `pkg-p11-tree/` | P11 安装包封包树（o193 基线副本） |
| `source/longos419/` | 4.x 时代源码树（历史） |
| `third_party/` | 第三方源码（QuickJS 等，遵循各自许可证） |
| `probes/`、`dbg/`、`drafts/`、`serial_lock_fix/` | 探针、调试与修复备稿 |
| `regress_*.sh` | 回归脚本 |
| `docs/o152-hunt-checkpoint.md` | o152 halt hunt 第 1–22 阶段＋修复阶段检查点 |

未同步：`results/`（构建产物与镜像，17GB）、构建输出、磁盘镜像，以及发布者私钥 `publisher_ed25519.pem`（按安全口径永不入仓）。
