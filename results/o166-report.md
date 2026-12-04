# o166 报告：CA 根证书入盘＋验链（替掉 TOFU）

日期：2026-11-08（本地）。浏览器长线第 ② 段。
开工基线核对：树上构建 = o165 终版 sha256 `7341c5a6…` ✓。
验收构建：sha256 `22e25d22f301677eec97ea987e23f6a78c31f172ecce93074a3973218255a60b`。
结果：**o166 验收 21/21 PASS；回归 o163 9/9 PASS、o164 12/12 PASS**，全部串口段零 FAULT/SFRAME/halting。

## 1. 根证书库

- **入盘路径**：根卷根目录 `/CA.BND`（由 `tools/make_ext2_root.py` 在造盘时生成——测试盘与 NAS 回归盘自动带上）。
- **格式**：单文件拼接包，帧格式与 TLS Certificate 消息列表同构：`u24 大端长度 ‖ DER 证书` 重复至文件尾。选此格式的原因：解析端只需在既有 DER 遍历上加一层帧循环，不新造索引/目录轮子；帧损坏即 fail-closed。
- **来源**：宿主系统 Debian ca-certificates 公共束 `/etc/ssl/certs/ca-certificates.crt`，**121 张公共根**（DER 共 129,058 B），另加 `tools/test_roots/*.der` 的 **3 张测试根**（见 §5）。**`/CA.BND` 总体积 131,407 B**（客机串口 `[TLS] castore bytes=0002014F` 与宿主文件逐字节对上）。体积远低于需停下上报的量级，未裁剪根集。
- **宿主侧解析清点**（`tools/test_castore_host.c` 预检，全过）：124 条目 → 120 张可解析、120 张均带 CA:TRUE、84 张有可用验证密钥（RSA 79＋P-256 5）。仅公共根口径：117/121 可解析、**81 张可直接作锚**；36 张 P-384 根可解析但密钥不可用（P-384 按本步边界不做）；4 张不可解析（3 张 SHA-1 自签根、1 张 ECDSA-SHA512/P-521 根——均为有意不支持的算法）。
- **为让公共束真正可用顺带补的两处既有缺口**（否则入盘的根近半是死条目）：
  - `BN_LIMBS 80→128`（bignum 上限 2560→4096 位）：公共根里 **59 张是 RSA-4096**，原上限让它们连解析都过不了。
  - x509 补 **sha384WithRSAEncryption**（OID …010C）映射＋验签分支：**20 张公共根**以此自签，原先未映射。
- 客机侧上限：`store_buf` 512 KiB 静态缓冲，超限 fail-closed（不截断加载）；根库首次握手时读入并缓存（`[TLS] castore bytes=` 只打一次）。

## 2. 验链实现（tls.c / tls13.c 共用 x509.c 新逻辑）

- 链签名自叶向上逐级验证（既有逻辑不动）；**新增中间证书资格检查**：链中 index ≥ 1 的证书必须带 BasicConstraints CA:TRUE（x509 解析新增 `is_ca` 字段，解析 2.5.29.19 扩展；无扩展/v1 证书按非 CA 处理）。
- **锚定**（新 `x509_store_anchor()`）：拿链顶证书的 issuer 名在根库里逐条找候选——subject 名全等 ∧ `is_ca` ∧ 用**库内候选的公钥**验链顶证书签名，三者全过即锚定。服务器即使把根也发来，信任也只来自库内条目的密钥，与线上副本无关；库里找不到 → 拒绝（`untrusted`）。
- **锚点有效期并入校验**：锚定根的 notAfter 参与整链有效期窗口检查（过期根签的链按 `cert-expired` 拒）。
- 1.2（tls.c）与 1.3（tls13.c `t13_process_certs`）两条路径同规则；失败标签沿用既有集合：`untrusted`（无锚/断链/中间非 CA）/`hostname`/`cert-expired`，未新增标签。

## 3. TOFU 旧路径处置：**整段删除，无降级保留**

- 删除：`/CA.DER` 读取与逐字节比对、自签要求、pinned-root 逻辑（tls.c 的 `load_ca`/相关分支、tls13 的 unpinned 回退语义）。
- 握手成功行里的 `pinned=` 字段保留打印位（o163/o164 harness 的既有判据格式），语义改为「根库已加载」（store_ok，本步后恒与根库在盘绑定）。不存在任何默认关闭的调试后门——默认且唯一行为就是根库验链；根库缺失/损坏/超限一律握手失败 `untrusted`。

## 4. 验收（tools/qemu_o166_test.py，7 轮同一引导，本地三级链 rootA→interA→叶）

证书资产：`~/workspace/.scratch-o61/o166-tls/`（gen_certs.py 生成，rootA 已入 test_roots）。测试页 79 B。

| 轮 | 场景 | 结果 |
|---|---|---|
| 1 | TLS 1.3，三级链完整发送（叶+中间） | ✅ suite 0x1302，取页 79 B |
| 2 | TLS 1.2 ECDHE-RSA，同链 | ✅ suite 0xC02F，取页 79 B |
| 3 | TLS 1.3，根直签叶（两级链） | ✅ suite 0x1302，取页 79 B |
| 4 | 陌生根 rootB 签发（不在库） | ✅ 拒：`untrusted`，无 https ok |
| 5 | 断链（只发叶、扣中间） | ✅ 拒：`untrusted`（根库只给信任锚、不补链） |
| 6 | 主机名不符（SAN=10.0.2.99，访问 10.0.2.2） | ✅ 拒：`hostname` |
| 7 | 叶过期（TLS 1.2） | ✅ 拒：`cert-expired` |

服务器侧日志与客机侧逐轮对上（TLS 版本/套件一致；负例均为客机在 Certificate 验证后断开）。

**回归**（信任迁移后，见 §5）：
- `qemu_o163_test.py` **9/9 PASS**（ECDHE-RSA 0xC02F / ECDHE-ECDSA 0xC02B / 静态 RSA 0x003C 三轮不变）。
- `qemu_o164_test.py` **12/12 PASS**（1.3 RSA 0x1301 / 1.3 EC 0x1301 / 1.3 RSA 0x1302 / 1.2 回退 0xC02F 四轮不变）。

## 5. 验收套件的信任迁移（o163/o164 怎么过的新口径）

两套老验收用的是本地自签服务器证书（openssl s_server 的 cert.pem / ec-cert.pem 与 python 服务器同源）。查明其形状：subject==issuer 的自签证书且**均带 BasicConstraints CA:TRUE**。正解迁移：把这两张服务器证书的 DER（`tools/test_roots/o163-rsa-server.der` 779 B、`o163-ec-server.der 401 B）连同 o166 的 rootA 放进 `tools/test_roots/`，maker 把它们与公共束一起打进 `/CA.BND`——两套回归从此走与真实站点完全相同的根库锚定路径（单证书自签链锚定在库内自身条目上）。**没有为绿灯放松任何校验**：迁移前后两套的握手/取页/洁净判据原样。

## 6. 对装机镜像的影响（诚实口径）

- 已进：`/CA.BND` 随 `make_ext2_root.py` 生成的根卷分发——测试盘、NAS 回归盘均自动带上；根库后续可经在线更新通道替换（它只是根卷上的一个普通文件）。
- **差一步未进**：安装镜像路径（`src/install.c`）只写 ESP 内核双槽并对目标数据分区做 `ext2_format` 全新格式化（仅播种校验用的 /ALEXOS.TXT），**不从任何源卷播种根文件**——所以经安装器装出的系统暂时拿不到 `/CA.BND`（其 TLS 会因根库缺失一律 `untrusted`，fail-closed 不放行）。补法明确：install.c 增加一步把镜像自带根库写入目标根卷，或随在线更新包下发根库文件；本步未做，已立差距条目。
- 镜像体积影响可忽略：根库 131,407 B；内核 EFI 因 512 KiB 根库缓冲与 bn 加宽增长，但仍在 SELFIMG_CAP（8 MiB）内（验收构建 5,348,352 B）。

## 7. 边界（如实声明）

- 不做证书吊销（CRL/OCSP）、不做 CT 日志、不做 AIA 中间证书自动下载——链必须由服务器发全，这是浏览器通行前提（断链反例即按此拒）。
- 不支持 P-384/P-521 曲线与 SHA-1 签名：公共束中 36 张 P-384 根只能解析不能锚定、4 张根不可解析——真实站点若只锚在这些根下仍会被拒，这是已知的下一步缺口，不在本步口径内。
- RSA-4096 验签走简单 bignum（二进制长除法），比 2048 明显慢；握手级频率下可接受，锚定扫描只对「名字先对上」的候选做验签，不拖慢无关握手。
- HTTPS 读缓冲 512 KiB、fetch/XHR 的 https 与 cookie-over-HTTPS 仍未做（o158 差距条目原样保留，后续步）。

## 8. 改动清单与证据

代码：`src/x509.h`（+is_ca、+X509_SIG_RSA_SHA384、+x509_store_anchor 声明）、`src/x509.c`（BasicConstraints 解析、SHA-384-RSA 映射/验签、锚定搜索）、`src/tls.c`（删 TOFU、/CA.BND 加载、锚定＋中间 CA 校验）、`src/tls13.c/.h`（同规则接入）、`src/tls.h`、`src/net.c`（信任模型注释）、`src/bignum.h`（BN_LIMBS 128）。
工具：`tools/make_ext2_root.py`（生成 /CA.BND）、`tools/test_roots/*.der`（3 张测试根）、`tools/test_castore_host.c`（宿主预检）、`tools/qemu_o166_test.py`（新验收）、`~/workspace/.scratch-o61/o166-tls/o166_server.py`＋`gen_certs.py`。
证据：`results/o166-round{1..7}-serial.log`（七轮客机串口）、`results/o163-round{1..3}-serial.log`、`results/o164-round{1..4}-serial.log`（回归串口，本轮覆盖刷新）、运行日志 `~/workspace/.scratch-o61/o166-logs/`。
