#include "add_account_official_page.hpp"

#include "async.hpp"
#include "qr_image.hpp"

#include <QDateTime>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

#include <string>

AddAccountPage::AddAccountPage(std::shared_ptr<scanner::mihoyo::Client> client,
                                     QWidget* parent)
    : QWidget(parent), client_(std::move(client)) {
    buildUi();
}

AddAccountPage::~AddAccountPage() {
    ++attempt_;
    if (cancel_) cancel_->store(true);
}

void AddAccountPage::activate() {
    if (busy_ || account_) return;
    start();
}

void AddAccountPage::deactivate() {
    ++attempt_;
    if (cancel_) cancel_->store(true);
    if (timer_) timer_->stop();
    busy_ = false;
}

void AddAccountPage::buildUi() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(14);

    auto* subtitle = new QLabel(
        QStringLiteral("使用米游社 App 扫描下方二维码并确认登录。二维码约两分钟有效，"
                       "过期会自动刷新。账号凭据会由 Windows DPAPI 加密保存，"
                       "仅当前 Windows 用户可解密。"),
        this);
    subtitle->setObjectName("PageSub");
    subtitle->setWordWrap(true);
    root->addWidget(subtitle);

    auto* card = new QFrame(this);
    card->setObjectName("Card");
    auto* cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(20, 20, 20, 20);
    cardLayout->setSpacing(10);

    qr_ = new QLabel(QStringLiteral("正在获取二维码…"), card);
    qr_->setAlignment(Qt::AlignCenter);
    qr_->setFixedSize(272, 272);
    qr_->setStyleSheet(QStringLiteral(
        "background:#fbfcfe;border:1px dashed #c9d5e8;border-radius:10px;color:#8a94a6;"));
    auto* qrRow = new QHBoxLayout();
    qrRow->addStretch();
    qrRow->addWidget(qr_);
    qrRow->addStretch();
    cardLayout->addLayout(qrRow);

    status_ = new QLabel(QStringLiteral("正在连接米游社…"), card);
    status_->setObjectName("StatusHint");
    status_->setAlignment(Qt::AlignCenter);
    status_->setWordWrap(true);
    cardLayout->addWidget(status_);

    countdown_ = new QLabel(QString(), card);
    countdown_->setObjectName("Muted");
    countdown_->setAlignment(Qt::AlignCenter);
    cardLayout->addWidget(countdown_);

    auto* retryRow = new QHBoxLayout();
    retryRow->addStretch();
    retry_ = new QPushButton(QStringLiteral("重新获取二维码"), card);
    retry_->setEnabled(false);
    retryRow->addWidget(retry_);
    retryRow->addStretch();
    cardLayout->addLayout(retryRow);
    root->addWidget(card);

    auto* warning = new QLabel(
        QStringLiteral("安全提示：二维码等同于一次性登录凭据，请勿截图或转发。"
                       "扫描只会在本机保存账号，不会上传账号信息。"),
        this);
    warning->setObjectName("Muted");
    warning->setWordWrap(true);
    root->addWidget(warning);

    root->addStretch();

    auto* footer = new QHBoxLayout();
    footer->addStretch();
    auto* cancel = new QPushButton(QStringLiteral("取消"), this);
    footer->addWidget(cancel);
    root->addLayout(footer);

    connect(cancel, &QPushButton::clicked, this, [this] { emit cancelled(); });
    connect(retry_, &QPushButton::clicked, this, &AddAccountPage::start);

    timer_ = new QTimer(this);
    timer_->setInterval(1000);
    connect(timer_, &QTimer::timeout, this, &AddAccountPage::updateCountdown);
}

void AddAccountPage::start() {
    if (busy_) return;
    if (cancel_) cancel_->store(true);
    cancel_ = std::make_shared<std::atomic_bool>(false);
    const int attempt = ++attempt_;
    busy_ = true;
    expiresAt_ = 0;
    timer_->stop();
    retry_->setEnabled(false);
    qr_->setPixmap(QPixmap());
    qr_->setText(QStringLiteral("正在获取二维码…"));
    status_->setStyleSheet(QString());
    status_->setText(QStringLiteral("正在连接米游社…"));
    countdown_->clear();

    QPointer<AddAccountPage> self(this);
    auto cancel = cancel_;
    auto client = client_; // shared_ptr 副本：worker 可能活到页面销毁之后
    const auto notify = [self, attempt](const scanner::flow::AddAccountEvent& event) {
        Async::instance().post([self, attempt, event] {
            if (self && attempt == self->attempt_) self->onEvent(event);
        });
    };

    Async::instance().run(
        [client, cancel, notify, self, attempt] {
            scanner::flow::AddAccountSession session(*client, *cancel);
            std::string error;
            auto account = session.run(scanner::Game::Honkai3, notify, error);
            Async::instance().post([self, attempt, account, error]() mutable {
                if (!self || attempt != self->attempt_) return;
                self->busy_ = false;
                if (account) {
                    self->account_ = *account;
                    emit self->completed();
                    return;
                }
                self->fail(QString::fromStdString(error));
            });
        },
        [] {});
}

void AddAccountPage::onEvent(const scanner::flow::AddAccountEvent& event) {
    using Kind = scanner::flow::AddAccountEvent::Kind;
    switch (event.kind) {
        case Kind::QrReady: {
            QString error;
            const QPixmap pixmap = app::renderQrPixmap(event.url, 248, error);
            if (pixmap.isNull()) {
                fail(error);
                return;
            }
            expiresAt_ = event.expiresAt;
            qr_->setPixmap(pixmap);
            status_->setText(QStringLiteral("请使用米游社 App 扫描二维码并确认登录"));
            timer_->start();
            updateCountdown();
            break;
        }
        case Kind::Waiting:
            if (!event.message.empty()) {
                status_->setText(QString::fromStdString(event.message));
            }
            break;
        case Kind::Scanned:
            status_->setText(QStringLiteral("已扫码，请在手机上确认登录"));
            break;
        case Kind::Exchanging:
            timer_->stop();
            countdown_->setText(QStringLiteral("已完成扫码"));
            status_->setText(QStringLiteral("正在保存账号凭据…"));
            break;
    }
}

void AddAccountPage::fail(const QString& message) {
    busy_ = false;
    timer_->stop();
    retry_->setEnabled(true);
    qr_->setPixmap(QPixmap());
    qr_->setText(QStringLiteral("二维码不可用"));
    status_->setStyleSheet(QStringLiteral("color:#b91c1c;"));
    status_->setText(message.isEmpty() ? QStringLiteral("获取失败")
                                       : QStringLiteral("失败：") + message);
    countdown_->clear();
}

void AddAccountPage::updateCountdown() {
    if (expiresAt_ <= 0) return;
    const qint64 left = expiresAt_ - QDateTime::currentSecsSinceEpoch();
    if (left <= 0) {
        timer_->stop();
        countdown_->setText(QStringLiteral("二维码已过期，请重新获取"));
        status_->setStyleSheet(QStringLiteral("color:#b45309;"));
        status_->setText(QStringLiteral("二维码已过期"));
        retry_->setEnabled(true);
        busy_ = false;
        return;
    }
    countdown_->setText(QStringLiteral("二维码剩余 %1 秒").arg(left));
}
