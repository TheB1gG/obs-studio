#pragma once

#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>

// Most of this file shouldnt be accessed from C.
#ifdef __cplusplus
extern "C" {
#endif // __cplusplus

enum qsv_codec {
	QSV_CODEC_AVC,
	QSV_CODEC_AV1,
	QSV_CODEC_HEVC,
	QSV_CODEC_VP9,
};

/* Runtime-probed VP9 encoder capabilities for a single QSV adapter.
 *
 * Populated by probing the actual MFX/oneVPL runtime (see obs-qsv-test.cpp on
 * Windows) rather than from static platform tables. Each profile/format combo is
 * probed independently with LowPower=ON so that one failing profile never masks
 * the others (spec §13-§16). Fields that have not yet been queried/verified keep
 * their zero/false default and must not be exposed in the UI until they actually
 * are (spec §5, §31). */
struct vp9_caps {
	bool encoder_supported; /* true if ANY profile probe succeeded */

	/* Per-profile / per-format capability (each probed independently). */
	bool profile0_nv12_8bit;  /* VP9 Profile 0: 8-bit  4:2:0 (NV12)   */
	bool profile1_ayuv_8bit;  /* VP9 Profile 1: 8-bit  4:4:4 (AYUV)   */
	bool profile2_p010_10bit; /* VP9 Profile 2: 10-bit 4:2:0 (P010)   */
	bool profile3_y410_10bit; /* VP9 Profile 3: 10-bit 4:4:4 (Y410)   */

	/* Max encoded resolution. 0 = not determined / no known limit enforced. */
	uint32_t max_width;
	uint32_t max_height;

	/* Extensible -- populated by future capability detection only. */
	bool tile_support;
	uint32_t max_tile_rows;
	uint32_t max_tile_columns;
	bool scenario_live_streaming;
	bool frame_size_tolerance;
	bool max_frame_size;
	bool segmentation;
	bool skip_frame;
	uint32_t max_reference_frames;
};

/* Runtime-probed 4:4:4 / identity-RGB capability of a single QSV adapter.
 *
 * Same contract as struct vp9_caps above, and for the same reason: a colour format is offered in
 * the standard "Color Format" dropdown (libobs' add_encoder_color_properties), mapped by the
 * plugin's get_video_info, and accepted by obs_qsv_create() only when the MFX/oneVPL runtime has
 * ANSWERED for it on this adapter. A field that was never queried, or that the query refused,
 * stays false and therefore stays unoffered - the offer is never wider than the delivery.
 *
 * What is probed is the request the encoder really makes (QSV_Encoder_Internal.cpp's
 * video_fmt_y410 branch and obs_qsv11.c's REXT derivation): the codec id, MFX_PROFILE_HEVC_REXT
 * for HEVC, MFX_FOURCC_Y410 with MFX_CHROMAFORMAT_YUV444, 10-bit, Shift = 0. Y410 is the single
 * carrier every 4:4:4 and identity-RGB ask of this plugin rides, 8-bit values included (they
 * zero-extend into the 10-bit container), so one bit per codec is the whole question. */
struct rgb444_caps {
	bool hevc_y410; /* HEVC REXT + Y410 4:4:4: gates I444/Y410 and the BGRA/GBRA/GBRP/GBR10/R10L family */
	bool avc_y410;  /* AVC + Y410 4:4:4. The MFX API exposes no 4:4:4 AVC profile (mfxstructures.h
	                 * stops at MFX_PROFILE_AVC_HIGH_422), so this answers false on every adapter
	                 * today and H.264 therefore offers no RGB entry. Probed rather than asserted:
	                 * a driver that ever returns success for it turns the offer on through the one
	                 * predicate (qsv_444_carrier_supported), and the profile question it would then
	                 * raise is named beside that predicate. */
};

struct adapter_info {
	bool is_intel;
	bool is_dgpu;
	bool supports_av1;
	bool supports_hevc;
	bool supports_vp9;
	struct vp9_caps vp9;    /* runtime-probed VP9 profile/format capabilities */
	struct rgb444_caps rgb; /* runtime-probed 4:4:4 / identity-RGB capabilities */
};

#define MAX_ADAPTERS 10
extern struct adapter_info adapters[MAX_ADAPTERS];
extern size_t adapter_count;
extern size_t adapter_index;

void util_cpuid(int cpuinfo[4], int flags);
void check_adapters(struct adapter_info *adapters, size_t *adapter_count);

#ifdef __cplusplus
}

#include <vpl/mfxvideo++.h>
#include <vpl/mfxdispatcher.h>

constexpr inline int INTEL_VENDOR_ID = 0x8086;

// =================================================================
// OS-specific definitions of types, macro, etc...
// The following should be defined:
//  - mfxTime
//  - MSDK_FOPEN
//  - MSDK_SLEEP
#if defined(_WIN32) || defined(_WIN64)
#include "bits/windows_defs.h"
#elif defined(__linux__)
#include "bits/linux_defs.h"
#endif

// =================================================================
// Helper macro definitions...
#define MSDK_PRINT_RET_MSG(ERR)                          \
	{                                                \
		PrintErrString(ERR, __FILE__, __LINE__); \
	}
#define MSDK_CHECK_RESULT(P, X, ERR)             \
	{                                        \
		if ((X) > (P)) {                 \
			MSDK_PRINT_RET_MSG(ERR); \
			return ERR;              \
		}                                \
	}
#define MSDK_CHECK_POINTER(P, ERR)               \
	{                                        \
		if (!(P)) {                      \
			MSDK_PRINT_RET_MSG(ERR); \
			return ERR;              \
		}                                \
	}
#define MSDK_CHECK_ERROR(P, X, ERR)              \
	{                                        \
		if ((X) == (P)) {                \
			MSDK_PRINT_RET_MSG(ERR); \
			return ERR;              \
		}                                \
	}
#define MSDK_IGNORE_MFX_STS(P, X)         \
	{                                 \
		if ((X) == (P)) {         \
			P = MFX_ERR_NONE; \
		}                         \
	}
#define MSDK_BREAK_ON_ERROR(P)           \
	{                                \
		if (MFX_ERR_NONE != (P)) \
			break;           \
	}
#define MSDK_SAFE_DELETE_ARRAY(P)   \
	{                           \
		if (P) {            \
			delete[] P; \
			P = NULL;   \
		}                   \
	}
#define MSDK_ALIGN32(X) (((mfxU32)((X) + 31)) & (~(mfxU32)31))
#define MSDK_ALIGN16(value) (((value + 15) >> 4) << 4)
#define MSDK_SAFE_RELEASE(X)          \
	{                             \
		if (X) {              \
			X->Release(); \
			X = NULL;     \
		}                     \
	}
#define MSDK_MAX(A, B) (((A) > (B)) ? (A) : (B))

// Usage of the following two macros are only required for certain Windows DirectX11 use cases
#define WILL_READ 0x1000
#define WILL_WRITE 0x2000

// =================================================================
// Intel VPL memory allocator entrypoints....
// Implementation of this functions is OS/Memory type specific.
mfxStatus simple_alloc(mfxHDL pthis, mfxFrameAllocRequest *request, mfxFrameAllocResponse *response);
mfxStatus simple_lock(mfxHDL pthis, mfxMemId mid, mfxFrameData *ptr);
mfxStatus simple_unlock(mfxHDL pthis, mfxMemId mid, mfxFrameData *ptr);
mfxStatus simple_gethdl(mfxHDL pthis, mfxMemId mid, mfxHDL *handle);
mfxStatus simple_free(mfxHDL pthis, mfxFrameAllocResponse *response);
mfxStatus simple_copytex(mfxHDL pthis, mfxMemId mid, void *tex, mfxU64 lock_key, mfxU64 *next_key);

// =================================================================
// Utility functions, not directly tied to VPL functionality
//

void PrintErrString(int err, const char *filestr, int line);

// LoadRawFrame: Reads raw frame from YUV file (YV12) into NV12 surface
// - YV12 is a more common format for YUV files than NV12 (therefore the conversion during read and write)
// - For the simulation case (fSource = NULL), the surface is filled with default image data
// LoadRawRGBFrame: Reads raw RGB32 frames from file into RGB32 surface
// - For the simulation case (fSource = NULL), the surface is filled with default image data

mfxStatus LoadRawFrame(mfxFrameSurface1 *pSurface, FILE *fSource);
mfxStatus LoadRawRGBFrame(mfxFrameSurface1 *pSurface, FILE *fSource);

// Write raw YUV (NV12) surface to YUV (YV12) file
mfxStatus WriteRawFrame(mfxFrameSurface1 *pSurface, FILE *fSink);

// Write bit stream data for frame to file
mfxStatus WriteBitStreamFrame(mfxBitstream *pMfxBitstream, FILE *fSink);
// Read bit stream data from file. Stream is read as large chunks (= many frames)
mfxStatus ReadBitStreamData(mfxBitstream *pBS, FILE *fSource);

void ClearYUVSurfaceSysMem(mfxFrameSurface1 *pSfc, mfxU16 width, mfxU16 height);
void ClearYUVSurfaceVMem(mfxMemId memId);
void ClearRGBSurfaceVMem(mfxMemId memId);

// Get free raw frame surface
int GetFreeSurfaceIndex(mfxFrameSurface1 **pSurfacesPool, mfxU16 nPoolSize);

// For use with asynchronous task management
typedef struct {
	mfxBitstream mfxBS;
	mfxSyncPoint syncp;
	uint64_t submitted_ts; /* MFX-space timestamp (qsvPTS) assigned when this slot's
	                        * frame was submitted via Encode/Encode_tex. The driver may
	                        * restart its internal timestamp base after Reset()/Init(),
	                        * so delivered packets carry the value we actually sent -
	                        * see qsv_fix_timestamps() in obs-qsv11.c. */
} Task;

// Get free task
int GetFreeTaskIndex(Task *pTaskPool, mfxU16 nPoolSize);

// Initialize Intel VPL Session, device/display and memory manager
mfxStatus Initialize(mfxVersion ver, mfxSession *pSession, mfxFrameAllocator *pmfxAllocator, mfxHDL *deviceHandle,
		     bool bCreateSharedHandles, enum qsv_codec codec, void **data);

// Release global shared resources (device/display)
void Release();
// Release per session resources
void ReleaseSessionData(void *data);

// Convert frame type to string
char mfxFrameTypeString(mfxU16 FrameType);

void mfxGetTime(mfxTime *timestamp);

//void mfxInitTime();  might need this for Windows
double TimeDiffMsec(mfxTime tfinish, mfxTime tstart);

#endif // __cplusplus
