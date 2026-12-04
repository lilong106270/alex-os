# o116 — NAS 适配批②：DHCP 单播回复兼容（2026-11-04）

## 定案与修法

真实 LAN 上路由器把 OFFER/ACK **单播**到 yiaddr（客机尚未持有
该地址），而 handle_ipv4 的入口过滤只放行"目的＝my_ip"或
"UDP 广播"，单播回复在 IP 层被丢弃——QEMU slirp 恒走广播，
此坑从未暴露（2026-11-03 NAS 实机 DHCP 恒无应答即此故）。

修法（src/net.c）：dhcp_wait 武装期间置 dhcp_listening，
入口过滤对 UDP 目的端口 68 的报文放行（不论目的 IP）；
窗口之外仍全丢。dhcp_parse 的 xid 校验不变，放行不降安全
口径。窗口仅覆盖 DISCOVER→OFFER、REQUEST→ACK 两段等待，
与既有的广播路径并存。

## 验收（QEMU 构造单播场景，tools/qemu_dhcp_test.py）

客机网卡挂 QEMU socket netdev（TCP 流），对端为进程内假
DHCP 服务器，只回**以太单播＋IP 单播**（dst MAC＝客机 MAC、
dst IP＝yiaddr 10.99.0.50）的 OFFER/ACK，校验和齐备。

- 阴性对照（修复前构建）：`[NET] dhcp no answer, keeping
  static`——NAS 失败模式在 QEMU 内复现。
- 阳性（修复后）：`[NET] dhcp ip=10.99.0.50 mask=
  255.255.255.0 gw=10.99.0.1 dns=10.99.0.1 lease=00000E10`，
  地址/掩码/网关/DNS/租约全数 adopt。
- 广播回归：slirp 常规启动仍租到 10.0.2.15（gw 10.0.2.2、
  dns 10.0.2.3），平板 harness 3/3 无回归。
