#include "fv/ui/TargetPicker.h"

#include <QListWidget>
#include <QMenu>
#include <QSignalBlocker>
#include <QWidgetAction>

#include <algorithm>
#include <utility>

namespace fv::ui {

namespace {
bool contains(const std::vector<QString>& list, const QString& name) {
    return std::find(list.begin(), list.end(), name) != list.end();
}
} // namespace

TargetPicker::TargetPicker(QWidget* parent) : QToolButton(parent) {
    setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(this);
    list_ = new QListWidget;
    list_->setSelectionMode(QAbstractItemView::NoSelection);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setTextElideMode(Qt::ElideMiddle);
    list_->setMinimumWidth(320);
    auto* action = new QWidgetAction(menu);   // a list, not entries: the menu stays open to tick several
    action->setDefaultWidget(list_);
    menu->addAction(action);
    setMenu(menu);
    connect(menu, &QMenu::aboutToShow, this, &TargetPicker::fill);
    connect(list_, &QListWidget::itemChanged, this, &TargetPicker::itemChanged);
    fill();
    showTicks();
}

QString TargetPicker::label(const QString& target, bool closed) {
    return closed ? tr("%1 (closed)").arg(target) : target;
}

void TargetPicker::setTargets(std::vector<QString> open, std::vector<QString> picked) {
    open_ = std::move(open);
    picked_ = std::move(picked);
    if (!menu()->isVisible()) fill();   // else as it was opened: this may come from a tick in it
    showTicks();
}

void TargetPicker::fill() {
    const QSignalBlocker blocker(list_);
    list_->clear();
    const auto add = [this](const QString& text, const QString& name) {
        auto* item = new QListWidgetItem(text, list_);
        item->setData(Qt::UserRole, name);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        item->setToolTip(text);
        return item;
    };
    add(tr("What the view shows"), QString());
    for (const QString& name : open_) add(name, name);
    for (const QString& name : picked_)
        if (!contains(open_, name)) add(label(name, true), name);
    list_->setFixedHeight(std::min(list_->count(), 12) * std::max(list_->sizeHintForRow(0), 18) + 2 * list_->frameWidth());
    showTicks();
}

void TargetPicker::showTicks() {
    const QSignalBlocker blocker(list_);
    for (int i = 0; i < list_->count(); ++i) {
        QListWidgetItem* item = list_->item(i);
        const QString name = item->data(Qt::UserRole).toString();
        item->setCheckState((name.isEmpty() ? picked_.empty() : contains(picked_, name)) ? Qt::Checked : Qt::Unchecked);
    }
    setText(picked_.empty() ? tr("On: What the View Shows")
            : picked_.size() == 1
                ? tr("On: %1").arg(fontMetrics().elidedText(picked_.front(), Qt::ElideMiddle, 160))
                : tr("On: %1 Targets").arg(picked_.size()));
}

void TargetPicker::itemChanged(QListWidgetItem* item) {
    const QString name = item->data(Qt::UserRole).toString();
    std::vector<QString> now = picked_;
    if (name.isEmpty()) now.clear();   // unticking it changes nothing: ticked again below
    else if (item->checkState() == Qt::Checked) now.push_back(name);
    else std::erase(now, name);
    const bool changed = now != picked_;
    picked_ = std::move(now);
    showTicks();
    if (changed) emit pickedChanged(std::vector<QString>(picked_));   // a copy: a listener may set others
}

} // namespace fv::ui
