#pragma once

#include "fv/core/Region.h"
#include "fv/core/Roi.h"
#include "fv/ui/export.h"

#include <QColor>
#include <QWidget>

#include <map>
#include <vector>

class QTableWidget;

namespace fv::ui {

/// Table of ROIs with their geometry and statistics (one row each): name,
/// pixel ranges, size, valid-pixel count, mean, median, standard deviation, median absolute deviation,
/// minimum, maximum and sum. Selecting a row selects the ROI; right-click to
/// rename, recolour, restyle (line, fill), delete or copy (double-click the name for the colour); Delete removes the selected ROI.
class FV_UI_EXPORT RoiPanel : public QWidget {
    Q_OBJECT

public:
    explicit RoiPanel(QWidget* parent = nullptr);

    /// Replaces the rows; `stats[i]` belongs to `rois[i]`.
    void setRois(const std::vector<fv::Region>& rois, const std::vector<fv::RoiStats>& stats);
    /// Updates one row in place (e.g. while the ROI is dragged); unknown names are ignored.
    void updateRoi(const fv::Region& roi, const fv::RoiStats& stats);
    /// Selects the row of `name` (empty: none); emits nothing.
    void selectRoi(const QString& name);
    int count() const;

signals:
    void roiSelected(const QString& name);
    void deleteRequested(const QString& name);
    /// Set Levels from ROI: auto levels from this ROI's pixels.
    void levelsRequested(const QString& name);
    void deleteAllRequested();
    void renameRequested(const QString& name, const QString& newName);
    void colorRequested(const QString& name, const QColor& color);
    /// Right-click ▸ Line Style / Line Width / Fill: the ROI's new style.
    void styleRequested(const QString& name, const fv::RegionStyle& style);
    /// Right-click ▸ Copy to All Images: put the ROI (all if `name` is
    /// empty) on every other open image at the same place.
    void copyToAllRequested(const QString& name);

protected:
    void contextMenuEvent(QContextMenuEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void fillRow(int row, const fv::Region& roi, const fv::RoiStats& stats);
    int rowOf(const QString& name) const;
    QString selectedName() const;
    void copyRows(bool all) const;
    void chooseColor(int row);

    QTableWidget* table_ = nullptr;
    std::map<QString, fv::RegionStyle> styles_;   // by ROI name, for the style menus
};

} // namespace fv::ui
