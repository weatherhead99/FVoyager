// fv::ui::LatestTask: one job at a time on a worker, latest request wins,
// results applied in order on the owner's thread, cancel drops results.

#include "testing.h"
#include "fv/ui/plugin/LatestTask.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

using fv::ui::LatestTask;

namespace {

/// Processes events until `done` or 5 s.
template <typename Fn>
bool waitFor(Fn done) {
    QElapsedTimer clock;
    clock.start();
    while (!done() && clock.elapsed() < 5000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return done();
}

LatestTask::Job job(int value, std::vector<int>& applied, std::atomic<int>& ran, QThread** worker = nullptr,
                    std::chrono::milliseconds sleep = std::chrono::milliseconds(50)) {
    return [value, &applied, &ran, worker, sleep]() -> std::function<void()> {
        if (worker) *worker = QThread::currentThread();
        std::this_thread::sleep_for(sleep);
        ++ran;
        return [value, &applied] { applied.push_back(value); };
    };
}

void testOrderAndLatest() {
    LatestTask task;
    std::vector<int> applied;
    std::atomic<int> ran{0};
    std::vector<bool> busy;
    QObject::connect(&task, &LatestTask::busyChanged, [&](bool b) { busy.push_back(b); });
    QThread* worker = nullptr;
    task.run(job(1, applied, ran, &worker));
    FV_CHECK(task.busy());
    task.run(job(2, applied, ran));   // waits for 1, then replaced by 3
    task.run(job(3, applied, ran));
    FV_CHECK(waitFor([&] { return !task.busy(); }));
    FV_CHECK(ran == 2);                                        // 2 never ran
    FV_CHECK((applied == std::vector<int>{1, 3}));            // in order, on this thread
    FV_CHECK(worker && worker != QThread::currentThread());
    FV_CHECK((busy == std::vector<bool>{true, false}));
}

void testCancel() {
    LatestTask task;
    std::vector<int> applied;
    std::atomic<int> ran{0};
    task.run(job(1, applied, ran));
    task.run(job(2, applied, ran));
    task.cancel();   // 1's result and 2 are dropped
    FV_CHECK(waitFor([&] { return !task.busy(); }));
    FV_CHECK(ran == 1 && applied.empty());
    task.run(job(3, applied, ran, nullptr, std::chrono::milliseconds(1)));   // works again afterwards
    FV_CHECK(waitFor([&] { return !task.busy(); }));
    FV_CHECK((applied == std::vector<int>{3}));
}

void testExceptionAndDestruction() {
    std::vector<int> applied;
    std::atomic<int> ran{0};
    {
        LatestTask task;
        task.run([]() -> std::function<void()> { throw std::runtime_error("lost"); });
        task.run(job(4, applied, ran, nullptr, std::chrono::milliseconds(1)));
        FV_CHECK(waitFor([&] { return !task.busy(); }));
        FV_CHECK((applied == std::vector<int>{4}));   // the throwing job did not stop the next
    }
    {
        auto* task = new LatestTask;
        task->run(job(5, applied, ran, nullptr, std::chrono::milliseconds(200)));
        delete task;   // the job finishes in the background; its result goes nowhere
    }
    FV_CHECK(waitFor([&] { return ran == 2; }));
    for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();
    FV_CHECK((applied == std::vector<int>{4}));
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    fv::test::run("order and latest request", testOrderAndLatest);
    fv::test::run("cancel", testCancel);
    fv::test::run("exceptions and destruction", testExceptionAndDestruction);
    return fv::test::report();
}
