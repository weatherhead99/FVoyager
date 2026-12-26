#pragma once

#include "SettingsDialog.h"

#include "fv/ui/plugin/PluginHost.h"
#include "fv/core/Display.h"
#include "fv/core/Ds9Regions.h"
#include "fv/core/Frame.h"
#include "fv/core/Metadata.h"
#include "fv/core/Profile.h"
#include "fv/core/ProfileLayout.h"
#include "fv/core/Render.h"
#include "fv/core/Trim.h"
#include "fv/core/ViewMemory.h"
#include "fv/core/ViewRecord.h"
#include "fv/core/io/HeaderSections.h"
#include "fv/core/remote/RemoteApi.h"
#include "fv/core/remote/TargetStore.h"

#include <QByteArray>
#include <QJsonObject>
#include <QMainWindow>
#include <QPointer>
#include <QRectF>
#include <QSet>
#include <QThreadPool>
#include <QString>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <optional>
#include <utility>
#include <vector>

class QAction;
class QColor;
class QComboBox;
class QDockWidget;
class QFileSystemWatcher;
class QLabel;
class QListWidget;
class QMenu;
class QTimer;
class QToolBar;

namespace fv {
class Metadata;
} // namespace fv

namespace fv::io {
class ImageFile;
} // namespace fv::io

namespace fv::ui {
class HduList;
class ImageView;
class LayerPanel;
class MetadataTable;
enum class PanelGroup;
class PluginManager;
struct PluginInfo;
class RegionList;
class RoiPanel;
class LatestTask;
} // namespace fv::ui

namespace fv::remote {
struct TargetDisplay;
} // namespace fv::remote

namespace fv::app {

class DockAreas;
class RemoteController;
class ViewArea;
class ViewPane;
class ServerConnection;
class ServerPanel;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    /// Opens an image file (FITS, HDF5, MATLAB v7.3, NumPy .npy, Archon
    /// .raw) as a target shown in the current view: its default image HDU,
    /// with the HDU list to switch between HDUs, or with `asMosaic` all its
    /// image HDUs as one mosaic. With `replace`, it takes the place of the
    /// file target the current view showed (closed unless another view
    /// shows it). Loads in the background; errors are reported in a message
    /// box. True if the load started.
    bool openFile(const QString& path, bool asMosaic = false, bool replace = true);
    /// The same for several files: one mosaic of them all (or, for one
    /// file without `asMosaic`, its default image).
    bool openFiles(const QStringList& paths, bool asMosaic, bool replace);

    /// Starts the remote API (Python client) unless disabled in the
    /// settings or by `disabled`. `name` picks the viewer name (empty: the
    /// first free default, "fvoyager", "fvoyager-2", ...).
    void startRemote(const QString& name, bool disabled);

    /// Plugins found at start-up, loaded or not (docs/DESIGN.md §7).
    const std::vector<ui::PluginInfo>& plugins() const;

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    void createMenus();
    /// Loads the plugins and connects them to the window and the remote API.
    void loadPlugins();
    /// PluginHost::target(): as a view shows it, or would.
    std::optional<ui::PluginHost::TargetView> targetView(const std::string& name) const;
    void showPlugins();
    /// What the window shows, as plugins name it: the target's name.
    QString shownName() const;
    QWidget* createNavigationSelector();
    void showOpenDialog(bool asMosaic);
    /// The desktop's open dialog, with symlinks kept as chosen: a path the
    /// dialog resolved is mapped back to the link in the folder browsed.
    /// With `asTarget`, the dialog has a checkbox "Open as a new target"
    /// (remembered), whose state it gets.
    QStringList chooseImageFiles(const QString& caption, const QString& filters, bool several,
                                 bool* asTarget = nullptr);
    /// File ▸ Add Files as Layers…: adds files to the shown file target's mosaic.
    void addFilesAsLayers();
    /// Adds these files to the shown file target's mosaic and shows it (in
    /// the background); false if no file target is shown.
    bool addFiles(const QStringList& paths);
    /// File ▸ Open Whole Exposure: the files its profile's [group] puts with the shown one.
    void openWholeExposure();
    /// A file's primary header, kept for the session by path, size and time.
    std::optional<fv::Metadata> cachedPrimaryHeader(const std::filesystem::path& path);
    void showAbout();
    /// Tabs the docks together by area (left, bottom) and folds areas on
    /// tab clicks (DockAreas); the layout reset returns to this.
    void setupDocks();
    /// Every dock back to its place at start-up, keeping the open ones open.
    void resetPanelLayout();
    void addPanelsMenu(QMenu* view);
    /// Lists a panel's show/hide entry in View ▸ Panels, under its group.
    void addPanelEntry(QAction* toggle, ui::PanelGroup group);
    void showSettings();
    /// The world coordinates' source and notes: pixel readout tooltip and,
    /// when there is something to say, the status bar.
    void showWorldStatus();
    void editWorld();   ///< Image ▸ World Coordinates…
    void importRegions();        ///< Region ▸ Import Regions…
    void exportRegions();        ///< Region ▸ Export Regions…
    void removeAddedRegions();   ///< Region ▸ Remove Added Regions
    /// How ds9 region files land on the frame shown: its world coordinates,
    /// and a single image's placement and LTM/LTV.
    fv::Ds9Coordinates ds9Coordinates() const;
    /// Python: viewer.load_regions() and save_regions() (regions.import_ds9,
    /// regions.export_ds9), for what the window shows.
    remote::PluginResult remoteImportRegions(const QJsonObject& params);
    remote::PluginResult remoteExportRegions(const QJsonObject& params);
    void applySettings();

    /// Reaction to a selection in the HDU list: images are displayed, other
    /// HDUs only have their header shown.
    void selectHdu(int hdu);
    /// A file target without images (a FITS catalogue, an HDF5 file of
    /// tables): empty canvas, HDU list, and its entry with its header.
    void showFileWithoutImage();
    /// Displays the next (step +1) or previous (-1) image HDU, wrapping.
    void stepHdu(int step);

    /// Switches between one entry of a file target and its mosaic.
    void toggleMosaic(bool mosaic);
    /// Header panel shows the given mosaic layer's header.
    void showLayerHeader(std::size_t layer);
    void updateModeActions();

    // Remote API targets (docs/DESIGN.md §8).
    void applyRemoteEnabled();
    void showRemoteTarget(bool newTarget, bool resetView, bool resetLevels);
    void applyRemoteDisplay(const remote::TargetDisplay& display);
    void showRemoteRegions();
    void closeRemoteTarget();
    void updateTargetList();
    void updateRemoteStatus();

    // Servers the window pulls from (docs/DESIGN.md §8, Headless server): a
    // server's target is shown as a remote target named "host:server/target"
    // (a mirror) whose layers fetch tiles as they are drawn.
    void openServerTarget(ServerConnection* connection, const QString& target);
    void serverTargetChanged(ServerConnection* connection, const QString& target, remote::TargetEvent event);
    /// Refetches the geometry of mirrors that changed on their servers.
    void refreshMirrors();
    /// Closes the mirrors of a connection that is going away.
    void closeMirrors(ServerConnection* connection);
    // A mirror of a file opened on a server lists the file's entries in the
    // HDU list; picking one reopens the target on the server with only that
    // entry, and Show All HDUs as Mosaic goes back to all of them.
    struct Mirror;
    /// The mirror on screen, or null.
    Mirror* displayedMirror();
    const Mirror* displayedMirror() const;
    /// Asks the server (in the background) which file and entry the mirror
    /// shows, and the file's entries if not known yet.
    void fetchMirrorFile(const QString& name);
    /// A server's dropped tunnel is back: its events were missed, so every
    /// mirror of it is fetched again (geometry, file entry, settings).
    void serverReconnected(ServerConnection* connection, bool restarted);
    /// The server's revision of `target` (0 if unknown); read before its
    /// geometry, so a later change is never taken as seen.
    static std::uint64_t serverRevision(ServerConnection* connection, const std::string& target);
    /// Asks the server (in the background) for the mirrored target's trims,
    /// turns and world settings and applies them here (docs/DESIGN.md §8,
    /// "Target settings and Keep View").
    void fetchMirrorSettings(const QString& name);
    /// Sends what the mirror shows here to its server when it differs from
    /// what the server has (a change in the window, by a local client or by
    /// Keep View), so scripts there see it.
    void pushMirrorSettings(const QString& name);
    /// Fills and shows the HDU list for the mirror on screen, or hides it.
    void showMirrorHdus();
    /// HDU list selection for the mirror on screen.
    void selectMirrorHdu(int hdu);
    /// Reopens the mirror's file on its server: `hdu` only, or unset: all.
    void reopenMirror(const QString& name, std::optional<int> hdu);

    /// The canvas view for the remote API, and changing it (centre, zoom, plane).
    remote::ViewState currentView() const;
    void applyView(const remote::ViewCommand& command);
    /// Empties the image, header, regions and layers.
    void clearView();

    // Files as targets (docs/DESIGN.md §8).
    /// The frame on screen as it was placed, before the window's turns and
    /// trims (which a target keeps as settings instead).
    fv::Frame placedFrame() const;
    /// Image ▸ Duplicate Target: what the target on screen shows becomes a
    /// new target, with its settings, view, ROIs and regions, and is shown.
    void addShownToTargets();
    /// Each of these layers of what is shown as its own target (Layers
    /// panel ▸ Add Layers to Targets).
    void addLayersToTargets(const std::vector<std::size_t>& layers);
    /// What the window shows, as a new target starts with it.
    struct ShownLook {
        remote::FrameSettings settings;
        std::vector<fv::Region> rois;
        fv::ViewRecord record;   // levels, colour map, view; settings left out
    };
    ShownLook captureShownLook();
    /// Stores `frame` as target `name` with `look` (regions in `from`),
    /// shown if `display`.
    bool storeAsTarget(const QString& name, fv::Frame frame, remote::FileTarget from, const ShownLook& look,
                       bool display);
    /// The HDU's name for a target: "stem[EXTNAME]" (or "stem[3]").
    QString hduTargetName(const std::string& path, int hdu);
    /// File ▸ Open as Targets…
    void openAsTargets();
    /// Each file becomes a target, loaded as the window would show it (its
    /// default image, or its mosaic placed by its profile), without
    /// touching what is open; shows the last one if `showLast`. Loads in
    /// the background; says what was done in the status bar.
    void addFilesAsTargets(const QStringList& paths, bool showLast, const QString& note = {});
    /// A file target's frame and what it starts with, loaded as the window
    /// would show it: entry `hdu` of `entryFile` (default: the first path),
    /// or else all the paths as one mosaic (one path: its mosaic, or its
    /// default image). Throws; notes go to `notes`.
    struct LoadedTarget {
        fv::Frame frame;
        remote::FileTarget from;   // settings: the profile's [defaults] and map
        fv::ViewRecord record;     // the profile's hidden layers
        QString base;              // a name for it
        std::vector<std::shared_ptr<const remote::HduListing>> listings;   // its files' entries
    };
    /// What loading needs from the window, taken on its thread so the
    /// load itself can run on another: the profiles, and each file's
    /// profile chosen by hand and Show Outputs Whole.
    struct LoadContext {
        std::shared_ptr<const fv::ProfileLibrary> profiles;
        std::map<std::string, std::optional<std::string>> chosenProfile;   // by narrow path
        std::map<std::string, bool> untrimmed;
    };
    LoadContext loadContext(const QStringList& paths, const QString& entryFile = {});
    /// loadTarget() here and now (blocking).
    LoadedTarget loadForTarget(const QStringList& paths, std::optional<int> hdu, const QString& entryFile,
                               QStringList& notes);
    /// The load itself: touches nothing of the window, so it runs on a
    /// worker thread (files through io::FileCache).
    /// With `plan`, a large mosaic comes back placed from its
    /// headers, its layers' pixels still to read (fv::PendingPixels; see
    /// readPending()).
    static LoadedTarget loadTarget(const LoadContext& context, const QStringList& paths, std::optional<int> hdu,
                                   const QString& entryFile, QStringList& notes, bool plan = false);
    /// A file's profile from `context`: chosen by hand, else the best match.
    static const fv::Profile* profileFor(const LoadContext& context, io::ImageFile& file, const QString& path,
                                         QString* note);

    // Loading in the background (docs/DESIGN.md, milestone 7, step 2).
    struct LoadOutcome {
        std::vector<LoadedTarget> loaded;   // one per file asked for, or one mosaic
        QStringList errors;                 // one per file that failed ("" for those that loaded)
        QStringList notes;
    };
    /// What a load's work can do besides filling its outcome.
    class LoadSink {
    public:
        /// Runs `done` on the window's thread now, with what is in `out` so
        /// far (a mosaic placed, its pixels still to come); it is not run
        /// again at the end.
        virtual void deliver(LoadOutcome& out) = 0;
        /// Runs `f` on the window's thread (after what was delivered or
        /// posted before), unless the load was superseded or the window is gone.
        virtual void post(std::function<void()> f) = 0;
        /// A later load superseded this one, or it was given up.
        virtual bool cancelled() const = 0;
        virtual void cancel() = 0;
        /// cancel(), usable after the load is over (from what it posted).
        virtual std::function<void()> canceller() const = 0;

    protected:
        ~LoadSink() = default;
    };
    class Sink;   // startLoad's LoadSink
    /// Runs `work` on the loading threads and `done` back on the window's
    /// thread. A later load with the same non-empty `key` supersedes this
    /// one: its result is dropped. `what` is shown in the status bar
    /// meanwhile, with the busy cursor; `view`, where the result will show
    /// (null if nowhere yet), gets the loading ring.
    void startLoad(const QString& key, const QString& what, ui::ImageView* view,
                   std::function<void(LoadOutcome&, LoadSink&)> work,
                   std::function<void(LoadOutcome&)> done);
    /// After deliver(): reads the pixels of the placed layers of `planned`
    /// and puts them in place a batch at a time (RemoteController::
    /// fillPendingLayers), so the mosaic fills in as it is read.
    static void readPending(const fv::Frame& planned, LoadSink& sink, QPointer<MainWindow> self);
    /// After a load with `plan`: a mosaic still to read is delivered as it
    /// is (placed, empty), then read with readPending().
    static void deliverThenRead(LoadOutcome& out, LoadSink& sink, QPointer<MainWindow> self);
    void updateLoadingStatus();
    /// One entry of a file as a frame, with its readout when `profile`
    /// knows it (for CCD Regions).
    static fv::Frame entryFrame(io::ImageFile& file, int hdu, const fv::Profile* profile);
    /// The target on screen when it was made from files here (not a server's).
    const remote::Target* shownFileTarget() const;
    /// A file target's files: its mosaic's, or its one file.
    static QStringList mosaicPaths(const remote::Target& t);
    /// A file's entries for the HDU list of its targets (cached; empty if
    /// it cannot be read). A load hands over those of its files: read here,
    /// they would wait for the load to finish with the file.
    std::shared_ptr<const remote::HduListing> fileListing(const std::string& path);
    /// Loads a file target again from `paths` (entry `hdu` of `entryFile`,
    /// or all as one mosaic) under the same name, keeping its ROIs and
    /// regions; the entry comes back as it was last shown (Keep View
    /// decides what carries over). Drops a remembered view if
    /// `forgetView` (another placement). False (after saying why) if it fails.
    /// Loads in the background; `loaded` runs once it is in place. A
    /// later reload of the same target supersedes this one.
    void reloadFileTarget(const QString& name, const QStringList& paths, std::optional<int> hdu,
                          const QString& entryFile = {}, bool forgetView = false,
                          std::function<void()> loaded = {});
    /// The second half of reloadFileTarget(), back on the window's thread.
    void finishReload(const QString& name, const QStringList& paths, std::optional<int> hdu, bool forgetView,
                      LoadOutcome& outcome, const std::function<void()>& loaded);
    /// The shown file target laid out again (another profile or trimming).
    void relayoutShown(bool forgetView);
    /// HDU list selection for a file target on screen.
    void selectFileTargetHdu(int hdu);
    /// HDU list ▸ Show in New View: that entry of the shown file as its
    /// own target (reused if there is one), in a new view.
    void showHduInNewView(int hdu);
    /// One file as a target: entry `hdu`, or as the window would show it;
    /// named `wanted`, or from the file (replacing its earlier target).
    /// Throws (RemoteError or the readers' errors); notes go to `notes`.
    QString addFileAsTarget(const QString& path, std::optional<int> hdu, const QString& wanted, bool display,
                            QStringList& notes);
    /// A client's open_file: any file the user can read; returns the target.
    std::string openFileForClient(const remote::OpenFileCommand& command);
    /// Asks for a new name for target `name`.
    void renameTargetInteractive(const QString& name);
    /// Moves what the window keeps under a target's old name to its new one.
    void targetRenamed(const QString& from, const QString& to);
    /// A file's profile: the one chosen by hand for it, else the best
    /// match. `note` (if given) gets what the status bar should add.
    const fv::Profile* profileFor(io::ImageFile& file, const QString& path, QString* note);
    /// The file whose profile Image ▸ Profile shows: the shown file
    /// target's (a mosaic's first file); null if none. Its path to `path`.
    io::ImageFile* profileFile(std::string* path);
    /// What profile matching looks at in `file` (headers are kept in `headers`).
    static fv::ProfileMatchInput matchInput(io::ImageFile& file, const QString& path, std::vector<fv::Metadata>& headers);
    /// The file filters of the open dialogs.
    QString imageFileFilters() const;

    // Records of how each target was shown, and Keep View (docs/DESIGN.md
    // §8, "Target settings and Keep View"). Keys: "target:<name>".
    static QString targetKey(const std::string& name);
    /// What the window shows now, as a record (trims, turns, world included).
    fv::ViewRecord captureRecord() const;
    static fv::KeepFrame keepFrame(const fv::Frame& frame);
    /// Before the window moves on: records what it shows under shownKey_
    /// (a target's trims, turns and world settings go to the remote store)
    /// and keeps it for Keep View.
    void leaveShown();
    /// After the frame for `key` is on screen: shows it as its record has
    /// it, with the parts Keep View keeps from what was shown before when
    /// `allowKeep`. Returns a note for the status bar on what was kept.
    QString enterShown(const QString& key, bool allowKeep);
    /// The record of `key`, with a target's settings from the remote store.
    fv::ViewRecord recordFor(const QString& key) const;
    /// Shows what is on screen as `record` has it; unset parts stay.
    void applyRecord(const fv::ViewRecord& record);
    // What the window keeps of a file (docs/DESIGN.md §5, step 1, and
    // "Settings and memory between runs"), shared by the targets made from
    // it: how each entry was shown, plugins' memory, the profile chosen by
    // hand. Read when a target of it is first loaded, written as the window
    // moves on from one of its entries and when the window goes.
    struct FileState {
        bool loaded = false;
        std::map<std::string, fv::ViewRecord> records;   // entry key ("hdu:2", "entry:AMPA", "mosaic")
        std::map<std::string, QJsonObject> plugins;      // PluginMemory, by plugin id
        std::optional<std::string> profile;              // chosen by hand ("": none)
        bool untrimmed = false;
        bool changed = false;                            // the file changed since it was remembered
        std::shared_ptr<io::ImageFile> handle;           // open for plugins (tables) and profiles
    };
    /// A file's state by path (a mosaic's: its first file's), read from
    /// memory the first time.
    FileState& fileState(const std::string& path);
    void saveFileState(const std::string& path);
    /// Where a file target's entry is kept: its file and entry key.
    struct MemorySlot {
        std::string path;
        std::string entry;
    };
    std::optional<MemorySlot> memorySlot(const remote::Target& t);
    std::optional<MemorySlot> memorySlot(const std::string& file, std::optional<int> hdu,
                                         const std::vector<std::string>& mosaicFiles);
    /// The key of entry `hdu` in a file: by its name when the file has one
    /// entry of that name (so it survives renumbering), else by number.
    static std::string entryKeyIn(const remote::HduListing& listing, int hdu);
    /// Before target `name` (just loaded as `loaded`) is stored: its entry
    /// as last shown, its settings into `loaded` and the rest into
    /// records_. True if the file changed since it was remembered.
    bool takeEntryMemory(const QString& name, LoadedTarget& loaded);
    /// A file target's entry as shown (`current`, settings included), else
    /// as recorded, into its file's state, remembered between runs.
    void rememberEntry(const std::string& name, const fv::ViewRecord* current = nullptr);
    /// Every file target's entry, as the window goes.
    void rememberAll();
    /// The memory of what is shown (PluginMemory): a file target's entry,
    /// or the one a plugin's target was made from (`suffixed`: with
    /// "/<target>" added); unset if neither.
    std::optional<MemorySlot> shownMemory(bool suffixed);
    /// The shown file target's file, open, for plugins (PluginHost::file).
    io::ImageFile* pluginFile();
    /// Plugins learn (fileChanged) when the file shown is another one.
    void checkPluginFile();
    /// Reads one's own colour maps again (ColorMapLibrary::shared()) and watches their folder.
    void reloadColorMaps();
    // Instrument profiles (docs/DESIGN.md §3, "Instrument profiles").
    /// Reads the shipped and the user's profiles again and watches the
    /// user's folder; lays the shown mosaic out again when `relayout`.
    void reloadProfiles(bool relayout);
    /// Image ▸ Profile, filled each time it opens.
    void fillProfileMenu();
    /// Chooses the shown file's profile (nullopt: the best match; "":
    /// none), remembers it, and lays the target out again.
    void chooseProfile(std::optional<std::string> choice);
    /// Image ▸ Profile ▸ Save Current Settings as Profile…: writes one to
    /// the user's profile folder and chooses it for the shown file.
    void saveSettingsAsProfile();
    /// Image ▸ Profile ▸ Trim to Image Area: remembers it and lays a shown
    /// mosaic out again.
    void setProfileTrimmed(bool trimmed);
    /// Settings ▸ Forget All: empties the store and this run's file records.
    void forgetAllFileMemory();
    /// Trims, turns and world settings of what is on screen.
    remote::FrameSettings shownFrameSettings() const;
    /// The window's settings for clients: of the displayed target
    /// (TargetStore::WindowSettings); empty for any other.
    remote::FrameSettingsState windowSettingsState(const std::string& target) const;
    void applyClientSettings(const std::string& target, const remote::FrameSettings& settings);
    /// Clients learn that the trims, turns or world settings on screen changed.
    void notifyShownSettings();
    void setKeepView(bool on);
    void setKeepParts(unsigned parts);
    /// Shows what was shown before (Image ▸ Swap with Previous): another
    /// entry of the same file target, or another target.
    void swapWithPrevious();

    // ROIs (stored in the remote store for the shown target).
    /// Regions of what is shown (header sections, remote regions, ROIs) to
    /// the Regions dock and canvas; then the ROI statistics.
    void refreshRegions();
    /// Flips or turns layers of what is shown (Layers dock, Image ▸ Orientation).
    void orientLayers(const std::vector<std::size_t>& layers, fv::Orientation step);
    /// What Image ▸ Orientation acts on: the selected layers of a mosaic, else the image.
    std::vector<std::size_t> orientationTargets() const;
    /// Shows these layers of a mosaic and hides the rest, fitting the view.
    void showOnlyLayers(const std::vector<std::size_t>& layers);
    void showAllLayers();
    /// The one visible layer of a mosaic whose other layers are hidden.
    std::optional<std::size_t> soleVisibleLayer() const;
    /// Next/Previous steps through layers rather than HDUs: a mosaic not
    /// browsed by HDU (a target, a file in mosaic mode) showing one layer.
    bool stepsLayers() const;
    /// Re-applies trims_ to what is shown (Regions ▸ Show Only / Trim Off);
    /// `userAction`: fit the view and report what could not be trimmed.
    void applyTrims(bool userAction);
    void toggleTrim(const QString& region, fv::TrimMode mode);
    void updateRoiStats();
    void storeRoi(const fv::Region& roi);
    void removeRois(const QString& name);   ///< empty: all
    /// Copies the ROI `name` (empty: all) of what is shown to every other image.
    void copyRoisToAll(const QString& name);
    void convertToRois(const std::vector<fv::Region>& regions);
    void renameRoi(const QString& name, const QString& newName);
    /// Auto levels from an ROI of what is shown; false if it has none there.
    bool setLevelsFromRoi(const QString& name, const fv::AutoLevels& method);
    void setRoiColor(const QString& name, const QColor& color);
    void setRoiStyle(const QString& name, const fv::RegionStyle& style);
    bool multiLayer() const;

    // Several views (docs/DESIGN.md §5, "Several views in one window").
    // imageView_ is the current view's, and the window's members about what
    // is shown (shownKey_, trims_, baseRegions_, ...) are the current view's;
    // the other views' are kept in viewStates_ and swapped in when one
    // becomes current.
    struct ViewState {
        std::string target;   // the target shown; empty: nothing
        QString windowTitle;
        QString shownKey;
        QString previousKey;
        std::vector<fv::Trim> trims;
        std::vector<std::pair<const void*, std::optional<fv::PixelRect>>> trimBase;
        std::vector<fv::Region> baseRegions;
        std::vector<io::UnreadableSection> baseUnreadable;
        std::vector<std::pair<std::string, fv::RoiStats>> roiStatsShown;
        std::map<QString, std::vector<fv::Region>> pluginRegions;
        std::vector<std::string> trimNotes;
    };
    /// Swaps the window's members about what is shown with `state`.
    void exchangeViewState(ViewState& state);
    /// Connects a view's signals; those about what is shown act only while
    /// it is the current view. Applies the settings every view shares.
    void connectView(ui::ImageView* view);
    /// The area's current view changed: the old view's state is put away,
    /// the new one's taken out, and the panels show what it shows.
    void viewSwitched(ViewPane* previous, ViewPane* current);
    /// The panels (layers, header, HDU list, regions, ROIs, actions) for
    /// what the current view shows, without showing it again.
    void refreshShownPanels();
    /// Records what is shown under shownKey_ (as leaveShown does), keeping
    /// it shown.
    void recordShown();
    /// Window ▸ New View: an empty view, made current; with `copy`, showing
    /// what the current view shows (a target), at the same zoom.
    ViewPane* newView(bool copy);
    /// Shows target `name` in a new view.
    void showInNewView(const QString& name);
    /// Window ▸ Close View: the image stays (in the Targets panel).
    void closeView(ViewPane* pane);
    /// The names of the views other than the current one that show target
    /// `name`.
    QStringList otherViewsShowing(const std::string& name) const;
    /// Views (not current) showing a target that no longer exists are emptied.
    void dropClosedTargetsFromViews();
    /// A target shown in a view other than the current one got a new frame.
    void updateOtherViews(const QString& name, bool resetView, bool resetLevels);
    /// Empties a view that is not current.
    void clearOtherView(ViewPane* pane);
    /// The Window menu.
    void createWindowMenu();
    /// Levels from a box: the status bar says how it went.
    void reportBoxLevels(bool applied, bool coarse);
    // Locks (Window ▸ Lock): the current view leads, the others follow.
    void syncPan();
    void syncDisplay();
    void syncPlane();
    void syncLocks();   ///< all that are on
    void setLocks(const remote::ViewLocks& locks);
    /// Window ▸ Blink: steps through the attached views on a timer.
    void setBlinking(bool on);
    bool eventFilter(QObject* watched, QEvent* event) override;
    /// Python: viewer.views() and the rest (remote::ViewsCommand).
    remote::ViewsState viewsRequest(const remote::ViewsCommand& command);
    remote::ViewsState viewsState() const;
    ViewPane* viewNamed(const std::string& name) const;   ///< empty: the current one; throws NotFound
    remote::ViewLocks locks_;
    QTimer* blinkTimer_ = nullptr;
    bool blinkTiled_ = false;   // blinking switched Tiled to Tabs, to put back
    QAction* blinkAction_ = nullptr;
    ViewArea* viewArea_ = nullptr;
    std::map<ViewPane*, ViewState> viewStates_;   // of the views not current
    QComboBox* navigationCombo_ = nullptr;        // the right-drag mode, for every view
    QMenu* windowMenu_ = nullptr;

    ui::ImageView* imageView_ = nullptr;
    ui::MetadataTable* header_ = nullptr;
    QDockWidget* headerDock_ = nullptr;
    QLabel* pixelInfo_ = nullptr;
    ui::HduList* hduList_ = nullptr;
    QDockWidget* hduDock_ = nullptr;
    ui::RegionList* regionList_ = nullptr;
    QDockWidget* regionDock_ = nullptr;
    ui::LayerPanel* layerPanel_ = nullptr;
    QDockWidget* layerDock_ = nullptr;
    ui::RoiPanel* roiPanel_ = nullptr;
    /// ROI statistics of a server's target, computed off the GUI thread.
    ui::LatestTask* roiStatsTask_ = nullptr;
    std::vector<std::pair<std::string, fv::RoiStats>> roiStatsShown_;   ///< by ROI name
    QDockWidget* roiDock_ = nullptr;
    class ImageMathPanel* imageMathPanel_ = nullptr;
    QDockWidget* imageMathDock_ = nullptr;
    QAction* roiToolAction_ = nullptr;
    QAction* boxLevelsAction_ = nullptr;   // the canvas's one-shot levels from a box (Tools menu)
    QAction* boxZoomAction_ = nullptr;   // the canvas's one-shot box zoom (status bar, Tools menu)
    QMenu* toolsMenu_ = nullptr;
    QToolBar* toolsBar_ = nullptr;
    QMenu* viewMenu_ = nullptr;
    QMenu* panelsMenu_ = nullptr;                     // View ▸ Panels
    std::vector<QAction*> panelSections_;             // its group titles, by PanelGroup
    ui::PluginHost* pluginHost_ = nullptr;
    std::unique_ptr<ui::PluginManager> pluginManager_;
    std::vector<fv::Region> baseRegions_;   // the file's header/frame sections
    // Regions plugins add to what is shown, by plugin (PluginHost::setPluginRegions).
    std::map<QString, std::vector<fv::Region>> pluginRegions_;
    // Trimming by regions, kept while browsing HDUs, mosaics and targets.
    std::vector<fv::Trim> trims_;
    // Crops of the layers shown before trimming, by document or remote pixels
    // (new ones: taken from the frame).
    std::vector<std::pair<const void*, std::optional<fv::PixelRect>>> trimBase_;
    std::vector<io::UnreadableSection> baseUnreadable_;   // its *SEC keywords that cannot be drawn
    /// The Regions panel's layer outlines for the frame shown (fv::io::layerOutlineRegions).
    std::vector<fv::Region> layerOutlines() const;
    /// A mosaic of files' image HDUs as showMosaic places it: by `profile`
    /// if it fits (outputs shown whole when `untrimmed`), else DETSEC or a
    /// grid, with the profile's labels and world; nothing is shown.
    struct LoadedMosaic {
        fv::Frame frame;
        std::optional<fv::ProfileWorld> world;
        const fv::Profile* profile = nullptr;   ///< null if it could not be used
        bool profilePlaced = false;
        QString note;                            ///< what the status bar should say about the profile
    };
    static LoadedMosaic loadMosaic(const std::vector<io::ImageFile*>& files, const fv::Profile* profile,
                                   const std::vector<std::string>& ignoredSections,
                                   bool untrimmed, bool plan = false);
    /// Replaces the layer outlines in the Regions panel after the frame's
    /// crops changed (trimming), keeping the other regions.
    void updateLayerOutlines();
    /// Whether the Regions panel lists more than the layer outlines every
    /// mosaic has (so it is worth opening).
    bool hasRegionsToList() const;
    QAction* mosaicAction_ = nullptr;
    QAction* addFilesAction_ = nullptr;
    QAction* exposureAction_ = nullptr;
    QAction* addToTargetsAction_ = nullptr;   // Image ▸ Duplicate Target
    /// Said in the status bar instead of the usual message when the next
    /// target shown arrives (after Duplicate Target, which shows it later).
    QString nextTargetNote_;
    // Loads running in the background (startLoad).
    QThreadPool* loadPool_ = nullptr;
    std::uint64_t loadSerial_ = 0;
    std::map<QString, std::uint64_t> latestLoad_;   // by key: the load that counts
    std::map<QString, std::shared_ptr<std::atomic<bool>>> loadCancels_;   // by key: to stop the one superseded
    std::map<std::uint64_t, QString> runningLoads_;   // what each is loading, for the status bar
    std::map<std::uint64_t, QPointer<ui::ImageView>> runningViews_;   // where each will show, until it has
    std::map<std::uint64_t, std::shared_ptr<std::atomic<bool>>> runningCancels_;   // all, to stop them on quitting
    /// Counts openFiles() calls: of opens that run side by side (as new
    /// targets), only the one started last is shown when it lands, so
    /// `fvoyager a.fits b.fits` ends on b.fits whichever is read first.
    std::uint64_t openSerial_ = 0;
    /// By files opened: the latest openFiles() call (its openSerial_) to land.
    std::map<QStringList, std::uint64_t> landedOpens_;
    /// The entry a file target is being reloaded to (unset: its mosaic),
    /// so stepping through HDUs goes on from there before it lands.
    std::map<QString, std::optional<int>> pendingEntry_;
    /// The next showing of the target on screen enters it afresh (after
    /// reloadFileTarget, which left it first).
    bool reenterTarget_ = false;
    std::map<std::string, std::shared_ptr<const remote::HduListing>> fileListings_;   // by path
    QAction* nextHduAction_ = nullptr;
    QAction* previousHduAction_ = nullptr;
    QListWidget* targetList_ = nullptr;
    QDockWidget* targetDock_ = nullptr;
    QLabel* remoteStatus_ = nullptr;
    RemoteController* remote_ = nullptr;
    ServerPanel* serverPanel_ = nullptr;
    QDockWidget* serverDock_ = nullptr;
    DockAreas* dockAreas_ = nullptr;
    QByteArray defaultLayout_;   ///< saveState() once the window is up
    /// The saved layout was restored (the event loop ran), so quitting
    /// saves it; not for --list-plugins and other runs without a window.
    bool layoutReady_ = false;
    /// Window geometry and dock/toolbar layout, kept between runs under
    /// window/… in QSettings.
    void restoreWindowLayout();
    void saveWindowLayout();
    struct Mirror {
        QPointer<ServerConnection> connection;
        std::string target;   // name on the server
        // Opened from a file on the server (source "file:<path>"):
        std::string file;                                 // its path there; empty otherwise
        std::optional<int> hdu;                           // the entry shown; unset: several
        std::shared_ptr<const remote::HduListing> hdus;   // the file's entries, once fetched
        bool reopening = false;                           // a reopenMirror is under way
        std::uint64_t fetches = 0;                        // fetchMirrorFile calls: only the latest applies
        // Trims, turns and world settings as the server has them; unset until
        // fetched (and for a server too old to have them): nothing is sent back.
        std::optional<remote::FrameSettings> serverSettings;
        std::uint64_t settingsFetches = 0;                // fetchMirrorSettings calls: only the latest applies
        std::uint64_t revision = 0;                       // the server's TargetSummary::revision of the
                                                          // frame shown; 0: not known (an older server)
    };
    std::map<QString, Mirror> mirrors_;   // by local target name
    QSet<QString> staleMirrors_;          // updated on their servers, refetch pending
    QString viewerName_;          // requested with --name
    bool remoteDisabled_ = false;   // --no-remote
    bool remoteExporting_ = false;  // viewer.export_image() is drawing
    bool remoteConfigured_ = false; // startRemote() was called

    int selectedHdu_ = -1;        // the shown file's entry last picked in the HDU list (for plugins), -1: none
    std::map<std::string, FileState> fileStates_;   // by path (fileState)
    std::string pluginFilePath_;  // the file plugins were last told of (checkPluginFile)
    /// An entry of a file target: Swap with Previous goes back to it.
    struct EntryRef {
        std::string target;
        std::optional<int> hdu;   // unset: its mosaic
        std::string file;
    };
    std::optional<EntryRef> previousEntry_;

    std::map<QString, fv::ViewRecord> records_;   // by key (see targetKey)
    std::optional<fv::ViewMemory> viewMemory_;    // set up in the constructor
    QFileSystemWatcher* colorMapWatcher_ = nullptr;   // one's own colour maps' folder and files
    QTimer* colorMapReload_ = nullptr;                // gathers the watcher's signals
    std::shared_ptr<fv::ProfileLibrary> profiles_;    // shipped, $FV_PROFILE_PATH, the user's
    QFileSystemWatcher* profileWatcher_ = nullptr;    // the user's profile folders and files
    QTimer* profileReload_ = nullptr;
    QMenu* profileMenu_ = nullptr;                    // Image ▸ Profile
    struct CachedHeader {
        std::uintmax_t size = 0;
        std::filesystem::file_time_type time;
        std::optional<fv::Metadata> header;
    };
    std::map<std::filesystem::path, CachedHeader> primaryHeaders_;
    std::map<std::string, MemorySlot> targetMemory_;   // plugin target → the file entry it was made from (TargetMemory)
    QString shownKey_;            // what the window shows; empty: nothing to record
    QString leftKey_;             // what leaveShown() last left, until enterShown()
    QString previousKey_;         // shown before the current one (Swap with Previous)
    struct Leaving {
        fv::ViewRecord record;
        fv::KeepFrame frame;
    };
    std::optional<Leaving> leaving_;   // what Keep View keeps, until enterShown()
    bool keepView_ = false;
    unsigned keepParts_ = fv::kAllKeepParts;
    QAction* keepViewAction_ = nullptr;
    std::vector<std::pair<fv::KeepPart, QAction*>> keepPartActions_;
    std::vector<std::string> trimNotes_;   // steps the last applyTrims could not apply
    QString lastDirectory_;
    AppSettings settings_;
};

} // namespace fv::app
