#include "account/store.hpp"
#include "async.hpp"
#include "main_window.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <QApplication>
#include <QFile>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPixmap>
#include <QSettings>
#include <QStyleFactory>
#include <QTimer>

constexpr char kInstancePipe[] = "Bh3_Scanner.instance";

int main(int argc, char** argv) {
    QApplication::setOrganizationName(QStringLiteral("Bh3_Scanner"));
    QApplication::setOrganizationDomain(QStringLiteral("bh3-scanner.local"));
    QApplication::setApplicationName(QStringLiteral("Bh3_Scanner"));
    QApplication::setApplicationVersion(QStringLiteral("0.4.1"));

    QApplication app(argc, argv);
    if (auto* fusion = QStyleFactory::create(QStringLiteral("Fusion"))) {
        app.setStyle(fusion);
    }

    // Security software can silently drop this program's writes to HKCU (observed
    // with 火绒 2026-11-28: every QSettings value vanished). Store settings as an
    // INI file in the vault directory instead — the same directory the account
    // vault already writes to successfully, following BH3_VAULT_DIR.
    {
        std::string vaultError;
        const auto vaultPath = scanner::account::Store::defaultPath(vaultError);
        if (vaultError.empty()) {
            QSettings::setDefaultFormat(QSettings::IniFormat);
            QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                               QString::fromStdWString(vaultPath.parent_path().wstring()));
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
    static HANDLE instanceGuard = CreateMutexW(nullptr, TRUE, L"Bh3_Scanner.instance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        QLocalSocket handshake;
        handshake.connectToServer(QString::fromLatin1(kInstancePipe));
        if (handshake.waitForConnected(500)) {
            handshake.write("show\n");
            handshake.waitForBytesWritten(500);
        }
        return 0;
    }

    MainWindow window;

    // The pipe is only the wake-up channel; uniqueness is the mutex above.
    QLocalServer instanceServer;
    instanceServer.listen(QString::fromLatin1(kInstancePipe));
    QObject::connect(&instanceServer, &QLocalServer::newConnection, &app,
                     [&window, &instanceServer] {
                         while (instanceServer.hasPendingConnections()) {
                             if (QLocalSocket* connection = instanceServer.nextPendingConnection()) {
                                 connection->disconnectFromServer();
                             }
                             window.bringToFront();
                         }
                     });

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

    // Diagnostic hook: render the window into a PNG and exit. Used by the build
    // checks to confirm the UI still lays out on a machine without a desktop.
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

    return app.exec();
}
