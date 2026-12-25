#include "SaveProfileDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QSaveFile>
#include <QVBoxLayout>

#include <exception>
#include <system_error>

namespace fv::app {

namespace {

/// "DEIMOS DTU (mine)" -> "deimos-dtu-mine": what profile ids may hold.
QString slug(const QString& name) {
    QString out;
    for (const QChar c : name.toLower()) {
        if (c.isLetterOrNumber() && c.unicode() < 128) out += c;
        else if (c == u'.' || c == u'_' || c == u'-') out += c;
        else if (!out.endsWith(u'-')) out += u'-';
    }
    while (out.endsWith(u'-')) out.chop(1);
    while (out.startsWith(u'-')) out.remove(0, 1);
    return out;
}

bool validId(const QString& id) {
    static const QRegularExpression ok(QStringLiteral("^[A-Za-z0-9._-]+$"));
    return ok.match(id).hasMatch();
}

/// "DTU_DT-SCI_1_flat_0.800.fits" -> "DTU_DT-SCI_*_flat_*.*.fits": digits are
/// what usually changes from file to file.
QString fileGlob(const QString& fileName) {
    QString out = fileName;
    out.replace(QRegularExpression(QStringLiteral("[0-9]+")), QStringLiteral("*"));
    return out;
}

enum MatchKind { MatchBase, MatchKeyword, MatchFile, MatchNone };

} // namespace

SaveProfileDialog::SaveProfileDialog(Input input, QWidget* parent) : QDialog(parent), in_(std::move(input)) {
    setWindowTitle(tr("Save Current Settings as Profile"));
    auto* layout = new QVBoxLayout(this);
    auto* form = new QFormLayout;
    layout->addLayout(form);

    const QString baseName = in_.profile ? QString::fromStdString(in_.profile->name()) : QString();
    name_ = new QLineEdit(in_.profile ? tr("%1 (mine)").arg(baseName) : QFileInfo(in_.fileName).completeBaseName());
    id_ = new QLineEdit(slug(name_->text()));
    id_->setToolTip(tr("The file name in your profile folder; letters, digits, '.', '_' and '-'. "
                       "A shipped profile with the same id is replaced by yours."));
    description_ = new QLineEdit;
    form->addRow(tr("&Name:"), name_);
    form->addRow(tr("&Id:"), id_);
    form->addRow(tr("&Description:"), description_);

    match_ = new QComboBox;
    if (in_.profile && !in_.profile->part(QStringLiteral("match")).isEmpty())
        match_->addItem(tr("Same files as %1").arg(baseName), static_cast<int>(MatchBase));
    for (std::size_t i = 0; i < in_.keywords.size(); ++i)
        match_->addItem(tr("Header %1 = \"%2\"").arg(in_.keywords[i].first, in_.keywords[i].second),
                        QVariant::fromValue(static_cast<int>(MatchKeyword + 16 * static_cast<int>(i))));
    match_->addItem(tr("File name like \"%1\"").arg(fileGlob(in_.fileName)), static_cast<int>(MatchFile));
    match_->addItem(tr("None: only chosen by hand"), static_cast<int>(MatchNone));
    form->addRow(tr("&Used for:"), match_);

    auto* include = new QVBoxLayout;
    const auto box = [&](const QString& text, bool available, const QString& why) {
        auto* b = new QCheckBox(text);
        b->setChecked(available);
        b->setEnabled(available);
        if (!available) b->setToolTip(why);
        include->addWidget(b);
        return b;
    };
    const bool hasLayout = in_.profile && fv::ProfileLayout::hasLayout(*in_.profile);
    base_ = box(in_.profile ? tr("Layout, detector types and grouping of %1").arg(baseName) : tr("Layout"), hasLayout,
                tr("No profile with a layout is in use: the file gets a sketch of [layout] to fill in"));
    const auto part = [&](auto set) {
        fv::ViewRecord r;
        set(r);
        return !fv::ProfileDefaults::toJson(r).isEmpty();
    };
    trims_ = box(tr("Trims (Show Only, Trim Off)"), part([&](fv::ViewRecord& r) { r.settings.trims = in_.record.settings.trims; }),
                 tr("No trims are set"));
    turns_ = box(tr("Layer turns and flips"), part([&](fv::ViewRecord& r) { r.settings.turns = in_.record.settings.turns; }),
                 tr("No layer is turned or flipped"));
    hidden_ = box(tr("Hidden layers"), part([&](fv::ViewRecord& r) { r.visible = in_.record.visible; }),
                  tr("No layer is hidden"));
    world_ = box(tr("World coordinates set by hand"), in_.world.has_value(),
                 tr("Only a map set by hand on the mosaic (Image ▸ World Coordinates…) is saved"));
    form->addRow(tr("Include:"), include);

    preview_ = new QPlainTextEdit;
    preview_->setReadOnly(true);
    preview_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    preview_->setMinimumSize(520, 260);
    layout->addWidget(new QLabel(tr("It will write:")));
    layout->addWidget(preview_, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &SaveProfileDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &SaveProfileDialog::reject);
    layout->addWidget(buttons);

    connect(name_, &QLineEdit::textChanged, this, [this](const QString& name) {
        if (!idEdited_) id_->setText(slug(name));
        updatePreview();
    });
    connect(id_, &QLineEdit::textEdited, this, [this] { idEdited_ = true; });
    connect(id_, &QLineEdit::textChanged, this, &SaveProfileDialog::updatePreview);
    connect(description_, &QLineEdit::textChanged, this, &SaveProfileDialog::updatePreview);
    connect(match_, &QComboBox::currentIndexChanged, this, &SaveProfileDialog::updatePreview);
    for (QCheckBox* b : {base_, trims_, turns_, hidden_, world_})
        connect(b, &QCheckBox::toggled, this, &SaveProfileDialog::updatePreview);
    updatePreview();
}

fv::ProfileDraft SaveProfileDialog::draft() const {
    fv::ProfileDraft d;
    d.id = id_->text().trimmed().toStdString();
    d.name = name_->text().trimmed().toStdString();
    d.description = description_->text().trimmed().toStdString();
    const int kind = match_->currentData().toInt();
    if (kind == MatchBase && in_.profile) {
        d.match = in_.profile->part(QStringLiteral("match"));
    } else if (kind % 16 == MatchKeyword && kind / 16 < static_cast<int>(in_.keywords.size())) {
        const auto& [keyword, value] = in_.keywords[static_cast<std::size_t>(kind / 16)];
        d.match.insert(QStringLiteral("header"), QJsonObject{{keyword, value}});
    } else if (kind == MatchFile) {
        d.match.insert(QStringLiteral("file"), fileGlob(in_.fileName));
    }
    if (base_->isChecked()) d.base = in_.profile;
    fv::ViewRecord r;
    if (trims_->isChecked()) r.settings.trims = in_.record.settings.trims;
    if (turns_->isChecked()) r.settings.turns = in_.record.settings.turns;
    if (hidden_->isChecked()) r.visible = in_.record.visible;
    d.defaults = r;
    if (world_->isChecked()) d.world = in_.world;
    return d;
}

QString SaveProfileDialog::text() const {
    const fv::ProfileDraft d = draft();
    QString out = tr("# Saved by FVoyager from %1. The manual's \"Instrument profiles\" page describes each part.\n")
                      .arg(in_.fileName);
    out += QString::fromStdString(fv::Profile::toToml(fv::draftProfile(d)));
    if (!d.base) {
        out += tr("\n# [layout] says which HDU is which detector and where each goes; without it,\n"
                  "# mosaics are laid out by DETSEC or side by side. This file's image HDUs:\n");
        for (const QString& line : in_.hdus) out += QStringLiteral("#   ") + line + u'\n';
    }
    return out;
}

void SaveProfileDialog::updatePreview() {
    try {
        preview_->setPlainText(text());
    } catch (const std::exception& e) {
        preview_->setPlainText(tr("Cannot write it: %1").arg(QString::fromLocal8Bit(e.what())));
    }
}

void SaveProfileDialog::accept() {
    const QString id = id_->text().trimmed();
    if (!validId(id)) {
        QMessageBox::warning(this, windowTitle(), tr("The id must be letters, digits, '.', '_' or '-'."));
        return;
    }
    QString content;
    try {
        content = text();
        // Read back what will be written, as the profile library will.
        const fv::Profile profile = fv::Profile::parse(content.toStdString(), id.toStdString());
        (void)fv::ProfileSections::of(profile);
        (void)fv::ProfileDefaults::of(profile);
        (void)fv::profileWorld(profile);
    } catch (const std::exception& e) {
        QMessageBox::warning(this, windowTitle(), tr("The profile would not read back: %1").arg(QString::fromLocal8Bit(e.what())));
        return;
    }
    std::error_code error;
    std::filesystem::create_directories(in_.folder, error);
    const std::filesystem::path file = in_.folder / (id.toStdString() + ".toml");
    const QString path = QFile::decodeName(QByteArray::fromStdString(file.string()));
    if (QFileInfo::exists(path) &&
        QMessageBox::question(this, windowTitle(), tr("%1 already exists. Replace it?").arg(path)) != QMessageBox::Yes)
        return;
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text) || out.write(content.toUtf8()) < 0 || !out.commit()) {
        QMessageBox::warning(this, windowTitle(), tr("Could not write %1: %2").arg(path, out.errorString()));
        return;
    }
    savedId_ = id.toStdString();
    QDialog::accept();
}

} // namespace fv::app
