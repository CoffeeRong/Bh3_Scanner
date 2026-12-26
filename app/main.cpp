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
#include <QFileInfo>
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
    QApplication::setApplicationVersion(QStringLiteral(BH3_VERSION));

    QApplication app(argc, argv);
    if (auto* fusion = QStyleFactory::create(QStringLiteral("Fusion"))) {
        app.setStyle(fusion);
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

    // 先取得单实例锁，再探测目录和迁移数据，避免二次启动与主进程同时写文件。
    scanner::data_dir::Options options;
    options.envValue = qEnvironmentVariable("BH3_DATA_DIR").toStdString();
    options.exeDir = QCoreApplication::applicationDirPath().toStdString();
    PWSTR raw = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &raw)) && raw) {
        options.appDataBase = QString::fromWCharArray(raw).toStdString();
    }
    CoTaskMemFree(raw);
    auto data = scanner::data_dir::resolve(options);
    if (!data.directory.empty()) {
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                           QString::fromStdString(data.directory));
    }

    // 只在默认目录首次使用时迁移 0.4.x 数据。显式指定的目录应与其他安装相互独立。
    std::filesystem::path legacyVault;
    if (data.source == scanner::data_dir::Source::ExeData && !options.appDataBase.empty()) {
        const QDir legacy(QString::fromStdString(options.appDataBase) + QStringLiteral("/Bh3_Scanner"));
        const QString oldIni = legacy.filePath(QStringLiteral("Bh3_Scanner.ini"));
        const QString newIni = QSettings().fileName();
        if (QFile::exists(oldIni) && !QFile::exists(newIni)) {
            if (!QDir().mkpath(QFileInfo(newIni).absolutePath()) || !QFile::copy(oldIni, newIni)) {
                data.warning += " 旧设置迁移失败，已保留原文件。";
            } else if (!QFile::remove(oldIni)) {
                data.warning += " 旧设置已复制，原文件仍保留。";
            }
        }
        if (qEnvironmentVariableIsEmpty("BH3_VAULT_DIR")) {
            legacyVault = legacy.filePath(QStringLiteral("accounts.dat")).toStdWString();
        }
    }
    MainWindow window(data, legacyVault);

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
