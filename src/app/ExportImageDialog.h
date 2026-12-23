#pragma once
// File ▸ Export Image… and Copy Image (docs/DESIGN.md §12, "Exporting the
// rendered image"): what the canvas shows, re-rendered at a chosen size
// (CanvasView::renderExport) and saved as PNG, JPEG, TIFF, WebP or PDF, or
// put on the clipboard.

#include "fv/ui/CanvasView.h"

#include <QDialog>
#include <QImage>
#include <QRectF>
#include <QString>

#include <optional>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSpinBox;

namespace fv::app {

class ExportImageDialog : public QDialog {
    Q_OBJECT

public:
    /// `directory`: where the save dialog starts.
    ExportImageDialog(ui::CanvasView& canvas, QString directory, QWidget* parent = nullptr);

    /// The folder of the last file written (for the caller to remember).
    const QString& directory() const { return directory_; }

    /// The visible area at screen size, overlays as shown, for the clipboard;
    /// nothing if cancelled or there is no image.
    static std::optional<QImage> renderVisible(ui::CanvasView& canvas, QWidget* parent);

private:
    QRectF area() const;
    void areaChanged();              ///< a new area: its default zoom
    void setZoom(double zoom);       ///< updates width and height
    void updateSize();
    void exportImage();

    ui::CanvasView& canvas_;
    QString directory_;
    bool syncing_ = false;

    QComboBox* area_ = nullptr;
    QDoubleSpinBox* zoom_ = nullptr;
    QSpinBox* width_ = nullptr;
    QSpinBox* height_ = nullptr;
    QCheckBox* overlays_ = nullptr;
    QCheckBox* scaleOverlays_ = nullptr;
    QLabel* info_ = nullptr;
    QPushButton* exportButton_ = nullptr;
};

} // namespace fv::app
