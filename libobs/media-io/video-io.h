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

#pragma once

#include "media-io-defs.h"
#include "../util/c99defs.h"

#ifdef __cplusplus
extern "C" {
#endif

struct video_frame;

/* Base video output component.  Use this to create a video output track. */

struct video_output;
typedef struct video_output video_t;

enum video_format {
	VIDEO_FORMAT_NONE,

	/* planar 4:2:0 formats */
	VIDEO_FORMAT_I420, /* three-plane */
	VIDEO_FORMAT_NV12, /* two-plane, luma and packed chroma */

	/* packed 4:2:2 formats */
	VIDEO_FORMAT_YVYU,
	VIDEO_FORMAT_YUY2, /* YUYV */
	VIDEO_FORMAT_UYVY,

	/* packed uncompressed formats */
	VIDEO_FORMAT_RGBA,
	VIDEO_FORMAT_BGRA,
	VIDEO_FORMAT_BGRX,
	VIDEO_FORMAT_Y800, /* grayscale */

	/* planar 4:4:4 */
	VIDEO_FORMAT_I444,

	/* more packed uncompressed formats */
	VIDEO_FORMAT_BGR3,

	/* planar 4:2:2 */
	VIDEO_FORMAT_I422,

	/* planar 4:2:0 with alpha */
	VIDEO_FORMAT_I40A,

	/* planar 4:2:2 with alpha */
	VIDEO_FORMAT_I42A,

	/* planar 4:4:4 with alpha */
	VIDEO_FORMAT_YUVA,

	/* packed 4:4:4 with alpha */
	VIDEO_FORMAT_AYUV,

	/* planar 4:2:0 format, 10 bpp */
	VIDEO_FORMAT_I010, /* three-plane */
	VIDEO_FORMAT_P010, /* two-plane, luma and packed chroma */

	/* planar 4:2:2 format, 10 bpp */
	VIDEO_FORMAT_I210,

	/* planar 4:4:4 format, 12 bpp */
	VIDEO_FORMAT_I412,

	/* planar 4:4:4:4 format, 12 bpp */
	VIDEO_FORMAT_YA2L,

	/* planar 4:2:2 format, 16 bpp */
	VIDEO_FORMAT_P216, /* two-plane, luma and packed chroma */

	/* planar 4:4:4 format, 16 bpp */
	VIDEO_FORMAT_P416, /* two-plane, luma and packed chroma */

	/* packed 4:2:2 format, 10 bpp */
	VIDEO_FORMAT_V210,

	/* packed uncompressed 10-bit format */
	VIDEO_FORMAT_R10L,

	/* packed uncompressed 8-bit format. Same as BGRA but with blue and green channels swapped to allow for direct
	 * encoding of RGB data in various codecs by using the identity matrix specified in ITU H.273 Section 8.3.
	 * Needs to be passed into encoders as AYUV, with Y = G, U = B, V = R, and A = A. */
	VIDEO_FORMAT_GBRA,

	/* packed 4:4:4 format, 10 bpp */
	VIDEO_FORMAT_Y410,

	/* packed uncompressed 10-bit format. Same idea as GBRA but with 10 bpp. Fed into encoders as Y410. */
	VIDEO_FORMAT_GBR10,

	/* planar RGB 4:4:4, 10 bpp (G/B/R). Planar sibling of R10L; delivered to encoders
	 * as three full-resolution u16 planes with G in the luma slot (x264 ingests it as
	 * YUV444P | HIGH_DEPTH, same plane values/order as the packed X2BGR10LE path). */
	VIDEO_FORMAT_R10P,

	/* planar YUV 4:2:0, 12 bpp (u16 samples) */
	VIDEO_FORMAT_YUV420P12,
	/* planar YUV 4:2:2, 12 bpp (u16 samples) */
	VIDEO_FORMAT_YUV422P12,
	/* planar YUV 4:4:4, 12 bpp (u16 samples) */
	VIDEO_FORMAT_YUV444P12,
	/* planar RGB (G/B/R) 4:4:4, 12 bpp (u16 samples) */
	VIDEO_FORMAT_GBRP12,

	/* planar RGB (G/B/R) 4:4:4, 8 bpp */
	VIDEO_FORMAT_GBRP,

	/* planar YUV 4:4:4, 10 bpp (u16 samples) */
	VIDEO_FORMAT_YUV444P10,

	/* packed RGBA, 16-bit float per channel (4 channels). Used as the high-fidelity
	 * master canvas for multitrack output; down-converts losslessly to any YUV/RGB target. */
	VIDEO_FORMAT_RGBA16F,
};

enum video_trc {
	VIDEO_TRC_DEFAULT,
	VIDEO_TRC_SRGB,
	VIDEO_TRC_PQ,
	VIDEO_TRC_HLG,
};

enum video_colorspace {
	VIDEO_CS_DEFAULT,
	VIDEO_CS_601,
	VIDEO_CS_709,
	VIDEO_CS_SRGB,
	VIDEO_CS_2100_PQ,
	VIDEO_CS_2100_HLG,
};

enum video_range_type {
	VIDEO_RANGE_DEFAULT,
	VIDEO_RANGE_PARTIAL,
	VIDEO_RANGE_FULL,
};

struct video_data {
	uint8_t *data[MAX_AV_PLANES];
	uint32_t linesize[MAX_AV_PLANES];
	uint64_t timestamp;
};

struct video_output_info {
	const char *name;

	enum video_format format;
	uint32_t fps_num;
	uint32_t fps_den;
	uint32_t width;
	uint32_t height;
	size_t cache_size;

	enum video_colorspace colorspace;
	enum video_range_type range;
};

static inline bool format_is_yuv(enum video_format format)
{
	switch (format) {
	case VIDEO_FORMAT_I420:
	case VIDEO_FORMAT_NV12:
	case VIDEO_FORMAT_I422:
	case VIDEO_FORMAT_I210:
	case VIDEO_FORMAT_YVYU:
	case VIDEO_FORMAT_YUY2:
	case VIDEO_FORMAT_UYVY:
	case VIDEO_FORMAT_I444:
	case VIDEO_FORMAT_I412:
	case VIDEO_FORMAT_I40A:
	case VIDEO_FORMAT_I42A:
	case VIDEO_FORMAT_YUVA:
	case VIDEO_FORMAT_YA2L:
	case VIDEO_FORMAT_AYUV:
	case VIDEO_FORMAT_I010:
	case VIDEO_FORMAT_P010:
	case VIDEO_FORMAT_P216:
	case VIDEO_FORMAT_P416:
	case VIDEO_FORMAT_V210:
	case VIDEO_FORMAT_Y410:
	case VIDEO_FORMAT_YUV420P12:
	case VIDEO_FORMAT_YUV422P12:
	case VIDEO_FORMAT_YUV444P12:
	case VIDEO_FORMAT_YUV444P10:
		return true;
	case VIDEO_FORMAT_NONE:
	case VIDEO_FORMAT_RGBA:
	case VIDEO_FORMAT_BGRA:
	case VIDEO_FORMAT_BGRX:
	case VIDEO_FORMAT_Y800:
	case VIDEO_FORMAT_BGR3:
	case VIDEO_FORMAT_R10L:
	case VIDEO_FORMAT_GBRA:
	case VIDEO_FORMAT_GBR10:
	case VIDEO_FORMAT_R10P:
	case VIDEO_FORMAT_GBRP12:
	case VIDEO_FORMAT_GBRP:
	case VIDEO_FORMAT_RGBA16F:
		return false;
	}

	return false;
}

/* Returns the effective bit depth of the stored sample values. */
static inline int video_format_bit_depth(enum video_format format)
{
	switch (format) {
	case VIDEO_FORMAT_I010:
	case VIDEO_FORMAT_P010:
	case VIDEO_FORMAT_P216:
	case VIDEO_FORMAT_P416:
	case VIDEO_FORMAT_R10L:
	case VIDEO_FORMAT_R10P:
	case VIDEO_FORMAT_GBR10:
	case VIDEO_FORMAT_Y410:
	case VIDEO_FORMAT_I210:
	case VIDEO_FORMAT_V210:
	case VIDEO_FORMAT_YUV444P10:
		return 10;
	case VIDEO_FORMAT_I412:
	case VIDEO_FORMAT_YUV420P12:
	case VIDEO_FORMAT_YUV422P12:
	case VIDEO_FORMAT_YUV444P12:
	case VIDEO_FORMAT_GBRP12:
		return 12;
	case VIDEO_FORMAT_RGBA16F:
		return 16;
	default:
		return 8;
	}
}

/* Returns chroma subsampling factors. h/v = 1 means full resolution, 2 means halved. */
static inline void video_format_chroma_subsample(enum video_format format, int *h, int *v)
{
	switch (format) {
	case VIDEO_FORMAT_I420:
	case VIDEO_FORMAT_NV12:
	case VIDEO_FORMAT_I010:
	case VIDEO_FORMAT_P010:
	case VIDEO_FORMAT_YUV420P12:
		*h = 2; *v = 2;
		break;
	case VIDEO_FORMAT_I422:
	case VIDEO_FORMAT_I210:
	case VIDEO_FORMAT_P216:
	case VIDEO_FORMAT_YUV422P12:
	case VIDEO_FORMAT_YVYU:
	case VIDEO_FORMAT_YUY2:
	case VIDEO_FORMAT_UYVY:
		*h = 2; *v = 1;
		break;
	default: /* 4:4:4 and RGB formats */
		*h = 1; *v = 1;
		break;
	}
}

/* Returns true if converting from 'from' to 'to' is a lossless repack:
 * same color family (YUV or RGB), same chroma subsampling, same bit depth. */
static inline bool format_conversion_is_lossless(enum video_format from, enum video_format to)
{
	if (from == to)
		return true;
	/* Texture encoders may remap a requested format onto a different layout whose GPU
	 * conversion shaders perform a real same-fidelity transform. QSV HEVC delivers all
	 * 4:4:4 and RGB inputs as Y410: I444 is zero-extended from 8 to 10 bits and converted
	 * RGB->YUV in-shader; the RGB family (BGRA/RGBA/BGRX and the identity spellings
	 * GBRA/GBRP/GBR10/R10L) is repacked raw into the coded samples in GBR order (the component
	 * order the Identity matrix actually uses) with an Identity-matrix VUI, 8-bit values
	 * zero-extending into the 10-bit container losslessly. Accept these remaps; the generic
	 * rule below would reject them (color family and/or bit depth). */
	if (to == VIDEO_FORMAT_Y410 &&
	    (from == VIDEO_FORMAT_I444 || from == VIDEO_FORMAT_BGRA || from == VIDEO_FORMAT_RGBA ||
	     from == VIDEO_FORMAT_BGRX || from == VIDEO_FORMAT_GBRA || from == VIDEO_FORMAT_GBRP ||
	     from == VIDEO_FORMAT_GBR10 || from == VIDEO_FORMAT_R10L))
		return true;
	if (format_is_yuv(from) != format_is_yuv(to))
		return false;
	if (video_format_bit_depth(from) != video_format_bit_depth(to))
		return false;
	int fh, fv, th, tv;
	video_format_chroma_subsample(from, &fh, &fv);
	video_format_chroma_subsample(to, &th, &tv);
	return fh == th && fv == tv;
}

/* Returns true if 'target' requires MORE fidelity than 'base' can actually provide, i.e. the
 * conversion would only be a fake up-conversion (padded bit depth and/or interpolated chroma).
 * A target that is equal to or lower in fidelity than the base is fine (down-conversion). */
static inline bool format_needs_higher_fidelity(enum video_format base, enum video_format target)
{
	if (video_format_bit_depth(target) > video_format_bit_depth(base))
		return true;

	int bh, bv, th, tv;
	video_format_chroma_subsample(base, &bh, &bv);
	video_format_chroma_subsample(target, &th, &tv);
	/* smaller factor = finer (more samples); target finer than base => interpolated chroma */
	return th < bh || tv < bv;
}

static inline const char *get_video_format_name(enum video_format format)
{
	switch (format) {
	case VIDEO_FORMAT_I420:
		return "I420";
	case VIDEO_FORMAT_NV12:
		return "NV12";
	case VIDEO_FORMAT_I422:
		return "I422";
	case VIDEO_FORMAT_I210:
		return "I210";
	case VIDEO_FORMAT_YVYU:
		return "YVYU";
	case VIDEO_FORMAT_YUY2:
		return "YUY2";
	case VIDEO_FORMAT_UYVY:
		return "UYVY";
	case VIDEO_FORMAT_RGBA:
		return "RGBA";
	case VIDEO_FORMAT_BGRA:
		return "BGRA";
	case VIDEO_FORMAT_BGRX:
		return "BGRX";
	case VIDEO_FORMAT_I444:
		return "I444";
	case VIDEO_FORMAT_I412:
		return "I412";
	case VIDEO_FORMAT_Y800:
		return "Y800";
	case VIDEO_FORMAT_BGR3:
		return "BGR3";
	case VIDEO_FORMAT_I40A:
		return "I40A";
	case VIDEO_FORMAT_I42A:
		return "I42A";
	case VIDEO_FORMAT_YUVA:
		return "YUVA";
	case VIDEO_FORMAT_YA2L:
		return "YA2L";
	case VIDEO_FORMAT_AYUV:
		return "AYUV";
	case VIDEO_FORMAT_I010:
		return "I010";
	case VIDEO_FORMAT_P010:
		return "P010";
	case VIDEO_FORMAT_P216:
		return "P216";
	case VIDEO_FORMAT_P416:
		return "P416";
	case VIDEO_FORMAT_V210:
		return "v210";
	case VIDEO_FORMAT_R10L:
		return "R10l";
	case VIDEO_FORMAT_GBRA:
		return "GBRA";
	case VIDEO_FORMAT_Y410:
		return "Y410";
	case VIDEO_FORMAT_GBR10:
		return "GBR10";
	case VIDEO_FORMAT_R10P:
		return "R10p";
	case VIDEO_FORMAT_YUV420P12:
		return "YUV420P12";
	case VIDEO_FORMAT_YUV422P12:
		return "YUV422P12";
	case VIDEO_FORMAT_YUV444P12:
		return "YUV444P12";
	case VIDEO_FORMAT_GBRP12:
		return "GBRP12";
	case VIDEO_FORMAT_GBRP:
		return "GBRP";
	case VIDEO_FORMAT_YUV444P10:
		return "YUV444P10";
	case VIDEO_FORMAT_RGBA16F:
		return "RGBA16F";
	case VIDEO_FORMAT_NONE:;
	}

	return "None";
}

static inline const char *get_video_colorspace_name(enum video_colorspace cs)
{
	switch (cs) {
	case VIDEO_CS_DEFAULT:
	case VIDEO_CS_709:
		return "Rec. 709";
	case VIDEO_CS_SRGB:
		return "sRGB";
	case VIDEO_CS_601:
		return "Rec. 601";
	case VIDEO_CS_2100_PQ:
		return "Rec. 2100 (PQ)";
	case VIDEO_CS_2100_HLG:
		return "Rec. 2100 (HLG)";
	}

	return "Unknown";
}

static inline enum video_range_type resolve_video_range(enum video_format format, enum video_range_type range)
{
	if (range == VIDEO_RANGE_DEFAULT) {
		range = format_is_yuv(format) ? VIDEO_RANGE_PARTIAL : VIDEO_RANGE_FULL;
	}

	return range;
}

static inline const char *get_video_range_name(enum video_format format, enum video_range_type range)
{
	range = resolve_video_range(format, range);
	return range == VIDEO_RANGE_FULL ? "Full" : "Partial";
}

enum video_scale_type {
	VIDEO_SCALE_DEFAULT,
	VIDEO_SCALE_POINT,
	VIDEO_SCALE_FAST_BILINEAR,
	VIDEO_SCALE_BILINEAR,
	VIDEO_SCALE_BICUBIC,
};

struct video_scale_info {
	enum video_format format;
	uint32_t width;
	uint32_t height;
	enum video_range_type range;
	enum video_colorspace colorspace;
};

EXPORT enum video_format video_format_from_fourcc(uint32_t fourcc);

EXPORT bool video_format_get_parameters(enum video_colorspace color_space, enum video_range_type range,
					float matrix[16], float min_range[3], float max_range[3]);
EXPORT bool video_format_get_parameters_for_format(enum video_colorspace color_space, enum video_range_type range,
						   enum video_format format, float matrix[16], float min_range[3],
						   float max_range[3]);

#define VIDEO_OUTPUT_SUCCESS 0
#define VIDEO_OUTPUT_INVALIDPARAM -1
#define VIDEO_OUTPUT_FAIL -2

EXPORT int video_output_open(video_t **video, struct video_output_info *info);
EXPORT void video_output_close(video_t *video);

EXPORT bool video_output_connect(video_t *video, const struct video_scale_info *conversion,
				 void (*callback)(void *param, struct video_data *frame), void *param);
EXPORT bool video_output_connect2(video_t *video, const struct video_scale_info *conversion,
				  uint32_t frame_rate_divisor, void (*callback)(void *param, struct video_data *frame),
				  void *param);
EXPORT void video_output_disconnect(video_t *video, void (*callback)(void *param, struct video_data *frame),
				    void *param);
EXPORT bool video_output_disconnect2(video_t *video, void (*callback)(void *param, struct video_data *frame),
				     void *param);

// Updates the frame rate divisor of an existing raw connection (identified by callback/param), so that live
// per-connection frame rates can be changed while running. The new divisor applies starting with the next frame.
EXPORT bool video_output_set_frame_rate_divisor(video_t *video, uint32_t frame_rate_divisor,
		void (*callback)(void *param, struct video_data *frame), void *param);

// Stages a frame-rate divisor change for an existing raw connection (identified by callback/param) so that it is
// applied inline by the video thread on the next frame it processes. Unlike video_output_set_frame_rate_divisor this
// takes no lock, so it may be called from within that connection's own callback (which already runs under the input
// lock in video_output_cur_frame) without deadlocking. Used to apply a live per-track rate change exactly on a shared
// keyframe boundary (see obs_encoder_set_frame_rate_divisor_at_pts).
EXPORT void video_output_set_pending_frame_rate_divisor(video_t *video, uint32_t frame_rate_divisor,
		void (*callback)(void *param, struct video_data *frame), void *param);

EXPORT bool video_output_active(const video_t *video);

EXPORT const struct video_output_info *video_output_get_info(const video_t *video);
EXPORT bool video_output_lock_frame(video_t *video, struct video_frame *frame, int count, uint64_t timestamp);
EXPORT void video_output_unlock_frame(video_t *video);
EXPORT uint64_t video_output_get_frame_time(const video_t *video);
EXPORT void video_output_stop(video_t *video);
EXPORT bool video_output_stopped(video_t *video);

EXPORT enum video_format video_output_get_format(const video_t *video);
EXPORT uint32_t video_output_get_width(const video_t *video);
EXPORT uint32_t video_output_get_height(const video_t *video);
EXPORT double video_output_get_frame_rate(const video_t *video);

EXPORT uint32_t video_output_get_skipped_frames(const video_t *video);
EXPORT uint32_t video_output_get_total_frames(const video_t *video);

// Frame counters of a single raw connection, identified by callback/param like the divisor setters above: the frames
// actually handed to that connection and the frames its frame-rate divisor skipped. Delivery-lag skips are not part
// of this pair - they belong to the mix (video_output_get_skipped_frames), because the video-io thread serves every
// connection of a mix in one pass, so a frame lost to a full cache was lost by all of its consumers at once.
EXPORT bool video_output_get_connection_frames(video_t *video, void (*callback)(void *param, struct video_data *frame),
					       void *param, uint64_t *offered_frames, uint64_t *decimated_frames);

extern void video_output_inc_texture_encoders(video_t *video);
extern void video_output_dec_texture_encoders(video_t *video);
extern void video_output_inc_texture_frames(video_t *video);
extern void video_output_inc_texture_skipped_frames(video_t *video);

extern video_t *video_output_create_with_frame_rate_divisor(video_t *video, uint32_t divisor);
extern void video_output_free_frame_rate_divisor(video_t *video);

#ifdef __cplusplus
}
#endif
