#pragma once
// Plot plugin: curves of 1-D data over one another. It lists what the other
// panels plot (PluginHost::seriesList: cut lines, the histogram, …), shown
// when ticked and then kept up to date, and the curves sent to it
// (PluginHost::plotSeries: table columns), which stay as they are, as do
// copies of the others.

#include "fv/core/Series.h"
#include "fv/ui/SeriesPlot.h"
#include "fv/ui/plugin/Plugin.h"

#include <QObject>
#include <QString>
#include <QWidget>

#include <set>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QTimer;
class QToolButton;
class QTreeWidgetItem;

namespace fv::ui {
class CurveList;
class PluginHost;
}

namespace fv::plugins::plot {

class Panel : public QWidget {
    Q_OBJECT

public:
    explicit Panel(fv::ui::PluginHost& host, QWidget* parent = nullptr);

    /// Adds a curve under the heading `section`, shows everything and selects it.
    void add(const fv::Series& series, const QString& section);
    /// Its curves are the list's entries, in order; those not ticked are hidden.
    fv::ui::SeriesPlot* plot() const { return plot_; }

protected:
    void showEvent(QShowEvent* event) override;

private:
    struct Entry {
        int key = 0;         ///< its own, for as long as it is listed
        QString section;
        QString id;          ///< the series it follows; empty: a curve of its own
        QString offered;     ///< the title it is offered under
        QString name;        ///< given by the user; empty: the series' title
        QString problem;     ///< why there is nothing to plot
        bool made = true;    ///< what it follows exists (PluginHost::setSeriesMade)
        bool stale = true;   ///< what it follows has changed since it was read
        fv::ui::PlotCurve curve;

        bool follows() const { return !id.isEmpty(); }
        QString title() const;
    };

    void refreshOffered();
    void sourceChanged(const QString& id);
    void readStale();
    void read(Entry& entry);
    void insert(Entry entry);
    void keepCopy();
    void removeSelected();
    void rebuildList(const std::set<int>& selectedKeys);
    void syncList();
    void updatePlot();
    void itemChanged(QTreeWidgetItem* item);
    void styleChosen();
    void chooseColor();
    void updateControls();
    void showPoint(int curve, qsizetype point);
    void copy();
    void exportCsv();
    QColor freshColor() const;
    std::vector<std::size_t> selected() const;   ///< indices of entries_
    std::set<int> selectedKeys() const;

    fv::ui::PluginHost& host_;
    fv::ui::SeriesPlot* plot_ = nullptr;
    fv::ui::CurveList* list_ = nullptr;
    QTimer* timer_ = nullptr;
    QToolButton* keep_ = nullptr;
    QComboBox* style_ = nullptr;
    QCheckBox* logX_ = nullptr;
    QCheckBox* logY_ = nullptr;
    QToolButton* color_ = nullptr;
    QToolButton* remove_ = nullptr;
    QToolButton* copy_ = nullptr;
    QToolButton* export_ = nullptr;
    QLabel* info_ = nullptr;
    std::vector<Entry> entries_;    // by section; in one, what is followed first
    std::set<QString> collapsed_;   // sections
    QString reading_;               // the id being read
    int nextKey_ = 0;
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
