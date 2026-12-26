#include "fv/ui/LoadingRing.h"

#include <QEvent>
#include <QPainter>

#include <algorithm>

namespace fv::ui {

namespace {
constexpr int kLarge = 104, kSmall = 36, kMargin = 12;   // px
constexpr int kFrame = 33;                               // ms between frames
constexpr int kTurn = 1400;                              // ms for one turn
} // namespace

LoadingRing::LoadingRing(QWidget* over) : QWidget(over) {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_NoSystemBackground);
    setFocusPolicy(Qt::NoFocus);
    setAccessibleName(tr("Loading"));
    hide();
    over->installEventFilter(this);
    connect(&timer_, &QTimer::timeout, this, &LoadingRing::refresh);
}

void LoadingRing::setReading(bool reading) {
    if (reading == since_.isValid()) return;
    if (reading) since_.start();
    else since_.invalidate();
    refresh();
}

void LoadingRing::setProgress(int done, int total) {
    if (done == done_ && total == total_) return;
    done_ = done;
    total_ = total;
    setAccessibleDescription(total > 0 ? tr("%1 of %2").arg(done).arg(total) : QString());
    update();
}

void LoadingRing::setInCorner(bool corner) {
    if (corner == corner_) return;
    corner_ = corner;
    place();
}

void LoadingRing::setWanted(bool wanted) {
    if (wanted == wanted_) return;
    wanted_ = wanted;
    refresh();
}

void LoadingRing::refresh() {
    if (!since_.isValid() || !wanted_) {
        timer_.stop();
        hide();
        return;
    }
    const qint64 wait = kDelay - since_.elapsed();
    if (wait > 0) {
        timer_.start(static_cast<int>(wait));
        return;
    }
    if (isHidden()) {
        place();
        show();
        raise();
    }
    if (timer_.interval() != kFrame || !timer_.isActive()) timer_.start(kFrame);
    update();
}

void LoadingRing::place() {
    const QRect area = parentWidget()->rect();
    const int size = corner_ ? kSmall : kLarge;
    QRect r(0, 0, size, size);
    if (corner_) r.moveTopRight(area.topRight() + QPoint(-kMargin, kMargin));
    else r.moveCenter(area.center());
    setGeometry(r);
    update();
}

bool LoadingRing::eventFilter(QObject* watched, QEvent* event) {
    if (watched == parentWidget() && event->type() == QEvent::Resize) place();
    return QWidget::eventFilter(watched, event);
}

void LoadingRing::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    // A dark disc below, so the ring is seen on any image and colour map.
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, 150));
    p.drawEllipse(rect());

    const double width = corner_ ? 3.0 : 7.0;
    const double inset = width / 2 + (corner_ ? 5.0 : 8.0);
    const QRectF ring = QRectF(rect()).adjusted(inset, inset, -inset, -inset);
    const auto arc = [&](const QColor& colour, double from, double span) {   // degrees clockwise from the top
        p.setPen(QPen(colour, width, Qt::SolidLine, Qt::RoundCap));
        p.setBrush(Qt::NoBrush);
        p.drawArc(ring, qRound((90.0 - from) * 16), qRound(-span * 16));
    };
    const double turn = 360.0 * static_cast<double>((since_.isValid() ? since_.elapsed() : 0) % kTurn) / kTurn;
    arc(QColor(255, 255, 255, 60), 0, 360);
    if (total_ > 0) {
        if (done_ > 0) arc(QColor(90, 170, 255), 0, 360.0 * std::min(done_, total_) / total_);
        arc(QColor(255, 255, 255, 220), turn, 25);   // still turning between two images
    } else {
        arc(QColor(255, 255, 255, 220), turn, 90);
    }
    if (total_ <= 0 || corner_) return;
    const QString text = tr("%1 of %2").arg(done_).arg(total_);
    const double room = ring.width() - width - 10;
    QFont f = font();
    f.setPixelSize(16);
    const double wide = QFontMetricsF(f).horizontalAdvance(text);
    if (wide > room) f.setPixelSize(std::max(8, static_cast<int>(16 * room / wide)));
    p.setFont(f);
    p.setPen(Qt::white);
    p.drawText(rect(), Qt::AlignCenter, text);
}

} // namespace fv::ui
