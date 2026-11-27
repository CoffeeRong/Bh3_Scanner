#include "main_window.hpp"

#include "add_account_dialog.hpp"
#include "async.hpp"
#include "icon_art.hpp"
#include "style.hpp"
#include "util/random.hpp"
#include "util/text.hpp"

#include "capture/scanner.hpp"
#include "flow/login_flow.hpp"
#include "qr_parser.hpp"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAction>
#include <QButtonGroup>
#include <QCheckBox>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QTextStream>
#include <QDesktopServices>
#include <QDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <QMessageBox>
#include <QMenu>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QSystemTrayIcon>
#include <QTableWidget>
#include <QTime>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace {

// Measured against the live server (2026-11-27): a login ticket is retired
// ~110 s after it is displayed even though the URL's expire parameter claims
// +120 h. All freshness decisions use this window instead of the parameter.
constexpr std::int64_t kGameQrRealTtlSeconds = 100;

QString stateTitle(const scanner::Snapshot& snap) {
    using scanner::State;
    switch (snap.state) {
        case State::Idle: return QStringLiteral("未在扫描");
        case State::PreparingAccount: return QStringLiteral("正在准备");
        case State::WaitingForGame: return QStringLiteral("等待游戏窗口");
        case State::Capturing:
            return snap.target == scanner::Target::GameWindow ? QStringLiteral("正在扫描游戏窗口")
                                                              : QStringLiteral("正在扫描屏幕");
        case State::Recovering: return QStringLiteral("正在恢复采集");
        case State::Scanning: return QStringLiteral("正在校验二维码");
        case State::ConfirmPending: return QStringLiteral("等待你的确认");
        case State::AutoConfirmPending: return QStringLiteral("即将自动登录");
        case State::Confirming: return QStringLiteral("正在登录游戏");
        case State::Success: return QStringLiteral("登录成功");
        case State::Failed: return QStringLiteral("登录失败");
    }
    return QStringLiteral("未在扫描");
}

QString stateHint(const scanner::Snapshot& snap) {
    using scanner::State;
    switch (snap.state) {
        case State::Idle: return QStringLiteral("点击开始扫描后，程序会监测屏幕上的游戏登录二维码。");
        case State::PreparingAccount: return QStringLiteral("正在检查账号与采集环境。");
        case State::WaitingForGame:
            return QStringLiteral("请先启动崩坏3并停留在扫码登录界面；检测到窗口后会自动开始扫描。");
        case State::Capturing:
            return snap.target == scanner::Target::GameWindow
                       ? QStringLiteral("已锁定游戏窗口，等待游戏显示登录二维码。")
                       : QStringLiteral("正在监测所有显示器上的游戏登录二维码。");
        case State::Recovering:
            return QStringLiteral("采集暂时中断（例如切屏或最小化），正在自动恢复。");
        case State::Scanning: return QStringLiteral("已识别到登录二维码，正在与服务器校验。");
        case State::ConfirmPending: return QStringLiteral("请在确认弹窗中选择是否使用当前账号登录。");
        case State::AutoConfirmPending:
            return QStringLiteral("自动确认已开启，倒计时结束后将直接登录；随时可以取消。");
        case State::Confirming: return QStringLiteral("正在为游戏客户端完成登录，请稍候。");
        case State::Success: return QStringLiteral("游戏客户端已完成登录。");
        case State::Failed: return QStringLiteral("登录未完成，请查看活动日志中的原因。");
    }
    return QString();
}

QString processNameFromSettings() {
    const QSettings settings;
    return settings.value(QStringLiteral("scan/process"), QStringLiteral("BH3.exe")).toString();
}

// The runtime icon shares the drawn artwork with the .ico resource (see
// app/icon_art.hpp and tools/icon_export.cpp): every size is rendered separately
// so the 16 px taskbar copy stays crisp up to the 256 px Explorer one.
QIcon appIcon() {
    QIcon icon;
    for (int size : {16, 24, 32, 48, 64, 128, 256}) {
        icon.addPixmap(app::drawAppIcon(size));
    }
    return icon;
}

} // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    const QSettings settings;
    std::string pathError;
    const auto vaultPath = scanner::account::Store::defaultPath(pathError);
    if (pathError.empty()) store_.emplace(vaultPath);
    client_.emplace(transport_, deviceId());

    buildUi();
    setupTray();
    loadAccounts();
    applySettings();
    refreshAccounts();
    refreshScanPage();

    if (!pathError.empty()) {
        log(QStringLiteral("无法定位账号库目录：") + QString::fromStdString(pathError));
    } else {
        // The vault path in the log makes "账号重启后丢失" diagnosable at a glance:
        // a redirected environment would show a path different from %LOCALAPPDATA%.
        log(QStringLiteral("账号库：") + QString::fromStdWString(vaultPath.wstring()));
    }
    log(QStringLiteral("Bh3_Scanner 已启动"));
    if (settings.value(QStringLiteral("scan/auto_start"), false).toBool() && currentAccount()) {
        QTimer::singleShot(400, this, &MainWindow::startScan);
    }
}

MainWindow::~MainWindow() {
    shuttingDown_ = true;
    if (cancel_) cancel_->store(true);
    scanner_.stop();
    if (tray_) tray_->hide();
}

void MainWindow::buildUi() {
    setWindowTitle(QStringLiteral("Bh3_Scanner"));
    resize(1080, 760);
    setMinimumSize(920, 640);

    const QSettings settings;
    if (settings.contains(QStringLiteral("window/geometry"))) {
        restoreGeometry(settings.value(QStringLiteral("window/geometry")).toByteArray());
    }

    setStyleSheet(app::style::sheet());

    auto* central = new QWidget(this);
    auto* layout = new QHBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* sidebar = new QFrame(central);
    sidebar->setObjectName(QStringLiteral("Sidebar"));
    sidebar->setFixedWidth(196);
    auto* side = new QVBoxLayout(sidebar);
    side->setContentsMargins(16, 22, 16, 18);
    side->setSpacing(6);

    auto* brand = new QLabel(QStringLiteral("Bh3_Scanner"), sidebar);
    brand->setObjectName(QStringLiteral("Brand"));
    side->addWidget(brand);
    auto* brandSub = new QLabel(QStringLiteral("崩坏3 扫码登录助手"), sidebar);
    brandSub->setObjectName(QStringLiteral("Muted"));
    side->addWidget(brandSub);
    side->addSpacing(18);

    nav_ = new QButtonGroup(this);
    nav_->setExclusive(true);
    const auto makeNav = [&](const QString& text, int page) {
        auto* button = new QPushButton(text, sidebar);
        button->setObjectName(QStringLiteral("NavButton"));
        button->setCheckable(true);
        button->setCursor(Qt::PointingHandCursor);
        button->setMinimumHeight(38);
        nav_->addButton(button, page);
        side->addWidget(button);
        return button;
    };
    navScan_ = makeNav(QStringLiteral("扫码"), 0);
    navAccounts_ = makeNav(QStringLiteral("账号"), 1);
    navSettings_ = makeNav(QStringLiteral("设置"), 2);
    navScan_->setChecked(true);
    connect(nav_, &QButtonGroup::idClicked, this, &MainWindow::setPage);

    side->addStretch();
    auto* version = new QLabel(QStringLiteral("v0.4.1 · GPL-3.0"), sidebar);
    version->setObjectName(QStringLiteral("Muted"));
    side->addWidget(version);
    layout->addWidget(sidebar);

    pages_ = new QStackedWidget(central);
    pages_->addWidget(buildScanPage());
    pages_->addWidget(buildAccountsPage());
    pages_->addWidget(buildSettingsPage());
    layout->addWidget(pages_, 1);

    setCentralWidget(central);
}

QWidget* MainWindow::buildScanPage() {
    auto* page = new QWidget();
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(32, 28, 32, 26);
    layout->setSpacing(16);

    auto* title = new QLabel(QStringLiteral("扫码登录"), page);
    title->setObjectName(QStringLiteral("PageTitle"));
    layout->addWidget(title);
    auto* subtitle = new QLabel(
        QStringLiteral("选择账号后开始扫描；识别到游戏登录二维码时会请求你确认，确认后由账号凭据完成登录。"),
        page);
    subtitle->setObjectName(QStringLiteral("PageSub"));
    subtitle->setWordWrap(true);
    layout->addWidget(subtitle);

    auto* accountCard = new QFrame(page);
    accountCard->setObjectName(QStringLiteral("Card"));
    auto* accountRow = new QHBoxLayout(accountCard);
    accountRow->setContentsMargins(20, 16, 20, 16);
    accountRow->setSpacing(12);
    auto* accountColumn = new QVBoxLayout();
    accountColumn->setSpacing(4);
    accountName_ = new QLabel(QStringLiteral("尚未添加账号"), accountCard);
    accountName_->setObjectName(QStringLiteral("AccountName"));
    accountMeta_ = new QLabel(QStringLiteral("添加官服账号后即可开始扫码"), accountCard);
    accountMeta_->setObjectName(QStringLiteral("Muted"));
    accountColumn->addWidget(accountName_);
    accountColumn->addWidget(accountMeta_);
    accountRow->addLayout(accountColumn, 1);
    auto* switchAccount = new QPushButton(QStringLiteral("切换账号"), accountCard);
    switchAccount->setObjectName(QStringLiteral("Link"));
    switchAccount->setCursor(Qt::PointingHandCursor);
    connect(switchAccount, &QPushButton::clicked, this, [this] { setPage(1); });
    accountRow->addWidget(switchAccount);
    layout->addWidget(accountCard);

    auto* controlCard = new QFrame(page);
    controlCard->setObjectName(QStringLiteral("Card"));
    auto* control = new QVBoxLayout(controlCard);
    control->setContentsMargins(20, 18, 20, 18);
    control->setSpacing(8);
    statusTitle_ = new QLabel(QStringLiteral("未在扫描"), controlCard);
    statusTitle_->setObjectName(QStringLiteral("StatusTitle"));
    statusHint_ = new QLabel(QStringLiteral("点击开始扫描后，程序会监测屏幕上的游戏登录二维码。"),
                             controlCard);
    statusHint_->setObjectName(QStringLiteral("Muted"));
    statusHint_->setWordWrap(true);
    control->addWidget(statusTitle_);
    control->addWidget(statusHint_);

    // Countdown row: only visible while an automatic confirmation is armed, so
    // the manual flow keeps its current look.
    auto* autoRow = new QHBoxLayout();
    autoRow->setSpacing(10);
    autoCountdown_ = new QLabel(controlCard);
    autoCountdown_->setObjectName(QStringLiteral("StatusTitle"));
    autoCountdown_->setVisible(false);
    autoCancelButton_ = new QPushButton(QStringLiteral("取消自动登录"), controlCard);
    autoCancelButton_->setObjectName(QStringLiteral("Link"));
    autoCancelButton_->setCursor(Qt::PointingHandCursor);
    autoCancelButton_->setVisible(false);
    connect(autoCancelButton_, &QPushButton::clicked, this, &MainWindow::cancelAutoConfirm);
    autoRow->addWidget(autoCountdown_);
    autoRow->addWidget(autoCancelButton_);
    autoRow->addStretch();
    control->addLayout(autoRow);

    autoConfirmTimer_ = new QTimer(this);
    autoConfirmTimer_->setInterval(1000);
    connect(autoConfirmTimer_, &QTimer::timeout, this, &MainWindow::tickAutoConfirm);

    control->addSpacing(6);
    auto* buttons = new QHBoxLayout();
    buttons->setSpacing(12);
    startButton_ = new QPushButton(QStringLiteral("开始扫描"), controlCard);
    startButton_->setObjectName(QStringLiteral("Primary"));
    startButton_->setMinimumSize(150, 40);
    startButton_->setCursor(Qt::PointingHandCursor);
    connect(startButton_, &QPushButton::clicked, this, [this] {
        if (scanning_) {
            stopScan();
        } else {
            startScan();
        }
    });
    buttons->addWidget(startButton_);
    autoDetectBox_ = new QCheckBox(QStringLiteral("自动跟随游戏窗口（关闭则扫描所有显示器）"), controlCard);
    connect(autoDetectBox_, &QCheckBox::toggled, this, [this](bool enabled) {
        QSettings().setValue(QStringLiteral("scan/auto_detect"), enabled);
        if (!scanning_) return;
        const bool wasScanning = scanning_;
        stopScan();
        if (wasScanning) startScan();
    });
    buttons->addWidget(autoDetectBox_);
    buttons->addStretch();
    control->addLayout(buttons);
    layout->addWidget(controlCard);

    auto* logCard = new QFrame(page);
    logCard->setObjectName(QStringLiteral("Card"));
    auto* logLayout = new QVBoxLayout(logCard);
    logLayout->setContentsMargins(20, 16, 20, 18);
    logLayout->setSpacing(8);
    auto* logTitle = new QLabel(QStringLiteral("活动日志"), logCard);
    logTitle->setObjectName(QStringLiteral("CardTitle"));
    logLayout->addWidget(logTitle);
    logView_ = new QPlainTextEdit(logCard);
    logView_->setReadOnly(true);
    logView_->setMaximumBlockCount(500);
    logView_->setPlaceholderText(QStringLiteral("扫描、确认与登录结果会记录在这里。"));
    logLayout->addWidget(logView_, 1);
    layout->addWidget(logCard, 1);

    return page;
}

QWidget* MainWindow::buildAccountsPage() {
    auto* page = new QWidget();
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(32, 28, 32, 26);
    layout->setSpacing(14);

    auto* title = new QLabel(QStringLiteral("账号"), page);
    title->setObjectName(QStringLiteral("PageTitle"));
    layout->addWidget(title);
    auto* subtitle = new QLabel(
        QStringLiteral("账号凭据使用 Windows DPAPI 整库加密保存在本机，仅当前 Windows 用户可解密。"
                       "请勿把账号库文件复制给他人，也不要截图分享登录二维码。"),
        page);
    subtitle->setObjectName(QStringLiteral("PageSub"));
    subtitle->setWordWrap(true);
    layout->addWidget(subtitle);

    accountEmpty_ = new QLabel(
        QStringLiteral("还没有账号。点击下方「添加官服账号」，用米游社 App 扫码即可完成添加。"),
        page);
    accountEmpty_->setObjectName(QStringLiteral("Muted"));
    accountEmpty_->setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);
    accountEmpty_->setMinimumHeight(96);
    layout->addWidget(accountEmpty_);

    accountTable_ = new QTableWidget(0, 4, page);
    accountTable_->setHorizontalHeaderLabels(
        {QStringLiteral("账号"), QStringLiteral("渠道"), QStringLiteral("UID（脱敏）"),
         QStringLiteral("备注")});
    accountTable_->verticalHeader()->setVisible(false);
    accountTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    accountTable_->setSelectionMode(QAbstractItemView::SingleSelection);
    accountTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    accountTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    accountTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    accountTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    accountTable_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    connect(accountTable_, &QTableWidget::itemSelectionChanged, this, [this] {
        const bool has = accountTable_->currentRow() >= 0;
        noteButton_->setEnabled(has);
        currentButton_->setEnabled(has);
        removeButton_->setEnabled(has);
    });
    connect(accountTable_, &QTableWidget::cellDoubleClicked, this, [this](int, int) { makeCurrent(); });
    layout->addWidget(accountTable_, 1);

    auto* buttons = new QHBoxLayout();
    buttons->setSpacing(10);
    addButton_ = new QPushButton(QStringLiteral("添加官服账号"), page);
    addButton_->setObjectName(QStringLiteral("Primary"));
    addButton_->setMinimumHeight(36);
    addButton_->setCursor(Qt::PointingHandCursor);
    connect(addButton_, &QPushButton::clicked, this, &MainWindow::addAccount);
    noteButton_ = new QPushButton(QStringLiteral("编辑备注"), page);
    connect(noteButton_, &QPushButton::clicked, this, &MainWindow::editNote);
    currentButton_ = new QPushButton(QStringLiteral("设为当前"), page);
    connect(currentButton_, &QPushButton::clicked, this, &MainWindow::makeCurrent);
    removeButton_ = new QPushButton(QStringLiteral("移除"), page);
    removeButton_->setObjectName(QStringLiteral("Danger"));
    connect(removeButton_, &QPushButton::clicked, this, &MainWindow::removeAccount);
    buttons->addWidget(addButton_);
    buttons->addWidget(noteButton_);
    buttons->addWidget(currentButton_);
    buttons->addStretch();
    buttons->addWidget(removeButton_);
    layout->addLayout(buttons);

    noteButton_->setEnabled(false);
    currentButton_->setEnabled(false);
    removeButton_->setEnabled(false);
    return page;
}

QWidget* MainWindow::buildSettingsPage() {
    const QSettings settings;
    auto* page = new QWidget();
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(32, 28, 32, 26);
    layout->setSpacing(14);

    auto* title = new QLabel(QStringLiteral("设置"), page);
    title->setObjectName(QStringLiteral("PageTitle"));
    layout->addWidget(title);
    auto* subtitle = new QLabel(QStringLiteral("扫描行为与数据位置。更改会在下一次开始扫描时生效。"), page);
    subtitle->setObjectName(QStringLiteral("PageSub"));
    layout->addWidget(subtitle);

    auto* scanCard = new QFrame(page);
    scanCard->setObjectName(QStringLiteral("Card"));
    auto* scanLayout = new QVBoxLayout(scanCard);
    scanLayout->setContentsMargins(20, 18, 20, 18);
    scanLayout->setSpacing(10);
    auto* scanTitle = new QLabel(QStringLiteral("扫描"), scanCard);
    scanTitle->setObjectName(QStringLiteral("CardTitle"));
    scanLayout->addWidget(scanTitle);

    autoStartBox_ = new QCheckBox(QStringLiteral("启动程序后自动开始扫描"), scanCard);
    autoStartBox_->setChecked(settings.value(QStringLiteral("scan/auto_start"), false).toBool());
    connect(autoStartBox_, &QCheckBox::toggled, this, [](bool on) {
        QSettings().setValue(QStringLiteral("scan/auto_start"), on);
    });
    scanLayout->addWidget(autoStartBox_);

    autoDetectSettingBox_ = new QCheckBox(QStringLiteral("默认跟随游戏窗口（关闭则扫描所有显示器）"), scanCard);
    autoDetectSettingBox_->setChecked(
        settings.value(QStringLiteral("scan/auto_detect"), true).toBool());
    connect(autoDetectSettingBox_, &QCheckBox::toggled, this, [this](bool on) {
        QSettings().setValue(QStringLiteral("scan/auto_detect"), on);
        const QSignalBlocker blocker(autoDetectBox_);
        autoDetectBox_->setChecked(on);
        if (scanning_) {
            stopScan();
            startScan();
        }
    });
    scanLayout->addWidget(autoDetectSettingBox_);

    autoConfirmBox_ = new QCheckBox(QStringLiteral("识别到登录码后自动确认（仅官服账号）"), scanCard);
    autoConfirmBox_->setChecked(
        settings.value(QStringLiteral("scan/auto_confirm"), false).toBool());
    scanLayout->addWidget(autoConfirmBox_);

    auto* confirmDelayRow = new QHBoxLayout();
    confirmDelayRow->addWidget(new QLabel(QStringLiteral("自动确认倒计时"), scanCard));
    autoConfirmDelay_ = new QSpinBox(scanCard);
    autoConfirmDelay_->setRange(scanner::AutoConfirmPolicy::kMinDelayMs / 1000,
                                scanner::AutoConfirmPolicy::kMaxDelayMs / 1000);
    autoConfirmDelay_->setSuffix(QStringLiteral(" 秒"));
    autoConfirmDelay_->setValue(
        settings.value(QStringLiteral("scan/auto_confirm_delay"), 5).toInt());
    connect(autoConfirmDelay_, &QSpinBox::valueChanged, this, [](int seconds) {
        QSettings().setValue(QStringLiteral("scan/auto_confirm_delay"), seconds);
    });
    confirmDelayRow->addWidget(autoConfirmDelay_);
    confirmDelayRow->addStretch();
    scanLayout->addLayout(confirmDelayRow);

    connect(autoConfirmBox_, &QCheckBox::toggled, this, [this](bool on) {
        const bool acked = QSettings().value(QStringLiteral("scan/auto_confirm_ack"), false).toBool();
        log(on ? QStringLiteral("勾选自动确认（风险确认状态：%1）")
                       .arg(acked ? QStringLiteral("已完成") : QStringLiteral("未完成"))
               : QStringLiteral("取消勾选自动确认。"));
        if (on && !acked) {
            const auto answer = QMessageBox::question(
                this, QStringLiteral("开启自动确认"),
                QStringLiteral("开启后，识别到当前账号的崩坏3登录码会直接完成登录，"
                               "不再弹出确认框，手机上也不需要再确认游戏登录。\n\n"
                               "倒计时期间可在扫码页点「取消自动登录」中止本次登录，"
                               "取消过的二维码不会被再次自动确认。\n\n确定开启吗？"),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
            log(answer == QMessageBox::Yes
                    ? QStringLiteral("风险确认对话框：用户选择了 Yes。")
                    : QStringLiteral("风险确认对话框：用户未选择 Yes。"));
            if (answer != QMessageBox::Yes) {
                const QSignalBlocker blocker(autoConfirmBox_);
                autoConfirmBox_->setChecked(false);
                QSettings().setValue(QStringLiteral("scan/auto_confirm"), false);
                if (autoConfirmDelay_) autoConfirmDelay_->setEnabled(false);
                applySettings();
                return;
            }
            QSettings().setValue(QStringLiteral("scan/auto_confirm_ack"), true);
        }
        QSettings().setValue(QStringLiteral("scan/auto_confirm"), on);
        if (!on) {
            // Closing the feature re-arms the risk confirmation: re-enabling it
            // later asks once more. While it stays enabled, never re-ask.
            QSettings().setValue(QStringLiteral("scan/auto_confirm_ack"), false);
        }
        if (autoConfirmDelay_) autoConfirmDelay_->setEnabled(on);
        log(QStringLiteral("自动确认设置已保存：%1。").arg(on ? QStringLiteral("开启") : QStringLiteral("关闭")));
        applySettings();
        if (!on && session_.snapshot().state == scanner::State::AutoConfirmPending) {
            cancelAutoConfirm();
        }
    });
    if (autoConfirmDelay_) autoConfirmDelay_->setEnabled(autoConfirmBox_->isChecked());

    auto* autoConfirmHelp = new QLabel(
        QStringLiteral("识别到当前账号的崩坏3登录码后，界面会显示倒计时并自动完成登录，"
                       "无需再点确认弹窗。每次开始扫描最多自动登录 3 次；"
                       "取消过的二维码不会被再次自动确认。"),
        scanCard);
    autoConfirmHelp->setObjectName(QStringLiteral("Muted"));
    autoConfirmHelp->setWordWrap(true);
    scanLayout->addWidget(autoConfirmHelp);

    auto* processRow = new QHBoxLayout();
    processRow->addWidget(new QLabel(QStringLiteral("游戏进程名"), scanCard));
    processEdit_ = new QLineEdit(processNameFromSettings(), scanCard);
    processEdit_->setMaximumWidth(240);
    auto* validator = new QRegularExpressionValidator(
        QRegularExpression(QStringLiteral("^[A-Za-z0-9_.-]{1,120}\\.exe$")), processEdit_);
    processEdit_->setValidator(validator);
    connect(processEdit_, &QLineEdit::editingFinished, this, [this] {
        const QString value = processEdit_->text().trimmed();
        if (!QRegularExpression(QStringLiteral("^[A-Za-z0-9_.-]{1,120}\\.exe$")).match(value).hasMatch()) {
            log(QStringLiteral("进程名格式无效，应为如 BH3.exe 的形式"));
            processEdit_->setText(processNameFromSettings());
            return;
        }
        QSettings().setValue(QStringLiteral("scan/process"), value);
    });
    processRow->addWidget(processEdit_);
    processRow->addStretch();
    scanLayout->addLayout(processRow);
    auto* processHelp = new QLabel(
        QStringLiteral("自动跟随窗口时用于识别游戏；修改后请重新开始扫描。"), scanCard);
    processHelp->setObjectName(QStringLiteral("Muted"));
    processHelp->setWordWrap(true);
    scanLayout->addWidget(processHelp);
    layout->addWidget(scanCard);

    // Tray integration is implemented but disabled: security software (火绒)
    // blocks Shell_NotifyIcon registration for unknown executables, so the
    // icon could never appear and closing looked broken. The code stays
    // (setupTray/updateTray/quitFromTray, app/tray setting); re-expose the
    // tray card once the executable is trusted. Closing now always exits.

    auto* dataCard = new QFrame(page);
    dataCard->setObjectName(QStringLiteral("Card"));
    auto* dataLayout = new QVBoxLayout(dataCard);
    dataLayout->setContentsMargins(20, 18, 20, 18);
    dataLayout->setSpacing(8);
    auto* dataTitle = new QLabel(QStringLiteral("数据"), dataCard);
    dataTitle->setObjectName(QStringLiteral("CardTitle"));
    dataLayout->addWidget(dataTitle);
    modelDirLabel_ = new QLabel(dataCard);
    modelDirLabel_->setObjectName(QStringLiteral("Muted"));
    modelDirLabel_->setWordWrap(true);
    vaultPathLabel_ = new QLabel(dataCard);
    vaultPathLabel_->setObjectName(QStringLiteral("Muted"));
    vaultPathLabel_->setWordWrap(true);
    dataLayout->addWidget(modelDirLabel_);
    dataLayout->addWidget(vaultPathLabel_);
    auto* openDir = new QPushButton(QStringLiteral("打开账号库所在文件夹"), dataCard);
    openDir->setCursor(Qt::PointingHandCursor);
    connect(openDir, &QPushButton::clicked, this, [this] {
        if (!store_) return;
        const QFileInfo info(QString::fromStdString(store_->path().string()));
        QDesktopServices::openUrl(QUrl::fromLocalFile(info.absolutePath()));
    });
    dataLayout->addWidget(openDir, 0, Qt::AlignLeft);
    layout->addWidget(dataCard);

    auto* about = new QLabel(
        QStringLiteral("Bh3_Scanner v0.4.1 · GPL-3.0\n"
                       "登录协议由账号凭据直接完成；程序不会记录密码、令牌或完整二维码。\n"
                       "首版仅支持官服账号，B 服账号暂不支持。"),
        page);
    about->setObjectName(QStringLiteral("Muted"));
    about->setWordWrap(true);
    layout->addWidget(about);
    layout->addStretch();
    return page;
}

void MainWindow::applySettings() {
    const QSettings settings;
    {
        const QSignalBlocker b1(autoStartBox_);
        const QSignalBlocker b2(autoDetectSettingBox_);
        const QSignalBlocker b3(autoConfirmBox_);
        const QSignalBlocker b4(autoConfirmDelay_);
        autoStartBox_->setChecked(settings.value(QStringLiteral("scan/auto_start"), false).toBool());
        autoDetectSettingBox_->setChecked(
            settings.value(QStringLiteral("scan/auto_detect"), true).toBool());
        autoConfirmBox_->setChecked(
            settings.value(QStringLiteral("scan/auto_confirm"), false).toBool());
        autoConfirmDelay_->setValue(
            settings.value(QStringLiteral("scan/auto_confirm_delay"), 5).toInt());
    }
    autoConfirmDelay_->setEnabled(autoConfirmBox_->isChecked());

    // The policy clamps the stored values, so a hand-edited ini cannot widen the
    // countdown or the per-session budget.
    scanner::AutoConfirmSettings confirmSettings;
    confirmSettings.enabled = autoConfirmBox_->isChecked();
    confirmSettings.delayMs = autoConfirmDelay_->value() * 1000;
    autoConfirm_.configure(confirmSettings);

    {
        const QSignalBlocker b(autoDetectBox_);
        autoDetectBox_->setChecked(
            settings.value(QStringLiteral("scan/auto_detect"), true).toBool());
    }
    processEdit_->setText(processNameFromSettings());

    const QString modelDir =
        QCoreApplication::applicationDirPath() + QStringLiteral("/ScanModel");
    modelDirLabel_->setText(QStringLiteral("识别模型：") + modelDir);
    vaultPathLabel_->setText(
        QStringLiteral("账号库：") +
        (store_ ? QString::fromStdString(store_->path().string()) : QStringLiteral("不可用")));
    updateTray();
}

void MainWindow::setupTray() {
    setWindowIcon(appIcon());
    tray_ = new QSystemTrayIcon(appIcon(), this);
    tray_->setToolTip(QStringLiteral("Bh3_Scanner"));
    trayMenu_ = new QMenu(this);

    trayScanAction_ = trayMenu_->addAction(QStringLiteral("开始扫描"));
    connect(trayScanAction_, &QAction::triggered, this, [this] {
        if (scanning_) {
            stopScan();
        } else {
            startScan();
        }
    });
    auto* showAction = trayMenu_->addAction(QStringLiteral("显示主窗口"));
    connect(showAction, &QAction::triggered, this, &MainWindow::showFromTray);
    trayMenu_->addSeparator();
    auto* quitAction = trayMenu_->addAction(QStringLiteral("退出"));
    connect(quitAction, &QAction::triggered, this, &MainWindow::quitFromTray);

    tray_->setContextMenu(trayMenu_);
    connect(tray_, &QSystemTrayIcon::activated, this,
            [this](QSystemTrayIcon::ActivationReason reason) {
                if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) {
                    showFromTray();
                }
            });
}

void MainWindow::updateTray() {
    // Disabled: see the note in buildSettingsPage. The tray object stays hidden
    // for the lifetime of the program.
}

void MainWindow::showFromTray() {
    showNormal();
    raise();
    activateWindow();
}

void MainWindow::quitFromTray() {
    quitting_ = true;
    close();
}

// Only speaks up when the tray is enabled and the user is not already looking at
// the window; otherwise it would duplicate the log line.
void MainWindow::notify(const QString& title, const QString& body) {
    if (!tray_ || !tray_->isVisible() || !QSystemTrayIcon::isSystemTrayAvailable()) return;
    if (isVisible() && isActiveWindow()) return;
    tray_->showMessage(title, body, QSystemTrayIcon::Information, 5000);
}

void MainWindow::showPage(int index) { setPage(index); }

void MainWindow::setPage(int index) {
    if (pages_) pages_->setCurrentIndex(index);
    if (QAbstractButton* button = nav_->button(index)) button->setChecked(true);
}

void MainWindow::log(const QString& message) {
    if (!logView_) return;
    const QString line = QStringLiteral("%1  %2")
                             .arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss")), message);
    logView_->appendPlainText(line);
    // Mirror to a file next to the exe so a diagnostic session survives a
    // closed window and can be collected without copying UI text.
    QFile debugLog(QCoreApplication::applicationDirPath() + QStringLiteral("/scanner_debug.log"));
    if (debugLog.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        QTextStream stream(&debugLog);
        stream << QDateTime::currentDateTime().toString(QStringLiteral("MM-dd hh:mm:ss"))
               << QStringLiteral("  ") << line << QStringLiteral("\n");
    }
}

std::string MainWindow::deviceId() {
    QSettings settings;
    QString id = settings.value(QStringLiteral("device/id")).toString();
    if (id.isEmpty()) {
        const auto generated = scanner::random::uuidV4();
        id = generated.empty()
                 ? QStringLiteral("00000000-0000-4000-8000-%1")
                       .arg(QStringLiteral("%1").arg(QDateTime::currentMSecsSinceEpoch() & 0xffffffffffffLL,
                                                     12, 16, QLatin1Char('0')))
                 : QString::fromStdString(generated);
        settings.setValue(QStringLiteral("device/id"), id);
    }
    return id.toStdString();
}

std::wstring MainWindow::processName() const {
    const QString value = processNameFromSettings();
    return value.toStdWString();
}

int MainWindow::currentAccountIndex() const {
    for (std::size_t i = 0; i < accounts_.size(); ++i) {
        if (accounts_[i].id == currentId_) return static_cast<int>(i);
    }
    return -1;
}

const scanner::account::Account* MainWindow::currentAccount() const {
    const int index = currentAccountIndex();
    return index >= 0 ? &accounts_[static_cast<std::size_t>(index)] : nullptr;
}

void MainWindow::loadAccounts() {
    if (!store_) return;
    const auto result = store_->load();
    if (result.missing) {
        accounts_.clear();
    } else if (result.damaged) {
        const auto moved = store_->quarantine();
        QString detail = QString::fromStdString(result.error);
        if (!moved.empty()) {
            detail += QStringLiteral("；已备份为 ") +
                      QString::fromStdString(moved.filename().string());
        }
        log(QStringLiteral("账号库无法读取：") + detail);
        accounts_.clear();
    } else if (!result.ok) {
        log(QStringLiteral("读取账号库失败：") + QString::fromStdString(result.error));
        accounts_.clear();
    } else {
        accounts_ = result.accounts;
    }

    currentId_ = QSettings().value(QStringLiteral("account/current")).toString().toStdString();
    if (currentAccountIndex() < 0) {
        currentId_ = accounts_.empty() ? std::string() : accounts_.front().id;
    }
}

bool MainWindow::saveAccounts() {
    if (!store_) {
        const QString message = QStringLiteral("账号库不可用，无法保存。账号重启后会丢失。");
        log(message);
        QMessageBox::warning(this, QStringLiteral("账号未保存"), message);
        return false;
    }
    std::string error;
    if (!store_->save(accounts_, error)) {
        const QString message = QStringLiteral("保存账号库失败：%1\n账号重启后会丢失，请检查磁盘/杀毒软件（路径见活动日志顶部）。")
                                    .arg(QString::fromStdString(error));
        log(message);
        QMessageBox::warning(this, QStringLiteral("账号未保存"), message);
        return false;
    }
    return true;
}

void MainWindow::refreshAccounts() {
    if (!accountTable_) return;
    if (accountEmpty_) accountEmpty_->setVisible(accounts_.empty());
    accountTable_->setRowCount(static_cast<int>(accounts_.size()));
    for (std::size_t i = 0; i < accounts_.size(); ++i) {
        const auto& account = accounts_[i];
        const int row = static_cast<int>(i);
        const QString name = (account.id == currentId_ ? QStringLiteral("● ")
                                                       : QStringLiteral("  ")) +
                             QString::fromStdString(account.displayName());
        accountTable_->setItem(row, 0, new QTableWidgetItem(name));
        accountTable_->setItem(row, 1,
                               new QTableWidgetItem(QString::fromUtf8(
                                   scanner::account::channelLabel(account.channel))));
        accountTable_->setItem(row, 2,
                               new QTableWidgetItem(QString::fromStdString(account.maskedUid())));
        accountTable_->setItem(row, 3, new QTableWidgetItem(QString::fromStdString(account.note)));
    }
    const int index = currentAccountIndex();
    if (index >= 0 && accountTable_->currentRow() != index) {
        accountTable_->selectRow(index);
    }
    refreshScanPage();
}

void MainWindow::refreshScanPage() {
    if (!statusTitle_) return;
    const auto snap = session_.snapshot();
    const auto* account = currentAccount();
    accountName_->setText(account ? QString::fromStdString(account->displayName())
                                  : QStringLiteral("尚未添加账号"));
    if (account) {
        accountMeta_->setText(QStringLiteral("%1 · %2")
                                  .arg(QString::fromUtf8(
                                      scanner::account::channelLabel(account->channel)),
                                       QString::fromStdString(account->maskedUid())));
    } else {
        accountMeta_->setText(QStringLiteral("添加官服账号后即可开始扫码"));
    }

    statusTitle_->setText(stateTitle(snap));
    statusHint_->setText(scanning_ ? stateHint(snap)
                                   : (account ? QStringLiteral("点击开始扫描，程序会监测游戏登录二维码。")
                                              : QStringLiteral("请先在账号页添加账号。")));

    // The countdown is the only place that shows the remaining time; a hidden
    // timer would be invisible automation, so the row is always shown while armed.
    const bool arming = scanning_ && snap.state == scanner::State::AutoConfirmPending;
    if (autoCountdown_) {
        autoCountdown_->setVisible(arming);
        autoCancelButton_->setVisible(arming);
        if (arming) {
            const int seconds = (autoConfirmLeftMs_ + 999) / 1000;
            autoCountdown_->setText(
                QStringLiteral("将在 %1 秒后自动登录").arg(seconds < 0 ? 0 : seconds));
        }
    }
    QString color;
    if (snap.state == scanner::State::Success) color = QStringLiteral("color:#15803d;");
    else if (snap.state == scanner::State::Failed) color = QStringLiteral("color:#b91c1c;");
    statusTitle_->setStyleSheet(color);

    startButton_->setText(scanning_ ? QStringLiteral("停止扫描") : QStringLiteral("开始扫描"));
    startButton_->setEnabled(scanning_ || account != nullptr);
    autoDetectBox_->setEnabled(!scanning_);
    if (!scanning_) {
        const QSignalBlocker blocker(autoDetectBox_);
        autoDetectBox_->setChecked(
            QSettings().value(QStringLiteral("scan/auto_detect"), true).toBool());
    }
    updateTray();
}

void MainWindow::startScan() {
    // A degraded session keeps scanning all displays; flipping the checkbox or
    // a manual stop returns to the normal follow-the-game behaviour.
    beginScan(!autoDetectDegraded_ && autoDetectBox_->isChecked());
}

void MainWindow::beginScan(bool autoDetect, bool resetAutoConfirmBudget) {
    if (scanning_ || shuttingDown_) return;
    if (!currentAccount()) {
        log(QStringLiteral("请先在账号页添加并选择一个账号。"));
        setPage(1);
        return;
    }
    scanner_.stop();

    scanner::capture::Options options;
    options.modelDir = QCoreApplication::applicationDirPath().toStdString() + "/ScanModel";
    options.processNames = {processName()};
    options.autoDetect = autoDetect;

    const auto generation = session_.start(options.autoDetect, false);
    session_.accountReady(generation, true);
    // A scan started by the user is a new auto-confirm budget. Resuming after a
    // finished login is NOT: the per-session limit must keep counting across
    // automatic resumes, or the limit can never be reached.
    if (resetAutoConfirmBudget) autoConfirm_.resetSession();
    cancel_ = std::make_shared<std::atomic_bool>(false);

    QPointer<MainWindow> self(this);
    std::wstring error;
    const bool started = scanner_.start(
        options,
        [self](const scanner::capture::Event& event) {
            Async::instance().post([self, event] {
                if (self) self->onScannerEvent(event);
            });
        },
        error);
    if (!started) {
        session_.stop();
        log(QStringLiteral("无法启动采集：") + QString::fromStdWString(error));
        refreshScanPage();
        return;
    }

    scanning_ = true;
    log(QStringLiteral("开始扫描（%1）")
            .arg(options.autoDetect ? QStringLiteral("跟随游戏窗口")
                                    : QStringLiteral("所有显示器")));
    refreshScanPage();

    if (options.autoDetect) {
        // A game running elevated (admin) cannot be identified by name from a
        // normal process: OpenProcess is refused and window discovery finds
        // nothing, forever. Fall back to scanning all displays instead.
        QTimer::singleShot(60000, this, [self] {
            if (!self || !self->scanning_) return;
            if (self->session_.snapshot().state != scanner::State::WaitingForGame) return;
            self->log(QStringLiteral(
                "60 秒未找到游戏窗口：游戏可能正以管理员权限运行（扫码器无权查询其进程），"
                "已自动切换为扫描所有显示器。"));
            self->stopScan();
            self->autoDetectDegraded_ = true; // stopScan cleared it; set after
            self->startScan();
        });
    }
}

void MainWindow::stopScan() {
    if (autoConfirmTimer_) autoConfirmTimer_->stop();
    autoConfirmLeftMs_ = 0;
    pendingQr_.reset();
    pendingAccount_.reset();
    if (cancel_) cancel_->store(true);
    scanner_.stop();
    if (scanning_) {
        session_.stop();
        log(QStringLiteral("已停止扫描"));
    }
    scanning_ = false;
    autoDetectDegraded_ = false; // a manual stop returns to the checked mode
    refreshScanPage();
}

void MainWindow::resumeScanning() {
    if (shuttingDown_ || !scanning_) return;
    stopScan();
    if (currentAccount()) {
        // A resume keeps the auto-confirm budget: the per-session limit counts
        // from the user's manual start, not from each finished login.
        beginScan(!autoDetectDegraded_ && autoDetectBox_->isChecked(), false);
    }
}

void MainWindow::onScannerEvent(const scanner::capture::Event& event) {
    if (!scanning_ || shuttingDown_) return;
    const auto generation = session_.snapshot().generation;
    using Kind = scanner::capture::Event::Kind;
    switch (event.kind) {
        case Kind::GameWindow:
            if (event.found) {
                session_.gameAppeared(generation);
                log(QStringLiteral("已找到游戏窗口：") + QString::fromStdWString(event.name));
            } else {
                session_.gameClosed(generation);
                log(QStringLiteral("游戏窗口已关闭，等待重新打开。"));
            }
            break;
        case Kind::Status:
            if (event.status == scanner::capture::Status::Recovering) {
                session_.captureLost(generation);
            } else if (event.status == scanner::capture::Status::Capturing) {
                session_.captureRecovered(generation);
            }
            break;
        case Kind::Payload:
            onPayload(QString::fromStdString(event.payload));
            break;
        case Kind::Fatal:
            log(QStringLiteral("采集失败：") + QString::fromStdWString(event.message));
            stopScan();
            break;
    }
    refreshScanPage();
}

void MainWindow::onPayload(const QString& payload) {
    if (!scanning_) return;
    const auto* account = currentAccount();
    if (!account) return;
    if (session_.snapshot().state != scanner::State::Capturing) return;

    const auto now = scanner::text::nowSeconds();
    const auto parsed = scanner::parseQr(payload.toStdString(), now);
    if (!parsed) {
        log(QStringLiteral("识别到二维码，但不是本程序支持的登录码，已忽略。"));
        return;
    }
    if (parsed->game != scanner::Game::Honkai3) {
        log(QStringLiteral("检测到其他游戏的登录二维码（%1），已忽略。")
                .arg(QString::fromUtf8(scanner::account::gameLabel(parsed->game))));
        return;
    }
    if (parsed->expiresAt <= now) {
        log(QStringLiteral("二维码已过期，请刷新游戏中的二维码。"));
        return;
    }

    const auto generation = session_.snapshot().generation;
    // Decide before admitting the ticket: the decision belongs to this code, and
    // the cache only answers "did the user already cancel it".
    const auto decision = autoConfirm_.evaluate(*parsed, *account,
                                                session_.isSuppressed(parsed->ticket), now);
    // The ticket cache expires with the code itself, so a refreshed code is
    // handled again instead of being suppressed by a fixed time window. The
    // URL's expire parameter cannot be trusted for that: the server retires
    // game tickets after ~110 s (measured 2026-11-27) while the parameter
    // claims days, so clamp it to the measured window.
    const std::int64_t effectiveExpiry =
        std::min<std::int64_t>(parsed->expiresAt, now + kGameQrRealTtlSeconds);
    if (!session_.submitTicket(generation, parsed->ticket, effectiveExpiry, now)) return;

    if (decision == scanner::AutoConfirmDecision::Allow) {
        session_.scanResult(generation, true, true);
        refreshScanPage();
        armAutoConfirm(*parsed, *account);
        return;
    }

    session_.scanResult(generation, true, false);
    refreshScanPage();
    if (autoConfirm_.settings().enabled) {
        log(QStringLiteral("需要手动确认：%1。")
                .arg(QString::fromUtf8(scanner::decisionLabel(decision))));
    }
    promptConfirm(*parsed, *account);
}

void MainWindow::armAutoConfirm(const scanner::QrPayload& qr,
                                const scanner::account::Account& account) {
    if (shuttingDown_ || !scanning_ || !autoConfirmTimer_) return;
    pendingQr_ = qr;
    pendingAccount_ = account;
    autoConfirmLeftMs_ = autoConfirm_.delayMs();
    autoConfirmTimer_->start();
    log(QStringLiteral("识别到登录码，%1 秒后自动登录「%2」；可在扫码页取消。")
            .arg(autoConfirmLeftMs_ / 1000)
            .arg(QString::fromStdString(account.displayName())));
    notify(QStringLiteral("识别到登录码"),
           QStringLiteral("%1 秒后自动登录「%2」，可在扫码页取消。")
               .arg(autoConfirmLeftMs_ / 1000)
               .arg(QString::fromStdString(account.displayName())));
    refreshScanPage();
}

void MainWindow::tickAutoConfirm() {
    if (autoConfirmLeftMs_ <= 0) {
        fireAutoConfirm();
        return;
    }
    autoConfirmLeftMs_ -= autoConfirmTimer_ ? autoConfirmTimer_->interval() : 1000;
    if (autoConfirmLeftMs_ <= 0) {
        fireAutoConfirm();
        return;
    }
    refreshScanPage();
}

void MainWindow::cancelAutoConfirm() {
    if (autoConfirmTimer_) autoConfirmTimer_->stop();
    autoConfirmLeftMs_ = 0;
    pendingQr_.reset();
    pendingAccount_.reset();
    const auto generation = session_.snapshot().generation;
    if (session_.snapshot().state == scanner::State::AutoConfirmPending) {
        session_.cancelPending(generation);
        log(QStringLiteral("已取消自动登录，本次二维码需要手动确认。"));
    }
    refreshScanPage();
}

void MainWindow::fireAutoConfirm() {
    if (autoConfirmTimer_) autoConfirmTimer_->stop();
    autoConfirmLeftMs_ = 0;
    if (shuttingDown_ || !scanning_ || !pendingQr_ || !pendingAccount_) {
        pendingQr_.reset();
        pendingAccount_.reset();
        refreshScanPage();
        return;
    }
    const auto generation = session_.snapshot().generation;
    // The state machine is the authority: a lost target, a stop or a newer
    // session invalidates the countdown even though the timer fired.
    if (!session_.autoConfirmDue(generation)) {
        pendingQr_.reset();
        pendingAccount_.reset();
        refreshScanPage();
        return;
    }
    autoConfirmRun_ = true;
    autoConfirm_.onAutoConfirmRan();
    const auto qr = *pendingQr_;
    const auto account = *pendingAccount_;
    pendingQr_.reset();
    pendingAccount_.reset();
    log(QStringLiteral("自动确认：正在登录「%1」。")
            .arg(QString::fromStdString(account.displayName())));
    refreshScanPage();
    runLogin(qr, account);
}

// Forces the window to the foreground: Windows only lets the foreground
// process call SetForegroundWindow, so a background scanner would be ignored by
// the plain Qt activateWindow(). Attaching to the foreground thread's input
// queue borrows the permission; the TOPMOST/NOTOPMOST nudge guarantees z-order.
void MainWindow::bringToFront() {
    if (!isVisible()) showFromTray();
    setWindowState((windowState() & ~Qt::WindowMinimized) | Qt::WindowActive);
    raise();
    activateWindow();
    const HWND hwnd = reinterpret_cast<HWND>(winId());
    const HWND foreground = GetForegroundWindow();
    if (foreground != hwnd) {
        const DWORD foregroundThread = GetWindowThreadProcessId(foreground, nullptr);
        const DWORD currentThread = GetCurrentThreadId();
        if (foregroundThread != 0 && foregroundThread != currentThread) {
            AttachThreadInput(currentThread, foregroundThread, TRUE);
            SetForegroundWindow(hwnd);
            AttachThreadInput(currentThread, foregroundThread, FALSE);
        } else {
            SetForegroundWindow(hwnd);
        }
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

void MainWindow::promptConfirm(const scanner::QrPayload& qr,
                               const scanner::account::Account& account) {
    const auto generation = session_.snapshot().generation;
    // A modal dialog on a hidden window would be invisible: bring the window to
    // the foreground before asking, otherwise the scan would look stuck. This
    // also covers the auto-confirm limit fallback, which is treated as an
    // abnormal state: the user may be looking elsewhere entirely.
    bringToFront();
    QMessageBox box(this);
    box.setWindowTitle(QStringLiteral("确认登录"));
    box.setIcon(QMessageBox::Question);
    box.setText(QStringLiteral("是否使用该账号登录崩坏3？"));
    box.setInformativeText(QStringLiteral("游戏：%1\n渠道：%2\n账号：%3（%4）\n\n"
                                          "确认后，游戏客户端会直接完成登录，无需在手机上再次操作。")
                               .arg(QString::fromUtf8(scanner::account::gameLabel(qr.game)),
                                    QString::fromUtf8(scanner::account::channelLabel(account.channel)),
                                    QString::fromStdString(account.displayName()),
                                    QString::fromStdString(account.maskedUid())));
    auto* confirm = box.addButton(QStringLiteral("确认登录"), QMessageBox::AcceptRole);
    auto* cancel = box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
    box.setDefaultButton(confirm);
    box.exec();

    if (session_.snapshot().generation != generation) return;
    if (box.clickedButton() == confirm) {
        session_.confirm(generation);
        refreshScanPage();
        runLogin(qr, account);
    } else if (box.clickedButton() == cancel) {
        session_.cancelPending(generation);
        log(QStringLiteral("已取消本次登录。"));
        refreshScanPage();
    }
}

void MainWindow::runLogin(const scanner::QrPayload& qr,
                          const scanner::account::Account& account) {
    const auto generation = session_.snapshot().generation;
    cancel_ = std::make_shared<std::atomic_bool>(false);
    auto cancel = cancel_;
    auto* client = &*client_;
    auto outcome = std::make_shared<scanner::flow::LoginResult>();
    QPointer<MainWindow> self(this);

    log(QStringLiteral("正在使用「%1」登录游戏…")
            .arg(QString::fromStdString(account.displayName())));
    Async::instance().run(
        [client, cancel, qr, account, outcome] {
            scanner::flow::GameLogin login(*client);
            *outcome = login.run(account, qr, *cancel);
        },
        [self, outcome, generation] {
            if (!self) return;
            self->finishLogin(generation, outcome->ok(),
                              QString::fromStdString(outcome->message));
        });
}

void MainWindow::finishLogin(std::uint64_t generation, bool ok, const QString& message) {
    if (shuttingDown_) return;
    if (session_.snapshot().generation != generation) return;
    // A confirmed ticket is spent; an expired one can never succeed either.
    // Retiring both keeps the game screen (which may still show the old code)
    // from triggering repeated confirmation prompts.
    session_.confirmResult(generation, ok, !ok && message.contains(QStringLiteral("过期")));
    if (!ok && autoConfirmRun_) {
        // One failure is enough: stop confirming on the user's behalf and hand
        // the next code back to the manual flow.
        autoConfirm_.onAutoConfirmFailed();
        log(QStringLiteral("自动登录失败，本次会话已关闭自动确认，请手动确认。"));
    }
    autoConfirmRun_ = false;
    if (ok) {
        const int index = currentAccountIndex();
        if (index >= 0) {
            auto& account = accounts_[static_cast<std::size_t>(index)];
            account.lastLoginAt = scanner::text::nowSeconds();
            const QString name = QString::fromStdString(account.displayName());
            saveAccounts();
            refreshAccounts();
            log(QStringLiteral("登录成功：%1").arg(name));
            notify(QStringLiteral("登录成功"), QStringLiteral("已在「%1」完成崩坏3登录。").arg(name));
        } else {
            log(QStringLiteral("登录成功。"));
            notify(QStringLiteral("登录成功"), QStringLiteral("崩坏3已完成登录。"));
        }
    } else {
        const QString reason = message.isEmpty() ? QStringLiteral("未知原因") : message;
        log(QStringLiteral("登录失败：") + reason);
        notify(QStringLiteral("登录失败"), reason);
    }
    refreshScanPage();
    QTimer::singleShot(ok ? 600 : 1500, this, [this] { resumeScanning(); });
}

void MainWindow::addAccount() {
    if (!client_) {
        log(QStringLiteral("网络组件未初始化，无法添加账号。"));
        return;
    }
    AddAccountDialog dialog(*client_, this);
    if (dialog.exec() != QDialog::Accepted) return;
    const auto account = dialog.account();
    if (!account) return;

    for (auto& existing : accounts_) {
        if (existing.uid == account->uid && existing.channel == account->channel) {
            existing.mid = account->mid;
            existing.stoken = account->stoken;
            if (!account->nickname.empty()) existing.nickname = account->nickname;
            if (!saveAccounts()) return;
            selectAccount(existing.id);
            log(QStringLiteral("账号已更新：%1")
                    .arg(QString::fromStdString(existing.displayName())));
            return;
        }
    }

    accounts_.push_back(*account);
    if (!saveAccounts()) return;
    selectAccount(account->id);
    log(QStringLiteral("已添加账号：%1（%2）")
            .arg(QString::fromStdString(account->displayName()),
                 QString::fromStdString(account->maskedUid())));
}

void MainWindow::editNote() {
    const int row = accountTable_->currentRow();
    if (row < 0) return;
    auto& account = accounts_[static_cast<std::size_t>(row)];
    bool accepted = false;
    const QString note = QInputDialog::getText(
        this, QStringLiteral("编辑备注"), QStringLiteral("备注（仅保存在本机）"),
        QLineEdit::Normal, QString::fromStdString(account.note), &accepted);
    if (!accepted) return;
    if (note.size() > 120) {
        log(QStringLiteral("备注过长，最多 120 个字符。"));
        return;
    }
    account.note = note.trimmed().toStdString();
    if (saveAccounts()) refreshAccounts();
}

void MainWindow::removeAccount() {
    const int row = accountTable_->currentRow();
    if (row < 0) return;
    auto& account = accounts_[static_cast<std::size_t>(row)];
    const auto answer = QMessageBox::question(
        this, QStringLiteral("移除账号"),
        QStringLiteral("确定移除「%1」吗？移除后需要重新扫码添加。")
            .arg(QString::fromStdString(account.displayName())),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes) return;
    if (scanning_) stopScan();
    accounts_.erase(accounts_.begin() + row);
    if (currentAccountIndex() < 0) {
        currentId_ = accounts_.empty() ? std::string() : accounts_.front().id;
    }
    saveAccounts();
    refreshAccounts();
    log(QStringLiteral("账号已移除。"));
}

void MainWindow::makeCurrent() {
    const int row = accountTable_->currentRow();
    if (row < 0) return;
    selectAccount(accounts_[static_cast<std::size_t>(row)].id);
}

void MainWindow::selectAccount(const std::string& id) {
    currentId_ = id;
    QSettings().setValue(QStringLiteral("account/current"),
                         QString::fromStdString(currentId_));
    refreshAccounts();
}

void MainWindow::closeEvent(QCloseEvent* event) {
    // Closing always exits: the tray fallback is disabled (see buildSettingsPage)
    // because security software blocks its icon registration.
    log(QStringLiteral("关闭窗口：退出进程（托盘功能已禁用：安全软件拦截托盘注册）。"));
    shuttingDown_ = true;
    stopScan();
    if (tray_) tray_->hide();
    QSettings().setValue(QStringLiteral("window/geometry"), saveGeometry());
    event->accept();
}
