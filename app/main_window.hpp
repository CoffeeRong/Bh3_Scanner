#pragma once
#include "account/model.hpp"
#include "account/store.hpp"
#include "capture/scanner.hpp"
#include "mihoyo/client.hpp"
#include "net/http.hpp"
#include "scan/auto_confirm.hpp"
#include "session.hpp"

#include <QMainWindow>

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QAction;
class QButtonGroup;
class QCheckBox;
class QLabel;
class QLineEdit;
class QMenu;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QSystemTrayIcon;
class QTableWidget;
class QTimer;

// Main product window: scanner workflow, account vault management and settings.
// All UI calls happen on the GUI thread; capture and network work is marshalled
// back through Async.
class MainWindow final : public QMainWindow {
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    // Switches between the scan (0), accounts (1) and settings (2) pages.
    void showPage(int index);
    // Forces the window to the foreground; used by the single-instance handler
    // when a second launch asks the first one to show up.
    void bringToFront();

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void buildUi();
    QWidget* buildScanPage();
    QWidget* buildAccountsPage();
    QWidget* buildSettingsPage();

    void loadAccounts();
    bool saveAccounts();
    void refreshAccounts();
    void refreshScanPage();
    void setPage(int index);
    void log(const QString& message);

    void startScan();
    void beginScan(bool autoDetect, bool resetAutoConfirmBudget = true);
    void stopScan();
    void resumeScanning();
    void onScannerEvent(const scanner::capture::Event& event);
    void onPayload(const QString& payload);
    void promptConfirm(const scanner::QrPayload& qr, const scanner::account::Account& account);
    // Automatic confirmation: a visible countdown that the user can cancel. The
    // request is only sent when the countdown finishes, never from the scanner
    // callback, so a stale QR cannot be confirmed by a late timer.
    void armAutoConfirm(const scanner::QrPayload& qr, const scanner::account::Account& account);
    void tickAutoConfirm();
    void cancelAutoConfirm();
    void fireAutoConfirm();
    void runLogin(const scanner::QrPayload& qr, const scanner::account::Account& account);
    void finishLogin(std::uint64_t generation, bool ok, const QString& message);

    void addAccount();
    void editNote();
    void removeAccount();
    void makeCurrent();
    void selectAccount(const std::string& id);
    int currentAccountIndex() const;
    const scanner::account::Account* currentAccount() const;

    void applySettings();
    std::wstring processName() const;
    std::string deviceId();

    // Tray integration is opt-in: with the setting off the window closes and the
    // process exits exactly as before. With it on, closing hides the window and
    // scanning keeps running; the tray menu owns the only quit path.
    void setupTray();
    void updateTray();
    void showFromTray();
    void quitFromTray();
    void notify(const QString& title, const QString& body);

    scanner::Session session_;
    scanner::capture::Scanner scanner_;
    scanner::net::WinHttpTransport transport_;
    std::optional<scanner::mihoyo::Client> client_;
    std::optional<scanner::account::Store> store_;
    std::vector<scanner::account::Account> accounts_;
    std::string currentId_;
    std::shared_ptr<std::atomic_bool> cancel_;
    bool scanning_ = false;
    // Set after the game-window fallback kicked in once: keep scanning all
    // displays for the rest of the session instead of retrying every 60 s.
    bool autoDetectDegraded_ = false;
    bool shuttingDown_ = false;
    bool quitting_ = false;     // tray "退出" was chosen, so close means exit
    bool trayHintShown_ = false;

    QSystemTrayIcon* tray_ = nullptr;
    QMenu* trayMenu_ = nullptr;
    QAction* trayScanAction_ = nullptr;

    scanner::AutoConfirmPolicy autoConfirm_;
    QTimer* autoConfirmTimer_ = nullptr;
    int autoConfirmLeftMs_ = 0;
    bool autoConfirmRun_ = false; // the in-flight login was started automatically
    std::optional<scanner::QrPayload> pendingQr_;
    std::optional<scanner::account::Account> pendingAccount_;

    QStackedWidget* pages_ = nullptr;
    QButtonGroup* nav_ = nullptr;
    QPushButton* navScan_ = nullptr;
    QPushButton* navAccounts_ = nullptr;
    QPushButton* navSettings_ = nullptr;

    QLabel* accountName_ = nullptr;
    QLabel* accountMeta_ = nullptr;
    QLabel* accountEmpty_ = nullptr;
    QLabel* statusTitle_ = nullptr;
    QLabel* statusHint_ = nullptr;
    QLabel* autoCountdown_ = nullptr;
    QPushButton* autoCancelButton_ = nullptr;
    QPushButton* startButton_ = nullptr;
    QCheckBox* autoDetectBox_ = nullptr;
    QPlainTextEdit* logView_ = nullptr;

    QTableWidget* accountTable_ = nullptr;
    QPushButton* addButton_ = nullptr;
    QPushButton* noteButton_ = nullptr;
    QPushButton* currentButton_ = nullptr;
    QPushButton* removeButton_ = nullptr;

    QCheckBox* autoStartBox_ = nullptr;
    QCheckBox* autoDetectSettingBox_ = nullptr;
    QCheckBox* autoConfirmBox_ = nullptr;
    QSpinBox* autoConfirmDelay_ = nullptr;
    QCheckBox* trayBox_ = nullptr;
    QLineEdit* processEdit_ = nullptr;
    QLabel* modelDirLabel_ = nullptr;
    QLabel* vaultPathLabel_ = nullptr;
};
