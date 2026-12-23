#include "ExportImageDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QBuffer>
#include <QElapsedTimer>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QImageWriter>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QProgressDialog>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScopeGuard>
#include <QSettings>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <utility>

namespace fv::app {

namespace {

constexpr int kMaxSide = kExportMaxSide;
constexpr double kMaxPixels = kExportMaxPixels;
constexpr double kPdfDpi = 300.0;                // PDF: an output pixel is 1/300 inch

/// Runs `render` with a progress dialog while tiles are fetched or computed.
template <class Render>
auto withProgress(QWidget* parent, Render render) {
    QProgressDialog progress(QObject::tr("Rendering the image…"), QObject::tr("Cancel"), 0, 1, parent);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(400);
    progress.setValue(0);
    return render([&](int done, int total) {
        progress.setMaximum(total);
        progress.setValue(done);
        // Let tiles arrive: a short pause in an event loop, not a busy wait.
        QEventLoop loop;
        QTimer::singleShot(25, &loop, &QEventLoop::quit);
        loop.exec();
        return !progress.wasCanceled();
    });
}

QString normalFormat(const QString& format) {
    const QString f = format.toLower();
    if (f == QLatin1String("jpeg")) return QStringLiteral("jpg");
    if (f == QLatin1String("tif")) return QStringLiteral("tiff");
    return f;
}

/// "PNG (*.png);;…" for the formats this Qt can write, PDF last.
QStringList filters() {
    const QList<QByteArray> formats = QImageWriter::supportedImageFormats();
    QStringList list{QObject::tr("PNG image (*.png)"), QObject::tr("JPEG image (*.jpg *.jpeg)")};
    if (formats.contains("tiff")) list << QObject::tr("TIFF image (*.tif *.tiff)");
    if (formats.contains("webp")) list << QObject::tr("WebP image (*.webp)");
    list << QObject::tr("PDF document (*.pdf)");
    return list;
}

} // namespace

QStringList exportFormats() {
    const QList<QByteArray> formats = QImageWriter::supportedImageFormats();
    QStringList list{QStringLiteral("png"), QStringLiteral("jpg")};
    if (formats.contains("tiff")) list << QStringLiteral("tiff");
    if (formats.contains("webp")) list << QStringLiteral("webp");
    list << QStringLiteral("pdf");
    return list;
}

QSize exportOutputSize(const ui::CanvasView& canvas, const ui::CanvasView::ExportOptions& options, QSize imageSize) {
    const QMargins m = canvas.exportMargins(options, QSizeF(imageSize));
    return {imageSize.width() + m.left() + m.right(), imageSize.height() + m.top() + m.bottom()};
}

namespace {

/// Where the image goes on the device: inside the colour bar's and axes' margins.
QRectF exportImageRect(const ui::CanvasView& canvas, const ui::CanvasView::ExportOptions& options, QSize imageSize) {
    const QMargins m = canvas.exportMargins(options, QSizeF(imageSize));
    return {QPointF(m.left(), m.top()), QSizeF(imageSize)};
}

} // namespace

std::optional<QImage> renderExportImage(ui::CanvasView& canvas, const ui::CanvasView::ExportOptions& options,
                                        QSize imageSize, const ExportWait& wait, QString& error) {
    error.clear();
    const QSize size = exportOutputSize(canvas, options, imageSize);
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    if (image.isNull()) {
        error = QObject::tr("not enough memory for a %1 × %2 image").arg(size.width()).arg(size.height());
        return std::nullopt;
    }
    QPainter painter(&image);
    const bool done = canvas.renderExport(painter, exportImageRect(canvas, options, imageSize), options, wait);
    painter.end();
    if (!done) return std::nullopt;
    return image;
}

bool writeExport(QIODevice& device, const QString& format, ui::CanvasView& canvas,
                 const ui::CanvasView::ExportOptions& options, QSize imageSize, const ExportWait& wait,
                 QString& error, const QString& title) {
    error.clear();
    const QString f = normalFormat(format);
    if (!exportFormats().contains(f)) {
        error = QObject::tr("cannot write '%1' images (%2)").arg(format, exportFormats().join(QStringLiteral(", ")));
        return false;
    }
    if (f == QLatin1String("pdf")) {
        const QSize size = exportOutputSize(canvas, options, imageSize);
        QPdfWriter pdf(&device);
        pdf.setCreator(QStringLiteral("FVoyager"));
        if (!title.isEmpty()) pdf.setTitle(title);
        pdf.setResolution(static_cast<int>(kPdfDpi));
        pdf.setPageMargins(QMarginsF(0, 0, 0, 0));
        pdf.setPageSize(QPageSize(QSizeF(size.width() * 72.0 / kPdfDpi, size.height() * 72.0 / kPdfDpi),
                                  QPageSize::Point, QString(), QPageSize::ExactMatch));
        QPainter painter;
        if (!painter.begin(&pdf)) {
            error = QObject::tr("cannot write the PDF");
            return false;
        }
        const bool done = canvas.renderExport(painter, exportImageRect(canvas, options, imageSize), options, wait);
        painter.end();
        return done;
    }
    std::optional<QImage> image = renderExportImage(canvas, options, imageSize, wait, error);
    if (!image) return false;
    if (f == QLatin1String("jpg")) *image = image->convertToFormat(QImage::Format_RGB32);
    QImageWriter writer(&device, f.toLatin1());
    if (f == QLatin1String("jpg") || f == QLatin1String("webp")) writer.setQuality(95);
    if (!writer.write(*image)) {
        error = writer.errorString();
        return false;
    }
    return true;
}

remote::PluginResult remoteExport(ui::ImageView& view, const QJsonObject& params, bool& busy) {
    using remote::RemoteError;
    ui::CanvasView& canvas = *view.canvas();
    const auto bad = [](const std::string& message) {
        return RemoteError(RemoteError::Code::BadRequest, "export: " + message);
    };
    static const QStringList known{"area",     "zoom", "width",     "height", "overlays", "scale_overlays",
                                   "colorbar", "axes", "scale_bar", "format", "timeout"};
    for (auto it = params.begin(); it != params.end(); ++it)
        if (!known.contains(it.key()))
            throw bad("unknown parameter '" + it.key().toStdString() + "' (" + known.join(", ").toStdString() + ")");
    const auto flag = [&](const char* key, bool fallback) {
        const QJsonValue v = params.value(QLatin1String(key));
        if (v.isUndefined() || v.isNull()) return fallback;
        if (!v.isBool()) throw bad(std::string("'") + key + "' must be true or false");
        return v.toBool();
    };
    const auto positive = [&](const char* key) -> std::optional<double> {
        const QJsonValue v = params.value(QLatin1String(key));
        if (v.isUndefined() || v.isNull()) return std::nullopt;
        if (!v.isDouble() || !std::isfinite(v.toDouble()) || v.toDouble() <= 0.0)
            throw bad(std::string("'") + key + "' must be a positive number");
        return v.toDouble();
    };

    const QString areaName = params.value(QLatin1String("area")).toString(QStringLiteral("view"));
    if (areaName != QLatin1String("view") && areaName != QLatin1String("image"))
        throw bad("'area' must be \"view\" or \"image\"");
    if (canvas.layersBounds().isEmpty()) throw RemoteError(RemoteError::Code::NotFound, "export: no image is shown");
    ui::CanvasView::ExportOptions options;
    options.area = areaName == QLatin1String("image") ? canvas.layersBounds() : canvas.viewRect();
    const QRectF a = options.area;
    if (!(a.width() > 0.0 && a.height() > 0.0)) throw RemoteError(RemoteError::Code::NotFound, "export: no image is shown");
    options.overlays = flag("overlays", true);
    options.scaleOverlays = flag("scale_overlays", true);
    if (flag("colorbar", false)) options.colorBar = view.displaySettings();
    options.axes = flag("axes", false);
    if (flag("scale_bar", false)) options.scaleBar = view.exportScaleBar(a);

    const std::optional<double> zoomParam = positive("zoom"), width = positive("width"), height = positive("height");
    if (int(zoomParam.has_value()) + int(width.has_value()) + int(height.has_value()) > 1)
        throw bad("give at most one of 'zoom', 'width' and 'height'");
    double zoom = areaName == QLatin1String("view") ? canvas.canvas()->width() / a.width() : 1.0;
    if (zoomParam) zoom = *zoomParam;
    if (width) zoom = *width / a.width();
    if (height) zoom = *height / a.height();
    const QSize imageSize(std::max(1, static_cast<int>(std::lround(a.width() * zoom))),
                          std::max(1, static_cast<int>(std::lround(a.height() * zoom))));
    const QSize outputSize = exportOutputSize(canvas, options, imageSize);
    if (outputSize.width() > kMaxSide || outputSize.height() > kMaxSide ||
        double(outputSize.width()) * outputSize.height() > kMaxPixels)
        throw bad("too large: " + std::to_string(outputSize.width()) + " x " + std::to_string(outputSize.height()) +
                  " pixels, at most " + std::to_string(kMaxSide) + " per side and " +
                  std::to_string(static_cast<int>(kMaxPixels / (1024 * 1024))) + " megapixels");

    const QJsonValue formatValue = params.value(QLatin1String("format"));
    if (!formatValue.isUndefined() && !formatValue.isNull() && !formatValue.isString())
        throw bad("'format' must be a string");
    const QString format = normalFormat(formatValue.toString(QStringLiteral("png")));
    if (format != QLatin1String("rgba") && !exportFormats().contains(format))
        throw bad("unknown format '" + format.toStdString() + "' (rgba, " +
                  exportFormats().join(QStringLiteral(", ")).toStdString() + ")");
    const double timeout = positive("timeout").value_or(60.0);

    if (busy) throw RemoteError(RemoteError::Code::Unsupported, "export: another export is being drawn");
    busy = true;
    const auto release = qScopeGuard([&busy] { busy = false; });
    QElapsedTimer clock;
    clock.start();
    bool timedOut = false;
    const ExportWait wait = [&](int, int) {
        if (clock.elapsed() > timeout * 1000.0) {
            timedOut = true;
            return false;
        }
        QEventLoop loop;   // let tiles arrive
        QTimer::singleShot(25, &loop, &QEventLoop::quit);
        loop.exec();
        return true;
    };

    QByteArray bytes;
    QString error;
    bool done = false;
    if (format == QLatin1String("rgba")) {
        if (std::optional<QImage> image = renderExportImage(canvas, options, imageSize, wait, error)) {
            const QImage rgba = image->convertToFormat(QImage::Format_RGBA8888);
            const qsizetype row = qsizetype(rgba.width()) * 4;
            bytes.resize(row * rgba.height());
            for (int y = 0; y < rgba.height(); ++y)
                std::memcpy(bytes.data() + row * y, rgba.constScanLine(y), static_cast<std::size_t>(row));
            done = true;
        }
    } else {
        QBuffer buffer(&bytes);
        buffer.open(QIODevice::WriteOnly);
        done = writeExport(buffer, format, canvas, options, imageSize, wait, error);
    }
    if (timedOut)
        throw RemoteError(RemoteError::Code::Internal,
                          "export: the tiles were not ready within " + std::to_string(int(std::lround(timeout))) +
                              " s (pass a longer timeout)");
    if (!done || bytes.isEmpty())
        throw RemoteError(RemoteError::Code::Internal,
                          "export: " + (error.isEmpty() ? std::string("cancelled") : error.toStdString()));

    dip::Image data({static_cast<dip::uint>(bytes.size())}, 1, dip::DT_UINT8);
    std::memcpy(data.Origin(), bytes.constData(), static_cast<std::size_t>(bytes.size()));
    const QJsonObject reply{{"width", outputSize.width()},
                            {"height", outputSize.height()},
                            {"format", format},
                            {"zoom", zoom},
                            {"area", QJsonArray{a.left(), a.top(), a.width(), a.height()}}};
    remote::PluginResult result;
    result.json = QJsonDocument(reply).toJson(QJsonDocument::Compact).toStdString();
    result.arrays.push_back({"data", data, {}, {}, {}});
    return result;
}

ExportImageDialog::ExportImageDialog(ui::ImageView& view, QString directory, QWidget* parent)
    : QDialog(parent), view_(view), canvas_(*view.canvas()), directory_(std::move(directory)) {
    setWindowTitle(tr("Export Image"));

    area_ = new QComboBox;
    area_->addItem(tr("Visible area"), QStringLiteral("view"));
    area_->addItem(tr("Whole image"), QStringLiteral("image"));
    area_->setToolTip(tr("What is exported: the part of the image on screen, or every visible layer"));
    zoom_ = new QDoubleSpinBox;
    zoom_->setRange(0.001, 64.0);
    zoom_->setDecimals(3);
    zoom_->setSingleStep(0.25);
    zoom_->setSuffix(tr(" ×"));
    zoom_->setToolTip(tr("Output pixels per image pixel: 1 shows each image pixel as one pixel of the file.\n"
                         "The image is drawn again at this size, not copied from the screen."));
    width_ = new QSpinBox;
    height_ = new QSpinBox;
    for (QSpinBox* box : {width_, height_}) {
        box->setRange(1, kMaxSide);
        box->setSuffix(tr(" px"));
    }
    overlays_ = new QCheckBox(tr("Overlays"));
    overlays_->setToolTip(tr("Regions, ROIs, cut lines, CCD regions and other plugins' drawings, as shown"));
    scaleOverlays_ = new QCheckBox(tr("Scale overlays with the image"));
    scaleOverlays_->setToolTip(tr("Lines, handles and labels grow with the export as on a magnified screen;\n"
                                  "unticked they keep their screen sizes (thin lines on a large export)"));
    colorBar_ = new QCheckBox(tr("Colour bar"));
    colorBar_->setToolTip(tr("The colour map beside the image, with ticks in data values at the levels and stretch shown"));
    axes_ = new QCheckBox(tr("Axes"));
    axes_->setToolTip(tr("Ticks, labels and titles below and left of the image, in world units where the canvas shows them"));
    scaleBar_ = new QCheckBox(tr("Scale bar"));
    scaleBar_->setToolTip(tr("A bar of a round length in the lower left corner: in arcseconds, arcminutes or degrees\n"
                             "with a celestial WCS, in the world unit of a map with one, else in pixels"));
    info_ = new QLabel;
    info_->setWordWrap(true);

    auto* sizeRow = new QHBoxLayout;
    sizeRow->addWidget(width_);
    sizeRow->addWidget(new QLabel(QStringLiteral("×")));
    sizeRow->addWidget(height_);
    sizeRow->addStretch(1);
    auto* form = new QFormLayout;
    form->addRow(tr("Area"), area_);
    form->addRow(tr("Zoom"), zoom_);
    form->addRow(tr("Size"), sizeRow);
    form->addRow(QString(), overlays_);
    form->addRow(QString(), scaleOverlays_);
    form->addRow(QString(), colorBar_);
    form->addRow(QString(), axes_);
    form->addRow(QString(), scaleBar_);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    exportButton_ = buttons->addButton(tr("Export…"), QDialogButtonBox::AcceptRole);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(info_);
    layout->addWidget(buttons);

    QSettings settings;
    area_->setCurrentIndex(area_->findData(settings.value("export/area", "view").toString()));
    if (area_->currentIndex() < 0) area_->setCurrentIndex(0);
    overlays_->setChecked(settings.value("export/overlays", true).toBool());
    scaleOverlays_->setChecked(settings.value("export/scaleOverlays", true).toBool());
    scaleOverlays_->setEnabled(overlays_->isChecked());
    colorBar_->setChecked(settings.value("export/colorBar", false).toBool());
    axes_->setChecked(settings.value("export/axes", false).toBool());
    scaleBar_->setChecked(settings.value("export/scaleBar", false).toBool());
    areaChanged();

    connect(area_, &QComboBox::currentIndexChanged, this, &ExportImageDialog::areaChanged);
    connect(zoom_, &QDoubleSpinBox::valueChanged, this, [this](double z) {
        if (!syncing_) setZoom(z);
    });
    connect(width_, &QSpinBox::valueChanged, this, [this](int w) {
        if (!syncing_ && area().width() > 0.0) setZoom(w / area().width());
    });
    connect(height_, &QSpinBox::valueChanged, this, [this](int h) {
        if (!syncing_ && area().height() > 0.0) setZoom(h / area().height());
    });
    connect(overlays_, &QCheckBox::toggled, scaleOverlays_, &QWidget::setEnabled);
    connect(scaleOverlays_, &QCheckBox::toggled, this, &ExportImageDialog::updateSize);
    connect(colorBar_, &QCheckBox::toggled, this, &ExportImageDialog::updateSize);
    connect(axes_, &QCheckBox::toggled, this, &ExportImageDialog::updateSize);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(exportButton_, &QPushButton::clicked, this, &ExportImageDialog::exportImage);
}

ui::CanvasView::ExportOptions ExportImageDialog::options() const {
    ui::CanvasView::ExportOptions options;
    options.area = area();
    options.overlays = overlays_->isChecked();
    options.scaleOverlays = scaleOverlays_->isChecked();
    if (colorBar_->isChecked()) options.colorBar = view_.displaySettings();
    options.axes = axes_->isChecked();
    if (scaleBar_->isChecked()) options.scaleBar = view_.exportScaleBar(options.area);
    return options;
}

QRectF ExportImageDialog::area() const {
    return area_->currentData().toString() == QLatin1String("image") ? canvas_.layersBounds() : canvas_.viewRect();
}

void ExportImageDialog::areaChanged() {
    const QRectF a = area();
    double zoom = 1.0;   // the whole image: one file pixel per image pixel
    if (area_->currentData().toString() == QLatin1String("view") && a.width() > 0.0)
        zoom = canvas_.canvas()->width() / a.width();   // the visible area: as on screen
    // Within the limits.
    if (a.width() > 0.0 && a.height() > 0.0) {
        zoom = std::min({zoom, kMaxSide / a.width(), kMaxSide / a.height(), std::sqrt(kMaxPixels / (a.width() * a.height()))});
    }
    setZoom(zoom);
}

void ExportImageDialog::setZoom(double zoom) {
    const QRectF a = area();
    syncing_ = true;
    zoom_->setValue(zoom);
    width_->setValue(static_cast<int>(std::lround(std::clamp(a.width() * zoom, 1.0, double(kMaxSide)))));
    height_->setValue(static_cast<int>(std::lround(std::clamp(a.height() * zoom, 1.0, double(kMaxSide)))));
    syncing_ = false;
    updateSize();
}

void ExportImageDialog::updateSize() {
    const QRectF a = area();
    if (!(a.width() > 0.0 && a.height() > 0.0)) {
        info_->setText(tr("There is no image to export."));
        exportButton_->setEnabled(false);
        return;
    }
    const QSize output = exportOutputSize(canvas_, options(), QSize(width_->value(), height_->value()));
    const double w = output.width(), h = output.height();
    if (w > kMaxSide || h > kMaxSide || w * h > kMaxPixels) {
        info_->setText(tr("<span style='color:#e05050'>Too large: at most %L1 pixels per side and %L2 megapixels.</span>")
                           .arg(kMaxSide)
                           .arg(static_cast<int>(kMaxPixels / (1024 * 1024))));
        exportButton_->setEnabled(false);
        return;
    }
    info_->setText(tr("%1 × %2 image pixels (from %3, %4) → %L5 × %L6 pixels, about %L7 MB in memory while drawn.")
                       .arg(a.width(), 0, 'g', 6)
                       .arg(a.height(), 0, 'g', 6)
                       .arg(a.left() + 0.5, 0, 'g', 6)
                       .arg(a.top() + 0.5, 0, 'g', 6)
                       .arg(output.width())
                       .arg(output.height())
                       .arg(static_cast<int>(std::ceil(w * h * 4 / (1024 * 1024)))));
    exportButton_->setEnabled(true);
}

void ExportImageDialog::exportImage() {
    const QStringList list = filters();
    QString selected = list.front();
    QString path = QFileDialog::getSaveFileName(this, tr("Export Image"), directory_ + QStringLiteral("/image.png"),
                                                list.join(QStringLiteral(";;")), &selected);
    if (path.isEmpty()) return;
    QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix.isEmpty()) {   // from the filter chosen: its first pattern
        const qsizetype star = selected.indexOf(QStringLiteral("*."));
        suffix = selected.mid(star + 2).section(QRegularExpression(QStringLiteral("[ )]")), 0, 0);
        path += QLatin1Char('.') + suffix;
    }
    directory_ = QFileInfo(path).absolutePath();
    QSettings settings;
    settings.setValue("export/area", area_->currentData().toString());
    settings.setValue("export/overlays", overlays_->isChecked());
    settings.setValue("export/scaleOverlays", scaleOverlays_->isChecked());
    settings.setValue("export/colorBar", colorBar_->isChecked());
    settings.setValue("export/axes", axes_->isChecked());
    settings.setValue("export/scaleBar", scaleBar_->isChecked());

    // Written beside the file and moved over it on commit(): a cancelled or
    // failed export leaves a file of the same name as it was.
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        QMessageBox::warning(this, tr("Export Image"), tr("Cannot write %1: %2").arg(path, file.errorString()));
        return;
    }
    const ui::CanvasView::ExportOptions opts = options();
    const QSize size(width_->value(), height_->value());
    const QString title = QFileInfo(path).completeBaseName();
    QString error;
    const bool done = withProgress(this, [&](const ExportWait& wait) {
        return writeExport(file, suffix, canvas_, opts, size, wait, error, title);
    });
    if (!done) {
        file.cancelWriting();
        if (!error.isEmpty()) QMessageBox::warning(this, tr("Export Image"), tr("Cannot write %1: %2").arg(path, error));
        return;
    }
    if (!file.commit()) {
        QMessageBox::warning(this, tr("Export Image"), tr("Cannot write %1: %2").arg(path, file.errorString()));
        return;
    }
    accept();
}

std::optional<QImage> ExportImageDialog::renderVisible(ui::CanvasView& canvas, QWidget* parent) {
    const QSize size = canvas.canvas()->size();
    if (canvas.layersBounds().isEmpty() || size.isEmpty()) return std::nullopt;
    const ui::CanvasView::ExportOptions options;   // the view, overlays as shown
    QString error;
    return withProgress(parent, [&](const ExportWait& wait) {
        return renderExportImage(canvas, options, size, wait, error);
    });
}

} // namespace fv::app
