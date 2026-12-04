# O14 报告：商店流式安装 + SHA-256 完整性校验（2026-10-22）

用户令："继续做把" → 按 O13 收官菜单第一项开工：商店包上限 + 签名。
口径：做的是**完整性校验**（目录清单里带包的 SHA-256），不是 PKI 发布者签名。

## 做了什么

**1. SHA-256（src/sha256.c/.h）**
- FIPS 180-4 流式实现（init/update/final）+ sha256_hex。
- 宿主机向量测试 tools/sha256_host_test.c：空串、"abc"、56 字节填充边缘、
  1MB 'a' 以 997 字节分块流式——四组全对；已并入 test_storage_host.sh。

**2. 流式 HTTP（src/net.c）**
- 新增 net_http_get_cb(url, sink, ctx)：响应边到边排空 tcp_rxbuf，
  正文经回调交付，chunked 增量解码（chunkdec 状态机）。
- 旧 net_http_get 一字未动（browser/目录/ush fetch 的已验证路径零风险）。
- **连带修复一个真 bug**：net_tcp_input 在段跨越缓冲满界时只拷 n 字节
  却把 rcv_nxt 按整段推进，被丢的尾巴永久消失——这正是当年 16KB 硬顶
  的成因（缓冲路径靠"文件小于缓冲"掩盖至今）。改为只推进实际收下的
  字节数，丢尾由对端重传补回。缓冲路径行为不变（仍取前 16KB）。

**3. 商店（src/store.c）**
- 目录格式向后兼容：第 5 字段可选 = 包的 SHA-256（64 位十六进制，
  非法则按无哈希处理）。
- 安装改流式：先删旧文件（修旧实现的残尾隐患）→ 建空文件 → 回调内
  首块验 ELF 魔数、sha256_update、fs_write_range 区间追加；上限从
  16KB 抬到 vfs 单文件上限 262,144B；任一步失败删残文件并报错。
- 装完比对哈希：不符 → 删文件 + 状态栏 "SHA-256 mismatch - install
  refused" + 串口 "[STORE] rejected NAME sha256 mismatch"。
- 串口留痕："[STORE] installed NAME bytes=N sha256=ok|none"。

## 验收（tools/qemu_o14_test.py，12/12 PASS，约 46–58 秒）

宿主 HTTP 伺服三条目录：BIGCLK = CLOCK.ELF + 40,000 字节填充 =
42,256B（旧上限的 2.6 倍）带正确哈希；BADCLK 同文件配全 0 哈希；
CLOCK 无哈希字段。

- 目录解析 3 条 ✓；BIGCLK 安装成功（bytes=0000A510、sha256=ok）✓
- 大包运行 CLOCK-OK ✓、时钟窗关闭 ✓
- BADCLK 两次点击两次拒装（证明没落盘成 Run）✓
- CLOCK 无哈希照装 sha256=none ✓；storagetest 收尾 PASS ✓
- 首跑曾失败：大包只收到 16,181B 后哈希不符被拒——定位为上文
  rcv_nxt bug，修复后一次通过。校验链本身在首跑就工作正确。

## 全量回归

18 套 QEMU（persistence/install/power/O2–O10/O12/O12B/O13/O13C/O13D/
O14）+ 宿主机 7/7（新增 SHA256 HOST TEST）+ 探针 6 场景 0 False。
两处初跑红、单独复跑均 PASS：
- power：未设 LONGOS_QEMU_LOG_DIR 时脚本长路径 artifacts 的监视器
  socket 超限（老毛病）；regress_o14.sh 已给它钉 /tmp/lqPow。
- o14 CLOCK_CLOSED：满载时关窗点击时序抖动；测试已加一次重试点击。

EFI 606,720B；全量 diff 128 文件 / 21,163 行；安装镜像已刷新。

## 诚实的边界

- 校验信任根在目录清单本身：目录说什么哈希就比什么，没有发布者
  签名/证书链；目录走明文 HTTP，可被中间人同时篡改包与哈希。
  真签名（Ed25519 + 目录签名）可做下一轮。
- vfs 单文件上限仍是 262,144B——商店包只是与之齐平，未破此限
  （破限是"流式读写"候选轮的事）。
- 流式 GET 仍是单连接、HTTP/1.0、无 TLS、无断点续传；15 秒总超时
  + 数据后 2 秒闲置收口，慢速大包可能被掐（当前上限 256KB 下实测无碍）。
- net_buf 广播窗口固定通告 8192，未做窗口缩放。

## 产物

- 报告：results/o14-report.md；回归日志：results/o14-regression.log
- 介质：results/LongOS-4.19-install.img（已刷新）；diff：results/longos419-full.diff
- 代码：src/sha256.c/.h、src/net.c（net_http_get_cb + rcv_nxt 修复）、
  src/store.c、tools/qemu_o14_test.py、tools/sha256_host_test.c
