#pragma once
// Asks which columns of a table to plot against one another.

#include "fv/core/Series.h"
#include "fv/core/Table.h"

#include <QDialog>

#include <optional>
#include <vector>

class QComboBox;

namespace fv::plugins::table {

/// Columns to plot (indices in the reader).
struct PlotColumns {
    std::size_t y = 0;
    std::optional<std::size_t> x;        ///< none: the row number
    std::optional<std::size_t> yError;
    std::optional<std::size_t> xError;
};

class PlotDialog : public QDialog {
    Q_OBJECT

public:
    /// Offers the columns with one number per row; `y` is picked first.
    PlotDialog(const std::vector<fv::TableColumn>& columns, std::optional<std::size_t> y, QWidget* parent = nullptr);

    /// Whether any column can be plotted.
    static bool canPlot(const std::vector<fv::TableColumn>& columns);
    PlotColumns columns() const;

private:
    QComboBox* y_ = nullptr;
    QComboBox* yError_ = nullptr;
    QComboBox* x_ = nullptr;
    QComboBox* xError_ = nullptr;
};

} // namespace fv::plugins::table
