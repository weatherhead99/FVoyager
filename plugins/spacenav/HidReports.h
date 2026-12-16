#pragma once
// 3Dconnexion HID input reports (as Windows raw input delivers them),
// decoded into spacenavd's axes. No Qt or Windows dependency, so it is
// unit-tested on every platform.

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace fv::plugins::spacenav {

/// Axes as spacenavd reports them: translation x (right), y (up), z
/// (towards the user); rotations about those axes (right-hand rule).
enum Axis { TX, TY, TZ, RX, RY, RZ };
using Axes = std::array<int, 6>;

/// What earlier reports said (devices send translation, rotation and
/// buttons in separate reports).
struct HidState {
    Axes axes{};
    std::uint32_t buttons = 0;
};

struct HidEvents {
    bool motion = false;                         ///< state.axes changed (or were reported)
    std::vector<std::pair<int, bool>> buttons;   ///< (button, pressed), in button order
};

/// Decodes one report. Report 1: translation as three little-endian int16
/// (HID axes: x right, y towards the user, z down), followed by the
/// rotation on devices that send all six axes in one report (13 bytes);
/// report 2: rotation; report 3: a button bit mask. Other reports are
/// ignored.
HidEvents parseHidReport(const std::uint8_t* data, std::size_t size, HidState& state);

} // namespace fv::plugins::spacenav
