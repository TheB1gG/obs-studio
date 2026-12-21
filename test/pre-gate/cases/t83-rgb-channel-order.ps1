# t83 - the channels in the file are the channels the page painted.
#
# What this case is for, and why t82 cannot cover it. A colour-tag matrix proves the container and the bitstream
# agree - and neither reading can see a channel swap. An H.264/HEVC stream whose VUI says "identity matrix, full
# range" decodes to pix_fmt=gbrp whether the coded samples carry (R,G,B) or (B,G,R): the tag describes the
# MEANING of the components, not their order. This fork has been bitten by exactly that, twice, and the record is
# in the source: obs-qsv11.c's block above obs_qsv_video_info_hevc_tex says an AYUV repack "stored the channels
# in the wrong coded positions (scrambled colours)", and that the dGPU fallback's missing AYUV readback delivered
# a stale buffer so "recordings came out solid green". Both mistakes are invisible to ffprobe.
#
# So the claim "a definition that names GBRA delivers red as red" is only answerable by looking at pixels of a
# KNOWN colour, painted by a surface OBS does not draw itself: a browser source (CEF) rendering
# fixtures/rgb-channels.html - twelve solid patches, three single-channel ramps and one red/green stripe field.
# The case records it, decodes one late frame to raw rgb24, and reads the bytes at computed patch centres.
#
# The assertions per cell, and what each one catches:
#   solid patch within +-20 of the page's value  - any R<->G, R<->B or G<->B permutation (the report this closes);
#   red/green/blue dominance (>=100 on one channel over the other two) - a swap that hides behind a second
#                 mistake, stated in words a reader can check against the picture;
#   white >= 235 and black <= 20                 - a source composited over black, an alpha/premultiply mistake,
#                 and the stale-buffer shape (a never-updated texture cannot put 235 in the white quarter);
#   the ramps read ~64 at 25 % and ~191 at 75 %  - the delivery RANGE measured numerically (a limited-range
#                 delivery puts ~16 and ~235 there) and the ramp's own channel is the one that moved;
#   the stripe field keeps red and green columns apart - a silent 4:2:0 fallback averages them into yellow while
#                 still tagging itself gbr, which is the cheapest 4:4:4 claim available on the wire.
#
# The last row of the table is the NEGATIVE CONTROL: the same page through the plain NV12/709/Partial route. It
# must keep passing the dominance and white/black rules (a colour-space transform does not permute channels), so a
# cell cannot go green on a broken reader: -SelfTest re-scores a measured cell with the red and blue expectations
# swapped and FAILS unless the reader catches it.
#
# -Probe prints the measured triples without asserting.
param(
	[string[]]$Cells = @(),
	[switch]$Probe,
	[switch]$SelfTest
)

. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

$caseName = 't83-rgb-channel-order'
$patternHtml = Join-Path $PG.Fixtures 'rgb-channels.html'
$patternCollection = Join-Path $PG.Fixtures 'collection-rgb-channels.json'

if (-not (Test-Path $PG.Exe)) { pg_skip "no local build at $($PG.Exe) - the gate runs the rundir binary"; pg_verdict $caseName; exit $global:PGCODE }
foreach ($tool in @('ffprobe', 'ffmpeg')) {
	if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
		pg_skip "$tool is not on PATH: the pixels of a produced file are this case's whole witness"
		pg_verdict $caseName; exit $global:PGCODE
	}
}
foreach ($f in @($patternHtml, $patternCollection)) {
	if (-not (Test-Path $f)) { pg_skip "fixture missing: $f"; pg_verdict $caseName; exit $global:PGCODE }
}
# The browser source is the pattern's painter. Without CEF there is no page to read, and an empty scene would
# otherwise be scored as "the channels are wrong" - a red that blames the encoder for a missing plugin.
$cef = @(Get-ChildItem $PG.RunDir -Recurse -Filter 'libcef.dll' -ErrorAction SilentlyContinue)
if (-not $cef.Count) {
	pg_skip "no libcef.dll under $($PG.RunDir): the browser source cannot paint the pattern here, and a black canvas is not a channel-order verdict"
	pg_verdict $caseName; exit $global:PGCODE
}

# --- the table --------------------------------------------------------------------------------------------
# 'ask' is the spelling handed to the DEFINITION (settings.color_format): the texture encoders are asked in the
# delivery layouts they key the identity VUI on, obs-x264 in its own parser's name. An rgb cell puts the request
# on the definition and leaves the canvas YUV, so a session-wide decision cannot satisfy it. 'ten' marks a 10-bit
# ask and prunes the encoders that cannot reach 10 bits.
#
# 'ok_pix' is what the definition's request obliges the FILE to carry. It is the gate that stops a channel test
# from being passed by an encode that never took part: measured 2026-12-05, a QSV H.264 cell naming GBRA came out
# yuv420p / tv / bt709 (the texture path rerouted to the soft encoder), and every dominance rule still passed -
# a colour-space transform does not permute channels, so pixels alone cannot refuse a silent 4:2:0 fallback. The
# accepted set is therefore pinned to the RGB sample families, plus the 4:4:4 carriers for the row that asks for
# one by name.
#
# The qsv-h264-gbra row is the HAND-WRITTEN route, and it stays on purpose: since round 160 the UI cannot produce
# such a definition at all (the Color Format dropdown of obs_qsv11_v2 offers NV12 and nothing else, which
# t84-rgb-offer pins against the plugin's own runtime probe), so what this cell scores is the refusal a profile
# that already carries the request has to speak. Do not "clean it up" into a requirement that the encode
# produce RGB: on this family of adapters H.264 cannot be fed 4:4:4 samples at all (obs-qsv-test.cpp asks MFX
# that question and prints the answer), and a cell that demanded it would only be satisfiable by a bug.
$CELL_ROWS = @(
	@{ id = 'nvenc-h264-gbra'; encoder = 'obs_nvenc_h264_tex'; ask = 'GBRA'; rgb = $true; ok_pix = '^(gbr|bgra|argb|rgb|x2rgb)'; container = 'mkv' },
	@{ id = 'nvenc-hevc-gbra'; encoder = 'obs_nvenc_hevc_tex'; ask = 'GBRA'; rgb = $true; ok_pix = '^(gbr|bgra|argb|rgb|x2rgb)'; container = 'mkv' },
	@{ id = 'nvenc-hevc-gbr10'; encoder = 'obs_nvenc_hevc_tex'; ask = 'GBR10'; rgb = $true; ten = $true; ok_pix = '^(gbr|bgra|argb|rgb|x2rgb)'; container = 'mkv' },
	# Y410 by name is a different ask: in OBS that layout is a 10-bit 4:4:4 YUV carrier (format_is_yuv() says
	# true), so NVENC keeps the canvas's matrix and range and the file reads yuv444p10le / bt709 - which is
	# correct, not a fallback. This row measures that a 4:4:4 delivery also keeps the channels.
	@{ id = 'nvenc-hevc-y410-444'; encoder = 'obs_nvenc_hevc_tex'; ask = 'Y410'; rgb = $true; ten = $true; ok_pix = '^(gbr|yuv444|y410)'; container = 'mkv' },
	@{ id = 'qsv-hevc-gbra'; encoder = 'obs_qsv11_hevc'; ask = 'GBRA'; rgb = $true; ok_pix = '^(gbr|bgra|argb|rgb|x2rgb)'; container = 'mkv' },
	@{ id = 'qsv-hevc-gbr10'; encoder = 'obs_qsv11_hevc'; ask = 'GBR10'; rgb = $true; ten = $true; ok_pix = '^(gbr|bgra|argb|rgb|x2rgb)'; container = 'mkv' },
	@{ id = 'qsv-h264-gbra'; encoder = 'obs_qsv11_v2'; ask = 'GBRA'; rgb = $true; ok_pix = '^(gbr|bgra|argb|rgb|x2rgb)'; container = 'mkv' },
	@{ id = 'x264-bgra'; encoder = 'obs_x264'; ask = 'BGRA'; rgb = $true; ok_pix = '^(gbr|bgra|argb|rgb|x2rgb)'; container = 'mkv' },
	@{ id = 'nvenc-hevc-yuv'; encoder = 'obs_nvenc_hevc_tex'; ask = $null; rgb = $false; container = 'mkv' }
)

# The page's grid: 4 columns x 4 rows. Solids in rows 0-2, the three ramps and the stripe field in row 3.
$SOLID = @(
	@{ name = 'red'; row = 0; col = 0; rgb = @(255, 0, 0) },
	@{ name = 'green'; row = 0; col = 1; rgb = @(0, 255, 0) },
	@{ name = 'blue'; row = 0; col = 2; rgb = @(0, 0, 255) },
	@{ name = 'white'; row = 0; col = 3; rgb = @(255, 255, 255) },
	@{ name = 'darkred'; row = 1; col = 0; rgb = @(128, 0, 0) },
	@{ name = 'darkgreen'; row = 1; col = 1; rgb = @(0, 128, 0) },
	@{ name = 'darkblue'; row = 1; col = 2; rgb = @(0, 0, 128) },
	@{ name = 'black'; row = 1; col = 3; rgb = @(0, 0, 0) },
	@{ name = 'orange'; row = 2; col = 0; rgb = @(255, 128, 0) },
	@{ name = 'lime'; row = 2; col = 1; rgb = @(128, 255, 0) },
	@{ name = 'azure'; row = 2; col = 2; rgb = @(0, 128, 255) },
	@{ name = 'violet'; row = 2; col = 3; rgb = @(128, 0, 255) }
)
$RAMPS = @(
	@{ name = 'rampR'; row = 3; col = 0; ch = 0 },
	@{ name = 'rampG'; row = 3; col = 1; ch = 1 },
	@{ name = 'rampB'; row = 3; col = 2; ch = 2 }
)
$STRIPE = @{ name = 'stripes'; row = 3; col = 3 }
$TOL = 20        # a solid patch must sit within this of the page's value, per channel
$DOMINANCE = 100 # how far a primary's winning channel must beat the other two

# --- one OBS session per cell ----------------------------------------------------------------------------
function Set-CellProfile {
	param([string]$Name, $Row, [string]$RecDir)

	$null = pg_install_profile -Name $Name -Destinations 1
	# The collection is this case's own fixture: one browser source painting the pattern at 1:1 on the canvas.
	# The source is staged in the shape the PLUGIN's writer produces (is_local_file + local_file, url empty -
	# obs-browser-plugin.cpp is_local_file_modified / BrowserSource::Update), not a hand-typed file:/// URL: a
	# fixture written from the schema instead of from the writer is how a test ends up exercising a code path no
	# user ever takes (AGENTS 9.11's lesson about the built-in service files, applied to a source).
	$path = Join-Path $PG.Scenes "$Name.json"
	if (Test-Path $path) { Remove-Item $path -Force }
	$json = [System.IO.File]::ReadAllText($patternCollection)
	$page = $patternHtml -replace '\\', '/'
	$json = $json.Replace('{{NAME}}', $Name).Replace('{{PATTERN}}', $page)
	[System.IO.File]::WriteAllText($path, $json)

	$dir = Join-Path $PG.Profiles $Name
	if (Test-Path $RecDir) { Remove-Item $RecDir -Recurse -Force }
	New-Item -ItemType Directory -Force -Path $RecDir | Out-Null

	$def = [ordered]@{ id = 'def-channels'; label = "t83 $($Row.id)"; kind = 'video'; type = $Row.encoder;
			origin = 'user'; canvas_index = 0 }
	$st = @{ bitrate = 2500; rate_control = 'CBR'; keyint_sec = 2 }
	if ($Row.ask) { $st['color_format'] = $Row.ask }
	$def['settings'] = $st
	[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'),
		(@{ version = 1; defs = @($def) } | ConvertTo-Json -Depth 8))
	[System.IO.File]::WriteAllText((Join-Path $dir 'recording_encoder.json'),
		'{ "version": 1, "video": [ "def-channels" ], "audio": [] }')

	$iniPath = Join-Path $dir 'basic.ini'
	$ini = [System.IO.File]::ReadAllText($iniPath)
	$ini = $ini -replace '(?m)^RecFormat2=.*$', "RecFormat2=$($Row.container)"
	$ini = $ini -replace '(?m)^RecFilePath=.*$', ('RecFilePath=' + ($RecDir -replace '\\', '/'))
	$ini = $ini -replace '(?m)^RecEncoder=.*$', 'RecEncoder=none'
	$ini = $ini -replace '(?m)^RecTracks=.*$', 'RecTracks=1'
	# The canvas stays the ordinary YUV one for every cell: the RGB request belongs to the DEFINITION, and a
	# canvas that already is RGB would let a session-wide decision answer what the card asked (AGENTS 9.14).
	$ini = $ini -replace '(?m)^ColorFormat=.*$', 'ColorFormat=NV12'
	$ini = $ini -replace '(?m)^ColorSpace=.*$', 'ColorSpace=709'
	$ini = $ini -replace '(?m)^ColorRange=.*$', 'ColorRange=Partial'
	[System.IO.File]::WriteAllText($iniPath, $ini)
}

# Decode one LATE frame to raw rgb24 and hand back its bytes plus the decoded size. Late, because the browser
# source has to finish loading - the first second of a session is a blank page, and a frame taken from it would
# score the page's absence as a channel mistake. The size comes from the file rather than from a constant: the
# patch centres are computed from it, so a scaled recording still lands on the same quarter.
function Get-FrameBytes {
	param([string]$Path, [int]$Frame)

	$json = @(& ffprobe -v error -select_streams v:0 -show_entries 'stream=width,height' -of json $Path 2>$null) -join "`n"
	if (-not $json) { return $null }
	$s = ($json | ConvertFrom-Json).streams[0]
	$w = [int]$s.width
	$h = [int]$s.height
	if ($w -lt 64 -or $h -lt 64) { return $null }
	$raw = Join-Path $PG.Work ('rgb-' + [System.IO.Path]::GetRandomFileName() + '.rgb')
	$null = & ffmpeg -y -v error -i $Path -vf "select=gte(n\,$Frame)" -frames:v 1 -f rawvideo -pix_fmt rgb24 $raw 2>$null
	if (-not (Test-Path $raw)) { return $null }
	$bytes = [System.IO.File]::ReadAllBytes($raw)
	Remove-Item $raw -Force -ErrorAction SilentlyContinue
	if ($bytes.Length -lt ($w * $h * 3)) { return $null }
	@{ bytes = $bytes; width = $w; height = $h }
}

function Get-Pixel($Frame, [int]$X, [int]$Y) {
	$o = ($Y * $Frame.width + $X) * 3
	@([int]$Frame.bytes[$o], [int]$Frame.bytes[$o + 1], [int]$Frame.bytes[$o + 2])
}

# A patch centre is a function of the grid, never a measured constant: quarter width / quarter height cells,
# sampled in the middle, which is the one place the page guarantees no antialiasing and no gradient endpoint.
function Get-PatchCentre($Frame, [int]$Row, [int]$Col) {
	$x = [int](($Col + 0.5) * $Frame.width / 4)
	$y = [int](($Row + 0.5) * $Frame.height / 4)
	@($x, $y)
}

# --- the reading, and the rules ---------------------------------------------------------------------------
# An RGB cell is scored against the page value for value; the control cell (the plain NV12 route) is scored on
# the rules that survive a colour-space transform - dominance and the white/black floors - which is what makes it
# a control instead of a free pass. $SwapRB is the -SelfTest twist: it asks the SAME pixels whether they are the
# pattern with red and blue exchanged, and the caller fails unless that reading is REJECTED.
function Test-PixelCell {
	param($Cell, $Frame, [switch]$SwapRB)

	# The rows carry 'id'; every message below names the cell, so a finding is readable without the table in
	# front of the reader (a fail that starts with " [white] ..." names nothing).
	if (-not $Cell.name) { $Cell = (@{ name = $Cell.id } + $Cell) }

	$bad = @()
	$notes = @()
	$seen = @{}
	$names = @('R', 'G', 'B')

	foreach ($p in $SOLID) {
		$c = Get-PatchCentre $Frame $p.row $p.col
		$px = Get-Pixel $Frame $c[0] $c[1]
		$seen[$p.name] = $px
		if (-not $Cell.rgb) { continue }
		$want = @($p.rgb[0], $p.rgb[1], $p.rgb[2])
		if ($SwapRB) { $want = @($want[2], $want[1], $want[0]) }
		for ($i = 0; $i -lt 3; $i++) {
			if ([Math]::Abs($px[$i] - $want[$i]) -gt $TOL) {
				$bad += ("{0} [{1}] channel {2} reads {3}, the page painted {4} (+-{5})" -f `
					$Cell.name, $p.name, $names[$i], $px[$i], $want[$i], $TOL)
			}
		}
	}

	# The user's sentence, measured: the red quarter must be red, not cyan, not yellow, not blue.
	foreach ($d in @(@{ n = 'red'; w = 0 }, @{ n = 'green'; w = 1 }, @{ n = 'blue'; w = 2 })) {
		$px = $seen[$d.n]
		$other = [Math]::Max($px[($d.w + 1) % 3], $px[($d.w + 2) % 3])
		if (($px[$d.w] - $other) -lt $DOMINANCE) {
			$bad += ("{0} [{1}] is not {1}: {2}={3} beats the other two by only {4} (needs {5}) - measured R{6} G{7} B{8}" -f `
				$Cell.name, $d.n, $names[$d.w], $px[$d.w], ($px[$d.w] - $other), $DOMINANCE, $px[0], $px[1], $px[2])
		}
	}

	$white = $seen['white']
	$black = $seen['black']
	$whiteFloor = if ($Cell.rgb) { 235 } else { 200 }
	$blackCeil = if ($Cell.rgb) { 20 } else { 40 }
	if ([Math]::Min($white[0], [Math]::Min($white[1], $white[2])) -lt $whiteFloor) {
		$bad += ("{0} [white] reads R{1} G{2} B{3}, a page of #ffffff must stay above {4} on every channel - below that the source is not painting, or is being composited/clipped on the way" -f `
			$Cell.name, $white[0], $white[1], $white[2], $whiteFloor)
	}
	if ([Math]::Max($black[0], [Math]::Max($black[1], $black[2])) -gt $blackCeil) {
		$bad += ("{0} [black] reads R{1} G{2} B{3}, a page of #000000 must stay under {4} on every channel - above that something is being lifted into the shadows (a range or a stale-frame mistake)" -f `
			$Cell.name, $black[0], $black[1], $black[2], $blackCeil)
	}

	if ($Cell.rgb) {
		foreach ($r in $RAMPS) {
			$y = [int]((($r.row + 0.5) * $Frame.height) / 4)
			foreach ($pt in @(@(0.25, 64), @(0.75, 191))) {
				$x = [int]((($r.col + $pt[0]) * $Frame.width) / 4)
				$px = Get-Pixel $Frame $x $y
				$want = $pt[1]
				if ([Math]::Abs($px[$r.ch] - $want) -gt 30) {
					$bad += ("{0} [{1}] at {2}% reads {3}={4}, the page ramps {5} from 0 to 255 (wanted {6} +-30) - a limited-range delivery reads ~16/~235 here" -f `
						$Cell.name, $r.name, [int]($pt[0] * 100), $names[$r.ch], $px[$r.ch], $names[$r.ch], $want)
				}
				for ($i = 0; $i -lt 3; $i++) {
					if ($i -ne $r.ch -and $px[$i] -gt 60) {
						$bad += ("{0} [{1}] at {2}% leaks {3} into channel {4} ({5}) - the ramp is single-channel on the page" -f `
							$Cell.name, $r.name, [int]($pt[0] * 100), $px[$i], $names[$i], $px[$r.ch])
					}
				}
			}
		}

		# 16 samples across the stripe field, deliberately PHASE-FREE. Which bar is red depends on where the
		# browser anchors the CSS gradient, and that is not what this measures (the first run of this case
		# asserted the phase and went red on a perfect encode). What a 4:4:4 delivery owes is that every sample
		# is still a saturated red or a saturated green: 4:2:0 averages each red/green pair toward yellow, which
		# pulls |R-G| down, lifts the blue channel and destroys the alternation. So the three claims are
		# saturation per sample, both colours present, and the colour changing across the field.
		$seq = @()
		$sat = 0
		$reds = 0
		$greens = 0
		for ($k = 0; $k -lt 16; $k++) {
			$x = [int]((($STRIPE.col + ($k + 0.5) / 16.0) * $Frame.width) / 4)
			$y = [int]((($STRIPE.row + 0.5) * $Frame.height) / 4)
			$px = Get-Pixel $Frame $x $y
			$redness = $px[0] - $px[1]
			$c = if ($redness -ge 60) { 'r' } elseif ($redness -le -60) { 'g' } else { 'y' }
			# Saturated means "one of R/G is at the top, the other at the bottom, and BLUE is down there too" -
			# the blue term is what separates a pure red/green bar from a yellow or white one, which is exactly
			# what a subsampled delivery turns the pair into. (The first draft of this line asked for
			# min(R,G) - B >= 150 instead, which no pixel of a pure red bar can satisfy: min(255,0) is 0.)
			if ($c -ne 'y' -and [Math]::Abs($redness) -ge 200 -and $px[2] -le 55) { $sat++ }
			if ($c -eq 'r') { $reds++ } elseif ($c -eq 'g') { $greens++ }
			$seq += ('{0}{1}' -f $c, $redness)
		}
		$alt = 0
		for ($k = 1; $k -lt 16; $k++) { if ($seq[$k][0] -ne $seq[$k - 1][0]) { $alt++ } }
		if ($sat -lt 14) {
			$bad += ("{0} [stripes] only {1} of 16 samples are a saturated red or green (needs 14): {2} - a 4:2:0 delivery averages this field toward yellow" -f `
				$Cell.name, $sat, ($seq -join ' '))
		}
		if ($reds -lt 3 -or $greens -lt 3) {
			$bad += ("{0} [stripes] reads {1} red and {2} green columns; the page paints 8 of each, so one channel has been flattened" -f `
				$Cell.name, $reds, $greens)
		}
		if ($alt -lt 6) {
			$bad += ("{0} [stripes] changes colour only {1} time(s) across 16 samples (needs 6): {2}" -f `
				$Cell.name, $alt, ($seq -join ' '))
		}
		$notes += ("{0}: stripe field {1}/16 saturated, {2} red / {3} green, {4} transitions" -f `
			$Cell.name, $sat, $reds, $greens, $alt)
		$notes += ("{0}: red={1} green={2} blue={3} white={4} black={5} | orange={6} lime={7} azure={8} violet={9}" -f `
			$Cell.name, ($seen['red'] -join ','), ($seen['green'] -join ','), ($seen['blue'] -join ','),
			($seen['white'] -join ','), ($seen['black'] -join ','), ($seen['orange'] -join ','),
			($seen['lime'] -join ','), ($seen['azure'] -join ','), ($seen['violet'] -join ','))
	}

	@{ measured = $true; fails = $bad; notes = $notes; seen = $seen }
}

# --- the run ----------------------------------------------------------------------------------------------
# The tag line beside the pixels, never instead of them: a cell that reads red-as-red while tagging itself bt709
# is still a defect, but t82 owns that claim - here the tags are the caption that lets a reader tell the two
# stories of a red apart (the encoder scrambled the channels / the encoder scrambled nothing and a writer lied).
function Get-TagFacts {
	param([string]$Path)
	$fields = 'codec_name,profile,pix_fmt,color_range,color_space,color_primaries,color_transfer'
	$json = @(& ffprobe -v error -select_streams v:0 -show_entries "stream=$fields" -of json $Path 2>$null) -join "`n"
	if (-not $json) { return @{} }
	$s = ($json | ConvertFrom-Json).streams[0]
	if (-not $s) { return @{} }
	$s
}

# Split into a NEW variable and refuse a filter that names no row (AGENTS 8, rule 8): a comma arriving as one
# argument must not select nothing, and a typo must not become an empty matrix that prints PASS.
$wantIds = @($Cells | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
foreach ($w in $wantIds) {
	if (-not (@($CELL_ROWS | Where-Object { $_.id -eq $w }).Count)) {
		pg_check $false "the -Cells filter names '$w', which is not in this case's table - a filter that matches nothing is not a run"
	}
}
$sel = @(if ($wantIds.Count) { $CELL_ROWS | Where-Object { $wantIds -contains $_.id } } else { $CELL_ROWS })

pg_say "t83 - $($sel.Count) channel-order cell(s); pattern: $patternHtml"
$rows = @()
$selfCandidate = $null
foreach ($row in $sel) {
	pg_say "  run   $($row.id)"
	$recDir = Join-Path $PG.Work ('t83\' + $row.id)
	Set-CellProfile -Name 'pregate-t83' -Row $row -RecDir $recDir

	$crashesBefore = pg_crash_names
	$logsBefore = pg_log_names
	# rec-stop@9 records nine seconds (the page needs its first seconds to load), and quit@15 closes the app
	# itself so obs_shutdown() and the object sweep really run (AGENTS 3: a killed run tests no teardown).
	$proc = pg_start_obs -Profile 'pregate-t83' -Collection 'pregate-t83' -Actions 'rec-stop@9,quit@15' -Record
	$exited = pg_wait_self_exit $proc 180
	if (-not $exited) { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
	Start-Sleep -Seconds 2

	$log = pg_newest_log $logsBefore
	$null = pg_save_log -Log $log -Name ('t83-' + $row.id)
	$text = if ($log) { [System.IO.File]::ReadAllText($log.FullName) } else { '' }
	$files = @(Get-ChildItem $recDir -Filter ('*.' + $row.container) -ErrorAction SilentlyContinue | Sort-Object LastWriteTime)
	if (-not $files.Count) {
		$why = 'no file was written'
		foreach ($pat in @('Failed to create', 'not supported', 'is not a format name', 'fake high-fidelity',
					'could not be created', 'failed to start', 'refus')) {
			$m = [regex]::Match($text, '[^\r\n]*' + [regex]::Escape($pat) + '[^\r\n]*')
			if ($m.Success) { $why = $m.Value.Trim(); break }
		}
		$rows += @{ cell = $row; measured = $false; skip = "$($row.id) - $why" }
		pg_say "  SKIP  $($row.id) - $why"
		continue
	}

	$frame = Get-FrameBytes -Path $files[-1].FullName -Frame 90
	if (-not $frame) {
		$why = "$($row.id): no frame could be decoded from $($files[-1].Name) - an unreadable file is a failure, not a skip"
		$rows += @{ cell = $row; measured = $true }
		pg_check $false $why
		continue
	}

	# A uniformly black frame is the shape of a missing CEF as much as of a broken encode, and the two must not
	# be confused: name the plugin's own sentence when it has one and SKIP, because the pixels are nobody's
	# witness when nobody painted them.
	$maxAny = 0
	foreach ($p in $SOLID) {
		$c = Get-PatchCentre $frame $p.row $p.col
		foreach ($v in (Get-Pixel $frame $c[0] $c[1])) { if ($v -gt $maxAny) { $maxAny = $v } }
	}
	if ($maxAny -lt 24) {
		$m = [regex]::Match($text, '[^\r\n]*(browser|Failed to create source|cef|libcef)[^\r\n]*', 'IgnoreCase')
		$why = if ($m.Success) { $m.Value.Trim() } else { "every patch centre reads under 24 (max $maxAny) and the log names no source failure" }
		$rows += @{ cell = $row; measured = $false; skip = "$($row.id) - the browser source painted nothing: $why" }
		pg_say "  SKIP  $($row.id) - the browser source painted nothing: $why"
		continue
	}

	$tags = Get-TagFacts $files[-1].FullName
	$tagLine = 'codec={0} profile={1} pix={2} range={3} space={4} pri={5} trc={6}' -f `
		$tags.codec_name, $tags.profile, $tags.pix_fmt, $tags.color_range, $tags.color_space, $tags.color_primaries,
		$tags.color_transfer
	pg_say "  note  $($row.id) tags: $tagLine"

	# An RGB ask has to be visible in the SAMPLES, not only in the tags a writer chose. The control row is the
	# proof this is needed: measured 2026-12-05, a QSV H.264 cell naming GBRA came out yuv420p / bt709 and every
	# pixel rule above still passed, because a colour-space transform does not permute channels - pixels cannot
	# refuse a silent 4:2:0 fallback on their own. Name the pipeline's own sentence when it spoke (a reroute is a
	# readable answer), and refuse the cell when nothing did (AGENTS 9.14: a request not honoured is spoken).
	if ($row.ok_pix) {
		$pixNow = "$($tags.pix_fmt)" -replace '^yuvj', 'yuv'
		if ($pixNow -and $pixNow -notmatch $row.ok_pix) {
			$why = $null
			foreach ($pat in @('not supported', 'fall back', 'rerout', 'refus', 'requires NV12',
						'is not a format name', 'fake high-fidelity', '444Unsupported')) {
				$m = [regex]::Match($text, '[^\r\n]*' + [regex]::Escape($pat) + '[^\r\n]*')
				if ($m.Success) { $why = $m.Value.Trim(); break }
			}
			if ($why) {
				$skip = "$($row.id) - the definition asked for $($row.ask), the file carries $pixNow, and the pipeline said: $why"
				$rows += @{ cell = $row; measured = $false; skip = $skip }
				pg_say "  SKIP  $skip"
			} else {
				$rows += @{ cell = $row; measured = $true }
				pg_check $false ("{0} - the definition asked for {1}, the file carries {2} tagged range={3} space={4}, and no refusal was logged: a request that cannot be honoured has to be spoken" -f `
					$row.id, $row.ask, $pixNow, $tags.color_range, $tags.color_space)
			}
			continue
		}
	}

	$t = Test-PixelCell -Cell $row -Frame $frame
	$rows += @{ cell = $row; result = $t; measured = $true }
	if ($row.rgb -and -not $selfCandidate) { $selfCandidate = @{ row = $row; frame = $frame } }

	if ($Probe) {
		foreach ($n in $t.notes) { pg_say "  meas  $n" }
		continue
	}
	foreach ($f in $t.fails) { pg_check $false $f }
	foreach ($n in $t.notes) { pg_say "  note  $n" }
	if (-not $t.fails.Count) { pg_check $true "$($row.id): the channels in the file are the channels the page painted" }
	if (@(pg_new_crashes $crashesBefore).Count) { pg_check $false "$($row.id): crash report after a recording" }
	if (-not $exited) { pg_check $false "$($row.id): OBS never quit on its own, so its teardown was not tested" }
}

# --- the reader itself ------------------------------------------------------------------------------------
# Same rule as t82: a case that cannot go red measures nothing. Ask the SAME bytes whether they are the pattern
# with red and blue exchanged - the exact defect this file exists to catch - and the reader must reject it.
if ($SelfTest) {
	if (-not $selfCandidate) {
		pg_check $false 'self-test: no measured RGB cell to falsify - the reader was never exercised'
	} else {
		$twisted = Test-PixelCell -Cell $selfCandidate.row -Frame $selfCandidate.frame -SwapRB
		if ($twisted.fails.Count) {
			pg_check $true ("self-test: exchanging red and blue made {0} red ({1} finding(s)), so the pixels are really being read" -f `
				$selfCandidate.row.id, $twisted.fails.Count)
		} else {
			pg_check $false "self-test: $($selfCandidate.row.id) stayed green with red and blue exchanged - the reader is not looking at the picture"
		}
	}
}

$measured = @($rows | Where-Object { $_.measured }).Count
$skipped = @($rows | Where-Object { -not $_.measured })
pg_say "  note  measured $measured of $($rows.Count) cell(s); skipped $($skipped.Count)"
foreach ($s in $skipped) { pg_say "  note    skipped: $($s.skip)" }
if (-not $rows.Count) { pg_check $false 'no cell ran at all - a matrix that measures nothing is not a pass' }
elseif (-not $measured) { pg_check $false 'not one cell was measured - every cell was skipped, which is not a pass either' }

pg_kill_strays
pg_verdict $caseName
exit $global:PGCODE





