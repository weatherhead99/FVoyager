#include "SettingsDialog.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QColorDialog>
#include <QHBoxLayout>
#include <QPainter>
#include <QPixmap>
#include <QRadioButton>
#include <QToolButton>
#include <QDialogButtonBox>
#include <QGroupBox>
#include <QLabel>
#include <QSettings>
#include <QVBoxLayout>

namespace fv::app {

namespace {
const QString kLivePanning = QStringLiteral("canvas/livePanning");
const QString kRemoteApi = QStringLiteral("remote/enabled");
} // namespace

AppSettings AppSettings::load() {
    const QSettings store;
    AppSettings s;
    s.livePanning = store.value(kLivePanning, s.livePanning).toBool();
    s.remoteApi = store.value(kRemoteApi, s.remoteApi).toBool();
    s.background = fv::ui::ImageView::canvasBackground();
    return s;
}

void AppSettings::save() const {
    QSettings store;
    store.setValue(kLivePanning, livePanning);
    store.setValue(kRemoteApi, remoteApi);
    fv::ui::ImageView::setCanvasBackground(background);   // stores it and updates every view
}

SettingsDialog::SettingsDialog(const AppSettings& settings, QWidget* parent)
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

    auto* canvasGroup = new QGroupBox(tr("Canvas"), this);
    auto* canvasLayout = new QVBoxLayout(canvasGroup);
    canvasLayout->addWidget(livePanning_);
    canvasLayout->addWidget(liveHelp);
    canvasLayout->addLayout(backgroundRow);
    canvasLayout->addWidget(backgroundHelp);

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

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(canvasGroup);
    layout->addWidget(remoteGroup);
    layout->addStretch(1);
    layout->addWidget(buttons);
    resize(420, sizeHint().height());
}

AppSettings SettingsDialog::settings() const {
    AppSettings s = settings_;
    s.livePanning = livePanning_->isChecked();
    s.remoteApi = remoteApi_->isChecked();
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
