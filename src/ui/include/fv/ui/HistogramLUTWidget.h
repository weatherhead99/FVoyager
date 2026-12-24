#pragma once

#include "fv/core/ColorMap.h"
#include "fv/core/Display.h"
#include "fv/ui/export.h"

#include <QWidget>

#include <optional>
#include <utility>

class QComboBox;
class QMenu;
class QToolButton;
class QwtPlot;
class QwtPlotCurve;
class QwtPlotMarker;
class QwtPlotZoneItem;

namespace fv::ui {

class GradientEditor;

/// pyqtgraph-style histogram + colour-map panel: a vertical histogram with a
/// draggable level band, the gradient editor beside it, and stretch /
/// auto-level controls underneath.
///
/// Drag either edge of the band to move that level, or the inside to move
/// both together. Drag a dashed contrast/bias marker (or Shift-drag a band
/// edge) to move where the colours reach that end of the map, and the
/// shaded region between them (or Shift-drag inside the band) to slide
/// the colours along, which sets the bias: these set the contrast and
/// bias, never the levels. The "Log" button under the histogram switches both
/// histograms between log (default) and linear counts. Right-click the value
/// axis to switch its labels to compact scientific notation (1.25e4), which
/// keeps the axis narrow for large or very precise values.
///
/// Right-drag on the data histogram zooms its value axis about the press
/// point (up zooms in, down out); while zoomed, left-drag outside the band
/// pans. When a zoom or pan ends, viewRangeChanged() asks the owner for a
/// finer histogram of the visible range (setDetailHistogram()). The right-click
/// menu has "Reset zoom".
class FV_UI_EXPORT HistogramLUTWidget : public QWidget {
    Q_OBJECT

public:
    explicit HistogramLUTWidget(QWidget* parent = nullptr);

    void setHistogram(const fv::Histogram& histogram);
    void clearHistogram();

    /// Histogram of stretched values, drawn beside the gradient bar.
    void setStretchedHistogram(const fv::StretchedHistogram& histogram);
    bool stretchedHistogramVisible() const;

    /// Setters do not emit the corresponding signals.
    void setLevels(fv::Levels levels);
    fv::Levels levels() const { return levels_; }
    void setColorMap(const fv::ColorMap& map);
    /// The colour map's contrast and bias. While they aren't 1 and 0.5: the
    /// stretched histogram hatches the part that gets the map's end colours,
    /// dashed lines on the data histogram mark the values where the colours
    /// reach those ends, and a button showing them resets them.
    void setContrastBias(double contrast, double bias);
    void setStretch(fv::Stretch stretch);

    /// Count scale of both histograms: log (default) or linear.
    void setLogCounts(bool log);
    bool logCounts() const { return logCounts_; }

    /// Value range shown on the zoomed data histogram, or nothing when not zoomed.
    std::optional<std::pair<double, double>> zoomRange() const;
    /// Histogram of the zoomed range, drawn instead of the full one while it
    /// covers the view. Ignored when not zoomed.
    void setDetailHistogram(const fv::Histogram& histogram);
    void resetZoom();

    /// Value-axis labels in compact scientific notation (default: plain).
    void setScientificLabels(bool scientific);

    /// The auto-levels method used by the Auto button and by every
    /// automatic reset of levels, in every view; chosen from the Auto
    /// button's menu and saved between runs (levels/… in QSettings).
    static fv::AutoLevels autoMethod();
    static void setAutoMethod(const fv::AutoLevels& method);
    /// A short description, e.g. "ZScale (contrast 0.25)".
    static QString describe(const fv::AutoLevels& method);
    /// True while a level line or the band is being dragged.
    bool levelsDragging() const { return drag_ == Drag::Low || drag_ == Drag::High || drag_ == Drag::Both; }
    bool scientificLabels() const { return scientific_; }
    /// Checks the Box button to follow the canvas's tool; emits nothing.
    void setBoxLevelsChecked(bool on);

signals:
    void levelsChanged(fv::Levels levels);
    /// A level drag ended (levelsChanged() was emitted during it).
    void levelsDragFinished();
    void colorMapChanged(const fv::ColorMap& map);
    void stretchChanged(fv::Stretch stretch);
    /// The contrast/bias reset button was pressed.
    void contrastBiasResetRequested();
    /// A dashed marker (where the colours reach the map's ends) was dragged:
    /// the contrast and bias that put the ends there.
    void contrastBiasChanged(double contrast, double bias);
    void autoLevelsRequested(const fv::AutoLevels& method);
    /// The Box button was toggled: pick levels from a box dragged on the canvas.
    void boxLevelsRequested(bool on);
    /// The stretched-histogram checkbox was toggled.
    void stretchedHistogramToggled(bool visible);
    /// The zoom or pan of the data histogram changed (see zoomRange()).
    void viewRangeChanged();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    /// EndLow/EndHigh: a dashed contrast/bias marker (or a level edge with
    /// Shift); EndBoth: the contrast/bias region (or the band with Shift),
    /// which moves the bias.
    enum class Drag { None, Low, High, Both, EndLow, EndHigh, EndBoth, Zoom, Pan };

    Drag hitTest(double canvasY, bool shift = false) const;
    void dragColorEnd(double value);
    /// The stretched value s in [0, 1] of a data value, clipped to the levels.
    double stretchedAt(double value) const;
    void updateLevelItems();
    fv::Stretch currentStretch() const;
    void updateValueAxis();
    /// Rebuilds the data-histogram curve and count axis from histogram_.
    void updateCurve();
    void showMenu(const QPoint& globalPos);
    /// Fills the Auto button's menu, ticking the method in use.
    void fillAutoMenu();
    void chooseAutoMethod(const fv::AutoLevels& method);
    /// Sets the zoomed view, keeping a minimum span.
    void setView(double low, double high);

    QwtPlot* plot_ = nullptr;
    QwtPlotCurve* curve_ = nullptr;
    QwtPlotZoneItem* zone_ = nullptr;
    QwtPlotMarker* lowLine_ = nullptr;
    QwtPlotMarker* highLine_ = nullptr;
    // Contrast/bias: the data values where the colours reach the map's ends.
    QwtPlotMarker* effectiveLowLine_ = nullptr;
    QwtPlotMarker* effectiveHighLine_ = nullptr;
    QwtPlotZoneItem* effectiveZone_ = nullptr;   // between them: drag for bias
    double pressStretched_ = 0.0;                // a bias drag's press, as s
    double pressBias_ = 0.0;
    double contrast_ = fv::kDefaultColorContrast;
    double bias_ = fv::kDefaultColorBias;
    GradientEditor* gradient_ = nullptr;
    QComboBox* stretchBox_ = nullptr;
    QToolButton* logButton_ = nullptr;
    QToolButton* autoButton_ = nullptr;
    QToolButton* contrastBiasButton_ = nullptr;
    QToolButton* boxButton_ = nullptr;
    QMenu* autoMenu_ = nullptr;

    fv::Levels levels_;
    fv::Histogram histogram_;
    bool logCounts_ = true;
    bool scientific_ = false;
    double dataLow_ = 0.0;
    double dataHigh_ = 1.0;
    bool hasData_ = false;
    Drag drag_ = Drag::None;
    double dragOffset_ = 0.0;

    bool zoomed_ = false;
    double viewLow_ = 0.0;
    double viewHigh_ = 1.0;
    fv::Histogram detail_;
    bool hasDetail_ = false;
    // Right-drag zoom / left-drag pan state.
    double valuePerPixel_ = 0.0;   // at press; the value axis grows upwards
    double pressY_ = 0.0;
    double pressValue_ = 0.0;
    double pressLow_ = 0.0;
    double pressHigh_ = 1.0;
    bool zoomMoved_ = false;
};

} // namespace fv::ui
