# t63 - three destinations that encode the same ladder encode it **once** (S1: the multitrack encoder pool).
#
# PROBLEM this pins down: a multitrack-video destination encodes the ladder it was handed - one encoder object
# per video rendition, and an object is what a hardware encoder opens a session on. Three destinations that each
# fetched the same five-rendition ladder therefore paid for fifteen sessions and asked an adapter that grants twelve;
# the third destination died at NV_ENC_ERR_INCOMPATIBLE_CLIENT_KEY ("Too many concurrent sessions") while the
# identical bitstreams were being produced three times over (measured 2026-11-23).
#
# The pool keys a rendition set by the bitstream identity of the whole ladder (codec, size, frame rate and its
# divisor, the settings blob, colour, canvas). The first destination of a key creates the encoders and their
# frame-sync group; every later destination attaches its output to the objects that exist, and libobs' encoder
# packet fan-out delivers the same bitstream to all of them. The late-attach path (a second callback on a
# running encoder requests an IDR) is what lets a joining connection start from a decodable frame.
#
# What this case measures, on the wire and in the log:
#   - the object count: two renditions shared by three destinations produce TWO encoder objects, not six (witnessed
#     by the auto-mode colour-default line, which is printed once per encoder object created);
#   - the pool's own accounting: one video set and one audio set created, two of each joined;
#   - the fan-out's arithmetic: 9 encode sessions named before sharing, 3 run after it;
#   - every destination still uploads its own full track set (the ingest's per-path track count is 3 on each of
#     the three paths) and reaches the frontend's "is live" marker (AGENTS 9.15: the wire and the widget are
#     both gated - a fix that only prints log lines cannot pass);
#   - the release: every session hands its lease back, the pool tears the sets down with their last consumer,
#     and no encoder survives the quit (pg_check_shutdown fails on any "were remaining" line - AGENTS 3b).
#
# The rows are x264 so the case runs on a machine with no NVENC. The fixture profile's canvas is 1280x720@30,
# so no rendition asks for an upscale and no frame-rate divisor is involved.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't63-shared-ladder-encoders'
	exit $global:PGCODE
}

$profile = 'pregate-t63'
[void](pg_install_profile -Name $profile -Destinations 3)
$dir = Join-Path $PG.Profiles $profile
# The third path joins the run's copy of mediamtx's config: MediaMTX refuses an unlisted path ("path '…' is not
# configured"), and a refused publish arrives at the client as "WriteN, RTMP send error 10053" - the listener's
# configuration read as a code failure (the harness note in pg_ingest_start, measured on the first run of this
# case). 'a' and 'b' are already in the template: -Paths appends, so naming them twice is a duplicate YAML key
# and the ingest refuses to start.
$session = pg_ingest_start 't63' -Paths @('live/pregate-c')
pg_say "  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))"

# ONE ladder file, three destinations pointing at it. Two video renditions and one audio track, in the provider's
# own shape (flat rows, settings handed to the encoder verbatim). The {stream_key} in the url template is each
# destination's own key, so the three sessions publish to three paths and the ingest counts the tracks of each.
$ladder = Join-Path $dir 'ladder.json'
$ladderText = @'
{
  "audio_configurations": { "live": [ { "channels": 2, "codec": "aac", "settings": { "bitrate": 160 }, "track_id": 0 } ], "vod": [] },
  "encoder_configurations": [
    { "type": "obs_x264", "width": 1280, "height": 720, "framerate": { "numerator": 30, "denominator": 1 },
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": 2500, "keyint_sec": 2, "rate_control": "CBR" } },
    { "type": "obs_x264", "width": 640, "height": 360, "framerate": { "numerator": 30, "denominator": 1 },
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": 600, "keyint_sec": 2, "rate_control": "CBR" } }
  ],
  "ingest_endpoints": [
    { "protocol": "RTMP", "url_template": "rtmp://127.0.0.1:{{PORT}}/live/{stream_key}" }
  ],
  "meta": { "config_id": "00000000-0000-0000-0000-000000000063", "required_encode_resource_estimate_percent": 10,
            "schema_version": "2025-01-25", "service": "pregate" }
}
'@
[System.IO.File]::WriteAllText($ladder, $ladderText.Replace('{{PORT}}', "$($session.port)"))

# Three rtmp_custom services, one per destination, each with its own key: the path is the witness that separates
# the three publishers, and a global first-match read of the ingest log answers whichever session got there first
# (the trap t43 names).
foreach ($spec in @(@('service.json', 'pregate-a'), @('service_b.json', 'pregate-b'), @('service_c.json', 'pregate-c'))) {
	[System.IO.File]::WriteAllText((Join-Path $dir $spec[0]),
		('{"type":"rtmp_custom","settings":{"server":"rtmp://127.0.0.1:' + $session.port +
		 '/live","key":"' + $spec[1] + '"}}'))
}

# Arm every destination with the same ladder file. The path separator is spelled [char]92 because the file-edit
# tool doubles a backslash on the way in.
$ini = Join-Path $dir 'basic.ini'
$cur = [System.IO.File]::ReadAllText($ini)
$anchors = @(
	"[Stream-a]`nName=Primary`nEnabled=true`nFollowsProfileService=true",
	"[Stream-b]`nName=Backup`nEnabled=true`nOwnService=true",
	"[Stream-c]`nName=Third`nEnabled=true`nOwnService=true")
$armed = $cur
foreach ($anchor in $anchors) {
	pg_check $cur.Contains($anchor) "the installed profile carries the section this case arms ($($anchor.Split("`n")[0]))"
	$armed = $armed.Replace($anchor, $anchor + "`nEnableMultitrackVideo=true" +
		"`nMultitrackVideoConfigFile=" + $ladder.Replace([char]92, '/'))
}
$armed = $armed.Replace("[Stream1]", "[Stream1]`nEnableMultitrackVideo=true")
[System.IO.File]::WriteAllText($ini, $armed)
$written = [System.IO.File]::ReadAllText($ini)
$fileKeys = ([regex]::Matches($written, 'MultitrackVideoConfigFile')).Count
pg_check ($fileKeys -eq 3) "all three destinations name the same ladder file ($fileKeys)"

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@10,stop@38,quit@46'

# Poll the ingest while the session is up: the API's path rows prove the three publishes, and the ingest log's
# "stream is available and online, N tracks" line - prefixed with its own path - names the track count per
# publisher.
$ingestLog = ''
$rows = @{}
$byPath = @{}
for ($i = 0; $i -lt 30; $i++) {
	$rows['a'] = pg_ingest_path 'live/pregate-a'
	$rows['b'] = pg_ingest_path 'live/pregate-b'
	$rows['c'] = pg_ingest_path 'live/pregate-c'
	try {
		$fs = [System.IO.File]::Open($session.log, 'Open', 'Read', 'ReadWrite')
		$sr = New-Object System.IO.StreamReader($fs)
		$ingestLog = $sr.ReadToEnd()
		$sr.Dispose()
		$fs.Dispose()
	} catch { pg_say "  note  the ingest log could not be read: $($_.Exception.Message)" }
	foreach ($m in [regex]::Matches($ingestLog, '\[path (\S+)\] stream is available and online, (\d+) tracks \(([^)]*)\)')) {
		$byPath[$m.Groups[1].Value] = @([int]$m.Groups[2].Value, $m.Groups[3].Value)
	}
	if ($rows['a'] -and $rows['b'] -and $rows['c'] -and $byPath.Count -ge 3) { break }
	Start-Sleep -Seconds 2
}
foreach ($k in $byPath.Keys) { pg_say "  note  ingest saw $($byPath[$k][0]) tracks ($($byPath[$k][1])) on $k" }

$exited = pg_wait_self_exit $proc 190
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't63'
if (-not $log) { pg_ingest_stop $session; pg_check $false 'OBS wrote a log file'; pg_verdict 't63-shared-ladder-encoders'; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited


foreach ($k in @('a', 'b', 'c')) {
	$live = ($ingestLog -match "is publishing to path 'live/pregate-$k'")
	pg_check $live "destination $k published to its own path (three uploads from one encode each)"
	$p = $byPath["live/pregate-$k"]
	pg_check ($null -ne $p -and $p[0] -eq 3) "live/pregate-$k carries the shared ladder's two video renditions plus audio (the ingest saw $(if($p){$p[0]}else{'nothing'}) tracks)"
}

# --- the sharing itself -------------------------------------------------------------------------------
# S3 states what each connection got from the pool in one line per destination: the renditions it encodes itself and
# the renditions it uploads on an encoder a connection before it made. The per-rendition pool events sit at debug level
# (15 lines per session is noise, not information), so this is the surface the arithmetic is read from, next to
# the fan-out's session totals.
$summaries = [regex]::Matches($text, "destination '([^']+)' encodes (\d+) video encoder\(s\) for its (\d+) rendition\(s\), uploads (\d+) rendition\(s\)")   # the pool's sentence: "... for its N rendition(s), uploads M rendition(s) on encodes ..." (MultitrackVideoOutput.cpp)
pg_check ($summaries.Count -ge 3) "every multitrack connection states its share of the encodes ($($summaries.Count) of 3 summary lines)"
$createdVideo = 0
$inheritedVideo = 0
foreach ($s in $summaries) { $createdVideo += [int]$s.Groups[2].Value; $inheritedVideo += [int]$s.Groups[4].Value }
pg_check ($createdVideo -eq 2) "the ladder's 2 renditions are encoded once for all three connections ($createdVideo created)"
pg_check ($inheritedVideo -eq 4) "the two later connections upload those same 2 renditions ($inheritedVideo inherited renditions; 0 is no sharing)"
# The audio set is one key for the whole fan-out, so the join lines name it at info level (the create line names
# only the destination, so the joins are what the sharing is read from).
$audioJoins = ([regex]::Matches($text, "multitrack encoder pool: destination '[^']*' joins the rendition set of 'audio:")).Count
pg_check ($audioJoins -ge 2) "the audio mix is one shared set that the later connections join by name ($audioJoins join lines; 0 is no sharing)"

# The object count, witnessed by the line the encoder creation prints per object created: two renditions shared by
# three connections are two objects. Six would be the pre-sharing behaviour this round removed.
$objects = ([regex]::Matches($text, 'color format set to NV12')).Count
pg_check ($objects -eq 2) "exactly 2 video encoder objects were built for 3 connections x 2 renditions ($objects; 6 is the unshared shape)"

# The encoder names carry the destination (S0) and the shared rows are marked, so the pair is readable in a log:
# only the owner's names exist, and the fan-out line states the totals.
$named = ([regex]::Matches($text, 'multitrack video (Primary|Backup|Third) video encoder \d')).Count
pg_check ($named -gt 0) "the encoder names in the log carry a destination's tag ($named mentions)"

$m = [regex]::Matches($text, 'multitrack-video fan-out: (\d+) destination\(s\) name (\d+) video and (\d+) audio encoder object\(s\) = (\d+) encode session\(s\) before sharing; they encode (\d+) distinct rendition set\(s\), so this session runs (\d+) encode session\(s\) - (\d+) object\(s\) are encoded once')
pg_check ($m.Count -eq 1) 'the fan-out states its encode-session arithmetic in one line'
if ($m.Count) {
	$g = $m[0].Groups
	pg_say "  note  fan-out: $($g[1].Value) destinations, $($g[2].Value) video + $($g[3].Value) audio objects named, $($g[4].Value) sessions before sharing, $($g[6].Value) after, over $($g[5].Value) set(s)"
	pg_check ([int]$g[1].Value -eq 3) 'three destinations are counted'
	pg_check ([int]$g[2].Value -eq 6 -and [int]$g[3].Value -eq 3) 'the pre-sharing count names 6 video and 3 audio objects (three copies of the ladder as written)'
	pg_check ([int]$g[4].Value -eq 9) "the before-sharing total is 9 sessions (named: $($g[4].Value))"
	pg_check ([int]$g[6].Value -eq 3) "the session runs 3 encode sessions after sharing (named: $($g[6].Value))"
	pg_check ([int]$g[5].Value -eq 3 -and [int]$g[7].Value -eq 6) 'three rendition sets (two video renditions, one audio set) carry the 6 objects that are encoded once'
}

# The frontend learned about each connection (AGENTS 9.15): a shared encoder set that leaves the UI deaf is the
# shape that shipped broken once already.
foreach ($name in @('Primary', 'Backup', 'Third')) {
	pg_check ($text -match "destination '$name' is live") "the card of destination '$name' reached 'is live' over the shared encoders"
}

$frames = [regex]::Matches($text, 'Total frames output: (\d+)')
pg_check ($frames.Count -ge 3) "all three multitrack outputs reported a frame count ($($frames.Count))"
$zero = @($frames | Where-Object { [int]$_.Groups[1].Value -eq 0 }).Count
pg_check ($zero -eq 0) "no shared output delivered nothing ($zero zero-frame outputs)"

$down = [regex]::Matches($text, 'multitrack encoder pool: the rendition set of .+ is torn down with its last consumer')
pg_check ($down.Count -ge 1) 'the shared audio set was released with its last consumer (the per-rendition teardowns are at debug level; the leak gate below is the invariant)'
foreach ($line in (pg_ingest_reject_lines $session)) { pg_say "  note  ingest refused: $line" }
pg_ingest_stop $session
pg_verdict 't63-shared-ladder-encoders'
exit $global:PGCODE

