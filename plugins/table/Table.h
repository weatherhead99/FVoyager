#pragma once
// Table plugin: shows tables of the open file (FITS ASCII and binary table
// HDUs, HDF5 compound and string datasets) when they are picked in the HDU
// list, paging through them a block of rows at a time. Columns can be
// filtered by name, cells copied, the table exported as CSV, a numeric
// column sent to the FFT panel, and any table read from Python
// (viewer.table()).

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
struct DataSeries;
}

namespace fv::plugins::table {

class TableModel;

class Panel : public QWidget {
    Q_OBJECT

public:
    explicit Panel(fv::ui::PluginHost& host, QWidget* parent = nullptr);

    void setDock(QDockWidget* dock) { dock_ = dock; }

    /// Shows entry `entry` of the host's open file if it is a table; true if shown.
    bool showEntry(int entry);
    void clear();

    /// The table shown (null if none) and its entry in the open file.
    std::shared_ptr<fv::TableReader> reader() const;
    int entry() const { return entry_; }

    /// The numeric column the FFT gets (the current cell's), for the
    /// "table" series; nullopt if the current column is not numeric.
    std::optional<std::size_t> seriesColumn() const;
    fv::ui::DataSeries series() const;

    // Remote API (viewer.table(), viewer.table_info()).
    QJsonObject infoJson(const std::shared_ptr<fv::TableReader>& reader, int entry) const;
    /// The reader for `params` ("entry": index or name in the open file;
    /// none: the table shown). Throws RemoteError.
    std::pair<std::shared_ptr<fv::TableReader>, int> resolve(const QJsonObject& params) const;
    fv::remote::PluginResult get(const QJsonObject& params) const;

private:
    void applyFilter();
    void goToRow();
    void copySelection();
    void exportCsv();
    void fftOfColumn(int modelColumn);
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
