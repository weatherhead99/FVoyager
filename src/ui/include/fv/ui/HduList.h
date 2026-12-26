#pragma once

#include "fv/core/io/ImageFile.h"
#include "fv/ui/export.h"

#include <QTreeWidget>

#include <vector>

namespace fv::ui {

/// Lists the HDUs of a FITS file: index, EXTNAME, kind, size, pixel type.
/// Selecting a row (click or arrow keys) emits hduSelected; the HDU that is
/// currently displayed is shown in bold. HDUs without image data are listed
/// too (their header can still be inspected) but shown greyed out.
class FV_UI_EXPORT HduList : public QTreeWidget {
    Q_OBJECT

public:
    explicit HduList(QWidget* parent = nullptr);

    void setHdus(const std::vector<fv::io::ImageFileEntry>& hdus);
    void clearHdus();

    /// Marks `hdu` as the displayed one and selects it (without emitting).
    void setDisplayedHdu(int hdu);

    /// Next/previous HDU with image data after `from` (wrapping); -1 if none.
    int nextImageHdu(int from, int step) const;

signals:
    void hduSelected(int hdu);
    /// Right-click ▸ Show in New View on an entry with an image.
    void showInNewViewRequested(int hdu);

protected:
    /// A right-click opens the menu without selecting (and so showing) the entry.
    void mousePressEvent(QMouseEvent* event) override;

private:
    std::vector<fv::io::ImageFileEntry> hdus_;
};

} // namespace fv::ui
