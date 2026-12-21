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

#include <obs.h>
#include <stdio.h>
#include <util/dstr.h>
#include <util/array-serializer.h>
#include "flv-mux.h"
#include "obs-output-ver.h"
#include "rtmp-helpers.h"

/* TODO: FIXME: this is currently hard-coded to h264 and aac!  ..not that we'll
 * use anything else for a long time. */

//#define DEBUG_TIMESTAMPS
//#define WRITE_FLV_HEADER

#define AUDIODATA_AAC 10.0

#define AUDIO_FRAMETYPE_OFFSET 4
#define VIDEO_FRAMETYPE_OFFSET 4

enum video_frametype_t {
	FT_KEY = 1 << VIDEO_FRAMETYPE_OFFSET,
	FT_INTER = 2 << VIDEO_FRAMETYPE_OFFSET,
};

// Y2023 spec
const uint8_t AUDIO_HEADER_EX = 9 << AUDIO_FRAMETYPE_OFFSET;
enum audio_packet_type_t {
	AUDIO_PACKETTYPE_SEQ_START = 0,
	AUDIO_PACKETTYPE_FRAMES = 1,
	AUDIO_PACKETTYPE_MULTICHANNEL_CONFIG = 4,
	AUDIO_PACKETTYPE_MULTITRACK = 5,
};

const uint8_t FRAME_HEADER_EX = 8 << VIDEO_FRAMETYPE_OFFSET;
enum packet_type_t {
	PACKETTYPE_SEQ_START = 0,
	PACKETTYPE_FRAMES = 1,
	PACKETTYPE_SEQ_END = 2,
	PACKETTYPE_FRAMESX = 3,
	PACKETTYPE_METADATA = 4,
	PACKETTYPE_MPEG2TS_SEQ_START = 5,
	PACKETTYPE_MULTITRACK = 6
};

enum multitrack_type_t {
	MULTITRACKTYPE_ONE_TRACK = 0x00,
	MULTITRACKTYPE_MANY_TRACKS = 0x10,
	MULTITRACKTYPE_MANY_TRACKS_MANY_CODECS = 0x20,
};

enum datatype_t {
	DATA_TYPE_NUMBER = 0,
	DATA_TYPE_STRING = 2,
	DATA_TYPE_OBJECT = 3,
	DATA_TYPE_OBJECT_END = 9,
};

static void s_wa4cc(struct serializer *s, enum audio_id_t id)
{
	switch (id) {
	case AUDIO_CODEC_NONE:
		assert(0 && "Tried to serialize AUDIO_CODEC_NONE");
		break;

	case AUDIO_CODEC_AAC:
		s_w8(s, 'm');
		s_w8(s, 'p');
		s_w8(s, '4');
		s_w8(s, 'a');
		break;

	case AUDIO_CODEC_OPUS:
		s_w8(s, 'O');
		s_w8(s, 'p');
		s_w8(s, 'u');
		s_w8(s, 's');
		break;

	case AUDIO_CODEC_FLAC:
		s_w8(s, 'f');
		s_w8(s, 'L');
		s_w8(s, 'a');
		s_w8(s, 'C');
		break;
	}
}

static void s_w4cc(struct serializer *s, enum video_id_t id)
{
	switch (id) {
	case CODEC_NONE:
		assert(0 && "Tried to serialize CODEC_NONE");
		break;

	case CODEC_AV1:
		s_w8(s, 'a');
		s_w8(s, 'v');
		s_w8(s, '0');
		s_w8(s, '1');
		break;
	case CODEC_HEVC:
#ifdef ENABLE_HEVC
		s_w8(s, 'h');
		s_w8(s, 'v');
		s_w8(s, 'c');
		s_w8(s, '1');
		break;
#else
		assert(0);
#endif
	case CODEC_H264:
		s_w8(s, 'a');
		s_w8(s, 'v');
		s_w8(s, 'c');
		s_w8(s, '1');
		break;
	case CODEC_VP9:
		s_w8(s, 'v');
		s_w8(s, 'p');
		s_w8(s, '0');
		s_w8(s, '9');
		break;
	}
}

static void s_wstring(struct serializer *s, const char *str)
{
	size_t len = strlen(str);
	s_wb16(s, (uint16_t)len);
	s_write(s, str, len);
}

static inline void s_wtimestamp(struct serializer *s, int32_t i32)
{
	s_wb24(s, (uint32_t)(i32 & 0xFFFFFF));
	s_w8(s, (uint32_t)(i32 >> 24) & 0x7F);
}

static inline double encoder_bitrate(obs_encoder_t *encoder)
{
	obs_data_t *settings = obs_encoder_get_settings(encoder);
	double bitrate = obs_data_get_double(settings, "bitrate");

	obs_data_release(settings);
	return bitrate;
}

static const double VIDEODATA_AVCVIDEOPACKET = 7.0;
// Additional FLV onMetaData values for Enhanced RTMP/FLV
static const double VIDEODATA_AV1VIDEOPACKET = 1635135537.0; // FourCC "av01"
#ifdef ENABLE_HEVC
static const double VIDEODATA_HEVCVIDEOPACKET = 1752589105.0; // FourCC "hvc1"
#endif

static inline double encoder_video_codec(obs_encoder_t *encoder)
{
	const char *codec = obs_encoder_get_codec(encoder);

	if (strcmp(codec, "h264") == 0)
		return VIDEODATA_AVCVIDEOPACKET;
	if (strcmp(codec, "av1") == 0)
		return VIDEODATA_AV1VIDEOPACKET;
#ifdef ENABLE_HEVC
	if (strcmp(codec, "hevc") == 0)
		return VIDEODATA_HEVCVIDEOPACKET;
#endif

	return 0.0;
}

/*
 * This is based on the position of `duration` and `fileSize` in
 * `build_flv_meta_data` relative to the beginning of the file
 * to allow `write_file_info` to overwrite these two fields once
 * the file is finalized.
 */
#define FLV_INFO_SIZE_OFFSET 58

void write_file_info(FILE *file, int64_t duration_ms, int64_t size)
{
	char buf[64];
	char *enc = buf;
	char *end = enc + sizeof(buf);

	fseek(file, FLV_INFO_SIZE_OFFSET, SEEK_SET);

	enc_num_val(&enc, end, "duration", (double)duration_ms / 1000.0);
	enc_num_val(&enc, end, "fileSize", (double)size);

	fwrite(buf, 1, enc - buf, file);
}

static double audio_codec_metadata_value(enum audio_id_t codec)
{
	switch (codec) {
	case AUDIO_CODEC_AAC:
		return AUDIODATA_AAC;
	case AUDIO_CODEC_OPUS:
		/* "Opus" as big-endian FourCC: 0x4F707573 */
		return 1332770163.0;
	case AUDIO_CODEC_FLAC:
		/* "fLaC" as big-endian FourCC: 0x664C6143 */
		return 1718459395.0;
	case AUDIO_CODEC_NONE:
	default:
		return AUDIODATA_AAC;
	}
}

static void build_flv_meta_data(obs_output_t *context, uint8_t **output, size_t *size)
{
	obs_encoder_t *vencoder = obs_output_get_video_encoder(context);
	obs_encoder_t *aencoder = obs_output_get_audio_encoder(context, 0);
	video_t *video = obs_encoder_video(vencoder);
	audio_t *audio = obs_encoder_audio(aencoder);
	const struct video_output_info *video_info = video_output_get_info(video);
	double framerate = video_info ? (double)video_info->fps_num / (double)video_info->fps_den : 0.0;
	char buf[4096];
	char *enc = buf;
	char *end = enc + sizeof(buf);
	struct dstr encoder_name = {0};

	enc_str(&enc, end, "@setDataFrame");
	enc_str(&enc, end, "onMetaData");

	*enc++ = AMF_ECMA_ARRAY;
	enc = AMF_EncodeInt32(enc, end, 20);

	enc_num_val(&enc, end, "duration", 0.0);
	enc_num_val(&enc, end, "fileSize", 0.0);

	enc_num_val(&enc, end, "width", (double)obs_encoder_get_width(vencoder));
	enc_num_val(&enc, end, "height", (double)obs_encoder_get_height(vencoder));

	enc_num_val(&enc, end, "videocodecid", encoder_video_codec(vencoder));
	enc_num_val(&enc, end, "videodatarate", encoder_bitrate(vencoder));
	enc_num_val(&enc, end, "framerate", framerate);

	enum audio_id_t acodec = to_audio_type(obs_encoder_get_codec(aencoder));
	enc_num_val(&enc, end, "audiocodecid", audio_codec_metadata_value(acodec));
	enc_num_val(&enc, end, "audiodatarate", encoder_bitrate(aencoder));
	enc_num_val(&enc, end, "audiosamplerate", (double)obs_encoder_get_sample_rate(aencoder));
	enc_num_val(&enc, end, "audiosamplesize", 16.0);
	enc_num_val(&enc, end, "audiochannels", (double)audio_output_get_channels(audio));

	enc_bool_val(&enc, end, "stereo", audio_output_get_channels(audio) == 2);
	enc_bool_val(&enc, end, "2.1", audio_output_get_channels(audio) == 3);
	enc_bool_val(&enc, end, "3.1", audio_output_get_channels(audio) == 4);
	enc_bool_val(&enc, end, "4.0", audio_output_get_channels(audio) == 4);
	enc_bool_val(&enc, end, "4.1", audio_output_get_channels(audio) == 5);
	enc_bool_val(&enc, end, "5.1", audio_output_get_channels(audio) == 6);
	enc_bool_val(&enc, end, "7.1", audio_output_get_channels(audio) == 8);

	dstr_printf(&encoder_name, "%s (libobs version ", MODULE_NAME);

	dstr_cat(&encoder_name, obs_get_version_string());

	dstr_cat(&encoder_name, ")");

	enc_str_val(&enc, end, "encoder", encoder_name.array);
	dstr_free(&encoder_name);

	*enc++ = 0;
	*enc++ = 0;
	*enc++ = AMF_OBJECT_END;

	*size = enc - buf;
	*output = bmemdup(buf, *size);
}

static inline void write_previous_tag_size_without_header(struct serializer *s, uint32_t header_size)
{
	assert(serializer_get_pos(s) >= header_size);
	assert(serializer_get_pos(s) >= 11);

	/*
	 * From FLV file format specification version 10:
	 * Size of previous [current] tag, including its header.
	 * For FLV version 1 this value is 11 plus the DataSize of
	 * the previous [current] tag.
	 */
	s_wb32(s, (uint32_t)serializer_get_pos(s) - header_size);
}

static inline void write_previous_tag_size(struct serializer *s)
{
	write_previous_tag_size_without_header(s, 0);
}

void flv_meta_data(obs_output_t *context, uint8_t **output, size_t *size, bool write_header)
{
	struct array_output_data data;
	struct serializer s;
	uint8_t *meta_data = NULL;
	size_t meta_data_size;
	uint32_t start_pos;

	array_output_serializer_init(&s, &data);
	build_flv_meta_data(context, &meta_data, &meta_data_size);

	if (write_header) {
		s_write(&s, "FLV", 3);
		s_w8(&s, 1);
		s_w8(&s, 5);
		s_wb32(&s, 9);
		s_wb32(&s, 0);
	}

	start_pos = serializer_get_pos(&s);

	s_w8(&s, RTMP_PACKET_TYPE_INFO);

	s_wb24(&s, (uint32_t)meta_data_size);
	s_wb32(&s, 0);
	s_wb24(&s, 0);

	s_write(&s, meta_data, meta_data_size);

	write_previous_tag_size_without_header(&s, start_pos);

	*output = data.bytes.array;
	*size = data.bytes.num;

	bfree(meta_data);
}

#ifdef DEBUG_TIMESTAMPS
static int32_t last_time = 0;
#endif

static void flv_video(struct serializer *s, int32_t dts_offset, struct encoder_packet *packet, bool is_header)
{
	int32_t ct_offset_ms = get_ms_time(packet, packet->pts) - get_ms_time(packet, packet->dts);
	int32_t time_ms = get_ms_time(packet, packet->dts) - dts_offset;

	if (!packet->data || !packet->size)
		return;

	s_w8(s, RTMP_PACKET_TYPE_VIDEO);

#ifdef DEBUG_TIMESTAMPS
	blog(LOG_DEBUG, "Video: %lu", time_ms);

	if (last_time > time_ms)
		blog(LOG_DEBUG, "Non-monotonic");

	last_time = time_ms;
#endif

	s_wb24(s, (uint32_t)packet->size + 5);
	s_wb24(s, (uint32_t)time_ms);
	s_w8(s, (time_ms >> 24) & 0x7F);
	s_wb24(s, 0);

	/* these are the 5 extra bytes mentioned above */
	s_w8(s, packet->keyframe ? 0x17 : 0x27);
	s_w8(s, is_header ? 0 : 1);
	s_wb24(s, ct_offset_ms);
	s_write(s, packet->data, packet->size);

	write_previous_tag_size(s);
}

static void flv_audio(struct serializer *s, int32_t dts_offset, struct encoder_packet *packet, bool is_header)
{
	int32_t time_ms = get_ms_time(packet, packet->dts) - dts_offset;

	if (!packet->data || !packet->size)
		return;

	s_w8(s, RTMP_PACKET_TYPE_AUDIO);

#ifdef DEBUG_TIMESTAMPS
	blog(LOG_DEBUG, "Audio: %lu", time_ms);

	if (last_time > time_ms)
		blog(LOG_DEBUG, "Non-monotonic");

	last_time = time_ms;
#endif

	s_wb24(s, (uint32_t)packet->size + 2);
	s_wb24(s, (uint32_t)time_ms);
	s_w8(s, (time_ms >> 24) & 0x7F);
	s_wb24(s, 0);

	/* these are the two extra bytes mentioned above */
	s_w8(s, 0xaf);
	s_w8(s, is_header ? 0 : 1);
	s_write(s, packet->data, packet->size);

	write_previous_tag_size(s);
}

void flv_packet_mux(struct encoder_packet *packet, int32_t dts_offset, uint8_t **output, size_t *size, bool is_header)
{
	struct array_output_data data;
	struct serializer s;

	array_output_serializer_init(&s, &data);

	if (packet->type == OBS_ENCODER_VIDEO)
		flv_video(&s, dts_offset, packet, is_header);
	else
		flv_audio(&s, dts_offset, packet, is_header);

	*output = data.bytes.array;
	*size = data.bytes.num;
}

void flv_packet_audio_ex(struct encoder_packet *packet, enum audio_id_t codec_id, int32_t dts_offset, uint8_t **output,
			 size_t *size, int type, size_t idx)
{
	struct array_output_data data;
	struct serializer s;

	array_output_serializer_init(&s, &data);

	assert(packet->type == OBS_ENCODER_AUDIO);

	int32_t time_ms = get_ms_time(packet, packet->dts) - dts_offset;

	bool is_multitrack = idx > 0;

	if (!packet->data || !packet->size)
		return;

	int header_metadata_size = 5; // w8+wa4cc
	if (is_multitrack)
		header_metadata_size += 2; // w8 + w8

	s_w8(&s, RTMP_PACKET_TYPE_AUDIO);

#ifdef DEBUG_TIMESTAMPS
	blog(LOG_DEBUG, "Audio: %lu", time_ms);

	if (last_time > time_ms)
		blog(LOG_DEBUG, "Non-monotonic");

	last_time = time_ms;
#endif

	s_wb24(&s, (uint32_t)packet->size + header_metadata_size);
	s_wb24(&s, (uint32_t)time_ms);
	s_w8(&s, (time_ms >> 24) & 0x7F);
	s_wb24(&s, 0);

	s_w8(&s, AUDIO_HEADER_EX | (is_multitrack ? AUDIO_PACKETTYPE_MULTITRACK : type));
	if (is_multitrack) {
		s_w8(&s, MULTITRACKTYPE_ONE_TRACK | type);
		s_wa4cc(&s, codec_id);
		s_w8(&s, (uint8_t)idx);
	} else {
		s_wa4cc(&s, codec_id);
	}

	s_write(&s, packet->data, packet->size);

	write_previous_tag_size(&s);

	*output = data.bytes.array;
	*size = data.bytes.num;
}

// Y2023 spec
void flv_packet_ex(struct encoder_packet *packet, enum video_id_t codec_id, int32_t dts_offset, uint8_t **output,
		   size_t *size, int type, size_t idx)
{
	struct array_output_data data;
	struct serializer s;
	array_output_serializer_init(&s, &data);

	assert(packet->type == OBS_ENCODER_VIDEO);

	int32_t time_ms = get_ms_time(packet, packet->dts) - dts_offset;

	bool is_multitrack = idx > 0;

	// packet head
	int header_metadata_size = 5; // w8+w4cc
	// 3 extra bytes for composition time offset
	if ((codec_id == CODEC_H264 || codec_id == CODEC_HEVC) && type == PACKETTYPE_FRAMES) {
		header_metadata_size += 3; // w24
	}
	if (is_multitrack)
		header_metadata_size += 2; // w8+w8

	s_w8(&s, RTMP_PACKET_TYPE_VIDEO);
	s_wb24(&s, (uint32_t)packet->size + header_metadata_size);
	s_wtimestamp(&s, time_ms);
	s_wb24(&s, 0); // always 0

	uint8_t frame_type = packet->keyframe ? FT_KEY : FT_INTER;

	/*
	 * We only explicitly emit trackIds iff idx > 0.
	 * The default trackId is 0.
	 */
	if (is_multitrack) {
		s_w8(&s, FRAME_HEADER_EX | PACKETTYPE_MULTITRACK | frame_type);
		s_w8(&s, MULTITRACKTYPE_ONE_TRACK | type);
		s_w4cc(&s, codec_id);
		// trackId
		s_w8(&s, (uint8_t)idx);
	} else {
		s_w8(&s, FRAME_HEADER_EX | type | frame_type);
		s_w4cc(&s, codec_id);
	}

	// H.264/HEVC composition time offset
	if ((codec_id == CODEC_H264 || codec_id == CODEC_HEVC) && type == PACKETTYPE_FRAMES) {
		int32_t ct_offset_ms = get_ms_time(packet, packet->pts) - get_ms_time(packet, packet->dts);
		s_wb24(&s, ct_offset_ms);
	}

	// packet data
	s_write(&s, packet->data, packet->size);

	// packet tail
	write_previous_tag_size(&s);

	*output = data.bytes.array;
	*size = data.bytes.num;
}

void flv_packet_start(struct encoder_packet *packet, enum video_id_t codec, uint8_t **output, size_t *size, size_t idx)
{
	flv_packet_ex(packet, codec, 0, output, size, PACKETTYPE_SEQ_START, idx);
}

// SEQ_START with an explicit dts offset - used to re-emit a track's codec header mid-stream
// (e.g. after an NVENC live-resolution change), where the tag must carry the current stream
// timestamp instead of the raw/unoffset value used for stream-start headers.
void flv_packet_start_ts(struct encoder_packet *packet, enum video_id_t codec, int32_t dts_offset, uint8_t **output,
			 size_t *size, size_t idx)
{
	flv_packet_ex(packet, codec, dts_offset, output, size, PACKETTYPE_SEQ_START, idx);
}

void flv_packet_frames(struct encoder_packet *packet, enum video_id_t codec, int32_t dts_offset, uint8_t **output,
		       size_t *size, size_t idx)
{
	int packet_type = PACKETTYPE_FRAMES;
	// PACKETTYPE_FRAMESX is an optimization to avoid sending composition
	// time offsets of 0. See Enhanced RTMP spec.
	if ((codec == CODEC_H264 || codec == CODEC_HEVC) && packet->dts == packet->pts)
		packet_type = PACKETTYPE_FRAMESX;
	flv_packet_ex(packet, codec, dts_offset, output, size, packet_type, idx);
}

void flv_packet_end(struct encoder_packet *packet, enum video_id_t codec, uint8_t **output, size_t *size, size_t idx)
{
	flv_packet_ex(packet, codec, 0, output, size, PACKETTYPE_SEQ_END, idx);
}

void flv_packet_audio_start(struct encoder_packet *packet, enum audio_id_t codec, uint8_t **output, size_t *size,
			    size_t idx)
{
	flv_packet_audio_ex(packet, codec, 0, output, size, AUDIO_PACKETTYPE_SEQ_START, idx);
}

void flv_packet_audio_frames(struct encoder_packet *packet, enum audio_id_t codec, int32_t dts_offset, uint8_t **output,
			     size_t *size, size_t idx)
{
	flv_packet_audio_ex(packet, codec, dts_offset, output, size, AUDIO_PACKETTYPE_FRAMES, idx);
}

void flv_packet_metadata(enum video_id_t codec_id, uint8_t **output, size_t *size, int bits_per_raw_sample,
			 uint8_t color_primaries, int color_trc, int color_space, int min_luminance, int max_luminance,
			 size_t idx)
{
	// metadata array
	struct array_output_data data;
	struct array_output_data metadata;
	struct serializer s;
	array_output_serializer_init(&s, &data);

	// metadata data array
	{
		struct serializer s;
		array_output_serializer_init(&s, &metadata);

		s_w8(&s, DATA_TYPE_STRING);
		s_wstring(&s, "colorInfo");
		s_w8(&s, DATA_TYPE_OBJECT);
		{
			// colorConfig:
			s_wstring(&s, "colorConfig");
			s_w8(&s, DATA_TYPE_OBJECT);
			{
				s_wstring(&s, "bitDepth");
				s_w8(&s, DATA_TYPE_NUMBER);
				s_wbd(&s, bits_per_raw_sample);

				s_wstring(&s, "colorPrimaries");
				s_w8(&s, DATA_TYPE_NUMBER);
				s_wbd(&s, color_primaries);

				s_wstring(&s, "transferCharacteristics");
				s_w8(&s, DATA_TYPE_NUMBER);
				s_wbd(&s, color_trc);

				s_wstring(&s, "matrixCoefficients");
				s_w8(&s, DATA_TYPE_NUMBER);
				s_wbd(&s, color_space);
			}
			s_w8(&s, 0);
			s_w8(&s, 0);
			s_w8(&s, DATA_TYPE_OBJECT_END);

			if (max_luminance != 0) {
				// hdrMdcv
				s_wstring(&s, "hdrMdcv");
				s_w8(&s, DATA_TYPE_OBJECT);
				{
					s_wstring(&s, "maxLuminance");
					s_w8(&s, DATA_TYPE_NUMBER);
					s_wbd(&s, max_luminance);

					s_wstring(&s, "minLuminance");
					s_w8(&s, DATA_TYPE_NUMBER);
					s_wbd(&s, min_luminance);
				}
				s_w8(&s, 0);
				s_w8(&s, 0);
				s_w8(&s, DATA_TYPE_OBJECT_END);
			}
		}
		s_w8(&s, 0);
		s_w8(&s, 0);
		s_w8(&s, DATA_TYPE_OBJECT_END);
	}

	bool is_multitrack = idx > 0;

	// packet head
	// w8+w4cc
	int header_metadata_size = 5;
	if (is_multitrack) {
		// w8+w8
		header_metadata_size += 2;
	}

	s_w8(&s, RTMP_PACKET_TYPE_VIDEO);
	s_wb24(&s, (uint32_t)metadata.bytes.num + header_metadata_size);
	s_wtimestamp(&s, 0);
	s_wb24(&s, 0); // always 0

	// packet ext header
	// these are the 5 extra bytes mentioned above
	s_w8(&s, FRAME_HEADER_EX | (is_multitrack ? PACKETTYPE_MULTITRACK : PACKETTYPE_METADATA));

	/*
	 * We only add explicitly emit trackIds iff idx > 0.
	 * The default trackId is 0.
	 */
	if (is_multitrack) {
		s_w8(&s, (uint8_t)MULTITRACKTYPE_ONE_TRACK | (uint8_t)PACKETTYPE_METADATA);
		s_w4cc(&s, codec_id);
		// trackId
		s_w8(&s, (uint8_t)idx);
	} else {
		s_w4cc(&s, codec_id);
	}

	// packet data
	s_write(&s, metadata.bytes.array, metadata.bytes.num);
	array_output_serializer_free(&metadata); // must be freed

	// packet tail
	write_previous_tag_size(&s);

	*output = data.bytes.array;
	*size = data.bytes.num;
}

/* ------------------------------------------------------------------------- */
/* VP9 enhanced-FLV / eRTMP sequence header (vpcC decoder configuration)     */
/*                                                                           */
/* QSV VP9 emits raw, self-contained frames and provides no IVF/decoder      */
/* extradata, so the muxer must synthesize the 'vpcC' record that FFmpeg     */
/* writes into the enhanced-FLV sequence-start tag (ff_isom_write_vpcc).     */
/* Without it, eRTMP servers reject the stream.                              */

// Approximate VP9 level from luma sample rate and picture size - mirrors
// FFmpeg's get_vp9_level() in libavformat/vpcc.c.
static int vp9_level_from(int width, int height, uint32_t fps_num, uint32_t fps_den)
{
	int picture_size = width * height;
	int64_t sample_rate;

	if (!fps_den)
		sample_rate = 0;
	else
		sample_rate = ((int64_t)picture_size * (int64_t)fps_num) / fps_den;

	if (picture_size <= 0)
		return 0;
	else if (sample_rate <= 829440 && picture_size <= 36864)
		return 10;
	else if (sample_rate <= 2764800 && picture_size <= 73728)
		return 11;
	else if (sample_rate <= 4608000 && picture_size <= 122880)
		return 20;
	else if (sample_rate <= 9216000 && picture_size <= 245760)
		return 21;
	else if (sample_rate <= 20736000 && picture_size <= 552960)
		return 30;
	else if (sample_rate <= 36864000 && picture_size <= 983040)
		return 31;
	else if (sample_rate <= 83558400 && picture_size <= 2228224)
		return 40;
	else if (sample_rate <= 160432128 && picture_size <= 2228224)
		return 41;
	else if (sample_rate <= 311951360 && picture_size <= 8912896)
		return 50;
	else if (sample_rate <= 588251136 && picture_size <= 8912896)
		return 51;
	else if (sample_rate <= 1176502272 && picture_size <= 8912896)
		return 52;
	else if (sample_rate <= 1176502272 && picture_size <= 35651584)
		return 60;
	else if (sample_rate <= 2353004544 && picture_size <= 35651584)
		return 61;
	else if (sample_rate <= 4706009088 && picture_size <= 35651584)
		return 62;
	else
		return 0;
}

// Map an OBS colorspace to ISO/IEC 23091-2 primaries / transfer / matrix values,
// matching the onMetaData colorInfo mapping used elsewhere in this plugin.
static void vp9_color_info(enum video_colorspace cs, uint8_t *pri, uint8_t *trc, uint8_t *spc)
{
	switch (cs) {
	case VIDEO_CS_601:
		*pri = 6; // SMPTE 170M
		*trc = 6;
		*spc = 6;
		break;
	case VIDEO_CS_SRGB:
		*pri = 1;  // BT.709 primaries
		*trc = 13; // IEC 61966-2-1 (sRGB)
		*spc = 1;
		break;
	case VIDEO_CS_2100_PQ:
		*pri = 9;  // BT.2020
		*trc = 16; // SMPTE ST 2084 (PQ)
		*spc = 9;
		break;
	case VIDEO_CS_2100_HLG:
		*pri = 9;  // BT.2020
		*trc = 18; // ARIB STD-B67 (HLG)
		*spc = 9;
		break;
	case VIDEO_CS_DEFAULT:
	case VIDEO_CS_709:
	default:
		*pri = 1; // BT.709
		*trc = 1;
		*spc = 1;
		break;
	}
}

size_t flv_build_vp9_seq_header(uint8_t *dst, const struct video_output_info *info)
{
	if (!dst || !info)
		return 0;

	/* Profile, subsampling and bit depth all come from the mix this track encodes, never
	 * from a constant: the field used to hard-code "QSV VP9 streams are always 4:2:0" and
	 * derive the profile from the bit depth alone, which mis-described the software VP9
	 * (libvpx-vp9) - that encoder delivers 4:2:2/4:4:4 in 8/10/12 bits and planar RGB, and
	 * a vpcC saying 420/profile-0 over a profile-3 bitstream is the container contradicting
	 * the stream (AGENTS 9.20). VP9's own profile table is the law here: profile 0 = 420@8,
	 * 1 = 422/444@8, 2 = 420@10/12, 3 = 422/444@10/12 (libvpxenc cfg_vp9_pix_fmt). */
	int bit_depth = 8;
	int chroma; /* VPX_SUBSAMPLING_*: 0 = 4:2:0, 1 = 4:2:2, 2 = 4:4:4 */
	bool rgb_family = false;

	switch (info->format) {
	/* 4:2:0 */
	case VIDEO_FORMAT_I420:
	case VIDEO_FORMAT_NV12:
		chroma = 0;
		break;
	case VIDEO_FORMAT_I010:
	case VIDEO_FORMAT_P010:
		bit_depth = 10;
		chroma = 0;
		break;
	case VIDEO_FORMAT_YUV420P12:
		bit_depth = 12;
		chroma = 0;
		break;
	/* 4:2:2 (P216 is libobs' 10-bit semi-planar 4:2:2 carrier) */
	case VIDEO_FORMAT_I422:
		chroma = 1;
		break;
	case VIDEO_FORMAT_I210:
	case VIDEO_FORMAT_P216:
		bit_depth = 10;
		chroma = 1;
		break;
	case VIDEO_FORMAT_YUV422P12:
		bit_depth = 12;
		chroma = 1;
		break;
	/* 4:4:4, and the planar RGB carriers, which are 4:4:4-shaped with an identity matrix
	 * (I412 is libobs' 12-bit 4:4:4, video-io.h; the YUV444P10 spellings arrive from the
	 * shared dropdown and may be delivered 10-bit by a future carrier) */
	case VIDEO_FORMAT_I444:
		chroma = 2;
		break;
	case VIDEO_FORMAT_YUV444P10:
		bit_depth = 10;
		chroma = 2;
		break;
	case VIDEO_FORMAT_I412:
	case VIDEO_FORMAT_YUV444P12:
		bit_depth = 12;
		chroma = 2;
		break;
	case VIDEO_FORMAT_GBRP:
		chroma = 2;
		rgb_family = true;
		break;
	case VIDEO_FORMAT_R10P:
		bit_depth = 10;
		chroma = 2;
		rgb_family = true;
		break;
	case VIDEO_FORMAT_GBRP12:
		bit_depth = 12;
		chroma = 2;
		rgb_family = true;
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

	int level = vp9_level_from((int)info->width, (int)info->height, info->fps_num, info->fps_den);

	uint8_t pri = 0, trc = 0, spc = 0;
	if (rgb_family) {
		/* Identity matrix, unspecified primaries/transfer - the same triple the fork's
		 * other VP9 tag writers use for an RGB encode (mp4-mux-internal.h's
		 * preferred_colour_values: pri=2, trc=2, spc=0, full), so the sequence header
		 * cannot contradict the colr box or the Matroska Colour element. */
		pri = 2;
		trc = 2;
		spc = 0;
	} else {
		vp9_color_info(info->colorspace, &pri, &trc, &spc);
	}

	/* Raw RGB components are always full range (the VP9 colour config's color_range for an
	 * identity matrix); a YUV delivery takes what its mix says. */
	int full_range = (rgb_family || info->range == VIDEO_RANGE_FULL) ? 1 : 0;

	dst[0] = 1; // version
	dst[1] = 0; // flags (3 bytes, big-endian)
	dst[2] = 0;
	dst[3] = 0;
	dst[4] = (uint8_t)profile;
	dst[5] = (uint8_t)level;
	dst[6] = (uint8_t)((bit_depth << 4) | (chroma << 1) | full_range);
	dst[7] = pri;
	dst[8] = trc;
	dst[9] = spc;
	dst[10] = 0; // num_sub_streams (2 bytes, big-endian) - VP9 has none
	dst[11] = 0;

	return 12;
}
