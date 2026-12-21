# t82 - what we configure is what the container AND the bitstream both say (the colour-tag matrix).
#
# A recording carries its colour TWICE: once in the container (Matroska's Colour element, MP4's colr box, the
# TS descriptors) and once in the bitstream (the SPS VUI the encoder plugin writes). Two different pieces of
# code produce them, and until 2026-12-05 the ffmpeg muxer's per-track block asked the CANVAS for colour while
# the encoder asked its own settings: D:/obs/2026-12-05_16-10-53.mkv, whose definition named color_range=Full
# over a [Video] ColorRange=Partial canvas, came out with ColourRange=limited in the container and
# video_full_range_flag=1 in the HEVC SPS - one file tagged limited and full at the same time. The hybrid
# mp4/mov writer (mp4-mux-internal.h's get_colour_information) had the rule right all along, which is the
# other half of the symptom: the same configuration tagged correctly in one container and wrongly in another.
#
# So every cell measures THREE facts and requires all three to agree:
#
#     what the profile configured  ==  what the bitstream says  ==  what the container says
#
# and it measures them with the canvas deliberately set to the OPPOSITE of the definition (range and
# colourspace both, plus a YUV canvas behind an RGB definition). A writer that reads the session's canvas
# instead of its own encoder therefore cannot pass a single cell - which is what makes this a gate for the
# class of defect rather than a test of one file.
#
# Axes (tables below; the cross product is pruned by capability, never silently):
#   encoders   - every video encoder this box registers. An id the box does not have is a measured SKIP naming
#                the log line that said so, never a pass;
#   containers - every container a recording can be told to write: mkv/mp4/mov/flv/mpegts/hls through the
#                ffmpeg muxer, hybrid_mp4/hybrid_mov through OBS's own mp4-mux, and the Custom-FFmpeg writer;
#   combos     - the colour combinations, including the two the user named: full must be tagged full and never
#                full+limited, and an identity-RGB encode must be tagged identity/RGB with unspecified
#                primaries/transfer - not additionally as YUV with a colour matrix, which would describe data
#                that has no YUV transform at all;
#   styles     - how a definition carries that colour, because TWO routes are reachable: the definition's
#                top-level format/colorspace/range (ApplyEncoderShapeSize -> the obs_encoder_set_preferred_*
#                calls) and its settings.color_format/color_space/color_range (forwarded verbatim into the
#                encoder's settings, which libobs' apply_encoder_color_settings publishes the same way). This
#                case also makes an asymmetry visible: EncoderPool.cpp's video_formats table has no GBR*/RGB
#                spelling at all, so identity-RGB is reachable only through the settings route;
#   protocols  - -Protocols rtmp streams the same configuration into the local ingest and reads the tags off
#                what arrives, so the streaming side is scored as well.
#
# -Probe prints the measured table without asserting (the expectation aliases in this file were taken from
# those prints). -SelfTest re-scores a measured cell against a deliberately wrong expectation and FAILS unless
# the reader catches it: a matrix that cannot go red measures nothing.
#
# Tiers: quick = two encoder families x three containers x every combo each can reach (minutes);
#        full  = every encoder x every container x every combo (the overnight sweep).
param(
	[ValidateSet('quick', 'full')] [string]$Tier = 'quick',
	[string[]]$Encoders = @(),
	[string[]]$Containers = @(),
	[string[]]$Combos = @(),
	[string[]]$Styles = @(),
	[string[]]$Protocols = @(),
	[switch]$Probe,
	[switch]$SelfTest,
	[switch]$SkipRecording
)

. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

$caseName = 't82-colour-tag-matrix'

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the gate runs the rundir binary"
	pg_verdict $caseName
	exit $global:PGCODE
}
foreach ($tool in @('ffprobe', 'ffmpeg')) {
	if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
		pg_skip "$tool is not on PATH: a produced file's tags are this case's whole witness"
		pg_verdict $caseName
		exit $global:PGCODE
	}
}

# --- the tables ------------------------------------------------------------------------------------
# caps come from the encoder, not from a guess: ten_bit gates the 10-bit combos, rgb gates the identity-RGB
# combo (only a texture encoder can be handed an RGB delivery format - libobs offers a non-texture encoder
# NV12, plus P010 for a 10-bit codec, and nothing else), and es is what the elementary stream is copied out
# as so ffprobe reads the SPS/VUI itself rather than a container tag ('' = not extractable, container only).
$ENCODER_ROWS = @(
	@{ id = 'obs_x264'; codec = 'h264'; ten_bit = $false; rgb = $false; def_rgb = $true; rgb_def_format = 'BGRA'; rgb_def_format_10 = 'R10P'; es = 'h264'; family = 'cpu' },
	@{ id = 'obs_x265'; codec = 'hevc'; ten_bit = $true; rgb = $false; def_rgb = $true; rgb_def_format = 'BGRA'; rgb_def_format_10 = 'R10P'; es = 'hevc'; family = 'cpu'; bit12 = $true },
	@{ id = 'obs_nvenc_h264_tex'; codec = 'h264'; ten_bit = $false; rgb = $true; es = 'h264'; family = 'nv' },
	@{ id = 'obs_nvenc_hevc_tex'; codec = 'hevc'; ten_bit = $true; rgb = $true; es = 'hevc'; family = 'nv' },
	@{ id = 'obs_nvenc_av1_tex'; codec = 'av1'; ten_bit = $true; rgb = $true; es = ''; family = 'nv' },
	@{ id = 'obs_qsv11_v2'; codec = 'h264'; ten_bit = $false; rgb = $true; es = 'h264'; family = 'qsv' },
	@{ id = 'obs_qsv11_hevc'; codec = 'hevc'; ten_bit = $true; rgb = $true; es = 'hevc'; family = 'qsv' },
	@{ id = 'obs_qsv11_av1'; codec = 'av1'; ten_bit = $true; rgb = $true; es = ''; family = 'qsv' },
	@{ id = 'ffmpeg_svt_av1'; codec = 'av1'; ten_bit = $true; rgb = $false; es = ''; family = 'cpu' },
	# The software VP9 the fork added next to obs-x265: libvpx-vp9 reaches every container the
	# matrix walks (mkv/hybrid mp4/mov through the fork's own vp09 writer, flv through the Y2023
	# vp09 FourCC), spells its RGB request in the planar words its own parser speaks (GBRP/R10P,
	# the same identity carriers obs-x265 offers as BGRA/R10P), and canonicalises the semi-planar
	# dropdown names to the planar formats libvpx accepts. planar422 marks the layouts only a
	# software encoder is measured on: the hardware families have no 4:2:2 delivery in OBS.
	@{ id = 'libvpx_vp9'; codec = 'vp9'; ten_bit = $true; rgb = $true; def_rgb = $true; rgb_def_format = 'GBRP'; rgb_def_format_10 = 'R10P'; es = ''; family = 'cpu'; planar422 = $true }
)
# The writer column is the point of this axis: mkv/mp4/mov/flv/mpegts/hls are written by the ffmpeg muxer
# child process (the file this batch fixes), hybrid_mp4/hybrid_mov by OBS's own mp4-mux (the one that already
# had the rule right), and 'ffmpeg' by the Custom-FFmpeg writer (the third container, fixed in the same round).
# A bug in one writer must not be able to hide behind a pass in another. mp4/mov are retired from the Recording
# page but stay readable from a profile, so they are still cells: an old profile is a supported input.
$CONTAINER_ROWS = @(
	@{ id = 'mkv'; ext = 'mkv'; writer = 'ffmpeg_muxer' },
	@{ id = 'hybrid_mp4'; ext = 'mp4'; writer = 'mp4-mux' },
	@{ id = 'hybrid_mov'; ext = 'mov'; writer = 'mp4-mux' },
	@{ id = 'mp4'; ext = 'mp4'; writer = 'ffmpeg_muxer' },
	@{ id = 'mov'; ext = 'mov'; writer = 'ffmpeg_muxer' },
	@{ id = 'flv'; ext = 'flv'; writer = 'ffmpeg_muxer' },
	@{ id = 'mpegts'; ext = 'ts'; writer = 'ffmpeg_muxer' },
	@{ id = 'hls'; ext = 'm3u8'; writer = 'ffmpeg_muxer' },
	@{ id = 'ffmpeg'; ext = 'mp4'; writer = 'ffmpeg_output' }
)

# The canvas pair in each combo is the OPPOSITE of what the definition asks for. That is the anti-canvas belt:
# with ColorRange/ColorSpace inverted, a muxer that asks the session instead of its encoder cannot produce the
# expected values, so it fails every cell rather than the interesting ones only.
#
# The ints of the settings route are libobs' own enums (obs-defs.h): video_colorspace DEFAULT=0, 601=1,
# 709=2, SRGB=3, 2100_PQ=4, 2100_HLG=5; video_range_type DEFAULT=0, PARTIAL=1, FULL=2 - the same numbers
# obs-encoder.c's color_space/color_range property list offers and the plugins' set_default_int uses.
# Expectations are alias SETS because ffprobe spells the same code point differently per codec family; every
# verdict prints the raw value it saw, so a wrong alias shows up as a named mismatch, never a mystery red.
$COMBO_ROWS = @(
	@{ id = '709-partial'; ten_bit = $false; rgb = $false
		shape = @{ format = 'VIDEO_FORMAT_NV12'; colorspace = 'VIDEO_CS_709'; range = 'VIDEO_RANGE_PARTIAL' }
		settings = @{ color_format = 'NV12'; color_space = 2; color_range = 1 }
		canvas = @{ ColorFormat = 'NV12'; ColorSpace = '601'; ColorRange = 'Full' }
		exp = @{ color_range = @('tv'); color_space = @('bt709'); color_primaries = @('bt709'); color_transfer = @('bt709') }
		pixfmt = @('yuv420p') }
	@{ id = '709-full'; ten_bit = $false; rgb = $false
		shape = @{ format = 'VIDEO_FORMAT_NV12'; colorspace = 'VIDEO_CS_709'; range = 'VIDEO_RANGE_FULL' }
		settings = @{ color_format = 'NV12'; color_space = 2; color_range = 2 }
		canvas = @{ ColorFormat = 'NV12'; ColorSpace = '601'; ColorRange = 'Partial' }
		exp = @{ color_range = @('pc'); color_space = @('bt709'); color_primaries = @('bt709'); color_transfer = @('bt709') }
		pixfmt = @('yuv420p') }
	@{ id = '601-partial'; ten_bit = $false; rgb = $false
		shape = @{ format = 'VIDEO_FORMAT_NV12'; colorspace = 'VIDEO_CS_601'; range = 'VIDEO_RANGE_PARTIAL' }
		settings = @{ color_format = 'NV12'; color_space = 1; color_range = 1 }
		canvas = @{ ColorFormat = 'NV12'; ColorSpace = '709'; ColorRange = 'Full' }
		exp = @{ color_range = @('tv'); color_space = @('smpte170m'); color_primaries = @('smpte170m'); color_transfer = @('smpte170m') }
		pixfmt = @('yuv420p') }
	@{ id = 'srgb-full'; ten_bit = $false; rgb = $false
		shape = @{ format = 'VIDEO_FORMAT_NV12'; colorspace = 'VIDEO_CS_SRGB'; range = 'VIDEO_RANGE_FULL' }
		settings = @{ color_format = 'NV12'; color_space = 3; color_range = 2 }
		canvas = @{ ColorFormat = 'NV12'; ColorSpace = '709'; ColorRange = 'Partial' }
		exp = @{ color_range = @('pc'); color_space = @('bt709'); color_primaries = @('bt709'); color_transfer = @('iec61966-2-1') }
		pixfmt = @('yuv420p') }
	@{ id = '2100-pq-full'; ten_bit = $true; rgb = $false
		shape = @{ format = 'VIDEO_FORMAT_P010'; colorspace = 'VIDEO_CS_2100_PQ'; range = 'VIDEO_RANGE_FULL' }
		settings = @{ color_format = 'P010'; color_space = 4; color_range = 2 }
		canvas = @{ ColorFormat = 'NV12'; ColorSpace = '709'; ColorRange = 'Partial' }
		exp = @{ color_range = @('pc'); color_space = @('bt2020_nc', 'bt2020nc'); color_primaries = @('bt2020'); color_transfer = @('smpte2084') }
		pixfmt = @('yuv420p10le') }
	# The identity case the user named: RGB components with the identity matrix, full range, and NO
	# primaries/transfer/matrix inherited from a YUV assumption. mp4-mux-internal.h states the same rule for
	# the colr box (pri=2, trc=2, spc=0, full) because value 0 is a reserved code point strict parsers reject.
	@{ id = 'rgb-identity'; ten_bit = $false; rgb = $true
		shape = $null
		settings = @{ color_space = 2; color_range = 2 }   # the RGB request itself is a CANVAS property - see below
		canvas = @{ ColorFormat = 'NV12'; ColorSpace = '709'; ColorRange = 'Partial' }
		exp = @{ color_range = @('pc'); color_space = @('gbtp', 'gbr', 'rgb'); color_primaries = @('unknown', 'unspecified'); color_transfer = @('unknown', 'unspecified') }
		pixfmt = @('gbrp', 'gbrp10le', 'gbrap', 'gbrp12le', 'bgra', 'rgb0', 'x2rgb10le') }
	# The request the user named on 2026-12-05, and the file that states the expected shape:
	# D:\obs\2026-12-05_19-10-01.flv reads h264 / High 4:4:4 Predictive / pix_fmt=gbrp / color_range=pc /
	# color_space=gbr / primaries+transfer unknown - raw RGB components under the IDENTITY matrix, which is
	# what obs-nvenc's nvenc_apply_identity_vui() (NV_ENC_VUI_MATRIX_COEFFS_RGB + VideoFullRangeFlag),
	# obs-qsv11.c's (Y410, SRGB, FULL) marker triple and mp4-mux's is_rgb_family branch all exist to produce.
	# It asks through a DEFINITION, not through the canvas: the row below (rgb-identity) drives RGB from
	# [Video] ColorFormat, which is a session-wide decision, while a card's encoder is the scope the user
	# set it at. The canvas stays YUV 709/limited so a fallback to the session can never satisfy it, and
	# both definition routes run it: the settings one (color_format/color_space/color_range) and the shape
	# one (top-level format/colorspace/range, the provider spelling) - the two routes that were measured to
	# reach nobody on 2026-12-05, because neither name table could spell GBRA.
	@{ id = 'rgb-def'; ten_bit = $false; rgb = $true; def_rgb = $true
		shape = @{ format = 'GBRA'; colorspace = 'VIDEO_CS_SRGB'; range = 'VIDEO_RANGE_FULL' }
		settings = @{ color_format = 'GBRA'; color_space = 3; color_range = 2 }
		canvas = @{ ColorFormat = 'NV12'; ColorSpace = '709'; ColorRange = 'Partial' }
		exp = @{ color_range = @('pc'); color_space = @('gbr', 'gbtp', 'rgb'); color_primaries = @('unknown', 'unspecified'); color_transfer = @('unknown', 'unspecified') }
		pixfmt = @('gbrp', 'gbrp10le', 'gbrap', 'gbrp12le', 'bgra', 'rgb0', 'x2rgb10le', 'ayuv', 'yuv444p', 'yuv444p10le') }
	# The 10-bit form of the same request, and the reason it is a separate row: the lossless allow-list in
	# format_conversion_is_lossless() already accepts an RGB family input remapped onto Y410 ("QSV HEVC
	# delivers all 4:4:4 and RGB inputs as Y410: … BGRA/GBR10/R10L are repacked raw into the coded samples
	# in GBR order … with an Identity-matrix VUI"), while the 8-bit carrier AYUV is absent from that list.
	# So this is the hardware route that can be honoured today without a new remap, and the pair of rows is
	# what separates "the encoder cannot do RGB" from "the pipeline rejects the 8-bit spelling of it".
	@{ id = 'rgb-def-10'; ten_bit = $true; rgb = $true; def_rgb = $true
		shape = @{ format = 'GBR10'; colorspace = 'VIDEO_CS_SRGB'; range = 'VIDEO_RANGE_FULL' }
		settings = @{ color_format = 'GBR10'; color_space = 3; color_range = 2 }
		canvas = @{ ColorFormat = 'NV12'; ColorSpace = '709'; ColorRange = 'Partial' }
		exp = @{ color_range = @('pc'); color_space = @('gbr', 'gbtp', 'rgb'); color_primaries = @('unknown', 'unspecified'); color_transfer = @('unknown', 'unspecified') }
		pixfmt = @('gbrp', 'gbrp10le', 'gbrap', 'gbrp12le', 'x2rgb10le', 'ayuv', 'yuv444p10le') }
	# The layouts the user named for libvpx-vp9 on 2026-12-16 - "8-bit, 10-bit, 12-bit, yuv420,
	# yuv422, yuv444" - the rgb-def pair above being the RGB column of that matrix. sw_only rows:
	# only the software families (obs-x264/x265, libvpx-vp9) are measured on them, because the
	# hardware encoders in OBS have no 4:2:2 delivery format at all (obs-encoder.c offers a
	# texture encoder NV12/P010/Y410/GBRA), and a silent hardware fallback would score the
	# fixture, not the encoder. 12-bit rows additionally carry bit12, which no hardware row sets.
	@{ id = '709-partial-422'; ten_bit = $false; rgb = $false; sw_only = $true
		shape = @{ format = 'I422'; colorspace = 'VIDEO_CS_709'; range = 'VIDEO_RANGE_PARTIAL' }
		settings = @{ color_format = 'I422'; color_space = 2; color_range = 1 }
		canvas = @{ ColorFormat = 'NV12'; ColorSpace = '601'; ColorRange = 'Full' }
		exp = @{ color_range = @('tv'); color_space = @('bt709'); color_primaries = @('bt709'); color_transfer = @('bt709') }
		pixfmt = @('yuv422p') }
	@{ id = '709-partial-422-10'; ten_bit = $true; rgb = $false; sw_only = $true
		shape = @{ format = 'I210'; colorspace = 'VIDEO_CS_709'; range = 'VIDEO_RANGE_PARTIAL' }
		settings = @{ color_format = 'I210'; color_space = 2; color_range = 1 }
		canvas = @{ ColorFormat = 'NV12'; ColorSpace = '601'; ColorRange = 'Full' }
		exp = @{ color_range = @('tv'); color_space = @('bt709'); color_primaries = @('bt709'); color_transfer = @('bt709') }
		pixfmt = @('yuv422p10le') }
	@{ id = '709-partial-420-12'; ten_bit = $true; rgb = $false; sw_only = $true; bit12 = $true
		shape = @{ format = 'YUV420P12'; colorspace = 'VIDEO_CS_709'; range = 'VIDEO_RANGE_PARTIAL' }
		settings = @{ color_format = 'YUV420P12'; color_space = 2; color_range = 1 }
		canvas = @{ ColorFormat = 'NV12'; ColorSpace = '601'; ColorRange = 'Full' }
		exp = @{ color_range = @('tv'); color_space = @('bt709'); color_primaries = @('bt709'); color_transfer = @('bt709') }
		pixfmt = @('yuv420p12le') }
	@{ id = '709-partial-444'; ten_bit = $false; rgb = $false; sw_only = $true
		shape = @{ format = 'I444'; colorspace = 'VIDEO_CS_709'; range = 'VIDEO_RANGE_PARTIAL' }
		settings = @{ color_format = 'I444'; color_space = 2; color_range = 1 }
		canvas = @{ ColorFormat = 'NV12'; ColorSpace = '601'; ColorRange = 'Full' }
		exp = @{ color_range = @('tv'); color_space = @('bt709'); color_primaries = @('bt709'); color_transfer = @('bt709') }
		pixfmt = @('yuv444p') }
	@{ id = '709-partial-444-12'; ten_bit = $true; rgb = $false; sw_only = $true; bit12 = $true
		shape = @{ format = 'YUV444P12'; colorspace = 'VIDEO_CS_709'; range = 'VIDEO_RANGE_PARTIAL' }
		settings = @{ color_format = 'YUV444P12'; color_space = 2; color_range = 1 }
		canvas = @{ ColorFormat = 'NV12'; ColorSpace = '601'; ColorRange = 'Full' }
		exp = @{ color_range = @('tv'); color_space = @('bt709'); color_primaries = @('bt709'); color_transfer = @('bt709') }
		pixfmt = @('yuv444p12le') }

)


# --- one cell: fixture, run, facts -------------------------------------------------------------------
#
# The profile is rebuilt per cell from the suite's own fixture, then three things are written: the definition
# (carrying the colour the way this cell asks), the primary recording's reference file (so the recording runs on
# that definition, which is the route that was broken), and the canvas pair - which is set to the combo's
# OPPOSITE so no cell can pass by reading the session.
function Set-CellProfile {
	param([string]$Name, [string]$EncoderId, [string]$ContainerId, $Combo, [string]$Style, [string]$RecDir)

	$enc = $ENCODER_ROWS | Where-Object { $_.id -eq $EncoderId }
	$cont = $CONTAINER_ROWS | Where-Object { $_.id -eq $ContainerId }

	[void](pg_install_profile -Name $Name -Destinations 1)
	[void](pg_install_collection -Name $Name)
	$dir = Join-Path $PG.Profiles $Name
	if (Test-Path $RecDir) { Remove-Item $RecDir -Recurse -Force }
	New-Item -ItemType Directory -Force -Path $RecDir | Out-Null

	$def = [ordered]@{ id = 'def-colour'; label = "t82 $EncoderId $($Combo.id) $Style"; kind = 'video';
		type = $EncoderId; origin = 'user'; canvas_index = 0 }
	$rate = @{ bitrate = 1200; rate_control = 'CBR'; keyint_sec = 2 }
	# A definition that asks for RGB has to name the spelling THAT encoder's own parser accepts: the
	# texture encoders take the delivery layouts (GBRA/GBR10, what acquire_encoder_only_mix remaps an RGB
	# request onto), while obs-x264/obs-x265 have their own table (color_format_from_name) that spells the
	# same request BGRA and R10P and answers VIDEO_FORMAT_NONE for anything else. Asking an encoder in a
	# language it does not speak is not a refusal of RGB - it is a fixture bug - so the row decides.
	$rgbAsk = $null
	if ($Combo.def_rgb) {
		$rgbAsk = if ($Combo.ten_bit) { $enc.rgb_def_format_10 } else { $enc.rgb_def_format }
		if (-not $rgbAsk) { $rgbAsk = if ($Combo.ten_bit) { 'GBR10' } else { 'GBRA' } }
	}
	if ($Style -eq 'shape') {
		foreach ($k in @('format', 'colorspace', 'range')) {
			$v = $Combo.shape.$k
			if ($rgbAsk -and $k -eq 'format') { $v = $rgbAsk }
			if ($v) { $def[$k] = $v }
		}
		# A named frame rate exercises the track's own rate tag too - the same canvas-vs-encoder mistake two
		# lines below the colour block in the muxer (a def that names 15 over a 30 canvas must be tagged 15).
		$def['framerate'] = @{ numerator = 15; denominator = 1 }
		$def['settings'] = $rate
	} else {
		$st = @{}
		foreach ($k in $Combo.settings.Keys) { $st[$k] = $Combo.settings[$k] }
		if ($rgbAsk) { $st['color_format'] = $rgbAsk }
		$def['settings'] = $rate + $st
	}
	[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'),
		(@{ version = 1; defs = @($def) } | ConvertTo-Json -Depth 8))
	# The primary recorder, driven by its reference file: this is the route the user's own profile takes.
	[System.IO.File]::WriteAllText((Join-Path $dir 'recording_encoder.json'),
		'{ "version": 1, "video": [ "def-colour" ], "audio": [] }')

	$iniPath = Join-Path $dir 'basic.ini'
	$ini = [System.IO.File]::ReadAllText($iniPath)
	$ini = $ini -replace '(?m)^RecFormat2=.*$', "RecFormat2=$ContainerId"
	$ini = $ini -replace '(?m)^RecFilePath=.*$', ('RecFilePath=' + ($RecDir -replace '\\', '/'))
	$ini = $ini -replace '(?m)^RecEncoder=.*$', 'RecEncoder=none'
	$ini = $ini -replace '(?m)^RecTracks=.*$', 'RecTracks=1'
	# The identity-RGB cells ask for RGB where OBS actually takes that decision: the video output's format,
	# which is what makes a texture encoder receive a GBRA/GBR10 texture (nvenc-d3d11.c and the muxer's
	# rgb_identity branch both key on obs_encoder_video_tex_active(GBRA/GBR10)). A def-level color_format the
	# encoder does not list among its supported formats is silently ignored - measured 2026-12-05: a recording
	# definition naming GBRA produced yuv420p tagged bt709 in both layers, with no refusal anywhere in the log.
	# That silence is the AGENTS 9.14 finding this matrix puts on the record; the cell measures the route that
	# does exist, and still keeps the canvas's range/colourspace at the combo's OPPOSITE so the tag belt bites.
	$canvasFormat = $Combo.canvas.ColorFormat
	# A def-driven RGB cell keeps the canvas's own YUV format deliberately: the request belongs to the
	# definition, and pinning the canvas to RGB as well would let a session-wide decision satisfy what the
	# card asked, which is the question this row is not asking (the row below it, rgb-identity, is the
	# canvas route and still moves the canvas).
	if ($Combo.rgb -and -not $Combo.def_rgb) { $canvasFormat = 'RGBA' }
	$ini = $ini -replace '(?m)^ColorFormat=.*$', ('ColorFormat=' + $canvasFormat)
	$ini = $ini -replace '(?m)^ColorSpace=.*$', ('ColorSpace=' + $Combo.canvas.ColorSpace)
	$ini = $ini -replace '(?m)^ColorRange=.*$', ('ColorRange=' + $Combo.canvas.ColorRange)
	if ($cont.writer -eq 'ffmpeg_output') {
		# The Custom-FFmpeg writer is a third container with its own colour block; it is reached through
		# RecType=FFmpeg and names its codec by the FFmpeg id, so this cell is limited to libx264 (27) -
		# the encoder the fixture profile itself carries.
		$ini = $ini -replace '(?m)^RecType=.*$', 'RecType=FFmpeg'
		$ini += "`nFFOutputToFile=true" + "`nFFVFormat=" + $cont.ext + "`nFFVEncoder=libx264" +
			"`nFFVEncoderId=27`nFFAEncoder=aac`nFFAEncoderId=86018`n"
	}
	[System.IO.File]::WriteAllText($iniPath, $ini)
}

# The two readings of the same file. The container reading is what a player and MediaInfo show first; the
# elementary-stream reading is what the encoder actually wrote into its SPS/VUI, obtained by copying the track
# out with -c copy so the parser reads the bitstream rather than a tag. A file where the two disagree is the
# defect this case exists to catch, whatever the configured value was.
function Get-TagFacts {
	param([string]$Path, [string]$EsFormat)

	$entries = 'codec_name,profile,width,height,pix_fmt,color_range,color_space,color_primaries,' +
		'color_transfer,avg_frame_rate,r_frame_rate'
	$out = @{ container = $null; bitstream = $null }

	$json = @(& ffprobe -v error -select_streams v:0 -show_entries "stream=$entries" -of json $Path 2>$null) -join "`n"
	if ($json) { $out.container = ($json | ConvertFrom-Json).streams[0] }

	if ($EsFormat) {
		$es = Join-Path $PG.Work ('es-' + [System.IO.Path]::GetRandomFileName() + '.' + $EsFormat)
		$null = & ffmpeg -y -v error -i $Path -map 0:v:0 -c copy -f $EsFormat $es 2>$null
		if (Test-Path $es) {
			$json2 = @(& ffprobe -v error -show_entries "stream=$entries" -of json $es 2>$null) -join "`n"
			if ($json2) { $out.bitstream = ($json2 | ConvertFrom-Json).streams[0] }
			Remove-Item $es -Force -ErrorAction SilentlyContinue
		}
	}
	$out
}


# One OBS session per cell: the encoder, the container and the canvas colour are all decided when the handler
# is built, so a cell that shared a session with its neighbour would measure one of them. The run drives the
# app only through OBS_PREGATE_ACTIONS (record, stop, quit) so it closes itself and obs_shutdown() really runs -
# a killed cell would test no teardown at all.
function Invoke-Cell {
	param($Cell)

	$name = 'pregate-t82'
	$recDir = Join-Path $PG.Work ('t82\' + $Cell.name)
	Set-CellProfile -Name $name -EncoderId $Cell.encoder -ContainerId $Cell.container -Combo $Cell.combo -Style $Cell.style -RecDir $RecDir

	$crashesBefore = pg_crash_names
	$logsBefore = pg_log_names
	$proc = pg_start_obs -Profile $name -Collection $name -Actions 'rec-stop@9,quit@15' -Record
	$exited = pg_wait_self_exit $proc 180
	$exitCode = -1
	if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
	else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
	Start-Sleep -Seconds 2

	$log = pg_newest_log $logsBefore
	$null = pg_save_log -Log $log -Name ('t82-' + $Cell.name)
	$text = if ($log) { [System.IO.File]::ReadAllText($log.FullName) } else { '' }

	$files = @(Get-ChildItem $RecDir -Filter ('*.' + $Cell.ext) -ErrorAction SilentlyContinue | Sort-Object LastWriteTime)
	@{ cell = $Cell; file = $(if ($files.Count) { $files[-1] } else { $null }); log = $text; exitCode = $exitCode;
		exited = $exited; crashes = (pg_new_crashes $crashesBefore)
		leaks = ([regex]::Matches($text, 'were remaining') | Measure-Object).Count }
}

# The three-way check, plus the rules that hold whatever the configured value was:
#   - the container and the bitstream must not disagree (the reported defect);
#   - an identity-RGB encode must not be tagged with a YUV matrix, primaries or transfer;
#   - a range must be named once, and the same way in both readings (never full in one and limited in the
#     other, which is what "tagged as limited and full at the same time" means in MediaInfo);
#   - the pixel format must be the family the configuration asked for - a file tagged RGB that carries 4:2:0
#     data is a different bug wearing the same costume;
#   - a def that names a frame rate is tagged with that rate, not the session's.
# $InvertRange is the -SelfTest twist: it demands the OPPOSITE range of one field, and the cell must go red.
function Test-Cell {
	param($r, [switch]$InvertRange)

	$cell = $r.cell
	$exp = $cell.combo.exp
	$bad = @()
	$notes = @()

	if (-not $r.file) {
		$why = 'no file was written'
		foreach ($pat in @('Failed to create', 'unknown encoder', 'could not be created', 'not started', 'failed to start', 'refus')) {
			$m = [regex]::Match($r.log, [regex]::Escape($pat) + '[^\r\n]*')
			if ($m.Success) { $why = $m.Value.Trim(); break }
		}
		return @{ measured = $false; fails = @(); skip = "$($cell.name) - $why" }
	}

	$facts = Get-TagFacts -Path $r.file.FullName -EsFormat $cell.enc.es

	# The identity-RGB rule, stated so an accident cannot satisfy it. If the encode really carries RGB
	# components, the tags MUST be identity/full with unspecified primaries and transfer (the strict path
	# below). If the encoder converted the picture to YUV - which is what HEVC/AV1 4:2:0 does with an RGBA
	# canvas, and OBS says so itself: "Target RGBA16F: no GPU color conversion available" - then the identity
	# expectations are unreachable for that encoder, and the cell says so as a named SKIP that QUOTES OBS's
	# own sentence rather than passing quietly (AGENTS 3 step 2: a SKIP has to be explainable). What is still
	# asserted in that branch, because it is wrong in either direction: YUV data must not arrive wearing an
	# RGB matrix, and the container must not contradict the bitstream.
	if ($cell.combo.rgb) {
		$pixNow = "$($facts.container.pix_fmt)"
		if ($pixNow -and $pixNow -notmatch '^(gbr|bgra|argb|rgb|x2rgb)') {
			$early = @()
			if ($facts.container -and $facts.bitstream) {
				foreach ($k in @('color_range', 'color_space', 'color_primaries', 'color_transfer')) {
					$a = "$($facts.container.$k)"
					$b = "$($facts.bitstream.$k)"
					if ($a -ne $b) { $early += "$($cell.name) - the file contradicts itself: container $k='$a', bitstream $k='$b'" }
				}
			}
			if ("$($facts.container.color_space)" -match '^(gbtp|gbr|rgb)$') {
				$early += "$($cell.name) - the encode carries $pixNow (YUV data) but is tagged matrix='$($facts.container.color_space)': identity RGB on components that are not RGB"
			}
			if ($early.Count) { return @{ measured = $true; fails = $early; notes = @(); facts = $facts; file = $r.file } }
			# The refusal has to have been SPOKEN. libobs can decline an RGB delivery in three ways
			# (acquire_encoder_only_mix's "not supported for GPU texture encoding", its
			# fake-high-fidelity guard, and obs_init_gpu_conversion's "no GPU color conversion
			# available"), and round 158 added two more for a format name no table knows. Any of them
			# makes a YUV answer from that encoder an honest one, and the cell SKIPs while QUOTING the
			# sentence. Silence is the defect the user reported on 2026-12-05: a definition asked for
			# RGB, the file carried 4:2:0 tagged bt.709, and nothing said why. So an unrefused YUV
			# answer is a FAIL here, never a SKIP wearing someone else's excuse (AGENTS 9.14).
			$refusals = @('is not supported for GPU texture encoding',
				      'no format this build knows',
				      'is not a format name this build knows',
				      'fake high-fidelity stream',
				      'no GPU color conversion available')
			# Priority order, and it has to be a loop over the sentences rather than one alternation:
			# [regex]::Match returns the first hit IN THE LOG, so asking all five at once quoted the
			# canvas's startup line ("Target RGBA16F: no GPU color conversion available") for an
			# encoder that had refused the format in its own words further down the file. The
			# encoder-specific refusal is the answer this SKIP owes.
			$refLine = $null
			foreach ($pat in $refusals) {
				$m = [regex]::Match($r.log, '[^\r\n]*' + [regex]::Escape($pat) + '[^\r\n]*')
				if ($m.Success) { $refLine = $m.Value.Trim(); break }
			}
			if (-not $refLine) {
				return @{ measured = $true; notes = @(); facts = $facts; file = $r.file; fails = @((
						"{0} - the definition asked for identity RGB, the encode carries {1} tagged '{2}', and no refusal was logged: a request that cannot be honoured has to be spoken" -f `
							$cell.name, $pixNow, $facts.container.color_space)) }
			}
			return @{ measured = $false; fails = @(); skip = "$($cell.name) - identity RGB is unreachable on this encoder: $refLine" }
		}
	}

	$layers = @('container')
	if ($cell.enc.es) { $layers += 'bitstream' }

	foreach ($layer in $layers) {
		$f = $facts.$layer
		if (-not $f) { $notes += "$layer reading produced nothing"; continue }
		foreach ($k in @('color_range', 'color_space', 'color_primaries', 'color_transfer')) {
			$want = $exp.$k
			$got = "$($f.$k)"
			$ok = $null -ne $want -and ($want -contains $got)
			# An identity-RGB stream leaves primaries/transfer UNSPECIFIED, and ffprobe spells
			# "unspecified" two ways depending on whether the code point arrived as 2 or the field was
			# never written at all: 'unspecified'/'unknown' and the empty string. Both are the same
			# statement (and the container/bitstream agreement below still has to hold), so the empty
			# spelling counts as the value it stands for - and is named in the notes so a reader can
			# see it was measured, not skipped.
			if (-not $ok -and $got -eq '' -and $null -ne $want -and
			    ($want -contains 'unspecified' -or $want -contains 'unknown')) {
				$ok = $true
				$notes += "$($cell.name) [$layer] $k not signalled (accepted as unspecified)"
			}
			if ($InvertRange -and $k -eq 'color_range') { $ok = -not $ok }
			if (-not $ok) { $bad += "$($cell.name) [$layer] $k='$got' - configured wanted $($want -join '|')" }
		}
	}

	if ($facts.container -and $facts.bitstream) {
		foreach ($k in @('color_range', 'color_space', 'color_primaries', 'color_transfer')) {
			$a = "$($facts.container.$k)"
			$b = "$($facts.bitstream.$k)"
			if ($a -ne $b) {
				$bad += "$($cell.name) - the file contradicts itself: container $k='$a', bitstream $k='$b'"
			}
		}
	}

	# ffprobe folds the range flag into the pixel-format name for 8-bit 4:2:0 (yuvj420p = full-range yuv420p),
	# so the two spellings are one family here; the range itself is checked on its own field, not forgiven here.
	$pix = "$($facts.container.pix_fmt)" -replace '^yuvj', 'yuv'
	if ($pix -and -not ($cell.combo.pixfmt -contains $pix)) {
		$bad += "$($cell.name) - pix_fmt='$pix' is not the family the configuration asked for ($($cell.combo.pixfmt -join '|'))"
	}

	if ($cell.style -eq 'shape') {
		$fr = "$($facts.container.avg_frame_rate)"
		if ($fr -and $fr -notmatch '^(0/0|-)$') {
			if (-not $fr.StartsWith('15/')) { $bad += "$($cell.name) - the def named 15 fps, the container tags $fr" }
		} else {
			$notes += "frame-rate tag not reported ($fr)"
		}
	}

	if ($r.crashes.Count) { $bad += "$($cell.name) - crash report(s): $($r.crashes -join ', ')" }
	if ($r.leaks) { $bad += "$($cell.name) - libobs reported leaked objects at shutdown" }
	if (-not $r.exited) { $bad += "$($cell.name) - OBS never quit on its own, so its teardown was not tested" }

	@{ measured = $true; fails = $bad; notes = $notes; facts = $facts; file = $r.file }
}


# --- the protocol tier -------------------------------------------------------------------------------
#
# Streaming has no container to disagree with the bitstream in the same way (RTMP carries the codec config,
# SRT/RIST carry TS descriptors, WHIP an fMP4 the output writes itself), so the assertion there is the other
# half of the same promise: what arrives at the ingest must be what the profile configured. The measurement is
# taken from the live path while OBS publishes, exactly as a viewer would read it.
function Invoke-ProtocolCell {
	param($Cell, $Ladder)

	if (-not (pg_ingest_ready)) {
		return @{ cell = $Cell; measured = $false; skip = 'mediamtx is not available on this box - the streaming side cannot be measured' }
	}
	$port = pg_rtmp_port
	$ingest = pg_ingest_start
	if (-not $ingest) {
		return @{ cell = $Cell; measured = $false; skip = 'the local ingest did not start' }
	}

	$name = 'pregate-t82s'
	[void](pg_install_profile -Name $name -Destinations 1 -Server ('rtmp://127.0.0.1:' + $port + '/live'))
	[void](pg_install_collection -Name $name)
	$dir = Join-Path $PG.Profiles $name

	# The shared stream encoder's own settings document: this is the third route a colour choice travels
	# (the recording cells cover the definition's two), and it is the one a plain profile uses.
	$streamSettings = @{ bitrate = 2500; rate_control = 'CBR'; keyint_sec = 2 } + $Cell.combo.settings
	[System.IO.File]::WriteAllText((Join-Path $dir 'streamEncoder.json'), ($streamSettings | ConvertTo-Json -Depth 6))
	$iniPath = Join-Path $dir 'basic.ini'
	$ini = [System.IO.File]::ReadAllText($iniPath)
	$ini = $ini -replace '(?m)^Encoder=.*$', ('Encoder=' + $Cell.encoder)
	$ini = $ini -replace '(?m)^ColorFormat=.*$', ('ColorFormat=' + $Cell.combo.canvas.ColorFormat)
	$ini = $ini -replace '(?m)^ColorSpace=.*$', ('ColorSpace=' + $Cell.combo.canvas.ColorSpace)
	$ini = $ini -replace '(?m)^ColorRange=.*$', ('ColorRange=' + $Cell.combo.canvas.ColorRange)
	# The enhanced-RTMP arm (t43's mechanic, carried here so this tier can dial the route it used to
	# SKIP): the destination's ladder is a file, the ladder names the encoder under test, and with the
	# card's Go-Live tick on but no provider address to ask, PrepareStreaming takes its custom_config
	# branch and never sends a POST (AGENTS 3e: the tick gates the request, the file is the ladder).
	# The single rendition equals the fixture canvas (1280x720@30) so the ffprobe assertions below measure
	# the encode the cell configured, with no scaling or rate divisor in the way; keyint_sec 2 matches
	# the streamSettings above because the keyframe grid is what the interleave gate reads.
	if ($Ladder) {
		[System.IO.File]::WriteAllText((Join-Path $dir 'ladder.json'), $Ladder)
		$mtvAnchor = "[Stream-a]`nName=Primary`nEnabled=true`nFollowsProfileService=true"
		if (-not $ini.Contains($mtvAnchor)) {
			return @{ cell = $Cell; measured = $false; skip = 'the installed profile carries no [Stream-a] section to arm with the ladder' }
		}
		$ini = $ini.Replace($mtvAnchor, $mtvAnchor + "`nEnableMultitrackVideo=true" +
			"`nMultitrackVideoConfigFile=" + (Join-Path $dir 'ladder.json').Replace([char]92, '/'))
	}
	[System.IO.File]::WriteAllText($iniPath, $ini)

	$crashesBefore = pg_crash_names
	$logsBefore = pg_log_names
	$proc = pg_start_obs -Profile $name -Collection $name -Actions 'quit@34' -Stream
	$facts = $null
	try {
		# Give the session time to dial and publish before reading the path.
		Start-Sleep -Seconds 14
		$url = 'rtmp://127.0.0.1:' + $port + '/live/pregate-a'
		$entries = 'codec_name,profile,width,height,pix_fmt,color_range,color_space,color_primaries,color_transfer'
		$job = Start-Job -ArgumentList @($url, $entries) -ScriptBlock {
			param($u, $e)
			& ffprobe -v error -select_streams v:0 -show_entries "stream=$e" -of json `
				-analyzeduration 3000000 -probesize 2000000 $u 2>$null
		}
		if (Wait-Job $job -Timeout 30) {
			$json = @(Receive-Job $job) -join "`n"
			if ($json) { $facts = $json | ConvertFrom-Json }
		}
		Remove-Job $job -Force -ErrorAction SilentlyContinue
	} catch {
		pg_say "  note  $($Cell.name): the live read failed - $($_.Exception.Message)"
	}

	$exited = pg_wait_self_exit $proc 120
	$exitCode = -1
	if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
	else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
	pg_ingest_stop $ingest
	Start-Sleep -Seconds 2

	$log = pg_newest_log $logsBefore
	$null = pg_save_log -Log $log -Name ('t82-' + $Cell.name)
	$text = if ($log) { [System.IO.File]::ReadAllText($log.FullName) } else { '' }

	if (-not $facts -or -not $facts.streams -or -not $facts.streams.Count) {
		# The MTv shape has a second, older wire witness: the ingest's own per-path line, which t63/t65
		# read as THE proof an enhanced-RTMP session published (shared-open idiom, same file, same regex).
		# ffprobe's flv reader cannot parse a LIVE vp09 feed - measured 2026-12-16: it negotiated only the
		# MPEG-4 Audio track of a session mediamtx had counted as '2 tracks (VP9, MPEG-4 Audio)'. So for a
		# ladder cell the ingest line decides publication and the codec set; the colour tags of these very
		# bytes are gated by the flv RECORDING cells (same flv-mux, seekable file), not here.
		if ($Ladder) {
			$ingSaw = $null
			if ($ingest.log -and (Test-Path $ingest.log)) {
				try {
					$fs = [System.IO.File]::Open($ingest.log, 'Open', 'Read', 'ReadWrite')
					$ingestLog = (New-Object System.IO.StreamReader($fs)).ReadToEnd()
					$fs.Close()
					foreach ($m in [regex]::Matches($ingestLog, '\[path (\S+)\] stream is available and online, (\d+) tracks \(([^)]*)\)')) {
						if ($m.Groups[1].Value -eq 'live/pregate-a') { $ingSaw = @{ tracks = [int]$m.Groups[2].Value; codecs = $m.Groups[3].Value } }
					}
				} catch {}
			}
			if ($ingSaw -and $ingSaw.tracks -ge 2) {
				pg_say "  meas  $($Cell.name): ingest published live/pregate-a with $($ingSaw.tracks) tracks ($($ingSaw.codecs)); ffprobe reads no video on a live eRTMP VP9 feed - colour tags are gated by the flv recording cells"
				$bad = @()
				# The ingest's line and this session's own liveness marker are one fact from two surfaces
				# (AGENTS 9.15: the wire and the state must agree; an ingest log can outlive its writer,
				# this cell's OBS log cannot - it is picked by the before-set).
				if ($text -notmatch "Streaming destination 'Primary' is live") { $bad += "$($Cell.name) [mtv] the ingest carried the path but this session never reported its destination live" }
				if ($ingSaw.codecs -notmatch 'VP9') { $bad += "$($Cell.name) [mtv] the ladder path carries no VP9 track (ingest saw: $($ingSaw.codecs))" }
				if (@(pg_new_crashes $crashesBefore).Count) { $bad += "$($Cell.name) - crash report after a live stream" }
				if (-not $exited) { $bad += "$($Cell.name) - OBS never quit on its own, so its teardown was not tested" }
				return @{ cell = $Cell; measured = $true; mtv = $true; fails = $bad; notes = @(); text = $text; facts = @{ container = $null; bitstream = $null } }
			}
		}
		# The reason has to come from THIS session's own surface. A bare 'could not be created' also matches
		# the DeckLink output iterator's boot sentence, and the first run of this tier blamed DeckLink for a
		# stream that never dialled - the exact lesson t81 wrote down (an assertion that reads another
		# subsystem's words is not a measurement). So every pattern names our own output or connection, and
		# when none of them refused, the verdict says so instead of borrowing a stranger's sentence.
		$why = 'the ingest never carried a readable video stream (no refusal line named the connection)'
		foreach ($pat in @("'adv_stream'[^\r\n]*(Failed|could not|refus|not started|error)",
				'\[rtmp[^\r\n]*(Failed|could not|refus|error|disconnect)',
				'Failed to create (video|audio) encoder[^\r\n]*',
				'Encoder [^\r\n]*(could not be created|failed)[^\r\n]*')) {
			$m = [regex]::Match($text, $pat)
			if ($m.Success) { $why = $m.Value.Trim(); break }
		}
		if ($why -like '*no refusal line named the connection*') {
			# Nothing on our own surface refused, so say what the two witnesses that exist actually say:
			# the ingest's own account (it is the one that decides whether a publisher appeared) and OBS's
			# last line. Labelled as such - a fallback that reads like a reason is how the DeckLink sentence
			# ended up blamed for a stream that never dialled.
			$ing = ''
			try { $ing = @((pg_ingest_reject_lines $ingest)) | Select-Object -Last 3 | ForEach-Object { $_.Trim() } | Where-Object { $_ } | Select-Object -First 3 } catch {}
			$tail = @($text -split "`n" | Where-Object { $_.Trim() } | Select-Object -Last 1)
			$why = 'ingest: ' + $(if ($ing) { $ing -join ' / ' } else { 'no reject line' }) + ' | last OBS line: ' + $(if ($tail) { $tail[0].Trim() } else { 'nothing' })
		}
		return @{ cell = $Cell; measured = $false; skip = $why }
	}

	$exp = $Cell.combo.exp
	$bad = @()
	$f = $facts.streams[0]
	foreach ($k in @('color_range', 'color_space', 'color_primaries', 'color_transfer')) {
		$want = $exp.$k
		$got = "$($f.$k)"
		if (-not ($want -contains $got)) { $bad += "$($Cell.name) [wire] $k='$got' - configured wanted $($want -join '|')" }
	}
	$pix = "$($f.pix_fmt)" -replace '^yuvj', 'yuv'   # ffprobe's full-range spelling, as in Test-Cell
	if ($pix -and -not ($Cell.combo.pixfmt -contains $pix)) {
		$bad += "$($Cell.name) [wire] pix_fmt='$pix' is not the family the configuration asked for"
	}
	if (@(pg_new_crashes $crashesBefore).Count) { $bad += "$($Cell.name) - crash report after a live stream" }
	if (-not $exited) { $bad += "$($Cell.name) - OBS never quit on its own, so its teardown was not tested" }

	@{ cell = $Cell; measured = $true; mtv = [bool]$Ladder; fails = $bad; notes = @(); text = $text; facts = @{ container = $f; bitstream = $null } }
}


# --- the run -----------------------------------------------------------------------------------------
# A comma that arrives as ONE argument (how -File binds a single token to a [string[]]) must not silently
# select nothing, and a filter naming a row that does not exist must be an error rather than an empty matrix
# (AGENTS 8, rule 8: split into a NEW variable - a type constraint on the parameter re-joins the array into one
# space-separated value if it is assigned back to itself).
#
# The tables are named *_ROWS, not $ENCODERS/$CONTAINERS/$COMBOS/$STYLES, and that is not a style choice:
# PowerShell variable names are CASE-INSENSITIVE, so a table called $ENCODERS silently IS the -Encoders
# parameter. The first run of this file therefore had its filter bound to the table of hashtables, stringified
# each row to 'System.Collections.Hashtable', matched nothing, selected zero cells - and the case was on its
# way to printing PASS over an empty matrix. Two rules earn their keep in the same minute: a filter that names
# no row is an error, and a run that measured nothing cannot pass.
function Expand-Filter([string[]]$values) { @($values | ForEach-Object { $_ -split ',' } | Where-Object { $_ }) }
$wantEncIds = Expand-Filter $Encoders
$wantContIds = Expand-Filter $Containers
$wantComboIds = Expand-Filter $Combos
$wantStyleIds = Expand-Filter $Styles
$wantProtoIds = Expand-Filter $Protocols
$STYLE_ROWS = @(@{ id = 'settings' }, @{ id = 'shape' })
foreach ($filter in @(
		@{ n = 'Encoders'; v = $wantEncIds; t = $ENCODER_ROWS },
		@{ n = 'Containers'; v = $wantContIds; t = $CONTAINER_ROWS },
		@{ n = 'Combos'; v = $wantComboIds; t = $COMBO_ROWS },
		@{ n = 'Styles'; v = $wantStyleIds; t = $STYLE_ROWS })) {
	foreach ($w in $filter.v) {
		if (-not (@($filter.t | Where-Object { $_.id -eq $w }).Count)) {
			pg_check $false "the -$($filter.n) filter names '$w', which is not in this case's table - a filter that matches nothing is not a run"
		}
	}
}

function Select-Axis {
	param($table, [string[]]$wanted, $quickIds)
	if ($wanted.Count) { return @($table | Where-Object { $wanted -contains $_.id }) }
	if ($quickIds) { return @($table | Where-Object { $quickIds -contains $_.id }) }
	return @($table)
}

# quick keeps the round affordable: the CPU encoder (whose VUI the muxer must agree with, and which reaches the
# ffmpeg muxer's colour block through x264) and the GPU encoder of the reported file, in the container the user
# hit plus the hybrid one that was already right. -Containers / -Encoders / -Combos / -Styles reach any cell,
# and -Tier full walks everything.
$selEnc = Select-Axis $ENCODER_ROWS $wantEncIds $(if ($Tier -eq 'quick') { @('obs_x264', 'obs_nvenc_hevc_tex') } else { $null })
$selCont = Select-Axis $CONTAINER_ROWS $wantContIds $(if ($Tier -eq 'quick') { @('mkv', 'hybrid_mp4') } else { $null })
$selCombo = Select-Axis $COMBO_ROWS $wantComboIds $null
$selStyle = if ($wantStyleIds.Count) { $wantStyleIds } elseif ($Tier -eq 'quick') { @('settings') } else { @('settings', 'shape') }
# -SkipRecording keeps the streaming tier runnable on its own (the recording tier is already proven green;
# re-running 20 file cells to reach 10 wire cells costs five minutes and adds nothing). The vacuity guard
# still applies: with no cells at all the case cannot pass.
if ($SkipRecording) { $selCont = @() }

$cells = New-Object System.Collections.Generic.List[object]
$idx = 0
foreach ($enc in $selEnc) {
	foreach ($cont in $selCont) {
		foreach ($combo in $selCombo) {
			foreach ($style in $selStyle) {
				# Pruned by capability, and a pruned cell never enters the table: an encoder cannot be handed a
				# delivery format it does not accept, and the Custom-FFmpeg writer's codec table is pinned here
				# to libx264 (the id the fixture profile carries).
				if ($combo.sw_only -and $enc.family -ne 'cpu') { continue }
				if ($combo.bit12 -and -not $enc.bit12) { continue }
				if ($combo.ten_bit -and -not $enc.ten_bit) { continue }
				# An RGB delivery format can only be handed to a texture encoder; a CPU encoder
				# is offered NV12 (and P010 for a 10-bit codec) by libobs. A definition that names
				# an RGB format is a different ask, and obs-x264/obs-x265 answer it themselves by
				# converting to planar RGB and encoding 4:4:4 with an identity matrix - so the def
				# rows are gated on def_rgb, not on rgb.
				if ($combo.rgb -and -not $enc.rgb -and -not ($combo.def_rgb -and $enc.def_rgb)) { continue }
				if ($style -eq 'shape' -and -not $combo.shape) { continue }
				if ($cont.writer -eq 'ffmpeg_output' -and $enc.codec -ne 'h264') { continue }
				$idx++
				[void]$cells.Add(@{ name = ('c{0:d2}-{1}-{2}-{3}-{4}' -f $idx, $enc.id, $cont.id, $combo.id, $style);
					encoder = $enc.id; container = $cont.id; ext = $cont.ext; combo = $combo; style = $style; enc = $enc })
			}
		}
	}
}

$rows = @()
pg_say "t82 - $($cells.Count) recording cell(s) [tier $Tier]"
foreach ($cell in $cells) {
	pg_say "  run   $($cell.name)"
	$r = Invoke-Cell -Cell $cell
	$t = Test-Cell -r $r
	$rows += @{ cell = $cell; result = $t; raw = $r }
	if (-not $t.measured) { pg_say "  SKIP  $($t.skip)"; continue }
	if ($Probe) {
		$c = $t.facts.container
		$b = $t.facts.bitstream
		pg_say ("  meas  container {0}: range={1} space={2} pri={3} trc={4} pix={5} fps={6}" -f `
			$cell.name, $c.color_range, $c.color_space, $c.color_primaries, $c.color_transfer, $c.pix_fmt, $c.avg_frame_rate)
		if ($b) {
			pg_say ("  meas  bitstream {0}: range={1} space={2} pri={3} trc={4} pix={5}" -f `
				$cell.name, $b.color_range, $b.color_space, $b.color_primaries, $b.color_transfer, $b.pix_fmt)
		}
		continue
	}
	foreach ($f in $t.fails) { pg_check $false $f }
	foreach ($n in $t.notes) { pg_say "  note  $n" }
	if (-not $t.fails.Count) { pg_check $true "$($cell.name): configured == bitstream == container" }
}

foreach ($p in $wantProtoIds) {
	if ($p -ne 'rtmp') {
		pg_say "  SKIP  protocol '$p': its endpoint has to be written into the destination's service file before the case can dial it - named, not silently absent"
		continue
	}
	foreach ($enc in $selEnc) {
		foreach ($combo in $selCombo) {
			if ($combo.ten_bit -and -not $enc.ten_bit) { continue }
			if ($combo.rgb -and -not $enc.rgb) { continue }
			# RTMP as this tier dials it is the plain (non-enhanced) output, which carries H.264 - the
			# fork's enhanced-RTMP/multitrack route is what carries HEVC/AV1 and t43/t50 already score its
			# track counts there. Measured 2026-12-05: an NVENC HEVC cell came up clean on the wire
			# ("streaming connection '(primary)': 1 video encoder(s), 1 audio track(s) attached") and the
			# ingest simply had no readable video, which is that gap, not a tag defect - so it is named here
			# rather than reported as a SKIP with someone else's sentence.
			# VP9 dials that route here (added 2026-12-16 with the libvpx wrapper): t43 proved the file-ladder
			# mechanics for x264, and a VP9 rendition has to be measured on the route the product actually
			# streams it over - Enhanced RTMP with the vp09 FourCC and the synthesised vpcC record. HEVC/AV1
			# keep their named SKIP until their cells are dialed here too - adding them is a separate
			# measured change, not a side effect of this one.
			if ($p -eq 'rtmp' -and $enc.codec -notin @('h264', 'vp9')) {
				pg_say "  SKIP  s-$($enc.id)-$($combo.id): $p carries $($enc.codec) only over the enhanced-RTMP route, which this tier does not dial - named, not measured"
				continue
			}
			$ladder = $null
			if ($p -eq 'rtmp' -and $enc.codec -eq 'vp9') {
				$ladder = '{"audio_configurations":{"live":[{"channels":2,"codec":"aac","settings":{"bitrate":160},"track_id":0}],"vod":[]},' +
					'"encoder_configurations":[{"type":"' + $enc.id + '","width":1280,"height":720,' +
					'"framerate":{"numerator":30,"denominator":1},"gpu_scale_type":"FAST_BILINEAR","canvas_index":0,' +
					'"bitrate_interpolation_points":[],"settings":{"bitrate":2500,"keyint_sec":2,"rate_control":"CBR"}}],' +
					'"ingest_endpoints":[{"protocol":"RTMP","url_template":"rtmp://127.0.0.1:' + $port + '/live/{stream_key}"}],' +
					'"meta":{"config_id":"00000000-0000-0000-0000-000000000082","required_encode_resource_estimate_percent":10,' +
					'"schema_version":"2025-01-25","service":"pregate"}}'
			}
			$pc = @{ name = ('s-' + $enc.id + '-' + $combo.id); encoder = $enc.id; combo = $combo; enc = $enc; mtv = [bool]$ladder }
			pg_say "  run   $($pc.name) (stream $p$(if ($ladder) { '/mtv ladder file' }))"
			$t = Invoke-ProtocolCell -Cell $pc -Ladder $ladder
			$rows += @{ cell = $pc; result = $t; raw = $t }
			if (-not $t.measured) { pg_say "  SKIP  $($t.skip)"; continue }
			if ($t.mtv) {
				# The cell must prove it streamed the LADDER, not the profile's one encode: the arming
				# sentence is AdvancedOutput's own (t43 reads the same words), the file read is the info line
				# three gate cases already channel-read, and the absence pair is t57's proof no provider was
				# dialed. The keyframe witness is t67's: the muxer's alignment gate logs 'Missing keyframe'
				# for a member that is not on the grid - none of those lines over a ladder session is the
				# encoder answering the grid, which is the same libobs join/request path the wrapper's
				# AV_PICTURE_TYPE_I arm feeds. The per-connection share sentence stays at LOG_DEBUG (§9.16:
				# the log names sharing once per connection at info only when it is the question).
				foreach ($wit in @('a multitrack-video session, ladder file', 'Using custom go live config')) {
					if (-not $t.text.Contains($wit)) { $t.fails += "$($pc.name) [mtv] no '$wit' line - the session did not run the ladder file" }
				}
				if ($t.text -match 'go live: request') { $t.fails += "$($pc.name) [mtv] a provider request left the app for a fixture that has no provider" }
				if ($t.text -match 'Missing keyframe') { $t.fails += "$($pc.name) [mtv] the muxer's keyframe-alignment gate refused a member" }
			}
			if ($Probe) {
				$c = $t.facts.container
				pg_say ("  meas  wire {0}: range={1} space={2} pri={3} trc={4} pix={5}" -f `
					$pc.name, $c.color_range, $c.color_space, $c.color_primaries, $c.color_transfer, $c.pix_fmt)
				continue
			}
			foreach ($f in $t.fails) { pg_check $false $f }
			if (-not $t.fails.Count) { pg_check $true "$($pc.name): what arrived is what was configured" }
		}
	}
}

# --- the reader itself -------------------------------------------------------------------------------
#
# A matrix that cannot go red measures nothing (AGENTS 8, rule 2: a green over a channel the widget does not
# answer on is not a measurement). Re-score one measured cell demanding the OPPOSITE colour range: if that
# still passes, the assertion is reading a value the file does not carry, and the case must say so.
if ($SelfTest) {
	$one = @($rows | Where-Object { $_.result.measured }) | Select-Object -First 1
	if (-not $one) {
		pg_check $false 'self-test: nothing was measured, so the reader could not be falsified'
	} else {
		$twisted = Test-Cell -r $one.raw -InvertRange
		if ($twisted.fails.Count) {
			pg_check $true "self-test: inverting the expected range made $($one.cell.name) red ($($twisted.fails.Count) finding(s)), so the tags are really being read"
		} else {
			pg_check $false "self-test: $($one.cell.name) stayed green with the expectation inverted - the matrix is not measuring what it claims"
		}
	}
}

$measured = @($rows | Where-Object { $_.result.measured }).Count
$skipped = @($rows | Where-Object { -not $_.result.measured })
pg_say "  note  measured $measured of $($rows.Count) cell(s); skipped $($skipped.Count)"
foreach ($s in $skipped) { pg_say "  note    skipped: $($s.result.skip)" }
# The vacuity guards. The first is the one this case earned its keep on: the very first run of this file
# selected zero cells (a comma arriving as one argument) and still printed PASS - a matrix that ran nothing is
# the most dangerous kind of green, because it looks like coverage.
if (-not $rows.Count) {
	pg_check $false "no cell ran at all ($($cells.Count) recording cell(s) selected, $($wantProtoIds.Count) protocol(s) asked for) - a matrix that measures nothing is not a pass"
} elseif (-not $measured) {
	pg_check $false 'not one cell was measured - every cell was skipped, which is not a pass either'
}

pg_kill_strays
pg_verdict $caseName
exit $global:PGCODE





