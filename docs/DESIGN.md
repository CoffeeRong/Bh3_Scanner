# Bh3_Scanner 软件详细设计（0.4.0 目标）

## v0.5.2 的设置与登录流程

此前界面和账号库分别解析数据目录。两者可能选择不同的目录，登录线程也可能在读取 B 服设置时遇到界面修改。现在主程序统一选择目录，登录任务在启动时取得本次设置的副本。每轮扫描的编号用于过滤旧事件。

```mermaid
flowchart TB
    subgraph before["v0.5.1"]
        A[启动入口] --> B[设置和缓存目录]
        C[账号库] --> D[再次读取环境变量]
        E[设置页] --> F[共享的 B 服配置]
        G[登录线程] --> F
        H[采集回调] --> I[当前会话]
    end
    subgraph after["v0.5.2"]
        J[启动入口] --> K[解析数据目录]
        K --> L[设置和缓存]
        K --> M[账号库]
        N[设置页] --> O[本次登录的配置副本]
        O --> P[登录线程]
        Q[采集回调和延迟任务] --> R{扫描编号相同}
        R -->|是| S[当前会话]
        R -->|否| T[忽略]
    end
```

旧版 `BH3_VAULT_DIR` 仍可单独指定账号库位置。有效的 `BH3_DATA_DIR` 优先。新库已存在时保留旧库，只有本次复制并成功读取的旧库才会清理。

## 历史设计

> **修订说明（v0.5，2026-11-29）**：本文的「C3 仅官服 / §7.9 B 服明确不做 / 决策 D5 不实现」
> 已在 v0.5 **全部废止**——B 服（B 站渠道服）的添加账号与游戏扫码登录均已实现并真机验证。
> v0.5 的设计、协议取证、实现状态与真机记录见 `drafts/DESIGN_V05.md`。本文其余部分
> （官服链路、状态机、采集、存储基线）仍然有效，作为历史基线与官服行为的回归依据。

> **v0.5.1 增补（2026-11-29）**：新增「登录成功后自动退出程序」。设置键
> `scan/auto_exit_after_login`（默认 false）；仅在登录成功且未处于关闭流程时，
> 延迟 1 秒经正常 `closeEvent` 退出；失败/取消不退出。判定逻辑见
> `src/scan/auto_exit.hpp`，接线见 `app/main_window.cpp` 的 `finishLogin`/`closeEvent`。

- 版本：草案 1（2026-11-27）
- 目标读者：接手实现的工程师（人类或 AI）、验收者
- 上位文档：`README.md`（0.4.0 已实现能力）、`UI_DESIGN.md`（界面）；原交接表已随仓库精简移除，本文保留对其第 6 节的编号引用作为历史语境
- 本文档回答一个问题：**把交接表第 6 节的 P0/P1 剩余项，逐条落到可实现的模块、接口、状态、时序与验收方法上。**

---

## 0. 文档定位

交接表描述的是"离线诊断原型"阶段，当前代码（0.4.0）已经实现了其中大部分 P0：真实协议客户端、账号持久化、状态机接入界面、登录/添加账号流程。因此本文不重复已有设计，只做两件事：

1. 固化**现状基线**（第 2 章），作为任何改动的回归起点；
2. 给出**剩余项的设计**（第 5–8 章），每条都能映射回交接表第 6 节的行号。

不在本文范围内：真实游戏环境的兼容性结论（只能实测得出）、B 服协议实现（设计上明确不做）。

---

## 1. 设计约束与前提

| 编号 | 约束 | 来源 | 对设计的影响 |
|---|---|---|---|
| C1 | Windows 10 1903+ / Windows 11，MSVC x64，Qt6 Widgets，OpenCV（wechat_qrcode） | README | 只用 Win32 + Qt，不引入新第三方库 |
| C2 | DPAPI 仅当前用户可解密；凭据不落明文、不进日志 | README 安全边界 | 任何新增持久化（托盘状态、统计）都不得含 ticket/token |
| C3 | ~~仅崩坏3官服；B 服明确拒绝~~（v0.5 已支持，见开头修订说明） | README | — |
| C4 | 网络与识别不得阻塞 GUI 线程 | 交接表 P0/P1 | 新增功能一律走 `Async` 或采集线程 |
| C5 | 采集依赖 DXGI 桌面复制，受保护内容/独占全屏可能失败 | README | 必须有恢复路径，不得崩溃或静默假成功 |
| C6 | `src/session.hpp` 为不依赖 Qt/OpenCV 的纯逻辑，便于单测 | 现有代码 | 自动确认逻辑尽量放进纯逻辑层，UI 只做呈现 |
| C7 | 状态机所有回调携带 generation，旧会话结果一律丢弃 | 现有代码 | 新增回调必须沿用 generation 校验 |
| C8 | 不新增构建复杂度：保持 `scanner_core`（无 OpenCV）可被 `build-core` 单独构建 | CMakeLists | 新逻辑优先放 `scanner_core` 或 header-only |

---

## 2. 现状基线（可验证事实）

### 2.1 构建与测试

2026-11-27 实测（本机，`build-local/` 全新目录）：

```
cmake -S . -B build-local -A x64 -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows -DBUILD_QR_DIAGNOSTIC=ON -DBUILD_DESKTOP_APP=ON
cmake --build build-local --config Debug      # 成功
ctest --test-dir build-local -C Debug         # 10/10 通过
```

10 个测试：`core_tests`、`parser_tests`、`decode_age_tests`、`mock_flow_tests`、`integration_ports_tests`、`protocol_tests`、`dpapi_tests`、`vault_tests`、`qr_self_test`、`vision_tests`。

> 注意：仓库内旧的 `build/CMakeCache.txt` 记录的源码路径是 `D:/Project/Bh3_Scanner`，与当前路径不同，**直接复用会报 cache 不一致**，必须新开构建目录。这是踩过的坑，不是推测。

### 2.2 模块与依赖

```
app/            Bh3_Scanner.exe（Qt Widgets，含流程编排）
  main_window     三页界面 + 登录编排 + 采集/状态机接线
  add_account_dialog  添加账号二维码会话 UI
  async           工作线程 → GUI 回投（泄漏单例）
  qr_image        QR 渲染；style.hpp 为 QSS
        │
        ▼
scanner_capture (STATIC, 需 OpenCV + d3d11/dxgi)
  capture/display   DXGI 单显示器复制（尺寸重建、行步幅、丢失去重）
  capture/scanner   采集线程、窗口跟随、payload 去重（FNV-1a, 20s 窗口）
        │
        ▼
scanner_core    (STATIC, 仅 Qt6::Core + winhttp/crypt32/bcrypt)
  net/url, net/winhttp      TLS、禁重定向、超时、响应体上限
  mihoyo/client             二维码 fetch/query、换 stoken、取 game_token、scan/confirm、昵称
  account/model, account/store   Account/Channel；整库 DPAPI + 原子写 + 损坏隔离
  flow/login_flow           游戏登录 4 步状态与错误映射
  flow/add_account          添加账号扫码会话（轮询）
  （header-only）session.hpp / qr_parser.hpp / vision.hpp / backoff.hpp / decode_age.hpp
                 dpapi.hpp / account_vault.hpp / integration_ports.hpp
```

依赖方向严格单向：`app → scanner_capture → scanner_core`，反向引用不存在。`scanner_core` 不依赖 OpenCV，所以 `build-core` 能在没有 vcpkg OpenCV 的机器上跑协议/存储/状态机测试。

### 2.3 线程模型（现状）

| 执行体 | 生命周期 | 职责 | 与 GUI 的交互 |
|---|---|---|---|
| GUI 线程 | 进程 | Qt 控件、`Session` 全部方法与 `scanner_` 的 start/stop 调用 | — |
| 采集线程（`Scanner::Impl::thread`） | `start()` 创建，`stop()` join | 窗口发现（1s）、显示器刷新（2s）、DXGI 抓帧、每显示器按 `decodeIntervalMs`（默认 650）解码 | 通过 `Sink` 回调 → `Async::post` → 排队到 GUI |
| 网络工作线程（`Async::run`） | detached，不可 join | 登录 4 步阻塞请求（markScanned → gameToken → confirmLogin）、添加账号轮询 | 完成后 `post` 回 GUI，回调受 `QPointer` 保护 |
| 添加账号对话框会话 | 对话框生命周期 | `createLoginQr` + 轮询 `queryLoginQr` + `exchangeGameToken` | `notify` 回调 → `Async::post` |

三条不变量（改动必须保持）：

- **I1**：`Session` 只在 GUI 线程被调用，所有 worker 结果回 GUI 后携带 capture 时的 generation 再校验。
- **I2**：`scanner_.stop()` 可重复调用且会 join；`MainWindow::~MainWindow` 与 `closeEvent` 都会调它。
- **I3**：`Async` 单例故意泄漏，避免 shutdown 期间 worker 访问已析构的 dispatcher。

### 2.4 已实现 vs 交接表剩余项

| 交接表 §6 行 | 现状 | 本文档章节 |
|---|---|---|
| P0 确认安全边界、范围、目标环境 | 已明确：仅官服、仅崩坏3、不伪造成功 | §1、§11 |
| P0 真实协议与账号管理 | 已实现（`mihoyo/client`、`account/store`） | 基线 |
| P0 安全连接识别、状态机、接口、UI | 已实现主体；`integration_ports.hpp` 仍是草案 | §6、§8 |
| P0 账号持久化与迁移 | 已实现 DPAPI + 原子写 + 损坏隔离；**缺迁移/备份/密钥轮换** | §7.6、§11 |
| P1 自动确认、通知、托盘、自动开始/退出及配置 | **未实现** | §7.1–§7.4 |

> **0.4.1 状态更新**：托盘功能已在 0.4.0 实现（app/main_window 的 setupTray/updateTray/quitFromTray，
> 设置键 app/tray），但真机验证发现安全软件（火绒）拦截未知程序的托盘图标注册——纯 Win32
> Shell_NotifyIcon 对照（tools/notifyicon_test.exe）同样报拒绝访问。0.4.1 起设置页移除托盘入口、
> 关闭窗口一律退出进程，实现代码保留。信任本程序后，恢复设置页「后台」卡片即可按 §7.1–§7.4 验收。
| P1 去重与识别优化 | 部分实现（20s 定长窗口，非 TTL/LRU） | §7.1（TicketCache）、§7.7 |
| P1 后端鲁棒性（模式变化/热插拔/HDR/多 GPU/锁屏/优雅停机） | 部分实现（显示器 2s 刷新、丢失重建、退避）；**无 HDR/多 GPU/GDI 兜底，无优雅停机** | §7.5、§7.8 |
| P1 B 服 dispatch | 明确拒绝，无实现 | §7.9（设计为"不做"） |
| P1 Windows 回归及分发、CI | 手工构建；无 CI；A1–A13 未逐条验收 | §12 |
| P1 许可证与第三方依赖 | GPL-3.0 + 模型许可已带；未做合规审查 | §13 |

---

## 3. 系统架构

### 3.1 分层与职责边界

```
┌───────────────────────────────────────────────────────────┐
│ 表现层  app/main_window, add_account_dialog, tray_controller│
│  只做：呈现、把用户意图翻译成 Session/Controller 调用       │
├───────────────────────────────────────────────────────────┤
│ 编排层  app/session_controller（新增）, flow/*              │
│  只做：流程顺序、错误映射、自动确认策略、通知触发           │
├───────────────────────────────────────────────────────────┤
│ 领域层  session.hpp, ticket_cache.hpp, auto_confirm.hpp     │
│  纯逻辑，无 I/O、无 Qt Widgets，可单测                      │
├───────────────────────────────────────────────────────────┤
│ 基础设施 net/winhttp, account/store, capture/*, mihoyo/client│
└───────────────────────────────────────────────────────────┘
```

新增组件的放置规则（决定它们能否被 `build-core` 测试）：

| 组件 | 位置 | 理由 |
|---|---|---|
| `TicketCache` | `src/scan/ticket_cache.hpp`（header-only） | 纯逻辑，需要确定性单测 |
| `AutoConfirmPolicy` | `src/scan/auto_confirm.hpp`（header-only） | 纯逻辑 + 注入时钟 |
| `ShutdownGuard` | `src/scan/shutdown.hpp`（header-only） | 纯逻辑队列/计数 |
| `Notifier` 抽象 | 待抽（当前为 `MainWindow::notify()`） | 只有一个消费方时不值得加一层间接 |
| `TrayController` | 待抽（当前为 `MainWindow::setupTray/updateTray`） | 单窗口应用，抽出类只增加跳转成本 |
| `NotifierQt` | `MainWindow::notify()`（`QSystemTrayIcon::showMessage`） | 托盘气泡即 Windows 通知 |
| `Autostart` | `app/autostart.{hpp,cpp}` | 注册表 + QSettings |
| `GdiCapture` | `src/capture/gdi.{hpp,cpp}` | 需 GDI，放 capture 层 |

### 3.2 运行时视图

```
┌──────────── GUI 线程 ────────────┐        ┌──── 采集线程 ────┐        ┌── Async worker ──┐
│ MainWindow                       │        │ Scanner::run     │        │ LoginFlow        │
│  ├ SessionController             │◄──post─┤  emit(Event)     │        │  markScanned     │
│  ├ Session (纯逻辑)              │        │  DisplayCapture  │        │  gameToken       │
│  ├ TrayController                │        │  GdiCapture(兜底)│        │  confirmLogin    │
│  └ Notifier                      │◄──post─┤                  │        │                  │
└──────────────────────────────────┘        └──────────────────┘        └──────────────────┘
        │ QSettings / accounts.dat (DPAPI)          │ DXGI / GDI
        ▼                                           ▼
   注册表 HKCU\...\Run（仅自启开关）            显示器 / 游戏窗口
```

GUI 线程上唯一允许的阻塞是模态对话框（确认登录、添加账号）。网络请求、解码、抓帧都不得出现在 GUI 线程。

---

## 4. 数据设计

### 4.1 Account（现状，保持兼容）

```cpp
struct Account {
    std::string id;          // 本地 UUID，主键
    std::string uid;         // 米游社 uid（纯数字）
    std::string mid;         // 换取 game_token 用
    std::string stoken;      // 长期凭据，DPAPI 保护
    std::string nickname;    // 显示用，截断 64
    std::string note;        // 用户备注，≤120
    Channel channel;         // Official / Bilibili（B 服仅存在于数据模型）
    int64_t createdAt, lastLoginAt;
};
```

### 4.2 账号库文件（现状）

- 路径：`%LOCALAPPDATA%\Bh3_Scanner\accounts.dat`（`Store::defaultPath`）
- 内容：JSON 数组 → DPAPI（当前用户）加密 → 临时文件 → `MoveFileEx` 原子替换
- 约束：读取上限 16 MB，最多 200 个账号；损坏时 `quarantine()` 重命名为 `accounts.dat.corrupt-<时间戳>`

**新增（P0 补齐）**：文件格式版本号。当前 JSON 无 `version` 字段，未来加字段无法迁移。设计：

```json
{ "version": 2, "accounts": [ ... ] }
```

读取时：无 `version` 视为 v1（对象数组格式），迁移后写回 v2；不可识别的高版本 → 只读模式 + 提示，不覆盖。写回前保留一份 `accounts.dat.bak`（同目录，DPAPI 加密，仅保留一份）。

### 4.3 设置项（QSettings，现状 + 新增）

| 键 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `scan/auto_start` | bool | false | 启动程序后自动开始扫描（现状） |
| `scan/auto_detect` | bool | true | 自动跟随游戏窗口（现状） |
| `scan/process` | string | `BH3.exe` | 游戏进程名（现状，正则校验） |
| `device/id` | string | 生成 UUIDv4 | `x-rpc-device_id`（现状） |
| `account/current` | string | — | 当前账号 id（现状） |
| `window/geometry` | QByteArray | — | 窗口几何（现状） |
| **`auto_confirm/enabled`** | bool | **false** | 自动确认总开关（新增） |
| **`auto_confirm/delay_ms`** | int | **5000** | 自动确认倒计时，钳制 3000–15000（新增） |
| **`auto_confirm/max_per_session`** | int | **3** | 单次扫描会话自动登录上限，钳制 1–10（新增） |
| **`tray/enabled`** | bool | **true** | 启用托盘（新增） |
| **`tray/close_to_tray`** | bool | **true** | 关闭按钮最小化到托盘而非退出（新增） |
| **`tray/notify`** | bool | **true** | 关键事件通知（新增） |
| **`startup/autostart`** | bool | **false** | 开机自启（写注册表 Run，新增） |
| **`startup/minimized`** | bool | **false** | 自启时直接进托盘（新增） |

原则：设置项读写集中在 `MainWindow::applySettings()` 与各控件 toggled 槽，**不要散落**。新增项必须同时进设置页，不允许"有键无界面"。

### 4.4 运行时缓存

| 缓存 | 位置 | 容量 | 生命周期 |
|---|---|---|---|
| 采集层 payload 去重（现状：`std::deque<pair<hash,time>>`，20s 窗口） | 采集线程 | 无上限（靠 20s 淘汰） | 线程内 |
| 会话层 ticket 去重（现状：`Session::seen_`，容量 32） | GUI 线程 | 32 | `start()/stop()` 清空 |
| **TicketCache（新增）** | `Session` 内 | 64 条，LRU | 会话内，条目按二维码自身有效期过期 |

---

## 5. 关键流程设计

### 5.1 添加账号（现状，作为参考基线）

```
GUI            Async worker                    mihoyo API
 │ 打开对话框      │                              │
 │───────────────►│ createLoginQr                 │
 │◄── QrReady ────│                              │
 │ 渲染二维码      │ 每 1.5s queryLoginQr          │
 │◄── Waiting ────│                              │
 │◄── Scanned ────│                              │
 │◄── Exchanging ─│ exchangeGameToken            │
 │◄── Account ────│ nickname(uid)                │
 │ 保存到 Store    │                              │
```

关键点：关闭对话框置 `cancel` 标志；每步之间检查 cancel，取消后不再发后续请求（现状已实现，`AddAccountSession::sleepInterruptibly`）。

### 5.2 游戏登录（现状，手动确认）

```
采集线程                GUI 线程                        Async worker
 识别 payload ──post──► onPayload
                        parseQr（域名/路径/票据/过期）
                        session.submitTicket(g, ticket)   ← 去重
                        session.scanResult(g, true)       → ConfirmPending
                        promptConfirm（模态）
                        用户点"确认登录" → session.confirm(g) → Confirming
                        runLogin ─────────────────────► markScanned
                                                        gameToken(stoken, mid)
                                                        confirmLogin(ticket, uid, token)
                        finishLogin(g, ok) ◄──────────── 结果
                        session.confirmResult(g, ok) → Success/Failed
                        600ms 后 resumeScanning()
```

超时/重试：当前**无重试**。设计：`Transport` 层已有超时；登录流程仅在 `ApiError::Kind::Transport/Http` 时由用户手动重试（不自动重试，避免重复 confirm 副作用）。二维码过期（-106）不重试，直接提示刷新。

### 5.3 自动确认（新增）

目标：识别到有效二维码后，倒计时结束自动完成登录，**但任何环节都可撤销**。

```
识别 payload
  → parseQr 有效 + 未过期 + 游戏=崩坏3 + 当前账号=官服
  → session.submitTicket(g, ticket, expiresAt)      （TTL 去重，见 §7.1）
  → autoConfirm.evaluate(ticket, now)               （见 §7.2）
      ├─ 不允许 → 走 5.2 手动确认（弹窗）
      └─ 允许   → session.scanResult(g, true) → AutoConfirmPending
                  启动 QTimer(delay_ms)，界面显示倒计时 + "取消"按钮
                  ├─ 用户取消 → session.cancelPending(g) → 回 Capturing，该 ticket 记入 suppressed
                  └─ 倒计时结束 → session.autoConfirmDue(g) → Confirming → runLogin
```

设计要点：

- **倒计时可撤销**是硬要求：不能出现"点了取消仍然登录"的竞态。取消路径与倒计时到期路径都在 GUI 线程，用 `generation` + `activeTicket` 双校验：`autoConfirmDue` 只在该 ticket 仍是 `activeTicket_` 时生效。
- **限流**：`max_per_session` 达到后本会话剩余二维码一律回落手动确认，并记一条日志「本次扫描已自动登录 N 次，后续需手动确认」。
- **失败即降级**：自动确认失败一次后，本会话关闭自动确认（避免反复触发同一故障）。
- **默认关闭**：`auto_confirm/enabled` 默认 false；开启时弹一次性风险确认对话框（说明"确认后游戏端直接登录，不再需要手机操作"）。

### 5.4 停止与退出（新增优雅停机）

现状：`closeEvent` 置 `shuttingDown_` → `stopScan()` → 保存 geometry → accept。`stopScan` 里 `scanner_.stop()` 会 join 采集线程（≤ 一帧，通常 <50ms）；但 `Async::run` 的 worker 是 detached，无法等待，只能靠 `cancel_` 让它自己退出。

设计：`ShutdownGuard`（`src/scan/shutdown.hpp`，纯逻辑）：

```
阶段 1  sealing   ：拒绝新的 startScan/runLogin/addAccount
阶段 2  cancel    ：cancel_->store(true)（网络与二维码会话）
阶段 3  join      ：scanner_.stop()（硬上限 3s，超时记日志并继续）
阶段 4  drain     ：等待 Async 在途任务计数归零（上限 5s）
阶段 5  persist   ：saveAccounts()、写 QSettings
阶段 6  terminate
```

`Async` 改造为**固定 1–2 工作的线程池 + 任务计数**（`pending()` 原子计数），保留"单例泄漏"语义以便 shutdown 期间 `post` 不回落到已析构对象。禁止在阶段 4 之后发起任何网络请求。

---

## 6. 状态机设计

### 6.1 现状（`src/session.hpp`）

```
Idle ──start()──► PreparingAccount
                      │accountReady(ok)
          ┌───────────┴────────────┐
          ▼ ok                     ▼ !ok
   WaitingForGame / Capturing    Failed
          │gameAppeared            │
          ▼                        │
      Capturing ◄──captureRecovered┤
          │captureLost             │
          ▼                        │
      Recovering ──────────────────┘
          │submitTicket(ticket)
          ▼
      Scanning ──scanResult(ok)──► ConfirmPending
          │scanResult(!ok)              │confirm()
          └──► Capturing               ▼
                                   Confirming ──confirmResult(ok)──► Success
          ▲                            │confirmResult(!ok)         │
          │ cancelPending()            └──────────────────────────► Failed
          └────────────────────────────┘
```

不变量（现状，必须保持）：

- **S1**：除 `start/stop/snapshot/setAutoDetect` 外，所有方法先校验 `g == generation_`，不匹配即 no-op。
- **S2**：`activeTicket_` 在 `stop/scanResult(!ok)/cancelPending/confirmResult` 时清空。
- **S3**：`seen_`（去重）在 `start/stop` 清空，容量 32，FIFO 淘汰。
- **S4**：网络操作（`Scanning`/`Confirming`）不被采集事件打断：`setAutoDetect/gameAppeared/gameClosed` 在这些状态下只改 `target_` 不改 `state_`（`captureLost` 也只在 `Capturing` 生效）。

### 6.2 扩展

新增状态 `AutoConfirmPending`（在 `ConfirmPending` 与 `Confirming` 之间）：

```
Scanning ──scanResult(ok, auto=true)──► AutoConfirmPending
              │ autoConfirmDue()            │ cancelPending()
              ▼                             └──────────► Capturing
          Confirming（后续同现状）
```

新增/修改的接口：

```cpp
enum class State { Idle, PreparingAccount, WaitingForGame, Capturing, Recovering,
                   Scanning, ConfirmPending, AutoConfirmPending, Confirming,
                   Success, Failed };

// 返回值语义变化：auto=true 时进入 AutoConfirmPending，否则 ConfirmPending
void scanResult(std::uint64_t g, bool ok, bool autoConfirm = false);

// 倒计时结束；仅当 ticket 仍为 activeTicket_ 时生效
bool autoConfirmDue(std::uint64_t g);

// 查询（供 UI 渲染倒计时与提示）
bool autoConfirmPending() const;      // state_ == AutoConfirmPending
std::string activeTicket() const;     // 调试/日志用，不得写入日志
```

`cancelPending` 需要同时接受 `ConfirmPending` 与 `AutoConfirmPending`，且把 ticket 记入 `TicketCache` 的 suppressed 集合（同一条码不再自动确认，但仍可手动确认）。

不变量新增：

- **S5**：`AutoConfirmPending` 下 `cancelPending()` 必须立即回到 `Capturing`，且之后到达的 `autoConfirmDue` 不得再进入 `Confirming`（靠 ticket 匹配 + generation）。
- **S6**：`scanResult(g, ok, auto=true)` 在自动确认被策略拒绝时不得进入 `AutoConfirmPending`，必须由调用方回落到 `ConfirmPending`（策略判断在 Session 之外，Session 只执行）。

---

## 7. 组件详细设计

### 7.1 TicketCache（去重 TTL + LRU）

**问题**：现状两层去重都不看二维码有效期——采集层固定 20 秒窗口，会话层固定 32 条 FIFO。若二维码有效期剩 3 分钟、用户刷新后重新识别同一条码，可能被误判为重复；反之窗口过期后同一条码又会被反复提交（服务器侧产生多余请求）。

**设计**（`src/scan/ticket_cache.hpp`，header-only，无依赖）：

```cpp
class TicketCache {
public:
    struct Entry { int64_t expiresAt; int64_t lastSeen; };

    explicit TicketCache(std::size_t capacity = 64);

    // 返回 false 表示应抑制（重复且未过期）
    bool admit(const std::string& ticket, int64_t expiresAt, int64_t now);
    bool suppressed(const std::string& ticket) const;   // 用户取消过的码
    void suppress(const std::string& ticket);
    void clear();
    std::size_t size() const;

private:
    // unordered_map<ticket, Entry> + list<ticket>（LRU 顺序）
};
```

规则：

- `admit` 命中且 `now < entry.expiresAt` → 抑制（返回 false），同时 `lastSeen = now`。
- 命中但已过期 → 淘汰后重新准入（返回 true）。
- 未命中 → 插入；容量超限按 LRU 淘汰最久未使用。
- 统一兜底：任何条目在 `now > entry.expiresAt + 60s` 后也可淘汰（防止异常大的有效期撑爆缓存）。
- 内存：ticket 为 24 位十六进制，64 条上限 < 4 KB。

**接入点**：`Session::submitTicket(g, ticket, expiresAt)` 用 `TicketCache` 取代 `seen_`；采集层的 20s 窗口保留（它只负责"同一帧不要每 650ms 重复投递"，与业务有效期无关），但把常量抽成 `Options::payloadHoldMs = 20000`。

**测试**：`tests/ticket_cache_tests.cpp` —— 重复抑制、过期后重新准入、LRU 淘汰顺序、suppress 集、容量边界、时间回退（`now` 变小不得误判）。

### 7.2 AutoConfirmPolicy

**设计**（`src/scan/auto_confirm.hpp`，header-only）：

```cpp
struct AutoConfirmSettings {
    bool enabled = false;
    int delayMs = 5000;        // 钳制 [3000, 15000]
    int maxPerSession = 3;     // 钳制 [1, 10]
};

enum class AutoConfirmDecision { Allow, Disabled, NotOfficialChannel, LimitReached,
                                 Suppressed, NotFresh, WrongGame, Expired };

class AutoConfirmPolicy {
public:
    void configure(const AutoConfirmSettings&);   // 内部钳制非法值
    AutoConfirmDecision evaluate(const QrPayload&, const account::Account&,
                                 const TicketCache&, int64_t now);
    void onAutoConfirmRan();     // 计数 +1
    void onAutoConfirmFailed();  // 本会话禁用（enabled=false，落临时位）
    void resetSession();
    int used() const;
};
```

判定顺序（短路，先拒绝后允许）：`enabled` → 渠道为官服 → 未达上限 → 未被 suppress → 二维码未过期 → 游戏为崩坏3。

"NotFresh"：识别结果必须来自**当前帧**。当前 `vision::decodeAdaptiveWithPayloads` 带 `decode_age`；若将来引入静止帧缓存，必须保证 `age == 0` 才允许自动确认（手动确认不限制）。这是 P0「确保识别为新鲜结果」的落点。

**测试**：`tests/auto_confirm_tests.cpp` —— 每个 `Decision` 一条用例、钳制行为、失败后本会话禁用、reset 后恢复。

### 7.3 TrayController

**设计**（`app/tray_controller.{hpp,cpp}`）：

```cpp
class TrayController final : public QObject {
    Q_OBJECT
public:
    enum class Icon { Idle, Scanning, Success, Error };
    explicit TrayController(QObject* parent = nullptr);
    bool available() const;                 // QSystemTrayIcon::isSystemTrayAvailable()
    void setIcon(Icon);
    void setTooltip(const QString&);
    void notify(const QString& title, const QString& body);   // 去抖，见 §7.4
signals:
    void showRequested();
    void toggleScanRequested();
    void quitRequested();
};
```

菜单项：`显示主窗口`、`开始/停止扫描`（文案随状态）、分隔线、当前账号（只读）、`退出`。双击托盘图标 = `showRequested`。

关闭行为（`closeEvent`）：

```
if (tray.enabled && tray.close_to_tray && tray.available() && !quitting_)
    → hide() + event->ignore() + notify("仍在后台运行", "双击托盘图标可重新打开")
else
    → ShutdownGuard 全流程 + event->accept()
```

`quitting_` 由托盘"退出"菜单或 `QApplication::quit` 置位，避免"点了退出又被最小化"的死循环。

图标资源：用 `QPainter` 现场绘制 16/32px 圆点（`#2f6bff` 扫描中、`#15803d` 成功、`#b91c1c` 失败、`#94a3b8` 空闲），避免引入 `.ico` 二进制资源与 GPL 之外的素材。

### 7.4 Notifier

**设计**（`src/scan/notify.hpp` 抽象 + `app/notify_qt.cpp` 实现）：

```cpp
enum class Notice { LoginSuccess, LoginFailed, QrExpired, CaptureLost, AccountExpired, UpdateAttention };
class Notifier {
public:
    virtual ~Notifier() = default;
    virtual void notify(Notice, const std::string& detail) = 0;
};
```

实现策略：

1. 优先 `QSystemTrayIcon::showMessage`（Windows 10/11 会转成系统通知，可能因"专注助手"被抑制，属于系统行为）；
2. 托盘不可用时，退化为窗口内活动日志 + 状态标题变色（**不弹模态框**，避免打断采集）；
3. 去抖：同一 `Notice` 在 30 秒内只出一条；`LoginSuccess` 不去抖。

通知内容一律不含 ticket/token/uid 明文；账号用 `displayName()`（昵称或脱敏 uid）。

### 7.5 Autostart

**设计**（`app/autostart.{hpp,cpp}`）：

- 存储：`HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Run`，值名 `Bh3_Scanner`。
- 值数据：`"<exe 绝对路径>" --autostart`（含空格必须加引号；路径取自 `QCoreApplication::applicationFilePath()`）。
- 开启：写值（`QSettings` 的 `NativeFormat` + `HKEY_CURRENT_USER\\...` 即可，无需管理员）；关闭：`remove`。
- 校验：每次启动时读回并与期望值比对，不一致（如程序被移动目录）则按当前路径重写，并在日志记一条"自启路径已更新"。
- 只写 HKCU，**绝不写 HKLM**；不做计划任务、不做服务。
- `--autostart` 参数含义：若 `startup/minimized` 为真则直接进托盘，否则正常显示窗口；是否自动开始扫描仍由 `scan/auto_start` 决定（两个开关正交）。

**测试**：`tests/autostart_tests.cpp` 写/读/删一个临时值名 `Bh3_Scanner__test_<pid>`，断言往返一致，测试结束清理；HKCU 不可写的环境跳过（输出 SKIP 并返回 0，避免 CI 假失败）。

### 7.6 账号库迁移与备份（P0 补齐）

- `Store::load()`：检测 `version` 字段；v1（对象数组）→ 迁移为 v2 → 立即写回并保留 `.bak`。
- `Store::save()`：写临时文件 → 校验可回读 → 原子替换 → 成功后把旧文件复制为 `.bak`（覆盖式，仅一份）。
- 损坏恢复：现已有 `quarantine()`；补充"从 `.bak` 恢复"入口（设置页显示"上次保存的备份"，点击可恢复，恢复前把当前损坏文件再隔离）。
- 明文残留：DPAPI 加密前不得写临时明文文件；`std::string` 缓冲区用 `secret::clear` 覆写（现状已在网络路径做到，账号库路径需复查）。

### 7.7 采集鲁棒性

| 场景 | 现状 | 设计 |
|---|---|---|
| 显示器增删/分辨率变化 | 2s 轮询 `EnumDisplayMonitors`，集合变化即重建 | 保留轮询；新增 `WM_DISPLAYCHANGE` 监听（隐藏消息窗口）把重建提前到事件发生瞬间 |
| DXGI 访问丢失（锁屏、UAC、切换用户） | `grab` 失败 → `reset()` + `delay()` 退避，状态 `Recovering` | 保留；补充"连续失败 N 次（N=5）→ 尝试 GDI 兜底" |
| HDR（FP16 桌面复制） | **明确拒绝**：`display.cpp:126` 要求 `desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM`，HDR 下桌面复制返回 `R16G16B16A16_FLOAT`，`grab()` 返回 `E_INVALIDARG` → 走 `reset()`+退避，表现为永久 `Recovering` | `DisplayCapture` 增加 FP16 分支：`CopyResource` 到同格式 staging，Map 后按半精度读回并做 `linear → sRGB` 近似（查表 1024 项）+ 截断到 8 位，输出 BGR；转换在一次 `grab()` 内完成，不新增线程；首次遇到时记一条日志"检测到 HDR 桌面，已启用转换" |
| 多 GPU | **已处理**：`display.cpp:78-104` 遍历 `EnumAdapters1` → `EnumOutputs`，用 **output 所属适配器**创建 `D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, ...)`，混联 GPU 已覆盖 | 保留；补充失败路径：同一 output 连续 3 次 `start()` 失败时，用默认适配器（`D3D_DRIVER_TYPE_HARDWARE`, adapter=nullptr）再试一次，仍失败才进入长时间退避 |
| 独占全屏/受保护内容 | 失败 → 恢复循环 | 保持 `Recovering`，**不得崩溃、不得无限占用 CPU**（退避上限 2s/次），状态文案提示"请切换到窗口模式" |
| 静止帧重复解码 | 每 650ms 全解一次，CPU 偏高 | 引入变化检测：帧哈希（下采样 64×64 灰度均值哈希）与上次相同则跳过一次解码，最长连续跳过 4 次（≈2.6s）后强制解一次，避免漏检 |
| GDI 兜底 | 仅有独立诊断工具，未接入 | 新增 `GdiCapture`（BitBlt 指定显示器区域），失败路径自动切换，恢复成功后切回 DXGI；GDI 不支持 HDR/受保护内容，需明确提示 |

### 7.8 优雅停机（见 §5.4）

补充：采集线程内部循环目前 `sleep_for(10ms)`，若某帧解码耗时 200ms，`stop()` 最多等一帧。可接受。设计上限：`Scanner::stop()` 记录耗时，超过 3s 记日志（诊断卡死，不抛异常）。

### 7.9 B 服（明确不做，仅预留）

- 现状：`Channel::Bilibili` 存在于数据模型；添加账号与登录两处均拒绝且不发请求（`add_account` 与 `login_flow` 各有分支）。
- 设计：**本版本不实现 B 服协议**。理由：dispatch 来源需可信（官方 SDK/客户端二进制提取），来源合法性与缓存时效无法自行验证，贸然实现会带来封号与合规风险。
- 预留：`mihoyo::gameInfo(Game)` 增加 channel 维度重载（当前返回官服 bizKey）；`AutoConfirmPolicy::evaluate` 与 `GameLogin::run` 已按渠道短路拒绝，将来只需替换拒绝分支为真实实现，不影响状态机。
- 验收要求：任何 B 服路径都必须"明确拒绝 + 不发网络请求"，不得静默成功。

---

## 8. 接口契约（新增组件）

所有新增纯逻辑组件遵循：无 I/O、无 Qt、时间从外部注入（`int64_t now` 或 `steady_clock::time_point`），因此可确定性测试。

```cpp
// src/scan/ticket_cache.hpp
class TicketCache {
public:
    explicit TicketCache(std::size_t capacity = 64);
    bool admit(const std::string& ticket, int64_t expiresAt, int64_t now);
    bool suppressed(const std::string& ticket) const;
    void suppress(const std::string& ticket);
    void clear();
    std::size_t size() const;
};

// src/scan/auto_confirm.hpp
struct AutoConfirmSettings { bool enabled = false; int delayMs = 5000; int maxPerSession = 3; };
enum class AutoConfirmDecision { Allow, Disabled, NotOfficialChannel, LimitReached,
                                 Suppressed, NotFresh, WrongGame, Expired };
class AutoConfirmPolicy {
public:
    void configure(const AutoConfirmSettings&);
    AutoConfirmDecision evaluate(const scanner::QrPayload&, const scanner::account::Account&,
                                 const TicketCache&, int64_t now);
    void onAutoConfirmRan();
    void onAutoConfirmFailed();
    void resetSession();
    int used() const;
};

// src/scan/shutdown.hpp
class ShutdownGuard {
public:
    enum class Phase { Running, Sealing, Cancelling, Joining, Draining, Persisting, Done };
    bool begin();              // 幂等；返回 false 表示已在进行中
    void advance(Phase);
    Phase phase() const;
    bool sealed() const;       // 新任务应被拒绝
    static constexpr int kJoinTimeoutMs = 3000;
    static constexpr int kDrainTimeoutMs = 5000;
};

// src/scan/notify.hpp
enum class Notice { LoginSuccess, LoginFailed, QrExpired, CaptureLost, AccountExpired, UpdateAttention };
class Notifier { public: virtual ~Notifier() = default; virtual void notify(Notice, const std::string& detail) = 0; };

// app/tray_controller.hpp（Qt 侧）
class TrayController final : public QObject {
    Q_OBJECT
public:
    enum class Icon { Idle, Scanning, Success, Error };
    bool available() const;
    void setIcon(Icon);
    void setTooltip(const QString&);
    void notify(const QString& title, const QString& body);
signals:
    void showRequested();
    void toggleScanRequested();
    void quitRequested();
};

// app/autostart.hpp
namespace autostart {
bool supported();
bool enabled();
bool setEnabled(bool);          // 成功返回 true；失败通过日志告知
std::string commandLine();      // 读回当前注册值，用于诊断
}
```

`integration_ports.hpp` 的处置（交接表明确要求"先确定生命周期和线程契约"）：

- 现状：纯抽象、无实现、无调用方。
- 决定：**保留但冻结**，不作为实现目标。真正的编排由 `MainWindow` + `Session` + `flow/*` 承担，它们已有 generation 校验与取消语义，比该草案更完整。文档中将 `integration_ports.hpp` 标注为"参考设计，不参与构建路径"；若将来要做多账号并行或远程控制，再以它为起点重写（届时必须解决引用所有权、回调线程、取消竞态）。

---

## 9. 错误与提示映射

| 来源 | 结果码 | 用户可见文案 | 可重试 | UI 动作 |
|---|---|---|---|---|
| `parseQr` 失败 | — | 识别到二维码，但不是本程序支持的登录码，已忽略 | 是（用户刷新） | 继续扫描 |
| 游戏不匹配 | — | 检测到其他游戏的登录二维码（原神/星穹铁道/绝区零），已忽略 | 是 | 继续扫描 |
| 二维码过期（本地判断） | `Expired` | 二维码已过期，请刷新游戏中的二维码 | 是 | 继续扫描 |
| `markScanned` -106 | `Expired` | 同上 | 是 | 回到 Capturing |
| `markScanned` 其他 | `ScanRejected` | 服务器拒绝了本次扫码：<message> | 否 | 回 Capturing |
| `gameToken` 失败 | `AccountInvalid` | 账号凭据已失效，请在账号管理中重新添加 | 否 | 提示重加账号 |
| `gameToken` 网络失败 | `Network` | 网络错误：<message> | 是 | 回 Capturing |
| `confirmLogin` 失败 | `ConfirmRejected` | 登录确认被拒绝：<message> | 视错误 | Failed |
| 采集失败（Fatal） | — | 采集失败：<message> | 是 | 停止扫描 |
| 账号库损坏 | — | 账号库无法读取：<error>；已备份为 accounts.dat.corrupt-<ts> | — | 列表清空 |

规则：**任何失败都不得静默**；文案必须是中文、可行动（告诉用户下一步做什么），且不含 ticket/token/uid 明文。

---

## 10. 线程与并发规则（实现时必须遵守）

1. `Session`、`TicketCache`、`AutoConfirmPolicy`、`ShutdownGuard` 只在 GUI 线程访问；不共享给 worker。
2. 采集回调通过 `Async::post` 投递，`QPointer` 保护；`MainWindow` 析构后回调自动丢弃。
3. 网络 worker 只接收值拷贝（`QrPayload`、`Account` 副本、`shared_ptr<atomic_bool>`），不持有 `this`。
4. 所有跨线程结果携带 generation；`Session` 内部再做一次校验，形成双保险。
5. 模态对话框期间采集线程继续跑，但 `onPayload` 因状态不是 `Capturing` 而直接返回（现状已如此），避免模态嵌套。
6. 新增 QTimer（自动确认倒计时、通知去抖）一律父对象为 `MainWindow` 或 `TrayController`，随对象析构自动停止。

---

## 11. 安全与隐私

- **不落盘**：密码、token、ticket、二维码内容、截图。
- **不记录**：日志中不出现上述字段；账号只显示昵称/脱敏 uid（`maskedUid()`）。
- **网络**：仅 HTTPS、校验证书、禁重定向与 Cookie、请求体 ≤64 KiB、响应体 ≤1 MiB（现状）。
- **凭据生命周期**：`secret::clear()` 覆写临时缓冲区（现状在网络路径已做，账号库路径待复查）。
- **DPAPI**：当前用户作用域，不提供导出；`.bak` 同为 DPAPI 加密。
- **注册表**：只写 HKCU 的 Run 键，值只含 exe 路径与 `--autostart`。
- **托盘/通知**：通知正文不含凭据；不读取其他进程内存，不做键鼠模拟注入。
- **合规**：GPL-3.0；不内置任何米哈游二进制、私钥或 dispatch 密钥；协议实现参考上游开源仓库并保留署名。

---

## 12. 测试策略

### 12.1 自动化（可在本机跑，已纳入 ctest）

| 层次 | 测试 | 覆盖 |
|---|---|---|
| 纯逻辑 | `core_tests`、`parser_tests`、`decode_age_tests` | 工具函数、二维码解析、解码新鲜度 |
| 状态机 | `mock_flow_tests`、`session_auto_tests` | 手动确认全路径、新增 `AutoConfirmPending` 全路径、取消竞态、旧 generation 丢弃、票据过期后重新识别 |
| 新增逻辑 | `ticket_cache_tests`、`auto_confirm_tests`、`shutdown_tests` | TTL/LRU、策略判定、停机阶段机 |
| 协议 | `protocol_tests`（MockTransport） | 端点、请求体、错误映射、-106 过期 |
| 存储 | `dpapi_tests`、`vault_tests` | 加解密往返、损坏隔离、版本迁移（新增用例） |
| 识别 | `qr_self_test`、`vision_tests` | 模型加载、虚构码识别、三级回退 |
| 注册表 | `autostart_tests` | HKCU 往返（不可写则 SKIP） |

要求：纯逻辑测试不得依赖网络、显示器、注册表副作用；每个新组件至少一个"边界 + 失败"用例。

### 12.2 只能真机验证（需要你执行）

见 `docs/TEST_PLAN.md`（真机验收清单），关键项：

1. **真实游戏扫码登录**（当前从未验证）：启动崩坏3 → 停在扫码登录界面 → 程序识别 → 确认 → 游戏客户端进入游戏。
2. 自动确认开启后，倒计时内点"取消"不登录；倒计时结束自动登录；单会话上限触发后回落手动。
3. 关闭按钮进托盘；托盘"退出"真正退出（无残留进程）；任务管理器确认采集线程已结束。
4. 开机自启开关 → 注销/重启 → 程序出现在托盘；关闭开关后重复一次确认注册表值被删除。
5. 双屏/分辨率切换/拔插 HDMI → 扫描自动恢复。
6. 锁屏 5 分钟后解锁 → 恢复扫描，不崩溃。
7. HDR 开启状态下识别（若你的显示器支持）。
8. 断网 → 提示网络错误 → 恢复网络 → 再次识别可登录。
9. 账号凭据失效（在手机上改密码/退出登录）→ 明确提示"凭据已失效"而不是伪造成功。

---

## 13. 里程碑

| 里程碑 | 范围 | 完成判据 |
|---|---|---|
| **M1 逻辑底座** | `TicketCache`、`AutoConfirmPolicy`、`ShutdownGuard`、`Session` 扩展 + 三个新测试 | 新测试全绿，既有 10 个测试不回归 |
| **M2 界面能力** | 自动确认 UI（开关+倒计时+取消）、托盘、通知、关闭行为 | 手工验证 §12.2 的 2、3 项 |
| **M3 系统集成** | 开机自启、单实例（可选）、启动进托盘 | 手工验证第 4 项 |
| **M4 采集鲁棒性** | HDR、多 GPU、GDI 兜底、变化检测、显示器事件 | 手工验证第 5–7 项 |
| **M5 存储与分发** | 账号库版本迁移/备份恢复、CI、许可证清单 | `vault_tests` 新用例 + CI 绿 |

M1 可完全本地验证；M2 起需要真机交互。

### 13.1 实现状态（2026-11-27，本机构建 + ctest 验证）

| 里程碑 | 状态 | 证据 |
|---|---|---|
| M1 逻辑底座 | **已完成** | `src/scan/ticket_cache.hpp`、`src/scan/auto_confirm.hpp`、`src/scan/shutdown.hpp` 落地；`src/session.hpp` 增加 `AutoConfirmPending`/`autoConfirmDue()`/`isSuppressed()`；新增 4 个测试；`ctest` 14/14 通过（Debug，0.57 s）；既有 mock_flow/core 测试未修改断言 |
| M2 界面能力 | **已完成**（自动确认 UI + 托盘 + 通知 + 关闭进托盘，托盘默认关闭） | 设置页「扫描」自动确认开关 + 3–15 秒倒计时、「后台」托盘开关；扫码页倒计时行与「取消自动登录」；单会话上限 3 次、失败即关闭本次会话；`setupTray/updateTray/showFromTray/quitFromTray/notify` 落于 `app/main_window.cpp`；托盘图标代码绘制（`appIcon()`，无二进制资源）；版本号 0.4.0；`ctest` 14/14（1.18 s）；手工项见 `docs/TEST_PLAN.md` §T |
| M3 系统集成 | 未开始 | 开机自启（HKCU Run）、单实例（QLocalServer）、启动进托盘 |
| M4 采集鲁棒性 | 未开始（HDR 仍为明确拒绝） | `src/capture/display.cpp:126` |
| M5 存储与分发 | 未开始 | — |

与设计文档的差异（实现时确认）：
- `AutoConfirmPolicy::evaluate` 不再接收 `TicketCache`，改为接收 `bool ticketSuppressed`，由调用方（`MainWindow`）用 `Session::isSuppressed()` 传入——策略层不依赖存储实现，测试也不必构造缓存。
- 托盘与通知没有拆成 `TrayController`/`Notifier` 两个类，直接实现在 `MainWindow`（`setupTray`、`updateTray`、`showFromTray`、`quitFromTray`、`notify`）。理由：只有一个窗口、只有一个通知消费方，抽象层现在只增加间接成本；等 M3 单实例或第二个通知来源出现时再抽。
- **D3 反转**：托盘开关默认关闭。默认开启会让"点 X 不退出"成为一次静默行为改变，也会让已发出的 D4（关闭即退出）验收项失效；改成显式开启后，默认路径与 0.3.0 完全一致，开启后关闭窗口只隐藏并在首次关闭时用一次气泡说明"仍在后台运行"。

---

## 14. 需你确认的决策

| # | 决策 | 建议默认 | 影响 |
|---|---|---|---|
| D1 | 自动确认默认关闭，开启时弹一次性风险确认 | 采纳 | 安全优先，避免误登录 |
| D2 | 自动确认倒计时 5s，单会话上限 3 次 | 采纳 | 可撤销、可限流 |
| D3 | 关闭按钮默认"最小化到托盘并继续扫描" | **已改为默认关闭**（见下） | 后台常驻符合扫码器使用习惯；但默认关闭更符合"点了 X 就退出"的直觉 |
| D4 | 开机自启只写 HKCU，提供 `--autostart` 进托盘 | 采纳 | 无需管理员权限 |
| D5 | ~~B 服本版本不实现~~（v0.5 已实现，见 drafts/DESIGN_V05.md） | 已废止 | — |
| D6 | `integration_ports.hpp` 冻结，不接入构建路径 | 采纳 | 现有编排更完整；避免维护两套抽象 |

---

## 15. 开放问题

1. **A1–A13 原文缺失**：交接表要求"逐条验证原设计 A1–A13"，但 Notion 文档不可访问，仓库内也没有 A1–A13 的正文。**需要你提供这 13 条验收标准的文本**，否则只能按 §12 自拟清单（已覆盖其中大部分可推断项：登录、过期、取消、恢复、双屏、凭据安全）。
2. 真实二维码格式是否与 `qr_parser.hpp` 的历史样例完全一致（`https://user.mihoyo.com/qr_code_in_game.html?`，24 位十六进制 ticket）——只能真机验证，若不一致需拿到一条（可脱敏的）样本结构。
3. 是否要求"多账号并行登录"（README 列为未实现）？本设计按"单账号串行 + 快速切换"处理，并行需要多套 `Client`/`Session` 与并发确认，风险高。
4. 是否需要单实例限制（防止两个进程同时扫同一二维码造成 confirm 冲突）？建议 M3 一并做（`QLocalServer` 命名管道）。
