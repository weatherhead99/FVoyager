#pragma once
// The list of curves beside a SeriesPlot: a swatch of each one's colour,
// ticks, and several of them selected at once (Shift, Ctrl) to delete,
// recolour or highlight together. The panels fill it with their own entries.

#include "fv/ui/export.h"

#include <QColor>
#include <QIcon>
#include <QStringList>
#include <QTreeWidget>

#include <optional>
#include <vector>

namespace fv::ui {

class FV_UI_EXPORT CurveList : public QTreeWidget {
    Q_OBJECT

public:
    /// With one column, no header is shown.
    explicit CurveList(const QStringList& columns, QWidget* parent = nullptr);

    /// The selected entry clicked last, for what only one can have; null: none.
    QTreeWidgetItem* mainItem() const;

    /// A swatch for an entry; an empty space for no colour.
    static QIcon swatch(const QColor& color);

    /// The curves' colours, which stand out on the black canvas.
    static const std::vector<QColor>& colors();
    /// The first of colors() among those used least in `used`.
    static QColor freshColor(const std::vector<QColor>& used);
    /// Asks for a colour, starting from `initial`; none if cancelled.
    static std::optional<QColor> askColor(QWidget* parent, const QColor& initial, const QString& title);

signals:
    /// Other entries are selected, or another is the main one.
    void picked();
    /// Delete was pressed.
    void deleteRequested();
};

} // namespace fv::ui
