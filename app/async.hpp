#pragma once
#include <QObject>

#include <functional>

// Runs blocking work off the GUI thread and hands results back on it. The
// singleton is intentionally leaked so detached workers can never touch a
// destroyed dispatcher during shutdown.
class Async final : public QObject {
public:
    static Async& instance();

    void post(std::function<void()> fn);
    void run(std::function<void()> work, std::function<void()> done);

private:
    Async() = default;
};
