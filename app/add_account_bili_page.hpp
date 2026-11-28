#pragma once
#include "account/model.hpp"
#include "bilibili/captcha_server.hpp"
#include "bilibili/client.hpp"
#include "flow/add_account_bili.hpp"

#include <QWidget>

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>

class CaptchaWindow;
class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;

// 极验答案信箱：worker（waiter）与 GUI 线程之间的唯一共享点。
// 独立于页面生命周期（双方各持 shared_ptr）——worker 可能阻塞到页面销毁之后，
// 若直接等待页面成员，销毁即 UB。
struct CaptchaMailbox {
    std::mutex mutex;
    std::condition_variable cv;
    std::optional<scanner::bilibili::CaptchaAnswer> answer;
    bool done = false;

    void deliver(std::optional<scanner::bilibili::CaptchaAnswer> value);
    std::optional<scanner::bilibili::CaptchaAnswer> wait(
        const std::shared_ptr<std::atomic_bool>& cancel, int timeoutMs);
    void reset();
};

// 添加账号·B服页（B 站账号密码登录 / 手动导入 access_key）。
// 作为 AddAccountSheet 的一页嵌入。左表单 + 右侧内嵌极验（WebView2）验证区。
class AddBiliAccountPage final : public QWidget {
    Q_OBJECT
public:
    explicit AddBiliAccountPage(std::shared_ptr<scanner::bilibili::Client> client,
                                const std::string& dataDir = {},
                                QWidget* parent = nullptr);
    ~AddBiliAccountPage() override;

    std::optional<scanner::account::Account> account() const { return account_; }
    bool captchaVisible() const;

    // 进入/离开页面。离开时取消在途会话并关闭验证服务。
    void activate();
    void deactivate();

signals:
    void completed();
    void cancelled();
    // 验证区显隐导致首选尺寸变化（sheet 据此调整窗口大小）。
    void preferredSizeChanged();

private:
    void buildUi();
    void start();
    void startManual();
    void onEvent(const scanner::flow::AddBiliEvent& event);
    void beginCaptcha(const scanner::bilibili::CaptchaSeed& seed, int attempt);
    void showCaptchaLink(const QString& url);
    void openCaptchaLink(const QString& prefix = {});
    void onCaptchaWindowFailed(const QString& reason);
    void fail(const QString& message);
    void setStatus(const QString& message);
    void setBusy(bool busy);
    void onCancelClicked();

    std::shared_ptr<scanner::bilibili::Client> client_;
    std::string dataDir_;
    scanner::bilibili::CaptchaServer captchaServer_;
    std::unique_ptr<CaptchaWindow> captchaWindow_;
    std::shared_ptr<std::atomic_bool> cancel_;
    std::shared_ptr<CaptchaMailbox> mailbox_;
    std::optional<scanner::account::Account> account_;
    std::string captchaUserId_; // 当前极验会话的 gt_user_id（回传答案组装用，仅 GUI 线程访问）

    QLineEdit* accountEdit_ = nullptr;
    QLineEdit* passwordEdit_ = nullptr;
    QCheckBox* manualBox_ = nullptr;
    QLineEdit* manualUidEdit_ = nullptr;
    QLineEdit* manualKeyEdit_ = nullptr;
    QPushButton* manualButton_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* loginButton_ = nullptr;
    // 极验链接备用通道：浏览器唤起可能失败（如 Edge 已有提权实例在运行，Windows
    // 阻止跨完整性级别唤起），链接必须可见可复制，否则验证流程直接断掉。
    QWidget* captchaLinkRow_ = nullptr;
    QLineEdit* captchaUrlEdit_ = nullptr;
    QString captchaUrl_;
    bool captchaCancelled_ = false; // 用户点了极验关闭（决定失败文案的归属）
    bool busy_ = false;
    int attempt_ = 0;
};
