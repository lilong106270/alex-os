# Alex OS 批次报告：O37 扁平化（o53）＋ Geph 密匙化（o54）＋ 实体机安装（o55）

日期：2026-10-25。构建：BOOTX64.EFI（O37＋密匙版监督器同批）。
全量回归：regress_o36.sh 跑至 ALL DONE，72 个 run 套件 rc 全 0、
6 个 host 套件全 PASS（TEST: PASS 78 处）、探针 6/6（日志 o36-regression.log）。

## o53 O37 界面扁平化 — 10/10

desktop.c 内：四处投影（窗口/提示框/PIN 框/通知）全删；最小化/最大化
去掉凸起底框只留字形；关闭键保留扁平红色块；文件夹图标（桌面＋启动器）
去掉顶部高光带。骨架、布局坐标、点击热区全不变。像素级验收全过，
原关闭热区照常关窗。截图：o53-1-desk.png / o53-1-win.png。

## o54 Geph 密匙化 — 20/20

- geph4-client v4.99.32 的密匙（keypair）认证在其源码里是未实现的
  todo!()（connect/tunnel.rs 只处理账号密码）——密匙用不了不是配置问题。
  换代为 geph5-client（musl 静态，19.9MB，pristine 版入库）。
- 设置→网络：单步掩码密匙表单，存 /GEPH.CFG（key=）；启动时按官方
  模板生成 /GEPH5.YML，监督器拉起 `/GEPH.BIN --config /GEPH5.YML`，
  SOCKS5(9909) 就绪判定、顶栏状态点、拨关干净退出（143）、重启持久，
  语义与 o52 一致。验收用虚拟密匙 20/20（o54-serial-phase1.log）。
- 真密匙（用户提供，未落任何持久记录）：宿主机验证版经沙箱代理连通
  Geph broker，认证通过，账号等级 **Plus**，连接令牌已下发。最后一
  段出口隧道需直连出口，本云端沙箱直连全灭（强制代理＋假 IP），
  在此验不了；用户家庭网络为标准路径。

## o55 实体机安装 — 15/15

真实机拓扑全程：安装器自产介质盘 → 介质以 USB 存储启动（数据卷
挂载、自镜像捕获、介质盘被拒装）→ 安装到空白 AHCI SATA 盘（安装器
自带逐字节校验 PASS）→ SATA 盘单盘独立启动，数据分区可写、
storagetest PASS。串口证据：o55-serial-phaseA.log / o55-serial-phaseB.log。

安装镜像：AlexOS-6.9-install.img（448MiB，实占 4.6MB；.gz 2.6MB），
已用本批构建刷新。

### 上机步骤（实体机）

1. 把 AlexOS-6.9-install.img 写到 U 盘：Windows 用 Rufus（DD 模式）
   或 balenaEtcher；Linux 用 dd if=镜像 of=/dev/sdX bs=4M。
   （.gz 先解压。写盘会清空 U 盘。）
2. 目标机进 BIOS/UEFI 设置：**关闭 Secure Boot**（本系统 EFI 未做
   UEFI 签名，开着会拒绝启动）；启动顺序选 U 盘（UEFI）。
3. 从 U 盘启动进入 Alex OS 桌面后，打开终端（或在shell）输入
   `install` 查看磁盘列表：标 [system] 的是 U 盘介质（装不了，
   会被拒绝），记下内置硬盘的 id 和容量核对无误。
4. 输入 `install <id> confirm` 安装（会清空目标盘！）。看到
   [INSTALL] PASS 即完成（安装器自带逐字节校验）。
5. 关机、拔 U 盘，从内置硬盘启动。

### 硬件适配范围（诚实口径）

走标准接口的通用驱动：UEFI GOP 帧缓冲显示、AHCI/NVMe/IDE 存储、
xHCI/EHCI USB（键鼠 HID、U 盘）、PS/2、RTL8139/e1000 网卡、HDA 音频。
未覆盖：现代 Wi-Fi 芯片、Realtek 8168 / Intel I219 等较新网卡、
独立显卡驱动（GOP 足以支撑桌面显示）。没有系统能字面适配"所有
硬件"；具体机器缺哪个驱动，首启实测后按缺口补（P0-4 待办）。

### 已知部署事项

- /GEPH.BIN（geph5 客户端）与 /CACHE 需在数据卷根目录：装好系统后
  可经文件管理器放入（或制盘时预置）；设置页填密匙即可用。
- prm 表单字符集限制：密匙为纯数字，不受影响。
