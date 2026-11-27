#include "async.hpp"

#include <QCoreApplication>
#include <QMetaObject>

#include <thread>
#include <utility>

Async& Async::instance() {
    static Async* dispatcher = new Async();
    return *dispatcher;
}

void Async::post(std::function<void()> fn) {
    if (!fn) return;
    // Address the application object, not `this`: this singleton can be
    // constructed on whichever thread calls instance() first — in practice the
    // capture worker thread when scanning starts before any dialog opened —
    // and queued invocations addressed to it would then sit in that thread's
    // (nonexistent) event loop forever. The application object always lives on
    // the GUI thread.
    QMetaObject::invokeMethod(
        QCoreApplication::instance(), [fn = std::move(fn)]() mutable { fn(); },
        Qt::QueuedConnection);
}

void Async::run(std::function<void()> work, std::function<void()> done) {
    std::thread([work = std::move(work), done = std::move(done)]() mutable {
        try {
            if (work) work();
        } catch (...) {
            // The completion callback still runs so the UI cannot stay "busy".
        }
        Async::instance().post(std::move(done));
    }).detach();
}
