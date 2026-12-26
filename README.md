# Bh3_Scanner

崩坏3 电脑端扫码登录助手：游戏登录不用再掏手机——电脑自动识别登录界面上的二维码，
点一下确认就完成登录。支持**官服**（米游社扫码添加）与 **B服**（B 站账号登录）。

![扫码登录页](preview.png)

## 怎么用

1. 从 [Releases](https://github.com/CoffeeRong/Bh3_Scanner/releases/latest) 下载 zip，解压运行 `Bh3_Scanner.exe`（免安装，Windows 10/11 x64）。
2. 「账号」页 →「添加账号」→ 在对话框顶部选择「官服」或「B服」：
   - **官服**：用米游社 App 扫描二维码并确认；
   - **B服**：输入 B 站账号密码（必要时在窗口内完成极验滑块），或用手动导入填写 `uid` + `access_key`。
3. 「扫码」页 →「开始扫描」；游戏登录界面出现二维码即自动识别，点「确认登录」完成登录。

## 主要功能

- **双渠道登录**：官服与 B服账号都能扫同一张游戏二维码完成登录（PC 客户端只有一个版本，渠道由账号凭据决定）。
- **扫码登录**：识别游戏二维码后手动确认；也可开启自动确认（默认关闭，官服与 B服均适用）——3–15 秒倒计时后自动登录，随时可取消，每次扫描最多 3 次。
- **登录后自动退出**：可选（默认关闭）。开启后任何一次登录成功（手动或自动确认）都会在约 1 秒后退出程序，登录失败则继续扫描；与「启动后自动开始扫描」「自动确认」组合即为无人值守登录。
- **账号管理**：多账号保存与一键切换（官服 / B服各自独立保存）；凭据经 Windows DPAPI 加密后落盘，换 Windows 用户无法解密。
- **内嵌安全验证**：B服登录触发风控时，极验滑块直接嵌在对话框里（WebView2），不需要切换浏览器。
- **自动跟随**：默认自动跟随游戏窗口扫描，窗口或显示器丢失后自动恢复。
- **清晰反馈**：全程中文状态提示与活动日志，过期、被拒、断网、取消都有明确结果。
- **数据位置**：设置、活动日志、账号库与 B服版本缓存默认位于程序目录下的 `data\`。更新前请退出程序并备份该目录，解压到新文件夹后将原 `data\` 复制过去。
- **关于**：在「设置」底部查看版本与许可证，点击「GitHub · CoffeeRong/Bh3_Scanner」打开[项目仓库](https://github.com/CoffeeRong/Bh3_Scanner)。

## 安全与隐私

- 不索取游戏密码；B 站密码只在登录瞬间存在于内存，发送后立即覆写，**不落盘、不记录**。
- 官服凭据（`stoken`）与 B服凭据（`access_key`）均经 Windows DPAPI 加密后落盘，仅当前 Windows 用户可解密。
- 只接受崩坏3官方登录二维码，域名、字段、票据格式逐项校验，其余一律拒绝。
- 账号库加密存储、原子写入，每次覆盖前保留一份 `.bak`；损坏时自动隔离而非覆盖。
- 日志只含状态与脱敏信息，不记录凭据、二维码内容或完整用户路径。
- 可以用 `BH3_DATA_DIR` 指定可写的盘符绝对路径，拒绝 UNC 和设备路径。程序目录不可写时会尝试 `%LOCALAPPDATA%\Bh3_Scanner`。自定义目录和旧版 `BH3_VAULT_DIR` 用户请在「设置 → 数据」核对实际位置。

## 已知限制

- **B服版本数据**默认由社区数据源提供。可在设置中关闭社区源，使用有效缓存、手动填写游戏版本和 `oa_token`，或直接粘贴 `dispatch` 跳过分发查询。登录本身仍需联网。
- **B服协议登录存在被风控的可能**：这与手机 App 登录路径不同，若失败请改用手动导入 `access_key`。
- 自动确认不区分渠道：失败一次即在本会话内自动停用（交回手动确认）。
- 自动退出只在登录成功后触发，失败或取消不会退出；自动确认仍要求二维码位于游戏窗口内，窗口无法识别时不会自动登录，也就不会自动退出。
- 需要游戏窗口可见（DXGI 桌面复制）；独占全屏、锁屏、受保护画面可能失败。
- 内嵌验证窗口需要系统 WebView2 运行时（Windows 11 内置；Windows 10 随 Edge 分发）。缺失时自动退回"复制链接 + 外部浏览器"。
- 程序所在路径含中文等非 ASCII 字符时无法加载二维码模型，请放在纯英文路径下。
- 依赖米哈游现行接口，接口变更会明确报错，不会伪装成功。

## 从源码构建（开发者）

依赖：Visual Studio 2022/2026（MSVC x64）、CMake ≥ 3.20、vcpkg，端口 `qtbase:x64-windows`、`opencv4[contrib,dnn]:x64-windows`、
`webview2:x64-windows`（**可选**：B 服安全验证的内嵌窗口；未安装时自动退化为"复制链接 + 外部浏览器"）。

```powershell
cmake -S . -B build -A x64 `
  "-DCMAKE_TOOLCHAIN_FILE=$HOME/vcpkg/scripts/buildsystems/vcpkg.cmake" `
  -DVCPKG_TARGET_TRIPLET=x64-windows -DBUILD_DESKTOP_APP=ON
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure   # 默认 25 项，启用 BUILD_QR_DIAGNOSTIC 后 27 项
.\package-release.ps1                                    # 生成发布 zip
```

详细设计与协议状态机见 `docs/DESIGN.md`，界面说明见 `UI_DESIGN.md`，真机验收清单见 `docs/TEST_PLAN.md`。

## 声明

- 本项目由 AI 辅助设计并实现（架构、界面与代码均出自 AI），人工负责需求定义、真机测试与验收。
- 仅供个人学习与测试使用，请遵守《米哈游用户协议》与《哔哩哔哩用户协议》，使用产生的风险由使用者自行承担。
- 以 GPL-3.0 发布（见 `LICENSE`）；官服协议参考上游 DSVVA/MHY_Scanner，B服协议参考
  `bh3_login_simulation-memories`（MIT）与 `BBH3ScanLaunch`；二维码模型许可见 `ScanModel/`。
