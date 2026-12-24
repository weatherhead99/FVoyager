#pragma once

#include "fv/core/ColorMap.h"
#include "fv/core/Display.h"
#include "fv/ui/export.h"

#include <QWidget>


class QPainter;

namespace fv::ui {

/// Vertical colour-gradient bar with draggable stops, modelled on
/// pyqtgraph's GradientEditorItem. Position 0 is at the bottom.
///
///  - drag a stop marker to move it
///  - click the bar to add a stop (colour interpolated at that point)
///  - double-click a stop to change its colour
///  - right-click a stop to recolour or remove it; right-click elsewhere for
///    the preset colour maps
///
/// To the right of the stops it can draw a histogram of the stretched pixel
/// values (fv::StretchedHistogram), on the same vertical axis as the bar, so
/// each bin sits next to the colour those pixels get. The fractions of pixels
/// clipped above/below the levels are printed at the ends.
class FV_UI_EXPORT GradientEditor : public QWidget {
    Q_OBJECT

public:
    explicit GradientEditor(QWidget* parent = nullptr);

    const fv::ColorMap& colorMap() const { return map_; }
    /// Sets the map without emitting colorMapChanged.
    void setColorMap(const fv::ColorMap& map);
    /// The colour map's contrast and bias (fv::applyContrastBias): the
    /// coloured stretched histogram's bins take the colours they get on
    /// screen. The bar itself shows the bare map, since its stops are
    /// edited in map positions.
    void setContrastBias(double contrast, double bias);
    /// Runs the map backwards (dark ↔ bright for grey) and emits
    /// colorMapChanged.
    void reverse();

    void setStretchedHistogram(const fv::StretchedHistogram& histogram);
    void clearStretchedHistogram();
    /// Shows or hides the stretched histogram; hiding narrows the widget.
    void setStretchedHistogramVisible(bool visible);
    bool stretchedHistogramVisible() const { return showStretched_; }

    /// Count axis of the stretched histogram: log (default) or linear.
    void setLogCounts(bool log);
    bool logCounts() const { return logCounts_; }

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

    /// Fill the stretched histogram's bins with the colour map's colour at
    /// their height (default), or in one neutral colour. For every editor:
    /// a preference (Settings ▸ Canvas), applied to all at once.
    static void setColoredHistogram(bool colored);
    static bool coloredHistogram();

    /// Small horizontal swatch of a colour map, for menus and buttons.
    static QPixmap swatch(const fv::ColorMap& map, QSize size);

signals:
    void colorMapChanged(const fv::ColorMap& map);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    QRect barRect() const;
    QRect histogramRect() const;
    int markerRight() const;
    void paintStretchedHistogram(QPainter& painter);
    int yForPosition(double position) const;
    double positionForY(double y) const;
    int stopAt(QPointF pos) const;
    void applyStops(std::vector<fv::ColorStop> stops, const fv::ColorStop* track);
    void editStopColour(int index);
    void removeStop(int index);
    void loadColorMap();         ///< from a file; offers to keep it in one's own maps
    void saveColorMap();         ///< into one's own maps, under a name asked for
    void exportColorMap();       ///< to a ParaView JSON file chosen
    void openColorMapFolder();

    fv::ColorMap map_;
    double contrast_ = 1.0;
    double bias_ = 0.5;
    int dragIndex_ = -1;
    fv::StretchedHistogram stretched_;
    bool showStretched_ = true;
    bool logCounts_ = true;
};

} // namespace fv::ui
