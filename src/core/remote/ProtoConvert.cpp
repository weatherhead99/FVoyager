#include "ProtoConvert.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace fv::remote::detail {

fvpb::Error::Code toPb(RemoteError::Code code) {
    switch (code) {
    case RemoteError::Code::Unauthorized: return fvpb::Error::UNAUTHORIZED;
    case RemoteError::Code::BadRequest: return fvpb::Error::BAD_REQUEST;
    case RemoteError::Code::NotFound: return fvpb::Error::NOT_FOUND;
    case RemoteError::Code::Unsupported: return fvpb::Error::UNSUPPORTED;
    case RemoteError::Code::Internal: break;
    }
    return fvpb::Error::INTERNAL;
}

RemoteError::Code fromPb(fvpb::Error::Code code) {
    switch (code) {
    case fvpb::Error::UNAUTHORIZED: return RemoteError::Code::Unauthorized;
    case fvpb::Error::BAD_REQUEST: return RemoteError::Code::BadRequest;
    case fvpb::Error::NOT_FOUND: return RemoteError::Code::NotFound;
    case fvpb::Error::UNSUPPORTED: return RemoteError::Code::Unsupported;
    default: break;
    }
    return RemoteError::Code::Internal;
}

fvpb::TargetChanged::Kind toPb(TargetEvent event) {
    switch (event) {
    case TargetEvent::Added: return fvpb::TargetChanged::ADDED;
    case TargetEvent::Removed: return fvpb::TargetChanged::REMOVED;
    case TargetEvent::Displayed: return fvpb::TargetChanged::DISPLAYED;
    case TargetEvent::Settings: return fvpb::TargetChanged::SETTINGS;
    case TargetEvent::Updated: break;
    }
    return fvpb::TargetChanged::UPDATED;
}

TargetEvent fromPb(fvpb::TargetChanged::Kind kind) {
    switch (kind) {
    case fvpb::TargetChanged::ADDED: return TargetEvent::Added;
    case fvpb::TargetChanged::REMOVED: return TargetEvent::Removed;
    case fvpb::TargetChanged::DISPLAYED: return TargetEvent::Displayed;
    case fvpb::TargetChanged::SETTINGS: return TargetEvent::Settings;
    default: break;
    }
    return TargetEvent::Updated;
}

void toPb(const Region& r, fvpb::Region* out) {
    out->set_name(r.name);
    out->set_source(r.source);
    out->set_description(r.description);
    out->set_x_min(r.xMin);
    out->set_x_max(r.xMax);
    out->set_y_min(r.yMin);
    out->set_y_max(r.yMax);
    const Rgba c = r.style.color;
    out->set_rgba((std::uint32_t{c.r} << 24) | (std::uint32_t{c.g} << 16) | (std::uint32_t{c.b} << 8) | c.a);
    out->set_visible(r.visible);
    out->set_dashed(r.style.dashed);
    if (r.style.line != LineStyle::Default) out->set_line_style(lineStyleName(r.style.line));
    out->set_line_width(r.style.lineWidth);
    const Rgba f = r.style.fill;
    out->set_fill_rgba((std::uint32_t{f.r} << 24) | (std::uint32_t{f.g} << 16) | (std::uint32_t{f.b} << 8) | f.a);
    out->set_shape(regionShapeName(r.shape));
    out->set_cx(r.cx);
    out->set_cy(r.cy);
    out->set_rx(r.rx);
    out->set_ry(r.ry);
    out->set_angle(r.angle);
    for (const auto& [x, y] : r.points) {
        out->add_points(x);
        out->add_points(y);
    }
    if (r.shape == RegionShape::Point) out->set_marker(pointMarkerName(r.marker));
    out->set_marker_size(r.markerSize);
    out->set_arrow_start(r.arrowStart);
    out->set_arrow_end(r.arrowEnd);
}

void toPb(const RoiStats& s, fvpb::RoiStats* out) {
    out->set_pixels(s.pixels);
    out->set_count(s.count);
    out->set_sum(s.sum);
    out->set_mean(s.mean);
    out->set_median(s.median);
    out->set_stddev(s.stddev);
    out->set_mad(s.mad);
    out->set_skewness(s.skewness);
    out->set_kurtosis(s.kurtosis);
    out->set_min(s.min);
    out->set_max(s.max);
}

RoiStats fromPb(const fvpb::RoiStats& in) {
    RoiStats s;
    s.pixels = static_cast<std::size_t>(in.pixels());
    s.count = static_cast<std::size_t>(in.count());
    s.sum = in.sum();
    s.mean = in.mean();
    s.median = in.median();
    s.stddev = in.stddev();
    s.mad = in.mad();
    s.madStd = s.mad * RoiStats::kMadToSigma;
    if (in.has_skewness()) s.skewness = in.skewness();
    if (in.has_kurtosis()) s.kurtosis = in.kurtosis();
    s.min = in.min();
    s.max = in.max();
    return s;
}

void toPb(const ViewState& v, fvpb::ViewReply* out) {
    out->set_target(v.target);
    out->set_shown(v.shown);
    out->set_center_x(v.centerX);
    out->set_center_y(v.centerY);
    out->set_zoom(v.zoom);
    out->set_x_min(v.xMin);
    out->set_x_max(v.xMax);
    out->set_y_min(v.yMin);
    out->set_y_max(v.yMax);
    out->set_plane(static_cast<std::uint32_t>(v.plane));
    out->set_planes(static_cast<std::uint32_t>(v.planes));
    out->set_keep_view(v.keepView);
    for (const std::string& part : v.keepParts) out->add_keep_parts(part);
}

ViewState fromPb(const fvpb::ViewReply& in) {
    ViewState v;
    v.target = in.target();
    v.shown = in.shown();
    v.centerX = in.center_x();
    v.centerY = in.center_y();
    v.zoom = in.zoom();
    v.xMin = in.x_min();
    v.xMax = in.x_max();
    v.yMin = in.y_min();
    v.yMax = in.y_max();
    v.plane = in.plane();
    v.planes = in.planes();
    v.keepView = in.keep_view();
    v.keepParts.assign(in.keep_parts().begin(), in.keep_parts().end());
    return v;
}

Region fromPb(const fvpb::Region& in) {
    Region r;
    r.name = in.name();
    r.source = in.source().empty() ? "remote" : in.source();
    r.description = in.description();
    r.xMin = std::min(in.x_min(), in.x_max());
    r.xMax = std::max(in.x_min(), in.x_max());
    r.yMin = std::min(in.y_min(), in.y_max());
    r.yMax = std::max(in.y_min(), in.y_max());
    if (in.rgba() != 0) {
        const std::uint32_t v = in.rgba();
        r.style.color = Rgba{static_cast<std::uint8_t>(v >> 24), static_cast<std::uint8_t>(v >> 16),
                             static_cast<std::uint8_t>(v >> 8), static_cast<std::uint8_t>(v)};
    }
    r.visible = in.visible();
    r.style.dashed = in.dashed();
    r.style.line = parseLineStyle(in.line_style()).value_or(LineStyle::Default);   // clients check the names
    if (std::isfinite(in.line_width()) && in.line_width() > 0.0) r.style.lineWidth = std::min(in.line_width(), 50.0);
    const std::uint32_t f = in.fill_rgba();
    r.style.fill = Rgba{static_cast<std::uint8_t>(f >> 24), static_cast<std::uint8_t>(f >> 16),
                        static_cast<std::uint8_t>(f >> 8), static_cast<std::uint8_t>(f)};

    const std::optional<RegionShape> shape = parseRegionShape(in.shape());
    if (!shape) throw RemoteError(RemoteError::Code::BadRequest, "unknown region shape '" + in.shape() + "'");
    r.shape = *shape;
    const std::optional<PointMarker> marker = parsePointMarker(in.marker());
    if (!marker) throw RemoteError(RemoteError::Code::BadRequest, "unknown point marker '" + in.marker() + "'");
    r.marker = *marker;
    const auto finite = [](double v, const char* what) {
        if (!std::isfinite(v))
            throw RemoteError(RemoteError::Code::BadRequest, std::string("region ") + what + " must be finite");
        return v;
    };
    r.cx = finite(in.cx(), "cx");
    r.cy = finite(in.cy(), "cy");
    r.rx = std::abs(finite(in.rx(), "rx"));
    r.ry = std::abs(finite(in.ry(), "ry"));
    r.angle = finite(in.angle(), "angle");
    if (in.points_size() % 2 != 0) throw RemoteError(RemoteError::Code::BadRequest, "region points must be x, y pairs");
    for (int i = 0; i + 1 < in.points_size(); i += 2)
        r.points.emplace_back(finite(in.points(i), "points"), finite(in.points(i + 1), "points"));
    if (r.shape == RegionShape::Polygon && r.points.size() < 3)
        throw RemoteError(RemoteError::Code::BadRequest, "a polygon needs at least 3 points");
    if (r.shape == RegionShape::Line && r.points.size() != 2)
        throw RemoteError(RemoteError::Code::BadRequest, "a line needs 2 points");
    if (r.shape == RegionShape::Rectangle) {   // turned about the box's centre
        r.cx = (r.xMin + r.xMax) / 2.0;
        r.cy = (r.yMin + r.yMax) / 2.0;
    }
    const double size = finite(in.marker_size(), "marker_size");
    r.markerSize = size > 0.0 ? std::min(size, 200.0) : (r.shape == RegionShape::Point ? 11.0 : 0.0);
    r.arrowStart = in.arrow_start();
    r.arrowEnd = in.arrow_end();
    r.updateBounds();   // a rectangle keeps its own; other shapes get their bounding box
    return r;
}

void toPb(const TargetSummary& t, fvpb::TargetInfo* out) {
    out->set_name(t.name);
    for (const std::string& l : t.layers) out->add_layers(l);
    out->set_layout(t.layout);
    out->set_displayed(t.displayed);
    out->set_source(t.source);
    if (t.hdu) out->set_hdu(*t.hdu);
    out->set_world_source(worldSourceText(t.worldSource));
    out->set_revision(t.revision);
}

TargetSummary fromPb(const fvpb::TargetInfo& in) {
    TargetSummary t;
    t.name = in.name();
    t.layers.assign(in.layers().begin(), in.layers().end());
    t.layout = in.layout();
    t.displayed = in.displayed();
    t.source = in.source();
    if (in.has_hdu()) t.hdu = in.hdu();
    t.worldSource = worldSourceFromText(in.world_source());
    t.revision = in.revision();
    return t;
}

std::string worldSourceText(WorldSource source) {
    return source == WorldSource::None ? std::string() : std::string(worldSourceName(source));
}

WorldSource worldSourceFromText(const std::string& text) {
    for (WorldSource s : {WorldSource::Manual, WorldSource::Profile, WorldSource::Header})
        if (text == worldSourceName(s)) return s;
    return WorldSource::None;
}

void toPb(const FrameSettings& settings, fvpb::FrameSettings* out) {
    if (settings.trims) {
        fvpb::TrimList* list = out->mutable_trims();
        for (const Trim& t : *settings.trims) {
            fvpb::Trim* p = list->add_trims();
            p->set_mode(t.mode == TrimMode::Remove ? fvpb::Trim::REMOVE : fvpb::Trim::SHOW_ONLY);
            p->set_region(t.region);
        }
    }
    if (settings.turns) {
        fvpb::TurnList* list = out->mutable_turns();
        for (const auto& [layer, m] : *settings.turns) {
            fvpb::LayerTurn* p = list->add_turns();
            p->set_layer(layer);
            p->set_a(static_cast<std::int32_t>(m.a));
            p->set_b(static_cast<std::int32_t>(m.b));
            p->set_c(static_cast<std::int32_t>(m.c));
            p->set_d(static_cast<std::int32_t>(m.d));
        }
    }
    if (settings.world) {
        const WorldSettings& w = *settings.world;
        fvpb::WorldSettings* p = out->mutable_world();
        if (w.manual) {
            fvpb::LinearWorld* m = p->mutable_manual();
            m->set_scale_x(w.manual->scaleX);
            m->set_offset_x(w.manual->offsetX);
            m->set_scale_y(w.manual->scaleY);
            m->set_offset_y(w.manual->offsetY);
            m->set_unit(w.manual->unit);
            m->set_name_x(w.manual->nameX);
            m->set_name_y(w.manual->nameY);
        }
        p->set_ignore_header(!w.useHeader);
        if (w.headerAlt != ' ') p->set_header_alt(std::string(1, w.headerAlt));
    }
}

FrameSettings fromPb(const fvpb::FrameSettings& in) {
    FrameSettings s;
    if (in.has_trims()) {
        s.trims.emplace();
        for (const fvpb::Trim& t : in.trims().trims())
            s.trims->push_back({t.mode() == fvpb::Trim::REMOVE ? TrimMode::Remove : TrimMode::ShowOnly, t.region()});
    }
    if (in.has_turns()) {
        s.turns.emplace();
        for (const fvpb::LayerTurn& t : in.turns().turns())
            (*s.turns)[t.layer()] = Affine2D{static_cast<double>(t.a()), static_cast<double>(t.b()),
                                             static_cast<double>(t.c()), static_cast<double>(t.d()), 0.0, 0.0};
    }
    if (in.has_world()) {
        const fvpb::WorldSettings& w = in.world();
        WorldSettings& out = s.world.emplace();
        if (w.has_manual()) {
            const fvpb::LinearWorld& m = w.manual();
            LinearWorld& l = out.manual.emplace();
            l.scaleX = m.scale_x();
            l.offsetX = m.offset_x();
            l.scaleY = m.scale_y();
            l.offsetY = m.offset_y();
            l.unit = m.unit();
            if (!m.name_x().empty()) l.nameX = m.name_x();
            if (!m.name_y().empty()) l.nameY = m.name_y();
        }
        out.useHeader = !w.ignore_header();
        if (w.header_alt().size() > 1)
            throw RemoteError(RemoteError::Code::BadRequest,
                              "header WCS alternate '" + w.header_alt() + "' is not one letter");
        out.headerAlt = w.header_alt().empty() ? ' ' : w.header_alt()[0];
    }
    return s;
}

void toPb(const FrameSettingsState& state, fvpb::FrameSettingsReply* out) {
    out->set_target(state.target);
    out->set_shown(state.shown);
    toPb(state.settings, out->mutable_settings());
    out->set_world_source(worldSourceText(state.worldSource));
    out->set_world_description(state.worldDescription);
    for (const std::string& n : state.worldNotes) out->add_world_notes(n);
    for (const WorldAxisInfo& a : state.worldAxes) {
        fvpb::WorldAxis* p = out->add_world_axes();
        p->set_name(a.name);
        p->set_unit(a.unit);
    }
    for (const std::string& n : state.trimNotes) out->add_trim_notes(n);
}

FrameSettingsState fromPb(const fvpb::FrameSettingsReply& in) {
    FrameSettingsState s;
    s.target = in.target();
    s.shown = in.shown();
    s.settings = fromPb(in.settings());
    s.worldSource = worldSourceFromText(in.world_source());
    s.worldDescription = in.world_description();
    s.worldNotes.assign(in.world_notes().begin(), in.world_notes().end());
    for (const fvpb::WorldAxis& a : in.world_axes()) s.worldAxes.push_back({a.name(), a.unit()});
    s.trimNotes.assign(in.trim_notes().begin(), in.trim_notes().end());
    return s;
}

namespace {

// Zero-copy message that keeps the encoded image alive until ZeroMQ is done.
zmq::message_t arrayMessage(const EncodedArray& array) {
    auto* keep = new dip::Image(array.image);
    return zmq::message_t(
        const_cast<void*>(array.data()), array.byteSize(),
        [](void*, void* hint) { delete static_cast<dip::Image*>(hint); }, keep);
}

} // namespace

void encodeLayers(const std::vector<LayerData>& layers,
                  google::protobuf::RepeatedPtrField<fvpb::ArrayHeader>* headers,
                  std::vector<zmq::message_t>& buffers, bool headerOnly) {
    for (const LayerData& layer : layers) {
        std::optional<EncodedArray> array;
        if (!headerOnly) array = encodeArray(layer.image);
        fvpb::ArrayHeader* h = headers->Add();
        if (array) {
            h->set_dtype(array->spec.dtype);
            for (std::uint64_t n : array->spec.shape) h->add_shape(n);
        }
        h->set_name(layer.name);
        h->set_label(layer.label);
        for (const MetadataRecord& rec : layer.metadata.records()) {
            fvpb::MetadataRecord* m = h->add_metadata();
            m->set_key(rec.key);
            m->set_value(rec.value);
            m->set_comment(rec.comment);
        }
        h->set_origin(fvpb::ORIGIN_LOWER);
        if (layer.toFrame) {
            fvpb::Transform* t = h->mutable_transform();
            t->set_a(layer.toFrame->a);
            t->set_b(layer.toFrame->b);
            t->set_c(layer.toFrame->c);
            t->set_d(layer.toFrame->d);
            t->set_tx(layer.toFrame->tx);
            t->set_ty(layer.toFrame->ty);
        }
        if (layer.crop) {
            fvpb::PixelRect* c = h->mutable_crop();
            c->set_x0(layer.crop->x0);
            c->set_x1(layer.crop->x1);
            c->set_y0(layer.crop->y0);
            c->set_y1(layer.crop->y1);
        }
        buffers.push_back(array ? arrayMessage(*array) : zmq::message_t());
    }
}

std::vector<LayerData> decodeLayers(const google::protobuf::RepeatedPtrField<fvpb::ArrayHeader>& headers,
                                    std::vector<zmq::message_t>& frames, std::size_t first) {
    const std::size_t buffers = frames.size() >= first ? frames.size() - first : 0;
    if (buffers != static_cast<std::size_t>(headers.size()))
        throw RemoteError(RemoteError::Code::BadRequest, std::to_string(headers.size()) + " array headers but " +
                                                             std::to_string(buffers) + " buffers");
    std::vector<LayerData> layers;
    for (int i = 0; i < headers.size(); ++i) {
        const fvpb::ArrayHeader& h = headers.Get(i);
        ArraySpec spec;
        spec.dtype = h.dtype();
        spec.shape.assign(h.shape().begin(), h.shape().end());
        spec.strides.assign(h.strides().begin(), h.strides().end());
        spec.origin = h.origin() == fvpb::ORIGIN_UPPER ? Origin::Upper : Origin::Lower;

        // The shared_ptr owns the message, so its data pointer stays put.
        auto owner = std::make_shared<zmq::message_t>(std::move(frames[first + static_cast<std::size_t>(i)]));
        LayerData layer;
        layer.name = h.name();
        layer.label = h.label();
        try {
            layer.image = decodeArray(spec, owner, owner->data(), owner->size());
        } catch (const ArrayError& e) {
            throw RemoteError(RemoteError::Code::BadRequest, "array " + std::to_string(i) + ": " + e.what());
        }
        for (const fvpb::MetadataRecord& m : h.metadata()) layer.metadata.append({m.key(), m.value(), m.comment()});
        if (h.has_transform()) {
            const fvpb::Transform& t = h.transform();
            layer.toFrame = Affine2D{t.a(), t.b(), t.c(), t.d(), t.tx(), t.ty()};
        }
        if (h.has_crop()) {
            const fvpb::PixelRect& c = h.crop();
            layer.crop = PixelRect{c.x0(), c.x1(), c.y0(), c.y1()};
        }
        layers.push_back(std::move(layer));
    }
    return layers;
}

void toPb(const LayerInfo& info, fvpb::LayerGeometry* out) {
    fvpb::ArrayHeader* h = out->mutable_header();
    h->set_dtype(typestrFromDataType(info.type));
    if (info.planes > 1) h->add_shape(info.planes);
    h->add_shape(info.height);
    h->add_shape(info.width);
    h->set_name(info.name);
    h->set_label(info.label);
    for (const MetadataRecord& rec : info.metadata.records()) {
        fvpb::MetadataRecord* m = h->add_metadata();
        m->set_key(rec.key);
        m->set_value(rec.value);
        m->set_comment(rec.comment);
    }
    h->set_origin(fvpb::ORIGIN_LOWER);
    fvpb::Transform* t = h->mutable_transform();
    t->set_a(info.toFrame.a);
    t->set_b(info.toFrame.b);
    t->set_c(info.toFrame.c);
    t->set_d(info.toFrame.d);
    t->set_tx(info.toFrame.tx);
    t->set_ty(info.toFrame.ty);
    const auto rect = [](const PixelRect& r, fvpb::PixelRect* p) {
        p->set_x0(r.x0);
        p->set_x1(r.x1);
        p->set_y0(r.y0);
        p->set_y1(r.y1);
    };
    if (info.crop) rect(*info.crop, h->mutable_crop());
    rect(info.shown, out->mutable_shown());
    if (info.blank) out->set_blank(*info.blank);
}

LayerInfo fromPb(const fvpb::LayerGeometry& geometry) {
    const fvpb::ArrayHeader& h = geometry.header();
    LayerInfo info;
    info.name = h.name();
    info.label = h.label();
    try {
        info.type = dataTypeFromTypestr(h.dtype());
    } catch (const ArrayError& e) {
        throw RemoteError(RemoteError::Code::BadRequest, "layer '" + h.name() + "': " + e.what());
    }
    if (h.shape_size() != 2 && h.shape_size() != 3)
        throw RemoteError(RemoteError::Code::BadRequest, "layer '" + h.name() + "': geometry must be 2-D or 3-D");
    const int n = h.shape_size();
    info.width = h.shape(n - 1);
    info.height = h.shape(n - 2);
    info.planes = n == 3 ? h.shape(0) : 1;
    for (const fvpb::MetadataRecord& m : h.metadata()) info.metadata.append({m.key(), m.value(), m.comment()});
    if (h.has_transform()) {
        const fvpb::Transform& t = h.transform();
        info.toFrame = Affine2D{t.a(), t.b(), t.c(), t.d(), t.tx(), t.ty()};
    }
    if (h.has_crop()) {
        const fvpb::PixelRect& c = h.crop();
        info.crop = PixelRect{c.x0(), c.x1(), c.y0(), c.y1()};
    }
    const fvpb::PixelRect& s = geometry.shown();
    info.shown = PixelRect{s.x0(), s.x1(), s.y0(), s.y1()};
    if (geometry.has_blank()) info.blank = geometry.blank();
    return info;
}

void encodeTiles(std::size_t level, const std::vector<TileData>& tiles, fvpb::TilesReply* out,
                 std::vector<zmq::message_t>& buffers) {
    out->set_level(static_cast<std::uint32_t>(level));
    std::vector<LayerData> arrays;
    arrays.reserve(tiles.size());
    for (const TileData& t : tiles) {
        fvpb::TileAddress* a = out->add_tiles();
        a->set_tx(static_cast<std::uint32_t>(t.tx));
        a->set_ty(static_cast<std::uint32_t>(t.ty));
        arrays.push_back(LayerData{{}, t.image, {}, std::nullopt, std::nullopt});
    }
    encodeLayers(arrays, out->mutable_arrays(), buffers);
}

std::vector<TileData> decodeTiles(const fvpb::TilesReply& reply, std::vector<zmq::message_t>& frames,
                                  std::size_t first) {
    if (reply.tiles_size() != reply.arrays_size())
        throw RemoteError(RemoteError::Code::BadRequest, "tile addresses and arrays differ in number");
    std::vector<LayerData> arrays = decodeLayers(reply.arrays(), frames, first);
    std::vector<TileData> tiles;
    tiles.reserve(arrays.size());
    for (std::size_t i = 0; i < arrays.size(); ++i) {
        const fvpb::TileAddress& a = reply.tiles(static_cast<int>(i));
        tiles.push_back(TileData{a.tx(), a.ty(), std::move(arrays[i].image)});
    }
    return tiles;
}

void toPb(const FrameQuery& q, fvpb::FrameQuery* out) {
    out->set_target(q.target);
    out->set_plane(static_cast<std::uint32_t>(q.plane));
    for (const LayerState& l : q.layers) {
        fvpb::LayerState* s = out->add_layers();
        s->set_name(l.name);
        s->set_visible(l.visible);
        if (l.crop) {
            fvpb::PixelRect* c = s->mutable_crop();
            c->set_x0(l.crop->x0);
            c->set_x1(l.crop->x1);
            c->set_y0(l.crop->y0);
            c->set_y1(l.crop->y1);
        }
    }
    if (q.area) toPb(*q.area, out->mutable_area());
}

FrameQuery fromPb(const fvpb::FrameQuery& in) {
    FrameQuery q;
    q.target = in.target();
    q.plane = in.plane();
    for (const fvpb::LayerState& s : in.layers()) {
        LayerState l{s.name(), s.visible(), std::nullopt};
        if (s.has_crop()) {
            const fvpb::PixelRect& c = s.crop();
            l.crop = PixelRect{c.x0(), c.x1(), c.y0(), c.y1()};
        }
        q.layers.push_back(std::move(l));
    }
    if (in.has_area()) {
        q.area = fromPb(in.area());
        const Region& a = *q.area;
        if (!(std::isfinite(a.xMin) && std::isfinite(a.xMax) && std::isfinite(a.yMin) && std::isfinite(a.yMax)) ||
            a.xMin > a.xMax || a.yMin > a.yMax)
            throw RemoteError(RemoteError::Code::BadRequest, "bad area");
    }
    return q;
}

void toPb(const FrameHistogram& h, fvpb::HistogramReply* out) {
    out->set_low(h.low);
    out->set_high(h.high);
    out->set_widened(h.widened);
    out->mutable_edges()->Add(h.histogram.edges.begin(), h.histogram.edges.end());
    out->mutable_counts()->Add(h.histogram.counts.begin(), h.histogram.counts.end());
    out->set_below(h.histogram.below);
    out->set_above(h.histogram.above);
    out->set_total(h.histogram.total);
    out->set_cumulative(h.histogram.cumulative);
}

FrameHistogram fromPb(const fvpb::HistogramReply& in) {
    FrameHistogram h;
    h.low = in.low();
    h.high = in.high();
    h.widened = in.widened();
    h.histogram.edges.assign(in.edges().begin(), in.edges().end());
    h.histogram.counts.assign(in.counts().begin(), in.counts().end());
    if (!h.histogram.counts.empty() && h.histogram.edges.size() != h.histogram.counts.size() + 1)
        throw RemoteError(RemoteError::Code::BadRequest, "histogram edges and counts do not match");
    h.histogram.below = in.below();
    h.histogram.above = in.above();
    h.histogram.total = in.total();
    h.histogram.cumulative = in.cumulative();
    return h;
}

void toPb(const LineProfile& p, fvpb::ProfileReply* out) {
    out->mutable_distance()->Add(p.distance.begin(), p.distance.end());
    out->mutable_x()->Add(p.x.begin(), p.x.end());
    out->mutable_y()->Add(p.y.begin(), p.y.end());
    out->mutable_value()->Add(p.value.begin(), p.value.end());
    out->mutable_count()->Add(p.count.begin(), p.count.end());
}

LineProfile fromPb(const fvpb::ProfileReply& in) {
    LineProfile p;
    p.distance.assign(in.distance().begin(), in.distance().end());
    p.x.assign(in.x().begin(), in.x().end());
    p.y.assign(in.y().begin(), in.y().end());
    p.value.assign(in.value().begin(), in.value().end());
    p.count.assign(in.count().begin(), in.count().end());
    const std::size_t n = p.distance.size();
    if (p.x.size() != n || p.y.size() != n || p.value.size() != n || p.count.size() != n)
        throw RemoteError(RemoteError::Code::BadRequest, "profile columns differ in length");
    return p;
}

void toPb(const FileListing& l, fvpb::FileList* out) {
    out->set_path(l.path);
    out->set_parent(l.parent);
    for (const FileEntry& e : l.entries) {
        fvpb::FileEntry* f = out->add_entries();
        f->set_name(e.name);
        f->set_directory(e.directory);
        f->set_size(e.size);
        f->set_modified(e.modified);
    }
    for (const std::string& r : l.roots) out->add_roots(r);
    out->set_truncated(l.truncated);
}

FileListing fromPb(const fvpb::FileList& in) {
    FileListing l;
    l.path = in.path();
    l.parent = in.parent();
    for (const fvpb::FileEntry& f : in.entries()) l.entries.push_back({f.name(), f.directory(), f.size(), f.modified()});
    l.roots.assign(in.roots().begin(), in.roots().end());
    l.truncated = in.truncated();
    return l;
}

void toPb(const MathOutcome& m, fvpb::MathReply* out) {
    if (m.target) toPb(*m.target, out->mutable_target());
    for (const std::string& s : m.inputs) out->add_inputs(s);
    out->set_reference(m.reference);
    for (const std::string& s : m.notes) out->add_notes(s);
    out->set_summary(m.summary);
}

MathOutcome fromPb(const fvpb::MathReply& in) {
    MathOutcome m;
    if (in.has_target()) m.target = fromPb(in.target());
    m.inputs.assign(in.inputs().begin(), in.inputs().end());
    m.reference = in.reference();
    m.notes.assign(in.notes().begin(), in.notes().end());
    m.summary = in.summary();
    return m;
}

void toPb(const HduListing& l, fvpb::HduList* out) {
    out->set_path(l.path);
    for (const io::ImageFileEntry& e : l.hdus) {
        fvpb::HduInfo* h = out->add_hdus();
        h->set_index(e.index);
        h->set_kind(static_cast<fvpb::HduInfo::Kind>(e.kind));
        h->set_ext_name(e.extName);
        h->set_bitpix(e.bitpix);
        h->set_equiv_bitpix(e.equivBitpix);
        h->mutable_axes()->Add(e.axes.begin(), e.axes.end());
        h->set_compressed(e.compressed);
        h->set_pixel_type(e.pixelType);
        h->set_kind_name(e.kindName);
        h->set_table_rows(e.tableRows);
        h->set_table_columns(e.tableColumns);
        if (e.parent >= 0) h->set_parent(e.parent);
    }
    out->mutable_mosaic()->Add(l.mosaic.begin(), l.mosaic.end());
}

HduListing fromPb(const fvpb::HduList& in) {
    HduListing l;
    l.path = in.path();
    for (const fvpb::HduInfo& h : in.hdus()) {
        io::ImageFileEntry e;
        e.index = h.index();
        switch (h.kind()) {   // unknown kinds (a newer server): Other
            case fvpb::HduInfo::IMAGE: e.kind = io::FitsHduKind::Image; break;
            case fvpb::HduInfo::ASCII_TABLE: e.kind = io::FitsHduKind::AsciiTable; break;
            case fvpb::HduInfo::BINARY_TABLE: e.kind = io::FitsHduKind::BinaryTable; break;
            default: e.kind = io::FitsHduKind::Other; break;
        }
        e.extName = h.ext_name();
        e.bitpix = h.bitpix();
        e.equivBitpix = h.equiv_bitpix();
        e.axes.assign(h.axes().begin(), h.axes().end());
        e.compressed = h.compressed();
        e.pixelType = h.pixel_type();
        e.kindName = h.kind_name();
        e.tableRows = h.table_rows();
        e.tableColumns = h.table_columns();
        e.parent = h.has_parent() ? h.parent() : -1;
        l.hdus.push_back(std::move(e));
    }
    l.mosaic.assign(in.mosaic().begin(), in.mosaic().end());
    return l;
}

namespace {

/// One 2-D array of doubles as a reply's array; none if it is empty.
template <class Reply>
void encodePlane(const dip::Image& image, Reply* out, std::vector<zmq::message_t>& buffers) {
    if (!image.IsForged()) return;
    google::protobuf::RepeatedPtrField<fvpb::ArrayHeader> headers;
    encodeLayers({LayerData{{}, image, {}, std::nullopt, std::nullopt}}, &headers, buffers);
    out->mutable_array()->Swap(&headers[0]);
}

/// The same back, contiguous (strides 1 and the width), as the core makes them.
template <class Reply>
dip::Image decodePlane(const Reply& in, std::vector<zmq::message_t>& frames, std::size_t first) {
    if (!in.has_array()) return {};
    google::protobuf::RepeatedPtrField<fvpb::ArrayHeader> headers;
    *headers.Add() = in.array();
    std::vector<LayerData> arrays = decodeLayers(headers, frames, first);
    dip::Image image = std::move(arrays.at(0).image);
    if (image.Dimensionality() != 2 || image.TensorElements() != 1)
        throw RemoteError(RemoteError::Code::BadRequest, "the reply's array is not 2-D");
    if (image.DataType() != dip::DT_DFLOAT || image.Stride(0) != 1 ||
        image.Stride(1) != static_cast<dip::sint>(image.Size(0))) {
        dip::Image copy({image.Size(0), image.Size(1)}, 1, dip::DT_DFLOAT);
        copy.Copy(image);
        image = std::move(copy);
    }
    return image;
}

} // namespace

void encodeRaster(const FrameRaster& raster, fvpb::RasterReply* out, std::vector<zmq::message_t>& buffers) {
    out->set_x0(raster.x0);
    out->set_y0(raster.y0);
    out->set_valid(raster.valid);
    encodePlane(raster.image, out, buffers);
}

FrameRaster decodeRaster(const fvpb::RasterReply& in, std::vector<zmq::message_t>& frames, std::size_t first) {
    FrameRaster r;
    r.x0 = in.x0();
    r.y0 = in.y0();
    r.valid = in.valid();
    r.image = decodePlane(in, frames, first);
    return r;
}

void toPb(const SpectralSpec& spec, fvpb::GetSpectralRequest* out) {
    out->set_quantity(spectralQuantityName(spec.quantity));
    out->set_window(fftWindowName(spec.window));
    out->set_keep_mean(!spec.subtractMean);
    out->set_average(spectralAverageName(spec.average));
    out->set_method(spectralMethodName(spec.method));
    out->set_segment(static_cast<std::uint32_t>(std::min<std::size_t>(spec.segment, UINT32_MAX)));
    out->set_overlap(spec.overlap);
}

SpectralSpec spectralSpec(const fvpb::GetSpectralRequest& in) {
    SpectralSpec spec;
    const auto named = [](const std::string& what, const std::string& name, auto parse, auto& value) {
        if (name.empty()) return;   // the default
        const auto v = parse(name);
        if (!v) throw RemoteError(RemoteError::Code::BadRequest, "unknown " + what + " \"" + name + "\"");
        value = *v;
    };
    named("quantity", in.quantity(), spectralQuantityFromName, spec.quantity);
    named("window", in.window(), fftWindowFromName, spec.window);
    named("method", in.method(), spectralMethodFromName, spec.method);
    named("average", in.average(), spectralAverageFromName, spec.average);
    spec.subtractMean = !in.keep_mean();
    if (in.segment() > 0) spec.segment = in.segment();
    if (in.has_overlap()) spec.overlap = in.overlap();
    return spec;
}

void encodeSpectral(const SpectralEstimate& e, fvpb::SpectralReply* out, std::vector<zmq::message_t>& buffers) {
    out->set_x0(e.x0);
    out->set_y0(e.y0);
    out->set_width(e.width);
    out->set_height(e.height);
    out->set_valid(e.valid);
    out->set_segments(e.segments);
    encodePlane(e.values, out, buffers);
}

SpectralEstimate decodeSpectral(const fvpb::SpectralReply& in, std::vector<zmq::message_t>& frames, std::size_t first) {
    SpectralEstimate e;
    e.x0 = in.x0();
    e.y0 = in.y0();
    e.width = in.width();
    e.height = in.height();
    e.valid = in.valid();
    e.segments = in.segments();
    e.values = decodePlane(in, frames, first);
    if (!e.values.IsForged()) throw RemoteError(RemoteError::Code::BadRequest, "the reply has no array");
    return e;
}

zmq::message_t serialize(const google::protobuf::MessageLite& message) {
    // Pixels travel in their own frames, so messages are small; protobuf
    // cannot serialize anything over 2 GB.
    const std::size_t size = message.ByteSizeLong();
    if (size > static_cast<std::size_t>(std::numeric_limits<int>::max()))
        throw RemoteError(RemoteError::Code::Internal, "message too large to serialize");
    zmq::message_t out(size);
    if (!message.SerializeToArray(out.data(), static_cast<int>(size)))
        throw RemoteError(RemoteError::Code::Internal, "could not serialize message");
    return out;
}

} // namespace fv::remote::detail
