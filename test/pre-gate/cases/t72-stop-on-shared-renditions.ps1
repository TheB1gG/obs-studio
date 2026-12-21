# t72 - Stop on a three-destination fan-out whose ladders SHARE renditions: the view a late connection
#       joined must outlive every packet the shared encode stamps with it.
#
# PROBLEM this pins down (crash report "Crash 2026-11-26 07-47-33.txt"): the user pressed Stop
# Streaming on a live three-destination multitrack session and OBS died 3 ms after the last
# "==== Streaming Stop ===". c0000005 at w32-pthreads.dll!pthread_mutex_unlock+0x1c, called from
# obs.dll!check_encoder_group_keyframe_alignment+0x191 -> interleave_packets ->
# send_off_encoder_packet -> gpu_encode_thread (thread "obs gpu encode thread"), with the audio
# thread in interleave_packets+0x4c taking the **same** view's mutex.
#
# ROOT CAUSE (libobs/obs-encoder.c): a frame-sync view is destroyed when its **start** count reaches
# 0. A view built of **inherited** members (a connection uploading on encodes another connection
# started - AGENTS 9.16) counts nothing there, so its count read 0 the moment its own rendition stopped,
# while the shared rendition it uploaded on was still producing and stamping every packet with that view.
# The free took the mutex with it, and the encode thread locked the freed mutex.
#
# The fixture therefore has to share: two ladders that agree on 1280x720@30 and 640x360@30 and differ
# in their third rendition, with a third destination whose ladder is identical to the first. The fan-out
# then runs 4 video encodes over 9 named video objects, and two of the three connections own NO rendition
# of their own on the shared renditions - which is the shape whose view used to die mid-stream.
#
# One cycle is a coin toss on a 3 ms race, so the case cycles start/stop three times in one launch.
#
# What is asserted:
#   - every cycle went live on all three paths and every cycle stopped cleanly (pg_check_cycles: the
#     actions all fired near their time - a blocked main thread shows here);
#   - the sharing really ran (the fan-out line: 9 video + 3 audio named, 12 before sharing, 5 shared
#     sets after, 7 objects uploaded on an encode that already existed) - a green over a session that
#     shared nothing would measure a shape the crash cannot reach;
#   - no crash report, no "were remaining" line, exit 0 (pg_check_shutdown: AGENTS 3b);
#   - the deferral's own line is a note, not an assertion: the window is a race, and a case that
#     demands the race to happen fails on a machine that wins it.
$caseName = 't72-stop-on-shared-renditions'
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict $caseName
	exit $global:PGCODE
}

$profile = 'pregate-t72'
[void](pg_install_profile -Name $profile -Destinations 3)
$dir = Join-Path $PG.Profiles $profile
# 'a' and 'b' are in the ingest template already; -Paths appends the third (a duplicate YAML key kills
# the listener at startup - the note t63 carries).
$session = pg_ingest_start 't72' -Paths @('live/pregate-c')
pg_say "  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))"

# The two ladder files, in the provider's flat shape (AGENTS 3e: read the implementation before
# writing a fixture). A and B agree on 1280x720@30/2500 and 640x360@30/600; their third rendition differs.
function Write-Ladder([string]$path, [int]$port, [string]$extraType, [int]$extraW, [int]$extraH, [int]$extraKbps,
	[string]$configId) {
	$text = @'
{
  "audio_configurations": { "live": [ { "channels": 2, "codec": "aac", "settings": { "bitrate": 160 }, "track_id": 0 } ], "vod": [] },
  "encoder_configurations": [
    { "type": "obs_x264", "width": 1280, "height": 720, "framerate": { "numerator": 30, "denominator": 1 },
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": 2500, "keyint_sec": 2, "rate_control": "CBR" } },
    { "type": "obs_x264", "width": 640, "height": 360, "framerate": { "numerator": 30, "denominator": 1 },
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": 600, "keyint_sec": 2, "rate_control": "CBR" } },
    { "type": "__TYPE__", "width": __W__, "height": __H__, "framerate": { "numerator": 30, "denominator": 1 },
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
	$text = $text.Replace('{{PORT}}', "$port").Replace('__TYPE__', $extraType).Replace('__W__', "$extraW").Replace(
		'__H__', "$extraH").Replace('__KB__', "$extraKbps").Replace('__CID__', $configId)
	[System.IO.File]::WriteAllText($path, $text)
}

$ladderA = Join-Path $dir 'ladder-a.json'
$ladderB = Join-Path $dir 'ladder-b.json'
Write-Ladder $ladderA $session.port 'obs_x264' 852 480 1000 '00000000-0000-0000-0000-000000000072'
Write-Ladder $ladderB $session.port 'obs_x264' 512 288 300 '00000000-0000-0000-0000-000000000172'

foreach ($spec in @(@('service.json', 'pregate-a'), @('service_b.json', 'pregate-b'), @('service_c.json', 'pregate-c'))) {
	[System.IO.File]::WriteAllText((Join-Path $dir $spec[0]),
		('{"type":"rtmp_custom","settings":{"server":"rtmp://127.0.0.1:' + $session.port +
		'/live","key":"' + $spec[1] + '"}}'))
}

# a and c carry the SAME ladder (their renditions are the ones b joins), which is what makes two of the
# three connections own nothing on the shared renditions. The path separator is spelled [char]92 because
# the file-edit tool doubles a backslash on the way in.
$ini = Join-Path $dir 'basic.ini'
$cur = [System.IO.File]::ReadAllText($ini)
$anchors = @(@("[Stream-a]`nName=Primary`nEnabled=true`nFollowsProfileService=true", $ladderA),
	@("[Stream-b]`nName=Backup`nEnabled=true`nOwnService=true", $ladderB),
	@("[Stream-c]`nName=Third`nEnabled=true`nOwnService=true", $ladderA))
$armed = $cur
foreach ($pair in $anchors) {
	pg_check $cur.Contains($pair[0]) "the installed profile carries the section this case arms ($($pair[0].Split("`n")[0]))"
	$armed = $armed.Replace($pair[0], $pair[0] + "`nEnableMultitrackVideo=true" +
		"`nMultitrackVideoConfigFile=" + $pair[1].Replace([char]92, '/'))
}
$armed = $armed.Replace("[Stream1]", "[Stream1]`nEnableMultitrackVideo=true")
[System.IO.File]::WriteAllText($ini, $armed)
$files = ([regex]::Matches([System.IO.File]::ReadAllText($ini), 'MultitrackVideoConfigFile')).Count
pg_check ($files -eq 3) "all three destinations name a ladder file ($files)"

# Three start/stop cycles. The stop is the crash's trigger, so it is the transition the case repeats;
# the quit comes after a settled stop, which is the order the user's session never reached.
$actions = 'start@10,stop@34,start@38,stop@62,start@66,stop@90,quit@98'
$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions $actions

$ingestLog = ''
$byPath = @{}
$published = @{}
for ($i = 0; $i -lt 40; $i++) {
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
	foreach ($k in @('a', 'b', 'c')) {
		if (pg_ingest_path "live/pregate-$k") { $published[$k] = $true }
	}
	if ($published.Count -ge 3 -and $byPath.Count -ge 3) { break }
	if ($proc.HasExited) { break }
	Start-Sleep -Seconds 2
}
foreach ($k in $byPath.Keys) { pg_say "  note  ingest saw $($byPath[$k][0]) tracks ($($byPath[$k][1])) on $k" }

$exited = pg_wait_self_exit $proc 200
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't72'
if (-not $log) { pg_ingest_stop $session; pg_check $false 'OBS wrote a log file'; pg_verdict $caseName; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)


# The crash, the leak and the exit: the half the 2026-11-26 session never reached (AGENTS 3b).
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# Every action ran near its time - 3 starts and 3 stops answered by libobs' own transitions. A main
# thread blocked in a teardown shows up here as a late or missing cycle (the app was asked to quit,
# never killed: AGENTS 3's shutdown rule).
pg_check_cycles -logText $text -streamStarts 3 -streamStops 3

foreach ($k in @('a', 'b', 'c')) {
	pg_check ($published.Count -eq 0 -or $published[$k]) "destination $k published on its own path (the ingest saw it)"
	$p = $byPath["live/pregate-$k"]
	if ($p) { pg_check ($p[0] -eq 4) "destination $k uploaded 4 tracks - 3 video renditions + 1 audio ($($p[0]) seen)" }
}
$liveA = ([regex]::Matches($text, "destination 'Primary' is live")).Count
$liveB = ([regex]::Matches($text, "destination 'Backup' is live")).Count
$liveC = ([regex]::Matches($text, "destination 'Third' is live")).Count
pg_check ($liveA -ge 1 -and $liveB -ge 1 -and $liveC -ge 1) "all three cards reached 'is live' ($liveA/$liveB/$liveC)"
$stops = ([regex]::Matches($text, '==== Streaming Stop ===')).Count
pg_check ($stops -ge 3) "the fan-out reported its stops ($stops '==== Streaming Stop ===' lines, 3 cycles asked)"

# The sharing has to be real, or the case measures a shape the crash cannot reach: 9 video and 3 audio
# objects named by three ladders, 12 encode sessions before sharing, 5 shared sets after (4 distinct
# video renditions + 1 audio mix), 7 of the named objects uploaded on an encode that already existed.
$fan = [regex]::Matches($text, 'multitrack-video fan-out: (\d+) destination\(s\) name (\d+) video and (\d+) audio encoder object\(s\) = (\d+) encode session\(s\) before sharing; they encode (\d+) distinct rendition set\(s\), so this session runs (\d+) encode session\(s\) - (\d+) object\(s\) are encoded once')
pg_check ($fan.Count -ge 1) "the fan-out stated its encode-session arithmetic ($($fan.Count) cycle(s) reported, 3 asked)"
foreach ($m in $fan) {
	$g = $m.Groups
	pg_say "  note  fan-out: $($g[2].Value) video + $($g[3].Value) audio named = $($g[4].Value) before sharing, $($g[6].Value) sets after, $($g[7].Value) uploaded"
	pg_check ($g[2].Value -eq 9 -and $g[3].Value -eq 3 -and $g[4].Value -eq 12) '9 video and 3 audio objects named, 12 encode sessions before sharing'
	pg_check ($g[5].Value -eq 5 -and $g[6].Value -eq 5) '5 shared sets carry the session: 4 video renditions + 1 audio mix'
	pg_check ($g[7].Value -eq 7) '7 objects are uploaded on an encode another connection made - the views that used to die'
}

# The joining connections own nothing on the shared renditions - the count whose 0 granted the free.
$summaries = [regex]::Matches($text, "destination '([^']+)' encodes (\d+) video encoder\(s\) for its (\d+) rendition\(s\), uploads (\d+) rendition\(s\)")
pg_check ($summaries.Count -ge 3) "the connections stated their share of the encodes ($($summaries.Count) summary lines)"
$joins = 0
foreach ($s in $summaries) { if ([int]$s.Groups[4].Value -ge 2) { $joins += 1 } }
pg_check ($joins -ge 2) "two or more connections per cycle upload on shared encodes ($joins summary lines with a join)"

# The fix's own witness, printed and not demanded: the view that was asked to die while a producer was
# still stamping packets with it. A cycle can win the race, so this is a note and not an assertion - a
# case that requires the race to happen fails on a machine that never loses it (AGENTS 9.9).
$deferred = ([regex]::Matches($text, 'rendition set of encoder .+ destroyed once its last consumer stopped delivering')).Count
pg_say "  note  the deferred view destroy landed $deferred time(s) in this run (the crash's window)"
$missing = ([regex]::Matches($text, 'Missing keyframe with pts')).Count
pg_say "  note  keyframe-alignment warnings after the stops: $missing"

foreach ($line in (pg_ingest_reject_lines $session)) { pg_say "  note  ingest refused: $line" }
pg_ingest_stop $session
pg_verdict $caseName
exit $global:PGCODE

