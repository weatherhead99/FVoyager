#include "Table.h"

#include "TableModel.h"

#include "fv/core/io/ImageFile.h"
#include "fv/core/remote/RemoteApi.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDockWidget>
#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QProgressDialog>
#include <QRegularExpression>
#include <QSpinBox>
#include <QTableView>
#include <QTextStream>
#include <QToolButton>
#include <QVBoxLayout>

#include <diplib.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>

namespace fv::plugins::table {

namespace {

using fv::remote::RemoteError;

const QString kSeriesId = QStringLiteral("table");
/// Rows sent to the FFT or plotted at most.
constexpr std::uint64_t kMaxSeriesRows = std::uint64_t{1} << 24;
/// Cells copied to the clipboard at most.
constexpr std::size_t kMaxCopyCells = 1'000'000;
/// Rows read per call when exporting or answering Python.
constexpr std::uint64_t kReadRows = 1 << 16;
constexpr int kMaxColumnWidth = 320;

[[noreturn]] void badRequest(const std::string& message) {
    throw RemoteError(RemoteError::Code::BadRequest, "table: " + message);
}

/// Appends `src` (the rows after `dst`'s) to `dst`.
void append(fv::ColumnBlock& dst, fv::ColumnBlock&& src) {
    if (dst.offsets.empty()) {
        dst = std::move(src);
        return;
    }
    const std::size_t base = dst.elementCount();
    if (!src.null.empty() || !dst.null.empty()) {
        dst.null.resize(base, false);
        src.null.resize(src.elementCount(), false);
        dst.null.insert(dst.null.end(), src.null.begin(), src.null.end());
    }
    std::visit(
        [&](auto& d) {
            auto& s = std::get<std::decay_t<decltype(d)>>(src.values);
            d.insert(d.end(), std::make_move_iterator(s.begin()), std::make_move_iterator(s.end()));
        },
        dst.values);
    for (std::size_t r = 1; r < src.offsets.size(); ++r) dst.offsets.push_back(base + src.offsets[r]);
}

/// Rows [first, last) of a column in one block.
fv::ColumnBlock readRange(fv::TableReader& reader, std::size_t column, std::uint64_t first, std::uint64_t last) {
    last = std::max(first, last);
    fv::ColumnBlock all = reader.read(column, first, std::min(kReadRows, last - first));
    for (std::uint64_t r = first + kReadRows; r < last; r += kReadRows)
        append(all, reader.read(column, r, std::min(kReadRows, last - r)));
    return all;
}

/// A numeric column's first `rows` values; NaN where there is none.
std::vector<double> numbers(fv::TableReader& reader, std::size_t column, std::uint64_t rows) {
    const fv::ColumnBlock block = readRange(reader, column, 0, rows);
    std::vector<double> values;
    values.reserve(block.rowCount());
    for (std::size_t r = 0; r < block.rowCount(); ++r)
        values.push_back(block.offsets[r] < block.offsets[r + 1] ? block.number(block.offsets[r])
                                                                  : std::numeric_limits<double>::quiet_NaN());
    return values;
}

QString csvField(const QString& text) {
    static const QRegularExpression special(QStringLiteral("[,\"\\r\\n]|^\\s|\\s$"));
    if (!text.contains(special)) return text;
    QString quoted = text;
    quoted.replace('"', QStringLiteral("\"\""));
    return '"' + quoted + '"';
}

QJsonValue jsonNumber(const fv::ColumnBlock& block, std::size_t element) {
    if (block.isNull(element)) return QJsonValue::Null;
    return std::visit(
        [&](const auto& v) -> QJsonValue {
            using T = typename std::decay_t<decltype(v)>::value_type;
            if constexpr (std::is_same_v<T, std::string>) return QString::fromStdString(v[element]);
            else if constexpr (std::is_same_v<T, std::complex<double>>) return QJsonArray{v[element].real(), v[element].imag()};
            else if constexpr (std::is_same_v<T, double>) return std::isfinite(v[element]) ? QJsonValue(v[element]) : QJsonValue::Null;
            else return static_cast<qint64>(v[element]);
        },
        block.values);
}

} // namespace

// --- Panel -------------------------------------------------------------------------

Panel::Panel(fv::ui::PluginHost& host, QWidget* parent) : QWidget(parent), host_(host) {
    model_ = new TableModel(this);

    title_ = new QLabel;
    title_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    filter_ = new QLineEdit;
    filter_->setPlaceholderText(tr("Filter columns"));
    filter_->setClearButtonEnabled(true);
    filter_->setToolTip(tr("Show only the columns whose names contain one of these words (separated by spaces or "
                           "commas; case is ignored)"));
    filter_->setMaximumWidth(220);
    goTo_ = new QSpinBox;
    goTo_->setPrefix(tr("Row "));
    goTo_->setKeyboardTracking(false);
    goTo_->setToolTip(tr("Go to a row"));
    copyButton_ = new QToolButton;
    copyButton_->setText(tr("Copy"));
    copyButton_->setToolTip(tr("Copy the selected cells as tab-separated text, with full precision (%1)")
                                .arg(QKeySequence(QKeySequence::Copy).toString(QKeySequence::NativeText)));
    plotButton_ = new QToolButton;
    plotButton_->setText(tr("Plot…"));
    plotButton_->setToolTip(tr("Plot a column against the row number or another column, with error bars if there are columns for them"));
    exportButton_ = new QToolButton;
    exportButton_->setText(tr("Export…"));
    exportButton_->setToolTip(tr("Save the table (the columns shown) as CSV"));

    view_ = new QTableView;
    view_->setModel(model_);
    view_->setSelectionBehavior(QAbstractItemView::SelectItems);
    view_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    view_->setAlternatingRowColors(true);
    view_->setWordWrap(false);
    view_->setContextMenuPolicy(Qt::CustomContextMenu);
    view_->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    view_->verticalHeader()->setDefaultSectionSize(view_->fontMetrics().height() + 6);
    view_->horizontalHeader()->setSectionsMovable(true);
    view_->horizontalHeader()->setResizeContentsPrecision(64);
    view_->horizontalHeader()->setContextMenuPolicy(Qt::CustomContextMenu);
    view_->horizontalHeader()->setDefaultAlignment(Qt::AlignCenter);
    auto* copy = new QAction(tr("Copy"), view_);
    copy->setShortcut(QKeySequence::Copy);
    copy->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    view_->addAction(copy);

    info_ = new QLabel;
    info_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    info_->setTextFormat(Qt::PlainText);

    auto* controls = new QHBoxLayout;
    controls->addWidget(title_, 1);
    controls->addWidget(filter_);
    controls->addWidget(goTo_);
    controls->addWidget(plotButton_);
    controls->addWidget(copyButton_);
    controls->addWidget(exportButton_);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addLayout(controls);
    layout->addWidget(view_, 1);
    layout->addWidget(info_);

    connect(filter_, &QLineEdit::textChanged, this, &Panel::applyFilter);
    connect(goTo_, &QSpinBox::valueChanged, this, &Panel::goToRow);
    connect(copyButton_, &QToolButton::clicked, this, &Panel::copySelection);
    connect(copy, &QAction::triggered, this, &Panel::copySelection);
    connect(plotButton_, &QToolButton::clicked, this, [this] { plotColumns(seriesColumn_); });
    connect(exportButton_, &QToolButton::clicked, this, &Panel::exportCsv);
    connect(view_, &QWidget::customContextMenuRequested, this, [this](const QPoint& p) { showContextMenu(p, false); });
    connect(view_->horizontalHeader(), &QWidget::customContextMenuRequested, this,
            [this](const QPoint& p) { showContextMenu(p, true); });
    connect(view_->selectionModel(), &QItemSelectionModel::currentChanged, this, &Panel::updateCurrent);

    clear();
}

std::shared_ptr<fv::TableReader> Panel::reader() const { return model_->reader(); }

void Panel::clear() {
    entry_ = -1;
    model_->setReader(nullptr);
    title_->setText(tr("No table: pick a table in the HDU list (%1)")
                        .arg(QKeySequence(Qt::CTRL | Qt::Key_E).toString(QKeySequence::NativeText)));
    info_->clear();
    for (QWidget* w : std::initializer_list<QWidget*>{filter_, goTo_, plotButton_, copyButton_, exportButton_}) w->setEnabled(false);
    if (seriesColumn_) {
        seriesColumn_.reset();
        host_.setSeriesMade(kSeriesId, false);
        host_.notifySeriesChanged(kSeriesId);
    }
}

bool Panel::showEntry(int entry) {
    fv::io::ImageFile* file = host_.file();
    if (!file || entry < 0 || entry >= static_cast<int>(file->hdus().size())) return false;
    if (!file->hdus()[static_cast<std::size_t>(entry)].isTable()) return false;
    if (entry == entry_ && model_->reader()) return true;

    std::shared_ptr<fv::TableReader> reader;
    try {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        reader = file->openTable(entry);
        QApplication::restoreOverrideCursor();
    } catch (const std::exception& e) {
        QApplication::restoreOverrideCursor();
        clear();
        info_->setText(tr("Cannot read the table: %1").arg(QString::fromLocal8Bit(e.what())));
        return false;
    }
    entry_ = entry;
    model_->setReader(reader);
    QString title = QStringLiteral("<b>%1</b> — %L2 rows × %3 columns")
                        .arg(QString::fromStdString(reader->title()).toHtmlEscaped())
                        .arg(static_cast<qint64>(reader->rowCount()))
                        .arg(reader->columns().size());
    if (model_->truncated()) title += tr(" (the first %L1 rows shown)").arg(model_->rowCount());
    title_->setText(title);

    const QSignalBlocker blocker(goTo_);
    const int first = reader->firstRowNumber();
    goTo_->setRange(first, first + std::max(model_->rowCount() - 1, 0));
    goTo_->setValue(first);
    for (QWidget* w : std::initializer_list<QWidget*>{filter_, goTo_, plotButton_, copyButton_, exportButton_}) w->setEnabled(true);
    applyFilter();   // keeps the filter across tables
    info_->clear();
    if (seriesColumn_) {
        seriesColumn_.reset();
        host_.setSeriesMade(kSeriesId, false);
        host_.notifySeriesChanged(kSeriesId);
    }
    return true;
}

void Panel::applyFilter() {
    const std::shared_ptr<fv::TableReader> reader = model_->reader();
    if (!reader) return;
    static const QRegularExpression separators(QStringLiteral("[\\s,]+"));
    const QStringList words = filter_->text().split(separators, Qt::SkipEmptyParts);
    std::vector<std::size_t> visible;
    const auto& cols = reader->columns();
    for (std::size_t c = 0; c < cols.size(); ++c) {
        const QString name = QString::fromStdString(cols[c].name);
        if (words.isEmpty() ||
            std::any_of(words.begin(), words.end(), [&](const QString& w) { return name.contains(w, Qt::CaseInsensitive); }))
            visible.push_back(c);
    }
    model_->setVisibleColumns(std::move(visible));
    resizeColumns();
    if (!words.isEmpty())
        info_->setText(tr("%1 of %2 columns shown").arg(model_->columnCount()).arg(cols.size()));
}

void Panel::resizeColumns() {
    view_->resizeColumnsToContents();
    for (int c = 0; c < model_->columnCount(); ++c)
        if (view_->columnWidth(c) > kMaxColumnWidth) view_->setColumnWidth(c, kMaxColumnWidth);
}

void Panel::goToRow() {
    const std::shared_ptr<fv::TableReader> reader = model_->reader();
    if (!reader || model_->rowCount() == 0) return;
    const int row = std::clamp(goTo_->value() - reader->firstRowNumber(), 0, model_->rowCount() - 1);
    const int column = std::max(view_->currentIndex().column(), 0);
    const QModelIndex index = model_->index(row, column);
    view_->scrollTo(index, QAbstractItemView::PositionAtTop);
    view_->setCurrentIndex(index);
}

void Panel::updateCurrent() {
    const std::shared_ptr<fv::TableReader> reader = model_->reader();
    const QModelIndex index = view_->currentIndex();
    std::optional<std::size_t> column;
    if (reader && index.isValid()) {
        const int c = model_->readerColumn(index.column());
        if (c >= 0) {
            const fv::TableColumn& col = reader->columns()[static_cast<std::size_t>(c)];
            QString value = model_->cellText(index.row(), static_cast<std::size_t>(c), true);
            if (value.size() > 300) value = value.left(300) + QStringLiteral("…");
            QString type = QString::fromStdString(col.typeName);
            if (!col.unit.empty()) type += QStringLiteral(", ") + QString::fromStdString(col.unit);
            info_->setText(tr("Row %1, %2 (%3): %4")
                               .arg(static_cast<qint64>(index.row()) + reader->firstRowNumber())
                               .arg(QString::fromStdString(col.name), type, value));
            if (col.isNumeric() && col.isScalar()) column = static_cast<std::size_t>(c);
        }
    }
    {
        const QSignalBlocker blocker(goTo_);
        if (reader && index.isValid()) goTo_->setValue(index.row() + reader->firstRowNumber());
    }
    if (column != seriesColumn_) {
        seriesColumn_ = column;
        host_.setSeriesMade(kSeriesId, column.has_value());
        host_.notifySeriesChanged(kSeriesId);
    }
}

std::optional<std::size_t> Panel::seriesColumn() const { return seriesColumn_; }

fv::Series Panel::series() const {
    fv::Series s;
    const std::shared_ptr<fv::TableReader> reader = model_->reader();
    if (!reader || !seriesColumn_) {
        s.title = tr("Table column (pick a numeric column in the Table panel)").toStdString();
        return s;
    }
    const fv::TableColumn& col = reader->columns()[*seriesColumn_];
    const std::uint64_t rows = std::min(reader->rowCount(), kMaxSeriesRows);
    QString title = tr("%1, column %2").arg(QString::fromStdString(reader->title()), QString::fromStdString(col.name));
    if (rows < reader->rowCount()) title += tr(" (first %L1 rows)").arg(static_cast<qint64>(rows));
    s.title = title.toStdString();
    s.x = {tr("row").toStdString(), {}};
    s.y = {col.name, col.unit};
    try {
        s.values = numbers(*reader, *seriesColumn_, rows);
        s.position = fv::Series::Steps{static_cast<double>(reader->firstRowNumber()), 1.0};
    } catch (const std::exception& e) {
        s.title = tr("%1: %2").arg(QString::fromStdString(col.name), QString::fromLocal8Bit(e.what())).toStdString();
    }
    return s;
}

fv::Series Panel::columnSeries(const PlotColumns& columns) const {
    const std::shared_ptr<fv::TableReader> reader = model_->reader();
    if (!reader) throw std::invalid_argument("no table is shown");
    const auto quantity = [&](std::size_t c) { return fv::Quantity{reader->columns()[c].name, reader->columns()[c].unit}; };
    const std::uint64_t rows = std::min(reader->rowCount(), kMaxSeriesRows);
    fv::Series s;
    s.y = quantity(columns.y);
    s.values = numbers(*reader, columns.y, rows);
    QString title = QString::fromStdString(reader->title()) + QStringLiteral(": ") + QString::fromStdString(s.y.name);
    if (columns.x) {
        s.x = quantity(*columns.x);
        s.position = fv::Series::Points{numbers(*reader, *columns.x, rows)};
        title = tr("%1 against %2").arg(title, QString::fromStdString(s.x.name));
        if (columns.xError) s.xError = numbers(*reader, *columns.xError, rows);
    } else {
        s.x = {tr("row").toStdString(), {}};
        s.position = fv::Series::Steps{static_cast<double>(reader->firstRowNumber()), 1.0};
    }
    if (columns.yError) s.error = numbers(*reader, *columns.yError, rows);
    if (rows < reader->rowCount()) title += tr(" (first %L1 rows)").arg(static_cast<qint64>(rows));
    s.title = title.toStdString();
    return s;
}

void Panel::plotColumns(std::optional<std::size_t> y) {
    const std::shared_ptr<fv::TableReader> reader = model_->reader();
    if (!reader) return;
    if (!PlotDialog::canPlot(reader->columns())) {
        QMessageBox::information(this, tr("Plot"), tr("Only columns holding one number per row can be plotted."));
        return;
    }
    PlotDialog dialog(reader->columns(), y, this);
    if (dialog.exec() != QDialog::Accepted) return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString problem;
    try {
        if (!host_.plotSeries(columnSeries(dialog.columns()), tr("Tables"))) problem = tr("The Plot plugin is not loaded.");
    } catch (const std::exception& e) {
        problem = tr("Cannot plot the columns: %1").arg(QString::fromLocal8Bit(e.what()));
    }
    QApplication::restoreOverrideCursor();
    if (!problem.isEmpty()) QMessageBox::warning(this, tr("Plot"), problem);
}

void Panel::copySelection() {
    const std::shared_ptr<fv::TableReader> reader = model_->reader();
    if (!reader) return;
    QModelIndexList selected = view_->selectionModel()->selectedIndexes();
    if (selected.isEmpty() && view_->currentIndex().isValid()) selected << view_->currentIndex();
    if (selected.isEmpty()) return;

    std::set<int> rows;
    std::set<int> columns;   // by visual position, as the user sees them
    std::set<std::pair<int, int>> cells;
    for (const QModelIndex& i : selected) {
        rows.insert(i.row());
        columns.insert(view_->horizontalHeader()->visualIndex(i.column()));
        cells.insert({i.row(), i.column()});
    }
    if (rows.size() * columns.size() > kMaxCopyCells) {
        QMessageBox::information(this, tr("Copy"),
                                 tr("That is more than %L1 cells; use Export… for large parts of a table.").arg(kMaxCopyCells));
        return;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString text;
    QTextStream out(&text);
    const bool single = cells.size() == 1;
    if (!single) {   // a header line with the column names
        bool first = true;
        for (int v : columns) {
            const int c = model_->readerColumn(view_->horizontalHeader()->logicalIndex(v));
            out << (first ? "" : "\t") << QString::fromStdString(reader->columns()[static_cast<std::size_t>(c)].name);
            first = false;
        }
        out << "\n";
    }
    for (int r : rows) {
        bool first = true;
        for (int v : columns) {
            const int logical = view_->horizontalHeader()->logicalIndex(v);
            if (!first) out << "\t";
            first = false;
            if (!cells.count({r, logical})) continue;
            out << model_->cellText(r, static_cast<std::size_t>(model_->readerColumn(logical)), true);
        }
        if (!single) out << "\n";
    }
    QApplication::restoreOverrideCursor();
    QApplication::clipboard()->setText(text);
}

void Panel::exportCsv() {
    const std::shared_ptr<fv::TableReader> reader = model_->reader();
    if (!reader) return;
    QString base = QString::fromStdString(reader->title());
    base.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_.-]+")), QStringLiteral("_"));
    const QString path = QFileDialog::getSaveFileName(this, tr("Export Table"), base + QStringLiteral(".csv"),
                                                      tr("CSV (*.csv);;All files (*)"));
    if (path.isEmpty()) return;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QMessageBox::warning(this, tr("Export Table"), tr("Cannot write %1: %2").arg(path, file.errorString()));
        return;
    }
    // Columns in the order shown.
    std::vector<std::size_t> columns;
    for (int v = 0; v < model_->columnCount(); ++v)
        columns.push_back(static_cast<std::size_t>(model_->readerColumn(view_->horizontalHeader()->logicalIndex(v))));

    QTextStream out(&file);
    const auto& cols = reader->columns();
    for (std::size_t i = 0; i < columns.size(); ++i)
        out << (i ? "," : "") << csvField(QString::fromStdString(cols[columns[i]].name));
    out << "\n";

    const std::uint64_t rows = reader->rowCount();
    constexpr std::uint64_t kChunk = 4096;
    QProgressDialog progress(tr("Exporting %L1 rows…").arg(static_cast<qint64>(rows)), tr("Cancel"), 0, 1000, this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(500);
    try {
        for (std::uint64_t first = 0; first < rows; first += kChunk) {
            progress.setValue(static_cast<int>(1000.0 * double(first) / double(rows)));
            if (progress.wasCanceled()) break;
            std::vector<fv::ColumnBlock> blocks;
            for (std::size_t c : columns) blocks.push_back(reader->read(c, first, kChunk));
            const std::size_t n = blocks.empty() ? 0 : blocks.front().rowCount();
            for (std::size_t r = 0; r < n; ++r) {
                for (std::size_t i = 0; i < columns.size(); ++i) {
                    const fv::TableColumn& col = cols[columns[i]];
                    const int precision = TableModel::displayPrecision(col) == 7 ? 9 : 17;
                    if (i) out << ",";
                    out << csvField(QString::fromStdString(fv::formatCell(col, blocks[i], r, 0, precision)));
                }
                out << "\n";
            }
        }
    } catch (const std::exception& e) {
        QMessageBox::warning(this, tr("Export Table"), tr("Reading the table failed: %1").arg(QString::fromLocal8Bit(e.what())));
    }
    progress.setValue(1000);
    if (out.status() != QTextStream::Ok || !file.flush())
        QMessageBox::warning(this, tr("Export Table"), tr("Cannot write %1: %2").arg(path, file.errorString()));
}

void Panel::fftOfColumn(int modelColumn) {
    const std::shared_ptr<fv::TableReader> reader = model_->reader();
    const int c = model_->readerColumn(modelColumn);
    if (!reader || c < 0) return;
    const int row = std::max(view_->currentIndex().row(), 0);
    view_->setCurrentIndex(model_->index(row, modelColumn));   // makes it the series column
    if (!seriesColumn_) {
        QMessageBox::information(this, tr("FFT"), tr("Only columns holding one number per row can be transformed."));
        return;
    }
    if (!host_.requestSeries(kSeriesId)) QMessageBox::information(this, tr("FFT"), tr("The FFT plugin is not loaded."));
}

void Panel::showContextMenu(const QPoint& pos, bool header) {
    const std::shared_ptr<fv::TableReader> reader = model_->reader();
    if (!reader) return;
    const int column = header ? view_->horizontalHeader()->logicalIndexAt(pos) : view_->indexAt(pos).column();
    QMenu menu(this);
    if (!header) menu.addAction(tr("Copy"), this, &Panel::copySelection);
    if (column >= 0) {
        const fv::TableColumn& col = reader->columns()[static_cast<std::size_t>(model_->readerColumn(column))];
        const QString name = QString::fromStdString(col.name);
        menu.addAction(tr("Copy Column Name"), this, [name] { QApplication::clipboard()->setText(name); });
        QAction* fft = menu.addAction(tr("FFT of Column %1").arg(name), this, [this, column] { fftOfColumn(column); });
        fft->setEnabled(col.isNumeric() && col.isScalar());
        const auto c = static_cast<std::size_t>(model_->readerColumn(column));
        menu.addAction(tr("Plot Column %1…").arg(name), this, [this, c] { plotColumns(c); })
            ->setEnabled(col.isNumeric() && col.isScalar());
        menu.addAction(tr("Show Only Column %1").arg(name), this, [this, name] { filter_->setText(name); });
    }
    if (!filter_->text().isEmpty()) menu.addAction(tr("Show All Columns"), filter_, &QLineEdit::clear);
    menu.addSeparator();
    menu.addAction(tr("Resize Columns to Contents"), this, &Panel::resizeColumns);
    menu.exec((header ? static_cast<QWidget*>(view_->horizontalHeader()) : view_->viewport())->mapToGlobal(pos));
}

// --- remote API ----------------------------------------------------------------------

QJsonObject Panel::infoJson(const std::shared_ptr<fv::TableReader>& reader, int entry) const {
    QJsonArray columns;
    for (const fv::TableColumn& c : reader->columns()) {
        QJsonArray shape;   // numpy order: slowest first
        for (auto it = c.cellShape.rbegin(); it != c.cellShape.rend(); ++it) shape.append(static_cast<qint64>(*it));
        QJsonObject o{{"name", QString::fromStdString(c.name)},
                      {"unit", QString::fromStdString(c.unit)},
                      {"type", fv::columnTypeName(c.type)},
                      {"dtype", QString::fromStdString(c.typeName)},
                      {"shape", shape},
                      {"variable_length", c.variableLength},
                      {"description", QString::fromStdString(c.description)}};
        if (c.nullValue) o["null"] = static_cast<qint64>(*c.nullValue);
        columns.append(o);
    }
    const fv::io::ImageFile* file = host_.file();
    QString entryName;
    if (file && entry >= 0 && entry < static_cast<int>(file->hdus().size()))
        entryName = QString::fromStdString(file->hdus()[static_cast<std::size_t>(entry)].extName);
    return QJsonObject{{"title", QString::fromStdString(reader->title())},
                       {"file", file ? QFile::decodeName(QByteArray::fromStdString(file->path())) : QString()},
                       {"entry", entry},
                       {"entry_name", entryName},
                       {"rows", static_cast<qint64>(reader->rowCount())},
                       {"first_row_number", reader->firstRowNumber()},
                       {"columns", columns}};
}

std::pair<std::shared_ptr<fv::TableReader>, int> Panel::resolve(const QJsonObject& params) const {
    if (!params.contains("entry") || params["entry"].isNull()) {
        if (!model_->reader())
            throw RemoteError(RemoteError::Code::NotFound,
                              "table: no table is shown; pick one in the HDU list or pass entry=");
        return {model_->reader(), entry_};
    }
    fv::io::ImageFile* file = host_.file();
    if (!file) throw RemoteError(RemoteError::Code::NotFound, "table: no file is shown");
    const auto& hdus = file->hdus();
    const QJsonValue v = params["entry"];
    int entry = -1;
    if (v.isDouble()) {
        const double d = v.toDouble();
        if (d != std::floor(d) || d < 0 || d >= static_cast<double>(hdus.size()))
            badRequest("'entry' must be 0.." + std::to_string(hdus.size() - 1) + " or a name");
        entry = static_cast<int>(d);
    } else if (v.isString()) {
        const QString name = v.toString();
        for (const fv::io::ImageFileEntry& e : hdus) {
            const QString n = QString::fromStdString(e.extName);
            if (n == name || n == QLatin1Char('/') + name) entry = e.index;
        }
        if (entry < 0)
            for (const fv::io::ImageFileEntry& e : hdus)
                if (QString::fromStdString(e.extName).compare(name, Qt::CaseInsensitive) == 0) entry = e.index;
        if (entry < 0)
            throw RemoteError(RemoteError::Code::NotFound, "table: no entry named '" + name.toStdString() + "'");
    } else {
        badRequest("'entry' must be an index or a name");
    }
    if (!hdus[static_cast<std::size_t>(entry)].isTable())
        throw RemoteError(RemoteError::Code::BadRequest, "table: entry " + std::to_string(entry) + " is not a table");
    if (entry == entry_ && model_->reader()) return {model_->reader(), entry};
    try {
        return {std::shared_ptr<fv::TableReader>(file->openTable(entry)), entry};
    } catch (const std::exception& e) {
        throw RemoteError(RemoteError::Code::BadRequest, std::string("table: ") + e.what());
    }
}

fv::remote::PluginResult Panel::get(const QJsonObject& params) const {
    for (auto it = params.begin(); it != params.end(); ++it)
        if (it.key() != "entry" && it.key() != "columns" && it.key() != "start" && it.key() != "stop")
            badRequest("unknown parameter '" + it.key().toStdString() + "'");
    const auto [reader, entry] = resolve(params);
    const auto& cols = reader->columns();

    std::vector<std::size_t> wanted;
    if (params.contains("columns") && !params["columns"].isNull()) {
        const QJsonValue v = params["columns"];
        const QJsonArray list = v.isString() ? QJsonArray{v} : v.toArray();
        if (!v.isString() && !v.isArray()) badRequest("'columns' must be a name or a list of names");
        for (const QJsonValue& c : list) {
            if (c.isDouble() && c.toDouble() >= 0 && c.toDouble() < double(cols.size()) && c.toDouble() == std::floor(c.toDouble())) {
                wanted.push_back(static_cast<std::size_t>(c.toDouble()));
                continue;
            }
            if (!c.isString()) badRequest("'columns' must hold names or indices");
            const auto found = reader->findColumn(c.toString().toStdString());
            if (!found) throw RemoteError(RemoteError::Code::NotFound, "table: no column '" + c.toString().toStdString() + "'");
            wanted.push_back(*found);
        }
    } else {
        for (std::size_t c = 0; c < cols.size(); ++c) wanted.push_back(c);
    }

    // Python-style bounds: negative counts from the end; clipped.
    const auto rows = static_cast<std::int64_t>(reader->rowCount());
    auto bound = [&](const char* key, std::int64_t fallback) {
        if (!params.contains(key) || params[key].isNull()) return fallback;
        const double d = params[key].toDouble(std::numeric_limits<double>::quiet_NaN());
        if (!std::isfinite(d) || d != std::floor(d)) badRequest(std::string("'") + key + "' must be an integer");
        auto n = static_cast<std::int64_t>(d);
        if (n < 0) n += rows;
        return std::clamp<std::int64_t>(n, 0, rows);
    };
    const std::int64_t start = bound("start", 0);
    const std::int64_t stop = std::max(bound("stop", rows), start);

    QJsonObject json = infoJson(reader, entry);
    json["start"] = static_cast<qint64>(start);
    json["stop"] = static_cast<qint64>(stop);
    QJsonArray names, skipped, masked;   // masked: columns with a "mask/<name>" array of nulls
    QJsonObject strings, lists;
    fv::remote::PluginResult result;
    try {
        for (std::size_t c : wanted) {
            const fv::TableColumn& col = cols[c];
            const QString name = QString::fromStdString(col.name);
            if (col.type == fv::ColumnType::Other) {
                skipped.append(name);
                continue;
            }
            names.append(name);
            const fv::ColumnBlock block = readRange(*reader, c, static_cast<std::uint64_t>(start), static_cast<std::uint64_t>(stop));
            const std::size_t n = block.rowCount();

            if (col.type == fv::ColumnType::String || col.variableLength) {   // as JSON
                QJsonArray values;
                for (std::size_t r = 0; r < n; ++r) {
                    if (col.isScalar() && block.offsets[r + 1] - block.offsets[r] == 1) {
                        values.append(jsonNumber(block, block.offsets[r]));
                        continue;
                    }
                    QJsonArray cell;
                    for (std::size_t e = block.offsets[r]; e < block.offsets[r + 1]; ++e) cell.append(jsonNumber(block, e));
                    values.append(cell);
                }
                (col.type == fv::ColumnType::String ? strings : lists)[name] = values;
                continue;
            }
            if (n == 0) continue;   // empty arrays cannot be sent; the client makes them from the column info

            // Fixed-size numeric cells: one array, rows first.
            const std::size_t cell = col.cellSize();
            dip::UnsignedArray sizes = col.isScalar() ? dip::UnsignedArray{n} : dip::UnsignedArray{cell, n};
            dip::DataType type = dip::DT_DFLOAT;
            switch (col.type) {
            case fv::ColumnType::Bool: type = dip::DT_BIN; break;
            case fv::ColumnType::Int: type = dip::DT_SINT64; break;
            case fv::ColumnType::UInt: type = dip::DT_UINT64; break;
            case fv::ColumnType::Complex: type = dip::DT_DCOMPLEX; break;
            default: break;
            }
            dip::Image image(sizes, 1, type);
            std::visit(
                [&](const auto& v) {
                    using T = typename std::decay_t<decltype(v)>::value_type;
                    if constexpr (std::is_same_v<T, std::string>) {
                        return;
                    } else if constexpr (std::is_same_v<T, std::int64_t>) {
                        if (type == dip::DT_BIN) {
                            auto* out = static_cast<dip::bin*>(image.Origin());
                            for (std::size_t i = 0; i < v.size(); ++i) out[i] = v[i] != 0;
                            return;
                        }
                        std::copy(v.begin(), v.end(), static_cast<dip::sint64*>(image.Origin()));
                    } else if constexpr (std::is_same_v<T, std::uint64_t>) {
                        std::copy(v.begin(), v.end(), static_cast<dip::uint64*>(image.Origin()));
                    } else if constexpr (std::is_same_v<T, double>) {
                        std::copy(v.begin(), v.end(), static_cast<dip::dfloat*>(image.Origin()));
                    } else {
                        std::copy(v.begin(), v.end(), static_cast<dip::dcomplex*>(image.Origin()));
                    }
                },
                block.values);
            result.arrays.push_back({col.name, std::move(image), {}, {}, {}});
            if (std::find(block.null.begin(), block.null.end(), true) != block.null.end()) {
                dip::Image mask(sizes, 1, dip::DT_BIN);
                auto* out = static_cast<dip::bin*>(mask.Origin());
                for (std::size_t i = 0; i < n * cell; ++i) out[i] = block.isNull(i);
                result.arrays.push_back({"mask/" + col.name, std::move(mask), {}, {}, {}});
                masked.append(name);
            }
        }
    } catch (const RemoteError&) {
        throw;
    } catch (const std::exception& e) {
        throw RemoteError(RemoteError::Code::BadRequest, std::string("table: ") + e.what());
    }
    json["names"] = names;
    json["skipped"] = skipped;
    json["masked"] = masked;
    json["strings"] = strings;
    json["lists"] = lists;
    result.json = QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString();
    return result;
}

// --- Plugin --------------------------------------------------------------------------

void Plugin::initialize(fv::ui::PluginHost& host) {
    panel_ = new Panel(host);
    QDockWidget* dock = host.addDock(panel_, tr("Table"), QStringLiteral("tableDock"), ui::PanelGroup::Data);
    panel_->setDock(dock);
    QAction* action = dock->toggleViewAction();
    action->setText(tr("&Table"));
    action->setShortcut(QKeySequence(Qt::Key_T));
    action->setToolTip(tr("Show the table picked in the HDU list (T)"));
    host.addToolAction(action);

    // Picking a table in the HDU list shows it here.
    connect(&host, &fv::ui::PluginHost::fileChanged, panel_, [this] { panel_->clear(); });
    connect(&host, &fv::ui::PluginHost::entrySelected, panel_, [this, dock](int entry) {
        if (!panel_->showEntry(entry)) return;
        dock->show();
        dock->raise();
    });

    // The current numeric column, for the FFT panel.
    host.addSeries(kSeriesId, tr("Table column"), tr("Tables"), [this] { return panel_->series(); }, false);

    // Python: viewer.table_info(entry=None), viewer.table(columns, start, stop, entry).
    host.addRemoteMethod("table", "info", [this](const QJsonObject& params) {
        for (auto it = params.begin(); it != params.end(); ++it)
            if (it.key() != "entry") badRequest("unknown parameter '" + it.key().toStdString() + "'");
        const auto [reader, entry] = panel_->resolve(params);
        return fv::remote::PluginResult{
            QJsonDocument(panel_->infoJson(reader, entry)).toJson(QJsonDocument::Compact).toStdString(), {}};
    });
    host.addRemoteMethod("table", "get", [this](const QJsonObject& params) { return panel_->get(params); });
    // Python: viewer.show_table(entry) puts a table of the file shown in the panel.
    host.addRemoteMethod("table", "show", [this, dock](const QJsonObject& params) {
        if (!params.contains("entry")) badRequest("'entry' is required");
        const auto [reader, entry] = panel_->resolve(params);
        panel_->showEntry(entry);
        dock->show();
        dock->raise();
        return fv::remote::PluginResult{
            QJsonDocument(panel_->infoJson(reader, entry)).toJson(QJsonDocument::Compact).toStdString(), {}};
    });
}

} // namespace fv::plugins::table
