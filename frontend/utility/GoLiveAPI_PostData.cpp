#include "GoLiveAPI_PostData.hpp"
#include "BasicOutputHandler.hpp"
#include "StreamingDestinations.hpp"
#include "models/multitrack-video.hpp"

#include <utility/system-info.hpp>

#include <OBSApp.hpp>

#include <nlohmann/json.hpp>

#include <cstring>

GoLiveApi::PostData constructGoLivePost(QString streamKey, const std::optional<uint64_t> &maximum_aggregate_bitrate,
					const std::optional<uint32_t> &maximum_video_tracks, bool request_max_tracks,
					bool vod_track_enabled, const std::vector<OBSCanvasAutoRelease> &canvases,
					const MultitrackVideoRequestShape &shape)
{
	GoLiveApi::PostData post_data{};
	post_data.service = "IVS";
	post_data.schema_version = "2025-01-25";
	post_data.authentication = streamKey.toStdString();

	system_info(post_data.capabilities);

	/* Two claims reach the same line of code: this destination asked for the high-end device id on its own
	 * card (per destination, so one card can ask and the rest of the session reports its own hardware),
	 * or it asked for every track at once, which is a request no single adapter answers to. */
	if ((request_max_tracks || shape.spoof_high_end_gpu) && post_data.capabilities.gpu.has_value()) {
		for (auto &gpu : post_data.capabilities.gpu.value()) {
			switch (gpu.vendor_id) {
			case 32902: /* Intel */
				gpu.device_id = 57867;
				break;
			case 4318: /* NVIDIA */
				gpu.device_id = 11185;
				break;
			case 4098: /* AMD */
				gpu.device_id = 29772;
				break;
			default:
				break;
			}
		}
	}

	auto &client = post_data.client;

	client.name = "obs-studio";
	client.version = obs_get_version_string();

	auto add_codec = [&](const char *codec) {
		auto it = std::find(std::begin(client.supported_codecs), std::end(client.supported_codecs), codec);
		if (it != std::end(client.supported_codecs))
			return;

		client.supported_codecs.push_back(codec);
	};

	const char *encoder_id = nullptr;
	for (size_t i = 0; obs_enum_encoder_types(i, &encoder_id); i++) {
		auto codec = obs_get_encoder_codec(encoder_id);
		if (!codec)
			continue;

		if (qstricmp(codec, "h264") == 0) {
			add_codec("h264");
#ifdef ENABLE_HEVC
		} else if (qstricmp(codec, "hevc")) {
			add_codec("h265");
#endif
		} else if (qstricmp(codec, "av1")) {
			add_codec("av1");
		}
	}

	auto &preferences = post_data.preferences;
	preferences.vod_track_audio = vod_track_enabled;

	obs_video_info ovi;
	if (obs_get_video_info(&ovi))
		preferences.composition_gpu_index = ovi.adapter;

	for (const auto &canvas : canvases) {
		if (obs_canvas_get_video_info(canvas, &ovi)) {
			GoLiveApi::Canvas claimed{ovi.output_width,
						  ovi.output_height,
						  ovi.base_width,
						  ovi.base_height,
						  {ovi.fps_num, ovi.fps_den}};
			/* The claim replaces what the app would report, field by field, and never merges with it:
			 * a size sent is the size asked for, so the ladder that comes back can be read against
			 * the number the card shows. */
			if (shape.canvas_width && shape.canvas_height) {
				claimed.canvas_width = *shape.canvas_width;
				claimed.canvas_height = *shape.canvas_height;
			}
			if (shape.output_width && shape.output_height) {
				claimed.width = *shape.output_width;
				claimed.height = *shape.output_height;
			}
			if (shape.fps_numerator) {
				claimed.framerate.numerator = *shape.fps_numerator;
				claimed.framerate.denominator = shape.fps_denominator.value_or(1);
			}
			preferences.canvases.emplace_back(claimed);
		}
	}

	obs_audio_info2 oai2;
	if (obs_get_audio_info2(&oai2)) {
		preferences.audio_samples_per_sec = oai2.samples_per_sec;
		preferences.audio_channels = get_audio_channels(oai2.speakers);
		preferences.audio_fixed_buffering = oai2.fixed_buffering;
		preferences.audio_max_buffering_ms = oai2.max_buffering_ms;
	}

	if (maximum_aggregate_bitrate.has_value())
		preferences.maximum_aggregate_bitrate = maximum_aggregate_bitrate.value();

	if (maximum_video_tracks.has_value()) {
		/* Cap to maximum supported number of output encoders. */
		preferences.maximum_video_tracks =
			std::min(maximum_video_tracks.value(), static_cast<uint32_t>(MAX_OUTPUT_VIDEO_ENCODERS));
	}

	return post_data;
}

MultitrackRequestClaim constructMultitrackClaim(const StreamingDestinations &destinations, std::string_view id,
						config_t *profile_config)
{
	MultitrackRequestClaim claim;

	const auto flag = [profile_config](const char *key) {
		return config_get_bool(profile_config, "Stream1", key);
	};
	const auto amount = [profile_config](const char *key) {
		return config_get_int(profile_config, "Stream1", key);
	};

	/* Two ceilings, each behind an Auto flag: the flag set leaves the field empty, which is "report
	 * reality" - the provider is asked without a cap and answers with its own ladder. */
	if (!destinations.configBool(id, "MultitrackVideoMaximumAggregateBitrateAuto",
				     flag("MultitrackVideoMaximumAggregateBitrateAuto")))
		claim.maximum_aggregate_bitrate =
			static_cast<uint32_t>(destinations.configInt(id, "MultitrackVideoMaximumAggregateBitrate",
								     amount("MultitrackVideoMaximumAggregateBitrate")));

	if (!destinations.configBool(id, "MultitrackVideoMaximumVideoTracksAuto",
				     flag("MultitrackVideoMaximumVideoTracksAuto")))
		claim.maximum_video_tracks = static_cast<uint32_t>(destinations.configInt(
			id, "MultitrackVideoMaximumVideoTracks", amount("MultitrackVideoMaximumVideoTracks")));

	claim.request_max_tracks =
		destinations.configBool(id, "MultitrackVideoRequestMaxTracks", flag("MultitrackVideoRequestMaxTracks"));
	if (claim.request_max_tracks)
		claim.maximum_video_tracks = MAX_OUTPUT_VIDEO_ENCODERS;

	/* A size claim replaces what the app would report, field by field, and never merges with it; a base
	 * canvas with no picture claim means the picture is the base canvas (GoLiveAPI_PostData.hpp). */
	if (!destinations.configBool(id, "MultitrackVideoRequestSizeAuto", flag("MultitrackVideoRequestSizeAuto"))) {
		const long long base_w = destinations.configInt(id, "MultitrackVideoRequestCanvasWidth",
								amount("MultitrackVideoRequestCanvasWidth"));
		const long long base_h = destinations.configInt(id, "MultitrackVideoRequestCanvasHeight",
								amount("MultitrackVideoRequestCanvasHeight"));
		long long out_w = destinations.configInt(id, "MultitrackVideoRequestOutputWidth",
							 amount("MultitrackVideoRequestOutputWidth"));
		long long out_h = destinations.configInt(id, "MultitrackVideoRequestOutputHeight",
							 amount("MultitrackVideoRequestOutputHeight"));
		if (base_w > 0 && base_h > 0) {
			claim.shape.canvas_width = static_cast<uint32_t>(base_w);
			claim.shape.canvas_height = static_cast<uint32_t>(base_h);
			if (out_w <= 0 || out_h <= 0) {
				out_w = base_w;
				out_h = base_h;
			}
			claim.shape.output_width = static_cast<uint32_t>(out_w);
			claim.shape.output_height = static_cast<uint32_t>(out_h);
		}
	}
	if (!destinations.configBool(id, "MultitrackVideoRequestFpsAuto", flag("MultitrackVideoRequestFpsAuto"))) {
		const long long fps_n =
			destinations.configInt(id, "MultitrackVideoRequestFps", amount("MultitrackVideoRequestFps"));
		const long long fps_d = destinations.configInt(id, "MultitrackVideoRequestFpsDenominator",
							       amount("MultitrackVideoRequestFpsDenominator"));
		if (fps_n > 0) {
			claim.shape.fps_numerator = static_cast<uint32_t>(fps_n);
			claim.shape.fps_denominator = static_cast<uint32_t>(fps_d > 0 ? fps_d : 1);
		}
	}

	/* A claim outranks reality - that is what a claim is for - but a claim copied from a session this
	 * profile no longer runs is a question nobody is asking any more, and the file underneath can move
	 * without the app ever seeing it: the [Video] section edited by hand or by a script, a profile copied
	 * in, settings applied on another machine. The card says it on its own sentence when the dialog is
	 * open (MaxResInfoText, and FollowStaleMaxResClaim repairs the provable copy there); the request says it
	 * here, because a session that never opened Settings still leaves this machine with a ladder built for a
	 * picture it cannot produce, and the only witness would otherwise be the provider's silence
	 * (AGENTS 9.14: an override is spoken, never silently honoured into a stream nobody can upload). */
	if (claim.shape.canvas_width || claim.shape.fps_numerator) {
		/* The shape is optional field by field - "this destination states nothing" is a real state, and
		 * reading one with an unwrapped compare is the signed/unsigned mismatch MSVC turns into an error
		 * inside <optional>, so each half is taken out with its "nothing stated" answer first. */
		const uint32_t claim_w = claim.shape.canvas_width.value_or(0);
		const uint32_t claim_h = claim.shape.canvas_height.value_or(0);
		const uint32_t claim_fn = claim.shape.fps_numerator.value_or(0);
		const uint32_t claim_fd = claim.shape.fps_denominator.value_or(0);
		obs_video_info live = {};
		if (obs_get_video_info(&live) && live.base_width > 0 && live.fps_num > 0) {
			const bool size_off = claim_w > 0 &&
					      (claim_w != live.base_width || claim_h != live.base_height);
			const uint32_t live_den = live.fps_den ? live.fps_den : 1U;
			const bool rate_off = claim_fn > 0 &&
					      static_cast<uint64_t>(claim_fn) * live_den !=
						      static_cast<uint64_t>(live.fps_num) * (claim_fd ? claim_fd : 1U);
			if (size_off || rate_off) {
				const std::string named(id);
				blog(LOG_WARNING,
				     "multitrack request for destination '%s': the card claims %ux%u at %u/%u fps "
				     "while this session runs %ux%u at %u/%u - the provider answers the claim, "
				     "and its ladder may name a picture this stream cannot upload",
				     named.c_str(), claim_w, claim_h, claim_fn, claim_fd, live.base_width,
				     live.base_height, live.fps_num, live.fps_den);
			}
		}
	}
	claim.shape.spoof_high_end_gpu = destinations.configBool(id, "MultitrackVideoRequestHighEndGpu",
								 flag("MultitrackVideoRequestHighEndGpu"));

	/* The extra VOD audio track of one service, as a mixer index - the same question the primary
	 * connection asks in AdvancedOutput::SetupVodTrack(), so a per-destination session, the handler's
	 * output and the request the card sends attach the archive track the same way. A hand-typed endpoint
	 * answers only under the developer switch.
	 *
	 * `config_get_int` of a key the profile never wrote answers 0, which is why the index comparison
	 * guards and the mixer is only ever a track that exists. */
	/* The VOD copy this destination asks its ladder for, from the same rule the connection attaches:
	 * the card's [Stream-<id>] keys with the profile's [AdvOut] values behind them, the service's
	 * support, the developer switch for a hand-typed endpoint, and the range guard
	 * (StreamingDestinations::vodTrackMixerIdx, 1-based; 0 answers "no copy"). One answer for the card,
	 * the request and the wire, which is what the comment above this block promises.
	 *
	 * The form here read the profile-wide keys and compared them bare: `vod_track_index - 1` of the 0
	 * that a key the profile never wrote answers is -1, and the mixer is a size_t - a mixer of SIZE_MAX
	 * on the wire. The guard lives in the model now, so every caller inherits it. */
	if (profile_config) {
		const int vod = destinations.vodTrackMixerIdx(id);
		if (vod > 0)
			claim.vod_track_mixer = static_cast<size_t>(vod - 1);
	}

	return claim;
}

GoLiveApi::PostData constructGoLivePostForDestination(const StreamingDestinations &destinations, std::string_view id,
						      config_t *profile_config, const QString &stream_key,
						      const std::vector<OBSCanvasAutoRelease> &canvases)
{
	const MultitrackRequestClaim claim = constructMultitrackClaim(destinations, id, profile_config);
	const std::optional<uint64_t> aggregate = claim.maximum_aggregate_bitrate
							  ? std::optional<uint64_t>(*claim.maximum_aggregate_bitrate)
							  : std::optional<uint64_t>();

	return constructGoLivePost(stream_key, aggregate, claim.maximum_video_tracks, claim.request_max_tracks,
				   claim.vod_track_mixer.has_value(), canvases, claim.shape);
}
