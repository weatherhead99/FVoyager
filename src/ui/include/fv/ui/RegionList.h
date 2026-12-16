#pragma once

#include "fv/core/Region.h"
#include "fv/core/Trim.h"
#include "fv/core/io/FitsSections.h"
#include "fv/ui/export.h"

#include <QColor>
#include <QTreeWidget>

#include <map>
#include <string>
#include <vector>

namespace fv::ui {

/// Lists regions grouped by name, one row per name with a visibility
/// checkbox and colour swatch: in a mosaic, "DATASEC" toggles the DATASEC of
/// every layer at once. Single regions show their description (e.g. the
/// section value); groups show their count, with the descriptions in the
/// tooltip. Right-click for Show all / Hide all, or to convert the row's
/// regions to ROIs (one per region) to measure them.
///
/// *SEC keywords that look like sections but cannot be read (non-standard
/// syntax) are listed greyed out below, with the reason in their tooltip.
///
/// Visibility and colours the user chooses (right-click ▸ Colour…, or
/// double-click a row) are remembered by name, so switching to another HDU
/// or mosaic with the same keywords keeps them. ROI colours are not kept
/// here: they are asked for with roiColorRequested (they live with the ROI).
///
/// Right-click ▸ Show Only / Trim Off asks to trim what is shown by a row's
/// regions (trimRequested); rows in use say so, and Undo Trimming undoes
/// all trimming. Regions in another frame (dashed, e.g. the DETSEC of a
/// single image) cannot be used.
class FV_UI_EXPORT RegionList : public QTreeWidget {
    Q_OBJECT

public:
    explicit RegionList(QWidget* parent = nullptr);

    /// Replaces the list, applying remembered visibility; emits regionsChanged.
    void setRegions(std::vector<fv::Region> regions);
    const std::vector<fv::Region>& regions() const { return regions_; }
    /// Header sections that could not be read; shown as greyed rows.
    void setUnreadableSections(std::vector<fv::io::UnreadableSection> sections);
    /// The trimming in effect, to mark the rows it uses.
    void setTrims(std::vector<fv::Trim> trims);

signals:
    /// The full list (visible and hidden), after any change.
    void regionsChanged(const std::vector<fv::Region>& regions);
    /// Right-click ▸ Convert to ROI on a row: its regions (not ROIs).
    void convertToRoisRequested(const std::vector<fv::Region>& regions);
    /// The user picked a colour for the ROI of that name.
    void roiColorRequested(const QString& name, const QColor& color);
    /// Right-click ▸ Show Only / Trim Off on a row (again: undo that step).
    void trimRequested(const QString& name, fv::TrimMode mode);
    /// Right-click ▸ Undo Trimming.
    void trimsResetRequested();

protected:
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    void rebuild();
    void setVisible(const std::string& name, bool visible);
    void setAllVisible(bool visible);
    /// Asks for a colour for the row's regions (ROIs: roiColorRequested).
    void chooseColor(std::size_t row);
    void resetColor(const std::string& name);
    void applyColors();

    std::vector<fv::Region> regions_;
    std::vector<fv::io::UnreadableSection> unreadable_;
    std::vector<std::string> names_;                 // one per row, first-seen order
    std::map<std::string, bool> chosenVisibility_;   // by region name
    std::map<std::string, fv::Rgba> chosenColor_;    // by region name (not ROIs)
    std::vector<fv::Rgba> originalColors_;           // as given, per region
    std::vector<fv::Trim> trims_;
};

} // namespace fv::ui
