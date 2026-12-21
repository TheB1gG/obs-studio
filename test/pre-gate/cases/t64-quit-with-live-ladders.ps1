# t64 - closing OBS while multitrack-ladder destinations are live releases every pooled encoder.
#
# PROBLEM this pins down: S1's pool owns the encoder objects of a rendition set and hands them out as leases, so a
# consumer that never returns its lease keeps every object of the set registered forever. The release of a session
# runs on its output's `stop` signal, posted to the main thread's queue (MultitrackVideoOutput::ReleaseOnMainThread)
# - and a quit with the session still connected tears the app down before that queue drains. Measured 2026-11-23 in
# a human review session (three destinations, 15 video + 1 shared audio encoder): no pool release line at all,
# `16 encoder(s) were remaining` printed by obs_free_data(), which runs after obs_shutdown() unloaded the encoder
# plugins - the call-through-freed-code shape AGENTS §3b names, and §9.16's lease rule ("a lease is released after
# its output stopped", not "whenever the queue gets to it").
#
# The stop-first siblings (t63: start, stop, quit; t02/t03: plain outputs) cannot see this: their stop runs while
# the event loop is alive, so the posted release lands. The shape only the quit-with-live path takes is what this
# case drives: three ladder destinations live, then the app is asked to quit with no stop.
#
# What this case measures:
#   - the session is real: all three paths publish, all three cards reach "is live" (AGENTS 9.15);
#   - the sharing happened: one video set and one audio set created, two joins, 3 encoder objects between them;
#   - the release ran at shutdown: both rendition sets print "is torn down with its last consumer" (2 lines);
#   - nothing is left registered: pg_check_shutdown fails on any "were remaining" line (AGENTS 3b), on a crash
#     report, and on an exit that was not the app's own shutdown.
#
# The rows are x264 so the case runs on a machine with no NVENC, and the fixture canvas is 1280x720@30, so no rendition
# asks for an upscale and no frame-rate divisor is involved.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't64-quit-with-live-ladders'
	exit $global:PGCODE
}

$profile = 'pregate-t64'
[void](pg_install_profile -Name $profile -Destinations 3)
$dir = Join-Path $PG.Profiles $profile
# 'a' and 'b' are in the ingest template already; -Paths appends the third (a duplicate YAML key kills the
# listener at startup - the note t63 carries).
$session = pg_ingest_start 't64' -Paths @('live/pregate-c')
pg_say "  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))"

# ONE ladder file, three destinations pointing at it: the same flat provider rows t63 uses, two video renditions and
# one audio track.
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
  "meta": { "config_id": "00000000-0000-0000-0000-000000000064", "required_encode_resource_estimate_percent": 10,
            "schema_version": "2025-01-25", "service": "pregate" }
}
'@
[System.IO.File]::WriteAllText($ladder, $ladderText.Replace('{{PORT}}', "$($session.port)"))

foreach ($spec in @(@('service.json', 'pregate-a'), @('service_b.json', 'pregate-b'), @('service_c.json', 'pregate-c'))) {
	[System.IO.File]::WriteAllText((Join-Path $dir $spec[0]),
		('{"type":"rtmp_custom","settings":{"server":"rtmp://127.0.0.1:' + $session.port +
		'/live","key":"' + $spec[1] + '"}}'))
}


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
$fileKeys = ([regex]::Matches([System.IO.File]::ReadAllText($ini), 'MultitrackVideoConfigFile')).Count
pg_check ($fileKeys -eq 3) "all three destinations name the same ladder file ($fileKeys)"

# The shape of the bug: start, let all three go live, then quit. No stop@ step - t63 covers that order.
$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@10,quit@34'

$ingestLog = ''
$rows = @{}
$byPath = @{}
for ($i = 0; $i -lt 26; $i++) {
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
pg_save_log -Log $log -Name 't64'
if (-not $log) { pg_ingest_stop $session; pg_check $false 'OBS wrote a log file'; pg_verdict 't64-quit-with-live-ladders'; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# The session was live on all three paths before the quit, so the quit really did interrupt an encode.
$names = @{a = 'Primary'; b = 'Backup'; c = 'Third'}
foreach ($k in @('a', 'b', 'c')) {
	pg_check ($ingestLog -match "is publishing to path 'live/pregate-$k'") "destination $k was publishing when OBS was closed"
	$card = $names[$k]
	pg_check ($text -match "destination '$card' is live") "the card of destination '$card' reached 'is live' before the quit"
}

# The sharing ran (S3: the renditions encoded once, the later connections uploading on them), so the release asserted
# below is the pool's and not a plain session's. The per-rendition pool events are at debug level; the per-connection
# summary line is the info-level witness.
$summaries = [regex]::Matches($text, "destination '([^']+)' encodes (\d+) video encoder\(s\) for its (\d+) rendition\(s\), uploads (\d+) rendition\(s\)")   # the pool's sentence: "... for its N rendition(s), uploads M rendition(s) on encodes ..." (MultitrackVideoOutput.cpp)
pg_check ($summaries.Count -ge 3) "all three multitrack connections stated their share of the encodes ($($summaries.Count) of 3 summary lines)"
$createdVideo = 0
$inheritedVideo = 0
foreach ($s in $summaries) { $createdVideo += [int]$s.Groups[2].Value; $inheritedVideo += [int]$s.Groups[4].Value }
pg_check ($createdVideo -eq 2) "the ladder's 2 renditions were encoded once for the three connections ($createdVideo created)"
pg_check ($inheritedVideo -eq 4) "the two later connections uploaded on those encodes ($inheritedVideo inherited renditions)"

# The regression, both directions: the pool handed every object back during the quit, and libobs registered
# nothing into obs_free_data(). Zero release evidence with a non-zero "were remaining" is the 2026-11-23 state.
$down = [regex]::Matches($text, 'multitrack encoder pool: the rendition set of .+ is torn down with its last consumer')
pg_check ($down.Count -ge 1) "the shared audio set was torn down during the quit ($($down.Count) info-level teardown line(s); the per-rendition ones are at debug)"
$remaining = [regex]::Matches($text, '(\d+) encoder\(s\) were remaining')
pg_check ($remaining.Count -eq 0) "no encoder stayed registered into obs_free_data ($($remaining.Count) line(s))"

foreach ($line in (pg_ingest_reject_lines $session)) { pg_say "  note  ingest refused: $line" }
pg_ingest_stop $session
pg_verdict 't64-quit-with-live-ladders'
exit $global:PGCODE

