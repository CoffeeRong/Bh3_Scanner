#pragma once
// 极验（Geetest）回环验证服务：本机 127.0.0.1 随机端口托管一个极简验证页，
// 用户在系统浏览器完成滑块后，页面把 validate POST 回 /ret（单次接受，契约：
// {"challenge":…,"validate":…,"seccode":…}）。120 秒无回传超时失败（设计 D-5：
// 不引入 QtWebEngine）。只绑定回环地址、只接受一次回传、完成后关闭监听。
#include <QObject>
#include <QTcpServer>
#include <QTimer>

#include <string>

namespace scanner::bilibili {

class CaptchaServer final : public QObject {
    Q_OBJECT
public:
    explicit CaptchaServer(QObject* parent = nullptr);
    ~CaptchaServer() override;

    // 开始一次验证会话。成功返回 true（之后用 url() 打开浏览器）。
    bool start(const std::string& gt, const std::string& challenge,
               const std::string& gtUserId);
    void stop();

    std::string url() const { return url_; }
    int timeoutMs() const { return timeoutMs_; }
    void setTimeoutMs(int ms) { timeoutMs_ = ms; }

signals:
    // validate 已回传（challenge 与发起时一致性已校验）。
    void resultReady(const QString& challenge, const QString& validate);
    // 用户主动关闭验证组件（极验 X）：会话作废，调用方应隐藏验证区并允许重试。
    void cancelled();
    // 超时、监听失败等。会话结束后不再发出。
    void failed(const QString& reason);

private:
    void handleConnection();
    void finishWithTimeout();
    void reset();

    QTcpServer server_;
    QTimer timer_;
    std::string gt_;
    std::string challenge_;
    std::string gtUserId_;
    std::string url_;
    int timeoutMs_ = 120000;
    bool finished_ = false;
};

} // namespace scanner::bilibili
