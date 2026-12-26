#include "fv/core/remote/RemoteServer.h"

#include "ProtoConvert.h"
#include "fv/core/ColorMapLibrary.h"
#include "fv/core/TileSource.h"

#include <zmq.hpp>
#include <zmq_addon.hpp>

#include <atomic>
#include <chrono>
#include <deque>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <utility>

namespace fv::remote {

RemoteApi::~RemoteApi() = default;

std::vector<LayerInfo> RemoteApi::geometry(const std::string&) {
    throw RemoteError(RemoteError::Code::Unsupported, "this server does not serve geometry");
}

std::vector<TileData> RemoteApi::tiles(const TilesCommand&) {
    throw RemoteError(RemoteError::Code::Unsupported, "this server does not serve tiles");
}

FrameHistogram RemoteApi::histogram(const FrameQuery&, const HistogramSpec&) {
    throw RemoteError(RemoteError::Code::Unsupported, "this server does not compute histograms");
}

LineProfile RemoteApi::profile(const FrameQuery&, double, double, double, double, double, ProfileReduce) {
    throw RemoteError(RemoteError::Code::Unsupported, "this server does not compute profiles");
}

FrameRaster RemoteApi::raster(const FrameQuery&, std::size_t) {
    throw RemoteError(RemoteError::Code::Unsupported, "this server does not send rasters");
}

SpectralEstimate RemoteApi::spectral(const FrameQuery&, const SpectralSpec&) {
    throw RemoteError(RemoteError::Code::Unsupported, "this server does not compute power spectra");
}

RoiStats RemoteApi::areaStats(const FrameQuery&, const Region&) {
    throw RemoteError(RemoteError::Code::Unsupported, "this server does not compute area statistics");
}

FileListing RemoteApi::listFiles(const std::string&) {
    throw RemoteError(RemoteError::Code::Unsupported, "this server serves no files (fvoyager-server --root does)");
}

FrameSettingsState RemoteApi::frameSettings(const std::string&) {
    throw RemoteError(RemoteError::Code::Unsupported, "this viewer has no target settings");
}

void RemoteApi::setFrameSettings(const FrameSettingsCommand&) {
    throw RemoteError(RemoteError::Code::Unsupported, "this viewer has no target settings");
}

TargetSummary RemoteApi::openFile(const OpenFileCommand&) {
    throw RemoteError(RemoteError::Code::Unsupported, "this server serves no files (fvoyager-server --root does)");
}

MathOutcome RemoteApi::math(const MathCommand&) {
    throw RemoteError(RemoteError::Code::Unsupported, "this viewer has no Image Math");
}

HduListing RemoteApi::listHdus(const std::string&) {
    throw RemoteError(RemoteError::Code::Unsupported, "this server serves no files (fvoyager-server --root does)");
}

ViewsState RemoteApi::views(const ViewsCommand&) {
    throw RemoteError(RemoteError::Code::Unsupported, "this server has no window, so no views");
}

Metadata RemoteApi::readHeader(const HeaderCommand&) {
    throw RemoteError(RemoteError::Code::Unsupported, "this server serves no files (fvoyager-server --root does)");
}

FrameQuery frameQuery(std::string target, const Frame& frame, std::size_t plane, std::optional<Region> area) {
    FrameQuery q;
    q.target = std::move(target);
    q.plane = plane;
    q.area = std::move(area);
    for (const Layer& layer : frame.layers()) q.layers.push_back(LayerState{layer.name, layer.visible, layer.crop});
    return q;
}

using namespace detail;

namespace {

ShowCommand decodeShow(const fvpb::ShowRequest& req, std::vector<zmq::message_t>& frames, std::size_t first) {
    if (req.target().empty()) throw RemoteError(RemoteError::Code::BadRequest, "show needs a target name");
    if (req.arrays_size() == 0) throw RemoteError(RemoteError::Code::BadRequest, "show needs at least one array");
    ShowCommand cmd;
    cmd.target = req.target();
    cmd.layout = req.layout();
    cmd.resetView = req.reset_view();
    cmd.resetLevels = req.reset_levels();
    // Decoding (copies, byte swaps) happens here on the server thread.
    cmd.layers = decodeLayers(req.arrays(), frames, first);
    return cmd;
}

bool keysEqual(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i) diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    return diff == 0;
}

int endpointPort(const std::string& endpoint) {
    const auto colon = endpoint.rfind(':');
    return colon == std::string::npos ? 0 : std::stoi(endpoint.substr(colon + 1));
}

bool isLoopback(const std::string& host) { return host == "127.0.0.1" || host == "localhost"; }

// Where a reply goes: the ROUTER identity, plus an empty delimiter frame for
// REQ clients (DEALER clients, like the Python one, send none).
struct Envelope {
    std::string identity;
    bool delimiter = false;
};

struct Outgoing {
    enum class Kind { Reply, Event, DataDone } kind = Kind::Reply;
    std::vector<zmq::message_t> frames;
    std::string target;   ///< DataDone
};

Outgoing makeReply(const Envelope& env, const fvpb::Reply& reply, std::vector<zmq::message_t> buffers = {}) {
    Outgoing out;
    out.frames.emplace_back(env.identity.data(), env.identity.size());
    if (env.delimiter) out.frames.emplace_back();
    out.frames.push_back(serialize(reply));
    for (zmq::message_t& b : buffers) out.frames.push_back(std::move(b));
    return out;
}

Outgoing makeError(const Envelope& env, std::uint64_t id, fvpb::Error::Code code, const std::string& message) {
    fvpb::Reply reply;
    reply.set_id(id);
    reply.mutable_error()->set_code(code);
    reply.mutable_error()->set_message(message);
    return makeReply(env, reply);
}

// State shared with tasks queued on the host thread; may outlive the server.
struct Shared {
    zmq::context_t context;
    zmq::socket_t wakeSend;
    std::mutex mutex;
    std::deque<Outgoing> outbox;
    std::atomic<bool> closed{false};

    void push(Outgoing out) {
        std::lock_guard lock(mutex);
        if (closed) return;
        outbox.push_back(std::move(out));
        wakeLocked();
    }
    void wake() {
        std::lock_guard lock(mutex);
        wakeLocked();
    }
    std::deque<Outgoing> take() {
        std::lock_guard lock(mutex);
        return std::exchange(outbox, {});
    }

private:
    void wakeLocked() {
        try {
            wakeSend.send(zmq::message_t(), zmq::send_flags::dontwait);
        } catch (const zmq::error_t&) {
        }
    }
};

} // namespace

struct RemoteServer::Impl {
    Impl(RemoteApi& a, Dispatcher d) : api(a), dispatcher(std::move(d)) {}

    RemoteApi& api;
    Dispatcher dispatcher;
    std::shared_ptr<Shared> shared = std::make_shared<Shared>();
    // Sockets after `shared`: closed before its context terminates.
    zmq::socket_t router, pull, pub, wakeRecv;
    ConnectionInfo info;
    ConnectionFile file;
    std::thread thread;
    std::atomic<bool> stopping{false};
    std::function<void(const std::vector<std::string>&)> openInWindow;   // called on the host thread

    std::atomic<std::uint64_t> requests{0}, shows{0}, dropped{0}, rejected{0};

    // Server thread only.
    struct PendingShow {
        fvpb::Request request;
        std::vector<zmq::message_t> frames;
    };
    std::map<std::string, PendingShow> pendingData;
    std::set<std::string> inflight;

    void run();
    void handleCommand();
    void drainData();
    void startShow(const std::string& target);
    void flushOutbox();
    void sendNow(Outgoing out);

    // Runs `work` on the host thread and sends its result.
    template <typename Work>
    void onHost(Work work) {
        auto task = [shared = shared, work = std::move(work)]() mutable {
            if (shared->closed) return;
            shared->push(work());
        };
        if (dispatcher) dispatcher(std::move(task));
        else task();
    }

    // Host-thread call with a reply; exceptions become Error replies.
    template <typename Fn>
    void hostCall(Envelope env, std::uint64_t id, Fn fn) {
        onHost([env = std::move(env), id, fn = std::move(fn)]() mutable -> Outgoing {
            try {
                fvpb::Reply reply;
                reply.set_id(id);
                std::vector<zmq::message_t> buffers;
                fn(reply, buffers);
                return makeReply(env, reply, std::move(buffers));
            } catch (const RemoteError& e) {
                return makeError(env, id, toPb(e.code()), e.what());
            } catch (const ArrayError& e) {
                return makeError(env, id, fvpb::Error::UNSUPPORTED, e.what());
            } catch (const std::exception& e) {
                return makeError(env, id, fvpb::Error::INTERNAL, e.what());
            }
        });
    }
};

RemoteServer::RemoteServer(RemoteApi& api, Dispatcher dispatcher, ServerOptions options)
    : impl_(std::make_unique<Impl>(api, std::move(dispatcher))) {
    Impl& d = *impl_;
    d.openInWindow = std::move(options.openInWindow);
    if (!isLoopback(options.bindHost))
        throw std::runtime_error("binding to '" + options.bindHost +
                                 "' needs CURVE encryption, which is not implemented yet; "
                                 "use an SSH tunnel to reach a remote viewer");

    zmq::context_t& ctx = d.shared->context;
    auto bind = [&](zmq::socket_t& s, zmq::socket_type type, int port, int receiveHwm) {
        s = zmq::socket_t(ctx, type);
        s.set(zmq::sockopt::linger, 0);
        if (receiveHwm > 0) s.set(zmq::sockopt::rcvhwm, receiveHwm);
        s.bind("tcp://127.0.0.1:" + (port > 0 ? std::to_string(port) : std::string("*")));
        return endpointPort(s.get(zmq::sockopt::last_endpoint));
    };
    const int commandPort = bind(d.router, zmq::socket_type::router, options.commandPort, 0);
    // Small queue: streaming senders wait instead of piling up stale frames.
    const int dataPort = bind(d.pull, zmq::socket_type::pull, options.dataPort, 2);
    const int eventPort = bind(d.pub, zmq::socket_type::pub, options.eventPort, 0);

    const std::string wakeAddress = "inproc://fv-remote-wake";
    d.wakeRecv = zmq::socket_t(ctx, zmq::socket_type::pair);
    d.wakeRecv.set(zmq::sockopt::linger, 0);
    d.wakeRecv.bind(wakeAddress);
    d.shared->wakeSend = zmq::socket_t(ctx, zmq::socket_type::pair);
    d.shared->wakeSend.set(zmq::sockopt::linger, 0);
    d.shared->wakeSend.connect(wakeAddress);

    ConnectionInfo info;
    info.name = options.name;
    info.host = "127.0.0.1";
    info.commandPort = commandPort;
    info.dataPort = dataPort;
    info.eventPort = eventPort;
    info.key = options.key;
    info.server = options.serverName;
    info.window = options.window;
    if (options.publishConnectionFile) {
        const auto dir = options.runtimeDir.empty() ? defaultRuntimeDirectory() : options.runtimeDir;
        d.file = ConnectionFile::publish(dir, std::move(info));
        d.info = d.file.info();
    } else {
        if (info.name.empty()) info.name = std::string(kDefaultViewerName);
        if (info.key.empty()) info.key = generateKey();
        info.pid = currentProcessId();
        info.started = secondsSinceEpoch();
        d.info = std::move(info);
    }

    d.thread = std::thread([&d] { d.run(); });
}

RemoteServer::~RemoteServer() {
    Impl& d = *impl_;
    d.shared->closed = true;
    d.stopping = true;
    d.shared->wake();
    if (d.thread.joinable()) d.thread.join();
    d.file.remove();
}

const ConnectionInfo& RemoteServer::connection() const { return impl_->info; }

std::filesystem::path RemoteServer::connectionFilePath() const { return impl_->file.path(); }

void RemoteServer::notifyTarget(const std::string& target, TargetEvent event, const std::string& view) {
    fvpb::Event e;
    e.mutable_target_changed()->set_target(target);
    e.mutable_target_changed()->set_kind(toPb(event));
    e.mutable_target_changed()->set_view(view);
    Outgoing out;
    out.kind = Outgoing::Kind::Event;
    out.frames.push_back(serialize(e));
    impl_->shared->push(std::move(out));
}

void RemoteServer::notifyRegions(const std::string& target) {
    fvpb::Event e;
    e.mutable_regions_changed()->set_target(target);
    Outgoing out;
    out.kind = Outgoing::Kind::Event;
    out.frames.push_back(serialize(e));
    impl_->shared->push(std::move(out));
}

RemoteServer::Stats RemoteServer::stats() const {
    return {impl_->requests.load(), impl_->shows.load(), impl_->dropped.load(), impl_->rejected.load()};
}

// --- server thread ------------------------------------------------------------

void RemoteServer::Impl::run() {
    std::vector<zmq::pollitem_t> items{
        {router.handle(), 0, ZMQ_POLLIN, 0},
        {pull.handle(), 0, ZMQ_POLLIN, 0},
        {wakeRecv.handle(), 0, ZMQ_POLLIN, 0},
    };
    while (!stopping) {
        try {
            zmq::poll(items, std::chrono::milliseconds(-1));
            if (items[2].revents & ZMQ_POLLIN) {
                zmq::message_t m;
                while (wakeRecv.recv(m, zmq::recv_flags::dontwait)) {
                }
            }
            if (stopping) break;
            if (items[0].revents & ZMQ_POLLIN) handleCommand();
            if (items[1].revents & ZMQ_POLLIN) drainData();
            flushOutbox();
        } catch (const zmq::error_t& e) {
            if (e.num() == ETERM) break;
            ++rejected;   // e.g. a reply to a vanished client; keep serving
        }
    }
}

void RemoteServer::Impl::sendNow(Outgoing out) {
    switch (out.kind) {
    case Outgoing::Kind::Reply:
        ++requests;
        zmq::send_multipart(router, out.frames, zmq::send_flags::dontwait);
        break;
    case Outgoing::Kind::Event:
        zmq::send_multipart(pub, out.frames, zmq::send_flags::dontwait);
        break;
    case Outgoing::Kind::DataDone:
        inflight.erase(out.target);
        if (pendingData.count(out.target)) startShow(out.target);
        break;
    }
}

void RemoteServer::Impl::flushOutbox() {
    // A DataDone may start a show whose (inline) result lands in the outbox again.
    for (int rounds = 0; rounds < 64; ++rounds) {
        std::deque<Outgoing> batch = shared->take();
        if (batch.empty()) return;
        for (Outgoing& out : batch) sendNow(std::move(out));
    }
    shared->wake();   // more left: come back after polling the sockets
}

void RemoteServer::Impl::handleCommand() {
    for (int n = 0; n < 64; ++n) {
        std::vector<zmq::message_t> frames;
        if (!zmq::recv_multipart(router, std::back_inserter(frames), zmq::recv_flags::dontwait)) return;
        if (frames.size() < 2) {
            ++rejected;
            continue;
        }
        Envelope env{frames[0].to_string(), false};
        std::size_t body = 1;
        if (frames[1].size() == 0 && frames.size() > 2) {
            env.delimiter = true;
            body = 2;
        }

        fvpb::Request req;
        if (!req.ParseFromArray(frames[body].data(), static_cast<int>(frames[body].size()))) {
            ++rejected;
            sendNow(makeError(env, 0, fvpb::Error::BAD_REQUEST, "malformed request"));
            continue;
        }
        const std::uint64_t id = req.id();
        if (!keysEqual(req.key(), info.key)) {
            ++rejected;
            sendNow(makeError(env, id, fvpb::Error::UNAUTHORIZED, "wrong or missing key"));
            continue;
        }

        RemoteApi* a = &api;
        switch (req.body_case()) {
        case fvpb::Request::kHello: {
            fvpb::Reply reply;
            reply.set_id(id);
            fvpb::HelloReply* h = reply.mutable_hello();
            h->set_protocol_version(kProtocolVersion);
            h->set_server(info.server);
            h->set_viewer_name(info.name);
            sendNow(makeReply(env, reply));
            break;
        }
        case fvpb::Request::kListColorMaps: {
            // Answered here: the library is the process's, and safe to read from this thread.
            fvpb::Reply reply;
            reply.set_id(id);
            fvpb::ColorMapList* list = reply.mutable_color_maps();
            const auto library = ColorMapLibrary::shared();
            for (const std::string& name : ColorMap::presetNames()) list->add_presets(name);
            for (const std::string& name : library->ownNames()) list->add_own(name);
            sendNow(makeReply(env, reply));
            break;
        }
        case fvpb::Request::kOpenInWindow: {
            if (!openInWindow) {
                sendNow(makeError(env, id, fvpb::Error::UNSUPPORTED, "this server has no window to open files in"));
                break;
            }
            // Answered here, before the host thread hears of it: however busy
            // that is, a viewer that is alive replies at once.
            fvpb::Reply reply;
            reply.set_id(id);
            reply.mutable_ack();
            sendNow(makeReply(env, reply));
            std::vector<std::string> files(req.open_in_window().files().begin(), req.open_in_window().files().end());
            if (files.empty()) break;
            auto task = [shared = shared, open = openInWindow, files = std::move(files)] {
                if (!shared->closed) open(files);
            };
            if (dispatcher) dispatcher(std::move(task));
            else task();
            break;
        }
        case fvpb::Request::kShow: {
            ShowCommand cmd;
            try {
                cmd = decodeShow(req.show(), frames, body + 1);
            } catch (const RemoteError& e) {
                sendNow(makeError(env, id, toPb(e.code()), e.what()));
                break;
            }
            hostCall(env, id, [a, cmd = std::move(cmd)](fvpb::Reply& r, std::vector<zmq::message_t>&) mutable {
                a->show(std::move(cmd));
                r.mutable_ack();
            });
            break;
        }
        case fvpb::Request::kListTargets:
            hostCall(env, id, [a](fvpb::Reply& r, std::vector<zmq::message_t>&) {
                fvpb::TargetList* list = r.mutable_targets();
                for (const TargetSummary& t : a->targets()) toPb(t, list->add_targets());
            });
            break;
        case fvpb::Request::kGetRegions:
            hostCall(env, id, [a, target = req.get_regions().target()](fvpb::Reply& r, std::vector<zmq::message_t>&) {
                fvpb::RegionList* list = r.mutable_regions();
                for (const Region& region : a->regions(target)) toPb(region, list->add_regions());
            });
            break;
        case fvpb::Request::kGetData:
            hostCall(env, id,
                     [a, target = req.get_data().target(), layer = req.get_data().layer(),
                      plane = req.get_data().has_plane() ? std::optional<std::size_t>(req.get_data().plane())
                                                         : std::nullopt,
                      headerOnly = req.get_data().header_only()](
                         fvpb::Reply& r, std::vector<zmq::message_t>& buffers) {
                         encodeLayers(a->data(target, layer, plane), r.mutable_data()->mutable_arrays(), buffers,
                                      headerOnly);
                     });
            break;
        case fvpb::Request::kSetDisplay: {
            const fvpb::SetDisplayRequest& s = req.set_display();
            DisplayCommand cmd;
            cmd.target = s.target();
            if (s.has_level_low()) cmd.low = s.level_low();
            if (s.has_level_high()) cmd.high = s.level_high();
            cmd.autoLevels = s.auto_levels();
            cmd.stretch = s.stretch();
            cmd.colormap = s.colormap();
            if (s.has_percent_low()) cmd.lowPercent = s.percent_low();
            if (s.has_percent_high()) cmd.highPercent = s.percent_high();
            if (s.has_contrast()) cmd.contrast = s.contrast();
            if (s.has_sigma()) cmd.sigma = s.sigma();
            cmd.levelsRoi = s.levels_roi();
            if (s.has_color_contrast()) cmd.colorContrast = s.color_contrast();
            if (s.has_color_bias()) cmd.colorBias = s.color_bias();
            hostCall(env, id, [a, cmd](fvpb::Reply& r, std::vector<zmq::message_t>&) {
                a->setDisplay(cmd);
                r.mutable_ack();
            });
            break;
        }
        case fvpb::Request::kAddRegions: {
            RegionsCommand cmd;
            cmd.target = req.add_regions().target();
            cmd.replace = req.add_regions().replace();
            for (const fvpb::Region& region : req.add_regions().regions()) cmd.regions.push_back(fromPb(region));
            hostCall(env, id, [a, cmd = std::move(cmd)](fvpb::Reply& r, std::vector<zmq::message_t>&) mutable {
                a->addRegions(std::move(cmd));
                r.mutable_ack();
            });
            break;
        }
        case fvpb::Request::kCloseTarget:
            hostCall(env, id, [a, target = req.close_target().target()](fvpb::Reply& r, std::vector<zmq::message_t>&) {
                a->closeTarget(target);
                r.mutable_ack();
            });
            break;
        case fvpb::Request::kSetRoi:
            hostCall(env, id, [a, target = req.set_roi().target(), roi = fromPb(req.set_roi().roi())](
                                  fvpb::Reply& r, std::vector<zmq::message_t>&) {
                toPb(a->setRoi(target, roi), r.mutable_regions()->add_regions());
            });
            break;
        case fvpb::Request::kRemoveRoi:
            hostCall(env, id, [a, target = req.remove_roi().target(), name = req.remove_roi().name()](
                                  fvpb::Reply& r, std::vector<zmq::message_t>&) {
                a->removeRoi(target, name);
                r.mutable_ack();
            });
            break;
        case fvpb::Request::kGetRoiData:
            hostCall(env, id,
                     [a, target = req.get_roi_data().target(), roi = req.get_roi_data().roi(),
                      plane = req.get_roi_data().has_plane() ? std::optional<std::size_t>(req.get_roi_data().plane())
                                                             : std::nullopt](
                         fvpb::Reply& r, std::vector<zmq::message_t>& buffers) {
                         encodeLayers(a->roiData(target, roi, plane), r.mutable_data()->mutable_arrays(), buffers);
                     });
            break;
        case fvpb::Request::kGetRoiStats:
            hostCall(env, id,
                     [a, target = req.get_roi_stats().target(), roi = req.get_roi_stats().roi(),
                      plane = req.get_roi_stats().plane()](fvpb::Reply& r, std::vector<zmq::message_t>&) {
                         toPb(a->roiStats(target, roi, plane), r.mutable_roi_stats());
                     });
            break;
        case fvpb::Request::kGetView:
            hostCall(env, id, [a, target = req.get_view().target()](fvpb::Reply& r, std::vector<zmq::message_t>&) {
                toPb(a->view(target), r.mutable_view());
            });
            break;
        case fvpb::Request::kSetView: {
            const fvpb::SetViewRequest& s = req.set_view();
            ViewCommand cmd;
            cmd.target = s.target();
            if (s.has_center_x()) cmd.centerX = s.center_x();
            if (s.has_center_y()) cmd.centerY = s.center_y();
            if (s.has_zoom()) cmd.zoom = s.zoom();
            cmd.fit = s.fit();
            if (s.has_plane()) cmd.plane = s.plane();
            hostCall(env, id, [a, cmd](fvpb::Reply& r, std::vector<zmq::message_t>&) {
                a->setView(cmd);
                toPb(a->view(cmd.target), r.mutable_view());
            });
            break;
        }
        case fvpb::Request::kGetFrameSettings:
            hostCall(env, id,
                     [a, target = req.get_frame_settings().target()](fvpb::Reply& r, std::vector<zmq::message_t>&) {
                         toPb(a->frameSettings(target), r.mutable_frame_settings());
                     });
            break;
        case fvpb::Request::kSetFrameSettings: {
            FrameSettingsCommand cmd;
            cmd.target = req.set_frame_settings().target();
            try {
                cmd.settings = fromPb(req.set_frame_settings().settings());
            } catch (const RemoteError& e) {
                sendNow(makeError(env, id, toPb(e.code()), e.what()));
                break;
            }
            hostCall(env, id, [a, cmd](fvpb::Reply& r, std::vector<zmq::message_t>&) {
                a->setFrameSettings(cmd);
                toPb(a->frameSettings(cmd.target), r.mutable_frame_settings());
            });
            break;
        }
        case fvpb::Request::kCallPlugin:
            hostCall(env, id,
                     [a, plugin = req.call_plugin().plugin(), method = req.call_plugin().method(),
                      params = req.call_plugin().params_json()](fvpb::Reply& r, std::vector<zmq::message_t>& buffers) {
                         PluginResult result = a->callPlugin(plugin, method, params.empty() ? "{}" : params);
                         r.mutable_plugin()->set_result_json(result.json);
                         encodeLayers(result.arrays, r.mutable_plugin()->mutable_arrays(), buffers);
                     });
            break;
        case fvpb::Request::kGetGeometry:
            hostCall(env, id, [a, target = req.get_geometry().target()](fvpb::Reply& r, std::vector<zmq::message_t>&) {
                fvpb::GeometryReply* g = r.mutable_geometry();
                g->set_tile_size(static_cast<std::uint32_t>(TileSource::kTileSize));
                for (const LayerInfo& layer : a->geometry(target)) toPb(layer, g->add_layers());
            });
            break;
        case fvpb::Request::kGetTiles: {
            const fvpb::GetTilesRequest& t = req.get_tiles();
            TilesCommand cmd;
            cmd.target = t.target();
            cmd.layer = t.layer();
            cmd.plane = t.plane();
            cmd.level = t.level();
            cmd.downsample = t.downsample();
            for (const fvpb::TileAddress& address : t.tiles()) cmd.tiles.emplace_back(address.tx(), address.ty());
            hostCall(env, id, [a, cmd = std::move(cmd)](fvpb::Reply& r, std::vector<zmq::message_t>& buffers) {
                encodeTiles(cmd.level, a->tiles(cmd), r.mutable_tiles(), buffers);
            });
            break;
        }
        case fvpb::Request::kGetHistogram:
            hostCall(env, id, [a, h = req.get_histogram()](fvpb::Reply& r, std::vector<zmq::message_t>&) {
                HistogramSpec spec;
                if (h.has_low()) spec.low = h.low();
                if (h.has_high()) spec.high = h.high();
                if (!h.rule().empty()) {
                    const std::optional<BinRule> rule = binRuleFromName(h.rule());
                    if (!rule) throw RemoteError(RemoteError::Code::BadRequest, "unknown bin rule \"" + h.rule() + "\"");
                    spec.bins.rule = *rule;
                }
                spec.bins.count = std::max<std::size_t>(h.count(), 1);
                if (h.width() > 0.0) spec.bins.width = h.width();
                spec.bins.entropyM = h.entropy_m() > 0.0 ? h.entropy_m() : kDefaultEntropyM;
                spec.cumulative = h.cumulative();
                toPb(a->histogram(fromPb(h.query()), spec), r.mutable_histogram());
            });
            break;
        case fvpb::Request::kGetProfile:
            hostCall(env, id, [a, p = req.get_profile()](fvpb::Reply& r, std::vector<zmq::message_t>&) {
                ProfileReduce reduce = ProfileReduce::Mean;
                if (p.reduce() == "median") reduce = ProfileReduce::Median;
                else if (!p.reduce().empty() && p.reduce() != "mean")
                    throw RemoteError(RemoteError::Code::BadRequest, "unknown reduction \"" + p.reduce() + "\"");
                toPb(a->profile(fromPb(p.query()), p.x0(), p.y0(), p.x1(), p.y1(), p.width() > 0.0 ? p.width() : 1.0,
                                reduce),
                     r.mutable_profile());
            });
            break;
        case fvpb::Request::kGetRaster:
            hostCall(env, id, [a, g = req.get_raster()](fvpb::Reply& r, std::vector<zmq::message_t>& buffers) {
                encodeRaster(a->raster(fromPb(g.query()), g.max_pixels()), r.mutable_raster(), buffers);
            });
            break;
        case fvpb::Request::kGetSpectral:
            hostCall(env, id, [a, g = req.get_spectral()](fvpb::Reply& r, std::vector<zmq::message_t>& buffers) {
                encodeSpectral(a->spectral(fromPb(g.query()), spectralSpec(g)), r.mutable_spectral(), buffers);
            });
            break;
        case fvpb::Request::kGetAreaStats:
            hostCall(env, id, [a, g = req.get_area_stats()](fvpb::Reply& r, std::vector<zmq::message_t>&) {
                toPb(a->areaStats(fromPb(g.query()), fromPb(g.roi())), r.mutable_roi_stats());
            });
            break;
        case fvpb::Request::kListFiles:
            hostCall(env, id, [a, path = req.list_files().path()](fvpb::Reply& r, std::vector<zmq::message_t>&) {
                toPb(a->listFiles(path), r.mutable_files());
            });
            break;
        case fvpb::Request::kOpenFile: {
            OpenFileCommand cmd;
            cmd.path = req.open_file().path();
            cmd.target = req.open_file().target();
            if (req.open_file().has_hdu()) cmd.hdu = req.open_file().hdu();
            cmd.hduName = req.open_file().hdu_name();
            hostCall(env, id, [a, cmd = std::move(cmd)](fvpb::Reply& r, std::vector<zmq::message_t>&) {
                toPb(a->openFile(cmd), r.mutable_targets()->add_targets());
            });
            break;
        }
        case fvpb::Request::kMath: {
            MathCommand cmd;
            const fvpb::MathRequest& m = req.math();
            cmd.expression = m.expression();
            cmd.target = m.target();
            cmd.bindings.insert(m.bindings().begin(), m.bindings().end());
            cmd.float64 = m.float64();
            cmd.checkOnly = m.check_only();
            cmd.recompute = m.recompute();
            hostCall(env, id, [a, cmd = std::move(cmd)](fvpb::Reply& r, std::vector<zmq::message_t>&) {
                toPb(a->math(cmd), r.mutable_math());
            });
            break;
        }
        case fvpb::Request::kListHdus:
            hostCall(env, id, [a, path = req.list_hdus().path()](fvpb::Reply& r, std::vector<zmq::message_t>&) {
                toPb(a->listHdus(path), r.mutable_hdus());
            });
            break;
        case fvpb::Request::kReadHeader: {
            HeaderCommand cmd;
            cmd.path = req.read_header().path();
            if (req.read_header().has_hdu()) cmd.hdu = req.read_header().hdu();
            cmd.hduName = req.read_header().hdu_name();
            hostCall(env, id, [a, cmd = std::move(cmd)](fvpb::Reply& r, std::vector<zmq::message_t>&) {
                const Metadata header = a->readHeader(cmd);
                for (const MetadataRecord& rec : header.records()) {
                    fvpb::MetadataRecord* m = r.mutable_header()->add_records();
                    m->set_key(rec.key);
                    m->set_value(rec.value);
                    m->set_comment(rec.comment);
                }
            });
            break;
        }
        case fvpb::Request::kViews: {
            const fvpb::ViewsRequest& v = req.views();
            ViewsCommand cmd;
            cmd.action = static_cast<ViewsCommand::Action>(v.action());
            cmd.view = v.view();
            cmd.target = v.target();
            cmd.arrangement = v.arrangement();
            cmd.tiling = v.tiling();
            cmd.on = v.on();
            cmd.name = v.name();
            cmd.locks.pan = v.locks().pan();
            cmd.locks.crosshair = v.locks().crosshair();
            cmd.locks.levels = v.locks().levels();
            cmd.locks.colors = v.locks().colors();
            cmd.locks.plane = v.locks().plane();
            cmd.locks.sameTarget = !v.locks().has_same_target() || v.locks().same_target();
            cmd.interval = v.interval();
            hostCall(env, id, [a, cmd = std::move(cmd)](fvpb::Reply& r, std::vector<zmq::message_t>&) {
                const ViewsState state = a->views(cmd);
                fvpb::ViewsReply* out = r.mutable_views();
                for (const ViewInfo& view : state.views) {
                    fvpb::ViewInfo* vi = out->add_views();
                    vi->set_name(view.name);
                    vi->set_target(view.target);
                    vi->set_current(view.current);
                    vi->set_detached(view.detached);
                }
                out->set_arrangement(state.arrangement);
                out->set_tiling(state.tiling);
                out->mutable_locks()->set_pan(state.locks.pan);
                out->mutable_locks()->set_crosshair(state.locks.crosshair);
                out->mutable_locks()->set_levels(state.locks.levels);
                out->mutable_locks()->set_colors(state.locks.colors);
                out->mutable_locks()->set_plane(state.locks.plane);
                out->mutable_locks()->set_same_target(state.locks.sameTarget);
                out->set_blinking(state.blinking);
                out->set_blink_interval(state.blinkInterval);
            });
            break;
        }
        case fvpb::Request::BODY_NOT_SET:
        default:
            sendNow(makeError(env, id, fvpb::Error::UNSUPPORTED, "unknown request"));
            break;
        }
    }
}

void RemoteServer::Impl::drainData() {
    // Take everything queued; per target only the newest survives.
    for (int n = 0; n < 1024; ++n) {
        std::vector<zmq::message_t> frames;
        if (!zmq::recv_multipart(pull, std::back_inserter(frames), zmq::recv_flags::dontwait)) break;
        PendingShow pending;
        if (frames.empty() || !pending.request.ParseFromArray(frames[0].data(), static_cast<int>(frames[0].size())) ||
            !keysEqual(pending.request.key(), info.key) || !pending.request.has_show()) {
            ++rejected;
            continue;
        }
        const std::string target = pending.request.show().target();
        pending.frames = std::move(frames);
        auto [it, inserted] = pendingData.insert_or_assign(target, std::move(pending));
        if (!inserted) ++dropped;
    }
    std::vector<std::string> ready;
    for (const auto& [target, pending] : pendingData)
        if (!inflight.count(target)) ready.push_back(target);
    for (const std::string& target : ready) startShow(target);
}

void RemoteServer::Impl::startShow(const std::string& target) {
    auto it = pendingData.find(target);
    if (it == pendingData.end()) return;
    PendingShow pending = std::move(it->second);
    pendingData.erase(it);

    ShowCommand cmd;
    try {
        cmd = decodeShow(pending.request.show(), pending.frames, 1);
    } catch (const RemoteError&) {
        ++rejected;
        return;
    }
    inflight.insert(target);
    ++shows;
    RemoteApi* a = &api;
    onHost([a, cmd = std::move(cmd), target]() mutable {
        try {
            a->show(std::move(cmd));
        } catch (const std::exception&) {
            // Fire-and-forget: nobody to tell. The client can poll targets().
        }
        Outgoing done;
        done.kind = Outgoing::Kind::DataDone;
        done.target = target;
        return done;
    });
}

} // namespace fv::remote
