#pragma once

#include "fv/core/ColorMap.h"
#include "fv/core/Display.h"
#include "fv/ui/export.h"

#include <QWidget>

class QComboBox;
class QwtPlot;
class QwtPlotCurve;
class QwtPlotMarker;
class QwtPlotZoneItem;

namespace fv::ui {

class GradientEditor;

/// pyqtgraph-style histogram + colour-map panel: a vertical histogram (log
/// counts) with a draggable level band, the gradient editor beside it, and
/// stretch / auto-level controls underneath.
///
/// Drag either edge of the band to move that level, or the inside to move
/// both together.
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
    void setStretch(fv::Stretch stretch);

signals:
    void levelsChanged(fv::Levels levels);
    void colorMapChanged(const fv::ColorMap& map);
    void stretchChanged(fv::Stretch stretch);
    void autoLevelsRequested(fv::AutoLevelMode mode);
    /// The stretched-histogram checkbox was toggled.
    void stretchedHistogramToggled(bool visible);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    enum class Drag { None, Low, High, Both };

    Drag hitTest(double canvasY) const;
    void updateLevelItems();
    void updateValueAxis();

    QwtPlot* plot_ = nullptr;
    QwtPlotCurve* curve_ = nullptr;
    QwtPlotZoneItem* zone_ = nullptr;
    QwtPlotMarker* lowLine_ = nullptr;
    QwtPlotMarker* highLine_ = nullptr;
    GradientEditor* gradient_ = nullptr;
    QComboBox* stretchBox_ = nullptr;

    fv::Levels levels_;
    double dataLow_ = 0.0;
    double dataHigh_ = 1.0;
    bool hasData_ = false;
    Drag drag_ = Drag::None;
    double dragOffset_ = 0.0;
};

} // namespace fv::ui
