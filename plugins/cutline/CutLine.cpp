#include "CutLine.h"

#include "fv/core/FrameServer.h"
#include "fv/ui/CanvasView.h"
#include "fv/ui/PlotNavigator.h"
#include "fv/ui/SeriesPlot.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QColorDialog>
#include <QComboBox>
#include <QHeaderView>
#include <QMenu>
#include <QMessageBox>
#include <QPixmap>
#include <QSplitter>
#include <QTreeWidget>
#include <QDockWidget>
#include <QEvent>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <qwt_plot_canvas.h>
#include <qwt_scale_map.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace fv::plugins::cutline {

namespace {

constexpr double kGrabPixels = 7.0;      // how close to an end a press grabs it
constexpr double kBodyPixels = 5.0;      // ... or to the line itself
constexpr double kMinDragPixels = 3.0;   // shorter draws are clicks

// Distinct from the amber ROIs and the green header sections.
const std::array<QColor, 6> kColors{QColor(0, 220, 255),  QColor(255, 80, 200),  QColor(150, 255, 80),
                                    QColor(255, 140, 0),  QColor(180, 140, 255), QColor(255, 255, 255)};

QPointF snap(QPointF p) { return {std::round(p.x()), std::round(p.y())}; }

/// `p` moved onto the horizontal or vertical through `fixed`, whichever is closer.
QPointF axisAligned(QPointF fixed, QPointF p) {
    return std::abs(p.x() - fixed.x()) >= std::abs(p.y() - fixed.y()) ? QPointF(p.x(), fixed.y())
                                                                      : QPointF(fixed.x(), p.y());
}

double distanceToSegment(QPointF p, QPointF a, QPointF b) {
    const QPointF ab = b - a;
    const double len2 = QPointF::dotProduct(ab, ab);
    const double t = len2 > 0.0 ? std::clamp(QPointF::dotProduct(p - a, ab) / len2, 0.0, 1.0) : 0.0;
    const QPointF d = p - (a + t * ab);
    return std::hypot(d.x(), d.y());
}

double length(const CutLine& l) { return std::hypot(l.p1.x() - l.p0.x(), l.p1.y() - l.p0.y()); }

QString reduceName(fv::ProfileReduce r) { return r == fv::ProfileReduce::Median ? "median" : "mean"; }

/// Adds a 1-D array to a reply; empty ones are left out (images cannot be
/// empty; the Python client fills them in).
void addArray(fv::remote::PluginResult& result, const std::string& name, const std::vector<double>& values) {
    if (values.empty()) return;
    dip::Image image({values.size()}, 1, dip::DT_DFLOAT);
    std::copy(values.begin(), values.end(), static_cast<double*>(image.Origin()));
    result.arrays.push_back({name, image, {}, {}, {}});
}

} // namespace

// --- Model -----------------------------------------------------------------

const CutLine* Model::line(int index) const {
    return index >= 0 && index < static_cast<int>(lines_.size()) ? &lines_[static_cast<std::size_t>(index)] : nullptr;
}

int Model::add(CutLine line) {
    if (line.name.isEmpty()) line.name = QStringLiteral("cut%1").arg(nextNumber_);
    if (!line.color.isValid()) line.color = kColors[static_cast<std::size_t>(nextNumber_ - 1) % kColors.size()];
    ++nextNumber_;
    lines_.push_back(std::move(line));
    emit changed();
    return static_cast<int>(lines_.size()) - 1;
}

void Model::set(int index, const CutLine& line) {
    if (!this->line(index)) return;
    CutLine& l = lines_[static_cast<std::size_t>(index)];
    l.name = line.name;
    l.p0 = line.p0;
    l.p1 = line.p1;
    l.width = std::max(1, line.width | 1);   // odd
    l.reduce = line.reduce;
    l.color = line.color;
    l.onImage = line.onImage;
    l.inPlot = line.inPlot;
    emit changed();
}

void Model::remove(int index) {
    if (!line(index)) return;
    lines_.erase(lines_.begin() + index);
    if (selected_ == index) selected_ = -1;
    else if (selected_ > index) --selected_;
    emit changed();
    emit selectionChanged(selected_);
}

void Model::clear() {
    lines_.clear();
    selected_ = -1;
    emit changed();
    emit selectionChanged(-1);
}

void Model::select(int index) {
    if (!line(index)) index = -1;
    if (index == selected_) return;
    selected_ = index;
    emit selectionChanged(index);
}

void Model::setProfile(int index, fv::LineProfile profile, QString error) {
    if (!line(index)) return;
    lines_[static_cast<std::size_t>(index)].profile = std::move(profile);
    lines_[static_cast<std::size_t>(index)].error = std::move(error);
}

// --- Tool ------------------------------------------------------------------

Tool::Tool(Model* model, QObject* parent) : CanvasTool(parent), model_(model) {
    connect(model_, &Model::changed, this, &Tool::update);
    connect(model_, &Model::selectionChanged, this, &Tool::update);
}

void Tool::setMarker(std::optional<QPointF> frame) {
    marker_ = frame;
    update();
}

Tool::Hit Tool::hitTest(QPointF screen) const {
    const auto& lines = model_->lines();
    std::vector<int> order;
    if (model_->selected() >= 0) order.push_back(model_->selected());
    for (int i = static_cast<int>(lines.size()) - 1; i >= 0; --i)
        if (i != model_->selected()) order.push_back(i);
    for (int i : order) {
        const CutLine& l = lines[static_cast<std::size_t>(i)];
        if (!l.onImage) continue;
        const QPointF a = toScreen(l.p0);
        const QPointF b = toScreen(l.p1);
        if (std::hypot(screen.x() - b.x(), screen.y() - b.y()) <= kGrabPixels) return {Handle::End, i};
        if (std::hypot(screen.x() - a.x(), screen.y() - a.y()) <= kGrabPixels) return {Handle::Start, i};
        if (distanceToSegment(screen, a, b) <= kBodyPixels) return {Handle::Body, i};
    }
    return {};
}

bool Tool::mousePress(const fv::ui::CanvasMouseEvent& e) {
    if (e.button != Qt::LeftButton) return false;
    const Hit hit = hitTest(e.screen);
    if (hit.handle != Handle::None) {
        model_->select(hit.index);
        drag_ = Drag{hit.handle, hit.index, *model_->line(hit.index), e.frame, e.screen};
        return true;
    }
    if (!isActive()) return false;
    CutLine line;
    line.p0 = line.p1 = snap(e.frame);
    const int index = model_->add(line);
    model_->select(index);
    drag_ = Drag{Handle::New, index, *model_->line(index), e.frame, e.screen};
    return true;
}

void Tool::mouseMove(const fv::ui::CanvasMouseEvent& e) {
    if (!drag_) return;
    CutLine l = drag_->original;
    const bool straight = e.modifiers & Qt::ControlModifier;   // Ctrl: horizontal or vertical
    const QPointF p = snap(e.frame);
    switch (drag_->handle) {
    case Handle::New:
    case Handle::End: l.p1 = straight ? axisAligned(l.p0, p) : p; break;
    case Handle::Start: l.p0 = straight ? axisAligned(l.p1, p) : p; break;
    case Handle::Body: {
        QPointF d = snap(e.frame - drag_->pressFrame);
        if (straight) d = axisAligned({0, 0}, d);
        l.p0 += d;
        l.p1 += d;
        break;
    }
    case Handle::None: break;
    }
    model_->set(drag_->index, l);
}

void Tool::mouseRelease(const fv::ui::CanvasMouseEvent& e) {
    if (!drag_) return;
    const Drag drag = *drag_;
    drag_.reset();
    if (drag.handle != Handle::New) return;
    if ((e.screen - drag.pressScreen).manhattanLength() < kMinDragPixels) {
        model_->remove(drag.index);   // a click, not a line
        return;
    }
    if (canvas()) canvas()->setActiveTool(nullptr);   // one line per activation, like ROIs
}

void Tool::cancelDrag() {
    if (!drag_) return;
    const Drag drag = *drag_;
    drag_.reset();
    if (drag.handle == Handle::New) model_->remove(drag.index);
    else model_->set(drag.index, drag.original);
}

std::optional<Qt::CursorShape> Tool::hoverCursor(const fv::ui::CanvasMouseEvent& e) {
    switch (hitTest(e.screen).handle) {
    case Handle::Body: return Qt::SizeAllCursor;
    case Handle::Start:
    case Handle::End: return Qt::PointingHandCursor;
    default: return CanvasTool::hoverCursor(e);
    }
}

bool Tool::keyPress(QKeyEvent* event) {
    if (model_->selected() < 0) return false;
    if (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) {
        model_->remove(model_->selected());
        return true;
    }
    return false;
}

void Tool::canvasClicked(QPointF frame) {
    if (hitTest(toScreen(frame)).handle == Handle::None) model_->select(-1);
}

namespace {
// The lines, as the tool and its snapshots draw them; `selected` gets
// handles (-1: none).
void drawLines(QPainter* painter, const QwtScaleMap& xMap, const QwtScaleMap& yMap, const std::vector<CutLine>& lines,
               int selectedIndex) {
    painter->setRenderHint(QPainter::Antialiasing);
    const auto map = [&](QPointF p) { return QPointF(xMap.transform(p.x()), yMap.transform(p.y())); };
    for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
        const CutLine& l = lines[static_cast<std::size_t>(i)];
        if (!l.onImage) continue;
        const bool selected = i == selectedIndex;
        const QPointF a = map(l.p0);
        const QPointF b = map(l.p1);
        QPen pen(l.color, selected ? 2.5 : 1.5);
        pen.setCosmetic(true);
        painter->setPen(pen);
        painter->drawLine(a, b);
        // The band averaged over, as dashed sides and ends.
        const double len = length(l);
        if (l.width > 1 && len > 0.0) {
            const double half = l.width / 2.0;
            const QPointF n(-(l.p1.y() - l.p0.y()) / len * half, (l.p1.x() - l.p0.x()) / len * half);
            QPen band(l.color, 1.0, Qt::DashLine);
            band.setCosmetic(true);
            painter->setPen(band);
            const QPointF a1 = map(l.p0 + n), a2 = map(l.p0 - n), b1 = map(l.p1 + n), b2 = map(l.p1 - n);
            painter->drawLine(a1, b1);
            painter->drawLine(a2, b2);
            painter->drawLine(a1, a2);
            painter->drawLine(b1, b2);
        }
        if (selected) {
            painter->setPen(QPen(Qt::black, 1.0));
            painter->setBrush(l.color);
            for (const QPointF& p : {a, b}) painter->drawRect(QRectF(p.x() - 3.5, p.y() - 3.5, 7.0, 7.0));
            painter->setBrush(Qt::NoBrush);
        }
        painter->setPen(l.color);
        painter->drawText(a + QPointF(6.0, -6.0), l.name);
    }
}

// What a view that is not current shows of the lines: drawn, no input.
class Snapshot : public fv::ui::CanvasTool {
public:
    explicit Snapshot(std::vector<CutLine> lines) : lines_(std::move(lines)) {}
    void draw(QPainter* painter, const QwtScaleMap& xMap, const QwtScaleMap& yMap) const override {
        drawLines(painter, xMap, yMap, lines_, -1);
    }

private:
    std::vector<CutLine> lines_;
};
} // namespace

fv::ui::CanvasTool* Tool::snapshot() const {
    if (model_->lines().empty()) return nullptr;
    return new Snapshot(model_->lines());
}

void Tool::draw(QPainter* painter, const QwtScaleMap& xMap, const QwtScaleMap& yMap) const {
    drawLines(painter, xMap, yMap, model_->lines(), model_->selected());
    const auto map = [&](QPointF p) { return QPointF(xMap.transform(p.x()), yMap.transform(p.y())); };
    if (marker_) {
        const QPointF m = map(*marker_);
        painter->setPen(QPen(Qt::black, 3.0));
        painter->drawEllipse(m, 5.0, 5.0);
        painter->setPen(QPen(Qt::white, 1.5));
        painter->drawEllipse(m, 5.0, 5.0);
    }
}

fv::Series profileSeries(const CutLine& line) {
    const std::vector<double>& distance = line.profile.distance;
    fv::Series s;
    s.title = Panel::tr("Cut line %1").arg(line.name).toStdString();
    s.x = {Panel::tr("distance along line").toStdString(), "px"};
    s.y = {Panel::tr("value").toStdString(), {}};
    if (distance.size() > 1)   // lineProfile's samples are equally spaced
        s.position = fv::Series::Steps{0.0, distance.back() / static_cast<double>(distance.size() - 1)};
    s.values = line.profile.value;
    return s;
}

// --- Panel -----------------------------------------------------------------

Panel::Panel(Model* model, Tool* tool, QWidget* parent) : QWidget(parent), model_(model), tool_(tool) {
    list_ = new QTreeWidget;
    list_->setColumnCount(3);
    list_->setHeaderLabels({tr("Line"), tr("Image"), tr("Plot")});
    list_->headerItem()->setToolTip(1, tr("Draw the line on the image"));
    list_->headerItem()->setToolTip(2, tr("Plot its profile"));
    list_->setRootIsDecorated(false);
    list_->setUniformRowHeights(true);
    list_->setContextMenuPolicy(Qt::CustomContextMenu);
    list_->header()->setStretchLastSection(false);
    list_->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    list_->setToolTip(tr("Tick to show a line on the image or its profile in the plot; "
                         "double-click a name (or right-click) to change its colour"));
    width_ = new QSpinBox;
    width_->setRange(1, 999);
    width_->setSingleStep(2);
    width_->setSuffix(tr(" px"));
    width_->setToolTip(tr("Width of the band averaged across the line (odd number of pixels)"));
    reduce_ = new QComboBox;
    reduce_->addItems({tr("Mean"), tr("Median")});
    reduce_->setToolTip(tr("How the pixels across the band are combined"));
    delete_ = new QToolButton;
    delete_->setText(tr("Delete"));
    clear_ = new QToolButton;
    clear_->setText(tr("Delete All"));
    copy_ = new QToolButton;
    copy_->setText(tr("Copy"));
    copy_->setToolTip(tr("Copy the profiles plotted as tab-separated text"));
    export_ = new QToolButton;
    export_->setText(tr("Export…"));
    export_->setToolTip(tr("Save the profiles plotted as CSV"));
    info_ = new QLabel;
    info_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    plot_ = new fv::ui::SeriesPlot;
    plot_->setTitlesFromCurves(false);   // also without a line
    plot_->setAxisTitle(QwtAxis::XBottom, tr("distance along line [px]"));
    plot_->setAxisTitle(QwtAxis::YLeft, tr("value"));
    plot_->canvas()->setMouseTracking(true);
    plot_->canvas()->installEventFilter(this);
    auto* fftSelected = new QAction(tr("FFT of Selected Line"), this);
    connect(fftSelected, &QAction::triggered, this, [this] {
        if (const CutLine* l = model_->line(model_->selected())) emit fftRequested(l->name);
    });
    plot_->navigator()->addMenuActions({fftSelected});

    auto* controls = new QHBoxLayout;
    controls->addWidget(new QLabel(tr("Width:")));
    controls->addWidget(width_);
    controls->addWidget(reduce_);
    controls->addWidget(delete_);
    controls->addWidget(clear_);
    controls->addStretch(1);
    controls->addWidget(copy_);
    controls->addWidget(export_);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addLayout(controls);
    auto* splitter = new QSplitter;
    splitter->addWidget(list_);
    splitter->addWidget(plot_);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({200, 600});
    layout->addWidget(splitter, 1);
    layout->addWidget(info_);

    connect(list_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
        model_->select(item ? list_->indexOfTopLevelItem(item) : -1);
    });
    connect(list_, &QTreeWidget::itemChanged, this, &Panel::listItemChanged);
    connect(list_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item, int column) {
        if (column == 0) chooseColor(list_->indexOfTopLevelItem(item));
    });
    connect(list_, &QWidget::customContextMenuRequested, this, [this](QPoint pos) {
        const int index = list_->indexOfTopLevelItem(list_->itemAt(pos));
        QMenu menu(this);
        QAction* colour = menu.addAction(tr("Colour…"), this, [this, index] { chooseColor(index); });
        QAction* remove = menu.addAction(tr("Delete"), this, [this, index] { model_->remove(index); });
        const QString name = index >= 0 ? model_->line(index)->name : QString();
        QAction* fft = menu.addAction(name.isEmpty() ? tr("FFT of Line") : tr("FFT of %1").arg(name), this,
                                      [this, name] { emit fftRequested(name); });
        colour->setEnabled(index >= 0);
        remove->setEnabled(index >= 0);
        fft->setEnabled(index >= 0);
        menu.addSeparator();
        const auto setAll = [this](bool image, bool on) {
            for (int i = 0; i < static_cast<int>(model_->lines().size()); ++i) {
                CutLine l = *model_->line(i);
                (image ? l.onImage : l.inPlot) = on;
                model_->set(i, l);
            }
        };
        const bool any = !model_->lines().empty();
        menu.addAction(tr("Show All on Image"), this, [setAll] { setAll(true, true); })->setEnabled(any);
        menu.addAction(tr("Hide All on Image"), this, [setAll] { setAll(true, false); })->setEnabled(any);
        menu.addAction(tr("Plot All"), this, [setAll] { setAll(false, true); })->setEnabled(any);
        menu.exec(list_->viewport()->mapToGlobal(pos));
    });
    connect(width_, &QSpinBox::valueChanged, this, [this](int w) {
        if (w % 2 == 0) {   // odd widths only: the band is centred on a pixel
            width_->setValue(w + 1);
            return;
        }
        editSelected(w, reduce_->currentIndex());
    });
    connect(reduce_, &QComboBox::currentIndexChanged, this, [this](int r) { editSelected(width_->value(), r); });
    connect(delete_, &QToolButton::clicked, this, [this] { model_->remove(model_->selected()); });
    connect(clear_, &QToolButton::clicked, model_, &Model::clear);
    connect(copy_, &QToolButton::clicked, this, [this] { QApplication::clipboard()->setText(plot_->text('\t')); });
    connect(export_, &QToolButton::clicked, this,
            [this] { fv::ui::saveCsv(this, tr("Export Cut Lines"), QStringLiteral("cutlines.csv"), plot_->text(',')); });
    connect(model_, &Model::changed, this, &Panel::rebuild);
    connect(model_, &Model::selectionChanged, this, &Panel::showSelected);
    connect(model_, &Model::profilesChanged, this, &Panel::updatePlot);
    rebuild();
}

void Panel::rebuild() {
    {
        // In place: this also runs inside the list's own itemChanged signal.
        const QSignalBlocker blocker(list_);
        const auto& lines = model_->lines();
        const int n = static_cast<int>(lines.size());
        while (list_->topLevelItemCount() > n) delete list_->takeTopLevelItem(list_->topLevelItemCount() - 1);
        while (list_->topLevelItemCount() < n) {
            auto* item = new QTreeWidgetItem(list_);
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        }
        for (int i = 0; i < n; ++i) {
            const CutLine& l = lines[static_cast<std::size_t>(i)];
            QTreeWidgetItem* item = list_->topLevelItem(i);
            QPixmap swatch(14, 14);
            swatch.fill(l.color);
            item->setIcon(0, QIcon(swatch));
            item->setText(0, l.name);
            item->setCheckState(1, l.onImage ? Qt::Checked : Qt::Unchecked);
            item->setCheckState(2, l.inPlot ? Qt::Checked : Qt::Unchecked);
        }
    }
    showSelected();
}

void Panel::showSelected() {
    const int sel = model_->selected();
    const CutLine* l = model_->line(sel);
    {
        const QSignalBlocker b1(list_), b2(width_), b3(reduce_);
        list_->setCurrentItem(sel >= 0 ? list_->topLevelItem(sel) : nullptr);
        if (l) {
            width_->setValue(l->width);
            reduce_->setCurrentIndex(l->reduce == fv::ProfileReduce::Median ? 1 : 0);
        }
    }
    width_->setEnabled(l);
    reduce_->setEnabled(l);
    delete_->setEnabled(l);
    clear_->setEnabled(!model_->lines().empty());
    updatePlot();
}

void Panel::listItemChanged(QTreeWidgetItem* item, int column) {
    const int index = list_->indexOfTopLevelItem(item);
    const CutLine* l = model_->line(index);
    if (!l || column == 0) return;
    CutLine edited = *l;
    (column == 1 ? edited.onImage : edited.inPlot) = item->checkState(column) == Qt::Checked;
    model_->set(index, edited);
}

void Panel::chooseColor(int index) {
    const CutLine* l = model_->line(index);
    if (!l) return;
    const QColor color = QColorDialog::getColor(l->color, this, tr("Colour of %1").arg(l->name));
    if (!color.isValid()) return;
    const CutLine* now = model_->line(index);   // the dialog ran an event loop
    if (!now) return;
    CutLine edited = *now;
    edited.color = color;
    model_->set(index, edited);
}

void Panel::editSelected(int width, int reduce) {
    const CutLine* l = model_->line(model_->selected());
    if (!l) return;
    CutLine edited = *l;
    edited.width = width;
    edited.reduce = reduce == 1 ? fv::ProfileReduce::Median : fv::ProfileReduce::Mean;
    model_->set(model_->selected(), edited);
}

void Panel::updatePlot() {
    const auto& lines = model_->lines();
    std::vector<fv::ui::PlotCurve> curves;
    bool plotted = false;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const CutLine& l = lines[i];
        curves.push_back({profileSeries(l), l.color, fv::ui::CurveStyle::Line, l.inPlot,
                          static_cast<int>(i) == model_->selected() ? 2.0 : 1.0});
        curves.back().smooth = true;
        plotted = plotted || (l.inPlot && !l.profile.value.empty());
    }
    plot_->setCurves(std::move(curves));
    copy_->setEnabled(plotted);
    export_->setEnabled(plotted);

    const CutLine* l = model_->line(model_->selected());
    if (!l) {
        info_->setText(lines.empty() ? tr("Tools ▸ Draw Cut Line (L), then drag on the image; hold Ctrl for a "
                                          "horizontal or vertical line.")
                                     : tr("Click a line to select it."));
        return;
    }
    if (!l->error.isEmpty()) {
        info_->setText(tr("%1: %2").arg(l->name, l->error));
        return;
    }
    std::size_t valid = 0;
    for (std::uint32_t c : l->profile.count) valid += c > 0 ? 1 : 0;
    info_->setText(tr("%1: (%2, %3) → (%4, %5), length %6 px, %7 samples (%8 with data), width %9 px (%10)")
                       .arg(l->name)
                       .arg(l->p0.x())
                       .arg(l->p0.y())
                       .arg(l->p1.x())
                       .arg(l->p1.y())
                       .arg(length(*l), 0, 'f', 1)
                       .arg(l->profile.value.size())
                       .arg(valid)
                       .arg(l->width)
                       .arg(reduceName(l->reduce)));
}

bool Panel::eventFilter(QObject* watched, QEvent* event) {
    if (watched == plot_->canvas()) {
        if (event->type() == QEvent::MouseMove && static_cast<QMouseEvent*>(event)->buttons() == Qt::NoButton) {
            // Mark the point of the selected line under the plot cursor.
            const CutLine* l = model_->line(model_->selected());
            const double len = l ? length(*l) : 0.0;
            if (l) {
                const double d = plot_->invTransform(QwtAxis::XBottom, static_cast<QMouseEvent*>(event)->position().x());
                const double t = len > 0.0 ? std::clamp(d / len, 0.0, 1.0) : 0.0;
                tool_->setMarker(l->p0 + t * (l->p1 - l->p0));
            }
        } else if (event->type() == QEvent::Leave) {
            tool_->setMarker(std::nullopt);
        }
    }
    return QWidget::eventFilter(watched, event);
}

// --- Plugin ----------------------------------------------------------------

void Plugin::initialize(fv::ui::PluginHost& host) {
    host_ = &host;
    task_ = new fv::ui::LatestTask(this);
    tool_ = new Tool(&model_, this);
    host.addCanvasTool(tool_);
    connect(&host, &fv::ui::PluginHost::canvasClicked, tool_, &Tool::canvasClicked);

    action_ = new QAction(tr("Draw Cut &Line"), this);
    action_->setCheckable(true);
    action_->setShortcut(QKeySequence(Qt::Key_L));
    action_->setToolTip(tr("Draw a cut line (L): drag on the image; hold Ctrl for horizontal or vertical"));
    connect(action_, &QAction::toggled, this, [this](bool on) {
        fv::ui::CanvasView* canvas = host_->canvas();
        if (on) canvas->setActiveTool(tool_);
        else if (canvas->activeTool() == tool_) canvas->setActiveTool(nullptr);
    });
    connect(tool_, &fv::ui::CanvasTool::activeChanged, action_, &QAction::setChecked);
    host.addToolAction(action_);

    auto* panel = new Panel(&model_, tool_);
    connect(panel, &Panel::fftRequested, this, [this](const QString& name) {
        if (!host_->requestSeries(QStringLiteral("cutline:") + name))
            QMessageBox::information(host_->window(), tr("FFT"), tr("The FFT plugin is not loaded."));
    });
    QDockWidget* dock = host.addDock(panel, tr("Cut Lines"), QStringLiteral("cutLineDock"), ui::PanelGroup::Regions);
    // The panel's own shortcut, beside L for drawing (as Ctrl+R / Ctrl+Shift+R
    // pair Regions and ROIs; Ctrl+L is Layers).
    dock->toggleViewAction()->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_L));
    // Show the plot when the first line is drawn.
    connect(&model_, &Model::changed, this, [this, dock, count = std::size_t{0}]() mutable {
        if (model_.lines().size() > count && !dock->isVisible()) dock->show();
        count = model_.lines().size();
    });

    connect(&model_, &Model::changed, this, &Plugin::scheduleProfiles);
    connect(&host, &fv::ui::PluginHost::dataChanged, this, &Plugin::scheduleProfiles);

    // Python: viewer.call_plugin("cutline", "get") -> lines and their profiles.
    host.addRemoteMethod("cutline", "get", [this](const QJsonObject&) {
        ensureProfiles();
        fv::remote::PluginResult result;
        QJsonArray lines;
        for (const CutLine& l : model_.lines()) {
            lines.append(QJsonObject{{"name", l.name},
                                     {"x0", l.p0.x()},
                                     {"y0", l.p0.y()},
                                     {"x1", l.p1.x()},
                                     {"y1", l.p1.y()},
                                     {"width", l.width},
                                     {"reduce", reduceName(l.reduce)},
                                     {"color", l.color.name()},
                                     {"on_image", l.onImage},
                                     {"in_plot", l.inPlot}});
            const std::string n = l.name.toStdString();
            addArray(result, n + ".distance", l.profile.distance);
            addArray(result, n + ".value", l.profile.value);
            addArray(result, n + ".x", l.profile.x);
            addArray(result, n + ".y", l.profile.y);
        }
        const fv::ui::PluginHost& h = *host_;
        result.json = QJsonDocument(QJsonObject{{"plane", static_cast<qint64>(h.plane())},
                                                {"selected", model_.selected()},
                                                {"lines", lines}})
                          .toJson(QJsonDocument::Compact)
                          .toStdString();
        return result;
    });
}

void Plugin::scheduleProfiles() {
    if (profilesQueued_) return;
    profilesQueued_ = true;
    QTimer::singleShot(0, this, [this] {
        if (profilesQueued_) computeProfiles();
    });
}

void Plugin::ensureProfiles() {
    if (profilesQueued_ || task_->busy()) computeProfiles(true);
}

void Plugin::computeProfiles(bool wait) {
    profilesQueued_ = false;
    struct Line {
        QString name;
        QPointF p0, p1;
        int width;
        fv::ProfileReduce reduce;
    };
    struct Out {
        QString name;
        fv::LineProfile profile;
        QString error;
    };
    std::vector<Line> lines;
    for (const CutLine& l : model_.lines()) lines.push_back({l.name, l.p0, l.p1, l.width, l.reduce});
    // Copies only: on a worker thread for a server's target.
    const auto sample = [lines, frame = host_->frame(), plane = host_->plane()] {
        std::vector<Out> out;
        for (const Line& l : lines) {
            Out o{l.name, {}, {}};
            if (!frame.empty()) {
                try {   // a target on a server: sampled there, and that can fail
                    o.profile = fv::lineProfile(frame, plane, l.p0.x(), l.p0.y(), l.p1.x(), l.p1.y(), l.width,
                                                l.reduce);
                } catch (const std::exception& e) {
                    o.error = QString::fromStdString(e.what());
                }
            }
            out.push_back(std::move(o));
        }
        return out;
    };
    const auto apply = [this](std::vector<Out> out) {
        // Lines may have been added or removed meanwhile: match by name.
        for (Out& o : out)
            for (int i = 0; i < static_cast<int>(model_.lines().size()); ++i)
                if (model_.line(i)->name == o.name) model_.setProfile(i, std::move(o.profile), std::move(o.error));
        emit model_.profilesChanged();
        publishSeries();
    };
    if (!wait && fv::frameServer(host_->frame())) {
        task_->run([sample, apply]() -> std::function<void()> {
            return [apply, out = sample()]() mutable { apply(std::move(out)); };
        });
        return;
    }
    task_->cancel();
    apply(sample());
}

void Plugin::publishSeries() {
    std::vector<QString> ids;
    for (const CutLine& l : model_.lines()) {
        const QString id = QStringLiteral("cutline:") + l.name;
        ids.push_back(id);
        const QString name = l.name;
        host_->addSeries(id, tr("Cut line %1").arg(name), tr("Cut lines"), [this, name] {
            ensureProfiles();
            for (const CutLine& line : model_.lines())
                if (line.name == name) return profileSeries(line);
            return fv::Series{};
        });
    }
    for (const QString& old : seriesIds_)
        if (std::find(ids.begin(), ids.end(), old) == ids.end()) host_->removeSeries(old);
    seriesIds_ = std::move(ids);
}

} // namespace fv::plugins::cutline
