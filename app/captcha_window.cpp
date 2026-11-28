#include "captcha_window.hpp"

// 内嵌极验宿主窗口（设计 D-5 的修订）：用 Windows 自带的 WebView2 组件渲染验证页，
// 替代"唤起系统浏览器"。动机是真实故障——Edge 已有提权实例在运行时，Windows
// 不允许普通权限进程跨完整性级别唤起它，验证流程会卡在浏览器侧无法推进。
// WebView2 由系统组件（Win11 内置，Win10 随 Edge 分发）提供，不引入 QtWebEngine
// 那种重量级框架；页面仍是 CaptchaServer 提供的同一份 http://127.0.0.1:<port>/，
// 同源回传 /ret 不变。
//
// 找不到 SDK（未装 vcpkg webview2 端口）或运行时缺失时，本类不发 failed 之外的
// 任何副作用，调用方据此退回复制链接模式。

#if BH3_HAS_WEBVIEW2

#include <QResizeEvent>
#include <QPointer>
#include <QString>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// WIN32_LEAN_AND_MEAN 让 windows.h 跳过 objbase.h，而 basetyps.h（定义 WebView2.h
// 依赖的 interface/STDMETHOD 宏）只在 objbase.h 的包含链里。必须显式引入。
#include <objbase.h>

#include <WebView2.h>
#include <wrl.h>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

struct CaptchaWindow::Impl {
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> webView;
    EventRegistrationToken newWindowToken = {};
    EventRegistrationToken processFailedToken = {};
    // 生命周期与窗口解耦：WebView2 的完成回调可能晚于窗口销毁到达。
    bool abandoned = false;

    void detach() {
        abandoned = true;
        if (controller) {
            controller->Close();
            controller.Reset();
        }
        webView.Reset();
    }
};

CaptchaWindow::CaptchaWindow(QWidget* parent)
    : QWidget(parent), impl_(std::make_shared<Impl>()) {
    setMinimumHeight(360);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

CaptchaWindow::~CaptchaWindow() {
    if (impl_) impl_->detach();
}

bool CaptchaWindow::available() {
    wchar_t* version = nullptr;
    const HRESULT hr = GetAvailableCoreWebView2BrowserVersionString(nullptr, &version);
    if (version) CoTaskMemFree(version);
    return SUCCEEDED(hr);
}

void CaptchaWindow::open(const QString& url, const QString& userDataDir) {
    pendingUrl_ = url;
    userDataDir_ = userDataDir;
    if (!impl_->webView) {
        // 控制器在首次 open 时创建；创建完成后的导航由回调接续。
        auto impl = impl_;
        QPointer<CaptchaWindow> self(this);
        const std::wstring userData = userDataDir_.toStdWString();
        const HRESULT start = CreateCoreWebView2EnvironmentWithOptions(
            nullptr, userData.empty() ? nullptr : userData.c_str(), nullptr,
            Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
                [impl, self](HRESULT result, ICoreWebView2Environment* environment) -> HRESULT {
                    if (impl->abandoned) return S_OK;
                    if (FAILED(result) || !environment) {
                        if (self) emit self->failed(QStringLiteral("WebView2 组件初始化失败"));
                        return S_OK;
                    }
                    const HWND host = self ? reinterpret_cast<HWND>(self->winId()) : nullptr;
                    if (!host) {
                        if (self) emit self->failed(QStringLiteral("验证窗口尚未创建"));
                        return S_OK;
                    }
                    environment->CreateCoreWebView2Controller(
                        host,
                        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                            [impl, self](HRESULT result2,
                                         ICoreWebView2Controller* controller) -> HRESULT {
                                if (impl->abandoned) {
                                    if (controller) controller->Close();
                                    return S_OK;
                                }
                                if (FAILED(result2) || !controller) {
                                    if (self) {
                                        emit self->failed(
                                            QStringLiteral("WebView2 控制器创建失败"));
                                    }
                                    return S_OK;
                                }
                                impl->controller = controller;
                                controller->get_CoreWebView2(&impl->webView);
                                if (!impl->webView) {
                                    if (self) {
                                        emit self->failed(QStringLiteral("WebView2 加载失败"));
                                    }
                                    return S_OK;
                                }
                                if (self) {
                                    RECT bounds{0, 0, self->width(), self->height()};
                                    controller->put_Bounds(bounds);
                                }
                                // 页面内的跳转保持在窗口内，不弹新窗口。
                                impl->webView->add_NewWindowRequested(
                                    Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                                        [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs*
                                                               args) -> HRESULT {
                                            args->put_Handled(TRUE);
                                            return S_OK;
                                        })
                                        .Get(),
                                    &impl->newWindowToken);
                                // 渲染进程崩溃时明确失败，让对话框退回链接模式。
                                impl->webView->add_ProcessFailed(
                                    Callback<ICoreWebView2ProcessFailedEventHandler>(
                                        [impl, self](ICoreWebView2*,
                                                     ICoreWebView2ProcessFailedEventArgs*)
                                            -> HRESULT {
                                            if (!impl->abandoned && self) {
                                                emit self->failed(
                                                    QStringLiteral("验证页面进程异常退出"));
                                            }
                                            return S_OK;
                                        })
                                        .Get(),
                                    &impl->processFailedToken);
                                if (self) {
                                    const std::wstring url = self->pendingUrl_.toStdWString();
                                    impl->webView->Navigate(url.c_str());
                                    self->opened_ = true;
                                }
                                return S_OK;
                            })
                            .Get());
                    return S_OK;
                })
                .Get());
        if (FAILED(start)) {
            emit failed(QStringLiteral("WebView2 环境创建失败"));
        }
        return;
    }
    // 已初始化：直接导航到新地址（重试验证时复用同一宿主）。
    const std::wstring url2 = pendingUrl_.toStdWString();
    impl_->webView->Navigate(url2.c_str());
}

void CaptchaWindow::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (impl_ && impl_->controller) {
        RECT bounds{0, 0, width(), height()};
        impl_->controller->put_Bounds(bounds);
    }
}

void CaptchaWindow::closeEvent(QCloseEvent* event) {
    // 关闭窗口不销毁 WebView2（重新打开时复用），仅隐藏由上层处理。
    QWidget::closeEvent(event);
}

#else // !BH3_HAS_WEBVIEW2

struct CaptchaWindow::Impl {};

CaptchaWindow::CaptchaWindow(QWidget* parent) : QWidget(parent) {}
CaptchaWindow::~CaptchaWindow() = default;

bool CaptchaWindow::available() { return false; }

void CaptchaWindow::open(const QString&, const QString&) {
    emit failed(QStringLiteral("未编译 WebView2 支持"));
}

void CaptchaWindow::resizeEvent(QResizeEvent* event) { QWidget::resizeEvent(event); }
void CaptchaWindow::closeEvent(QCloseEvent* event) { QWidget::closeEvent(event); }

#endif // BH3_HAS_WEBVIEW2
