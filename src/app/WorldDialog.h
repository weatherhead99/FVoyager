#pragma once
// Image ▸ World Coordinates… (docs/DESIGN.md §3, "World coordinates"):
// choose the frame's world coordinates, automatic (instrument profile, then
// header WCS) or set by hand, with a preview of where each layer lands.

#include "fv/core/Frame.h"
#include "fv/core/World.h"

#include <QDialog>
#include <QWidget>

#include <optional>
#include <vector>

class QCheckBox;
class QComboBox;
class QDialogButtonBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QRadioButton;

namespace fv::app {

/// Draws layer outlines in world coordinates (fv::worldOutlines), with
/// labelled axes. World x runs to the right and y up, except RA, which runs
/// to the left as on the sky; one world unit is as long on both axes when
/// they share a unit.
class WorldPreview : public QWidget {
    Q_OBJECT

public:
    explicit WorldPreview(QWidget* parent = nullptr);

    /// `axes`: names and units of the two axes shown; empty for frame pixels.
    void setOutlines(std::vector<fv::WorldOutline> outlines, std::vector<fv::WorldAxisInfo> axes);

    QSize sizeHint() const override { return {420, 320}; }
    QSize minimumSizeHint() const override { return {220, 160}; }

protected:
    void paintEvent(QPaintEvent* event) override;
    bool event(QEvent* event) override;   // tooltips

private:
    struct Mapping {
        bool valid = false;
        double xMin = 0, xMax = 0, yMin = 0, yMax = 0;   // world range shown
        QRectF plot;                                     // where, in widget pixels
        bool reverseX = false;
        QPointF toWidget(double x, double y) const;
    };
    Mapping mapping() const;
    int outlineAt(QPointF position) const;   // -1: none

    std::vector<fv::WorldOutline> outlines_;
    std::vector<fv::WorldAxisInfo> axes_;
};

/// Edits a copy of the view's world settings. The settings applied by
/// Apply or OK are sent with `applied`; the caller undoes them if the
/// dialog is rejected.
class WorldDialog : public QDialog {
    Q_OBJECT

public:
    /// `frame` as shown (turns included); its layers' headers give the
    /// header WCS and its alternates.
    WorldDialog(fv::Frame frame, const fv::WorldSettings& current, QWidget* parent = nullptr);

    /// The settings as edited; nullopt while a value set by hand is invalid.
    std::optional<fv::WorldSettings> settings() const;

signals:
    void applied(const fv::WorldSettings& settings);

private:
    fv::Frame frame_;
    std::vector<fv::WorldLayer> layers_;
    fv::WorldSettings original_;

    QRadioButton* automatic_ = nullptr;
    QRadioButton* manual_ = nullptr;
    QCheckBox* useHeader_ = nullptr;
    QComboBox* headerAlt_ = nullptr;
    QGroupBox* manualBox_ = nullptr;
    QLineEdit* unit_ = nullptr;
    QLineEdit* nameX_ = nullptr;
    QLineEdit* nameY_ = nullptr;
    QLineEdit* scaleX_ = nullptr;
    QLineEdit* scaleY_ = nullptr;
    QCheckBox* sameScale_ = nullptr;
    QLineEdit* refPixelX_ = nullptr;
    QLineEdit* refPixelY_ = nullptr;
    QLineEdit* refWorldX_ = nullptr;
    QLineEdit* refWorldY_ = nullptr;
    WorldPreview* preview_ = nullptr;
    QLabel* status_ = nullptr;
    QDialogButtonBox* buttons_ = nullptr;

    /// The map set by hand from the fields; nullopt if a field is not a number
    /// or a size is zero (and marks those fields).
    std::optional<fv::LinearWorld> manualWorld() const;
    /// Fills the fields from a linear map (the reference pixel stays).
    void fillManual(const fv::LinearWorld& world);
    /// The automatic result as a linear map, if it is one with no rotation.
    std::optional<fv::LinearWorld> automaticLinear() const;
    void refresh();   ///< enables fields, checks values, redraws the preview
};

} // namespace fv::app
