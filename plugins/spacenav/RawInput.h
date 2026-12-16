#pragma once
// Windows: 6-DoF mice read directly as HID devices through raw input
// (usage page 1, usage 8: multi-axis controller), delivered to the main
// window while it is in front. 3Dconnexion's driver (3DxWare) does not
// lock the device, so it keeps acting on it too; status() says so.

#include "HidReports.h"
#include "SpaceNav.h"

#include <QAbstractNativeEventFilter>

class QWidget;

namespace fv::plugins::spacenav {

class RawInputSource : public Source, public QAbstractNativeEventFilter {
    Q_OBJECT

public:
    /// `window`: receives WM_INPUT (the main window).
    RawInputSource(QWidget* window, QObject* parent = nullptr);
    ~RawInputSource() override;

    bool connected() const override { return reading_ && devices_ > 0; }
    QString status() const override;
    void setReading(bool on) override;
    QString warning() const override;

    bool nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) override;

private:
    void scanDevices();
    void readInput(void* handle);

    QWidget* window_;
    bool reading_ = false;
    bool registered_ = false;
    int devices_ = 0;
    bool driverRunning_ = false;   // 3DxWare
    QString error_;
    HidState state_;
};

/// True if a 3Dconnexion driver process (3DxWare: 3Dx*.exe) is running.
bool threeDxWareRunning();

} // namespace fv::plugins::spacenav
