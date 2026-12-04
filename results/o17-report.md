# O17 报告：Ed25519 真签名（2026-10-22）

用户在 O16 收官菜单上选"做" → 第一项：把 O14 的完整性校验升级
为发布者签名。O14 的信任根是明文目录本身（中间人可同时换包和
哈希）；本轮起，商店只认发布者私钥签出的包。

## 密码学（全部先在宿主机验透才进内核）

- **SHA-512**（src/sha512.c）：FIPS 向量四组全过（有一组是我手抄
  的期望值漏字，改由 hashlib 生成后 PASS）。
- **Ed25519 验证**（src/ed25519.c，只验不签）：2^51 肢域算术 +
  u128 乘法、扩展坐标 Hisil 加法/倍点公式、双重标量乘、h mod L
  逐字节折减。常量由 tools/build_ed25519.py 从曲线定义生成
  （d、sqrt(-1)、基点、L），生成时断言基点压缩等于 0x5866...66。
- 验证强度：RFC 8032 TEST 1 向量过；与 openssl 交叉验证 60/60
  （12 个随机密钥/消息的正签全过，翻位/换钥/改消息 48 个全拒）。

## 系统集成

- **发布者密钥**：Ed25519 密钥对，私钥在 OS 源码树之外
  （~/workspace/longos-419/publisher_ed25519.pem），公钥编译进
  src/pubkey.h。tools/sign_catalog.py 一条命令给目录补齐
  SHA-256（第 5 字段）+ 签名（第 6 字段，128 位十六进制）。
- **商店**：安装流式落盘 → SHA-256（如有）→ 若带签名：从磁盘
  流式回读整包过 Ed25519 验签；不符删包拒装（"[STORE] rejected
  NAME bad signature"），通过记 "sig=ok"；无签名包照常装
  （"sig=none"，向后兼容）。字段按长度识别（64=哈希/128=签名）。
- **公钥覆盖**：根目录放 /PUBKEY.HEX（64 个十六进制字符）即覆盖
  编译内置钥——配发与轮换走一个文本文件，验收也靠它注入测试钥。

## 验收（tools/qemu_o17_test.py，8/8 PASS，约 82 秒）

- 客机内 write /PUBKEY.HEX 注入测试公钥（若覆盖不生效，正签包
  会被内置钥拒掉——该检查隐含验证了覆盖链路）。
- GOODAPP（42,256B，哈希+测试钥签名）→ 安装 sig=ok 并成功运行。
- EVILAPP（中间人场景：内容与目录哈希完全自洽，签名出自攻击者
  钥匙）→ 连拒两次。
- NOSIG（无任何可选字段）→ 照常安装 sig=none；storagetest PASS。

过程三跤（均为测试脚手架问题，系统本体一次未改）：
1. pflash 顺序写反（VARS 在前）→ OVMF 不启动、串口零字节；
2. 点击用了自创的"角落校准"，落点全偏到终端上——改回 O15 的
   位置追踪相对移动；
3. 两个断言字符串凭记忆写错（catalog apps= / CLOCK-OK window
   open），均按串口原文修正。

## 全量回归

21 套 QEMU（含新增 o17）+ 宿主机 8/8（新增 sha512/ed25519 两套）
+ 探针 6 场景全绿。o4 在满载下心跳采样 FAIL 一次，单独复跑
PASS（hearts 2045/2912），裁定负载抖动。

EFI 642,560B（密码学 +13,824B）；全量 diff 146 文件 / 23,575 行；
安装镜像已刷新。

## 诚实的边界

- **无签名的包仍可安装**（状态行会如实标注 unsigned）：签名是
  "带了就必须验过"，不是"没签一律拒"。要改成强制签名只需在
  商店加一条策略，但那会打掉本地自制目录的便利——留给用户拍板。
- /PUBKEY.HEX 覆盖意味着：能往系统盘根目录写文件的人能换信任
  钥。这是配发/轮换的设计口子，与"磁盘已被攻陷不在威胁模型内"
  一致（同 apt 的 trusted keyring 文件）。
- 验签未做小阶点/扭曲线加固检查（cofactor 相关）：对"发布者签
  什么装什么"的商店模型，伪造签名仍需私钥，不构成实际绕过；
  但严格 RFC 8032 验证器会多查一步，这里没做，明说。
- 私钥现在就放在助手工作区里（publisher_ed25519.pem）：这是
  开发期安排；真要发布，私钥应离线保管，只把 sign_catalog.py
  的产物（已签目录）分发出去。
- 验签在安装时对整包做（最大 16MiB 流式回读），运行已装应用时
  不复验——被本地改过的已装文件不在本轮防护范围（同 O14 口径）。

## 产物

- 报告：results/o17-report.md；回归日志：results/o17-regression.log
- 介质：results/LongOS-4.19-install.img（已刷新）；diff：results/longos419-full.diff
- 代码：src/sha512.c/.h、src/ed25519.c/.h、src/ed25519_const.h、
  src/pubkey.h、src/store.c；tools/build_ed25519.py、
  tools/sign_catalog.py、tools/sha512_host_test.c、
  tools/ed25519_host_test.c、tools/qemu_o17_test.py
- 私钥：~/workspace/longos-419/publisher_ed25519.pem（树外）
