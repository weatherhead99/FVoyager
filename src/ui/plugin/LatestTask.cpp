#include "fv/ui/plugin/LatestTask.h"

#include <QThread>

#include <memory>
#include <utility>

namespace fv::ui {

LatestTask::LatestTask(QObject* parent) : QObject(parent) {}

LatestTask::~LatestTask() = default;

void LatestTask::run(Job job) {
    const bool wasBusy = busy();
    ++generation_;
    waiting_ = std::move(job);
    if (!running_) startNext();
    if (!wasBusy) emit busyChanged(true);
}

void LatestTask::cancel() {
    cancelled_ = generation_;
    const bool wasBusy = busy();
    waiting_ = nullptr;
    if (wasBusy && !busy()) emit busyChanged(false);
}

void LatestTask::startNext() {
    if (!waiting_) return;
    Job job = std::move(waiting_);
    waiting_ = nullptr;
    running_ = true;
    const std::uint64_t generation = generation_;
    auto apply = std::make_shared<std::function<void()>>();
    // Not parented: it outlives this object if need be, and deletes itself.
    QThread* thread = QThread::create([job = std::move(job), apply] {
        try {
            *apply = job();
        } catch (...) {
        }
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    connect(thread, &QThread::finished, this, [this, apply, generation] {
        running_ = false;
        if (generation > cancelled_ && *apply) (*apply)();
        startNext();
        if (!busy()) emit busyChanged(false);
    });
    thread->start();
}

} // namespace fv::ui
