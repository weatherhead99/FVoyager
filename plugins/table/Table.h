#pragma once
// Table plugin: shows tables of the file shown (FITS ASCII and binary table
// HDUs, HDF5 compound and string datasets) when they are picked in the HDU
// list, paging through them a block of rows at a time. Columns can be
// filtered by name, cells copied, the table exported as CSV, a numeric
// column sent to the FFT panel, columns plotted, and any table read from Python
// (viewer.table()).

#include "PlotDialog.h"

#include "fv/core/Series.h"
#include "fv/core/Table.h"
#include "fv/ui/plugin/Plugin.h"

#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QWidget>

#include <memory>
#include <optional>
#include <utility>

class QDockWidget;
class QLabel;
class QLineEdit;
class QSpinBox;
class QTableView;
class QToolButton;

namespace fv::remote {
struct PluginResult;
}

namespace fv::ui {
class PluginHost;
}

namespace fv::plugins::table {

class TableModel;

class Panel : public QWidget {
    Q_OBJECT

public:
    explicit Panel(fv::ui::PluginHost& host, QWidget* parent = nullptr);

    void setDock(QDockWidget* dock) { dock_ = dock; }

    /// Shows entry `entry` of the host's file if it is a table; true if shown.
    bool showEntry(int entry);
    void clear();

    /// The table shown (null if none) and its entry in the file.
    std::shared_ptr<fv::TableReader> reader() const;
    int entry() const { return entry_; }

    /// The numeric column the FFT gets (the current cell's), for the
    /// "table" series; nullopt if the current column is not numeric.
    std::optional<std::size_t> seriesColumn() const;
    fv::Series series() const;
    /// Columns of the table shown against one another, for the Plot panel;
    /// rows beyond a limit are left out, which the title says. Throws if
    /// they cannot be read.
    fv::Series columnSeries(const PlotColumns& columns) const;

    // Remote API (viewer.table(), viewer.table_info()).
    QJsonObject infoJson(const std::shared_ptr<fv::TableReader>& reader, int entry) const;
    /// The reader for `params` ("entry": index or name in the file;
    /// none: the table shown). Throws RemoteError.
    std::pair<std::shared_ptr<fv::TableReader>, int> resolve(const QJsonObject& params) const;
    fv::remote::PluginResult get(const QJsonObject& params) const;

private:
    void applyFilter();
    void goToRow();
    void copySelection();
    void exportCsv();
    void fftOfColumn(int modelColumn);
    /// Asks which columns to plot, starting from `y` (a reader column).
    void plotColumns(std::optional<std::size_t> y);
    void showContextMenu(const QPoint& pos, bool header);
    void updateCurrent();
    void resizeColumns();

    fv::ui::PluginHost& host_;
    QDockWidget* dock_ = nullptr;
    TableModel* model_ = nullptr;
    QTableView* view_ = nullptr;
    QLabel* title_ = nullptr;
    QLineEdit* filter_ = nullptr;
    QSpinBox* goTo_ = nullptr;
    QToolButton* copyButton_ = nullptr;
    QToolButton* exportButton_ = nullptr;
    QToolButton* plotButton_ = nullptr;
    QLabel* info_ = nullptr;
    int entry_ = -1;
    std::optional<std::size_t> seriesColumn_;
};

class Plugin : public QObject, public fv::ui::Plugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FV_PLUGIN_IID FILE "table.json")
    Q_INTERFACES(fv::ui::Plugin)

public:
    void initialize(fv::ui::PluginHost& host) override;

private:
    Panel* panel_ = nullptr;
};

} // namespace fv::plugins::table
