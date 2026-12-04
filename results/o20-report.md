# LongOS O20 报告 — 右键上下文菜单（2026-10-22，Ubuntu 化第三轮）

"都做"第 2 件。

## 改动（src/desktop.c）
- **右键菜单框架**：`mouse_take_press(2)` → wm_rpress。菜单是渲染最顶层的小面板（184px 宽、行高 24、悬停高亮、锚点自动夹取屏幕范围），左键点外关闭并穿透执行该点原动作（与开始菜单同一口径）。
- **桌面菜单**（裸桌面右击）：New File / New Folder / Open Terminal / Settings / Refresh。新文件/文件夹在根目录自动取首个空闲名（NEW.TXT、NEW1.TXT…；NEWDIR、NEWDIR1…），走 vfs_open(CREAT)/fs_mkdir。
- **Files 菜单**：在条目行上是 Open / Rename / Delete / New File / New Folder（作用于 Files 当前目录，行号算法与 files_click 完全一致，含 ".." 行判定）；空白区是 New File / New Folder / Refresh。Open 对目录进目录、对文件开编辑器（与左键双击同语义）；Delete 走 vfs_unlink（失败如实记日志）。
- **重命名弹窗**：模态小窗（居中 400×96），预填原名，键盘被 wm_capture_key 全量截获（字母/数字/./-/下划线、退格、Enter 确认、Esc 取消），确认走 vfs_rename。
- 右击其它窗口/任务栏/图标只关菜单不开新菜单；重命名弹窗打开时鼠标与右键都不响应。

## 验收与回归
- **qemu_o20_test 20/20 PASS**（回归内复跑确认）：桌面菜单建文件夹/建文件、点外关闭、Files 空白菜单在子目录建文件、行菜单重命名（弹窗墨点 + ush `ls` 验证新名在、旧名无）、行菜单删除（ush `ls` 验证已消失）、storagetest。
- 全量回归绿：首段（persistence→o6）全 rc=0；运行时重启打断后补跑 o7→o20+宿主机+探针 6 全 rc=0。两处抖动均单独复跑裁定：o20 首跑 BOOT_READY 假阴性（功能 19/19、回归内 20/20），o15 PAYLOAD_SUM 满载假阴性（单独复跑 10/10）。
- EFI 652,288B；diff 24,515 行；介质已刷新；截图 results/longos-ui-o20.png（重命名弹窗）。

## 边界
- 菜单项固定集合，不可自定义；无多选、无剪切/粘贴。
- 删除目录会失败（vfs_unlink 只删文件）并记 "ctx delete failed"，不做递归删除。
- 重命名只接受 [A-Za-z0-9._-]，最长 40 字符（输入框口径，非文件系统上限）。

## 后续（"都做"剩余）
O21 设置中心扩展（显示/网络/关于分页）→ O22 登录/锁屏 + 通知托盘。
