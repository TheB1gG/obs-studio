#include "MultitrackVideoError.hpp"
#include "MultitrackVideoOutput.hpp"
#include "models/multitrack-video.hpp"
#include "GoLiveAPI_Network.hpp"
#include "GoLiveAPI_PostData.hpp"
#include "EncoderPool.hpp"
#include "MultitrackEncoderPool.hpp"

#include <OBSApp.hpp>
#include <widgets/OBSBasic.hpp>

#include <bpm.h>
#include <util/dstr.hpp>
#include <libavformat/avformat.h>

#include <QPushButton>
#include <QMessageBox>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

#include <cinttypes>
#include <stdio.h>
#include <set>
#include <string>
#include <vector>

// Codec profile strings
static const char *h264_main = "Main";
static const char *h264_high = "High";
static const char *h264_cb = "Constrained Baseline";
static const char *hevc_main = "Main";
static const char *hevc_main10 = "Main 10";
static const char *av1_main = "Main";

// Maximum reconnect attempts with an invalid key error before giving up (roughly 30 seconds with default start value)
static constexpr uint8_t MAX_RECONNECT_ATTEMPTS = 5;

// Stagger interval between live encoder resizes. Keep this >= one GOP so each session's reset +
// keyframe realignment completes before the next session starts: simultaneous NVENC resets on the
// shared encoder engine can trip a driver TDR and desync in-flight bitstream state. With up to 11
// concurrent sessions the full stagger takes N * interval; lower it only if you accept that risk.
static constexpr int RESIZE_STAGGER_INTERVAL_MS = 4000;

extern bool EncoderAvailable(const char *encoder);

// Resolves a codec name from the Go-Live JSON config to an OBS audio encoder ID.
// Falls back to the provided default (typically CoreAudio_AAC or ffmpeg_aac) if the
// requested codec's encoder is not available.
static const char *resolve_audio_encoder_id(const char *codec, const char *default_id)
{
	if (!codec || codec[0] == '\0')
		return default_id;

	if (strcmp(codec, "flac") == 0) {
		if (EncoderAvailable("ffmpeg_flac"))
			return "ffmpeg_flac";
		blog(LOG_WARNING, "MultitrackVideoOutput: FLAC encoder not available, falling back to %s", default_id);
		return default_id;
	}

	if (strcmp(codec, "opus") == 0) {
		if (EncoderAvailable("ffmpeg_opus"))
			return "ffmpeg_opus";
		blog(LOG_WARNING, "MultitrackVideoOutput: Opus encoder not available, falling back to %s", default_id);
		return default_id;
	}

	// "aac" or any unrecognized codec: use the platform default
	return default_id;
}

Qt::ConnectionType BlockingConnectionTypeFor(QObject *object)
{
	return object->thread() == QThread::currentThread() ? Qt::DirectConnection : Qt::BlockingQueuedConnection;
}

bool MultitrackVideoDeveloperModeEnabled()
{
	// Developer mode is always enabled. The --enable-multitrack-video-dev command-line argument
	// is no longer required (and is ignored). The function is kept so existing call sites in the
	// settings UI continue to work unchanged.
	return true;
}

static OBSServiceAutoRelease create_service(const GoLiveApi::Config &go_live_config,
					    const std::optional<std::string> &rtmp_url, const QString &in_stream_key,
					    std::optional<bool> use_rtmps)
{
	const char *url = nullptr;
	QString stream_key = in_stream_key;

	const auto &ingest_endpoints = go_live_config.ingest_endpoints;

	for (auto &endpoint : ingest_endpoints) {
		if (qstrnicmp("RTMP", endpoint.protocol.c_str(), 4))
			continue;

		if (use_rtmps.has_value() && *use_rtmps != (qstricmp("RTMPS", endpoint.protocol.c_str()) == 0))
			continue;

		url = endpoint.url_template.c_str();
		if (endpoint.authentication && !endpoint.authentication->empty()) {
			blog(LOG_INFO, "Using stream key supplied by autoconfig");
			stream_key = QString::fromStdString(*endpoint.authentication);
		}
		break;
	}

	if (rtmp_url.has_value()) {
		// Despite being set by user, it was set to a ""
		if (rtmp_url->empty()) {
			throw MultitrackVideoError::warning(QTStr("FailedToStartStream.NoCustomRTMPURLInSettings"));
		}

		url = rtmp_url->c_str();
		blog(LOG_INFO, "Using custom RTMP URL: '%s'", url);
	} else {
		if (!url) {
			blog(LOG_ERROR, "No RTMP URL in go live config");
			throw MultitrackVideoError::warning(QTStr("FailedToStartStream.NoRTMPURLInConfig"));
		}

		blog(LOG_INFO, "Using URL template: '%s'", url);
	}

	DStr str;
	dstr_cat(str, url);

	// dstr_find does not protect against null, and dstr_cat will
	// not initialize str if cat'ing with a null url
	if (!dstr_is_empty(str)) {
		auto found = dstr_find(str, "/{stream_key}");
		if (found)
			dstr_remove(str, found - str->array, str->len - (found - str->array));
	}

	/* The stream key itself may contain query parameters, such as
	 * "bandwidthtest" that need to be carried over. */
	QUrl parsed_user_key{in_stream_key};
	QUrlQuery user_key_query{parsed_user_key};

	QUrl parsed_key{stream_key};

	QUrl parsed_url{url};
	QUrlQuery parsed_query{parsed_url};

	for (const auto &[key, value] : user_key_query.queryItems())
		parsed_query.addQueryItem(key, value);

	if (!go_live_config.meta.config_id.empty()) {
		parsed_query.addQueryItem("clientConfigId", QString::fromStdString(go_live_config.meta.config_id));
	}

	parsed_key.setQuery(parsed_query);

	OBSDataAutoRelease settings = obs_data_create();
	obs_data_set_string(settings, "server", str->array);
	obs_data_set_string(settings, "key", parsed_key.toString().toUtf8().constData());

	auto service = obs_service_create("rtmp_custom", "multitrack video service", settings, nullptr);

	if (!service) {
		blog(LOG_WARNING, "Failed to create multitrack video service");
		throw MultitrackVideoError::warning(QTStr("FailedToStartStream.FailedToCreateMultitrackVideoService"));
	}

	return service;
}

static OBSOutputAutoRelease create_output()
{
	OBSOutputAutoRelease output = obs_output_create("rtmp_output", "rtmp multitrack video", nullptr, nullptr);

	if (!output) {
		blog(LOG_ERROR, "Failed to create multitrack video rtmp output");
		throw MultitrackVideoError::warning(QTStr("FailedToStartStream.FailedToCreateMultitrackVideoOutput"));
	}

	return output;
}

static OBSOutputAutoRelease create_recording_output(obs_data_t *settings)
{
	OBSOutputAutoRelease output;
	bool useMP4 = obs_data_get_bool(settings, "use_mp4");

	if (useMP4) {
		output = obs_output_create("mp4_output", "mp4 multitrack video", settings, nullptr);
	} else {
		output = obs_output_create("flv_output", "flv multitrack video", settings, nullptr);
	}

	if (!output) {
		blog(LOG_ERROR, "Failed to create multitrack video %s output", useMP4 ? "mp4" : "flv");
	}

	return output;
}

static void adjust_video_encoder_scaling(const obs_video_info &ovi, obs_encoder_t *video_encoder,
					 const GoLiveApi::VideoEncoderConfiguration &encoder_config,
					 size_t encoder_index)
{
	auto requested_width = encoder_config.width;
	auto requested_height = encoder_config.height;

	if (ovi.base_width < requested_width || ovi.base_height < requested_height) {
		blog(LOG_WARNING,
		     "Requested resolution exceeds canvas/available resolution for encoder %zu: %" PRIu32 "x%" PRIu32
		     " > %" PRIu32 "x%" PRIu32,
		     encoder_index, requested_width, requested_height, ovi.base_width, ovi.base_height);
	}

	/* Integer-ratio downscale detection: when the requested resolution is an exact integer fraction of
	 * the base canvas on both axes (e.g. 2160p -> 1080p is a clean 2x), BICUBIC downsampling preserves
	 * quality well, so the default scaler is ideal. Log it so the user can confirm the ladder uses clean
	 * integer ratios (avoids moire/aliasing from non-integer scales). */
	if (requested_width > 0 && requested_height > 0 && ovi.base_width >= requested_width &&
	    ovi.base_height >= requested_height && ovi.base_width % requested_width == 0 &&
	    ovi.base_height % requested_height == 0) {
		uint32_t rw = ovi.base_width / requested_width;
		uint32_t rh = ovi.base_height / requested_height;
		if (rw > 1 && rw == rh) {
			blog(LOG_INFO,
			     "Encoder %zu: integer-ratio downscale %" PRIu32 "x%" PRIu32 " -> %" PRIu32 "x%" PRIu32
			     " (%ux), using BICUBIC",
			     encoder_index, ovi.base_width, ovi.base_height, requested_width, requested_height, rw);
		}
	}

	obs_encoder_set_scaled_size(video_encoder, requested_width, requested_height);
	obs_encoder_set_gpu_scale_type(video_encoder, encoder_config.gpu_scale_type.value_or(OBS_SCALE_BICUBIC));
	obs_encoder_set_preferred_video_format(video_encoder, encoder_config.format.value_or(VIDEO_FORMAT_NV12));
	obs_encoder_set_preferred_color_space(video_encoder, encoder_config.colorspace.value_or(VIDEO_CS_709));
	obs_encoder_set_preferred_range(video_encoder, encoder_config.range.value_or(VIDEO_RANGE_PARTIAL));
}

static uint32_t closest_divisor(const obs_video_info &ovi, const media_frames_per_second &target_fps)
{
	/* The plain per-destination path derives the same divisor for a def that names a frame rate
	 * (EncoderShapeFrameRateDivisor, EncoderPool.cpp). One arithmetic, so a rendition cannot become two
	 * frame rates depending on which path built its encoder - and a session with no frame rate in its
	 * info answers 1 ("no divisor") instead of dividing by zero. */
	EncoderShapeRequest shape;
	shape.fpsNum = target_fps.numerator;
	shape.fpsDen = target_fps.denominator;
	return EncoderShapeFrameRateDivisor(ovi, shape);
}

static void adjust_encoder_frame_rate_divisor(const obs_video_info &ovi, obs_encoder_t *video_encoder,
					      const GoLiveApi::VideoEncoderConfiguration &encoder_config,
					      const size_t encoder_index)
{
	if (!encoder_config.framerate) {
		blog(LOG_WARNING, "`framerate` not specified for encoder %zu", encoder_index);
		return;
	}
	media_frames_per_second requested_fps = *encoder_config.framerate;

	if (ovi.fps_num == requested_fps.numerator && ovi.fps_den == requested_fps.denominator)
		return;

	auto divisor = closest_divisor(ovi, requested_fps);
	if (divisor <= 1)
		return;

	blog(LOG_INFO, "Setting frame rate divisor to %u for encoder %zu", divisor, encoder_index);
	obs_encoder_set_frame_rate_divisor(video_encoder, divisor);
}

static bool encoder_available(const char *type)
{
	const char *id = nullptr;

	for (size_t idx = 0; obs_enum_encoder_types(idx, &id); idx++) {
		if (strcmp(id, type) == 0)
			return true;
	}

	return false;
}

/* Auto mode bounds a provider ladder's aggregate pipeline cost: the top rendition keeps the lookahead the
 * provider asked for (that is where the bitrate is), and the rest of the ladder runs without it. The flag
 * alone is not enough: the p6/hq profile the provider names enables lookahead in the driver
 * (nvenc.c:1409-1411), and the depth is then read out of the "opts" string (nvenc.c:1418), which is what
 * sizes the bitstream ring (nvenc.c:1421-1446: (frameIntervalP + lookaheadDepth) * 4).
 *
 * Measured 2026-11-19 on a five-rendition ladder: with lookahead on four renditions, two of them reached 18 frames in
 * flight against a ring of 20, nvEncLockBitstream returned NV_ENC_ERR_OUT_OF_MEMORY, and the output
 * self-stopped 0.65 s after connect at "Total frames output: 0" while the same ladder with lookahead on its
 * top two renditions delivered 5501 frames.
 *
 * Only the depth token is touched - every other "opts" key is the provider's and stays. Returns the number
 * of renditions bounded. A config the user supplies (its defs, a developer-mode ladder file, a live override
 * typed in) must never be passed through here: invariant 14 says it reaches the encoder verbatim. */
static size_t bound_provider_ladder(GoLiveApi::Config &ladder)
{
	size_t bounded = 0;
	size_t rendition = 0;

	for (auto &row : ladder.encoder_configurations) {
		rendition++;
		if (rendition == 1)
			continue; // the top rendition keeps what the provider asked for

		nlohmann::json &settings = row.settings;
		bool touched = false;

		if (settings.contains("lookahead") && settings["lookahead"].is_boolean() &&
		    settings["lookahead"].get<bool>()) {
			settings["lookahead"] = false;
			touched = true;
		}

		if (settings.contains("opts") && settings["opts"].is_string()) {
			const std::string opts = settings["opts"].get<std::string>();
			static const char key[] = "lookaheadDepth";
			std::string kept;
			size_t start = 0;

			while (start <= opts.size()) {
				size_t comma = opts.find(',', start);
				const bool last = (comma == std::string::npos);
				const size_t end = last ? opts.size() : comma;
				std::string token = opts.substr(start, end - start);
				const size_t eq = token.find('=');
				const bool drop = (eq != std::string::npos) && token.compare(0, eq, key) == 0 &&
						  eq == sizeof(key) - 1;
				if (!drop && !token.empty()) {
					if (!kept.empty())
						kept += ',';
					kept += token;
				}
				if (last)
					break;
				start = end + 1;
			}

			if (kept != opts) {
				if (kept.empty())
					settings.erase("opts");
				else
					settings["opts"] = kept;
				touched = true;
			}
		}

		if (touched)
			bounded++;
	}

	if (bounded)
		blog(LOG_INFO,
		     "MultitrackVideoOutput: bounded the provider ladder's pipeline: lookahead and its depth token "
		     "left on the top rendition only, bounded %zu of %zu renditions (a config the user supplies is used as written)",
		     bounded, rendition);

	return bounded;
}

/* AV1 (AOM/SVT) can only encode 4:2:0 at 8 or 10 bits. Returns true if the requested format is
 * representable without a silent chroma/bit-depth downgrade. */
static bool av1_supports_format(enum video_format fmt)
{
	int h = 0, v = 0;
	video_format_chroma_subsample(fmt, &h, &v);
	return video_format_bit_depth(fmt) <= 10 && h == 2 && v == 2;
}

/* S0: the encoder object name carries the destination it belongs to. Three destinations that each fetched a
 * ladder of five renditions used to print the same five names, so neither a log line nor the stats table could
 * say which connection an encoder serves - and an encode-session budget cannot be read out of names that mean
 * nothing. The tag is the destination's display name, reduced to characters that are safe in a log line, a
 * tooltip, a widget label and an obs_data key, and capped so a long name cannot widen the stats dock; a name
 * that sanitises away to nothing (a non-ASCII name) falls back to the destination's profile id. */
std::string MultitrackEncoderTag(const std::string &name, const std::string &fallback)
{
	std::string out;
	for (const char c : name) {
		const bool safe = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
				  c == '-' || c == '_';
		if (safe)
			out.push_back(c);
		else if (!out.empty() && out.back() != '_')
			out.push_back('_');
	}
	while (!out.empty() && out.back() == '_')
		out.pop_back();
	if (out.empty())
		out = fallback;
	if (out.size() > 24)
		out.resize(24);
	return out;
}

static OBSEncoderAutoRelease create_video_encoder(DStr &name_buffer, size_t encoder_index,
						  const GoLiveApi::VideoEncoderConfiguration &encoder_config,
						  const OBSCanvasAutoRelease &canvas,
						  const std::string &destination_tag, int central_keyint)
{
	auto encoder_type = encoder_config.type.c_str();
	if (!encoder_available(encoder_type)) {
		blog(LOG_ERROR, "Encoder type '%s' not available", encoder_type);
		throw MultitrackVideoError::warning(QTStr("FailedToStartStream.EncoderNotAvailable").arg(encoder_type));
	}

	dstr_printf(name_buffer, "multitrack video %s video encoder %zu", destination_tag.c_str(), encoder_index);

	OBSDataAutoRelease encoder_settings = obs_data_create_from_json(encoder_config.settings.dump().c_str());

	/* VAAPI-based encoders unfortunately use an integer for "profile". Until a string-based "profile" can be used with
	 * VAAPI, find the corresponding integer value and update the settings with an integer-based "profile".
	 */
	if (strstr(encoder_type, "vaapi")) {
		// Move the "profile" string to "profile_str".
		const char *profile_str = obs_data_get_string(encoder_settings, "profile");
		obs_data_set_string(encoder_settings, "profile_str", profile_str);
		obs_data_item_t *profile_item = obs_data_item_byname(encoder_settings, "profile");
		obs_data_item_remove(&profile_item);
		obs_data_item_release(&profile_item);

		// Find the vaapi_profile integer based on codec type and "profile" string.
		int vaapi_profile;
		const char *codec = obs_get_encoder_codec(encoder_type);
		if (strcmp(codec, "h264") == 0) {
			if (astrcmpi(profile_str, h264_main) == 0) {
				vaapi_profile = AV_PROFILE_H264_MAIN;
			} else if (astrcmpi(profile_str, h264_high) == 0) {
				vaapi_profile = AV_PROFILE_H264_HIGH;
			} else if (astrcmpi(profile_str, h264_cb) == 0) {
				vaapi_profile = AV_PROFILE_H264_CONSTRAINED_BASELINE;
			} else {
				blog(LOG_WARNING, "Unsupported H264 profile '%s', setting to Main profile",
				     profile_str);
				vaapi_profile = AV_PROFILE_H264_MAIN;
			}
		} else if (strcmp(codec, "hevc") == 0) {
			if (astrcmpi(profile_str, hevc_main) == 0) {
				vaapi_profile = AV_PROFILE_HEVC_MAIN;
			} else if (astrcmpi(profile_str, hevc_main10) == 0) {
				vaapi_profile = AV_PROFILE_HEVC_MAIN_10;
			} else {
				blog(LOG_WARNING, "Unsupported HEVC profile '%s', setting to Main profile",
				     profile_str);
				vaapi_profile = AV_PROFILE_HEVC_MAIN;
			}
		} else if (strcmp(codec, "av1") == 0) {
			if (astrcmpi(profile_str, av1_main) == 0) {
				vaapi_profile = AV_PROFILE_AV1_MAIN;
			} else {
				blog(LOG_WARNING, "Unsupported AV1 profile '%s', setting to Main profile", profile_str);
				vaapi_profile = AV_PROFILE_AV1_MAIN;
			}
		} else {
			vaapi_profile = AV_PROFILE_UNKNOWN;
			blog(LOG_WARNING, "Unsupported codec '%s', setting profile to unknown", codec);
		}
		obs_data_set_int(encoder_settings, "profile", vaapi_profile);
	}
	obs_data_set_bool(encoder_settings, "disable_scenecut", true);

	/* E12: the row's color format/space/range are no longer pinned from the provider configuration.
	 * The def's settings reach the encoder verbatim (invariant 14): a pin the user wants is written in
	 * the def, and one the provider states that the user did not choose is advice, not an overwrite -
	 * the encoder plugin's own defaults plus what the settings object says are what gets encoded.
	 *
	 * Auto mode asks for one bit depth across the whole ladder: 8-bit NV12. A ladder row that says nothing
	 * about depth carries no color_format of its own, and the nvenc plugin's default for HEVC and AV1 is
	 * P010 (nvenc-compat.c:121, nvenc-properties.c:69) - measured on 2026-11-19, a five-rendition ladder ran
	 * 10-bit on its one HEVC rendition and 8-bit on its four h264 renditions, formats nobody had chosen. What the
	 * encoder accepts is the plugin's answer, not a list kept here: libobs builds the Color Format list
	 * the UI shows from the plugin's own capability callback / texture probe (obs-encoder.c:901-935,
	 * nvenc.c:2925-2947), so a def that names a format is left alone and the encoder decides at start. */
	if (!obs_data_has_user_value(encoder_settings, "color_format")) {
		obs_data_set_string(encoder_settings, "color_format", "NV12");
		blog(LOG_INFO,
		     "Encoder %zu: color format set to NV12 for the whole ladder (auto mode; a def that names one keeps it)",
		     encoder_index);
	}

	/* The streaming tab's central keyframe interval overrides the provider's per-rendition value and the
	 * definition's: the grid is what encoder sharing keys on, and a ladder whose renditions each carry the
	 * provider's own interval costs one encode session per interval. The provider asked for something
	 * else, so the override is said - per encoder at debug, because a five-rendition ladder on three
	 * destinations is 15 lines (AGENTS 9.16); the session's one line is PrepareStreaming's. */
	if (central_keyint > 0) {
		ApplyStreamingKeyframeInterval(encoder_settings, central_keyint);
		blog(LOG_DEBUG, "Encoder %zu: keyframe interval %d s (the streaming tab's central value)",
		     encoder_index, central_keyint);
	}

	OBSEncoderAutoRelease video_encoder =
		obs_video_encoder_create(encoder_type, name_buffer, encoder_settings, nullptr);
	if (!video_encoder) {
		blog(LOG_ERROR, "Failed to create video encoder '%s'", name_buffer->array);
		throw MultitrackVideoError::warning(
			QTStr("FailedToStartStream.FailedToCreateVideoEncoder").arg(name_buffer->array, encoder_type));
	}
	obs_encoder_set_video(video_encoder, obs_canvas_get_video(canvas));

	obs_video_info ovi;
	if (!obs_canvas_get_video_info(canvas, &ovi)) {
		blog(LOG_WARNING, "Failed to get obs_video_info while creating encoder %zu", encoder_index);
		throw MultitrackVideoError::warning(
			QTStr("FailedToStartStream.FailedToGetOBSVideoInfo").arg(name_buffer->array, encoder_type));
	}

	adjust_video_encoder_scaling(ovi, video_encoder, encoder_config, encoder_index);
	adjust_encoder_frame_rate_divisor(ovi, video_encoder, encoder_config, encoder_index);

	/* AV1 (AOM/SVT) only encodes 4:2:0 at 8/10-bit. If a higher-fidelity format was requested,
	 * reject loudly instead of silently downgrading to 4:2:0 (which would produce output that
	 * over-claims its chroma/bit-depth). */
	if (encoder_config.format) {
		const char *codec = obs_get_encoder_codec(encoder_type);
		if (codec && strcmp(codec, "av1") == 0 && !av1_supports_format(*encoder_config.format)) {
			blog(LOG_ERROR,
			     "Encoder %zu: AV1 does not support format %s; only 4:2:0 (NV12/I420/P010/I010) is supported",
			     encoder_index, get_video_format_name(*encoder_config.format));
			throw MultitrackVideoError::warning(
				QTStr("FailedToStartStream.AV1UnsupportedFormat")
					.arg(get_video_format_name(*encoder_config.format)));
		}
	}

	return video_encoder;
}

static OBSEncoderAutoRelease create_audio_encoder(const char *name, const char *audio_encoder_id, obs_data_t *settings,
						  size_t mixer_idx)
{
	OBSEncoderAutoRelease audio_encoder =
		obs_audio_encoder_create(audio_encoder_id, name, settings, mixer_idx, nullptr);
	if (!audio_encoder) {
		blog(LOG_ERROR, "Failed to create audio encoder");
		throw MultitrackVideoError::warning(QTStr("FailedToStartStream.FailedToCreateAudioEncoder"));
	}
	obs_encoder_set_audio(audio_encoder, obs_get_audio());
	return audio_encoder;
}

struct OBSOutputs {
	OBSOutputAutoRelease output, recording_output;
};

/* S1/S3: what a session holds from the encoder pool: the (key, consumer) pairs to hand back when its outputs are
 * gone, the shared handles that keep the objects alive while it uploads, and the per-rendition keys in track order -
 * the live-apply rule asks "who else is on this rendition" by index and moves a key with the shape that now runs. */
struct MultitrackLeases {
	std::vector<std::pair<std::string, std::string>> leases;
	std::vector<std::shared_ptr<MultitrackRenditionSet>> sets;
	std::vector<std::string> videoKeys; // "video:"+rendition_identity, one per track, in wire order
	/* The rendition each track was actually BUILT from - `apply_ladder_override`'s result, one per track in wire
	 * order. The row it came from keeps the provider's picture (the match guard reads it, and a definition
	 * that could move it could re-point itself at another rendition of the ladder), so this is the only place the
	 * picture an encoder runs is written down; the live-apply reference is rebuilt from it (AGENTS 9.14). */
	std::vector<GoLiveApi::VideoEncoderConfiguration> createdRenditions;
};

static OBSOutputs
SetupOBSOutput(QWidget *parent, const QString &multitrack_video_name, obs_data_t *dump_stream_to_file_config,
	       const GoLiveApi::Config &go_live_config, std::vector<OBSEncoderAutoRelease> &audio_encoders,
	       std::shared_ptr<obs_encoder_group_t> &video_encoder_group, const char *audio_encoder_id,
	       size_t main_audio_mixer, std::optional<size_t> vod_track_mixer,
	       const std::vector<OBSCanvasAutoRelease> &canvases, const std::string &destination_tag,
	       const std::string &consumer, MultitrackLeases *leases, int central_keyint,
	       const std::vector<LadderOverrideRule> &ladder_overrides, const std::string &destination_id);
static void SetupSignalHandlers(bool recording, MultitrackVideoOutput *self, obs_output_t *output, OBSSignal &start,
				OBSSignal &stop);
/* The pool keys of a ladder's renditions, in track order, defined with the rendition identity below; the live-apply
 * rule needs it to answer "would this change a rendition other connections are uploading on", and the apply
 * needs it to move each key with the shape that now runs. */
static std::vector<std::string> ladder_rendition_keys(const GoLiveApi::Config &go_live_config,
						 const std::vector<OBSCanvasAutoRelease> &canvases, int central_keyint,
						 const std::vector<LadderOverrideRule> &ladder_overrides,
						 const std::string &destination_id);

/* The one provider request of a prepare, asked up to four times before the destination is refused.
 *
 * The user's call of 2026-12-17: a ladder card whose provider did not answer used to fall through to
 * the plain branch and upload the profile's own settings on the profile's key (AGENTS 9.11's unreadable
 * session) - that fallback is removed, and the request is retried instead. Three retries sit behind the
 * first request, two seconds apart; each one says so on the record and on the app's footer, which is
 * the answer to "why is Start still spinning" while 4 x the 5-second request timeout elapses. A Cancel
 * is not a flake: that is the user's own word on the provider's warning dialog (HandleGoLiveApiErrors),
 * and nobody retries a human being. Past the last attempt the error goes up to
 * BasicOutputHandler::PrepareMultitrackSession, which refuses this destination alone - AdvancedOutput
 * no longer publishes a refused ladder as a plain connection.
 *
 * This runs on the prepare's pooled worker thread (BasicOutputHandler.cpp), which is why the banner is
 * a queued call and the wait a sleep: the UI thread is not touched, and sleeping here waits on nothing
 * libobs orders against (AGENTS 3c is about the send thread, not this one). */
static GoLiveApi::Config DownloadGoLiveConfigWithRetry(QWidget *parent, const QString &url,
						       const GoLiveApi::PostData &post_data,
						       const QString &multitrack_video_name,
						       const std::string &destination_tag)
{
	constexpr int ladder_fetch_retries = 3;
	constexpr int ladder_fetch_retry_delay_ms = 2000;

	for (int attempt = 0;; ++attempt) {
		try {
			return DownloadGoLiveConfig(parent, url, post_data, multitrack_video_name);
		} catch (const MultitrackVideoError &error) {
			if (error.type == MultitrackVideoError::Type::Cancel || attempt >= ladder_fetch_retries)
				throw;
			blog(LOG_WARNING,
			     "go live: the ladder request for destination '%s' failed (request %d of %d): %s - it is retried",
			     destination_tag.c_str(), attempt + 1, ladder_fetch_retries + 1,
			     MultitrackVideoErrorLogText(error).c_str());
			OBSBasic *main = OBSBasic::Get();
			const QString name = QString::fromStdString(destination_tag);
			const int retry = attempt + 1;
			QMetaObject::invokeMethod(
				main,
				[main, name, retry] { main->NoteLadderFetchRetry(name, retry, ladder_fetch_retries); },
				Qt::QueuedConnection);
			QThread::msleep(ladder_fetch_retry_delay_ms);
		}
	}
}

void MultitrackVideoOutput::PrepareStreaming(
	QWidget *parent, const char *service_name, obs_service_t *service, const std::optional<std::string> &rtmp_url,
	const QString &stream_key, const char *audio_encoder_id, std::optional<uint32_t> maximum_aggregate_bitrate,
	std::optional<uint32_t> maximum_video_tracks, bool request_max_tracks, std::optional<std::string> custom_config,
	obs_data_t *dump_stream_to_file_config, size_t main_audio_mixer, std::optional<size_t> vod_track_mixer,
	std::optional<bool> use_rtmps, std::optional<QString> extra_canvas, const MultitrackVideoRequestShape &shape,
	const MultitrackDestinationIdentity &destination, const std::optional<std::string> &answer_from_document,
	int keyframe_interval_sec, std::vector<LadderOverrideRule> ladder_overrides)
{
	/* The tag names this destination's encoder objects, the id is the pool's consumer name: two cards that
	 * carry the same display name are two consumers, and the sharing bookkeeping has to tell them apart. */
	const std::string &destination_tag = destination.tag;
	const std::string consumer = destination.id;
	{
		const std::lock_guard<std::mutex> current_lock{current_mutex};
		const std::lock_guard<std::mutex> current_stream_dump_lock{current_stream_dump_mutex};
		if ((current && obs_output_active(current->output_)) ||
		    (current_stream_dump && obs_output_active(current_stream_dump->output_))) {
			blog(LOG_WARNING, "Tried to prepare multitrack video output while it's already active");
			return;
		}
	}

	// A previous start attempt that failed after preparation (e.g. the encoder rejected its settings and
	// obs_output_start() returned false) leaves the session objects behind: the output never started, so no
	// "stop" signal fires and take_current() is never called. Without discarding them, the guard above would
	// treat the stale session as active and the freshly loaded config (e.g. a fixed JSON override) would be
	// silently ignored until OBS is restarted.
	if (auto stale = take_current()) {
		blog(LOG_WARNING, "MultitrackVideoOutput: discarding leftover session from a previous failed start");
		ReleaseOnMainThread(std::move(stale));
	}
	if (auto stale_dump = take_current_stream_dump()) {
		blog(LOG_WARNING,
		     "MultitrackVideoOutput: discarding leftover stream dump from a previous failed start");
		ReleaseOnMainThread(std::move(stale_dump));
	}

	restart_on_error = false;
	/* The session carries the interval its rendition keys are computed with: a live apply that diffed keys built
	 * with a different value would refuse a change that moves nothing, or allow one that moves everything
	 * (the member's comment). */
	this->keyframe_interval_sec = keyframe_interval_sec;

	/* The card's ladder overrides, kept on the session for its whole life: the encoders are built with them,
	 * the live apply diffs and re-keys the rendition keys with them, and a restart of this connection inside a live
	 * session rebuilds the same way from the kept document.
	 *
	 * Spoken once per connection, in the terms the user set them in (row, codec, mode): an override that
	 * reached an encoder has to be readable from the log, not inferred from the code (AGENTS 9.11), and the
	 * absence of this line is itself the answer to "did my override do anything". */
	this->ladder_overrides = std::move(ladder_overrides);
	ladder_override_destination = destination.id;
	if (!this->ladder_overrides.empty()) {
		std::string summary;
		for (const LadderOverrideRule &rule : this->ladder_overrides) {
			if (!summary.empty())
				summary += ", ";
			/* A mirror is named without the codec arrow: the staged definition carries the row's own
			 * codec, so an arrow would print one codec twice and read as a substitution that never
			 * happened. The mode form stays byte-for-byte what t73 pins. */
			if (rule.mirror)
				summary += rule.providerRow + " (this card's staged definition of the row)";
			else
				summary +=
					rule.providerRow + " -> " + rule.type +
					(rule.dedicated ? " (dedicated: its own encode)" : " (shared where possible)");
		}
		blog(LOG_INFO,
		     "MultitrackVideoOutput: destination '%s' carries %zu ladder override(s) of its pool, which "
		     "outrank the provider's settings on the rows they name: %s",
		     destination_tag.c_str(), this->ladder_overrides.size(), summary.c_str());
	}

	std::optional<GoLiveApi::Config> go_live_config;
	std::optional<GoLiveApi::Config> custom;
	/* J1: a restart inside a live session is answered from the document this session already has. It
	 * takes the shape the ladder file and the profile's own document already take through this function
	 * (a custom config), and it outranks the address the service carries, so no provider request goes
	 * out: the provider answers differently every time (§9.16), and a second answer would name renditions
	 * the other connections are not encoding. */
	const bool answer_from_cache = answer_from_document.has_value();
	if (answer_from_cache)
		custom_config = answer_from_document;
	bool is_custom_config = custom_config.has_value();
	auto auto_config_url = MultitrackVideoAutoConfigURL(service);

	OBSDataAutoRelease service_settings = obs_service_get_settings(service);
	auto multitrack_video_name = QTStr("Basic.Settings.Stream.MultitrackVideoLabel");
	if (obs_data_has_user_value(service_settings, "multitrack_video_name")) {
		multitrack_video_name = obs_data_get_string(service_settings, "multitrack_video_name");
	}

	auto auto_config_url_data = auto_config_url.toUtf8();

	std::vector<OBSCanvasAutoRelease> canvases;

	canvases.emplace_back(obs_get_main_canvas());
	if (extra_canvas) {
		obs_canvas_t *canvas = obs_get_canvas_by_uuid(extra_canvas->toUtf8().constData());
		if (!canvas) {
			throw MultitrackVideoError::critical(QTStr("FailedToStartStream.MissingCanvas"));
		}
		canvases.emplace_back(canvas);
	}

	std::string canvasNames;
	for (const auto &canvas : canvases) {
		if (!canvasNames.empty())
			canvasNames += ", ";

		canvasNames += obs_canvas_get_name(canvas);
	}

	DStr vod_track_info_storage;
	if (vod_track_mixer.has_value())
		dstr_printf(vod_track_info_storage, "Yes (mixer: %zu)", vod_track_mixer.value());

	/* The size and the rate this destination puts in its own request, named in the log the session starts
	 * with: a claim that came off the card has to be readable in the session, and a line that says
	 * "max tracks: Set" while the provider was told 1080p30 and the canvas is 4K leaves the difference to
	 * be guessed (AGENTS 9.14 - the promise the UI made is the number the request carries). */
	DStr canvas_claim_storage;
	if (shape.canvas_width && shape.canvas_height)
		dstr_printf(canvas_claim_storage, "%u x %u (picture %u x %u)", *shape.canvas_width,
			    *shape.canvas_height, shape.output_width.value_or(*shape.canvas_width),
			    shape.output_height.value_or(*shape.canvas_height));
	else
		dstr_printf(canvas_claim_storage, "the session's canvas (auto)");

	DStr fps_claim_storage;
	if (shape.fps_numerator)
		dstr_printf(fps_claim_storage, "%u/%u", *shape.fps_numerator, shape.fps_denominator.value_or(1));
	else
		dstr_printf(fps_claim_storage, "the session's rate (auto)");

	blog(LOG_INFO,
	     "Preparing enhanced broadcasting stream for:\n"
	     "    custom config:  %s\n"
	     "    config url:     %s\n"
	     "  settings:\n"
	     "    service:               %s\n"
	     "    request max tracks:    %s\n"
	     "    max aggregate bitrate: %s (\"%" PRIu32 "\")\n"
	     "    max video tracks:      %s (\"%" PRIu32 "\")\n"
	     "    custom rtmp url:       %s ('%s')\n"
	     "    vod track:             %s\n"
	     "    canvas claim:          %s\n"
	     "    frame-rate claim:      %s\n"
	     "    canvases:              %s",
	     is_custom_config ? "Yes" : "No", !auto_config_url.isEmpty() ? auto_config_url_data.constData() : "(null)",
	     service_name, request_max_tracks ? "Yes" : "No", maximum_aggregate_bitrate.has_value() ? "Set" : "Auto",
	     maximum_aggregate_bitrate.value_or(0), maximum_video_tracks.has_value() ? "Set" : "Auto",
	     maximum_video_tracks.value_or(0), rtmp_url.has_value() ? "Yes" : "No",
	     rtmp_url.has_value() ? rtmp_url->c_str() : "",
	     vod_track_info_storage->array ? vod_track_info_storage->array : "No", canvas_claim_storage->array,
	     fps_claim_storage->array, canvasNames.c_str());

	const bool custom_config_only =
		answer_from_cache ||
		(auto_config_url.isEmpty() && MultitrackVideoDeveloperModeEnabled() && custom_config.has_value() &&
		 strcmp(obs_service_get_id(service), "rtmp_custom") == 0);

	if (!custom_config_only) {
		auto go_live_post = constructGoLivePost(stream_key, maximum_aggregate_bitrate, maximum_video_tracks,
							request_max_tracks, vod_track_mixer.has_value(), canvases,
							shape);

		go_live_config = DownloadGoLiveConfigWithRetry(parent, auto_config_url, go_live_post,
							       multitrack_video_name, destination_tag);
	}

	if (custom_config.has_value()) {
		GoLiveApi::Config parsed_custom;
		try {
			parsed_custom = nlohmann::json::parse(*custom_config);
		} catch (const nlohmann::json::exception &exception) {
			blog(LOG_WARNING, "Failed to parse custom config: %s", exception.what());
			throw MultitrackVideoError::critical(QTStr("FailedToStartStream.InvalidCustomConfig"));
		}

		// copy unique ID from go live request
		if (go_live_config.has_value()) {
			parsed_custom.meta.config_id = go_live_config->meta.config_id;
			blog(LOG_INFO, "Using config_id from go live config with custom config: %s",
			     parsed_custom.meta.config_id.c_str());
		}

		nlohmann::json custom_data = parsed_custom;
		/* The developer-mode ladder file, logged the way a provider answer now is (GoLiveAPI_Network.cpp):
		 * the info line is one line that says what was chosen and what it holds, and the pretty document
		 * is debug. The presence of this line is the channel three gate cases read as "the session ran
		 * the ladder file" (t43, t56, t57), so it stays at info - what leaves is the 4-space dump of the
		 * whole document, which cost ~200 lines per session start for a file nobody scans. */
		blog(LOG_INFO, "Using custom go live config: %s", custom_data.dump().c_str());
		blog(LOG_DEBUG, "Using custom go live config (pretty): %s", custom_data.dump(4).c_str());

		custom.emplace(std::move(parsed_custom));
	}

	if (go_live_config.has_value()) {
		blog(LOG_INFO, "Enhanced broadcasting config_id: '%s'", go_live_config->meta.config_id.c_str());
	}

	if (!go_live_config && !custom) {
		blog(LOG_ERROR, "MultitrackVideoOutput: no config set, this should never happen");
		throw MultitrackVideoError::warning(QTStr("FailedToStartStream.NoConfig"));
	}

	/* E12: the ladder is the provider's advice, not the user's choice - except when the destination
	 * brought its own config (its defs, or a developer-mode ladder file), which IS the user and is used
	 * exactly as written. bound_provider_ladder() states what auto mode does to a provider ladder and why.
	 * The bounded text is what gets stored as the live-apply reference below, so a mid-stream revert to the
	 * provider's ladder cannot restore the shape auto mode refuses to run. */
	const bool ladder_from_provider = !custom.has_value();
	GoLiveApi::Config provider_config;
	bool have_provider = false;
	if (go_live_config) {
		provider_config = *go_live_config;
		have_provider = true;
		if (ladder_from_provider)
			bound_provider_ladder(provider_config);
	}

	GoLiveApi::Config output_config = ladder_from_provider ? provider_config : *custom;
	const auto &service_config = go_live_config ? *go_live_config : *custom;

	// Stored with the output objects so live applies can diff against what is actually running.
	std::string active_override_json = nlohmann::json(output_config).dump();

	// The go-live API config, kept for the life of the stream so "None" can revert a running stream to it -
	// in the shape auto mode runs it, because that is the only shape this session is willing to encode.
	std::string go_live_override_json = have_provider ? nlohmann::json(provider_config).dump() : std::string();

	/* S0: the encode cost of this ladder, named in the log while it is being paid for. Each video
	 * rendition of a ladder is its own encoder object, and an object is what a hardware encoder opens a
	 * session on, so this is the number the adapter's concurrent-session cap applies to - times the
	 * number of connections that carry a ladder of their own. Measured 2026-11-23: three Twitch cards,
	 * five renditions each, asked for 15 sessions on an adapter that grants 12, and the third
	 * destination died at NV_ENC_ERR_INCOMPATIBLE_CLIENT_KEY with the arithmetic nowhere in the log. */
	budget.video = output_config.encoder_configurations.size();
	budget.audio = output_config.audio_configurations.live.size();
	if (output_config.audio_configurations.vod)
		budget.audio += output_config.audio_configurations.vod->size();

	{
		const std::string tracks = maximum_video_tracks.has_value() ? std::to_string(*maximum_video_tracks)
									    : "Auto";
		const std::string bitrate_ceiling =
			maximum_aggregate_bitrate.has_value() ? std::to_string(*maximum_aggregate_bitrate) : "Auto";
		blog(LOG_INFO,
		     "MultitrackVideoOutput: destination '%s' opens %zu video encoder(s) and %zu audio "
		     "encoder(s) for its ladder: one encode session per video rendition, per connection "
		     "(requested max video tracks: %s, aggregate bitrate ceiling: %s, ladder source: %s)",
		     destination_tag.c_str(), budget.video, budget.audio, tracks.c_str(), bitrate_ceiling.c_str(),
		     answer_from_cache
			     ? "the document this session already fetched (no second provider request)"
			     : (is_custom_config ? "the document this destination carries" : "the provider's answer"));
	}

	/* The central keyframe interval, spoken once per connection: the provider's ladder names its own
	 * per-rendition interval and a definition can carry one, and this session overrides both - a refusal of a
	 * request has to be readable from the log, not inferred from the code (AGENTS 9.14). */
	if (keyframe_interval_sec > 0)
		blog(LOG_INFO,
		     "MultitrackVideoOutput: destination '%s' encodes a keyframe every %d s on every video "
		     "encoder of every streaming connection (the streaming tab's central interval), overriding "
		     "the provider's per-rendition keyint_sec and each definition's own; the sharing identity uses "
		     "the same value, so renditions that differ in nothing else share one encode",
		     destination_tag.c_str(), keyframe_interval_sec);

	std::vector<OBSEncoderAutoRelease> audio_encoders;
	std::shared_ptr<obs_encoder_group_t> video_encoder_group;
	MultitrackLeases leases;
	/* The **member**, not the parameter: the parameter was moved into it above, and a moved-from vector reaches
	 * the rendition loop as "no override". Measured 2026-11-26 on the first round of this feature: the session
	 * printed that it carries 2 overrides and then "0 rendition(s) encode a ladder override" - the summary line read
	 * the member, the builders read the emptied parameter. */
	auto outputs = SetupOBSOutput(parent, multitrack_video_name, dump_stream_to_file_config, output_config,
				      audio_encoders, video_encoder_group, audio_encoder_id, main_audio_mixer,
				      vod_track_mixer, canvases, destination_tag, consumer, &leases,
				      keyframe_interval_sec, this->ladder_overrides, destination.id);

	/* The live-apply reference has to describe the picture this session's encoders were BUILT with, not the
	 * provider's row. `apply_ladder_override` puts a definition's armed live claim on a copy (`rendition`) and
	 * leaves the row's own width/height/framerate alone on purpose - the match guard reads them, and a
	 * definition that could move them could re-point itself at another rendition of the ladder - so the document
	 * stored as the diff reference said 2560x1440 for a rendition whose encoder ran 3840x2160. The Normal / Res
	 * override pair restates a row and lets `ApplyConfigOverride` diff it against this reference, so it
	 * found no resolution change in either direction and queued nothing: that press moved a scaler and a
	 * frame-rate divisor and no picture at all (measured 2026-12-20, two ladder destinations sharing three
	 * renditions, the top rendition claiming 3840x2160 over a 2560x1440 row).
	 *
	 * Only the four fields the pair moves are copied, and only into `active_override_json`: the colour trio
	 * and the settings stay the row's, because the pair never writes them and a reference that did would
	 * make every apply report a deferred change nobody asked for (AGENTS 9.20's split, restart-only).
	 * `go_live_config_json_` stays the provider's document - it is what "None" reverts to, and reverting to
	 * a card's claim is not reverting to the provider. `output_config` has no reader after
	 * `SetupOBSOutput`, so rebuilding it here touches nothing else. */
	if (leases.createdRenditions.size() == output_config.encoder_configurations.size()) {
		for (size_t i = 0; i < leases.createdRenditions.size(); i++) {
			GoLiveApi::VideoEncoderConfiguration &row = output_config.encoder_configurations[i];
			const GoLiveApi::VideoEncoderConfiguration &created = leases.createdRenditions[i];
			row.width = created.width;
			row.height = created.height;
			row.framerate = created.framerate;
			row.gpu_scale_type = created.gpu_scale_type;
		}
		active_override_json = nlohmann::json(output_config).dump();
	} else {
		(blog(LOG_WARNING,
		      "MultitrackVideoOutput: the live-apply reference keeps the provider's pictures - this session "
		      "built %zu rendition(s) and reported %zu, so the Normal / Res override pair cannot diff against "
		      "what the encoders run",
		      output_config.encoder_configurations.size(), leases.createdRenditions.size()));
	}

	/* S1: what the ladder really cost, once the pool has answered. The fan-out adds the sets up by key, so a
	 * rendition set several destinations joined is counted once - that sum is what the adapter's
	 * concurrent-session cap is spent against - and a destination that joined a set states in its own line
	 * what the join saved. */
	auto &pool = MultitrackEncoderPool::instance();
	budget.sets.clear();
	for (size_t i = 0; i < leases.sets.size(); i++) {
		MultitrackVideoOutput::EncoderBudget::Set set;
		set.key = leases.leases[i].first;
		set.objects = leases.sets[i] ? leases.sets[i]->encoders.size() : 0;
		set.consumers = pool.consumers(set.key);
		budget.sets.push_back(std::move(set));
	}

	/* One line per destination says what the pool gave it (create_video_encoders); the per-rendition joins are not
	 * logged, and the fan-out's line gives the session's totals. A session of three destinations on a
	 * five-rendition ladder is 15 rendition keys, and a log that names each of them is noise, not information. */
	auto output = std::move(outputs.output);
	auto recording_output = std::move(outputs.recording_output);
	if (!output)
		throw MultitrackVideoError::warning(
			QTStr("FailedToStartStream.MultitrackVideoNotBuildable").arg(multitrack_video_name));

	auto multitrack_video_service = create_service(service_config, rtmp_url, stream_key, use_rtmps);
	if (!multitrack_video_service)
		throw MultitrackVideoError::warning(
			QTStr("FailedToStartStream.MultitrackVideoNotBuildable").arg(multitrack_video_name));

	obs_output_set_service(output, multitrack_video_service);

	// Register the BPM (Broadcast Performance Metrics) callback
	obs_output_add_packet_callback(output, bpm_inject, NULL);

	// Set callback to prevent reconnection attempts once the stream key has become invalid
	static auto reconnect_cb = [](void *param, obs_output_t *, int code) -> bool {
		auto _this = static_cast<MultitrackVideoOutput *>(param);
		return code != OBS_OUTPUT_INVALID_STREAM || (_this->reconnect_attempts++ < MAX_RECONNECT_ATTEMPTS);
	};
	obs_output_set_reconnect_callback(output, reconnect_cb, this);

	OBSSignal start_streaming;
	OBSSignal stop_streaming;
	SetupSignalHandlers(false, this, output, start_streaming, stop_streaming);

	if (dump_stream_to_file_config && recording_output) {
		OBSSignal start_recording;
		OBSSignal stop_recording;
		SetupSignalHandlers(true, this, recording_output, start_recording, stop_recording);

		decltype(audio_encoders) recording_audio_encoders;
		recording_audio_encoders.reserve(audio_encoders.size());
		for (auto &encoder : audio_encoders) {
			recording_audio_encoders.emplace_back(obs_encoder_get_ref(encoder));
		}

		std::vector<OBSCanvasAutoRelease> recording_canvases(canvases.size());
		for (const auto &canvas : canvases) {
			recording_canvases.emplace_back(obs_canvas_get_ref(canvas));
		}

		{
			const std::lock_guard current_stream_dump_lock{current_stream_dump_mutex};
			current_stream_dump.emplace(OBSOutputObjects{
				std::move(recording_output),
				video_encoder_group,
				std::move(recording_audio_encoders),
				nullptr,
				std::move(start_recording),
				std::move(stop_recording),
				std::move(recording_canvases),
				active_override_json,
				go_live_override_json,
			});

			/* S1: the dump uploads on its stream's encoder objects, so it joins the same rendition
			 * sets under a consumer name of its own. That is what keeps the two lifetimes separate:
			 * a dump stops with the stream and is released first, and the encoders go only when the
			 * last of the two consumers is gone. A shared consumer name (the destination id alone)
			 * would let the dump's release destroy encoders the stream is still encoding on. */
			const std::string dump_consumer = consumer + "#dump";
			for (size_t i = 0; i < leases.sets.size(); i++) {
				const std::string &key = leases.leases[i].first;
				auto set = MultitrackEncoderPool::instance().join(key, dump_consumer);
				if (!set)
					continue;
				current_stream_dump->pool_leases.emplace_back(key, dump_consumer);
				current_stream_dump->pool_sets.push_back(std::move(set));
			}
			current_stream_dump->videoKeys = leases.videoKeys;
			current_stream_dump->poolConsumer = dump_consumer;
		}
	}

	const std::lock_guard current_lock{current_mutex};
	current.emplace(OBSOutputObjects{
		std::move(output),
		video_encoder_group,
		std::move(audio_encoders),
		std::move(multitrack_video_service),
		std::move(start_streaming),
		std::move(stop_streaming),
		std::move(canvases),
		active_override_json,
		go_live_override_json,
	});
	/* S1: the pool leases ride with the objects that use them. They are declared last in the struct, so they
	 * are dropped after the output's own encoder references, and the release call in ReleaseOnMainThread runs
	 * before any of the members go at all - the ordering AGENTS §3b asks of an owning reference. */
	current->pool_leases = std::move(leases.leases);
	current->pool_sets = std::move(leases.sets);
	current->videoKeys = std::move(leases.videoKeys);
	current->poolConsumer = consumer;
}

namespace {

// Collects all audio encoder configurations in output order (live tracks first, then VOD), mirroring the way
// encoders are attached to the multitrack video output at start time.
std::vector<GoLiveApi::AudioEncoderConfiguration> collect_audio_configurations(const GoLiveApi::Config &config)
{
	std::vector<GoLiveApi::AudioEncoderConfiguration> configs;
	configs.insert(configs.end(), config.audio_configurations.live.begin(), config.audio_configurations.live.end());
	if (config.audio_configurations.vod.has_value()) {
		configs.insert(configs.end(), config.audio_configurations.vod->begin(),
			       config.audio_configurations.vod->end());
	}
	return configs;
}

/* E11: apply_audio_vbr_override() deleted. The def's rate control and bitrate reach the
 * encoder verbatim; a codec that cannot honour them fails at start, naming itself. */

// Logs which fields of an encoder's settings blob changed between the stored and new configuration.
void log_changed_settings_fields(const char *kind, size_t index, const nlohmann::json &old_settings,
				 const nlohmann::json &new_settings)
{
	std::string changes;
	for (const auto &item : new_settings.items()) {
		const auto &key = item.key();
		if (!old_settings.contains(key))
			continue;

		if (item.value() == old_settings[key])
			continue;

		if (!changes.empty())
			changes += ", ";

		changes += key + " (" + old_settings[key].dump() + " -> " + item.value().dump() + ")";
	}

	if (changes.empty()) {
		blog(LOG_INFO, "MultitrackVideoOutput: %s encoder %zu refreshed live settings", kind, index);
		return;
	}

	std::string line = " changed fields: " + changes;
	blog(LOG_INFO, "MultitrackVideoOutput: %s encoder %zu updated live:%s", kind, index, line.c_str());
}

} // namespace

static const char *scale_type_to_string(enum obs_scale_type type)
{
	switch (type) {
	case OBS_SCALE_DISABLE:
		return "OBS_SCALE_DISABLE";
	case OBS_SCALE_POINT:
		return "OBS_SCALE_POINT";
	case OBS_SCALE_BICUBIC:
		return "OBS_SCALE_BICUBIC";
	case OBS_SCALE_BILINEAR:
		return "OBS_SCALE_BILINEAR";
	case OBS_SCALE_LANCZOS:
		return "OBS_SCALE_LANCZOS";
	case OBS_SCALE_AREA:
		return "OBS_SCALE_AREA";
	case OBS_SCALE_BLERP:
		return "OBS_SCALE_BLERP";
	case OBS_SCALE_BILINEAR_LOWRES:
		return "OBS_SCALE_BILINEAR_LOWRES";
	case OBS_SCALE_INTEGER_AREA:
		return "OBS_SCALE_INTEGER_AREA";
	}

	return "unknown";
}

static const char *colorspace_to_string(enum video_colorspace space)
{
	switch (space) {
	case VIDEO_CS_DEFAULT:
		return "VIDEO_CS_DEFAULT";
	case VIDEO_CS_601:
		return "VIDEO_CS_601";
	case VIDEO_CS_709:
		return "VIDEO_CS_709";
	case VIDEO_CS_SRGB:
		return "VIDEO_CS_SRGB";
	case VIDEO_CS_2100_PQ:
		return "VIDEO_CS_2100_PQ";
	case VIDEO_CS_2100_HLG:
		return "VIDEO_CS_2100_HLG";
	}

	return "unknown";
}

static const char *range_to_string(enum video_range_type range)
{
	switch (range) {
	case VIDEO_RANGE_DEFAULT:
		return "VIDEO_RANGE_DEFAULT";
	case VIDEO_RANGE_PARTIAL:
		return "VIDEO_RANGE_PARTIAL";
	case VIDEO_RANGE_FULL:
		return "VIDEO_RANGE_FULL";
	}

	return "unknown";
}

MultitrackVideoOutput::~MultitrackVideoOutput()
{
	/* The teardown that always runs, and the only one that runs when the app is closed with a live
	 * session: hand the pool's encoder references back before the members below die, so nothing stays
	 * registered into obs_free_data() (the ordering AGENTS §3b demands, and §9.16's lease rule). A normal
	 * stop already released them through the posted ReleaseOnMainThread, which makes this a no-op.
	 *
	 * The BPM data goes on the same principle and for the same reason: its own teardown sits on the output's
	 * stop signal, so a quit with the session live leaves one metrics block per video track per output plus
	 * the bpm_metrics array live at obs_free_data() - 31 blocks on t64's three ladder destinations, the last
	 * thing still in the count once settingsData() stopped orphaning an obs_data per form (AGENTS §3b's
	 * one-owner rule again, §9.16's "the release belongs in the destructor", and §9.17's habit of reading
	 * every exit path that owns something). */
	ReleaseLeasesNow();
	ReleaseBpmNow();

	if (resize_stagger_timer) {
		resize_stagger_timer->stop();
		delete resize_stagger_timer;
		resize_stagger_timer = nullptr;
	}
}

void MultitrackVideoOutput::StartResizeStagger()
{
	if (pending_resizes.empty())
		return;

	if (!resize_stagger_timer) {
		resize_stagger_timer = new QTimer;
		QObject::connect(resize_stagger_timer, &QTimer::timeout, [this] { ApplyNextStaggeredResize(); });
	}

	if (!resize_stagger_timer->isActive()) {
		// Fresh stagger: apply the first resize now, then tick for the rest.
		ApplyNextStaggeredResize();
		if (!pending_resizes.empty())
			resize_stagger_timer->start(RESIZE_STAGGER_INTERVAL_MS);
	}

	blog(LOG_INFO, "MultitrackVideoOutput: staggering live encoder resizes (%zu queued, %d ms interval)",
	     pending_resizes.size(), RESIZE_STAGGER_INTERVAL_MS);
}

void MultitrackVideoOutput::ApplyNextStaggeredResize()
{
	if (pending_resizes.empty()) {
		if (resize_stagger_timer)
			resize_stagger_timer->stop();
		blog(LOG_INFO, "MultitrackVideoOutput: staggered encoder resizes complete");
		return;
	}

	PendingResize next = std::move(pending_resizes.front());
	pending_resizes.erase(pending_resizes.begin());

	obs_encoder_t *encoder = next.encoder.Get();
	if (!encoder || !obs_encoder_active(encoder)) {
		blog(LOG_WARNING,
		     "MultitrackVideoOutput: encoder no longer active, aborting staggered resize (%zu remaining)",
		     pending_resizes.size());
		pending_resizes.clear();
		if (resize_stagger_timer)
			resize_stagger_timer->stop();
		return;
	}

	char line[160];
	snprintf(line, sizeof(line), "video encoder resolution -> %" PRIu32 "x%" PRIu32 " (staggered)", next.width,
		 next.height);
	blog(LOG_INFO, "MultitrackVideoOutput: applied live:%s", line);
	obs_encoder_set_scaled_size(encoder, next.width, next.height);
}

bool MultitrackVideoOutput::ApplyConfigOverride(const std::string &custom_config_json, std::string *failure_reason)
{
	auto fail = [&](const char *reason) {
		blog(LOG_ERROR, "MultitrackVideoOutput: failed to apply config override live: %s", reason);
		if (failure_reason)
			*failure_reason = reason;
		return false;
	};

	if (custom_config_json.empty())
		return fail("the config override text is empty");

	GoLiveApi::Config new_config;
	try {
		new_config = nlohmann::json::parse(custom_config_json);
	} catch (const nlohmann::json::exception &e) {
		std::string reason = "invalid JSON: ";
		reason += e.what();
		return fail(reason.c_str());
	}

	if (new_config.encoder_configurations.empty())
		return fail("the config contains no video encoder configurations");
	for (const auto &encoder_config : new_config.encoder_configurations) {
		if (!encoder_config.settings.is_object() || encoder_config.settings.empty())
			return fail("a video encoder configuration has no settings object");
	}

	size_t canvas_count;
	{
		const std::lock_guard lock{current_mutex};
		canvas_count = current ? current->canvases.size() : 0u;
	}
	for (const auto &encoder_config : new_config.encoder_configurations) {
		if (encoder_config.canvas_index >= canvas_count)
			return fail("the config references a canvas that is not in use");
	}

	const std::lock_guard lock{current_mutex};
	if (!current || !current->output_)
		return fail("no multitrack video output has been prepared yet");
	if (!obs_output_active(current->output_))
		return fail("the stream is not active yet");

	/* S1: the live-apply rule of a shared rendition set.
	 *
	 * A live apply reconfigures the encoders this session runs. When the set is shared, those objects are the
	 * bitstream of the other destinations too, so an apply that moves the set's identity - a size, a frame
	 * rate, a bitrate, a codec - silently restreams connections the user did not touch. Refuse it and name the
	 * reason: the card that asked for the apply carries the sentence, and the choice between "restart this
	 * connection" and "restart the session" belongs to the user, not to a side effect on a third destination.
	 *
	 * An apply that does not move the identity is the same ladder said twice and changes nothing, so it stays
	 * allowed. The identity-changing applies of an unshared set are unaffected by this rule. */
	if (!current->videoKeys.empty()) {
		const auto new_keys = ladder_rendition_keys(new_config, current->canvases, keyframe_interval_sec,
						       ladder_overrides, ladder_override_destination);
		for (size_t i = 0; i < new_keys.size() && i < current->videoKeys.size(); i++) {
			if (new_keys[i] == current->videoKeys[i])
				continue;
			if (MultitrackEncoderPool::instance().consumers(current->videoKeys[i]) > 1)
				return fail("this connection encodes a rendition that other destinations share: "
					    "applying a different shape would change their streams too. Restart "
					    "this connection alone to encode a ladder of its own");
		}
	}

	auto &objects = *current;
	if (objects.config_json_.empty())
		return fail("the active session has no stored config to compare against");

	GoLiveApi::Config old_config;
	try {
		old_config = nlohmann::json::parse(objects.config_json_);
	} catch (const nlohmann::json::exception &e) {
		std::string reason = "the stored session config is corrupted: ";
		reason += e.what();
		return fail(reason.c_str());
	}

	// Nothing changed, nothing to do.
	if (objects.config_json_ == nlohmann::json(new_config).dump()) {
		blog(LOG_INFO, "MultitrackVideoOutput: config override unchanged, nothing to apply");
		return true;
	}

	const auto &new_videos = new_config.encoder_configurations;
	const auto &old_videos = old_config.encoder_configurations;

	if (old_videos.size() != new_videos.size()) {
		char line[128];
		snprintf(line, sizeof(line), "video track count %zu -> %zu", old_videos.size(), new_videos.size());
		blog(LOG_WARNING, "MultitrackVideoOutput: deferred change (%s) - applies when streaming restarts",
		     line);
	}

	for (size_t i = 0; old_videos.size() > i && new_videos.size() > i; i++) {
		const auto &old_encoder_config = old_videos[i];
		const auto &new_encoder_config = new_videos[i];

		if (old_encoder_config.type != new_encoder_config.type) {
			char line[192];
			snprintf(line, sizeof(line), "video encoder %zu codec (%s -> %s)", i,
				 old_encoder_config.type.c_str(), new_encoder_config.type.c_str());
			blog(LOG_WARNING,
			     "MultitrackVideoOutput: deferred change (%s) - applies when streaming restarts", line);
			continue;
		}

		const bool framerate_changed =
			old_encoder_config.framerate.has_value() != new_encoder_config.framerate.has_value() ||
			(old_encoder_config.framerate && new_encoder_config.framerate &&
			 ((*old_encoder_config.framerate).numerator != (*new_encoder_config.framerate).numerator ||
			  (*old_encoder_config.framerate).denominator != (*new_encoder_config.framerate).denominator));

		const bool structural_video_change = old_encoder_config.width != new_encoder_config.width ||
						     old_encoder_config.height != new_encoder_config.height ||
						     old_encoder_config.gpu_scale_type !=
							     new_encoder_config.gpu_scale_type ||
						     old_encoder_config.colorspace != new_encoder_config.colorspace ||
						     old_encoder_config.range != new_encoder_config.range ||
						     old_encoder_config.format != new_encoder_config.format;

		const bool supports_live_resize = strstr(new_encoder_config.type.c_str(), "nvenc") != nullptr ||
						  strstr(new_encoder_config.type.c_str(), "qsv") != nullptr ||
						  strstr(new_encoder_config.type.c_str(), "x264") != nullptr ||
						  strstr(new_encoder_config.type.c_str(), "x265") != nullptr;
		const bool resolution_changed = old_encoder_config.width != new_encoder_config.width ||
						old_encoder_config.height != new_encoder_config.height;
		const bool scale_type_changed = old_encoder_config.gpu_scale_type != new_encoder_config.gpu_scale_type;
		const bool colorspace_changed = old_encoder_config.colorspace != new_encoder_config.colorspace;
		const bool range_changed = old_encoder_config.range != new_encoder_config.range;
		const bool format_changed = old_encoder_config.format != new_encoder_config.format;

		obs_encoder_t *encoder = obs_output_get_video_encoder2(objects.output_, i);
		if (!encoder) {
			blog(LOG_ERROR, "MultitrackVideoOutput: failed to get video encoder %zu for live update", i);
			continue;
		}

		if (supports_live_resize) {
			// NVENC/QSV/x264/x265 apply scale type and resolution changes live: the libobs setter re-points the
			// rescale mix right away (see live_rebind_encoder_mix in obs-encoder.c), and the encoder detects
			// input size changes on its encode side. All four defer the session re-open to the next shared
			// keyframe boundary so the new session's starting IDR lands exactly on-grid (while waiting, frames
			// are scaled to the old resolution), keeping all multitrack tracks keyframe-aligned. NVENC falls
			// back to an immediate in-place re-init when it is not grouped, has no keyframe cadence yet, or the
			// backend cannot scale incoming frames (see nvenc_maybe_resize / qsv_maybe_resize /
			// obs_x264_maybe_resize / obs_x265_maybe_resize).
			// Colorspace/range/format changes stay deferred until a stream restart: live rebinding does
			// not update the encoder session's color parameters mid-stream, so the encoded output would
			// not reflect them reliably.

			if (scale_type_changed && new_encoder_config.gpu_scale_type.has_value()) {
				char line[160];
				snprintf(line, sizeof(line), "video encoder %zu gpu_scale_type -> %s", i,
					 scale_type_to_string(*new_encoder_config.gpu_scale_type));
				blog(LOG_INFO, "MultitrackVideoOutput: applied live:%s", line);
				obs_encoder_set_gpu_scale_type(encoder, *new_encoder_config.gpu_scale_type);
			}

			if (colorspace_changed) {
				char line[160];
				snprintf(line, sizeof(line), "video encoder %zu colorspace (%s -> %s)", i,
					 colorspace_to_string(obs_encoder_get_preferred_color_space(encoder)),
					 new_encoder_config.colorspace.has_value()
						 ? colorspace_to_string(*new_encoder_config.colorspace)
						 : "default");
				blog(LOG_WARNING,
				     "MultitrackVideoOutput: deferred change (%s) - applies when streaming restarts",
				     line);
			}

			if (range_changed) {
				char line[160];
				snprintf(line, sizeof(line), "video encoder %zu range (%s -> %s)", i,
					 range_to_string(obs_encoder_get_preferred_range(encoder)),
					 new_encoder_config.range.has_value()
						 ? range_to_string(*new_encoder_config.range)
						 : "default");
				blog(LOG_WARNING,
				     "MultitrackVideoOutput: deferred change (%s) - applies when streaming restarts",
				     line);
			}

			if (format_changed) {
				char line[160];
				snprintf(line, sizeof(line), "video encoder %zu format (%s -> %s)", i,
					 get_video_format_name(obs_encoder_get_preferred_video_format(encoder)),
					 new_encoder_config.format.has_value()
						 ? get_video_format_name(*new_encoder_config.format)
						 : "default");
				blog(LOG_WARNING,
				     "MultitrackVideoOutput: deferred change (%s) - applies when streaming restarts",
				     line);
			}

			if (resolution_changed) {
				char line[160];
				snprintf(line, sizeof(line),
					 "video encoder %zu resolution %" PRIu32 "x%" PRIu32 " -> %" PRIu32 "x%" PRIu32,
					 i, old_encoder_config.width, old_encoder_config.height,
					 new_encoder_config.width, new_encoder_config.height);
				blog(LOG_INFO, "MultitrackVideoOutput: queued live:%s (staggered)", line);
				PendingResize pr;
				pr.encoder =
					obs_encoder_get_ref(encoder); // borrowed ref from obs_output_get_video_encoder2
				pr.width = new_encoder_config.width;
				pr.height = new_encoder_config.height;
				pending_resizes.push_back(std::move(pr));
			}
		} else if (structural_video_change) {
			char line[160];
			snprintf(line, sizeof(line), "video encoder %zu resolution/scale/color settings", i);
			blog(LOG_WARNING,
			     "MultitrackVideoOutput: deferred change (%s) - applies when streaming restarts", line);
		}

		nlohmann::json new_settings = new_encoder_config.settings;
		if (strstr(new_encoder_config.type.c_str(), "vaapi")) {
			// VAAPI encoders take an integer profile that is derived at create time only.
			new_settings.erase("profile");
			new_settings.erase("profile_str");
		}

		OBSDataAutoRelease settings = obs_data_create_from_json(new_settings.dump().c_str());

		log_changed_settings_fields("video", i, old_encoder_config.settings, new_settings);
		obs_encoder_update(encoder, settings);

		if (framerate_changed) {
			uint32_t new_divisor = 1u; // base frame rate when `framerate` is not specified
			bool divisor_ok = true;

			if (new_encoder_config.framerate.has_value()) {
				obs_video_info canvas_ovi;
				if (!obs_canvas_get_video_info(objects.canvases[new_encoder_config.canvas_index],
							       &canvas_ovi)) {
					blog(LOG_ERROR,
					     "MultitrackVideoOutput: failed to get canvas video info for encoder %zu",
					     i);
					divisor_ok = false;
				} else {
					new_divisor = closest_divisor(canvas_ovi, *new_encoder_config.framerate);
				}
			}

			// x264/x265/QSV/NVENC consume a *pending* divisor (obs_encoder_get_pending_frame_rate_divisor) and apply it exactly
			// on the next shared keyframe boundary, so stage it there: an immediate change would reset the frame-skip
			// counter without frame-boundary synchronisation and shift this track's PTS phase by an arbitrary amount,
			// desyncing its keyframes from sibling tracks. Other encoders (AMF) apply the divisor immediately as before.
			const bool boundary_divisor = strstr(new_encoder_config.type.c_str(), "x264") != nullptr ||
						      strstr(new_encoder_config.type.c_str(), "x265") != nullptr ||
						      strstr(new_encoder_config.type.c_str(), "qsv11") != nullptr ||
						      strstr(new_encoder_config.type.c_str(), "nvenc") != nullptr;

			if (divisor_ok) {
				char line[160];
				if (boundary_divisor) {
					obs_encoder_set_pending_frame_rate_divisor(encoder, new_divisor);
					snprintf(line, sizeof(line),
						 "video encoder %zu frame-rate divisor -> %u (at next keyframe)", i,
						 new_divisor);
					blog(LOG_INFO, "MultitrackVideoOutput: staged live:%s", line);
				} else if (obs_encoder_update_frame_rate_divisor(encoder, new_divisor)) {
					snprintf(line, sizeof(line), "video encoder %zu frame-rate divisor -> %u", i,
						 new_divisor);
					blog(LOG_INFO, "MultitrackVideoOutput: applied live:%s", line);
				} else {
					blog(LOG_ERROR,
					     "MultitrackVideoOutput: failed to update frame-rate divisor for video encoder %zu,"
					     " the old rate stays active until streaming restarts",
					     i);
				}
			} else {
				char line[160];
				snprintf(line, sizeof(line), "video encoder %zu framerate", i);
				blog(LOG_WARNING,
				     "MultitrackVideoOutput: deferred change (%s) - applies when streaming restarts",
				     line);
			}
		}
	}

	// Apply queued resolution changes one encoder at a time so concurrent NVENC sessions
	// never reset on the shared encoder engine in the same tick (see StartResizeStagger).
	StartResizeStagger();

	auto old_audios = collect_audio_configurations(old_config);
	auto new_audios = collect_audio_configurations(new_config);

	if (old_audios.size() != new_audios.size()) {
		char line[128];
		snprintf(line, sizeof(line), "audio track count %zu -> %zu", old_audios.size(), new_audios.size());
		blog(LOG_WARNING, "MultitrackVideoOutput: deferred change (%s) - applies when streaming restarts",
		     line);
	}

	for (size_t i = 0; old_audios.size() > i && new_audios.size() > i; i++) {
		if (old_audios[i].codec != new_audios[i].codec || old_audios[i].channels != new_audios[i].channels) {
			char line[192];
			snprintf(line, sizeof(line), "audio encoder %zu codec/channels (%s -> %s)", i,
				 old_audios[i].codec.c_str(), new_audios[i].codec.c_str());
			blog(LOG_WARNING,
			     "MultitrackVideoOutput: deferred change (%s) - applies when streaming restarts", line);
			continue;
		}

		if (i >= objects.audio_encoders_.size()) {
			blog(LOG_ERROR, "MultitrackVideoOutput: missing audio encoder %zu for live update", i);
			break;
		}

		nlohmann::json track_settings = new_audios[i].settings;
		log_changed_settings_fields("audio", i, old_audios[i].settings, track_settings);
		OBSDataAutoRelease settings = obs_data_create_from_json(track_settings.dump().c_str());
		obs_encoder_update(objects.audio_encoders_[i], settings);
	}

	objects.config_json_ = nlohmann::json(new_config).dump();
	{
		const std::lock_guard dump_lock{current_stream_dump_mutex};
		if (current_stream_dump)
			current_stream_dump->config_json_ = objects.config_json_;
	}

	/* S1: the set's key names the bitstream identity of the encoders, so an apply that changed the shape has
	 * to move the key with it - a key that describes a shape that no longer runs is a key a later
	 * destination would join and get the running shape from, which is the pairing this whole design rests on.
	 * Only a single-consumer set can reach this line with the identity moved (the rule above refuses the
	 * shared case), so no other connection's entry is touched here. A resolution change queued on the
	 * stagger timer lands a moment later; the key states the shape the apply settled on, which is what the
	 * next consumer of this key will find. */
	if (!objects.videoKeys.empty() && !current->poolConsumer.empty()) {
		const auto applied_keys = ladder_rendition_keys(new_config, current->canvases, keyframe_interval_sec,
							   ladder_overrides, ladder_override_destination);
		bool moved = false;
		for (size_t i = 0; i < applied_keys.size() && i < objects.videoKeys.size(); i++) {
			const std::string old_key = objects.videoKeys[i];
			if (applied_keys[i] == old_key)
				continue;
			if (!MultitrackEncoderPool::instance().rekey(old_key, applied_keys[i], current->poolConsumer)) {
				blog(LOG_WARNING,
				     "MultitrackVideoOutput: the live apply changed the shape of video rendition %zu, "
				     "but the pool entry could not be re-keyed (a set of the new shape exists); a "
				     "later destination with this ladder builds its own encoder for it",
				     i);
				continue;
			}
			/* The leases ride with the key, in this session and in the stream dump that uploads on
			 * the same objects: a lease naming a key the pool no longer holds is a consumer that is
			 * never removed, and an entry with a consumer left on it is never freed - the shape of
			 * the leak AGENTS 3b makes a gate out of. */
			for (auto &lease : objects.pool_leases) {
				if (lease.first == old_key)
					lease.first = applied_keys[i];
			}
			{
				const std::lock_guard dump_lock{current_stream_dump_mutex};
				if (current_stream_dump) {
					for (auto &lease : current_stream_dump->pool_leases) {
						if (lease.first == old_key)
							lease.first = applied_keys[i];
					}
					for (auto &key : current_stream_dump->videoKeys) {
						if (key == old_key)
							key = applied_keys[i];
					}
				}
			}
			objects.videoKeys[i] = applied_keys[i];
			moved = true;
		}
		if (moved)
			blog(LOG_INFO, "MultitrackVideoOutput: the live apply moved this session's rendition keys; "
				       "the pool keys follow the shapes that now run");
	}

	blog(LOG_INFO, "MultitrackVideoOutput: applied live config override changes to the active stream");
	return true;
}

std::string MultitrackVideoOutput::GetGoLiveConfigJson()
{
	const std::lock_guard current_lock{current_mutex};
	return current ? current->go_live_config_json_ : std::string();
}

std::string MultitrackVideoOutput::ActiveLadderDocument()
{
	const std::lock_guard current_lock{current_mutex};
	return current ? current->config_json_ : std::string();
}

signal_handler_t *MultitrackVideoOutput::StreamingSignalHandler()
{
	const std::lock_guard current_lock{current_mutex};
	return current.has_value() ? obs_output_get_signal_handler(current->output_) : nullptr;
}

void MultitrackVideoOutput::StartedStreaming()
{
	OBSOutputAutoRelease dump_output;
	{
		const std::lock_guard current_stream_dump_lock{current_stream_dump_mutex};
		if (current_stream_dump && current_stream_dump->output_) {
			dump_output = obs_output_get_ref(current_stream_dump->output_);
		}
	}

	if (!dump_output)
		return;

	auto result = obs_output_start(dump_output);
	blog(LOG_INFO, "MultitrackVideoOutput: starting recording%s", result ? "" : " failed");
}
void MultitrackVideoOutput::StopStreaming()
{
	restart_on_error = false;

	OBSOutputAutoRelease current_output;
	{
		const std::lock_guard current_lock{current_mutex};
		if (current && current->output_)
			current_output = obs_output_get_ref(current->output_);
	}
	if (current_output)
		obs_output_stop(current_output);

	OBSOutputAutoRelease dump_output;
	{
		const std::lock_guard current_stream_dump_lock{current_stream_dump_mutex};
		if (current_stream_dump && current_stream_dump->output_)
			dump_output = obs_output_get_ref(current_stream_dump->output_);
	}
	if (dump_output)
		obs_output_stop(dump_output);
}

bool MultitrackVideoOutput::HandleIncompatibleSettings(QWidget *parent, config_t *config, obs_service_t *service,
						       bool &enableDynBitrate)
{
	/* E6a (D21): incompatibilities are reported, never modal. A modal on the fan-out path would mean N
	 * configured and the reason is named in the log - the destination's card renders it as advisory
	 * text, and the fix (disabling dynamic bitrate) stays an explicit user action. */
	Q_UNUSED(parent);
	Q_UNUSED(config);
	Q_UNUSED(service);

	if (!enableDynBitrate)
		return true;

	/* Named both surfaces, because either can be the one that decides: the profile's [Output] value (what
	 * Settings > Advanced > Network edits), or this destination's card while its network override is on - the
	 * per-connection line AdvancedOutput::ApplyNetworkSettings prints says which of the two won, and the card
	 * states it in words on itself. */
	blog(LOG_WARNING,
	     "MultitrackVideoOutput: starting with incompatible settings (dynamic bitrate beta is enabled) - "
	     "the settings are left as configured; disable it in Settings + Advanced + Network, or on this "
	     "destination card if the card decides its network settings, if the provider rejects the stream");

	return true;
}

/* The ladder overrides of one card, resolved against one rendition of its ladder.
 *
 * THE MATCH IS THE ROW, GUARDED BY THE SHAPE. `providerRow` is the name the provider gave the rendition
 * ("1080p60"), spelled by the one arithmetic the destination page writes with (EncoderPool::providerRowKey). The
 * definition's own size and rate are the guard: a definition whose shape moved out from under its row matches
 * nothing, and the page keeps the shape keys for that reason - a rendition that moved is a rendition the override
 * was never written for, and silently overriding a row the user did not edit is the same class of bug.
 *
 * The list is the snapshot taken on the main thread before the prepare (BasicOutputHandler): the pool belongs to
 * the profile the main thread stands on, and this runs on a pooled thread. The rules were already filtered to this
 * card by `EncoderDef::overridesCard`, which also answers for the card whose ladder produced the definition.
 */
static const LadderOverrideRule *ladder_override_for(const std::vector<LadderOverrideRule> &rules,
						     const GoLiveApi::VideoEncoderConfiguration &config)
{
	const int fps_num = config.framerate ? config.framerate->numerator : 0;
	const int fps_den = config.framerate ? config.framerate->denominator : 1;
	const std::string row = EncoderPool::providerRowKey(config.height, fps_num, fps_den);

	for (const LadderOverrideRule &rule : rules) {
		if (rule.providerRow != row)
			continue;
		if (rule.width && rule.width != config.width)
			continue;
		if (rule.height && rule.height != config.height)
			continue;
		/* The rate is compared as a RATE. The definition carries the pair the provider wrote when it
		 * staged the row, and the same 30 fps rendition arrives as `60/2` on one card and `30/1` on another -
		 * read raw, this guard refuses a definition that describes its own row exactly, the override
		 * disappears without a line, and the rendition encodes with the provider's fields while the card still
		 * names the definition's. Measured 2026-12-19 on the two 360p30 rows of one profile; the same pair
		 * is reduced before it keys a rendition (`rendition_identity`) and before it matches a row on the page
		 * (`StageLadderRenditions`), and a guard that reads it raw is the third home of that one bug
		 * (AGENTS 9.14: one mechanism per computation). */
		if (config.framerate && rule.fpsNum) {
			int rule_num = rule.fpsNum, rule_den = rule.fpsDen > 0 ? rule.fpsDen : 1;
			int row_num = fps_num, row_den = fps_den > 0 ? fps_den : 1;
			ReduceFrameRatePair(rule_num, rule_den);
			ReduceFrameRatePair(row_num, row_den);
			if (rule_num != row_num || rule_den != row_den)
				continue;
		}
		return &rule;
	}
	return nullptr;
}

const LadderOverrideRule *MultitrackVideoMatchLadderRow(const std::vector<LadderOverrideRule> &rules,
							const nlohmann::json &row)
{
	if (rules.empty() || !row.is_object())
		return nullptr;

	/* The row's own size and rate, which is what the matcher's guard reads beside the row's name: a
	 * definition whose shape moved out from under its row matches nothing, and that is the provider's
	 * rule, not this file's to invent. */
	auto uintField = [&row](const char *key, uint32_t fallback) {
		const auto it = row.find(key);
		return (it != row.end() && it->is_number_integer() && it->get<int64_t>() >= 0) ? it->get<uint32_t>()
											       : fallback;
	};

	GoLiveApi::VideoEncoderConfiguration config;
	config.width = uintField("width", 0);
	config.height = uintField("height", 0);
	if (row.contains("framerate") && row["framerate"].is_object()) {
		const nlohmann::json &fr = row["framerate"];
		auto frInt = [&fr](const char *key, int fallback) {
			const auto it = fr.find(key);
			return (it != fr.end() && it->is_number_integer()) ? it->get<int>() : fallback;
		};
		media_frames_per_second fps;
		fps.numerator = frInt("numerator", 0);
		fps.denominator = frInt("denominator", 1);
		config.framerate = fps;
	}

	return ladder_override_for(rules, config);
}

/* The sharing-identity tag of an override: the definition, and the card as well when the mode is `dedicated`.
 * Empty means no override, which is the state every pre-override session was in. */
static std::string ladder_override_tag(const LadderOverrideRule *rule, const std::string &destination_id)
{
	if (!rule)
		return std::string();
	/* A mirror is the row's own staged definition, not a sharing choice: **no tag**. The tag is the
	 * definition's id, and an id that differs per card in the rendition key would split every rendition of every
	 * card into an encode of its own (the report of 2026-11-24: 15 encodes over 11 identities, where the
	 * adapter grants 8). An unedited mirror merges the provider's own bytes back over its row, so the
	 * key stays byte-identical to the same row on another card and the sharing is untouched; an edit of
	 * a field the key carries - the codec, the size, the rate, the scaler, the colour trio - moves the
	 * merged row and with it the key, which is the split the user asked for by editing it (§9.16). */
	if (rule->mirror)
		return std::string();
	if (!rule->dedicated)
		return rule->defId;
	return rule->defId + '@' + destination_id;
}

/* The settings the encoder is built with: the provider's object with every key the user's definition names
 * written over it. The provider's keys survive - its bitrate ladder, its interpolation points, the colour fields
 * it pins - and a key the definition carries is the user's, which is the whole point of an override.
 *
 * A codec substitution is the case that does **not** survive, and it was silent. The provider's settings object
 * is written in the vocabulary of the codec its row names, and the encoder plugins do not share words - read off
 * each plugin's own properties: nvenc_properties_internal() in plugins/obs-nvenc/nvenc-properties.c,
 * obs_x264_props() in plugins/obs-x264/obs-x264.c, obs_qsv_props() in plugins/obs-qsv11/obs-qsv11.c:
 *
 *   NVENC  preset(p1..p7) tune(hq,ll,uhq) multipass bf lookahead adaptive_quantization gpu psycho_aq
 *          bframe_ref_mode target_quality cqp device split_encode bitrate_interpolation_points
 *   x264   preset(ultrafast..placebo) tune(zerolatency,animation,...) crf buffer_size use_bufsize vfr x264opts
 *   QSV    target_usage(QU1..QU7) bframes latency icq_quality qpi qpp qpb qvbr_quality abr_strategy cqp
 *
 * Two collisions follow, and the target plugin refuses neither loudly:
 *  - the same name with a foreign value space: NVENC's preset/tune arrive at x264, which logs "Invalid preset:
 *    p5" / "Invalid tune: hq" and encodes on its own default;
 *  - a name the target does not declare: multipass/bf/lookahead/adaptive_quantization at QSV, target_usage/
 *    bframes/latency at NVENC - the plugin never looks at them.
 *
 * Measured 2026-11-26 on the twitch_test_provider profile: the 1080p60 row of a Twitch NVENC ladder overridden
 * to obs_x264 (whose definition stored only rate_control) reached x264 carrying the provider's NVENC words
 * beside its rejection of them, and the 720p60 row overridden to obs_qsv11_v2 ran on QSV's own target_usage TU4
 * / b-frames 3 defaults beside the provider's bitrate (log 2026-11-26 14-19-46). The card's form had shown the
 * target codec's defaults the whole time, so the card and the wire disagreed and no line said so (AGENTS 9.14).
 *
 * So across a substitution the provider's row keeps only what names the same quantity with the same value space
 * in every vocabulary - the rate core and the colour claim - and every codec-specific knob comes from the target
 * plugin's defaults plus the keys the definition carries, which is exactly what the form of the target codec
 * offers. The keys dropped are named on the row's log line and counted on the connection's. */
static bool settings_key_survives_substitution(const std::string &key, const nlohmann::json &value)
{
	static const std::set<std::string> rate_core = {"bitrate", "max_bitrate",  "target_kbps", "keyint_sec",
							"keyint",  "color_format", "color_space", "color_range"};
	if (rate_core.count(key))
		return true;
	if (key == "profile")
		return value.is_string() &&
		       (value.get<std::string>() == "auto" || value.get<std::string>() == "baseline" ||
			value.get<std::string>() == "main" || value.get<std::string>() == "high");
	if (key == "rate_control")
		return value.is_string() && (value.get<std::string>() == "CBR" || value.get<std::string>() == "VBR");
	return false;
}

/* The provider keys this substitution strips from the row: the same predicate the merge applies, asked by the
 * log path so the drop is spoken and counted per connection (AGENTS 9.16: the summary per connection, not per
 * rendition, and the drop named because a silently unhonoured setting is the shape AGENTS 9.14 forbids). */
static std::vector<std::string> ladder_override_dropped_keys(const GoLiveApi::VideoEncoderConfiguration &config,
							     const LadderOverrideRule &rule)
{
	std::vector<std::string> dropped;
	if (rule.type.empty() || config.type.empty() || rule.type == config.type)
		return dropped;
	if (!config.settings.is_object())
		return dropped;
	for (auto it = config.settings.begin(); it != config.settings.end(); ++it) {
		if (!settings_key_survives_substitution(it.key(), it.value()))
			dropped.push_back(it.key());
	}
	return dropped;
}

static nlohmann::json merge_ladder_override_settings(const GoLiveApi::VideoEncoderConfiguration &config,
						     const LadderOverrideRule &rule)
{
	nlohmann::json settings = config.settings.is_object() ? config.settings : nlohmann::json::object();

	/* The substitution first: the provider's words are the replaced codec's, so they leave before the
	 * user's keys arrive - a key the definition names is the user's in any codec's vocabulary. */
	if (!rule.type.empty() && !config.type.empty() && rule.type != config.type) {
		for (auto it = settings.begin(); it != settings.end();) {
			if (settings_key_survives_substitution(it.key(), it.value())) {
				++it;
				continue;
			}
			it = settings.erase(it);
		}
	}

	if (rule.settings.is_object()) {
		for (auto it = rule.settings.begin(); it != rule.settings.end(); ++it)
			settings[it.key()] = it.value();
	}
	return settings;
}

/* The rendition this connection encodes: the provider's row with the card's override applied - the codec the user
 * chose and the settings that outrank the provider's. The provider's document itself is never written to: the
 * bytes it sent stay what the card shows, what the pool's mirrors follow, and what a re-fetch diffs against
 * (AGENTS 9.11: the fetch must not clobber an override, and an override must not clobber the fetch). */
static GoLiveApi::VideoEncoderConfiguration apply_ladder_override(const GoLiveApi::VideoEncoderConfiguration &config,
								  const LadderOverrideRule *rule)
{
	GoLiveApi::VideoEncoderConfiguration rendition = config;
	if (!rule)
		return rendition;
	rendition.type = rule->type;
	/* The def's scaler outranks the provider's row, and it is applied **before the rendition is keyed**: the
	 * identity, the encoder created from this rendition (adjust_video_encoder_scaling reads the same field) and
	 * the line printed about it all come from this one value, so a shared rendition cannot be two scalers
	 * depending on which step looked (AGENTS 9.14's one mechanism per computation). A def that names no
	 * scaler leaves the provider's row alone - which is what makes two cards' rows of differing scaler
	 * two encodes, and the create/join line says so. */
	if (rule->scaleType)
		rendition.gpu_scale_type = rule->scaleType;
	/* The colour claim, same rule and same moment: the three fields are in the rendition's identity, and
	 * `create_video_encoder` hands them to the encoder as its preferred format/colour-space/range - so the
	 * key, the encode and the line printed about it all read the def's value when the def names one. The
	 * provider sends colour per card (measured 2026-11-29: one 720p row NV12/709/Partial, the same row
	 * P010 on another card), so a `shared` def that names colour makes those rows one encode; a def that
	 * names none leaves the row's own value, and the create count and the line below say so. */
	if (rule->format)
		rendition.format = rule->format;
	if (rule->colorspace)
		rendition.colorspace = rule->colorspace;
	if (rule->range)
		rendition.range = rule->range;
	/* The picture the card's track row claims for this rendition: the size, the rate and the filter of the
	 * definition's **live override** family, applied exactly as the scaler and the colour trio above are -
	 * **before the rendition is keyed**, so `rendition_identity`, the encoder `create_video_encoder` builds from
	 * this rendition, `adjust_video_encoder_scaling`, `adjust_encoder_frame_rate_divisor` and the create/join line
	 * all read the one value the person typed (AGENTS 9.14's one mechanism per computation, 9.16's sharing
	 * identity). A rendition resized here is a different bitstream: it shares with the renditions of the same new size
	 * and the connection's encode count says so out loud.
	 *
	 * The provider's row is left untouched when the definition claims nothing - `liveShape` is armed only by
	 * a real claim (`LiveShapeArmedForDef`), never by a bare tick, and the definition's **plain**
	 * `width`/`height`/`framerate` stay what they were: the ladder's match guard, read by
	 * `ladder_override_for` above and deliberately not applied here, because a definition that could move
	 * them could re-point itself at another rendition of the ladder entirely. */
	if (rule->liveShape) {
		if (rule->liveWidth > 0 && rule->liveHeight > 0) {
			rendition.width = rule->liveWidth;
			rendition.height = rule->liveHeight;
		}
		struct media_frames_per_second claimed{static_cast<uint32_t>(rule->liveFpsNum),
						       static_cast<uint32_t>(rule->liveFpsDen)};
		if (media_frames_per_second_is_valid(claimed))
			rendition.framerate = claimed;
		if (rule->liveScaleType)
			rendition.gpu_scale_type = rule->liveScaleType;
	}
	rendition.settings = merge_ladder_override_settings(config, *rule);
	return rendition;
}

/* S1/S3: the canonical identity of one video rendition, as JSON text. Two renditions share one encoder object
 * exactly when this string is equal.
 *
 * The key is the user's rule of 2026-11-24, read off a measured session (three Twitch cards, 15 video encodes):
 * **the codec, the resolution, the frame rate and the keyframe interval** - plus the two things that are not
 * quality settings of the encode but facts about the picture: the canvas the frames come from (its uuid and
 * geometry - canvases are looked up, not created per session, so two destinations on the Main canvas share and
 * one pointed at a second canvas of the same size does not) and the colour format (8-bit NV12 and 10-bit P010
 * are not the same stream).
 *
 * Deliberately **out** of the key: bitrate, preset, profile, b-frames, lookahead, multipass, tune, rate control.
 * The provider hands the same 1920x1080@60 h264 rendition to two cards at 7500 kbps / p5 / bf2 and at 6000 kbps / p6 /
 * bf3; encoding it twice spends a second hardware session - against a cap of eight - on bytes that differ only in
 * quality knobs. The consumer that creates the encoder decides its shape, and every later consumer uploads that
 * one: the shared rendition carries the first consumer's bitrate and preset, and the ladder's per-destination quality
 * numbers are traded against the adapter's session budget. That trade is the user's call, and it is the reason
 * the sharing reaches the intended size - 15 encodes collapse to **7** sessions, where the full-settings identity
 * collapsed only to 11.
 *
 * The frame rate is in the key by the user's own correction, and it is load-bearing: a ladder that carries 720p60
 * and 720p30 has two different bitstreams (the encoder's own rate, the GOP measured in frames, the muxer's
 * timescale), so a key without the rate would deduplicate them and hand one track the other's frame rate.
 *
 * The ladder override enters through `config.type` (the caller substitutes the user's codec before this runs) and
 * through `override_tag`: the definition id, plus the destination id when the override is `dedicated`. The codec
 * alone is not enough - two definitions the user edited apart, of the same codec, are two encodes, and a dedicated
 * override is one encode per card by definition, which is what its name promises and what the card's cost line
 * prices.
 */
static std::string rendition_identity(const GoLiveApi::VideoEncoderConfiguration &rung_in, obs_canvas_t *canvas,
				      int central_keyint, const std::string &override_tag = std::string())
{
	/* A rendition is a RATE, not a fraction: the provider answers the same 30 fps row `60/2` on one card and
	 * `30/1` on another (measured 2026-12-19, the two 360p30 rows of one profile), and this value is both
	 * the key the pool shares on and the divisor the encoder is configured with. Read unreduced, one
	 * bitstream becomes two keys and the adapter pays for a second session that is not a second stream
	 * (AGENTS 9.16). Reduce once, here, so every consumer of this key sees one rate (AGENTS 9.14). */
	const GoLiveApi::VideoEncoderConfiguration config = [rung_in]() {
		GoLiveApi::VideoEncoderConfiguration reduced = rung_in;
		if (reduced.framerate) {
			int num = static_cast<int>(reduced.framerate->numerator);
			int den = static_cast<int>(reduced.framerate->denominator);
			ReduceFrameRatePair(num, den);
			reduced.framerate->numerator = static_cast<uint32_t>(num);
			reduced.framerate->denominator = static_cast<uint32_t>(den);
		}
		return reduced;
	}();

	nlohmann::json id;
	id["type"] = config.type;
	id["width"] = config.width;
	id["height"] = config.height;
	id["framerate"] = config.framerate;
	id["gpu_scale_type"] = config.gpu_scale_type;
	id["colorspace"] = config.colorspace;
	id["range"] = config.range;
	id["format"] = config.format;
	/* The keyframe interval, in the shape the encoder is configured with: the streaming tab's central
	 * value when the profile sets one (that is what the encoders were built with, so it is what the key
	 * has to say), then seconds when the ladder names seconds, frames when it names frames, and the
	 * plugin's default when it names neither. A 2 s GOP and a 5 s GOP are different streams, and the
	 * muxer's keyframe-alignment check keys on that grid. */
	const auto &settings = config.settings;
	if (central_keyint > 0)
		id["keyint"] = central_keyint;
	else if (settings.is_object() && settings.contains("keyint_sec") && !settings["keyint_sec"].is_null())
		id["keyint"] = settings["keyint_sec"];
	else if (settings.is_object() && settings.contains("keyint") && !settings["keyint"].is_null())
		id["keyint"] = nlohmann::json::array({"frames", settings["keyint"]});
	else
		id["keyint"] = "default";

	/* Auto mode's colour default is part of the bitstream (create_video_encoder writes NV12 into a settings
	 * object that says nothing about depth), so it belongs to the identity: a rendition that names P010 must not
	 * share an object with a rendition that gets the default. */
	if (settings.is_object() && settings.contains("color_format") && !settings["color_format"].is_null())
		id["color_format"] = settings["color_format"];
	else
		id["color_format"] = "NV12";

	/* The override that armed this encode, named by its definition - and by the card too when the mode is
	 * dedicated. An encode the user shaped themselves is not shareable with an encode of the same shape the
	 * user did not shape, and two dedicated cards of one override are two encodes by promise. */
	if (!override_tag.empty())
		id["ladder_override"] = override_tag;

	id["canvas"] = canvas ? obs_canvas_get_uuid(canvas) : nullptr;
	struct obs_video_info ovi = {};
	if (canvas && obs_canvas_get_video_info(canvas, &ovi)) {
		id["canvas_base_w"] = ovi.base_width;
		id["canvas_base_h"] = ovi.base_height;
		id["canvas_fps"] = nlohmann::json::array({ovi.fps_num, ovi.fps_den});
		if (config.framerate) {
			/* The same arithmetic the encoder is configured with (EncoderShapeFrameRateDivisor), so a
			 * rendition that divides a 60 fps canvas and one that is the canvas's own rate cannot
			 * collapse into one key. */
			EncoderShapeRequest shape;
			shape.fpsNum = config.framerate->numerator;
			shape.fpsDen = config.framerate->denominator;
			id["divisor"] = EncoderShapeFrameRateDivisor(ovi, shape);
		}
	}

	return id.dump();
}

/* S3: the keys of a ladder's renditions, in track order and with the pool's prefix - what the pool keys per rendition, what
 * the live-apply rule compares by index, and what a session hands back to the pool when its outputs are gone.
 * The old whole-ladder key is gone: it shared only byte-identical ladders, and that shape never occurs between
 * destinations with different canvas claims (measured: 15 encodes, 0 shared). */
static std::vector<std::string> ladder_rendition_keys(const GoLiveApi::Config &go_live_config,
						 const std::vector<OBSCanvasAutoRelease> &canvases, int central_keyint,
						 const std::vector<LadderOverrideRule> &ladder_overrides,
						 const std::string &destination_id)
{
	std::vector<std::string> out;
	out.reserve(go_live_config.encoder_configurations.size());
	for (const auto &config : go_live_config.encoder_configurations) {
		obs_canvas_t *canvas = config.canvas_index < canvases.size() ? canvases[config.canvas_index].Get()
									     : nullptr;
		/* The same two steps the encoders were built with - the card's override on the row, then the
		 * row's identity with the override's tag - so a diff of a ladder that changed nothing answers
		 * "nothing", and a diff that moves an overridden row names the encode that would move. */
		const LadderOverrideRule *rule = ladder_override_for(ladder_overrides, config);
		const auto rendition = apply_ladder_override(config, rule);
		out.push_back("video:" + rendition_identity(rendition, canvas, central_keyint,
							    ladder_override_tag(rule, destination_id)));
	}
	return out;
}

std::string MultitrackVideoShareKeyForDef(const EncoderDef &def, obs_canvas_t *canvas, int central_keyint,
					  const std::string &cardId)
{
	/* Build the rendition the pool would key, from the definition that mirrors it. A provider definition carries
	 * the row's codec, size, rate, scaler and colour verbatim, so this is the same value apply_ladder_override
	 * produces for the row - and the key is produced by the one function the session acquires on, so the page
	 * cannot state a sharing the stream will not honour (AGENTS 9.14). */
	GoLiveApi::VideoEncoderConfiguration rendition;
	rendition.type = def.type;
	rendition.width = def.width;
	rendition.height = def.height;
	const int row_den = def.framerateDen > 0 ? def.framerateDen : 1;
	if (def.framerateNum > 0)
		rendition.framerate = media_frames_per_second{static_cast<uint32_t>(def.framerateNum),
							 static_cast<uint32_t>(row_den)};
	rendition.gpu_scale_type = EncoderShapeScaleType(def.gpuScaleType);
	rendition.colorspace = EncoderShapeColorSpace(def.colorspace);
	rendition.range = EncoderShapeColorRange(def.range);
	rendition.format = EncoderShapeVideoFormat(def.format);
	rendition.settings = nlohmann::json(def.settings);
	rendition.canvas_index = static_cast<uint32_t>(def.canvasIndex);

	/* The live picture claim rides over the row exactly as apply_ladder_override folds rule->liveShape: a
	 * field the claim leaves at zero keeps the row's value, and the whole claim is only applied when the
	 * definition is armed for it (liveShapeClaim already answers nullopt for a bare tick). */
	if (const auto claim = def.liveShapeClaim()) {
		if (claim->width > 0 && claim->height > 0) {
			rendition.width = claim->width;
			rendition.height = claim->height;
		}
		const int claim_den = claim->fpsDen > 0 ? claim->fpsDen : 1;
		media_frames_per_second claimed{static_cast<uint32_t>(claim->fpsNum), static_cast<uint32_t>(claim_den)};
		if (media_frames_per_second_is_valid(claimed))
			rendition.framerate = claimed;
		if (const auto scale = EncoderShapeScaleType(claim->scaleType))
			rendition.gpu_scale_type = scale;
	}

	/* The override tag, mirroring ladder_override_tag for this definition's own rule: a mirror (the state a
	 * fetch leaves an untouched provider row in) carries none and shares with the row's identity; a shared
	 * override carries the definition id, so only cards naming the same definition collapse; a dedicated one
	 * carries the definition and the card, which is its promise of one encode per card. */
	std::string tag;
	if (def.overridesDedicated())
		tag = def.id + '@' + cardId;
	else if (def.overrides())
		tag = def.id;

	return "video:" + rendition_identity(rendition, canvas, central_keyint, tag);
}

/* The audio counterpart of the identity: a track's codec, channel count, track id and settings, the encoder id
 * its codec resolves to, the mixer it is fed from, and the audio system's format - what the encoder is fed. */
static std::string audio_set_identity(const std::vector<GoLiveApi::AudioEncoderConfiguration> &configs,
				      const char *audio_encoder_id, size_t mixer_idx)
{
	nlohmann::json tracks = nlohmann::json::array();
	for (const auto &track : configs) {
		nlohmann::json entry;
		entry["codec"] = track.codec;
		entry["track_id"] = track.track_id;
		entry["channels"] = track.channels;
		entry["settings"] = track.settings;
		entry["encoder"] = resolve_audio_encoder_id(track.codec.c_str(), audio_encoder_id);
		entry["mixer"] = mixer_idx;
		tracks.push_back(std::move(entry));
	}

	nlohmann::json root;
	root["tracks"] = std::move(tracks);
	struct obs_audio_info oai = {};
	if (obs_get_audio_info(&oai)) {
		root["samples_per_sec"] = oai.samples_per_sec;
		root["speakers"] = static_cast<int>(oai.speakers);
	}

	return root.dump();
}

/* S3: the video encoders of one ladder, acquired **rendition by rendition**.
 *
 * THE UNIT IS THE RENDITION. A rendition's pool key is its sharing identity (rendition_identity below): codec, resolution,
 * frame rate, keyframe interval, canvas, colour format. The first consumer of a key creates the encoder; every
 * later consumer uploads on the object that exists. Keying the whole ladder (S1) shared only byte-identical
 * ladders, and destinations whose canvas claims differ never have those - measured 2026-11-23: three Twitch
 * cards, 15 video encodes over 11 distinct rendition identities, nothing shared, four renditions encoded twice on an
 * adapter that grants eight sessions.
 *
 * THE VIEW IS PER CONNECTION. Each connection owns one frame-sync group and names it on its outputs
 * (obs_output_set_encoder_group). The encoders it created join that group as **owned** members
 * (obs_encoder_set_group), which is what the group's readiness counts. A rendition it did not create needs no
 * membership work at all: obs_encoder_start_internal registers the consumer's view at start, with
 * `inherited = !first` (obs-encoder.c) - the consumer that starts an encoder owns the view, a consumer that
 * joins an encoder already producing is anchored by the owner, and libobs' keyframe request on that path is
 * what makes the joiner's stream decodable. So there is no ordering to get right between the connections:
 * every connection's view is complete the moment its output starts, and a fan-out that prepares all of its
 * destinations before starting any of them - the normal case - shares.
 */
static bool create_video_encoders(const GoLiveApi::Config &go_live_config,
				  std::shared_ptr<obs_encoder_group_t> &video_encoder_group, obs_output_t *output,
				  obs_output_t *recording_output, const std::vector<OBSCanvasAutoRelease> &canvases,
				  const std::string &destination_tag, const std::string &consumer,
				  MultitrackLeases *leases, int central_keyint,
				  const std::vector<LadderOverrideRule> &ladder_overrides,
				  const std::string &destination_id)
{
	DStr video_encoder_name_buffer;
	if (go_live_config.encoder_configurations.empty()) {
		blog(LOG_WARNING, "MultitrackVideoOutput: Missing video encoder configurations");
		throw MultitrackVideoError::warning(QTStr("FailedToStartStream.MissingEncoderConfigs"));
	}

	/* This connection's view. Created up front: the outputs name it, and the encoders this connection
	 * creates are its owned members. */
	video_encoder_group =
		std::shared_ptr<obs_encoder_group_t>(obs_encoder_group_create(), obs_encoder_group_destroy);
	if (!video_encoder_group)
		return false;

	const auto max_canvas_idx = canvases.size() - 1;
	size_t created = 0;
	size_t joined = 0;
	size_t overridden = 0;   // renditions this card's pool overrides, in any mode
	size_t dropped_keys = 0; // provider settings a substitution had to drop: the target codec cannot read them

	for (size_t i = 0; i < go_live_config.encoder_configurations.size(); i++) {
		auto &config = go_live_config.encoder_configurations[i];
		if (config.canvas_index > max_canvas_idx) {
			blog(LOG_ERROR, "MultitrackVideoOutput: Invalid canvas index: %u", config.canvas_index);
			throw MultitrackVideoError::warning(QTStr("FailedToStartStream.InvalidEncoderConfig"));
		}

		auto &canvas = canvases[config.canvas_index];

		/* The card's override of this row, applied before anything is keyed: the codec the user chose and
		 * the settings that outrank the provider's are what the encoder is built with, and the sharing
		 * identity is the identity of *that* encode - so an overridden rendition never rides an encode the
		 * provider shaped, and a provider row nobody overrides is keyed exactly as before. */
		const LadderOverrideRule *rule = ladder_override_for(ladder_overrides, config);
		const auto rendition = apply_ladder_override(config, rule);
		const std::string key = "video:" + rendition_identity(rendition, canvas, central_keyint,
								      ladder_override_tag(rule, destination_id));
		bool joined_rendition = false;

		/* One call answers both shapes: this connection is the first to ask for this rendition, so the create
		 * runs and the pool owns the new object; or it is not, and the object that already encodes this
		 * shape is handed over and the create never runs. The out-parameter says which, and it says
		 * "joined" - reading it as "new" inverts the sharing (measured 2026-11-24: every connection
		 * then treated its own encoders as inherited and nothing published). This is also the hand-over
		 * AGENTS 3b asks of a create result: the entry holds exactly one reference, and it is not a
		 * member assignment that addrefs. */
		auto set = MultitrackEncoderPool::instance().acquire(
			key, consumer, destination_tag,
			[&](MultitrackRenditionSet &out) {
				auto encoder = create_video_encoder(video_encoder_name_buffer, i, rendition, canvas,
								    destination_tag, central_keyint);
				if (!encoder)
					return false;

				if (!obs_encoder_set_group(encoder, video_encoder_group.get()))
					return false;

				out.encoders.push_back(std::move(encoder));
				return true;
			},
			&joined_rendition);

		if (!set || set->encoders.empty()) {
			blog(LOG_ERROR,
			     "MultitrackVideoOutput: video rendition %zu of destination '%s' could not be acquired", i,
			     destination_tag.c_str());
			return false;
		}

		/* A ladder override is a number the user edited, so the log names what became of it (AGENTS 9.14):
		 * the row, the provider's codec and the user's, the mode, and - for the join - the fact that this
		 * card's settings do **not** control that encode. The join is the loud half, and it is loud
		 * because a silently unhonoured override is the shape of the report of 2026-11-26 ("I set 1080p to
		 * x264 and it encodes NVENC"): the storage worked, nothing read it, and no line said so. */
		if (rule) {
			overridden++;
			/* A codec substitution drops the replaced codec's words from the row (see
			 * settings_key_survives_substitution): the encode runs on the target codec's own defaults
			 * plus this card's definition. The drop is named where the encode is made - the join's
			 * line already says whose settings the wire carries - and counted on the connection's. */
			const std::vector<std::string> dropped = ladder_override_dropped_keys(config, *rule);
			dropped_keys += dropped.size();
			std::string drop_note;
			if (!dropped.empty()) {
				drop_note = " and dropped the replaced codec's settings the target cannot read:";
				for (const std::string &key : dropped)
					drop_note += " " + key + ",";
				drop_note.pop_back();
			}
			/* The scaler this encode runs, named (AGENTS 9.14, 9.16): the def's when it supplies one, the
			 * provider's row value when it does not. A `shared` def that names none leaves two cards of one
			 * row with two scalers - two encodes - and the rendition's key carries the scaler, so this is the
			 * place a reader can see why a shared row was not shared. */
			const std::string scale_note = std::string(", scaler ") +
						       (rendition.gpu_scale_type ? scale_type_to_string(*rendition.gpu_scale_type)
									    : "the provider's row (unset: Bicubic)");
			/* The colour this encode delivers, the same sentence for the same reason: format,
			 * colour-space and range are in the identity and decide the mix, so a shared encode carries
			 * the def's trio for every card on it. The row's own trio is named when the def replaced
			 * it - the provider sends colour per card, and a card whose row was overridden has to be
			 * able to say which value the wire carries (AGENTS 9.14: a number the user set is a
			 * promise, and a promise that is kept has to be readable). */
			std::string color_note;
			if (rendition.format || rendition.colorspace || rendition.range) {
				color_note = std::string(", colour ") +
					     (rendition.format ? get_video_format_name(*rendition.format) : "-") + "/" +
					     (rendition.colorspace ? colorspace_to_string(*rendition.colorspace) : "-") + "/" +
					     (rendition.range ? range_to_string(*rendition.range) : "-");
				if (config.format != rendition.format || config.colorspace != rendition.colorspace ||
				    config.range != rendition.range)
					color_note +=
						std::string(" (the def's; this card's row named ") +
						(config.format ? get_video_format_name(*config.format) : "-") + "/" +
						(config.colorspace ? colorspace_to_string(*config.colorspace) : "-") +
						"/" + (config.range ? range_to_string(*config.range) : "-") + ")";
			}
			/* The words that name the source of this encode. A staged definition of the row is not a
			 * codec substitution, so it is said as what it is: the arrow would print one codec twice and
			 * read as a swap that never happened, and its sharing promise is this card's row, not a card
			 * list (AGENTS 9.14: a number the user set is readable in the log beside the encode). */
			const char *verb = rule->mirror ? "encodes its ladder row from" : "overrides its ladder row";
			const char *mode_word = rule->mirror ? "its staged definition"
							     : (rule->dedicated ? "dedicated" : "shared");
			const std::string codec_note = rule->mirror ? rule->type : config.type + " -> " + rule->type;
			const char *share_promise =
				rule->mirror
					? "so this card's row encodes on these numbers"
					: (rule->dedicated ? "so every card of the override encodes its own session"
							   : "so every other card of the override uploads on it");
			if (joined_rendition)
				blog(LOG_INFO,
				     "MultitrackVideoOutput: destination '%s' %s '%s' "
				     "(%s, %s) and joins the encode of rendition %zu a connection before it "
				     "created: that encode carries the settings of the connection that made it, "
				     "not this card's%s%s",
				     destination_tag.c_str(), verb, rule->providerRow.c_str(), codec_note.c_str(),
				     mode_word, i, scale_note.c_str(), color_note.c_str());
			else
				blog(LOG_INFO,
				     "MultitrackVideoOutput: destination '%s' %s '%s' "
				     "(%s, %s): this connection creates the encode, %s%s%s%s",
				     destination_tag.c_str(), verb, rule->providerRow.c_str(), codec_note.c_str(),
				     mode_word, share_promise, drop_note.c_str(), scale_note.c_str(),
				     color_note.c_str());
		}

		/* The track index is the wire position (AGENTS 9.13): a shared rendition keeps its slot in every
		 * connection's track list. */
		obs_output_set_video_encoder2(output, set->encoders[0], i);
		if (recording_output)
			obs_output_set_video_encoder2(recording_output, set->encoders[0], i);

		leases->leases.emplace_back(key, consumer);
		leases->sets.push_back(set);
		leases->videoKeys.push_back(key);
		leases->createdRenditions.push_back(rendition);
		joined_rendition ? joined++ : created++;
	}

	/* Name the view on both of this connection's outputs before either starts: every packet then carries
	 * this connection's anchor, which is what the muxer's keyframe-alignment check reads. */
	if (!obs_output_set_encoder_group(output, video_encoder_group.get()) ||
	    (recording_output && !obs_output_set_encoder_group(recording_output, video_encoder_group.get()))) {
		blog(LOG_ERROR,
		     "MultitrackVideoOutput: the rendition view of destination '%s' could not be named - "
		     "its output was already active at prepare, which is a bug in the start sequence",
		     destination_tag.c_str());
		return false;
	}

	blog(LOG_INFO,
	     "MultitrackVideoOutput: destination '%s' encodes %zu video encoder(s) for its %zu rendition(s), "
	     "uploads %zu rendition(s) on encodes a connection before it made, and %zu rendition(s) encode this "
	     "card's own numbers for the row - an override mode chosen, or the row's staged definition - "
	     "a shared rendition is encoded once for every connection on it, and "
	     "drops %zu provider setting(s) a codec substitution left behind, so the target codec's own "
	     "defaults and this card's definition are what the encode runs on",
	     destination_tag.c_str(), created, go_live_config.encoder_configurations.size(), joined, overridden,
	     dropped_keys);
	return true;
}

static void create_audio_encoders(const GoLiveApi::Config &go_live_config,
				  std::vector<OBSEncoderAutoRelease> &audio_encoders, obs_output_t *output,
				  obs_output_t *recording_output, const char *audio_encoder_id, size_t main_audio_mixer,
				  std::optional<size_t> vod_track_mixer, std::vector<speaker_layout> &speaker_layouts,
				  speaker_layout &current_layout, const std::string &destination_tag,
				  const std::string &consumer, std::vector<std::pair<std::string, std::string>> *leases,
				  std::vector<std::shared_ptr<MultitrackRenditionSet>> *sets)
{
	speaker_layout speakers = SPEAKERS_UNKNOWN;
	obs_audio_info oai = {};
	if (obs_get_audio_info(&oai))
		speakers = oai.speakers;

	current_layout = speakers;

	auto sanitize_audio_channels = [&](obs_encoder_t *encoder, uint32_t channels) {
		speaker_layout target_speakers = SPEAKERS_UNKNOWN;
		for (size_t i = 0; i <= (size_t)SPEAKERS_7POINT1; i++) {
			if (get_audio_channels((speaker_layout)i) != channels)
				continue;

			target_speakers = (speaker_layout)i;
			break;
		}
		if (target_speakers == SPEAKERS_UNKNOWN) {
			blog(LOG_WARNING,
			     "MultitrackVideoOutput: Could not find "
			     "speaker layout for %" PRIu32 "channels "
			     "while configuring encoder '%s'",
			     channels, obs_encoder_get_name(encoder));
			return;
		}
		if (speakers != SPEAKERS_UNKNOWN &&
		    (channels > get_audio_channels(speakers) || speakers == target_speakers))
			return;

		auto it = std::find(std::begin(speaker_layouts), std::end(speaker_layouts), target_speakers);
		if (it == std::end(speaker_layouts))
			speaker_layouts.push_back(target_speakers);
	};

	using encoder_configs_type = decltype(go_live_config.audio_configurations.live);
	DStr encoder_name_buffer;
	size_t output_encoder_index = 0;

	auto create_encoders = [&](const char *name_prefix, const encoder_configs_type &configs, size_t mixer_idx,
				   const char *key_kind) {
		if (configs.empty()) {
			blog(LOG_WARNING, "MultitrackVideoOutput: Missing audio encoder configurations (for '%s')",
			     name_prefix);
			throw MultitrackVideoError::warning(QTStr("FailedToStartStream.MissingEncoderConfigs"));
		}

		/* S1: the same sharing rule as the video renditions - a track that is byte-identical is one encoder
		 * object, and every connection that carries it uploads from that one. Audio has no frame-sync
		 * group, so nothing in libobs' arithmetic changes: the encoder's packet fan-out (its callback
		 * list) is the mechanism, and it is what the plain path already uses for shared audio. */
		const std::string key = std::string("audio:") + key_kind + ":" +
					audio_set_identity(configs, audio_encoder_id, mixer_idx);
		bool joined = false;

		auto set = MultitrackEncoderPool::instance().acquire(
			key, consumer, destination_tag,
			[&](MultitrackRenditionSet &out) {
				for (size_t i = 0; i < configs.size(); i++) {
					dstr_printf(encoder_name_buffer, "%s %zu", name_prefix, i);
					const char *track_encoder_id =
						resolve_audio_encoder_id(configs[i].codec.c_str(), audio_encoder_id);
					nlohmann::json track_settings = configs[i].settings;
					OBSDataAutoRelease settings =
						obs_data_create_from_json(track_settings.dump().c_str());
					OBSEncoderAutoRelease audio_encoder = create_audio_encoder(
						encoder_name_buffer->array, track_encoder_id, settings, mixer_idx);

					/* The speaker-layout note is collected for the consumer that creates the
					 * set: a joining consumer's tracks are those same objects with those same
					 * channel counts, so its dialog would only report the owner's state again. */
					sanitize_audio_channels(audio_encoder, configs[i].channels);

					out.encoders.push_back(std::move(audio_encoder));
				}
				return true;
			},
			&joined);

		if (!set)
			return;

		for (size_t i = 0; i < set->encoders.size(); i++) {
			obs_output_set_audio_encoder(output, set->encoders[i], output_encoder_index);
			if (recording_output)
				obs_output_set_audio_encoder(recording_output, set->encoders[i], output_encoder_index);
			output_encoder_index += 1;
			/* One reference for this session - its live apply updates the tracks by index - next to
			 * the pool's owning reference. */
			audio_encoders.emplace_back(obs_encoder_get_ref(set->encoders[i]));
		}

		if (leases)
			leases->emplace_back(key, consumer);
		if (sets)
			sets->push_back(set);
	};

	/* S0: the destination is in the name, as it is on the video rendition - two sessions that each carry a
	 * stereo AAC track printed "multitrack video live audio 0" twice over. */
	const std::string live_prefix = "multitrack video " + destination_tag + " live audio";
	create_encoders(live_prefix.c_str(), go_live_config.audio_configurations.live, main_audio_mixer, "live");

	if (!vod_track_mixer.has_value())
		return;

	// we already check for empty inside of `create_encoders`
	const std::string vod_prefix = "multitrack video " + destination_tag + " vod audio";
	encoder_configs_type empty = {};
	create_encoders(vod_prefix.c_str(), go_live_config.audio_configurations.vod.value_or(empty), *vod_track_mixer,
			"vod");

	return;
}

static const char *speaker_layout_to_string(speaker_layout layout)
{
	switch (layout) {
	case SPEAKERS_MONO:
		return "Mono";
	case SPEAKERS_2POINT1:
		return "2.1";
	case SPEAKERS_4POINT0:
		return "4.0";
	case SPEAKERS_4POINT1:
		return "4.1";
	case SPEAKERS_5POINT1:
		return "5.1";
	case SPEAKERS_7POINT1:
		return "7.1";
	case SPEAKERS_UNKNOWN:
	case SPEAKERS_STEREO:
		return "Stereo";
	}

	return "Stereo";
}

static void handle_speaker_layout_issues(QWidget *parent, const QString &multitrack_video_name,
					 const std::vector<speaker_layout> &requested_layouts, speaker_layout layout)
{
	if (requested_layouts.empty())
		return;

	QString message;
	if (requested_layouts.size() == 1) {
		message = QTStr("MultitrackVideo.IncompatibleSettings.AudioChannelsSingle")
				  .arg(QTStr(speaker_layout_to_string(requested_layouts.front())));
	} else {
		message =
			QTStr("MultitrackVideo.IncompatibleSettings.AudioChannelsMultiple").arg(multitrack_video_name);
	}

	QMetaObject::invokeMethod(
		parent,
		[&] {
			QMessageBox mb(parent);
			mb.setIcon(QMessageBox::Critical);
			mb.setWindowTitle(QTStr("MultitrackVideo.IncompatibleSettings.Title"));
			mb.setText(QTStr("MultitrackVideo.IncompatibleSettings.AudioChannels")
					   .arg(multitrack_video_name)
					   .arg(QTStr(speaker_layout_to_string(layout)))
					   .arg(message));

			mb.setStandardButtons(QMessageBox::StandardButton::Cancel);

			mb.exec();
		},
		BlockingConnectionTypeFor(parent));

	blog(LOG_INFO, "MultitrackVideoOutput: Attempted to start stream with incompatible "
		       "audio channel setting. Action taken: cancel");

	throw MultitrackVideoError::cancel();
}

static OBSOutputs
SetupOBSOutput(QWidget *parent, const QString &multitrack_video_name, obs_data_t *dump_stream_to_file_config,
	       const GoLiveApi::Config &go_live_config, std::vector<OBSEncoderAutoRelease> &audio_encoders,
	       std::shared_ptr<obs_encoder_group_t> &video_encoder_group, const char *audio_encoder_id,
	       size_t main_audio_mixer, std::optional<size_t> vod_track_mixer,
	       const std::vector<OBSCanvasAutoRelease> &canvases, const std::string &destination_tag,
	       const std::string &consumer, MultitrackLeases *leases, int central_keyint,
	       const std::vector<LadderOverrideRule> &ladder_overrides, const std::string &destination_id)
{
	auto output = create_output();
	OBSOutputAutoRelease recording_output;
	if (dump_stream_to_file_config)
		recording_output = create_recording_output(dump_stream_to_file_config);

	if (!create_video_encoders(go_live_config, video_encoder_group, output, recording_output, canvases,
				   destination_tag, consumer, leases, central_keyint, ladder_overrides, destination_id))
		return {nullptr, nullptr};

	std::vector<speaker_layout> requested_speaker_layouts;
	speaker_layout current_layout = SPEAKERS_UNKNOWN;
	create_audio_encoders(go_live_config, audio_encoders, output, recording_output, audio_encoder_id,
			      main_audio_mixer, vod_track_mixer, requested_speaker_layouts, current_layout,
			      destination_tag, consumer, leases ? &leases->leases : nullptr,
			      leases ? &leases->sets : nullptr);

	handle_speaker_layout_issues(parent, multitrack_video_name, requested_speaker_layouts, current_layout);

	return {std::move(output), std::move(recording_output)};
}

void SetupSignalHandlers(bool recording, MultitrackVideoOutput *self, obs_output_t *output, OBSSignal &start,
			 OBSSignal &stop)
{
	auto handler = obs_output_get_signal_handler(output);

	start.Connect(handler, "start", !recording ? StreamStartHandler : RecordingStartHandler, self);

	stop.Connect(handler, "stop", !recording ? StreamStopHandler : RecordingStopHandler, self);
}

std::optional<MultitrackVideoOutput::OBSOutputObjects> MultitrackVideoOutput::take_current()
{
	const std::lock_guard<std::mutex> current_lock{current_mutex};
	auto val = std::move(current);
	current.reset();
	return val;
}

std::optional<MultitrackVideoOutput::OBSOutputObjects> MultitrackVideoOutput::take_current_stream_dump()
{
	const std::lock_guard<std::mutex> current_stream_dump_lock{current_stream_dump_mutex};
	auto val = std::move(current_stream_dump);
	current_stream_dump.reset();
	return val;
}

void MultitrackVideoOutput::SetDebugOverlay(bool enabled, int corner, int size)
{
	{
		const std::lock_guard<std::mutex> lock{current_mutex};
		if (current.has_value()) {
			for (auto &canvas : current->canvases)
				obs_canvas_set_debug_overlay(canvas, enabled, corner, size);
		}
	}

	{
		const std::lock_guard<std::mutex> lock{current_stream_dump_mutex};
		if (current_stream_dump.has_value()) {
			for (auto &canvas : current_stream_dump->canvases)
				obs_canvas_set_debug_overlay(canvas, enabled, corner, size);
		}
	}
}

void MultitrackVideoOutput::ReleaseOnMainThread(std::optional<OBSOutputObjects> objects)
{

	if (!objects.has_value())
		return;

	QMetaObject::invokeMethod(
		QApplication::instance()->thread(),
		[objects = std::move(objects)]() mutable {
			/* S1: hand the pool entries back first, on the main thread, once this session's output has
			 * been stopped. The pool destroys the encoder objects when their last consumer leaves, and
			 * at this point the output - which holds references of its own - is released by the
			 * members below, so no encoder outlives a consumer that was encoding on it and none is
			 * destroyed while a consumer still points at it (AGENTS §3b: a registered encoder whose
			 * plugin has been unloaded is a call through freed code at obs_free_data()).
			 *
			 * The lambda's body is also the point where the moved-out objects die, which is what the
			 * empty body used to be: nothing here runs on a thread that the encoder's own callbacks
			 * are ordered against. */
			if (objects) {
				auto &pool = MultitrackEncoderPool::instance();
				for (const auto &lease : objects->pool_leases)
					pool.release(lease.first, lease.second);
				objects->pool_leases.clear();
				objects->pool_sets.clear();
			}
		},
		Qt::QueuedConnection);
}

void MultitrackVideoOutput::ReleaseLeasesNow()
{
	const auto release_of = [](std::optional<OBSOutputObjects> &objects) {
		if (!objects)
			return;
		auto &pool = MultitrackEncoderPool::instance();
		for (const auto &lease : objects->pool_leases)
			pool.release(lease.first, lease.second);
		objects->pool_leases.clear();
		objects->pool_sets.clear();
	};

	{
		const std::lock_guard current_lock{current_mutex};
		release_of(current);
	}
	{
		const std::lock_guard dump_lock{current_stream_dump_mutex};
		release_of(current_stream_dump);
	}
}

void MultitrackVideoOutput::ReleaseBpmNow()
{
	/* One output's BPM, in the order bpm.h demands: stop the callback, then free what it allocated. The
	 * removal is the synchronisation point - send_interleaved() holds pkt_callbacks_mutex across the callback
	 * call - so by the time it returns no bpm_inject() can be between bpm_get_track() and the metrics mutex,
	 * which is the only window in which the track below could be freed under a running injection. Both calls
	 * are no-ops for an output that never registered or never injected, so walking the dump as well as the
	 * stream costs nothing and leaves no shape unowned. */
	const auto release_of = [](std::optional<OBSOutputObjects> &objects) {
		if (!objects)
			return;
		obs_output_t *output = objects->output_.Get();
		if (!output)
			return;
		obs_output_remove_packet_callback(output, bpm_inject, NULL);
		bpm_destroy(output);
	};

	{
		const std::lock_guard current_lock{current_mutex};
		release_of(current);
	}
	{
		const std::lock_guard dump_lock{current_stream_dump_mutex};
		release_of(current_stream_dump);
	}
}

void StreamStartHandler(void *arg, calldata_t *)
{
	auto self = static_cast<MultitrackVideoOutput *>(arg);
	self->restart_on_error = true;
	self->reconnect_attempts = 0;
}

void StreamStopHandler(void *arg, calldata_t *data)
{
	auto self = static_cast<MultitrackVideoOutput *>(arg);

	OBSOutputAutoRelease stream_dump_output;
	{
		const std::lock_guard<std::mutex> current_stream_dump_lock{self->current_stream_dump_mutex};
		if (self->current_stream_dump && self->current_stream_dump->output_)
			stream_dump_output = obs_output_get_ref(self->current_stream_dump->output_);
	}
	if (stream_dump_output)
		obs_output_stop(stream_dump_output);

	/* Unregister the BPM (Broadcast Performance Metrics) callback and destroy the allocated metrics data. */
	obs_output_remove_packet_callback(static_cast<obs_output_t *>(calldata_ptr(data, "output")), bpm_inject, NULL);
	bpm_destroy(static_cast<obs_output_t *>(calldata_ptr(data, "output")));

	MultitrackVideoOutput::ReleaseOnMainThread(self->take_current());
}

void RecordingStartHandler(void * /* arg */, calldata_t * /* data */)
{
	blog(LOG_INFO, "MultitrackVideoOutput: recording started");
}

void RecordingStopHandler(void *arg, calldata_t *)
{
	auto self = static_cast<MultitrackVideoOutput *>(arg);
	blog(LOG_INFO, "MultitrackVideoOutput: recording stopped");
	MultitrackVideoOutput::ReleaseOnMainThread(self->take_current_stream_dump());
}

/* The bandwidth of one provider document; see LadderUploadCost in the header. The settings page calls this
 * for a card's cost line, the ladder row's total and the page's combined upload, so one document is one
 * number on all three surfaces (AGENTS 9.14). It runs on the main thread over a document the card already
 * holds, and it touches no live object: the rules arrive as the snapshot the session consumes them in. */
bool MultitrackVideoLadderUploadCost(const std::string &document, const std::vector<LadderOverrideRule> &overrides,
				     LadderUploadCost &out)
{
	out = LadderUploadCost();

	if (document.empty())
		return false;

	GoLiveApi::Config cfg;
	try {
		const nlohmann::json data = nlohmann::json::parse(document);
		cfg = data.get<GoLiveApi::Config>();
	} catch (const nlohmann::json::exception &) {
		/* `Config` and a video row tolerate a field the provider omitted; an audio entry is the one
		 * strict type of the model. A document that will not parse costs nothing here, and the card's
		 * ladder row states the parse failure the card met. */
		return false;
	}

	for (const auto &config : cfg.encoder_configurations) {
		const LadderOverrideRule *rule = ladder_override_for(overrides, config);
		const GoLiveApi::VideoEncoderConfiguration rendition = apply_ladder_override(config, rule);
		/* The two JSON flavours of this tree - the model's `json`, the pool's `ordered_json` - carry
		 * the same bytes; the peak reader takes the pool's, which is what a def's settings are. */
		const nlohmann::ordered_json settings = rendition.settings;
		const long long kbps = EncoderUploadBitrateKbps(rendition.type, settings);
		out.renditionKbps.push_back(kbps);
		out.videoKbps += kbps;
	}
	out.renditions = out.renditionKbps.size();

	/* An audio row carries the codec word (`aac`, `opus`), not a plugin id, so `obs_encoder_defaults`
	 * answers nothing and the row's own `bitrate` is the number: an audio encode has no rate-control
	 * list to hide it behind, and a provider that sends a ceiling sends it in the same settings object. */
	const auto audioKbps = [](const GoLiveApi::AudioEncoderConfiguration &track) -> long long {
		const nlohmann::ordered_json settings = track.settings;
		return EncoderUploadBitrateKbps(track.codec, settings);
	};

	for (const auto &track : cfg.audio_configurations.live)
		out.audioKbps += audioKbps(track);
	if (cfg.audio_configurations.vod) {
		for (const auto &track : *cfg.audio_configurations.vod)
			out.audioKbps += audioKbps(track);
	}

	return out.renditions > 0;
}
