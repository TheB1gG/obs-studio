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

#include <stdio.h>
#include <string.h>
#include <util/bmem.h>
#include <util/dstr.h>
#include <util/darray.h>
#include <util/platform.h>
#include <obs-module.h>
#include <opts-parser.h>
#include <abr-gov.h>

#ifndef _STDINT_H_INCLUDED
#define _STDINT_H_INCLUDED
#endif

#include <x264.h>

#define do_log_enc(level, encoder, format, ...) \
	blog(level, "[x264 encoder: '%s'] " format, obs_encoder_get_name(encoder), ##__VA_ARGS__)
#define do_log(level, format, ...) do_log_enc(level, obsx264->encoder, format, ##__VA_ARGS__)

#define warn(format, ...) do_log(LOG_WARNING, format, ##__VA_ARGS__)
#define warn_enc(encoder, format, ...) do_log_enc(LOG_WARNING, encoder, format, ##__VA_ARGS__)
#define err(format, ...) do_log(LOG_ERROR, format, ##__VA_ARGS__)
#define err_enc(encoder, format, ...) do_log_enc(LOG_ERROR, encoder, format, ##__VA_ARGS__)
#define info(format, ...) do_log(LOG_INFO, format, ##__VA_ARGS__)
#define debug(format, ...) do_log(LOG_DEBUG, format, ##__VA_ARGS__)

//#define ENABLE_VFR

/* ------------------------------------------------------------------------- */

/* One encoded access unit captured while flushing a context before re-opening it (see
 * obs_x264_flush_pending). Buffered so the in-flight frames can be re-emitted, in DTS
 * order, across subsequent encode calls instead of being dropped by encoder_close(). */
struct obs_x264_queued_pkt {
	uint8_t *data; /* owned copy of the concatenated NALs */
	size_t   size;
	int64_t  pts;
	int64_t  dts;
	bool     keyframe;
};

struct obs_x264 {
	obs_encoder_t *encoder;

	x264_param_t params;
	x264_t *context;

	/* Effective fps (num/den) the x264 context was last OPENED with. The rate
	 * control's per-frame bit budget is derived from this at open time and is NOT
	 * rebuilt by x264_encoder_reconfig, so a live FPS change requires re-opening the
	 * context. Tracked separately from params.i_fps (which update() may already have
	 * advanced via reconfig) so the re-init is detected regardless of whether the
	 * deferred update() runs before or after this check on the encode thread. */
	uint32_t inited_fps_num;
	uint32_t inited_fps_den;

	/* User's keyframe interval in seconds (0 = use the encoder default). Stored so a
	 * live FPS change can recompute i_keyint_max for the new rate without depending on
	 * whether a deferred update() has already rescaled it from the new fps. */
	int keyint_sec;

	/* ABR (Custom) runtime governor (active only for rate_control=ABRCustom, latched at open by
	 * x264_abr_prepare_open - see the governor section below). The whole control law, tick cadence and
	 * stream-session budget live in the shared abr-gov module; abr_state is the per-open latch of that
	 * state (cur_rate in bits/sec at the shared boundary) and survives stop/start via
	 * abr_gov_session_load/save. */
	bool    abr_active;
	int64_t abr_target_kbps; /* settings "bitrate" (kbps) - long-term target */
	int64_t abr_max_kbps;    /* settings "max_bitrate" (kbps) - governor ceiling */
	double  abr_deadband;    /* settings "deadband" as a fraction (0.005 = +/-0.5%) */
	abr_gov_state abr_state; /* session budget + current governed rate (bps) */

	DARRAY(uint8_t) packet_data;

	uint8_t *extra_data;
	uint8_t *sei;

	size_t extra_data_size;
	size_t sei_size;

	os_performance_token_t *performance_token;

	uint32_t roi_increment;
	float *quant_offsets;

	/* Color settings chosen by the user (Option 1). These drive both the
	 * x264 context parameters and get_video_info, so libobs delivers frames
	 * in exactly this format/space/range. Changes apply on next start. */
	enum video_format color_format;
	enum video_colorspace color_space;
	enum video_range_type color_range;

	/* The csp/bitdepth the x264 context is currently built for (from create).
	 * Used to detect settings changes in update() and keep live encode data
	 * consistent with what libobs delivers until a restart. */
	int active_csp;
	uint32_t active_bitdepth;

	/* R10I (RGB 10-bit): libobs delivers three planar u16 textures [G][B][R]
	 * (VIDEO_FORMAT_R10P), which x264 ingests directly as YUV444P | HIGH_DEPTH -
	 * no per-frame scratch/unpack is needed on this side. */

	/* 8-bit RGB (BGRA): libobs delivers packed GBRA; we de-interleave it into planar
	 * [G][B][R] u8 in the encode path and feed x264 as YUV 4:4:4 with an identity (GBR)
	 * matrix. The scratch is cached across frames, reallocated only on resolution change. */
	uint8_t *gbr_deinter;
	size_t gbr_deinter_size;

	/* Live resolution change (multitrack) support - mirrors nvenc/qsv. The size the
	 * x264 context was last opened with, plus the plane-0 stride of frames at that size
	 * (race guard: the mix rebind takes effect on the next tick). A resize is applied by
	 * re-opening the context immediately when it is detected: in-flight frames are flushed
	 * and re-emitted (see flush_queue) so no frame is dropped and DTS stays continuous.
	 * The re-open emits an off-grid IDR; a second re-open on the next shared keyframe
	 * boundary (align_pending) re-locks this track onto its siblings' keyframe grid. */
	uint32_t inited_width;
	uint32_t inited_height;
	uint32_t inited_ls0;
	int      resize_stall;

	/* In-flight frames captured by flushing the context at a live re-open (see
	 * obs_x264_flush_pending). Buffered so they can be re-emitted, in DTS order, across
	 * subsequent encode calls instead of being dropped by encoder_close() - which would
	 * leave a DTS gap and undecodable output at the resize point. */
	DARRAY(struct obs_x264_queued_pkt) flush_queue;

	/* Multitrack keyframe-grid realignment after a live resize. The resize re-open emits an
	 * off-grid IDR that re-anchors this track mid-GOP; to re-lock onto the siblings' shared
	 * keyframe pts grid we stage a second context re-open exactly on the next shared boundary.
	 * We target it by PTS (not frame counting, which proved fragile): last_keyframe_pts/gop_pts
	 * track the steady-state on-grid keyframe cadence, and target_pts is the next shared
	 * boundary to re-open on. x264 cannot reliably force an IDR mid-GOP, so the realignment
	 * re-opens (a freshly opened context always emits a real IDR as its first frame). */
	bool     align_pending;
	int64_t  target_pts;        /* next shared keyframe pts to re-open on (0 = not staged) */
	int64_t  last_keyframe_pts; /* most recent steady-state on-grid keyframe pts (-1 = none yet) */
	int64_t  gop_pts;           /* measured keyframe interval in pts units */

	/* x264's output DTS (pic_out.i_dts) is the encoder's own frame counter: it restarts from
	 * -delay in every freshly opened context, while the pts is the caller's (frame->pts, echoed
	 * back as pic_out.i_pts) and keeps running across re-opens. libobs derives each packet's
	 * wall-clock dts_usec from packet->dts, and the outputs treat that as a monotone timeline: the
	 * interleave gate in obs-output.c releases a packet of one type only while the opposing type's
	 * highest dts_usec is above it (both are running maxima), and the muxers compute durations from
	 * it. So a mid-session context re-open (a late consumer's keyframe request, a live resize, a
	 * live FPS change, the keyframe-grid realignment) drops the timeline of every output attached
	 * to this encoder by the elapsed session - the interleave gate then withholds the audio of every
	 * attached output until real time catches up, and the muxers reject the packets: a destination
	 * that delivers almost nothing, an ingest that closes a publisher it never read a publish
	 * command from, a recording that delivers 1 frame of 300.
	 *
	 * The grid to re-anchor on is the pts, which never jumps. dts_lag is this encoder's reordering
	 * lag (pts - dts) as measured in steady state, carried across a re-open: the DTS is pts - lag.
	 * In steady state that reproduces x264's own number exactly (lag is by definition pts - i_dts),
	 * so an encoder that never re-opens emits what it always emitted; only the frames a fresh
	 * context produces before it has caught up change, and they stop dragging the timeline back. */
	int64_t dts_lag;
};

/* Forward declarations */
static void obs_x264_flush_queue_free(struct obs_x264 *obsx264);

/* ------------------------------------------------------------------------- */

static enum video_format color_format_from_name(const char *name)
{
	if (!name || strcmp(name, "NV12") == 0)
		return VIDEO_FORMAT_NV12;
	else if (strcmp(name, "P010") == 0)
		return VIDEO_FORMAT_P010;
	else if (strcmp(name, "I422") == 0)
		return VIDEO_FORMAT_I422;
	else if (strcmp(name, "I444") == 0)
		return VIDEO_FORMAT_I444;
	else if (strcmp(name, "P216") == 0)
		return VIDEO_FORMAT_P216;
	else if (strcmp(name, "BGRA") == 0)
		return VIDEO_FORMAT_BGRA;
	else if (strcmp(name, "R10I") == 0)
		return VIDEO_FORMAT_R10L; /* RGB 10-bit: libobs delivers planar G/B/R u16 (R10P) */
	else if (strcmp(name, "R10P") == 0)
		return VIDEO_FORMAT_R10P; /* planar RGB 10-bit: delivered as [G][B][R] u16 planes directly */
	else if (strcmp(name, "I412") == 0)
		return VIDEO_FORMAT_I412; /* planar YUV 4:4:4 u16 (YUV444P12LE); x264 I444 + HIGH_DEPTH */
	else if (strcmp(name, "I420") == 0)
		return VIDEO_FORMAT_NV12; /* legacy: planar 4:2:0 collapses to the same NV12 stream */
	else if (strcmp(name, "I010") == 0)
		return VIDEO_FORMAT_P010; /* legacy: planar P010 collapses to the same P010 stream */

	return VIDEO_FORMAT_NONE; /* unrecognized value: create/update rejects it loudly instead of silently downgrading to NV12 */
}

/* Publishes the effective color settings on the encoder so consumers that inspect
 * the encoder (e.g. the mp4 muxer writing its nclx box) see exactly what x264
 * encodes instead of only the base video info. */
static void publish_preferred_settings(obs_encoder_t *encoder, enum video_format format, enum video_colorspace cs,
				       enum video_range_type range)
{
	obs_encoder_set_preferred_video_format(encoder, format);
	obs_encoder_set_preferred_color_space(encoder, cs);
	obs_encoder_set_preferred_range(encoder, range);
}

/* Reads the user's per-output color settings and resolves them into a concrete
 * format/space/range. Unset values (or legacy "(Default)" entries) fall back to
 * sensible defaults: NV12 for the format, Rec. 709 for the space, Partial (Limited)
 * for the range. */
static void read_color_settings(obs_data_t *settings, enum video_format *format, enum video_colorspace *cs,
				enum video_range_type *range)
{
	const char *fmt_name = obs_data_get_string(settings, "color_format");
	enum video_colorspace cs_val = (enum video_colorspace)obs_data_get_int(settings, "color_space");
	enum video_range_type rg_val = (enum video_range_type)obs_data_get_int(settings, "color_range");

	/* Color format: fall back to NV12 when unset / legacy "(Default)" / unrecognized. */
	if (!fmt_name || !*fmt_name || strcmp(fmt_name, "Default") == 0) {
		*format = VIDEO_FORMAT_NV12;
	} else {
		enum video_format f = color_format_from_name(fmt_name);
		*format = (f != VIDEO_FORMAT_NONE) ? f : VIDEO_FORMAT_NV12;
	}

	/* Color space: fall back to Rec. 709 when unset / legacy "(Default)". */
	*cs = (cs_val == VIDEO_CS_DEFAULT) ? VIDEO_CS_709 : cs_val;

	/* Range: fall back to Partial (Limited) when unset / legacy "(Default)". */
	*range = (rg_val == VIDEO_RANGE_DEFAULT) ? VIDEO_RANGE_PARTIAL : rg_val;

	/* Identity-RGB (BGRA): RGB screen content is full-range sRGB. A YUV colorspace or a
	 * limited range would be wrong for it, so force sRGB + full range regardless of the
	 * user's picks - matching NVENC/QSV's BGRA->GBRA override. */
	if (*format == VIDEO_FORMAT_BGRA) {
		*cs = VIDEO_CS_SRGB;
		*range = VIDEO_RANGE_FULL;
	}
}

static const char *obs_x264_getname(void *unused)
{
	UNUSED_PARAMETER(unused);
	return "x264";
}

static void clear_data(struct obs_x264 *obsx264)
{
	if (obsx264->context) {
		x264_encoder_close(obsx264->context);
		bfree(obsx264->sei);
		bfree(obsx264->extra_data);
		bfree(obsx264->quant_offsets);

		obsx264->context = NULL;
		obsx264->sei = NULL;
		obsx264->extra_data = NULL;
	}

	bfree(obsx264->gbr_deinter);
	obsx264->gbr_deinter = NULL;
	obsx264->gbr_deinter_size = 0;
	obs_x264_flush_queue_free(obsx264);
}

/* ------------------------------------------------------------------------- */
/* ABR (Custom) runtime governor                                              */
/* ------------------------------------------------------------------------- */
/* rate_control="ABRCustom" runs x264 as constant-ratefactor (CRF) with a     */
/* runtime-steered VBV ceiling, mirroring obs-x265's governed ABR: the CRF    */
/* field is the base quality point, and the shared abr-gov law steers         */
/* rc.i_vbv_max_bitrate/rc.i_vbv_buffer_size at runtime within [target,       */
/* max] so the stream's cumulative average converges toward the target        */
/* bitrate: complex content spends up to the ceiling, easy content stays low. */
/* Unlike x265 this needs no obs-deps patch: stock libx264 already re-derives */
/* its RC VBV/CRF state on a deferred x264_encoder_reconfig (see              */
/* x264_ratecontrol_init_reconfigurable) reading live from h->param.rc.       */

#define X264_ABR_DEADBAND_FRAC 0.005

/* Decide the session budget for this open (fresh or restored) and latch the per-context state.
 * Must run before update_settings() in create(), so the context opens at the correct governed
 * ceiling. No-op unless rate_control=ABRCustom with bitrate > 0 and max_bitrate > 0. */
static void x264_abr_prepare_open(struct obs_x264 *obsx264, obs_data_t *settings)
{
	obsx264->abr_active = false;

	const char *rc_str = obs_data_get_string(settings, "rate_control");
	int target = (int)obs_data_get_int(settings, "bitrate");
	int maxbr = (int)obs_data_get_int(settings, "max_bitrate");

	if (strcmp(rc_str, "ABRCustom") != 0 || target <= 0 || maxbr <= 0)
		return;

	if (maxbr < target)
		maxbr = target; /* a ceiling below the target gives no headroom; clamp it */

	/* The decision law, tick cadence and session persistence live in the shared abr-gov module.
	 * The governor works in bits/sec at the shared boundary; x264's settings/params are kbps, so
	 * convert here. Fresh sessions start at target (headroom is earned); a killed or briefly
	 * disconnected previous session restores its cumulative budget. */
	abr_gov_config cfg = abr_gov_default_config();
	abr_gov_session_load(obsx264->encoder, true, (int64_t)target * 1000, (int64_t)maxbr * 1000, &cfg,
	                     &obsx264->abr_state);

	info("x264 ABR governor: session budget ready, target %d kbps, ceiling %d kbps, governed rate -> %lld kbps",
	     target, maxbr, (long long)(obsx264->abr_state.cur_rate / 1000));

	obsx264->abr_target_kbps = target;
	obsx264->abr_max_kbps = maxbr;
	obsx264->abr_deadband = X264_ABR_DEADBAND_FRAC; /* fallback; update_settings latches the setting */
	obsx264->abr_active = true;
}

/* Write the session budget back to the shared registry (called from destroy()). */
static void x264_abr_save_session(struct obs_x264 *obsx264)
{
	if (!obsx264->abr_active || !obsx264->encoder)
		return;

	abr_gov_session_save(obsx264->encoder, true, &obsx264->abr_state);
}

/* Re-latch target/ceiling on a mid-stream settings update (the update() path). The budget
 * itself is never reset here: it is a whole-stream quantity. */
static void x264_abr_re_latch(struct obs_x264 *obsx264, int target_kbps, int max_kbps)
{
	if (!obsx264->abr_active)
		return;

	if (max_kbps < target_kbps)
		max_kbps = target_kbps;
	obsx264->abr_target_kbps = target_kbps;
	obsx264->abr_max_kbps = max_kbps;

	const abr_gov_config cfg = abr_gov_default_config();
	const int64_t floor_bps = (int64_t)((double)target_kbps * 1000.0 * cfg.overshoot_floor_frac);
	const int64_t ceiling_bps = (int64_t)max_kbps * 1000;
	if (obsx264->abr_state.cur_rate < floor_bps)
		obsx264->abr_state.cur_rate = floor_bps;
	if (obsx264->abr_state.cur_rate > ceiling_bps)
		obsx264->abr_state.cur_rate = ceiling_bps;
}

/* One governor tick: feed a coded packet and, if the cumulative average has drifted outside
 * the deadband, steer the governed VBV ceiling. Accumulation, cadence (0.5 s), the history gate and
 * the decision law all live in the shared abr-gov module; x264 only computes dt, converts kbps<->bps
 * at the boundary, and applies the result via a deferred x264_encoder_reconfig. */
static void x264_abr_tick(struct obs_x264 *obsx264, size_t packet_size)
{
	if (!obsx264->abr_active || !obsx264->context)
		return;

	double eff_fps = obs_encoder_get_effective_fps(obsx264->encoder);
	if (eff_fps <= 0.0)
		return;
	const double dt = 1.0 / eff_fps;

	const int64_t target_bps = obsx264->abr_target_kbps * 1000;
	const int64_t ceiling_bps = obsx264->abr_max_kbps * 1000;

	abr_gov_config cfg = abr_gov_default_config();
	cfg.deadband_frac = obsx264->abr_deadband;

	const int64_t old_rate_bps = obsx264->abr_state.cur_rate;
	double cum_avg_bps = 0.0;
	const bool changed =
		abr_gov_tick(&obsx264->abr_state, &cfg, target_bps, ceiling_bps, dt, (uint32_t)packet_size, &cum_avg_bps);

	if (cum_avg_bps > 0.0) {
		blog(LOG_DEBUG, "x264 ABR governor: cumulative avg %.0f kbps (target %lld, governed ceiling %lld, t=%.1fs)",
		     cum_avg_bps / 1000.0, (long long)obsx264->abr_target_kbps,
		     (long long)(obsx264->abr_state.cur_rate / 1000), obsx264->abr_state.total_time);
	}

	if (!changed)
		return;

	const int new_kbps = (int)(obsx264->abr_state.cur_rate / 1000);

	/* Apply: full copy of the current params with only the VBV ceiling/buffer changed. x264 flags a deferred RC
	 * reconfig that is applied at the next frame boundary, where x264_ratecontrol_init_reconfigurable re-derives its
	 * VBV/CRF state from these values while preserving the current buffer fill (stock libx264 already supports live
	 * CRF/VBV reconfig - no obs-deps patch needed, unlike x265). */
	x264_param_t newp = obsx264->params;
	newp.rc.i_vbv_max_bitrate = new_kbps;
	newp.rc.i_vbv_buffer_size = new_kbps;

	int ret = x264_encoder_reconfig(obsx264->context, &newp);
	if (ret != 0) {
		warn("x264 ABR governor: reconfig to %d kbps failed (%d), keeping %lld kbps", new_kbps, ret,
		     (long long)(old_rate_bps / 1000));
		obsx264->abr_state.cur_rate = old_rate_bps; /* codec kept the previous ceiling; retry next tick */
		return;
	}

	/* Keep the stored params in sync so a later user-triggered reconfig does not snap back to the open-time
	 * ceiling. The change is deferred and lands at the next frame boundary; if it has moved on again by then, the
	 * next tick resends. */
	obsx264->params.rc.i_vbv_max_bitrate = new_kbps;
	obsx264->params.rc.i_vbv_buffer_size = new_kbps;
}

static void obs_x264_destroy(void *data)
{
	struct obs_x264 *obsx264 = data;

	if (obsx264) {
		x264_abr_save_session(obsx264);
		os_end_high_performance(obsx264->performance_token);
		clear_data(obsx264);
		da_free(obsx264->packet_data);
		bfree(obsx264);
	}
}

static void obs_x264_defaults(obs_data_t *settings)
{
	obs_data_set_default_int(settings, "bitrate", 2500);
	/* Max bitrate (ABR only): VBV peak cap above the target bitrate. 0 = keep capping at the
	 * target bitrate (historical ABR behavior). */
	obs_data_set_default_int(settings, "max_bitrate", 0);
	/* Deadband / bitrate window (ABR Custom only): how far (in percent) the stream's cumulative
	 * average may drift from the target before the governor corrects it. Shown for ABR (Custom) by
	 * rate_control_modified; the tick uses it /100. */
	obs_data_set_default_double(settings, "deadband", X264_ABR_DEADBAND_FRAC * 100);
	/* QCompress (ABR only): quantizer curve compression, valid range 0.5-1.0; 0.6 is the
	 * encoder default. Shown for ABR by rate_control_modified. */
	obs_data_set_default_double(settings, "qcomp", 0.6);
	obs_data_set_default_bool(settings, "use_bufsize", false);
	obs_data_set_default_int(settings, "buffer_size", 2500);
	obs_data_set_default_int(settings, "keyint_sec", 0);
	obs_data_set_default_int(settings, "crf", 17);
#ifdef ENABLE_VFR
	obs_data_set_default_bool(settings, "vfr", false);
#endif
	obs_data_set_default_string(settings, "rate_control", "CRF");

	obs_data_set_default_string(settings, "preset", "veryfast");
	obs_data_set_default_string(settings, "profile", "");
	obs_data_set_default_string(settings, "tune", "");
	obs_data_set_default_string(settings, "x264opts", "");
	obs_data_set_default_bool(settings, "repeat_headers", false);

	/* Color settings (Option 1): per-output color format/space/range */
	obs_data_set_default_string(settings, "color_format", "NV12");
	obs_data_set_default_int(settings, "color_space", VIDEO_CS_709);
	obs_data_set_default_int(settings, "color_range", VIDEO_RANGE_PARTIAL);
}

static inline void add_strings(obs_property_t *list, const char *const *strings)
{
	while (*strings) {
		obs_property_list_add_string(list, *strings, *strings);
		strings++;
	}
}

#define TEXT_RATE_CONTROL obs_module_text("RateControl")
#define TEXT_BITRATE obs_module_text("Bitrate")
#define TEXT_MAX_BITRATE obs_module_text("MaxBitrate")
#define TEXT_QCOMP obs_module_text("QCompress")
#define TEXT_CUSTOM_BUF obs_module_text("CustomBufsize")
#define TEXT_BUF_SIZE obs_module_text("BufferSize")
#define TEXT_VFR obs_module_text("VFR")
#define TEXT_CRF obs_module_text("CRF")
#define TEXT_DEADBAND obs_module_text("Deadband")
#define TEXT_KEYINT_SEC obs_module_text("KeyframeIntervalSec")
#define TEXT_PRESET obs_module_text("CPUPreset")
#define TEXT_PROFILE obs_module_text("Profile")
#define TEXT_TUNE obs_module_text("Tune")
#define TEXT_NONE obs_module_text("None")
#define TEXT_X264_OPTS obs_module_text("EncoderOptions")
#define TEXT_COLOR_FORMAT obs_module_text("ColorFormat")
#define TEXT_COLOR_SPACE obs_module_text("ColorSpace")
#define TEXT_COLOR_RANGE obs_module_text("ColorRange")

static bool use_bufsize_modified(obs_properties_t *ppts, obs_property_t *p, obs_data_t *settings)
{
	bool use_bufsize = obs_data_get_bool(settings, "use_bufsize");
	const char *rc = obs_data_get_string(settings, "rate_control");
	bool rc_crf = astrcmpi(rc, "CRF") == 0;

	p = obs_properties_get(ppts, "buffer_size");
	obs_property_set_visible(p, use_bufsize && !rc_crf);
	return true;
}

static bool rate_control_modified(obs_properties_t *ppts, obs_property_t *p, obs_data_t *settings)
{
	const char *rc = obs_data_get_string(settings, "rate_control");
	bool use_bufsize = obs_data_get_bool(settings, "use_bufsize");
	bool abr = astrcmpi(rc, "CBR") == 0 || astrcmpi(rc, "ABR") == 0;
	bool rc_crf = astrcmpi(rc, "CRF") == 0;
	bool abrcustom = astrcmpi(rc, "ABRCustom") == 0;

	p = obs_properties_get(ppts, "crf");
	obs_property_set_visible(p, !abr); /* shown for CRF and ABR (Custom) - the quality base point */

	p = obs_properties_get(ppts, "bitrate");
	obs_property_set_visible(p, !rc_crf); /* target bitrate; hidden only for plain CRF */
	p = obs_properties_get(ppts, "max_bitrate");
	obs_property_set_visible(p, astrcmpi(rc, "ABR") == 0 || abrcustom);
	p = obs_properties_get(ppts, "qcomp");
	obs_property_set_visible(p, astrcmpi(rc, "ABR") == 0); /* classic ABR only */
	p = obs_properties_get(ppts, "use_bufsize");
	obs_property_set_visible(p, !rc_crf && !abrcustom); /* VBV is auto-managed by the governor */
	p = obs_properties_get(ppts, "buffer_size");
	obs_property_set_visible(p, !rc_crf && !abrcustom && use_bufsize);
	p = obs_properties_get(ppts, "deadband");
	obs_property_set_visible(p, abrcustom); /* governor tolerance, ABR (Custom) only */
	return true;
}

/* Declares which Color Format options x264 offers. H.264 is delivered as 8-bit YUV 4:2:0
 * (NV12); the shared libobs injection builds the dropdown from this. */
/* The formats x264 can encode (see obs_x264_format_to_csp / obs_x264_delivery_csp): YUV 4:2:0,
 * 4:2:2 and 4:4:4 in 8-bit and 10-bit, plus RGB. Offer exactly those; the shared injection builds
 * the dropdown from this set. */
static bool x264_is_color_format_supported(void *type_data, enum video_format format)
{
	UNUSED_PARAMETER(type_data);
	switch (format) {
	case VIDEO_FORMAT_NV12: /* YUV 4:2:0 8-bit */
	case VIDEO_FORMAT_P010: /* YUV 4:2:0 10-bit */
	case VIDEO_FORMAT_I422: /* YUV 4:2:2 8-bit */
	case VIDEO_FORMAT_P216: /* YUV 4:2:2 10-bit */
	case VIDEO_FORMAT_I444: /* YUV 4:4:4 8-bit */
	case VIDEO_FORMAT_I412: /* YUV 4:4:4 10-bit */
	case VIDEO_FORMAT_BGRA: /* RGB 8-bit */
	case VIDEO_FORMAT_R10P: /* RGB 10-bit (planar) */
		return true;
	default:
		return false;
	}
}

static obs_properties_t *obs_x264_props(void *unused)
{
	UNUSED_PARAMETER(unused);

	obs_properties_t *props = obs_properties_create();
	obs_property_t *list;
	obs_property_t *p;
	obs_property_t *headers;

	list = obs_properties_add_list(props, "rate_control", TEXT_RATE_CONTROL, OBS_COMBO_TYPE_LIST,
				       OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(list, "CBR", "CBR");
	obs_property_list_add_string(list, "ABR", "ABR");
	obs_property_list_add_string(list, "ABR (Custom)", "ABRCustom");
	obs_property_list_add_string(list, "VBR", "VBR");
	obs_property_list_add_string(list, "CRF", "CRF");

	obs_property_set_modified_callback(list, rate_control_modified);

	p = obs_properties_add_int(props, "bitrate", TEXT_BITRATE, 50, 10000000, 50);
	obs_property_int_set_suffix(p, " Kbps");

	/* Max bitrate (ABR only): VBV peak cap above the target bitrate; shown for ABR by
	 * rate_control_modified. 0 = keep capping at the target bitrate. */
	p = obs_properties_add_int(props, "max_bitrate", TEXT_MAX_BITRATE, 0, 10000000, 50);
	obs_property_int_set_suffix(p, " Kbps");
	obs_property_set_visible(p, false);

	/* Deadband / bitrate window (ABR Custom only): how far the cumulative average may drift from
	 * the target before the governor corrects it. Shown for ABR (Custom) by rate_control_modified.
	 * Stored as a percent; the tick uses it /100. */
	p = obs_properties_add_float_slider(props, "deadband", TEXT_DEADBAND, 0.1, 10.0, 0.1);
	obs_property_set_long_description(p,
			"Governor tolerance: how far (in percent) the stream's cumulative average bitrate may "
			"drift from the target before the governor pulls the ceiling down (above) or raises it "
			"(below). Smaller = tighter control and a whole-file average held closer to the target, "
			"at the cost of more frequent reconfigs; larger = looser, fewer adjustments.");
	obs_property_set_visible(p, false);

	/* QCompress (ABR only): quantizer curve compression; shown for ABR by rate_control_modified. */
	p = obs_properties_add_float_slider(props, "qcomp", TEXT_QCOMP, 0.5, 1.0, 0.05);
	obs_property_set_long_description(p,
					"The valid range is 0.5 to 1.0. The closer you get to 1.0, the more the encoder favors a constant "
					"quantization level. This can lead to greater bitrate variations between simple and complex scenes.");
	obs_property_set_visible(p, false);

	p = obs_properties_add_bool(props, "use_bufsize", TEXT_CUSTOM_BUF);
	obs_property_set_modified_callback(p, use_bufsize_modified);
	obs_properties_add_int(props, "buffer_size", TEXT_BUF_SIZE, 0, 10000000, 1);

	obs_properties_add_int(props, "crf", TEXT_CRF, 0, 51, 1);

	p = obs_properties_add_int(props, "keyint_sec", TEXT_KEYINT_SEC, 0, 20, 1);
	obs_property_int_set_suffix(p, " s");

	list = obs_properties_add_list(props, "preset", TEXT_PRESET, OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	add_strings(list, x264_preset_names);

	list = obs_properties_add_list(props, "profile", TEXT_PROFILE, OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(list, TEXT_NONE, "");
	obs_property_list_add_string(list, "baseline", "baseline");
	obs_property_list_add_string(list, "main", "main");
	obs_property_list_add_string(list, "high", "high");

	list = obs_properties_add_list(props, "tune", TEXT_TUNE, OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(list, TEXT_NONE, "");
	add_strings(list, x264_tune_names);

#ifdef ENABLE_VFR
	obs_properties_add_bool(props, "vfr", TEXT_VFR);
#endif

	/* Color format / space / range are provided by the shared libobs injection (see
	 * add_encoder_color_properties in obs-encoder.c); x264 declares its allowed formats via
	 * is_color_format_supported. */

	obs_properties_add_text(props, "x264opts", TEXT_X264_OPTS, OBS_TEXT_DEFAULT);

	headers = obs_properties_add_bool(props, "repeat_headers", "repeat_headers");
	obs_property_set_visible(headers, false);

	return props;
}

static const char *validate(struct obs_x264 *obsx264, const char *val, const char *name, const char *const *list)
{
	if (!val || !*val)
		return val;

	while (*list) {
		if (strcmp(val, *list) == 0)
			return val;

		list++;
	}

	warn("Invalid %s: %s", name, val);
	return NULL;
}

static void override_base_param(struct obs_x264 *obsx264, struct obs_option option, char **preset, char **profile,
				char **tune)
{
	const char *name = option.name;
	const char *val = option.value;
	if (astrcmpi(name, "preset") == 0) {
		const char *valid_name = validate(obsx264, val, "preset", x264_preset_names);
		if (valid_name) {
			bfree(*preset);
			*preset = bstrdup(val);

		} else if (astrcmpi(name, "profile") == 0) {
			const char *valid_name = validate(obsx264, val, "profile", x264_profile_names);
			if (valid_name) {
				bfree(*profile);
				*profile = bstrdup(val);

			} else if (astrcmpi(name, "tune") == 0) {
				const char *valid_name = validate(obsx264, val, "tune", x264_tune_names);
				if (valid_name) {
					bfree(*tune);
					*tune = bstrdup(val);
				}
			}
		}
	}
}

static inline void override_base_params(struct obs_x264 *obsx264, const struct obs_options *options, char **preset,
					char **profile, char **tune)
{
	for (size_t i = 0; i < options->count; ++i)
		override_base_param(obsx264, options->options[i], preset, profile, tune);
}

#define OPENCL_ALIAS "opencl_is_experimental_and_potentially_unstable"

static inline void set_param(struct obs_x264 *obsx264, struct obs_option option)
{
	const char *name = option.name;
	const char *val = option.value;
	if (strcmp(name, "preset") != 0 && strcmp(name, "profile") != 0 && strcmp(name, "tune") != 0 &&
	    strcmp(name, "fps") != 0 && strcmp(name, "force-cfr") != 0 && strcmp(name, "width") != 0 &&
	    strcmp(name, "height") != 0 && strcmp(name, "opencl") != 0 && strcmp(name, "stats") != 0 &&
	    strcmp(name, "qpfile") != 0 && strcmp(name, "pass") != 0) {
		if (strcmp(option.name, OPENCL_ALIAS) == 0)
			name = "opencl";
		if (x264_param_parse(&obsx264->params, name, val) != 0)
			warn("x264 param: %s=%s failed", name, val);
	}
}

static inline void apply_x264_profile(struct obs_x264 *obsx264, const char *profile)
{
	if (!obsx264->context && profile && *profile) {
		int ret = x264_param_apply_profile(&obsx264->params, profile);
		if (ret != 0)
			warn("Failed to set x264 profile '%s'", profile);
	}
}

static inline const char *validate_preset(struct obs_x264 *obsx264, const char *preset)
{
	const char *new_preset = validate(obsx264, preset, "preset", x264_preset_names);
	return new_preset ? new_preset : "veryfast";
}

static bool reset_x264_params(struct obs_x264 *obsx264, const char *preset, const char *tune)
{
	int ret = x264_param_default_preset(&obsx264->params, validate_preset(obsx264, preset),
					    validate(obsx264, tune, "tune", x264_tune_names));
	return ret == 0;
}

static void log_x264(void *param, int level, const char *format, va_list args)
{
	static const int level_map[] = {
		LOG_ERROR,
		LOG_WARNING,
		LOG_INFO,
		LOG_DEBUG,
	};

	UNUSED_PARAMETER(param);
	if (level < X264_LOG_ERROR)
		level = X264_LOG_ERROR;
	else if (level > X264_LOG_DEBUG)
		level = X264_LOG_DEBUG;

	blogva(level_map[level], format, args);
}

static inline int get_x264_cs_val(const char *const name, const char *const names[])
{
	int idx = 0;
	do {
		if (strcmp(names[idx], name) == 0)
			return idx;
	} while (!!names[++idx]);

	return 0;
}

static void obs_x264_video_info(void *data, struct video_scale_info *info);

enum rate_control { RATE_CONTROL_CBR, RATE_CONTROL_VBR, RATE_CONTROL_ABR, RATE_CONTROL_CRF };

/* Maps the user's chosen color format to the x264 csp + bitdepth.
 * Returns false for formats x264 cannot encode (e.g. Y410/P416). */
static bool obs_x264_format_to_csp(enum video_format format, int *csp, uint32_t *bitdepth)
{
	switch (format) {
	case VIDEO_FORMAT_NV12:
		*csp = X264_CSP_NV12;
		*bitdepth = 8;
		break;
	case VIDEO_FORMAT_P010:
		*csp = X264_CSP_NV12; /* x264 uses NV12 csp with i_bitdepth=10 for P010 */
		*bitdepth = 10;
		break;
	case VIDEO_FORMAT_I422:
		*csp = X264_CSP_I422; /* planar Y/U/V 8-bit 4:2:2, delivered as I422 */
		*bitdepth = 8;
		break;
	case VIDEO_FORMAT_I444:
		*csp = X264_CSP_I444;
		*bitdepth = 8;
		break;
	case VIDEO_FORMAT_I412:
		*csp = X264_CSP_I444; /* planar Y/U/V u16 (YUV444P12LE container); HIGH_DEPTH via i_bitdepth */
		*bitdepth = 10;
		break;
	case VIDEO_FORMAT_R10P:
		*csp = X264_CSP_I444; /* planar G/B/R u16 (R10p delivery); HIGH_DEPTH via i_bitdepth */
		*bitdepth = 10;
		break;
	case VIDEO_FORMAT_P216:
		*csp = X264_CSP_NV16; /* x264 uses NV16 csp with i_bitdepth=10 for P216 */
		*bitdepth = 10;
		break;
	case VIDEO_FORMAT_BGRA:
		*csp = X264_CSP_BGRA;
		*bitdepth = 8;
		break;
	default:
		return false; /* Y410, P416, etc. are not supported by x264 */
	}
	return true;
}

/* Maps the user's chosen color format to (a) the libobs delivery format and
 * (b) the x264 csp/bitdepth. The packed 10-bit formats are delivered in their
 * PLANAR equivalents - P010 as YUV420P10LE (I010), P216 as YUV422P10LE (I210) -
 * NOT interleaved: libobs's ffmpeg build writes/reads the P010LE path in a
 * non-standard cv8x256 fixed-point convention that corrupts 8-bit chroma, so x264
 * would receive invalid values. Planar delivery carries proper [0..1023] values and
 * x264 interleaves U/V itself during its frame copy (I420 + HIGH_DEPTH) - the same
 * input layout ffmpeg's own libx264 wrapper uses for yuv420p10. Formats x264 can encode
 * directly from planar delivery (NV12, I444, and I412 = YUV444P12LE) pass through
 * unchanged - the plugin does no conversion; x264 ingests libobs's planes as-is. */
static bool obs_x264_delivery_csp(enum video_format fmt, enum video_format *delivery,
		int *csp, uint32_t *bitdepth)
{
	switch (fmt) {
	case VIDEO_FORMAT_P010:
		*delivery = VIDEO_FORMAT_I010;
		*csp = X264_CSP_I420; /* planar Y/U/V, interleaved internally by x264 */
		*bitdepth = 10;
		return true;
	case VIDEO_FORMAT_P216:
		*delivery = VIDEO_FORMAT_I210;
		*csp = X264_CSP_I422; /* planar Y/U/V 4:2:2, interleaved internally by x264 */
		*bitdepth = 10;
		return true;
	case VIDEO_FORMAT_R10L:
		/* R10I (RGB 10-bit): libobs delivers three full-resolution planar u16 textures
		 * [G][B][R] as the R10P format. x264 ingests them as YUV444P | HIGH_DEPTH with
		 * G→plane[0], B→plane[1], R→plane[2] — the same values/planes the old packed
		 * X2BGR10LE path produced, minus the per-frame CPU unpack. */
		*delivery = VIDEO_FORMAT_R10P;
		*csp = X264_CSP_I444;
		*bitdepth = 10;
		return true;
	case VIDEO_FORMAT_R10P:
		/* R10p (planar RGB 10-bit): libobs delivers the three full-resolution planar u16
		 * textures [G][B][R] as-is; x264 ingests them directly. */
		*delivery = VIDEO_FORMAT_R10P;
		*csp = X264_CSP_I444;
		*bitdepth = 10;
		return true;
	case VIDEO_FORMAT_BGRA:
		/* 8-bit RGB: libobs delivers packed BGRA on the CPU path (GBRA is only produced on
		 * the GPU-texture path used by NVENC/QSV, not for software encoders). We de-interleave
		 * it to planar G/B/R in the encode path (init_pic_data), fed as YUV 4:4:4 with an
		 * identity (GBR) matrix - the OBS-documented identity-RGB path. */
		*delivery = VIDEO_FORMAT_BGRA;
		*csp = X264_CSP_I444;
		*bitdepth = 8;
		return true;
	default:
		if (!obs_x264_format_to_csp(fmt, csp, bitdepth))
			return false;
		*delivery = fmt;
		return true;
	}
}

static void update_params(struct obs_x264 *obsx264, obs_data_t *settings, const struct obs_options *options,
			  bool update)
{
	video_t *video = obs_encoder_video(obsx264->encoder);
	const struct video_output_info *voi = video_output_get_info(video);
	struct video_scale_info info;

	/* The user's chosen color settings drive the x264 params. libobs will
	 * deliver frames in exactly this format/space/range (see get_video_info). */
	info.format = obsx264->color_format;
	info.colorspace = obsx264->color_space;
	info.range = obsx264->color_range;

	obs_x264_video_info(obsx264, &info);

	const char *rate_control = obs_data_get_string(settings, "rate_control");

	int bitrate = (int)obs_data_get_int(settings, "bitrate");
	int max_bitrate = (int)obs_data_get_int(settings, "max_bitrate");
	int buffer_size = (int)obs_data_get_int(settings, "buffer_size");
	int keyint_sec = (int)obs_data_get_int(settings, "keyint_sec");
	obsx264->keyint_sec = keyint_sec;
	int crf = (int)obs_data_get_int(settings, "crf");
	int width = (int)obs_encoder_get_width(obsx264->encoder);
	int height = (int)obs_encoder_get_height(obsx264->encoder);
	int bf = (int)obs_data_get_int(settings, "bf");
	bool use_bufsize = obs_data_get_bool(settings, "use_bufsize");
	bool cbr_override = obs_data_get_bool(settings, "cbr");
	enum rate_control rc;

#ifdef ENABLE_VFR
	bool vfr = obs_data_get_bool(settings, "vfr");
#endif

	/* XXX: "cbr" setting has been deprecated */
	if (cbr_override) {
		warn("\"cbr\" setting has been deprecated for all encoders!  "
		     "Please set \"rate_control\" to \"CBR\" instead.  "
		     "Forcing CBR mode.  "
		     "(Note to all: this is why you shouldn't use strings for "
		     "common settings)");
		rate_control = "CBR";
	}

	if (astrcmpi(rate_control, "ABR") == 0) {
		rc = RATE_CONTROL_ABR;
		crf = 0;

	} else if (astrcmpi(rate_control, "VBR") == 0) {
		rc = RATE_CONTROL_VBR;

	} else if (astrcmpi(rate_control, "CRF") == 0) {
		rc = RATE_CONTROL_CRF;
		bitrate = 0;
		buffer_size = 0;

	} else if (astrcmpi(rate_control, "ABRCustom") == 0) {
		/* ABR (Custom): CRF base with a runtime-governed VBV ceiling. crf is the quality point;
		 * bitrate is the long-term target and max_bitrate the governor ceiling. */
		rc = RATE_CONTROL_CRF;

	} else { /* CBR */
		rc = RATE_CONTROL_CBR;
		crf = 0;
	}

	if (keyint_sec)
		obsx264->params.i_keyint_max = keyint_sec * voi->fps_num / voi->fps_den;

	/* ABR (Custom): when the governor is active (latched at open by x264_abr_prepare_open), the VBV
	 * ceiling/buffer are set from the governed rate and re-latched here on mid-stream updates; they must
	 * not be re-derived from settings. Without it, an explicit max bitrate raises the fixed VBV peak cap
	 * above the target (classic ABR); 0 keeps capping at the target. Other modes are unaffected. */
	if (rc == RATE_CONTROL_CRF && astrcmpi(rate_control, "ABRCustom") == 0 && obsx264->abr_active) {
		x264_abr_re_latch(obsx264, bitrate, max_bitrate);
		double deadband = obs_data_get_double(settings, "deadband");
		if (deadband < 0.1)
			deadband = 0.1; /* avoid a zero band that would reconfig on every tick */
		else if (deadband > 10.0)
			deadband = 10.0;
		obsx264->abr_deadband = deadband / 100.0;
		obsx264->params.rc.i_vbv_max_bitrate = (int)(obsx264->abr_state.cur_rate / 1000);
		obsx264->params.rc.i_vbv_buffer_size = (int)(obsx264->abr_state.cur_rate / 1000);
	} else {
		int vbv_max = (rc == RATE_CONTROL_ABR && max_bitrate > 0) ? max_bitrate : bitrate;

		if (!use_bufsize)
			buffer_size = vbv_max;

		obsx264->params.rc.i_vbv_max_bitrate = vbv_max;
		obsx264->params.rc.i_vbv_buffer_size = buffer_size;
	}

#ifdef ENABLE_VFR
	obsx264->params.b_vfr_input = vfr;
#else
	obsx264->params.b_vfr_input = false;
#endif
	obsx264->params.rc.i_bitrate = bitrate;
	/* QCompress: quantizer curve compression for ABR (ignored by the other rate-control modes). */
	obsx264->params.rc.f_qcompress = (float)obs_data_get_double(settings, "qcomp");
	obsx264->params.i_width = width;
	obsx264->params.i_height = height;
	obsx264->params.i_fps_num = voi->fps_num;
	obsx264->params.i_fps_den = voi->fps_den;
	obsx264->params.i_timebase_num = voi->fps_den;
	obsx264->params.i_timebase_den = voi->fps_num;
	obsx264->params.pf_log = log_x264;
	obsx264->params.p_log_private = obsx264;
	obsx264->params.i_log_level = X264_LOG_WARNING;

	if (obs_data_has_user_value(settings, "bf"))
		obsx264->params.i_bframe = bf;

	static const char *const smpte170m = "smpte170m";
	static const char *const bt709 = "bt709";
	const char *colorprim = bt709;
	const char *transfer = bt709;
	const char *colmatrix = bt709;
	switch (info.colorspace) {
	case VIDEO_CS_DEFAULT:
	case VIDEO_CS_709:
		colorprim = bt709;
		transfer = bt709;
		colmatrix = bt709;
		break;
	case VIDEO_CS_601:
		colorprim = smpte170m;
		transfer = smpte170m;
		colmatrix = smpte170m;
		break;
	case VIDEO_CS_SRGB:
		colorprim = bt709;
		transfer = "iec61966-2-1";
		colmatrix = bt709;
		break;
	default:
		break;
	}

	/* BGRA and R10I are stored by x264 as raw RGB components (G/B/R in the Y/Cb/Cr slots,
	 * alpha discarded for BGRA) with no YUV conversion. The only valid VUI for that data
	 * is identity (GBR) colormatrix + full range: a bt.709 matrix or limited
	 * range would be wrong for it. Force both regardless of the user's picks. */
	if (obsx264->color_format == VIDEO_FORMAT_BGRA || info.format == VIDEO_FORMAT_R10L ||
	    info.format == VIDEO_FORMAT_R10P) {
		colmatrix =
			"GBR"; /* SPS col_matrix_coef 0, identity matrix (x264_colmatrix_names[0]): R=plane[2], G=plane[0](luma slot), B=plane[1] */
	}

	obsx264->params.vui.i_sar_height = 1;
	obsx264->params.vui.i_sar_width = 1;
	bool is_rgb_family = (obsx264->color_format == VIDEO_FORMAT_BGRA) || (info.format == VIDEO_FORMAT_R10L) ||
		              (info.format == VIDEO_FORMAT_R10P);
	obsx264->params.vui.b_fullrange = is_rgb_family || info.range == VIDEO_RANGE_FULL;
	if (is_rgb_family) {
		/* Identity-RGB: leave primaries/transfer unspecified and use the identity matrix, so
		 * the stream reads as raw RGB with no YUV transform and no BT.709/sRGB tags. */
		obsx264->params.vui.i_colorprim = 2; /* unspecified */
		obsx264->params.vui.i_transfer = 2;  /* unspecified */
	} else {
		obsx264->params.vui.i_colorprim = get_x264_cs_val(colorprim, x264_colorprim_names);
		obsx264->params.vui.i_transfer = get_x264_cs_val(transfer, x264_transfer_names);
	}
	obsx264->params.vui.i_colmatrix = get_x264_cs_val(colmatrix, x264_colmatrix_names);

	/* use the new filler method for CBR to allow real-time adjusting of
	 * the bitrate */
	if (rc == RATE_CONTROL_CBR || rc == RATE_CONTROL_ABR) {
		obsx264->params.rc.i_rc_method = X264_RC_ABR;

		if (rc == RATE_CONTROL_CBR) {
#if X264_BUILD >= 139
			obsx264->params.rc.b_filler = true;
#else
			obsx264->params.i_nal_hrd = X264_NAL_HRD_CBR;
#endif
		}
	} else {
		obsx264->params.rc.i_rc_method = X264_RC_CRF;
		obsx264->params.rc.f_rf_constant = (float)crf;
	}

	/* Derive x264 csp/bitdepth from the user's chosen color format */
	enum video_format delivery_fmt;
	int csp;
	uint32_t bitdepth;
	if (!obs_x264_delivery_csp(obsx264->color_format, &delivery_fmt, &csp, &bitdepth)) {
		err("internal error: unsupported color format (%d) reached param setup", (int)obsx264->color_format);
		return;
	}
	/* x264 consumes csp/bitdepth; libobs delivers delivery_fmt (P010 -> planar I010). */
	obsx264->params.i_csp = csp;
	obsx264->params.i_bitdepth = bitdepth;

	for (size_t i = 0; i < options->ignored_word_count; ++i)
		warn("ignoring invalid x264 option: %s", options->ignored_words[i]);
	for (size_t i = 0; i < options->count; ++i)
		set_param(obsx264, options->options[i]);

	if (!update) {
		info("settings:\n"
		     "\trate_control: %s\n"
		     "\tbitrate:      %d\n"
		     "\tmax bitrate:  %d\n"
		     "\tbuffer size:  %d\n"
		     "\tcrf:          %d\n"
		     "\tFPS:          %g (%u/%u)\n"
		     "\twidth:        %d\n"
		     "\theight:       %d\n"
		     "\tkeyint:       %d\n"
		     "\tcolor format: %d\n"
		     "\tbit depth:    %u\n",
		     rate_control, bitrate, obsx264->params.rc.i_vbv_max_bitrate, obsx264->params.rc.i_vbv_buffer_size,
		     (int)obsx264->params.rc.f_rf_constant, obs_encoder_get_effective_fps(obsx264->encoder),
		     obs_encoder_get_fps_num(obsx264->encoder), obs_encoder_get_fps_den(obsx264->encoder) * obs_encoder_get_frame_rate_divisor(obsx264->encoder), width, height,
		     obsx264->params.i_keyint_max, (int)obsx264->color_format, bitdepth);
	}
}

static void log_custom_options(struct obs_x264 *obsx264, const struct obs_options *options)
{
	if (options->count == 0) {
		return;
	}
	size_t settings_string_length = 0;
	for (size_t i = 0; i < options->count; ++i)
		settings_string_length += strlen(options->options[i].name) + strlen(options->options[i].value) + 5;
	size_t buffer_size = settings_string_length + 1;
	char *settings_string = bmalloc(settings_string_length + 1);
	char *p = settings_string;
	size_t remaining_buffer_size = buffer_size;
	for (size_t i = 0; i < options->count; ++i) {
		int chars_written = snprintf(p, remaining_buffer_size, "\n\t%s = %s", options->options[i].name,
					     options->options[i].value);
		assert(chars_written >= 0);
		assert((size_t)chars_written <= remaining_buffer_size);
		p += chars_written;
		remaining_buffer_size -= chars_written;
	}
	assert(remaining_buffer_size == 1);
	assert(*p == '\0');
	info("custom settings: %s", settings_string);
	bfree(settings_string);
}

static bool update_settings(struct obs_x264 *obsx264, obs_data_t *settings, bool update)
{
	char *preset = bstrdup(obs_data_get_string(settings, "preset"));
	char *profile = bstrdup(obs_data_get_string(settings, "profile"));
	char *tune = bstrdup(obs_data_get_string(settings, "tune"));
	struct obs_options options = obs_parse_options(obs_data_get_string(settings, "x264opts"));
	bool repeat_headers = obs_data_get_bool(settings, "repeat_headers");

	bool success = true;

	if (!update)
		blog(LOG_INFO, "---------------------------------");

	if (!obsx264->context) {
		override_base_params(obsx264, &options, &preset, &profile, &tune);

		if (preset && *preset)
			info("preset: %s", preset);
		if (profile && *profile)
			info("profile: %s", profile);
		if (tune && *tune)
			info("tune: %s", tune);

		success = reset_x264_params(obsx264, preset, tune);
	}

	if (repeat_headers) {
		obsx264->params.b_repeat_headers = 1;
		obsx264->params.b_annexb = 1;
		obsx264->params.b_aud = 1;
	}

	if (success) {
		update_params(obsx264, settings, &options, update);
		if (!update) {
			log_custom_options(obsx264, &options);
		}

		if (!obsx264->context)
			apply_x264_profile(obsx264, profile);
	}

	obs_free_options(options);
	bfree(preset);
	bfree(profile);
	bfree(tune);

	return success;
}

static bool obs_x264_update(void *data, obs_data_t *settings)
{
	struct obs_x264 *obsx264 = data;

	/* Read the user's color settings into the struct */
	enum video_format format;
	enum video_colorspace cs;
	enum video_range_type range;
	read_color_settings(settings, &format, &cs, &range);

	enum video_format delivery_fmt;
	int csp;
	uint32_t bitdepth;
	bool ok_csp = obs_x264_delivery_csp(format, &delivery_fmt, &csp, &bitdepth);
	if (!ok_csp) {
		err("color format '%s' is not supported by x264; refusing to fall back to another format",
		    obs_data_get_string(settings, "color_format"));
		return false;
	}
	/* Keep the stored color settings in sync with what we're about to publish, so
	 * update_params() computes the VUI from the current values rather than whatever
	 * create() last saw. A change that keeps the same csp (e.g. 709 -> 2100) would
	 * otherwise publish a new colr box while the bitstream VUI stays stale:
	 * x264_encoder_reconfig cannot rewrite the SPS VUI. */
	bool space_changed = obsx264->color_space != cs || obsx264->color_range != range;
	obsx264->color_format = format;
	obsx264->color_space = cs;
	obsx264->color_range = range;

	publish_preferred_settings(obsx264->encoder, format, cs, range);

	/* Detect if the chosen color format changed since the context was built.
	 * x264_encoder_reconfig cannot change i_csp/i_bitdepth/vui, so a context
	 * rebuild is needed. libobs only re-negotiates raw input delivery on
	 * stop/start (remove/add connection), so we log that and let the next
	 * start pick up the new format — same model as svt-av1. */
	bool csp_changed = obsx264->active_csp != csp || obsx264->active_bitdepth != bitdepth;

	if (csp_changed || space_changed) {
		info("color format/space/range changed; the new settings apply when the encoder next starts");
	} else {
		bool success = update_settings(obsx264, settings, true);
		int ret = 0;
		if (success) {
			ret = x264_encoder_reconfig(obsx264->context, &obsx264->params);
			if (ret != 0)
				warn("Failed to reconfigure: %d", ret);
		}
		return success && ret == 0;
	}

	/* csp/space/range changed: still update params so the next create() has correct values */
	update_settings(obsx264, settings, true);
	return true;
}

static void load_headers(struct obs_x264 *obsx264)
{
	x264_nal_t *nals;
	int nal_count;
	DARRAY(uint8_t) header;
	DARRAY(uint8_t) sei;

	da_init(header);
	da_init(sei);

	x264_encoder_headers(obsx264->context, &nals, &nal_count);

	for (int i = 0; i < nal_count; i++) {
		x264_nal_t *nal = nals + i;

		if (nal->i_type == NAL_SEI)
			da_push_back_array(sei, nal->p_payload, nal->i_payload);
		else
			da_push_back_array(header, nal->p_payload, nal->i_payload);
	}

	obsx264->extra_data = header.array;
	obsx264->extra_data_size = header.num;
	obsx264->sei = sei.array;
	obsx264->sei_size = sei.num;
}

static void *obs_x264_create(obs_data_t *settings, obs_encoder_t *encoder)
{
	video_t *video = obs_encoder_video(encoder);
	const struct video_output_info *voi = video_output_get_info(video);

	/* Reject PQ/HLG pipeline (cannot be encoded by x264 at all) */
	if (voi->colorspace == VIDEO_CS_2100_PQ || voi->colorspace == VIDEO_CS_2100_HLG) {
		obs_encoder_set_last_error(encoder, obs_module_text("HdrUnsupported"));
		warn_enc(encoder, "OBS does not support using x264 with Rec. 2100");
		return NULL;
	}

	struct obs_x264 *obsx264 = bzalloc(sizeof(struct obs_x264));
	obsx264->encoder = encoder;

	/* Read the user's color settings */
	enum video_format format;
	enum video_colorspace cs;
	enum video_range_type range;
	read_color_settings(settings, &format, &cs, &range);

	enum video_format delivery_fmt;
	int csp;
	uint32_t bitdepth;
	if (!obs_x264_delivery_csp(format, &delivery_fmt, &csp, &bitdepth)) {
		err_enc(encoder, "color format '%s' is not supported by x264; refusing to fall back to another format",
		        obs_data_get_string(settings, "color_format"));
		obs_encoder_set_last_error(encoder, obs_module_text("ColorFormatUnsupported"));
		bfree(obsx264);
		return NULL;
	}
	obsx264->color_format = format;
	obsx264->color_space = cs;
	obsx264->color_range = range;

	publish_preferred_settings(encoder, format, cs, range);
	obsx264->active_csp = csp;
	obsx264->active_bitdepth = bitdepth;

	/* ABR (Custom) governor: decide the session budget (fresh vs restored from a previous session of
	 * this encoder) before the params are built, so the context opens at the correct governed ceiling.
	 * No-op unless rate_control=ABRCustom with bitrate > 0 and max_bitrate > 0. */
	x264_abr_prepare_open(obsx264, settings);

	if (update_settings(obsx264, settings, false)) {
		obsx264->context = x264_encoder_open(&obsx264->params);

		if (obsx264->context == NULL)
			warn("x264 failed to load");
		else {
			load_headers(obsx264);
			/* Record the fps the context was opened with so a later live FPS change
			 * can be detected against it (see obs_x264_check_fps). */
			obsx264->inited_fps_num = (uint32_t)obsx264->params.i_fps_num;
			obsx264->inited_fps_den = (uint32_t)obsx264->params.i_fps_den;

			/* Record the size the context was opened with so a later live resolution
			 * change can be detected against it (see obs_x264_maybe_resize). */
			obsx264->inited_width  = (uint32_t)obsx264->params.i_width;
			obsx264->inited_height = (uint32_t)obsx264->params.i_height;

			/* No keyframe cadence observed yet (see the realignment tracking in
			 * obs_x264_encode). */
			obsx264->last_keyframe_pts = -1;
		}
	} else {
		warn("bad settings specified");
	}

	if (!obsx264->context) {
		bfree(obsx264);
		return NULL;
	}

	obsx264->performance_token = os_request_high_performance("x264 encoding");

	return obsx264;
}

/* Re-anchor one context's own DTS counter onto the pts grid the caller keeps running (see dts_lag).
 * In steady state the lag is measured from the encoder's own numbers, so this hands back i_dts
 * unchanged; only a freshly opened context - whose counter starts over, hundreds of frames behind
 * the pts - gets its output moved onto the grid. 64 is far above any real reordering lag (B-frame
 * delay at most ~17 frames) and far below the gap a restarted counter leaves, so it separates them. */
static int64_t x264_grid_dts(struct obs_x264 *obsx264, int64_t pts, int64_t i_dts)
{
	const int64_t lag = pts - i_dts;
	if (lag >= 0 && lag <= 64)
		obsx264->dts_lag = lag;
	return pts - obsx264->dts_lag;
}

static void parse_packet(struct obs_x264 *obsx264, struct encoder_packet *packet, x264_nal_t *nals, int nal_count,
			 x264_picture_t *pic_out)
{
	if (!nal_count)
		return;

	da_resize(obsx264->packet_data, 0);

	for (int i = 0; i < nal_count; i++) {
		x264_nal_t *nal = nals + i;
		da_push_back_array(obsx264->packet_data, nal->p_payload, nal->i_payload);
	}

	packet->data = obsx264->packet_data.array;
	packet->size = obsx264->packet_data.num;
	packet->type = OBS_ENCODER_VIDEO;
	packet->pts = pic_out->i_pts;
	packet->dts = x264_grid_dts(obsx264, pic_out->i_pts, pic_out->i_dts);
	packet->keyframe = pic_out->b_keyframe != 0;
}

/* De-interleaves a packed BGRA frame (B,G,R,A per pixel) into three planar u8 buffers
 * [G][B][R] so it can be fed to x264 as YUV 4:4:4 with an identity (GBR) matrix. The
 * scratch is cached on the encoder and only reallocated when the resolution changes, so
 * steady-state frames cost one pass and no allocation. width/height MUST match the actual
 * dimensions of the frame being de-interleaved (during the one-tick mix rebind race after a
 * live resize that is the OLD session size, not the encoder's current target size). */
static uint8_t *deinterleave_gbra(struct obs_x264 *obsx264, struct encoder_frame *frame, uint32_t width,
				  uint32_t height, int *stride_out)
{
	const size_t plane_size = (size_t)width * height;

	if (!obsx264->gbr_deinter || obsx264->gbr_deinter_size < 3 * plane_size) {
		bfree(obsx264->gbr_deinter);
		obsx264->gbr_deinter = bzalloc(3 * plane_size);
		obsx264->gbr_deinter_size = 3 * plane_size;
	}

	const uint8_t *src = frame->data[0];
	const int src_stride = (int)frame->linesize[0];
	uint8_t *dG = obsx264->gbr_deinter; /* plane0 = G */
	uint8_t *dR = dG + plane_size;      /* plane1 = R */
	uint8_t *dB = dR + plane_size;      /* plane2 = B */

	for (uint32_t y = 0; y < height; y++) {
		const uint8_t *srow = src + (size_t)y * src_stride;
		for (uint32_t x = 0; x < width; x++) {
			dG[(size_t)y * width + x] = srow[x * 4 + 1]; /* G (BGRA byte 1) */
			dR[(size_t)y * width + x] = srow[x * 4 + 2]; /* R (BGRA byte 2) */
			dB[(size_t)y * width + x] = srow[x * 4 + 0]; /* B (BGRA byte 0) */
		}
	}

	*stride_out = (int)width;
	return obsx264->gbr_deinter;
}

/* Copy one flushed access unit into the re-emit queue. */
static void obs_x264_flush_enqueue(struct obs_x264 *obsx264, x264_nal_t *nals, int nal_count,
                                   const x264_picture_t *pic_out)
{
	size_t total = 0;
	for (int i = 0; i < nal_count; i++)
		total += nals[i].i_payload;

	struct obs_x264_queued_pkt *pkt = da_push_back_new(obsx264->flush_queue);
	pkt->data = bmalloc(total);
	uint8_t *dst = pkt->data;
	for (int i = 0; i < nal_count; i++) {
		memcpy(dst, nals[i].p_payload, nals[i].i_payload);
		dst += nals[i].i_payload;
	}
	pkt->size     = total;
	pkt->pts      = pic_out->i_pts;
	pkt->dts      = x264_grid_dts(obsx264, pic_out->i_pts, pic_out->i_dts);
	pkt->keyframe = pic_out->b_keyframe != 0;
}

/* Free any access units still buffered in the re-emit queue (called on destroy). */
static void obs_x264_flush_queue_free(struct obs_x264 *obsx264)
{
	for (size_t i = 0; i < obsx264->flush_queue.num; i++)
		bfree(obsx264->flush_queue.array[i].data);
	/* da_free, not da_resize(..., 0): darray_resize only *ensures capacity* (darray_ensure_capacity returns
	 * when the capacity is already big enough), so resizing to 0 clears the count and leaves the array
	 * allocated - which is how every x264 encoder that queued in-flight frames (a live resize or FPS re-open,
	 * see flush_pending above) kept one block alive to the end of the process. Measured 2026-11-29 with the
	 * allocator's own site trace: t15 3 blocks of 2560 B, t16 1, all at darray_ensure_capacity in
	 * obs-x264.dll (64 queued packets x 40 B), and the count is what `Number of memory leaks:` prints. */
	da_free(obsx264->flush_queue);
}

/* Drain every in-flight frame the current context still holds into the re-emit queue so it can be
 * re-emitted (with correct timestamps) after the context is re-opened. A plain encoder_close()
 * discards these frames and mis-stamps the tail, producing a DTS gap and undecodable output at a
 * live resize; flushing finalizes their decode/display order correctly. */
static void obs_x264_flush_pending(struct obs_x264 *obsx264)
{
	x264_nal_t *nals;
	int nal_count = 0;
	x264_picture_t pic_out;

	for (int guard = 0; guard < 4096; guard++) {
		memset(&pic_out, 0, sizeof(pic_out));
		if (x264_encoder_encode(obsx264->context, &nals, &nal_count, NULL, &pic_out) < 0 || nal_count <= 0)
			break;
		obs_x264_flush_enqueue(obsx264, nals, nal_count, &pic_out);
	}
}

/* Re-emit one buffered access unit from the re-emit queue into `packet` and remove it from
 * the front of the queue. Called from obs_x264_encode after the freshly encoded output has
 * been deferred to the back of the queue, so the in-flight frames captured by a live re-open
 * flow out before post-reopen output - keeping DTS order intact across the resize boundary
 * without dropping any delivered frame. Returns true if a packet was emitted. */
static bool obs_x264_flush_queue_pop(struct obs_x264 *obsx264, struct encoder_packet *packet)
{
	if (obsx264->flush_queue.num == 0)
		return false;

	uint8_t *data = obsx264->flush_queue.array[0].data;
	size_t size = obsx264->flush_queue.array[0].size;
	int64_t pts = obsx264->flush_queue.array[0].pts;
	int64_t dts = obsx264->flush_queue.array[0].dts;
	bool keyframe = obsx264->flush_queue.array[0].keyframe;

	/* Hand the bytes out through the persistent packet buffer, exactly like parse_packet:
	 * receivers of encoder packets never free packet->data (it is only guaranteed to stay valid
	 * for the synchronous callback dispatch), so the queued copy is released here. */
	da_resize(obsx264->packet_data, 0);
	da_push_back_array(obsx264->packet_data, data, size);
	bfree(data);

	packet->data     = obsx264->packet_data.array;
	packet->size     = obsx264->packet_data.num;
	packet->type     = OBS_ENCODER_VIDEO;
	packet->pts      = pts;
	packet->dts      = dts;
	packet->keyframe = keyframe;

	/* Shift the remaining entries one slot toward the front. Every entry besides the one just
	 * emitted stays live in the queue and must NOT be freed here - its storage is released when
	 * it is popped or by obs_x264_flush_queue_free on destroy. */
	for (size_t i = 1; i < obsx264->flush_queue.num; i++)
		obsx264->flush_queue.array[i - 1] = obsx264->flush_queue.array[i];
	da_resize(obsx264->flush_queue, obsx264->flush_queue.num - 1);
	return true;
}

static inline void init_pic_data(struct obs_x264 *obsx264, x264_picture_t *pic, struct encoder_frame *frame)
{
	x264_picture_init(pic);

	pic->i_pts = frame->pts;
	/* Use active_csp (what libobs is actually delivering right now), not
	 * params.i_csp (which may already reflect a pending color change). */
	pic->img.i_csp = obsx264->active_csp;
	/* This build of x264 is templated: i_bitdepth=10 selects the HIGH_BIT_DEPTH flavor,
     * whose frame copy requires X264_CSP_HIGH_DEPTH on every input csp. libobs already
     * delivers 10-bit formats (P010/P216) as uint16 planes; flag the csp so x264 reads them
     * correctly. 8-bit formats use the unflagged 8-bit flavor and must NOT be flagged. */
	if (obsx264->active_bitdepth == 10)
		pic->img.i_csp |= X264_CSP_HIGH_DEPTH;

	if (obsx264->color_format == VIDEO_FORMAT_BGRA) {
		/* 8-bit RGB: OBS delivers packed BGRA. De-interleave to planar G/R/B and feed as
		 * YUV 4:4:4 with an identity matrix (see deinterleave_gbra). During the one-tick mix
		 * rebind race after a live resize the frame still carries the OLD size; detect it via
		 * the packed stride so the de-interleave reads the correct dimensions. */
		uint32_t width, height;
		if ((uint32_t)frame->linesize[0] == obsx264->inited_width * 4u) {
			width = obsx264->inited_width;
			height = obsx264->inited_height;
		} else {
			width = obs_encoder_get_width(obsx264->encoder);
			height = obs_encoder_get_height(obsx264->encoder);
		}
		const size_t plane_size = (size_t)width * height;
		int stride;
		uint8_t *base = deinterleave_gbra(obsx264, frame, width, height, &stride);

		pic->img.i_plane = 3;
		pic->img.plane[0] = base;                  /* G */
		pic->img.i_stride[0] = stride;
		pic->img.plane[1] = base + plane_size;     /* R */
		pic->img.i_stride[1] = stride;
		pic->img.plane[2] = base + 2 * plane_size; /* B */
		pic->img.i_stride[2] = stride;
		return;
	}

	if (obsx264->active_csp == X264_CSP_NV12)
		pic->img.i_plane = 2; /* NV12: Y + interleaved UV */
	else if (obsx264->active_csp == X264_CSP_I420)
		pic->img.i_plane = 3; /* P010 delivered as planar I010: Y/U/V (interleaved internally by x264) */
	else if (obsx264->active_csp == X264_CSP_I422)
		pic->img.i_plane = 3; /* P216 delivered as planar I210: Y/U/V full-height (interleaved internally by x264) */
	else if (obsx264->active_csp == X264_CSP_I444)
		pic->img.i_plane = 3;
	else if (obsx264->active_csp == X264_CSP_NV16)
		pic->img.i_plane = 2; /* P216: Y + interleaved UV */
	else if (obsx264->active_csp == X264_CSP_BGRA)
		pic->img.i_plane = 1;

	for (int i = 0; i < pic->img.i_plane; i++) {
		pic->img.i_stride[i] = (int)frame->linesize[i];
		pic->img.plane[i] = frame->data[i];
	}
}

/* H.264 always uses 16x16 macroblocks */
static const uint32_t MB_SIZE = 16;

struct roi_params {
	uint32_t mb_width;
	uint32_t mb_height;
	float *map;
};

static void roi_cb(void *param, struct obs_encoder_roi *roi)
{
	const struct roi_params *rp = param;

	const uint32_t roi_left = roi->left / MB_SIZE;
	const uint32_t roi_top = roi->top / MB_SIZE;
	const uint32_t roi_right = (roi->right - 1) / MB_SIZE;
	const uint32_t roi_bottom = (roi->bottom - 1) / MB_SIZE;
	/* QP range is 0..51 */
	const float qp_offset = -51.0f * roi->priority;

	for (uint32_t mb_y = 0; mb_y < rp->mb_height; mb_y++) {
		if (mb_y < roi_top || mb_y > roi_bottom)
			continue;

		for (uint32_t mb_x = 0; mb_x < rp->mb_width; mb_x++) {
			if (mb_x < roi_left || mb_x > roi_right)
				continue;

			rp->map[mb_y * rp->mb_width + mb_x] = qp_offset;
		}
	}
}

static void add_roi(struct obs_x264 *obsx264, x264_picture_t *pic)
{
	const uint32_t increment = obs_encoder_get_roi_increment(obsx264->encoder);

	if (obsx264->quant_offsets && obsx264->roi_increment == increment) {
		pic->prop.quant_offsets = obsx264->quant_offsets;
		return;
	}

	const uint32_t width = obs_encoder_get_width(obsx264->encoder);
	const uint32_t height = obs_encoder_get_height(obsx264->encoder);
	const uint32_t mb_width = (width + MB_SIZE - 1) / MB_SIZE;
	const uint32_t mb_height = (height + MB_SIZE - 1) / MB_SIZE;
	const size_t map_size = sizeof(float) * mb_width * mb_height;

	float *map = bzalloc(map_size);

	struct roi_params par = {mb_width, mb_height, map};

	obs_encoder_enum_roi(obsx264->encoder, roi_cb, &par);

	pic->prop.quant_offsets = map;
	obsx264->quant_offsets = map;
	obsx264->roi_increment = increment;
}

/* Detect a live effective-FPS change (base rate or frame-rate divisor) and force
 * x264 to re-initialise so its ABR per-frame bit budget is rebuilt for the new rate.
 * libobs does not call update() when only the frame-rate divisor changes, and even
 * when it does, x264_encoder_reconfig does NOT rebuild the rate control's fps-derived
 * state (the same limitation this file already relies on for csp/vui changes: "reconfig
 * cannot change ... vui, so a context rebuild is needed"). Left alone the encoder keeps
 * targeting bits/frame for the old rate, so the total bitrate scales with the delivery
 * rate (e.g. 30->60 fps doubles it, 30->15 halves it). Re-opening the context re-runs
 * rate_control_init() with the new fps and emits a fresh IDR + SPS/PPS. Output timing is
 * driven by the caller's i_pts (frame->pts), which libobs keeps continuous via the
 * frame-rate divisor; the DTS is x264's own frame counter and does restart at the re-init,
 * which x264_grid_dts re-anchors onto the running pts grid (see dts_lag). This runs on the
 * encode thread - the same thread libobs uses for deferred update() - so no extra lock
 * is needed. */
/* Close the x264 context, drop its cached headers, and re-open it with the current
 * params. A freshly opened encoder emits an IDR as its very first frame, so this is how
 * live changes that x264_encoder_reconfig cannot apply (fps, resolution) are applied on
 * the fly - the change lands exactly on an IDR. Returns false if re-opening failed. */
static bool obs_x264_reopen_context(struct obs_x264 *obsx264)
{
	if (obsx264->context) {
		/* Re-emit any in-flight frames before the close discards them (see flush_pending). */
		obs_x264_flush_pending(obsx264);
		x264_encoder_close(obsx264->context);
		obsx264->context = NULL;
	}

	bfree(obsx264->extra_data);
	obsx264->extra_data = NULL;
	bfree(obsx264->sei);
	obsx264->sei = NULL;

	obsx264->context = x264_encoder_open(&obsx264->params);
	if (!obsx264->context)
		return false;

	load_headers(obsx264);
	return true;
}

static bool obs_x264_reinit_fps(struct obs_x264 *obsx264)
{
	/* params.i_fps_num/den and i_keyint_max are already updated by the caller. */
	if (!obs_x264_reopen_context(obsx264)) {
		warn("failed to re-initialise x264 after live FPS change");
		return false;
	}
	return true;
}

/* Compute the target PTS for the next shared multitrack keyframe grid boundary after a live
 * re-init (resize or FPS change). Must be called AFTER the context re-open. Sets target_pts
 * on success and returns 1, or returns 0 if no realignment is needed. */
static int obs_x264_compute_realign_keyint(struct obs_x264 *obsx264, struct encoder_frame *frame)
{
	if (!obs_encoder_active(obsx264->encoder)) {
		info("realignment skipped (not streaming)");
		return 0;
	}

	if (obsx264->last_keyframe_pts < 0 || obsx264->gop_pts <= 0) {
		info("realignment skipped (no keyframe cadence observed yet)");
		return 0;
	}

	/* last_keyframe_pts is the most recent on-grid keyframe before this frame, so the next shared
	 * boundary is one GOP later. This frame's pts sits between them, so the target is strictly ahead
	 * of us (defensively bump it forward if a deep pipeline has already passed it). */
	int64_t target = obsx264->last_keyframe_pts + obsx264->gop_pts;
	while (target <= frame->pts)
		target += obsx264->gop_pts;

	obsx264->target_pts = target;
	return 1;
}

/* Mark that realignment is pending (call after the re-open has been applied). */
static void obs_x264_commit_realign(struct obs_x264 *obsx264, const char *reason)
{
	obsx264->align_pending = true;
	info("staged realignment after %s (target pts %lld, gop_pts %lld)",
	     reason, (long long)obsx264->target_pts, (long long)obsx264->gop_pts);
}

static void obs_x264_check_fps(struct obs_x264 *obsx264, struct encoder_frame *frame)
{
	/* Mid-realignment (a resize or FPS re-open is already staged): don't re-detect, the inited_* values are
	 * refreshed when the staged re-open fires in obs_x264_encode. */
	if (obsx264->align_pending)
		return;

	/* Live per-track FPS change (multitrack): the frontend stages a divisor change via
	 * obs_encoder_set_pending_frame_rate_divisor(). We apply it exactly on the next shared keyframe boundary so
	 * this track's keyframes stay aligned with its siblings. An immediate change would reset the skip counter
	 * without frame-boundary synchronisation and shift the synthetic PTS phase by an arbitrary amount, which no
	 * later re-open can recover (the sub-rate stream only ever delivers frames at that one offset). */
	uint32_t pending_div = obs_encoder_get_pending_frame_rate_divisor(obsx264->encoder);
	if (pending_div != 0 && pending_div != obs_encoder_get_frame_rate_divisor(obsx264->encoder)) {
		uint32_t num = obs_encoder_get_fps_num(obsx264->encoder);
		uint32_t den = obs_encoder_get_fps_den(obsx264->encoder) * pending_div;

		if (num == 0 || den == 0)
			return;

		info("live FPS change %u/%u -> %u/%u, staging boundary-aligned re-init", obsx264->inited_fps_num,
		     obsx264->inited_fps_den, num, den);

		/* Keep the keyframe interval (in seconds) constant across the rate change. When the user set an
		 * explicit interval in seconds, recompute it for the new rate directly; otherwise scale the current
		 * frame count from the fps the context was opened with. */
		if (obsx264->keyint_sec > 0) {
			obsx264->params.i_keyint_max = obsx264->keyint_sec * (int)num / (int)den;
		} else if (obsx264->params.i_keyint_max > 0 && obsx264->inited_fps_num != 0) {
			int64_t knew = (int64_t)obsx264->params.i_keyint_max * obsx264->inited_fps_den * num /
			              ((int64_t)obsx264->inited_fps_num * den);
			if (knew > 0)
				obsx264->params.i_keyint_max = (int)knew;
		}

		obsx264->params.i_fps_num = num;
		obsx264->params.i_fps_den = den;
		obsx264->params.i_timebase_num = den;
		obsx264->params.i_timebase_den = num;

		if (obs_encoder_active(obsx264->encoder) && obsx264->last_keyframe_pts >= 0 && obsx264->gop_pts > 0) {
			/* Defer the divisor change to the next shared keyframe boundary and re-open there. The encode
			 * path fires both at target_pts: libobs switches the delivery rate exactly on that PTS and the
			 * context re-open emits an IDR there, so the new GOP phase starts exactly on the shared grid. */
			int64_t target = obsx264->last_keyframe_pts + obsx264->gop_pts;
			while (target <= frame->pts)
				target += obsx264->gop_pts;

			obs_encoder_set_frame_rate_divisor_at_pts(obsx264->encoder, pending_div, target);
			obsx264->target_pts    = target;
			obsx264->align_pending = true;
			info("staged FPS divisor change at shared keyframe boundary (target pts %lld, gop_pts %lld)",
			     (long long)target, (long long)obsx264->gop_pts);
		} else {
			/* No on-grid cadence measured yet (change within the first GOP): apply at the next frame as a best effort.
			 * Use the same staged mechanism (no lock) - we must NOT call obs_encoder_update_frame_rate_divisor here,
			 * because check_fps runs on the video thread already holding the input lock and that setter would deadlock. */
			info("no keyframe cadence observed yet; applying FPS divisor change at the next frame");
			int64_t target = frame->pts + 1;
			obs_encoder_set_frame_rate_divisor_at_pts(obsx264->encoder, pending_div, target);
			obsx264->target_pts    = target;
			obsx264->align_pending = true;
		}

		obs_encoder_set_pending_frame_rate_divisor(obsx264->encoder, 0);
		return;
	}

	/* Fallback: detect any other effective-FPS change (e.g. a base-rate change) against the fps the context was
	 * actually opened with, not params.i_fps (a deferred update() may have advanced params.i_fps via reconfig
	 * without rebuilding the rate control, which a params-based comparison would miss). */
	uint32_t num = obs_encoder_get_fps_num(obsx264->encoder);
	uint32_t den = obs_encoder_get_fps_den(obsx264->encoder) *
	                obs_encoder_get_frame_rate_divisor(obsx264->encoder);

	if (num == 0 || den == 0)
		return;
	if (num == obsx264->inited_fps_num && den == obsx264->inited_fps_den)
		return;

	info("live FPS change %u/%u -> %u/%u, re-initialising x264", obsx264->inited_fps_num,
	     obsx264->inited_fps_den, num, den);

	if (obsx264->keyint_sec > 0) {
		obsx264->params.i_keyint_max = obsx264->keyint_sec * (int)num / (int)den;
	} else if (obsx264->params.i_keyint_max > 0 && obsx264->inited_fps_num != 0) {
		int64_t knew = (int64_t)obsx264->params.i_keyint_max * obsx264->inited_fps_den * num /
		              ((int64_t)obsx264->inited_fps_num * den);
		if (knew > 0)
			obsx264->params.i_keyint_max = (int)knew;
	}

	obsx264->params.i_fps_num = num;
	obsx264->params.i_fps_den = den;
	obsx264->params.i_timebase_num = den;
	obsx264->params.i_timebase_den = num;

	if (obs_x264_reinit_fps(obsx264)) {
		obsx264->inited_fps_num = num;
		obsx264->inited_fps_den = den;
		int realign_keyint = obs_x264_compute_realign_keyint(obsx264, frame);
		if (realign_keyint > 0) {
			obs_x264_commit_realign(obsx264, "FPS change");
		}
	}
}

/* ------------------------------------------------------------------------- */
/* Live resolution changes (multitrack) - mirrors nvenc_maybe_resize / qsv_   */
/* maybe_resize. libobs starts delivering frames at the new size on the next  */
/* tick after obs_encoder_set_scaled_size(), so we detect it here on the      */
/* encode side. The re-open happens IMMEDIATELY on detection: the previous    */
/* staged approach scaled new-size frames back to the old resolution on the   */
/* CPU while waiting for a keyframe boundary, but that cost more per frame    */
/* than the delivery budget allows - the bounded mix cache overflowed and     */
/* every frame of the wait window was dropped (a visible freeze of up to one  */
/* GOP). Re-opening instead takes only ~30-80 ms: in-flight frames are        */
/* flushed and re-emitted by obs_x264_reopen_context, so no frame is lost and */
/* DTS stays continuous. The fresh context emits an off-grid IDR, so a second */
/* re-open is staged on the next shared keyframe boundary (align_pending) to  */
/* re-lock this track onto its siblings' keyframe grid.                       */

static void obs_x264_maybe_resize(struct obs_x264 *obsx264, struct encoder_frame *frame)
{
	const uint32_t target_w = obs_encoder_get_width(obsx264->encoder);
	const uint32_t target_h = obs_encoder_get_height(obsx264->encoder);

	if (target_w == obsx264->inited_width && target_h == obsx264->inited_height) {
		obsx264->inited_ls0 = frame->linesize[0]; /* keep in sync with current context size */
		obsx264->resize_stall = 0;
		return;
	}

	/* Race guard: the mix rebind takes effect on the next tick, so for up to one frame
	 * after the scaled size is updated the delivered frame still carries the OLD size.
	 * Re-opening to the new size and feeding it an old-size frame would read out of
	 * bounds, so defer until the plane-0 stride actually changes (width change) or we've
	 * clearly passed the one-tick window (a same-width height change leaves the stride
	 * unchanged). Until then encode the frame into the current context as-is. */
	const bool arrived = (frame->linesize[0] != obsx264->inited_ls0);
	if (!arrived && ++obsx264->resize_stall < 2)
		return;

	info("live resize %ux%u -> %ux%u (immediate re-open)", obsx264->inited_width, obsx264->inited_height,
	     target_w, target_h);
	obsx264->params.i_width  = (int)target_w;
	obsx264->params.i_height = (int)target_h;
	if (!obs_x264_reopen_context(obsx264)) {
		err("live resize to %ux%u failed - restart required", target_w, target_h);
		return;
	}
	obsx264->inited_width  = target_w;
	obsx264->inited_height = target_h;
	obsx264->inited_ls0    = frame->linesize[0];
	obsx264->resize_stall  = 0;
	int realign_keyint = obs_x264_compute_realign_keyint(obsx264, frame);
	if (realign_keyint > 0)
		obs_x264_commit_realign(obsx264, "resize");
}

static bool obs_x264_encode(void *data, struct encoder_frame *frame, struct encoder_packet *packet,
			    bool *received_packet)
{
	struct obs_x264 *obsx264 = data;
	x264_nal_t *nals;
	int nal_count = 0;
	int ret;
	x264_picture_t pic, pic_out;

	if (!frame || !packet || !received_packet)
		return false;

	/* A failed live re-init leaves the context NULL; do not hammer a broken encoder
	 * (and avoid retrying x264_encoder_open every frame). */
	if (!obsx264->context)
		return false;

	obs_x264_check_fps(obsx264, frame);
	if (!obsx264->context)
		return false;

	/* Live resolution change (multitrack): detect and re-open immediately. */
	obs_x264_maybe_resize(obsx264, frame);
	if (!obsx264->context)
		return false;

	/* Keyframe-grid realignment: re-open the context exactly on the next shared keyframe
	 * boundary so this track re-locks onto its sibling encoders' keyframe pts grid. A freshly
	 * opened x264 context always emits a real IDR as its first frame. */
	if (obsx264->align_pending && frame->pts >= obsx264->target_pts) {
		obsx264->align_pending = false;
		info("realignment: re-opening context at shared keyframe boundary (pts %lld, target %lld)",
		     (long long)frame->pts, (long long)obsx264->target_pts);
		if (!obs_x264_reopen_context(obsx264)) {
			err("realignment re-open failed - restart required");
			return false;
		}
		obsx264->inited_fps_num = (uint32_t)obsx264->params.i_fps_num;
		obsx264->inited_fps_den = (uint32_t)obsx264->params.i_fps_den;
		/* The re-open emitted an IDR at the shared boundary; update grid tracking. */
		obsx264->last_keyframe_pts = frame->pts;
	}

	/* A consumer attached while this encoder was already encoding, so libobs raised a
	 * keyframe request for it (obs_encoder_request_keyframe): its packet gate drops every
	 * packet until it sees a keyframe, and without help that is a whole GOP of dead air for
	 * the new output while the consumers already attached keep streaming.  x264 has no
	 * per-picture IDR request, so re-open the context - a freshly opened one emits an IDR
	 * with inline SPS/PPS as its first frame (the mechanism the keyframe-grid realignment
	 * above relies on), and the pts stay continuous across the re-open.
	 */
	if (obs_encoder_keyframe_requested(obsx264->encoder)) {
		if (obs_encoder_is_in_group(obsx264->encoder)) {
			info("keyframe request dropped: grouped encoder keeps its shared keyframe grid");
		} else {
			info("keyframe request: re-opening the encoder so a late consumer starts at an IDR");
			if (!obs_x264_reopen_context(obsx264)) {
				err("keyframe-request re-open failed - restart required");
				return false;
			}
			obsx264->inited_fps_num = (uint32_t)obsx264->params.i_fps_num;
			obsx264->inited_fps_den = (uint32_t)obsx264->params.i_fps_den;
			obsx264->last_keyframe_pts = frame->pts;
		}
	}

	init_pic_data(obsx264, &pic, frame);

	if (obs_encoder_has_roi(obsx264->encoder))
		add_roi(obsx264, &pic);

	ret = x264_encoder_encode(obsx264->context, &nals, &nal_count, &pic, &pic_out);
	if (ret < 0) {
		warn("encode failed");
		return false;
	}

	/* Re-emit queue drain (mirrors obs-x265): if a live re-open flushed in-flight frames into
	 * the queue, emit the oldest queued access unit now and defer this call's fresh output to
	 * the back of the queue. Every delivered frame is still encoded - none are dropped - and
	 * emission stays in DTS order across the resize boundary (the pre-reopen tail always flows
	 * out before post-reopen output, so no gap and no timestamp regression). In steady state
	 * the queue is empty and this branch is skipped. */
	if (obsx264->flush_queue.num > 0) {
		if (nal_count > 0)
			obs_x264_flush_enqueue(obsx264, nals, nal_count, &pic_out);

		*received_packet = true;
		return obs_x264_flush_queue_pop(obsx264, packet);
	}

	*received_packet = (nal_count != 0);
	parse_packet(obsx264, packet, nals, nal_count, &pic_out);

	/* ABR (Custom) governor: feed the coded size so it can steer the VBV ceiling. */
	if (*received_packet)
		x264_abr_tick(obsx264, packet->size);

	/* Track the steady-state on-grid keyframe cadence for future realignment. Only update
	 * when not mid-realignment so the off-grid resize IDR does not corrupt the grid phase. */
	if (nal_count > 0 && pic_out.b_keyframe && !obsx264->align_pending) {
		const int64_t kpts = pic_out.i_pts;
		if (obsx264->last_keyframe_pts >= 0)
			obsx264->gop_pts = kpts - obsx264->last_keyframe_pts;
		obsx264->last_keyframe_pts = kpts;
	}

	return true;
}

static bool obs_x264_extra_data(void *data, uint8_t **extra_data, size_t *size)
{
	struct obs_x264 *obsx264 = data;

	if (!obsx264->context)
		return false;

	*extra_data = obsx264->extra_data;
	*size = obsx264->extra_data_size;
	return true;
}

static bool obs_x264_sei(void *data, uint8_t **sei, size_t *size)
{
	struct obs_x264 *obsx264 = data;

	if (!obsx264->context)
		return false;

	*sei = obsx264->sei;
	*size = obsx264->sei_size;
	return true;
}

static void obs_x264_video_info(void *data, struct video_scale_info *info)
{
	struct obs_x264 *obsx264 = data;
	enum video_format delivery_fmt;
	int csp;
	uint32_t bitdepth;

	/* Request the user's chosen format/space/range from libobs.
	 * libobs will CPU-convert to this per-input (pinned at connect time),
	 * so the x264 context and delivered frames always match.
	 * P010 is requested as planar I010 (YUV420P10LE) - see obs_x264_delivery_csp. */
	if (!obs_x264_delivery_csp(obsx264->color_format, &delivery_fmt, &csp, &bitdepth)) {
		/* Unreachable after create/update validation; NV12 is the last-resort delivery so libobs
		 * still has a valid format. Logged loudly - never silent. */
		err("unsupported color format (%d): x264 cannot encode it; delivering NV12 as last resort",
		    (int)obsx264->color_format);
		delivery_fmt = VIDEO_FORMAT_NV12;
	}
	info->format = delivery_fmt;
	info->colorspace = obsx264->color_space;
	info->range = obsx264->color_range;
}

struct obs_encoder_info obs_x264_encoder = {
	.id = "obs_x264",
	.type = OBS_ENCODER_VIDEO,
	.codec = "h264",
	.get_name = obs_x264_getname,
	.create = obs_x264_create,
	.destroy = obs_x264_destroy,
	.encode = obs_x264_encode,
	.update = obs_x264_update,
	.get_properties = obs_x264_props,
	.get_defaults = obs_x264_defaults,
	.get_extra_data = obs_x264_extra_data,
	.get_sei_data = obs_x264_sei,
	.get_video_info = obs_x264_video_info,
	.is_color_format_supported = x264_is_color_format_supported,
	.caps = OBS_ENCODER_CAP_DYN_BITRATE | OBS_ENCODER_CAP_ROI,
};
