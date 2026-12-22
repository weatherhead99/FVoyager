#pragma once
// SpaceNavigator plugin: 3Dconnexion 6-DoF mice pan and zoom the image.
// Linux and macOS: through spacenavd (the free driver,
// http://spacenav.sourceforge.net), speaking its Unix-socket protocol (v0)
// directly, so neither libspnav nor X11 is needed. Windows: the device is
// read directly as a HID device (raw input, RawInput.h); that path can be
// turned off to leave the device to 3Dconnexion's own driver.
//
// The cap's deflection sets a velocity: push it sideways or forward/back
// to pan, lift or press it (or twist it) to zoom. Acts on the image view
// under the pointer (the main image, or e.g. an FFT panel image), only
// while FVoyager is the active application.

#include "HidReports.h"
#include "fv/ui/plugin/Plugin.h"
#include "fv/ui/plugin/PluginSettings.h"

#include <QElapsedTimer>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QWidget>

#include <array>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QSocketNotifier;
class QTimer;

namespace fv::ui {
class CanvasView;
class PluginHost;
}

namespace fv::plugins::spacenav {

/// Where the device's motion comes from: spacenavd, or Windows raw input.
/// Axes in spacenavd's convention (HidReports.h).
class Source : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;
    /// There is something to read from: spacenavd answers, or a 6-DoF
    /// mouse is plugged in (and reading is on).
    virtual bool connected() const = 0;
    /// One sentence for the panel.
    virtual QString status() const = 0;
    /// Off: stop reading the device (Windows: leave it to 3DxWare).
    virtual void setReading(bool on) { Q_UNUSED(on); }
    /// Something the user should act on (3DxWare also driving the device); empty if nothing.
    virtual QString warning() const { return {}; }

signals:
    void motion(const fv::plugins::spacenav::Axes& axes);
    void button(int number, bool pressed);
    void connectionChanged(bool connected);
};

/// The spacenavd connection: reconnects while the daemon is away.
class Connection : public Source {
    Q_OBJECT

public:
    explicit Connection(QObject* parent = nullptr);
    ~Connection() override;

    /// Default "/var/run/spnav.sock"; FV_SPNAV_SOCKET overrides it.
    static QString defaultSocketPath();
    void setSocketPath(const QString& path);
    QString socketPath() const { return path_; }
    bool connected() const override { return fd_ >= 0; }
    QString status() const override;
    QString error() const { return error_; }

private:
    void tryConnect();
    void disconnect(const QString& why);
    void readEvents();

    QString path_;
    int fd_ = -1;
    QSocketNotifier* notifier_ = nullptr;
    QTimer* retry_ = nullptr;
    QString error_;
    QByteArray buffer_;
};

enum class ZoomAxis { Lift, Twist };
enum class ButtonAction { None, Fit, OneToOne };

struct Settings {
    bool enabled = true;          ///< Windows: read the device directly (off: leave it to 3DxWare)
    bool onlyWhenActive = true;   ///< ignore the device while another application has focus
    double panSpeed = 1.0;        ///< view widths per second at full deflection
    double zoomSpeed = 1.0;       ///< 1: 4x per second at full deflection
    double deadZone = 0.05;       ///< fraction of full deflection ignored
    bool tiltPans = false;        ///< tilting the cap pans too
    ZoomAxis zoomAxis = ZoomAxis::Lift;
    bool moveImage = false;       ///< the image follows the cap (default: the view does)
    bool invertX = false;
    bool invertY = false;
    bool invertZoom = false;
    std::array<ButtonAction, 2> buttons{ButtonAction::Fit, ButtonAction::OneToOne};
    QString socketPath;           ///< empty: Connection::defaultSocketPath()
};

class Panel : public QWidget {
    Q_OBJECT

public:
    /// `settings`: the plugin's (PluginHost::settings).
    Panel(fv::ui::PluginHost& host, fv::ui::PluginSettings settings, QWidget* parent = nullptr);

    QJsonObject statusJson() const;
    /// Applies settings given as JSON (remote API); throws RemoteError.
    void applyJson(const QJsonObject& params);

private:
    void load();
    void save() const;
    void setSettings(const Settings& settings);
    void readControls();
    void syncControls();
    void updateStatus();
    void onMotion(const Axes& axes);
    void onButton(int number, bool pressed);
    void tick();
    bool accepting() const;
    /// The image view under the pointer, else the main one.
    fv::ui::CanvasView* targetCanvas() const;
    /// Deflection in [-1, 1] after the dead zone and the response curve.
    double shaped(int raw) const;

    fv::ui::PluginHost& host_;
    fv::ui::PluginSettings store_;   // preferences, QSettings plugins/<id>/
    Settings settings_;
    Source* source_ = nullptr;
    Connection* connection_ = nullptr;   // spacenavd; null on Windows
    Axes axes_{};
    QTimer* timer_ = nullptr;
    QElapsedTimer clock_;

    QLabel* status_ = nullptr;
    QCheckBox* enabled_ = nullptr;
    QCheckBox* onlyActive_ = nullptr;
    QDoubleSpinBox* panSpeed_ = nullptr;
    QDoubleSpinBox* zoomSpeed_ = nullptr;
    QDoubleSpinBox* deadZone_ = nullptr;
    QCheckBox* tiltPans_ = nullptr;
    QComboBox* zoomAxis_ = nullptr;
    QCheckBox* moveImage_ = nullptr;
    QCheckBox* invertX_ = nullptr;
    QCheckBox* invertY_ = nullptr;
    QCheckBox* invertZoom_ = nullptr;
    std::array<QComboBox*, 2> buttons_{};
    QLineEdit* socket_ = nullptr;
    QLabel* socketLabel_ = nullptr;
    QLabel* warning_ = nullptr;
    std::array<QProgressBar*, 6> meters_{};
};

class Plugin : public QObject, public fv::ui::Plugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FV_PLUGIN_IID FILE "spacenav.json")
    Q_INTERFACES(fv::ui::Plugin)

public:
    void initialize(fv::ui::PluginHost& host) override;

private:
    Panel* panel_ = nullptr;
};

} // namespace fv::plugins::spacenav
