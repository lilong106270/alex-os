# o92 收官报告 — P3 补验：sqlite3 落地（2026-10-31）

## 结论

未改装 Ubuntu 24.04 **sqlite3 3.45.1** 在 Alex OS 客机 ext2 根上跑通：
`--version`、在 ext2 卷上建库建表、INSERT/SELECT/count/UPDATE/DELETE 全过。

验收 **8/8 两轮**（r1/r2，2026-10-31）；抽查回归 o90 6/6、o81 4/4 全绿。
**本步无内核改动**，纯造盘落地——P3 语料至此全覆盖。

## 造盘

- tools 加 `sqlite3`；libs 加 `libsqlite3.so.0`、`libreadline.so.8`
  两件（其余依赖 libz/libm/libtinfo/libc 均已在盘）。
- 探针 probe101.sh 五项冒烟：版本、建表＋插入、按主键查询、
  count、UPDATE＋DELETE 后复核计数；数据库文件落在 ext2 /tmp，
  跨多个 sqlite3 进程读写同一文件，顺带验了 ext2 写路径的
  页缓存一致性（journal 文件创建/删除正常）。

## 边界

- Python 的 _sqlite3 模块仍未入盘（o85 边界，与本步独立；
  Python 侧需要时再补）。
- WAL 模式未单独验（默认 delete journal 模式已覆盖）。

**下一步：P3 整体收官（总报告＋demo-p3.mp4＋安装镜像刷新）。**
