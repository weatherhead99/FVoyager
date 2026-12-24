#include "RemoteController.h"

#include "fv/core/BuildInfo.h"
#include "fv/core/io/FitsMosaic.h"
#include "fv/core/io/ImageFile.h"
#include "fv/ui/plugin/LatestTask.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QTimer>

#include <exception>
#include <functional>
#include <optional>
#include <utility>

namespace fv::app {

/// TargetStore that records what changed, for the window to catch up on
/// after the request (coalesced: a burst of updates causes one redraw).
class RemoteController::Store : public remote::TargetStore {
public:
    struct Pending {
        std::set<std::string> data;        // targets whose frame was replaced
        std::set<std::string> settings;    // targets whose display settings were set
        std::set<std::string> regions;     // targets whose remote regions changed
        bool resetView = false;
        bool resetLevels = false;
        bool listChanged = false;
        bool fileRegions = false;          // the window file's ROIs changed
    };
    Pending pending;
    std::function<void()> changed;   // schedules the flush

    // show() comes here too, with its frame built.
    void showFrame(const std::string& name, Frame frame, bool display, bool resetView, bool resetLevels) override {
        std::optional<Frame> before;
        if (const remote::Target* t = find(name)) before = t->frame;
        else pending.listChanged = true;

        TargetStore::showFrame(name, std::move(frame), display, resetView, resetLevels);

        const remote::Target* t = find(name);
        const bool newGeometry = !before || !t || !sameGeometry(*before, t->frame);
        pending.data.insert(name);
        pending.resetView = pending.resetView || resetView || newGeometry;
        pending.resetLevels = pending.resetLevels || resetLevels;
        if (newGeometry) pending.listChanged = true;   // layer names may differ
        changed();
    }

    void setDisplay(const remote::DisplayCommand& command) override {
        TargetStore::setDisplay(command);
        pending.settings.insert(resolve(command.target).name);
        changed();
    }

    void addRegions(remote::RegionsCommand command) override {
        const bool file = windowFrame(command.target) != nullptr;
        const std::string name = file ? std::string() : resolve(command.target).name;
        TargetStore::addRegions(std::move(command));
        markRegions(file, name);
    }

    fv::Region setRoi(const std::string& target, fv::Region roi) override {
        const bool file = windowFrame(target) != nullptr;
        const std::string name = file ? std::string() : resolve(target).name;
        fv::Region stored = TargetStore::setRoi(target, std::move(roi));
        markRegions(file, name);
        return stored;
    }

    void removeRoi(const std::string& target, const std::string& roi) override {
        const bool file = windowFrame(target) != nullptr;
        const std::string name = file ? std::string() : resolve(target).name;
        TargetStore::removeRoi(target, roi);
        markRegions(file, name);
    }

    void markRegions(bool file, const std::string& target) {
        if (file) pending.fileRegions = true;
        else pending.regions.insert(target);
        changed();
    }

    void storeSettings(const std::string& name, const remote::FrameSettings& settings) {
        remote::Target* t = find(name);
        if (!t || t->settings == settings) return;
        t->settings = settings;
        notifyEvent(name, remote::TargetEvent::Settings);
    }

    void notifySettings(const std::string& name) { notifyEvent(name, remote::TargetEvent::Settings); }

    void closeTarget(const std::string& target) override {
        TargetStore::closeTarget(target);
        pending.listChanged = true;
        changed();
    }

    // Its frame goes through showFrame (above); its ROIs and regions are new.
    void addFileFrame(const std::string& name, Frame frame, remote::FileTarget from, bool display) override {
        TargetStore::addFileFrame(name, std::move(frame), std::move(from), display);
        pending.regions.insert(name);
        changed();
    }

    void renameTarget(const std::string& from, const std::string& to) override {
        TargetStore::renameTarget(from, to);
        pending.listChanged = true;
        changed();
    }

    remote::MathOutcome math(const remote::MathCommand& command) override {
        remote::MathOutcome out = TargetStore::math(command);
        if (out.target) {
            pending.regions.insert(out.target->name);   // its ROIs, copied from the reference
            pending.listChanged = true;                 // its source
            changed();
        }
        return out;
    }

    // A result recomputed, or its note or recompute switch changed: the
    // targets list shows them. Its pixels went through showFrame.
    void mathChanged(const std::string& /*target*/) override {
        pending.listChanged = true;
        changed();
    }

    // The viewer's own disk: any file the user can read (a client holds the
    // connection key and runs as the user), loaded as the window loads it.
    std::function<std::string(const remote::OpenFileCommand&)> fileOpener;

    remote::TargetSummary openFile(const remote::OpenFileCommand& command) override {
        if (!fileOpener) return TargetStore::openFile(command);
        const std::string name = fileOpener(command);
        for (const remote::TargetSummary& s : targets())
            if (s.name == name) return s;
        throw remote::RemoteError(remote::RemoteError::Code::Internal, "the opened target vanished");
    }

    /// A client's path on the viewer's disk (`~` expanded, relative to the
    /// working folder), checked to be a file.
    static std::string localFile(const std::string& path) {
        QString p = QString::fromStdString(path);
        if (p == QLatin1String("~") || p.startsWith(QLatin1String("~/"))) p = QDir::homePath() + p.mid(1);
        const QFileInfo info(p);
        if (!info.exists()) throw remote::RemoteError(remote::RemoteError::Code::NotFound, "no such file: " + path);
        if (!info.isFile()) throw remote::RemoteError(remote::RemoteError::Code::BadRequest, "not a file: " + path);
        return QFile::encodeName(info.absoluteFilePath()).toStdString();
    }

    Metadata readHeader(const remote::HeaderCommand& command) override {
        if (!fileOpener) return TargetStore::readHeader(command);
        const std::string file = localFile(command.path);
        std::unique_ptr<io::ImageFile> f;
        try {
            f = io::openImageFile(file);
        } catch (const std::exception& e) {
            throw remote::RemoteError(remote::RemoteError::Code::BadRequest, "cannot open " + command.path + ": " + e.what());
        }
        if (f->hdus().empty())
            throw remote::RemoteError(remote::RemoteError::Code::BadRequest, command.path + " has no entries");
        const int entry = entryOf(*f, command.hdu, command.hduName).value_or(0);
        try {
            return f->readHeader(entry);
        } catch (const std::exception& e) {
            throw remote::RemoteError(remote::RemoteError::Code::BadRequest, std::string("cannot read the header: ") + e.what());
        }
    }

    remote::HduListing listHdus(const std::string& path) override {
        if (!fileOpener) return TargetStore::listHdus(path);
        remote::HduListing out;
        out.path = localFile(path);
        try {
            std::unique_ptr<io::ImageFile> f = io::openImageFile(out.path);
            out.hdus = f->hdus();
            out.mosaic = io::mosaicHdus(*f);
        } catch (const std::exception& e) {
            throw remote::RemoteError(remote::RemoteError::Code::BadRequest, std::string("cannot open ") + path + ": " + e.what());
        }
        return out;
    }
};

RemoteController::RemoteController(QObject* parent) : QObject(parent), store_(std::make_unique<Store>()) {
    store_->changed = [this] { scheduleFlush(); };
    // Events go to the API's clients while it runs; settings changes are also
    // the window's business (a server target's mirror sends them back).
    store_->setListener([this](const std::string& t, remote::TargetEvent e) {
        if (server_) server_->notifyTarget(t, e);
        if (e == remote::TargetEvent::Settings) emit targetSettingsChanged(QString::fromStdString(t));
    });
    // Image Math off the GUI thread: one worker job at a time per key.
    store_->setTaskRunner([this](const std::string& key, remote::TargetStore::Job job) {
        ui::LatestTask*& task = tasks_[key];
        if (!task) {
            task = new ui::LatestTask(this);
            connect(task, &ui::LatestTask::busyChanged, this, [this, key](bool busy) {
                if (busy) return;
                const auto it = tasks_.find(key);
                if (it == tasks_.end()) return;
                it->second->deleteLater();
                tasks_.erase(it);
            });
        }
        task->run(std::move(job));
    });
}

RemoteController::~RemoteController() {
    for (auto& [key, task] : tasks_) delete task;   // drops results still to come, before the store goes
    tasks_.clear();
    stop();   // before the store: queued requests are then skipped
}

QString RemoteController::start(const remote::ServerOptions& options) {
    stop();
    // Requests run on the GUI thread: queue each onto this object's thread.
    QPointer<RemoteController> self(this);
    remote::Dispatcher toGuiThread = [self](std::function<void()> task) {
        if (!self) return;
        QMetaObject::invokeMethod(self.data(), std::move(task), Qt::QueuedConnection);
    };
    remote::ServerOptions o = options;
    if (o.serverName.empty()) o.serverName = "FVoyager " + fv::version();
    try {
        server_ = std::make_unique<remote::RemoteServer>(*store_, std::move(toGuiThread), std::move(o));
    } catch (const std::exception& e) {
        server_.reset();
        return QString::fromLocal8Bit(e.what());
    }
    remote::RemoteServer* server = server_.get();
    store_->setRegionsListener([server](const std::string& t) { server->notifyRegions(t); });
    return {};
}

void RemoteController::stop() {
    if (!server_) return;
    store_->setRegionsListener({});
    server_.reset();
}

const remote::ConnectionInfo& RemoteController::connection() const { return server_->connection(); }

const remote::TargetStore& RemoteController::store() const { return *store_; }

const remote::Target* RemoteController::displayedTarget() const {
    return shownTarget_.empty() ? nullptr : store_->find(shownTarget_);
}

std::vector<fv::Region> RemoteController::displayedRegions() const {
    if (!displayedTarget()) return {};
    try {
        return store_->regions(shownTarget_);
    } catch (const remote::RemoteError&) {
        return {};
    }
}

std::vector<fv::Region> RemoteController::currentRois() const {
    try {
        return store_->rois("");
    } catch (const remote::RemoteError&) {
        return {};   // nothing shown
    }
}

fv::Region RemoteController::setRoi(const fv::Region& roi) {
    return store_->setRoi("", roi);
}

fv::Region RemoteController::setRoiStyle(const QString& name, const fv::RegionStyle& style) {
    return store_->setRoiStyle("", name.toStdString(), style);
}

void RemoteController::removeRoi(const QString& name) {
    store_->removeRoi("", name.toStdString());
}

remote::TargetStore::RoiCopy RemoteController::copyRoiToAll(const QString& name, bool dryRun) {
    return store_->copyRoiToAll("", name.toStdString(), dryRun);
}

std::vector<fv::Region> RemoteController::fileRegions() const {
    return store_->fileRegions();
}

void RemoteController::addRegions(std::vector<fv::Region> regions, bool replace) {
    store_->addRegions({"", std::move(regions), replace});
}

void RemoteController::clearFileRegions() {
    store_->clearFileRegions();
}

void RemoteController::windowShowsFile() {
    shownTarget_.clear();
    store_->clearDisplayed();
    emit targetsChanged();   // the "displayed" mark moves
}

void RemoteController::showTarget(remote::ShowCommand command) {
    store_->show(std::move(command));   // schedules the flush
}

void RemoteController::showFrame(const QString& name, fv::Frame frame, bool display) {
    store_->showFrame(name.toStdString(), std::move(frame), display, /*resetView=*/false, /*resetLevels=*/false);
}

void RemoteController::setTargetDisplay(const remote::DisplayCommand& command) {
    store_->setDisplay(command);
}

void RemoteController::displayTarget(const QString& name) {
    const std::string n = name.toStdString();
    if (!store_->find(n)) return;
    store_->clearDisplayed();   // so setDisplayed() notifies clients even if unchanged
    store_->setDisplayed(n);
    flush();
}

void RemoteController::adoptDisplayed(const QString& name) {
    const std::string n = name.toStdString();
    if (n.empty() || !store_->find(n)) {
        windowShowsFile();
        return;
    }
    shownTarget_ = n;   // first, so a flush on the way does not show it again
    if (store_->displayed() != n) store_->setDisplayed(n);
    emit targetsChanged();   // the bold mark moves
}

void RemoteController::setViewsHandler(remote::TargetStore::ViewsHandler handler) {
    store_->setViewsHandler(std::move(handler));
}

void RemoteController::setWindowFrameSource(remote::TargetStore::WindowFrameSource source) {
    store_->setWindowFrameSource(std::move(source));
}

void RemoteController::setWindowView(std::function<remote::ViewState()> get,
                                     std::function<void(const remote::ViewCommand&)> set) {
    remote::TargetStore::WindowView view;
    view.get = [this, get = std::move(get)] {
        if (flushQueued_) flush();
        return get();
    };
    view.set = [this, set = std::move(set)](const remote::ViewCommand& command) {
        if (flushQueued_) flush();
        set(command);
    };
    store_->setWindowView(std::move(view));
}

void RemoteController::setPluginHandler(remote::TargetStore::PluginHandler handler) {
    store_->setPluginHandler([this, handler = std::move(handler)](const std::string& plugin, const std::string& method,
                                                                  const std::string& params) {
        if (flushQueued_) flush();
        return handler(plugin, method, params);
    });
}

void RemoteController::setWindowSettings(
    std::function<remote::FrameSettingsState(const std::string&)> get,
    std::function<void(const std::string&, const remote::FrameSettings&)> set) {
    remote::TargetStore::WindowSettings settings;
    settings.get = [this, get = std::move(get)](const std::string& target) {
        if (flushQueued_) flush();
        return get(target);
    };
    settings.set = [this, set = std::move(set)](const std::string& target, const remote::FrameSettings& s) {
        if (flushQueued_) flush();
        set(target, s);
    };
    store_->setWindowSettings(std::move(settings));
}

void RemoteController::setKeepView(bool on, std::vector<std::string> parts) {
    store_->setKeepView(on, std::move(parts));
}

void RemoteController::storeTargetSettings(const std::string& target, const remote::FrameSettings& settings) {
    store_->storeSettings(target, settings);
}

void RemoteController::notifySettings(const std::string& target) {
    if (!target.empty()) store_->notifySettings(target);
}

std::optional<remote::ViewCommand> RemoteController::takePendingView(const std::string& target) {
    remote::Target* t = store_->find(target);
    if (!t) return std::nullopt;
    return std::exchange(t->pendingView, std::nullopt);
}

QString RemoteController::freeName(const QString& base, const QString& file, std::optional<int> hdu) const {
    return QString::fromStdString(store_->freeName(base.toStdString(), file.toStdString(), hdu));
}

void RemoteController::addFileFrame(const QString& name, fv::Frame frame, remote::FileTarget from, bool display) {
    store_->addFileFrame(name.toStdString(), std::move(frame), std::move(from), display);
}

remote::MathOutcome RemoteController::math(const remote::MathCommand& command) {
    return store_->math(command);
}

void RemoteController::startMath(const remote::MathCommand& command, remote::TargetStore::MathDone done) {
    store_->startMath(command, std::move(done));
}

void RemoteController::setRecompute(const QString& target, bool on) {
    store_->setRecompute(target.toStdString(), on);
}

void RemoteController::recomputeNow(const QString& target) {
    store_->recomputeNow(target.toStdString());
}

math::Resolver RemoteController::mathResolver() {
    return store_->mathResolver();
}

void RemoteController::setFileOpener(std::function<std::string(const remote::OpenFileCommand&)> opener) {
    store_->fileOpener = std::move(opener);
}

void RemoteController::renameTarget(const QString& from, const QString& to) {
    const std::string old = from.toStdString(), now = to.toStdString();
    store_->renameTarget(old, now);   // throws before anything changes
    if (old == now) return;
    if (shownTarget_ == old) shownTarget_ = now;   // still the same target on screen
    emit targetRenamed(from, to);
}

void RemoteController::closeTarget(const QString& name) {
    const std::string n = name.toStdString();
    if (!store_->find(n)) return;
    store_->closeTarget(n);   // schedules the flush that updates the window
}

void RemoteController::scheduleFlush() {
    if (flushQueued_) return;
    flushQueued_ = true;
    QTimer::singleShot(0, this, [this] {
        flushQueued_ = false;
        flush();
    });
}

void RemoteController::flush() {
    Store::Pending p = std::exchange(store_->pending, {});
    const std::string& displayed = store_->displayed();

    if (displayed.empty()) {
        if (!shownTarget_.empty()) {   // the shown target was closed
            shownTarget_.clear();
            emit displayedTargetClosed();
        }
    } else if (displayed != shownTarget_) {
        shownTarget_ = displayed;
        emit displayedTargetChanged(/*newTarget=*/true, /*resetView=*/true, /*resetLevels=*/true);
    } else {
        if (p.data.count(displayed)) emit displayedTargetChanged(false, p.resetView, p.resetLevels);
        if (p.settings.count(displayed)) emit displayedSettingsChanged();
        if (p.regions.count(displayed)) emit displayedRegionsChanged();
    }
    for (const std::string& name : p.settings)
        if (name != shownTarget_) emit targetDisplaySet(QString::fromStdString(name));
    for (const std::string& name : p.data)
        if (name != shownTarget_ && store_->find(name))
            emit targetDataChanged(QString::fromStdString(name), p.resetView, p.resetLevels);
    if (p.listChanged || !p.data.empty()) emit targetsChanged();
    if (p.fileRegions) emit fileRegionsChanged();
}

} // namespace fv::app
