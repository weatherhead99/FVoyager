#include "RawInput.h"

#include <QCoreApplication>
#include <QWidget>

#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>

namespace fv::plugins::spacenav {

namespace {

constexpr USHORT kUsagePageGeneric = 0x01;
constexpr USHORT kUsageMultiAxis = 0x08;

} // namespace

bool threeDxWareRunning() {
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    for (BOOL ok = Process32FirstW(snap, &entry); ok && !found; ok = Process32NextW(snap, &entry)) {
        const QString name = QString::fromWCharArray(entry.szExeFile);
        found = name.startsWith(QLatin1String("3Dx"), Qt::CaseInsensitive);   // 3DxService, 3DxWinCore, 3DxSmartUI, …
    }
    CloseHandle(snap);
    return found;
}

RawInputSource::RawInputSource(QWidget* window, QObject* parent) : Source(parent), window_(window) {
    QCoreApplication::instance()->installNativeEventFilter(this);
    driverRunning_ = threeDxWareRunning();
    setReading(true);
}

RawInputSource::~RawInputSource() {
    if (QCoreApplication* app = QCoreApplication::instance()) app->removeNativeEventFilter(this);
    setReading(false);
}

void RawInputSource::setReading(bool on) {
    if (on == reading_ && on == registered_) return;
    reading_ = on;
    driverRunning_ = threeDxWareRunning();
    RAWINPUTDEVICE rid{};
    rid.usUsagePage = kUsagePageGeneric;
    rid.usUsage = kUsageMultiAxis;
    if (on) {
        // Foreground only (no RIDEV_INPUTSINK); DEVNOTIFY: plugging in and out.
        rid.dwFlags = RIDEV_DEVNOTIFY;
        rid.hwndTarget = reinterpret_cast<HWND>(window_->winId());
        registered_ = RegisterRawInputDevices(&rid, 1, sizeof(rid)) != FALSE;
        error_ = registered_ ? QString() : tr("could not register for raw input (error %1)").arg(GetLastError());
    } else if (registered_) {
        rid.dwFlags = RIDEV_REMOVE;
        rid.hwndTarget = nullptr;
        RegisterRawInputDevices(&rid, 1, sizeof(rid));
        registered_ = false;
    }
    state_ = {};
    scanDevices();
}

void RawInputSource::scanDevices() {
    UINT count = 0;
    devices_ = 0;
    if (GetRawInputDeviceList(nullptr, &count, sizeof(RAWINPUTDEVICELIST)) == UINT(-1) || count == 0) {
        emit connectionChanged(connected());
        return;
    }
    std::vector<RAWINPUTDEVICELIST> list(count);
    count = GetRawInputDeviceList(list.data(), &count, sizeof(RAWINPUTDEVICELIST));
    if (count == UINT(-1)) count = 0;
    for (UINT i = 0; i < count; ++i) {
        if (list[i].dwType != RIM_TYPEHID) continue;
        RID_DEVICE_INFO info{};
        info.cbSize = sizeof(info);
        UINT size = sizeof(info);
        if (GetRawInputDeviceInfoW(list[i].hDevice, RIDI_DEVICEINFO, &info, &size) == UINT(-1)) continue;
        if (info.hid.usUsagePage == kUsagePageGeneric && info.hid.usUsage == kUsageMultiAxis) ++devices_;
    }
    emit connectionChanged(connected());
}

QString RawInputSource::status() const {
    if (!reading_) return tr("Not reading the device (left to 3DxWare).");
    if (!error_.isEmpty()) return tr("Raw input: %1.").arg(error_);
    if (devices_ == 0) return tr("No 6-DoF mouse found; plug one in.");
    return tr("Reading %n 6-DoF mouse/mice directly (raw input).", nullptr, devices_);
}

QString RawInputSource::warning() const {
    if (!reading_ || !driverRunning_) return {};
    return tr("3DxWare is running and acts on the device too, which can pan or zoom twice. Bring FVoyager to the "
              "front, open the 3Dconnexion settings (the device's menu button or the tray icon) and, in "
              "FVoyager's profile, turn the pan/zoom/rotation axes and button functions off. Or untick “Read "
              "the device directly” to leave the device to 3DxWare.");
}

bool RawInputSource::nativeEventFilter(const QByteArray& eventType, void* message, qintptr*) {
    if (eventType != "windows_generic_MSG" || !message) return false;
    const MSG* msg = static_cast<const MSG*>(message);
    if (msg->message == WM_INPUT && reading_) readInput(reinterpret_cast<void*>(msg->lParam));
    else if (msg->message == WM_INPUT_DEVICE_CHANGE) scanDevices();
    return false;   // DefWindowProc still runs (it frees the input)
}

void RawInputSource::readInput(void* handle) {
    UINT size = 0;
    const auto raw = static_cast<HRAWINPUT>(handle);
    if (GetRawInputData(raw, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) != 0 || size == 0) return;
    std::vector<BYTE> buffer(size);
    if (GetRawInputData(raw, RID_INPUT, buffer.data(), &size, sizeof(RAWINPUTHEADER)) == UINT(-1)) return;
    const auto* input = reinterpret_cast<const RAWINPUT*>(buffer.data());
    if (input->header.dwType != RIM_TYPEHID) return;
    const RAWHID& hid = input->data.hid;
    bool moved = false;
    for (DWORD i = 0; i < hid.dwCount; ++i) {
        const HidEvents e = parseHidReport(hid.bRawData + std::size_t(i) * hid.dwSizeHid, hid.dwSizeHid, state_);
        moved = moved || e.motion;
        for (const auto& [number, pressed] : e.buttons) emit button(number, pressed);
    }
    if (moved) emit motion(state_.axes);
}

} // namespace fv::plugins::spacenav
