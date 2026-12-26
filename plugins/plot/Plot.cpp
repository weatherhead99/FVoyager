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
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QPixmap>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <optional>
#include <variant>

namespace fv::plugins::plot {

using fv::ui::CurveStyle;
using fv::ui::PlotCurve;

namespace {

// As the cut lines', on the same black canvas.
const std::array<QColor, 6> kColors{QColor(0, 220, 255),  QColor(255, 80, 200),  QColor(150, 255, 80),
                                    QColor(255, 140, 0),  QColor(180, 140, 255), QColor(255, 255, 255)};

constexpr int kReadDelayMs = 30;     // several changes at once (a line dragged) are read together
constexpr int kEntryRole = Qt::UserRole;   // an item's index in entries_

QIcon colorIcon(const QColor& color) {   // no colour yet: an empty space
    QPixmap pixmap(12, 12);
    pixmap.fill(color.isValid() ? color : QColor(Qt::transparent));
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
    plot_->setPointTracking(true);

    const auto button = [](const QString& text, const QString& tip) {
        auto* b = new QToolButton;
        b->setText(text);
        b->setToolTip(tip);
        return b;
    };
    keep_ = button(tr("Keep Copy"), tr("Add the selected curves again as they are now, to compare them with later ones"));
    remove_ = button(tr("Remove"), tr("Remove the selected table plots and copies (Delete). What another panel plots "
                                      "can only be unticked"));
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

    list_ = new QTreeWidget;
    list_->setHeaderHidden(true);
    list_->setIndentation(12);
    list_->setTextElideMode(Qt::ElideMiddle);   // the end tells copies and columns apart
    list_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    list_->setToolTip(tr("Tick a curve to show it; double-click to rename it. Those in italics follow the panel they are from"));
    list_->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    auto* remove = new QAction(tr("Remove"), list_);
    remove->setShortcut(QKeySequence::Delete);
    remove->setShortcutContext(Qt::WidgetShortcut);
    list_->addAction(remove);
    info_ = new QLabel;
    info_->setTextFormat(Qt::PlainText);
    info_->setWordWrap(true);

    auto* controls = new QHBoxLayout;
    for (QWidget* w : std::initializer_list<QWidget*>{keep_, remove_, color_, style_, logX_, logY_}) controls->addWidget(w);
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

    timer_ = new QTimer(this);
    timer_->setSingleShot(true);
    timer_->setInterval(kReadDelayMs);
    connect(timer_, &QTimer::timeout, this, &Panel::readStale);
    connect(&host_, &fv::ui::PluginHost::seriesListChanged, this, &Panel::refreshOffered);
    connect(&host_, &fv::ui::PluginHost::seriesChanged, this, &Panel::sourceChanged);
    connect(keep_, &QToolButton::clicked, this, &Panel::keepCopy);
    connect(remove_, &QToolButton::clicked, this, &Panel::removeSelected);
    connect(remove, &QAction::triggered, this, &Panel::removeSelected);
    connect(color_, &QToolButton::clicked, this, &Panel::chooseColor);
    connect(copy_, &QToolButton::clicked, this, &Panel::copy);
    connect(export_, &QToolButton::clicked, this, &Panel::exportCsv);
    connect(style_, &QComboBox::activated, this, &Panel::styleChosen);
    connect(list_, &QTreeWidget::itemChanged, this, &Panel::itemChanged);
    connect(list_, &QTreeWidget::itemSelectionChanged, this, &Panel::updateControls);
    connect(list_, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem* item) { collapsed_.insert(item->text(0)); });
    connect(list_, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* item) { collapsed_.erase(item->text(0)); });
    for (QCheckBox* box : {logX_, logY_})
        connect(box, &QCheckBox::toggled, this, [this] {
            plot_->setLogarithmic(logX_->isChecked(), logY_->isChecked());
            updateControls();
        });
    connect(plot_, &fv::ui::SeriesPlot::pointHovered, this, &Panel::showPoint);
    refreshOffered();
    updateControls();
}

QString Panel::Entry::title() const {
    if (!name.isEmpty()) return name;
    return curve.series.title.empty() ? offered : QString::fromStdString(curve.series.title);
}

std::vector<std::size_t> Panel::selected() const {
    std::vector<std::size_t> out;
    for (const QTreeWidgetItem* item : list_->selectedItems()) out.push_back(item->data(0, kEntryRole).toULongLong());
    std::sort(out.begin(), out.end());
    return out;
}

std::set<int> Panel::selectedKeys() const {
    std::set<int> keys;
    for (std::size_t i : selected()) keys.insert(entries_[i].key);
    return keys;
}

QColor Panel::freshColor() const {   // the first of those used least
    const auto uses = [this](const QColor& c) {
        return std::count_if(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.curve.color == c; });
    };
    return *std::min_element(kColors.begin(), kColors.end(), [&](const QColor& a, const QColor& b) { return uses(a) < uses(b); });
}

// --- what other panels plot ----------------------------------------------------------

void Panel::refreshOffered() {
    if (!reading_.isEmpty()) {   // read() is using an entry
        QMetaObject::invokeMethod(this, &Panel::refreshOffered, Qt::QueuedConnection);
        return;
    }
    const std::vector<fv::ui::PluginHost::SeriesInfo> offered = host_.seriesList();
    const std::set<int> keys = selectedKeys();   // before the indices change
    std::erase_if(entries_, [&](const Entry& e) {
        // One not made (any more) stays while it is ticked: it may come back.
        return e.follows() && std::none_of(offered.begin(), offered.end(), [&](const auto& o) {
            return o.id == e.id && (o.made || e.curve.visible);
        });
    });
    for (const auto& o : offered) {
        const auto it = std::find_if(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.id == o.id; });
        if (it != entries_.end()) {
            it->offered = o.title;
            it->section = o.section;
            it->made = o.made;
            continue;
        }
        if (!o.made) continue;   // ticking it would have its panel make it
        Entry e;
        e.id = o.id;
        e.offered = o.title;
        e.section = o.section;
        e.curve.color = QColor();   // given one when it is first shown
        e.curve.visible = false;
        insert(std::move(e));
    }
    updatePlot();
    rebuildList(keys);
}

void Panel::sourceChanged(const QString& id) {
    if (id == reading_) return;   // reading it had it computed
    for (Entry& e : entries_)
        if (e.id == id && e.follows()) {
            e.stale = true;
            if (e.curve.visible && isVisible() && !timer_->isActive()) timer_->start();
        }
}

void Panel::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    timer_->start();   // what changed meanwhile
}

void Panel::readStale() {
    if (!isVisible()) return;   // when it is shown
    bool changed = false;
    for (Entry& e : entries_)
        if (e.follows() && e.stale && e.curve.visible) {
            read(e);
            changed = true;
        }
    if (!changed) return;
    updatePlot();
    syncList();
    updateControls();
}

void Panel::read(Entry& entry) {
    entry.stale = false;
    entry.problem.clear();
    reading_ = entry.id;
    try {
        entry.curve.series = host_.series(entry.id).value_or(fv::Series{});
        if (entry.curve.series.size() == 0) entry.problem = tr("no data to plot");
    } catch (const std::exception& e) {
        entry.curve.series = {};
        entry.problem = QString::fromStdString(e.what());
    }
    reading_.clear();
}

// --- the entries ---------------------------------------------------------------------

void Panel::insert(Entry entry) {
    entry.key = nextKey_++;
    const auto before = [](const Entry& a, const Entry& b) {
        if (a.section != b.section) return QString::localeAwareCompare(a.section, b.section) < 0;
        return a.follows() && !b.follows();
    };
    entries_.insert(std::upper_bound(entries_.begin(), entries_.end(), entry, before), std::move(entry));
}

void Panel::add(const fv::Series& series, const QString& section) {
    Entry e;
    e.section = section;
    e.stale = false;
    e.curve.series = series;
    e.curve.color = freshColor();
    collapsed_.erase(section);
    insert(std::move(e));
    updatePlot();
    plot_->navigator()->reset();   // a zoomed plot might not show it
    rebuildList({nextKey_ - 1});
}

void Panel::keepCopy() {
    std::vector<Entry> copies;
    for (std::size_t i : selected()) {
        Entry& e = entries_[i];
        if (e.follows() && e.stale) read(e);
        if (e.problem.isEmpty()) copies.push_back(e);
    }
    std::set<int> keys;
    for (Entry& c : copies) {
        const QString title = c.title();
        const auto taken = [&](const QString& t) {
            return std::any_of(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.title() == t; });
        };
        c.name = tr("%1, copy").arg(title);
        for (int n = 2; taken(c.name); ++n) c.name = tr("%1, copy %2").arg(title).arg(n);
        c.id.clear();
        c.curve.visible = true;
        c.curve.color = freshColor();
        collapsed_.erase(c.section);
        keys.insert(nextKey_);
        insert(std::move(c));
    }
    updatePlot();
    if (keys.empty()) syncList();
    else rebuildList(keys);
    updateControls();
}

void Panel::removeSelected() {   // what another panel plots stays listed
    std::vector<std::size_t> rows = selected();
    std::erase_if(rows, [this](std::size_t i) { return entries_[i].follows(); });
    if (rows.empty()) return;
    for (auto r = rows.rbegin(); r != rows.rend(); ++r) entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(*r));
    std::set<int> keys;
    if (!entries_.empty()) keys.insert(entries_[std::min(rows.front(), entries_.size() - 1)].key);
    updatePlot();
    rebuildList(keys);
}

void Panel::updatePlot() {
    std::vector<PlotCurve> curves;
    for (const Entry& e : entries_) {
        curves.push_back(e.curve);
        curves.back().series.title = e.title().toStdString();
        if (!e.curve.visible) curves.back().series = {};   // no time spent on it
    }
    plot_->setCurves(std::move(curves));
}

// --- the list ------------------------------------------------------------------------

void Panel::rebuildList(const std::set<int>& keys) {
    {
        const QSignalBlocker blocker(list_);
        list_->clear();
        QTreeWidgetItem* section = nullptr;
        for (std::size_t i = 0; i < entries_.size(); ++i) {
            const Entry& e = entries_[i];
            if (!section || section->text(0) != e.section) {
                section = new QTreeWidgetItem(list_, {e.section});
                section->setFlags(Qt::ItemIsEnabled);
                QFont font = list_->font();
                font.setBold(true);
                section->setFont(0, font);
            }
            auto* item = new QTreeWidgetItem(section);
            item->setData(0, kEntryRole, static_cast<qulonglong>(i));
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable | Qt::ItemIsEditable);
            QFont font = list_->font();
            font.setItalic(e.follows());
            item->setFont(0, font);
            item->setSelected(keys.count(e.key) > 0);
        }
        for (int i = 0; i < list_->topLevelItemCount(); ++i) {
            QTreeWidgetItem* item = list_->topLevelItem(i);
            item->setExpanded(collapsed_.count(item->text(0)) == 0);
        }
    }
    syncList();
    updateControls();
}

void Panel::syncList() {
    const QSignalBlocker blocker(list_);
    for (int s = 0; s < list_->topLevelItemCount(); ++s)
        for (int i = 0; i < list_->topLevelItem(s)->childCount(); ++i) {
            QTreeWidgetItem* item = list_->topLevelItem(s)->child(i);
            const Entry& e = entries_[item->data(0, kEntryRole).toULongLong()];
            item->setText(0, e.title());
            item->setToolTip(0, e.title());
            item->setIcon(0, colorIcon(e.curve.color));
            item->setCheckState(0, e.curve.visible ? Qt::Checked : Qt::Unchecked);
        }
}

void Panel::itemChanged(QTreeWidgetItem* item) {   // a tick or a name
    if (!item->parent()) return;
    Entry& e = entries_[item->data(0, kEntryRole).toULongLong()];
    if (item->text(0) != e.title()) e.name = item->text(0).trimmed();   // empty: its own title again
    e.curve.visible = item->checkState(0) == Qt::Checked;
    if (e.curve.visible) {
        if (!e.curve.color.isValid()) e.curve.color = freshColor();
        if (e.follows() && e.stale) read(e);
    } else if (e.follows() && !e.made) {
        QMetaObject::invokeMethod(this, &Panel::refreshOffered, Qt::QueuedConnection);   // it goes; not from within the list's signal
    }
    updatePlot();
    syncList();
    updateControls();
}

void Panel::styleChosen() {
    for (std::size_t i : selected()) entries_[i].curve.style = static_cast<CurveStyle>(style_->currentData().toInt());
    updatePlot();
}

void Panel::chooseColor() {
    const std::set<int> keys = selectedKeys();
    if (keys.empty()) return;
    const QColor before = entries_[selected().front()].curve.color;
    const QColor color = QColorDialog::getColor(before.isValid() ? before : freshColor(), this, tr("Curve Colour"));
    if (!color.isValid()) return;
    for (Entry& e : entries_)   // the list may have changed meanwhile
        if (keys.count(e.key) > 0) e.curve.color = color;
    updatePlot();
    syncList();
    updateControls();
}

void Panel::updateControls() {
    const std::vector<std::size_t> rows = selected();
    for (QWidget* w : std::initializer_list<QWidget*>{keep_, color_, style_}) w->setEnabled(!rows.empty());
    remove_->setEnabled(std::any_of(rows.begin(), rows.end(), [this](std::size_t i) { return !entries_[i].follows(); }));
    if (!rows.empty()) style_->setCurrentIndex(style_->findData(static_cast<int>(entries_[rows.front()].curve.style)));
    const bool shown = std::any_of(entries_.begin(), entries_.end(),
                                   [](const Entry& e) { return e.curve.visible && e.curve.series.size() > 0; });
    copy_->setEnabled(shown);
    export_->setEnabled(shown);
    showPoint(-1, -1);
}

void Panel::showPoint(int curve, qsizetype point) {
    if (curve < 0) {
        QStringList notes;
        bool ticked = false;
        for (const Entry& e : entries_) {
            ticked = ticked || e.curve.visible;
            if (e.curve.visible && !e.problem.isEmpty()) notes << tr("%1: %2").arg(e.title(), e.problem);
        }
        if (entries_.empty())
            notes << tr("Nothing to plot yet. Draw a cut line, open the Histogram or Overscan panel, or use Plot… in the Table panel.");
        else if (!ticked) notes << tr("Nothing plotted. Tick a curve in the list, or use Plot… in the Table panel.");
        if (const QString note = plot_->note(); !note.isEmpty()) notes << note;
        info_->setText(notes.join(QStringLiteral("; ")));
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
    fv::ui::saveCsv(this, tr("Export Plot"), QStringLiteral("plot.csv"), plot_->text(','));
}

// --- Plugin --------------------------------------------------------------------------

void Plugin::initialize(fv::ui::PluginHost& host) {
    panel_ = new Panel(host);
    QDockWidget* dock = host.addDock(panel_, tr("Plot"), QStringLiteral("plotDock"));
    QAction* action = dock->toggleViewAction();
    action->setText(tr("&Plot"));
    action->setShortcut(QKeySequence(Qt::Key_P));
    action->setToolTip(tr("Plot table columns, cut lines and other 1-D data together (P)"));
    host.addToolAction(action);

    connect(&host, &fv::ui::PluginHost::plotRequested, this, [this, dock](const fv::Series& series, const QString& section) {
        panel_->add(series, section);
        dock->show();
        dock->raise();
    });
}

} // namespace fv::plugins::plot
