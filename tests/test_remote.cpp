// Remote API: array codec, connection files, target store and the ZeroMQ
// server end to end through RemoteClient.

#include "testing.h"

#include "fv/core/remote/ArrayCodec.h"
#include "fv/core/remote/ConnectionFile.h"
#include "fv/core/remote/RemoteClient.h"
#include "fv/core/remote/RemoteServer.h"
#include "fv/core/remote/RemoteTileSource.h"
#include "fv/core/remote/TargetStore.h"
#include "fv/core/ColorMapFile.h"
#include "fv/core/ColorMapLibrary.h"
#include "fv/core/Wcs.h"

#include <hdf5.h>
#include <zmq.hpp>
#include <zmq_addon.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace fv;
using namespace fv::remote;
namespace fs = std::filesystem;

namespace {

fs::path tempDir(const std::string& tag) {
    std::random_device rd;
    fs::path d = fs::temp_directory_path() / ("fvoyager-remote-test-" + tag + "-" + std::to_string(rd()));
    fs::create_directories(d);
    return d;
}

template <typename T>
std::vector<std::byte> bytesOf(const std::vector<T>& v) {
    std::vector<std::byte> out(v.size() * sizeof(T));
    std::memcpy(out.data(), v.data(), out.size());
    return out;
}

std::string nativeOrder() { return std::endian::native == std::endian::little ? "<" : ">"; }
std::string foreignOrder() { return std::endian::native == std::endian::little ? ">" : "<"; }

double at(const dip::Image& img, dip::uint x, dip::uint y) { return img.At(x, y).As<double>(); }

// 3 rows x 4 columns, value = 10*row + column (numpy C order).
std::vector<std::uint16_t> rampU16() {
    std::vector<std::uint16_t> v;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c) v.push_back(static_cast<std::uint16_t>(10 * r + c));
    return v;
}

// --- codec ----------------------------------------------------------------------

void testTypestr() {
    FV_CHECK(dataTypeFromTypestr("<u2") == dip::DT_UINT16);
    FV_CHECK(dataTypeFromTypestr(">f4") == dip::DT_SFLOAT);
    FV_CHECK(dataTypeFromTypestr("|b1") == dip::DT_BIN);
    FV_CHECK(dataTypeFromTypestr("<c16") == dip::DT_DCOMPLEX);
    FV_CHECK(dataTypeFromTypestr("<i8") == dip::DT_SINT64);
    FV_CHECK_THROWS(dataTypeFromTypestr("<f2"), ArrayError);
    FV_CHECK_THROWS(dataTypeFromTypestr("<U4"), ArrayError);
    FV_CHECK_THROWS(dataTypeFromTypestr("x"), ArrayError);
    FV_CHECK_THROWS(dataTypeFromTypestr("<u2x"), ArrayError);
    FV_CHECK(typestrFromDataType(dip::DT_UINT8) == "|u1");
    FV_CHECK(typestrFromDataType(dip::DT_DFLOAT) == nativeOrder() + "f8");
    FV_CHECK(typestrFromDataType(dip::DT_SCOMPLEX) == nativeOrder() + "c8");
    FV_CHECK(typestrFromDataType(dip::DT_BIN) == "|b1");
}

void testDecodeContiguousSharesBuffer() {
    auto buffer = std::make_shared<std::vector<std::uint16_t>>(rampU16());
    ArraySpec spec{nativeOrder() + "u2", {3, 4}, {}, Origin::Lower};
    dip::Image img = decodeArray(spec, buffer, buffer->data(), buffer->size() * 2);
    FV_CHECK(img.Sizes() == dip::UnsignedArray({4, 3}));   // {columns, rows}
    FV_CHECK(img.DataType() == dip::DT_UINT16);
    FV_CHECK(img.HasNormalStrides());
    FV_CHECK(img.Origin() == buffer->data());               // zero-copy
    FV_CHECK_NEAR(at(img, 0, 0), 0, 0);
    FV_CHECK_NEAR(at(img, 3, 0), 3, 0);
    FV_CHECK_NEAR(at(img, 1, 2), 21, 0);                     // row 2 is y = 2 (origin lower)

    // The copying overload never aliases.
    dip::Image copy = decodeArray(spec, buffer->data(), buffer->size() * 2);
    FV_CHECK(copy.Origin() != buffer->data());
    FV_CHECK_NEAR(at(copy, 1, 2), 21, 0);
}

void testDecodeOriginUpper() {
    auto v = rampU16();
    ArraySpec spec{nativeOrder() + "u2", {3, 4}, {}, Origin::Upper};
    dip::Image img = decodeArray(spec, v.data(), v.size() * 2);
    FV_CHECK(img.HasNormalStrides());
    FV_CHECK_NEAR(at(img, 0, 0), 20, 0);   // numpy row 2 (bottom) is y = 0
    FV_CHECK_NEAR(at(img, 3, 2), 3, 0);
}

void testDecodeByteSwapped() {
    std::vector<float> v{1.5F, -2.0F, 3.25F, 1e10F};
    auto bytes = bytesOf(v);
    for (std::size_t i = 0; i < bytes.size(); i += 4) std::reverse(bytes.begin() + i, bytes.begin() + i + 4);
    ArraySpec spec{foreignOrder() + "f4", {2, 2}, {}, Origin::Lower};
    dip::Image img = decodeArray(spec, bytes.data(), bytes.size());
    FV_CHECK_NEAR(at(img, 0, 0), 1.5, 0);
    FV_CHECK_NEAR(at(img, 1, 0), -2.0, 0);
    FV_CHECK_NEAR(at(img, 0, 1), 3.25, 0);
    FV_CHECK_NEAR(at(img, 1, 1), 1e10, 1e3);

    // Complex: each component swapped separately.
    std::vector<float> c{1.0F, 2.0F, -3.0F, 4.0F};
    auto cb = bytesOf(c);
    for (std::size_t i = 0; i < cb.size(); i += 4) std::reverse(cb.begin() + i, cb.begin() + i + 4);
    dip::Image ci = decodeArray({foreignOrder() + "c8", {1, 2}, {}, Origin::Lower}, cb.data(), cb.size());
    FV_CHECK(ci.DataType() == dip::DT_SCOMPLEX);
    const auto z = ci.At(1, 0).As<dip::dcomplex>();
    FV_CHECK_NEAR(z.real(), -3.0, 0);
    FV_CHECK_NEAR(z.imag(), 4.0, 0);
}

void testDecodeStrided() {
    auto v = rampU16();   // C order 3x4
    // Fortran-ordered 4x3 view of the same memory: shape (4, 3), strides (2, 8).
    dip::Image f = decodeArray({nativeOrder() + "u2", {4, 3}, {2, 8}, Origin::Lower}, v.data(), v.size() * 2);
    FV_CHECK(f.Sizes() == dip::UnsignedArray({3, 4}));
    FV_CHECK(f.HasNormalStrides());
    FV_CHECK_NEAR(at(f, 2, 1), 21, 0);   // f[1, 2] == c[2, 1]

    // Every other column, rows reversed (negative stride): shape (3, 2).
    dip::Image s = decodeArray({nativeOrder() + "u2", {3, 2}, {-8, 4}, Origin::Lower}, v.data(), v.size() * 2);
    FV_CHECK(s.Sizes() == dip::UnsignedArray({2, 3}));
    FV_CHECK_NEAR(at(s, 0, 0), 20, 0);
    FV_CHECK_NEAR(at(s, 1, 0), 22, 0);
    FV_CHECK_NEAR(at(s, 1, 2), 2, 0);

    // Misaligned buffer is copied, not read in place.
    std::vector<std::byte> raw(1 + 12 * 2);
    std::memcpy(raw.data() + 1, v.data(), 24);
    auto owner = std::make_shared<int>(0);
    dip::Image m = decodeArray({nativeOrder() + "u2", {3, 4}, {}, Origin::Lower}, owner, raw.data() + 1, 24);
    FV_CHECK_NEAR(at(m, 1, 2), 21, 0);
}

void testDecodeErrors() {
    auto v = rampU16();
    const std::string u2 = nativeOrder() + "u2";
    FV_CHECK_THROWS(decodeArray({u2, {3, 4}, {}, Origin::Lower}, v.data(), 23), ArrayError);
    FV_CHECK_THROWS(decodeArray({u2, {}, {}, Origin::Lower}, v.data(), 24), ArrayError);
    FV_CHECK_THROWS(decodeArray({u2, {3, 0}, {}, Origin::Lower}, v.data(), 24), ArrayError);
    FV_CHECK_THROWS(decodeArray({u2, {3, 4}, {8}, Origin::Lower}, v.data(), 24), ArrayError);
    FV_CHECK_THROWS(decodeArray({u2, {3, 4}, {8, 3}, Origin::Lower}, v.data(), 24), ArrayError);
    FV_CHECK_THROWS(decodeArray({u2, {1ULL << 40, 1ULL << 40}, {}, Origin::Lower}, v.data(), 24), ArrayError);
    FV_CHECK_THROWS(decodeArray({u2, {2, 2, 2, 2, 2, 2, 2, 2, 2}, {}, Origin::Lower}, v.data(), 24), ArrayError);
}

void testEncode() {
    auto v = rampU16();
    dip::Image img = decodeArray({nativeOrder() + "u2", {3, 4}, {}, Origin::Lower}, v.data(), 24);
    EncodedArray e = encodeArray(img);
    FV_CHECK(e.spec.dtype == nativeOrder() + "u2");
    FV_CHECK(e.spec.shape == std::vector<std::uint64_t>({3, 4}));
    FV_CHECK(e.spec.strides.empty());
    FV_CHECK(e.byteSize() == 24);
    FV_CHECK(e.data() == img.Origin());   // shares
    FV_CHECK(std::memcmp(e.data(), v.data(), 24) == 0);

    EncodedArray up = encodeArray(img, Origin::Upper);
    const auto* p = static_cast<const std::uint16_t*>(up.data());
    FV_CHECK(p[0] == 20 && p[11] == 3);

    // Non-normal strides (a mirrored view) are made contiguous.
    dip::Image view = img;
    view.Mirror({true, false});
    EncodedArray m = encodeArray(view);
    const auto* q = static_cast<const std::uint16_t*>(m.data());
    FV_CHECK(q[0] == 3 && q[3] == 0);

    FV_CHECK_THROWS(encodeArray(dip::Image{}), ArrayError);
    FV_CHECK_THROWS(encodeArray(dip::Image({4, 4}, 3, dip::DT_UINT8)), ArrayError);
}

// --- connection files ---------------------------------------------------------------

void testConnectionJson() {
    ConnectionInfo info;
    info.name = "fv \"quoted\"\\";
    info.commandPort = 5001;
    info.dataPort = 5002;
    info.eventPort = 5003;
    info.key = "abc";
    info.pid = 1234;
    info.server = "FVoyager 0.1.0";
    info.started = 1734300000.25;
    auto back = connectionFromJson(connectionToJson(info));
    FV_CHECK(back.has_value());
    if (back) {
        FV_CHECK(back->name == info.name);
        FV_CHECK(back->commandPort == 5001 && back->dataPort == 5002 && back->eventPort == 5003);
        FV_CHECK(back->key == "abc" && back->pid == 1234 && back->server == info.server);
        FV_CHECK_NEAR(back->started, info.started, 1e-6);
        FV_CHECK(back->host == "127.0.0.1" && back->transport == "tcp");
        FV_CHECK(back->window);
        FV_CHECK(back->protocolVersion == kProtocolVersion);
    }
    info.window = false;
    back = connectionFromJson(connectionToJson(info));
    FV_CHECK(back && !back->window);
    FV_CHECK(!connectionFromJson("").has_value());
    FV_CHECK(!connectionFromJson("{\"name\": \"x\"}").has_value());
    FV_CHECK(!connectionFromJson("{\"name\": \"x\",}").has_value());
    FV_CHECK(!connectionFromJson(connectionToJson(info) + "x").has_value());

    FV_CHECK(validViewerName("fvoyager-2"));
    FV_CHECK(validViewerName("lab_viewer.1"));
    FV_CHECK(!validViewerName(""));
    FV_CHECK(!validViewerName("a/b"));
    FV_CHECK(!validViewerName(".."));
    FV_CHECK(!validViewerName(std::string(65, 'a')));
    FV_CHECK(generateKey().size() == 64);
    FV_CHECK(generateKey() != generateKey());
    FV_CHECK(processAlive(currentProcessId()));
}

void testConnectionFiles() {
    const fs::path dir = tempDir("conn");
    ConnectionInfo base;
    base.commandPort = 1;
    base.dataPort = 2;
    base.eventPort = 3;

    ConnectionFile a = ConnectionFile::publish(dir, base);
    FV_CHECK(a.info().name == "fvoyager");
    FV_CHECK(a.info().key.size() == 64);
    FV_CHECK(a.info().pid == currentProcessId());
    FV_CHECK(fs::exists(a.path()));
#ifndef _WIN32
    const auto perms = fs::status(a.path()).permissions();
    FV_CHECK((perms & (fs::perms::group_all | fs::perms::others_all)) == fs::perms::none);
#endif

    ConnectionFile b = ConnectionFile::publish(dir, base);
    FV_CHECK(b.info().name == "fvoyager-2");

    ConnectionInfo named = base;
    named.name = "fvoyager";
    FV_CHECK_THROWS(ConnectionFile::publish(dir, named), std::runtime_error);
    named.name = "bad/name";
    FV_CHECK_THROWS(ConnectionFile::publish(dir, named), std::runtime_error);

    // A stale file (dead pid) is replaced; garbage is cleaned up by listViewers.
    ConnectionInfo dead = base;
    dead.name = "old";
    dead.key = "k";
    dead.pid = 0x7ffffff0;
    {
        std::ofstream(connectionFilePath(dir, "old")) << connectionToJson(dead);
        std::ofstream(connectionFilePath(dir, "junk")) << "not json";
    }
    named.name = "old";
    ConnectionFile c = ConnectionFile::publish(dir, named);
    FV_CHECK(c.info().name == "old" && c.info().pid == currentProcessId());

    auto viewers = listViewers(dir);
    FV_CHECK(viewers.size() == 3);
    if (viewers.size() == 3) FV_CHECK(viewers[0].name == "old");   // most recent first
    FV_CHECK(!fs::exists(connectionFilePath(dir, "junk")));

    const fs::path aPath = a.path();
    { ConnectionFile moved = std::move(a); }
    FV_CHECK(!fs::exists(aPath));
    FV_CHECK(listViewers(dir).size() == 2);

    // The freed default name is reused.
    ConnectionFile d = ConnectionFile::publish(dir, base);
    FV_CHECK(d.info().name == "fvoyager");

    b.remove();
    c.remove();
    d.remove();
    FV_CHECK(listViewers(dir).empty());
    fs::remove_all(dir);
}

// --- target store ---------------------------------------------------------------------

dip::Image filled(dip::uint w, dip::uint h, double value, dip::DataType type = dip::DT_SFLOAT) {
    dip::Image img({w, h}, 1, type);
    img.Fill(value);
    return img;
}

LayerData layer(std::string name, dip::Image img, Metadata md = {}) {
    LayerData l;
    l.name = std::move(name);
    l.image = std::move(img);
    l.metadata = std::move(md);
    return l;
}

// A headless server is chosen by name, or when no viewer runs.
void testFindViewer() {
    const fs::path dir = tempDir("find");
    TargetStore store;
    ServerOptions options;
    options.runtimeDir = dir;
    options.window = false;
    options.name = "lab";
    RemoteServer older(store, {}, options);
    FV_CHECK(RemoteClient::findViewer(dir) && RemoteClient::findViewer(dir)->name == "lab");
    {
        options.window = true;
        options.name = "viewer";
        RemoteServer viewer(store, {}, options);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        options.window = false;
        options.name = "newest";
        RemoteServer newest(store, {}, options);
        FV_CHECK(listViewers(dir).front().name == "newest");
        FV_CHECK(RemoteClient::findViewer(dir)->name == "viewer");
        FV_CHECK(RemoteClient::findViewer(dir, "lab")->name == "lab");
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
}

void testBuildFrame() {
    ShowCommand single{"dark", {layer("", filled(8, 6, 1))}, "", false, false};
    Frame f = TargetStore::buildFrame(single);
    FV_CHECK(f.layers().size() == 1);
    FV_CHECK(f.layers()[0].name == "dark");
    FV_CHECK(f.layers()[0].toFrame == Affine2D{});
    FV_CHECK(f.layoutName() == "single");

    ShowCommand three{"m", {layer("a", filled(8, 6, 1)), layer("b", filled(8, 6, 2)), layer("c", filled(8, 6, 3))},
                      "", false, false};
    f = TargetStore::buildFrame(three);
    FV_CHECK(f.layoutName() == "grid");
    FV_CHECK(!(f.layers()[0].toFrame == f.layers()[1].toFrame));

    Metadata m0, m1;
    m0.append({"DETSEC", "[1:8,1:6]", ""});
    m1.append({"DETSEC", "[16:9,1:6]", ""});
    ShowCommand det{"d", {layer("A", filled(8, 6, 1), m0), layer("B", filled(8, 6, 2), m1)}, "", false, false};
    f = TargetStore::buildFrame(det);
    FV_CHECK(f.layoutName() == "DETSEC");
    FV_CHECK_NEAR(f.layers()[1].toFrame.a, -1.0, 0);

    det.layout = "grid";
    FV_CHECK(TargetStore::buildFrame(det).layoutName() == "grid");
    three.layout = "detsec";
    FV_CHECK_THROWS(TargetStore::buildFrame(three), RemoteError);
    three.layout = "spiral";
    FV_CHECK_THROWS(TargetStore::buildFrame(three), RemoteError);

    ShowCommand expl{"e", {layer("a", filled(4, 4, 1)), layer("b", filled(4, 4, 1))}, "", false, false};
    expl.layers[1].toFrame = Affine2D::translation(10, 0);
    expl.layers[1].crop = PixelRect{0, 1, 0, 3};
    expl.layers[1].scan = ScanOrder{true, false, false};
    expl.layers[1].ccd = CcdSections{2, 0, 2, 4};
    f = TargetStore::buildFrame(expl);
    FV_CHECK(f.layoutName() == "explicit");
    FV_CHECK(f.layers()[0].toFrame == Affine2D{});
    FV_CHECK_NEAR(f.layers()[1].toFrame.tx, 10, 0);
    FV_CHECK(f.layers()[1].crop.has_value());
    FV_CHECK(f.layers()[1].scan == expl.layers[1].scan && f.layers()[1].ccd == expl.layers[1].ccd);
    FV_CHECK(!f.layers()[0].scan && !f.layers()[0].ccd);

    expl.layers[1].toFrame = Affine2D{0, 0, 0, 0, 0, 0};
    FV_CHECK_THROWS(TargetStore::buildFrame(expl), RemoteError);

    ShowCommand oneD{"x", {layer("a", dip::Image({5}, 1, dip::DT_UINT8))}, "", false, false};
    FV_CHECK_THROWS(TargetStore::buildFrame(oneD), RemoteError);
}

void testTargetStore() {
    TargetStore store;
    std::vector<std::pair<std::string, TargetEvent>> events;
    std::vector<std::string> regionEvents;
    store.setListener([&](const std::string& t, TargetEvent e) { events.emplace_back(t, e); });
    store.setRegionsListener([&](const std::string& t) { regionEvents.push_back(t); });

    FV_CHECK_THROWS(store.regions(""), RemoteError);   // nothing displayed

    Metadata md;
    md.append({"DATASEC", "[2:7,1:6]", ""});
    store.show({"dark", {layer("", filled(8, 6, 1), md)}, "", false, false});
    FV_CHECK(events.size() == 2);
    FV_CHECK(events[0] == std::make_pair(std::string("dark"), TargetEvent::Added));
    FV_CHECK(events[1] == std::make_pair(std::string("dark"), TargetEvent::Displayed));
    FV_CHECK(store.displayed() == "dark");

    store.setDisplay({"", 0.0, 10.0, "", "asinh", "viridis"});
    const Target* t = store.find("dark");
    FV_CHECK(t && t->display.levels && t->display.levels->high == 10.0);
    FV_CHECK(t && t->display.stretch == Stretch::Asinh && t->display.colormap == "viridis");
    FV_CHECK(store.find("dark") && !TargetDisplay{}.stretch && TargetDisplay{}.colormap.empty());
    {   // the colour map's contrast and bias: each alone keeps the other
        DisplayCommand cb;
        cb.colorContrast = 2.5;
        cb.colorBias = 0.3;
        store.setDisplay(cb);
        DisplayCommand b;
        b.colorBias = 0.7;
        store.setDisplay(b);
        const TargetDisplay& d = store.find("dark")->display;
        FV_CHECK(d.colorContrast == 2.5 && d.colorBias == 0.7 && d.stretch == Stretch::Asinh);
        for (double bad : {0.0, -1.0, std::numeric_limits<double>::infinity(),
                           std::numeric_limits<double>::quiet_NaN()}) {
            DisplayCommand c;
            c.colorContrast = bad;
            FV_CHECK_THROWS(store.setDisplay(c), RemoteError);
        }
        DisplayCommand nanBias;
        nanBias.colorBias = std::numeric_limits<double>::quiet_NaN();
        FV_CHECK_THROWS(store.setDisplay(nanBias), RemoteError);
        FV_CHECK(store.find("dark")->display.colorContrast == 2.5);   // refused: unchanged
    }
    store.setDisplay({"", std::nullopt, std::nullopt, "", "", "grey_r"});   // reversed preset
    FV_CHECK(store.find("dark")->display.colormap == "grey_r");
    FV_CHECK_THROWS(store.setDisplay({"", std::nullopt, std::nullopt, "", "", "grey_x"}), RemoteError);
    FV_CHECK_THROWS(store.setDisplay({"", 1.0, std::nullopt, "", "", ""}), RemoteError);
    FV_CHECK_THROWS(store.setDisplay({"", 5.0, 1.0, "", "", ""}), RemoteError);
    FV_CHECK_THROWS(store.setDisplay({"", std::nullopt, std::nullopt, "", "cubic", ""}), RemoteError);
    FV_CHECK_THROWS(store.setDisplay({"", std::nullopt, std::nullopt, "", "", "rainbow"}), RemoteError);
    FV_CHECK_THROWS(store.setDisplay({"nope", std::nullopt, std::nullopt, "", "", ""}), RemoteError);

    // Auto levels: a method with its parameters, defaults for unset ones.
    FV_CHECK(!store.find("dark")->display.autoLevels);
    DisplayCommand zs{.autoLevels = "zscale"};
    zs.contrast = 0.5;
    store.setDisplay(zs);
    t = store.find("dark");
    FV_CHECK(t->display.autoLevels && t->display.autoLevels->mode == AutoLevelMode::ZScale);
    FV_CHECK(t->display.autoLevels->contrast == 0.5 && !t->display.levels);
    DisplayCommand pc{.autoLevels = "percentile"};
    pc.lowPercent = 1.0;
    store.setDisplay(pc);
    t = store.find("dark");
    FV_CHECK(t->display.autoLevels->mode == AutoLevelMode::Percentile);
    FV_CHECK(t->display.autoLevels->lowPercent == 1.0 && t->display.autoLevels->highPercent == 99.5);
    FV_CHECK(t->display.autoLevels->contrast == 0.25);   // not carried over
    store.setDisplay({.autoLevels = "sigma"});
    FV_CHECK(store.find("dark")->display.autoLevels->sigma == 3.0);
    store.setDisplay({"", 0.0, 10.0, "", "", ""});   // manual levels end auto levels
    FV_CHECK(!store.find("dark")->display.autoLevels && store.find("dark")->display.levels);
    auto bad = [&](DisplayCommand c) { FV_CHECK_THROWS(store.setDisplay(c), RemoteError); };
    DisplayCommand c1;   // a parameter without a method
    c1.sigma = 2.0;
    bad(c1);
    DisplayCommand c2{.autoLevels = "percentile"};   // a parameter of another method
    c2.contrast = 0.3;
    bad(c2);
    DisplayCommand c3{.autoLevels = "percentile"};
    c3.lowPercent = 60.0;
    c3.highPercent = 40.0;
    bad(c3);
    DisplayCommand c4{.autoLevels = "sigma"};
    c4.sigma = 0.0;
    bad(c4);
    bad({.autoLevels = "median"});
    FV_CHECK(store.find("dark")->display.levels);   // refused commands change nothing
    // From an ROI of the target: it must exist, and goes with auto_levels.
    const std::size_t regionEventsBefore = regionEvents.size();
    store.setRoi("dark", Region::pixelRect("box", 1, 3, 1, 3));
    store.setDisplay({.autoLevels = "minmax", .levelsRoi = "box"});
    FV_CHECK(store.find("dark")->display.levelsRoi == "box" && store.find("dark")->display.autoLevels);
    store.setDisplay({.autoLevels = "minmax"});   // a new request without it: the whole image
    FV_CHECK(store.find("dark")->display.levelsRoi.empty());
    bad({.levelsRoi = "box"});
    bad({.autoLevels = "minmax", .levelsRoi = "nope"});
    // Put things back for what follows: manual levels, no ROI, its events.
    store.removeRoi("dark", "box");
    regionEvents.resize(regionEventsBefore);
    store.setDisplay({"", 0.0, 10.0, "", "", ""});

    // Update in place keeps display settings unless asked.
    events.clear();
    store.show({"dark", {layer("", filled(8, 6, 2), md)}, "", false, false});
    FV_CHECK(events.size() == 1 && events[0].second == TargetEvent::Updated);
    t = store.find("dark");
    FV_CHECK(t && t->display.levels.has_value());
    FV_CHECK_NEAR(t->frame.layers()[0].document->image().At(0, 0).As<double>(), 2, 0);
    store.show({"dark", {layer("", filled(8, 6, 3), md)}, "", false, true});
    FV_CHECK(!store.find("dark")->display.levels.has_value());

    auto regions = store.regions("dark");
    FV_CHECK(std::any_of(regions.begin(), regions.end(), [](const Region& r) { return r.name == "DATASEC"; }));

    Region box = Region::pixelRect("box", 1, 2, 1, 2);
    store.addRegions({"dark", {box}, false});
    store.addRegions({"", {box}, false});
    FV_CHECK(store.find("dark")->remoteRegions.size() == 2);
    FV_CHECK(store.find("dark")->remoteRegions[0].source == "remote");
    store.addRegions({"", {box}, true});
    FV_CHECK(store.find("dark")->remoteRegions.size() == 1);
    FV_CHECK(regionEvents.size() == 3);

    auto data = store.data("dark", "");
    FV_CHECK(data.size() == 1 && data[0].name == "dark" && data[0].toFrame.has_value());
    FV_CHECK_THROWS(store.data("dark", "other"), RemoteError);

    store.show({"flat", {layer("", filled(4, 4, 1))}, "", false, false});
    FV_CHECK(store.displayed() == "flat");
    auto list = store.targets();
    FV_CHECK(list.size() == 2 && !list[0].displayed && list[1].displayed);

    events.clear();
    store.closeTarget("flat");
    FV_CHECK(store.all().size() == 1);
    FV_CHECK(store.displayed() == "dark");
    FV_CHECK(events.size() == 2 && events[0].second == TargetEvent::Removed && events[1].second == TargetEvent::Displayed);
    FV_CHECK_THROWS(store.closeTarget("flat"), RemoteError);

    // display = false adds a target without putting it on screen.
    remote::ShowCommand quiet{"quiet", {layer("", filled(2, 2, 1))}, "", false, false};
    quiet.display = false;
    store.show(quiet);
    FV_CHECK(store.find("quiet") != nullptr);
    FV_CHECK(store.displayed() == "dark");
}

// --- server end to end -------------------------------------------------------------------

// Tasks queued for the "host thread", run when the test says so.
struct ManualDispatcher {
    std::mutex mutex;
    std::deque<std::function<void()>> tasks;

    Dispatcher dispatcher() {
        return [this](std::function<void()> task) {
            std::lock_guard lock(mutex);
            tasks.push_back(std::move(task));
        };
    }
    std::size_t pending() {
        std::lock_guard lock(mutex);
        return tasks.size();
    }
    std::size_t runAll() {
        std::size_t n = 0;
        for (;;) {
            std::function<void()> task;
            {
                std::lock_guard lock(mutex);
                if (tasks.empty()) return n;
                task = std::move(tasks.front());
                tasks.pop_front();
            }
            task();
            ++n;
        }
    }
};

dip::Image ramp(dip::uint w, dip::uint h, float offset) {
    dip::Image img({w, h}, 1, dip::DT_SFLOAT);
    auto* p = static_cast<float*>(img.Origin());
    for (dip::uint i = 0; i < w * h; ++i) p[i] = offset + static_cast<float>(i);
    return img;
}

template <typename Fn>
RemoteError::Code errorCode(Fn fn) {
    try {
        fn();
    } catch (const RemoteError& e) {
        return e.code();
    }
    return static_cast<RemoteError::Code>(-1);
}

// A protobuf Request{key, hello{}} encoded by hand: the test binary must not
// link the generated code a second time (see src/core/remote/ProtoConvert.h).
std::string rawHello(const std::string& key) {
    std::string out;
    out += '\x0a';                                   // field 1 (key), length-delimited
    out += static_cast<char>(key.size());            // < 128
    out += key;
    out += '\x52';                                   // field 10 (hello), length-delimited
    out += '\x00';
    return out;
}

void testServer() {
    const fs::path dir = tempDir("server");
    TargetStore store;
    ServerOptions options;
    options.runtimeDir = dir;
    options.serverName = "FVoyager test";

    // Host tasks run on the server thread, under a lock the test shares.
    std::mutex hostMutex;
    Dispatcher locked = [&](std::function<void()> task) {
        std::lock_guard lock(hostMutex);
        task();
    };
    auto withStore = [&](auto fn) {
        std::lock_guard lock(hostMutex);
        return fn();
    };
    RemoteServer server(store, locked, options);
    withStore([&] {
        store.setListener([&](const std::string& t, TargetEvent e) { server.notifyTarget(t, e); });
        store.setRegionsListener([&](const std::string& t) { server.notifyRegions(t); });
        return 0;
    });
    auto has = [&](const char* name) { return withStore([&] { return store.find(name) != nullptr; }); };

    const ConnectionInfo& info = server.connection();
    FV_CHECK(info.name == "fvoyager");
    FV_CHECK(info.commandPort > 0 && info.dataPort > 0 && info.eventPort > 0);
    FV_CHECK(fs::exists(server.connectionFilePath()));

    auto found = RemoteClient::findViewer(dir);
    FV_CHECK(found && found->commandPort == info.commandPort && found->key == info.key);
    FV_CHECK(!RemoteClient::findViewer(dir, "other"));
    RemoteClient client(*found, std::chrono::milliseconds(5000));

    HelloInfo hello = client.hello();
    FV_CHECK(hello.viewerName == "fvoyager" && hello.server == "FVoyager test");
    FV_CHECK(hello.protocolVersion == kProtocolVersion);

    ConnectionInfo wrongKey = info;
    wrongKey.key = "wrong";
    RemoteClient intruder(wrongKey, std::chrono::milliseconds(5000));
    FV_CHECK(errorCode([&] { intruder.hello(); }) == RemoteError::Code::Unauthorized);
    FV_CHECK(errorCode([&] { intruder.targets(); }) == RemoteError::Code::Unauthorized);

    client.subscribe();
    std::this_thread::sleep_for(std::chrono::milliseconds(200));   // let SUB connect (slow joiner)

    // Show two layers (grid), then read everything back.
    ShowCommand show;
    show.target = "mosaic";
    show.layers.push_back(layer("A", ramp(6, 4, 0)));
    show.layers.push_back(layer("B", ramp(6, 4, 100)));
    show.layers[1].metadata.append({"GAIN", "1.5", "e-/ADU"});
    client.show(show);
    auto ev = client.nextEvent(std::chrono::milliseconds(2000));
    FV_CHECK(ev && ev->kind == RemoteEvent::Kind::Target && ev->target == "mosaic" &&
             ev->targetEvent == TargetEvent::Added);
    ev = client.nextEvent(std::chrono::milliseconds(2000));
    FV_CHECK(ev && ev->targetEvent == TargetEvent::Displayed);

    auto targets = client.targets();
    FV_CHECK(targets.size() == 1);
    if (targets.size() == 1) {
        FV_CHECK(targets[0].name == "mosaic" && targets[0].layers.size() == 2);
        FV_CHECK(targets[0].layout == "grid" && targets[0].displayed && targets[0].source == "remote");
    }

    auto data = client.data("mosaic", "B");
    FV_CHECK(data.size() == 1);
    if (data.size() == 1) {
        FV_CHECK(data[0].name == "B");
        FV_CHECK(data[0].image.Sizes() == dip::UnsignedArray({6, 4}));
        FV_CHECK(data[0].image.DataType() == dip::DT_SFLOAT);
        FV_CHECK_NEAR(at(data[0].image, 5, 3), 123, 0);
        FV_CHECK(data[0].toFrame.has_value());
        FV_CHECK(data[0].metadata.value("GAIN") == std::optional<std::string>("1.5"));
    }
    FV_CHECK(client.data().size() == 2);   // displayed target, all layers

    // Errors come back as RemoteError with the server's code.
    FV_CHECK(errorCode([&] { client.data("mosaic", "C"); }) == RemoteError::Code::NotFound);
    FV_CHECK(errorCode([&] { client.data("nope"); }) == RemoteError::Code::NotFound);
    FV_CHECK(errorCode([&] { client.setDisplay({"", std::nullopt, std::nullopt, "", "cubic", ""}); }) ==
             RemoteError::Code::BadRequest);
    client.setDisplay({"", 1.0, 50.0, "", "log", "viridis"});
    FV_CHECK(withStore([&] { return store.find("mosaic")->display.stretch == Stretch::Log; }));
    ev = client.nextEvent(std::chrono::milliseconds(2000));
    FV_CHECK(ev && ev->targetEvent == TargetEvent::Updated);

    ShowCommand flat;
    flat.target = "flat";
    flat.layers.push_back(layer("", dip::Image({5}, 1, dip::DT_UINT8)));
    FV_CHECK(errorCode([&] { client.show(flat); }) == RemoteError::Code::BadRequest);
    FV_CHECK(errorCode([&] { client.show(ShowCommand{}); }) == RemoteError::Code::BadRequest);

    // Regions: add one, read it back, get an event.
    Region box;
    box.name = "star";
    box.xMin = 1;
    box.xMax = 3;
    box.yMin = 0;
    box.yMax = 2;
    box.style.color = Rgba{255, 0, 0, 255};
    client.addRegions({"", {box}, false});
    ev = client.nextEvent(std::chrono::milliseconds(2000));
    FV_CHECK(ev && ev->kind == RemoteEvent::Kind::Regions && ev->target == "mosaic");
    auto regions = client.regions();
    FV_CHECK(regions.size() == 1);
    if (regions.size() == 1) {
        FV_CHECK(regions[0].name == "star" && regions[0].source == "remote");
        FV_CHECK(regions[0].xMin == 1 && regions[0].xMax == 3);
        FV_CHECK(regions[0].style.color == (Rgba{255, 0, 0, 255}));
    }

    // ROIs over the wire: create (auto name, snapped), stats, cut-out, remove.
    Region roi;
    roi.xMin = -0.4;
    roi.xMax = 1.4;
    roi.yMin = -0.5;
    roi.yMax = 0.5;
    roi.style.line = LineStyle::Dotted;   // the style travels too
    roi.style.lineWidth = 3.0;
    roi.style.fill = Rgba{10, 20, 30, 64};
    const Region stored = client.setRoi("", roi);
    FV_CHECK(stored.name == "roi1" && stored.source == "roi" && stored.xMin == -0.5 && stored.xMax == 1.5);
    FV_CHECK(stored.style.line == LineStyle::Dotted && stored.style.lineWidth == 3.0 &&
             stored.style.fill == (Rgba{10, 20, 30, 64}));
    ev = client.nextEvent(std::chrono::milliseconds(2000));
    FV_CHECK(ev && ev->kind == RemoteEvent::Kind::Regions && ev->target == "mosaic");
    regions = client.regions("mosaic");
    FV_CHECK(regions.size() == 2 && regions[1].name == "roi1");
    const RoiStats rs = client.roiStats("", "roi1");
    FV_CHECK(rs.pixels == 2 && rs.count == 2);
    FV_CHECK_NEAR(rs.mean, 0.5, 1e-12);
    auto cutout = client.roiData("mosaic", "roi1");
    FV_CHECK(cutout.size() == 1 && cutout[0].name == "A" && cutout[0].image.Sizes() == dip::UnsignedArray({2, 1}));
    FV_CHECK(errorCode([&] { client.roiStats("", "roi1", 5); }) == RemoteError::Code::BadRequest);
    FV_CHECK(errorCode([&] { client.roiData("", "nope"); }) == RemoteError::Code::NotFound);
    FV_CHECK(client.data("mosaic", "B", 0)[0].image.Sizes() == dip::UnsignedArray({6, 4}));
    FV_CHECK(errorCode([&] { client.data("mosaic", "B", 1); }) == RemoteError::Code::BadRequest);
    FV_CHECK(client.roiData("mosaic", "roi1", 0)[0].image.Sizes() == dip::UnsignedArray({2, 1}));
    {
        ViewCommand vc;
        vc.target = "mosaic";
        vc.centerX = 3.0;
        vc.zoom = 2.5;
        const ViewState vs = client.setView(vc);
        FV_CHECK(vs.target == "mosaic" && vs.centerX == 3.0 && vs.zoom == 2.5 && vs.planes == 1);
        FV_CHECK(client.view("mosaic").zoom == 2.5);
        vc.zoom = -1.0;
        FV_CHECK(errorCode([&] { client.setView(vc); }) == RemoteError::Code::BadRequest);
    }
    {
        // Plugin calls: unsupported without a handler, else JSON and named arrays both ways.
        FV_CHECK(errorCode([&] { client.callPlugin("x", "y"); }) == RemoteError::Code::Unsupported);
        withStore([&] {
            store.setPluginHandler([](const std::string& plugin, const std::string& method,
                                      const std::string& params) -> PluginResult {
                if (plugin != "p" || method != "m") throw RemoteError(RemoteError::Code::NotFound, "no such method");
                dip::Image a({3}, 1, dip::DT_DFLOAT);
                for (std::size_t i = 0; i < 3; ++i) static_cast<double*>(a.Origin())[i] = 1.5 * double(i);
                return {params, {LayerData{"a", a, {}, {}, {}}}};
            });
            return 0;
        });
        const PluginResult r = client.callPlugin("p", "m", R"({"k":1})");
        FV_CHECK(r.json == R"({"k":1})");
        FV_CHECK(r.arrays.size() == 1 && r.arrays[0].name == "a" && r.arrays[0].image.Sizes() == dip::UnsignedArray{3});
        FV_CHECK_NEAR(r.arrays[0].image.At(2).As<double>(), 3.0, 0);
        FV_CHECK(errorCode([&] { client.callPlugin("p", "other"); }) == RemoteError::Code::NotFound);
    }
    client.removeRoi("", "roi1");
    ev = client.nextEvent(std::chrono::milliseconds(2000));
    FV_CHECK(ev && ev->kind == RemoteEvent::Kind::Regions);
    FV_CHECK(withStore([&] { return store.find("mosaic")->rois.empty(); }));

    // Data socket: fire-and-forget.
    ShowCommand live;
    live.target = "live";
    live.layers.push_back(layer("", ramp(2, 2, 7)));
    client.stream(live);
    for (int i = 0; i < 100 && !has("live"); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    FV_CHECK(has("live"));
    client.closeTarget("live");
    FV_CHECK(!has("live"));

    // Protocol robustness: garbage gets an error reply (Reply.error, field 10).
    const std::string garbage = client.rawRequest("garbage");
    FV_CHECK(!garbage.empty() && garbage[0] == '\x52');
    // A REQ client (empty delimiter frame) gets a hello reply (Reply.hello, field 11).
    {
        zmq::context_t ctx;
        zmq::socket_t req(ctx, zmq::socket_type::req);
        req.set(zmq::sockopt::linger, 0);
        req.set(zmq::sockopt::rcvtimeo, 5000);
        req.connect("tcp://127.0.0.1:" + std::to_string(info.commandPort));
        req.send(zmq::buffer(rawHello(info.key)), zmq::send_flags::none);
        zmq::message_t m;
        FV_CHECK(req.recv(m).has_value());
        FV_CHECK(m.size() > 0 && static_cast<const char*>(m.data())[0] == '\x5a');
    }

    FV_CHECK(server.stats().requests >= 10);
    FV_CHECK(server.stats().rejected >= 3);
    fs::remove_all(dir);
}

// `fvoyager FILE...` handing its files to a running viewer.
void testOpenInWindow() {
    TargetStore store;
    ManualDispatcher host;
    ServerOptions options;
    options.publishConnectionFile = false;
    std::vector<std::vector<std::string>> opened;
    options.openInWindow = [&](const std::vector<std::string>& files) { opened.push_back(files); };
    {
        RemoteServer server(store, host.dispatcher(), options);
        RemoteClient client(server.connection(), std::chrono::milliseconds(5000));
        // Answered while the host thread does nothing, as when it is busy.
        const std::vector<std::string> files{"/data/a.fits", "/data/run.h5[/entry/data]"};
        client.openInWindow(files);
        FV_CHECK(opened.empty());
        for (int i = 0; i < 200 && host.pending() == 0; ++i)   // queued just after the reply
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        host.runAll();
        FV_CHECK(opened.size() == 1 && opened[0] == files);   // in one go, in order, entries kept
        client.openInWindow({});   // nothing to open: only says the viewer is there
        client.hello();
        host.runAll();
        FV_CHECK(opened.size() == 1);
    }
    options.openInWindow = {};   // no window (fvoyager-server)
    RemoteServer server(store, host.dispatcher(), options);
    RemoteClient client(server.connection(), std::chrono::milliseconds(5000));
    FV_CHECK(errorCode([&] { client.openInWindow({"/data/a.fits"}); }) == RemoteError::Code::Unsupported);
}

void testServerLatestWins() {
    TargetStore store;
    ManualDispatcher host;
    ServerOptions options;
    options.publishConnectionFile = false;
    {
        RemoteServer server(store, host.dispatcher(), options);
        RemoteClient client(server.connection(), std::chrono::milliseconds(5000));

        // The first frame goes to the host; while it waits there, newer
        // frames for the same target replace each other.
        for (int i = 0; i < 6; ++i) {
            ShowCommand cmd;
            cmd.target = "cam";
            dip::Image img({2, 2}, 1, dip::DT_SFLOAT);
            img.Fill(i);
            cmd.layers.push_back(layer("", img));
            client.stream(cmd);
        }
        for (int i = 0; i < 100 && server.stats().shows + server.stats().dropped < 5; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        auto value = [&] {
            const Target* t = store.find("cam");
            return t ? t->frame.layers()[0].document->image().At(0, 0).As<double>() : -1.0;
        };
        for (int i = 0; i < 100 && value() != 5.0; ++i) {
            host.runAll();
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        const auto stats = server.stats();
        FV_CHECK(value() == 5.0);
        FV_CHECK(stats.shows + stats.dropped == 6);
        FV_CHECK(stats.shows <= 2);   // the first frame, then only the newest
        FV_CHECK(stats.dropped >= 4);

        // A command reply waits for the host thread.
        std::thread pump([&] {
            for (int i = 0; i < 200 && host.pending() == 0; ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            host.runAll();
        });
        auto targets = client.targets();
        pump.join();
        FV_CHECK(targets.size() == 1);

        // Leave a task queued: it must be skipped once the server is gone.
        RemoteClient impatient(server.connection(), std::chrono::milliseconds(300));
        FV_CHECK(errorCode([&] { impatient.targets(); }) == RemoteError::Code::Internal);   // timeout
        FV_CHECK(host.pending() == 1);
    }
    FV_CHECK(host.runAll() == 1);   // runs, but does nothing: no call into a destroyed server
}

void testServerRefusesNonLocal() {
    TargetStore store;
    ServerOptions options;
    options.publishConnectionFile = false;
    options.bindHost = "0.0.0.0";
    FV_CHECK_THROWS(RemoteServer(store, {}, options), std::runtime_error);
}

} // namespace

dip::Image ramp(dip::uint w, dip::uint h) {   // value x + 10 y
    dip::Image img({w, h}, 1, dip::DT_SFLOAT);
    for (dip::uint y = 0; y < h; ++y)
        for (dip::uint x = 0; x < w; ++x) img.At(x, y) = static_cast<double>(x + 10 * y);
    return img;
}

void testRois() {
    // Geometry helpers.
    Region r = snappedToPixels(Region::pixelRect("", 1, 3, 0, 1));
    FV_CHECK(r.xMin == 0.5 && r.xMax == 3.5 && r.yMin == -0.5 && r.yMax == 1.5);
    Region thin;
    thin.xMin = 1.2;
    thin.xMax = 1.3;
    thin.yMin = 2.9;
    thin.yMax = 0.1;   // reversed
    thin = snappedToPixels(thin);
    FV_CHECK(thin.xMin == 0.5 && thin.xMax == 1.5);   // inside pixel 1: that pixel
    FV_CHECK(thin.yMin == 0.5 && thin.yMax == 2.5);   // nearest edges
    FV_CHECK(nextRoiName({}) == "roi1");
    FV_CHECK(nextRoiName({Region::pixelRect("roi1", 0, 0, 0, 0), Region::pixelRect("roi3", 0, 0, 0, 0)}) == "roi2");

    TargetStore store;
    std::vector<std::string> regionEvents;
    store.setRegionsListener([&](const std::string& t) { regionEvents.push_back(t); });
    FV_CHECK_THROWS(store.setRoi("", Region::pixelRect("", 0, 1, 0, 1)), RemoteError);   // nothing shown
    store.show({"t", {layer("", ramp(6, 4))}, "", false, false});

    // Create: auto name, ROI source and colour, snapped edges, event.
    Region a = store.setRoi("", Region::pixelRect("", 1, 3, 0, 1));
    FV_CHECK(a.name == "roi1" && a.source == "roi" && a.style.color == roiStyle().color);
    FV_CHECK(a.xMin == 0.5 && a.xMax == 3.5);
    FV_CHECK(regionEvents.size() == 1 && regionEvents[0] == "t");
    FV_CHECK(store.rois("t").size() == 1);
    const auto regions = store.regions("t");
    FV_CHECK(std::any_of(regions.begin(), regions.end(), [](const Region& x) { return x.name == "roi1"; }));

    // Statistics of 1 2 3 / 11 12 13.
    RoiStats st = store.roiStats("", "roi1", 0);
    FV_CHECK(st.pixels == 6 && st.count == 6);
    FV_CHECK_NEAR(st.sum, 42, 1e-12);
    FV_CHECK_NEAR(st.mean, 7, 1e-12);
    FV_CHECK_NEAR(st.median, 7, 1e-12);
    FV_CHECK_NEAR(st.min, 1, 0);
    FV_CHECK_NEAR(st.max, 13, 0);
    FV_CHECK_NEAR(st.stddev, std::sqrt(154.0 / 6.0), 1e-12);
    FV_CHECK_NEAR(st.mad, 5, 1e-12);   // |deviations| 6 5 4 4 5 6
    FV_CHECK_NEAR(st.madStd, 5 * RoiStats::kMadToSigma, 1e-12);
    // Deviations ±6, ±5, ±4: symmetric, so no skew; m4 / m2² = (2·(1296+625+256)/6) / (154/6)².
    FV_CHECK_NEAR(st.skewness, 0, 1e-12);
    FV_CHECK_NEAR(st.kurtosis, (2.0 * (1296 + 625 + 256) / 6.0) / ((154.0 / 6.0) * (154.0 / 6.0)) - 3.0, 1e-12);
    FV_CHECK_THROWS(store.roiStats("", "roi1", 1), RemoteError);   // one plane
    FV_CHECK_THROWS(store.roiStats("", "nope", 0), RemoteError);

    // Cut-out: 3 x 2 pixels starting at (1, 0), placed there in the frame.
    std::vector<LayerData> cut = store.roiData("", "roi1");
    FV_CHECK(cut.size() == 1 && cut[0].image.Size(0) == 3 && cut[0].image.Size(1) == 2);
    FV_CHECK_NEAR(cut[0].image.At(0, 0).As<double>(), 1, 0);
    FV_CHECK_NEAR(cut[0].image.At(2, 1).As<double>(), 13, 0);
    FV_CHECK(cut[0].toFrame && cut[0].toFrame->tx == 1.0 && cut[0].toFrame->ty == 0.0);

    // Invalid pixels are counted in `pixels` only; an ROI past the edge is clipped.
    dip::Image withNan = ramp(6, 4);
    withNan.At(2, 0) = std::nan("");
    store.show({"t", {layer("", withNan)}, "", false, false});   // update keeps the ROIs
    st = store.roiStats("t", "roi1", 0);
    FV_CHECK(st.pixels == 6 && st.count == 5);
    store.setRoi("t", Region::pixelRect("edge", 4, 9, 3, 9));
    st = store.roiStats("t", "edge", 0);
    FV_CHECK(st.pixels == 2 && st.count == 2);
    FV_CHECK_NEAR(st.mean, 34.5, 1e-12);

    // Update by name keeps the colour unless one is given; second auto name.
    Region moved = Region::pixelRect("roi1", 0, 0, 0, 0);
    FV_CHECK(store.setRoi("", moved).style.color == roiStyle().color);
    moved.style.color = Rgba{255, 0, 255, 255};
    FV_CHECK(store.setRoi("", moved).style.color == moved.style.color);
    // Likewise line style, width and fill: a move keeps them, setRoiStyle
    // replaces the whole style (back to the defaults, too).
    RegionStyle styled = moved.style;
    styled.line = LineStyle::DashDot;
    styled.lineWidth = 4.0;
    styled.fill = Rgba{1, 2, 3, 128};
    FV_CHECK(store.setRoiStyle("", "roi1", styled).style.fill == styled.fill);
    Region again = store.setRoi("", Region::pixelRect("roi1", 1, 1, 0, 0));
    FV_CHECK(again.xMin == 0.5 && again.style.line == LineStyle::DashDot && again.style.lineWidth == 4.0 &&
             again.style.fill == styled.fill && again.style.color == moved.style.color);
    again = store.setRoiStyle("", "roi1", moved.style);
    FV_CHECK(again.style.line == LineStyle::Default && again.style.lineWidth == 0.0 && !again.style.filled());
    FV_CHECK_THROWS(store.setRoiStyle("", "nope", styled), RemoteError);
    // A new one has the first colour the others do not: "edge" had the second, and roi1's was changed.
    again = store.setRoi("", Region::pixelRect("", 0, 0, 0, 0));
    FV_CHECK(again.name == "roi2" && again.style.color == roiColors()[0]);
    FV_CHECK(store.rois("").size() == 3 && store.rois("")[1].style.color == roiColors()[1]);
    std::vector<Region> many;
    for (std::size_t i = 0; i < 2 * roiColors().size(); ++i) {
        many.push_back(Region::pixelRect("", 0, 0, 0, 0));
        many.back().style = roiStyle(many);   // not an ROI yet: not counted
        many.back().source = kRoiSource;
        FV_CHECK(many.back().style.color == roiColors()[i % roiColors().size()]);
    }
    Region circle = Region::pixelRect("c", 0, 1, 0, 1);
    Region inf = circle;
    inf.xMax = std::numeric_limits<double>::infinity();
    FV_CHECK_THROWS(store.setRoi("", inf), RemoteError);

    // Remove one, then all.
    store.removeRoi("", "roi2");
    FV_CHECK(store.rois("").size() == 2);
    FV_CHECK_THROWS(store.removeRoi("", "roi2"), RemoteError);
    store.removeRoi("", "");
    FV_CHECK(store.rois("").empty());

    // A mosaic: an ROI across two layers gives one cut-out per layer.
    LayerData left = layer("A", filled(4, 4, 1));
    left.toFrame = Affine2D{};
    LayerData right = layer("B", filled(4, 4, 2));
    right.toFrame = Affine2D::translation(4, 0);
    store.show({"m", {left, right}, "explicit", false, false});
    store.setRoi("m", Region::pixelRect("span", 2, 5, 0, 0));
    st = store.roiStats("m", "span", 0);
    FV_CHECK(st.count == 4);
    FV_CHECK_NEAR(st.mean, 1.5, 1e-12);
    cut = store.roiData("m", "span");
    FV_CHECK(cut.size() == 2 && cut[0].name == "A" && cut[1].name == "B");
    FV_CHECK(cut[0].image.Size(0) == 2 && cut[1].image.Size(0) == 2);
    FV_CHECK(cut[0].toFrame->tx == 2.0 && cut[1].toFrame->tx == 4.0);

    // Another target has ROIs of its own; events name it.
    store.show({"raw", {layer("", ramp(6, 4))}, "", false, false});
    store.setDisplayed("m");
    regionEvents.clear();
    store.setRoi("raw", Region::pixelRect("roi1", 0, 2, 0, 0));
    FV_CHECK(regionEvents.size() == 1 && regionEvents.back() == "raw");
    FV_CHECK_NEAR(store.roiStats("raw", "roi1", 0).mean, 1.0, 1e-12);
    store.removeRoi("raw", "");
    FV_CHECK(store.rois("raw").empty());

    // Copy an ROI to every image: other targets get it at the
    // same frame coordinates; a same-named ROI elsewhere is replaced (and
    // reported), one already there is not.
    store.show({"t", {layer("", ramp(6, 4))}, "", false, false});   // "t" displayed
    Region shared = Region::pixelRect("shared", 1, 2, 1, 2);
    shared.style.color = Rgba{255, 0, 255, 255};
    store.setRoi("t", shared);
    store.setRoi("m", Region::pixelRect("shared", 0, 0, 0, 0));
    const TargetStore::RoiCopy dry = store.copyRoiToAll("t", "shared", /*dryRun=*/true);
    FV_CHECK(dry.copied.size() == 2 && dry.replaced.size() == 1 && dry.replaced[0] == "m");
    FV_CHECK(store.rois("m").back().xMin == -0.5);   // a dry run changes nothing
    regionEvents.clear();
    const TargetStore::RoiCopy copy = store.copyRoiToAll("", "shared");
    FV_CHECK(copy.copied == dry.copied && regionEvents.size() == 2);
    for (const std::string& where : {std::string("m"), std::string("raw")}) {
        const auto rois = store.rois(where);
        const auto it = std::find_if(rois.begin(), rois.end(), [](const Region& x) { return x.name == "shared"; });
        FV_CHECK(it != rois.end() && it->xMin == 0.5 && it->yMax == 2.5 && it->style.color == shared.style.color);
    }
    FV_CHECK(store.copyRoiToAll("t", "shared", true).replaced.empty());   // all in place now
    FV_CHECK_THROWS(store.copyRoiToAll("t", "nope"), RemoteError);
}

// 3 x 2 x 4 cube: value = 100 * plane + pixel index.
dip::Image cube() {
    dip::Image img({3, 2, 4}, 1, dip::DT_SFLOAT);
    for (dip::uint z = 0; z < 4; ++z)
        for (dip::uint y = 0; y < 2; ++y)
            for (dip::uint x = 0; x < 3; ++x)
                img.At(dip::UnsignedArray{x, y, z}) = 100.0 * static_cast<double>(z) + static_cast<double>(3 * y + x);
    return img;
}

void testPlanesAndView() {
    TargetStore store;
    store.show({"c", {layer("", cube())}, "", false, false});
    store.show({"flat", {layer("", ramp(5, 4))}, "", false, false});   // displayed

    // Per-plane data: 2-D, the right plane; out of range is a bad request.
    std::vector<LayerData> d = store.data("c", "", 2);
    FV_CHECK(d.size() == 1 && d[0].image.Sizes() == dip::UnsignedArray({3, 2}));
    FV_CHECK_NEAR(d[0].image.At(0, 0).As<double>(), 200, 0);
    FV_CHECK_NEAR(d[0].image.At(2, 1).As<double>(), 205, 0);
    FV_CHECK(store.data("c", "")[0].image.Dimensionality() == 3);   // all planes
    FV_CHECK(errorCode([&] { store.data("c", "", 4); }) == RemoteError::Code::BadRequest);
    FV_CHECK(store.data("flat", "", 0)[0].image.Sizes() == dip::UnsignedArray({5, 4}));

    // Per-plane ROI cut-out.
    store.setRoi("c", Region::pixelRect("box", 1, 2, 1, 1));
    std::vector<LayerData> cut = store.roiData("c", "box", 3);
    FV_CHECK(cut.size() == 1 && cut[0].image.Sizes() == dip::UnsignedArray({2, 1}));
    FV_CHECK_NEAR(cut[0].image.At(0, 0).As<double>(), 304, 0);
    FV_CHECK(store.roiData("c", "box")[0].image.Sizes() == dip::UnsignedArray({2, 1, 4}));
    FV_CHECK(errorCode([&] { store.roiData("c", "box", 9); }) == RemoteError::Code::BadRequest);

    // Headless views: kept per target, merged, reset by fit.
    ViewState v = store.view("c");
    FV_CHECK(v.target == "c" && !v.shown && v.planes == 4 && v.plane == 0);
    FV_CHECK_NEAR(v.centerX, 1.0, 1e-12);
    FV_CHECK_NEAR(v.centerY, 0.5, 1e-12);
    FV_CHECK(std::isnan(v.zoom));
    ViewCommand set;
    set.target = "c";
    set.zoom = 4.0;
    set.plane = 2;
    store.setView(set);
    set = ViewCommand{};
    set.target = "c";
    set.centerX = 2.0;
    store.setView(set);
    v = store.view("c");
    FV_CHECK(v.zoom == 4.0 && v.centerX == 2.0 && v.plane == 2);
    set = ViewCommand{};
    set.target = "c";
    set.fit = true;
    store.setView(set);
    v = store.view("c");
    FV_CHECK(std::isnan(v.zoom) && v.centerX == 1.0 && v.plane == 0);
    const auto bad = [&](auto edit) {
        ViewCommand c;
        c.target = "c";
        edit(c);
        return errorCode([&] { store.setView(c); });
    };
    FV_CHECK(bad([](ViewCommand& c) { c.zoom = 0.0; }) == RemoteError::Code::BadRequest);
    FV_CHECK(bad([](ViewCommand& c) { c.centerX = std::nan(""); }) == RemoteError::Code::BadRequest);
    FV_CHECK(bad([](ViewCommand& c) { c.plane = 4; }) == RemoteError::Code::BadRequest);
    FV_CHECK(bad([](ViewCommand& c) { c.fit = true; c.zoom = 2.0; }) == RemoteError::Code::BadRequest);
    FV_CHECK(bad([](ViewCommand& c) { c.target = "nope"; }) == RemoteError::Code::NotFound);

    // With a window: the displayed target's view goes to the window; others are kept.
    std::vector<ViewCommand> applied;
    ViewState window;
    window.centerX = 1.5;
    window.zoom = 2.0;
    store.setWindowView({[&] { return window; }, [&](const ViewCommand& c) { applied.push_back(c); }});
    set = ViewCommand{};
    set.zoom = 8.0;                       // "" = what the window shows: "flat"
    store.setView(set);
    FV_CHECK(applied.size() == 1 && applied[0].zoom == 8.0);
    FV_CHECK(!store.find("flat")->pendingView);
    v = store.view("");
    FV_CHECK(v.target == "flat" && v.shown && v.zoom == 2.0 && v.centerX == 1.5 && v.planes == 1);
    set.target = "c";
    store.setView(set);
    FV_CHECK(applied.size() == 1 && store.find("c")->pendingView && store.find("c")->pendingView->zoom == 8.0);
    FV_CHECK(!store.view("c").shown);
}

// --- trims, turns and world settings ---------------------------------------------

/// DATASEC columns 2..7 of 8, and a linear WCS in mm (15 µm pixels).
Metadata ccdHeader() {
    Metadata m;
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, const char*>>{
             {"NAXIS", "2"}, {"DATASEC", "[2:7,1:6]"}, {"CTYPE1", "FOCX"}, {"CTYPE2", "FOCY"},
             {"CUNIT1", "mm"}, {"CUNIT2", "mm"}, {"CRPIX1", "1"}, {"CRPIX2", "1"},
             {"CRVAL1", "10"}, {"CRVAL2", "0"}, {"CDELT1", "0.015"}, {"CDELT2", "0.015"}})
        m.append({key, value, ""});
    return m;
}

LinearWorld mmWorld() {
    LinearWorld w;
    w.scaleX = w.scaleY = 0.015;
    w.offsetX = -61.4;
    w.unit = "mm";
    w.nameX = "FX";
    w.nameY = "FY";
    return w;
}

void testFrameSettings() {
    TargetStore store;
    std::vector<std::pair<std::string, TargetEvent>> events;
    store.setListener([&](const std::string& t, TargetEvent e) { events.emplace_back(t, e); });
    store.show({"ccd", {layer("A", ramp(8, 6), ccdHeader())}, "", false, false});
    store.show({"plain", {layer("", ramp(5, 4))}, "", false, false});   // displayed
    const bool wcs = Wcs::available();

    // Nothing set: the header's WCS, if wcslib is there.
    FrameSettingsState s = store.frameSettings("ccd");
    FV_CHECK(s.target == "ccd" && !s.shown);
    FV_CHECK(!s.settings.trims && !s.settings.turns && !s.settings.world);
    FV_CHECK(s.worldSource == (wcs ? WorldSource::Header : WorldSource::None));
    if (wcs) FV_CHECK(s.worldAxes.size() == 2 && s.worldAxes[0].name == "FOCX" && s.worldAxes[0].unit == "mm");
    s = store.frameSettings("");
    FV_CHECK(s.target == "plain" && s.shown && s.worldSource == WorldSource::None);
    for (const TargetSummary& t : store.targets())
        FV_CHECK(t.worldSource == (t.name == "ccd" && wcs ? WorldSource::Header : WorldSource::None));

    // Trims: stored, applied by region, a step that cannot apply is noted.
    events.clear();
    FrameSettingsCommand c;
    c.target = "ccd";
    c.settings.trims = std::vector<Trim>{{TrimMode::ShowOnly, "DATASEC"}};
    store.setFrameSettings(c);
    FV_CHECK(events.size() == 1 && events[0] == std::make_pair(std::string("ccd"), TargetEvent::Settings));
    s = store.frameSettings("ccd");
    FV_CHECK(s.settings.trims && s.settings.trims->size() == 1 && (*s.settings.trims)[0].region == "DATASEC");
    FV_CHECK(s.trimNotes.empty() && !s.settings.turns && !s.settings.world);
    store.setRoi("ccd", Region::pixelRect("mid", 3, 4, 2, 3));
    c.settings.trims = std::vector<Trim>{{TrimMode::Remove, "mid"}};
    store.setFrameSettings(c);
    FV_CHECK(store.frameSettings("ccd").trimNotes.size() == 1);

    // Turns: kept by layer name; identity turns are dropped; other parts stay.
    c = FrameSettingsCommand{};
    c.target = "ccd";
    c.settings.turns = std::map<std::string, Affine2D>{{"A", orientationStep(Orientation::FlipHorizontal)},
                                                       {"B", Affine2D{}}};
    store.setFrameSettings(c);
    s = store.frameSettings("ccd");
    FV_CHECK(s.settings.turns && s.settings.turns->size() == 1 && s.settings.turns->count("A"));
    FV_CHECK(s.settings.trims && (*s.settings.trims)[0].region == "mid");
    if (wcs) FV_CHECK(s.worldSource == WorldSource::Header);   // the WCS turns with its layer

    // World: by hand wins; without the header nothing is left.
    c = FrameSettingsCommand{};
    c.target = "ccd";
    WorldSettings& w = c.settings.world.emplace();
    w.manual = mmWorld();
    store.setFrameSettings(c);
    s = store.frameSettings("ccd");
    FV_CHECK(s.worldSource == WorldSource::Manual && s.worldAxes.size() == 2);
    FV_CHECK(s.worldAxes[0].name == "FX" && s.worldAxes[1].unit == "mm");
    FV_CHECK(s.settings.world && s.settings.world->manual == mmWorld());
    for (const TargetSummary& t : store.targets())
        if (t.name == "ccd") FV_CHECK(t.worldSource == WorldSource::Manual);
    w = WorldSettings{};
    w.useHeader = false;
    store.setFrameSettings(c);
    FV_CHECK(store.frameSettings("ccd").worldSource == WorldSource::None);
    FV_CHECK(store.frameSettings("ccd").settings.turns->size() == 1);   // still there

    // Empty lists clear; settings survive an update of the target.
    c = FrameSettingsCommand{};
    c.target = "ccd";
    c.settings.trims = std::vector<Trim>{};
    store.setFrameSettings(c);
    store.show({"ccd", {layer("A", ramp(8, 6), ccdHeader())}, "", false, false, /*display=*/false});
    FV_CHECK(store.displayed() == "plain");
    s = store.frameSettings("ccd");
    FV_CHECK(s.settings.trims && s.settings.trims->empty() && s.settings.turns && s.settings.world);

    // Invalid parts are refused and change nothing.
    const auto bad = [&](auto edit) {
        FrameSettingsCommand b;
        b.target = "ccd";
        edit(b.settings);
        return errorCode([&] { store.setFrameSettings(b); });
    };
    using Code = RemoteError::Code;
    FV_CHECK(bad([](FrameSettings& f) { f.trims = std::vector<Trim>{{TrimMode::ShowOnly, ""}}; }) == Code::BadRequest);
    FV_CHECK(bad([](FrameSettings& f) { f.turns = std::map<std::string, Affine2D>{{"A", {2, 0, 0, 1, 0, 0}}}; }) ==
             Code::BadRequest);
    FV_CHECK(bad([](FrameSettings& f) { f.turns = std::map<std::string, Affine2D>{{"A", {0.5, 0.5, -0.5, 0.5, 0, 0}}}; }) ==
             Code::BadRequest);
    FV_CHECK(bad([](FrameSettings& f) { f.turns = std::map<std::string, Affine2D>{{"A", {1, 0, 0, 1, 3, 0}}}; }) ==
             Code::BadRequest);
    FV_CHECK(bad([](FrameSettings& f) { f.turns = std::map<std::string, Affine2D>{{"", Affine2D{}}}; }) ==
             Code::BadRequest);
    FV_CHECK(bad([](FrameSettings& f) {
                 LinearWorld l = mmWorld();
                 l.scaleX = 0;
                 f.world.emplace().manual = l;
             }) == Code::BadRequest);
    FV_CHECK(bad([](FrameSettings& f) { f.world.emplace().profile = mmWorld(); }) == Code::BadRequest);
    FV_CHECK(bad([](FrameSettings& f) { f.world.emplace().headerAlt = 'a'; }) == Code::BadRequest);
    FV_CHECK(store.frameSettings("ccd").settings.turns->size() == 1);
    FV_CHECK(errorCode([&] { store.frameSettings("nope"); }) == Code::NotFound);

    // With the window's hooks: the displayed target goes through the window.
    c = FrameSettingsCommand{};
    c.settings.trims = std::vector<Trim>{};
    std::vector<std::pair<std::string, FrameSettings>> applied;
    FrameSettingsState windowState;
    windowState.worldSource = WorldSource::Manual;
    store.setWindowSettings({[&](const std::string& t) {
                                 FrameSettingsState out = windowState;
                                 out.worldDescription = "window:" + t;
                                 return out;
                             },
                             [&](const std::string& t, const FrameSettings& f) { applied.emplace_back(t, f); }});
    s = store.frameSettings("");   // "plain" is displayed
    FV_CHECK(s.target == "plain" && s.shown && s.worldDescription == "window:plain");
    c.target = "plain";
    events.clear();
    store.setFrameSettings(c);
    FV_CHECK(applied.size() == 1 && applied[0].first == "plain" && applied[0].second.trims);
    FV_CHECK(events.size() == 1 && events[0].first == "plain" && events[0].second == TargetEvent::Settings);
    FV_CHECK(store.find("plain")->settings.trims && store.find("plain")->settings.trims->empty());
    c.target = "ccd";                // not on screen: stored only
    store.setFrameSettings(c);
    FV_CHECK(applied.size() == 1);
    FV_CHECK(store.frameSettings("ccd").worldDescription.rfind("window:", 0) != 0);
}

void testColorMapsOverServer() {
    const fs::path dir = tempDir("colormaps");
    fs::create_directories(dir / "maps");
    writeColorMap(ColorMap({{0.0, Rgba{255, 255, 200, 255}}, {1.0, Rgba{25, 25, 0, 255}}}, "lajolla"),
                  dir / "maps" / "lajolla.json");
    TargetStore store;
    ServerOptions options;
    options.runtimeDir = dir;
    RemoteServer server(store, {}, options);
    RemoteClient client(server.connection(), std::chrono::milliseconds(5000));

    ColorMapNames names = client.colorMaps();
    FV_CHECK(names.presets == ColorMap::presetNames());
    FV_CHECK(names.own.empty());
    client.show({"img", {layer("", ramp(4, 3))}, ""});
    FV_CHECK(errorCode([&] { client.setDisplay(DisplayCommand{.target = "img", .colormap = "lajolla"}); }) ==
             RemoteError::Code::BadRequest);

    ColorMapLibrary::setShared(std::make_shared<ColorMapLibrary>(dir / "maps"));
    names = client.colorMaps();
    FV_CHECK(names.own == std::vector<std::string>{"lajolla"});
    client.setDisplay(DisplayCommand{.target = "img", .colormap = "lajolla_r"});   // own maps by name, reversed too
    ColorMapLibrary::setShared(nullptr);
}

void testFrameSettingsOverServer() {
    const fs::path dir = tempDir("settings");
    TargetStore store;
    ServerOptions options;
    options.runtimeDir = dir;
    std::mutex hostMutex;
    Dispatcher locked = [&](std::function<void()> task) {
        std::lock_guard lock(hostMutex);
        task();
    };
    RemoteServer server(store, locked, options);
    {
        std::lock_guard lock(hostMutex);
        store.setListener([&](const std::string& t, TargetEvent e) { server.notifyTarget(t, e); });
    }
    RemoteClient client(server.connection(), std::chrono::milliseconds(5000));
    client.subscribe();
    std::this_thread::sleep_for(std::chrono::milliseconds(200));   // let SUB connect (slow joiner)

    client.show({"ccd", {layer("A", ramp(8, 6), ccdHeader()), layer("B", ramp(8, 6), ccdHeader())}, "grid"});
    while (client.nextEvent(std::chrono::milliseconds(500))) {
    }

    FrameSettingsCommand c;
    c.target = "ccd";
    c.settings.trims = std::vector<Trim>{{TrimMode::ShowOnly, "DATASEC"}, {TrimMode::Remove, "BIASSEC"}};
    c.settings.turns = std::map<std::string, Affine2D>{{"B", orientationStep(Orientation::RotateLeft)}};
    WorldSettings& w = c.settings.world.emplace();
    w.manual = mmWorld();
    w.headerAlt = 'B';
    FrameSettingsState s = client.setFrameSettings(c);
    FV_CHECK(s.target == "ccd" && s.shown);
    FV_CHECK(s.settings.trims && s.settings.trims->size() == 2);
    if (s.settings.trims && s.settings.trims->size() == 2) {
        FV_CHECK((*s.settings.trims)[0] == (Trim{TrimMode::ShowOnly, "DATASEC"}));
        FV_CHECK((*s.settings.trims)[1] == (Trim{TrimMode::Remove, "BIASSEC"}));
    }
    FV_CHECK(s.settings.turns && s.settings.turns->size() == 1 &&
             s.settings.turns->at("B") == orientationStep(Orientation::RotateLeft));
    FV_CHECK(s.settings.world && s.settings.world->manual == mmWorld() && s.settings.world->useHeader &&
             s.settings.world->headerAlt == 'B');
    FV_CHECK(s.worldSource == WorldSource::Manual && s.worldAxes.size() == 2 && s.worldAxes[0].name == "FX");

    auto ev = client.nextEvent(std::chrono::milliseconds(2000));
    FV_CHECK(ev && ev->target == "ccd" && ev->targetEvent == TargetEvent::Settings);

    // Read back, and in the target list.
    s = client.frameSettings("");
    FV_CHECK(s.target == "ccd" && s.settings.world && s.settings.world->manual);
    const std::vector<TargetSummary> targets = client.targets();
    FV_CHECK(targets.size() == 1 && targets[0].worldSource == WorldSource::Manual);

    // Only the parts sent change; an unset world stays unset elsewhere.
    c = FrameSettingsCommand{};
    c.target = "ccd";
    c.settings.world.emplace().useHeader = false;
    s = client.setFrameSettings(c);
    FV_CHECK(s.settings.trims && s.settings.trims->size() == 2 && s.settings.turns);
    FV_CHECK(s.settings.world && !s.settings.world->manual && !s.settings.world->useHeader &&
             s.settings.world->headerAlt == ' ');
    FV_CHECK(s.worldSource == WorldSource::None);

    // Keep View travels with every view reply: off with no parts headless,
    // then as the window sets it, for a target on screen or not.
    ViewState v = client.view("ccd");
    FV_CHECK(!v.keepView && v.keepParts.empty());
    {
        std::lock_guard lock(hostMutex);
        store.setKeepView(true, {"view", "trims"});
    }
    v = client.view("ccd");
    FV_CHECK(v.keepView && (v.keepParts == std::vector<std::string>{"view", "trims"}));
    client.show({"other", {layer("", ramp(4, 4))}, ""});   // "ccd" is no longer shown
    ViewCommand vc;
    vc.target = "ccd";
    vc.zoom = 2;
    v = client.setView(vc);
    FV_CHECK(!v.shown && v.zoom == 2 && v.keepView && v.keepParts.size() == 2);
    {
        std::lock_guard lock(hostMutex);
        store.setKeepView(false, {"levels"});
    }
    v = client.view("ccd");
    FV_CHECK(!v.keepView && (v.keepParts == std::vector<std::string>{"levels"}));

    // Revisions: set by each show, distinct across targets, untouched by settings.
    const auto revision = [&](const std::string& name) {
        for (const TargetSummary& t : client.targets())
            if (t.name == name) return t.revision;
        return std::uint64_t{0};
    };
    const std::uint64_t ccdRevision = revision("ccd"), otherRevision = revision("other");
    FV_CHECK(ccdRevision != 0 && otherRevision != 0 && ccdRevision != otherRevision);
    FrameSettingsCommand turnOnly;
    turnOnly.target = "ccd";
    turnOnly.settings.turns = std::map<std::string, Affine2D>{};
    client.setFrameSettings(turnOnly);
    FV_CHECK(revision("ccd") == ccdRevision);
    client.show({"other", {layer("", ramp(4, 4))}, ""});
    FV_CHECK(revision("other") > otherRevision && revision("ccd") == ccdRevision);
    while (client.nextEvent(std::chrono::milliseconds(300))) {
    }

    // Errors come back as errors.
    c.settings = FrameSettings{};
    c.settings.turns = std::map<std::string, Affine2D>{{"A", {1, 1, 0, 1, 0, 0}}};
    FV_CHECK(errorCode([&] { client.setFrameSettings(c); }) == RemoteError::Code::BadRequest);
    FV_CHECK(errorCode([&] { client.frameSettings("nope"); }) == RemoteError::Code::NotFound);
}

// --- pulling tiles (get_geometry / get_tiles) ------------------------------------

double tileAt(const dip::Image& tile, dip::uint x, dip::uint y) { return tile.At(x, y).As<double>(); }

void testTilesFromStore() {
    TargetStore store;
    LayerData cropped = layer("", ramp(600, 300));
    cropped.crop = PixelRect{10, 529, 4, 299};   // 520 x 296 shown
    store.show({"big", {cropped}, "", false, false});

    std::vector<LayerInfo> g = store.geometry("big");
    FV_CHECK(g.size() == 1);
    FV_CHECK(g[0].width == 600 && g[0].height == 300 && g[0].planes == 1 && g[0].type == dip::DT_SFLOAT);
    FV_CHECK(g[0].shown.x0 == 10 && g[0].shown.width() == 520 && g[0].shown.y0 == 4 && g[0].shown.height() == 296);
    FV_CHECK(g[0].crop.has_value());

    // Level 0: the shown pixels, tile (1, 0) starting 256 pixels into them.
    TilesCommand c;
    c.target = "big";
    c.tiles = {{1, 0}, {2, 1}};
    std::vector<TileData> t = store.tiles(c);
    FV_CHECK(t.size() == 2 && t[0].tx == 1 && t[0].ty == 0 && t[1].tx == 2 && t[1].ty == 1);
    FV_CHECK(t[0].image.Sizes() == dip::UnsignedArray({256, 256}) && t[0].image.DataType() == dip::DT_SFLOAT);
    FV_CHECK_NEAR(tileAt(t[0].image, 3, 5), (10 + 256 + 3) + 10.0 * (4 + 5), 0);
    FV_CHECK(t[1].image.Sizes() == dip::UnsignedArray({520 - 512, 296 - 256}));   // edge tile
    FV_CHECK_NEAR(tileAt(t[1].image, 0, 0), (10 + 512) + 10.0 * (4 + 256), 0);

    // Level 1: 2 x 2 means; the pyramid has levels 520 -> 260 -> 130.
    c.level = 1;
    c.tiles = {{0, 0}, {1, 0}};
    t = store.tiles(c);
    FV_CHECK(t.size() == 2 && t[0].image.DataType() == dip::DT_SFLOAT && t[1].image.Sizes()[0] == 4);
    const double x0 = 10 + 2 * 3, y0 = 4 + 2 * 5;   // pixel (3, 5) of level 1
    FV_CHECK_NEAR(tileAt(t[0].image, 3, 5), (x0 + 0.5) + 10.0 * (y0 + 0.5), 1e-3);
    c.level = 2;
    c.tiles = {{0, 0}};
    FV_CHECK(store.tiles(c)[0].image.Sizes() == dip::UnsignedArray({130, 74}));

    // Bad requests.
    const auto code = [&](auto edit) {
        TilesCommand bad = c;
        edit(bad);
        return errorCode([&] { store.tiles(bad); });
    };
    FV_CHECK(code([](TilesCommand& b) { b.level = 3; }) == RemoteError::Code::BadRequest);
    FV_CHECK(code([](TilesCommand& b) { b.tiles = {{1, 0}}; }) == RemoteError::Code::BadRequest);
    FV_CHECK(code([](TilesCommand& b) { b.downsample = "wavelet"; }) == RemoteError::Code::BadRequest);
    FV_CHECK(code([](TilesCommand& b) { b.plane = 1; }) == RemoteError::Code::BadRequest);
    FV_CHECK(code([](TilesCommand& b) { b.layer = "nope"; }) == RemoteError::Code::NotFound);
    FV_CHECK(code([](TilesCommand& b) { b.target = "nope"; }) == RemoteError::Code::NotFound);
    FV_CHECK(code([](TilesCommand& b) { b.tiles.assign(TilesCommand::kMaxTiles + 1, {0, 0}); }) ==
             RemoteError::Code::BadRequest);

    // Mosaics need a layer name; cubes a plane.
    store.show({"m", {layer("a", ramp(20, 10)), layer("b", ramp(30, 10))}, "grid", false, false});
    TilesCommand m;
    m.target = "m";
    m.tiles = {{0, 0}};
    FV_CHECK(errorCode([&] { store.tiles(m); }) == RemoteError::Code::NotFound);
    m.layer = "b";
    FV_CHECK(store.tiles(m)[0].image.Sizes() == dip::UnsignedArray({30, 10}));
    FV_CHECK(store.geometry("m").size() == 2 && store.geometry("m")[1].name == "b");
    store.show({"c", {layer("", cube())}, "", false, false});
    TilesCommand p;
    p.target = "c";
    p.plane = 3;
    p.tiles = {{0, 0}};
    FV_CHECK(store.geometry("c")[0].planes == 4);
    FV_CHECK_NEAR(tileAt(store.tiles(p)[0].image, 1, 1), 304, 0);

    // An update replaces the pyramid: new values, at every level.
    store.show({"big", {layer("", ramp(600, 300))}, "", false, false});   // no crop now
    c.level = 0;
    c.tiles = {{0, 0}};
    FV_CHECK_NEAR(tileAt(store.tiles(c)[0].image, 0, 0), 0, 0);
    c.level = 1;
    FV_CHECK_NEAR(tileAt(store.tiles(c)[0].image, 0, 0), 0.5 + 10.0 * 0.5, 1e-3);
    store.closeTarget("big");
    FV_CHECK(errorCode([&] { store.tiles(c); }) == RemoteError::Code::NotFound);
}

void testTilesOverServer() {
    const fs::path dir = tempDir("tiles");
    TargetStore store;
    ServerOptions options;
    options.runtimeDir = dir;
    std::mutex hostMutex;
    Dispatcher locked = [&](std::function<void()> task) {
        std::lock_guard lock(hostMutex);
        task();
    };
    RemoteServer server(store, locked, options);
    RemoteClient client(server.connection(), std::chrono::milliseconds(5000));

    // A uint16 image travels in its own type at level 0.
    dip::Image u({700, 300}, 1, dip::DT_UINT16);
    for (dip::uint y = 0; y < 300; ++y)
        for (dip::uint x = 0; x < 700; ++x) u.At(x, y) = static_cast<double>((x + 3 * y) % 1000);
    LayerData labelled = layer("amp", u);
    labelled.label = "A";
    client.show({"u", {labelled}, "", false, false});

    std::vector<LayerInfo> g = client.geometry("u");
    FV_CHECK(g.size() == 1 && g[0].name == "amp" && g[0].type == dip::DT_UINT16);
    // A layer's label travels with it: into the target and back out.
    FV_CHECK(g[0].label == "A" && client.data("u").at(0).label == "A");
    {
        std::lock_guard lock(hostMutex);   // the server's thread uses the store too
        const Target* t = store.find("u");
        FV_CHECK(t && t->frame.layers().at(0).label == "A");
    }
    FV_CHECK(g[0].width == 700 && g[0].height == 300 && g[0].shown.width() == 700);
    FV_CHECK(g[0].toFrame.a == 1.0 && g[0].toFrame.d == 1.0);

    TilesCommand c;
    c.target = "u";
    c.tiles = {{2, 1}, {0, 0}};
    std::vector<TileData> t = client.tiles(c);
    FV_CHECK(t.size() == 2 && t[0].tx == 2 && t[0].ty == 1);
    FV_CHECK(t[0].image.DataType() == dip::DT_UINT16 &&
             t[0].image.Sizes() == dip::UnsignedArray({700 - 512, 300 - 256}));
    FV_CHECK_NEAR(tileAt(t[0].image, 5, 7), (512 + 5 + 3 * (256 + 7)) % 1000, 0);
    c.level = 5;
    FV_CHECK(errorCode([&] { client.tiles(c); }) == RemoteError::Code::BadRequest);

    // Through a RemoteTileSource, as the canvas uses it.
    auto fetcher = std::make_shared<TileFetcher>(server.connection());
    {
        auto source = std::make_shared<const RemoteTileSource>(fetcher, "u", g[0]);
        FV_CHECK(source->levelCount() == 3 && source->width(1) == 350 && source->height(2) == 75);
        std::shared_ptr<const void> keep;
        FV_CHECK(!source->readyTile({1, 0, 0}, keep).valid());

        std::mutex m;
        std::condition_variable cv;
        int calls = 0;
        source->request({{1, 1, 0}, {1, 0, 0}, {0, 2, 1}, {2, 0, 0}, {7, 0, 0}}, [&] {
            const std::lock_guard lock(m);
            ++calls;
            cv.notify_all();
        });
        const auto ready = [&] {
            std::shared_ptr<const void> k;
            return source->readyTile({1, 1, 0}, k).valid() && source->readyTile({1, 0, 0}, k).valid() &&
                   source->readyTile({0, 2, 1}, k).valid() && source->readyTile({2, 0, 0}, k).valid();
        };
        {
            std::unique_lock lock(m);
            cv.wait_for(lock, std::chrono::seconds(10), [&] { return calls >= 3 && ready(); });
        }
        FV_CHECK(ready());
        FV_CHECK(fetcher->lastError().empty());
        FV_CHECK(fetcher->requestsSent() == 3);   // one batch per level

        const PlaneView v0 = source->readyTile({0, 2, 1}, keep);
        FV_CHECK(v0.type == dip::DT_UINT16 && v0.width == 188 && v0.height == 44 && keep);
        FV_CHECK_NEAR(static_cast<const std::uint16_t*>(v0.data)[7 * v0.strideY + 5],
                      (512 + 5 + 3 * (256 + 7)) % 1000, 0);
        const PlaneView v1 = source->readyTile({1, 1, 0}, keep);
        FV_CHECK(v1.type == dip::DT_SFLOAT && v1.width == 350 - 256);
        double sum = 0;
        for (dip::uint j = 0; j < 2; ++j)
            for (dip::uint i = 0; i < 2; ++i) sum += static_cast<double>((512 + i + 3 * j) % 1000);
        FV_CHECK_NEAR(static_cast<const float*>(v1.data)[0], sum / 4, 1e-3);
        FV_CHECK(fetcher->cachedBytes() > 0);
    }
    FV_CHECK(fetcher->cachedBytes() == 0);   // the source's tiles went with it

    // A failing request is reported, not retried on its own.
    LayerInfo gone = g[0];
    gone.name = "nope";
    auto bad = std::make_shared<const RemoteTileSource>(fetcher, "u", gone);
    bad->request({{1, 0, 0}}, [] {});
    for (int i = 0; i < 100 && fetcher->lastError().empty(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    FV_CHECK(fetcher->lastError().find("nope") != std::string::npos);
}

void testRemoteFrame() {
    const fs::path dir = tempDir("rframe");
    TargetStore server;
    ServerOptions options;
    options.runtimeDir = dir;
    RemoteServer running(server, {}, options);
    RemoteClient client(running.connection(), std::chrono::milliseconds(5000));
    LayerData a = layer("a", ramp(300, 200));
    a.crop = PixelRect{10, 289, 0, 199};
    client.show({"m", {a, layer("b", ramp(100, 200))}, "grid", false, false});

    // A frame of remote layers, as the viewer builds it from the geometry.
    auto fetcher = std::make_shared<TileFetcher>(running.connection());
    Frame frame;
    for (const LayerInfo& info : client.geometry("m"))
        frame.layers().push_back(RemoteLayerPixels::makeLayer(fetcher, "local:test", "m", info));
    FV_CHECK(frame.layers().size() == 2 && frame.planeCount() == 1);
    const Layer& la = frame.layers()[0];
    FV_CHECK(!la.document && la.hasPixels() && la.width() == 300 && la.shownPixels().width() == 280);
    FV_CHECK(la.remote->displayName() == "local:test:m/a");
    FV_CHECK(la.remote->tiledPixels().x0 == 10);
    FV_CHECK(frame.bounds().valid);
    const auto [fx, fy] = la.toFrame.apply(50.0, 20.0);
    const auto hit = frame.hitTest(fx, fy);
    FV_CHECK(hit && hit->layer == 0 && hit->pixelX == 50 && hit->pixelY == 20);

    // Kept in a store like any target; its pixels are not there to read.
    TargetStore local;
    local.showFrame("local:test/m", frame);
    FV_CHECK(local.find("local:test/m") && local.displayed() == "local:test/m");
    FV_CHECK(errorCode([&] { local.data("local:test/m", ""); }) == RemoteError::Code::NotFound);
    FV_CHECK(errorCode([&] { local.showFrame("", frame); }) == RemoteError::Code::BadRequest);

    // Each tiles() call is its own source; level 0 starts at the crop.
    auto source = la.remote->tiles(0);
    FV_CHECK(source != la.remote->tiles(0) && source->width(0) == 280);
    std::mutex m;
    std::condition_variable cv;
    bool ready = false;
    source->request({{0, 0, 0}}, [&] {
        const std::lock_guard lock(m);
        ready = true;
        cv.notify_all();
    });
    {
        std::unique_lock lock(m);
        cv.wait_for(lock, std::chrono::seconds(10), [&] { return ready; });
    }
    std::shared_ptr<const void> keep;
    const PlaneView v = source->readyTile({0, 0, 0}, keep);
    FV_CHECK(v.valid());
    if (v.valid()) FV_CHECK_NEAR(static_cast<const float*>(v.data)[3 * v.strideY + 2], (10 + 2) + 10.0 * 3, 0);
}

bool sameValues(const std::vector<double>& a, const std::vector<double>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (!(a[i] == b[i] || (std::isnan(a[i]) && std::isnan(b[i])))) return false;
    return true;
}

void testRemoteAnalyses() {
    const fs::path dir = tempDir("ranalyses");
    TargetStore server;
    ServerOptions options;
    options.runtimeDir = dir;
    RemoteServer running(server, {}, options);
    RemoteClient client(running.connection(), std::chrono::milliseconds(5000));
    LayerData a = layer("a", ramp(300, 200));
    a.crop = PixelRect{10, 289, 0, 199};
    client.show({"m", {a, layer("b", ramp(100, 200))}, "grid", false, false});

    // The viewer's frame of remote layers, with analyses done by the server.
    auto fetcher = std::make_shared<TileFetcher>(running.connection());
    auto queries = std::make_shared<RemoteQueries>(running.connection(), std::chrono::milliseconds(5000));
    auto analyses = std::make_shared<RemoteFrameServer>(queries, "m");
    Frame remote;
    for (const LayerInfo& info : client.geometry("m"))
        remote.layers().push_back(RemoteLayerPixels::makeLayer(fetcher, "local:test", "m", info, analyses));
    FV_CHECK(frameServer(remote) == analyses);
    // The same frame with its pixels, as the server has it.
    Frame local = server.find("m")->frame;
    FV_CHECK(!frameServer(local));

    const auto check = [&](const std::string& what) {
        const int before = fv::test::failureCount();
        HistogramSpec spec;
        spec.bins.rule = BinRule::Count;
        spec.bins.count = 37;
        const FrameHistogram hr = frameHistogram(remote, 0, std::nullopt, spec);
        const FrameHistogram hl = frameHistogram(local, 0, std::nullopt, spec);
        FV_CHECK(hr.histogram.total > 0 && hr.histogram.total == hl.histogram.total);
        FV_CHECK(hr.low == hl.low && hr.high == hl.high && hr.histogram.counts == hl.histogram.counts);
        FV_CHECK(hr.histogram.edges == hl.histogram.edges);
        const Region area = Region::pixelRect("area", 5, 120, 30, 90);
        spec.low = 100;
        spec.high = 900;
        spec.cumulative = true;
        const FrameHistogram ar = frameHistogram(remote, 0, area, spec);
        const FrameHistogram al = frameHistogram(local, 0, area, spec);
        FV_CHECK(ar.histogram.total == al.histogram.total && ar.histogram.counts == al.histogram.counts);
        FV_CHECK(ar.histogram.below == al.histogram.below && ar.histogram.cumulative && ar.low == 100);

        const LineProfile pr = lineProfile(remote, 0, 2, 3, 350, 150, 3, ProfileReduce::Median);
        const LineProfile pl = lineProfile(local, 0, 2, 3, 350, 150, 3, ProfileReduce::Median);
        FV_CHECK(pr.value.size() > 300 && sameValues(pr.value, pl.value) && pr.count == pl.count);
        FV_CHECK(pr.distance == pl.distance && pr.x == pl.x && pr.y == pl.y);

        const FrameRaster rr = frameRaster(remote, 0, area);
        const FrameRaster rl = frameRaster(local, 0, area);
        FV_CHECK(rr.x0 == rl.x0 && rr.y0 == rl.y0 && rr.valid == rl.valid && rr.valid > 0);
        FV_CHECK(rr.image.IsForged() && rr.image.Sizes() == rl.image.Sizes() &&
                 rr.image.DataType() == dip::DT_DFLOAT && rr.image.Stride(1) == static_cast<dip::sint>(rr.image.Size(0)));
        if (rr.image.IsForged() && rr.image.Sizes() == rl.image.Sizes()) {
            const auto* x = static_cast<const double*>(rr.image.Origin());
            const auto* y = static_cast<const double*>(rl.image.Origin());
            const std::size_t n = rr.image.NumberOfPixels();
            FV_CHECK(sameValues(std::vector<double>(x, x + n), std::vector<double>(y, y + n)));
        }

        SpectralSpec welch;
        welch.method = SpectralMethod::Welch;
        welch.window = FftWindow::Hann;
        welch.segment = 32;
        welch.overlap = 0.25;
        welch.quantity = SpectralQuantity::Autocovariance;
        for (const SpectralSpec& s : {SpectralSpec{}, welch}) {
            const SpectralEstimate er = frameSpectral(remote, 0, area, s);
            const SpectralEstimate el = frameSpectral(local, 0, area, s);
            FV_CHECK(er.segments == el.segments && er.valid == el.valid && er.x0 == el.x0 && er.y0 == el.y0);
            FV_CHECK(er.width == el.width && er.height == el.height && er.values.Sizes() == el.values.Sizes());
            if (er.values.IsForged() && er.values.Sizes() == el.values.Sizes()) {
                const auto* x = static_cast<const double*>(er.values.Origin());
                const auto* y = static_cast<const double*>(el.values.Origin());
                const std::size_t n = er.values.NumberOfPixels();
                FV_CHECK(sameValues(std::vector<double>(x, x + n), std::vector<double>(y, y + n)));
            }
        }

        const RoiStats sr = roiStats(remote, area, 0);
        const RoiStats sl = roiStats(local, area, 0);
        FV_CHECK(sr.count == sl.count && sr.pixels == sl.pixels && sr.mean == sl.mean && sr.median == sl.median);
        if (fv::test::failureCount() > before) std::cerr << "  (in: " << what << ")\n";
    };
    check("as stored");

    // The viewer's trims and hidden layers apply on the server.
    for (Frame* f : {&remote, &local}) {
        f->layers()[0].crop = PixelRect{40, 200, 20, 150};
        f->layers()[1].visible = false;
    }
    check("trimmed, b hidden");
    FV_CHECK(frameHistogram(remote, 0, std::nullopt, {}).histogram.total == 161 * 131);

    // Mismatches and limits are the server's errors.
    FV_CHECK_THROWS(frameRaster(remote, 1), RemoteError);   // one plane
    FrameQuery q = frameQuery("m", remote, 0);
    FV_CHECK(errorCode([&] { client.raster(q, 100); }) == RemoteError::Code::BadRequest);
    FV_CHECK(client.raster(q, 161 * 131).valid == 161 * 131);
    SpectralSpec bad;
    bad.method = SpectralMethod::Welch;
    bad.segment = 1;
    FV_CHECK(errorCode([&] { client.spectral(q, bad); }) == RemoteError::Code::BadRequest);
    q.layers[1].name = "x";
    FV_CHECK(errorCode([&] { client.histogram(q, {}); }) == RemoteError::Code::BadRequest);
    q.layers.pop_back();
    FV_CHECK(errorCode([&] { client.areaStats(q, Region::pixelRect("r", 0, 1, 0, 1)); }) ==
             RemoteError::Code::BadRequest);
    q.layers.clear();   // as stored
    FV_CHECK(client.histogram(q, {}).histogram.total == 280 * 200 + 100 * 200);
    q.target = "nope";
    FV_CHECK(errorCode([&] { client.profile(q, 0, 0, 5, 5); }) == RemoteError::Code::NotFound);

    // A server without analyses (an older one) says so.
    struct Plain : TargetStore {
        FrameHistogram histogram(const FrameQuery& query, const HistogramSpec& spec) override {
            return RemoteApi::histogram(query, spec);
        }
    } plain;
    FV_CHECK(errorCode([&] { plain.histogram({}, {}); }) == RemoteError::Code::Unsupported);
}

/// A float32 (rows, columns) .npy file with values 0, 1, 2, ...
void writeNpy(const fs::path& path, int rows, int columns, float offset = 0) {
    std::string header = "{'descr': '<f4', 'fortran_order': False, 'shape': (" + std::to_string(rows) + ", " +
                         std::to_string(columns) + "), }";
    while ((10 + header.size() + 1) % 64 != 0) header += ' ';
    header += '\n';
    std::ofstream out(path, std::ios::binary);
    out.write("\x93NUMPY\x01\x00", 8);
    const auto len = static_cast<std::uint16_t>(header.size());
    const char lenBytes[2] = {static_cast<char>(len & 0xff), static_cast<char>(len >> 8)};
    out.write(lenBytes, 2);
    out.write(header.data(), static_cast<std::streamsize>(header.size()));
    for (int i = 0; i < rows * columns; ++i) {
        const float v = offset + static_cast<float>(i);   // little-endian hosts only, as the tests run
        out.write(reinterpret_cast<const char*>(&v), sizeof v);
    }
}

/// An HDF5 file with two 2 x 3 float images (/a, /b: values +0, +100) and
/// a 1-D dataset (/v).
void writeHdf5(const fs::path& path) {
    const hid_t f = H5Fcreate(path.string().c_str(), H5F_ACC_TRUNC, H5P_DEFAULT, H5P_DEFAULT);
    FV_CHECK(f >= 0);
    const auto write = [f](const char* name, std::vector<hsize_t> dims, float offset) {
        const hid_t space = H5Screate_simple(static_cast<int>(dims.size()), dims.data(), nullptr);
        const hid_t d = H5Dcreate2(f, name, H5T_IEEE_F32LE, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
        hsize_t n = 1;
        for (hsize_t k : dims) n *= k;
        std::vector<float> v(n);
        for (hsize_t i = 0; i < n; ++i) v[i] = offset + static_cast<float>(i);
        FV_CHECK(H5Dwrite(d, H5T_NATIVE_FLOAT, H5S_ALL, H5S_ALL, H5P_DEFAULT, v.data()) >= 0);
        H5Dclose(d);
        H5Sclose(space);
    };
    write("a", {2, 3}, 0);
    write("b", {2, 3}, 100);
    write("v", {5}, 0);
    // A group with an attribute and a dataset inside.
    const hid_t g = H5Gcreate2(f, "grp", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    const hid_t space = H5Screate(H5S_SCALAR);
    const hid_t attr = H5Acreate2(g, "gain", H5T_NATIVE_INT, space, H5P_DEFAULT, H5P_DEFAULT);
    const int gain = 4;
    H5Awrite(attr, H5T_NATIVE_INT, &gain);
    H5Aclose(attr);
    H5Sclose(space);
    const hsize_t one[1] = {2};
    const hid_t inner = H5Screate_simple(1, one, nullptr);
    H5Dclose(H5Dcreate2(g, "inside", H5T_IEEE_F32LE, inner, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT));
    H5Sclose(inner);
    H5Gclose(g);
    H5Fclose(f);
}

void testFileTargets() {
    TargetStore store;
    std::vector<std::pair<std::string, TargetEvent>> events;
    std::vector<std::string> regionEvents;
    store.setListener([&](const std::string& t, TargetEvent e) { events.emplace_back(t, e); });
    store.setRegionsListener([&](const std::string& t) { regionEvents.push_back(t); });

    // A file's frame, with its settings, ROIs and regions.
    Metadata md;
    md.append({"DATASEC", "[2:7,1:6]", ""});
    Frame frame = TargetStore::buildFrame({"x", {layer("AMPE", filled(8, 6, 1), md)}, "", false, false});
    frame.layers()[0].label = "5E";
    FileTarget from;
    from.file = "/data/flat_001.fits";
    from.hdu = 1;
    from.settings.trims = std::vector<Trim>{{TrimMode::ShowOnly, "DATASEC"}};
    Region roi = Region::pixelRect("roi1", 1, 3, 1, 3);
    roi.source = "whatever";
    from.rois = {roi};
    from.regions = {Region::pixelRect("star", 0, 1, 0, 1)};
    FV_CHECK(store.freeName("flat_001") == "flat_001");
    store.addFileFrame("flat_001", frame, from);
    const Target* t = store.find("flat_001");
    FV_CHECK(t && t->file == "/data/flat_001.fits" && t->fileHdu == 1);
    FV_CHECK(t && t->settings.trims && t->settings.trims->size() == 1);
    FV_CHECK(t && t->rois.size() == 1 && t->rois[0].source == kRoiSource && t->remoteRegions.size() == 1);
    FV_CHECK(t && t->frame.layers()[0].label == "5E");
    FV_CHECK(store.displayed() == "flat_001");
    FV_CHECK((events == std::vector<std::pair<std::string, TargetEvent>>{{"flat_001", TargetEvent::Added},
                                                                        {"flat_001", TargetEvent::Settings},
                                                                        {"flat_001", TargetEvent::Displayed}}));
    FV_CHECK(regionEvents == std::vector<std::string>{"flat_001"});
    FV_CHECK(store.targets().at(0).source == "file:/data/flat_001.fits" && store.targets().at(0).hdu == 1);
    FV_CHECK_THROWS(store.addFileFrame("", frame, from), RemoteError);
    // A whole exposure keeps its files, also while one entry is shown.
    FileTarget exposure = from;
    exposure.mosaicFiles = {"/data/flat_001.fits", "/data/flat_002.fits"};
    store.addFileFrame("exposure", frame, exposure, false);
    FV_CHECK(store.find("exposure") && store.find("exposure")->mosaicFiles.size() == 2);
    store.closeTarget("exposure");
    events.clear();
    regionEvents.clear();

    // Names: the same file and entry is free (replaced), anything else is not.
    FV_CHECK(store.freeName("flat_001", "/data/flat_001.fits", 1) == "flat_001");
    FV_CHECK(store.freeName("flat_001", "/data/flat_001.fits", 2) == "flat_001 (2)");
    FV_CHECK(store.freeName("flat_001", "/other/flat_001.fits", 1) == "flat_001 (2)");
    FV_CHECK(store.freeName("flat_001") == "flat_001 (2)");
    store.addFileFrame("flat_001 (2)", frame, {"/other/flat_001.fits", std::nullopt, {}, {}, {}, {}}, false);
    FV_CHECK(store.freeName("flat_001") == "flat_001 (3)");
    FV_CHECK(store.displayed() == "flat_001");   // not displayed: the window keeps what it shows

    // Renaming: the shown one follows, events say what happened.
    events.clear();
    store.renameTarget("flat_001", "flat1");
    FV_CHECK(!store.find("flat_001") && store.find("flat1") && store.displayed() == "flat1");
    FV_CHECK(store.find("flat1")->rois.size() == 1);   // its things go with it
    FV_CHECK((events == std::vector<std::pair<std::string, TargetEvent>>{{"flat_001", TargetEvent::Removed},
                                                                        {"flat1", TargetEvent::Added},
                                                                        {"flat1", TargetEvent::Displayed}}));
    events.clear();
    store.renameTarget("flat_001 (2)", "flat2");   // not shown: no Displayed
    FV_CHECK(events.size() == 2 && store.displayed() == "flat1");
    store.renameTarget("flat2", "flat2");          // the same name: nothing
    FV_CHECK(events.size() == 2);
    FV_CHECK_THROWS(store.renameTarget("flat2", "flat1"), RemoteError);   // taken
    FV_CHECK_THROWS(store.renameTarget("flat2", ""), RemoteError);
    FV_CHECK(errorCode([&] { store.renameTarget("nope", "x"); }) == RemoteError::Code::NotFound);
    FV_CHECK(store.data("flat2", "").size() == 1);   // reachable by the new name
}

void testFileHdus() {
    const fs::path dir = tempDir("hdus");
    const fs::path root = dir / "data";
    fs::create_directories(root);
    const fs::path h5 = root / "pair.h5";
    writeHdf5(h5);
    writeNpy(root / "one.npy", 3, 4);

    TargetStore none;
    FV_CHECK(errorCode([&] { none.listHdus(h5.string()); }) == RemoteError::Code::Unsupported);

    TargetStore store;
    store.setFileRoots({root});
    const HduListing l = store.listHdus(h5.string());
    FV_CHECK(l.path == fs::canonical(h5).string());
    int a = -1, b = -1, v = -1;
    for (const io::ImageFileEntry& e : l.hdus) {
        if (e.extName == "/a") a = e.index;
        if (e.extName == "/b") b = e.index;
        if (e.extName == "/v") v = e.index;
    }
    FV_CHECK(a >= 0 && b >= 0 && v >= 0);
    FV_CHECK(l.hdus[static_cast<std::size_t>(a)].axes == (std::vector<long long>{3, 2}));
    FV_CHECK((l.mosaic == std::vector<int>{std::min(a, b), std::max(a, b)}));   // the 2-D images only
    const HduListing single = store.listHdus((root / "one.npy").string());
    FV_CHECK(single.hdus.size() == 1 && single.mosaic.size() == 1);
    FV_CHECK(errorCode([&] { store.listHdus((dir / "outside.h5").string()); }) == RemoteError::Code::NotFound);
    FV_CHECK(errorCode([&] { store.listHdus(root.string()); }) == RemoteError::Code::BadRequest);

    // Both images as one frame; then each on its own, under the same name;
    // then the frame again.
    TargetSummary s = store.openFile({h5.string(), "", {}, {}});
    FV_CHECK(s.name == "pair.h5" && s.layers.size() == 2 && !s.hdu);
    s = store.openFile({h5.string(), "pair.h5", b, {}});
    FV_CHECK(s.name == "pair.h5" && s.layers.size() == 1 && s.hdu == b && store.all().size() == 1);
    const Layer& only = store.find("pair.h5")->frame.layers()[0];
    FV_CHECK(only.width() == 3 && only.height() == 2 && store.find("pair.h5")->fileHdu == b);
    s = store.openFile({h5.string(), "pair.h5", {}, {}});
    FV_CHECK(s.layers.size() == 2 && !s.hdu);
    FV_CHECK(store.openFile({(root / "one.npy").string(), "", {}, {}}).hdu == 0);   // one image: that entry
    FV_CHECK(errorCode([&] { store.openFile({h5.string(), "pair.h5", 9, {}}); }) == RemoteError::Code::BadRequest);
    // A script showing into the file's target: no longer the file's.
    store.show({"pair.h5", {layer("x", ramp(2, 2, 0))}, "", false, false});
    for (const TargetSummary& t : store.targets())
        if (t.name == "pair.h5") FV_CHECK(t.source == "remote" && !t.hdu);

    // Over the wire.
    ServerOptions options;
    options.runtimeDir = dir / "runtime";
    RemoteServer server(store, {}, options);
    RemoteClient client(server.connection(), std::chrono::milliseconds(5000));
    const HduListing w = client.listHdus(h5.string());
    FV_CHECK(w.hdus.size() == l.hdus.size() && w.mosaic == l.mosaic);
    for (std::size_t i = 0; i < w.hdus.size(); ++i) {
        FV_CHECK(w.hdus[i].index == l.hdus[i].index && w.hdus[i].extName == l.hdus[i].extName);
        FV_CHECK(w.hdus[i].axes == l.hdus[i].axes && w.hdus[i].kind == l.hdus[i].kind);
        FV_CHECK(w.hdus[i].describe() == l.hdus[i].describe());
        FV_CHECK(w.hdus[i].parent == l.hdus[i].parent);   // the tree too
    }
    int grp = -1, inside = -1;
    for (const io::ImageFileEntry& e : w.hdus) {
        if (e.extName == "/grp") grp = e.index;
        if (e.extName == "/grp/inside") inside = e.index;
    }
    FV_CHECK(grp > 0 && inside == grp + 1 && w.hdus[static_cast<std::size_t>(inside)].parent == grp);
    FV_CHECK(w.hdus[0].extName == "/" && w.hdus[0].parent == -1 && w.hdus[static_cast<std::size_t>(grp)].parent == 0);
    // Headers: by number, by name, and entry 0 (the root) by default.
    FV_CHECK(client.readHeader({h5.string(), std::nullopt, "/grp"}).value("gain") == "4");
    FV_CHECK(client.readHeader({h5.string(), grp, ""}).value("PATH") == "/grp");
    FV_CHECK(client.readHeader({h5.string(), std::nullopt, ""}).value("PATH") == "/");
    FV_CHECK(errorCode([&] { client.readHeader({h5.string(), std::nullopt, "/nope"}); }) == RemoteError::Code::BadRequest);
    // Opening by name.
    FV_CHECK(client.openFile({h5.string(), "byname", std::nullopt, "/b"}).hdu == b);
    FV_CHECK(client.openFile({h5.string(), "wire", a, {}}).hdu == a);
    bool listed = false;
    for (const TargetSummary& t : client.targets())
        if (t.name == "wire") listed = t.hdu == a && t.source == "file:" + fs::canonical(h5).string();
    FV_CHECK(listed);
    FV_CHECK(errorCode([&] { client.listHdus(dir.string()); }) == RemoteError::Code::BadRequest);
    std::error_code ec;
    fs::remove_all(dir, ec);
}

/// An HDF5 file of one table, "/cat", and no image.
void writeTableOnly(const fs::path& path) {
    const hid_t f = H5Fcreate(path.string().c_str(), H5F_ACC_TRUNC, H5P_DEFAULT, H5P_DEFAULT);
    const hid_t type = H5Tcreate(H5T_COMPOUND, 2 * sizeof(double));
    H5Tinsert(type, "x", 0, H5T_NATIVE_DOUBLE);
    H5Tinsert(type, "y", sizeof(double), H5T_NATIVE_DOUBLE);
    const hsize_t rows = 3;
    const hid_t space = H5Screate_simple(1, &rows, nullptr);
    const hid_t d = H5Dcreate2(f, "cat", type, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    const double v[6] = {1, 2, 3, 4, 5, 6};
    FV_CHECK(H5Dwrite(d, type, H5S_ALL, H5S_ALL, H5P_DEFAULT, v) >= 0);
    H5Dclose(d);
    H5Sclose(space);
    H5Tclose(type);
    H5Fclose(f);
}

// A file with only tables opens as a target with an empty frame, its table
// the entry shown.
void testTableOnlyFiles() {
    const fs::path dir = tempDir("tables");
    const fs::path cat = dir / "cat.h5";
    writeTableOnly(cat);
    writeNpy(dir / "one.npy", 3, 4);
    TargetStore store;
    store.setFileRoots({dir});
    {
        const auto file = io::openImageFile(cat.string());
        const int table = file->firstTableHdu();
        FV_CHECK(table >= 0 && file->defaultImageHdu() < 0);
        FV_CHECK(TargetStore::entryToOpen(*file, {}, "", true) == table);
        FV_CHECK(TargetStore::entryToOpen(*file, {}, "", false) == table);
        FV_CHECK(TargetStore::entryToOpen(*file, {}, "/cat", true) == table);
        FV_CHECK(errorCode([&] { TargetStore::entryToOpen(*file, {}, "/dog", true); }) == RemoteError::Code::BadRequest);
        const TargetSummary s = store.openFile({cat.string(), "", {}, {}});
        FV_CHECK(s.name == "cat.h5" && s.hdu == table && s.layers.empty());
        FV_CHECK(store.displayed() == "cat.h5" && store.find("cat.h5")->frame.empty());
        FV_CHECK(store.openFile({cat.string() + "[/cat]", "", {}, {}}).hdu == table);
    }
    ServerOptions options;
    options.publishConnectionFile = false;
    RemoteServer server(store, {}, options);
    RemoteClient client(server.connection(), std::chrono::milliseconds(5000));
    const TargetSummary s = client.openFile({cat.string(), "wire", {}, {}});
    FV_CHECK(s.hdu && s.layers.empty() && s.source.starts_with("file:"));
    FV_CHECK(client.geometry("wire").empty());
    client.frameSettings("wire");   // a viewer showing it asks; must not fail
    FV_CHECK(client.openFile({(dir / "one.npy").string(), "wire", {}, {}}).layers.size() == 1);
    std::error_code ec;
    fs::remove_all(dir, ec);
}

void testFiles() {
    const fs::path dir = tempDir("files");
    const fs::path root = dir / "data";
    fs::create_directories(root / "night1");
    fs::create_directories(dir / "outside");
    writeNpy(root / "night1" / "img.npy", 3, 4);
    writeNpy(dir / "outside" / "secret.npy", 2, 2);
    std::ofstream(root / "notes.txt", std::ios::binary) << "not an image\n";   // 13 bytes: no \r\n on Windows
    std::ofstream(root / ".hidden") << "x";
    std::error_code ec;
    fs::create_directory_symlink(dir / "outside", root / "escape", ec);   // may be refused (Windows)

    TargetStore none;
    FV_CHECK(errorCode([&] { none.listFiles(""); }) == RemoteError::Code::Unsupported);
    FV_CHECK(errorCode([&] { none.openFile({(root / "night1" / "img.npy").string(), "", {}, {}}); }) ==
             RemoteError::Code::Unsupported);

    TargetStore store;
    FV_CHECK_THROWS(store.setFileRoots({dir / "missing"}), std::runtime_error);
    store.setFileRoots({root, root / "night1" / ".." / "night1"});
    FV_CHECK(store.fileRoots().size() == 2 && store.fileRoots()[1] == fs::canonical(root / "night1"));

    FileListing l = store.listFiles("");
    FV_CHECK(l.path.empty() && l.roots.size() == 2 && l.entries.size() == 2 && l.entries[0].directory);
    l = store.listFiles(root.string());
    FV_CHECK(l.path == fs::canonical(root).string() && l.parent.empty());   // a root: no way up
    std::vector<std::string> names;
    for (const FileEntry& e : l.entries) names.push_back(e.name);
    const bool linked = !ec;
    FV_CHECK((names == (linked ? std::vector<std::string>{"escape", "night1", "notes.txt"}
                               : std::vector<std::string>{"night1", "notes.txt"})));   // dirs first, no dot-files
    FV_CHECK(l.entries.back().size == 13 && l.entries.back().modified > 1700000000);
    l = store.listFiles((root / "night1").string());
    FV_CHECK(l.entries.size() == 1 && l.entries[0].name == "img.npy" && !l.entries[0].directory);
    FV_CHECK(l.parent.empty());   // night1 is a root too

    // Outside the roots, by a path or through a link: refused.
    FV_CHECK(errorCode([&] { store.listFiles(dir.string()); }) == RemoteError::Code::BadRequest);
    FV_CHECK(errorCode([&] { store.listFiles((root / ".." / "outside").string()); }) ==
             RemoteError::Code::BadRequest);
    if (linked)
        FV_CHECK(errorCode([&] { store.openFile({(root / "escape" / "secret.npy").string(), "", {}, {}}); }) ==
                 RemoteError::Code::BadRequest);
    FV_CHECK(errorCode([&] { store.listFiles("relative/path"); }) == RemoteError::Code::BadRequest);
    FV_CHECK(errorCode([&] { store.listFiles((root / "nope").string()); }) == RemoteError::Code::NotFound);
    FV_CHECK(errorCode([&] { store.listFiles((root / "notes.txt").string()); }) == RemoteError::Code::BadRequest);

    // Opening: a target named after the file, source file:<path>.
    std::vector<std::pair<std::string, TargetEvent>> events;
    store.setListener([&](const std::string& t, TargetEvent e) { events.emplace_back(t, e); });
    const std::string img = (root / "night1" / "img.npy").string();
    TargetSummary s = store.openFile({img, "", {}, {}});
    FV_CHECK(s.name == "img.npy" && s.source == "file:" + fs::canonical(img).string() && s.layers.size() == 1);
    FV_CHECK(store.displayed() == "img.npy");
    const Target* t = store.find("img.npy");
    FV_CHECK(t && t->frame.layers()[0].width() == 4 && t->frame.layers()[0].height() == 3);
    FV_CHECK(!store.geometry("img.npy").empty());
    // Again (changed on disk): reloaded in place.
    writeNpy(root / "night1" / "img.npy", 5, 6, 100);
    s = store.openFile({img, "", {}, {}});
    FV_CHECK(s.name == "img.npy" && store.all().size() == 1 && store.find("img.npy")->frame.layers()[0].width() == 6);
    FV_CHECK(events.size() >= 2 && events.back().second == TargetEvent::Updated);
    // A script's target of that name is not replaced; the file gets another.
    store.show({"x.npy", {layer("a", ramp(2, 2, 0))}, "", false, false});
    writeNpy(root / "x.npy", 2, 2);
    FV_CHECK(store.openFile({(root / "x.npy").string(), "", {}, {}}).name == "x.npy (2)");
    FV_CHECK(store.openFile({img, "mine", 0, {}}).name == "mine");
    // Not an image, or no such entry.
    FV_CHECK(errorCode([&] { store.openFile({(root / "notes.txt").string(), "", {}, {}}); }) ==
             RemoteError::Code::BadRequest);
    FV_CHECK(errorCode([&] { store.openFile({img, "", 7, {}}); }) == RemoteError::Code::BadRequest);
    FV_CHECK(errorCode([&] { store.openFile({root.string(), "", {}, {}}); }) == RemoteError::Code::BadRequest);

    // Over the wire.
    ServerOptions options;
    options.runtimeDir = dir / "runtime";
    RemoteServer server(store, {}, options);
    RemoteClient client(server.connection(), std::chrono::milliseconds(5000));
    const FileListing w = client.listFiles((root / "night1").string());
    FV_CHECK(w.entries.size() == 1 && w.entries[0].size == fs::file_size(img) && w.roots.size() == 2);
    FV_CHECK(client.openFile({img, "wire", {}, {}}).name == "wire");
    FV_CHECK(errorCode([&] { client.listFiles(dir.string()); }) == RemoteError::Code::BadRequest);
    fs::remove_all(dir, ec);
}

// Image Math results that follow their inputs (DESIGN §7, step 4): without
// a task runner, recomputing happens at once.
void testMathRecompute() {
    TargetStore store;
    auto value = [&](const std::string& name) {
        const Target* t = store.find(name);
        return t ? t->frame.layers()[0].document->image().At(0, 0).As<double>() : -1.0;
    };
    store.show({"raw", {layer("", filled(4, 3, 10))}, "", false, false});
    store.show({"dark", {layer("", filled(4, 3, 1))}, "", false, false});
    MathCommand cmd;
    cmd.expression = "raw - dark";
    cmd.target = "clean";
    cmd.recompute = true;
    store.math(cmd);
    FV_CHECK_NEAR(value("clean"), 9, 0);
    FV_CHECK(store.find("clean")->recompute);
    FV_CHECK((store.find("clean")->inputs == std::vector<std::string>{"raw", "dark"}));

    // A chain: a result of a result.
    MathCommand twice;
    twice.expression = "clean * 2";
    twice.target = "twice";
    twice.recompute = true;
    store.math(twice);
    FV_CHECK_NEAR(value("twice"), 18, 0);

    // An input updated: both follow, and keep their own settings.
    store.find("clean")->display.colormap = "viridis";
    store.show({"raw", {layer("", filled(4, 3, 20))}, "", false, false});
    FV_CHECK_NEAR(value("clean"), 19, 0);
    FV_CHECK_NEAR(value("twice"), 38, 0);
    FV_CHECK(store.find("clean")->display.colormap == "viridis");
    FV_CHECK(store.find("clean")->expression == "raw - dark");

    // Without recompute, a result stays as computed.
    MathCommand once;
    once.expression = "raw + 1";
    once.target = "once";
    store.math(once);
    store.show({"raw", {layer("", filled(4, 3, 30))}, "", false, false});
    FV_CHECK_NEAR(value("once"), 21, 0);
    FV_CHECK_NEAR(value("clean"), 29, 0);

    // A loop is refused: raw computed from twice, which follows raw.
    MathCommand loop;
    loop.expression = "twice / 2";
    loop.target = "raw";
    loop.recompute = true;
    FV_CHECK_THROWS(store.math(loop), RemoteError);
    loop.recompute = false;
    store.math(loop);   // allowed: it does not follow
    FV_CHECK_THROWS(store.setRecompute("raw", true), RemoteError);
    store.show({"raw", {layer("", filled(4, 3, 30))}, "", false, false});   // shown anew: no longer a result

    // An input that no longer matches: the old result stays, with a note.
    store.show({"dark", {layer("", filled(5, 3, 1))}, "", false, false});
    FV_CHECK_NEAR(value("clean"), 29, 0);
    FV_CHECK(store.find("clean")->mathNote.find("not recomputed") != std::string::npos);
    store.show({"dark", {layer("", filled(4, 3, 2))}, "", false, false});
    FV_CHECK_NEAR(value("clean"), 28, 0);
    FV_CHECK(store.find("clean")->mathNote.empty());

    // A renamed input: the expression follows it, in backquotes if need be.
    store.renameTarget("dark", "dark frame");
    FV_CHECK(store.find("clean")->expression == "raw - `dark frame`");
    FV_CHECK((store.find("clean")->inputs == std::vector<std::string>{"raw", "dark frame"}));
    store.show({"dark frame", {layer("", filled(4, 3, 5))}, "", false, false});
    FV_CHECK_NEAR(value("clean"), 25, 0);
    // A bound label follows too.
    MathCommand bound;
    bound.expression = "A + 1";
    bound.bindings = {{"A", "dark frame"}};
    bound.target = "plus";
    store.math(bound);
    store.renameTarget("dark frame", "d");
    FV_CHECK(store.find("plus")->bindings.at("A") == "d" && store.find("plus")->expression == "A + 1");

    // Turned off and on, and now.
    store.setRecompute("clean", false);
    store.show({"raw", {layer("", filled(4, 3, 50))}, "", false, false});
    FV_CHECK_NEAR(value("clean"), 25, 0);
    store.recomputeNow("clean");
    FV_CHECK_NEAR(value("clean"), 45, 0);
    FV_CHECK_THROWS(store.setRecompute("raw", true), RemoteError);   // not a result
    store.setRecompute("clean", true);

    // A closed input stops it, keeping the result.
    store.closeTarget("d");
    FV_CHECK(!store.find("clean")->recompute);
    FV_CHECK(!store.find("clean")->mathNote.empty());
    FV_CHECK_NEAR(value("clean"), 45, 0);

    // With a task runner, jobs wait for it; latest wins per key.
    std::vector<std::pair<std::string, TargetStore::Job>> jobs;
    store.setTaskRunner([&](const std::string& key, TargetStore::Job job) { jobs.emplace_back(key, std::move(job)); });
    store.show({"dark", {layer("", filled(4, 3, 0))}, "", false, false});
    MathCommand later;
    later.expression = "raw - dark";
    later.target = "later";
    bool done = false;
    store.startMath(later, [&](const MathOutcome* out, const std::string&) { done = out && out->target; });
    FV_CHECK(!done && !store.find("later") && jobs.size() == 1 && jobs[0].first == "run:later");
    if (!jobs.empty()) jobs[0].second()();
    FV_CHECK(done);
    FV_CHECK_NEAR(value("later"), 50, 0);
    FV_CHECK_THROWS(store.startMath({"nothing + 1", "", {}, false, false, false}, {}), RemoteError);
}

int main() {
    fv::test::run("typestr", testTypestr);
    fv::test::run("decode contiguous (zero-copy)", testDecodeContiguousSharesBuffer);
    fv::test::run("decode origin upper", testDecodeOriginUpper);
    fv::test::run("decode byte-swapped", testDecodeByteSwapped);
    fv::test::run("decode strided", testDecodeStrided);
    fv::test::run("decode errors", testDecodeErrors);
    fv::test::run("encode", testEncode);
    fv::test::run("connection json", testConnectionJson);
    fv::test::run("connection files", testConnectionFiles);
    fv::test::run("find viewer", testFindViewer);
    fv::test::run("build frame", testBuildFrame);
    fv::test::run("target store", testTargetStore);
    fv::test::run("rois", testRois);
    fv::test::run("planes and view", testPlanesAndView);
    fv::test::run("frame settings", testFrameSettings);
    fv::test::run("frame settings over the server", testFrameSettingsOverServer);
    fv::test::run("colour maps over the server", testColorMapsOverServer);
    fv::test::run("server", testServer);
    fv::test::run("open in window", testOpenInWindow);
    fv::test::run("server latest wins", testServerLatestWins);
    fv::test::run("server refuses non-local bind", testServerRefusesNonLocal);
    fv::test::run("tiles from the store", testTilesFromStore);
    fv::test::run("tiles over the server", testTilesOverServer);
    fv::test::run("remote frame", testRemoteFrame);
    fv::test::run("remote analyses", testRemoteAnalyses);
    fv::test::run("files", testFiles);
    fv::test::run("file entries", testFileHdus);
    fv::test::run("files of tables only", testTableOnlyFiles);
    fv::test::run("files as targets", testFileTargets);
    fv::test::run("math recompute", testMathRecompute);
    return fv::test::report();
}
