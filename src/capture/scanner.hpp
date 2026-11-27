#pragma once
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
