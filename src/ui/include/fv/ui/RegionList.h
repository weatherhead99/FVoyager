#pragma once

#include "fv/core/Region.h"
#include "fv/ui/export.h"

#include <QTreeWidget>

#include <map>
#include <string>
#include <vector>

namespace fv::ui {

/// Lists regions with a visibility checkbox and colour swatch each, plus
/// their description (e.g. the section value) and source. Right-click for
/// Show all / Hide all.
///
/// Visibility the user chooses is remembered by region name, so switching
/// to another HDU with the same keywords (DATASEC, BIASSEC, …) keeps it.
class FV_UI_EXPORT RegionList : public QTreeWidget {
    Q_OBJECT

public:
    explicit RegionList(QWidget* parent = nullptr);

    /// Replaces the list, applying remembered visibility; emits regionsChanged.
    void setRegions(std::vector<fv::Region> regions);
    const std::vector<fv::Region>& regions() const { return regions_; }

signals:
    /// The full list (visible and hidden), after any change.
    void regionsChanged(const std::vector<fv::Region>& regions);

protected:
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    void rebuild();
    void setAllVisible(bool visible);

    std::vector<fv::Region> regions_;
    std::map<std::string, bool> chosenVisibility_;   // by region name
};

} // namespace fv::ui
