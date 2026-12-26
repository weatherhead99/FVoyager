#include "fv/core/remote/RemoteClient.h"

#include "ProtoConvert.h"
#include "fv/core/TileSource.h"

#include <zmq_addon.hpp>

#include <algorithm>
#include <cstdint>
#include <exception>
#include <iterator>
#include <string>
#include <utility>

namespace fv::remote {

using namespace detail;

struct RemoteClient::Impl {
    ConnectionInfo info;
    std::chrono::milliseconds timeout;
    zmq::context_t context;
    zmq::socket_t dealer;
    zmq::socket_t push;     // created on first stream()
    zmq::socket_t sub;      // created on subscribe()
    std::uint64_t nextId = 1;

    std::string endpoint(int port) const { return "tcp://" + info.host + ":" + std::to_string(port); }

    // Sends a request and waits for the reply with the same id; skips late
    // replies to earlier, timed-out requests.
    fvpb::Reply call(fvpb::Request& request, std::vector<zmq::message_t> buffers = {},
                     std::vector<zmq::message_t>* replyBuffers = nullptr) {
        const std::uint64_t id = nextId++;
        request.set_key(info.key);
        request.set_id(id);
        std::vector<zmq::message_t> frames;
        frames.push_back(serialize(request));
        for (zmq::message_t& b : buffers) frames.push_back(std::move(b));
        if (!zmq::send_multipart(dealer, frames))
            throw RemoteError(RemoteError::Code::Internal, "could not send to viewer '" + info.name + "'");

        const auto deadline = std::chrono::steady_clock::now() + timeout;
        for (;;) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline -
                                                                                     std::chrono::steady_clock::now());
            if (left.count() <= 0)
                throw RemoteError(RemoteError::Code::Internal,
                                  "no reply from viewer '" + info.name + "' within " +
                                      std::to_string(timeout.count()) + " ms");
            dealer.set(zmq::sockopt::rcvtimeo, static_cast<int>(left.count()));
            std::vector<zmq::message_t> in;
            if (!zmq::recv_multipart(dealer, std::back_inserter(in)) || in.empty()) continue;
            fvpb::Reply reply;
            if (!reply.ParseFromArray(in[0].data(), static_cast<int>(in[0].size())))
                throw RemoteError(RemoteError::Code::Internal, "malformed reply");
            if (reply.id() != id) continue;
            if (reply.has_error()) throw RemoteError(fromPb(reply.error().code()), reply.error().message());
            if (replyBuffers)
                for (std::size_t i = 1; i < in.size(); ++i) replyBuffers->push_back(std::move(in[i]));
            return reply;
        }
    }

    static void fillShow(const ShowCommand& c, fvpb::ShowRequest* s, std::vector<zmq::message_t>& buffers) {
        s->set_target(c.target);
        s->set_layout(c.layout);
        s->set_reset_view(c.resetView);
        s->set_reset_levels(c.resetLevels);
        encodeLayers(c.layers, s->mutable_arrays(), buffers);
    }
};

RemoteClient::RemoteClient(const ConnectionInfo& info, std::chrono::milliseconds timeout)
    : impl_(std::make_unique<Impl>()) {
    impl_->info = info;
    impl_->timeout = timeout;
    impl_->dealer = zmq::socket_t(impl_->context, zmq::socket_type::dealer);
    impl_->dealer.set(zmq::sockopt::linger, 0);
    impl_->dealer.connect(impl_->endpoint(info.commandPort));
}

RemoteClient::~RemoteClient() = default;
RemoteClient::RemoteClient(RemoteClient&&) noexcept = default;
RemoteClient& RemoteClient::operator=(RemoteClient&&) noexcept = default;

std::optional<ConnectionInfo> RemoteClient::findViewer(const std::filesystem::path& runtimeDir,
                                                       const std::string& name) {
    const auto viewers = listViewers(runtimeDir.empty() ? defaultRuntimeDirectory() : runtimeDir);
    for (const ConnectionInfo& v : viewers)   // newest first
        if (name.empty() ? v.window : v.name == name) return v;
    if (name.empty() && !viewers.empty()) return viewers.front();   // headless servers only
    return std::nullopt;
}

int RemoteClient::freeLocalPort() {
    try {
        zmq::context_t context;
        zmq::socket_t socket(context, zmq::socket_type::rep);
        socket.set(zmq::sockopt::linger, 0);
        socket.bind("tcp://127.0.0.1:*");
        const std::string endpoint = socket.get(zmq::sockopt::last_endpoint);   // tcp://127.0.0.1:PORT
        return std::stoi(endpoint.substr(endpoint.rfind(':') + 1));
    } catch (const std::exception&) {
        return 0;
    }
}

const ConnectionInfo& RemoteClient::connection() const { return impl_->info; }

HelloInfo RemoteClient::hello() {
    fvpb::Request req;
    req.mutable_hello()->set_protocol_version(kProtocolVersion);
    req.mutable_hello()->set_client("fvoyager-cpp");
    const fvpb::Reply r = impl_->call(req);
    return {r.hello().protocol_version(), r.hello().server(), r.hello().viewer_name()};
}

void RemoteClient::show(const ShowCommand& command) {
    fvpb::Request req;
    std::vector<zmq::message_t> buffers;
    Impl::fillShow(command, req.mutable_show(), buffers);
    impl_->call(req, std::move(buffers));
}

void RemoteClient::stream(const ShowCommand& command) {
    Impl& d = *impl_;
    if (!d.push) {
        d.push = zmq::socket_t(d.context, zmq::socket_type::push);
        d.push.set(zmq::sockopt::linger, 1000);
        d.push.connect(d.endpoint(d.info.dataPort));
    }
    fvpb::Request req;
    req.set_key(d.info.key);
    req.set_id(d.nextId++);
    std::vector<zmq::message_t> frames;
    std::vector<zmq::message_t> buffers;
    Impl::fillShow(command, req.mutable_show(), buffers);
    frames.push_back(serialize(req));
    for (zmq::message_t& b : buffers) frames.push_back(std::move(b));
    zmq::send_multipart(d.push, frames);
}

std::vector<TargetSummary> RemoteClient::targets() {
    fvpb::Request req;
    req.mutable_list_targets();
    const fvpb::Reply r = impl_->call(req);
    std::vector<TargetSummary> out;
    for (const fvpb::TargetInfo& t : r.targets().targets()) out.push_back(fromPb(t));
    return out;
}

std::vector<Region> RemoteClient::regions(const std::string& target) {
    fvpb::Request req;
    req.mutable_get_regions()->set_target(target);
    const fvpb::Reply r = impl_->call(req);
    std::vector<Region> out;
    for (const fvpb::Region& region : r.regions().regions()) out.push_back(fromPb(region));
    return out;
}

std::vector<LayerData> RemoteClient::data(const std::string& target, const std::string& layer,
                                          std::optional<std::size_t> plane) {
    fvpb::Request req;
    req.mutable_get_data()->set_target(target);
    req.mutable_get_data()->set_layer(layer);
    if (plane) req.mutable_get_data()->set_plane(static_cast<std::uint32_t>(*plane));
    std::vector<zmq::message_t> buffers;
    const fvpb::Reply r = impl_->call(req, {}, &buffers);
    return decodeLayers(r.data().arrays(), buffers, 0);
}

void RemoteClient::setDisplay(const DisplayCommand& c) {
    fvpb::Request req;
    fvpb::SetDisplayRequest* s = req.mutable_set_display();
    s->set_target(c.target);
    if (c.low) s->set_level_low(*c.low);
    if (c.high) s->set_level_high(*c.high);
    s->set_auto_levels(c.autoLevels);
    s->set_stretch(c.stretch);
    s->set_colormap(c.colormap);
    if (c.lowPercent) s->set_percent_low(*c.lowPercent);
    if (c.highPercent) s->set_percent_high(*c.highPercent);
    if (c.contrast) s->set_contrast(*c.contrast);
    if (c.sigma) s->set_sigma(*c.sigma);
    s->set_levels_roi(c.levelsRoi);
    if (c.colorContrast) s->set_color_contrast(*c.colorContrast);
    if (c.colorBias) s->set_color_bias(*c.colorBias);
    impl_->call(req);
}

void RemoteClient::addRegions(const RegionsCommand& c) {
    fvpb::Request req;
    fvpb::AddRegionsRequest* a = req.mutable_add_regions();
    a->set_target(c.target);
    a->set_replace(c.replace);
    for (const Region& r : c.regions) toPb(r, a->add_regions());
    impl_->call(req);
}

void RemoteClient::closeTarget(const std::string& target) {
    fvpb::Request req;
    req.mutable_close_target()->set_target(target);
    impl_->call(req);
}

Region RemoteClient::setRoi(const std::string& target, const Region& roi) {
    fvpb::Request req;
    req.mutable_set_roi()->set_target(target);
    toPb(roi, req.mutable_set_roi()->mutable_roi());
    const fvpb::Reply r = impl_->call(req);
    if (r.regions().regions_size() != 1) throw RemoteError(RemoteError::Code::Internal, "set_roi: no ROI in reply");
    return fromPb(r.regions().regions(0));
}

void RemoteClient::removeRoi(const std::string& target, const std::string& name) {
    fvpb::Request req;
    req.mutable_remove_roi()->set_target(target);
    req.mutable_remove_roi()->set_name(name);
    impl_->call(req);
}

std::vector<LayerData> RemoteClient::roiData(const std::string& target, const std::string& roi,
                                             std::optional<std::size_t> plane) {
    fvpb::Request req;
    req.mutable_get_roi_data()->set_target(target);
    req.mutable_get_roi_data()->set_roi(roi);
    if (plane) req.mutable_get_roi_data()->set_plane(static_cast<std::uint32_t>(*plane));
    std::vector<zmq::message_t> buffers;
    const fvpb::Reply r = impl_->call(req, {}, &buffers);
    return decodeLayers(r.data().arrays(), buffers, 0);
}

std::vector<LayerInfo> RemoteClient::geometry(const std::string& target) {
    fvpb::Request req;
    req.mutable_get_geometry()->set_target(target);
    const fvpb::Reply r = impl_->call(req);
    if (r.geometry().tile_size() != TileSource::kTileSize)
        throw RemoteError(RemoteError::Code::Unsupported,
                          "server tiles are " + std::to_string(r.geometry().tile_size()) + " pixels, expected " +
                              std::to_string(TileSource::kTileSize));
    std::vector<LayerInfo> out;
    for (const fvpb::LayerGeometry& g : r.geometry().layers()) out.push_back(fromPb(g));
    return out;
}

std::vector<TileData> RemoteClient::tiles(const TilesCommand& c) {
    fvpb::Request req;
    fvpb::GetTilesRequest* t = req.mutable_get_tiles();
    t->set_target(c.target);
    t->set_layer(c.layer);
    t->set_plane(static_cast<std::uint32_t>(c.plane));
    t->set_level(static_cast<std::uint32_t>(c.level));
    t->set_downsample(c.downsample);
    for (const auto& [tx, ty] : c.tiles) {
        fvpb::TileAddress* a = t->add_tiles();
        a->set_tx(static_cast<std::uint32_t>(tx));
        a->set_ty(static_cast<std::uint32_t>(ty));
    }
    std::vector<zmq::message_t> buffers;
    const fvpb::Reply r = impl_->call(req, {}, &buffers);
    return decodeTiles(r.tiles(), buffers, 0);
}

FrameHistogram RemoteClient::histogram(const FrameQuery& query, const HistogramSpec& spec) {
    fvpb::Request req;
    fvpb::GetHistogramRequest* h = req.mutable_get_histogram();
    toPb(query, h->mutable_query());
    if (spec.low) h->set_low(*spec.low);
    if (spec.high) h->set_high(*spec.high);
    h->set_rule(binRuleName(spec.bins.rule));
    h->set_count(static_cast<std::uint32_t>(std::min<std::size_t>(spec.bins.count, UINT32_MAX)));
    h->set_width(spec.bins.width);
    h->set_entropy_m(spec.bins.entropyM);
    h->set_cumulative(spec.cumulative);
    return fromPb(impl_->call(req).histogram());
}

LineProfile RemoteClient::profile(const FrameQuery& query, double x0, double y0, double x1, double y1, double width,
                                  ProfileReduce reduce) {
    fvpb::Request req;
    fvpb::GetProfileRequest* p = req.mutable_get_profile();
    toPb(query, p->mutable_query());
    p->set_x0(x0);
    p->set_y0(y0);
    p->set_x1(x1);
    p->set_y1(y1);
    p->set_width(width);
    p->set_reduce(reduce == ProfileReduce::Median ? "median" : "mean");
    return fromPb(impl_->call(req).profile());
}

FrameRaster RemoteClient::raster(const FrameQuery& query, std::size_t maxPixels) {
    fvpb::Request req;
    toPb(query, req.mutable_get_raster()->mutable_query());
    req.mutable_get_raster()->set_max_pixels(maxPixels);
    std::vector<zmq::message_t> buffers;
    const fvpb::Reply r = impl_->call(req, {}, &buffers);
    return decodeRaster(r.raster(), buffers, 0);
}

SpectralEstimate RemoteClient::spectral(const FrameQuery& query, const SpectralSpec& spec) {
    fvpb::Request req;
    toPb(query, req.mutable_get_spectral()->mutable_query());
    toPb(spec, req.mutable_get_spectral());
    std::vector<zmq::message_t> buffers;
    const fvpb::Reply r = impl_->call(req, {}, &buffers);
    return decodeSpectral(r.spectral(), buffers, 0);
}

RoiStats RemoteClient::areaStats(const FrameQuery& query, const Region& roi) {
    fvpb::Request req;
    toPb(query, req.mutable_get_area_stats()->mutable_query());
    toPb(roi, req.mutable_get_area_stats()->mutable_roi());
    return fromPb(impl_->call(req).roi_stats());
}

FileListing RemoteClient::listFiles(const std::string& path) {
    fvpb::Request req;
    req.mutable_list_files()->set_path(path);
    return fromPb(impl_->call(req).files());
}

TargetSummary RemoteClient::openFile(const OpenFileCommand& command) {
    fvpb::Request req;
    fvpb::OpenFileRequest* o = req.mutable_open_file();
    o->set_path(command.path);
    o->set_target(command.target);
    if (command.hdu) o->set_hdu(*command.hdu);
    o->set_hdu_name(command.hduName);
    const fvpb::Reply r = impl_->call(req);
    if (r.targets().targets_size() != 1) throw RemoteError(RemoteError::Code::Internal, "open_file: no target in reply");
    return fromPb(r.targets().targets(0));
}

void RemoteClient::openInWindow(const std::vector<std::string>& files) {
    fvpb::Request req;
    fvpb::OpenInWindowRequest* o = req.mutable_open_in_window();
    for (const std::string& f : files) o->add_files(f);
    impl_->call(req);
}

MathOutcome RemoteClient::math(const MathCommand& command) {
    fvpb::Request req;
    fvpb::MathRequest* m = req.mutable_math();
    m->set_expression(command.expression);
    m->set_target(command.target);
    for (const auto& [label, name] : command.bindings) (*m->mutable_bindings())[label] = name;
    m->set_float64(command.float64);
    m->set_check_only(command.checkOnly);
    m->set_recompute(command.recompute);
    const fvpb::Reply r = impl_->call(req);
    if (!r.has_math()) throw RemoteError(RemoteError::Code::Internal, "math: no result in reply");
    return fromPb(r.math());
}

Metadata RemoteClient::readHeader(const HeaderCommand& command) {
    fvpb::Request req;
    fvpb::ReadHeaderRequest* h = req.mutable_read_header();
    h->set_path(command.path);
    if (command.hdu) h->set_hdu(*command.hdu);
    h->set_hdu_name(command.hduName);
    const fvpb::Reply r = impl_->call(req);
    Metadata m;
    for (const fvpb::MetadataRecord& rec : r.header().records()) m.append({rec.key(), rec.value(), rec.comment()});
    return m;
}

HduListing RemoteClient::listHdus(const std::string& path) {
    fvpb::Request req;
    req.mutable_list_hdus()->set_path(path);
    return fromPb(impl_->call(req).hdus());
}

ColorMapNames RemoteClient::colorMaps() {
    fvpb::Request req;
    req.mutable_list_color_maps();
    const fvpb::Reply r = impl_->call(req);
    if (!r.has_color_maps()) throw RemoteError(RemoteError::Code::Internal, "list_color_maps: no colour maps in reply");
    ColorMapNames names;
    names.presets.assign(r.color_maps().presets().begin(), r.color_maps().presets().end());
    names.own.assign(r.color_maps().own().begin(), r.color_maps().own().end());
    return names;
}

PluginResult RemoteClient::callPlugin(const std::string& plugin, const std::string& method,
                                      const std::string& paramsJson) {
    fvpb::Request req;
    req.mutable_call_plugin()->set_plugin(plugin);
    req.mutable_call_plugin()->set_method(method);
    req.mutable_call_plugin()->set_params_json(paramsJson);
    std::vector<zmq::message_t> buffers;
    const fvpb::Reply r = impl_->call(req, {}, &buffers);
    PluginResult result;
    result.json = r.plugin().result_json();
    result.arrays = decodeLayers(r.plugin().arrays(), buffers, 0);
    return result;
}

ViewState RemoteClient::view(const std::string& target) {
    fvpb::Request req;
    req.mutable_get_view()->set_target(target);
    return fromPb(impl_->call(req).view());
}

ViewState RemoteClient::setView(const ViewCommand& c) {
    fvpb::Request req;
    fvpb::SetViewRequest* s = req.mutable_set_view();
    s->set_target(c.target);
    if (c.centerX) s->set_center_x(*c.centerX);
    if (c.centerY) s->set_center_y(*c.centerY);
    if (c.zoom) s->set_zoom(*c.zoom);
    s->set_fit(c.fit);
    if (c.plane) s->set_plane(static_cast<std::uint32_t>(*c.plane));
    return fromPb(impl_->call(req).view());
}

FrameSettingsState RemoteClient::frameSettings(const std::string& target) {
    fvpb::Request req;
    req.mutable_get_frame_settings()->set_target(target);
    return fromPb(impl_->call(req).frame_settings());
}

FrameSettingsState RemoteClient::setFrameSettings(const FrameSettingsCommand& command) {
    fvpb::Request req;
    fvpb::SetFrameSettingsRequest* s = req.mutable_set_frame_settings();
    s->set_target(command.target);
    toPb(command.settings, s->mutable_settings());
    return fromPb(impl_->call(req).frame_settings());
}

RoiStats RemoteClient::roiStats(const std::string& target, const std::string& roi, std::size_t plane) {
    fvpb::Request req;
    req.mutable_get_roi_stats()->set_target(target);
    req.mutable_get_roi_stats()->set_roi(roi);
    req.mutable_get_roi_stats()->set_plane(static_cast<std::uint32_t>(plane));
    return fromPb(impl_->call(req).roi_stats());
}

void RemoteClient::subscribe() {
    Impl& d = *impl_;
    if (d.sub) return;
    d.sub = zmq::socket_t(d.context, zmq::socket_type::sub);
    d.sub.set(zmq::sockopt::linger, 0);
    d.sub.set(zmq::sockopt::subscribe, "");
    d.sub.connect(d.endpoint(d.info.eventPort));
}

std::optional<RemoteEvent> RemoteClient::nextEvent(std::chrono::milliseconds timeout) {
    Impl& d = *impl_;
    if (!d.sub) subscribe();
    d.sub.set(zmq::sockopt::rcvtimeo, static_cast<int>(timeout.count()));
    zmq::message_t m;
    if (!d.sub.recv(m)) return std::nullopt;
    fvpb::Event e;
    if (!e.ParseFromArray(m.data(), static_cast<int>(m.size()))) return std::nullopt;
    RemoteEvent out;
    if (e.has_target_changed()) {
        out.kind = RemoteEvent::Kind::Target;
        out.target = e.target_changed().target();
        out.targetEvent = fromPb(e.target_changed().kind());
    } else if (e.has_regions_changed()) {
        out.kind = RemoteEvent::Kind::Regions;
        out.target = e.regions_changed().target();
    } else {
        return std::nullopt;
    }
    return out;
}

std::string RemoteClient::rawRequest(const std::string& frame) {
    Impl& d = *impl_;
    d.dealer.send(zmq::buffer(frame), zmq::send_flags::none);
    d.dealer.set(zmq::sockopt::rcvtimeo, static_cast<int>(d.timeout.count()));
    std::vector<zmq::message_t> in;
    if (!zmq::recv_multipart(d.dealer, std::back_inserter(in)) || in.empty())
        throw RemoteError(RemoteError::Code::Internal, "no reply");
    return in[0].to_string();
}

} // namespace fv::remote
