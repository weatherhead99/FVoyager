#include "WorldDialog.h"

#include "fv/core/Wcs.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFontMetrics>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHelpEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalBlocker>
#include <QStringList>
#include <QToolTip>
#include <QVBoxLayout>

namespace fv::app {

namespace {

/// A tick spacing of 1, 2 or 5 times a power of ten giving about `count`
/// ticks over `range`.
double niceStep(double range, int count) {
    if (!(range > 0.0) || !std::isfinite(range)) return 1.0;
    const double raw = range / count;
    const double power = std::pow(10.0, std::floor(std::log10(raw)));
    const double m = raw / power;
    return (m < 1.5 ? 1.0 : m < 3.5 ? 2.0 : m < 7.5 ? 5.0 : 10.0) * power;
}

QString number(double v) {
    return QString::number(v, 'g', 12);
}

QString axisTitle(const std::vector<fv::WorldAxisInfo>& axes, std::size_t i) {
    if (axes.size() < 2) return i == 0 ? QStringLiteral("x [px]") : QStringLiteral("y [px]");
    const fv::WorldAxisInfo& a = axes[i];
    return a.unit.empty() ? QString::fromStdString(a.name)
                          : QStringLiteral("%1 [%2]").arg(QString::fromStdString(a.name), QString::fromStdString(a.unit));
}

QColor layerColor(std::size_t i) {
    return QColor::fromHsv(static_cast<int>((i * 47) % 360), 150, 215);
}

QString layerName(const fv::WorldOutline& o, std::size_t i) {
    return o.name.empty() ? QStringLiteral("#%1").arg(i + 1) : QString::fromStdString(o.name);
}

} // namespace

// ---------------------------------------------------------------- WorldPreview

WorldPreview::WorldPreview(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void WorldPreview::setOutlines(std::vector<fv::WorldOutline> outlines, std::vector<fv::WorldAxisInfo> axes) {
    outlines_ = std::move(outlines);
    axes_ = std::move(axes);
    if (axes_.size() > 2) axes_.resize(2);
    update();
}

QPointF WorldPreview::Mapping::toWidget(double x, double y) const {
    double fx = (x - xMin) / (xMax - xMin);
    if (reverseX) fx = 1.0 - fx;
    const double fy = (y - yMin) / (yMax - yMin);
    return {plot.left() + fx * plot.width(), plot.bottom() - fy * plot.height()};
}

WorldPreview::Mapping WorldPreview::mapping() const {
    Mapping m;
    double x0 = std::numeric_limits<double>::infinity(), x1 = -x0, y0 = x0, y1 = -x0;
    for (const fv::WorldOutline& o : outlines_)
        for (const auto& [x, y] : o.points) {
            x0 = std::min(x0, x);
            x1 = std::max(x1, x);
            y0 = std::min(y0, y);
            y1 = std::max(y1, y);
        }
    if (!(x1 >= x0) || !(y1 >= y0)) return m;
    // Something to see even for a single line or point.
    const double span = std::max({x1 - x0, y1 - y0, 1e-12});
    if (x1 - x0 < span * 1e-6) x0 -= span / 2, x1 += span / 2;
    if (y1 - y0 < span * 1e-6) y0 -= span / 2, y1 += span / 2;
    const double padX = (x1 - x0) * 0.06, padY = (y1 - y0) * 0.06;
    x0 -= padX, x1 += padX, y0 -= padY, y1 += padY;

    const QFontMetrics fm = fontMetrics();
    m.plot = QRectF(rect()).adjusted(fm.horizontalAdvance(QStringLiteral("-0.000000")) + fm.height() + 8, 8, -12,
                                     -(2 * fm.height() + 10));
    if (m.plot.width() < 10 || m.plot.height() < 10) return m;

    // The same length for one unit on both axes when they share a unit.
    const bool sameUnit = axes_.size() < 2 || axes_[0].unit == axes_[1].unit;
    if (sameUnit) {
        const double perUnit = std::min(m.plot.width() / (x1 - x0), m.plot.height() / (y1 - y0));
        const double wantX = m.plot.width() / perUnit, wantY = m.plot.height() / perUnit;
        const double cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
        x0 = cx - wantX / 2, x1 = cx + wantX / 2;
        y0 = cy - wantY / 2, y1 = cy + wantY / 2;
    }
    m.xMin = x0, m.xMax = x1, m.yMin = y0, m.yMax = y1;
    m.reverseX = !axes_.empty() && axes_[0].name == "RA";   // east to the left, as on the sky
    m.valid = true;
    return m;
}

void WorldPreview::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), palette().base());
    const Mapping m = mapping();
    if (!m.valid) {
        p.setPen(palette().color(QPalette::PlaceholderText));
        p.drawText(rect(), Qt::AlignCenter, tr("Nothing to show"));
        return;
    }
    const QFontMetrics fm = fontMetrics();
    const QColor grid = palette().color(QPalette::Mid);
    const QColor text = palette().color(QPalette::Text);

    // Grid and tick labels.
    const auto ticks = [](double lo, double hi, int count) {
        std::vector<double> out;
        const double step = niceStep(hi - lo, count);
        for (double v = std::ceil(lo / step) * step; v <= hi + step * 1e-9; v += step)
            out.push_back(std::abs(v) < step * 1e-9 ? 0.0 : v);
        return out;
    };
    const auto label = [](double v) { return QString::number(v, 'g', 6); };
    const int xCount = std::max(2, static_cast<int>(m.plot.width() / 90));
    const int yCount = std::max(2, static_cast<int>(m.plot.height() / 50));
    for (double v : ticks(m.xMin, m.xMax, xCount)) {
        const double x = m.toWidget(v, m.yMin).x();
        p.setPen(QPen(grid, 0, Qt::DotLine));
        p.drawLine(QPointF(x, m.plot.top()), QPointF(x, m.plot.bottom()));
        p.setPen(text);
        const QString s = label(v);
        p.drawText(QPointF(x - fm.horizontalAdvance(s) / 2.0, m.plot.bottom() + fm.ascent() + 3), s);
    }
    for (double v : ticks(m.yMin, m.yMax, yCount)) {
        const double y = m.toWidget(m.xMin, v).y();
        p.setPen(QPen(grid, 0, Qt::DotLine));
        p.drawLine(QPointF(m.plot.left(), y), QPointF(m.plot.right(), y));
        p.setPen(text);
        const QString s = label(v);
        p.drawText(QPointF(m.plot.left() - fm.horizontalAdvance(s) - 4, y + fm.ascent() / 2.0 - 1), s);
    }
    p.setPen(QPen(grid, 0));
    p.setBrush(Qt::NoBrush);
    p.drawRect(m.plot);

    // Axis titles.
    p.setPen(text);
    const QString xTitle = axisTitle(axes_, 0), yTitle = axisTitle(axes_, 1);
    p.drawText(QRectF(m.plot.left(), height() - fm.height() - 2, m.plot.width(), fm.height()), Qt::AlignCenter, xTitle);
    p.save();
    p.translate(fm.height() / 2.0 + 2, m.plot.center().y());
    p.rotate(-90);
    p.drawText(QRectF(-m.plot.height() / 2, -fm.height() / 2.0, m.plot.height(), fm.height()), Qt::AlignCenter, yTitle);
    p.restore();

    // The layers, clipped to the plot.
    p.setClipRect(m.plot);
    for (std::size_t i = 0; i < outlines_.size(); ++i) {
        const fv::WorldOutline& o = outlines_[i];
        if (o.points.empty()) continue;
        QPolygonF poly;
        double cx = 0, cy = 0;
        for (const auto& [x, y] : o.points) {
            poly << m.toWidget(x, y);
            cx += x, cy += y;
        }
        QColor fill = layerColor(i);
        fill.setAlpha(70);
        p.setPen(QPen(layerColor(i).darker(140), 1.5));
        p.setBrush(fill);
        p.drawPolygon(poly);
        // The layer's first pixel (its own lower-left corner).
        p.setBrush(layerColor(i).darker(160));
        p.setPen(Qt::NoPen);
        p.drawEllipse(poly.front(), 3.0, 3.0);
        // Its name, if it fits.
        const QString name = layerName(o, i);
        const QRectF box = poly.boundingRect();
        if (fm.horizontalAdvance(name) + 4 < box.width() && fm.height() + 2 < box.height()) {
            const double n = static_cast<double>(o.points.size());
            const QPointF c = m.toWidget(cx / n, cy / n);
            p.setPen(text);
            p.drawText(QRectF(c.x() - box.width() / 2, c.y() - fm.height() / 2.0, box.width(), fm.height()), Qt::AlignCenter,
                       name);
        }
    }
}

int WorldPreview::outlineAt(QPointF position) const {
    const Mapping m = mapping();
    if (!m.valid) return -1;
    for (std::size_t k = outlines_.size(); k-- > 0;) {
        if (outlines_[k].points.empty()) continue;
        QPolygonF poly;
        for (const auto& [x, y] : outlines_[k].points) poly << m.toWidget(x, y);
        if (poly.containsPoint(position, Qt::OddEvenFill)) return static_cast<int>(k);
    }
    return -1;
}

bool WorldPreview::event(QEvent* e) {
    if (e->type() != QEvent::ToolTip) return QWidget::event(e);
    auto* help = static_cast<QHelpEvent*>(e);
    const int i = outlineAt(help->pos());
    if (i < 0) {
        QToolTip::hideText();
        e->ignore();
        return true;
    }
    const fv::WorldOutline& o = outlines_[static_cast<std::size_t>(i)];
    double x0 = std::numeric_limits<double>::infinity(), x1 = -x0, y0 = x0, y1 = -x0;
    for (const auto& [x, y] : o.points) {
        x0 = std::min(x0, x), x1 = std::max(x1, x);
        y0 = std::min(y0, y), y1 = std::max(y1, y);
    }
    QToolTip::showText(help->globalPos(),
                       tr("%1\n%2: %3 to %4\n%5: %6 to %7\nThe dot marks its first pixel.")
                           .arg(layerName(o, static_cast<std::size_t>(i)), axisTitle(axes_, 0))
                           .arg(x0, 0, 'g', 8)
                           .arg(x1, 0, 'g', 8)
                           .arg(axisTitle(axes_, 1))
                           .arg(y0, 0, 'g', 8)
                           .arg(y1, 0, 'g', 8),
                       this);
    return true;
}

// ----------------------------------------------------------------- WorldDialog

WorldDialog::WorldDialog(fv::Frame frame, const fv::WorldSettings& current, QWidget* parent)
    : QDialog(parent), frame_(std::move(frame)), original_(current) {
    layers_ = fv::worldLayers(frame_);
    setWindowTitle(tr("World Coordinates"));

    // Where they come from.
    auto* sourceBox = new QGroupBox(tr("Source"));
    automatic_ = new QRadioButton(tr("&Automatic: instrument profile, then header WCS"));
    manual_ = new QRadioButton(tr("Set by &hand"));
    useHeader_ = new QCheckBox(tr("Use the header WCS"));
    headerAlt_ = new QComboBox;
    headerAlt_->setToolTip(tr("Which of the headers' WCS descriptions to use"));
    std::vector<char> alts;
    if (fv::Wcs::available()) {
        for (const fv::WorldLayer& layer : layers_) {
            if (!layer.header) continue;
            for (char c : fv::Wcs::alternates(*layer.header))
                if (std::find(alts.begin(), alts.end(), c) == alts.end()) alts.push_back(c);
        }
    } else {
        useHeader_->setToolTip(tr("FVoyager was built without wcslib, so header WCS cannot be read"));
    }
    if (std::find(alts.begin(), alts.end(), ' ') == alts.end()) alts.insert(alts.begin(), ' ');
    if (std::find(alts.begin(), alts.end(), original_.headerAlt) == alts.end()) alts.push_back(original_.headerAlt);
    std::sort(alts.begin(), alts.end());   // ' ' sorts before 'A'
    for (char c : alts) {
        QString text = c == ' ' ? tr("Primary") : QString(QChar::fromLatin1(c));
        const std::string key = c == ' ' ? std::string("WCSNAME") : std::string("WCSNAME") + c;
        for (const fv::WorldLayer& layer : layers_)
            if (layer.header)
                if (const fv::MetadataRecord* r = layer.header->find(key); r && !r->value.empty()) {
                    text += QStringLiteral(" — ") + QString::fromStdString(r->value);
                    break;
                }
        headerAlt_->addItem(text, static_cast<int>(c));
    }
    headerAlt_->setCurrentIndex(std::max(0, headerAlt_->findData(static_cast<int>(original_.headerAlt))));
    useHeader_->setChecked(original_.useHeader);
    auto* headerRow = new QHBoxLayout;
    headerRow->setContentsMargins(24, 0, 0, 0);
    headerRow->addWidget(useHeader_);
    headerRow->addWidget(headerAlt_, 1);
    auto* sourceLayout = new QVBoxLayout(sourceBox);
    sourceLayout->addWidget(automatic_);
    sourceLayout->addLayout(headerRow);
    if (original_.profile) {
        auto* note = new QLabel(tr("An instrument profile gives world coordinates; they win over the header WCS."));
        note->setWordWrap(true);
        note->setContentsMargins(24, 0, 0, 0);
        sourceLayout->addWidget(note);
    }
    sourceLayout->addWidget(manual_);

    // Set by hand.
    manualBox_ = new QGroupBox(tr("Set by hand"));
    const auto field = [](const QString& tip) {
        auto* e = new QLineEdit;
        e->setToolTip(tip);
        return e;
    };
    unit_ = field(tr("e.g. mm; may be empty"));
    nameX_ = field(tr("Name of the world x axis, e.g. FOCX"));
    nameY_ = field(tr("Name of the world y axis, e.g. FOCY"));
    scaleX_ = field(tr("World units per frame pixel along x; negative to make x run the other way"));
    scaleY_ = field(tr("World units per frame pixel along y; negative to make y run the other way"));
    sameScale_ = new QCheckBox(tr("Same for y"));
    refPixelX_ = field(tr("Frame x of the reference point (pixel centres are whole numbers; 0 is the first)"));
    refPixelY_ = field(tr("Frame y of the reference point"));
    refWorldX_ = field(tr("World x at the reference point"));
    refWorldY_ = field(tr("World y at the reference point"));
    auto* fromAutomatic = new QPushButton(tr("Start from &Automatic"));
    fromAutomatic->setToolTip(tr("Fill these in from what the automatic choice gives, when that is a linear map"));

    auto* grid = new QGridLayout;
    grid->addWidget(new QLabel(tr("x")), 0, 1, Qt::AlignHCenter);
    grid->addWidget(new QLabel(tr("y")), 0, 2, Qt::AlignHCenter);
    grid->addWidget(new QLabel(tr("Axis name")), 1, 0);
    grid->addWidget(nameX_, 1, 1);
    grid->addWidget(nameY_, 1, 2);
    grid->addWidget(new QLabel(tr("Size of a frame pixel")), 2, 0);
    grid->addWidget(scaleX_, 2, 1);
    grid->addWidget(scaleY_, 2, 2);
    grid->addWidget(sameScale_, 3, 2);
    grid->addWidget(new QLabel(tr("Reference frame pixel")), 4, 0);
    grid->addWidget(refPixelX_, 4, 1);
    grid->addWidget(refPixelY_, 4, 2);
    grid->addWidget(new QLabel(tr("is at world")), 5, 0);
    grid->addWidget(refWorldX_, 5, 1);
    grid->addWidget(refWorldY_, 5, 2);
    auto* unitRow = new QFormLayout;
    unitRow->addRow(tr("&Unit"), unit_);
    auto* manualLayout = new QVBoxLayout(manualBox_);
    manualLayout->addLayout(unitRow);
    manualLayout->addLayout(grid);
    manualLayout->addWidget(fromAutomatic, 0, Qt::AlignLeft);

    // Preview.
    preview_ = new WorldPreview;
    status_ = new QLabel;
    status_->setWordWrap(true);
    status_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto* previewBox = new QGroupBox(tr("Where the layers land"));
    auto* previewLayout = new QVBoxLayout(previewBox);
    previewLayout->addWidget(preview_, 1);
    previewLayout->addWidget(status_);

    buttons_ = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply);

    auto* left = new QVBoxLayout;
    left->addWidget(sourceBox);
    left->addWidget(manualBox_);
    left->addStretch(1);
    auto* columns = new QHBoxLayout;
    columns->addLayout(left);
    columns->addWidget(previewBox, 1);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(columns, 1);
    layout->addWidget(buttons_);

    // Starting values.
    refPixelX_->setText(QStringLiteral("0"));
    refPixelY_->setText(QStringLiteral("0"));
    if (original_.manual) {
        fillManual(*original_.manual);
    } else if (const auto automatic = automaticLinear()) {
        fillManual(*automatic);
    } else {
        fv::LinearWorld identity;
        identity.nameX = "x";
        identity.nameY = "y";
        fillManual(identity);
    }
    (original_.manual ? manual_ : automatic_)->setChecked(true);
    fromAutomatic->setEnabled(automaticLinear().has_value());

    const auto changed = [this] { refresh(); };
    for (QRadioButton* r : {automatic_, manual_}) connect(r, &QRadioButton::toggled, this, changed);
    connect(useHeader_, &QCheckBox::toggled, this, changed);
    connect(headerAlt_, &QComboBox::currentIndexChanged, this, changed);
    connect(sameScale_, &QCheckBox::toggled, this, changed);
    for (QLineEdit* e : {unit_, nameX_, nameY_, scaleX_, scaleY_, refPixelX_, refPixelY_, refWorldX_, refWorldY_})
        connect(e, &QLineEdit::textChanged, this, changed);
    connect(fromAutomatic, &QPushButton::clicked, this, [this] {
        if (const auto automatic = automaticLinear()) fillManual(*automatic);
    });
    connect(buttons_, &QDialogButtonBox::accepted, this, [this] {
        const auto s = settings();
        if (!s) return;
        emit applied(*s);
        accept();
    });
    connect(buttons_, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons_->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, [this] {
        if (const auto s = settings()) emit applied(*s);
    });
    refresh();
}

std::optional<fv::LinearWorld> WorldDialog::manualWorld() const {
    const QLocale c = QLocale::c();
    bool allOk = true;
    const auto value = [&](QLineEdit* e, bool nonZero) {
        bool ok = false;
        const double v = c.toDouble(e->text().trimmed(), &ok);
        ok = ok && std::isfinite(v) && (!nonZero || v != 0.0);
        e->setStyleSheet(ok ? QString() : QStringLiteral("QLineEdit { color: #c00000; }"));
        allOk = allOk && ok;
        return v;
    };
    fv::LinearWorld w;
    w.scaleX = value(scaleX_, true);
    w.scaleY = sameScale_->isChecked() ? w.scaleX : value(scaleY_, true);
    const double px = value(refPixelX_, false), py = value(refPixelY_, false);
    const double wx = value(refWorldX_, false), wy = value(refWorldY_, false);
    if (!allOk) return std::nullopt;
    w.offsetX = wx - w.scaleX * px;
    w.offsetY = wy - w.scaleY * py;
    w.unit = unit_->text().trimmed().toStdString();
    w.nameX = nameX_->text().trimmed().isEmpty() ? std::string("x") : nameX_->text().trimmed().toStdString();
    w.nameY = nameY_->text().trimmed().isEmpty() ? std::string("y") : nameY_->text().trimmed().toStdString();
    if (!w.valid()) return std::nullopt;
    return w;
}

void WorldDialog::fillManual(const fv::LinearWorld& world) {
    const QLocale c = QLocale::c();
    bool okX = false, okY = false;
    double px = c.toDouble(refPixelX_->text().trimmed(), &okX);
    double py = c.toDouble(refPixelY_->text().trimmed(), &okY);
    if (!okX || !std::isfinite(px)) px = 0.0, refPixelX_->setText(QStringLiteral("0"));
    if (!okY || !std::isfinite(py)) py = 0.0, refPixelY_->setText(QStringLiteral("0"));
    unit_->setText(QString::fromStdString(world.unit));
    nameX_->setText(QString::fromStdString(world.nameX));
    nameY_->setText(QString::fromStdString(world.nameY));
    sameScale_->setChecked(world.scaleX == world.scaleY);
    scaleX_->setText(number(world.scaleX));
    scaleY_->setText(number(world.scaleY));
    refWorldX_->setText(number(world.scaleX * px + world.offsetX));
    refWorldY_->setText(number(world.scaleY * py + world.offsetY));
}

std::optional<fv::LinearWorld> WorldDialog::automaticLinear() const {
    fv::WorldSettings s = original_;
    s.manual.reset();
    s.useHeader = useHeader_->isChecked();
    s.headerAlt = static_cast<char>(headerAlt_->currentData().toInt());
    const fv::FrameWorld world = fv::resolveWorld(layers_, s);
    const auto map = world.linearMap();
    const std::vector<fv::WorldAxisInfo> axes = world.axes();
    if (!map || map->b != 0.0 || map->c != 0.0 || axes.size() < 2) return std::nullopt;
    fv::LinearWorld w;
    w.scaleX = map->a;
    w.offsetX = map->tx;
    w.scaleY = map->d;
    w.offsetY = map->ty;
    w.unit = axes[0].unit;
    w.nameX = axes[0].name;
    w.nameY = axes[1].name;
    if (!w.valid()) return std::nullopt;
    return w;
}

std::optional<fv::WorldSettings> WorldDialog::settings() const {
    fv::WorldSettings s = original_;
    s.useHeader = useHeader_->isChecked();
    s.headerAlt = static_cast<char>(headerAlt_->currentData().toInt());
    if (manual_->isChecked()) {
        const auto w = manualWorld();
        if (!w) return std::nullopt;
        s.manual = *w;
    } else {
        s.manual.reset();
    }
    return s;
}

void WorldDialog::refresh() {
    const bool byHand = manual_->isChecked();
    manualBox_->setEnabled(byHand);
    useHeader_->setEnabled(!byHand && fv::Wcs::available());
    headerAlt_->setEnabled(!byHand && useHeader_->isChecked() && fv::Wcs::available() && headerAlt_->count() > 1);
    scaleY_->setEnabled(!sameScale_->isChecked());
    if (sameScale_->isChecked() && scaleY_->text() != scaleX_->text()) {
        const QSignalBlocker block(scaleY_);
        scaleY_->setText(scaleX_->text());
    }

    const std::optional<fv::WorldSettings> s = settings();
    buttons_->button(QDialogButtonBox::Ok)->setEnabled(s.has_value());
    buttons_->button(QDialogButtonBox::Apply)->setEnabled(s.has_value());
    if (!s) {
        status_->setText(tr("A value set by hand is not a number, or a pixel size is zero."));
        return;   // the preview keeps the last good state
    }
    const fv::FrameWorld world = fv::resolveWorld(layers_, *s);
    std::vector<fv::WorldAxisInfo> axes = world.axes();
    preview_->setOutlines(fv::worldOutlines(world, layers_, 16), world.empty() ? std::vector<fv::WorldAxisInfo>{} : axes);

    QStringList lines;
    lines << (world.empty() ? tr("No world coordinates: frame pixels shown.")
                            : tr("From %1.").arg(QString::fromStdString(world.description())));
    for (const std::string& n : world.notes()) lines << QString::fromStdString(n);
    if (!world.empty() && !world.axisAligned())
        lines << tr("The canvas axes stay in pixels: these coordinates do not run along them.");
    status_->setText(lines.join(QStringLiteral("\n")));
}

} // namespace fv::app
