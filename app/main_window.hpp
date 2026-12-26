#pragma once
#include "account/model.hpp"
#include "account/store.hpp"
#include "bilibili/client.hpp"
#include "bilibili/dispatch.hpp"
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
    explicit MainWindow(const scanner::data_dir::Result& data,
                        const std::filesystem::path& legacyVault = {}, QWidget* parent = nullptr);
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
    bool saveAccounts(std::vector<scanner::account::Account> next);
    void refreshAccounts();
    void refreshScanPage();
    void setPage(int index);
    void log(const QString& message);

    void startScan();
    void beginScan(bool autoDetect);
    void stopScan();
    void resumeScanning(bool autoDetect);
    void onScannerEvent(std::uint64_t generation, const scanner::capture::Event& event);
    // qrBox/gameWindow：屏幕坐标（设计 D-10 门控）；窗口为空表示未跟随/已失去。
    void onPayload(const QString& payload, const scanner::ScreenBox& qrBox,
                   const scanner::ScreenBox& gameWindow);
    void promptConfirm(const scanner::QrPayload& qr, const scanner::account::Account& account);
    // Automatic confirmation: a visible countdown that the user can cancel. The
    // request is only sent when the countdown finishes, never from the scanner
    // callback, so a stale QR cannot be confirmed by a late timer.
    void armAutoConfirm(const scanner::QrPayload& qr, const scanner::account::Account& account);
    void tickAutoConfirm();
    void clearAutoConfirmCountdown();
    void cancelAutoConfirm();
    void fireAutoConfirm();
    void runLogin(const scanner::QrPayload& qr, const scanner::account::Account& account);
    void finishLogin(std::uint64_t generation, const std::string& accountId,
                     bool ok, const QString& message);

    void addAccount();
    void editNote();
    void removeAccount();
    void makeCurrent();
    void selectAccount(const std::string& id);
    int currentAccountIndex() const;
    const scanner::account::Account* currentAccount() const;

    void applySettings();
    void syncAutoConfirmPolicy();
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
    std::shared_ptr<scanner::mihoyo::Client> client_;
    std::shared_ptr<scanner::bilibili::Client> biliClient_;
    std::optional<scanner::account::Store> store_;
    std::vector<scanner::account::Account> accounts_;
    std::string currentId_;
    std::shared_ptr<std::atomic_bool> cancel_;
    bool scanning_ = false;
    bool shuttingDown_ = false;
    bool quitting_ = false;     // tray "退出" was chosen, so close means exit
    bool trayHintShown_ = false;
    std::string dataDir_;       // 解析后的数据目录（日志轮转与设置迁移的目标）
    long long logBytes_ = 0;    // 当前日志文件大小缓存（轮转判定，整改 #2）

    QSystemTrayIcon* tray_ = nullptr;
    QMenu* trayMenu_ = nullptr;
    QAction* trayScanAction_ = nullptr;

    scanner::AutoConfirmPolicy autoConfirm_;
    QTimer* autoConfirmTimer_ = nullptr;
    int autoConfirmLeftMs_ = 0;
    bool autoConfirmRun_ = false; // the in-flight login was started automatically
    // Set when a successful login scheduled the automatic exit; closeEvent uses
    // it only to write the correct reason to the activity log.
    bool autoExitPending_ = false;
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
    QCheckBox* autoExitBox_ = nullptr;
    QCheckBox* trayBox_ = nullptr;
    QLineEdit* processEdit_ = nullptr;
    // B 服登录数据（M3）：社区数据源开关 + 手动版本/oa_token/dispatch 兜底。
    QCheckBox* biliCommunityBox_ = nullptr;
    QCheckBox* biliManualBox_ = nullptr;
    QLineEdit* biliVersionEdit_ = nullptr;
    QLineEdit* biliOaTokenEdit_ = nullptr;
    QLineEdit* biliDispatchEdit_ = nullptr;
    QLabel* modelDirLabel_ = nullptr;
    QLabel* vaultPathLabel_ = nullptr;
};
