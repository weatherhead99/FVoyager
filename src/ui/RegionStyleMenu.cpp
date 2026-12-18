#include "fv/ui/RegionStyleMenu.h"

#include <QAction>
#include <QActionGroup>
#include <QColorDialog>
#include <QInputDialog>
#include <QMenu>
#include <QPainter>
#include <QPixmap>

#include <cmath>
#include <utility>

namespace fv::ui {

namespace {

QColor toQColor(fv::Rgba c) { return QColor(c.r, c.g, c.b, c.a); }
fv::Rgba toRgba(const QColor& c, int alpha) {
    return fv::Rgba{static_cast<std::uint8_t>(c.red()), static_cast<std::uint8_t>(c.green()),
                    static_cast<std::uint8_t>(c.blue()), static_cast<std::uint8_t>(alpha)};
}

Qt::PenStyle penStyle(fv::LineStyle s) {
    switch (s) {
    case fv::LineStyle::Dashed: return Qt::DashLine;
    case fv::LineStyle::Dotted: return Qt::DotLine;
    case fv::LineStyle::DashDot: return Qt::DashDotLine;
    default: return Qt::SolidLine;
    }
}

constexpr int kDefaultOpacity = 64;   // 25 %, when a fill is first chosen

/// A short line in the style, for the Line Style entries.
QIcon lineIcon(fv::LineStyle s) {
    QPixmap pixmap(28, 12);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    QPen pen(Qt::black, 1.5, penStyle(s));
    painter.setPen(pen);
    painter.drawLine(QPointF(1, 6), QPointF(27, 6));
    return QIcon(pixmap);
}

} // namespace

QPen regionPen(const fv::RegionStyle& style, double extraWidth) {
    QColor colour = toQColor(style.color);
    colour.setAlpha(255);
    QPen pen(colour, style.effectiveLineWidth() + extraWidth, penStyle(style.effectiveLine()));
    pen.setCosmetic(true);
    return pen;
}

QBrush regionBrush(const fv::RegionStyle& style) {
    return style.filled() ? QBrush(toQColor(style.fill)) : QBrush(Qt::NoBrush);
}

QIcon regionSwatch(const fv::RegionStyle& style, int size) {
    QPixmap pixmap(size, size);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    QPen pen = regionPen(style);
    pen.setWidthF(std::min(pen.widthF() + 0.5, 3.0));
    painter.setPen(pen);
    painter.setBrush(regionBrush(style));
    painter.drawRect(QRectF(1.5, 1.5, size - 3, size - 3));
    return QIcon(pixmap);
}

void addRegionStyleMenus(QMenu& menu, const fv::RegionStyle& current,
                         std::function<void(const fv::RegionStyle&)> apply, QWidget* parent) {
    // Line style.
    QMenu* lines = menu.addMenu(QObject::tr("Line Style"));
    auto* lineGroup = new QActionGroup(lines);
    const std::pair<fv::LineStyle, QString> lineStyles[] = {
        {fv::LineStyle::Default, current.dashed ? QObject::tr("Default (dashed)") : QObject::tr("Default (solid)")},
        {fv::LineStyle::Solid, QObject::tr("Solid")},
        {fv::LineStyle::Dashed, QObject::tr("Dashed")},
        {fv::LineStyle::Dotted, QObject::tr("Dotted")},
        {fv::LineStyle::DashDot, QObject::tr("Dash-dot")},
    };
    for (const auto& [line, text] : lineStyles) {
        QAction* a = lines->addAction(line == fv::LineStyle::Default ? QIcon() : lineIcon(line), text);
        a->setCheckable(true);
        a->setChecked(current.line == line);
        lineGroup->addAction(a);
        QObject::connect(a, &QAction::triggered, lines, [apply, current, line = line] {
            fv::RegionStyle s = current;
            s.line = line;
            apply(s);
        });
    }

    // Line width.
    QMenu* widths = menu.addMenu(QObject::tr("Line Width"));
    auto* widthGroup = new QActionGroup(widths);
    for (double w : {0.0, 1.0, 2.0, 3.0, 4.0, 6.0}) {
        const QString text = w == 0.0 ? QObject::tr("Default (%1 px)").arg(fv::RegionStyle::kDefaultLineWidth)
                                      : QObject::tr("%1 px").arg(w);
        QAction* a = widths->addAction(text);
        a->setCheckable(true);
        a->setChecked(w == 0.0 ? current.lineWidth <= 0.0 : current.lineWidth == w);
        widthGroup->addAction(a);
        QObject::connect(a, &QAction::triggered, widths, [apply, current, w] {
            fv::RegionStyle s = current;
            s.lineWidth = w;
            apply(s);
        });
    }

    // Fill: colour and opacity.
    QMenu* fill = menu.addMenu(QObject::tr("Fill"));
    const int opacity = current.filled() ? current.fill.a : kDefaultOpacity;
    QAction* none = fill->addAction(QObject::tr("None"));
    none->setCheckable(true);
    none->setChecked(!current.filled());
    QObject::connect(none, &QAction::triggered, fill, [apply, current] {
        fv::RegionStyle s = current;
        s.fill = fv::Rgba{0, 0, 0, 0};
        apply(s);
    });
    const fv::Rgba lineColour{current.color.r, current.color.g, current.color.b, static_cast<std::uint8_t>(opacity)};
    QAction* same = fill->addAction(QObject::tr("Line Colour"));
    same->setCheckable(true);
    same->setChecked(current.filled() && current.fill.r == current.color.r && current.fill.g == current.color.g &&
                     current.fill.b == current.color.b);
    QObject::connect(same, &QAction::triggered, fill, [apply, current, lineColour] {
        fv::RegionStyle s = current;
        s.fill = lineColour;
        apply(s);
    });
    fill->addAction(QObject::tr("Colour…"), fill, [apply, current, opacity, parent] {
        const QColor start = current.filled() ? QColor(current.fill.r, current.fill.g, current.fill.b)
                                              : QColor(current.color.r, current.color.g, current.color.b);
        const QColor c = QColorDialog::getColor(start, parent, QObject::tr("Fill colour"));
        if (!c.isValid()) return;
        fv::RegionStyle s = current;
        s.fill = toRgba(c, opacity);
        apply(s);
    });
    fill->addSeparator();
    QMenu* opacityMenu = fill->addMenu(QObject::tr("Opacity"));
    auto* opacityGroup = new QActionGroup(opacityMenu);
    const int percent = static_cast<int>(std::lround(opacity * 100.0 / 255.0));
    bool matched = false;
    for (int p : {10, 20, 30, 40, 50, 75, 100}) {
        QAction* a = opacityMenu->addAction(QObject::tr("%1 %").arg(p));
        a->setCheckable(true);
        a->setChecked(current.filled() && percent == p);
        matched = matched || a->isChecked();
        opacityGroup->addAction(a);
        QObject::connect(a, &QAction::triggered, opacityMenu, [apply, current, lineColour, p] {
            fv::RegionStyle s = current;
            if (!s.filled()) s.fill = lineColour;   // a fill in the line's colour
            s.fill.a = static_cast<std::uint8_t>(std::lround(p * 255.0 / 100.0));
            apply(s);
        });
    }
    QAction* other = opacityMenu->addAction(matched || !current.filled() ? QObject::tr("Other…")
                                                                         : QObject::tr("Other (%1 %)…").arg(percent));
    other->setCheckable(true);
    other->setChecked(current.filled() && !matched);
    opacityGroup->addAction(other);
    QObject::connect(other, &QAction::triggered, opacityMenu, [apply, current, lineColour, percent, parent] {
        bool ok = false;
        const int p = QInputDialog::getInt(parent, QObject::tr("Fill opacity"), QObject::tr("Opacity (%):"),
                                           current.filled() ? percent : 25, 1, 100, 5, &ok);
        if (!ok) return;
        fv::RegionStyle s = current;
        if (!s.filled()) s.fill = lineColour;
        s.fill.a = static_cast<std::uint8_t>(std::lround(p * 255.0 / 100.0));
        apply(s);
    });
}

} // namespace fv::ui
