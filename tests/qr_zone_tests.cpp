// 二维码窗口门控的纯逻辑测试（设计 D-10）：判定与容差边界。
#include "scan/geometry.hpp"

#include <cassert>
#include <iostream>

using scanner::qrInsideWindow;
using scanner::ScreenBox;

int main() {
    const ScreenBox window{0, 0, 1920, 1080};

    // 完全在窗口内。
    assert(qrInsideWindow(ScreenBox{800, 300, 1100, 600}, window));
    // 与窗口边缘重合（边界包含）。
    assert(qrInsideWindow(ScreenBox{0, 0, 1920, 1080}, window));
    // 完全在窗口外（例如浏览器在副屏）。
    assert(!qrInsideWindow(ScreenBox{2000, 100, 2300, 400}, window));
    // 部分越界超过容差：拒绝。
    assert(!qrInsideWindow(ScreenBox{1900, 300, 2200, 600}, window));
    // 轻微越界（识别框比实际码稍大）：默认容差内放行。
    assert(qrInsideWindow(ScreenBox{-5, 300, 1100, 600}, window));
    assert(qrInsideWindow(ScreenBox{1800, 300, 1930, 600}, window));
    // 容差可收紧。
    assert(!qrInsideWindow(ScreenBox{-20, 300, 1100, 600}, window, 0));
    assert(qrInsideWindow(ScreenBox{-20, 300, 1100, 600}, window, 24));
    // 负容差按 0 处理（不允许"负容差"意外放宽）。
    assert(!qrInsideWindow(ScreenBox{-1, 300, 1100, 600}, window, -50));

    // 空矩形（未识别/窗口不在）：一律不放行。
    assert(!qrInsideWindow(ScreenBox{}, window));
    assert(!qrInsideWindow(ScreenBox{800, 300, 1100, 600}, ScreenBox{}));
    assert(!qrInsideWindow(ScreenBox{}, ScreenBox{}));

    // 副屏（负坐标）同样成立。
    const ScreenBox leftMonitor{-1920, 0, 0, 1080};
    assert(qrInsideWindow(ScreenBox{-1500, 200, -1200, 500}, leftMonitor));
    assert(!qrInsideWindow(ScreenBox{-1500, 200, -1200, 500}, window));

    std::cout << "qr_zone_tests passed\n";
    return 0;
}
