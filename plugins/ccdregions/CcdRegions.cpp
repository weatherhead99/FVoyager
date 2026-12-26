#include "CcdRegions.h"

#include "fv/core/Frame.h"
#include "fv/core/Geometry.h"
#include "fv/core/remote/RemoteApi.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDockWidget>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QSpinBox>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace fv::plugins::ccdregions {

namespace {

using fv::remote::RemoteError;

constexpr Corner kCorners[] = {Corner::BottomLeft, Corner::BottomRight, Corner::TopLeft, Corner::TopRight};

QString cornerText(Corner c) {
    switch (c) {
    case Corner::BottomLeft: return QObject::tr("Bottom left");
    case Corner::BottomRight: return QObject::tr("Bottom right");
    case Corner::TopLeft: return QObject::tr("Top left");
    case Corner::TopRight: return QObject::tr("Top right");
    }
    return {};
}

QString cornerKey(Corner c) { return QString::fromStdString(cornerName(c)); }

void fillCorners(QComboBox* box) {
    for (Corner c : kCorners) box->addItem(cornerText(c), int(c));
}

QString layerName(const fv::Layer& layer, std::size_t index) {
    return layer.name.empty() ? QObject::tr("layer %1").arg(index + 1) : QString::fromStdString(layer.name);
}

/// A key for a list of regions, to tell whether it changed.
QString regionsKey(const std::vector<fv::Region>& regions) {
    QString key;
    for (const fv::Region& r : regions)
        key += QStringLiteral("%1|%2|%3|%4|%5|%6|%7|%8;")
                   .arg(QString::fromStdString(r.name), QString::fromStdString(r.description), QString::fromStdString(r.source))
                   .arg(r.layer)
                   .arg(r.xMin)
                   .arg(r.xMax)
                   .arg(r.yMin)
                   .arg(r.yMax);
    return key;
}

QSpinBox* countBox(const QString& tip, int max = 1000000) {
    auto* box = new QSpinBox;
    box->setRange(0, max);
    box->setToolTip(tip);
    box->setSuffix(QObject::tr(" px"));
    return box;
}

} // namespace

Panel::Panel(fv::ui::PluginHost& host, fv::ui::PluginSettings settings, fv::ui::PluginMemory memory, QWidget* parent)
    : QWidget(parent), host_(host), store_(std::move(settings)), memory_(std::move(memory)) {
    const QString physical = tr(" (physical pixels; divided by the binning, rounded down)");
    enabled_ = new QCheckBox(tr("Enable CCD regions"));
    enabled_->setToolTip(tr("Add the readout regions of each layer to the region list, for display and for other panels such as Overscan. To hide them but keep them, use the Regions panel. Layers with a readout from an instrument profile have theirs without this"));
    useProfile_ = new QCheckBox(tr("Use the instrument profile's readout"));
    useProfile_->setToolTip(tr("Layers placed by an instrument profile take their readout corner, prescans and "
                               "image area from it. Untick to set them here instead."));
    serialPrescan_ = countBox(tr("Columns read out before the image columns, next to the amplifier") + physical);
    parallelPrescan_ = countBox(tr("Rows read out before the image rows, next to the serial register") + physical);
    columns_ = countBox(tr("Light-sensitive columns") + physical);
    rows_ = countBox(tr("Light-sensitive rows") + physical);
    for (QSpinBox** b : {&binX_, &binY_}) {
        *b = new QSpinBox;
        (*b)->setRange(1, 64);
        (*b)->setPrefix(QStringLiteral("× "));
    }
    // The analyzer takes the loop above for one that may not run.
    // NOLINTNEXTLINE(clang-analyzer-core.CallAndMessage)
    binX_->setToolTip(tr("Binning along the image's x axis (CCDSUM's first value)"));
    binY_->setToolTip(tr("Binning along the image's y axis"));
    serialAxis_ = new QComboBox;
    serialAxis_->addItem(tr("Along x (rows)"), false);
    serialAxis_->addItem(tr("Along y (columns)"), true);
    serialAxis_->setToolTip(tr("Which image axis the serial register runs along. Along y when the file "
                               "stores the detector transposed: the serial prescan and overscan are then "
                               "rows at the bottom or top, and the image columns run along y"));
    corner_ = new QComboBox;
    fillCorners(corner_);
    corner_->setToolTip(tr("Where the amplifier is in each layer's own pixels (y up, FITS pixel 1,1 at the\n"
                           "bottom left); sets every layer. A layer flipped or turned on the canvas shows\n"
                           "it elsewhere: the table gives each layer's corner as shown."));

    table_ = new QTableWidget(0, 4);
    table_->setHorizontalHeaderLabels({tr("Layer"), tr("Size"), tr("Corner as shown"), tr("Overscan")});
    table_->horizontalHeader()->setStretchLastSection(true);
    table_->verticalHeader()->hide();
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionMode(QAbstractItemView::NoSelection);
    table_->setToolTip(tr("Each layer's readout corner, on the canvas as shown, and the overscan left over"));

    info_ = new QLabel;
    info_->setWordWrap(true);
    info_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    auto* form = new QFormLayout;
    auto* prescan = new QHBoxLayout;
    prescan->addWidget(new QLabel(tr("serial")));
    prescan->addWidget(serialPrescan_);
    prescan->addWidget(new QLabel(tr("parallel")));
    prescan->addWidget(parallelPrescan_);
    prescan->addStretch(1);
    auto* image = new QHBoxLayout;
    image->addWidget(columns_);
    image->addWidget(new QLabel(tr("columns ×")));
    image->addWidget(rows_);
    image->addWidget(new QLabel(tr("rows")));
    image->addStretch(1);
    auto* binning = new QHBoxLayout;
    binning->addWidget(new QLabel(tr("x")));
    binning->addWidget(binX_);
    binning->addWidget(new QLabel(tr("y")));
    binning->addWidget(binY_);
    binning->addStretch(1);
    form->addRow(tr("Prescan"), prescan);
    form->addRow(tr("Image area"), image);
    form->addRow(tr("Binning"), binning);
    form->addRow(tr("Serial register"), serialAxis_);
    form->addRow(tr("Readout corner"), corner_);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(enabled_);
    layout->addWidget(useProfile_);
    layout->addLayout(form);
    layout->addWidget(table_, 1);
    layout->addWidget(info_);

    settings_ = saved();
    syncControls();

    connect(enabled_, &QCheckBox::toggled, this, &Panel::readControls);
    connect(useProfile_, &QCheckBox::toggled, this, &Panel::readControls);
    for (QSpinBox* s : {serialPrescan_, parallelPrescan_, columns_, rows_, binX_, binY_})
        connect(s, &QSpinBox::valueChanged, this, &Panel::readControls);
    connect(serialAxis_, &QComboBox::activated, this, &Panel::readControls);
    connect(corner_, &QComboBox::activated, this, [this] {
        Settings s = settings_;
        s.corner = static_cast<Corner>(corner_->currentData().toInt());
        s.corners.clear();   // one corner for all layers
        setSettings(s);
    });
    connect(&host_, &fv::ui::PluginHost::dataChanged, this, &Panel::recompute);
    connect(&host_, &fv::ui::PluginHost::shownEntryChanged, this, &Panel::recall);
    recompute();
}

Corner Panel::cornerFor(const QString& layer) const { return settings_.corners.value(layer, settings_.corner); }

void Panel::readControls() {
    Settings s = settings_;
    if (enabled_->isEnabled()) s.enabled = enabled_->isChecked();   // greyed: ticked for the profile's
    s.useProfile = useProfile_->isChecked();
    s.geometry.serialPrescan = serialPrescan_->value();
    s.geometry.parallelPrescan = parallelPrescan_->value();
    s.geometry.columns = columns_->value();
    s.geometry.rows = rows_->value();
    s.geometry.binX = binX_->value();
    s.geometry.binY = binY_->value();
    s.geometry.serialAlongY = serialAxis_->currentData().toBool();
    setSettings(s);
}

void Panel::syncControls() {
    const QSignalBlocker b1(enabled_), b2(serialPrescan_), b3(parallelPrescan_), b4(columns_), b5(rows_), b6(binX_),
        b7(binY_), b8(corner_), b9(serialAxis_), b10(useProfile_);
    const Geometry& g = settings_.geometry;
    enabled_->setChecked(settings_.enabled);
    useProfile_->setChecked(settings_.useProfile);
    serialPrescan_->setValue(int(g.serialPrescan));
    parallelPrescan_->setValue(int(g.parallelPrescan));
    columns_->setValue(int(g.columns));
    rows_->setValue(int(g.rows));
    binX_->setValue(g.binX);
    binY_->setValue(g.binY);
    serialAxis_->setCurrentIndex(g.serialAlongY ? 1 : 0);
    corner_->setCurrentIndex(corner_->findData(int(settings_.corner)));
}

void Panel::setSettings(const Settings& settings) {
    settings_ = settings;
    syncControls();
    save();
    recompute();
}

void Panel::recompute() {
    layers_.clear();
    bool anyReadout = false;
    for (const fv::Layer& layer : host_.frame().layers()) anyReadout = anyReadout || (layer.scan && layer.ccd);
    useProfile_->setEnabled(anyReadout);
    std::vector<fv::Region> regions;
    const fv::Frame& frame = host_.frame();
    const bool mosaic = frame.layers().size() > 1;
    for (std::size_t i = 0; i < frame.layers().size(); ++i) {
        const fv::Layer& layer = frame.layers()[i];
        LayerLayout l;
        l.name = layerName(layer, i);
        l.width = (long long)layer.width();
        l.height = (long long)layer.height();
        // A profile that placed the layer knows how it was read out: its
        // corner and sizes win over the panel's (binning stays the panel's).
        Geometry geometry = settings_.geometry;
        if (layer.scan && layer.ccd && settings_.useProfile) {
            const fv::ScanOrder& scan = *layer.scan;
            const fv::CcdSections& r = *layer.ccd;
            l.fromProfile = true;
            l.corner = scan.fromTop ? (scan.fromRight ? Corner::TopRight : Corner::TopLeft)
                                    : (scan.fromRight ? Corner::BottomRight : Corner::BottomLeft);
            geometry.serialPrescan = r.serialPrescan;
            geometry.parallelPrescan = r.parallelPrescan;
            geometry.columns = r.columns;
            geometry.rows = r.rows;
            geometry.serialAlongY = scan.fastAlongY;
        } else {
            l.corner = cornerFor(l.name);
        }
        l.toFrame = layer.toFrame;
        l.shown = shownCorner(l.corner, layer.toFrame);
        l.layout = computeLayout(geometry, l.width, l.height, l.corner);
        // What the profile knows is listed as header sections are; the
        // panel's own settings only when enabled.
        l.listed = l.fromProfile || settings_.enabled;
        if (l.listed && l.layout.error.empty()) {
            for (fv::Region r : layoutRegions(l.layout, mosaic ? int(i) : -1, l.fromProfile)) {
                if (mosaic) r.description = layer.name + "  " + r.description;
                regions.push_back(fv::transformed(std::move(r), layer.toFrame));
            }
        }
        layers_.push_back(std::move(l));
    }
    updateProfileControls();
    updateTable();
    const QString key = regionsKey(regions);
    if (key != sentKey_) {
        sentKey_ = key;
        host_.setPluginRegions(kOwner, std::move(regions));
    }
}

void Panel::updateProfileControls() {
    // When every layer takes its readout from the profile, the panel's own
    // corner and sizes are not used: shown greyed, with the profile's.
    const bool allProfiled = !layers_.empty() && std::all_of(layers_.begin(), layers_.end(),
                                                              [](const LayerLayout& l) { return l.fromProfile; });
    const QList<QWidget*> profiled{serialPrescan_, parallelPrescan_, columns_, rows_, serialAxis_, corner_};
    for (QWidget* w : profiled) {
        if (!w->property("fvOwnToolTip").isValid()) w->setProperty("fvOwnToolTip", w->toolTip());
        w->setEnabled(!allProfiled);
        w->setToolTip(allProfiled ? tr("From the instrument profile; untick \"Use the instrument profile's "
                                       "readout\" to set it here")
                                  : w->property("fvOwnToolTip").toString());
    }
    enabled_->setEnabled(!allProfiled);
    if (!allProfiled) {
        syncControls();   // the panel's own, in case the profile's were shown
        return;
    }
    const fv::Layer& first = host_.frame().layers().front();
    const fv::CcdSections& r = *first.ccd;
    const QSignalBlocker b1(serialPrescan_), b2(parallelPrescan_), b3(columns_), b4(rows_), b5(serialAxis_),
        b6(corner_), b7(enabled_);
    enabled_->setChecked(true);
    serialPrescan_->setValue(int(r.serialPrescan));
    parallelPrescan_->setValue(int(r.parallelPrescan));
    columns_->setValue(int(r.columns));
    rows_->setValue(int(r.rows));
    serialAxis_->setCurrentIndex(first.scan->fastAlongY ? 1 : 0);
    corner_->setCurrentIndex(corner_->findData(int(layers_.front().shown)));
}

void Panel::updateTable() {
    table_->setRowCount(int(layers_.size()));
    int listed = 0, failed = 0;   // failed: of those listed
    for (std::size_t i = 0; i < layers_.size(); ++i) {
        const LayerLayout& l = layers_[i];
        const int row = int(i);
        table_->setItem(row, 0, new QTableWidgetItem(l.name));
        table_->setItem(row, 1, new QTableWidgetItem(QStringLiteral("%1 × %2").arg(l.width).arg(l.height)));
        auto* box = qobject_cast<QComboBox*>(table_->cellWidget(row, 2));
        if (!box) {
            box = new QComboBox;
            fillCorners(box);
            table_->setCellWidget(row, 2, box);
            connect(box, &QComboBox::activated, this, [this, box] {
                // The row's layer, looked up when used: rows are reused.
                for (int r = 0; r < table_->rowCount(); ++r) {
                    if (table_->cellWidget(r, 2) != box || std::size_t(r) >= layers_.size()) continue;
                    Settings s = settings_;
                    const Corner c = ownCorner(static_cast<Corner>(box->currentData().toInt()),
                                               layers_[std::size_t(r)].toFrame);
                    if (c == s.corner) s.corners.remove(layers_[std::size_t(r)].name);
                    else s.corners[layers_[std::size_t(r)].name] = c;
                    setSettings(s);
                    return;
                }
            });
        }
        {
            const QSignalBlocker blocker(box);
            box->setCurrentIndex(box->findData(int(l.shown)));
        }
        box->setEnabled(!l.fromProfile);
        box->setToolTip(l.fromProfile ? tr("Readout corner and sizes from the instrument profile") : QString());
        QString result;
        if (!l.layout.error.empty()) {
            result = QString::fromStdString(l.layout.error);
            failed += l.listed;
        } else {
            result = tr("serial %1, parallel %2 px").arg(l.layout.serialOverscan).arg(l.layout.parallelOverscan);
        }
        listed += l.listed;
        table_->setItem(row, 3, new QTableWidgetItem(result));
    }
    table_->resizeColumnsToContents();

    if (layers_.empty()) info_->setText(tr("No image shown."));
    else if (!listed) info_->setText(tr("CCD regions are off."));
    else if (failed == listed) info_->setText(tr("No layer fits these sizes."));
    else if (failed) info_->setText(tr("%1 of %2 layers do not fit these sizes.").arg(failed).arg(listed));
    else info_->setText(tr("Regions added to the region list."));
    const auto profiled = std::count_if(layers_.begin(), layers_.end(), [](const LayerLayout& l) { return l.fromProfile; });
    if (profiled)
        info_->setText(info_->text() + QLatin1Char('\n') +
                       (profiled == std::ptrdiff_t(layers_.size())
                            ? tr("Readout corners and sizes come from the instrument profile.")
                            : tr("%1 of %2 layers take their readout from the instrument profile.")
                                  .arg(profiled)
                                  .arg(layers_.size())));
}

void Panel::save() const {
    if (memory_.available())   // this file's, for when it is opened again
        memory_.setValue(QStringLiteral("settings"), settingsJson(settings_), memoryScope());
    const fv::ui::PluginSettings& s = store_;   // and the last used, for files without their own
    const Geometry& g = settings_.geometry;
    s.setValue("enabled", settings_.enabled);
    s.setValue("useProfile", settings_.useProfile);
    s.setValue("serialPrescan", g.serialPrescan);
    s.setValue("parallelPrescan", g.parallelPrescan);
    s.setValue("columns", g.columns);
    s.setValue("rows", g.rows);
    s.setValue("binX", g.binX);
    s.setValue("binY", g.binY);
    s.setValue("serialAxis", g.serialAlongY ? "y" : "x");
    s.setValue("corner", cornerKey(settings_.corner));
    QVariantMap corners;
    for (auto it = settings_.corners.begin(); it != settings_.corners.end(); ++it) corners[it.key()] = cornerKey(it.value());
    s.setValue("corners", corners);
}

Settings Panel::saved() const {
    const fv::ui::PluginSettings& s = store_;
    Settings out;
    Geometry& g = out.geometry;
    out.enabled = s.value("enabled", false).toBool();
    out.useProfile = s.value("useProfile", true).toBool();
    g.serialPrescan = std::max(0LL, s.value("serialPrescan", 0).toLongLong());
    g.parallelPrescan = std::max(0LL, s.value("parallelPrescan", 0).toLongLong());
    g.columns = std::max(0LL, s.value("columns", 0).toLongLong());
    g.rows = std::max(0LL, s.value("rows", 0).toLongLong());
    g.binX = std::max(1, s.value("binX", 1).toInt());
    g.binY = std::max(1, s.value("binY", 1).toInt());
    g.serialAlongY = s.value("serialAxis", "x").toString() == "y";
    out.corner = parseCorner(s.value("corner").toString().toStdString()).value_or(Corner::BottomLeft);
    const QVariantMap corners = s.value("corners").toMap();
    for (auto it = corners.begin(); it != corners.end(); ++it)
        if (const auto c = parseCorner(it.value().toString().toStdString())) out.corners[it.key()] = *c;
    return out;
}

fv::ui::PluginMemory::Scope Panel::memoryScope() const {
    return memory_.entry().contains(QLatin1Char('/')) ? fv::ui::PluginMemory::Scope::Entry
                                                      : fv::ui::PluginMemory::Scope::File;
}

void Panel::recall() {
    Settings s = saved();
    const QJsonValue mine = memory_.value(QStringLiteral("settings"), memoryScope());
    if (mine.isObject()) {
        try {
            s = parse(mine.toObject(), s);
        } catch (const std::exception&) {
            // Remembered by another version and no longer understood: the last used.
        }
    }
    if (settingsJson(s) == settingsJson(settings_)) return;
    settings_ = s;   // not saved: the file's own, or the last used, as they are
    syncControls();
    recompute();
}

void Panel::applyJson(const QJsonObject& p) { setSettings(parse(p, settings_)); }

Settings Panel::parse(const QJsonObject& p, Settings s) const {
    const auto bad = [](const std::string& why) { throw RemoteError(RemoteError::Code::BadRequest, "ccdregions: " + why); };
    const auto count = [&](const QJsonValue& v, const std::string& key, long long lo) {
        const double d = v.toDouble(-1e300);
        if (!v.isDouble() || d != std::floor(d) || d < double(lo) || d > 1e7)
            bad("'" + key + "' must be an integer >= " + std::to_string(lo));
        return (long long)d;
    };
    const auto corner = [&](const QJsonValue& v, const std::string& key) {
        const auto c = parseCorner(v.toString().toStdString());
        if (!v.isString() || !c) bad("'" + key + "' must be bottom-left, bottom-right, top-left or top-right");
        return *c;
    };
    bool enabled = true;   // setting anything turns the regions on, unless told otherwise
    for (auto it = p.begin(); it != p.end(); ++it) {
        const std::string key = it.key().toStdString();
        const QJsonValue v = it.value();
        if (key == "enabled") {
            if (!v.isBool()) bad("'enabled' must be true or false");
            enabled = v.toBool();
        } else if (key == "use_profile") {
            if (!v.isBool()) bad("'use_profile' must be true or false");
            s.useProfile = v.toBool();
        } else if (key == "serial_prescan") {
            s.geometry.serialPrescan = count(v, key, 0);
        } else if (key == "parallel_prescan") {
            s.geometry.parallelPrescan = count(v, key, 0);
        } else if (key == "columns") {
            s.geometry.columns = count(v, key, 1);
        } else if (key == "rows") {
            s.geometry.rows = count(v, key, 1);
        } else if (key == "binning") {
            if (v.isDouble()) {
                s.geometry.binX = s.geometry.binY = int(count(v, key, 1));
            } else if (v.isArray() && v.toArray().size() == 2) {
                s.geometry.binX = int(count(v.toArray()[0], key, 1));
                s.geometry.binY = int(count(v.toArray()[1], key, 1));
            } else {
                bad("'binning' must be an integer or [x, y]");
            }
            if (s.geometry.binX > 64 || s.geometry.binY > 64) bad("'binning' must be at most 64");
        } else if (key == "serial_axis") {
            const QString axis = v.toString().toLower();
            if (!v.isString() || (axis != "x" && axis != "y")) bad("'serial_axis' must be \"x\" or \"y\"");
            s.geometry.serialAlongY = axis == "y";
        } else if (key == "corner") {
            s.corner = corner(v, key);
            s.corners.clear();
        } else if (key == "corners") {
            if (!v.isObject()) bad("'corners' must map layer names to corners");
            const QJsonObject map = v.toObject();
            for (auto c = map.begin(); c != map.end(); ++c) s.corners[c.key()] = corner(c.value(), "corners." + c.key().toStdString());
        } else {
            bad("unknown setting '" + key + "'");
        }
    }
    s.enabled = enabled;
    return s;
}

QJsonObject Panel::settingsJson(const Settings& settings) {
    const Geometry& g = settings.geometry;
    QJsonObject corners;
    for (auto it = settings.corners.begin(); it != settings.corners.end(); ++it) corners[it.key()] = cornerKey(it.value());
    return {{"enabled", settings.enabled},
            {"use_profile", settings.useProfile},
            {"serial_prescan", g.serialPrescan},
            {"parallel_prescan", g.parallelPrescan},
            {"columns", g.columns},
            {"rows", g.rows},
            {"binning", QJsonArray{g.binX, g.binY}},
            {"serial_axis", g.serialAlongY ? "y" : "x"},
            {"corner", cornerKey(settings.corner)},
            {"corners", corners}};
}

QJsonObject Panel::stateJson() const {
    QJsonArray layers;
    for (const LayerLayout& l : layers_) {
        QJsonObject x{{"name", l.name},
                      {"width", l.width},
                      {"height", l.height},
                      {"corner", cornerKey(l.corner)},
                      {"shown_corner", cornerKey(l.shown)},
                      {"from_profile", l.fromProfile},
                      {"error", QString::fromStdString(l.layout.error)}};
        if (l.layout.error.empty()) {
            x["serial_overscan"] = l.layout.serialOverscan;
            x["parallel_overscan"] = l.layout.parallelOverscan;
            QJsonObject sections;
            for (const Section& sec : l.layout.sections)
                sections[QString::fromStdString(sec.name)] = QJsonObject{{"x0", sec.x0},
                                                                         {"x1", sec.x1},
                                                                         {"y0", sec.y0},
                                                                         {"y1", sec.y1},
                                                                         {"section", QString::fromStdString(fitsSection(sec))}};
            x["sections"] = sections;
        }
        layers.append(x);
    }
    QJsonObject out = settingsJson(settings_);
    out[QStringLiteral("layers")] = layers;
    return out;
}

void Plugin::initialize(fv::ui::PluginHost& host) {
    panel_ = new Panel(host, host.settings(*this), host.memory(*this));
    QDockWidget* dock = host.addDock(panel_, tr("CCD Regions"), QStringLiteral("ccdRegionsDock"), ui::PanelGroup::Regions);
    QAction* action = dock->toggleViewAction();
    action->setText(tr("&CCD Regions"));
    action->setToolTip(tr("Regions for the CCD readout: prescan, overscan and image area"));
    host.addToolAction(action);

    const auto reply = [this] {
        fv::remote::PluginResult out;
        out.json = QJsonDocument(panel_->stateJson()).toJson(QJsonDocument::Compact).toStdString();
        return out;
    };
    // Python: viewer.ccd_regions() -> the settings and each layer's layout.
    host.addRemoteMethod(kOwner, "get", [reply](const QJsonObject&) { return reply(); });
    // Python: viewer.ccd_regions(serial_prescan=..., columns=..., rows=..., corner=...).
    host.addRemoteMethod(kOwner, "set", [this, reply](const QJsonObject& params) {
        panel_->applyJson(params);
        return reply();
    });
}

} // namespace fv::plugins::ccdregions
