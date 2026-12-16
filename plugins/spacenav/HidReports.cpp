#include "HidReports.h"

namespace fv::plugins::spacenav {

namespace {

int le16(const std::uint8_t* p) { return static_cast<std::int16_t>(std::uint16_t(p[0] | (p[1] << 8))); }

/// HID (x right, y towards the user, z down) to spacenavd (x right, y up,
/// z towards the user); rotations follow their axes.
void setTriple(Axes& axes, int first, const std::uint8_t* p) {
    axes[std::size_t(first)] = le16(p);
    axes[std::size_t(first + 1)] = -le16(p + 4);
    axes[std::size_t(first + 2)] = le16(p + 2);
}

} // namespace

HidEvents parseHidReport(const std::uint8_t* data, std::size_t size, HidState& state) {
    HidEvents out;
    if (!data || size < 2) return out;
    switch (data[0]) {
    case 1:
        if (size < 7) break;
        setTriple(state.axes, TX, data + 1);
        if (size >= 13) setTriple(state.axes, RX, data + 7);
        out.motion = true;
        break;
    case 2:
        if (size < 7) break;
        setTriple(state.axes, RX, data + 1);
        out.motion = true;
        break;
    case 3: {
        std::uint32_t mask = 0;
        for (std::size_t i = 1; i < size && i <= 4; ++i) mask |= std::uint32_t(data[i]) << (8 * (i - 1));
        const std::uint32_t changed = mask ^ state.buttons;
        for (int b = 0; b < 32; ++b)
            if (changed & (1u << b)) out.buttons.emplace_back(b, (mask >> b) & 1u);
        state.buttons = mask;
        break;
    }
    default: break;
    }
    return out;
}

} // namespace fv::plugins::spacenav
