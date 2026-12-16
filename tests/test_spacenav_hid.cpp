// SpaceNavigator plugin: decoding 3Dconnexion HID reports (Windows raw input).

#include "testing.h"

#include "HidReports.h"

#include <cstdint>
#include <vector>

using namespace fv::plugins::spacenav;

namespace {

std::vector<std::uint8_t> report(std::uint8_t id, std::vector<int> values) {
    std::vector<std::uint8_t> r{id};
    for (int v : values) {
        const auto u = static_cast<std::uint16_t>(static_cast<std::int16_t>(v));
        r.push_back(std::uint8_t(u & 0xff));
        r.push_back(std::uint8_t(u >> 8));
    }
    return r;
}

void testSeparateReports() {
    HidState s;
    // HID translation: x right 100, y towards the user 20, z down 300 ->
    // spacenavd: x 100, y (up) -300, z (towards the user) 20.
    auto r = report(1, {100, 20, 300});
    HidEvents e = parseHidReport(r.data(), r.size(), s);
    FV_CHECK(e.motion && e.buttons.empty());
    FV_CHECK((s.axes == Axes{100, -300, 20, 0, 0, 0}));
    // Rotation keeps the translation.
    r = report(2, {-5, 6, -350});
    e = parseHidReport(r.data(), r.size(), s);
    FV_CHECK(e.motion && (s.axes == Axes{100, -300, 20, -5, 350, 6}));
    // Too short: ignored.
    std::uint8_t shortReport[3] = {1, 0, 0};
    FV_CHECK(!parseHidReport(shortReport, 3, s).motion && s.axes[TX] == 100);
}

void testCombinedReport() {
    // Newer devices: six axes in report 1.
    HidState s;
    auto r = report(1, {1, 2, 3, 4, 5, 6});
    FV_CHECK(r.size() == 13);
    parseHidReport(r.data(), r.size(), s);
    FV_CHECK((s.axes == Axes{1, -3, 2, 4, -6, 5}));
}

void testButtons() {
    HidState s;
    std::uint8_t press[] = {3, 0x01, 0x00};
    HidEvents e = parseHidReport(press, sizeof press, s);
    FV_CHECK(e.buttons.size() == 1 && e.buttons[0] == std::make_pair(0, true));
    std::uint8_t both[] = {3, 0x03, 0x00};
    e = parseHidReport(both, sizeof both, s);
    FV_CHECK(e.buttons.size() == 1 && e.buttons[0] == std::make_pair(1, true));
    std::uint8_t none[] = {3, 0x00, 0x00};
    e = parseHidReport(none, sizeof none, s);
    FV_CHECK(e.buttons.size() == 2 && e.buttons[0] == std::make_pair(0, false) && e.buttons[1] == std::make_pair(1, false));
    // Button 9 (second byte).
    std::uint8_t high[] = {3, 0x00, 0x02};
    e = parseHidReport(high, sizeof high, s);
    FV_CHECK(e.buttons.size() == 1 && e.buttons[0] == std::make_pair(9, true));
    // Unknown report id.
    std::uint8_t other[] = {0x17, 1, 2, 3};
    e = parseHidReport(other, sizeof other, s);
    FV_CHECK(!e.motion && e.buttons.empty());
}

} // namespace

int main() {
    fv::test::run("separate reports", testSeparateReports);
    fv::test::run("combined report", testCombinedReport);
    fv::test::run("buttons", testButtons);
    return fv::test::report();
}
