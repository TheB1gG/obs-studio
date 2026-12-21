#pragma once

#include "models/multitrack-video.hpp"

#include <obs.hpp>
#include <util/config-file.h>

#include <QString>

#include <optional>
#include <string_view>
#include <vector>

/* What this destination claims about itself in the request the ladder is asked with.
 *
 * Every field empty means "report reality": the canvas sizes, frame rate and adapters this app is running
 * with, which is what every profile that never touched these fields sends today. A claim is stored with the
 * destination, not in the dialog that made it, and it is used at fetch time and at stream start alike - the
 * ladder a user planned against is the ladder the stream gets, or the two documents describe two machines.
 *
 * A canvas claim above the real base canvas is legal and it costs: OBS scales up to reach it. The card says
 * that in its warning line. Nothing here clamps it, and nothing here fills it in - the size sent is the size
 * asked for. */
struct MultitrackVideoRequestShape {
	std::optional<uint32_t> canvas_width;  /* the base canvas, sent as canvas_width  */
	std::optional<uint32_t> canvas_height; /* sent as canvas_height                  */
	std::optional<uint32_t> output_width;  /* the picture, sent as width             */
	std::optional<uint32_t> output_height; /* sent as height                         */
	std::optional<uint32_t> fps_numerator;
	std::optional<uint32_t> fps_denominator;
	/* Report the vendor's high-end device id for each adapter instead of the real one, for this
	 * destination alone. Only the device id is replaced: the vendor stays as the hardware reports it,
	 * because the replacement is chosen per vendor, and the adapter list is never renumbered, because
	 * composition_gpu_index is a position in it. */
	bool spoof_high_end_gpu = false;
};

GoLiveApi::PostData constructGoLivePost(QString streamKey, const std::optional<uint64_t> &maximum_aggregate_bitrate,
					const std::optional<uint32_t> &maximum_video_tracks, bool request_max_tracks,
					bool vod_track_enabled, const std::vector<OBSCanvasAutoRelease> &canvases,
					const MultitrackVideoRequestShape &shape);

class StreamingDestinations;

/* What one destination asks its ladder with, read from its stored keys: [Stream-<id>] with the [Stream1]
 * fallback, so a card can claim a different ceiling than the rest of the session.
 *
 * The read lives here, once, and the two paths that ask for a ladder go through it - the output handler's
 * prepare (which streams against the answer) and the destination card's "fetch recommended settings" (which
 * shows the answer before anything streams). A claim built twice drifts, and the two documents then describe
 * two machines: the ladder the user read on the card would not be the ladder the stream planned against.
 *
 * `service` may be null - a destination with no endpoint describes it - and the VOD-track question then
 * answers "no track" rather than reading a service it does not have. */
struct MultitrackRequestClaim {
	std::optional<uint32_t> maximum_aggregate_bitrate;
	std::optional<uint32_t> maximum_video_tracks;
	bool request_max_tracks = false;
	/* The VOD archive track this profile and service get at stream start, as a mixer index; the request
	 * states only whether the answer should carry that extra audio track. */
	std::optional<size_t> vod_track_mixer;
	MultitrackVideoRequestShape shape;
};

/* The claim of one destination: the two ceilings, the max-tracks request, the VOD track and the shape. The
 * profile config is the only configuration it reads - the service is NOT an argument, because the claim states
 * what the profile asks for, not what the endpoint is (the caller that needs the latter keeps its own service
 * object: gcc's -Wunused-parameter caught the leftover here that MSVC never reports, AGENTS 3a). */
MultitrackRequestClaim constructMultitrackClaim(const StreamingDestinations &destinations, std::string_view id,
						config_t *profile_config);

/* The request of one destination, built from its claim and its key. The canvases are the caller's: the
 * prepare path adds the extra canvas of a multitrack session, the card asks about the main one. */
GoLiveApi::PostData constructGoLivePostForDestination(const StreamingDestinations &destinations, std::string_view id,
						      config_t *profile_config, const QString &stream_key,
						      const std::vector<OBSCanvasAutoRelease> &canvases);
