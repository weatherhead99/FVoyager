#include "ExportImageDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QImageWriter>
#include <QLabel>
#include <QMessageBox>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QProgressDialog>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>

namespace fv::app {

namespace {

constexpr int kMaxSide = 16384;                  // pixels per side
constexpr double kMaxPixels = 200.0 * 1024 * 1024;   // ~800 MB as 32-bit pixels
constexpr double kPdfDpi = 300.0;                // PDF: an output pixel is 1/300 inch

/// Renders with a progress dialog while tiles are fetched or computed.
bool renderWithProgress(ui::CanvasView& canvas, QPainter& painter, const QRectF& target,
            const ui::CanvasView::ExportOptions& options, QWidget* parent) {
    QProgressDialog progress(QObject::tr("Rendering the image…"), QObject::tr("Cancel"), 0, 1, parent);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(400);
    progress.setValue(0);
    return canvas.renderExport(painter, target, options, [&](int done, int total) {
        progress.setMaximum(total);
        progress.setValue(done);
        // Let tiles arrive: a short pause in an event loop, not a busy wait.
        QEventLoop loop;
        QTimer::singleShot(25, &loop, &QEventLoop::quit);
        loop.exec();
        return !progress.wasCanceled();
    });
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

ExportImageDialog::ExportImageDialog(ui::CanvasView& canvas, QString directory, QWidget* parent)
    : QDialog(parent), canvas_(canvas), directory_(std::move(directory)) {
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
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(exportButton_, &QPushButton::clicked, this, &ExportImageDialog::exportImage);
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
    const double w = a.width() * zoom_->value(), h = a.height() * zoom_->value();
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
                       .arg(width_->value())
                       .arg(height_->value())
                       .arg(static_cast<int>(std::ceil(double(width_->value()) * height_->value() * 4 / (1024 * 1024)))));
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

    ui::CanvasView::ExportOptions options;
    options.area = area();
    options.overlays = overlays_->isChecked();
    options.scaleOverlays = scaleOverlays_->isChecked();
    const int w = width_->value(), h = height_->value();
    const QRectF target(0.0, 0.0, w, h);

    QString error;
    if (suffix == QLatin1String("pdf")) {
        QPdfWriter pdf(path);
        pdf.setCreator(QStringLiteral("FVoyager"));
        pdf.setTitle(QFileInfo(path).completeBaseName());
        pdf.setResolution(static_cast<int>(kPdfDpi));
        pdf.setPageMargins(QMarginsF(0, 0, 0, 0));
        pdf.setPageSize(QPageSize(QSizeF(w * 72.0 / kPdfDpi, h * 72.0 / kPdfDpi), QPageSize::Point,
                                  QString(), QPageSize::ExactMatch));
        QPainter painter;
        if (!painter.begin(&pdf)) {
            error = tr("cannot write the PDF");
        } else {
            const bool done = renderWithProgress(canvas_, painter, target, options, this);
            painter.end();
            if (!done) {
                QFile::remove(path);
                return;
            }
        }
    } else {
        QImage image(w, h, QImage::Format_ARGB32_Premultiplied);
        if (image.isNull()) {
            QMessageBox::warning(this, tr("Export Image"), tr("Not enough memory for a %1 × %2 image.").arg(w).arg(h));
            return;
        }
        QPainter painter(&image);
        const bool done = renderWithProgress(canvas_, painter, target, options, this);
        painter.end();
        if (!done) return;
        if (suffix == QLatin1String("jpg") || suffix == QLatin1String("jpeg"))
            image = image.convertToFormat(QImage::Format_RGB32);
        QImageWriter writer(path);
        if (suffix == QLatin1String("jpg") || suffix == QLatin1String("jpeg") || suffix == QLatin1String("webp"))
            writer.setQuality(95);
        if (!writer.write(image)) error = writer.errorString();
    }
    if (!error.isEmpty()) {
        QMessageBox::warning(this, tr("Export Image"), tr("Cannot write %1: %2").arg(path, error));
        return;
    }
    accept();
}

std::optional<QImage> ExportImageDialog::renderVisible(ui::CanvasView& canvas, QWidget* parent) {
    const QSize size = canvas.canvas()->size();
    if (canvas.layersBounds().isEmpty() || size.isEmpty()) return std::nullopt;
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    QPainter painter(&image);
    ui::CanvasView::ExportOptions options;   // the view, overlays as shown
    const bool done = renderWithProgress(canvas, painter, QRectF(QPointF(0, 0), QSizeF(size)), options, parent);
    painter.end();
    if (!done) return std::nullopt;
    return image;
}

} // namespace fv::app
