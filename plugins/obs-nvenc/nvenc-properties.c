#include "nvenc-internal.h"

void nvenc_properties_read(struct nvenc_properties *props, obs_data_t *settings)
{
	props->bitrate = obs_data_get_int(settings, "bitrate");
	props->max_bitrate = obs_data_get_int(settings, "max_bitrate");
	props->keyint_sec = obs_data_get_int(settings, "keyint_sec");
	props->cqp = obs_data_get_int(settings, "cqp");
	props->device = obs_data_get_int(settings, "device");
	props->bf = obs_data_get_int(settings, "bf");
	props->bframe_ref_mode = obs_data_get_int(settings, "bframe_ref_mode");
	props->split_encode = obs_data_get_int(settings, "split_encode");
	props->target_quality = obs_data_get_int(settings, "target_quality");

	props->rate_control = obs_data_get_string(settings, "rate_control");
	props->preset = obs_data_get_string(settings, "preset");
	props->profile = obs_data_get_string(settings, "profile");
	props->tune = obs_data_get_string(settings, "tune");
	props->multipass = obs_data_get_string(settings, "multipass");

	props->adaptive_quantization = obs_data_get_bool(settings, "adaptive_quantization");
	props->lookahead = obs_data_get_bool(settings, "lookahead");
	props->temporal_filter = obs_data_get_bool(settings, "temporal_filter");
	props->disable_scenecut = obs_data_get_bool(settings, "disable_scenecut");
	props->repeat_headers = obs_data_get_bool(settings, "repeat_headers");
	props->force_cuda_tex = obs_data_get_bool(settings, "force_cuda_tex");

	/* Optional resize headroom: 0 = not specified (no headroom reserved). */
	props->max_encode_width = (uint32_t)obs_data_get_int(settings, "max_encode_width");
	props->max_encode_height = (uint32_t)obs_data_get_int(settings, "max_encode_height");

	if (obs_data_has_user_value(settings, "opts")) {
		props->opts_str = obs_data_get_string(settings, "opts");
		props->opts = obs_parse_options(props->opts_str);
	}

	/* Retain settings object until destroyed since we use its strings. */
	obs_data_addref(settings);
	props->data = settings;
}

static void nvenc_defaults_base(enum codec_type codec, obs_data_t *settings)
{
	struct encoder_caps *caps = get_encoder_caps(codec);

	obs_data_set_default_int(settings, "bitrate", 10000);
	obs_data_set_default_int(settings, "max_bitrate", 10000);
	obs_data_set_default_double(settings, "deadband", 0.5); /* +/-0.5% band (percent) */
	obs_data_set_default_int(settings, "target_quality", 20);
	obs_data_set_default_int(settings, "keyint_sec", 0);
	obs_data_set_default_int(settings, "cqp", 20);
	obs_data_set_default_int(settings, "device", -1);
	obs_data_set_default_int(settings, "bf", caps->bframes > 0 ? 2 : 0);

	obs_data_set_default_string(settings, "rate_control", "CQP");
	obs_data_set_default_string(settings, "preset", "p2");
	obs_data_set_default_string(settings, "multipass", "qres");
	obs_data_set_default_string(settings, "tune", "hq");
	obs_data_set_default_string(settings, "profile", codec != CODEC_H264 ? "main" : "high");

	obs_data_set_default_bool(settings, "adaptive_quantization", true);
	obs_data_set_default_bool(settings, "lookahead", caps->lookahead);
	/* Temporal filtering is off unless a definition asks for it: NV_ENC_TEMPORAL_FILTER_LEVEL's own default
	 * is LEVEL_0, and the registered value here is also what the encoder form stands on (AGENTS 9.20), so
	 * it says what the encode really runs - a checkbox a person ticks becomes LEVEL_4 at init. */
	obs_data_set_default_bool(settings, "temporal_filter", false);

	/* Hidden options */
	obs_data_set_default_bool(settings, "repeat_headers", false);
	obs_data_set_default_bool(settings, "force_cuda_tex", false);
	obs_data_set_default_bool(settings, "disable_scenecut", false);

	/* Per-encoder color defaults: H.264 = 8-bit NV12; HEVC/AV1 = 10-bit P010.
	 *
	 * The RANGE and the MATRIX are the video mode's to own, not the encoder's: this function's
	 * values land in the settings obs_data as DEFAULTS, and libobs' apply_encoder_color_settings
	 * reads them into the encoder's published preference - which acquire_encoder_only_mix then
	 * honours OVER the base canvas. A default of VIDEO_RANGE_PARTIAL here therefore recorded a
	 * [Video] ColorRange=Full canvas as limited-range HEVC, VUI and container alike, with nothing
	 * in the log to say the video mode had been overridden (measured 2026-12-06). "Default" is the
	 * honest plugin default: it means "the encoder has no opinion", and libobs then follows the
	 * canvas. A definition that names a range still writes the key as a user value and still wins.
	 * Neither key is read raw by this plugin - NVENC takes its colour semantics from the mix it is
	 * fed - so changing the default moves no encode of its own. */
	obs_data_set_default_string(settings, "color_format", codec == CODEC_H264 ? "NV12" : "P010");
	obs_data_set_default_int(settings, "color_space", VIDEO_CS_DEFAULT);
	obs_data_set_default_int(settings, "color_range", VIDEO_RANGE_DEFAULT);
}

void h264_nvenc_defaults(obs_data_t *settings)
{
	nvenc_defaults_base(CODEC_H264, settings);
}

#ifdef ENABLE_HEVC
void hevc_nvenc_defaults(obs_data_t *settings)
{
	nvenc_defaults_base(CODEC_HEVC, settings);
}
#endif

void av1_nvenc_defaults(obs_data_t *settings)
{
	nvenc_defaults_base(CODEC_AV1, settings);
}

static bool rate_control_modified(obs_properties_t *ppts, obs_property_t *p, obs_data_t *settings)
{
	const char *rc = obs_data_get_string(settings, "rate_control");
	bool cqp = strcmp(rc, "CQP") == 0;
	bool vbr = strcmp(rc, "VBR") == 0;
	bool abr = strcmp(rc, "ABR") == 0;
	bool cqvbr = strcmp(rc, "CQVBR") == 0;
	bool lossless = strcmp(rc, "lossless") == 0;

	p = obs_properties_get(ppts, "bitrate");
	obs_property_set_visible(p, !cqp && !lossless && !cqvbr);
	p = obs_properties_get(ppts, "max_bitrate");
	obs_property_set_visible(p, vbr || cqvbr || abr);
	p = obs_properties_get(ppts, "deadband");
	obs_property_set_visible(p, abr);
	p = obs_properties_get(ppts, "target_quality");
	obs_property_set_visible(p, cqvbr || abr);
	p = obs_properties_get(ppts, "cqp");
	obs_property_set_visible(p, cqp);
	p = obs_properties_get(ppts, "preset");
	obs_property_set_visible(p, !lossless);
	p = obs_properties_get(ppts, "tune");
	obs_property_set_visible(p, !lossless);
	p = obs_properties_get(ppts, "adaptive_quantization");
	obs_property_set_visible(p, !lossless);

	return true;
}

/* Whether the temporal-filtering checkbox has anything to offer this codec on this machine.
 *
 * Two independent gates, and the second one is the reason the box was missing rather than the first: the field
 * NV_ENC_CONFIG_*::tfLevel only exists from SDK 12.2 (HEVC) / 13.0 (H.264, AV1), and the GPU/driver has to
 * report NV_ENC_CAPS_SUPPORT_TEMPORAL_FILTER - a probe whose answer read_codec_caps (nvenc-helpers.c) already
 * collected into encoder_caps::temporal_filter, next to the note that it is broken before the 551.21 driver,
 * and that nothing in the plugin ever read. */
static bool temporal_filter_supported(enum codec_type codec, const struct encoder_caps *caps)
{
#ifdef NVENC_12_2_OR_LATER
#if defined(NVENC_13_0_OR_LATER)
	UNUSED_PARAMETER(codec);
	const bool has_field = true; /* h264Config, hevcConfig and av1Config each carry tfLevel */
#else
	const bool has_field = codec == CODEC_HEVC; /* the HEVC config was the only one with the field */
#endif
	return has_field && caps->temporal_filter != 0;
#else
	UNUSED_PARAMETER(codec);
	UNUSED_PARAMETER(caps);
	return false;
#endif
}

obs_properties_t *nvenc_properties_internal(enum codec_type codec)
{
	obs_properties_t *props = obs_properties_create();
	obs_property_t *p;

	struct encoder_caps *caps = get_encoder_caps(codec);

	/* Encoder properties show no preview in the Properties dialog, so the
	 * per-tick "visual update" path (OBSPropertiesView calls obs_source_update
	 * on every control change) only makes a running encoder reconfigure on
	 * every slider move - before the user clicks OK. Defer updates so the
	 * settings are applied exactly once when the dialog is accepted; Cancel
	 * restores the previous values without touching the encoder. */
	obs_properties_set_flags(props, OBS_PROPERTIES_DEFER_UPDATE);

	p = obs_properties_add_list(props, "rate_control", obs_module_text("RateControl"), OBS_COMBO_TYPE_LIST,
				    OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(p, obs_module_text("CBR"), "CBR");
	obs_property_list_add_string(p, obs_module_text("CQP"), "CQP");
	obs_property_list_add_string(p, obs_module_text("VBR"), "VBR");
	obs_property_list_add_string(p, obs_module_text("ABR"), "ABR");
	obs_property_list_add_string(p, obs_module_text("CQVBR"), "CQVBR");
	if (caps->lossless) {
		obs_property_list_add_string(p, obs_module_text("Lossless"), "lossless");
	}

	obs_property_set_modified_callback(p, rate_control_modified);

	p = obs_properties_add_int(props, "bitrate", obs_module_text("Bitrate"), 50, UINT32_MAX / 1000, 50);
	obs_property_int_set_suffix(p, " Kbps");

	obs_properties_add_int(props, "target_quality", obs_module_text("TargetQuality"), 1,
			       codec == CODEC_AV1 ? 63 : 51, 1);

	p = obs_properties_add_int(props, "max_bitrate", obs_module_text("MaxBitrate"), 0, UINT32_MAX / 1000, 50);
	obs_property_int_set_suffix(p, " Kbps");

	/* ABR governor deadband (percent): how far the cumulative average may drift from target before
	 * the governor corrects. Only shown for ABR. */
	p = obs_properties_add_float_slider(props, "deadband", obs_module_text("Deadband"), 0.1, 10.0, 0.1);

	/* AV1 uses 0-255 instead of 0-51 for QP, and most implementations just
	 * multiply the value by 4 to keep the range smaller. */
	obs_properties_add_int(props, "cqp", obs_module_text("CQP"), 1, codec == CODEC_AV1 ? 63 : 51, 1);

	p = obs_properties_add_int(props, "keyint_sec", obs_module_text("KeyframeIntervalSec"), 0, 10, 1);
	obs_property_int_set_suffix(p, " s");

	p = obs_properties_add_list(props, "preset", obs_module_text("Preset"), OBS_COMBO_TYPE_LIST,
				    OBS_COMBO_FORMAT_STRING);

#define add_preset(val) obs_property_list_add_string(p, obs_module_text("Preset." val), val)

	add_preset("p1");
	add_preset("p2");
	add_preset("p3");
	add_preset("p4");
	add_preset("p5");
	add_preset("p6");
	add_preset("p7");
#undef add_preset

	p = obs_properties_add_list(props, "tune", obs_module_text("Tuning"), OBS_COMBO_TYPE_LIST,
				    OBS_COMBO_FORMAT_STRING);

#define add_tune(val) obs_property_list_add_string(p, obs_module_text("Tuning." val), val)
	/* The UHQ tune is only supported on Turing or later. */
	if (caps->uhq)
		add_tune("uhq");

	add_tune("hq");
	add_tune("ll");
	add_tune("ull");
#undef add_tune

	p = obs_properties_add_list(props, "multipass", obs_module_text("Multipass"), OBS_COMBO_TYPE_LIST,
				    OBS_COMBO_FORMAT_STRING);

#define add_multipass(val) obs_property_list_add_string(p, obs_module_text("Multipass." val), val)
	add_multipass("disabled");
	add_multipass("qres");
	add_multipass("fullres");
#undef add_multipass

	p = obs_properties_add_list(props, "profile", obs_module_text("Profile"), OBS_COMBO_TYPE_LIST,
				    OBS_COMBO_FORMAT_STRING);

#define add_profile(val) obs_property_list_add_string(p, val, val)
	if (codec == CODEC_HEVC) {
		if (caps->ten_bit)
			add_profile("main10");
		add_profile("main");
	} else if (codec == CODEC_AV1) {
		add_profile("main");
	} else {
#ifdef NVENC_13_0_OR_LATER
		if (caps->ten_bit)
			add_profile("high10");
#endif
		add_profile("high");
		add_profile("main");
		add_profile("baseline");
	}
#undef add_profile

	p = obs_properties_add_bool(props, "lookahead", obs_module_text("LookAhead"));
	obs_property_set_long_description(p, obs_module_text("LookAhead.ToolTip"));

	p = obs_properties_add_bool(props, "adaptive_quantization", obs_module_text("AdaptiveQuantization"));
	obs_property_set_long_description(p, obs_module_text("AdaptiveQuantization.ToolTip"));

	/* Temporal filtering - the SDK's tfLevel, and a checkbox rather than a list because
	 * NV_ENC_TEMPORAL_FILTER_LEVEL names exactly two values, LEVEL_0 and LEVEL_4 (nvenc.c:
	 * nvenc_apply_temporal_filter). A codec-config filter, independent of the two boxes above, and until now
	 * reachable only by typing opts="tfLevel=4" into the custom-options field below. */
	if (temporal_filter_supported(codec, caps)) {
		p = obs_properties_add_bool(props, "temporal_filter", obs_module_text("TemporalFilter"));
		obs_property_set_long_description(p, obs_module_text("TemporalFilter.ToolTip"));
	}

	/* The session's resize headroom (nvenc.c: initialize_params, apply_nvenc_resize): with nothing reserved
	 * the session cannot grow after it is created, which is what a live picture switch does. The frontend
	 * asks for the pair's larger half itself; the fields stay exposed because a value written into a
	 * definition is the definition's own and is never overwritten, and because a ladder that outgrows the
	 * pair is then fixable here instead of by a restart. */
	obs_properties_add_int(props, "max_encode_width", obs_module_text("MaxEncodeWidth"), 0, 16384, 2);
	obs_properties_add_int(props, "max_encode_height", obs_module_text("MaxEncodeHeight"), 0, 16384, 2);

	if (num_encoder_devices() > 1) {
		obs_properties_add_int(props, "device", obs_module_text("GPU"), -1, num_encoder_devices(), 1);
	}

	if (caps->bframes > 0) {
		obs_properties_add_int(props, "bf", obs_module_text("BFrames"), 0, caps->bframes, 1);
	}

	/* The codec's own caps query decides: upstream restricted H.264 to the custom-options field
	 * over third-party decoder issues, not over any NVENC limitation (nvenc.c writes
	 * useBFramesAsRef into the h264/hevc/av1 config alike), so all three codecs show it when the
	 * encoder reports bref modes. */
	if (caps->bref_modes) {
		p = obs_properties_add_list(props, "bframe_ref_mode", obs_module_text("BFrameRefMode"),
					    OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);

		obs_property_list_add_int(p, obs_module_text("BframeRefMode.Disabled"),
					  NV_ENC_BFRAME_REF_MODE_DISABLED);

		if (caps->bref_modes & 1) {
			obs_property_list_add_int(p, obs_module_text("BframeRefMode.Each"),
						  NV_ENC_BFRAME_REF_MODE_EACH);
		}
		if (caps->bref_modes & 2) {
			obs_property_list_add_int(p, obs_module_text("BframeRefMode.Middle"),
						  NV_ENC_BFRAME_REF_MODE_MIDDLE);
		}
		if (caps->bref_modes & 4) {
			obs_property_list_add_int(p, obs_module_text("BframeRefMode.Hierarchical"),
					  NV_ENC_BFRAME_REF_MODE_HIERARCHICAL);
		}
	}

#ifdef NVENC_12_1_OR_LATER
	/* Some older GPUs such as the 1080 Ti have 2 NVENC chips, but do not
	 * support split encoding. Therefore, we check for AV1 support here to
	 * make sure this option is only presented on 40-series and later. */
	if (is_codec_supported(CODEC_AV1) && caps->engines > 1 && !has_broken_split_encoding() &&
	    (codec == CODEC_HEVC || codec == CODEC_AV1)) {
		p = obs_properties_add_list(props, "split_encode", obs_module_text("SplitEncode"), OBS_COMBO_TYPE_LIST,
					    OBS_COMBO_FORMAT_INT);

		obs_property_list_add_int(p, obs_module_text("SplitEncode.Auto"), NV_ENC_SPLIT_AUTO_MODE);
		obs_property_list_add_int(p, obs_module_text("SplitEncode.Disabled"), NV_ENC_SPLIT_DISABLE_MODE);
		obs_property_list_add_int(p, obs_module_text("SplitEncode.Enabled"), NV_ENC_SPLIT_TWO_FORCED_MODE);
		if (caps->engines > 2) {
			obs_property_list_add_int(p, obs_module_text("SplitEncode.ThreeWay"),
						  NV_ENC_SPLIT_THREE_FORCED_MODE);
		}
#ifdef NVENC_13_0_OR_LATER
		if (caps->engines > 3) {
			obs_property_list_add_int(p, obs_module_text("SplitEncode.FourWay"),
						  NV_ENC_SPLIT_FOUR_FORCED_MODE);
		}
#endif
	}
#endif

	p = obs_properties_add_text(props, "opts", obs_module_text("Opts"), OBS_TEXT_DEFAULT);
	obs_property_set_long_description(p, obs_module_text("Opts.TT"));

	/* Invisible properties */
	p = obs_properties_add_bool(props, "repeat_headers", "repeat_headers");
	obs_property_set_visible(p, false);
	p = obs_properties_add_bool(props, "force_cuda_tex", "force_cuda_tex");
	obs_property_set_visible(p, false);
	p = obs_properties_add_bool(props, "disable_scenecut", "disable_scenecut");
	obs_property_set_visible(p, false);

	return props;
}

obs_properties_t *h264_nvenc_properties(void *unused)
{
	UNUSED_PARAMETER(unused);
	return nvenc_properties_internal(CODEC_H264);
}

#ifdef ENABLE_HEVC
obs_properties_t *hevc_nvenc_properties(void *unused)
{
	UNUSED_PARAMETER(unused);
	return nvenc_properties_internal(CODEC_HEVC);
}
#endif

obs_properties_t *av1_nvenc_properties(void *unused)
{
	UNUSED_PARAMETER(unused);
	return nvenc_properties_internal(CODEC_AV1);
}
