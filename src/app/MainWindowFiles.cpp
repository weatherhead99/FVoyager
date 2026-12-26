// Files as targets (docs/DESIGN.md §5, step 1 of "Several views in one
// window", and §8, "Files as targets"): every opened file is a target, and
// what the window keeps of a file (how each entry was shown, plugins'
// memory, the profile chosen by hand) is kept per file, shared by the
// targets made from it and remembered between runs.

#include "MainWindow.h"
#include "ViewArea.h"

#include "RemoteController.h"
#include "SaveProfileDialog.h"

#include "fv/core/ImageDocument.h"
#include "fv/core/io/FileCache.h"
#include "fv/core/io/FilePixels.h"
#include "fv/core/io/HeaderSections.h"
#include "fv/core/io/ImageFile.h"
#include "fv/core/io/Mosaic.h"
#include "fv/ui/HduList.h"
#include "fv/ui/ImageView.h"
#include "fv/ui/CanvasView.h"
#include "fv/ui/LayerPanel.h"
#include "fv/ui/MetadataTable.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QActionGroup>
#include <QApplication>
#include <QDesktopServices>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QScopeGuard>
#include <QStatusBar>
#include <QUrl>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <mutex>
#include <filesystem>
#include <system_error>

namespace fv::app {

namespace {
std::filesystem::path fsPathOf(const std::string& narrow) {
#ifdef _WIN32
    return std::filesystem::path(QFile::decodeName(QByteArray::fromStdString(narrow)).toStdWString());
#else
    return std::filesystem::path(narrow);
#endif
}

QString decoded(const std::string& narrow) { return QFile::decodeName(QByteArray::fromStdString(narrow)); }

QString fromFs(const std::filesystem::path& path) {
#ifdef _WIN32
    return QString::fromStdWString(path.wstring());
#else
    return QFile::decodeName(QByteArray::fromStdString(path.string()));
#endif
}

bool samePath(const QString& a, const QString& b) {
    std::error_code e;
    return std::filesystem::equivalent(std::filesystem::path(QFile::encodeName(a).toStdString()),
                                       std::filesystem::path(QFile::encodeName(b).toStdString()), e);
}
} // namespace

// --- opening --------------------------------------------------------------------

bool MainWindow::openFile(const QString& path, bool asMosaic, bool replace) {
    return openFiles({path}, asMosaic, replace);
}

bool MainWindow::openFiles(const QStringList& given, bool asMosaic, bool replace) {
    if (given.isEmpty()) return false;
    // "flat.fits[1]" or "flat.fits[AMPE]": that entry, as ds9 and ginga take it.
    QStringList paths = given;
    io::EntrySpec picked;
    if (paths.size() == 1) {
        picked = io::parseEntrySpec(QFile::encodeName(paths.front()).toStdString());
        if (picked.picked()) {
            paths = {QFile::decodeName(QByteArray::fromStdString(picked.path))};
            asMosaic = false;
        }
    }
    // What it replaces: the file target in the current view now.
    QString replaced;
    if (replace)
        if (const remote::Target* t = shownFileTarget()) replaced = QString::fromStdString(t->name);
    const QString fileName = QFileInfo(paths.front()).fileName();
    lastDirectory_ = QFileInfo(paths.back()).absolutePath();
    const bool oneEntry = !asMosaic && paths.size() == 1;
    LoadContext context = loadContext(paths);
    const QPointer<MainWindow> self(this);
    const std::uint64_t serial = ++openSerial_;
    auto work = [context, paths, oneEntry, picked, self](LoadOutcome& out, LoadSink& sink) {
        std::optional<int> hdu;   // unset: the files as one mosaic
        if (oneEntry) {
            const auto file = io::FileCache::shared().open(QFile::encodeName(paths.front()).toStdString());
            hdu = remote::TargetStore::entryToOpen(*file, picked.hdu, picked.name, /*together=*/false);
        }
        out.loaded.push_back(loadTarget(context, paths, hdu, {}, out.notes, /*plan=*/true));
        deliverThenRead(out, sink, self);
    };
    auto done = [this, paths, replaced, fileName, serial](LoadOutcome& out) {
        // Opened after this one: that one is shown, this one only added.
        const bool show = serial == openSerial_;
        if (!out.errors.isEmpty()) {
            QMessageBox::critical(this, tr("Could not open %1").arg(fileName), out.errors.front());
            return;
        }
        // Opens of the same file share its target (two entries of it, say):
        // one started later that is already there stays.
        QStringList files;
        for (const QString& p : paths) files << QFileInfo(p).canonicalFilePath();
        std::uint64_t& landed = landedOpens_[files];
        if (landed > serial) return;
        landed = serial;
        LoadedTarget& loaded = out.loaded.front();
        QStringList& notes = out.notes;
        // Named after the file, as it stands for the file whichever entry it
        // shows; a file already open is shown anew under its name.
        QString base = QString::fromStdString(io::fileStem(loaded.from.file));
        if (paths.size() > 1) base += tr(" +%n file(s)", "", static_cast<int>(paths.size() - 1));
        QString name;
        for (const remote::Target& t : remote_->store().all())
            if (!t.file.empty() && t.expression.empty() && mosaicPaths(t).size() == paths.size() &&
                std::equal(paths.begin(), paths.end(), mosaicPaths(t).begin(), samePath) &&
                (name.isEmpty() || t.name == base.toStdString()))   // its own, rather than a copy
                name = QString::fromStdString(t.name);
        if (name.isEmpty()) name = remote_->freeName(base);
        const bool changed = takeEntryMemory(name, loaded);
        const fv::Bounds b = loaded.frame.bounds();
        QString what = loaded.frame.empty() ? tr("Opened %1 (no images)").arg(fileName)
                       : loaded.frame.layers().size() > 1
                           ? tr("Opened %1: %2 layers, %3 x %4 pixels")
                                 .arg(paths.size() > 1 ? tr("%n file(s) as one mosaic", "", int(paths.size())) : fileName)
                                 .arg(loaded.frame.layers().size())
                                 .arg(b.xMax - b.xMin)
                                 .arg(b.yMax - b.yMin)
                           : tr("Opened %1  (%2 x %3, %4 plane(s))")
                                 .arg(QString::fromStdString(loaded.frame.layers().front().source.displayName()))
                                 .arg(b.xMax - b.xMin)
                                 .arg(b.yMax - b.yMin)
                                 .arg(loaded.frame.planeCount());
        if (changed) notes << tr("changed since it was last shown: its view and levels were not restored");
        if (show)
            nextTargetNote_ =
                what + (notes.isEmpty() ? QString() : QStringLiteral(" — ") + notes.join(QStringLiteral("; ")));
        try {
            remote_->addFileFrame(name, std::move(loaded.frame), std::move(loaded.from), show);
        } catch (const std::exception& e) {
            nextTargetNote_.clear();
            QMessageBox::critical(this, tr("Could not open %1").arg(fileName), QString::fromLocal8Bit(e.what()));
            return;
        }
        // The file it replaced goes, unless another view still shows it.
        if (show && !replaced.isEmpty() && replaced != name && remote_->store().find(replaced.toStdString()) &&
            otherViewsShowing(replaced.toStdString()).isEmpty())
            remote_->closeTarget(replaced);
    };
    // Opened to replace: a later open supersedes this one (only the last
    // dropped or chosen file lands). Added as a new target: each lands.
    startLoad(replace ? QStringLiteral("open") : QString(),
              paths.size() > 1 ? tr("%n file(s)", "", static_cast<int>(paths.size())) : fileName, imageView_, std::move(work),
              std::move(done));
    return true;
}

void MainWindow::openAsTargets() {
    const QStringList paths = chooseImageFiles(tr("Open files as targets"), imageFileFilters(), /*several=*/true);
    if (!paths.isEmpty()) addFilesAsTargets(paths, /*showLast=*/true);
}

void MainWindow::addFilesAsTargets(const QStringList& paths, bool showLast, const QString& note) {
    if (paths.isEmpty()) return;
    lastDirectory_ = QFileInfo(paths.back()).absolutePath();
    LoadContext context = loadContext(paths);
    auto work = [context, paths](LoadOutcome& out, LoadSink&) {
        for (const QString& path : paths) {   // one after another; a failed one does not stop the rest
            try {
                out.loaded.push_back(loadTarget(context, {path}, std::nullopt, {}, out.notes));
                out.errors << QString();
            } catch (const std::exception& e) {
                out.loaded.emplace_back();
                out.errors << QString::fromLocal8Bit(e.what());
            }
        }
    };
    auto done = [this, paths, showLast, note](LoadOutcome& out) {
        QStringList added, failed;
        for (std::size_t i = 0; i < out.loaded.size(); ++i) {
            const QString& path = paths.at(static_cast<qsizetype>(i));
            if (!out.errors.at(static_cast<qsizetype>(i)).isEmpty()) {
                failed << tr("%1 (%2)").arg(QFileInfo(path).fileName(), out.errors.at(static_cast<qsizetype>(i)));
                continue;
            }
            LoadedTarget& loaded = out.loaded[i];
            const QString name =
                remote_->freeName(loaded.base, QString::fromStdString(loaded.from.file), loaded.from.hdu);
            takeEntryMemory(name, loaded);
            try {
                remote_->addFileFrame(name, std::move(loaded.frame), std::move(loaded.from), /*display=*/false);
                added << name;
            } catch (const std::exception& e) {
                failed << tr("%1 (%2)").arg(QFileInfo(path).fileName(), QString::fromLocal8Bit(e.what()));
            }
        }
        if (showLast && !added.isEmpty()) remote_->displayTarget(added.back());
        if (!added.isEmpty()) targetDock_->show();
        QString message = added.isEmpty() ? tr("No files added to targets")
                                          : tr("Added %n file(s) to targets: %1", "", static_cast<int>(added.size()))
                                                .arg(added.join(QStringLiteral(", ")));
        if (!failed.isEmpty()) message += tr(" — not added: %1").arg(failed.join(QStringLiteral("; ")));
        if (!out.notes.isEmpty()) message += QStringLiteral(" — ") + out.notes.join(QStringLiteral("; "));
        if (!note.isEmpty()) message += QStringLiteral(" (") + note + QStringLiteral(")");
        statusBar()->showMessage(message, 10000);
    };
    startLoad({}, paths.size() > 1 ? tr("%n file(s)", "", static_cast<int>(paths.size()))
                                   : QFileInfo(paths.front()).fileName(),
              showLast ? imageView_ : nullptr, std::move(work), std::move(done));
}

QString MainWindow::addFileAsTarget(const QString& path, std::optional<int> hdu, const QString& wanted,
                                    bool display, QStringList& notes) {
    LoadedTarget loaded = loadForTarget({path}, hdu, {}, notes);
    const QString name = wanted.isEmpty()
                             ? remote_->freeName(loaded.base, QString::fromStdString(loaded.from.file), loaded.from.hdu)
                             : wanted;
    takeEntryMemory(name, loaded);
    remote_->addFileFrame(name, std::move(loaded.frame), std::move(loaded.from), display);
    return name;
}

// --- loading in the background ----------------------------------------------------

/// One running load's side of LoadSink: posts to the window's thread through
/// qApp, checking there that the window is still alive and the load not
/// superseded.
class MainWindow::Sink final : public MainWindow::LoadSink {
public:
    using Check = std::function<bool()>;   // on the window's thread: still wanted?
    Sink(QPointer<MainWindow> self, Check wanted, std::shared_ptr<std::atomic<bool>> cancelled,
         std::function<void(MainWindow::LoadOutcome&)> done)
        : self_(std::move(self)), wanted_(std::move(wanted)), cancelled_(std::move(cancelled)), done_(std::move(done)) {}

    void deliver(MainWindow::LoadOutcome& out) override {
        delivered_ = true;
        auto copy = std::make_shared<MainWindow::LoadOutcome>(std::move(out));
        out = {};
        post([copy, done = done_] { done(*copy); });
    }
    void post(std::function<void()> f) override {
        QMetaObject::invokeMethod(
            qApp,
            [self = self_, wanted = wanted_, f = std::move(f)] {
                if (self && wanted()) f();
            },
            Qt::QueuedConnection);
    }
    bool cancelled() const override { return *cancelled_; }
    void cancel() override { *cancelled_ = true; }
    std::function<void()> canceller() const override {
        return [flag = cancelled_] { *flag = true; };
    }
    bool delivered() const { return delivered_; }

private:
    QPointer<MainWindow> self_;
    Check wanted_;
    std::shared_ptr<std::atomic<bool>> cancelled_;
    std::function<void(MainWindow::LoadOutcome&)> done_;
    bool delivered_ = false;   // only the worker touches it
};


void MainWindow::startLoad(const QString& key, const QString& what, ui::ImageView* view,
                           std::function<void(LoadOutcome&, LoadSink&)> work,
                           std::function<void(LoadOutcome&)> done) {
    if (!loadPool_) {
        loadPool_ = new QThreadPool(this);   // waits for its loads when the window goes
        loadPool_->setMaxThreadCount(2);
    }
    const std::uint64_t id = ++loadSerial_;
    // The entries of the files read come first: showing the image needs them.
    done = [this, id, done = std::move(done)](LoadOutcome& out) {
        runningViews_.erase(id);   // about to show; its layers may still be awaited
        for (const LoadedTarget& t : out.loaded)
            for (const auto& listing : t.listings) fileListings_[listing->path] = listing;
        done(out);
        updateLoadingStatus();
    };
    auto cancelled = std::make_shared<std::atomic<bool>>(false);
    if (!key.isEmpty()) {
        latestLoad_[key] = id;
        if (auto& previous = loadCancels_[key]) *previous = true;   // stop reading what is no longer wanted
        loadCancels_[key] = cancelled;
    }
    runningLoads_[id] = what;
    if (view) runningViews_[id] = view;
    runningCancels_[id] = cancelled;
    updateLoadingStatus();
    const QPointer<MainWindow> self(this);
    // Still wanted (on the window's thread): not superseded by a later load.
    auto wanted = [self, id, key] {
        if (!self || key.isEmpty()) return bool(self);
        const auto it = self->latestLoad_.find(key);
        return it != self->latestLoad_.end() && it->second == id;
    };
    loadPool_->start([self, id, key, wanted, cancelled, work = std::move(work), done = std::move(done)]() mutable {
        auto out = std::make_shared<LoadOutcome>();
        Sink sink(self, wanted, cancelled, done);
        try {
            work(*out, sink);
        } catch (const std::exception& e) {
            out->errors << QString::fromLocal8Bit(e.what());
        } catch (...) {
            out->errors << tr("unknown error");
        }
        const bool delivered = sink.delivered();
        QMetaObject::invokeMethod(
            qApp,
            [self, id, key, wanted, out, delivered, done = std::move(done)]() {
                if (!self) return;
                self->runningLoads_.erase(id);
                self->runningViews_.erase(id);
                self->runningCancels_.erase(id);
                self->updateLoadingStatus();
                const bool current = wanted();
                if (current && !key.isEmpty()) {
                    self->latestLoad_.erase(key);
                    self->loadCancels_.erase(key);
                }
                if (!current) return;   // superseded
                if (!delivered) done(*out);
                else if (!out->errors.isEmpty())   // the pixels, after the mosaic was shown
                    QMessageBox::warning(self, tr("Could not read every layer"), out->errors.front());
            },
            Qt::QueuedConnection);
    });
}

void MainWindow::deliverThenRead(LoadOutcome& out, LoadSink& sink, QPointer<MainWindow> self) {
    if (out.loaded.size() != 1) return;
    const fv::Frame& frame = out.loaded.front().frame;
    if (std::none_of(frame.layers().begin(), frame.layers().end(), [](const fv::Layer& l) { return l.pending(); }))
        return;
    const fv::Frame planned = frame;   // shares the PendingPixels the target will hold
    sink.deliver(out);                 // placed now, shown with its outlines
    readPending(planned, sink, self);
}

void MainWindow::readPending(const fv::Frame& planned, LoadSink& sink, QPointer<MainWindow> self) {
    // The files, open again (FileCache: the same handles loadTarget used).
    std::vector<io::FileCache::Lease> leases;
    std::vector<io::ImageFile*> files;
    for (const fv::Layer& layer : planned.layers()) {
        if (std::any_of(files.begin(), files.end(), [&](io::ImageFile* f) { return f->path() == layer.source.path; }))
            continue;
        leases.push_back(io::FileCache::shared().open(layer.source.path));
        files.push_back(leases.back().get());
    }
    using Read = std::vector<std::pair<std::shared_ptr<const fv::RemotePixels>, std::shared_ptr<fv::ImageDocument>>>;
    std::mutex mutex;
    Read batch;
    auto lastPost = std::chrono::steady_clock::now();
    const std::function<void()> cancel = sink.canceller();
    auto flush = [&](bool last) {   // with `mutex` held
        if (batch.empty()) return;
        const auto now = std::chrono::steady_clock::now();
        if (!last && now - lastPost < std::chrono::milliseconds(200)) return;   // a few updates a second, not one per layer
        lastPost = now;
        sink.post([self, read = std::exchange(batch, {}), cancel] {
            if (!self->remote_->fillPendingLayers(read)) cancel();   // closed or replaced meanwhile: stop reading
        });
    };
    fv::io::readPlannedLayers(
        planned, files,
        [&](std::size_t i, std::shared_ptr<fv::ImageDocument> document) {
            const std::lock_guard<std::mutex> lock(mutex);
            batch.emplace_back(planned.layers()[i].remote, std::move(document));
            flush(false);
        },
        [&] { return sink.cancelled(); });
    const std::lock_guard<std::mutex> lock(mutex);
    flush(true);
}

void MainWindow::updateLoadingStatus() {
    static bool busy = false;
    const bool now = !runningLoads_.empty();
    if (now != busy) {
        if (now) QApplication::setOverrideCursor(Qt::BusyCursor);   // busy, but the window still answers
        else QApplication::restoreOverrideCursor();
        busy = now;
    }
    for (const ViewPane* pane : viewArea_->views()) {
        ui::ImageView* view = pane->imageView();
        const bool forIt = std::any_of(runningViews_.begin(), runningViews_.end(),
                                       [&](const auto& running) { return running.second == view; });
        view->setReading(forIt ? ui::ImageView::Reading::ForThisView
                         : now ? ui::ImageView::Reading::Something
                               : ui::ImageView::Reading::Nothing);
    }
    if (now) {
        QStringList names;
        for (const auto& [id, what] : runningLoads_) names << what;
        statusBar()->showMessage(tr("Loading %1…").arg(names.join(QStringLiteral(", "))));
    } else if (statusBar()->currentMessage().startsWith(tr("Loading"))) {
        statusBar()->clearMessage();
    }
}

std::string MainWindow::openFileForClient(const remote::OpenFileCommand& command) {
    const QString path = decoded(command.path);
    std::optional<int> hdu = command.hdu;
    if (!command.hduName.empty())   // by name: which number that is
        hdu = remote::TargetStore::entryOf(*io::FileCache::shared().open(command.path), std::nullopt, command.hduName);
    QStringList notes;
    const QString name = addFileAsTarget(path, hdu, QString::fromStdString(command.target), /*display=*/true, notes);
    nextTargetNote_ = tr("Python opened %1 as target %2").arg(QFileInfo(path).fileName(), name) +
                      (notes.isEmpty() ? QString() : QStringLiteral(" — ") + notes.join(QStringLiteral("; ")));
    return name.toStdString();
}

// --- loading ---------------------------------------------------------------------

namespace {
/// A mosaic big enough to show placed before its pixels are read: 32 MB
/// of pixels (a few tenths of a second to read, more if compressed).
bool worthPlanning(const std::vector<io::ImageFile*>& files) {
    std::size_t bytes = 0;
    for (io::ImageFile* f : files)
        for (int hdu : io::mosaicHdus(*f)) bytes += io::imageBytes(f->hdus()[static_cast<std::size_t>(hdu)]);
    return bytes >= std::size_t{32} << 20;
}
} // namespace

MainWindow::LoadedMosaic MainWindow::loadMosaic(const std::vector<io::ImageFile*>& files, const fv::Profile* profile,
                                                const std::vector<std::string>& ignoredSections,
                                                bool untrimmed, bool plan) {
    LoadedMosaic out;
    QStringList notes;
    // The profile, if any, places the layers first; the DETSEC and grid
    // layouts remain for files it does not fit.
    const std::vector<std::shared_ptr<fv::ILayoutProvider>> fallback = {
        std::make_shared<fv::DetsecLayout>(ignoredSections), std::make_shared<fv::GridLayout>()};
    std::vector<std::shared_ptr<fv::ILayoutProvider>> providers = fallback;
    std::string profileLayout;
    if (profile) {
        try {
            if (fv::ProfileLayout::hasLayout(*profile)) {
                auto layout = std::make_shared<fv::ProfileLayout>(*profile);
                layout->setTrimmed(!untrimmed);
                profileLayout = layout->name();
                providers.insert(providers.begin(), layout);
            }
            out.world = fv::profileWorld(*profile);
        } catch (const std::exception& e) {
            providers = fallback;
            out.world.reset();
            notes << tr("profile %1 not used: %2")
                         .arg(QString::fromStdString(profile->name()), QString::fromLocal8Bit(e.what()));
            profile = nullptr;
        }
    }
    bool inParts = false;   // a layer too large to hold
    for (io::ImageFile* f : files)
        for (int hdu : io::mosaicHdus(*f)) inParts = inParts || io::readsInParts(*f, hdu);
    std::optional<fv::Frame> planned;
    if (inParts || (plan && worthPlanning(files))) planned = io::planMosaic(files, providers);
    if (planned && inParts) {
        for (fv::Layer& layer : planned->layers())
            for (io::ImageFile* f : files)
                if (f->path() == layer.source.path && io::readsInParts(*f, layer.source.hdu))
                    layer.remote = io::FilePixels::open(*f, layer.source.hdu);
        if (!plan) {   // read the rest here and now
            std::vector<std::pair<std::size_t, std::shared_ptr<fv::ImageDocument>>> read;
            std::mutex m;
            io::readPlannedLayers(*planned, files, [&](std::size_t i, std::shared_ptr<fv::ImageDocument> d) {
                const std::lock_guard<std::mutex> lock(m);
                read.emplace_back(i, std::move(d));
            });
            for (auto& [i, d] : read) {
                planned->layers()[i].document = std::move(d);
                planned->layers()[i].remote.reset();
            }
        }
    }
    out.frame = planned ? std::move(*planned) : io::loadMosaic(files, providers);
    out.profilePlaced = profile && !profileLayout.empty() && out.frame.layoutName() == profileLayout;
    if (profile && !profileLayout.empty() && !out.profilePlaced) {
        if (out.world && !out.world->fixed) out.world->map.reset();
        notes << tr("profile %1 does not fit this file").arg(QString::fromStdString(profile->name()));
    } else if (out.profilePlaced && untrimmed && out.world && out.world->map) {
        // Spread apart, the layout is no longer to scale.
        out.world->map.reset();
        notes << tr("outputs shown whole and spread apart, so no focal-plane coordinates");
    }
    if (profile) {
        try {
            if (const auto labels = fv::ProfileLabels::of(*profile)) {
                // Each layer's header, then its file's primary header.
                std::map<std::string, fv::Metadata> primaries;
                for (io::ImageFile* f : files)
                    if (!f->hdus().empty()) try {
                            primaries[f->path()] = f->readHeader(f->hdus().front().index);
                        } catch (const std::exception&) {
                        }
                for (fv::Layer& layer : out.frame.layers()) {
                    const auto p = primaries.find(layer.source.path);
                    if (const auto label = labels->layerLabel(layer.hasPixels() ? &layer.metadata() : nullptr,
                                                              p != primaries.end() ? &p->second : nullptr))
                        layer.label = *label;
                }
            }
        } catch (const std::exception& e) {
            notes << tr("layer labels not used: %1").arg(QString::fromLocal8Bit(e.what()));
        }
    }
    out.profile = profile;
    out.note = notes.join(QStringLiteral("; "));
    return out;
}

fv::Frame MainWindow::entryFrame(io::ImageFile& file, int hdu, const fv::Profile* profile) {
    fv::Frame frame;
    if (io::readsInParts(file, hdu)) {   // too large to hold: its tiles are read as they are shown
        fv::Layer layer;
        const io::ImageFileEntry& e = file.hdus()[static_cast<std::size_t>(hdu)];
        layer.name = e.extName.empty() ? "HDU " + std::to_string(hdu) : e.extName;
        layer.source = fv::SourceRef{file.path(), hdu};
        layer.remote = io::FilePixels::open(file, hdu);
        frame.layers().push_back(std::move(layer));
    } else {
        frame = fv::Frame::single(file.readImage(hdu));
    }
    if (!profile || frame.layers().size() != 1 || !fv::ProfileLayout::hasLayout(*profile)) return frame;
    // Its scan order and CCD sections when the profile knows them (e.g. for CCD Regions).
    try {
        std::optional<fv::Metadata> primary;
        if (!file.hdus().empty()) primary = file.readHeader(file.hdus().front().index);
        const fv::ProfileLayout layout(*profile);
        fv::Layer& l = frame.layers().front();
        if (const auto p = layout.placement({&l.metadata(), l.width(), l.height(), primary ? &*primary : nullptr})) {
            l.scan = p->scan;
            l.ccd = p->ccd;
        }
    } catch (const std::exception&) {
        // A malformed profile, or an unreadable primary header: no readout.
    }
    return frame;
}

MainWindow::LoadContext MainWindow::loadContext(const QStringList& paths, const QString& entryFile) {
    LoadContext c;
    c.profiles = profiles_;
    QStringList all = paths;
    if (!entryFile.isEmpty()) all << entryFile;
    for (const QString& p : all) {
        const std::string narrow = QFile::encodeName(p).toStdString();
        const FileState& s = fileState(narrow);
        c.chosenProfile[narrow] = s.profile;
        c.untrimmed[narrow] = s.untrimmed;
    }
    return c;
}

MainWindow::LoadedTarget MainWindow::loadForTarget(const QStringList& paths, std::optional<int> hdu,
                                                  const QString& entryFile, QStringList& notes) {
    return loadTarget(loadContext(paths, entryFile), paths, hdu, entryFile, notes);
}

namespace {
std::shared_ptr<const remote::HduListing> listingOf(const std::string& path, const io::ImageFile& file) {
    auto listing = std::make_shared<remote::HduListing>();
    listing->path = path;
    listing->hdus = file.hdus();
    listing->mosaic = io::mosaicHdus(file);
    return listing;
}
} // namespace

MainWindow::LoadedTarget MainWindow::loadTarget(const LoadContext& context, const QStringList& paths,
                                                std::optional<int> hdu, const QString& entryFile, QStringList& notes,
                                                bool plan) {
    LoadedTarget out;
    std::vector<io::FileCache::Lease> files;   // open files stay open for the next load (FileCache)
    for (const QString& p : paths) files.push_back(io::FileCache::shared().open(QFile::encodeName(p).toStdString()));
    for (std::size_t i = 0; i < files.size(); ++i)
        out.listings.push_back(listingOf(QFile::encodeName(paths[static_cast<qsizetype>(i)]).toStdString(), *files[i]));
    io::ImageFile& main = *files.front();
    const QString fileName = QFileInfo(paths.front()).fileName();
    QString profileNote;
    const fv::Profile* profile = profileFor(context, main, paths.front(), &profileNote);
    if (!profileNote.isEmpty()) notes << profileNote;
    // Header sections the profile says are wrong in these files.
    const auto ignoredBy = [&](const fv::Profile* p) -> std::vector<std::string> {
        if (p) try {
                if (auto sections = fv::ProfileSections::of(*p)) return std::move(sections->ignore);
            } catch (const std::exception& e) {
                notes << tr("%1: the profile's sections were not used: %2").arg(fileName, QString::fromUtf8(e.what()));
            }
        return {};
    };
    std::vector<std::string> ignoredSections;
    std::optional<fv::ProfileWorld> world;
    out.base = QString::fromStdString(io::fileStem(main.path()));
    if (files.size() > 1) out.from.mosaicFiles.reserve(files.size());
    for (std::size_t i = 0; files.size() > 1 && i < files.size(); ++i) out.from.mosaicFiles.push_back(files[i]->path());
    const bool asked = hdu.has_value();
    if (!asked && files.size() == 1) hdu = remote::TargetStore::entryToOpen(main, std::nullopt, {}, /*together=*/true);
    if (hdu) {   // that entry alone, of `entryFile` (one of the files) or the first
        io::FileCache::Lease other;
        io::ImageFile* file = &main;
        if (asked && !entryFile.isEmpty()) {
            const auto it = std::find_if(files.begin(), files.end(), [&](const auto& f) {
                return samePath(decoded(f->path()), entryFile);
            });
            if (it != files.end()) file = it->get();
            else file = (other = io::FileCache::shared().open(QFile::encodeName(entryFile).toStdString())).get();
        }
        remote::TargetStore::entryToOpen(*file, hdu, {}, /*together=*/false);   // throws unless it can be shown
        const io::ImageFileEntry& entry = file->hdus()[static_cast<std::size_t>(*hdu)];
        const fv::Profile* entryProfile =
            file == &main ? profile : profileFor(context, *file, decoded(file->path()), nullptr);
        // Else a file of tables only (a catalogue): no image; the HDU list,
        // the header and the Table panel show it.
        if (entry.hasImageData()) out.frame = entryFrame(*file, *hdu, entryProfile);
        out.from.file = file->path();
        if (file != &main) out.base = QString::fromStdString(io::fileStem(file->path()));
        if (io::mosaicHdus(*file).size() > 1)
            out.base += QStringLiteral("[%1]").arg(entry.extName.empty() ? QString::number(*hdu)
                                                                         : QString::fromStdString(entry.extName));
        profile = entryProfile;
        ignoredSections = ignoredBy(profile);
    } else {   // several images as one, as Ctrl+M would show them
        std::vector<io::ImageFile*> pointers;
        for (const auto& f : files) pointers.push_back(f.get());
        const auto untrimmed = context.untrimmed.find(main.path());
        ignoredSections = ignoredBy(profile);
        LoadedMosaic m =
            loadMosaic(pointers, profile, ignoredSections, untrimmed != context.untrimmed.end() && untrimmed->second, plan);
        out.frame = std::move(m.frame);
        world = m.world;
        profile = m.profile;
        if (!m.note.isEmpty()) notes << tr("%1: %2").arg(fileName, m.note);
        out.from.file = main.path();
        if (files.size() > 1) out.base += tr(" +%n file(s)", "", static_cast<int>(files.size() - 1));
    }
    out.from.hdu = hdu;
    for (fv::Layer& l : out.frame.layers()) l.ignoredSections = ignoredSections;
    if (profile && !out.frame.empty()) {   // what the profile's [defaults] say
        try {
            if (const auto defaults = fv::ProfileDefaults::of(*profile)) {
                const fv::ViewRecord d = defaults->record(keepFrame(out.frame).layerNames);
                out.from.settings.trims = d.settings.trims;
                out.from.settings.turns = d.settings.turns;
                out.record.visible = d.visible;
            }
        } catch (const std::exception& e) {
            notes << tr("%1: the profile's defaults were not used: %2").arg(fileName, QString::fromUtf8(e.what()));
        }
    }
    {   // too large to hold: say so, as some tools then work on parts
        std::size_t n = 0, bytes = 0;
        for (const fv::Layer& l : out.frame.layers())
            if (const auto p = io::filePixels(l)) {
                ++n;
                bytes += p->bytes();
            }
        if (n)
            notes << tr("%1 (%2) read in parts from disk, as shown")
                         .arg(n == 1 ? fileName : tr("%n layer(s)", "", static_cast<int>(n)),
                              QString::fromStdString(io::formatBytes(bytes)));
    }
    if (world && world->map) {
        fv::WorldSettings w;
        w.profile = world->map;
        w.useHeader = world->useHeader;
        out.from.settings.world = w;
    }
    return out;
}

// --- what the window keeps of a file -------------------------------------------

MainWindow::FileState& MainWindow::fileState(const std::string& path) {
    FileState& s = fileStates_[path];
    if (s.loaded) return s;
    s.loaded = true;
    if (!settings_.rememberFiles || !viewMemory_) return s;
    std::optional<fv::ViewMemory::Loaded> loaded = viewMemory_->load(fsPathOf(path));
    if (!loaded) return s;
    s.records = std::move(loaded->memory.entries);
    s.plugins = std::move(loaded->memory.plugins);
    s.profile = loaded->memory.profile;
    s.untrimmed = loaded->memory.untrimmed;
    s.changed = loaded->changed;
    return s;
}

void MainWindow::saveFileState(const std::string& path) {
    if (!settings_.rememberFiles || !viewMemory_) return;
    const auto it = fileStates_.find(path);
    if (it == fileStates_.end() || !it->second.loaded) return;
    fv::FileMemory memory;
    memory.path = fsPathOf(path);
    memory.entries = it->second.records;
    memory.plugins = it->second.plugins;
    memory.profile = it->second.profile;
    memory.untrimmed = it->second.untrimmed;
    if (!viewMemory_->save(std::move(memory)))
        qWarning("Could not remember how %s was shown (in %s)", path.c_str(),
                 qPrintable(fromFs(viewMemory_->directory())));
}

std::string MainWindow::entryKeyIn(const remote::HduListing& listing, int hdu) {
    const auto& all = listing.hdus;
    const auto e = std::find_if(all.begin(), all.end(), [hdu](const io::ImageFileEntry& x) { return x.index == hdu; });
    // By its name when the file has one entry of that name (so the memory
    // survives renumbering), else by number.
    if (e != all.end() && !e->extName.empty() &&
        std::count_if(all.begin(), all.end(), [&](const io::ImageFileEntry& x) { return x.extName == e->extName; }) == 1)
        return "entry:" + e->extName;
    return "hdu:" + std::to_string(hdu);
}

std::optional<MainWindow::MemorySlot> MainWindow::memorySlot(const std::string& file, std::optional<int> hdu,
                                                             const std::vector<std::string>& mosaicFiles) {
    if (file.empty()) return std::nullopt;
    if (!hdu) return MemorySlot{mosaicFiles.empty() ? file : mosaicFiles.front(), "mosaic"};
    return MemorySlot{file, entryKeyIn(*fileListing(file), *hdu)};
}

std::optional<MainWindow::MemorySlot> MainWindow::memorySlot(const remote::Target& t) {
    return memorySlot(t.file, t.fileHdu, t.mosaicFiles);
}

bool MainWindow::takeEntryMemory(const QString& name, LoadedTarget& loaded) {
    fv::ViewRecord record;
    record.visible = loaded.record.visible;   // the profile's hidden layers
    bool changed = false;
    if (const auto slot = memorySlot(loaded.from.file, loaded.from.hdu, loaded.from.mosaicFiles)) {
        FileState& s = fileState(slot->path);
        changed = s.changed;
        if (const auto it = s.records.find(slot->entry); it != s.records.end()) {
            record = it->second;
            if (!record.visible) record.visible = loaded.record.visible;
            // Its own trims, turns and world settings, over the profile's;
            // the profile's map belongs to the placement made now.
            remote::FrameSettings& to = loaded.from.settings;
            if (record.settings.trims) to.trims = record.settings.trims;
            if (record.settings.turns) to.turns = record.settings.turns;
            if (record.settings.world) {
                const std::optional<fv::LinearWorld> map = to.world ? to.world->profile : std::nullopt;
                fv::WorldSettings w = *record.settings.world;
                w.profile = map;
                to.world = w;
            }
            record.settings = {};   // the store keeps those for a target
        }
    }
    records_[targetKey(name.toStdString())] = std::move(record);
    return changed;
}

void MainWindow::rememberEntry(const std::string& name, const fv::ViewRecord* current) {
    const remote::Target* t = remote_->store().find(name);
    if (!t) return;
    const auto slot = memorySlot(*t);
    if (!slot) return;
    fv::ViewRecord record;
    if (current) {
        record = *current;
    } else {
        const auto it = records_.find(targetKey(name));
        if (it == records_.end()) return;   // never shown: nothing to remember
        record = it->second;
        record.settings = t->settings;
        if (!record.view && !record.levels && !record.stretch && !record.colorMap && !record.plane) return;   // untouched
    }
    fileState(slot->path).records[slot->entry] = std::move(record);
    saveFileState(slot->path);
}

void MainWindow::rememberAll() {
    for (const remote::Target& t : remote_->store().all()) {
        if (t.file.empty()) continue;
        if (shownKey_ == targetKey(t.name) && !imageView_->frame().empty()) {
            const fv::ViewRecord current = captureRecord();
            rememberEntry(t.name, &current);
        } else {
            rememberEntry(t.name);
        }
    }
}

std::optional<MainWindow::MemorySlot> MainWindow::shownMemory(bool suffixed) {
    if (!shownKey_.startsWith(QLatin1String("target:"))) return std::nullopt;
    const std::string name = shownKey_.mid(7).toStdString();
    // A plugin's target made from a file's entry: that entry's, under its name.
    if (const auto it = targetMemory_.find(name); it != targetMemory_.end()) {
        MemorySlot s = it->second;
        if (suffixed) s.entry += "/" + name;
        return s;
    }
    const remote::Target* t = remote_->store().find(name);
    return t ? memorySlot(*t) : std::nullopt;
}

void MainWindow::forgetAllFileMemory() {
    if (viewMemory_) viewMemory_->forgetAll();
    // This run's records of files go too; what is on screen is remembered
    // again once the window moves on.
    for (auto& [path, s] : fileStates_) {
        s.records.clear();
        s.plugins.clear();
        s.profile.reset();
        s.untrimmed = false;
        s.changed = false;
    }
    if (pluginHost_) pluginHost_->notifyShownEntryChanged();   // plugins drop what they read
}

// --- plugins' access to the file shown ------------------------------------------

io::ImageFile* MainWindow::pluginFile() {
    const remote::Target* t = shownFileTarget();
    if (!t) return nullptr;
    FileState& s = fileState(t->file);
    if (!s.handle) {
        try {
            s.handle = io::openImageFile(t->file);
        } catch (const std::exception&) {
            return nullptr;
        }
    }
    return s.handle.get();
}

void MainWindow::checkPluginFile() {
    const remote::Target* t = shownFileTarget();
    const std::string path = t ? t->file : std::string();
    if (path == pluginFilePath_) return;
    pluginFilePath_ = path;
    selectedHdu_ = t && t->fileHdu ? *t->fileHdu : -1;
    if (pluginHost_) pluginHost_->notifyFileChanged();
}

// --- file targets on screen -------------------------------------------------------

const remote::Target* MainWindow::shownFileTarget() const {
    if (displayedMirror()) return nullptr;
    const remote::Target* t = remote_->displayedTarget();
    return t && !t->file.empty() ? t : nullptr;
}

QStringList MainWindow::mosaicPaths(const remote::Target& t) {
    QStringList paths;
    if (t.mosaicFiles.empty()) paths << decoded(t.file);
    for (const std::string& f : t.mosaicFiles) paths << decoded(f);
    return paths;
}

std::shared_ptr<const remote::HduListing> MainWindow::fileListing(const std::string& path) {
    if (const auto it = fileListings_.find(path); it != fileListings_.end()) return it->second;
    std::shared_ptr<const remote::HduListing> listing;
    try {
        listing = listingOf(path, *io::FileCache::shared().open(path));
    } catch (const std::exception&) {   // gone or unreadable: no list
        auto none = std::make_shared<remote::HduListing>();
        none->path = path;
        listing = none;
    }
    fileListings_[path] = listing;
    return listing;
}

QString MainWindow::hduTargetName(const std::string& path, int hdu) {
    QString base = QString::fromStdString(io::fileStem(path));
    std::string ext;
    try {
        if (const auto listing = fileListing(path); listing && hdu >= 0 && hdu < static_cast<int>(listing->hdus.size()))
            ext = listing->hdus[static_cast<std::size_t>(hdu)].extName;
    } catch (const std::exception&) {
        // unreadable now: the number will do
    }
    return base + QStringLiteral("[%1]").arg(ext.empty() ? QString::number(hdu) : QString::fromStdString(ext));
}

void MainWindow::reloadFileTarget(const QString& name, const QStringList& paths, std::optional<int> hdu,
                                  const QString& entryFile, bool forgetView, std::function<void()> loaded) {
    const std::string n = name.toStdString();
    if (!remote_->store().find(n) || paths.isEmpty()) return;
    for (const QString& p : paths) {
        const std::string narrow = QFile::encodeName(p).toStdString();
        fileListings_.erase(narrow);
        if (const auto it = fileStates_.find(narrow); it != fileStates_.end() && it->second.handle) {
            it->second.handle.reset();   // read afresh; plugins are told when it is in place
            pluginFilePath_.clear();
        }
    }
    LoadContext context = loadContext(paths, entryFile);
    pendingEntry_[name] = hdu;
    const QPointer<MainWindow> self(this);
    auto work = [context, paths, hdu, entryFile, self](LoadOutcome& out, LoadSink& sink) {
        out.loaded.push_back(loadTarget(context, paths, hdu, entryFile, out.notes, /*plan=*/true));
        deliverThenRead(out, sink, self);
    };
    auto done = [this, name, paths, hdu, forgetView, loaded = std::move(loaded)](LoadOutcome& out) {
        finishReload(name, paths, hdu, forgetView, out, loaded);
    };
    // Stepping through HDUs quickly: only the last one asked for lands.
    const QString what = hdu ? tr("HDU %1 of %2").arg(*hdu).arg(QFileInfo(entryFile.isEmpty() ? paths.front() : entryFile).fileName())
                             : tr("%1 (mosaic)").arg(QFileInfo(paths.front()).fileName());
    const remote::Target* shown = remote_->displayedTarget();
    startLoad(QStringLiteral("target:") + name, what, shown && shown->name == n ? imageView_ : nullptr, std::move(work),
              std::move(done));
}

void MainWindow::finishReload(const QString& name, const QStringList& paths, std::optional<int> hdu, bool forgetView,
                              LoadOutcome& outcome, const std::function<void()>& whenLoaded) {
    pendingEntry_.erase(name);
    const std::string n = name.toStdString();
    const remote::Target* before = remote_->store().find(n);
    if (!before) return;   // closed meanwhile
    if (!outcome.errors.isEmpty()) {
        QMessageBox::warning(this, tr("Could not reload %1").arg(name), outcome.errors.front());
        updateModeActions();
        checkPluginFile();
        return;
    }
    LoadedTarget& loaded = outcome.loaded.front();
    QStringList& notes = outcome.notes;
    const EntryRef left{n, before->fileHdu, before->file};
    const fv::Bounds oldBounds = before->frame.bounds();
    const QString key = targetKey(n);
    const bool shown = shownKey_ == key;
    // The entry left is remembered as it is now (for the file, between
    // runs too); Keep View keeps what it showed.
    std::optional<fv::ViewRect> oldView;
    if (shown) {
        leaveShown();
        reenterTarget_ = true;
        if (const auto it = records_.find(key); it != records_.end()) oldView = it->second.view;
    } else {
        rememberEntry(n);
    }
    const remote::Target* t = remote_->store().find(n);
    loaded.from.rois = t->rois;   // the target's own, whatever it shows
    loaded.from.regions = t->remoteRegions;
    // The new entry as it was last shown, else afresh with its profile's defaults.
    const bool changed = takeEntryMemory(name, loaded);
    fv::ViewRecord& record = records_[key];
    if (forgetView) record.view.reset();   // another placement: the old view does not fit
    // Same-sized entries (a detector's amplifiers) keep the zoom and pan.
    const fv::Bounds newBounds = loaded.frame.bounds();
    if (!record.view && oldView && !forgetView && oldBounds.valid && newBounds.valid &&
        oldBounds.xMax - oldBounds.xMin == newBounds.xMax - newBounds.xMin &&
        oldBounds.yMax - oldBounds.yMin == newBounds.yMax - newBounds.yMin) {
        const double dx = newBounds.xMin - oldBounds.xMin, dy = newBounds.yMin - oldBounds.yMin;
        record.view = fv::ViewRect{oldView->xMin + dx, oldView->xMax + dx, oldView->yMin + dy, oldView->yMax + dy};
    }
    if (shown && (left.hdu != loaded.from.hdu || left.file != loaded.from.file)) previousEntry_ = left;
    const QString what =
        hdu ? tr("HDU %1 of %2").arg(*hdu).arg(QFileInfo(decoded(loaded.from.file)).fileName())
        : paths.size() > 1 ? tr("the mosaic of %n file(s)", "", static_cast<int>(paths.size()))
                           : tr("its mosaic");
    if (changed) notes << tr("changed since it was last shown: its view and levels were not restored");
    if (shown)
        nextTargetNote_ = tr("%1 now shows %2").arg(name, what) +
                          (notes.isEmpty() ? QString() : QStringLiteral(" — ") + notes.join(QStringLiteral("; ")));
    remote_->addFileFrame(name, std::move(loaded.frame), std::move(loaded.from), /*display=*/shown);
    if (whenLoaded) whenLoaded();
}

void MainWindow::selectFileTargetHdu(int hdu) {
    const remote::Target* t = shownFileTarget();
    if (!t) return;
    // Back from a header-only entry: the image's header again (unless another
    // entry is still loading, which this one then supersedes).
    if (t->fileHdu == hdu && !pendingEntry_.count(QString::fromStdString(t->name))) {
        if (imageView_->document()) header_->setMetadata(imageView_->document()->metadata());
        selectedHdu_ = hdu;
        if (pluginHost_) pluginHost_->notifyEntrySelected(hdu);
        return;
    }
    const auto listing = fileListing(t->file);
    const auto& entries = listing->hdus;
    const auto e = std::find_if(entries.begin(), entries.end(), [hdu](const io::ImageFileEntry& x) { return x.index == hdu; });
    if (e == entries.end()) return;
    if (!e->hasImageData()) {
        // Its header (a group's attributes) instead; the target stays as it
        // is, and a table goes to the plugins (the Table panel shows it).
        try {
            io::ImageFile* file = pluginFile();
            header_->setMetadata(file ? file->readHeader(hdu) : io::FileCache::shared().open(t->file)->readHeader(hdu));
            headerDock_->show();
            const QString what = e->extName.empty() ? tr("HDU %1").arg(hdu) : QString::fromStdString(e->extName);
            statusBar()->showMessage(e->isTable() ? tr("%1 is a table of %L2 rows; showing its header").arg(what).arg(e->tableRows)
                                     : e->kindName == "group" || e->kindName == "struct"
                                         ? tr("%1 is a group; showing its attributes").arg(what)
                                         : tr("%1 has no image; showing its header").arg(what),
                                     5000);
        } catch (const std::exception& ex) {
            statusBar()->showMessage(QString::fromLocal8Bit(ex.what()), 8000);
        }
        selectedHdu_ = hdu;
        if (pluginHost_) pluginHost_->notifyEntrySelected(hdu);
        return;
    }
    reloadFileTarget(QString::fromStdString(t->name), mosaicPaths(*t), hdu, decoded(t->file), false, [this, hdu] {
        if (pluginHost_) pluginHost_->notifyEntrySelected(hdu);
    });
}

void MainWindow::showHduInNewView(int hdu) {
    const remote::Target* t = shownFileTarget();
    if (!t) {
        statusBar()->showMessage(tr("Show in New View works on files opened in this window"), 5000);
        return;
    }
    const std::string file = t->file;
    const QString base = hduTargetName(file, hdu);
    QString name;
    if (const remote::Target* same = remote_->store().find(base.toStdString());
        same && same->file == file && same->fileHdu == hdu && same->mosaicFiles.empty())
        name = base;   // already a target: shown as it is
    if (name.isEmpty()) {
        QStringList notes;
        try {
            const QString wanted = remote_->freeName(base, QString::fromStdString(file), hdu);
            name = addFileAsTarget(decoded(file), hdu, wanted, /*display=*/false, notes);
        } catch (const std::exception& e) {
            statusBar()->showMessage(QString::fromLocal8Bit(e.what()), 8000);
            return;
        }
    }
    nextTargetNote_ = tr("Showing %1 in a new view").arg(name);
    showInNewView(name);
}

void MainWindow::showFileWithoutImage() {
    const remote::Target* t = remote_->displayedTarget();
    if (!t) return;
    leaveShown();
    leaving_.reset();
    clearView();
    shownKey_ = targetKey(t->name);
    if (const Mirror* m = displayedMirror()) {   // a server's file: its entries and header come from there
        setWindowTitle(tr("%1 — FVoyager").arg(QString::fromStdString(t->name)));
        statusBar()->showMessage(tr("%1 has no images").arg(QString::fromStdString(t->name)), 10000);
        showMirrorHdus();
        updateModeActions();
        checkPluginFile();
        updateTargetList();
        if (m->hdus && m->hdu) selectMirrorHdu(*m->hdu);   // else once fetchMirrorFile has them
        return;
    }
    const int hdu = t->fileHdu.value_or(-1);
    showMirrorHdus();
    hduDock_->show();
    checkPluginFile();
    selectedHdu_ = hdu;
    const QString name = QFileInfo(decoded(t->file)).fileName();
    setWindowTitle(tr("%1 (target from %2) — FVoyager").arg(QString::fromStdString(t->name), name));
    try {
        if (io::ImageFile* file = pluginFile(); file && hdu >= 0) header_->setMetadata(file->readHeader(hdu));
    } catch (const std::exception& e) {
        statusBar()->showMessage(QString::fromLocal8Bit(e.what()), 8000);
    }
    const auto listing = fileListing(t->file);
    const auto e = std::find_if(listing->hdus.begin(), listing->hdus.end(),
                                [hdu](const io::ImageFileEntry& x) { return x.index == hdu; });
    const QString message =
        e != listing->hdus.end() && e->isTable()
            ? tr("%1 has no images; HDU %2 is a table of %L3 rows").arg(name).arg(hdu).arg(e->tableRows)
            : tr("%1 has no images").arg(name);
    statusBar()->showMessage(nextTargetNote_.isEmpty() ? message : std::exchange(nextTargetNote_, {}), 10000);
    updateModeActions();
    updateTargetList();
    if (pluginHost_) pluginHost_->notifyEntrySelected(hdu);
}

// --- mosaics of files -----------------------------------------------------------

bool MainWindow::addFiles(const QStringList& paths) {
    const remote::Target* t = shownFileTarget();
    if (!t) return false;
    QStringList all = mosaicPaths(*t);
    for (const QString& path : paths)
        if (std::none_of(all.begin(), all.end(), [&](const QString& p) { return samePath(p, path); })) all << path;
    reloadFileTarget(QString::fromStdString(t->name), all, std::nullopt);
    return true;
}

void MainWindow::addFilesAsLayers() {
    if (!shownFileTarget()) return;
    const QStringList paths = chooseImageFiles(tr("Add files as layers"), imageFileFilters(), /*several=*/true);
    if (!paths.isEmpty()) addFiles(paths);
}

std::optional<fv::Metadata> MainWindow::cachedPrimaryHeader(const std::filesystem::path& path) {
    std::error_code e;
    const std::uintmax_t size = std::filesystem::file_size(path, e);
    if (e) return std::nullopt;
    const auto time = std::filesystem::last_write_time(path, e);
    if (e) return std::nullopt;
    if (const auto it = primaryHeaders_.find(path);
        it != primaryHeaders_.end() && it->second.size == size && it->second.time == time)
        return it->second.header;
    std::optional<fv::Metadata> header;
    try {
        auto file = io::FileCache::shared().open(path.string());
        if (!file->hdus().empty()) header = file->readHeader(file->hdus().front().index);
    } catch (const std::exception&) {
    }
    primaryHeaders_[path] = {size, time, header};
    return header;
}

void MainWindow::openWholeExposure() {
    const remote::Target* target = shownFileTarget();
    if (!target) return;
    const std::string mainPath = target->mosaicFiles.empty() ? target->file : target->mosaicFiles.front();
    const fv::Profile* profile = nullptr;
    try {
        const auto file = io::FileCache::shared().open(mainPath);
        profile = profileFor(*file, decoded(mainPath), nullptr);
    } catch (const std::exception& e) {
        statusBar()->showMessage(QString::fromLocal8Bit(e.what()), 10000);
        return;
    }
    if (!profile) {
        statusBar()->showMessage(tr("No profile for this file, so nothing says which files belong with it"), 8000);
        return;
    }
    std::optional<fv::ProfileGroup> group;
    try {
        group = fv::ProfileGroup::of(*profile);
    } catch (const std::exception& e) {
        statusBar()->showMessage(QString::fromLocal8Bit(e.what()), 10000);
        return;
    }
    if (!group) {
        statusBar()->showMessage(tr("Profile %1 has no [group], so nothing says which files belong with this one")
                                     .arg(QString::fromStdString(profile->name())),
                                 8000);
        return;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const auto restoreCursor = qScopeGuard([] { QApplication::restoreOverrideCursor(); });
    const std::filesystem::path mine(mainPath);
    const auto members = group->members(mine, [this](const std::filesystem::path& p) { return cachedPrimaryHeader(p); });
    QStringList others;
    for (const auto& p : members) {
        std::error_code e;
        if (!std::filesystem::equivalent(p, mine, e)) others << decoded(p.string());
    }
    if (others.isEmpty()) {
        statusBar()->showMessage(tr("No other files of this exposure in its folder"), 8000);
        return;
    }
    others.prepend(decoded(mainPath));   // first: names it
    addFiles(others);
}

// --- instrument profiles --------------------------------------------------------

const fv::Profile* MainWindow::profileFor(io::ImageFile& file, const QString& path, QString* note) {
    return profileFor(loadContext({decoded(file.path())}), file, path, note);
}

const fv::Profile* MainWindow::profileFor(const LoadContext& context, io::ImageFile& file, const QString& path,
                                          QString* note) {
    if (note) note->clear();
    if (!context.profiles) return nullptr;
    const auto it = context.chosenProfile.find(file.path());
    if (it != context.chosenProfile.end() && it->second) {
        const std::string& chosenName = *it->second;
        if (chosenName.empty()) return nullptr;   // none, by hand
        if (const fv::Profile* chosen = context.profiles->find(chosenName)) return chosen;
        if (note)
            *note = tr("the profile chosen for %1 (%2) is gone; using the best match")
                        .arg(QFileInfo(path).fileName(), QString::fromStdString(chosenName));
    }
    std::vector<fv::Metadata> headers;
    const fv::ProfileLibrary::Choice choice = context.profiles->best(matchInput(file, path, headers));
    if (note && note->isEmpty() && choice.profile && choice.tie)
        *note = tr("other profiles match as well (Image ▸ Profile to choose)");
    return choice.profile;
}

fv::ProfileMatchInput MainWindow::matchInput(io::ImageFile& file, const QString& path,
                                             std::vector<fv::Metadata>& headers) {
    fv::ProfileMatchInput in;
    headers.clear();
    if (file.hdus().empty()) return in;
    in.fileName = QFileInfo(path).fileName().toStdString();
    const std::vector<int> images = io::mosaicHdus(file);
    headers.reserve(images.size() + 1);
    auto read = [&](int hdu) {
        try {
            headers.push_back(file.readHeader(hdu));
        } catch (const std::exception&) {
        }
    };
    const int primary = file.hdus().front().index;
    read(primary);
    for (int hdu : images) {
        if (hdu != primary) read(hdu);
        const std::vector<long long>& axes = file.hdus()[static_cast<std::size_t>(hdu)].axes;
        if (axes.size() >= 2)
            in.imageSizes.push_back({static_cast<std::size_t>(axes[0]), static_cast<std::size_t>(axes[1])});
    }
    for (const fv::Metadata& header : headers) in.headers.push_back(&header);
    return in;
}

io::ImageFile* MainWindow::profileFile(std::string* path) {
    const remote::Target* t = shownFileTarget();
    if (!t) return nullptr;
    const auto slot = memorySlot(*t);
    if (!slot) return nullptr;
    FileState& s = fileState(slot->path);
    if (!s.handle) {
        try {
            s.handle = io::openImageFile(slot->path);
        } catch (const std::exception&) {
            return nullptr;
        }
    }
    if (path) *path = slot->path;
    return s.handle.get();
}

void MainWindow::fillProfileMenu() {
    profileMenu_->clear();
    auto* group = new QActionGroup(profileMenu_);
    std::string path;
    io::ImageFile* file = profileFile(&path);
    const bool open = file != nullptr;
    std::vector<fv::ProfileLibrary::Match> matches;
    if (open && profiles_) {
        std::vector<fv::Metadata> headers;
        matches = profiles_->matches(matchInput(*file, decoded(path), headers));
    }
    const std::optional<std::string> chosen = open ? fileState(path).profile : std::nullopt;
    auto label = [](const fv::Profile& p) { return QString::fromStdString(p.name()).replace(u'&', QStringLiteral("&&")); };
    auto add = [&](QMenu* menu, const QString& text, const std::optional<std::string>& choice) {
        QAction* action = menu->addAction(text);
        action->setCheckable(true);
        action->setActionGroup(group);
        action->setEnabled(open);
        action->setChecked(open && chosen == choice);
        connect(action, &QAction::triggered, this, [this, choice] { chooseProfile(choice); });
        return action;
    };

    const QString best = matches.empty() ? tr("none matches") : label(*matches.front().profile);
    add(profileMenu_, tr("&Automatic (%1)").arg(best), std::nullopt)
        ->setToolTip(tr("The profile that best matches the file's headers and name"));
    if (!matches.empty()) {
        profileMenu_->addSection(tr("Matching This File"));
        for (const auto& match : matches)
            add(profileMenu_, label(*match.profile), match.profile->id())
                ->setToolTip(QString::fromStdString(match.profile->description()));
    }
    QMenu* others = profileMenu_->addMenu(tr("&Other Profiles"));
    others->setToolTipsVisible(true);
    if (profiles_)
        for (const fv::Profile& p : profiles_->profiles()) {
            const bool matching = std::any_of(matches.begin(), matches.end(),
                                              [&](const auto& m) { return m.profile->id() == p.id(); });
            if (!matching) add(others, label(p), p.id())->setToolTip(QString::fromStdString(p.description()));
        }
    others->setEnabled(open && !others->isEmpty());
    profileMenu_->addSeparator();
    add(profileMenu_, tr("&None"), std::string())
        ->setToolTip(tr("No profile: layers placed by DETSEC, else side by side"));

    profileMenu_->addSeparator();
    QAction* trim = profileMenu_->addAction(tr("&Trim to Image Area"));
    trim->setCheckable(true);
    trim->setChecked(!open || !fileState(path).untrimmed);
    trim->setEnabled(open);
    trim->setToolTip(tr("Show each output's image area where it is on the focal plane; untick to show the outputs "
                        "whole, prescans and overscans too, spread apart so none overlaps"));
    connect(trim, &QAction::toggled, this, &MainWindow::setProfileTrimmed);

    profileMenu_->addSeparator();
    QAction* save = profileMenu_->addAction(tr("&Save Current Settings as Profile…"), this, &MainWindow::saveSettingsAsProfile);
    save->setEnabled(open && !imageView_->frame().empty());
    save->setToolTip(tr("Write a profile to your profile folder with the trims, turns, hidden layers and world "
                        "coordinates shown, and the layout of the profile in use"));
    profileMenu_->addAction(tr("Open Profile &Folder"), this, [] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(fromFs(fv::ProfileLibrary::userDirectory())));
    });
    profileMenu_->addAction(tr("&Reload Profiles"), this, [this] { reloadProfiles(/*relayout=*/true); });
    if (profiles_ && !profiles_->problems().empty()) {
        profileMenu_->addAction(tr("Profile &Problems (%1)…").arg(profiles_->problems().size()), this, [this] {
            QStringList lines;
            for (const auto& problem : profiles_->problems())
                lines << fromFs(problem.file) + QStringLiteral(":\n") + QString::fromStdString(problem.message);
            QMessageBox::warning(this, tr("Profiles not read"), lines.join(QStringLiteral("\n\n")));
        });
    }
}

void MainWindow::relayoutShown(bool forgetView) {
    const remote::Target* t = shownFileTarget();
    if (!t) return;
    const QString name = QString::fromStdString(t->name);
    const QStringList paths = mosaicPaths(*t);
    const std::optional<int> hdu = t->fileHdu;
    const QString file = decoded(t->file);
    reloadFileTarget(name, paths, hdu, hdu ? file : QString(), forgetView && !hdu);
}

void MainWindow::chooseProfile(std::optional<std::string> choice) {
    std::string path;
    if (!profileFile(&path)) return;
    FileState& s = fileState(path);
    s.profile = std::move(choice);
    saveFileState(path);
    relayoutShown(/*forgetView=*/true);   // placed, labelled and read out by the new one
}

void MainWindow::setProfileTrimmed(bool trimmed) {
    std::string path;
    if (!profileFile(&path)) return;
    FileState& s = fileState(path);
    if (s.untrimmed == !trimmed) return;
    s.untrimmed = !trimmed;
    saveFileState(path);
    const remote::Target* t = shownFileTarget();
    if (t && !t->fileHdu) relayoutShown(/*forgetView=*/true);
    else statusBar()->showMessage(tr("This applies when the file is shown as a mosaic placed by a profile"), 6000);
}

void MainWindow::saveSettingsAsProfile() {
    std::string path;
    io::ImageFile* file = profileFile(&path);
    if (!file || imageView_->frame().empty()) return;
    const remote::Target* t = shownFileTarget();
    SaveProfileDialog::Input in;
    in.fileName = QFileInfo(decoded(path)).fileName();
    in.profile = profileFor(*file, decoded(path), nullptr);
    in.record = captureRecord();
    if (t && !t->fileHdu) in.world = imageView_->worldSettings().manual;
    in.folder = fv::ProfileLibrary::userDirectory();
    if (!file->hdus().empty()) {
        try {
            const fv::Metadata primary = file->readHeader(file->hdus().front().index);
            // Keywords that usually name an instrument or detector (none is required).
            for (const char* keyword : {"INSTRUME", "INSTR", "DETECTOR"})
                if (const auto value = primary.value(keyword); value && !QString::fromStdString(*value).trimmed().isEmpty())
                    in.keywords.emplace_back(QString::fromLatin1(keyword), QString::fromStdString(*value).trimmed());
        } catch (const std::exception&) {
        }
    }
    for (const io::ImageFileEntry& entry : file->hdus()) {
        if (!entry.hasImageData() || entry.axes.size() < 2) continue;
        in.hdus << tr("HDU %1  EXTNAME = %2  %3 × %4")
                       .arg(entry.index)
                       .arg(entry.extName.empty() ? tr("(none)") : QString::fromStdString(entry.extName))
                       .arg(entry.axes[0])
                       .arg(entry.axes[1]);
    }
    SaveProfileDialog dialog(std::move(in), this);
    if (dialog.exec() != QDialog::Accepted) return;
    reloadProfiles(/*relayout=*/false);
    chooseProfile(dialog.savedId());
    statusBar()->showMessage(tr("Saved profile %1 and chose it for this file").arg(QString::fromStdString(dialog.savedId())), 6000);
}

} // namespace fv::app
