#pragma once
// Plot plugin: a panel for 1-D data that belongs to no other panel. Table
// columns are sent to it (PluginHost::plotSeries), and it can take what the
// other panels offer (cut lines, the histogram). Its curves are copies: they
// stay as they were when what they came from moves on.

#include "fv/core/Series.h"
#include "fv/ui/SeriesPlot.h"
#include "fv/ui/plugin/Plugin.h"

#include <QObject>
#include <QWidget>

#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;
class QMenu;
class QToolButton;

namespace fv::ui {
class PluginHost;
}

namespace fv::plugins::plot {

class Panel : public QWidget {
    Q_OBJECT

public:
    explicit Panel(fv::ui::PluginHost& host, QWidget* parent = nullptr);

    /// Adds a curve, shows everything and selects it.
    void add(const fv::Series& series);
    fv::ui::SeriesPlot* plot() const { return plot_; }

private:
    void fillAddMenu();
    void addOffered(const QString& id);
    void removeSelected();
    void rebuildList(const std::vector<int>& selected);
    void listChanged();
    void styleChosen();
    void chooseColor();
    void updateControls();
    void showPoint(int curve, qsizetype point);
    void copy();
    void exportCsv();
    std::vector<int> selected() const;

    fv::ui::PluginHost& host_;
    fv::ui::SeriesPlot* plot_ = nullptr;
    QListWidget* list_ = nullptr;
    QMenu* addMenu_ = nullptr;
    QComboBox* style_ = nullptr;
    QCheckBox* logX_ = nullptr;
    QCheckBox* logY_ = nullptr;
    QToolButton* color_ = nullptr;
    QToolButton* remove_ = nullptr;
    QToolButton* copy_ = nullptr;
    QToolButton* export_ = nullptr;
    QLabel* info_ = nullptr;
    int nextColor_ = 0;
};

class Plugin : public QObject, public fv::ui::Plugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FV_PLUGIN_IID FILE "plot.json")
    Q_INTERFACES(fv::ui::Plugin)

public:
    void initialize(fv::ui::PluginHost& host) override;

private:
    Panel* panel_ = nullptr;
};

} // namespace fv::plugins::plot
