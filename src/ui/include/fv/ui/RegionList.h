#pragma once

#include "fv/core/Region.h"
#include "fv/core/Trim.h"
#include "fv/core/io/HeaderSections.h"
#include "fv/ui/export.h"

#include <QColor>
#include <QTreeWidget>

#include <map>
#include <optional>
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
/// Visibility, colours and styles the user chooses (right-click ▸ Colour…,
/// Line Style, Line Width, Fill; or double-click a row for the colour) are
/// remembered by name, so switching to another HDU or mosaic with the same
/// keywords keeps them. ROI colours and styles are not kept here: they are
/// asked for with roiColorRequested / roiStyleRequested (they live with the
/// ROI).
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
    /// Replaces only the regions from `source` (e.g. layer outlines after a
    /// trim), keeping the others as they are; emits regionsChanged.
    void replaceRegions(const std::string& source, std::vector<fv::Region> regions);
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
    /// The user picked a line style, width or fill for the ROI of that name.
    void roiStyleRequested(const QString& name, const fv::RegionStyle& style);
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
    /// Applies a style picked for the row (ROIs: roiStyleRequested),
    /// remembering what differs from `current`.
    void chooseStyle(std::size_t row, const fv::RegionStyle& current, const fv::RegionStyle& style);
    void resetStyle(const std::string& name);
    void applyStyles();

    /// What the user chose for a name; unset parts keep each region's own.
    struct StyleChoice {
        std::optional<fv::Rgba> color;
        std::optional<fv::LineStyle> line;
        std::optional<double> lineWidth;
        std::optional<fv::Rgba> fill;
    };

    std::vector<fv::Region> regions_;
    std::vector<fv::io::UnreadableSection> unreadable_;
    std::vector<std::string> names_;                 // one per row, first-seen order
    std::map<std::string, bool> chosenVisibility_;   // by region name
    std::map<std::string, StyleChoice> chosenStyle_;   // by region name (not ROIs)
    std::vector<fv::RegionStyle> originalStyles_;      // as given, per region
    std::vector<fv::Trim> trims_;
};

} // namespace fv::ui
