#pragma once
#include <QWidget>

#include <memory>

// 内嵌极验宿主（普通 widget，嵌入对话框布局）。不能做成独立顶层窗口：
// QDialog::exec() 是应用级模态，会阻止独立窗口接收输入。
class CaptchaWindow final : public QWidget {
    Q_OBJECT
public:
    explicit CaptchaWindow(QWidget* parent = nullptr);
    ~CaptchaWindow() override;

    // WebView2 Runtime 是否可用（编译期有 SDK 且运行期组件已安装）。
    static bool available();

    // 在窗口内加载验证页。userDataDir 为 WebView2 配置目录（放数据目录下，
    // 随程序删除）。初始化失败时发出 failed()，调用方应退回复制链接模式。
    void open(const QString& url, const QString& userDataDir);

signals:
    void failed(const QString& reason);

protected:
    void resizeEvent(QResizeEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
    QString pendingUrl_;
    QString userDataDir_;
    bool opened_ = false;
};
