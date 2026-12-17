#pragma once
// Work that would block the window, run on a worker thread (docs/DESIGN.md
// §8: analyses of a server's target wait for a round trip). Only the latest
// request matters: one job runs at a time, and a request made meanwhile
// waits, replaced by any newer one. Results are applied in order as they
// come (so a line being dragged updates as fast as the server answers),
// except those of jobs started before a cancel().

#include "fv/ui/export.h"

#include <QObject>

#include <cstdint>
#include <functional>

namespace fv::ui {

class FV_UI_EXPORT LatestTask : public QObject {
    Q_OBJECT

public:
    /// Runs on the worker; returns what to do with the result on this
    /// object's thread. It must catch its own exceptions (one escaping is
    /// dropped with the result) and must not touch widgets or state the GUI
    /// thread changes: copy what it needs (a Frame copy is cheap).
    using Job = std::function<std::function<void()>()>;

    explicit LatestTask(QObject* parent = nullptr);
    /// A running job finishes in the background; its result is dropped.
    ~LatestTask() override;

    void run(Job job);
    /// Drops the waiting job and the running one's result.
    void cancel();
    /// A job is running or waiting.
    bool busy() const { return running_ || static_cast<bool>(waiting_); }

signals:
    void busyChanged(bool busy);

private:
    void startNext();

    Job waiting_;
    bool running_ = false;
    std::uint64_t generation_ = 0;   ///< of the latest request
    std::uint64_t cancelled_ = 0;    ///< requests up to this one are dropped
};

} // namespace fv::ui
