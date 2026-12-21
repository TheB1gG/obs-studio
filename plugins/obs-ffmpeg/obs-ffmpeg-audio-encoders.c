/******************************************************************************
    Copyright (C) 2023 by Lain Bailey <lain@obsproject.com>

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 2 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program.  If not, see <http://www.gnu.org/licenses/>.
******************************************************************************/

#include <util/base.h>
#include <util/deque.h>
#include <util/darray.h>
#include <util/dstr.h>
#include <obs-module.h>

#include <string.h>

#include <libavutil/channel_layout.h>
#include <libavutil/dict.h>
#include <libavutil/opt.h>
#include <libavformat/avformat.h>

#include "obs-ffmpeg-formats.h"
#include "obs-ffmpeg-compat.h"

#define do_log(level, format, ...) \
	blog(level, "[FFmpeg %s encoder: '%s'] " format, enc->type, obs_encoder_get_name(enc->encoder), ##__VA_ARGS__)

#define warn(format, ...) do_log(LOG_WARNING, format, ##__VA_ARGS__)
#define info(format, ...) do_log(LOG_INFO, format, ##__VA_ARGS__)
#define debug(format, ...) do_log(LOG_DEBUG, format, ##__VA_ARGS__)

struct enc_encoder {
	obs_encoder_t *encoder;

	const char *type;

	const AVCodec *codec;
	AVCodecContext *context;

	uint8_t *samples[MAX_AV_PLANES];
	AVFrame *aframe;
	int64_t total_samples;

	DARRAY(uint8_t) packet_buffer;

	size_t audio_planes;
	size_t audio_size;

	int frame_size; /* pretty much always 1024 for AAC */
	int frame_size_bytes;
};

static const char *aac_getname(void *unused)
{
	UNUSED_PARAMETER(unused);
	return obs_module_text("FFmpegAAC");
}

static const char *opus_getname(void *unused)
{
	UNUSED_PARAMETER(unused);
	return obs_module_text("FFmpegOpus");
}

static const char *pcm_getname(void *unused)
{
	UNUSED_PARAMETER(unused);
	return obs_module_text("FFmpegPCM16Bit");
}

static const char *pcm24_getname(void *unused)
{
	UNUSED_PARAMETER(unused);
	return obs_module_text("FFmpegPCM24Bit");
}

static const char *pcm32_getname(void *unused)
{
	UNUSED_PARAMETER(unused);
	return obs_module_text("FFmpegPCM32BitFloat");
}

static const char *alac_getname(void *unused)
{
	UNUSED_PARAMETER(unused);
	return obs_module_text("FFmpegALAC");
}

static const char *flac_getname(void *unused)
{
	UNUSED_PARAMETER(unused);
	return obs_module_text("FFmpegFLAC");
}

/* ---------------------------------------------------------------------------
 * What a codec can be asked for, and how that is answered
 *
 * Every encoder of this file shares one property list and one defaults function, and neither of them is
 * told which codec it is describing. That is why a lossless codec - whose create path below sets
 * bit_rate = 0 and lets FFmpeg compute the rate from the samples - grew a bitrate row, and why a codec
 * that owns a compression knob in its AVOptions never showed one. The three helpers here make the codec
 * answer both questions, so a control exists exactly when the encoder reads its value (AGENTS 9.14: a
 * number the page states is a number the encoder was given; 9.20: a registered default is also the
 * display the form stands on).
 * --------------------------------------------------------------------------- */

/* A knob the codec owns through FFmpeg's AVOption machinery rather than through a field of
 * AVCodecContext. The table names the option and the words it is shown under; the codec says whether the
 * row exists, at run time, so a codec that gains the option gains the field with no change here, and a
 * codec that has never heard of it cannot be offered one.
 *
 * What is listed is what this FFmpeg answers to `ffmpeg -h encoder=<name>` (the API's own view of the same
 * question was checked with a scratch program, scratch/tmp/avopt-test.c, on 2026-12-09): FLAC's compression
 * effort is its LPC set, ALAC's is its prediction orders, and the native AAC encoder trades quality for
 * speed with aac_nmr_speed. `compression_level` stays listed for the codec that owns it as a **private**
 * option - find_codec_option() names why the generic one does not count. PCM owns nothing and gets no row. */
struct codec_option_setting {
	const char *name; /* the FFmpeg option, and the obs_data key that carries it */
	const char *text; /* the obs_module_text key of the label */
};

static const struct codec_option_setting codec_options[] = {
	{"compression_level", "FFmpegAudio.CompressionLevel"},
	{"lpc_type", "FFmpegAudio.LpcType"},
	{"lpc_passes", "FFmpegAudio.LpcPasses"},
	{"prediction_order_method", "FFmpegAudio.PredictionOrderMethod"},
	{"min_partition_order", "FFmpegAudio.MinPartitionOrder"},
	{"max_partition_order", "FFmpegAudio.MaxPartitionOrder"},
	{"min_prediction_order", "FFmpegAudio.MinPredictionOrder"},
	{"max_prediction_order", "FFmpegAudio.MaxPredictionOrder"},
	{"aac_nmr_speed", "FFmpegAudio.AacNmrSpeed"},
};

#define COUNT_OF(a) (sizeof(a) / sizeof((a)[0]))

/* The encoder FFmpeg actually has for this entry, and the name it was found under - the same two answers
 * enc_create() needs, taken from one place so a fallback codec (libopus behind "opus") cannot be described
 * by one path as lossy and by another as absent. */
static const AVCodec *find_codec(const char *type, const char *alt, const char **used_name)
{
	const AVCodec *codec = avcodec_find_encoder_by_name(type);

	if (used_name)
		*used_name = type;

	if (!codec && alt) {
		codec = avcodec_find_encoder_by_name(alt);
		if (used_name)
			*used_name = alt;
	}

	return codec;
}

static bool descriptor_is_lossless(const AVCodecDescriptor *desc)
{
	return desc && (desc->props & AV_CODEC_PROP_LOSSLESS);
}

static bool codec_is_lossless(const AVCodec *codec)
{
	return descriptor_is_lossless(codec ? avcodec_descriptor_get(codec->id) : NULL);
}

/* The option, when **this codec** owns it - and only as its own private option.
 *
 * Two ways of asking were measured wrong on 2026-12-09 and both are named so nobody re-invents them.
 * Handing av_opt_find() the class pointer with AV_OPT_SEARCH_FAKE_OBJ dies with c0000005 inside avutil:
 * the first build of this code crashed that way through obs_get_encoder_properties -> enc_defaults (crash
 * report 2026-12-09 17-40-48). And asking a live AVCodecContext answers **yes for `compression_level` on
 * every codec**, because AVCodecContext carries that option generically - a row built on that answer sets a
 * field the encoder never reads, which is exactly the control AGENTS 9.14 forbids. Walking the address of
 * codec->priv_class with av_opt_next() is both safe and codec-private: it is the walk `ffmpeg -h
 * encoder=<name>` prints from (scratch/tmp/avopt-test.c is the program that compared the shapes against
 * that CLI), so the rows here are the rows the codec itself lists.
 *
 * A const, a flag or a string in the table would be a control the form cannot hand back, so the type is
 * checked rather than trusted - the name is a lookup, never a guess. */
static const AVOption *find_codec_option(const AVCodec *codec, const char *name)
{
	if (!codec || !codec->priv_class || !name)
		return NULL;

	for (const AVOption *opt = av_opt_next(&codec->priv_class, NULL); opt;
	     opt = av_opt_next(&codec->priv_class, opt)) {
		if (strcmp(opt->name, name) != 0)
			continue;

		switch (opt->type) {
		case AV_OPT_TYPE_INT:
		case AV_OPT_TYPE_UINT:
		case AV_OPT_TYPE_BOOL:
			return opt;
		default:
			return NULL;
		}
	}

	return NULL;
}

/* The named values of an int option. FFmpeg hangs them on the option's `unit` (its own name when it has
 * none), which is how the CLI prints "cholesky" beside the number; a row with these is a choice of
 * algorithm rather than a magic integer, so it becomes a list. */
static bool add_codec_option_values(obs_property_t *list, const AVCodec *codec, const AVOption *opt)
{
	const char *unit = opt->unit ? opt->unit : opt->name;
	bool any = false;

	for (const AVOption *o = av_opt_next(&codec->priv_class, NULL); o; o = av_opt_next(&codec->priv_class, o)) {
		if (o->type != AV_OPT_TYPE_CONST || !o->unit || strcmp(o->unit, unit) != 0)
			continue;

		obs_property_list_add_int(list, o->name, o->default_val.i64);
		any = true;
	}

	return any;
}

/* One row per option this codec owns: a choice where FFmpeg names the values, a check box where it says
 * true/false, a spin box otherwise. The label is this module's words for the knob, the codec's own help
 * text where there are none, and the option name last - a row that cannot be named is a row that should
 * not exist, and the bare name at least is what a person would type on a command line. */
static void add_codec_option_property(obs_properties_t *props, const AVCodec *codec,
				      const struct codec_option_setting *setting, const AVOption *opt)
{
	const char *label = setting->text ? obs_module_text(setting->text) : NULL;
	if (!label || !*label)
		label = (opt->help && *opt->help) ? opt->help : opt->name;

	if (opt->type == AV_OPT_TYPE_BOOL) {
		obs_property_t *p = obs_properties_add_bool(props, opt->name, label);
		if (p && opt->help)
			obs_property_set_long_description(p, opt->help);
		return;
	}

	/* The two enums are separate arguments and this call used to pass the format where the type belongs:
	 * OBS_COMBO_FORMAT_INT (1) landed in the type slot, which reads as OBS_COMBO_TYPE_EDITABLE, and the
	 * guard in obs_properties_add_list then refused the row - an editable combo must carry strings - so
	 * every named-value option fell through to the spin box below and the form printed a warning per
	 * build. A closed list of integers is what the values added below are. */
	obs_property_t *list =
		obs_properties_add_list(props, opt->name, label, OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	if (list && add_codec_option_values(list, codec, opt)) {
		if (opt->help)
			obs_property_set_long_description(list, opt->help);
		return;
	}

	/* No named values: the list is taken back and the number takes its place - a combo with no items
	 * would state a choice the codec never offered. */
	obs_properties_remove_by_name(props, opt->name);

	obs_property_t *spin = obs_properties_add_int(props, opt->name, label, (int)opt->min, (int)opt->max, 1);
	if (spin && opt->help)
		obs_property_set_long_description(spin, opt->help);
}

/* The settings this codec owns, as the dictionary avcodec_open2() consumes. That is the documented way in
 * and the only one that reaches the codec's private data: a context's own class is the **generic**
 * AVCodecContext one (measured - it is what answers yes to `compression_level` for every codec), so
 * setting a private option on the context either misses or lands on the generic lookalike.
 *
 * An option the user never touched keeps the codec's own default rather than a value this file invented,
 * and a value outside the option's declared range is clamped and spoken about: the number on the row is
 * then the number the encoder was given, or the log says where it stopped being (AGENTS 9.14). */
static void collect_codec_options(struct enc_encoder *enc, obs_data_t *settings, AVDictionary **options)
{
	for (size_t i = 0; i < COUNT_OF(codec_options); i++) {
		const AVOption *opt = find_codec_option(enc->codec, codec_options[i].name);
		if (!opt)
			continue;

		long long value = (long long)opt->default_val.i64;
		if (obs_data_has_user_value(settings, codec_options[i].name))
			value = obs_data_get_int(settings, codec_options[i].name);

		const long long low = (long long)opt->min;
		const long long high = (long long)opt->max;
		long long clamped = value;
		if (clamped < low)
			clamped = low;
		if (clamped > high)
			clamped = high;

		if (clamped != value)
			warn("%s: %lld is outside the codec's range %lld..%lld, using %lld", opt->name, value, low,
			     high, clamped);

		if (av_dict_set_int(options, opt->name, clamped, 0) < 0) {
			warn("%s: the setting could not be handed to the codec, encoding with its own default",
			     opt->name);
			continue;
		}

		info("%s: %lld (codec range %lld..%lld, codec default %lld)", opt->name, clamped, low, high,
		     (long long)opt->default_val.i64);
	}
}

static void enc_destroy(void *data)
{
	struct enc_encoder *enc = data;

	if (enc->samples[0])
		av_freep(&enc->samples[0]);

	if (enc->context)
		avcodec_free_context(&enc->context);

	if (enc->aframe)
		av_frame_free(&enc->aframe);

	da_free(enc->packet_buffer);
	bfree(enc);
}

static bool initialize_codec(struct enc_encoder *enc, AVDictionary *options)
{
	int ret;
	int channels;

	enc->aframe = av_frame_alloc();
	if (!enc->aframe) {
		warn("Failed to allocate audio frame");
		av_dict_free(&options); /* every exit path owns what it was handed (AGENTS 9.17) */
		return false;
	}

	ret = avcodec_open2(enc->context, enc->codec, &options);
	if (options) {
		/* avcodec_open2 consumes the entries the codec recognised, so anything left in the
		 * dictionary is a name it does not have: the setting would have done nothing, and saying so
		 * is what keeps a row on the form from being a promise the encoder never made (AGENTS 9.14). */
		const AVDictionaryEntry *left = NULL;
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(59, 39, 100) /* FFmpeg 7.1: the walk has its own call */
		while ((left = av_dict_iterate(options, left)))
			warn("the codec has no setting named '%s', it was not applied", left->key);
#else
		while ((left = av_dict_get(options, "", left, AV_DICT_IGNORE_SUFFIX)))
			warn("the codec has no setting named '%s', it was not applied", left->key);
#endif
		av_dict_free(&options);
	}
	if (ret < 0) {
		struct dstr error_message = {0};
		dstr_printf(&error_message, "Failed to open AAC codec: %s", av_err2str(ret));
		obs_encoder_set_last_error(enc->encoder, error_message.array);
		dstr_free(&error_message);
		warn("Failed to open AAC codec: %s", av_err2str(ret));
		return false;
	}
	enc->aframe->format = enc->context->sample_fmt;
	channels = enc->context->ch_layout.nb_channels;
	enc->aframe->ch_layout = enc->context->ch_layout;
	enc->aframe->sample_rate = enc->context->sample_rate;

	enc->frame_size = enc->context->frame_size;
	if (!enc->frame_size)
		enc->frame_size = 1024;

	enc->frame_size_bytes = enc->frame_size * (int)enc->audio_size;

	ret = av_samples_alloc(enc->samples, NULL, channels, enc->frame_size, enc->context->sample_fmt, 0);
	if (ret < 0) {
		warn("Failed to create audio buffer: %s", av_err2str(ret));
		return false;
	}

	return true;
}

static void init_sizes(struct enc_encoder *enc, audio_t *audio)
{
	const struct audio_output_info *aoi;
	enum audio_format format;

	aoi = audio_output_get_info(audio);
	format = convert_ffmpeg_sample_format(enc->context->sample_fmt);

	enc->audio_planes = get_audio_planes(format, aoi->speakers);
	enc->audio_size = get_audio_size(format, aoi->speakers, 1);
}

#ifndef MIN
#define MIN(x, y) ((x) < (y) ? (x) : (y))
#endif

static void *enc_create(obs_data_t *settings, obs_encoder_t *encoder, const char *type, const char *alt,
			enum AVSampleFormat sample_format)
{
	struct enc_encoder *enc;
	int bitrate = (int)obs_data_get_int(settings, "bitrate");
	audio_t *audio = obs_encoder_audio(encoder);

	enc = bzalloc(sizeof(struct enc_encoder));
	enc->encoder = encoder;
	enc->codec = find_codec(type, alt, &enc->type);

	blog(LOG_INFO, "---------------------------------");

	if (!enc->codec) {
		warn("Couldn't find encoder");
		goto fail;
	}

	const AVCodecDescriptor *codec_desc = avcodec_descriptor_get(enc->codec->id);

	if (!codec_desc) {
		warn("Failed to get codec descriptor");
		goto fail;
	}

	if (!bitrate && !descriptor_is_lossless(codec_desc)) {
		warn("Invalid bitrate specified");
		goto fail;
	}

	enc->context = avcodec_alloc_context3(enc->codec);
	if (!enc->context) {
		warn("Failed to create codec context");
		goto fail;
	}

	if (descriptor_is_lossless(codec_desc))
		// Set by encoder on init, not known at this time
		enc->context->bit_rate = 0;
	else
		enc->context->bit_rate = bitrate * 1000;

	const struct audio_output_info *aoi;
	aoi = audio_output_get_info(audio);

	av_channel_layout_default(&enc->context->ch_layout, (int)audio_output_get_channels(audio));
	/* The avutil default channel layout for 5 channels is 5.0, which OBS
	 * does not support. Manually set 5 channels to 4.1. */
	if (aoi->speakers == SPEAKERS_4POINT1)
		enc->context->ch_layout = (AVChannelLayout)AV_CHANNEL_LAYOUT_4POINT1;
	/* AAC, ALAC, & FLAC default to 3.0 for 3 channels instead of 2.1.
	 * Tell the encoder to deal with 2.1 as if it were 3.0. */
	if (aoi->speakers == SPEAKERS_2POINT1)
		enc->context->ch_layout = (AVChannelLayout)AV_CHANNEL_LAYOUT_SURROUND;
	// ALAC supports 7.1 wide instead of regular 7.1.
	if (aoi->speakers == SPEAKERS_7POINT1 && astrcmpi(enc->type, "alac") == 0)
		enc->context->ch_layout = (AVChannelLayout)AV_CHANNEL_LAYOUT_7POINT1_WIDE_BACK;

	enc->context->sample_rate = audio_output_get_sample_rate(audio);

	const enum AVSampleFormat *sample_fmts = NULL;
	const int *supported_samplerates = NULL;

#if LIBAVCODEC_VERSION_INT < AV_VERSION_INT(61, 13, 100)
	sample_fmts = enc->codec->sample_fmts;
	supported_samplerates = enc->codec->supported_samplerates;
#else
	avcodec_get_supported_config(enc->context, enc->codec, AV_CODEC_CONFIG_SAMPLE_FORMAT, 0,
				     (const void **)&sample_fmts, NULL);
	avcodec_get_supported_config(enc->context, enc->codec, AV_CODEC_CONFIG_SAMPLE_RATE, 0,
				     (const void **)&supported_samplerates, NULL);
#endif

	if (sample_fmts) {
		/* Check if the requested format is actually available for the specified
		 * encoder. This may not always be the case due to FFmpeg changes or a
		 * fallback being used (for example, when libopus is unavailable). */
		const enum AVSampleFormat *fmt = sample_fmts;
		while (*fmt != AV_SAMPLE_FMT_NONE) {
			if (*fmt == sample_format) {
				enc->context->sample_fmt = *fmt;
				break;
			}
			fmt++;
		}

		/* Fall back to default if requested format was not found. */
		if (enc->context->sample_fmt == AV_SAMPLE_FMT_NONE)
			enc->context->sample_fmt = sample_fmts[0];
	} else {
		/* Fall back to planar float if codec does not specify formats. */
		enc->context->sample_fmt = AV_SAMPLE_FMT_FLTP;
	}

	/* check to make sure sample rate is supported */
	if (supported_samplerates) {
		const int *rate = supported_samplerates;
		int cur_rate = enc->context->sample_rate;
		int closest = 0;

		while (*rate) {
			int dist = abs(cur_rate - *rate);
			int closest_dist = abs(cur_rate - closest);

			if (dist < closest_dist)
				closest = *rate;
			rate++;
		}

		if (closest)
			enc->context->sample_rate = closest;
	}

	char buf[256];
	av_channel_layout_describe(&enc->context->ch_layout, buf, 256);
	info("bitrate: %" PRId64 ", channels: %d, channel_layout: %s, track: %d\n",
	     (int64_t)enc->context->bit_rate / 1000, (int)enc->context->ch_layout.nb_channels, buf,
	     (int)obs_encoder_get_mixer_index(enc->encoder) + 1);
	init_sizes(enc, audio);

	/* enable experimental FFmpeg encoder if the only one available */
	enc->context->strict_std_compliance = -2;

	enc->context->flags = AV_CODEC_FLAG_GLOBAL_HEADER;

	/* After the context is filled in and before it opens: the knobs the codec owns as private AVOptions,
	 * carried in the one dictionary avcodec_open2() reads. The rows the form shows for these come from
	 * the same lookup, so a row here has a consumer and a consumer has a row. */
	AVDictionary *codec_opts = NULL;
	collect_codec_options(enc, settings, &codec_opts);

	if (initialize_codec(enc, codec_opts))
		return enc;

fail:
	enc_destroy(enc);
	return NULL;
}

static void *aac_create(obs_data_t *settings, obs_encoder_t *encoder)
{
	return enc_create(settings, encoder, "aac", NULL, AV_SAMPLE_FMT_NONE);
}

static void *opus_create(obs_data_t *settings, obs_encoder_t *encoder)
{
	return enc_create(settings, encoder, "libopus", "opus", AV_SAMPLE_FMT_FLT);
}

static void *pcm_create(obs_data_t *settings, obs_encoder_t *encoder)
{
	return enc_create(settings, encoder, "pcm_s16le", NULL, AV_SAMPLE_FMT_NONE);
}

static void *pcm24_create(obs_data_t *settings, obs_encoder_t *encoder)
{
	return enc_create(settings, encoder, "pcm_s24le", NULL, AV_SAMPLE_FMT_NONE);
}

static void *pcm32_create(obs_data_t *settings, obs_encoder_t *encoder)
{
	return enc_create(settings, encoder, "pcm_f32le", NULL, AV_SAMPLE_FMT_NONE);
}

static void *alac_create(obs_data_t *settings, obs_encoder_t *encoder)
{
	return enc_create(settings, encoder, "alac", NULL, AV_SAMPLE_FMT_S32P);
}

static void *flac_create(obs_data_t *settings, obs_encoder_t *encoder)
{
	return enc_create(settings, encoder, "flac", NULL, AV_SAMPLE_FMT_S16);
}

static bool do_encode(struct enc_encoder *enc, struct encoder_packet *packet, bool *received_packet)
{
	AVRational time_base = {1, enc->context->sample_rate};
	AVPacket avpacket = {0};
	int got_packet;
	int ret;
	int channels;

	enc->aframe->nb_samples = enc->frame_size;
	enc->aframe->pts =
		av_rescale_q(enc->total_samples, (AVRational){1, enc->context->sample_rate}, enc->context->time_base);
	enc->aframe->ch_layout = enc->context->ch_layout;
	channels = enc->context->ch_layout.nb_channels;
	ret = avcodec_fill_audio_frame(enc->aframe, channels, enc->context->sample_fmt, enc->samples[0],
				       enc->frame_size_bytes * channels, 1);
	if (ret < 0) {
		warn("avcodec_fill_audio_frame failed: %s", av_err2str(ret));
		return false;
	}

	enc->total_samples += enc->frame_size;

	ret = avcodec_send_frame(enc->context, enc->aframe);
	if (ret == 0)
		ret = avcodec_receive_packet(enc->context, &avpacket);

	got_packet = (ret == 0);

	if (ret == AVERROR_EOF || ret == AVERROR(EAGAIN))
		ret = 0;
	if (ret < 0) {
		warn("avcodec_encode_audio2 failed: %s", av_err2str(ret));
		return false;
	}

	*received_packet = !!got_packet;
	if (!got_packet)
		return true;

	da_resize(enc->packet_buffer, 0);
	da_push_back_array(enc->packet_buffer, avpacket.data, avpacket.size);

	packet->pts = rescale_ts(avpacket.pts, enc->context, time_base);
	packet->dts = rescale_ts(avpacket.dts, enc->context, time_base);
	packet->data = enc->packet_buffer.array;
	packet->size = avpacket.size;
	packet->type = OBS_ENCODER_AUDIO;
	packet->keyframe = true;
	packet->timebase_num = 1;
	packet->timebase_den = (int32_t)enc->context->sample_rate;
	av_packet_unref(&avpacket);
	return true;
}

static bool enc_encode(void *data, struct encoder_frame *frame, struct encoder_packet *packet, bool *received_packet)
{
	struct enc_encoder *enc = data;

	for (size_t i = 0; i < enc->audio_planes; i++)
		memcpy(enc->samples[i], frame->data[i], enc->frame_size_bytes);

	return do_encode(enc, packet, received_packet);
}

static void enc_defaults_for(obs_data_t *settings, const char *type, const char *alt)
{
	const AVCodec *codec = find_codec(type, alt, NULL);

	/* No bitrate default for a lossless codec: it is not a value its create path reads, and a
	 * registered default is also what the form stands on when nothing was written (AGENTS 9.20). */
	if (!codec || !codec_is_lossless(codec))
		obs_data_set_default_int(settings, "bitrate", 128);

	for (size_t i = 0; i < COUNT_OF(codec_options); i++) {
		const AVOption *opt = find_codec_option(codec, codec_options[i].name);
		if (opt)
			obs_data_set_default_int(settings, opt->name, opt->default_val.i64);
	}
}

static obs_properties_t *enc_properties_for(const char *type, const char *alt)
{
	obs_properties_t *props = obs_properties_create();
	const AVCodec *codec = find_codec(type, alt, NULL);

	/* The bitrate row follows the one answer enc_create() gives to the same question: a lossless codec
	 * is handed bit_rate = 0 and FFmpeg derives the rate from the samples, so a row on its form would
	 * ask for a number the encoder throws away. */
	if (!codec || !codec_is_lossless(codec))
		obs_properties_add_int(props, "bitrate", obs_module_text("Bitrate"), 64, 1024, 32);

	for (size_t i = 0; i < COUNT_OF(codec_options); i++) {
		const AVOption *opt = find_codec_option(codec, codec_options[i].name);
		if (!opt)
			continue;

		add_codec_option_property(props, codec, &codec_options[i], opt);

		/* One census line per form build, at debug (silent in a normal log): "the codec said it has no
		 * such knob" and "the knob is there but the form dropped it" are different faults with
		 * different owners, and without this line the only way to tell them apart is to guess - which
		 * is exactly how a probe blind to described rows came to blame the plugin (AGENTS 3g, 8 rule 1). */
		obs_property_t *p = obs_properties_first(props);
		struct dstr names = {0};
		int built = 0;
		while (p) {
			dstr_catf(&names, "%s(%d) ", obs_property_name(p), (int)obs_property_get_type(p));
			built++;
			obs_property_next(&p);
		}
		blog(LOG_DEBUG, "[FFmpeg audio encoder] codec %s: form carries %d property(ies) [%s]", type, built,
		     names.array ? names.array : "");
		dstr_free(&names);
	}

	return props;
}

/* One pair per entry of the table below: the codec name reaches the two shared functions above as a
 * compile-time constant, which is what lets a property list that is built without an encoder instance
 * still be the codec's own answer (obs_encoder_info::get_properties is called with no instance for a
 * type-level request). */
#define DEFINE_CODEC_SETTINGS(fn_prefix, codec_name, codec_alt)                     \
	static void fn_prefix##_defaults(obs_data_t *settings)                      \
	{                                                                           \
		enc_defaults_for(settings, codec_name, codec_alt);                  \
	}                                                                           \
	static obs_properties_t *fn_prefix##_properties(void *unused)               \
	{                                                                           \
		UNUSED_PARAMETER(unused);                                           \
		return enc_properties_for(codec_name, codec_alt);                   \
	}

DEFINE_CODEC_SETTINGS(aac, "aac", NULL)
DEFINE_CODEC_SETTINGS(opus, "libopus", "opus")
DEFINE_CODEC_SETTINGS(pcm, "pcm_s16le", NULL)
DEFINE_CODEC_SETTINGS(pcm24, "pcm_s24le", NULL)
DEFINE_CODEC_SETTINGS(pcm32, "pcm_f32le", NULL)
DEFINE_CODEC_SETTINGS(alac, "alac", NULL)
DEFINE_CODEC_SETTINGS(flac, "flac", NULL)

static bool enc_extra_data(void *data, uint8_t **extra_data, size_t *size)
{
	struct enc_encoder *enc = data;

	*extra_data = enc->context->extradata;
	*size = enc->context->extradata_size;
	return true;
}

static void enc_audio_info(void *data, struct audio_convert_info *info)
{
	struct enc_encoder *enc = data;
	int channels;
	channels = enc->context->ch_layout.nb_channels;
	info->format = convert_ffmpeg_sample_format(enc->context->sample_fmt);
	info->samples_per_sec = (uint32_t)enc->context->sample_rate;
	if (channels != 7 && channels <= 8)
		info->speakers = (enum speaker_layout)(channels);
	else
		info->speakers = SPEAKERS_UNKNOWN;
}

static void enc_audio_info_float(void *data, struct audio_convert_info *info)
{
	enc_audio_info(data, info);
	info->allow_clipping = true;
}

static size_t enc_frame_size(void *data)
{
	struct enc_encoder *enc = data;
	return enc->frame_size;
}

struct obs_encoder_info aac_encoder_info = {
	.id = "ffmpeg_aac",
	.type = OBS_ENCODER_AUDIO,
	.codec = "aac",
	.get_name = aac_getname,
	.create = aac_create,
	.destroy = enc_destroy,
	.encode = enc_encode,
	.get_frame_size = enc_frame_size,
	.get_defaults = aac_defaults,
	.get_properties = aac_properties,
	.get_extra_data = enc_extra_data,
	.get_audio_info = enc_audio_info,
};

struct obs_encoder_info opus_encoder_info = {
	.id = "ffmpeg_opus",
	.type = OBS_ENCODER_AUDIO,
	.codec = "opus",
	.get_name = opus_getname,
	.create = opus_create,
	.destroy = enc_destroy,
	.encode = enc_encode,
	.get_frame_size = enc_frame_size,
	.get_defaults = opus_defaults,
	.get_properties = opus_properties,
	.get_extra_data = enc_extra_data,
	.get_audio_info = enc_audio_info,
};

struct obs_encoder_info pcm_encoder_info = {
	.id = "ffmpeg_pcm_s16le",
	.type = OBS_ENCODER_AUDIO,
	.codec = "pcm_s16le",
	.get_name = pcm_getname,
	.create = pcm_create,
	.destroy = enc_destroy,
	.encode = enc_encode,
	.get_frame_size = enc_frame_size,
	.get_defaults = pcm_defaults,
	.get_properties = pcm_properties,
	.get_extra_data = enc_extra_data,
	.get_audio_info = enc_audio_info,
};

struct obs_encoder_info pcm24_encoder_info = {
	.id = "ffmpeg_pcm_s24le",
	.type = OBS_ENCODER_AUDIO,
	.codec = "pcm_s24le",
	.get_name = pcm24_getname,
	.create = pcm24_create,
	.destroy = enc_destroy,
	.encode = enc_encode,
	.get_frame_size = enc_frame_size,
	.get_defaults = pcm24_defaults,
	.get_properties = pcm24_properties,
	.get_extra_data = enc_extra_data,
	.get_audio_info = enc_audio_info,
};

struct obs_encoder_info pcm32_encoder_info = {
	.id = "ffmpeg_pcm_f32le",
	.type = OBS_ENCODER_AUDIO,
	.codec = "pcm_f32le",
	.get_name = pcm32_getname,
	.create = pcm32_create,
	.destroy = enc_destroy,
	.encode = enc_encode,
	.get_frame_size = enc_frame_size,
	.get_defaults = pcm32_defaults,
	.get_properties = pcm32_properties,
	.get_extra_data = enc_extra_data,
	.get_audio_info = enc_audio_info_float,
};

struct obs_encoder_info alac_encoder_info = {
	.id = "ffmpeg_alac",
	.type = OBS_ENCODER_AUDIO,
	.codec = "alac",
	.get_name = alac_getname,
	.create = alac_create,
	.destroy = enc_destroy,
	.encode = enc_encode,
	.get_frame_size = enc_frame_size,
	.get_defaults = alac_defaults,
	.get_properties = alac_properties,
	.get_extra_data = enc_extra_data,
	.get_audio_info = enc_audio_info,
};

struct obs_encoder_info flac_encoder_info = {
	.id = "ffmpeg_flac",
	.type = OBS_ENCODER_AUDIO,
	.codec = "flac",
	.get_name = flac_getname,
	.create = flac_create,
	.destroy = enc_destroy,
	.encode = enc_encode,
	.get_frame_size = enc_frame_size,
	.get_defaults = flac_defaults,
	.get_properties = flac_properties,
	.get_extra_data = enc_extra_data,
	.get_audio_info = enc_audio_info,
};
