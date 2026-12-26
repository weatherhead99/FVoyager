#pragma once
// A button with a list of the targets, to choose what curves are measured
// on: whatever the view shows, or the ones ticked.

#include "fv/ui/export.h"

#include <QString>
#include <QToolButton>

#include <vector>

class QListWidget;
class QListWidgetItem;

namespace fv::ui {

class FV_UI_EXPORT TargetPicker : public QToolButton {
    Q_OBJECT

public:
    explicit TargetPicker(QWidget* parent = nullptr);

    /// The targets open, and those ticked (none: what the view shows). A
    /// ticked one that is not open is listed as closed.
    void setTargets(std::vector<QString> open, std::vector<QString> picked);
    const std::vector<QString>& picked() const { return picked_; }
    /// `target` for the user, marked if `closed`.
    static QString label(const QString& target, bool closed);

signals:
    /// The user ticked or unticked one.
    void pickedChanged(const std::vector<QString>& targets);

private:
    void fill();
    void showTicks();
    void itemChanged(QListWidgetItem* item);

    std::vector<QString> open_;
    std::vector<QString> picked_;
    QListWidget* list_ = nullptr;
};

} // namespace fv::ui
