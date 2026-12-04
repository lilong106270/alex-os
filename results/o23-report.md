# LongOS O23 报告 — 开机 PIN 认证（2026-10-22）

用户 20:48 指令"先做开机认证，再继续下一个版本更新"：把 O22 的视觉锁屏升级为真门禁。

## 改动
- **凭据存储（src/desktop.c + /SYS.CFG）**：新键 `salt=` / `pin=`（pin= 为 64 位 hex）。PIN 摘要 = SHA-256(盐 8 字符 + ":" + PIN)，盐由 tick^rtc_epoch 生成 hex，明文不落盘。cfg_save 缓冲扩到 192 字节容纳新键；新增 cfg_str() 字符串型 getter（cfg_val 只读整数）。
- **设置页安全区（外观页）**：PIN 行（ry 240，点击区 234..258）→ 模态设置弹窗 pp，三模式：①未设 PIN → 设新（4–6 位数字）；②已设 → 先验当前；③验后设新（留空 Enter = 删除 PIN，日志 "pin removed"）。日志：pin set / pin verified / pin verify failed / pin set failed / pin prompt cancel。
- **锁屏门禁**：无 PIN 时完全保持 O22 行为（任意输入解锁且照常投递，全部既有测试零改动）。设 PIN 后变真门禁——wm_capture_key 在最前全吞按键喂 PIN 字段（数字追加 ≤8、退格、Enter 校验：对 → "auth ok" + 解锁；错 → 清空 + "auth fail"，输入框红框 + 红字提示）；鼠标点击不再解锁；锁屏提示改 PIN 文案，带 200×30 星号输入框。
- **解锁擦除沿用 O22 修法**：do_unlock 先把盖子区域擦回 console_bg 再 render_all，防盖子色鬼影。

## 验收与回归
- **qemu_o23_test 20/20 PASS（首跑全过）**：无 PIN 解锁 → 设置页设 PIN 1234 → 启动器回锁 → 错 PIN 9999 被拒（仍锁定）→ 对 PIN 进入 → 断电重启 → 开机即门禁 → 盲打 "gui files" 被吞（无 open files、无 unlock）→ PIN 认证后命令恢复送达 → storagetest。
- 全量回归（regress_o23.sh，46 分钟一趟到底）：27 个 QEMU 套件 + 宿主机 + 探针 6 场景，唯 o13d 在全量跑里 BOOT2_READY 一项假阴性（其余 10 项全过，含主题/秒显持久化——系统实证已完整启动）；按既定裁定规程单独复跑 o13d **11/11 PASS**，定性为串口就绪标记被并发写吞行的已知抖动。其余全部 rc=0。
- EFI 664,064B；diff 25,597 行；安装镜像已刷新；截图 results/longos-ui-o23.png（PIN 门禁画面）。

## 边界（如实）
- 威胁模型是**日常防窥/防误触**：盐 + SHA-256 存在可写数据卷上，不是防取证级；4–6 位数字 PIN 本身强度有限，离线拿到磁盘镜像即可暴力穷举——定位与手机锁屏 PIN 一致，不宣称更高。
- PIN 校验在桌面/WM 层，不在引导链：能接触串口/内核 shell 的路径不在此门禁覆盖内。
- 无失败次数限制/锁定延时（错 PIN 只清字段），防爆破节流未做。
