# AI 助手里程碑报告（里程碑 O63，验收编号 o69，2026-10-26 收官）

用户点题：“能不能把智能 AI 助手内置进系统，可以的话就直接做。”结论：已内置并验收通过。

## 交付内容

- **新应用「AI 助手」**（src/ai.c，桌面窗口 W_AI）：上方三个配置按钮（端点/密钥/模型），中间对话记录（自动换行、滚轮/PgUp/PgDn 回看，保留最近 10 条），底部输入行。
- **启动入口**：启动器新增第 10 块磁贴 “AI Chat”（菜单相应增高，Reboot/锁定/Power 顺延）；ush 命令 `gui ai` 亦可打开。
- **输入法**：输入行接入既有拼音 IME（Ctrl+Space 开关、数字选词、联想），可直接打中文提问；英文走 easc 全字符集。
- **配置 /AI.CFG**：`url=` / `key=` / `model=` 三行，桌面 prm 表单 kinds 10–12 编辑（表单缓冲区 48→192，kinds≥10 放开 URL/密钥全字符集 `:/.?=&%+~#@…`）；密钥掩码显示、空提交保留旧密钥（沿用 Geph 表单语义）。默认端点 DeepSeek 兼容接口、模型 deepseek-chat——换任何 OpenAI 兼容端点（OpenAI、本地 ollama 等）改端点即可。
- **调用链**：Enter 发送 → 组装 `{"model":..,"messages":[{"role":"user","content":..}]}`（JSON 转义完备）→ http 走 slotted TCP＋DNS（字面 IP 先行 net_parse_ip），https 走既有 TLS 1.2 客户端 → 回包处理 chunked 解码、自研 JSON 字符串扫描取 `choices[0].message.content`（含 \u 转义/代理对解码），错误时取 `error.message` 以中文呈现。
- 发送为同步阻塞（与浏览器加载同模式），状态行显示“正在请求 AI…”。

## 验收（tools/qemu_o69_test.py，8/8）

宿主机跑模拟 OpenAI 兼容服务（ThreadingHTTPServer，客机经 slirp 10.0.2.2 到达），全程真实 UI 操作：

| 检查 | 结果 |
|---|---|
| BOOTED（AHCI PASS 标记） | ✅ |
| AI_OPEN（`gui ai` 开窗） | ✅ |
| AI_PROMPT（点端点按钮开表单） | ✅ |
| AI_CFG_SAVED（退格清预填＋敲入 mock 端点 URL 保存） | ✅ |
| AI_POST_SEEN（串口 `[AI] POST 10.0.2.2/v1/chat/completions`） | ✅ |
| AI_REPLY_OK（`[AI] reply ok len=0x29 : MOCK-REPLY-42 …`，回复落入对话区） | ✅ |
| AI_REQ_WELLFORMED（服务端实收 body 含 `"model":"deepseek-chat"` 与 `"content":"hello mock"`、路径正确） | ✅ |
| NO_TRIPLE | ✅ |

桌面回归：o13 10/10（首跑 BOOT_READY 老抖动、复跑满分）、o22 18/18。

## 诚实边界

- **单轮对话**：每次只发当前问题，不带上下文（多轮上下文/流式输出未做，可后续加）。
- **真端点未实测**：验收用宿主机 mock（http）。https 路径与浏览器共用同一 TLS 客户端（已在 O39 实测过真实站点），但 AI 的 POST+TLS 组合未对真实公网端点打过——需要用户填自己的 key 后在设置里实测一次；沙箱出口的 MITM 环境对直连客户端不友好，用户家庭网络为标准路径。
- 发送期间桌面短暂阻塞（大回复最长约数十秒读超时上限 40×300 ticks 分片），与浏览器加载一致。
- 对话记录不落盘，关窗/重启即失（/AI.CFG 配置落盘）。
- 安装镜像已刷新（exFAT 数据卷＋AI 助手版）。
