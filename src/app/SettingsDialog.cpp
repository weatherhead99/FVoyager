#include "SettingsDialog.h"

#include "AppConfig.h"

#include "fv/core/io/FilePixels.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <map>
#include <string>

#include <QButtonGroup>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QComboBox>
#include <QColorDialog>
#include <QHBoxLayout>
#include <QPainter>
#include <QPixmap>
#include <QRadioButton>
#include <QToolButton>
#include <QDialogButtonBox>
#include <QGroupBox>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QFormLayout>
#include <QSpinBox>
#include <QVBoxLayout>

namespace fv::app {

namespace {
std::int64_t intOf(const char* key) { return appConfig().getInt(key); }
} // namespace

AppSettings AppSettings::load() {
    const fv::config::Config& c = appConfig();
    AppSettings s;
    s.livePanning = c.getBool("canvas.live_panning");
    s.remoteApi = c.getBool("remote.enabled");
    s.pyramid = c.getBool("pyramid.enabled");
    s.pyramidMemoryMB = static_cast<int>(intOf("pyramid.memory_mb"));
    s.colouredTilesMB = static_cast<int>(intOf("pyramid.colored_tiles_mb"));
    s.rememberFiles = c.getBool("files.remember_views");
    s.coloredHistogram = c.getBool("canvas.colored_histogram");
    s.foldPanels = c.getBool("panels.start_folded");
    s.dropAddsTargets = c.getString("files.dropped") == "targets";
    s.openFiles = static_cast<int>(intOf("files.open"));
    s.openFilesMemoryMB = static_cast<int>(intOf("files.memory_mb"));
    s.readInPartsPercent = c.getDouble("files.read_in_parts");
    s.wholeReadPercent = c.getDouble("files.whole_read_limit");
    if (c.getString("canvas.background") == "colormap") s.background.mode = fv::ui::CanvasBackground::Mode::ColorMapLow;
    const QColor colour(QString::fromStdString(c.getString("canvas.background_color")));
    if (colour.isValid()) s.background.color = colour;
    return s;
}

QString AppSettings::save() const {
    using fv::config::Value;
    std::map<std::string, Value> v;
    v["canvas.live_panning"] = Value(livePanning);
    v["remote.enabled"] = Value(remoteApi);
    v["pyramid.enabled"] = Value(pyramid);
    v["pyramid.memory_mb"] = Value(std::int64_t(pyramidMemoryMB));
    v["pyramid.colored_tiles_mb"] = Value(std::int64_t(colouredTilesMB));
    v["files.remember_views"] = Value(rememberFiles);
    v["canvas.colored_histogram"] = Value(coloredHistogram);
    v["panels.start_folded"] = Value(foldPanels);
    v["files.dropped"] = Value(std::string(dropAddsTargets ? "targets" : "open"));
    v["files.open"] = Value(std::int64_t(openFiles));
    v["files.memory_mb"] = Value(std::int64_t(openFilesMemoryMB));
    v["files.read_in_parts"] = Value(readInPartsPercent);
    v["files.whole_read_limit"] = Value(wholeReadPercent);
    v["canvas.background"] =
        Value(std::string(background.mode == fv::ui::CanvasBackground::Mode::ColorMapLow ? "colormap" : "color"));
    v["canvas.background_color"] = Value(background.color.name().toStdString());
    // Keys set by a variable, --config or the command line for this run are
    // not written: the dialog showed them, but they were not the user's to change.
    for (auto it = v.begin(); it != v.end();)
        it = appConfig().overridden(it->first) ? v.erase(it) : std::next(it);
    return QString::fromStdString(appConfig().saveUser(v));
}

SettingsDialog::SettingsDialog(const AppSettings& settings, std::size_t rememberedFiles, QWidget* parent)
    : QDialog(parent), settings_(settings) {
    setWindowTitle(tr("Settings"));

    livePanning_ = new QCheckBox(tr("Live panning"), this);
    livePanning_->setChecked(settings_.livePanning);
    auto* liveHelp = new QLabel(tr("Redraw the image continuously while dragging with the left button. "
                                   "Turn off for very large zoomed-out images if panning feels sluggish: "
                                   "the canvas is then moved as a snapshot and redrawn on release."),
                                this);
    liveHelp->setWordWrap(true);
    liveHelp->setForegroundRole(QPalette::PlaceholderText);
    liveHelp->setContentsMargins(20, 0, 0, 0);   // indent under the checkbox text

    // Background: a chosen colour, or the colour map's low end.
    color_ = settings_.background.color;
    backgroundColor_ = new QRadioButton(tr("Colour"), this);
    backgroundColorMap_ = new QRadioButton(tr("Colour map's low end"), this);
    backgroundColorMap_->setToolTip(tr("Black for grey, white for reversed grey, dark purple for viridis…"));
    auto* group = new QButtonGroup(this);
    group->addButton(backgroundColor_);
    group->addButton(backgroundColorMap_);
    (settings_.background.mode == fv::ui::CanvasBackground::Mode::ColorMapLow ? backgroundColorMap_
                                                                               : backgroundColor_)
        ->setChecked(true);
    colorButton_ = new QToolButton(this);
    colorButton_->setToolTip(tr("Choose the background colour"));
    updateColorButton();
    connect(colorButton_, &QToolButton::clicked, this, [this] {
        const QColor c = QColorDialog::getColor(color_, this, tr("Background Colour"));
        if (!c.isValid()) return;
        color_ = c;
        backgroundColor_->setChecked(true);
        updateColorButton();
    });
    auto* backgroundRow = new QHBoxLayout;
    backgroundRow->addWidget(new QLabel(tr("Background:"), this));
    backgroundRow->addWidget(backgroundColor_);
    backgroundRow->addWidget(colorButton_);
    backgroundRow->addSpacing(12);
    backgroundRow->addWidget(backgroundColorMap_);
    backgroundRow->addStretch(1);
    auto* backgroundHelp = new QLabel(tr("Shown around the image and through NaN or blank pixels, in the main "
                                         "view and plugin panels."),
                                      this);
    backgroundHelp->setWordWrap(true);
    backgroundHelp->setForegroundRole(QPalette::PlaceholderText);

    coloredHistogram_ = new QCheckBox(tr("Colour the stretched histogram with the colour map"), this);
    coloredHistogram_->setChecked(settings_.coloredHistogram);
    coloredHistogram_->setToolTip(tr("Each bin of the histogram beside the colour bar in the colour its pixels "
                                     "get on screen; off: one neutral colour"));

    foldPanels_ = new QCheckBox(tr("Start with the panels folded"), this);
    foldPanels_->setChecked(settings_.foldPanels);
    foldPanels_->setToolTip(tr("At start-up, fold every dock area down to its tabs so the image has the room; "
                               "click a tab to unfold its area. Off: panels open as they were left."));

    auto* canvasGroup = new QGroupBox(tr("Canvas"), this);
    auto* canvasLayout = new QVBoxLayout(canvasGroup);
    canvasLayout->addWidget(livePanning_);
    canvasLayout->addWidget(liveHelp);
    canvasLayout->addLayout(backgroundRow);
    canvasLayout->addWidget(backgroundHelp);
    canvasLayout->addWidget(coloredHistogram_);
    canvasLayout->addWidget(foldPanels_);

    // Files dropped on the window (docs/DESIGN.md §8, "Files as targets").
    dropAction_ = new QComboBox(this);
    dropAction_->addItem(tr("Open, replacing the file shown"));
    dropAction_->addItem(tr("Add to targets"));
    dropAction_->setCurrentIndex(settings_.dropAddsTargets ? 1 : 0);
    auto* dropHelp = new QLabel(tr("Opened, the dropped file (several: one mosaic of them) replaces the file "
                                   "the current view shows. Added to targets, each dropped file becomes its own "
                                   "target and what is open stays. Hold Ctrl while dropping to do the other one."),
                                this);
    dropHelp->setWordWrap(true);
    dropHelp->setForegroundRole(QPalette::PlaceholderText);
    auto* filesGroup = new QGroupBox(tr("Files"), this);
    auto* filesLayout = new QVBoxLayout(filesGroup);
    auto* filesForm = new QFormLayout;
    filesForm->addRow(tr("Dropped files:"), dropAction_);
    filesLayout->addLayout(filesForm);
    filesLayout->addWidget(dropHelp);
    // Open files kept for the next read (docs/DESIGN.md, milestone 7).
    openFiles_ = new QSpinBox(this);
    openFiles_->setRange(1, 1000);
    openFiles_->setValue(settings_.openFiles);
    openFiles_->setToolTip(tr("Files stay open after they are read, so switching HDUs or opening the file "
                              "again does not read (or decompress) it again. Beyond this many, the least "
                              "recently used are closed."));
    openFilesMemory_ = new QSpinBox(this);
    openFilesMemory_->setRange(0, 1 << 20);
    openFilesMemory_->setSingleStep(256);
    openFilesMemory_->setSuffix(tr(" MB"));
    openFilesMemory_->setValue(settings_.openFilesMemoryMB);
    openFilesMemory_->setToolTip(tr("What open files may hold in memory: a gzipped FITS file is decompressed "
                                    "whole when opened. Other files are read from disk as needed and hold "
                                    "almost nothing. With 0, only the file read last stays open."));
    auto* keepForm = new QFormLayout;
    keepForm->addRow(tr("Keep open:"), openFiles_);
    keepForm->addRow(tr("Memory for open files:"), openFilesMemory_);
    openFiles_->setSuffix(tr(" files"));
    filesLayout->addLayout(keepForm);
    // Images too large to hold (docs/DESIGN.md, milestone 7, step 4).
    const double memory = static_cast<double>(io::physicalMemory());
    auto share = [memory](double percent) {
        return memory > 0 ? tr(" (%1 here)").arg(QString::fromStdString(
                                io::formatBytes(static_cast<std::size_t>(memory * percent / 100.0))))
                          : QString();
    };
    readInParts_ = new QDoubleSpinBox(this);
    readInParts_->setRange(0.0, 100.0);
    readInParts_->setDecimals(1);
    readInParts_->setSuffix(tr(" % of memory"));
    readInParts_->setValue(settings_.readInPartsPercent);
    readInParts_->setToolTip(tr("An image larger than this is not read into memory: its pixels are read from "
                                "the file as they are shown (FITS, also tile-compressed, and HDF5; not gzipped "
                                "files). 0: always read whole."));
    wholeRead_ = new QDoubleSpinBox(this);
    wholeRead_->setRange(0.1, 100.0);
    wholeRead_->setDecimals(1);
    wholeRead_->setSuffix(tr(" % of memory"));
    wholeRead_->setValue(settings_.wholeReadPercent);
    wholeRead_->setToolTip(tr("Python's data() and Image Math read an image read in parts whole; above this they "
                              "are refused, with a message asking for a region instead."));
    auto* partsLabel = new QLabel(this);
    partsLabel->setForegroundRole(QPalette::PlaceholderText);
    auto updateShares = [this, partsLabel, share] {
        partsLabel->setText(tr("Read in parts above%1; read whole at most%2.")
                                .arg(share(readInParts_->value()), share(wholeRead_->value())));
    };
    connect(readInParts_, &QDoubleSpinBox::valueChanged, this, updateShares);
    connect(wholeRead_, &QDoubleSpinBox::valueChanged, this, updateShares);
    updateShares();
    auto* largeForm = new QFormLayout;
    largeForm->addRow(tr("Read in parts above:"), readInParts_);
    largeForm->addRow(tr("Read whole at most:"), wholeRead_);
    filesLayout->addLayout(largeForm);
    filesLayout->addWidget(partsLabel);

    remoteApi_ = new QCheckBox(tr("Accept connections from Python"), this);
    remoteApi_->setChecked(settings_.remoteApi);
    auto* remoteHelp = new QLabel(tr("Lets scripts and notebooks on this computer show images and read data "
                                     "and regions back (the fvoyager Python package). Only local programs "
                                     "of your user can connect; use an SSH tunnel for other machines."),
                                  this);
    remoteHelp->setWordWrap(true);
    remoteHelp->setForegroundRole(QPalette::PlaceholderText);
    remoteHelp->setContentsMargins(20, 0, 0, 0);

    auto* remoteGroup = new QGroupBox(tr("Remote API"), this);
    auto* remoteLayout = new QVBoxLayout(remoteGroup);
    remoteLayout->addWidget(remoteApi_);
    remoteLayout->addWidget(remoteHelp);

    // Image pyramid memory (docs/DESIGN.md §4).
    auto megabytes = [this](int value) {
        auto* box = new QSpinBox(this);
        box->setRange(16, 1 << 20);
        box->setSingleStep(64);
        box->setSuffix(tr(" MB"));
        box->setValue(value);
        return box;
    };
    pyramidMemory_ = megabytes(settings_.pyramidMemoryMB);
    pyramidMemory_->setToolTip(tr("Zoomed-out copies of the images (all images together). When full, the "
                                  "least recently used tiles are dropped and computed again when needed."));
    colouredTiles_ = megabytes(settings_.colouredTilesMB);
    colouredTiles_->setToolTip(tr("Tiles already coloured with the current levels and colour map (all "
                                  "layers and views together), so panning back does not colour them again."));
    pyramid_ = new QCheckBox(tr("Use the resolution pyramid"), this);
    pyramid_->setChecked(settings_.pyramid);
    auto* pyramidHelp = new QLabel(tr("Zoomed out, images are drawn from averaged smaller copies, and the "
                                      "histograms beside the image read a sample of about 4 million pixels. "
                                      "Turn off to draw and count every pixel: exact, but slow for large "
                                      "images. Memory is only used as needed."),
                                   this);
    pyramidHelp->setWordWrap(true);
    pyramidHelp->setForegroundRole(QPalette::PlaceholderText);

    auto* pyramidGroup = new QGroupBox(tr("Image Pyramid"), this);
    auto* pyramidLayout = new QVBoxLayout(pyramidGroup);
    auto* pyramidForm = new QFormLayout;
    pyramidForm->addRow(tr("Pyramid memory:"), pyramidMemory_);
    pyramidForm->addRow(tr("Coloured tiles:"), colouredTiles_);
    pyramidLayout->addWidget(pyramid_);
    pyramidLayout->addLayout(pyramidForm);
    pyramidMemory_->setEnabled(settings_.pyramid);
    connect(pyramid_, &QCheckBox::toggled, this,
            [this](bool on) { pyramidMemory_->setEnabled(on && !appConfig().overridden("pyramid.memory_mb")); });
    pyramidLayout->addWidget(pyramidHelp);

    // Memory between runs (docs/DESIGN.md §5).
    rememberFiles_ = new QCheckBox(tr("Remember how files were shown"), this);
    rememberFiles_->setChecked(settings_.rememberFiles);
    auto* memoryHelp = new QLabel(tr("Opening a file again shows each HDU or mosaic as you left it: view, "
                                     "levels, colour map, trims, flips and world coordinates. A file that "
                                     "changed since keeps its settings but is fitted anew. Kept on this "
                                     "computer for up to a year (at most 1000 files)."),
                                  this);
    memoryHelp->setWordWrap(true);
    memoryHelp->setForegroundRole(QPalette::PlaceholderText);
    memoryHelp->setContentsMargins(20, 0, 0, 0);
    auto* memoryCount = new QLabel(this);
    const auto showCount = [memoryCount](std::size_t n) {
        memoryCount->setText(tr("%n file(s) remembered", nullptr, static_cast<int>(n)));
    };
    showCount(rememberedFiles);
    auto* forgetAll = new QPushButton(tr("Forget All"), this);
    forgetAll->setEnabled(rememberedFiles > 0);
    connect(forgetAll, &QPushButton::clicked, this, [this, forgetAll, showCount] {
        if (QMessageBox::question(this, tr("Forget All"),
                                  tr("Forget how every file was shown? This cannot be undone.")) != QMessageBox::Yes)
            return;
        emit forgetAllRequested();
        showCount(0);
        forgetAll->setEnabled(false);
    });
    auto* memoryRow = new QHBoxLayout;
    memoryRow->addWidget(memoryCount);
    memoryRow->addStretch(1);
    memoryRow->addWidget(forgetAll);

    auto* memoryGroup = new QGroupBox(tr("Memory"), this);
    auto* memoryLayout = new QVBoxLayout(memoryGroup);
    memoryLayout->addWidget(rememberFiles_);
    memoryLayout->addWidget(memoryHelp);
    memoryLayout->addLayout(memoryRow);

    markOverridden("canvas.live_panning", {livePanning_});
    markOverridden("canvas.background", {backgroundColor_, backgroundColorMap_});
    markOverridden("canvas.background_color", {colorButton_});
    markOverridden("canvas.colored_histogram", {coloredHistogram_});
    markOverridden("panels.start_folded", {foldPanels_});
    markOverridden("files.dropped", {dropAction_});
    markOverridden("files.open", {openFiles_});
    markOverridden("files.memory_mb", {openFilesMemory_});
    markOverridden("files.read_in_parts", {readInParts_});
    markOverridden("files.whole_read_limit", {wholeRead_});
    markOverridden("files.remember_views", {rememberFiles_});
    markOverridden("pyramid.enabled", {pyramid_});
    markOverridden("pyramid.memory_mb", {pyramidMemory_});
    markOverridden("pyramid.colored_tiles_mb", {colouredTiles_});
    markOverridden("remote.enabled", {remoteApi_});

    auto* fileNote = new QLabel(this);
    fileNote->setWordWrap(true);
    fileNote->setForegroundRole(QPalette::PlaceholderText);
    fileNote->setTextInteractionFlags(Qt::TextSelectableByMouse);
    fileNote->setText(tr("Saved in %1. Keys and environment variables: fvoyager --help.")
                          .arg(QString::fromStdString(appConfig().userFile().string())));

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(canvasGroup);
    layout->addWidget(filesGroup);
    layout->addWidget(pyramidGroup);
    layout->addWidget(remoteGroup);
    layout->addWidget(memoryGroup);
    layout->addStretch(1);
    layout->addWidget(fileNote);
    layout->addWidget(buttons);
    // Wrapped help texts need their height at the dialog's width.
    constexpr int width = 460;
    resize(width, layout->hasHeightForWidth() ? layout->totalHeightForWidth(width) : sizeHint().height());
}

AppSettings SettingsDialog::settings() const {
    AppSettings s = settings_;
    s.livePanning = livePanning_->isChecked();
    s.remoteApi = remoteApi_->isChecked();
    s.rememberFiles = rememberFiles_->isChecked();
    s.coloredHistogram = coloredHistogram_->isChecked();
    s.foldPanels = foldPanels_->isChecked();
    s.dropAddsTargets = dropAction_->currentIndex() == 1;
    s.openFiles = openFiles_->value();
    s.openFilesMemoryMB = openFilesMemory_->value();
    s.readInPartsPercent = readInParts_->value();
    s.wholeReadPercent = wholeRead_->value();
    s.pyramid = pyramid_->isChecked();
    s.pyramidMemoryMB = pyramidMemory_->value();
    s.colouredTilesMB = colouredTiles_->value();
    s.background.mode = backgroundColorMap_->isChecked() ? fv::ui::CanvasBackground::Mode::ColorMapLow
                                                         : fv::ui::CanvasBackground::Mode::Color;
    s.background.color = color_;
    return s;
}

void SettingsDialog::markOverridden(const char* key, std::initializer_list<QWidget*> widgets) {
    const fv::config::Config& c = appConfig();
    if (!c.overridden(key)) return;
    const fv::config::Origin& o = c.origin(key);
    QString where;
    switch (o.source) {
    case fv::config::Source::Environment:
        where = tr("the environment variable %1").arg(QString::fromStdString(o.detail));
        break;
    case fv::config::Source::CommandLine:
        where = tr("the command line (%1)").arg(QString::fromStdString(o.detail));
        break;
    default:
        where = tr("the --config file %1").arg(QString::fromStdString(o.file.string()));
        break;
    }
    for (QWidget* w : widgets) {
        w->setEnabled(false);
        w->setToolTip(tr("Set by %1 for this run").arg(where));
    }
}

void SettingsDialog::updateColorButton() {
    QPixmap swatch(28, 14);
    swatch.fill(color_);
    QPainter p(&swatch);
    p.setPen(palette().color(QPalette::Mid));
    p.drawRect(swatch.rect().adjusted(0, 0, -1, -1));
    p.end();
    colorButton_->setIcon(QIcon(swatch));
    colorButton_->setIconSize(swatch.size());
}

} // namespace fv::app
