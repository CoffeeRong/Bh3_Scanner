#include "add_account_bili_page.hpp"

#include "async.hpp"
#include "captcha_window.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDesktopServices>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <string>
#include <utility>

// —— CaptchaMailbox ——

void CaptchaMailbox::deliver(std::optional<scanner::bilibili::CaptchaAnswer> value) {
    {
        std::lock_guard lock(mutex);
        answer = std::move(value);
        done = true;
    }
    cv.notify_all();
}

std::optional<scanner::bilibili::CaptchaAnswer> CaptchaMailbox::wait(
    const std::shared_ptr<std::atomic_bool>& cancel, int timeoutMs) {
    std::unique_lock lock(mutex);
    cv.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                [&] { return done || (cancel && cancel->load()); });
    if (done) return answer;
    return std::nullopt;
}

void CaptchaMailbox::reset() {
    std::lock_guard lock(mutex);
    answer.reset();
    done = false;
}

// —— AddBiliAccountPage ——

namespace {
// 等待上限：服务端 120s 超时先到；这里留余量兜底，避免 worker 永久阻塞。
constexpr int kCaptchaWaitMs = 150000;
constexpr int kCaptchaTimeoutMs = 120000; // 与 CaptchaServer 默认一致

// 提权检测：以管理员权限运行时绝不自动唤起浏览器——那会让浏览器继承提升的
// 完整性级别（安全风险），且 Windows 可能因跨级别唤起失败。此时只展示链接。
bool processIsElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elevation{};
    DWORD size = sizeof(elevation);
    const bool ok = GetTokenInformation(token, TokenElevation, &elevation, size, &size) != FALSE;
    CloseHandle(token);
    return ok && elevation.TokenIsElevated != 0;
}
} // namespace

AddBiliAccountPage::AddBiliAccountPage(std::shared_ptr<scanner::bilibili::Client> client,
                                       const std::string& dataDir, QWidget* parent)
    : QWidget(parent),
      client_(std::move(client)),
      dataDir_(dataDir),
      mailbox_(std::make_shared<CaptchaMailbox>()) {
    setMinimumWidth(470);
    captchaServer_.setTimeoutMs(kCaptchaTimeoutMs);
    buildUi();

    connect(&captchaServer_, &scanner::bilibili::CaptchaServer::resultReady, this,
            [this](const QString& challenge, const QString& validate) {
                mailbox_->deliver(scanner::bilibili::CaptchaAnswer{
                    challenge.toStdString(), captchaUserId_, validate.toStdString()});
            });
    connect(&captchaServer_, &scanner::bilibili::CaptchaServer::failed, this,
            [this](const QString& reason) {
                setStatus(QStringLiteral("安全验证失败：") + reason);
                mailbox_->deliver(std::nullopt);
            });
    // 用户主动关闭验证（极验 X）：challenge 已作废，收起验证区并允许整体重试。
    connect(&captchaServer_, &scanner::bilibili::CaptchaServer::cancelled, this, [this] {
        captchaCancelled_ = true;
        if (captchaWindow_) captchaWindow_->setVisible(false);
        if (captchaLinkRow_) captchaLinkRow_->setVisible(false);
        captchaUrl_.clear();
        setStatus(
            QStringLiteral("已取消安全验证。如仍需添加，请重新点击「登录 B 站并保存账号」。"));
        emit preferredSizeChanged();
        mailbox_->deliver(std::nullopt); // 唤醒等待中的 worker
    });
}

AddBiliAccountPage::~AddBiliAccountPage() {
    ++attempt_;
    if (cancel_) cancel_->store(true);
    mailbox_->deliver(std::nullopt); // 唤醒可能仍在等待的 worker
    captchaServer_.stop();
}

bool AddBiliAccountPage::captchaVisible() const {
    return captchaWindow_ && captchaWindow_->isVisible();
}

void AddBiliAccountPage::activate() {
    // 本页无自动启动动作：由用户填表或导入后触发。
}

void AddBiliAccountPage::deactivate() {
    ++attempt_;
    if (cancel_) cancel_->store(true);
    mailbox_->deliver(std::nullopt);
    captchaServer_.stop();
    if (captchaWindow_) captchaWindow_->setVisible(false);
    setBusy(false);
    emit preferredSizeChanged();
}

void AddBiliAccountPage::buildUi() {
    // 左右分栏：左侧表单固定宽度，右侧内嵌验证区（隐藏时不占位）。
    auto* outer = new QHBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(16);

    auto* leftPane = new QWidget(this);
    leftPane->setMinimumWidth(430);
    leftPane->setMaximumWidth(560);
    outer->addWidget(leftPane);

    auto* root = new QVBoxLayout(leftPane);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(14);

    auto* subtitle = new QLabel(
        QStringLiteral("使用 B 站账号密码登录。凭据由 Windows DPAPI 加密保存，仅当前 "
                       "Windows 用户可解密；密码只在内存中存在，不会保存。"),
        this);
    subtitle->setObjectName("PageSub");
    subtitle->setWordWrap(true);
    root->addWidget(subtitle);

    auto* card = new QFrame(this);
    card->setObjectName("Card");
    auto* cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(20, 20, 20, 20);
    cardLayout->setSpacing(10);

    auto* accountRow = new QHBoxLayout();
    accountRow->addWidget(new QLabel(QStringLiteral("B 站账号："), card));
    accountEdit_ = new QLineEdit(card);
    accountEdit_->setPlaceholderText(QStringLiteral("B 站账号 / 手机号"));
    accountRow->addWidget(accountEdit_);
    cardLayout->addLayout(accountRow);

    auto* passwordRow = new QHBoxLayout();
    passwordRow->addWidget(new QLabel(QStringLiteral("密　码："), card));
    passwordEdit_ = new QLineEdit(card);
    passwordEdit_->setEchoMode(QLineEdit::Password);
    passwordRow->addWidget(passwordEdit_);
    cardLayout->addLayout(passwordRow);

    loginButton_ = new QPushButton(QStringLiteral("登录 B 站并保存账号"), card);
    cardLayout->addWidget(loginButton_);

    status_ = new QLabel(QStringLiteral("输入 B 站账号与密码后点击登录。"), card);
    status_->setObjectName("StatusHint");
    status_->setAlignment(Qt::AlignCenter);
    status_->setWordWrap(true);
    cardLayout->addWidget(status_);

    // 验证链接备用通道：浏览器唤起可能被系统拒绝（例如 Edge 已有提权实例在运行，
    // Windows 不允许跨完整性级别唤起），链接必须可见、可复制、可重试。
    captchaLinkRow_ = new QWidget(card);
    auto* linkLayout = new QHBoxLayout(captchaLinkRow_);
    linkLayout->setContentsMargins(0, 0, 0, 0);
    linkLayout->setSpacing(6);
    captchaUrlEdit_ = new QLineEdit(captchaLinkRow_);
    captchaUrlEdit_->setReadOnly(true);
    captchaUrlEdit_->setPlaceholderText(QStringLiteral("验证链接"));
    linkLayout->addWidget(captchaUrlEdit_, 1);
    auto* copyLink = new QPushButton(QStringLiteral("复制链接"), captchaLinkRow_);
    auto* reopenLink = new QPushButton(QStringLiteral("重新打开"), captchaLinkRow_);
    linkLayout->addWidget(copyLink);
    linkLayout->addWidget(reopenLink);
    captchaLinkRow_->setVisible(false);
    cardLayout->addWidget(captchaLinkRow_);
    connect(copyLink, &QPushButton::clicked, this, [this] {
        if (captchaUrl_.isEmpty()) return;
        QApplication::clipboard()->setText(captchaUrl_);
        setStatus(QStringLiteral("验证链接已复制，请粘贴到浏览器完成验证。"));
    });
    connect(reopenLink, &QPushButton::clicked, this, [this] {
        if (captchaUrl_.isEmpty()) return;
        if (captchaWindow_ && captchaWindow_->isVisible() && CaptchaWindow::available()) {
            captchaWindow_->open(captchaUrl_, captchaWindow_->property("userDataDir").toString());
            setStatus(QStringLiteral("已重新加载验证页面，请在 %1 秒内完成。")
                          .arg(kCaptchaTimeoutMs / 1000));
            return;
        }
        openCaptchaLink();
    });

    root->addWidget(card);

    auto* risk = new QLabel(
        QStringLiteral("风险提示：协议登录可能触发 B 站风控（失败时请改用下方手动导入）。"
                       "需要安全验证时会在系统浏览器打开极验页面，完成后自动继续。"),
        this);
    risk->setObjectName("Muted");
    risk->setWordWrap(true);
    root->addWidget(risk);

    // 手动导入（D-1 后备路径）：E5 不可用或被风控时，粘贴凭据验活入库。
    manualBox_ = new QCheckBox(QStringLiteral("高级：手动导入 access_key"), this);
    root->addWidget(manualBox_);

    auto* manualCard = new QFrame(this);
    manualCard->setObjectName("Card");
    auto* manualLayout = new QVBoxLayout(manualCard);
    manualLayout->setContentsMargins(20, 16, 20, 16);
    manualLayout->setSpacing(8);
    auto* manualHint = new QLabel(
        QStringLiteral("粘贴 uid 与 access_key，程序先验活再保存。适合账号密码登录不可用的场景。"),
        manualCard);
    manualHint->setObjectName("Muted");
    manualHint->setWordWrap(true);
    manualLayout->addWidget(manualHint);
    auto* uidRow = new QHBoxLayout();
    uidRow->addWidget(new QLabel(QStringLiteral("uid："), manualCard));
    manualUidEdit_ = new QLineEdit(manualCard);
    manualUidEdit_->setPlaceholderText(QStringLiteral("B 站数字 uid"));
    uidRow->addWidget(manualUidEdit_);
    manualLayout->addLayout(uidRow);
    auto* keyRow = new QHBoxLayout();
    keyRow->addWidget(new QLabel(QStringLiteral("access_key："), manualCard));
    manualKeyEdit_ = new QLineEdit(manualCard);
    keyRow->addWidget(manualKeyEdit_);
    manualLayout->addLayout(keyRow);
    manualButton_ = new QPushButton(QStringLiteral("验活并保存"), manualCard);
    manualLayout->addWidget(manualButton_);
    manualCard->setVisible(false);
    root->addWidget(manualCard);

    auto* footer = new QHBoxLayout();
    footer->addStretch();
    auto* cancel = new QPushButton(QStringLiteral("取消"), this);
    footer->addWidget(cancel);
    root->addLayout(footer);

    // 内嵌验证宿主（WebView2）：优先于外部浏览器——外部唤起会被系统拦截
    // （Edge 提权实例在运行时不允许跨完整性级别唤起）。不可用时自动退回链接模式。
    captchaWindow_ = std::make_unique<CaptchaWindow>(this);
    captchaWindow_->setVisible(false);
    captchaWindow_->setMinimumWidth(360);
    outer->addWidget(captchaWindow_.get()); // 右侧栏；隐藏时宽度为 0
    connect(captchaWindow_.get(), &CaptchaWindow::failed, this,
            &AddBiliAccountPage::onCaptchaWindowFailed);

    connect(manualBox_, &QCheckBox::toggled, manualCard, &QFrame::setVisible);
    connect(loginButton_, &QPushButton::clicked, this, &AddBiliAccountPage::start);
    connect(manualButton_, &QPushButton::clicked, this, &AddBiliAccountPage::startManual);
    connect(cancel, &QPushButton::clicked, this, &AddBiliAccountPage::onCancelClicked);
}

void AddBiliAccountPage::setStatus(const QString& message) {
    status_->setStyleSheet(QString());
    status_->setText(message);
}

void AddBiliAccountPage::setBusy(bool busy) {
    busy_ = busy;
    loginButton_->setEnabled(!busy);
    manualButton_->setEnabled(!busy);
}

void AddBiliAccountPage::fail(const QString& message) {
    setBusy(false);
    // 用户主动取消：保留取消提示，不覆盖成 flow 层的"安全验证未完成"。
    if (captchaCancelled_) {
        captchaCancelled_ = false;
        return;
    }
    status_->setStyleSheet(QStringLiteral("color:#b91c1c;"));
    status_->setText(message.isEmpty() ? QStringLiteral("失败") : message);
}

void AddBiliAccountPage::onEvent(const scanner::flow::AddBiliEvent& event) {
    if (!event.message.empty()) setStatus(QString::fromStdString(event.message));
}

void AddBiliAccountPage::showCaptchaLink(const QString& url) {
    captchaUrl_ = url;
    captchaUrlEdit_->setText(url);
    captchaUrlEdit_->setCursorPosition(0);
    captchaLinkRow_->setVisible(!url.isEmpty());
}

void AddBiliAccountPage::openCaptchaLink(const QString& prefix) {
    if (captchaUrl_.isEmpty()) return;
    const int seconds = kCaptchaTimeoutMs / 1000;
    if (processIsElevated()) {
        // 以管理员权限运行的进程唤起浏览器会让浏览器继承提升的完整性级别
        // （安全风险），且可能被系统拒绝。只展示链接，由用户自行打开。
        setStatus(prefix + QStringLiteral("程序以管理员权限运行，不会自动打开浏览器。"
                                          "请点「复制链接」粘贴到浏览器完成验证（%1 秒内）。")
                               .arg(seconds));
        return;
    }
    if (QDesktopServices::openUrl(QUrl(captchaUrl_))) {
        setStatus(prefix + QStringLiteral("已在浏览器打开安全验证，请在 %1 秒内完成…"
                                          "若没有自动打开，请点「复制链接」或「重新打开」。")
                               .arg(seconds));
    } else {
        setStatus(prefix + QStringLiteral("无法自动打开浏览器，请点「复制链接」粘贴到浏览器"
                                          "完成验证（%1 秒内）。")
                               .arg(seconds));
    }
}

void AddBiliAccountPage::onCaptchaWindowFailed(const QString& reason) {
    // 内嵌验证不可用（Runtime 缺失、控制器创建失败、渲染进程崩溃等）：
    // 隐藏内嵌区，退回"复制链接 + 外部浏览器"路径，流程不中断。
    if (captchaWindow_) captchaWindow_->setVisible(false);
    emit preferredSizeChanged(); // 收回右栏宽度，由 sheet 调整窗口
    openCaptchaLink(QStringLiteral("内嵌验证不可用（%1）。").arg(reason));
}

void AddBiliAccountPage::beginCaptcha(const scanner::bilibili::CaptchaSeed& seed, int attempt) {
    if (attempt != attempt_ || !busy_) return;
    captchaUserId_ = seed.gtUserId;
    captchaServer_.stop();
    if (!captchaServer_.start(seed.gt, seed.challenge, seed.gtUserId)) {
        fail(QStringLiteral("无法启动本地验证服务，请重试或使用手动导入"));
        mailbox_->deliver(std::nullopt);
        return;
    }
    const QString url = QString::fromStdString(captchaServer_.url());
    captchaCancelled_ = false;
    if (captchaWindow_ && CaptchaWindow::available()) {
        // 内嵌模式：不显示链接行——challenge 一次性，重开旧链接必然失败；
        // 链接仅在"内嵌不可用"退回外部浏览器时才有意义（见 onCaptchaWindowFailed）。
        captchaUrl_ = url;
        captchaUrlEdit_->setText(url);
        captchaLinkRow_->setVisible(false);
        // 优先内嵌渲染：不受浏览器权限/实例状态影响，也不需要用户切换窗口。
        captchaWindow_->setVisible(true);
        const QString userData = dataDir_.empty()
                                     ? QString()
                                     : QString::fromStdString(dataDir_) + QStringLiteral("/webview2");
        captchaWindow_->setProperty("userDataDir", userData);
        captchaWindow_->open(url, userData);
        // 左右分栏加宽：左表单（≥470）+ 右验证区（≥430）+ 边距/间距。
        emit preferredSizeChanged(); // 变宽：由 sheet 按 sizeHint 调整窗口
        setStatus(QStringLiteral("请在右侧的验证窗口中完成安全验证（%1 秒内）。")
                      .arg(kCaptchaTimeoutMs / 1000));
        return;
    }
    // 无 WebView2：退回外部浏览器，此时链接行才有意义。
    showCaptchaLink(url);
    openCaptchaLink();
}

void AddBiliAccountPage::start() {
    if (busy_) return;
    const std::string account = accountEdit_->text().toStdString();
    const std::string password = passwordEdit_->text().toStdString();
    if (account.empty() || password.empty()) {
        fail(QStringLiteral("请输入 B 站账号和密码"));
        return;
    }
    if (cancel_) cancel_->store(true);
    cancel_ = std::make_shared<std::atomic_bool>(false);
    const int attempt = ++attempt_;
    mailbox_->reset();
    captchaServer_.stop();
    captchaUrl_.clear();
    captchaLinkRow_->setVisible(false);
    setBusy(true);
    setStatus(QStringLiteral("正在登录 B 站…"));

    QPointer<AddBiliAccountPage> self(this);
    auto cancel = cancel_;
    auto mailbox = mailbox_;
    auto client = client_; // shared_ptr 副本：worker 可能活到页面销毁之后
    const auto notify = [self, attempt](const scanner::flow::AddBiliEvent& event) {
        Async::instance().post([self, attempt, event] {
            if (self && attempt == self->attempt_) self->onEvent(event);
        });
    };
    // 极验等待（worker）：通知 GUI 启动回环服务并打开浏览器，然后阻塞在独立信箱上。
    // 只捕获共享状态，不捕获 this —— 对话框随时可能关闭。
    const auto waiter = [self, mailbox, cancel, attempt](
                            const scanner::bilibili::CaptchaSeed& seed) {
        Async::instance().post([self, seed, attempt] {
            if (self && attempt == self->attempt_) self->beginCaptcha(seed, attempt);
        });
        return mailbox->wait(cancel, kCaptchaWaitMs);
    };

    Async::instance().run(
        [client, cancel, notify, waiter, self, attempt, account, password] {
            scanner::flow::AddBiliSession session(*client, *cancel);
            std::string error;
            const auto result = session.run(account, password, waiter, notify, error);
            Async::instance().post([self, attempt, result, error]() mutable {
                if (!self || attempt != self->attempt_) return;
                if (result) {
                    self->account_ = *result;
                    emit self->completed();
                    return;
                }
                self->fail(QString::fromStdString(error));
            });
        },
        [] {});
}

void AddBiliAccountPage::startManual() {
    if (busy_) return;
    const std::string uid = manualUidEdit_->text().toStdString();
    const std::string accessKey = manualKeyEdit_->text().toStdString();
    if (uid.empty() || accessKey.empty()) {
        fail(QStringLiteral("请填写 uid 与 access_key"));
        return;
    }
    if (cancel_) cancel_->store(true);
    cancel_ = std::make_shared<std::atomic_bool>(false);
    const int attempt = ++attempt_;
    setBusy(true);
    setStatus(QStringLiteral("正在验活…"));

    QPointer<AddBiliAccountPage> self(this);
    auto cancel = cancel_;
    auto client = client_; // shared_ptr 副本：worker 可能活到页面销毁之后
    const auto notify = [self, attempt](const scanner::flow::AddBiliEvent& event) {
        Async::instance().post([self, attempt, event] {
            if (self && attempt == self->attempt_) self->onEvent(event);
        });
    };

    Async::instance().run(
        [client, cancel, notify, self, attempt, uid, accessKey] {
            scanner::flow::AddBiliSession session(*client, *cancel);
            std::string error;
            const auto result = session.importManual(uid, accessKey, notify, error);
            Async::instance().post([self, attempt, result, error]() mutable {
                if (!self || attempt != self->attempt_) return;
                if (result) {
                    self->account_ = *result;
                    emit self->completed();
                    return;
                }
                self->fail(QString::fromStdString(error));
            });
        },
        [] {});
}

void AddBiliAccountPage::onCancelClicked() {
    deactivate();
    emit cancelled();
}
