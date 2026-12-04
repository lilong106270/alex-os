# o117 — NAS 适配批③：ush net 手动配 IP＋持久化（2026-11-04）

## 实现

- ush 新增：`net`（状态扩为 ip/mask/gw/dns＋模式字）、
  `net set <ip> <mask> <gw> [dns]`（立即生效并写盘）、
  `net dhcp`（删配置并当场重新协商）。
- net.c 新增 net_set_ip/mask/gw（与既有 net_set_dns 并列）、
  net_dhcp_renew()、net_cfg_save/clear/apply：手动配置以纯
  文本存 **/NET.CFG**（根目录，一行一项）。
- 持久化时机：net_init 在文件系统挂载之前运行，读不了文件；
  故由内核在存储挂载完成、线程创建之前调 net_cfg_apply()
  覆盖开机 DHCP 的结果（与 update_boot_commit 同一挂点），
  先于一切 shell/桌面网络活动。

## 验收（tools/qemu_netcfg_test.py，两段启动共用一块盘）6/6

- 一段：`net set 10.0.2.77 …` 后 ping 网关通（新地址真实
  承载流量）；
- 二段（同盘重启）：串口 `[NET] manual cfg from /NET.CFG
  ip=10.0.2.77`，配置自恢复；`net dhcp` 后重新租到
  10.0.2.15，模式回自动。

至此 NAS 适配批三项全清：①鼠标/平板（o115）②DHCP 单播
（o116）③手动 IP（本项）。下一步：全量回归＋demo-p6，
P6 阶段收官。
