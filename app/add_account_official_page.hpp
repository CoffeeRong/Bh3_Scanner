#pragma once
#include "account/model.hpp"
#include "flow/add_account.hpp"
#include "mihoyo/client.hpp"

#include <QWidget>

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>

class QLabel;
class QPushButton;
class QTimer;

// 添加账号·官服页（米游社 App 扫码）。作为 AddAccountSheet 的一页嵌入，
// 不再是独立对话框：完成/取消通过信号交给 sheet 决定关闭。
class AddAccountPage final : public QWidget {
    Q_OBJECT
public:
    explicit AddAccountPage(std::shared_ptr<scanner::mihoyo::Client> client,
                            QWidget* parent = nullptr);
    ~AddAccountPage() override;

    std::optional<scanner::account::Account> account() const { return account_; }

    // 进入/离开页面：进入时开始取码（懒启动），离开时取消在途会话。
    void activate();
    void deactivate();

signals:
    void completed();
    void cancelled();

private:
    void buildUi();
    void start();
    void onEvent(const scanner::flow::AddAccountEvent& event);
    void fail(const QString& message);
    void updateCountdown();

    std::shared_ptr<scanner::mihoyo::Client> client_;
    std::shared_ptr<std::atomic_bool> cancel_;
    std::optional<scanner::account::Account> account_;
    QLabel* qr_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* countdown_ = nullptr;
    QPushButton* retry_ = nullptr;
    QTimer* timer_ = nullptr;
    std::int64_t expiresAt_ = 0;
    int attempt_ = 0;
    bool busy_ = false;
};
