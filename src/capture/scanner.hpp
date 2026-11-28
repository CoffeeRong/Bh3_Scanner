#pragma once
#include "scan/geometry.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace scanner::capture {
enum class Status { Idle, Searching, Capturing, Recovering, Stopped };

struct Options {
    std::filesystem::path modelDir;
    std::vector<std::wstring> processNames{L"BH3.exe"};
    bool autoDetect = true; // follow the game window; otherwise scan every display
    int decodeIntervalMs = 650;
};

struct Event {
    enum class Kind { Status, Payload, GameWindow, Fatal };
    Kind kind = Kind::Status;
    Status status = Status::Idle;
    std::string payload; // Payload only: contains a login ticket, never log it
    std::wstring name;   // GameWindow only
    bool found = false;  // GameWindow only
    std::wstring message;
    // Payload only（设计 D-10）：二维码外框与游戏窗口矩形，**屏幕坐标**。
    // 自动确认要求二维码落在游戏窗口内；gameWindow 为空（未跟随窗口/窗口已失）
    // 时不得自动确认——这里的空值语义由调用方按 fail-closed 处理。
    ScreenBox qrBox;
    ScreenBox gameWindow;
};

// Owns the capture worker thread. The sink is invoked on that thread; the UI must
// marshal it onto the GUI thread. stop() joins and is safe to call twice.
class Scanner {
public:
    using Sink = std::function<void(const Event&)>;

    Scanner();
    ~Scanner();
    Scanner(const Scanner&) = delete;
    Scanner& operator=(const Scanner&) = delete;

    bool start(Options options, Sink sink, std::wstring& error);
    void stop();
    bool running() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace scanner::capture
