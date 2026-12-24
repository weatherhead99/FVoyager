#include "fv/ui/GradientEditor.h"

#include "fv/core/ColorMapFile.h"
#include "fv/core/ColorMapLibrary.h"
#include "fv/core/Display.h"

#include <QApplication>
#include <QColorDialog>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QSettings>
#include <QUrl>
#include <QContextMenuEvent>
#include <QLinearGradient>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>

#include <algorithm>
#include <cmath>
#include <exception>
#include <filesystem>
#include <memory>

namespace fv::ui {

namespace {

constexpr int kMarginY = 16;      // room for stop markers and clipped-fraction labels
constexpr int kBarLeft = 2;
constexpr int kBarWidth = 16;
constexpr int kMarkerWidth = 10;
constexpr int kHitTolerance = 6;   // pixels
constexpr int kHistGap = 6;        // between the stop markers and the stretched histogram
constexpr int kHistWidth = 56;
constexpr int kNarrowWidth = kBarLeft + kBarWidth + kMarkerWidth + 4;   // without the histogram
constexpr int kWidth = kNarrowWidth + kHistGap + kHistWidth;

QString percentText(double fraction) {
    if (fraction <= 0.0) return {};
    if (fraction < 0.001) return QStringLiteral("<0.1%");
    return QString::number(100.0 * fraction, 'f', fraction < 0.1 ? 1 : 0) + QLatin1Char('%');
}

QColor toQColor(fv::Rgba c) {
    return QColor(c.r, c.g, c.b, c.a);
}

fv::Rgba toRgba(const QColor& c) {
    return fv::Rgba{static_cast<std::uint8_t>(c.red()), static_cast<std::uint8_t>(c.green()),
                    static_cast<std::uint8_t>(c.blue()), static_cast<std::uint8_t>(c.alpha())};
}

QGradientStops gradientStops(const fv::ColorMap& map) {
    QGradientStops stops;
    for (const fv::ColorStop& s : map.stops()) stops.append({s.position, toQColor(s.color)});
    return stops;
}

} // namespace

GradientEditor::GradientEditor(QWidget* parent) : QWidget(parent) {
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    setToolTip(tr("Drag stops to move them, click to add a stop,\n"
                  "double-click a stop to change its colour,\n"
                  "right-click for presets.\n"
                  "Right: histogram of the stretched pixel values;\n"
                  "the percentages are pixels clipped above/below the levels"));
}

void GradientEditor::setStretchedHistogram(const fv::StretchedHistogram& histogram) {
    stretched_ = histogram;
    update(histogramRect().adjusted(-2, -kMarginY, 2, kMarginY));
}

void GradientEditor::setStretchedHistogramVisible(bool visible) {
    if (visible == showStretched_) return;
    showStretched_ = visible;
    updateGeometry();
    update();
}

void GradientEditor::clearStretchedHistogram() {
    stretched_ = {};
    update();
}

void GradientEditor::setColorMap(const fv::ColorMap& map) {
    map_ = map;
    dragIndex_ = -1;
    update();
}

void GradientEditor::setContrastBias(double contrast, double bias) {
    if (contrast == contrast_ && bias == bias_) return;
    contrast_ = contrast;
    bias_ = bias;
    update();
}

QSize GradientEditor::sizeHint() const {
    return {showStretched_ ? kWidth : kNarrowWidth, 200};
}

QSize GradientEditor::minimumSizeHint() const {
    return {showStretched_ ? kWidth : kNarrowWidth, 80};
}

QPixmap GradientEditor::swatch(const fv::ColorMap& map, QSize size) {
    QPixmap pixmap(size);
    QPainter painter(&pixmap);
    QLinearGradient gradient(0, 0, size.width(), 0);
    gradient.setStops(gradientStops(map));
    painter.fillRect(pixmap.rect(), gradient);
    return pixmap;
}

QRect GradientEditor::barRect() const {
    return QRect(kBarLeft, kMarginY, kBarWidth, std::max(1, height() - 2 * kMarginY));
}

int GradientEditor::markerRight() const {
    return barRect().right() + 1 + kMarkerWidth;
}

QRect GradientEditor::histogramRect() const {
    const QRect bar = barRect();
    return QRect(markerRight() + kHistGap, bar.top(), kHistWidth, bar.height());
}

int GradientEditor::yForPosition(double position) const {
    const QRect bar = barRect();
    return bar.bottom() - static_cast<int>(std::lround(position * (bar.height() - 1)));
}

double GradientEditor::positionForY(double y) const {
    const QRect bar = barRect();
    return std::clamp((bar.bottom() - y) / std::max(1, bar.height() - 1), 0.0, 1.0);
}

int GradientEditor::stopAt(QPointF pos) const {
    if (pos.x() < barRect().right() - 2 || pos.x() > markerRight() + 2) return -1;   // markers live right of the bar
    int best = -1;
    double bestDistance = kHitTolerance + 1;
    const auto& stops = map_.stops();
    for (std::size_t i = 0; i < stops.size(); ++i) {
        const double d = std::abs(pos.y() - yForPosition(stops[i].position));
        if (d <= kHitTolerance && d < bestDistance) {
            best = static_cast<int>(i);
            bestDistance = d;
        }
    }
    return best;
}

void GradientEditor::applyStops(std::vector<fv::ColorStop> stops, const fv::ColorStop* track) {
    map_.setStops(std::move(stops));   // sorts; the edited map is no longer a preset
    if (track) {
        // Re-find the stop being dragged after sorting.
        const auto& sorted = map_.stops();
        auto it = std::find(sorted.begin(), sorted.end(), *track);
        dragIndex_ = it == sorted.end() ? -1 : static_cast<int>(it - sorted.begin());
    }
    update();
    emit colorMapChanged(map_);
}

void GradientEditor::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRect bar = barRect();

    QLinearGradient gradient(bar.left(), bar.bottom(), bar.left(), bar.top());
    gradient.setStops(gradientStops(map_));
    painter.fillRect(bar, gradient);
    painter.setPen(palette().color(QPalette::Mid));
    painter.drawRect(bar.adjusted(0, 0, -1, -1));

    const auto& stops = map_.stops();
    for (std::size_t i = 0; i < stops.size(); ++i) {
        const int y = yForPosition(stops[i].position);
        const double x = bar.right() + 1;
        QPainterPath marker;
        marker.moveTo(x, y);
        marker.lineTo(x + kMarkerWidth, y - 5);
        marker.lineTo(x + kMarkerWidth, y + 5);
        marker.closeSubpath();
        const bool active = static_cast<int>(i) == dragIndex_;
        painter.setPen(QPen(palette().color(active ? QPalette::Highlight : QPalette::WindowText),
                            active ? 2.0 : 1.0));
        painter.setBrush(toQColor(stops[i].color));
        painter.drawPath(marker);
    }

    if (showStretched_) paintStretchedHistogram(painter);
}

namespace {
bool& coloredHistogramFlag() {
    static bool colored = true;
    return colored;
}
} // namespace

void GradientEditor::setColoredHistogram(bool colored) {
    if (coloredHistogramFlag() == colored) return;
    coloredHistogramFlag() = colored;
    for (QWidget* w : QApplication::allWidgets())
        if (auto* editor = qobject_cast<GradientEditor*>(w)) editor->update();
}

bool GradientEditor::coloredHistogram() { return coloredHistogramFlag(); }

void GradientEditor::paintStretchedHistogram(QPainter& painter) {
    const QRect area = histogramRect();
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setPen(palette().color(QPalette::Mid));
    painter.setBrush(Qt::NoBrush);
    painter.drawLine(area.topLeft(), area.bottomLeft());   // baseline: zero counts

    const auto& counts = stretched_.counts;
    std::uint64_t peak = 0;
    for (auto c : counts) peak = std::max(peak, c);
    if (peak > 0) {
        // Same count scale as the data histogram on the left.
        auto scale = [this](double c) { return logCounts_ ? std::log1p(c) : c; };
        const double norm = scale(static_cast<double>(peak));
        const double binHeight = static_cast<double>(area.height()) / static_cast<double>(counts.size());
        QPolygonF outline;
        outline << QPointF(area.left(), area.bottom() + 1);
        for (std::size_t i = 0; i < counts.size(); ++i) {
            const double x = area.left() + (area.width() - 1) * scale(static_cast<double>(counts[i])) / norm;
            const double yBottom = area.bottom() + 1 - binHeight * static_cast<double>(i);
            outline << QPointF(x, yBottom) << QPointF(x, yBottom - binHeight);
        }
        outline << QPointF(area.left(), area.top());
        painter.setRenderHint(QPainter::Antialiasing, true);
        if (coloredHistogram()) {
            // Each bin in the colour its stretched values get on screen,
            // then the outline on top so dark colours stay readable.
            painter.setPen(Qt::NoPen);
            for (std::size_t i = 0; i < counts.size(); ++i) {
                if (counts[i] == 0) continue;
                const double x = area.left() + (area.width() - 1) * scale(static_cast<double>(counts[i])) / norm;
                const double yBottom = area.bottom() + 1 - binHeight * static_cast<double>(i);
                const double s = (static_cast<double>(i) + 0.5) / static_cast<double>(counts.size());
                const fv::Rgba c = map_.colorAt(fv::applyContrastBias(s, contrast_, bias_));
                painter.setBrush(QColor(c.r, c.g, c.b, c.a));
                painter.drawRect(QRectF(QPointF(area.left(), yBottom - binHeight), QPointF(x, yBottom)));
            }
            painter.setBrush(Qt::NoBrush);
        } else {
            QColor fill = palette().color(QPalette::WindowText);
            fill.setAlpha(110);
            painter.setBrush(fill);
        }
        painter.setPen(QPen(palette().color(QPalette::WindowText), 1.0));
        painter.drawPolygon(outline);
    }

    // Contrast/bias: the stretched values where the colour map's ends fall
    // (s0, s1). Beyond them every pixel gets an end colour, so that part is
    // hatched and marked with a dashed line.
    const bool contrastBias = contrast_ != fv::kDefaultColorContrast || bias_ != fv::kDefaultColorBias;
    if (contrastBias && contrast_ > 0.0) {
        const double half = 0.5 / contrast_;
        const double s0 = bias_ - half;
        const double s1 = bias_ + half;
        const auto yAt = [&area](double s) { return area.bottom() + 1 - area.height() * s; };
        const QColor ink(0, 190, 230);   // contrast/bias's colour, as in HistogramLUTWidget
        QColor hatch = ink;
        hatch.setAlpha(110);
        painter.setRenderHint(QPainter::Antialiasing, false);
        QPen dashed(ink, 2.0, Qt::DashLine);
        if (s0 > 0.0) {
            const double y = yAt(std::min(s0, 1.0));
            painter.fillRect(QRectF(QPointF(area.left(), y), QPointF(area.right() + 1, area.bottom() + 1)),
                             QBrush(hatch, Qt::BDiagPattern));
            if (s0 < 1.0) {
                painter.setPen(dashed);
                painter.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
            }
        }
        if (s1 < 1.0) {
            const double y = yAt(std::max(s1, 0.0));
            painter.fillRect(QRectF(QPointF(area.left(), area.top()), QPointF(area.right() + 1, y)),
                             QBrush(hatch, Qt::BDiagPattern));
            if (s1 > 0.0) {
                painter.setPen(dashed);
                painter.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
            }
        }
    }

    // Clipped fractions above the top and below the bottom of the strip:
    // beyond the levels, and with contrast/bias the bins that get an end
    // colour too.
    QFont small = font();
    small.setPointSizeF(std::max(6.0, small.pointSizeF() * 0.8));
    painter.setFont(small);
    painter.setPen(palette().color(QPalette::WindowText));
    std::uint64_t aboveCount = stretched_.above;
    std::uint64_t belowCount = stretched_.below;
    if (contrastBias) {
        for (std::size_t i = 0; i < counts.size(); ++i) {
            const double s = (static_cast<double>(i) + 0.5) / static_cast<double>(counts.size());
            const double index = fv::applyContrastBias(s, contrast_, bias_);
            if (index >= 1.0) aboveCount += counts[i];
            else if (index <= 0.0) belowCount += counts[i];
        }
    }
    const auto fraction = [this](std::uint64_t n) {
        return stretched_.total ? static_cast<double>(n) / static_cast<double>(stretched_.total) : 0.0;
    };
    const QString above = percentText(fraction(aboveCount));
    const QString below = percentText(fraction(belowCount));
    if (!above.isEmpty())
        painter.drawText(QRect(area.left(), 0, area.width() + 4, area.top()), Qt::AlignLeft | Qt::AlignVCenter,
                         QStringLiteral("▲ ") + above);
    if (!below.isEmpty())
        painter.drawText(QRect(area.left(), area.bottom() + 1, area.width() + 4, height() - area.bottom() - 1),
                         Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("▼ ") + below);
}

void GradientEditor::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    if (event->position().x() > markerRight() + 2) return;   // histogram area: nothing to edit
    const int index = stopAt(event->position());
    if (index >= 0) {
        dragIndex_ = index;
        update();
        return;
    }
    // Click on the bar: add a stop with the colour currently at that point.
    const double position = positionForY(event->position().y());
    const fv::ColorStop added{position, map_.colorAt(position)};
    auto stops = map_.stops();
    stops.push_back(added);
    applyStops(std::move(stops), &added);
}

void GradientEditor::mouseMoveEvent(QMouseEvent* event) {
    if (dragIndex_ < 0 || !(event->buttons() & Qt::LeftButton)) return;
    auto stops = map_.stops();
    fv::ColorStop moved = stops[static_cast<std::size_t>(dragIndex_)];
    moved.position = positionForY(event->position().y());
    stops[static_cast<std::size_t>(dragIndex_)] = moved;
    applyStops(std::move(stops), &moved);
}

void GradientEditor::mouseReleaseEvent(QMouseEvent*) {
    dragIndex_ = -1;
    update();
}

void GradientEditor::mouseDoubleClickEvent(QMouseEvent* event) {
    const int index = stopAt(event->position());
    if (index >= 0) editStopColour(index);
}

void GradientEditor::editStopColour(int index) {
    const fv::ColorStop current = map_.stops()[static_cast<std::size_t>(index)];
    const QColor colour = QColorDialog::getColor(toQColor(current.color), this, tr("Stop colour"),
                                                 QColorDialog::ShowAlphaChannel);
    if (!colour.isValid()) return;
    auto stops = map_.stops();
    stops[static_cast<std::size_t>(index)].color = toRgba(colour);
    dragIndex_ = -1;
    applyStops(std::move(stops), nullptr);
}

void GradientEditor::removeStop(int index) {
    auto stops = map_.stops();
    if (stops.size() <= 2) return;
    stops.erase(stops.begin() + index);
    dragIndex_ = -1;
    applyStops(std::move(stops), nullptr);
}

void GradientEditor::reverse() {
    dragIndex_ = -1;
    setColorMap(map_.reversed());
    emit colorMapChanged(map_);
}

void GradientEditor::setLogCounts(bool log) {
    if (log == logCounts_) return;
    logCounts_ = log;
    update();
}

namespace {

namespace fs = std::filesystem;

QString toQString(const fs::path& p) {
#ifdef _WIN32
    return QString::fromStdWString(p.wstring());
#else
    return QFile::decodeName(QByteArray::fromStdString(p.string()));
#endif
}

fs::path toPath(const QString& s) {
#ifdef _WIN32
    return fs::path(s.toStdWString());
#else
    return fs::path(QFile::encodeName(s).toStdString());
#endif
}

const QString kLastDirKey = QStringLiteral("colormaps/lastDirectory");

/// A copy of the shared library to change; with the default folder when the
/// process set up none (e.g. a plugin panel outside the viewer).
std::shared_ptr<fv::ColorMapLibrary> editableLibrary() {
    const auto shared = fv::ColorMapLibrary::shared();
    if (shared->directory().empty())
        return std::make_shared<fv::ColorMapLibrary>(fv::ColorMapLibrary::defaultDirectory());
    return std::make_shared<fv::ColorMapLibrary>(*shared);
}

/// Asks for a name and saves `map` among one's own colour maps. Returns the
/// name it was saved under, or an empty string when cancelled or failed.
QString keepInLibrary(QWidget* parent, const fv::ColorMap& map, QString name) {
    auto library = editableLibrary();
    for (;;) {
        bool ok = false;
        name = QInputDialog::getText(parent, GradientEditor::tr("Save to My Colour Maps"),
                                     GradientEditor::tr("Name:"), QLineEdit::Normal, name, &ok)
                   .trimmed();
        if (!ok || name.isEmpty()) return {};
        const std::string n = name.toStdString();
        if (!fv::ColorMapLibrary::isValidOwnName(n)) {
            QMessageBox::warning(parent, GradientEditor::tr("Save to My Colour Maps"),
                                 GradientEditor::tr("“%1” is a built-in colour map's name, or ends in “_r”, which "
                                                    "names a map reversed. Choose another name.")
                                     .arg(name));
            continue;
        }
        if (library->isOwn(n) &&
            QMessageBox::question(parent, GradientEditor::tr("Save to My Colour Maps"),
                                  GradientEditor::tr("Replace your colour map “%1”?").arg(name)) != QMessageBox::Yes)
            continue;
        try {
            library->save(map, n);
        } catch (const std::exception& e) {
            QMessageBox::warning(parent, GradientEditor::tr("Save to My Colour Maps"),
                                 GradientEditor::tr("Could not save “%1”: %2").arg(name, QString::fromUtf8(e.what())));
            return {};
        }
        fv::ColorMapLibrary::setShared(std::move(library));
        return name;
    }
}

/// A name to offer when saving: the map's own, unless it is a preset's.
QString suggestedName(const fv::ColorMap& map) {
    if (map.name().empty() || !fv::ColorMapLibrary::isValidOwnName(map.name())) return {};
    return QString::fromStdString(map.name());
}

} // namespace

void GradientEditor::loadColorMap() {
    QSettings settings;
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Load Colour Map"), settings.value(kLastDirKey, QDir::homePath()).toString(),
        tr("Colour maps (*.json *.sao *.lut *.cpt *.txt *.csv *.tsv *.dat);;All files (*)"));
    if (path.isEmpty()) return;
    settings.setValue(kLastDirKey, QFileInfo(path).absolutePath());
    fv::ColorMap map;
    try {
        map = fv::readColorMap(toPath(path));
    } catch (const std::exception& e) {
        QMessageBox::warning(this, tr("Load Colour Map"), QString::fromUtf8(e.what()));
        return;
    }
    dragIndex_ = -1;
    setColorMap(map);
    emit colorMapChanged(map_);
    if (QMessageBox::question(this, tr("Load Colour Map"),
                              tr("Keep “%1” in your colour maps, to pick it from this menu and by name from Python?")
                                  .arg(QString::fromStdString(map.name()))) != QMessageBox::Yes)
        return;
    const QString name = keepInLibrary(this, map, suggestedName(map));
    if (!name.isEmpty()) {
        setColorMap(fv::ColorMap(map_.stops(), name.toStdString()));
        emit colorMapChanged(map_);
    }
}

void GradientEditor::saveColorMap() {
    const QString name = keepInLibrary(this, map_, suggestedName(map_));
    if (name.isEmpty()) return;
    setColorMap(fv::ColorMap(map_.stops(), name.toStdString()));
    emit colorMapChanged(map_);
}

void GradientEditor::exportColorMap() {
    QSettings settings;
    const QString stem = map_.name().empty() ? QStringLiteral("colormap") : QString::fromStdString(map_.name());
    QString path = QFileDialog::getSaveFileName(
        this, tr("Export Colour Map"),
        QDir(settings.value(kLastDirKey, QDir::homePath()).toString()).filePath(stem + QStringLiteral(".json")),
        tr("ParaView colour map (*.json)"));
    if (path.isEmpty()) return;
    if (!path.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive)) path += QStringLiteral(".json");
    settings.setValue(kLastDirKey, QFileInfo(path).absolutePath());
    try {
        fv::writeColorMap(map_.name().empty() ? fv::ColorMap(map_.stops(), "colormap") : map_, toPath(path));
    } catch (const std::exception& e) {
        QMessageBox::warning(this, tr("Export Colour Map"), QString::fromUtf8(e.what()));
    }
}

void GradientEditor::openColorMapFolder() {
    auto library = fv::ColorMapLibrary::shared();
    const fs::path dir = library->directory().empty() ? fv::ColorMapLibrary::defaultDirectory() : library->directory();
    std::error_code ec;
    fs::create_directories(dir, ec);
    QDesktopServices::openUrl(QUrl::fromLocalFile(toQString(dir)));
}

void GradientEditor::contextMenuEvent(QContextMenuEvent* event) {
    QMenu menu(this);
    const int index = stopAt(event->pos());
    if (index >= 0) {
        menu.addAction(tr("Change colour…"), this, [this, index] { editStopColour(index); });
        QAction* remove = menu.addAction(tr("Remove stop"), this, [this, index] { removeStop(index); });
        remove->setEnabled(map_.stops().size() > 2);
    } else {
        menu.addAction(tr("Reverse"), this, &GradientEditor::reverse);
        menu.addSeparator();
        const auto pick = [this](QMenu* into, const fv::ColorMap& map) {
            QAction* action = into->addAction(QIcon(swatch(map, QSize(48, 12))), QString::fromStdString(map.name()));
            action->setCheckable(true);
            action->setChecked(map.name() == map_.name() && map == map_);
            connect(action, &QAction::triggered, this, [this, map] {
                dragIndex_ = -1;
                setColorMap(map);
                emit colorMapChanged(map_);
            });
        };
        for (const std::string& name : fv::ColorMap::presetNames()) pick(&menu, fv::ColorMap::preset(name));

        const auto library = fv::ColorMapLibrary::shared();
        QMenu* own = menu.addMenu(tr("My Colour Maps"));
        for (const std::string& name : library->ownNames())
            if (const auto map = library->find(name)) pick(own, *map);
        if (library->ownNames().empty()) own->addAction(tr("None yet: save or load one"))->setEnabled(false);
        own->addSeparator();
        own->addAction(tr("Open Colour Map Folder"), this, &GradientEditor::openColorMapFolder);

        menu.addSeparator();
        menu.addAction(tr("Load Colour Map…"), this, &GradientEditor::loadColorMap);
        menu.addAction(tr("Save to My Colour Maps…"), this, &GradientEditor::saveColorMap);
        menu.addAction(tr("Export Colour Map…"), this, &GradientEditor::exportColorMap);
    }
    menu.exec(event->globalPos());
}

} // namespace fv::ui
