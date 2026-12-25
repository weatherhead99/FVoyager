#pragma once
// File ▸ Export ▸ Image… and Copy Image (docs/DESIGN.md §12, "Exporting the
// rendered image"): what the canvas shows, re-rendered at a chosen size
// (CanvasView::renderExport) and saved as PNG, JPEG, TIFF, WebP or PDF, or
// put on the clipboard.

#include "fv/core/remote/RemoteApi.h"
#include "fv/ui/CanvasView.h"
#include "fv/ui/ImageView.h"

#include <QDialog>
#include <QImage>
#include <QRectF>
#include <QSize>
#include <QString>

#include <functional>
#include <optional>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QIODevice;
class QJsonObject;
class QLabel;
class QPushButton;
class QSpinBox;

namespace fv::app {

/// Waits for tiles during an export, as CanvasView::renderExport's `wait`.
using ExportWait = std::function<bool(int done, int total)>;

/// Largest export: pixels per side, and pixels in all.
inline constexpr int kExportMaxSide = 16384;
inline constexpr double kExportMaxPixels = 200.0 * 1024 * 1024;   // ~800 MB as 32-bit pixels

/// The file's size for an image `imageSize`: wider by the colour bar, if any.
QSize exportOutputSize(const ui::CanvasView& canvas, const ui::CanvasView::ExportOptions& options, QSize imageSize);

/// Renders the export with the image `imageSize` (the colour bar added on
/// the right), as ARGB32 premultiplied pixels; nothing if cancelled or out
/// of memory (`error` says which).
std::optional<QImage> renderExportImage(ui::CanvasView& canvas, const ui::CanvasView::ExportOptions& options,
                                        QSize imageSize, const ExportWait& wait, QString& error);

/// Renders and writes the export to `device` as `format`: png, jpg/jpeg,
/// tiff/tif, webp (if this Qt writes it) or pdf (the image as pixels at
/// 300 dpi, overlays as vectors, `title` its document title if given).
/// Returns false if cancelled or failed, `error` empty if cancelled.
bool writeExport(QIODevice& device, const QString& format, ui::CanvasView& canvas,
                 const ui::CanvasView::ExportOptions& options, QSize imageSize, const ExportWait& wait,
                 QString& error, const QString& title = QString());

/// The formats writeExport() takes, in this build.
QStringList exportFormats();

/// Python's viewer.export_image(): the remote method canvas.export. Params:
/// area ("view" or "image"), zoom or width or height, overlays,
/// scale_overlays, colorbar, axes, scale_bar, format (an exportFormats() name,
/// or "rgba" for raw pixels) and timeout (seconds to wait for tiles). Replies
/// with the width, height and format, and the bytes as the uint8 array
/// "data": the encoded file, or RGBA rows from the top. The colour bar and
/// scale bar come from `view`'s display settings and world coordinates.
/// `busy` is set while one is drawn: a second one is refused.
remote::PluginResult remoteExport(ui::ImageView& view, const QJsonObject& params, bool& busy);

class ExportImageDialog : public QDialog {
    Q_OBJECT

public:
    /// Exports `view`'s canvas, with its levels and colour map for the colour
    /// bar and its world coordinates for the scale bar. `directory`: where
    /// the save dialog starts.
    ExportImageDialog(ui::ImageView& view, QString directory, QWidget* parent = nullptr);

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

    ui::CanvasView::ExportOptions options() const;

    ui::ImageView& view_;
    ui::CanvasView& canvas_;
    QString directory_;
    bool syncing_ = false;

    QComboBox* area_ = nullptr;
    QDoubleSpinBox* zoom_ = nullptr;
    QSpinBox* width_ = nullptr;
    QSpinBox* height_ = nullptr;
    QCheckBox* overlays_ = nullptr;
    QCheckBox* scaleOverlays_ = nullptr;
    QCheckBox* colorBar_ = nullptr;
    QCheckBox* axes_ = nullptr;
    QCheckBox* scaleBar_ = nullptr;
    QLabel* info_ = nullptr;
    QPushButton* exportButton_ = nullptr;
};

} // namespace fv::app
