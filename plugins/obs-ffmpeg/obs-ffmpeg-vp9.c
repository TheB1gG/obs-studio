/******************************************************************************
    Copyright (C) 2026 by the obs-studio fork authors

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

/* libvpx VP9, offered as a software video encoder the way this fork offers obs-x265: one
 * Color Format dropdown entry per bitstream the encoder can actually produce - YUV 4:2:0,
 * 4:2:2 and 4:4:4 in 8/10/12-bit, plus planar identity-RGB (gbrp) in 8/10/12-bit - so a
 * definition can name "VP9 10-bit 4:4:4" and get exactly that, tagged consistently in the
 * bitstream and in every container.
 *
 * The capability set is FFmpeg 9.1's libvpxenc cfg_vp9_pix_fmt(): gbrp/gbrp10le/gbrp12le are
 * accepted directly (they force VPX_CS_SRGB - the identity matrix), and every offered YUV
 * layout maps to a VP9 profile (0: 420p 8b, 1: 422p/444p 8b, 2: 420p 10/12b, 3: 422p/444p
 * 10/12b). libvpx never reads AVCodecContext.profile; the profile follows the pixel format,
 * so what makes the bitstream an RGB one is context->colorspace = AVCOL_SPC_RGB (which
 * libvpxenc only honours on the 444 carriers - the gbrp formats imply it).
 *
 * Two things the shared base encoder does not do for libvpx, and this file is the owner of
 * both:
 *  - get_extra_data. FFmpeg 9.1's libvpxenc sets NO extradata (not even under
 *    AV_CODEC_FLAG_GLOBAL_HEADER - probe-verified against the shipped build) and emits raw,
 *    self-describing frames, but the fork's ffmpeg-mux parent demands a header packet per
 *    video track on the first packet, and its child blocks reading one before it writes
 *    anything: an encoder that answers false there parks the child forever (no file, no
 *    stop report - measured 2026-12-16). vp9_build_config_record below builds the 12-byte
 *    VPCodecConfiguration record from the encoder's own mix, the same content the eRTMP
 *    sequence header synthesises, and get_extra_data answers from it.
 *  - the shared ffmpeg_video_encode() never consumes the fork's keyframe request
 *    (obs_encoder_keyframe_requested), and a keyframe request from an output (the AGENTS
 *    9.16 join path, the RTMP reconnect, the replay buffer) must reach libvpx as
 *    vframe->pict_type = AV_PICTURE_TYPE_I. vp9_encode is the wrapper that does it before
 *    the frame is submitted. */

#include "obs-ffmpeg-video-encoders.h"

#define do_log(level, format, ...) \
	blog(level, "[VP9 encoder: '%s'] " format, obs_encoder_get_name(enc->ffve.encoder), ##__VA_ARGS__)

#define error(format, ...) do_log(LOG_ERROR, format, ##__VA_ARGS__)
#define warn(format, ...) do_log(LOG_WARNING, format, ##__VA_ARGS__)
#define info(format, ...) do_log(LOG_INFO, format, ##__VA_ARGS__)
#define debug(format, ...) do_log(LOG_DEBUG, format, ##__VA_ARGS__)

#define IVF_FILE_HEADER_SIZE 32
#define IVF_FRAME_HEADER_SIZE 12

/* The shared base encoder keeps these constants file-local; the encode wrapper here repeats
 * the base's stall detection, so the pair is spelled once more rather than reached into. */
#define VP9_SEC_TO_NSEC 1000000000LL
#define VP9_TIMEOUT_MAX_NSEC (5 * VP9_SEC_TO_NSEC)

struct vp9_encoder {
	struct ffmpeg_video_encoder ffve;

	/* What the user's color_format names (the dropdown word), and the planar format libvpx
	 * is actually fed: cfg_vp9_pix_fmt accepts no semi-planar carrier, so NV12/P010/P216
	 * canonicalise to I420/I010/I210 (the same mapping obs-ffmpeg-av1.c's video_info does
	 * for libaom, which is equally planar-only). */
	enum video_format color_format;
	enum video_format delivery_format;

	DARRAY(uint8_t) header;
};

static enum video_format vp9_delivery_format(enum video_format requested)
{
	switch (requested) {
	case VIDEO_FORMAT_NV12: /* 4:2:0 8-bit, semi-planar  -> yuv420p  */
		return VIDEO_FORMAT_I420;
	case VIDEO_FORMAT_P010: /* 4:2:0 10-bit, semi-planar -> yuv420p10le */
		return VIDEO_FORMAT_I010;
	case VIDEO_FORMAT_P216: /* 4:2:2 10-bit, semi-planar -> yuv422p10le */
		return VIDEO_FORMAT_I210;
	default:
		return requested;
	}
}

static const char *vp9_getname(void *unused)
{
	UNUSED_PARAMETER(unused);
	return "VP9 (libvpx)";
}

/* Mirrors obs-x265's color_format_from_name for the set libvpx accepts; the dropdown words
 * are libobs' shared color_format_entries values, so the two tables stay in step by name. */
static enum video_format color_format_from_name(const char *name)
{
	if (!name || !*name)
		return VIDEO_FORMAT_NONE;
	if (strcmp(name, "NV12") == 0)
		return VIDEO_FORMAT_NV12;
	else if (strcmp(name, "P010") == 0)
		return VIDEO_FORMAT_P010;
	else if (strcmp(name, "YUV420P12") == 0)
		return VIDEO_FORMAT_YUV420P12;
	else if (strcmp(name, "I422") == 0)
		return VIDEO_FORMAT_I422;
	else if (strcmp(name, "P216") == 0)
		return VIDEO_FORMAT_P216;
	else if (strcmp(name, "I210") == 0)
		return VIDEO_FORMAT_I210;
	else if (strcmp(name, "YUV422P12") == 0)
		return VIDEO_FORMAT_YUV422P12;
	else if (strcmp(name, "I444") == 0)
		return VIDEO_FORMAT_I444;
	else if (strcmp(name, "YUV444P10") == 0)
		return VIDEO_FORMAT_YUV444P10;
	else if (strcmp(name, "I412") == 0)
		return VIDEO_FORMAT_I412;
	else if (strcmp(name, "YUV444P12") == 0)
		return VIDEO_FORMAT_YUV444P12;
	else if (strcmp(name, "GBRP") == 0)
		return VIDEO_FORMAT_GBRP;
	else if (strcmp(name, "R10P") == 0)
		return VIDEO_FORMAT_R10P;
	else if (strcmp(name, "GBRP12") == 0)
		return VIDEO_FORMAT_GBRP12;
	/* The planar spellings a hand-written profile may carry (x265 accepts the same pair). */
	else if (strcmp(name, "I420") == 0)
		return VIDEO_FORMAT_NV12;
	else if (strcmp(name, "I010") == 0)
		return VIDEO_FORMAT_P010;

	return VIDEO_FORMAT_NONE;
}

static bool format_is_rgb_family(enum video_format format)
{
	return format == VIDEO_FORMAT_GBRP || format == VIDEO_FORMAT_R10P || format == VIDEO_FORMAT_GBRP12;
}

/* Same contract as obs-x265's read_color_settings: the settings decide the delivery, an
 * unset/legacy/unknown value falls back (to NV12 - VP9's profile-0 home), and an RGB carrier
 * forces sRGB + full range regardless of the user's picks, because raw RGB components have
 * no YUV matrix and no studio range to hide behind. */
static void read_color_settings(struct vp9_encoder *enc, obs_data_t *settings, enum video_format *format,
				enum video_colorspace *cs, enum video_range_type *range)
{
	const char *fmt_name = obs_data_get_string(settings, "color_format");
	enum video_colorspace cs_val = (enum video_colorspace)obs_data_get_int(settings, "color_space");
	enum video_range_type rg_val = (enum video_range_type)obs_data_get_int(settings, "color_range");

	if (!fmt_name || !*fmt_name || strcmp(fmt_name, "Default") == 0) {
		*format = VIDEO_FORMAT_NV12;
	} else {
		enum video_format f = color_format_from_name(fmt_name);
		if (f == VIDEO_FORMAT_NONE) {
			/* The sentence is a contract with the colour matrix (t82's refusal loop matches it):
			 * a format this parser does not know must be SPOKEN, never silently swallowed
			 * (AGENTS 9.14). */
			warn("color format '%s' is not a format name this build knows for libvpx-vp9; delivering NV12 instead",
			     fmt_name);
			f = VIDEO_FORMAT_NV12;
		}
		*format = f;
	}

	*cs = (cs_val == VIDEO_CS_DEFAULT) ? VIDEO_CS_709 : cs_val;
	*range = (rg_val == VIDEO_RANGE_DEFAULT) ? VIDEO_RANGE_PARTIAL : rg_val;

	if (format_is_rgb_family(*format)) {
		*cs = VIDEO_CS_SRGB;
		*range = VIDEO_RANGE_FULL;
	}

	enc->color_format = *format;
	enc->delivery_format = vp9_delivery_format(*format);
}

static void vp9_video_info(void *data, struct video_scale_info *info)
{
	struct vp9_encoder *enc = data;

	if (enc)
		info->format = enc->delivery_format;

	/* Every offered format is delivered as named - libvpx accepts all of them
	 * (cfg_vp9_pix_fmt), so there is nothing to normalise; the switch refuses a format
	 * that arrived by some other route rather than passing a pix_fmt libvpx would reject
	 * at avcodec_open2 with only an "Unsupported pixel format" line in the FFmpeg log. */
	switch (info->format) {
	case VIDEO_FORMAT_I420:
	case VIDEO_FORMAT_I010:
	case VIDEO_FORMAT_NV12:
	case VIDEO_FORMAT_P010:
	case VIDEO_FORMAT_YUV420P12:
	case VIDEO_FORMAT_I422:
	case VIDEO_FORMAT_P216:
	case VIDEO_FORMAT_I210:
	case VIDEO_FORMAT_YUV422P12:
	case VIDEO_FORMAT_I444:
	case VIDEO_FORMAT_YUV444P10:
	case VIDEO_FORMAT_I412:
	case VIDEO_FORMAT_YUV444P12:
	case VIDEO_FORMAT_GBRP:
	case VIDEO_FORMAT_R10P:
	case VIDEO_FORMAT_GBRP12:
		break;
	default:
		info->format = VIDEO_FORMAT_NV12;
		break;
	}
}

/* FFmpeg 9.1's libvpxenc emits raw, self-describing VP9 frames - no IVF frame headers
 * (the "DKIF"/IVF shape belongs to the ivf MUXER, not the encoder: verified against the
 * shipped build 2026-12-16, a direct avcodec_open2+encode probe reports extradata_size=0
 * and its packets start with the VP9 frame, not 12 bytes of pts/size), and it sets no
 * extradata even under AV_CODEC_FLAG_GLOBAL_HEADER. The CLI's own VP9 MKV carries NO
 * CodecPrivate element at all (byte search: 0x5E6A absent) - matroskaenc's vp9_superframe
 * filter needs none.
 *
 * That matters because the fork's ffmpeg-mux parent sends each track's header packet on the
 * FIRST video packet (obs-ffmpeg-mux.c's mux loop: send_headers -> send_video_headers ->
 * obs_encoder_get_extra_data), and the child blocks reading one header per video track
 * BEFORE it writes anything (ffmpeg-mux.c's ffmpeg_mux_get_extra_data -> safe_read). An
 * encoder that answers false there - which libvpx would, having no extradata - leaves the
 * child parked on that read forever: no file, no stop report, no log line (measured
 * 2026-12-16: exactly this, three attempts misread as a matroskaenc CodecPrivate failure).
 *
 * So get_extra_data answers from a record built here: the same 12-byte VPCodecConfiguration
 * the eRTMP sequence header uses (flv_build_vp9_seq_header in flv-mux.c synthesises it from
 * the mix; this file duplicates the small table rather than link across plugins, and both
 * derive from the same video_output_info, so one mix, one answer). It unblocks the child's
 * read, satisfies mp4-mux's vpcC, and the eRTMP path keeps synthesising its own as before. */
static void vp9_build_config_record(struct vp9_encoder *enc)
{
	video_t *video = obs_encoder_video(enc->ffve.encoder);
	const struct video_output_info *info = video ? video_output_get_info(video) : NULL;
	if (!info)
		return;

	int bit_depth = 8;
	int chroma; /* VPX_SUBSAMPLING_*: 0 = 4:2:0, 1 = 4:2:2, 2 = 4:4:4 */
	bool rgb_family = format_is_rgb_family(enc->delivery_format);

	switch (enc->delivery_format) {
	case VIDEO_FORMAT_I010:
	case VIDEO_FORMAT_P010:
	case VIDEO_FORMAT_I210:
	case VIDEO_FORMAT_P216:
	case VIDEO_FORMAT_YUV444P10:
		bit_depth = 10;
		break;
	case VIDEO_FORMAT_YUV420P12:
	case VIDEO_FORMAT_YUV422P12:
	case VIDEO_FORMAT_I412:
	case VIDEO_FORMAT_YUV444P12:
	case VIDEO_FORMAT_GBRP12:
		bit_depth = 12;
		break;
	default:
		bit_depth = 8;
		break;
	}

	switch (enc->delivery_format) {
	case VIDEO_FORMAT_I422:
	case VIDEO_FORMAT_I210:
	case VIDEO_FORMAT_P216:
	case VIDEO_FORMAT_YUV422P12:
		chroma = 1;
		break;
	case VIDEO_FORMAT_I444:
	case VIDEO_FORMAT_YUV444P10:
	case VIDEO_FORMAT_I412:
	case VIDEO_FORMAT_YUV444P12:
	case VIDEO_FORMAT_GBRP:
	case VIDEO_FORMAT_R10P:
	case VIDEO_FORMAT_GBRP12:
		chroma = 2;
		break;
	default:
		chroma = 0;
		break;
	}

	int profile;
	if (chroma == 0)
		profile = (bit_depth == 8) ? 0 : 2;
	else
		profile = (bit_depth == 8) ? 1 : 3;

	uint8_t pri, trc, spc;
	if (rgb_family) {
		/* The fork's RGB triple (mp4-mux-internal.h preferred_colour_values,
		 * flv-mux.c's rgb_family branch): unspecified/unspecified + identity matrix. */
		pri = 2;
		trc = 2;
		spc = 0;
	} else {
		switch (info->colorspace) {
		case VIDEO_CS_601:
			pri = 6;
			trc = 6;
			spc = 6;
			break;
		case VIDEO_CS_SRGB:
			pri = 1;
			trc = 13;
			spc = 1;
			break;
		case VIDEO_CS_2100_PQ:
			pri = 9;
			trc = 16;
			spc = 9;
			break;
		case VIDEO_CS_2100_HLG:
			pri = 9;
			trc = 18;
			spc = 9;
			break;
		default: /* 709 and DEFAULT both answer bt709, as the other writers do */
			pri = 1;
			trc = 1;
			spc = 1;
			break;
		}
	}

	int full_range = (rgb_family || info->range == VIDEO_RANGE_FULL) ? 1 : 0;

	uint8_t vpcc[12] = {0};
	vpcc[0] = 1; // version
	vpcc[4] = (uint8_t)profile;
	vpcc[5] = 0; // level: unknown, the same answer FFmpeg gives a stream it has not assessed
	vpcc[6] = (uint8_t)((bit_depth << 4) | (chroma << 1) | full_range);
	vpcc[7] = pri;
	vpcc[8] = trc;
	vpcc[9] = spc;

	da_erase(enc->header, enc->header.num);
	da_copy_array(enc->header, vpcc, sizeof(vpcc));
}

/* ffmpeg_video_encode's body with the additions libvpx needs, and the reason it cannot
 * simply delegate: the shared function assigns vframe->pts itself and never consumes the
 * fork's keyframe request (obs_encoder_keyframe_requested), so the forced-I decision has to
 * be placed between its frame copy and its avcodec_send_frame. libvpxenc reads
 * frame->pict_type == AV_PICTURE_TYPE_I as VPX_EFLAG_FORCE_KF; leaving it at NONE otherwise
 * keeps the encoder's own keyframe schedule (the AGENTS 9.16 keyframe grid) intact. The
 * plane copy keeps the shared function's min-linesize rule but derives each plane's height
 * from the pixel descriptor - the base encoder's copy scales every plane by the same shift,
 * which is exactly what a per-plane chroma shift must not be for the 4:2:0/4:2:2 carriers
 * this encoder offers. */
static void vp9_copy_frame(struct vp9_encoder *enc, const struct encoder_frame *frame)
{
	AVFrame *pic = enc->ffve.vframe;
	enum AVPixelFormat pix_fmt = enc->ffve.context->pix_fmt;
	const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(pix_fmt);
	int v_chroma_shift = desc ? desc->log2_chroma_h : 0;

	for (int plane = 0; plane < MAX_AV_PLANES; plane++) {
		if (!frame->data[plane])
			continue;
		int frame_rowsize = (int)frame->linesize[plane];
		int pic_rowsize = pic->linesize[plane];
		int bytes = frame_rowsize < pic_rowsize ? frame_rowsize : pic_rowsize;
		int plane_height = enc->ffve.height >> (plane ? v_chroma_shift : 0);
		for (int y = 0; y < plane_height; y++)
			memcpy(pic->data[plane] + (size_t)y * pic_rowsize,
			       frame->data[plane] + (size_t)y * frame_rowsize, (size_t)bytes);
	}
}

static bool vp9_encode(void *data, struct encoder_frame *frame, struct encoder_packet *packet, bool *received_packet)
{
	struct vp9_encoder *enc = data;
	AVPacket av_pkt = {0};
	const int64_t cur_ts = (int64_t)os_gettime_ns();
	const int64_t pause_offset = (int64_t)obs_encoder_get_pause_offset(enc->ffve.encoder);
	int ret;

	if (!enc->ffve.start_ts)
		enc->ffve.start_ts = cur_ts;

	vp9_copy_frame(enc, frame);
	enc->ffve.vframe->pts = frame->pts;

	/* The fork's keyframe contract (obs.h): an output raises a request with
	 * obs_encoder_request_keyframe and the plugin consumes it here, on the encode thread.
	 * A grouped encoder must NOT honour it - obs-x264/obs-x265 state the same rule, because
	 * a forced IDR off the grid desynchronises the shared keyframe grid the frame-sync view
	 * and the muxer alignment check key on (AGENTS 9.16) - and the request is consumed all
	 * the same so the waiter is not left pending. */
	enc->ffve.vframe->pict_type = AV_PICTURE_TYPE_NONE;
	if (obs_encoder_keyframe_requested(enc->ffve.encoder)) {
		if (obs_encoder_is_in_group(enc->ffve.encoder)) {
			info("keyframe request dropped: grouped encoder keeps its shared keyframe grid");
		} else {
			enc->ffve.vframe->pict_type = AV_PICTURE_TYPE_I;
			debug("keyframe request accepted (vframe pict_type forced to I)");
		}
	}

	ret = avcodec_send_frame(enc->ffve.context, enc->ffve.vframe);
	if (ret == 0)
		ret = avcodec_receive_packet(enc->ffve.context, &av_pkt);

	if (ret == AVERROR_EOF || ret == AVERROR(EAGAIN))
		ret = 0;
	if (ret < 0) {
		error("Error encoding: %s", av_err2str(ret));
		return false;
	}

	if (av_pkt.size) {
		/* Raw self-describing frames, verbatim - libvpxenc emits none of the IVF
		 * framing the ivf muxer adds; see the block comment above
		 * vp9_build_config_record. */
		da_copy_array(enc->ffve.buffer, av_pkt.data, av_pkt.size);

		packet->pts = av_pkt.pts;
		packet->dts = av_pkt.dts;
		packet->data = enc->ffve.buffer.array;
		packet->size = enc->ffve.buffer.num;
		packet->type = OBS_ENCODER_VIDEO;
		packet->keyframe = !!(av_pkt.flags & AV_PKT_FLAG_KEY);
		*received_packet = true;

		const int64_t recv_ts_nsec = (int64_t)util_mul_div64((uint64_t)av_pkt.pts, VP9_SEC_TO_NSEC,
								     (uint64_t)enc->ffve.context->time_base.den) +
					     enc->ffve.start_ts;
		if ((cur_ts - recv_ts_nsec - pause_offset) > VP9_TIMEOUT_MAX_NSEC) {
			struct dstr error_text = {0};
			dstr_copy(&error_text, obs_module_text("Encoder.Timeout"));
			dstr_replace(&error_text, "%1", enc->ffve.enc_name);
			dstr_replace(&error_text, "%2", "5");
			obs_encoder_set_last_error(enc->ffve.encoder, error_text.array);
			dstr_free(&error_text);
			error("Encoding queue duration surpassed 5 seconds, terminating encoder");
			av_packet_unref(&av_pkt);
			return false;
		}
	} else {
		*received_packet = false;
	}

	av_packet_unref(&av_pkt);
	return true;
}

static bool vp9_update(struct vp9_encoder *enc, obs_data_t *settings)
{
	const char *rc = obs_data_get_string(settings, "rate_control");
	int bitrate = (int)obs_data_get_int(settings, "bitrate");
	int crf = (int)obs_data_get_int(settings, "crf");
	int buf_size = (int)obs_data_get_int(settings, "buffer_size");
	int keyint_sec = (int)obs_data_get_int(settings, "keyint_sec");
	int cpu_used = (int)obs_data_get_int(settings, "cpu_used");
	int tile_columns = (int)obs_data_get_int(settings, "tile_columns");
	int loop_filter = (int)obs_data_get_int(settings, "loop_filter");
	int sharpness = (int)obs_data_get_int(settings, "sharpness");
	bool lossless = obs_data_get_bool(settings, "lossless");
	const char *tune = obs_data_get_string(settings, "tune");

	video_t *video = obs_encoder_video(enc->ffve.encoder);
	const struct video_output_info *voi = video_output_get_info(video);
	struct video_scale_info info;

	enum video_format format;
	enum video_colorspace cs;
	enum video_range_type range;
	read_color_settings(enc, settings, &format, &cs, &range);

	info.format = format;
	info.colorspace = cs;
	info.range = range;

	enc->ffve.context->thread_count = 0;

	vp9_video_info(enc, &info);

	/* libvpx's rate-control shapes: CBR is constrained-quality with a floor at the target,
 * VBR is a ceiling only, CRF is quality mode under a quantiser cap, and "Quality" is
 * plain best-effort (no bitrate at all). lossless overrides every one of them. */
	bool cbr = astrcmpi(rc, "CBR") == 0;
	bool crf_mode = astrcmpi(rc, "CRF") == 0;
	bool quality = astrcmpi(rc, "Quality") == 0 || lossless;

	if (cbr) {
		const int64_t rate = bitrate * INT64_C(1000);
		enc->ffve.context->rc_min_rate = rate;
		if (!buf_size)
			buf_size = bitrate;
	} else if (quality) {
		bitrate = 0;
		buf_size = 0;
	} else if (!buf_size) { /* VBR */
		buf_size = bitrate;
	}

	enc->ffve.context->rc_max_rate = (bitrate && !crf_mode) ? bitrate * INT64_C(1000) : 0;
	enc->ffve.context->rc_buffer_size = buf_size ? buf_size * INT64_C(1000) : 0;

	if (crf_mode)
		av_opt_set_int(enc->ffve.context->priv_data, "crf", crf, 0);
	if (lossless)
		av_opt_set_int(enc->ffve.context->priv_data, "lossless", 1, 0);

	av_opt_set_int(enc->ffve.context->priv_data, "cpu-used", cpu_used, 0);
	if (tile_columns >= 0)
		av_opt_set_int(enc->ffve.context->priv_data, "tile-columns", tile_columns, 0);
	av_opt_set_int(enc->ffve.context->priv_data, "loop-filter", loop_filter, 0);
	av_opt_set_int(enc->ffve.context->priv_data, "sharpness", sharpness, 0);
	if (tune && *tune)
		av_opt_set(enc->ffve.context->priv_data, "tune", tune, 0);
	/* The realtime deadline is the streaming shape (it bounds the encoder's own search);
 * a file encode can afford "good". */
	av_opt_set(enc->ffve.context->priv_data, "deadline", (cbr || !quality) ? "realtime" : "good", 0);

	/* The shared update derives pix_fmt from info->format and the colour fields from info;
 * its VIDEO_CS_SRGB row is exactly the AVCOL_SPC_RGB that makes libvpxenc answer
 * VPX_CS_SRGB (the identity matrix) - so the row, not a second guess, decides the
 * bitstream - and range FULL reaches AVCOL_RANGE_JPEG, the "Color range: Full" ffprobe
 * must read back. */
	const char *ffmpeg_opts = obs_data_get_string(settings, "ffmpeg_opts");
	ffmpeg_video_encoder_update(&enc->ffve, bitrate, keyint_sec, voi, &info, ffmpeg_opts);

	/* Belt against the base's own defaults for the RGB carriers: primaries/transfer stay
 * "unspecified", matching what the fork's container writers put in the colr box /
 * Colour element for the same encode (mp4-mux-internal.h preferred_colour_values:
 * pri=2, trc=2, spc=0, full) - bitstream and container must not disagree (AGENTS 9.20). */
	if (format_is_rgb_family(format)) {
		enc->ffve.context->colorspace = AVCOL_SPC_RGB;
		enc->ffve.context->color_range = AVCOL_RANGE_JPEG;
		enc->ffve.context->color_primaries = AVCOL_PRI_UNSPECIFIED;
		enc->ffve.context->color_trc = AVCOL_TRC_UNSPECIFIED;
	}

	info("settings:\n"
	     "\trate_control: %s\n"
	     "\tbitrate:      %d\n"
	     "\tcrf:          %d\n"
	     "\tkeyint_sec:   %d\n"
	     "\tcpu_used:     %d\n"
	     "\tlossless:     %d\n"
	     "\tcolor_format: %s\n"
	     "\tcolorspace:   %d range: %d\n"
	     "\twidth:        %d\n"
	     "\theight:       %d\n"
	     "\tFPS:          %g (%u/%u)\n",
	     rc, bitrate, crf, keyint_sec, cpu_used, (int)lossless, get_video_format_name(format), (int)cs, (int)range,
	     enc->ffve.context->width, enc->ffve.height, (double)voi->fps_num / voi->fps_den, voi->fps_num,
	     voi->fps_den);

	if (!ffmpeg_video_encoder_init_codec(&enc->ffve))
		return false;

	/* The config record get_extra_data answers with is built from the OPENED context and
	 * the mix (see its own block comment): the fork's ffmpeg-mux child parks on a
	 * per-track header read until this exists, and the eRTMP/mp4 writers read the same
	 * record from the same place. */
	vp9_build_config_record(enc);
	return true;
}

static void *vp9_create(obs_data_t *settings, obs_encoder_t *encoder)
{
	struct vp9_encoder *enc = bzalloc(sizeof(struct vp9_encoder));

	if (!ffmpeg_video_encoder_init(&enc->ffve, enc, encoder, "libvpx-vp9", NULL, "VP9 (libvpx)", NULL, NULL))
		goto fail;

	if (!vp9_update(enc, settings))
		goto fail;

	return enc;

fail:
	ffmpeg_video_encoder_free(&enc->ffve);
	da_free(enc->header);
	bfree(enc);
	return NULL;
}

static void vp9_destroy(void *data)
{
	struct vp9_encoder *enc = data;
	ffmpeg_video_encoder_free(&enc->ffve);
	da_free(enc->header);
	bfree(enc);
}

static bool vp9_get_extra_data(void *data, uint8_t **extra_data, size_t *size)
{
	struct vp9_encoder *enc = data;

	if (enc->header.num == 0)
		return false;

	*extra_data = enc->header.array;
	*size = enc->header.num;
	return true;
}

void vp9_defaults(obs_data_t *settings)
{
	obs_data_set_default_string(settings, "rate_control", "CBR");
	obs_data_set_default_int(settings, "bitrate", 2500);
	obs_data_set_default_int(settings, "crf", 32);
	obs_data_set_default_int(settings, "buffer_size", 0);
	obs_data_set_default_int(settings, "keyint_sec", 0);
	obs_data_set_default_int(settings, "cpu_used", 1);
	obs_data_set_default_int(settings, "tile_columns", -1);
	obs_data_set_default_int(settings, "loop_filter", 0);
	obs_data_set_default_int(settings, "sharpness", 0);
	obs_data_set_default_bool(settings, "lossless", false);
	obs_data_set_default_string(settings, "tune", "");
	obs_data_set_default_string(settings, "color_format", "NV12");
	/* color_space and color_range deliberately have NO registered default: a registered
	 * concrete value is a display as well as a value (AGENTS 9.20) - the form would stand
	 * on a colour nobody chose while the encode follows the video mode. */
}

static bool rate_control_modified(obs_properties_t *ppts, obs_property_t *p, obs_data_t *settings)
{
	const char *rc = obs_data_get_string(settings, "rate_control");
	bool crf_mode = astrcmpi(rc, "CRF") == 0;
	bool quality = astrcmpi(rc, "Quality") == 0;
	bool bitrate_mode = !crf_mode && !quality;

	/* The property local is set and passed, the way every sibling encoder's rate_control_modified does it
	 * (obs-x264.c, obs-x265.c, obs-ffmpeg-nvenc.c) - which is also what keeps this callback honest under the
	 * Ubuntu leg's -Wextra: gcc turns an unused parameter into an error there and MSVC never reports it
	 * (AGENTS 3a). Measured 2026-12-21 as the batch's only parity failure: obs-ffmpeg-vp9.c:630 died with
	 * `error: unused parameter 'p' [-Werror=unused-parameter]` while every Windows build and the whole gate
	 * suite were green, because only the Linux/macOS compilers see this. */
	p = obs_properties_get(ppts, "bitrate");
	obs_property_set_visible(p, bitrate_mode);
	p = obs_properties_get(ppts, "buffer_size");
	obs_property_set_visible(p, bitrate_mode);
	p = obs_properties_get(ppts, "crf");
	obs_property_set_visible(p, crf_mode);
	return true;
}

static obs_properties_t *vp9_properties(void *unused)
{
	UNUSED_PARAMETER(unused);

	obs_properties_t *props = obs_properties_create();
	obs_property_t *p;

	p = obs_properties_add_list(props, "rate_control", obs_module_text("RateControl"), OBS_COMBO_TYPE_LIST,
				    OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(p, "CBR", "CBR");
	obs_property_list_add_string(p, "VBR", "VBR");
	obs_property_list_add_string(p, "CRF", "CRF");
	obs_property_list_add_string(p, "Quality", "Quality");
	obs_property_set_modified_callback(p, rate_control_modified);

	p = obs_properties_add_int(props, "bitrate", obs_module_text("Bitrate"), 50, 1000000, 50);
	obs_property_int_set_suffix(p, " Kbps");
	p = obs_properties_add_int(props, "buffer_size", obs_module_text("BufferSize"), 0, 1000000, 50);
	obs_property_int_set_suffix(p, " Kbps");
	p = obs_properties_add_int(props, "crf", obs_module_text("NVENC.CQLevel"), 0, 63, 1);

	p = obs_properties_add_int(props, "keyint_sec", obs_module_text("KeyframeIntervalSec"), 0, 10, 1);
	obs_property_int_set_suffix(p, " s");

	p = obs_properties_add_int(props, "cpu_used", obs_module_text("Preset"), 0, 8, 1);
	obs_property_set_long_description(p, "libvpx cpu-used: 0 is the slowest and highest-quality setting, "
					     "8 the fastest. Values above 5 trade quality heavily for speed "
					     "and are intended for live capture.");

	p = obs_properties_add_int(props, "tile_columns", "Tile Columns (log2, -1 = auto)", -1, 6, 1);
	obs_properties_add_bool(props, "lossless", "Lossless");

	p = obs_properties_add_list(props, "tune", "Tune", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(p, "(None)", "");
	obs_property_list_add_string(p, "Psnr", "psnr");
	obs_property_list_add_string(p, "Songle (screen content)", "songle");
	obs_property_list_add_string(p, "Film", "film");

	obs_properties_add_int(props, "loop_filter", "Loop Filter Sharpness", -1, 63, 1);
	obs_properties_add_int(props, "sharpness", "Sharpness", 0, 7, 1);

	obs_properties_add_text(props, "ffmpeg_opts", obs_module_text("FFmpegOpts"), OBS_TEXT_DEFAULT);

	/* Color Format / Color Space / Color Range are provided by the shared libobs injection
	 * (see add_encoder_color_properties), filtered through vp9_is_color_format_supported. */

	return props;
}

/* Declares the set of color formats libvpx-vp9 supports so the shared libobs injection
 * (add_encoder_color_properties) offers exactly those in the Color Format dropdown - the
 * YUV carriers of cfg_vp9_pix_fmt plus the three identity-RGB planar carriers, the same
 * matrix obs-x265 offers its users. */
static bool vp9_is_color_format_supported(void *type_data, enum video_format format)
{
	UNUSED_PARAMETER(type_data);
	switch (format) {
	case VIDEO_FORMAT_NV12:      /* yuv420p    profile 0 */
	case VIDEO_FORMAT_P010:      /* yuv420p10le profile 2 */
	case VIDEO_FORMAT_YUV420P12: /* yuv420p12le profile 2 */
	case VIDEO_FORMAT_I422:      /* yuv422p    profile 1 */
	case VIDEO_FORMAT_P216:      /* yuv422p10le profile 3 */
	case VIDEO_FORMAT_I210:      /* yuv422p10le planar, profile 3 */
	case VIDEO_FORMAT_YUV422P12: /* yuv422p12le profile 3 */
	case VIDEO_FORMAT_I444:      /* yuv444p    profile 1 */
	case VIDEO_FORMAT_YUV444P10: /* yuv444p10le profile 3 */
	case VIDEO_FORMAT_I412:      /* libobs' 4:4:4 12-bit carrier, profile 3 */
	case VIDEO_FORMAT_YUV444P12: /* yuv444p12le profile 3 */
	case VIDEO_FORMAT_GBRP:      /* gbrp    - identity matrix, full range */
	case VIDEO_FORMAT_R10P:      /* gbrp10le - identity matrix, full range */
	case VIDEO_FORMAT_GBRP12:    /* gbrp12le - identity matrix, full range */
		return true;
	default:
		return false;
	}
}

struct obs_encoder_info vp9_encoder_info = {
	.id = "libvpx_vp9",
	.type = OBS_ENCODER_VIDEO,
	.codec = "vp9",
	.get_name = vp9_getname,
	.create = vp9_create,
	.destroy = vp9_destroy,
	.encode = vp9_encode,
	.get_defaults = vp9_defaults,
	.get_properties = vp9_properties,
	.get_extra_data = vp9_get_extra_data,
	.get_video_info = vp9_video_info,
	.is_color_format_supported = vp9_is_color_format_supported,
};
