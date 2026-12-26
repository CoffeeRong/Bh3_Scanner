#include "main_window.hpp"

#include "add_account_sheet.hpp"
#include "async.hpp"
#include "data_dir.hpp"
#include "icon_art.hpp"
#include "style.hpp"
#include "util/random.hpp"
#include "util/text.hpp"

#include "capture/scanner.hpp"
#include "flow/login_flow.hpp"
#include "qr_parser.hpp"
#include "scan/auto_exit.hpp"

#include <QAbstractButton>
#include <QApplication>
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
#include <QDir>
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
#include <QScrollArea>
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

// 两个协议客户端都借用 transport。后台任务拿到任一客户端，便同时持有其传输层。
struct LoginClients {
    explicit LoginClients(std::string deviceId) : official(transport, std::move(deviceId)) {}
    scanner::net::WinHttpTransport transport;
    scanner::mihoyo::Client official;
    scanner::bilibili::Client bili{transport};
};

// 在 GUI 线程读取一次设置，登录期间的修改只影响下一次请求。
scanner::bilibili::DispatchOptions biliDispatchOptions(const QSettings& settings) {
    scanner::bilibili::DispatchOptions options;
    options.allowCommunity =
        settings.value(QStringLiteral("bilibili/community_api"), true).toBool();
    const bool manualMode = settings.value(QStringLiteral("bilibili/version_mode"),
                                           QStringLiteral("auto"))
                                .toString()
                                .compare(QStringLiteral("manual"), Qt::CaseInsensitive) == 0;
    if (manualMode) {
        options.manualVersion =
            settings.value(QStringLiteral("bilibili/version")).toString().trimmed().toStdString();
        options.manualOaToken =
            settings.value(QStringLiteral("bilibili/oa_token")).toString().trimmed().toStdString();
        options.manualDispatch =
            settings.value(QStringLiteral("bilibili/dispatch")).toString().trimmed().toStdString();
    }
    return options;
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

MainWindow::MainWindow(const scanner::data_dir::Result& data,
                       const std::filesystem::path& legacyVault, QWidget* parent)
    : QMainWindow(parent), dataDir_(data.directory) {
    const QSettings settings;
    std::string pathError;
    const auto vaultPath = scanner::account::Store::pathForDataDir(data, pathError);
    if (pathError.empty()) {
        store_.emplace(vaultPath);
        if (!legacyVault.empty()) store_->setLegacyPath(legacyVault); // D-8 账号库迁移源
    }
    const auto clients = std::make_shared<LoginClients>(deviceId());
    client_ = {clients, &clients->official};
    biliClient_ = {clients, &clients->bili};

    buildUi();
    setupTray();
    loadAccounts();
    if (!store_) {
        addButton_->setEnabled(false);
        accountEmpty_->setText(QStringLiteral("账号库不可用，已暂停写入。请查看扫码页的活动日志。"));
    }
    applySettings();
    refreshAccounts();
    refreshScanPage();

    if (data.source == scanner::data_dir::Source::AppDataFallback)
        log(QStringLiteral("程序目录不可写，已改用本地应用数据目录。"));
    if (data.source == scanner::data_dir::Source::EnvOverride)
        log(QStringLiteral("已使用 BH3_DATA_DIR 指定的数据目录。"));
    if (!data.warning.empty()) {
        log(QStringLiteral("数据目录提示：") + QString::fromStdString(data.warning));
    }
    if (!pathError.empty()) {
        log(QStringLiteral("无法定位账号库目录：") + QString::fromStdString(pathError));
    }
    log(QStringLiteral("Bh3_Scanner 已启动"));
    if (settings.value(QStringLiteral("scan/auto_start"), false).toBool()) {
        if (currentAccount()) {
            QTimer::singleShot(400, this, [this, generation = session_.snapshot().generation] {
                if (session_.snapshot().generation == generation && autoStartBox_->isChecked())
                    startScan();
            });
        } else {
            // A silent no-op is the worst outcome for the unattended flow: the
            // user believes the program will scan, but no account exists yet.
            log(QStringLiteral(
                "已开启「启动程序后自动开始扫描」，但当前没有账号，未启动扫描。"));
        }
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
    auto* version = new QLabel(QStringLiteral("v%1 · GPL-3.0").arg(qApp->applicationVersion()), sidebar);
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
    accountMeta_ = new QLabel(QStringLiteral("添加账号后即可开始扫码"), accountCard);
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
        QStringLiteral("还没有账号。点击下方「添加账号」：官服用米游社 App 扫码，B服使用 B 站账号登录。"),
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
    addButton_ = new QPushButton(QStringLiteral("添加账号"), page);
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
    // 设置项变多（扫描 / B服登录数据 / 数据）后会超出窗口高度，必须可滚动，
    // 否则布局被压缩、文字互相重叠。
    auto* pageLayout = new QVBoxLayout(page);
    pageLayout->setContentsMargins(0, 0, 0, 0);

    auto* scroll = new QScrollArea(page);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* content = new QWidget();
    scroll->setWidget(content);
    pageLayout->addWidget(scroll);

    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(32, 28, 32, 26);
    layout->setSpacing(14);

    auto* title = new QLabel(QStringLiteral("设置"), content);
    title->setObjectName(QStringLiteral("PageTitle"));
    layout->addWidget(title);
    auto* subtitle =
        new QLabel(QStringLiteral("管理扫描行为、B服登录数据和本地文件，查看项目信息。"), content);
    subtitle->setObjectName(QStringLiteral("PageSub"));
    layout->addWidget(subtitle);

    auto* scanCard = new QFrame(content);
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

    autoConfirmBox_ =
        new QCheckBox(QStringLiteral("识别到登录码后自动确认（官服与 B服均适用）"), scanCard);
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
    connect(autoConfirmDelay_, &QSpinBox::valueChanged, this, [this](int seconds) {
        QSettings().setValue(QStringLiteral("scan/auto_confirm_delay"), seconds);
        syncAutoConfirmPolicy();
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
                               "安全约束（请务必了解）：只有二维码出现在**游戏窗口内**时"
                               "才会自动确认；网页、图片、视频等屏幕其他位置的登录码"
                               "一律要求手动确认。\n\n"
                               "倒计时期间可在扫码页点「取消自动登录」中止本次登录，"
                               "取消过的二维码不会被再次自动确认；与「启动程序后自动开始"
                               "扫描」同时开启时，本程序将以零交互方式运行。\n\n确定开启吗？"),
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

    // 显式开关：只影响“登录成功之后”，不改变扫码/确认路径；失败必须留在
    // 程序里继续等下一张码，因此文案与判定都只看成功这一条件。
    autoExitBox_ = new QCheckBox(
        QStringLiteral("登录成功后自动退出程序（手动与自动确认均适用）"), scanCard);
    autoExitBox_->setChecked(
        settings.value(QStringLiteral("scan/auto_exit_after_login"), false).toBool());
    connect(autoExitBox_, &QCheckBox::toggled, this, [this](bool on) {
        QSettings().setValue(QStringLiteral("scan/auto_exit_after_login"), on);
        log(QStringLiteral("自动退出设置已保存：%1。")
                .arg(on ? QStringLiteral("开启") : QStringLiteral("关闭")));
    });
    scanLayout->addWidget(autoExitBox_);
    auto* autoExitHelp = new QLabel(
        QStringLiteral("任何一次登录成功都会在约 1 秒后退出程序；登录失败会继续扫描。"
                       "与「启动程序后自动开始扫描」「自动确认」同时开启即为无人值守登录。"),
        scanCard);
    autoExitHelp->setObjectName(QStringLiteral("Muted"));
    autoExitHelp->setWordWrap(true);
    scanLayout->addWidget(autoExitHelp);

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

    // B 服登录数据（M3）：dispatch/版本号的来源与兜底。社区数据源断档时
    // 用户可手动填版本或直接粘贴 dispatch，无需等程序更新。
    auto* biliCard = new QFrame(page);
    biliCard->setObjectName(QStringLiteral("Card"));
    auto* biliLayout = new QVBoxLayout(biliCard);
    biliLayout->setContentsMargins(20, 18, 20, 18);
    biliLayout->setSpacing(8);
    auto* biliTitle = new QLabel(QStringLiteral("B服登录数据"), biliCard);
    biliTitle->setObjectName(QStringLiteral("CardTitle"));
    biliLayout->addWidget(biliTitle);

    biliCommunityBox_ = new QCheckBox(
        QStringLiteral("自动获取当前版本与分发信息（社区数据源）"), biliCard);
    biliCommunityBox_->setChecked(
        settings.value(QStringLiteral("bilibili/community_api"), true).toBool());
    biliLayout->addWidget(biliCommunityBox_);
    auto* biliHint = new QLabel(
        QStringLiteral("关闭后，B服登录需要有效的本地缓存、手动填写的版本与 oa_token，或完整的 dispatch。"),
        biliCard);
    biliHint->setObjectName(QStringLiteral("Muted"));
    biliHint->setWordWrap(true);
    biliLayout->addWidget(biliHint);

    biliManualBox_ = new QCheckBox(
        QStringLiteral("手动指定版本信息（社区数据源没有当前版本时使用）"), biliCard);
    biliManualBox_->setChecked(
        settings.value(QStringLiteral("bilibili/version_mode"), QStringLiteral("auto"))
                .toString()
                .compare(QStringLiteral("manual"), Qt::CaseInsensitive) == 0);
    biliLayout->addWidget(biliManualBox_);

    auto* biliManualPane = new QWidget(biliCard);
    auto* biliManualLayout = new QVBoxLayout(biliManualPane);
    biliManualLayout->setContentsMargins(0, 0, 0, 0);
    biliManualLayout->setSpacing(6);
    auto* versionRow = new QHBoxLayout();
    versionRow->addWidget(new QLabel(QStringLiteral("游戏版本"), biliManualPane));
    biliVersionEdit_ = new QLineEdit(biliManualPane);
    biliVersionEdit_->setPlaceholderText(QStringLiteral("例如 9.2"));
    biliVersionEdit_->setText(
        settings.value(QStringLiteral("bilibili/version")).toString());
    versionRow->addWidget(biliVersionEdit_);
    biliManualLayout->addLayout(versionRow);
    auto* tokenRow = new QHBoxLayout();
    tokenRow->addWidget(new QLabel(QStringLiteral("oa_token"), biliManualPane));
    biliOaTokenEdit_ = new QLineEdit(biliManualPane);
    biliOaTokenEdit_->setPlaceholderText(QStringLiteral("可选：该版本的 oa_token"));
    biliOaTokenEdit_->setText(
        settings.value(QStringLiteral("bilibili/oa_token")).toString());
    tokenRow->addWidget(biliOaTokenEdit_);
    biliManualLayout->addLayout(tokenRow);
    auto* dispatchRow = new QHBoxLayout();
    dispatchRow->addWidget(new QLabel(QStringLiteral("dispatch"), biliManualPane));
    biliDispatchEdit_ = new QLineEdit(biliManualPane);
    biliDispatchEdit_->setPlaceholderText(
        QStringLiteral("可选：直接粘贴 dispatch 原文，跳过版本和分发查询"));
    biliDispatchEdit_->setText(
        settings.value(QStringLiteral("bilibili/dispatch")).toString());
    dispatchRow->addWidget(biliDispatchEdit_);
    biliManualLayout->addLayout(dispatchRow);
    biliManualPane->setVisible(biliManualBox_->isChecked());
    biliLayout->addWidget(biliManualPane);

    const auto saveBiliSettings = [this] {
        QSettings settings;
        settings.setValue(QStringLiteral("bilibili/community_api"),
                          biliCommunityBox_->isChecked());
        settings.setValue(QStringLiteral("bilibili/version_mode"),
                          biliManualBox_->isChecked() ? QStringLiteral("manual")
                                                      : QStringLiteral("auto"));
        settings.setValue(QStringLiteral("bilibili/version"), biliVersionEdit_->text().trimmed());
        settings.setValue(QStringLiteral("bilibili/oa_token"),
                          biliOaTokenEdit_->text().trimmed());
        settings.setValue(QStringLiteral("bilibili/dispatch"),
                          biliDispatchEdit_->text().trimmed());
    };
    connect(biliCommunityBox_, &QCheckBox::toggled, this, [this, saveBiliSettings](bool) {
        saveBiliSettings();
        log(QStringLiteral("B服登录数据设置已更新。"));
    });
    connect(biliManualBox_, &QCheckBox::toggled, this,
            [this, saveBiliSettings, biliManualPane](bool on) {
                biliManualPane->setVisible(on);
                saveBiliSettings();
                log(QStringLiteral("B服登录数据设置已更新。"));
            });
    for (QLineEdit* edit : {biliVersionEdit_, biliOaTokenEdit_, biliDispatchEdit_}) {
        connect(edit, &QLineEdit::editingFinished, this, saveBiliSettings);
    }
    layout->addWidget(biliCard);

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
        const QFileInfo info(QString::fromStdWString(store_->path().wstring()));
        QDesktopServices::openUrl(QUrl::fromLocalFile(info.absolutePath()));
    });
    dataLayout->addWidget(openDir, 0, Qt::AlignLeft);
    layout->addWidget(dataCard);

    auto* dataDirLabel = new QLabel(dataCard);
    dataDirLabel->setObjectName(QStringLiteral("Muted"));
    dataDirLabel->setWordWrap(true);
    dataDirLabel->setText(
        dataDir_.empty()
            ? QStringLiteral("数据目录：不可用（设置将退回默认位置）")
            : QStringLiteral("数据目录：%1")
                  .arg(QString::fromStdString(dataDir_)));
    dataLayout->addWidget(dataDirLabel);

    auto* about = new QFrame(content);
    about->setObjectName(QStringLiteral("Card"));
    auto* aboutLayout = new QVBoxLayout(about);
    aboutLayout->setContentsMargins(20, 18, 20, 18);
    aboutLayout->setSpacing(8);
    auto* aboutTitle = new QLabel(QStringLiteral("关于"), about);
    aboutTitle->setObjectName(QStringLiteral("CardTitle"));
    aboutLayout->addWidget(aboutTitle);
    auto* identity = new QHBoxLayout();
    auto* logo = new QLabel(about);
    logo->setPixmap(app::drawAppIcon(40));
    identity->addWidget(logo);
    identity->addSpacing(4);
    auto* name = new QLabel(QStringLiteral("Bh3_Scanner"), about);
    name->setObjectName(QStringLiteral("AccountName"));
    identity->addWidget(name);
    auto* version = new QLabel(QStringLiteral("v%1").arg(qApp->applicationVersion()), about);
    version->setObjectName(QStringLiteral("Chip"));
    identity->addWidget(version, 0, Qt::AlignVCenter);
    identity->addStretch();
    const QUrl repository(QStringLiteral("https://github.com/CoffeeRong/Bh3_Scanner"));
    auto* link = new QPushButton(QStringLiteral("GitHub · %1").arg(repository.path().mid(1)), about);
    link->setObjectName(QStringLiteral("Link"));
    link->setCursor(Qt::PointingHandCursor);
    link->setToolTip(repository.toString());
    connect(link, &QPushButton::clicked, about, [about, repository] {
        if (!QDesktopServices::openUrl(repository)) {
            QMessageBox::information(about, QStringLiteral("打开项目仓库"),
                QStringLiteral("无法打开默认浏览器，请复制以下地址访问：\n%1").arg(repository.toString()));
        }
    });
    identity->addWidget(link);
    aboutLayout->addLayout(identity);
    auto* description = new QLabel(
        QStringLiteral("支持官服（米游社扫码）和 B服（B 站账号）。按 GPL-3.0 许可证开源。\n"
                       "活动日志不记录密码、令牌或完整二维码。"), about);
    description->setObjectName(QStringLiteral("Muted"));
    description->setWordWrap(true);
    aboutLayout->addWidget(description);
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
        const QSignalBlocker b7(autoExitBox_);
        autoStartBox_->setChecked(settings.value(QStringLiteral("scan/auto_start"), false).toBool());
        autoDetectSettingBox_->setChecked(
            settings.value(QStringLiteral("scan/auto_detect"), true).toBool());
        autoConfirmBox_->setChecked(
            settings.value(QStringLiteral("scan/auto_confirm"), false).toBool());
        autoConfirmDelay_->setValue(
            settings.value(QStringLiteral("scan/auto_confirm_delay"), 5).toInt());
        autoExitBox_->setChecked(
            settings.value(QStringLiteral("scan/auto_exit_after_login"), false).toBool());
        // B 服登录数据：与设置页控件保持同步（blob 可能被手工编辑过）。
        const QSignalBlocker b5(biliCommunityBox_);
        const QSignalBlocker b6(biliManualBox_);
        biliCommunityBox_->setChecked(
            settings.value(QStringLiteral("bilibili/community_api"), true).toBool());
        biliManualBox_->setChecked(settings.value(QStringLiteral("bilibili/version_mode"),
                                                 QStringLiteral("auto"))
                                       .toString()
                                       .compare(QStringLiteral("manual"),
                                                Qt::CaseInsensitive) == 0);
    }
    autoConfirmDelay_->setEnabled(autoConfirmBox_->isChecked());

    // The policy clamps the stored values, so a hand-edited ini cannot widen the
    // countdown or the per-session budget.
    syncAutoConfirmPolicy();

    {
        const QSignalBlocker b(autoDetectBox_);
        autoDetectBox_->setChecked(
            settings.value(QStringLiteral("scan/auto_detect"), true).toBool());
    }
    processEdit_->setText(processNameFromSettings());

    const QString modelDir =
        QCoreApplication::applicationDirPath() + QStringLiteral("/ScanModel");
    modelDirLabel_->setText(QStringLiteral("识别模型：") + modelDir);
    // 宽字符转换：path().string() 走 ANSI 代码页，中文目录会乱码（整改 §9.1 #9）。
    vaultPathLabel_->setText(
        QStringLiteral("账号库：") +
        (store_ ? QString::fromStdWString(store_->path().wstring()) : QStringLiteral("不可用")));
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
    // Mirror to the data directory so a diagnostic session survives a closed
    // window and can be collected without copying UI text.
    // 整改 #2：1 MiB × 2 文件轮转（scanner.log → scanner.log.1），不再写 exe 目录。
    QString logPath;
    if (!dataDir_.empty()) {
        QDir().mkpath(QString::fromStdString(dataDir_) + QStringLiteral("/logs"));
        logPath = QString::fromStdString(dataDir_) + QStringLiteral("/logs/scanner.log");
        QFile existing(logPath);
        if (logBytes_ == 0 && existing.exists()) logBytes_ = existing.size();
        if (logBytes_ > 1024 * 1024) {
            QFile oldGeneration(logPath + QStringLiteral(".1"));
            oldGeneration.remove();
            if (existing.rename(logPath + QStringLiteral(".1"))) logBytes_ = 0;
        }
    } else {
        logPath = QCoreApplication::applicationDirPath() + QStringLiteral("/scanner_debug.log");
    }
    QFile debugLog(logPath);
    if (debugLog.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        const QString fileLine = QDateTime::currentDateTime().toString(QStringLiteral("MM-dd hh:mm:ss")) +
                                 QStringLiteral("  ") + line + QStringLiteral("\n");
        QTextStream stream(&debugLog);
        stream << fileLine;
        logBytes_ += static_cast<long long>(fileLine.toUtf8().size());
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
    auto result = store_->load();
    if (result.damaged) {
        const auto moved = store_->quarantine();
        QString detail = QString::fromStdString(result.error);
        if (!moved.empty()) {
            detail += QStringLiteral("；已备份为 ") +
                      QString::fromStdString(moved.filename().string());
        } else {
            store_.reset(); // 无法隔离时，禁止覆盖尚未成功读取的文件。
        }
        log(QStringLiteral("账号库无法读取：") + detail);
        accounts_.clear();
    } else if (!result.ok) {
        log(QStringLiteral("读取账号库失败：") + QString::fromStdString(result.error));
        store_.reset();
        accounts_.clear();
    } else {
        accounts_ = std::move(result.accounts);
        if (!result.legacyCleanup.empty()) {
            log(QStringLiteral("数据目录迁移：") + QString::fromStdString(result.legacyCleanup));
        }
    }

    currentId_ = QSettings().value(QStringLiteral("account/current")).toString().toStdString();
    if (currentAccountIndex() < 0) {
        currentId_ = accounts_.empty() ? std::string() : accounts_.front().id;
    }
}

bool MainWindow::saveAccounts(std::vector<scanner::account::Account> next) {
    std::string error;
    if (!store_ || !store_->save(next, error)) {
        const QString message = QStringLiteral("账号库未更新：%1\n请在设置页检查账号库位置和写入权限。")
                                    .arg(QString::fromStdString(error));
        log(message);
        QMessageBox::warning(this, QStringLiteral("账号未保存"), message);
        return false;
    }
    accounts_ = std::move(next);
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
        accountMeta_->setText(QStringLiteral("添加账号后即可开始扫码"));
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

void MainWindow::syncAutoConfirmPolicy() {
    // Already armed countdowns keep the duration shown to the user.
    scanner::AutoConfirmSettings settings;
    settings.enabled = autoConfirmBox_->isChecked();
    settings.delayMs = autoConfirmDelay_->value() * 1000;
    autoConfirm_.configure(settings);
}

void MainWindow::startScan() {
    if (scanning_ || shuttingDown_) return;
    // Only a new scan resets the budget. Automatic resumes and the fallback
    // to all displays share the original limit and failure state.
    autoConfirm_.resetSession();
    beginScan(autoDetectBox_->isChecked());
}

void MainWindow::beginScan(bool autoDetect) {
    if (scanning_ || shuttingDown_) return;
    if (!currentAccount()) {
        log(QStringLiteral("请先在账号页添加并选择一个账号。"));
        setPage(1);
        return;
    }
    scanner_.stop();

    scanner::capture::Options options;
    options.modelDir = (QCoreApplication::applicationDirPath() + QStringLiteral("/ScanModel")).toStdWString();
    options.processNames = {processName()};
    options.autoDetect = autoDetect;

    const auto generation = session_.start(options.autoDetect, false);
    session_.accountReady(generation, true);
    cancel_ = std::make_shared<std::atomic_bool>(false);

    QPointer<MainWindow> self(this);
    std::wstring error;
    const bool started = scanner_.start(
        options,
        [self, generation](const scanner::capture::Event& event) {
            Async::instance().post([self, generation, event] {
                if (self) self->onScannerEvent(generation, event);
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
        QTimer::singleShot(60000, this, [this, generation] {
            const auto snap = session_.snapshot();
            if (snap.generation != generation || snap.state != scanner::State::WaitingForGame) return;
            log(QStringLiteral(
                "60 秒未找到游戏窗口：游戏可能正以管理员权限运行（扫码器无权查询其进程），"
                "已自动切换为扫描所有显示器。"));
            resumeScanning(false);
        });
    }
}

void MainWindow::stopScan() {
    clearAutoConfirmCountdown();
    autoConfirmRun_ = false;
    autoExitPending_ = false;
    if (cancel_) cancel_->store(true);
    scanner_.stop();
    if (scanning_) {
        session_.stop();
        log(QStringLiteral("已停止扫描"));
    }
    scanning_ = false;
    refreshScanPage();
}

void MainWindow::resumeScanning(bool autoDetect) {
    if (shuttingDown_ || !scanning_) return;
    stopScan();
    if (currentAccount()) beginScan(autoDetect);
}

void MainWindow::onScannerEvent(std::uint64_t generation, const scanner::capture::Event& event) {
    if (!scanning_ || shuttingDown_ || session_.snapshot().generation != generation) return;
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
            onPayload(QString::fromStdString(event.payload), event.qrBox, event.gameWindow);
            break;
        case Kind::Fatal:
            log(QStringLiteral("采集失败：") + QString::fromStdWString(event.message));
            stopScan();
            break;
    }
    if (pendingQr_ && session_.snapshot().state != scanner::State::AutoConfirmPending) {
        clearAutoConfirmCountdown();
        log(QStringLiteral("游戏窗口已变化或采集中断，已取消自动登录。"));
    }
    refreshScanPage();
}

void MainWindow::onPayload(const QString& payload, const scanner::ScreenBox& qrBox,
                           const scanner::ScreenBox& gameWindow) {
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

    // 自动确认的窗口门控（设计 D-10，整改 §9.1 #1a）：截取的是整块显示器，
    // 网页/图片/视频里的崩坏3登录码与游戏内的无法区分，而 fetch 接口无鉴权——
    // 任何人铸一张官服格式的票都能通过格式校验。因此自动确认只在二维码外框落在
    // 游戏窗口矩形内时放行；窗口未知（未跟随/已失去）或码在窗口外一律回落手动。
    const bool insideGameWindow = scanner::qrInsideWindow(qrBox, gameWindow);
    if (decision == scanner::AutoConfirmDecision::Allow && !insideGameWindow) {
        log(QStringLiteral("识别到的二维码不在游戏窗口内，已跳过自动确认，请手动确认。"));
    }
    if (decision == scanner::AutoConfirmDecision::Allow && insideGameWindow) {
        session_.scanResult(generation, true, true);
        refreshScanPage();
        armAutoConfirm(*parsed, *account);
        return;
    }

    session_.scanResult(generation, true, false);
    refreshScanPage();
    // 门控拒绝已在上面记过原因；这里只补其它拒绝理由，避免出现
    // "需要手动确认：允许自动确认"这种自相矛盾的日志（真机复验时发现）。
    if (autoConfirm_.settings().enabled &&
        decision != scanner::AutoConfirmDecision::Allow) {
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

void MainWindow::clearAutoConfirmCountdown() {
    if (autoConfirmTimer_) autoConfirmTimer_->stop();
    autoConfirmLeftMs_ = 0;
    pendingQr_.reset();
    pendingAccount_.reset();
}

void MainWindow::cancelAutoConfirm() {
    clearAutoConfirmCountdown();
    const auto generation = session_.snapshot().generation;
    if (session_.snapshot().state == scanner::State::AutoConfirmPending) {
        session_.cancelPending(generation);
        log(QStringLiteral("已取消自动登录，本次二维码需要手动确认。"));
    }
    refreshScanPage();
}

void MainWindow::fireAutoConfirm() {
    const auto generation = session_.snapshot().generation;
    // The state machine is the authority: a lost target, a stop or a newer
    // session invalidates the countdown even though the timer fired.
    if (shuttingDown_ || !scanning_ || !pendingQr_ || !pendingAccount_ ||
        !session_.autoConfirmDue(generation)) {
        clearAutoConfirmCountdown();
        refreshScanPage();
        return;
    }
    autoConfirmRun_ = true;
    autoConfirm_.onAutoConfirmRan();
    const auto qr = *pendingQr_;
    const auto account = *pendingAccount_;
    clearAutoConfirmCountdown();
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
    // 整改 §9.1 #1d/#1e：不抢前台，改用任务栏闪烁提示。原先 bringToFront() 会把
    // 窗口强行切到最前，用户在别的窗口敲回车就可能误点「确认登录」；现在默认按钮
    // 是「取消」，误触最坏只是忽略一张码，不会登录。
    if (!isVisible()) show();
    QApplication::alert(this, 0); // 任务栏闪烁，不夺焦点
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
    box.setDefaultButton(cancel); // 默认「取消」：回车/误触不会登录
    box.setEscapeButton(cancel);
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
    // 捕获 shared_ptr 副本而非裸指针：关窗后 worker 仍能用它们跑完（整改 #10）。
    auto client = client_;
    auto biliClient = biliClient_;
    std::filesystem::path cache;
    if (!dataDir_.empty()) cache = scanner::data_dir::pathFromUtf8(dataDir_) / L"channel_meta.json";
    const auto options = biliDispatchOptions(QSettings());
    auto outcome = std::make_shared<scanner::flow::LoginResult>();
    QPointer<MainWindow> self(this);

    log(QStringLiteral("正在使用「%1」登录游戏…")
            .arg(QString::fromStdString(account.displayName())));
    Async::instance().run(
        [client, biliClient, cache, options, cancel, qr, account, outcome] {
            scanner::bilibili::DispatchProvider dispatch(*biliClient, cache, options);
            scanner::flow::GameLogin login(*client, *biliClient, dispatch);
            *outcome = login.run(account, qr, *cancel);
        },
        [self, outcome, generation, accountId = account.id] {
            if (!self) return;
            self->finishLogin(generation, accountId, outcome->ok(),
                              QString::fromStdString(outcome->message));
        });
}

void MainWindow::finishLogin(std::uint64_t generation, const std::string& accountId,
                             bool ok, const QString& message) {
    if (shuttingDown_) return;
    if (session_.snapshot().generation != generation) return;
    // Read the setting at completion time, not at scan start: toggling it while
    // a login is in flight applies to that login's result. The pure predicate
    // keeps the "success only, never on failure" rule testable.
    const bool autoExit = scanner::shouldAutoExitAfterLogin(
        QSettings().value(QStringLiteral("scan/auto_exit_after_login"), false).toBool(), ok,
        shuttingDown_);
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
        auto next = accounts_;
        const auto account = std::find_if(next.begin(), next.end(),
            [&](const auto& candidate) { return candidate.id == accountId; });
        if (account != next.end()) {
            account->lastLoginAt = scanner::text::nowSeconds();
            const QString name = QString::fromStdString(account->displayName());
            saveAccounts(std::move(next));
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
    if (autoExit) {
        // A successful login is terminal for this run: do not restart capture
        // (resumeScanning would log "开始扫描" and start a thread we are about
        // to join again). Give the user a moment to see the success log, then
        // close through the normal closeEvent path so geometry is persisted.
        autoExitPending_ = true;
        log(QStringLiteral("登录成功，按设置将在 %1 秒后自动退出程序。")
                .arg(scanner::kAutoExitDelayMs / 1000));
        QTimer::singleShot(scanner::kAutoExitDelayMs, this, [this, generation] {
            if (!shuttingDown_ && session_.snapshot().generation == generation) close();
        });
        return;
    }
    QTimer::singleShot(ok ? 600 : 1500, this, [this, generation] {
        const auto snap = session_.snapshot();
        if (snap.generation == generation) resumeScanning(snap.autoDetect);
    });
}

void MainWindow::addAccount() {
    if (!client_) {
        log(QStringLiteral("网络组件未初始化，无法添加账号。"));
        return;
    }
    if (!biliClient_) {
        log(QStringLiteral("网络组件未初始化，无法添加账号。"));
        return;
    }
    // 渠道切换在对话框内的「官服 / B服」标签里完成，不再单独弹选择框。
    AddAccountSheet sheet(client_, biliClient_, dataDir_, this);
    if (sheet.exec() != QDialog::Accepted) return;
    const auto account = sheet.account();
    if (!account) return;

    auto next = accounts_;
    for (auto& existing : next) {
        if (existing.uid == account->uid && existing.channel == account->channel) {
            if (account->channel == scanner::account::Channel::Bilibili) {
                existing.accessKey = account->accessKey;
                existing.verifiedAt = account->verifiedAt;
            } else {
                existing.mid = account->mid;
                existing.stoken = account->stoken;
            }
            if (!account->nickname.empty()) existing.nickname = account->nickname;
            const auto id = existing.id;
            const auto name = QString::fromStdString(existing.displayName());
            if (!saveAccounts(std::move(next))) return;
            selectAccount(id);
            log(QStringLiteral("账号已更新：%1").arg(name));
            return;
        }
    }

    next.push_back(*account);
    if (!saveAccounts(std::move(next))) return;
    selectAccount(account->id);
    log(QStringLiteral("已添加账号：%1（%2·%3）")
            .arg(QString::fromStdString(account->displayName()),
                 QString::fromUtf8(scanner::account::channelLabel(account->channel)),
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
    auto next = accounts_;
    next[static_cast<std::size_t>(row)].note = note.trimmed().toStdString();
    if (saveAccounts(std::move(next))) refreshAccounts();
}

void MainWindow::removeAccount() {
    const int row = accountTable_->currentRow();
    if (row < 0) return;
    auto& account = accounts_[static_cast<std::size_t>(row)];
    const auto answer = QMessageBox::question(
        this, QStringLiteral("移除账号"),
        QStringLiteral("确定移除「%1」吗？移除后需要重新添加该账号。")
            .arg(QString::fromStdString(account.displayName())),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes) return;
    if (scanning_) stopScan();
    auto next = accounts_;
    next.erase(next.begin() + row);
    if (!saveAccounts(std::move(next))) return;
    if (currentAccountIndex() < 0) {
        selectAccount(accounts_.empty() ? std::string() : accounts_.front().id);
    } else {
        refreshAccounts();
    }
    log(QStringLiteral("账号已移除。"));
}

void MainWindow::makeCurrent() {
    const int row = accountTable_->currentRow();
    if (row < 0) return;
    selectAccount(accounts_[static_cast<std::size_t>(row)].id);
}

void MainWindow::selectAccount(const std::string& id) {
    const bool changed = id != currentId_;
    currentId_ = id;
    QSettings().setValue(QStringLiteral("account/current"),
                         QString::fromStdString(currentId_));
    // 整改 §9.1 #11：切换账号必须作废在途的自动确认倒计时——否则倒计时到期会用
    // **另一个账号**（甚至另一个渠道）去确认当前码。0.4.1 的头文件注释声称会中止，
    // 实现里其实没有；多渠道后这变成正确性问题。
    if (changed && autoConfirmLeftMs_ > 0) {
        cancelAutoConfirm();
        log(QStringLiteral("已切换账号，自动确认倒计时已取消。"));
    }
    refreshAccounts();
}

void MainWindow::closeEvent(QCloseEvent* event) {
    // Closing always exits: the tray fallback is disabled (see buildSettingsPage)
    // because security software blocks its icon registration. A scheduled
    // auto-exit uses this same path so capture is joined and geometry is saved.
    log(autoExitPending_
            ? QStringLiteral("登录成功，按设置自动退出程序。")
            : QStringLiteral("关闭窗口：退出进程（托盘功能已禁用：安全软件拦截托盘注册）。"));
    shuttingDown_ = true;
    stopScan();
    if (tray_) tray_->hide();
    QSettings().setValue(QStringLiteral("window/geometry"), saveGeometry());
    event->accept();
}
