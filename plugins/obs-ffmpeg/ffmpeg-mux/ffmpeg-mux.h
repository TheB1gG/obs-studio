/*
 * Copyright (c) 2023 Lain Bailey <lain@obsproject.com>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

enum ffm_packet_type {
	FFM_PACKET_VIDEO,
	FFM_PACKET_AUDIO,
	FFM_PACKET_CHANGE_FILE,
};

#define FFM_SUCCESS 0
#define FFM_ERROR -1
#define FFM_UNSUPPORTED -2

/* The video tracks one muxer run can carry.
 *
 * WHY IT IS HERE AND NOT READ FROM LIBOBS. This header is the one file the plugin and the helper
 * process share: the helper links no libobs, so MAX_OUTPUT_VIDEO_ENCODERS (libobs/obs-output.h) is
 * invisible to it, and the plugin needs the same bound for the argv blocks it writes and the
 * arrays the helper sizes by it. Raising one and not the other sends the helper a parameter block
 * it has nowhere to put, which is a refusal at the next recording start with no clue in it.
 *
 * The plugin clamps against MAX_OUTPUT_VIDEO_ENCODERS too, so the two stay honest: keeping this at
 * or below that number is what makes the plugin's clamping a no-op rather than a dropped track. */
#define FFM_MAX_VIDEO_TRACKS 10

struct ffm_packet_info {
	int64_t pts;
	int64_t dts;
	uint32_t size;
	uint32_t index;
	enum ffm_packet_type type;
	bool keyframe;
};
