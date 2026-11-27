# 添加账号扫码失败 · 诊断记录与工具（qr_probe / qr_render_check）

本文记录 2026-11-27 对「添加账号：手机米游社 App 扫 Bh3_Scanner 的码失败」的取证结论，
以及两个诊断工具的用法。结论会随新证据更新。

## 已用无手机实验排除的原因

以下结论全部来自对真实服务器的对照实验（不涉及任何账号数据）：

1. **主机 / 分区不是问题**。`hk4e-sdk/hk4e_cn`（取码）、`api-sdk/bh3_cn`（scan/confirm）等
   组合取的票据，在**四个查询端点都能查到**（`Init`），票据存储全局共享。
2. **接口与请求头形状有效**。当前程序的请求头与上游 MHY_Scanner v1.16.1（在用工具）逐字一致；
   `retcode=-102`（缺 device/空 body）、`-103`（app_id 不存在）、`-104`（票不存在）、
   `-105`（device 不匹配）、`-106`（过期）均与预期语义相符。
3. **scan 接口接受我们的票**。对取来的票直接调 `api-sdk/bh3_cn/combo/panda/qrcode/scan`
   （无鉴权，模拟手机扫码第一步）返回 `retcode=0`，并给出
   `data.passport_qr_url`（`login-platform/mobile.html?tk=…&token_types=1#/login/qr`）；
   重复 scan 返回 `-107`（已被使用），之后 query 变为 `Scanned`——票据状态机完全正常。
4. **二维码内容与渲染均正确**。服务器返回的 URL 为 156 字节纯 ASCII（`app_name` 已是
   `%E5%B4%A9%E5%9D%8F3` 百分号编码），与上游 `test_gui.cpp` 里真实游戏码样例的形状
   **完全一致**（同样有 `bbs=true`）。`qr_render_check.exe` 按主程序
   `renderQrPixmap` 的参数渲染后，OpenCV 检测器与微信引擎都能把像素解回
   **与原 URL 完全一致**的字符串。

## 修复过的真实缺陷

- **qr_probe 的 `\u0026` 解析 bug**：服务器把 URL 中的 `&` 转义为 JSON 的 `\u0026`；
  旧版简易提取器只「跳过反斜杠」，解出 `u0026`，导致旧探针生成的 PNG 内容是坏 URL，
  手机必报失败。已改为 `tools/json_extract.hpp` 的完整转义解码（主程序用
  QJsonDocument，不受此影响）。

## 结论与当前假设

我们的票、渲染、接口全部验证通过，`qr_probe` 旧版的坏 PNG 是确认过的一个失败源。
**实测（2026-11-27）：票据真实存活 ≈110 秒（±5s），而 URL 的 `expire` 参数写的是
+120 小时**——主程序按该参数显示倒计时（432000 秒）且从不自动刷新，取码后超过
约两分钟才扫，手机扫到的就是已作废的票，报「扫码失败 / 已失效」。这与真实游戏
客户端持续自动刷新二维码的行为相符。

**已修复**（`src/flow/add_account.cpp`）：会话在票被服务端作废（query 返回 -106、
状态 `Expired` 或到达实测 TTL）时自动重新取码并重发 `QrReady`，对话框随之重绘；
倒计时按实测 TTL 显示；对话框文案注明「二维码约两分钟有效，过期会自动刷新」。
`protocol_tests` 新增了「取码 → 作废 → 重取 → 确认成功」的用例。

剩余可能（若自动刷新后手机仍报失败）：

- 手机 App / 账号侧的限制（对照实验：扫游戏客户端自己显示的码）。

## 工具一：qr_probe（需要手机配合）

把「主机 × game_biz」四种组合各取一次码，跨分区查询，然后每张图等 40 秒看手机扫码反应。
运行：

```powershell
cd "D:\Project\DeepSeek Project\Bh3_Scanner\build-local\Debug"
.\qr_probe.exe
```

- 按提示用米游社依次扫 `qr_probe_A.png` → B → C → D（每张 40 秒）；
- 全程输出同时写入 `qr_probe_log.txt`，结束时停住等回车；
- 只打印 ticket 前 4 位，没有 token。

## 工具二：qr_render_check（不需要手机）

取一张真实票，按**主程序的渲染参数**（CORRECT_LEVEL_M、version=0、4 模块静区、248px
最近邻）生成 `app248.png` 与 `probe480.png`，再用 OpenCV 与微信引擎解码回环。
全部输出「与原 URL 完全一致」即渲染管线无问题。

```powershell
cd "D:\Project\DeepSeek Project\Bh3_Scanner\build-local\Debug"
.\qr_render_check.exe
```

**当前最有用的测试**：跑完直接用手机米游社「扫一扫」扫 `app248.png`——
这是一张刚取的、状态 `Init`、渲染已验证的有效登录码。**注意：票据真实存活约 110 秒，
PNG 只在运行工具后约两分钟内有效**，别扫以前生成的旧图：

- 能进「确认登录」页 → 整条链路没问题，回到主程序重试添加账号即可；
- 仍报失败 → 同时告诉我**扫游戏客户端自己的码**是否成功，用来区分手机/账号侧问题。

## 最终修复（2026-11-27，三处）

1. **自动换新码**：见上文「结论与当前假设」。`protocol_tests` 有对应用例。
2. **换 stoken 协议切换**：手机扫码、确认都成功（探针 A/B/C/D 四组合全部
   `Scanned → Confirmed`），但确认后的 `getTokenByGameToken` 被服务器拒绝
   （"请升级应用版本或删除账号后重新登录，网页场景可前往 user.mihoyo.com 完成操作"）。
   添加账号流程已改为 **passport QRLogin 协议**（与上游 MHY_Scanner v1.16.1 一致）：
   - `POST passport-api.mihoyo.com/account/ma-cn-passport/app/createQRLogin`
     （headers：`x-rpc-app_id: dw9y09jqjpxc` + `x-rpc-device_id`）→ `data.url` +
     `data.ticket`；
   - `POST .../app/queryQRLoginStatus` 轮询 `status`：`Created` → `Scanned` →
     `Confirmed`（`user_info.aid/mid` + `tokens[token_type=1].token` = stoken）；
   - 不再调用 `getTokenByGameToken`。`client.hpp` 新增 `PassportQr`/`PassportState`
     与 `createPassportQr`/`queryPassportQr`；`exchangeGameToken` 保留未删，
     备用于其他流程。
3. **query 发空 body 的真 bug**：`queryPassportQr` 曾在**发送前**调用
   `secret::clear(request.body)`，把请求体安全擦除了——服务器收到空 body 回
   `-3001 参数不合法`（`tools/passport_live_check.cpp` 原始请求与封装层对照复现）。
   该错误又被一刀切映射为"票据失效"→ 程序不到两秒换一个码，40 次后触发服务器
   限流"操作频繁请稍后重试"。修复：`clear` 移到发送后；错误分类精细化（只有
   `-3501`"票据已失效"才换新码，其余错误重试 3 次后停止并透传服务器原话）；
   连续 5 次换码熔断，杜绝任何未来 bug 再次触发限流。

## 游戏登录确认链路（2026-11-27 重写，待真机验证）

「日常登录」（扫游戏屏幕上的码）同样弃用 `qrcode/confirm + proto Account`，改为上游
MHY_Scanner v1.16.1 的官服流程（已用假 stoken 验证请求形状：端点存在、形状被服务器
认证层接受，假凭据返回 `-100 登录状态失效`）：

1. `panda/qrcode/scan`（无鉴权，body 带 `passport_app_id`）→ 响应 `data.passport_qr_url`
   （`login-platform/mobile.html?...tk=<uuid>&token_types=1#/login/qr`）；
2. passport `scanQRLogin` → passport `confirmQRLogin`，两步同一 body
   `{ticket: <tk>, token_types: ["1"]}`，认证用 `Cookie: stoken=...;mid=...`。

顺带修复 `net/url.hpp` 的 `parseUrl`：URL fragment（`#/login/qr`）此前被并入 query，
导致 `token_types` 取到 `1#/login/qr`。fragment 现按 RFC 3986 截断，`testUrl` 有用例。
`exchangeGameToken`/`gameToken`/`createLoginQr`/`queryLoginQr` 已无调用方，保留备用。

## 真机现象记录

- **2026-11-28 扫码登录后游戏端显示「Bilibili服」分组**：确认请求协议与上游
  MHY_Scanner v1.16.1 逐字段一致（scanQRLogin/confirmQRLogin 用 BBS app_id +
  stoken cookie，token_types 从 passport_qr_url 提取 =1=SToken，语义见
  mihoyo-api-collect）。游戏端区服选择界面按渠道分组（安卓国服/Bilibili服等），
  默认高亮了 Bilibili 分组但分组下无服务器，用户手动选「安卓国服」后可继续。
  待确认：是否每次登录都如此；用户米游社账号是否绑定过崩坏3 B 服角色（米游社
  支持绑定 B 服角色，可能影响游戏端默认分组）。若确认与协议相关，候选修复是给
  scan/confirm 请求补渠道维度（x-rpc-game_biz: bh3_cn），但上游未带、暂不动。
- **2026-11-28 01:13 起扫码器"不识别"的真因（已修复）**：`Async` 单例的线程归属
  取决于第一次调用 `instance()` 的线程。先开过添加账号对话框时它在 GUI 线程
  （一切正常）；vault 已有账号、跳过添加直接扫描时，首个调用来自采集线程——
  所有 queued 事件投进采集线程的事件循环（不存在），UI 永远收不到
  「已找到游戏窗口」和识别结果。修复：`Async::post` 改投 `QCoreApplication::instance()`
  （恒在 GUI 线程），`main()` 启动时立即绑定单例。复现/验证工具
  `scanner_live_check.exe`（产品同款 Scanner 类）证明发现与采集层自始正常。
  教训：Qt 单例 QObject 的线程亲和性必须显式绑定，不能依赖首个调用者。
