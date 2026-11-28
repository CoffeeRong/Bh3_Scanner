#include "account/store.hpp"
#include "async.hpp"
#include "data_dir.hpp"
#include "main_window.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#include <sddl.h>

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPixmap>
#include <QSettings>
#include <QStyleFactory>
#include <QTimer>

#include <cstring>
#include <cwchar>
#include <string>

constexpr char kInstancePipe[] = "Bh3_Scanner.instance";

// 单实例名带用户 SID（整改 §9.1 #6）：不同用户各有一份，互不干扰。
// 取不到 SID（极少见）时退回不带后缀的名字。
std::string instanceNameWithSid() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return kInstancePipe;
    }
    BYTE buffer[256] = {};
    DWORD size = 0;
    std::string suffix;
    if (GetTokenInformation(token, TokenUser, buffer, sizeof(buffer), &size)) {
        const auto* user = reinterpret_cast<const TOKEN_USER*>(buffer);
        LPWSTR text = nullptr;
        if (ConvertSidToStringSidW(user->User.Sid, &text) && text) {
            const int length = static_cast<int>(wcslen(text));
            const int bytes = WideCharToMultiByte(CP_UTF8, 0, text, length, nullptr, 0, nullptr,
                                                  nullptr);
            if (bytes > 0) {
                std::string converted(static_cast<std::size_t>(bytes), '\0');
                WideCharToMultiByte(CP_UTF8, 0, text, length, converted.data(), bytes, nullptr,
                                    nullptr);
                suffix = "." + converted;
            }
            LocalFree(text);
        }
    }
    CloseHandle(token);
    // SID 含 '-'，可安全用于管道名与内核对象名（不含反斜杠）。
    return std::string(kInstancePipe) + suffix;
}

int main(int argc, char** argv) {
    QApplication::setOrganizationName(QStringLiteral("Bh3_Scanner"));
    QApplication::setOrganizationDomain(QStringLiteral("bh3-scanner.local"));
    QApplication::setApplicationName(QStringLiteral("Bh3_Scanner"));
    QApplication::setApplicationVersion(QStringLiteral("0.5.1"));

    QApplication app(argc, argv);
    if (auto* fusion = QStyleFactory::create(QStringLiteral("Fusion"))) {
        app.setStyle(fusion);
    }

    // 数据目录（设计 §4.5，整改 #2/#4）：设置、日志与（M2 后续步骤的）账号库全部
    // 收敛到 data\，随程序目录删除。安全软件曾静默丢弃本程序的 HKCU 写入
    // （火绒 2026-11-28），因此不再依赖注册表，INI 落在数据目录里。
    std::string dataDir;
    std::string dataWarning;
    std::string appDataBase; // %LOCALAPPDATA% 根（0.4.x 旧数据位置的迁移源）
    {
        scanner::data_dir::Options options;
        char envValue[512] = {};
        const DWORD envLength =
            GetEnvironmentVariableA("BH3_DATA_DIR", envValue, sizeof(envValue));
        if (envLength > 0 && envLength < sizeof(envValue)) options.envValue = envValue;
        options.exeDir = QCoreApplication::applicationDirPath().toStdString();
        wchar_t* rawAppData = nullptr;
        if (SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &rawAppData) == S_OK &&
            rawAppData) {
            appDataBase = QString::fromStdWString(std::wstring(rawAppData)).toStdString();
            options.appDataBase = appDataBase;
            CoTaskMemFree(rawAppData);
        }
        const auto resolved = scanner::data_dir::resolve(options);
        dataDir = resolved.directory;
        dataWarning = resolved.warning;
    }
    if (!dataDir.empty()) {
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                           QString::fromStdString(dataDir));
    }

    // 0.4.x 设置迁移（一次性）：旧 INI 位于 0.4.1 的账号库目录（%LOCALAPPDATA%
    // \Bh3_Scanner）。IniFormat 的默认 QSettings 按 组织名\应用名 分层，
    // 目标 = dataDir\Bh3_Scanner\Bh3_Scanner.ini。合并语义：目标已有键不动
    // （本启动可能已写入默认值），只补缺失键；旧键全部落地后删除旧文件；
    // 任一步失败保留旧文件，下次启动重试。
    if (!dataDir.empty() && !appDataBase.empty()) {
        {
            const QString oldIni = QString::fromStdString(appDataBase) +
                                   QStringLiteral("/Bh3_Scanner/Bh3_Scanner.ini");
            QDir().mkpath(QString::fromStdString(dataDir) + QStringLiteral("/Bh3_Scanner"));
            const QString newIni = QString::fromStdString(dataDir) +
                                   QStringLiteral("/Bh3_Scanner/Bh3_Scanner.ini");
            if (QFile::exists(oldIni)) {
                // 读取句柄在删除前先销毁：QSettings 实例存活时 remove 可能被锁拒绝，
                // 所以值在作用域内拷出（键 → 值）。
                QStringList keys;
                std::vector<std::pair<QString, QVariant>> values;
                {
                    const QSettings oldSettings(oldIni, QSettings::IniFormat);
                    keys = oldSettings.allKeys();
                    for (const QString& key : keys) {
                        values.push_back({key, oldSettings.value(key)});
                    }
                }
                if (!values.empty()) {
                    QSettings newSettings(newIni, QSettings::IniFormat);
                    for (const auto& [key, value] : values) {
                        if (!newSettings.contains(key)) {
                            newSettings.setValue(key, value);
                        }
                    }
                    newSettings.sync();
                }
                QSettings verifySettings(newIni, QSettings::IniFormat);
                bool allPresent = true;
                for (const QString& key : keys) {
                    if (!verifySettings.contains(key)) allPresent = false;
                }
                if (allPresent && !keys.isEmpty()) {
                    QFile::remove(oldIni); // 失败则保留旧文件，下次启动重试
                }
            }
        }
    }

    // Bind the Async singleton to the GUI thread up front. Workers on capture
    // or network threads call instance() later; without this eager call, the
    // first of those would construct the dispatcher on their own thread and
    // every queued event would land in a loop that never runs.
    Async::instance();

    // Single instance via a named mutex: a kernel object is globally unique, so
    // there is no race to lose. Windows allows several same-named pipe servers,
    // so the local pipe is only the best-effort "show yourself" channel, not
    // the uniqueness test. The guard handle intentionally lives forever.
    // 单实例（整改 §9.1 #6）：互斥量与管道名都带当前用户 SID，避免同机会话内
    // 其他用户抢先创建同名内核对象导致本程序启动即退出，或任意进程通过管道把
    // 窗口拉到前台。SID 取不到时退回不带后缀的名字（仍然可用的降级）。
    const std::string instanceName = instanceNameWithSid();
    static HANDLE instanceGuard =
        CreateMutexA(nullptr, TRUE, (instanceName + ".mutex").c_str());
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        QLocalSocket handshake;
        handshake.connectToServer(QString::fromStdString(instanceName));
        if (handshake.waitForConnected(500)) {
            handshake.write("show\n");
            handshake.waitForBytesWritten(500);
        }
        return 0;
    }

    std::string legacyVault;
    if (!appDataBase.empty()) {
        legacyVault = appDataBase + "/Bh3_Scanner/accounts.dat"; // 0.4.x 旧账号库位置
    }
    MainWindow window(dataDir, dataWarning, legacyVault);

    // The pipe is only the wake-up channel; uniqueness is the mutex above.
    QLocalServer instanceServer;
    instanceServer.listen(QString::fromStdString(instanceName));
    QObject::connect(&instanceServer, &QLocalServer::newConnection, &app,
                     [&window, &instanceServer] {
                         while (instanceServer.hasPendingConnections()) {
                             if (QLocalSocket* connection = instanceServer.nextPendingConnection()) {
                                 connection->disconnectFromServer();
                             }
                             window.bringToFront();
                         }
                     });

    // 诊断钩子（整改 §9.1 #5）：--screenshot / --page / BH3_SCANNER_* 只在诊断构建
    // 编译（CMake 传 BH3_DIAGNOSTIC_HOOKS）。发布版没有这条任意路径写文件的入口。
#if BH3_DIAGNOSTIC_HOOKS
    QString shot = QString::fromLocal8Bit(qgetenv("BH3_SCANNER_SCREENSHOT"));
    const QStringList args = QCoreApplication::arguments();
    const int shotArg = args.indexOf(QStringLiteral("--screenshot"));
    if (shotArg >= 0 && shotArg + 1 < args.size()) {
        shot = args.at(shotArg + 1);
    }
    int page = QString::fromLocal8Bit(qgetenv("BH3_SCANNER_PAGE")).toInt();
    const int pageArg = args.indexOf(QStringLiteral("--page"));
    if (pageArg >= 0 && pageArg + 1 < args.size()) {
        page = args.at(pageArg + 1).toInt();
    }
    if (page > 0 && page < 3) window.showPage(page);
    window.show();

    // Render the window into a PNG and exit: confirms the UI still lays out on a
    // machine without a desktop. Diagnostic builds only.
    if (!shot.isEmpty()) {
        QTimer::singleShot(700, &app, [&window, shot]() {
            QPixmap canvas(window.size());
            canvas.fill(Qt::white);
            window.render(&canvas);
            const bool saved = canvas.save(shot);
            QFile marker(shot + QStringLiteral(".txt"));
            if (marker.open(QIODevice::WriteOnly)) {
                marker.write(saved ? "saved" : "save-failed");
            }
            QCoreApplication::exit(saved ? 0 : 2);
        });
    }
#else
    window.show();
#endif

    return app.exec();
}
