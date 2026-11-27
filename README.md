# Bh3_Scanner

崩坏3（官服）电脑端扫码登录助手：游戏登录不用再掏手机——电脑自动识别登录界面上的二维码，点一下确认就完成登录。

![扫码登录页](preview.png)

## 怎么用

1. 从 [Releases](https://github.com/CoffeeRong/Bh3_Scanner/releases/latest) 下载 zip，解压运行 `Bh3_Scanner.exe`（免安装，Windows 10/11 x64）。
2. 「账号」页 →「添加官服账号」→ 用米游社 App 扫码确认一次，账号即加密保存在本机。
3. 「扫码」页 →「开始扫描」；游戏登录界面出现二维码即自动识别，点「确认登录」完成登录。

## 主要功能

- **扫码登录**：识别游戏二维码后手动确认；也可开启自动确认（默认关闭）——3–15 秒倒计时后自动登录，随时可取消，每次扫描最多 3 次。
- **账号管理**：多账号保存与一键切换；凭据经 Windows DPAPI 加密后落盘，换 Windows 用户无法解密。
- **自动跟随**：默认自动跟随游戏窗口扫描，窗口或显示器丢失后自动恢复。
- **清晰反馈**：全程中文状态提示与活动日志，过期、被拒、断网、取消都有明确结果。

## 安全与隐私

- 不索取密码；不上传、不落盘密码 / token / 二维码内容，日志只含脱敏信息。
- 只接受崩坏3官服登录二维码，域名、字段、票据格式逐项校验，其余一律拒绝。
- 账号库加密存储、原子写入，损坏自动隔离；安全软件拦截写 AppData 时可设环境变量 `BH3_VAULT_DIR` 改存他处。

## 已知限制

- 仅支持崩坏3官服，B 服账号会被明确拒绝（不发送任何请求）。
- 需要游戏窗口可见（DXGI 桌面复制）；独占全屏、锁屏、受保护画面可能失败。
- 依赖米哈游现行接口，接口变更会明确报错，不会伪装成功。

## 从源码构建（开发者）

依赖：Visual Studio 2022/2026（MSVC x64）、CMake ≥ 3.20、vcpkg，端口 `qtbase:x64-windows`、`opencv4[contrib,dnn]:x64-windows`。

```powershell
cmake -S . -B build -A x64 `
  "-DCMAKE_TOOLCHAIN_FILE=$HOME/vcpkg/scripts/buildsystems/vcpkg.cmake" `
  -DVCPKG_TARGET_TRIPLET=x64-windows -DBUILD_DESKTOP_APP=ON
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure   # 14 项测试
.\package-release.ps1                                    # 生成发布 zip
```

详细设计与协议状态机见 `docs/DESIGN.md`，界面说明见 `UI_DESIGN.md`，真机验收清单见 `docs/TEST_PLAN.md`。

## 声明

- 本项目由 AI 辅助设计并实现（架构、界面与代码均出自 AI），人工负责需求定义、真机测试与验收。
- 仅供个人学习与测试使用，请遵守《米哈游用户协议》，使用产生的风险由使用者自行承担。
- 以 GPL-3.0 发布（见 `LICENSE`）；协议参考上游 DSVVA/MHY_Scanner v1.1.15；二维码模型许可见 `ScanModel/`。
