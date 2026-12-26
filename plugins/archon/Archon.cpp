#include "Archon.h"

#include "fv/core/Frame.h"
#include "fv/core/Geometry.h"
#include "fv/core/ImagePlane.h"
#include "fv/core/Metadata.h"
#include "fv/core/Region.h"
#include "fv/core/remote/RemoteApi.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QAction>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <cstdint>
#include <set>
#include <stdexcept>

namespace fv::plugins::archon {

namespace {

using fv::remote::RemoteError;


const char* frameModeName(FrameMode mode) {
    switch (mode) {
    case FrameMode::Top: return "top";
    case FrameMode::Bottom: return "bottom";
    case FrameMode::Split: return "split";
    }
    return "";
}

QString blockSection(const TapBlock& b) {
    return QStringLiteral("[%1:%2,%3:%4]").arg(b.x0 + 1).arg(b.x0 + b.width).arg(b.y0 + 1).arg(b.y0 + b.height);
}

/// 16 or 32 for unsigned 16- and 32-bit images (what the Archon GUI
/// writes), else 0.
int archonBits(const dip::DataType& type) {
    if (type == dip::DT_UINT16) return 16;
    if (type == dip::DT_UINT32) return 32;
    return 0;
}

/// One tap's pixels in readout order, as a new image: the frame's own type,
/// or float32 in 16-bit units for HDR words.
dip::Image extractTap(const fv::PlaneView& view, const TapBlock& block, bool hdr) {
    const auto w = static_cast<dip::uint>(block.width);
    const auto h = static_cast<dip::uint>(block.height);
    const auto run = [&]<typename In, typename Out>(dip::DataType outType, auto convert) {
        dip::Image image({w, h}, 1, outType);
        if (image.Stride(0) != 1 || image.Stride(1) != static_cast<dip::sint>(w))
            throw std::runtime_error("unexpected image strides");
        extractBlock(static_cast<const In*>(view.data), view.strideX, view.strideY, block,
                     static_cast<Out*>(image.Origin()), convert);
        return image;
    };
    const auto same = [](auto v) { return v; };
    const dip::DataType t = view.type;
    if (t == dip::DT_UINT32 && hdr)
        return run.operator()<std::uint32_t, float>(dip::DT_SFLOAT,
                                                    [](std::uint32_t v) { return static_cast<float>(hdrValue(v)); });
    if (t == dip::DT_UINT16) return run.operator()<std::uint16_t, std::uint16_t>(t, same);
    if (t == dip::DT_UINT32) return run.operator()<std::uint32_t, std::uint32_t>(t, same);
    if (t == dip::DT_SINT16) return run.operator()<std::int16_t, std::int16_t>(t, same);
    if (t == dip::DT_SINT32) return run.operator()<std::int32_t, std::int32_t>(t, same);
    if (t == dip::DT_UINT8) return run.operator()<std::uint8_t, std::uint8_t>(t, same);
    if (t == dip::DT_SFLOAT) return run.operator()<float, float>(t, same);
    if (t == dip::DT_DFLOAT) return run.operator()<double, double>(t, same);
    throw std::runtime_error(std::string("pixel type ") + t.Name() + " is not supported");
}

/// One outline per tap: the colour and style tell them from header and
/// CCD Regions sections.
fv::Region tapRegion(const std::string& name, long long width, long long height, const std::string& description) {
    fv::Region r = fv::Region::pixelRect(name, 0, width - 1, 0, height - 1);
    r.source = "archon";
    r.description = description;
    r.style.color = {255, 230, 0, 255};
    r.style.line = fv::LineStyle::DashDot;
    return r;
}

QString regionsKey(const std::vector<fv::Region>& regions) {
    QString key;
    for (const fv::Region& r : regions)
        key += QStringLiteral("%1|%2|%3|%4|%5|%6;")
                   .arg(QString::fromStdString(r.name))
                   .arg(r.layer)
                   .arg(r.xMin)
                   .arg(r.xMax)
                   .arg(r.yMin)
                   .arg(r.yMax);
    return key;
}

} // namespace

Panel::Panel(fv::ui::PluginHost& host, fv::ui::PluginSettings settings, fv::ui::PluginMemory memory, QWidget* parent)
    : QWidget(parent), host_(host), store_(std::move(settings)), memory_(std::move(memory)) {
    auto* open = new QPushButton(tr("Open .acf…"));
    open->setToolTip(tr("Read the Archon configuration the frame was taken with"));
    auto* paste = new QPushButton(tr("Paste…"));
    paste->setToolTip(tr("Paste configuration text: a whole .acf, or its [CONFIG] lines"));
    originLabel_ = new QLabel;
    originLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    summary_ = new QLabel;
    summary_->setWordWrap(true);

    table_ = new QTableWidget(0, 5);
    table_->setHorizontalHeaderLabels({tr("Tap"), tr("Reads"), tr("Gain"), tr("Offset"), tr("In the frame")});
    table_->horizontalHeader()->setStretchLastSection(true);
    table_->verticalHeader()->setDefaultSectionSize(table_->fontMetrics().height() + 4);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionMode(QAbstractItemView::NoSelection);
    table_->setToolTip(tr("The taps in TAPLINE order: which way each line is read, the digital gain and offset the "
                          "Archon applied, and the tap's block in the frame (FITS section)"));

    readoutOrderBox_ = new QCheckBox(tr("Flip taps to readout order"));
    readoutOrderBox_->setToolTip(
        tr("Off: every tap is shown where it is in the frame, so the detectors look as recorded.\n"
           "On: every tap is flipped so the first pixel read is at the lower left of its block\n"
           "(upper left with Archon GUI orientation).\n"
           "Either way each tap's own pixels start with the first pixel read: in CCD Regions,\n"
           "use the readout corner Bottom left for all of them."));
    archonOrientationBox_ = new QCheckBox(tr("Archon GUI orientation"));
    archonOrientationBox_->setToolTip(
        tr("Off: the split result is shown like the frame in ds9 or ginga: FITS row 1, the first line\n"
           "of the Archon's buffer, at the bottom.\n"
           "On: it is turned upside down to look as the Archon GUI shows it: the buffer's first line\n"
           "at the top. Only the view changes: each tap's pixels and header stay the same."));
    hdrBox_ = new QCheckBox(tr("Rescale HDR to 16-bit units (float32)"));
    hdrBox_->setToolTip(tr("SAMPLEMODE = 1: each 32-bit pixel holds a 16-bit value and a 16-bit fraction;\n"
                           "dividing by 65536 gives the value in 16-bit units with its fraction"));
    regionsBox_ = new QCheckBox(tr("Show taps as regions"));
    regionsBox_->setToolTip(tr("Outline every tap: on the split result each layer, on an unsplit frame the\n"
                               "configuration fits each tap's block (Regions dock: \"Show Only\" a tap)"));
    autoSplitBox_ = new QCheckBox(tr("Split again"));
    autoSplitBox_->setToolTip(tr("When a file is opened again, split each frame that was split before, with the\n"
                                 "configuration and options used then (remembered with the file)"));
    splitButton_ = new QPushButton(tr("Split Image"));
    splitButton_->setToolTip(tr("Make the target \"archon\" with one layer per tap from the image shown"));
    info_ = new QLabel;
    info_->setWordWrap(true);
    info_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    auto* top = new QHBoxLayout;
    top->addWidget(open);
    top->addWidget(paste);
    top->addWidget(originLabel_, 1);
    auto* options = new QHBoxLayout;
    options->addWidget(readoutOrderBox_);
    options->addWidget(archonOrientationBox_);
    options->addWidget(hdrBox_);
    options->addWidget(regionsBox_);
    options->addWidget(autoSplitBox_);
    options->addStretch(1);
    options->addWidget(splitButton_);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addLayout(top);
    layout->addWidget(summary_);
    layout->addWidget(table_, 1);
    layout->addLayout(options);
    layout->addWidget(info_);

    load();
    updateControls();

    connect(open, &QPushButton::clicked, this, &Panel::chooseFile);
    connect(paste, &QPushButton::clicked, this, &Panel::pasteConfig);
    connect(splitButton_, &QPushButton::clicked, this, &Panel::splitClicked);
    connect(readoutOrderBox_, &QCheckBox::toggled, this, &Panel::optionsChanged);
    connect(archonOrientationBox_, &QCheckBox::toggled, this, &Panel::optionsChanged);
    connect(hdrBox_, &QCheckBox::toggled, this, &Panel::optionsChanged);
    connect(regionsBox_, &QCheckBox::toggled, this, [this](bool on) {
        regions_ = on;
        save();
        updateRegions();
    });
    connect(autoSplitBox_, &QCheckBox::toggled, this, [this](bool on) {
        autoSplit_ = on;
        save();
    });
    connect(&host_, &fv::ui::PluginHost::dataChanged, this, &Panel::updateRegions);
    connect(&host_, &fv::ui::PluginHost::fileChanged, this, [this] { recalled_.clear(); });
    connect(&host_, &fv::ui::PluginHost::shownEntryChanged, this, &Panel::recall);
    updateRegions();
}

QJsonObject Panel::splitJson() const {
    return {{"config", configText_},
            {"origin", origin_},
            {"readoutOrder", readoutOrder_},
            {"archonOrientation", archonOrientation_},
            {"hdr", hdr_}};
}

void Panel::recall() {
    const QString entry = memory_.entry();
    if (!autoSplit_ || entry.isEmpty() || entry.contains(QLatin1Char('/')) || recalled_.contains(entry)) return;
    recalled_.insert(entry);   // once per file opening: going back to the frame shows the frame
    const QJsonObject last =
        memory_.value(QStringLiteral("splits"), fv::ui::PluginMemory::Scope::File).toObject().value(entry).toObject();
    if (last.isEmpty()) return;
    // After the window has finished showing the entry: splitting shows another image.
    QTimer::singleShot(0, this, [this, entry, last] {
        if (memory_.entry() != entry) return;   // moved on meanwhile
        try {
            const QString text = last.value(QStringLiteral("config")).toString();
            if (text != configText_) setConfigText(text, last.value(QStringLiteral("origin")).toString());
            readoutOrder_ = last.value(QStringLiteral("readoutOrder")).toBool(readoutOrder_);
            archonOrientation_ = last.value(QStringLiteral("archonOrientation")).toBool(archonOrientation_);
            hdr_ = last.value(QStringLiteral("hdr")).toBool(hdr_);
            save();
            split();
            status_ = tr("Split again, as when this frame was last shown. ") + status_;
        } catch (const std::exception& e) {
            status_ = tr("Not split again: %1").arg(QString::fromStdString(e.what()));
        }
        updateControls();
    });
}

void Panel::updateRegions() {
    std::vector<fv::Region> regions;
    const fv::Frame& frame = host_.frame();
    if (regions_ && host_.displayName() == kTarget && frame.layers().size() > 1) {
        // The split result: each layer is a tap, wherever it was placed or turned.
        for (std::size_t i = 0; i < frame.layers().size(); ++i) {
            const fv::Layer& layer = frame.layers()[i];
            const fv::MetadataRecord* block = layer.metadata().find("TAPBLOCK");
            fv::Region r = tapRegion(layer.name, static_cast<long long>(layer.width()),
                                     static_cast<long long>(layer.height()), block ? block->value : std::string());
            r.layer = static_cast<int>(i);
            regions.push_back(fv::transformed(std::move(r), layer.toFrame));
        }
    } else if (regions_ && config_ && frame.layers().size() == 1) {
        // An unsplit frame of the configuration's size: each tap's block.
        const fv::Layer& layer = frame.layers().front();
        const FrameLayout layout = frameLayout(*config_);
        if (layer.width() == static_cast<std::size_t>(layout.width) &&
            layer.height() == static_cast<std::size_t>(layout.height)) {
            for (const TapBlock& b : layout.blocks) {
                fv::Region r = tapRegion(config_->taps[b.tap].name, b.width, b.height, blockSection(b).toStdString());
                regions.push_back(fv::transformed(std::move(r), layer.toFrame * fv::Affine2D::translation(
                                                                    static_cast<double>(b.x0), static_cast<double>(b.y0))));
            }
        }
    }
    const QString key = regionsKey(regions);
    if (key == sentRegions_) return;
    sentRegions_ = key;
    host_.setPluginRegions(kOwner, std::move(regions));
}

void Panel::loadFile(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error(file.errorString().toStdString());
    setConfigText(QString::fromUtf8(file.readAll()), QFileInfo(path).absoluteFilePath());
}

void Panel::setConfigText(const QString& text, const QString& origin) {
    ArchonConfig config = readConfig(parseAcf(text.toStdString()));   // throws: nothing changes
    configText_ = text;
    origin_ = origin;
    config_ = std::move(config);
    status_.clear();
    save();
    updateControls();
    updateRegions();
}

void Panel::chooseFile() {
    const QString dir = QFileInfo(store_.value(QStringLiteral("lastDir")).toString()).absolutePath();
    const QString path = QFileDialog::getOpenFileName(this, tr("Open Archon Configuration"), dir,
                                                      tr("Archon configurations (*.acf);;All files (*)"));
    if (path.isEmpty()) return;
    store_.setValue(QStringLiteral("lastDir"), path);
    try {
        loadFile(path);
    } catch (const std::exception& e) {
        QMessageBox::warning(this, tr("Archon configuration"),
                             tr("Could not use %1:\n%2").arg(QFileInfo(path).fileName(), QString::fromStdString(e.what())));
    }
}

void Panel::pasteConfig() {
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Paste Archon Configuration"));
    auto* edit = new QPlainTextEdit(&dialog);
    edit->setPlaceholderText(tr("A whole .acf file, or the [CONFIG] lines with TAPLINES, TAPLINEn, PIXELCOUNT, "
                                "LINECOUNT, FRAMEMODE and SAMPLEMODE"));
    edit->setLineWrapMode(QPlainTextEdit::NoWrap);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    auto* layout = new QVBoxLayout(&dialog);
    layout->addWidget(edit);
    layout->addWidget(buttons);
    dialog.resize(600, 400);
    while (dialog.exec() == QDialog::Accepted) {
        try {
            setConfigText(edit->toPlainText(), tr("pasted"));
            return;
        } catch (const std::exception& e) {
            QMessageBox::warning(this, tr("Archon configuration"), QString::fromStdString(e.what()));
        }
    }
}

void Panel::split(bool resetView) {
    if (!config_) throw std::runtime_error("no Archon configuration: open an .acf or paste one");

    // The image shown, unless it is our own result: then the frame split last.
    const fv::Frame& frame = host_.frame();
    std::shared_ptr<fv::ImageDocument> source;
    std::size_t plane = 0;
    if (host_.displayName() == kTarget && source_) {
        source = source_;
        plane = sourcePlane_;
    } else if (frame.layers().size() == 1 && frame.layers().front().document) {
        source = frame.layers().front().document;
        plane = host_.plane();
    } else {
        throw std::runtime_error("show the Archon frame on its own (one image, not a mosaic)");
    }

    const fv::PlaneView view = fv::planeView(*source, plane);
    const FrameLayout layout = frameLayout(*config_);
    const std::vector<std::string> problems =
        checkFrame(*config_, layout, static_cast<long long>(view.width), static_cast<long long>(view.height), archonBits(view.type));
    if (view.width != static_cast<std::size_t>(layout.width) || view.height != static_cast<std::size_t>(layout.height))
        throw std::runtime_error(problems.front() + "; is this the configuration the frame was taken with?");
    const bool hdr = hdr_ && config_->hdr && view.type == dip::DT_UINT32;

    fv::remote::ShowCommand command;
    command.target = kTarget.toStdString();
    command.layout = "explicit";
    command.resetView = resetView;
    command.resetLevels = resetView;
    std::set<std::string> names;
    for (const TapBlock& block : layout.blocks) {
        const Tap& tap = config_->taps[block.tap];
        fv::remote::LayerData layer;
        layer.name = names.count(tap.name) ? tap.name + "#" + std::to_string(block.tap) : tap.name;
        names.insert(layer.name);
        layer.image = extractTap(view, block, hdr);
        BlockPlacement p = placement(block, readoutOrder_);
        if (archonOrientation_) p = flipFrameY(p, layout.height);
        layer.toFrame = fv::Affine2D{p.a, 0.0, 0.0, p.d, p.tx, p.ty};
        layer.scan = fv::ScanOrder{};   // extractTap: the first pixel read is (0, 0), lines along x
        fv::Metadata& m = layer.metadata;
        m.append({"ARCHTAP", tap.name, "Archon tap (TAPLINE" + std::to_string(block.tap) + ")"});
        m.append({"TAPINDEX", std::to_string(block.tap), "index in the configuration's tap list"});
        m.append({"TAPGAIN", QString::number(tap.gain, 'g', 10).toStdString(), "digital gain applied by the Archon"});
        m.append({"TAPOFFS", std::to_string(tap.offset), "digital offset added by the Archon"});
        m.append({"TAPBLOCK", blockSection(block).toStdString(), "the tap's pixels in the frame (FITS section)"});
        m.append({"TAPFLIPX", block.flipX ? "T" : "F", "lines run right to left in the frame"});
        m.append({"TAPFLIPY", block.flipY ? "T" : "F", "the first line is the block's last FITS row"});
        m.append({"ARCHHDR", hdr ? "T" : "F", "HDR words rescaled to 16-bit units"});
        m.append({"ARCHSRC", source->displayName(), "the frame the tap was split from"});
        command.layers.push_back(std::move(layer));
    }
    // The frame's entry of the open file (also while our result is shown), if any.
    const QString entry = memory_.entry().section(QLatin1Char('/'), 0, 0);
    // throws RemoteError for bad data; the result's memory goes with the frame's
    host_.showTarget(std::move(command), fv::ui::PluginHost::TargetMemory::OfShown);
    if (!entry.isEmpty()) {   // split again when the file is opened again
        QJsonObject splits = memory_.value(QStringLiteral("splits"), fv::ui::PluginMemory::Scope::File).toObject();
        splits[entry] = splitJson();
        memory_.setValue(QStringLiteral("splits"), splits, fv::ui::PluginMemory::Scope::File);
    }

    source_ = source;
    sourcePlane_ = plane;
    sourceName_ = QString::fromStdString(source->displayName());
    status_ = tr("Split %1 into %2 taps%3%4%5.")
                  .arg(sourceName_)
                  .arg(layout.blocks.size())
                  .arg(hdr ? tr(", HDR rescaled to 16-bit units") : QString())
                  .arg(readoutOrder_ ? tr(", flipped to readout order") : QString())
                  .arg(archonOrientation_ ? tr(", shown as in the Archon GUI") : QString());
    for (const std::string& p : problems) status_ += tr(" Note: %1.").arg(QString::fromStdString(p));
    if (config_->hdr && hdr_ && !hdr) status_ += tr(" Not rescaled: the frame is not 32-bit unsigned.");
    updateControls();
}

void Panel::splitClicked() {
    try {
        split();
    } catch (const std::exception& e) {
        status_ = tr("Not split: %1").arg(QString::fromStdString(e.what()));
        updateControls();
    }
}

void Panel::optionsChanged() {
    readoutOrder_ = readoutOrderBox_->isChecked();
    archonOrientation_ = archonOrientationBox_->isChecked();
    hdr_ = hdrBox_->isChecked();
    save();
    // Redo a split that is still around, keeping the view.
    if (source_ && host_.hasTarget(kTarget)) splitClicked();
    else updateControls();
}

void Panel::updateControls() {
    {
        const QSignalBlocker b1(readoutOrderBox_), b2(hdrBox_), b3(regionsBox_), b4(archonOrientationBox_);
        readoutOrderBox_->setChecked(readoutOrder_);
        archonOrientationBox_->setChecked(archonOrientation_);
        hdrBox_->setChecked(hdr_);
        regionsBox_->setChecked(regions_);
        const QSignalBlocker b5(autoSplitBox_);
        autoSplitBox_->setChecked(autoSplit_);
    }
    hdrBox_->setEnabled(config_ && config_->hdr);
    splitButton_->setEnabled(config_.has_value());
    originLabel_->setText(config_ ? origin_ : tr("No configuration"));
    originLabel_->setToolTip(origin_);

    table_->setRowCount(0);
    if (!config_) {
        summary_->setText(tr("Open the .acf the frame was taken with, or paste its [CONFIG] section."));
        info_->setText(status_);
        return;
    }
    const FrameLayout layout = frameLayout(*config_);
    summary_->setText(tr("%1 taps of %2 × %3 pixels, %4 mode, %5 → frames of %6 × %7.")
                          .arg(config_->taps.size())
                          .arg(config_->pixelCount)
                          .arg(config_->lineCount)
                          .arg(QString::fromLatin1(frameModeName(config_->frameMode)))
                          .arg(config_->hdr ? tr("HDR (32-bit)") : tr("16-bit"))
                          .arg(layout.width)
                          .arg(layout.height));
    table_->setRowCount(static_cast<int>(layout.blocks.size()));
    for (const TapBlock& b : layout.blocks) {
        const Tap& tap = config_->taps[b.tap];
        const int row = static_cast<int>(b.tap);
        table_->setItem(row, 0, new QTableWidgetItem(QString::fromStdString(tap.name)));
        table_->setItem(row, 1, new QTableWidgetItem(tap.rightToLeft ? tr("right to left") : tr("left to right")));
        table_->setItem(row, 2, new QTableWidgetItem(QString::number(tap.gain, 'g', 6)));
        table_->setItem(row, 3, new QTableWidgetItem(QString::number(tap.offset)));
        table_->setItem(row, 4, new QTableWidgetItem(blockSection(b) + (b.flipY ? tr(", from the last row") : QString())));
    }
    table_->resizeColumnsToContents();
    info_->setText(status_);
}

void Panel::save() const {
    const fv::ui::PluginSettings& s = store_;
    s.setValue("config", configText_);
    s.setValue("origin", origin_);
    s.setValue("readoutOrder", readoutOrder_);
    s.setValue("archonOrientation", archonOrientation_);
    s.setValue("hdr", hdr_);
    s.setValue("regions", regions_);
    s.setValue("autoSplit", autoSplit_);
}

void Panel::load() {
    const fv::ui::PluginSettings& s = store_;
    readoutOrder_ = s.value("readoutOrder", false).toBool();
    archonOrientation_ = s.value("archonOrientation", false).toBool();
    hdr_ = s.value("hdr", true).toBool();
    regions_ = s.value("regions", false).toBool();
    autoSplit_ = s.value("autoSplit", true).toBool();
    const QString text = s.value("config").toString();
    if (text.isEmpty()) return;
    try {
        config_ = readConfig(parseAcf(text.toStdString()));
        configText_ = text;
        origin_ = s.value("origin").toString();
    } catch (const std::exception&) {
        // A configuration that no longer parses is forgotten.
    }
}

void Panel::applyJson(const QJsonObject& p) {
    const auto bad = [](const QString& why) { throw RemoteError(RemoteError::Code::BadRequest, ("archon: " + why).toStdString()); };
    if (p.contains("acf") && p.contains("config")) bad(tr("give 'acf' (a path) or 'config' (text), not both"));
    for (auto it = p.begin(); it != p.end(); ++it) {
        const QString& key = it.key();
        const bool flag = key == "readout_order" || key == "archon_orientation" || key == "hdr" || key == "regions";
        if (key != "acf" && key != "config" && !flag) bad(tr("unknown setting '%1'").arg(key));
        if ((key == "acf" || key == "config") && !it.value().isString()) bad(tr("'%1' must be a string").arg(key));
        if (flag && !it.value().isBool()) bad(tr("'%1' must be true or false").arg(key));
    }
    try {
        if (p.contains("acf")) loadFile(p["acf"].toString());
        if (p.contains("config")) setConfigText(p["config"].toString(), tr("from Python"));
    } catch (const std::exception& e) {
        bad(QString::fromStdString(e.what()));
    }
    if (p.contains("readout_order")) readoutOrder_ = p["readout_order"].toBool();
    if (p.contains("archon_orientation")) archonOrientation_ = p["archon_orientation"].toBool();
    if (p.contains("hdr")) hdr_ = p["hdr"].toBool();
    if (p.contains("regions")) regions_ = p["regions"].toBool();
    save();
    if ((p.contains("readout_order") || p.contains("archon_orientation") || p.contains("hdr")) && source_ && host_.hasTarget(kTarget)) {
        try {
            split(/*resetView=*/false);
        } catch (const std::exception& e) {
            status_ = tr("Not split: %1").arg(QString::fromStdString(e.what()));
        }
    }
    updateControls();
    updateRegions();
}

QJsonObject Panel::stateJson() const {
    QJsonObject out{{"origin", origin_}, {"readout_order", readoutOrder_},
                    {"archon_orientation", archonOrientation_}, {"hdr", hdr_}, {"regions", regions_},
                    {"status", status_},
                    {"source", sourceName_}, {"target", kTarget}};
    if (!config_) return out;
    const FrameLayout layout = frameLayout(*config_);
    QJsonArray taps;
    for (const TapBlock& b : layout.blocks) {
        const Tap& tap = config_->taps[b.tap];
        taps.append(QJsonObject{{"name", QString::fromStdString(tap.name)},
                                {"adm", tap.adm},
                                {"channel", tap.channel},
                                {"right_to_left", tap.rightToLeft},
                                {"gain", tap.gain},
                                {"offset", tap.offset},
                                {"x0", b.x0},
                                {"y0", b.y0},
                                {"width", b.width},
                                {"height", b.height},
                                {"flip_x", b.flipX},
                                {"flip_y", b.flipY},
                                {"section", blockSection(b)}});
    }
    out["config"] = QJsonObject{{"pixel_count", config_->pixelCount},
                                {"line_count", config_->lineCount},
                                {"frame_mode", QString::fromLatin1(frameModeName(config_->frameMode))},
                                {"sample_mode", config_->hdr ? 1 : 0},
                                {"frame_width", layout.width},
                                {"frame_height", layout.height}};
    out["taps"] = taps;
    return out;
}

void Plugin::initialize(fv::ui::PluginHost& host) {
    panel_ = new Panel(host, host.settings(*this), host.memory(*this));
    QDockWidget* dock = host.addDock(panel_, tr("Archon"), QStringLiteral("archonDock"), ui::PanelGroup::Devices);
    QAction* action = dock->toggleViewAction();
    action->setText(tr("&Archon Taps"));
    action->setToolTip(tr("Split an Archon frame into one layer per tap, from the controller's configuration"));
    host.addToolAction(action);

    const auto reply = [this] {
        fv::remote::PluginResult out;
        out.json = QJsonDocument(panel_->stateJson()).toJson(QJsonDocument::Compact).toStdString();
        return out;
    };
    // Python: viewer.archon() -> the configuration, its taps and the options.
    host.addRemoteMethod(kOwner, "get", [reply](const QJsonObject&) { return reply(); });
    // Python: viewer.archon(acf=path | config=text, readout_order=..., archon_orientation=..., hdr=...,
    // regions=...).
    host.addRemoteMethod(kOwner, "set", [this, reply](const QJsonObject& params) {
        panel_->applyJson(params);
        return reply();
    });
    // Python: viewer.archon_split() -> splits the image shown into the target "archon".
    host.addRemoteMethod(kOwner, "split", [this, reply](const QJsonObject& params) {
        if (!params.isEmpty()) throw RemoteError(RemoteError::Code::BadRequest, "archon: split takes no parameters");
        try {
            panel_->split();
        } catch (const RemoteError&) {
            throw;
        } catch (const std::exception& e) {
            throw RemoteError(RemoteError::Code::BadRequest, std::string("archon: ") + e.what());
        }
        return reply();
    });
}

} // namespace fv::plugins::archon
