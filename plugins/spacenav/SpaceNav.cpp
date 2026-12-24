#include "SpaceNav.h"

#include "fv/core/remote/RemoteApi.h"
#include "fv/ui/CanvasView.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCursor>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QFile>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QSocketNotifier>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <optional>

#ifdef Q_OS_WIN
#include "RawInput.h"
#else
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace fv::plugins::spacenav {

namespace {

using fv::remote::RemoteError;

constexpr double kFullScale = 350.0;   // spacenavd's typical full deflection (sensitivity 1)
constexpr int kTickMs = 16;            // ~60 Hz while the cap is deflected
constexpr int kRetryMs = 2000;

// spacenavd protocol v0: every event is eight native ints.
constexpr int kEventMotion = 0;
constexpr int kEventPress = 1;
constexpr int kEventRelease = 2;
constexpr int kEventInts = 8;

const char* buttonActionName(ButtonAction a) {
    switch (a) {
    case ButtonAction::None: return "none";
    case ButtonAction::Fit: return "fit";
    case ButtonAction::OneToOne: return "one_to_one";
    }
    return "none";
}

std::optional<ButtonAction> buttonActionFromName(const QString& name) {
    for (ButtonAction a : {ButtonAction::None, ButtonAction::Fit, ButtonAction::OneToOne})
        if (name == buttonActionName(a)) return a;
    return std::nullopt;
}

} // namespace

// --- Connection ------------------------------------------------------------------

Connection::Connection(QObject* parent) : Source(parent), path_(defaultSocketPath()) {
    retry_ = new QTimer(this);
    retry_->setInterval(kRetryMs);
    connect(retry_, &QTimer::timeout, this, &Connection::tryConnect);
    QTimer::singleShot(0, this, &Connection::tryConnect);
}

Connection::~Connection() {
#ifndef Q_OS_WIN
    if (fd_ >= 0) ::close(fd_);
#endif
}

QString Connection::status() const {
    if (connected()) return tr("Connected to spacenavd (%1).").arg(path_);
    return tr("Not connected to spacenavd at %1: %2. Retrying every %3 s.")
        .arg(path_, error_.isEmpty() ? tr("connecting") : error_)
        .arg(kRetryMs / 1000);
}

QString Connection::defaultSocketPath() {
    const QByteArray env = qgetenv("FV_SPNAV_SOCKET");
    return env.isEmpty() ? QStringLiteral("/var/run/spnav.sock") : QString::fromLocal8Bit(env);
}

void Connection::setSocketPath(const QString& path) {
    const QString p = path.isEmpty() ? defaultSocketPath() : path;
    if (p == path_) return;
    if (fd_ >= 0) disconnect(QString());
    path_ = p;
    tryConnect();
}

void Connection::tryConnect() {
#ifdef Q_OS_WIN
    error_ = tr("spacenavd is not used on Windows");
#else
    if (fd_ >= 0) return;
    const QByteArray path = QFile::encodeName(path_);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (path.size() >= qsizetype(sizeof(addr.sun_path))) {
        error_ = tr("socket path too long");
        retry_->stop();
        return;
    }
    std::memcpy(addr.sun_path, path.constData(), std::size_t(path.size()));
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        error_ = QString::fromLocal8Bit(std::strerror(errno));
        retry_->start();
        return;
    }
    ::fcntl(fd, F_SETFD, FD_CLOEXEC);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        const int e = errno;
        ::close(fd);
        const QString why = e == ENOENT || e == ECONNREFUSED ? tr("spacenavd is not running") : QString::fromLocal8Bit(std::strerror(e));
        const bool changed = why != error_;
        error_ = why;
        if (!retry_->isActive()) retry_->start();
        if (changed) emit connectionChanged(false);
        return;
    }
    ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
    fd_ = fd;
    error_.clear();
    buffer_.clear();
    retry_->stop();
    notifier_ = new QSocketNotifier(fd_, QSocketNotifier::Read, this);
    connect(notifier_, &QSocketNotifier::activated, this, &Connection::readEvents);
    emit connectionChanged(true);
#endif
}

void Connection::disconnect(const QString& why) {
    if (notifier_) {
        notifier_->setEnabled(false);
        notifier_->deleteLater();
        notifier_ = nullptr;
    }
#ifndef Q_OS_WIN
    if (fd_ >= 0) ::close(fd_);
#endif
    fd_ = -1;
    buffer_.clear();
    error_ = why;
    emit connectionChanged(false);
    if (!why.isEmpty()) retry_->start();
}

void Connection::readEvents() {
#ifndef Q_OS_WIN
    char chunk[1024];
    for (;;) {
        const ssize_t n = ::read(fd_, chunk, sizeof(chunk));
        if (n > 0) {
            buffer_.append(chunk, qsizetype(n));
            continue;
        }
        if (n == 0) {
            disconnect(tr("spacenavd closed the connection"));
            return;
        }
        if (errno == EINTR) continue;
        if (errno != EAGAIN && errno != EWOULDBLOCK) {
            disconnect(QString::fromLocal8Bit(std::strerror(errno)));
            return;
        }
        break;
    }
    constexpr qsizetype size = kEventInts * qsizetype(sizeof(int));
    qsizetype used = 0;
    for (; buffer_.size() - used >= size; used += size) {
        int data[kEventInts];
        std::memcpy(data, buffer_.constData() + used, std::size_t(size));
        if (data[0] == kEventMotion) emit motion(Axes{data[1], data[2], data[3], data[4], data[5], data[6]});
        else if (data[0] == kEventPress || data[0] == kEventRelease) emit button(data[1], data[0] == kEventPress);
    }
    buffer_.remove(0, used);
#endif
}

// --- Panel -----------------------------------------------------------------------

Panel::Panel(fv::ui::PluginHost& host, fv::ui::PluginSettings settings, QWidget* parent)
    : QWidget(parent), host_(host), store_(std::move(settings)) {
#ifdef Q_OS_WIN
    source_ = new RawInputSource(host_.window(), this);
#else
    connection_ = new Connection(this);
    source_ = connection_;
#endif
    timer_ = new QTimer(this);
    timer_->setInterval(kTickMs);
    timer_->setTimerType(Qt::PreciseTimer);
    connect(timer_, &QTimer::timeout, this, &Panel::tick);

    status_ = new QLabel;
    status_->setWordWrap(true);
    status_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    warning_ = new QLabel;
    warning_->setWordWrap(true);
    warning_->setStyleSheet(QStringLiteral("color: #d08000;"));
    warning_->hide();
#ifdef Q_OS_WIN
    enabled_ = new QCheckBox(tr("Read the device directly"));
    enabled_->setToolTip(tr("Read the 6-DoF mouse as a raw HID device. Off: FVoyager leaves the device to "
                            "3Dconnexion's driver (3DxWare)"));
#else
    enabled_ = new QCheckBox(tr("Enabled"));
#endif
    onlyActive_ = new QCheckBox(tr("Only while FVoyager is active"));
    onlyActive_->setToolTip(tr("spacenavd sends the device's motion to every program; ignore it while another "
                               "application has the focus"));
    const auto spin = [](double lo, double hi, double step, int decimals, const QString& tip) {
        auto* s = new QDoubleSpinBox;
        s->setRange(lo, hi);
        s->setSingleStep(step);
        s->setDecimals(decimals);
        s->setToolTip(tip);
        return s;
    };
    panSpeed_ = spin(0.05, 20.0, 0.1, 2, tr("View widths per second at full deflection"));
    zoomSpeed_ = spin(0.05, 20.0, 0.1, 2, tr("1: zoom 4× per second at full deflection"));
    deadZone_ = spin(0.0, 0.9, 0.01, 2, tr("Fraction of full deflection that is ignored (against drift)"));
    tiltPans_ = new QCheckBox(tr("Tilt pans too"));
    tiltPans_->setToolTip(tr("Tilting the cap pans as well as pushing it"));
    zoomAxis_ = new QComboBox;
    zoomAxis_->addItem(tr("Zoom: lift / press"), int(ZoomAxis::Lift));
    zoomAxis_->addItem(tr("Zoom: twist"), int(ZoomAxis::Twist));
    zoomAxis_->setToolTip(tr("Press the cap down (or twist it clockwise) to zoom in"));
    moveImage_ = new QCheckBox(tr("Move the image"));
    moveImage_->setToolTip(tr("The image follows the cap (default: the view does, like flying over it)"));
    invertX_ = new QCheckBox(tr("Invert left/right"));
    invertY_ = new QCheckBox(tr("Invert forward/back"));
    invertZoom_ = new QCheckBox(tr("Invert zoom"));
    for (std::size_t i = 0; i < buttons_.size(); ++i) {
        auto* c = buttons_[i] = new QComboBox;
        c->addItem(tr("Nothing"), int(ButtonAction::None));
        c->addItem(tr("Fit image"), int(ButtonAction::Fit));
        c->addItem(tr("Zoom 1:1"), int(ButtonAction::OneToOne));
    }
    socket_ = new QLineEdit;
    socket_->setPlaceholderText(Connection::defaultSocketPath());
    socket_->setToolTip(tr("spacenavd's socket (FV_SPNAV_SOCKET sets the default)"));

    auto* grid = new QGridLayout;
    grid->addWidget(new QLabel(tr("Pan speed")), 0, 0);
    grid->addWidget(panSpeed_, 0, 1);
    grid->addWidget(new QLabel(tr("Zoom speed")), 0, 2);
    grid->addWidget(zoomSpeed_, 0, 3);
    grid->addWidget(new QLabel(tr("Dead zone")), 0, 4);
    grid->addWidget(deadZone_, 0, 5);
    grid->addWidget(zoomAxis_, 1, 0, 1, 2);
    grid->addWidget(tiltPans_, 1, 2, 1, 2);
    grid->addWidget(moveImage_, 1, 4, 1, 2);
    grid->addWidget(invertX_, 2, 0, 1, 2);
    grid->addWidget(invertY_, 2, 2, 1, 2);
    grid->addWidget(invertZoom_, 2, 4, 1, 2);
    grid->addWidget(new QLabel(tr("Left button")), 3, 0);
    grid->addWidget(buttons_[0], 3, 1);
    grid->addWidget(new QLabel(tr("Right button")), 3, 2);
    grid->addWidget(buttons_[1], 3, 3);
    socketLabel_ = new QLabel(tr("Socket"));
    grid->addWidget(socketLabel_, 4, 0);
    grid->addWidget(socket_, 4, 1, 1, 5);
    socketLabel_->setVisible(connection_ != nullptr);   // spacenavd only
    socket_->setVisible(connection_ != nullptr);

    // Live axes, to see which way the cap reports.
    auto* meters = new QGridLayout;
    const QStringList names{tr("Right"), tr("Up"), tr("Towards you"), tr("Tilt back"), tr("Twist left"), tr("Tilt left")};
    for (std::size_t i = 0; i < meters_.size(); ++i) {
        auto* m = meters_[i] = new QProgressBar;
        m->setRange(-int(kFullScale), int(kFullScale));
        m->setValue(0);
        m->setFormat(QStringLiteral("%v"));
        m->setMaximumHeight(16);
        const int row = int(i % 3), col = int(i / 3) * 2;
        meters->addWidget(new QLabel(names[int(i)]), row, col);
        meters->addWidget(m, row, col + 1);
    }

    auto* top = new QHBoxLayout;
    top->addWidget(enabled_);
    top->addWidget(onlyActive_);
    top->addStretch(1);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(status_);
    layout->addWidget(warning_);
    layout->addLayout(top);
    layout->addLayout(grid);
    layout->addLayout(meters);
    layout->addStretch(1);

    load();
    if (connection_) connection_->setSocketPath(settings_.socketPath);
    source_->setReading(settings_.enabled);
    syncControls();
    updateStatus();

    for (QCheckBox* c : {enabled_, onlyActive_, tiltPans_, moveImage_, invertX_, invertY_, invertZoom_})
        connect(c, &QCheckBox::toggled, this, &Panel::readControls);
    for (QDoubleSpinBox* s : {panSpeed_, zoomSpeed_, deadZone_})
        connect(s, &QDoubleSpinBox::valueChanged, this, &Panel::readControls);
    for (QComboBox* c : {zoomAxis_, buttons_[0], buttons_[1]}) connect(c, &QComboBox::activated, this, &Panel::readControls);
    connect(socket_, &QLineEdit::editingFinished, this, &Panel::readControls);

    connect(source_, &Source::motion, this, &Panel::onMotion);
    connect(source_, &Source::button, this, &Panel::onButton);
    connect(source_, &Source::connectionChanged, this, [this] {
        onMotion({});   // a lost connection releases the cap
        updateStatus();
    });
    // Leaving the application releases the cap too (no more input arrives).
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state != Qt::ApplicationActive) onMotion({});
    });
}

void Panel::load() {
    store_.adoptGroup(QStringLiteral("spacenav"));   // where it saved before the SDK had settings
    const auto get = [&](const char* key, const QVariant& def) { return store_.value(QString::fromLatin1(key), def); };
    Settings s;
    s.enabled = get("enabled", s.enabled).toBool();
    s.onlyWhenActive = get("onlyWhenActive", s.onlyWhenActive).toBool();
    s.panSpeed = get("panSpeed", s.panSpeed).toDouble();
    s.zoomSpeed = get("zoomSpeed", s.zoomSpeed).toDouble();
    s.deadZone = get("deadZone", s.deadZone).toDouble();
    s.tiltPans = get("tiltPans", s.tiltPans).toBool();
    s.zoomAxis = get("zoomAxis", "lift").toString() == "twist" ? ZoomAxis::Twist : ZoomAxis::Lift;
    s.moveImage = get("moveImage", s.moveImage).toBool();
    s.invertX = get("invertX", s.invertX).toBool();
    s.invertY = get("invertY", s.invertY).toBool();
    s.invertZoom = get("invertZoom", s.invertZoom).toBool();
    for (std::size_t i = 0; i < s.buttons.size(); ++i)
        if (const auto a = buttonActionFromName(get(i == 0 ? "button0" : "button1", buttonActionName(s.buttons[i])).toString()))
            s.buttons[i] = *a;
    s.socketPath = get("socket", QString()).toString();
    settings_ = s;
}

void Panel::save() const {
    const auto set = [&](const char* key, const QVariant& v) { store_.setValue(QString::fromLatin1(key), v); };
    const Settings& s = settings_;
    set("enabled", s.enabled);
    set("onlyWhenActive", s.onlyWhenActive);
    set("panSpeed", s.panSpeed);
    set("zoomSpeed", s.zoomSpeed);
    set("deadZone", s.deadZone);
    set("tiltPans", s.tiltPans);
    set("zoomAxis", s.zoomAxis == ZoomAxis::Twist ? "twist" : "lift");
    set("moveImage", s.moveImage);
    set("invertX", s.invertX);
    set("invertY", s.invertY);
    set("invertZoom", s.invertZoom);
    set("button0", buttonActionName(s.buttons[0]));
    set("button1", buttonActionName(s.buttons[1]));
    set("socket", s.socketPath);
}

void Panel::syncControls() {
    const QSignalBlocker b1(enabled_), b2(onlyActive_), b3(panSpeed_), b4(zoomSpeed_), b5(deadZone_), b6(tiltPans_),
        b7(zoomAxis_), b8(moveImage_), b9(invertX_), b10(invertY_), b11(invertZoom_), b12(buttons_[0]),
        b13(buttons_[1]), b14(socket_);
    const Settings& s = settings_;
    enabled_->setChecked(s.enabled);
    onlyActive_->setChecked(s.onlyWhenActive);
    panSpeed_->setValue(s.panSpeed);
    zoomSpeed_->setValue(s.zoomSpeed);
    deadZone_->setValue(s.deadZone);
    tiltPans_->setChecked(s.tiltPans);
    zoomAxis_->setCurrentIndex(zoomAxis_->findData(int(s.zoomAxis)));
    moveImage_->setChecked(s.moveImage);
    invertX_->setChecked(s.invertX);
    invertY_->setChecked(s.invertY);
    invertZoom_->setChecked(s.invertZoom);
    for (std::size_t i = 0; i < buttons_.size(); ++i) buttons_[i]->setCurrentIndex(buttons_[i]->findData(int(s.buttons[i])));
    socket_->setText(s.socketPath);
}

void Panel::readControls() {
    Settings s = settings_;
    s.enabled = enabled_->isChecked();
    s.onlyWhenActive = onlyActive_->isChecked();
    s.panSpeed = panSpeed_->value();
    s.zoomSpeed = zoomSpeed_->value();
    s.deadZone = deadZone_->value();
    s.tiltPans = tiltPans_->isChecked();
    s.zoomAxis = static_cast<ZoomAxis>(zoomAxis_->currentData().toInt());
    s.moveImage = moveImage_->isChecked();
    s.invertX = invertX_->isChecked();
    s.invertY = invertY_->isChecked();
    s.invertZoom = invertZoom_->isChecked();
    for (std::size_t i = 0; i < buttons_.size(); ++i) s.buttons[i] = static_cast<ButtonAction>(buttons_[i]->currentData().toInt());
    s.socketPath = socket_->text().trimmed();
    setSettings(s);
}

void Panel::setSettings(const Settings& settings) {
    settings_ = settings;
    save();
    syncControls();
    if (connection_) connection_->setSocketPath(settings_.socketPath);
    source_->setReading(settings_.enabled);
    updateStatus();
}

void Panel::updateStatus() {
    status_->setText(source_->status());
    const QString warning = source_->warning();
    warning_->setText(warning);
    warning_->setVisible(!warning.isEmpty());
}

bool Panel::accepting() const {
    return settings_.enabled && source_->connected() &&
           (!settings_.onlyWhenActive || QGuiApplication::applicationState() == Qt::ApplicationActive);
}

double Panel::shaped(int raw) const {
    const double n = std::clamp(double(raw) / kFullScale, -1.0, 1.0);
    const double a = std::abs(n);
    if (a <= settings_.deadZone) return 0.0;
    // Past the dead zone: from 0, and gentle near it for fine control.
    const double t = (a - settings_.deadZone) / (1.0 - settings_.deadZone);
    return std::copysign(std::pow(t, 1.5), n);
}

void Panel::onMotion(const Axes& axes) {
    axes_ = axes;
    if (isVisible())
        for (std::size_t i = 0; i < meters_.size(); ++i) meters_[i]->setValue(std::clamp(axes[i], -int(kFullScale), int(kFullScale)));
    const bool moving = std::any_of(axes.begin(), axes.end(), [](int v) { return v != 0; });
    if (moving && !timer_->isActive() && accepting()) {
        clock_.start();
        tick();   // respond at once
        timer_->start();
    } else if (!moving) {
        timer_->stop();
    }
}

fv::ui::CanvasView* Panel::targetCanvas() const {
    for (QWidget* w = QApplication::widgetAt(QCursor::pos()); w; w = w->parentWidget())
        if (auto* canvas = qobject_cast<fv::ui::CanvasView*>(w)) return canvas;
    return host_.canvas();
}

void Panel::tick() {
    const double dt = clock_.isValid() ? std::min(double(clock_.restart()) / 1000.0, 0.1) : 0.0;
    if (!accepting()) {
        timer_->stop();
        return;
    }
    const Settings& s = settings_;
    // spacenavd: x right, y up, z towards the user; rotations right-handed.
    double panX = shaped(axes_[TX]);
    double panY = -shaped(axes_[TZ]);   // push away: up
    if (s.tiltPans) {
        panX = std::clamp(panX - shaped(axes_[RZ]), -1.0, 1.0);   // tilt right
        panY = std::clamp(panY - shaped(axes_[RX]), -1.0, 1.0);   // tilt away
    }
    double zoomIn = s.zoomAxis == ZoomAxis::Lift ? -shaped(axes_[TY]) : -shaped(axes_[RY]);   // press / twist clockwise
    if (s.invertX) panX = -panX;
    if (s.invertY) panY = -panY;
    if (s.invertZoom) zoomIn = -zoomIn;
    if (s.moveImage) {
        panX = -panX;
        panY = -panY;
    }
    if (panX == 0.0 && panY == 0.0 && zoomIn == 0.0) return;   // inside the dead zone
    fv::ui::CanvasView* canvas = targetCanvas();
    if (!canvas || dt <= 0.0) return;
    const QRectF r = canvas->viewRect();
    if (!r.isValid()) return;
    const double step = s.panSpeed * r.width() * dt;
    QPointF centre = r.center() + QPointF(panX * step, panY * step);
    double factor = std::exp(-zoomIn * s.zoomSpeed * std::log(4.0) * dt);
    const double width = r.width() * factor;
    if (width < 2.0 || width > 1e8) factor = 1.0;   // not beyond a couple of image pixels, nor endlessly out
    QRectF next(0, 0, r.width() * factor, r.height() * factor);
    next.moveCenter(centre);
    canvas->setViewRect(next);
}

void Panel::onButton(int number, bool pressed) {
    if (!pressed || !accepting() || number < 0 || std::size_t(number) >= settings_.buttons.size()) return;
    fv::ui::CanvasView* canvas = targetCanvas();
    if (!canvas) return;
    switch (settings_.buttons[std::size_t(number)]) {
    case ButtonAction::None: break;
    case ButtonAction::Fit: canvas->zoomToFit(); break;
    case ButtonAction::OneToOne: {
        // One image pixel per screen pixel, about the centre.
        const QRectF r = canvas->viewRect();
        const QSize px = canvas->canvas()->size();
        if (!r.isValid() || px.isEmpty()) break;
        QRectF next(0, 0, px.width(), px.height());
        next.moveCenter(r.center());
        canvas->setViewRect(next);
        break;
    }
    }
}

QJsonObject Panel::statusJson() const {
    const Settings& s = settings_;
    QJsonArray axes;
    for (int v : axes_) axes.append(v);
    QJsonObject o{{"connected", source_->connected()},
            {"status", source_->status()},
            {"warning", source_->warning()},
            {"backend", connection_ ? "spacenavd" : "rawinput"},
            {"active", accepting()},
            {"axes", axes},
            {"enabled", s.enabled},
            {"only_when_active", s.onlyWhenActive},
            {"pan_speed", s.panSpeed},
            {"zoom_speed", s.zoomSpeed},
            {"dead_zone", s.deadZone},
            {"tilt_pans", s.tiltPans},
            {"zoom_axis", s.zoomAxis == ZoomAxis::Twist ? "twist" : "lift"},
            {"move_image", s.moveImage},
            {"invert_x", s.invertX},
            {"invert_y", s.invertY},
            {"invert_zoom", s.invertZoom},
            {"buttons", QJsonArray{buttonActionName(s.buttons[0]), buttonActionName(s.buttons[1])}}};
    if (connection_) {
        o["socket"] = connection_->socketPath();
        o["error"] = connection_->error();
    }
    return o;
}

void Panel::applyJson(const QJsonObject& p) {
    Settings s = settings_;
    const auto bad = [](const QString& why) { throw RemoteError(RemoteError::Code::BadRequest, "spacenav: " + why.toStdString()); };
    const auto boolean = [&](const QJsonValue& v, const QString& key) {
        if (!v.isBool()) bad("'" + key + "' must be true or false");
        return v.toBool();
    };
    const auto number = [&](const QJsonValue& v, const QString& key, double lo, double hi) {
        if (!v.isDouble() || v.toDouble() < lo || v.toDouble() > hi)
            bad(QString("'%1' must be a number from %2 to %3").arg(key).arg(lo).arg(hi));
        return v.toDouble();
    };
    for (auto it = p.begin(); it != p.end(); ++it) {
        const QString& k = it.key();
        const QJsonValue v = it.value();
        if (k == "enabled") s.enabled = boolean(v, k);
        else if (k == "only_when_active") s.onlyWhenActive = boolean(v, k);
        else if (k == "pan_speed") s.panSpeed = number(v, k, 0.05, 20);
        else if (k == "zoom_speed") s.zoomSpeed = number(v, k, 0.05, 20);
        else if (k == "dead_zone") s.deadZone = number(v, k, 0, 0.9);
        else if (k == "tilt_pans") s.tiltPans = boolean(v, k);
        else if (k == "move_image") s.moveImage = boolean(v, k);
        else if (k == "invert_x") s.invertX = boolean(v, k);
        else if (k == "invert_y") s.invertY = boolean(v, k);
        else if (k == "invert_zoom") s.invertZoom = boolean(v, k);
        else if (k == "zoom_axis") {
            if (v.toString() == "lift") s.zoomAxis = ZoomAxis::Lift;
            else if (v.toString() == "twist") s.zoomAxis = ZoomAxis::Twist;
            else bad("'zoom_axis' must be lift or twist");
        } else if (k == "buttons") {
            const QJsonArray a = v.toArray();
            if (!v.isArray() || a.size() > 2) bad("'buttons' must be a list of up to two actions");
            for (qsizetype i = 0; i < a.size(); ++i) {
                const auto action = buttonActionFromName(a[i].toString());
                if (!action) bad("button actions are none, fit or one_to_one");
                s.buttons[std::size_t(i)] = *action;
            }
        } else if (k == "socket") {
            if (!v.isString()) bad("'socket' must be a path (\"\": the default)");
            s.socketPath = v.toString();
        } else {
            bad("unknown setting '" + k + "'");
        }
    }
    setSettings(s);
}

void Plugin::initialize(fv::ui::PluginHost& host) {
    panel_ = new Panel(host, host.settings(*this));
    QDockWidget* dock = host.addDock(panel_, tr("SpaceNavigator"), QStringLiteral("spacenavDock"), ui::PanelGroup::Devices);
    QAction* action = dock->toggleViewAction();
    action->setText(tr("Space&Navigator"));
    action->setToolTip(tr("Settings of the SpaceNavigator (3Dconnexion) pan and zoom through spacenavd"));
    host.addToolAction(action);
    // Python: viewer.call_plugin("spacenav", "get" | "set", **settings).
    const auto reply = [this](const QJsonObject& params) {
        if (!params.isEmpty()) panel_->applyJson(params);
        fv::remote::PluginResult out;
        out.json = QJsonDocument(panel_->statusJson()).toJson(QJsonDocument::Compact).toStdString();
        return out;
    };
    host.addRemoteMethod("spacenav", "get", [reply](const QJsonObject&) { return reply({}); });
    host.addRemoteMethod("spacenav", "set", reply);
}

} // namespace fv::plugins::spacenav
