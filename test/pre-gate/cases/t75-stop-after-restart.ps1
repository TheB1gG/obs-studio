# t75 - Stop on a destination that was **restarted inside the session** reaches that destination.
#
# The report (2026-11-29, a live three-card provider session, the review instance of round 92): "if I press for
# a second time stop after restarting a destination it is not possible to stop that destination anymore". The
# session log says it exactly - Stop honoured at 07:44:38 (`Output 'rtmp multitrack video': stopping`, then
# `stopped after stopping, code 0`), the restart came up live at 07:44:49, and the two clicks at 07:46:08 and
# 07:46:17 printed `stopping the connection of streaming destination 'rtmplivetwitchtv'` and **nothing else**:
# no output phase, no pool release, no stop report. The connection kept uploading to the provider, the card sat
# in "stopping" (OBSBasic::StopDestination sets that state before the handler runs), and no further click landed.
#
# The mechanism. A destination's connection is an `ExtraDestinationStream` entry in
# `AdvancedOutput::extraStreams`, and `StopDestination` walked that list and answered at the **first** entry
# naming the destination - `if (!stream->output || !stream->stopPending) return;`. A restart inside the session
# pushes a **new** entry (`StartDestinationOutput` does, in both of its branches) and nothing removes the old
# one: its own `stop` signal cleared `stopPending` when that connection came down, so the dead entry sits
# **in front of** the live one and the guard fires for it. Every Stop click after the first restart therefore
# stopped nothing - permanently, because the dead entry never comes back to life.
#
# The same entries carry more than a stale flag: each holds the connection's service and encoder references, and
# its `output` is a **raw** `OBSOutput` (AdvancedOutput.hpp), for a multitrack connection the session's own
# output, which the session destroys when it stops - so the retire loop of `StartExtraDestinations` asked
# `obs_output_active()` of freed memory for every destination that had been stopped inside the session.
#
# The fix, in AdvancedOutput.cpp: (a) `StopDestination` steps over entries that are not live and acts on the
# live one, saying which surface it stops through; (b) `StartDestinationOutput` retires the destination's
# entries whose connection came down - disconnecting their signals, nulling the pointer, releasing their
# references - on the GUI thread at the start of a connection, never from the stop signal whose `data` *is* the
# entry; (c) `StartExtraDestinations` asks only entries that are up. AGENTS 9.15 is the invariant this honours:
# a connection's state machine is bound to the output that is started, per connection - and a stop that cannot
# reach that output leaves the user a stream they can watch on the platform and cannot stop.
#
# What the case pins, all of it on the pre-quit snapshot so a shutdown cannot satisfy it: Backup publishes
# **twice** and its second connection is **closed on the wire** while Primary's connection is still open; the
# two Stop clicks of Backup are answered by **two** stop reports, two session-stop witness lines and three
# output-level `User stopped the stream` lines; the restart retires exactly **one** entry; no click ends in
# "has no connection of this session to stop"; Backup is never published plainly (t67's J1 shape stays true).
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't75-stop-after-restart'
	exit $global:PGCODE
}

$profile = 'pregate-t75'
[void](pg_install_profile -Name $profile -Destinations 2)
$dir = Join-Path $PG.Profiles $profile
$session = pg_ingest_start 't75'
pg_say "  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))"

# t67/t74's overlapping-ladder shape: a and b agree on 1280x720@30 and 640x360@30 and differ in the third rendition,
# so b's restarted connection uploads on encodes that never stopped - the sharing is what makes the dead entry
# point at an output owned by another object.
function Write-Ladder([string]$path, [int]$port, [int]$extraW, [int]$extraH, [int]$extraKbps, [string]$configId) {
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
    { "type": "obs_x264", "width": __W__, "height": __H__, "framerate": { "numerator": 30, "denominator": 1 },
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
		'__KB__', "$extraKbps").Replace('__CID__', $configId)
	[System.IO.File]::WriteAllText($path, $text)
}

$ladderA = Join-Path $dir 'ladder-a.json'
$ladderB = Join-Path $dir 'ladder-b.json'
Write-Ladder $ladderA $session.port 852 480 1000 '00000000-0000-0000-0000-0000000000f7'
Write-Ladder $ladderB $session.port 512 288 300 '00000000-0000-0000-0000-0000000000e7'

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
# Both up at 10 s; Backup stopped at 24 s (the session stays up on Primary); Backup restarted at 32 s; and the
# click this case exists for at 46 s - the **second** Stop of a destination that was restarted. Primary's own
# stop at 56 s shows the sibling is not collateral, and the quit at 62 s follows. The action clock starts when
# OBS reaches its own timer, several seconds after the launch, so the ingest window below is 40 x 2 s.
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@10,stop-dest:b@24,restart-dest:b@32,stop-dest:b@46,stop-dest:a@56,quit@62'

# The wire is the witness (AGENTS 9.14), and it is read **while the app is alive**: the quit closes every
# connection with `closed: EOF` and would satisfy a closure check for free. Poll for the shape the fix produces
# - Backup published twice, its second connection closed, Primary's connection still open.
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
$bAddr = @()
$aAddr = ''
$secondClosed = $false
for ($i = 0; $i -lt 40; $i++) {
	$read = Read-IngestLog
	if ($read) { $ingestLog = $read }
	$bAddr = @([regex]::Matches($ingestLog, "\[RTMP\] \[conn (\S+)\] is publishing to path 'live/pregate-b'") |
		ForEach-Object { $_.Groups[1].Value })
	$am = [regex]::Match($ingestLog, "\[RTMP\] \[conn (\S+)\] is publishing to path 'live/pregate-a'")
	if ($am.Success) { $aAddr = $am.Groups[1].Value }
	if ($bAddr.Count -ge 2) {
		$esc = [regex]::Escape($bAddr[1])
		$secondClosed = ([regex]::Matches($ingestLog, "\[RTMP\] \[conn $esc\] closed")).Count -ge 1
		if ($secondClosed) { break }
	}
	Start-Sleep -Seconds 2
}
$preQuit = $ingestLog
foreach ($m in [regex]::Matches($preQuit, '\[path (\S+)\] stream is available and online, (\d+) tracks \(([^)]*)\)')) {
	pg_say "  note  ingest: $($m.Groups[1].Value) online with $($m.Groups[2].Value) tracks ($($m.Groups[3].Value))"
}

$exited = pg_wait_self_exit $proc 200
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2
# --- assertions
$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't75'
if (-not $log) { pg_ingest_stop $session; pg_check $false 'OBS wrote a log file'; pg_verdict 't75-stop-after-restart'; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited


# 1. The wire, read before the quit: Backup published twice and its **second** connection was closed by the
#    Stop click; Primary's connection was still open at that moment, so the sibling is not collateral (Q13).
pg_check ($bAddr.Count -ge 2) "Backup published twice - the start and the restart ($($bAddr.Count) publish line(s))"
if ($bAddr.Count -ge 2) {
	pg_say "  note  Backup's connections: first $($bAddr[0]), restarted $($bAddr[1])"
	pg_check $secondClosed "the Stop click after the restart closed Backup's restarted connection on the wire - the report's shape is that the click stopped nothing"
}
if ($aAddr) {
	$escA = [regex]::Escape($aAddr)
	pg_check (([regex]::Matches($preQuit, "\[RTMP\] \[conn $escA\] closed")).Count -eq 0) "Primary's connection was still open while Backup was stopped the second time"
}
$bFour = ([regex]::Matches($preQuit, '\[path live/pregate-b\] stream is available and online, 4 tracks')).Count
$bTwo = ([regex]::Matches($preQuit, '\[path live/pregate-b\] stream is available and online, 2 tracks')).Count
pg_check ($bFour -ge 2) "both of Backup's connections carried the full ladder: 3 video renditions + 1 audio ($bFour at 4 tracks)"
pg_check ($bTwo -eq 0) "no connection of Backup came back plain (2 tracks is J1's signature, seen $bTwo time(s))"

# 2. The state machine: every Stop click of that destination is answered by exactly one stop report (AGENTS 9.15).
$clicks = ([regex]::Matches($text, "stopping the connection of streaming destination 'Backup'")).Count
pg_check ($clicks -eq 2) "the two Stop clicks of Backup both reached the handler ($clicks intent line(s))"
$reports = [regex]::Matches($text, "streaming destination 'Backup' stopped after (\w+), code (\d+)")
pg_check ($reports.Count -eq 2) "both clicks produced a stop report - the post-restart click landed too ($($reports.Count))"
foreach ($r in $reports) { pg_say "  note  Backup stop report: after $($r.Groups[1].Value), code $($r.Groups[2].Value)" }
pg_check (([regex]::Matches($text, "has no connection of this session to stop")).Count -eq 0) "no click ended as a refusal naming the destination"
$through = ([regex]::Matches($text, "stopping streaming destination 'Backup' through its multitrack-video session connection")).Count
pg_check ($through -eq 2) "both of Backup's stops name the object they stopped through - its own session ($through line(s))"
$userStopped = ([regex]::Matches($text, "\[rtmp stream: 'rtmp multitrack video'\] User stopped the stream")).Count
pg_check ($userStopped -ge 3) "three outputs honoured a user stop - Backup twice, Primary once ($userStopped)"
$live = ([regex]::Matches($text, "destination 'Backup' is live")).Count
pg_check ($live -ge 2) "Backup reached 'is live' on both connections ($live; AGENTS 9.15)"

# 3. The entry list: the restart retired exactly the one entry of the connection that came down, so the live
#    entry is the first match and the list never grows across restarts.
$retired = [regex]::Matches($text, "streaming destination '(\S+)': (\d+) entry\(s\) of its connection\(s\) that came down retired")
pg_check ($retired.Count -eq 1) "one retirement line, at the restart of Backup ($($retired.Count))"
foreach ($r in $retired) {
	pg_say "  note  retired $($r.Groups[2].Value) entry(ies) of '$($r.Groups[1].Value)'"
	pg_check ($r.Groups[1].Value -eq 'Backup' -and $r.Groups[2].Value -eq '1') "the restart of Backup retired the one dead entry it started behind"
}

# 4. The join stays clean: no alignment noise, no plain connection, nothing registered into obs_free_data.
pg_check (([regex]::Matches($text, 'Missing keyframe')).Count -eq 0) 'no keyframe-alignment warning on the restarted join'
pg_check (([regex]::Matches($text, "destination 'Backup': a plain connection")).Count -eq 0) "Backup was never published plainly"
$rebuilt = ([regex]::Matches($text, 'its connection is restarted inside the session, so it is rebuilt from the ladder document')).Count
pg_check ($rebuilt -eq 1) "the restart answered itself from the session's own ladder document ($rebuilt)"
pg_check (([regex]::Matches($text, 'its ladder is fetched now')).Count -eq 0) 'the restart asked the provider no second time'
pg_check (([regex]::Matches($text, '(\d+) encoder\(s\) were remaining')).Count -eq 0) 'no encoder stayed registered into obs_free_data'
foreach ($m in [regex]::Matches($text, "Output '(\S+)': Total frames output: (\d+)")) {
	pg_say "  note  frames delivered by $($m.Groups[1].Value): $($m.Groups[2].Value)"
	pg_check ($m.Groups[2].Value -ne '0') "the output '$($m.Groups[1].Value)' delivered frames - no all-zero connection"
}
foreach ($m in [regex]::Matches($text, 'Number of memory leaks: (\d+)')) { pg_say "  note  libobs allocator blocks still live at exit (bnum_allocs, not the CRT's counter): $($m.Groups[1].Value)" }
pg_check (([regex]::Matches($text, '==== Streaming Start ====')).Count -eq 1) 'the session started once - a stopped destination never tears the session down'

foreach ($line in (pg_ingest_reject_lines $session)) { pg_say "  note  ingest refused: $line" }
pg_ingest_stop $session
pg_verdict 't75-stop-after-restart'
exit $global:PGCODE

