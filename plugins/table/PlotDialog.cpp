#include "PlotDialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QPushButton>

#include <algorithm>

namespace fv::plugins::table {

namespace {

bool plottable(const fv::TableColumn& c) { return c.isNumeric() && c.isScalar(); }

std::optional<std::size_t> chosen(const QComboBox* box) {
    const int c = box->currentData().toInt();
    return c < 0 ? std::nullopt : std::optional<std::size_t>(static_cast<std::size_t>(c));
}

} // namespace

bool PlotDialog::canPlot(const std::vector<fv::TableColumn>& columns) {
    return std::any_of(columns.begin(), columns.end(), plottable);
}

PlotDialog::PlotDialog(const std::vector<fv::TableColumn>& columns, std::optional<std::size_t> y, QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(tr("Plot Columns"));
    const auto box = [&](const QString& none) {
        auto* b = new QComboBox;
        if (!none.isEmpty()) b->addItem(none, -1);
        for (std::size_t c = 0; c < columns.size(); ++c)
            if (plottable(columns[c]))
                b->addItem(QString::fromStdString(fv::Quantity{columns[c].name, columns[c].unit}.label()), static_cast<int>(c));
        return b;
    };
    y_ = box({});
    yError_ = box(tr("None"));
    x_ = box(tr("Row number"));
    xError_ = box(tr("None"));
    if (y) y_->setCurrentIndex(std::max(0, y_->findData(static_cast<int>(*y))));
    auto* form = new QFormLayout(this);
    form->addRow(tr("&Y"), y_);
    form->addRow(tr("Y e&rror"), yError_);
    form->addRow(tr("&X"), x_);
    form->addRow(tr("X &error"), xError_);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Plot"));
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    // Row numbers have no error.
    const auto update = [this] {
        xError_->setEnabled(chosen(x_).has_value());
        if (!xError_->isEnabled()) xError_->setCurrentIndex(0);
    };
    connect(x_, &QComboBox::currentIndexChanged, this, update);
    update();
}

PlotColumns PlotDialog::columns() const {
    return {chosen(y_).value_or(0), chosen(x_), chosen(yError_), chosen(xError_)};
}

} // namespace fv::plugins::table
