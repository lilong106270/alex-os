# lxseat — LX 示例应用（L1）

一个用 LX SDK 写的 Linux 人格 GUI 应用：通过 Seat API
（`alexos-seat.h`）开窗、刷新、收键鼠，打成 `loader=lx` 的
注册表应用包，走完与原生应用相同的「打包 → 仓库 → 安装 →
自登记 → 双路启动 → 卸载自注销」全程。验收 harness 为
`qemu_l1_lx_test.py`（dev-platform 检查点目录）。

## 构建与打包（宿主）

```sh
SDK=../../..            # tools/sdk
LX=$SDK/lx
$LX/alexos-lx-cc -o LXSEAT.ELF lxseat.c
$SDK/alexos-pack . --repo /tmp/l1-repo
```

`alexos-lx-cc` 是冻结配方（musl-gcc -static）；产物是单个
自包含静态二进制。MANIFEST.TXT 里 `loader=lx` 让注册表把它
登记为 LX 应用，启动器（桌面图标 / ush `run` / 商店）按
loader 分发到 Linux 启动路径。

## 行为（串口可观测标记）

- `LXSEAT PRESENT win=<n>`：窗口已开（320x200，标题 LXSEAT）
- `LXSEAT REFRESH n=<k>`：每 2 秒动画刷新一帧，点击内容区
  也刷新并切换配色
- `LXSEAT CLICK px=<x> py=<y>`：内容区内按下主键
- `LXSEAT KEY code=<n>`：收到 seat 按键（键码见
  alexos-seat.h 的 enum，Q=17）
- 按 Q 打印 `LXSEAT BYE` 退出；在 WM 里关窗（标题栏关闭盒
  或 `gui close lxseat`）则 POLL 转 EINVAL，打印
  `LXSEAT WINDOW-GONE` 退出。两种退出码均为 0。
