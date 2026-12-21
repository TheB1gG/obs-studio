# t76 - does **encoder sharing work for QSV**, and what does a destination's start/stop cost the connections
# that keep running?
#
# The report (2026-11-29): "can you check if the encoder sharing works for qsv? for some reason we lag frames
# everytime a destination starts or stops which includes a running and shared quicksync encode". Two questions,
# and this case answers the first one on the wire and puts the second one on the record as a number.
#
# The instrument is libobs' own: `log_frame_info` (obs-output.c) records the video thread's lagged-frame counter
# when an output starts and prints, at its stop, `Total drawn frames: A (B attempted)` plus
# `Number of lagged frames due to rendering lag/stalls: X (Y%)` - so **every connection reports the render
# stalls that happened while it was up**, and the lag a *sibling's* start/stop costs a connection that never
# stopped is attributable to that event. A connection that lived through no event is the baseline.
#
# Sharing side, the arithmetic AGENTS 9.16 owns: two QSV ladders agreeing on 1280x720@30 and 640x360@30 must
# collapse 6 named video encodes to **4** encode sessions (a creates 3, b joins 2 and creates 512x288), each
# path must carry its 3 video renditions + the shared audio mix, and the QSV plugin must be the one encoding
# (`[obs-qsv11: ...]`). The codec sits in the rendition key, so a QSV rendition and an NVENC rendition of the same geometry are
# separate sets - which is what makes the box's QSV session budget the thing to watch: Intel's adapter caps
# concurrent encode sessions, and a create that fails is a **finding**, not noise, so the refusal lines are
# asserted absent (the encode-budget row of the inventory is the product half of that).
#
# The lag side, on the timeline below: Primary runs from the start to 64 s, and during that window Backup is
# stopped (34 s), restarted (46 s) and stopped again (58 s). Primary's stop block therefore carries the stalls
# of all three events, and Backup's first connection - which lived through no event - is the baseline.
#
# The bounds asserted below are the shape measured on 2026-11-29, and the two answers the case produced:
# **sharing works for QSV** (6 named video encodes -> 4 video renditions + 1 shared audio mix = 5 encode sessions,
# 3 objects encoded once and uploaded by both connections, 2 pool join events, every path online with 4 tracks,
# no Intel session-cap refusal), and the stall the report describes is **the create of a QSV encoder that had to
# reroute**: on this box the app renders on the NVIDIA adapter, so `obs_qsv11_v2` reroutes to
# `obs_qsv11_soft_v2` ("app not on intel GPU, fall back to old qsv encoder"), and that create costs 765 ms in
# this fixture and 0.8-1.2 s in the user's 4K/60 session; a Stop costs 340 ms here, 1.16 s there. The frontend
# does not make that cost - it sits in the plugin's create path.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't76-qsv-shared-rendition-lag'
	exit $global:PGCODE
}

$profile = 'pregate-t76'
[void](pg_install_profile -Name $profile -Destinations 2)
$dir = Join-Path $PG.Profiles $profile
$session = pg_ingest_start 't76'
pg_say "  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))"

# QuickSync on every rendition: `obs_qsv11_v2` is the plugin's H.264 QSV encoder (obs-qsv11.c), the id the user's own
# card overrides to. The two ladders share the 720p30 and 360p30 renditions - and the 720p30 row carries **the
# scaler the provider's own document gives each card** (`$scaler720`: BICUBIC on one card, BILINEAR on the
# other, which is what Twitch really sends for one rendition to two cards). The rendition key carries the scaler
# (one encoder, one mix, one scale operation), so the shared 720p30 rendition is ONE encode only when the cards'
# `shared` def supplies the scaler - that is round 95's fix, and the fixture is shaped to tell the two states
# apart: pre-fix Backup encodes 2 renditions (its own 720p30), post-fix it encodes 1 and uploads 2. The same row also
# carries **the colour the provider's document gives each card** (`$color720`: NV12/709/Partial on one card,
# P010/601/Full on the other) - format, colour-space and range are the remaining components of the rendition key and
# decide the mix the encoder renders, so they are round 97's half of the same fixture: one encode only when the
# shared def settles the trio, and the case names both the trio in force and the row's trio it replaced.
function Write-Ladder([string]$path, [int]$port, [int]$extraW, [int]$extraH, [int]$extraKbps, [string]$configId,
		      [string]$scaler720, [string]$color720) {
	$text = @'
{
  "audio_configurations": { "live": [ { "channels": 2, "codec": "aac", "settings": { "bitrate": 160 }, "track_id": 0 } ], "vod": [] },
  "encoder_configurations": [
    { "type": "obs_qsv11_v2", "width": 1280, "height": 720, "framerate": { "numerator": 30, "denominator": 1 },
      "gpu_scale_type": "__SC720__",
      __C720__,
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": 2500, "keyint_sec": 2, "rate_control": "CBR" } },
    { "type": "obs_qsv11_v2", "width": 640, "height": 360, "framerate": { "numerator": 30, "denominator": 1 },
      "gpu_scale_type": "OBS_SCALE_BICUBIC",
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": 600, "keyint_sec": 2, "rate_control": "CBR" } },
    { "type": "obs_qsv11_v2", "width": __W__, "height": __H__, "framerate": { "numerator": 30, "denominator": 1 },
      "gpu_scale_type": "OBS_SCALE_BILINEAR",
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": __KB__, "keyint_sec": 2, "rate_control": "CBR" } }
  ],
  "ingest_endpoints": [
    { "protocol": "RTMP", "url_template": "rtmp://127.0.0.1:{{PORT}}/live/{stream_key}" }
  ],
  "meta": { "config_id": "__CID__", "required_encode_resource_estimate_percent": 10,
            "schema_version": "2025-01-25", "service": "pregate" }
}
'@
	$text = $text.Replace('{{PORT}}', "$port").Replace('__W__', "$extraW").Replace('__H__', "$extraH").Replace(
		'__KB__', "$extraKbps").Replace('__CID__', $configId).Replace('__SC720__', $scaler720).Replace(
		'__C720__', $color720)
	[System.IO.File]::WriteAllText($path, $text)
}

$ladderA = Join-Path $dir 'ladder-a.json'
$ladderB = Join-Path $dir 'ladder-b.json'
Write-Ladder $ladderA $session.port 852 480 1000 '00000000-0000-0000-0000-0000000001a7' 'OBS_SCALE_BICUBIC' `
	'"format": "VIDEO_FORMAT_NV12", "colorspace": "VIDEO_CS_709", "range": "VIDEO_RANGE_PARTIAL"'
Write-Ladder $ladderB $session.port 512 288 400 '00000000-0000-0000-0000-0000000001b7' 'OBS_SCALE_BILINEAR' `
	'"format": "VIDEO_FORMAT_P010", "colorspace": "VIDEO_CS_601", "range": "VIDEO_RANGE_FULL"'

# One def, `shared`, on the 720p30 row of **both** cards, and it names the scaler **and the colour trio** - the
# promise the mode makes (AGENTS 9.16). Written the way the pane writes it (EncoderPool::save): staging a
# provider row into a def stores that row's `format`/`colorspace`/`range` on the def (the destination page does
# it), so a real shared def carries a trio, and a shared rendition is one encode only because the def imposes it.
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), @'
{
  "version": 1,
  "defs": [
    {
      "id": "t76-shared-720p30-qsv",
      "label": "720p30 -> QSV (shared, bicubic)",
      "kind": "video",
      "type": "obs_qsv11_v2",
      "origin": "manual",
      "provider_row": "720p30",
      "width": 1280,
      "height": 720,
      "framerate": { "numerator": 30, "denominator": 1 },
      "gpu_scale_type": "OBS_SCALE_BICUBIC",
      "format": "VIDEO_FORMAT_NV12",
      "colorspace": "VIDEO_CS_709",
      "range": "VIDEO_RANGE_PARTIAL",
      "canvas_index": 0,
      "settings": { "rate_control": "CBR", "bitrate": 2500, "keyint_sec": 2 },
      "ladder_override": "shared",
      "override_destinations": [ "a", "b" ]
    }
  ]
}
'@)


foreach ($spec in @(@('service.json', 'pregate-a'), @('service_b.json', 'pregate-b'))) {
	[System.IO.File]::WriteAllText((Join-Path $dir $spec[0]),
		('{"type":"rtmp_custom","settings":{"server":"rtmp://127.0.0.1:' + $session.port +
		'/live","key":"' + $spec[1] + '"}}'))
}

$ini = Join-Path $dir 'basic.ini'
$cur = [System.IO.File]::ReadAllText($ini)
$anchors = @(@("[Stream-a]`nName=Primary`nEnabled=true`nFollowsProfileService=true", $ladderA),
	@("[Stream-b]`nName=Backup`nEnabled=true`nOwnService=true", $ladderB))
$armed = $cur
foreach ($pair in $anchors) {
	pg_check $cur.Contains($pair[0]) "the installed profile carries the section this case arms ($($pair[0].Split("`n")[0]))"
	$armed = $armed.Replace($pair[0], $pair[0] + "`nEnableMultitrackVideo=true" +
		"`nMultitrackVideoConfigFile=" + $pair[1].Replace([char]92, '/'))
}
$armed = $armed.Replace("[Stream1]", "[Stream1]`nEnableMultitrackVideo=true")
[System.IO.File]::WriteAllText($ini, $armed)

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
# Primary runs the whole session and is the measured connection: it is live from ~14 s and stops at 64 s, and
# inside that window Backup is stopped (34 s), restarted (46 s) and stopped again (58 s) - the three events the
# report names. Backup's first connection (10-34 s) lives through no event: that is the baseline.
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@10,stop-dest:b@34,restart-dest:b@46,stop-dest:b@58,stop-dest:a@64,quit@72'

# The wire, read while the app is alive (AGENTS 9.14): each path must carry its 3 video renditions + the audio mix,
# and Backup must answer the same way twice (t67's J1 rule survives the QSV switch).
function Read-IngestLog {
	try {
		$fs = [System.IO.File]::Open($session.log, 'Open', 'Read', 'ReadWrite')
		$sr = New-Object System.IO.StreamReader($fs)
		$read = $sr.ReadToEnd()
		$sr.Dispose()
		$fs.Dispose()
		return $read
	} catch {
		pg_say "  note  the ingest log could not be read: $($_.Exception.Message)"
		return ''
	}
}
$ingestLog = ''
$bPubs = 0
for ($i = 0; $i -lt 34; $i++) {
	$read = Read-IngestLog
	if ($read) { $ingestLog = $read }
	$bPubs = ([regex]::Matches($ingestLog, "is publishing to path 'live/pregate-b'")).Count
	$bFour = ([regex]::Matches($ingestLog, '\[path live/pregate-b\] stream is available and online, 4 tracks')).Count
	$aFour = ([regex]::Matches($ingestLog, '\[path live/pregate-a\] stream is available and online, 4 tracks')).Count
	if ($bPubs -ge 2 -and $bFour -ge 2 -and $aFour -ge 1) { break }
	Start-Sleep -Seconds 2
}
foreach ($m in [regex]::Matches($ingestLog, '\[path (\S+)\] stream is available and online, (\d+) tracks \(([^)]*)\)')) {
	pg_say "  note  ingest: $($m.Groups[1].Value) online with $($m.Groups[2].Value) tracks ($($m.Groups[3].Value))"
}

$exited = pg_wait_self_exit $proc 240
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2
# --- assertions
$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't76'
if (-not $log) { pg_ingest_stop $session; pg_check $false 'OBS wrote a log file'; pg_verdict 't76-qsv-shared-rendition-lag'; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# --- (1) the encode really ran on QuickSync, and the adapter granted every rendition
pg_check ($text -match 'qsv encoder') 'the ladder encoded on the QSV plugin (the encoder settings block of a qsv encoder printed)'
pg_check ($text -match 'app not on intel GPU, fall back to old qsv encoder') 'the hybrid-graphics reroute the report is about: the app renders on the NVIDIA adapter, so every QSV rendition reroutes to the non-texture soft encoder'
$creates = ([regex]::Matches($text, 'app not on intel GPU')).Count
pg_say "  note  QSV encoder creates in this run: $creates; obs_qsv11_v2 named $(([regex]::Matches($text, 'obs_qsv11_v2')).Count) time(s) in the log"
# Intel caps concurrent encode sessions per adapter; a refused create is a finding to name, not noise (the
# encode-budget row of the inventory is the product half of that). The fingerprints are QSV's own words - the
# module-load lines ('Failed to initialize module') are this box's known noise and must not be matched here.
foreach ($p in @('MFX_ERR', 'Create Session failed', 'MFXVideoENCODE_Init', 'No available adapter', 'INCOMPATIBLE_CLIENT_KEY')) {
	$hits = ([regex]::Matches($text, "(?i)$p")).Count
	if ($hits) { pg_say "  note  QSV failure fingerprint '$p' x$hits" }
	pg_check ($hits -eq 0) "no QSV create failure ('$p'): the adapter granted every rendition this ladder asked for"
}

# --- (2) the sharing arithmetic, on QSV renditions (AGENTS 9.16)
$m = [regex]::Match($text, 'multitrack-video fan-out: (\d+) destination\(s\) name (\d+) video and (\d+) audio ' +
	'encoder object\(s\) = (\d+) encode session\(s\) before sharing; they encode (\d+) distinct rendition ' +
	'set\(s\), so this session runs (\d+) encode session\(s\) - (\d+) object\(s\) are encoded once')
pg_check ($m.Success) 'the fan-out printed its sharing arithmetic for the QSV ladder'
if ($m.Success) {
	$namedV = [int]$m.Groups[2].Value
	$sets = [int]$m.Groups[5].Value
	$runs = [int]$m.Groups[6].Value
	$shared = [int]$m.Groups[7].Value
	pg_say "  note  fan-out: $namedV video + $([int]$m.Groups[3].Value) audio named, $sets rendition set(s), $runs encode session(s), $shared object(s) encoded once"
	pg_check ($namedV -eq 6) 'two 3-rendition ladders named 6 video encodes before sharing'
	pg_check ($runs -lt $namedV) "the session runs fewer encode sessions than the fan-out named ($runs < $namedV): QSV renditions are shared"
	pg_check ($shared -ge 2) "the overlapping renditions are encoded once and uploaded by both connections ($shared object(s))"
	pg_check ($sets -eq 5) 'the ladder collapses to 4 video renditions + 1 shared audio mix = 5 sets'
}
$joins = ([regex]::Matches($text, "multitrack encoder pool: destination '[^']+' joins the rendition set")).Count
pg_say "  note  pool join events: $joins"
pg_check ($joins -ge 2) 'a destination joined an existing rendition set, so the join path ran against QSV objects'

# --- (2b) the def's scaler and colour trio are what make the provider's differing rows ONE encode
#     (rounds 95 and 97, AGENTS 9.16).
# The two cards' 720p30 rows carry different scalers AND different colour (the fixture mirrors what Twitch
# really sends); the shared def names one of each, so the rendition is one identity and the second card uploads on
# it. Pre-fix the answer is `encodes 2 ... uploads 1` - Backup creates a second QSV session for the same
# rendition, and pays its ~1 s.
$enc = [regex]::Matches($text, "MultitrackVideoOutput: destination '([^']+)' encodes (\d+) video encoder\(s\) for its (\d+) rendition\(s\), uploads (\d+) rendition\(s\)")
foreach ($e in $enc) {
	pg_say "  note  per connection: $($e.Groups[1].Value) encodes $($e.Groups[2].Value) of $($e.Groups[3].Value) rendition(s), uploads $($e.Groups[4].Value)"
}
$backup = @($enc | Where-Object { $_.Groups[1].Value -eq 'Backup' })
pg_check ($backup.Count -ge 1) "the per-connection sharing line ran for Backup ($($backup.Count) time(s))"
if ($backup.Count -ge 1) {
	pg_check ([int]$backup[0].Groups[2].Value -eq 1) "Backup encodes 1 of its 3 renditions (measured $($backup[0].Groups[2].Value)): the shared 720p30 row carries the def's scaler, so it is one encode"
	pg_check ([int]$backup[0].Groups[4].Value -eq 2) "Backup uploads 2 renditions on encodes a connection made before it (measured $($backup[0].Groups[4].Value)): 720p30 and 360p30"
}
# The scaler in force is spoken on the override line, so the session is readable from its log (AGENTS 9.14).
$spoken = ([regex]::Matches($text, "overrides its ladder row '720p30'[^\n]*scaler OBS_SCALE_BICUBIC")).Count
pg_say "  note  override lines naming the def's scaler in force: $spoken"
pg_check ($spoken -ge 2) 'both cards state the scaler the shared encode runs, so the def outranking the provider row is on the record'
pg_say "  note  QSV encoder creates across the run: $creates (4 distinct renditions + 1 for Backup's restart of its own)"
pg_check ($creates -le 5) "the run created at most 5 QSV sessions (measured $creates): the shared 720p30 rendition was not encoded twice"
# The colour trio, the same shape one round later (round 97, AGENTS 9.16): the two rows name **different**
# colour, and format/colour-space/range are the remaining three components of the rendition key - they also decide
# the mix the encoder renders (create_video_encoder applies them as the preferred format/colour-space/range).
# Until now the trio was the one part of the key with no lever at all: a `shared` def that named none left the
# provider's per-card colour splitting one rendition into two encodes, and the second card paid a second QSV
# create. The def names the trio now, so the case asserts both halves of the promise: one encode, and the line
# stating the value in force next to the row's value it replaced (AGENTS 9.14).
$defColor = ([regex]::Matches($text, 'overrides its ladder row .{0,300}?colour NV12/VIDEO_CS_709/VIDEO_RANGE_PARTIAL')).Count
pg_say "  note  override lines naming the def's colour trio (NV12/709/Partial): $defColor"
pg_check ($defColor -ge 2) "both cards' 720p30 override lines name the def's trio, so the identity and the encode carry one colour ($defColor line(s))"
$rowColor = ([regex]::Matches($text, "card's row named P010/VIDEO_CS_601/VIDEO_RANGE_FULL")).Count
pg_say "  note  override lines naming the row's own trio that the def replaced: $rowColor (Backup ran $($backup.Count) connection(s))"
# The note belongs to the card whose row the def overrode, and to that card's connections - Backup runs twice in
# this timeline (its first connection and its restart), Primary's rows already carry the def's trio.
pg_check ($rowColor -eq $backup.Count) "the row's trio is named on exactly the connections whose row the def overrode ($rowColor line(s), Backup's $($backup.Count) connection(s))"
$primNote = ([regex]::Matches($text, "destination 'Primary' overrides its ladder row .{0,300}?row named")).Count
pg_check ($primNote -eq 0) "Primary's line carries no such note, because its row already named the def's trio - the note means a value was replaced ($primNote line(s))"

# --- (3) the wire: both paths carry the full ladder, twice for Backup
pg_check ($bPubs -ge 2) "Backup published on its own path twice (the ingest saw $bPubs)"
pg_check ($aFour -ge 1) 'the Primary path is online with its 4 tracks'
pg_check ($bFour -ge 2) "Backup reached 4 tracks on both of its connections ($bFour)"
pg_check ($ingestLog -notmatch '\[path live/pregate-b\] stream is available and online, 2 tracks') 'Backup never fell back to a plain 2-track connection'
pg_check ($text -notmatch 'Missing keyframe') 'no Missing keyframe in the session'
pg_check ($text -notmatch 'were remaining') 'nothing was left registered at exit'

# --- (4) the stall a start/stop costs the connections that keep running.
# Each connection's stop block carries the video thread's lag over its own lifetime (obs-output.c:log_frame_info),
# and the destination-stop witness line names which connection the block belongs to. Primary is live across
# Backup's stop, restart and stop; Backup's first connection lives through no event - that is the baseline.
$label = 'startup'
$blocks = New-Object System.Collections.Generic.List[object]
foreach ($line in ($text -split "`n")) {
	$t = $line.Trim()
	$w = [regex]::Match($t, "stopping the connection of streaming destination '([^']+)'")
	if ($w.Success) { $label = 'dest ' + $w.Groups[1].Value; continue }
	if ($t -match '==== Streaming Stop ====') { $label = 'session stop at quit'; continue }
	$d = [regex]::Match($t, "Output '([^']+)': Total drawn frames: (\d+)(?: \((\d+) attempted\))?")
	if ($d.Success) {
		$delivered = [int]$d.Groups[2].Value
		$lagged = if ($d.Groups[3].Success) { ([int]$d.Groups[3].Value) - $delivered } else { 0 }
		$blocks.Add([pscustomobject]@{ label = $label; output = $d.Groups[1].Value; delivered = $delivered; lagged = $lagged })
	}
}
foreach ($b in $blocks) {
	pg_say ("  note  lag  [{0}] '{1}': {2} of {3} drawn frames delivered, {4} lagged" -f $b.label, $b.output, $b.delivered,
		($b.delivered + $b.lagged), $b.lagged)
}
$primary = @($blocks | Where-Object { $_.label -like '*Primary*' })
$baseline = @($blocks | Where-Object { $_.label -like '*Backup*' } | Select-Object -First 1)
pg_check ($blocks.Count -ge 3) "every connection reported its frame counters when it stopped ($($blocks.Count) block(s))"
pg_check ($primary.Count -ge 1) 'the Primary connection, which ran across the events, reported its counters'
pg_check ($baseline.Count -eq 1) "Backup's event-free connection reported its counters"
# The bounds are the shape measured on 2026-11-29 (see the header); the lag fix tightens them.
$baselineLagMax = 0
$primaryLagMax = 120
if ($baseline.Count -eq 1) {
	pg_check ($baseline[0].lagged -le $baselineLagMax) "the event-free connection lagged no frames (measured $($baseline[0].lagged), bound $baselineLagMax)"
}
if ($primary.Count -ge 1) {
	$plagged = ($primary | Measure-Object -Property lagged -Sum).Sum
	pg_say "  note  Primary lagged $plagged frame(s) across the three sibling events (bound $primaryLagMax)"
	pg_check ($plagged -le $primaryLagMax) "the running connection lagged at most $primaryLagMax frame(s) across a stop+restart+stop (measured $plagged)"
}

# --- (5) the cost of each event, measured as the span between the action's own first log line and the line
# that reports its completion, plus the biggest pause inside that span.
#
# The video thread's lagged counter (section 4) is NOT the instrument for the reported symptom: the review
# session of 2026-11-29 (three Twitch cards, 4K canvas, a QSV 720p60 rendition) read **13 lagged frames of 110612
# drawn = 0.0%**, yet the same log carries 0.8-1.2 s of silence at every destination start and stop: 1158/844/
# 776/800/815 ms sitting right after a QSV encoder's settings block (`FPS: 60 (60/1)` printed, then nothing,
# then the next line) inside its create, and 1161/1139/570 ms sitting between `stopping the connection of
# streaming destination 'x'` and the output's own `User stopped the stream` inside the stop. The lagged counter
# only counts a tick that produced two frames, so a main-thread stall inside a device create/destroy is
# invisible to it - and the user's complaint is about the stall, not about the render loop's bookkeeping.
#
# The span must be bounded by the operation's own completion line: a live session prints nothing for minutes,
# so an open-ended window measures the user's idle time as a "stall" (the first run of this case measured
# 19734 ms that way, and it was the gap between two scripted actions).
$stamp = New-Object System.Collections.Generic.List[object]
foreach ($line in ($text -split "`n")) {
	$m = [regex]::Match($line, '^(\d\d):(\d\d):(\d\d)\.(\d\d\d): (.*)$')
	if (-not $m.Success) { continue }
	$stamp.Add([pscustomobject]@{
			t = [datetime]::Today.AddHours([int]$m.Groups[1].Value).AddMinutes([int]$m.Groups[2].Value).AddSeconds(
				[int]$m.Groups[3].Value).AddMilliseconds([int]$m.Groups[4].Value)
			txt = $m.Groups[5].Value.Trim()
		})
}
function Get-Span([datetime]$from, [datetime]$to) {
	$maxGap = 0
	$at = ''
	for ($k = 1; $k -lt $stamp.Count; $k++) {
		if ($stamp[$k - 1].t -lt $from) { continue }
		if ($stamp[$k].t -gt $to) { break }
		$g = [math]::Round(($stamp[$k].t - $stamp[$k - 1].t).TotalMilliseconds)
		if ($g -gt $maxGap) { $maxGap = $g; $at = $stamp[$k - 1].txt }
	}
	return [pscustomobject]@{ maxGap = $maxGap; after = $at }
}
$open = @{ }
$ops = New-Object System.Collections.Generic.List[object]
function Close-Op([string]$key, [datetime]$at) {
	if (-not $open.ContainsKey($key)) { return }
	$started = $open[$key]
	$null = $open.Remove($key)
	$span = Get-Span $started $at
	$ops.Add([pscustomobject]@{
			what = $key
			t = $started
			dur = [math]::Round(($at - $started).TotalMilliseconds)
			maxGap = $span.maxGap
			after = $span.after
		})
}
foreach ($s in $stamp) {
	$m = [regex]::Match($s.txt, "^stopping the connection of streaming destination '([^']+)'")
	if ($m.Success) { $open['stop ' + $m.Groups[1].Value] = $s.t; continue }
	$m = [regex]::Match($s.txt, "^restarting the connection of streaming destination '([^']+)'")
	if ($m.Success) { $open['restart ' + $m.Groups[1].Value] = $s.t; continue }
	$m = [regex]::Match($s.txt, "^streaming destination '([^']+)' stopped after stopping")
	if ($m.Success) { Close-Op ('stop ' + $m.Groups[1].Value) $s.t; continue }
	$m = [regex]::Match($s.txt, "^streaming destination '([^']+)' is live(?: \((\d+) of (\d+) enabled destinations up\))?")
	if ($m.Success) {
		Close-Op ('restart ' + $m.Groups[1].Value) $s.t
		if ($m.Groups[2].Success -and $m.Groups[2].Value -eq $m.Groups[3].Value) { Close-Op 'session start' $s.t }
		continue
	}
}
pg_check ($ops.Count -ge 2) "the destination events the report names all ran and reported their completion ($($ops.Count): $(($ops | ForEach-Object { $_.what }) -join ', '))"
$worst = 0
$worstWhat = ''
foreach ($o in $ops) {
	pg_say ("  span [{0}] took {1} ms; biggest pause inside it {2} ms after: {3}" -f $o.what, $o.dur, $o.maxGap,
		$o.after.Substring(0, [Math]::Min(80, $o.after.Length)))
	if ($o.dur -gt $worst) { $worst = $o.dur; $worstWhat = $o.what }
}
# The bound names the shape measured on 2026-11-29 (the first run of this case, on the box's own idle-ish
# desktop): a destination Stop took **345/342 ms**, a restart took **779 ms** with a **765 ms** pause inside it
# sitting right after a QSV encoder's settings block - the create of the rerouted soft QSV encoder. The same
# events in the user's live 4K/60 session took 1161/1139/570 ms (stop) and 776-1158 ms (create), so the bound
# carries the fixture's number, the network connect, and room for a loaded box. Fixing the create cost is what
# lets this be tightened (the QSV plugin's create, not the frontend, is where the 765 ms sits).
$opBoundMs = 2500
pg_say "  note  worst event: $worst ms ($worstWhat), bound $opBoundMs ms"
pg_check ($worst -le $opBoundMs) "no destination event took more than $opBoundMs ms (worst $worst ms at $worstWhat)"
pg_verdict 't76-qsv-shared-rendition-lag'

