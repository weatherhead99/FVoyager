#pragma once

#include "SettingsDialog.h"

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
#include "fv/core/io/FitsSections.h"
#include "fv/core/remote/RemoteApi.h"
#include "fv/core/remote/TargetStore.h"

#include <QByteArray>
#include <QJsonObject>
#include <QMainWindow>
#include <QPointer>
#include <QRectF>
#include <QSet>
#include <QString>

#include <cstdint>
#include <filesystem>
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
class PluginHost;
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

    /// Opens an image file (FITS, HDF5, MATLAB v7.3 or NumPy .npy) in simple mode: its default
    /// image HDU, with the HDU list to switch between HDUs. With asMosaic, all its image HDUs
    /// are shown as one mosaic frame instead. Errors are reported in a
    /// message box and leave the current file shown. Returns true on success.
    bool openFile(const QString& path, bool asMosaic = false);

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
    void showPlugins();
    /// What the window shows, as plugins name it: the target or the file's
    /// Python name, else the file name.
    QString shownName() const;
    QWidget* createNavigationSelector();
    void showOpenDialog(bool asMosaic);
    /// The desktop's open dialog, with symlinks kept as chosen: a path the
    /// dialog resolved is mapped back to the link in the folder browsed.
    /// With `asTarget`, the dialog has a checkbox "Open as a new target"
    /// (remembered), whose state it gets.
    QStringList chooseImageFiles(const QString& caption, const QString& filters, bool several,
                                 bool* asTarget = nullptr);
    /// Open Mosaic with "as a new target": the files as one mosaic target, shown.
    void addMosaicAsTarget(const QStringList& paths);
    /// Fills the parts of `record` nothing set with the file's profile's
    /// [defaults]; a note if they could not be read.
    QString applyProfileDefaults(fv::ViewRecord& record) const;
    /// Opens the first file and shows it with the others as one mosaic.
    bool openFilesAsMosaic(const QStringList& paths);
    /// File ▸ Add Files as Layers…: adds files to the open file's mosaic.
    void addFilesAsLayers();
    /// Adds these files to the open file's mosaic and shows it.
    bool addFiles(const QStringList& paths);
    /// File ▸ Open Whole Exposure: the files its profile's [group] puts with the open one.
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
    void editWorld();   ///< View ▸ World Coordinates…
    void importRegions();        ///< File ▸ Import Regions…
    void exportRegions();        ///< File ▸ Export Regions…
    void removeAddedRegions();   ///< File ▸ Remove Added Regions
    /// How ds9 region files land on the frame shown: its world coordinates,
    /// and a single image's placement and LTM/LTV.
    fv::Ds9Coordinates ds9Coordinates() const;
    /// Python: viewer.load_regions() and save_regions() (regions.import_ds9,
    /// regions.export_ds9), for what the window shows.
    remote::PluginResult remoteImportRegions(const QJsonObject& params);
    remote::PluginResult remoteExportRegions(const QJsonObject& params);
    void applySettings();

    /// Reads and displays an image HDU of the open file. Returns false (after
    /// reporting the error) if it cannot be read.
    bool showHdu(int hdu);
    /// Reaction to a selection in the HDU list: images are displayed, other
    /// HDUs only have their header shown.
    void selectHdu(int hdu);
    /// A file without images (a FITS catalogue, an HDF5 file of tables):
    /// empty canvas, HDU list, and `hdu` selected with its header.
    void showWithoutImage(int hdu);
    /// Displays the next (step +1) or previous (-1) image HDU, wrapping.
    void stepHdu(int step);
    /// Regions defined by the displayed image's header (DATASEC, …).
    void showHeaderRegions(const fv::Metadata& header);

    /// Mosaic mode: all image HDUs of the open file as one frame.
    bool showMosaic();
    /// Switches between simple mode (displayed HDU) and mosaic mode.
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
    /// The mirror on screen, or null (none, or the window shows the file).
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

    // The open file stays open while remote targets are shown, listed first
    // in the Remote Targets panel; picking it there shows it again as it was.
    /// The window shows the open file (not a remote target).
    bool fileShown() const { return file_ && showingFile_; }
    /// Remembers how the file is shown, before a remote target replaces it.
    void saveFileView();
    /// The canvas view for the remote API, and changing it (centre, zoom, plane).
    remote::ViewState currentView() const;
    void applyView(const remote::ViewCommand& command);
    /// Shows the open file again (HDU or mosaic, levels, zoom) after a target.
    void showFile();
    /// Closes the open file; if it was shown, the newest remote target (if
    /// any) takes the window.
    void closeFile();
    /// Empties the image, header, regions and layers.
    void clearView();
    /// Asks for the name Python reaches the open file by (fv.frame(name)).
    void nameFileForPython();

    // Files as targets (docs/DESIGN.md §8).
    /// The frame on screen as it was placed, before the window's turns and
    /// trims (which a target keeps as settings instead).
    fv::Frame placedFrame() const;
    /// File ▸ Add to Targets: the file's HDU or mosaic on screen becomes a
    /// target, with its settings, view, ROIs and regions, and is shown.
    void addShownToTargets();
    /// Each of these layers of what is shown as its own target (Layers
    /// panel ▸ Add to Targets).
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
    /// touching the open file; shows the last one if `showLast`. Says what
    /// was done in the status bar; returns the targets' names.
    QStringList addFilesAsTargets(const QStringList& paths, bool showLast, const QString& note = {});
    /// A file target's frame and what it starts with, loaded as the window
    /// would show it: entry `hdu` of `entryFile` (default: the first path),
    /// or else all the paths as one mosaic (one path: its mosaic, or its
    /// default image). Throws; notes go to `notes`.
    struct LoadedTarget {
        fv::Frame frame;
        remote::FileTarget from;   // settings: the profile's [defaults] and map
        fv::ViewRecord record;     // the profile's hidden layers
        QString base;              // a name for it
    };
    LoadedTarget loadForTarget(const QStringList& paths, std::optional<int> hdu, const QString& entryFile,
                               QStringList& notes) const;
    /// The target on screen when it was made from files here (not a server's).
    const remote::Target* shownFileTarget() const;
    /// A file target's files: its mosaic's, or its one file.
    static QStringList mosaicPaths(const remote::Target& t);
    /// A file's entries for the HDU list of its targets (cached; empty if
    /// it cannot be read).
    std::shared_ptr<const remote::HduListing> fileListing(const std::string& path);
    /// Loads a file target again from `paths` (entry `hdu` of `entryFile`,
    /// or all as one mosaic) under the same name, keeping its settings,
    /// levels, ROIs and regions; false (after saying why) if it fails.
    bool reloadFileTarget(const QString& name, const QStringList& paths, std::optional<int> hdu,
                          const QString& entryFile = {});
    /// HDU list selection for a file target on screen.
    void selectFileTargetHdu(int hdu);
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
    /// The best-matching profile for any file (not the open one's choice).
    const fv::Profile* bestProfile(io::ImageFile& file, const QString& path) const;
    /// What profile matching looks at in `file` (headers are kept in `headers`).
    static fv::ProfileMatchInput matchInput(io::ImageFile& file, const QString& path, std::vector<fv::Metadata>& headers);
    /// The file filters of the open dialogs.
    QString imageFileFilters() const;

    // Records of how each file entry and target was shown, and Keep View
    // (docs/DESIGN.md §8, "Target settings and Keep View"). Keys:
    // "file:entry:<name>" or "file:hdu:<n>", "file:mosaic", "target:<name>".
    /// The open file's entry `hdu` as a record key: by its name when the
    /// file has one entry of that name (so the record survives renumbering),
    /// else by number.
    QString hduKey(int hdu) const;
    static QString mosaicKey();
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
    /// Forgets the records of the open file's entries (another file),
    /// remembering them between runs first when `save`.
    void forgetFileRecords(bool save = true);
    // Memory between runs (docs/DESIGN.md §5, "Settings and memory between
    // runs"): the open file's records, read when it opens and written as the
    // window moves on, the file closes or the window goes.
    /// Takes `path` as the open file's and reads what is remembered of it
    /// into records_. Returns true if the file changed since (its view,
    /// plane and levels were not kept).
    bool loadFileMemory(const QString& path);
    /// Reads one's own colour maps again (ColorMapLibrary::shared()) and watches their folder.
    void reloadColorMaps();
    // Instrument profiles (docs/DESIGN.md §3, "Instrument profiles").
    /// Reads the shipped and the user's profiles again and watches the
    /// user's folder; lays the shown mosaic out again when `relayout`.
    void reloadProfiles(bool relayout);
    /// The open file's profile: the one chosen by hand, else the best
    /// match. `note` gets what the status bar should add, if anything.
    const fv::Profile* profileForFile(QString& note) const;
    /// What matching looks at for the open file; it points into `headers`.
    fv::ProfileMatchInput profileMatchInput(std::vector<fv::Metadata>& headers) const;
    /// View ▸ Profile, filled each time it opens.
    void fillProfileMenu();
    /// Chooses the open file's profile (nullopt: the best match; "": none),
    /// remembers it, and lays a shown mosaic out again.
    void chooseProfile(std::optional<std::string> choice);
    /// View ▸ Profile ▸ Save Current Settings as Profile…: writes one to the
    /// user's profile folder and chooses it for the open file.
    void saveSettingsAsProfile();
    /// One HDU of the open file as a frame, with its readout when the
    /// file's profile knows it (for CCD Regions).
    fv::Frame singleHduFrame(std::shared_ptr<fv::ImageDocument> document);
    /// View ▸ Profile ▸ Trim to Image Area: remembers it and lays a shown
    /// mosaic out again.
    void setProfileTrimmed(bool trimmed);
    /// Lays the shown mosaic out again, dropping its remembered zoom.
    void relayoutMosaic();
    /// After `key` was entered: the profile's world map on a mosaic it
    /// placed, none otherwise.
    void applyProfileWorld(const QString& key);
    /// Writes the open file's records (and what is on screen of it).
    void saveFileMemory();
    /// The file entry key ("hdu:2", "mosaic") of what is shown: the entry,
    /// or the one a plugin's target was made from; empty if neither.
    QString shownMemoryBase() const;
    /// Settings ▸ Forget All: empties the store and this run's file records.
    void forgetAllFileMemory();
    /// Trims, turns and world settings of what is on screen.
    remote::FrameSettings shownFrameSettings() const;
    /// The window's settings for clients: the file (`target` "") or the
    /// displayed target (TargetStore::WindowSettings).
    remote::FrameSettingsState windowSettingsState(const std::string& target) const;
    void applyClientSettings(const std::string& target, const remote::FrameSettings& settings);
    /// Clients learn that the trims, turns or world settings on screen changed.
    void notifyShownSettings();
    void setKeepView(bool on);
    void setKeepParts(unsigned parts);
    /// Shows what was shown before (View ▸ Swap with Previous).
    void swapWithPrevious();

    // ROIs (stored in the remote store for the shown target or file).
    /// Regions of what is shown (header sections, remote regions, ROIs) to
    /// the Regions dock and canvas; then the ROI statistics.
    void refreshRegions();
    /// Flips or turns layers of what is shown (Layers dock, View ▸ Orientation).
    void orientLayers(const std::vector<std::size_t>& layers, fv::Orientation step);
    /// What View ▸ Orientation acts on: the selected layers of a mosaic, else the image.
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
    // becomes current. The open file is shown in one view at most.
    struct ViewState {
        bool showingFile = false;
        std::string target;   // the target shown; empty: the file (showingFile) or nothing
        QString windowTitle;
        QString shownKey;
        QString previousKey;
        std::vector<fv::Trim> trims;
        std::vector<std::pair<const void*, std::optional<fv::PixelRect>>> trimBase;
        std::vector<fv::Region> baseRegions;
        std::vector<io::UnreadableSection> baseUnreadable;
        std::optional<fv::ProfileWorld> shownProfileWorld;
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
    /// The file is now shown in the current view: other views that showed
    /// it are emptied (one view at a time shows the open file).
    void releaseFileFromOtherViews();
    /// The names of the views other than the current one that show target
    /// `name` (empty: the open file).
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
    QAction* boxLevelsAction_ = nullptr;   // the canvas's one-shot levels from a box (View menu)
    QAction* boxZoomAction_ = nullptr;   // the canvas's one-shot box zoom (status bar, View menu)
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
    LoadedMosaic loadMosaic(const std::vector<io::ImageFile*>& files, const fv::Profile* profile, bool untrimmed) const;
    /// Replaces the layer outlines in the Regions panel after the frame's
    /// crops changed (trimming), keeping the other regions.
    void updateLayerOutlines();
    /// Whether the Regions panel lists more than the layer outlines every
    /// mosaic has (so it is worth opening).
    bool hasRegionsToList() const;
    QAction* mosaicAction_ = nullptr;
    QAction* addFilesAction_ = nullptr;
    QAction* exposureAction_ = nullptr;
    QAction* addToTargetsAction_ = nullptr;   // File ▸ Add to Targets
    /// Said in the status bar instead of the usual message when the next
    /// target shown arrives (after Add to Targets, which shows it later).
    QString nextTargetNote_;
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

    std::unique_ptr<io::ImageFile> file_;   // kept open, also behind remote targets
    int displayedHdu_ = -1;       // simple mode
    int selectedHdu_ = -1;        // last picked in the HDU list (for plugins), -1: none
    bool mosaicMode_ = false;
    bool showingFile_ = false;    // else a remote target (or nothing) is shown
    struct FileView {
        bool valid = false;
        bool hduListVisible = false;
        fv::Frame frame;          // what was shown, for Python while hidden
    };
    FileView fileView_;           // saved by saveFileView()
    // How the file looked to clients when it was last on screen (its
    // settings are kept in records_ while it is hidden).
    remote::FrameSettingsState fileSettingsState_;

    std::map<QString, fv::ViewRecord> records_;   // by key (see hduKey)
    std::optional<fv::ViewMemory> viewMemory_;    // set up in the constructor
    QFileSystemWatcher* colorMapWatcher_ = nullptr;   // one's own colour maps' folder and files
    QTimer* colorMapReload_ = nullptr;                // gathers the watcher's signals
    std::shared_ptr<fv::ProfileLibrary> profiles_;    // shipped, $FV_PROFILE_PATH, the user's
    QFileSystemWatcher* profileWatcher_ = nullptr;    // the user's profile folders and files
    QTimer* profileReload_ = nullptr;
    QMenu* profileMenu_ = nullptr;                    // Image ▸ Profile
    bool fileUntrimmed_ = false;
    // Files added to the open file's mosaic (Add Files as Layers, Open Whole
    // Exposure, several files in Open Mosaic); dropped when another file opens.
    std::vector<std::unique_ptr<io::ImageFile>> extraFiles_;
    struct CachedHeader {
        std::uintmax_t size = 0;
        std::filesystem::file_time_type time;
        std::optional<fv::Metadata> header;
    };
    std::map<std::filesystem::path, CachedHeader> primaryHeaders_;                      // FileMemory::untrimmed
    std::optional<std::string> fileProfile_;          // chosen by hand for the open file (FileMemory::profile)
    std::optional<fv::ProfileWorld> shownProfileWorld_;   // of the mosaic shown, when its profile placed it
    QString filePath_;                            // the open file's, for viewMemory_
    std::map<std::string, QJsonObject> filePluginMemory_;   // plugins' values for the open file (PluginMemory)
    bool fileMemoryChanged_ = false;              // the open file changed since its memory was written
    std::map<std::string, QString> targetMemory_;   // plugin target → the file entry it was made from (TargetMemory)
    QString shownKey_;            // what the window shows; empty: nothing to record
    QString leftKey_;             // what leaveShown() last left, until enterShown()
    QString previousKey_;         // shown before the current one (Swap with Previous)
    QString fileKey_;             // the file's entry last shown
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
    QString filePythonName_;      // name Python reaches the open file by; may be empty
    QString lastDirectory_;
    AppSettings settings_;
};

} // namespace fv::app
