#include "Plot.h"

#include "fv/ui/PlotNavigator.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QColorDialog>
#include <QComboBox>
#include <QDockWidget>
#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPixmap>
#include <QSignalBlocker>
#include <QSplitter>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <variant>

namespace fv::plugins::plot {

using fv::ui::CurveStyle;
using fv::ui::PlotCurve;

namespace {

// As the cut lines', on the same black canvas.
const std::array<QColor, 6> kColors{QColor(0, 220, 255),  QColor(255, 80, 200),  QColor(150, 255, 80),
                                    QColor(255, 140, 0),  QColor(180, 140, 255), QColor(255, 255, 255)};

QIcon colorIcon(const QColor& color) {
    QPixmap pixmap(12, 12);
    pixmap.fill(color);
    return pixmap;
}

QString value(double v, double error) {
    QString out = QString::number(v, 'g', 8);
    if (std::isfinite(error) && error > 0.0) out += QStringLiteral(" ± ") + QString::number(error, 'g', 3);
    return out;
}

} // namespace

Panel::Panel(fv::ui::PluginHost& host, QWidget* parent) : QWidget(parent), host_(host) {
    plot_ = new fv::ui::SeriesPlot;

    const auto button = [](const QString& text, const QString& tip) {
        auto* b = new QToolButton;
        b->setText(text);
        b->setToolTip(tip);
        return b;
    };
    auto* add = button(tr("Add"), tr("Add what another panel shows now: a cut line, the histogram, …"));
    addMenu_ = new QMenu(add);
    add->setMenu(addMenu_);
    add->setPopupMode(QToolButton::InstantPopup);
    remove_ = button(tr("Remove"), tr("Remove the selected curves (Delete)"));
    color_ = button(tr("Colour…"), tr("The colour of the selected curves"));
    copy_ = button(tr("Copy"), tr("Copy the curves shown as tab-separated text"));
    export_ = button(tr("Export…"), tr("Save the curves shown as CSV"));
    style_ = new QComboBox;
    style_->setToolTip(tr("How the selected curves are drawn. Automatic: a line for equally spaced data, "
                          "points for other data, steps for bins"));
    style_->addItem(tr("Automatic"), static_cast<int>(CurveStyle::Auto));
    style_->addItem(tr("Line"), static_cast<int>(CurveStyle::Line));
    style_->addItem(tr("Points"), static_cast<int>(CurveStyle::Points));
    style_->addItem(tr("Line and points"), static_cast<int>(CurveStyle::LineAndPoints));
    style_->addItem(tr("Steps"), static_cast<int>(CurveStyle::Steps));
    logX_ = new QCheckBox(tr("Log x"));
    logY_ = new QCheckBox(tr("Log y"));
    for (QCheckBox* box : {logX_, logY_}) box->setToolTip(tr("A logarithmic axis; points at or below zero are not shown"));

    list_ = new QListWidget;
    list_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    list_->setToolTip(tr("Tick a curve to show it; double-click to rename it"));
    list_->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    auto* remove = new QAction(tr("Remove"), list_);
    remove->setShortcut(QKeySequence::Delete);
    remove->setShortcutContext(Qt::WidgetShortcut);
    list_->addAction(remove);
    info_ = new QLabel;
    info_->setTextFormat(Qt::PlainText);
    info_->setWordWrap(true);

    auto* controls = new QHBoxLayout;
    for (QWidget* w : std::initializer_list<QWidget*>{add, remove_, color_, style_, logX_, logY_}) controls->addWidget(w);
    controls->addStretch(1);
    controls->addWidget(copy_);
    controls->addWidget(export_);
    auto* splitter = new QSplitter;
    splitter->addWidget(plot_);
    splitter->addWidget(list_);
    splitter->setStretchFactor(0, 4);
    splitter->setStretchFactor(1, 1);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addLayout(controls);
    layout->addWidget(splitter, 1);
    layout->addWidget(info_);

    connect(addMenu_, &QMenu::aboutToShow, this, &Panel::fillAddMenu);
    connect(remove_, &QToolButton::clicked, this, &Panel::removeSelected);
    connect(remove, &QAction::triggered, this, &Panel::removeSelected);
    connect(color_, &QToolButton::clicked, this, &Panel::chooseColor);
    connect(copy_, &QToolButton::clicked, this, &Panel::copy);
    connect(export_, &QToolButton::clicked, this, &Panel::exportCsv);
    connect(style_, &QComboBox::activated, this, &Panel::styleChosen);
    connect(list_, &QListWidget::itemChanged, this, &Panel::listChanged);
    connect(list_, &QListWidget::itemSelectionChanged, this, &Panel::updateControls);
    for (QCheckBox* box : {logX_, logY_})
        connect(box, &QCheckBox::toggled, this, [this] {
            plot_->setLogarithmic(logX_->isChecked(), logY_->isChecked());
            updateControls();
        });
    connect(plot_, &fv::ui::SeriesPlot::pointHovered, this, &Panel::showPoint);
    updateControls();
}

std::vector<int> Panel::selected() const {
    std::vector<int> rows;
    for (const QModelIndex& i : list_->selectionModel()->selectedRows()) rows.push_back(i.row());
    std::sort(rows.begin(), rows.end());
    return rows;
}

void Panel::add(const fv::Series& series) {
    std::vector<PlotCurve> curves = plot_->curves();
    PlotCurve c;
    c.series = series;
    c.color = kColors[static_cast<std::size_t>(nextColor_++) % kColors.size()];
    curves.push_back(std::move(c));
    const int row = static_cast<int>(curves.size()) - 1;
    plot_->setCurves(std::move(curves));
    plot_->navigator()->reset();   // a zoomed plot might not show it
    rebuildList({row});
}

void Panel::fillAddMenu() {
    addMenu_->clear();
    for (const auto& [id, title] : host_.seriesList())
        addMenu_->addAction(title, this, [this, id = id] { addOffered(id); });
    if (addMenu_->isEmpty()) addMenu_->addAction(tr("Nothing to add"))->setEnabled(false);
}

void Panel::addOffered(const QString& id) {
    try {
        const std::optional<fv::Series> s = host_.series(id);
        if (s && s->size() > 0) add(*s);
        else info_->setText(tr("%1: no data to plot").arg(s ? QString::fromStdString(s->title) : id));
    } catch (const std::exception& e) {
        info_->setText(QString::fromStdString(e.what()));
    }
}

void Panel::removeSelected() {
    const std::vector<int> rows = selected();
    if (rows.empty()) return;
    std::vector<PlotCurve> curves = plot_->curves();
    for (auto r = rows.rbegin(); r != rows.rend(); ++r) curves.erase(curves.begin() + *r);
    if (curves.empty()) nextColor_ = 0;
    const int next = std::min(rows.front(), static_cast<int>(curves.size()) - 1);
    plot_->setCurves(std::move(curves));
    rebuildList(next >= 0 ? std::vector<int>{next} : std::vector<int>{});
}

void Panel::rebuildList(const std::vector<int>& rows) {
    {
        const QSignalBlocker blocker(list_);
        list_->clear();
        for (const PlotCurve& c : plot_->curves()) {
            auto* item = new QListWidgetItem(colorIcon(c.color), QString::fromStdString(c.series.title), list_);
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsEditable);
            item->setCheckState(c.visible ? Qt::Checked : Qt::Unchecked);
        }
        for (int row : rows) list_->item(row)->setSelected(true);
    }
    updateControls();
}

void Panel::listChanged() {   // a tick or a name
    std::vector<PlotCurve> curves = plot_->curves();
    for (int row = 0; row < list_->count(); ++row) {
        PlotCurve& c = curves[static_cast<std::size_t>(row)];
        c.visible = list_->item(row)->checkState() == Qt::Checked;
        c.series.title = list_->item(row)->text().toStdString();
    }
    plot_->setCurves(std::move(curves));
    updateControls();
}

void Panel::styleChosen() {
    std::vector<PlotCurve> curves = plot_->curves();
    for (int row : selected())
        curves[static_cast<std::size_t>(row)].style = static_cast<CurveStyle>(style_->currentData().toInt());
    plot_->setCurves(std::move(curves));
}

void Panel::chooseColor() {
    const std::vector<int> rows = selected();
    if (rows.empty()) return;
    std::vector<PlotCurve> curves = plot_->curves();
    const QColor color = QColorDialog::getColor(curves[static_cast<std::size_t>(rows.front())].color, this, tr("Curve Colour"));
    if (!color.isValid()) return;
    for (int row : rows) curves[static_cast<std::size_t>(row)].color = color;
    plot_->setCurves(std::move(curves));
    rebuildList(rows);
}

void Panel::updateControls() {
    const std::vector<int> rows = selected();
    for (QWidget* w : std::initializer_list<QWidget*>{remove_, color_, style_}) w->setEnabled(!rows.empty());
    const std::vector<PlotCurve>& curves = plot_->curves();
    if (!rows.empty())
        style_->setCurrentIndex(style_->findData(static_cast<int>(curves[static_cast<std::size_t>(rows.front())].style)));
    const bool shown = std::any_of(curves.begin(), curves.end(), [](const PlotCurve& c) { return c.visible; });
    copy_->setEnabled(shown);
    export_->setEnabled(shown);
    showPoint(-1, -1);
}

void Panel::showPoint(int curve, qsizetype point) {
    if (curve < 0) {
        info_->setText(plot_->curves().empty() ? tr("Nothing plotted. Use Plot… in the Table panel, or Add.") : plot_->note());
        return;
    }
    const fv::Series& s = plot_->curves()[static_cast<std::size_t>(curve)].series;
    const auto i = static_cast<std::size_t>(point);
    const auto with = [](const QString& text, const fv::Quantity& q) {
        const QString named = q.name.empty() ? text : QString::fromStdString(q.name) + QStringLiteral(" = ") + text;
        return q.unit.empty() ? named : named + ' ' + QString::fromStdString(q.unit);
    };
    QStringList parts{with(value(s.at(i), s.xError.empty() ? 0.0 : s.xError[i]), s.x),
                      with(value(s.values[i], s.error.empty() ? 0.0 : s.error[i]), s.y)};
    for (const fv::Series::Detail& d : s.details)
        parts << with(std::holds_alternative<std::vector<double>>(d.values)
                          ? QString::number(std::get<std::vector<double>>(d.values)[i], 'g', 8)
                          : QString::fromStdString(std::get<std::vector<std::string>>(d.values)[i]),
                      d.what);
    if (!s.excluded.empty() && s.excluded[i]) parts << tr("excluded");
    info_->setText(QString::fromStdString(s.title) + QStringLiteral(": ") + parts.join(QStringLiteral(", ")));
}

void Panel::copy() { QApplication::clipboard()->setText(plot_->text('\t')); }

void Panel::exportCsv() {
    const QString path = QFileDialog::getSaveFileName(this, tr("Export Plot"), QStringLiteral("plot.csv"), tr("CSV (*.csv)"));
    if (path.isEmpty()) return;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text) || file.write(plot_->text(',').toUtf8()) < 0 || !file.flush())
        QMessageBox::warning(this, tr("Export Plot"), tr("Cannot write %1: %2").arg(path, file.errorString()));
}

// --- Plugin --------------------------------------------------------------------------

void Plugin::initialize(fv::ui::PluginHost& host) {
    panel_ = new Panel(host);
    QDockWidget* dock = host.addDock(panel_, tr("Plot"), QStringLiteral("plotDock"));
    QAction* action = dock->toggleViewAction();
    action->setText(tr("&Plot"));
    action->setShortcut(QKeySequence(Qt::Key_P));
    action->setToolTip(tr("Plot table columns and other 1-D data (P)"));
    host.addToolAction(action);

    connect(&host, &fv::ui::PluginHost::plotRequested, this, [this, dock](const fv::Series& series) {
        panel_->add(series);
        dock->show();
        dock->raise();
    });
}

} // namespace fv::plugins::plot
