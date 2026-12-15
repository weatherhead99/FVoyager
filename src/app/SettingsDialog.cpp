#include "SettingsDialog.h"

#include <QCheckBox>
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
    return s;
}

void AppSettings::save() const {
    QSettings store;
    store.setValue(kLivePanning, livePanning);
    store.setValue(kRemoteApi, remoteApi);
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

    auto* canvasGroup = new QGroupBox(tr("Canvas"), this);
    auto* canvasLayout = new QVBoxLayout(canvasGroup);
    canvasLayout->addWidget(livePanning_);
    canvasLayout->addWidget(liveHelp);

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
    return s;
}

} // namespace fv::app
