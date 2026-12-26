#pragma once

#include "fv/ui/export.h"

#include <QElapsedTimer>
#include <QTimer>
#include <QWidget>

namespace fv::ui {

/// A ring turning over a widget (an ImageView's canvas) while its image is
/// read: in the middle, or small in a corner so as not to cover an image
/// that is there. With a count it fills as the count goes up. It comes only
/// once reading has taken kDelay, so quick loads do not make it flash, and
/// the mouse goes through it.
class FV_UI_EXPORT LoadingRing : public QWidget {
    Q_OBJECT
public:
    static constexpr int kDelay = 300;   // ms

    explicit LoadingRing(QWidget* over);

    /// Something is being read: kDelay counts from the first call with true.
    void setReading(bool reading);
    /// What to show while reading; `total` 0 is a plain turning ring.
    void setProgress(int done, int total);
    void setInCorner(bool corner);
    /// Nothing to say about this widget's image, though something is read.
    void setWanted(bool wanted);

    int done() const { return done_; }
    int total() const { return total_; }
    bool inCorner() const { return corner_; }

protected:
    void paintEvent(QPaintEvent*) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void refresh();
    void place();

    QTimer timer_;
    QElapsedTimer since_;   // valid while reading
    bool wanted_ = false;
    bool corner_ = false;
    int done_ = 0;
    int total_ = 0;
};

} // namespace fv::ui
