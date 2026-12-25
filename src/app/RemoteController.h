#pragma once
// The application's side of the remote API (docs/DESIGN.md §8): runs the
// ZeroMQ server, executes requests on the GUI thread and tells the window
// what to show. Remote targets live in a TargetStore; the most recently
// shown one is displayed in the window until a file is opened.

#include "fv/core/remote/RemoteServer.h"
#include "fv/core/remote/TargetStore.h"

#include <QObject>
#include <QString>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace fv::ui {
class LatestTask;
}

namespace fv::app {

class RemoteController : public QObject {
    Q_OBJECT

public:
    explicit RemoteController(QObject* parent = nullptr);
    ~RemoteController() override;

    /// Starts listening; returns an error message, or an empty string.
    QString start(const remote::ServerOptions& options);
    void stop();
    bool running() const { return server_ != nullptr; }
    /// Valid while running().
    const remote::ConnectionInfo& connection() const;

    const remote::TargetStore& store() const;
    /// The target the window shows, or null.
    const remote::Target* displayedTarget() const;
    /// Regions of the displayed target: header sections, remote ones, ROIs.
    std::vector<fv::Region> displayedRegions() const;

    // ROIs of what the window shows (the displayed target, else the file),
    // kept in the store so Python sees and edits the same ones.
    std::vector<fv::Region> currentRois() const;   ///< empty if nothing is shown
    /// Creates (empty name) or updates an ROI; throws remote::RemoteError.
    fv::Region setRoi(const fv::Region& roi);
    /// Replaces the style of the ROI `name` (line, width, fill, colour).
    fv::Region setRoiStyle(const QString& name, const fv::RegionStyle& style);
    /// Removes the ROI `name`, or all if empty; throws remote::RemoteError.
    void removeRoi(const QString& name);
    /// Copies the ROI `name` of what is shown to every other image (targets
    /// and the file); see TargetStore::copyRoiToAll. Throws remote::RemoteError.
    remote::TargetStore::RoiCopy copyRoiToAll(const QString& name, bool dryRun);
    /// Adds regions to what the window shows (the displayed target, else
    /// the file), as add_region does; `replace` drops the earlier added
    /// ones first. Throws remote::RemoteError if nothing is shown.
    void addRegions(std::vector<fv::Region> regions, bool replace);

    /// The window now shows a file: remote updates no longer take over the
    /// window until a target is shown again.
    void windowShowsFile();
    /// Shows an existing target (e.g. picked from the targets list).
    void displayTarget(const QString& name);
    /// Another of the window's views became current, showing target `name`
    /// ("" for a file or nothing): the displayed target follows, without
    /// the window being told to show it (that view already does).
    void adoptDisplayed(const QString& name);
    /// Gives the current view's name, sent with "displayed" events.
    void setCurrentViewSource(std::function<QString()> source);
    /// Creates or updates a target from inside the application (plugins);
    /// see ShowCommand::display. Throws remote::RemoteError.
    void showTarget(remote::ShowCommand command);
    /// Creates or updates a target from a frame built here (layers pulled
    /// from a server); shown in the window if `display`.
    void showFrame(const QString& name, fv::Frame frame, bool display);
    /// Pixels read for layers that were placed before (fv::PendingPixels):
    /// each goes into whichever target still holds that pending layer
    /// (whatever it is called by now), as an update that keeps the view and
    /// levels. False if no target holds any of them any more.
    bool fillPendingLayers(const remote::TargetStore::PendingRead& read);
    void setTargetDisplay(const remote::DisplayCommand& command);
    /// Closes a target as if a client had (clients get a Removed event).
    void closeTarget(const QString& name);
    /// A name for a new target (TargetStore::freeName).
    QString freeName(const QString& base, const QString& file = {}, std::optional<int> hdu = std::nullopt) const;
    /// Creates (or replaces) a target from a file's frame, with its
    /// settings, ROIs and regions (docs/DESIGN.md §8, "Files as targets");
    /// shown in the window if `display`. Throws remote::RemoteError.
    void addFileFrame(const QString& name, fv::Frame frame, remote::FileTarget from, bool display);
    /// Renames a target (clients see it removed and added); emits
    /// targetRenamed. Throws remote::RemoteError (NotFound, or BadRequest
    /// for an empty or taken name).
    void renameTarget(const QString& from, const QString& to);
    /// Loads a file for a client's open_file (an absolute path, checked to
    /// be a file) and returns its target's name (may throw); unset, open_file is Unsupported. list_hdus
    /// then reads any file too (`~` expanded, relative to the working folder).
    void setFileOpener(std::function<std::string(const remote::OpenFileCommand&)> opener);
    /// Image Math from the window's panel, as a client's math request runs
    /// (throws RemoteError); the result is shown at the next flush.
    remote::MathOutcome math(const remote::MathCommand& command);
    /// The same, computed on a worker so the window stays responsive:
    /// checks at once (throws RemoteError), then calls `done` with the
    /// outcome or an error message (TargetStore::startMath).
    void startMath(const remote::MathCommand& command, remote::TargetStore::MathDone done);
    /// Turns recomputing a result on or off (TargetStore::setRecompute);
    /// throws RemoteError.
    void setRecompute(const QString& target, bool on);
    /// Recomputes a result now; throws RemoteError.
    void recomputeNow(const QString& target);
    /// How math finds its inputs, for checking an expression as it is typed.
    math::Resolver mathResolver();
    /// What the window shows when it is not a target (an opened file), so
    /// clients asking for the displayed data get it; see TargetStore.
    void setViewsHandler(remote::TargetStore::ViewsHandler handler);
    /// The canvas, for clients' view()/setView() of what is on screen.
    /// Pending updates are shown first, so a view set right after show()
    /// applies to that target.
    void setWindowView(std::function<remote::ViewState()> get, std::function<void(const remote::ViewCommand&)> set);
    /// Runs clients' plugin calls (PluginHost::callRemote); pending updates
    /// are shown first, so a call right after show() sees that target.
    void setPluginHandler(remote::TargetStore::PluginHandler handler);
    /// The window's trims, turns and world settings for clients (see
    /// TargetStore::WindowSettings); pending updates are shown first.
    /// The window's Keep View state for view() replies (see TargetStore::setKeepView).
    void setKeepView(bool on, std::vector<std::string> parts);
    void setWindowSettings(std::function<remote::FrameSettingsState(const std::string& target)> get,
                           std::function<void(const std::string& target, const remote::FrameSettings&)> set);
    /// Stores a target's settings as the window had them (when it moves on);
    /// clients get a Settings event if they changed. No-op for an unknown target.
    void storeTargetSettings(const std::string& target, const remote::FrameSettings& settings);
    /// Tells clients that the settings of what is shown changed in the
    /// window (`target`: a target, or the file's Python name; "" sends nothing).
    void notifySettings(const std::string& target);
    /// A view a client set while the target was not on screen; cleared.
    std::optional<remote::ViewCommand> takePendingView(const std::string& target);

signals:
    /// A target was renamed (renameTarget): the window moves what it keeps
    /// under the old name.
    void targetRenamed(const QString& from, const QString& to);
    /// The displayed target is new to the window, or its data changed.
    /// newTarget: a different target than before (apply its display
    /// settings); resetView: fit the view (new target or new geometry).
    void displayedTargetChanged(bool newTarget, bool resetView, bool resetLevels);
    /// Levels, stretch or colour map of the displayed target were set.
    void displayedSettingsChanged();
    /// A client set levels, stretch or colour map of a target not on screen.
    void targetDisplaySet(const QString& target);
    /// A target's trims, turns or world settings changed (from the window
    /// or a client), as the Settings event clients get. Emitted from inside
    /// the store: connect queued.
    void targetSettingsChanged(const QString& target);
    void displayedRegionsChanged();
    /// The displayed target was closed and no other remains.
    void displayedTargetClosed();
    /// Targets were added, removed or renamed (for the targets list).
    void targetsChanged();
    /// The frame of a target that is not the displayed one was replaced
    /// (for the window's other views that show it).
    void targetDataChanged(const QString& name, bool resetView, bool resetLevels);

private:
    std::function<QString()> currentView_;
    class Store;
    void scheduleFlush();
    void flush();

    std::unique_ptr<Store> store_;
    std::map<std::string, class ui::LatestTask*> tasks_;   // the store's jobs, latest wins per key
    std::unique_ptr<remote::RemoteServer> server_;
    std::string shownTarget_;     // what the window shows ("" = a file or nothing)
    bool flushQueued_ = false;
};

} // namespace fv::app
