#pragma once
// 屏幕坐标矩形与"二维码是否落在游戏窗口内"的判定（设计 D-10，整改 §9.1 #1a）。
// 纯逻辑、无 I/O、无 Qt/OpenCV，可确定性单测（tests/qr_zone_tests.cpp）。
//
// 为什么要门控：采集截取的是整块显示器（自动跟随时）或全部显示器（关闭跟随时），
// 而游戏窗口只按进程名识别——网页、图片、视频里出现的崩坏3登录码与游戏内的
// 无法区分。自动确认前要求二维码外框落在游戏窗口矩形内，可把"屏幕任意位置的
// 登录码被自动确认"这一钓鱼面收窄到"必须出现在游戏窗口里"。
namespace scanner {

struct ScreenBox {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;

    bool empty() const { return right <= left || bottom <= top; }
};

// qr 是否（基本）包含在 window 内。
// tolerancePx：允许二维码外框略微越界的像素数——识别框可能比实际码稍大，
// 玩家也可能把窗口拉到屏幕边缘；取 0 会误伤正常场景。
inline bool qrInsideWindow(const ScreenBox& qr, const ScreenBox& window, int tolerancePx = 12) {
    if (qr.empty() || window.empty()) return false;
    const int tolerance = tolerancePx < 0 ? 0 : tolerancePx;
    return qr.left >= window.left - tolerance && qr.top >= window.top - tolerance &&
           qr.right <= window.right + tolerance && qr.bottom <= window.bottom + tolerance;
}

} // namespace scanner
