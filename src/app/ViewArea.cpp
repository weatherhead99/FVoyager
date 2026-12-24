#include "ViewArea.h"

#include "fv/ui/ImageView.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QSettings>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace fv::app {

namespace {
constexpr int kBorder = 2;   // the current view's highlight
}

// --- ViewPane ---------------------------------------------------------------

ViewPane::ViewPane(ViewArea* area, ui::ImageView* view, const QString& name)
    : QWidget(area), area_(area), view_(view), name_(name) {
    caption_ = new QWidget(this);
    auto* row = new QHBoxLayout(caption_);
    row->setContentsMargins(4, 0, 0, 0);
    row->setSpacing(2);
    label_ = new QLabel(caption_);
    label_->setTextFormat(Qt::PlainText);
    row->addWidget(label_, 1);
    detachButton_ = new QToolButton(caption_);
    detachButton_->setAutoRaise(true);
    connect(detachButton_, &QToolButton::clicked, this, [this] { area_->setDetached(this, !detached_); });
    row->addWidget(detachButton_);
    closeButton_ = new QToolButton(caption_);
    closeButton_->setAutoRaise(true);
    closeButton_->setText(QStringLiteral("✕"));
    closeButton_->setToolTip(tr("Close this view (the image stays in the Targets panel)"));
    connect(closeButton_, &QToolButton::clicked, this, [this] { emit area_->closeRequested(this); });
    row->addWidget(closeButton_);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(kBorder, 0, kBorder, kBorder);
    layout->setSpacing(0);
    layout->addWidget(caption_);
    view_->setParent(this);
    layout->addWidget(view_, 1);
    watch(this);
    updateCaption();
}

void ViewPane::watch(QWidget* widget) {
    widget->installEventFilter(this);
    for (QWidget* child : widget->findChildren<QWidget*>()) child->installEventFilter(this);
}

bool ViewPane::eventFilter(QObject* watched, QEvent* event) {
    switch (event->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::FocusIn:
    case QEvent::Wheel:
        if (area_->current() != this) area_->setCurrent(this);
        break;
    case QEvent::ChildAdded:   // widgets the view adds later (a plane bar, overlays)
        if (auto* added = qobject_cast<QWidget*>(static_cast<QChildEvent*>(event)->child())) watch(added);
        break;
    case QEvent::Close:
        if (watched == window_ && detached_) {   // closing a detached view's window attaches it
            event->ignore();
            area_->setDetached(this, false);
            return true;
        }
        break;
    default:
        break;
    }
    return QWidget::eventFilter(watched, event);
}

void ViewPane::paintEvent(QPaintEvent* event) {
    QWidget::paintEvent(event);
    if (!marked_) return;
    QPainter painter(this);
    QPen pen(palette().color(QPalette::Highlight), kBorder);
    pen.setJoinStyle(Qt::MiterJoin);
    painter.setPen(pen);
    painter.drawRect(QRectF(rect()).adjusted(kBorder / 2.0, kBorder / 2.0, -kBorder / 2.0, -kBorder / 2.0));
}

void ViewPane::setName(const QString& name) {
    name_ = name;
    updateCaption();
}

void ViewPane::setTitle(const QString& title) {
    if (title_ == title) return;
    title_ = title;
    updateCaption();
    area_->updateTabs();
}

void ViewPane::updateCaption() {
    const QString text = title_.isEmpty() ? name_ : QStringLiteral("%1 · %2").arg(name_, title_);
    label_->setText(text);
    label_->setToolTip(text);
    QFont font = label_->font();
    font.setBold(area_->current() == this);
    label_->setFont(font);
    detachButton_->setText(detached_ ? QStringLiteral("⇲") : QStringLiteral("⇱"));
    detachButton_->setToolTip(detached_ ? tr("Put this view back in the main window")
                                        : tr("Move this view into a window of its own"));
    if (window_) window_->setWindowTitle(tr("%1 — FVoyager").arg(text));
}

// --- ViewArea ---------------------------------------------------------------

ViewArea::ViewArea(QWidget* parent) : QWidget(parent) {
    tabs_ = new QTabBar(this);
    tabs_->setMovable(true);
    tabs_->setDocumentMode(true);
    tabs_->setExpanding(false);
    tabs_->hide();
    connect(tabs_, &QTabBar::currentChanged, this, [this](int index) {
        if (updatingTabs_ || index < 0) return;
        if (auto* pane = find(tabs_->tabData(index).toString())) setCurrent(pane);
    });
    connect(tabs_, &QTabBar::tabMoved, this, [this](int, int) {
        if (updatingTabs_) return;
        // The tabs' order becomes the views' order (detached views keep their places at the end).
        std::vector<ViewPane*> order;
        for (int i = 0; i < tabs_->count(); ++i)
            if (auto* pane = find(tabs_->tabData(i).toString())) order.push_back(pane);
        for (ViewPane* pane : views_)
            if (pane->detached()) order.push_back(pane);
        views_ = order;
        emit viewsChanged();
    });

    holder_ = new QWidget(this);
    auto* holderLayout = new QVBoxLayout(holder_);
    holderLayout->setContentsMargins(0, 0, 0, 0);
    holderLayout->setSpacing(0);

    levels_ = new QStackedWidget(this);
    levels_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);

    auto* left = new QVBoxLayout;
    left->setContentsMargins(0, 0, 0, 0);
    left->setSpacing(0);
    left->addWidget(tabs_);
    left->addWidget(holder_, 1);
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addLayout(left, 1);
    layout->addWidget(levels_);
}

ViewArea::~ViewArea() {
    for (ViewPane* pane : views_)
        if (pane->window_) {
            pane->window_->removeEventFilter(pane);
            delete pane->window_;   // takes the pane with it
        }
}

ViewPane* ViewArea::addView(ui::ImageView* view, const QString& name) {
    auto* pane = new ViewPane(this, view, name);
    if (QWidget* panel = view->takeLevelsPanel()) {
        pane->levelsPanel_ = panel;
        levels_->addWidget(panel);
    }
    views_.push_back(pane);
    if (!current_) {
        current_ = pane;
        lastAttached_ = pane;
        if (pane->levelsPanel_) levels_->setCurrentWidget(pane->levelsPanel_);
    }
    relayout();
    emit viewsChanged();
    return pane;
}

bool ViewArea::removeView(ViewPane* pane) {
    const auto it = std::find(views_.begin(), views_.end(), pane);
    if (it == views_.end() || views_.size() < 2) return false;
    if (current_ == pane) setCurrent(neighbour(pane, -1));
    if (lastAttached_ == pane) lastAttached_ = nullptr;
    views_.erase(std::find(views_.begin(), views_.end(), pane));
    if (!lastAttached_) {
        const auto a = attached();
        lastAttached_ = a.empty() ? nullptr : a.front();
    }
    if (pane->levelsPanel_) levels_->removeWidget(pane->levelsPanel_);
    QWidget* window = pane->window_;
    pane->window_ = nullptr;
    if (window) window->removeEventFilter(pane);
    pane->hide();
    pane->setParent(nullptr);
    delete pane;   // and its ImageView, which deletes its levels panel
    delete window;
    relayout();
    emit viewsChanged();
    return true;
}

ViewPane* ViewArea::find(const QString& name) const {
    for (ViewPane* pane : views_)
        if (pane->name() == name) return pane;
    return nullptr;
}

QString ViewArea::freeName() const {
    for (int n = 1;; ++n)
        if (!find(QString::number(n))) return QString::number(n);
}

bool ViewArea::renameView(ViewPane* pane, const QString& name) {
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) return false;
    if (ViewPane* other = find(trimmed); other && other != pane) return false;
    if (auto node = detachedGeometry_.extract(pane->name())) {
        node.key() = trimmed;
        detachedGeometry_.insert(std::move(node));
    }
    pane->setName(trimmed);
    updateTabs();
    emit viewsChanged();
    return true;
}

void ViewArea::setCurrent(ViewPane* pane) {
    if (!pane || pane == current_) return;
    ViewPane* previous = current_;
    current_ = pane;
    if (!pane->detached()) lastAttached_ = pane;
    if (pane->levelsPanel_) levels_->setCurrentWidget(pane->levelsPanel_);
    if (arrangement_ != Arrangement::Tiled && !pane->detached()) relayout();
    updateMarks();
    emit currentChanged(previous, pane);
}

ViewPane* ViewArea::neighbour(ViewPane* from, int step, bool attachedOnly) const {
    const std::vector<ViewPane*> list = attachedOnly ? attached() : views_;
    if (list.empty()) return nullptr;
    const auto it = std::find(list.begin(), list.end(), from);
    if (it == list.end()) return list.front();
    const auto n = static_cast<long>(list.size());
    const long i = ((it - list.begin()) + step % n + n) % n;
    return list[static_cast<std::size_t>(i)];
}

void ViewArea::setArrangement(Arrangement arrangement) {
    if (arrangement_ == arrangement) return;
    arrangement_ = arrangement;
    relayout();
    emit arrangementChanged();
}

void ViewArea::setTiling(Tiling tiling) {
    if (tiling_ == tiling) return;
    tiling_ = tiling;
    if (arrangement_ == Arrangement::Tiled) relayout();
    emit arrangementChanged();
}

void ViewArea::evenOut() {
    if (arrangement_ == Arrangement::Tiled) relayout();   // new splitters start even
}

std::vector<ViewPane*> ViewArea::attached() const {
    std::vector<ViewPane*> list;
    for (ViewPane* pane : views_)
        if (!pane->detached()) list.push_back(pane);
    return list;
}

ViewPane* ViewArea::shownAttached() const {
    if (current_ && !current_->detached()) return current_;
    if (lastAttached_ && !lastAttached_->detached()) return lastAttached_;
    const auto a = attached();
    return a.empty() ? nullptr : a.front();
}

bool ViewArea::isShown(const ViewPane* pane) const {
    if (!pane) return false;
    if (pane->detached()) return true;
    return arrangement_ == Arrangement::Tiled || pane == shownAttached();
}

void ViewArea::setDetached(ViewPane* pane, bool detached) {
    if (!pane || pane->detached_ == detached) return;
    if (detached && attached().size() < 2) return;   // the main window keeps one view
    QSettings settings;
    if (detached) {
        auto* window = new QWidget(nullptr, Qt::Window);
        window->setAttribute(Qt::WA_DeleteOnClose, false);
        auto* layout = new QVBoxLayout(window);
        layout->setContentsMargins(0, 0, 0, 0);
        pane->detached_ = true;
        pane->window_ = window;
        pane->setParent(window);
        layout->addWidget(pane);
        pane->show();
        if (windowActions_) window->addActions(windowActions_());
        window->installEventFilter(pane);
        const auto it = detachedGeometry_.find(pane->name());
        const QByteArray geometry = it != detachedGeometry_.end()
                                        ? it->second
                                        : settings.value(QStringLiteral("views/detachedGeometry")).toByteArray();
        if (geometry.isEmpty() || !window->restoreGeometry(geometry)) window->resize(800, 600);
        if (lastAttached_ == pane) {
            lastAttached_ = nullptr;
            lastAttached_ = shownAttached();
        }
        pane->updateCaption();
        window->show();
        window->raise();
    } else {
        QWidget* window = pane->window_;
        const QByteArray geometry = window->saveGeometry();
        detachedGeometry_[pane->name()] = geometry;
        settings.setValue(QStringLiteral("views/detachedGeometry"), geometry);
        window->removeEventFilter(pane);
        pane->detached_ = false;
        pane->window_ = nullptr;
        pane->setParent(holder_);
        window->deleteLater();
        if (current_ == pane) lastAttached_ = pane;
        pane->updateCaption();
    }
    relayout();
    updateMarks();
    emit viewsChanged();
}

void ViewArea::relayout() {
    const std::vector<ViewPane*> panes = attached();
    // Take the panes out of the old grid before it goes.
    for (ViewPane* pane : panes)
        if (pane->parentWidget() != holder_) pane->setParent(holder_);
    if (layoutRoot_) delete layoutRoot_.data();
    auto* layout = static_cast<QVBoxLayout*>(holder_->layout());
    while (layout->count() > 0) delete layout->takeAt(0);

    const bool tiled = arrangement_ == Arrangement::Tiled && panes.size() > 1;
    for (ViewPane* pane : panes) pane->caption_->setVisible(tiled);
    for (ViewPane* pane : views_)
        if (pane->detached()) pane->caption_->setVisible(true);
    if (tiled) {
        layoutRoot_ = buildGrid(panes);
        layout->addWidget(layoutRoot_);
        for (ViewPane* pane : panes) pane->show();
    } else {
        ViewPane* shown = shownAttached();
        for (ViewPane* pane : panes) {
            if (pane == shown) {
                layout->addWidget(pane);
                pane->show();
            } else {
                pane->hide();
            }
        }
    }
    updateTabs();
    updateMarks();
}

QWidget* ViewArea::buildGrid(const std::vector<ViewPane*>& panes) {
    const int n = static_cast<int>(panes.size());
    int columns = n, rows = 1;
    if (tiling_ == Tiling::Column) {
        columns = 1;
        rows = n;
    } else if (tiling_ == Tiling::Grid) {
        // Columns from the count and the area's shape: wide areas get more columns.
        const double aspect = holder_->height() > 0 ? double(holder_->width()) / holder_->height() : 1.5;
        columns = std::clamp(static_cast<int>(std::lround(std::sqrt(n * aspect))), 1, n);
        rows = (n + columns - 1) / columns;
        columns = (n + rows - 1) / rows;   // no empty cells in a full last row
    }
    auto* outer = new QSplitter(Qt::Vertical, holder_);
    outer->setChildrenCollapsible(false);
    int next = 0;
    for (int r = 0; r < rows && next < n; ++r) {
        auto* row = new QSplitter(Qt::Horizontal, outer);
        row->setChildrenCollapsible(false);
        for (int c = 0; c < columns && next < n; ++c) row->addWidget(panes[static_cast<std::size_t>(next++)]);
        QList<int> even;
        for (int c = 0; c < row->count(); ++c) even.append(1000);
        row->setSizes(even);
        outer->addWidget(row);
    }
    QList<int> even;
    for (int r = 0; r < outer->count(); ++r) even.append(1000);
    outer->setSizes(even);
    return outer;
}

void ViewArea::updateTabs() {
    const bool tabbed = arrangement_ == Arrangement::Tabs && attached().size() > 1;
    updatingTabs_ = true;
    while (tabs_->count() > 0) tabs_->removeTab(0);
    if (tabbed) {
        for (ViewPane* pane : attached()) {
            const QString text = pane->title().isEmpty() ? pane->name()
                                                         : QStringLiteral("%1 · %2").arg(pane->name(), pane->title());
            const int index = tabs_->addTab(text);
            tabs_->setTabData(index, pane->name());
            tabs_->setTabToolTip(index, text);
            if (pane == shownAttached()) tabs_->setCurrentIndex(index);
        }
    }
    tabs_->setVisible(tabbed);
    updatingTabs_ = false;
}

void ViewArea::updateMarks() {
    int shown = 0;
    for (ViewPane* pane : views_)
        if (isShown(pane)) ++shown;
    for (ViewPane* pane : views_) {
        const bool marked = shown > 1 && pane == current_;
        if (pane->marked_ != marked) {
            pane->marked_ = marked;
            pane->update();
        }
        pane->updateCaption();
    }
}

} // namespace fv::app
