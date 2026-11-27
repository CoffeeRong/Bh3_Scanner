#pragma once
#include "account/model.hpp"
#include "flow/add_account.hpp"
#include "mihoyo/client.hpp"

#include <QDialog>

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>

class QLabel;
class QPushButton;
class QTimer;

class AddAccountDialog final : public QDialog {
public:
    explicit AddAccountDialog(scanner::mihoyo::Client& client, QWidget* parent = nullptr);
    ~AddAccountDialog() override;

    std::optional<scanner::account::Account> account() const { return account_; }

protected:
    void reject() override;

private:
    void buildUi();
    void start();
    void onEvent(const scanner::flow::AddAccountEvent& event);
    void fail(const QString& message);
    void updateCountdown();

    scanner::mihoyo::Client& client_;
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
