# o100 原生包管理器报告 — 2026-11-01 收官

## 结论

Alex OS 有了原生包管理器 `pkg`（ush/内核 shell 命令）：从 HTTP 仓库
拉索引、按索引装/卸原生包，全程 sha256 双层校验（整包＋逐文件）。
定版验收 17/17 两轮，回归链 19 项全绿（o100→o81，14:27 CHAIN-EXIT 0；
中途被 VM 换代杀于 o99，凭检查点续跑——断点续跑纪律第七次验证）。

## 设计（v1，故意简版）

- 仓库＝普通 HTTP 目录：`<base>/INDEX.TXT`（行格式
  `pkg <name> <ver> <file> <size> <sha256>`）＋`<base>/<file>` 包文件。
- 包格式 `.apkg`：文本头（`APKG1`＋每文件一行
  `file <绝对路径> <size> <sha256>`＋`DATA` 行）＋原始文件数据拼接。
- 命令：`pkg update <base-url>`（拉索引存 /var/lib/pkg/INDEX，
  仓库地址存 REPO）、`pkg list`、`pkg install <name>`
  （下载→验整包 size/sha256→验逐文件 sha256→建父目录→落盘→
  记录 /var/lib/pkg/<name>.list）、`pkg remove <name>`（按清单删）。
- 下载/校验零件与 o99 更新器共用：http_get 自 update.c 导出共用，
  sha256 用既有 sha256.c。实现 src/pkg.c（新增）＋shell.c 分发。
- 本地状态全在 /var/lib/pkg/；包内路径必须绝对路径，逐文件校验
  全部通过后才开始落盘（坏包不留半成品）。

## 验收（tools/qemu_o100_test.py，17 项，单次启动）

宿主现造三个玩具包（hello：数据文件＋可执行脚本；data：数据＋
检查脚本；badpkg：索引 sha256 故意写错）动态端口供包，客机侧：
update count=3 → list → install hello → bash 跑其脚本输出
HELLO-PKG-42/SCRIPT-OK-42 → install data → 检查脚本 HELLO-PRESENT
＋DATA-PKG-7 → install badpkg 被 sha256 拒 → install nosuch 报错 →
remove hello → 检查脚本 HELLO-GONE 且 data 文件完好 →
reinstall hello 成功。两轮均 17/17。

## 边界（v1 已知项）

- **不做依赖求解**（2026-10-31 用户拍板的第一版口径）；
  Linux 程序的包管理由客机内 dpkg/apt 覆盖（P3 已落地），
  本管理器只管 Alex OS 原生侧。
- 仅 HTTP 明文＋sha256 完整性（同 o99，无独立签名）。
- 单包上限 4MiB、单包文件数上限 32；无版本比较/升级语义
  （同名重装即覆盖）；remove 不删空目录。

## 下一步

刷新安装镜像（o99＋o100 出厂整合版）＋独立启动自检，
最后拍 demo-p4.mp4。
