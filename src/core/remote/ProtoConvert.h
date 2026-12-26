#pragma once
// Internal to fvcore: Protobuf <-> core conversions shared by RemoteServer
// and RemoteClient. Protobuf and ZeroMQ types never appear in public headers
// (a second copy of the generated code in another binary would register the
// descriptors twice).

#include "fv/core/remote/ArrayCodec.h"
#include "fv/core/remote/RemoteApi.h"
#include "fvoyager/v1/fvoyager.pb.h"

#include <zmq.hpp>

#include <cstddef>
#include <string>
#include <vector>

namespace fv::remote::detail {

namespace fvpb = ::fvoyager::v1;

fvpb::Error::Code toPb(RemoteError::Code code);
RemoteError::Code fromPb(fvpb::Error::Code code);

fvpb::TargetChanged::Kind toPb(TargetEvent event);
TargetEvent fromPb(fvpb::TargetChanged::Kind kind);

void toPb(const Region& region, fvpb::Region* out);
/// Normalises min/max order; an empty source becomes "remote".
Region fromPb(const fvpb::Region& region);
void toPb(const RoiStats& stats, fvpb::RoiStats* out);
RoiStats fromPb(const fvpb::RoiStats& stats);
void toPb(const ViewState& view, fvpb::ViewReply* out);
void toPb(const FrameSettings& settings, fvpb::FrameSettings* out);
/// Throws RemoteError(BadRequest) for a header alternate longer than one letter.
FrameSettings fromPb(const fvpb::FrameSettings& settings);
void toPb(const FrameSettingsState& state, fvpb::FrameSettingsReply* out);
FrameSettingsState fromPb(const fvpb::FrameSettingsReply& state);
/// "" for WorldSource::None, else worldSourceName().
std::string worldSourceText(WorldSource source);
WorldSource worldSourceFromText(const std::string& text);
ViewState fromPb(const fvpb::ViewReply& view);

void toPb(const TargetSummary& summary, fvpb::TargetInfo* out);
TargetSummary fromPb(const fvpb::TargetInfo& info);

/// Layers -> array headers (appended to `headers`) and one zero-copy
/// message per layer (appended to `buffers`). `headerOnly`: no pixels,
/// dtype or shape, and an empty message per layer.
void encodeLayers(const std::vector<LayerData>& layers,
                  google::protobuf::RepeatedPtrField<fvpb::ArrayHeader>* headers,
                  std::vector<zmq::message_t>& buffers, bool headerOnly = false);

/// Array headers + buffers frames[first..] -> layers. The images share the
/// message memory where possible (the frames are moved from). Throws
/// RemoteError(BadRequest) for malformed input.
std::vector<LayerData> decodeLayers(const google::protobuf::RepeatedPtrField<fvpb::ArrayHeader>& headers,
                                    std::vector<zmq::message_t>& frames, std::size_t first);

void toPb(const LayerInfo& info, fvpb::LayerGeometry* out);
/// Throws RemoteError(BadRequest) for an unknown dtype or a bad shape.
LayerInfo fromPb(const fvpb::LayerGeometry& geometry);

/// Tiles -> addresses and array headers of `out` plus one buffer each.
void encodeTiles(std::size_t level, const std::vector<TileData>& tiles, fvpb::TilesReply* out,
                 std::vector<zmq::message_t>& buffers);
/// The reverse; the images share the frames' memory where possible.
std::vector<TileData> decodeTiles(const fvpb::TilesReply& reply, std::vector<zmq::message_t>& frames,
                                  std::size_t first);

void toPb(const FrameQuery& query, fvpb::FrameQuery* out);
/// Throws RemoteError(BadRequest) for a bad crop or area.
FrameQuery fromPb(const fvpb::FrameQuery& query);
void toPb(const FrameHistogram& histogram, fvpb::HistogramReply* out);
FrameHistogram fromPb(const fvpb::HistogramReply& reply);
void toPb(const LineProfile& profile, fvpb::ProfileReply* out);
/// Throws RemoteError(BadRequest) if the columns differ in length.
LineProfile fromPb(const fvpb::ProfileReply& reply);
void toPb(const FileListing& listing, fvpb::FileList* out);
FileListing fromPb(const fvpb::FileList& list);
void toPb(const HduListing& listing, fvpb::HduList* out);
void toPb(const MathOutcome& outcome, fvpb::MathReply* out);
MathOutcome fromPb(const fvpb::MathReply& reply);
HduListing fromPb(const fvpb::HduList& list);
void encodeRaster(const FrameRaster& raster, fvpb::RasterReply* out, std::vector<zmq::message_t>& buffers);
FrameRaster decodeRaster(const fvpb::RasterReply& reply, std::vector<zmq::message_t>& frames, std::size_t first);

void toPb(const SpectralSpec& spec, fvpb::GetSpectralRequest* out);   // all but the query
/// Throws RemoteError(BadRequest) for an unknown name.
SpectralSpec spectralSpec(const fvpb::GetSpectralRequest& request);
void encodeSpectral(const SpectralEstimate& estimate, fvpb::SpectralReply* out, std::vector<zmq::message_t>& buffers);
SpectralEstimate decodeSpectral(const fvpb::SpectralReply& reply, std::vector<zmq::message_t>& frames, std::size_t first);

zmq::message_t serialize(const google::protobuf::MessageLite& message);

} // namespace fv::remote::detail
