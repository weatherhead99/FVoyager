#include "SettingsDialog.h"

#include <algorithm>

#include <QButtonGroup>
#include <QCheckBox>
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
#include <QSettings>
#include <QSpinBox>
#include <QVBoxLayout>

namespace fv::app {

namespace {
const QString kLivePanning = QStringLiteral("canvas/livePanning");
const QString kRemoteApi = QStringLiteral("remote/enabled");
const QString kPyramid = QStringLiteral("pyramid/enabled");
const QString kPyramidMemory = QStringLiteral("pyramid/memoryMB");
const QString kColouredTiles = QStringLiteral("pyramid/colouredTilesMB");
const QString kRememberFiles = QStringLiteral("memory/rememberFiles");
const QString kColoredHistogram = QStringLiteral("canvas/coloredHistogram");
const QString kFoldPanels = QStringLiteral("window/foldPanels");
const QString kDropAction = QStringLiteral("files/dropAction");
} // namespace

AppSettings AppSettings::load() {
    const QSettings store;
    AppSettings s;
    s.livePanning = store.value(kLivePanning, s.livePanning).toBool();
    s.remoteApi = store.value(kRemoteApi, s.remoteApi).toBool();
    s.pyramid = store.value(kPyramid, s.pyramid).toBool();
    s.pyramidMemoryMB = std::max(16, store.value(kPyramidMemory, s.pyramidMemoryMB).toInt());
    s.colouredTilesMB = std::max(16, store.value(kColouredTiles, s.colouredTilesMB).toInt());
    s.rememberFiles = store.value(kRememberFiles, s.rememberFiles).toBool();
    s.coloredHistogram = store.value(kColoredHistogram, s.coloredHistogram).toBool();
    s.foldPanels = store.value(kFoldPanels, s.foldPanels).toBool();
    s.dropAddsTargets = store.value(kDropAction, QStringLiteral("open")).toString() == QLatin1String("targets");
    s.background = fv::ui::ImageView::canvasBackground();
    return s;
}

void AppSettings::save() const {
    QSettings store;
    store.setValue(kLivePanning, livePanning);
    store.setValue(kRemoteApi, remoteApi);
    store.setValue(kPyramid, pyramid);
    store.setValue(kPyramidMemory, pyramidMemoryMB);
    store.setValue(kColouredTiles, colouredTilesMB);
    store.setValue(kRememberFiles, rememberFiles);
    store.setValue(kColoredHistogram, coloredHistogram);
    store.setValue(kFoldPanels, foldPanels);
    store.setValue(kDropAction, dropAddsTargets ? QStringLiteral("targets") : QStringLiteral("open"));
    fv::ui::ImageView::setCanvasBackground(background);   // stores it and updates every view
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
    connect(pyramid_, &QCheckBox::toggled, pyramidMemory_, &QWidget::setEnabled);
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
    s.pyramid = pyramid_->isChecked();
    s.pyramidMemoryMB = pyramidMemory_->value();
    s.colouredTilesMB = colouredTiles_->value();
    s.background.mode = backgroundColorMap_->isChecked() ? fv::ui::CanvasBackground::Mode::ColorMapLow
                                                         : fv::ui::CanvasBackground::Mode::Color;
    s.background.color = color_;
    return s;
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
