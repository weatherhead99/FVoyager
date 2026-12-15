// Remote API: array codec, connection files, target store and the ZeroMQ
// server end to end through RemoteClient.

#include "testing.h"

#include "fv/core/remote/ArrayCodec.h"
#include "fv/core/remote/ConnectionFile.h"
#include "fv/core/remote/RemoteClient.h"
#include "fv/core/remote/RemoteServer.h"
#include "fv/core/remote/TargetStore.h"

#include <zmq.hpp>
#include <zmq_addon.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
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
        FV_CHECK(back->protocolVersion == kProtocolVersion);
    }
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
    f = TargetStore::buildFrame(expl);
    FV_CHECK(f.layoutName() == "explicit");
    FV_CHECK(f.layers()[0].toFrame == Affine2D{});
    FV_CHECK_NEAR(f.layers()[1].toFrame.tx, 10, 0);
    FV_CHECK(f.layers()[1].crop.has_value());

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
    FV_CHECK_THROWS(store.setDisplay({"", 1.0, std::nullopt, "", "", ""}), RemoteError);
    FV_CHECK_THROWS(store.setDisplay({"", 5.0, 1.0, "", "", ""}), RemoteError);
    FV_CHECK_THROWS(store.setDisplay({"", std::nullopt, std::nullopt, "", "cubic", ""}), RemoteError);
    FV_CHECK_THROWS(store.setDisplay({"", std::nullopt, std::nullopt, "", "", "rainbow"}), RemoteError);
    FV_CHECK_THROWS(store.setDisplay({"nope", std::nullopt, std::nullopt, "", "", ""}), RemoteError);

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

void testWindowFrame() {
    // A frame the window has besides targets (an opened file).
    const Frame fileFrame = TargetStore::buildFrame({"f", {layer("", filled(5, 4, 7))}, "", false, false});
    TargetStore store;
    FV_CHECK_THROWS(store.data("", ""), RemoteError);   // nothing displayed, no source
    TargetStore::WindowFrame window{&fileFrame, true, ""};
    bool hasFile = true;
    store.setWindowFrameSource([&]() -> std::optional<TargetStore::WindowFrame> {
        return hasFile ? std::optional(window) : std::nullopt;
    });

    // Shown file, unnamed: reachable as the displayed data only, not listed.
    std::vector<LayerData> d = store.data("", "");
    FV_CHECK(d.size() == 1 && d[0].image.Size(0) == 5 && d[0].image.Size(1) == 4);
    FV_CHECK_NEAR(d[0].image.At(0, 0).As<double>(), 7, 0);
    FV_CHECK(store.regions("").empty());
    FV_CHECK_THROWS(store.data("", "nope"), RemoteError);
    FV_CHECK_THROWS(store.data("f", ""), RemoteError);
    FV_CHECK(store.targets().empty());

    // Named: reachable by name, listed with source "file".
    window.name = "raw";
    FV_CHECK_NEAR(store.data("raw", "")[0].image.At(0, 0).As<double>(), 7, 0);
    FV_CHECK(store.regions("raw").empty());
    auto list = store.targets();
    FV_CHECK(list.size() == 1 && list[0].name == "raw" && list[0].source == "file" && list[0].displayed);
    FV_CHECK_THROWS(store.setDisplay({"raw", 0.0, 1.0, "", "", ""}), RemoteError);   // read-only

    // A displayed target takes the empty name; the file keeps its own name.
    store.show({"t", {layer("", filled(3, 3, 1))}, "", false, false});
    window.shown = false;
    FV_CHECK_NEAR(store.data("", "")[0].image.At(0, 0).As<double>(), 1, 0);
    FV_CHECK_NEAR(store.data("raw", "")[0].image.At(0, 0).As<double>(), 7, 0);
    list = store.targets();
    FV_CHECK(list.size() == 2 && list[1].name == "raw" && !list[1].displayed);

    // A target with the file's name wins over the file.
    store.show({"raw", {layer("", filled(3, 3, 2))}, "", false, false});
    FV_CHECK_NEAR(store.data("raw", "")[0].image.At(0, 0).As<double>(), 2, 0);
    FV_CHECK(store.targets().size() == 2);
    store.closeTarget("raw");
    FV_CHECK_NEAR(store.data("raw", "")[0].image.At(0, 0).As<double>(), 7, 0);

    // Back to the file on screen; then no file at all.
    store.clearDisplayed();
    window.shown = true;
    FV_CHECK_NEAR(store.data("", "")[0].image.At(0, 0).As<double>(), 7, 0);
    hasFile = false;
    FV_CHECK_THROWS(store.data("", ""), RemoteError);
    FV_CHECK_THROWS(store.data("raw", ""), RemoteError);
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
    fv::test::run("build frame", testBuildFrame);
    fv::test::run("target store", testTargetStore);
    fv::test::run("window frame", testWindowFrame);
    fv::test::run("server", testServer);
    fv::test::run("server latest wins", testServerLatestWins);
    fv::test::run("server refuses non-local bind", testServerRefusesNonLocal);
    return fv::test::report();
}
