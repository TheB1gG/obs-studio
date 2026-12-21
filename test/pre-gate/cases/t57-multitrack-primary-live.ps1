# t57 - the primary connection of a session, when that connection IS a multitrack-video session, has to reach
# the UI's live state. A real Twitch Go-Live start (2026-11-23, one destination, the provider's own ladder)
# published for 20 minutes - 'rtmp multitrack video' logged 141061 frames, the platform showed the channel live -
# while OBS sat at "Connecting" with no way to stop: the window title never grew the elapsed-time suffix, the
# Stop control stayed dead, and the session came down only because the app was closed.
#
# ROOT CAUSE: the primary connection's four signals (starting / start / stopping / stop) are wired where its
# output object is created - in SetupStreaming(), to the handler's own adv_stream output - and a destination
# whose connection is a multitrack-video session uploads through **the session's output**, the object
# StartStreaming() starts. adv_stream is never started in that shape, so no signal ever reaches the frontend:
# OBSBasic::StreamingStart() - the slot that sets the runtime to Live, logs "is live", arms the Stop button, the
# tray entry and the status-bar row - never runs, and StreamingStop() never runs on the way down. The extra
# destinations do this right (StartDestinationOutput() wires the session's output and records it in the runtime
# entry); the primary path was never updated when multitrack became per-destination (E6).
#
# The older cases excused exactly this: t43 states "the multitrack path never writes the fan-out's is live line"
# and judges liveness at the ingest. The wire was always fine; the widget was not. So this case gates the UI
# markers of the primary - and keeps the ingest assertions, because a fix that only fakes the log lines must not
# pass. The ladder is x264 so the case runs on a machine with no NVENC.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't57-multitrack-primary-live'
	exit $global:PGCODE
}

$profile = 'pregate-t57'
[void](pg_install_profile -Name $profile -Destinations 1)
$dir = Join-Path $PG.Profiles $profile
$session = pg_ingest_start 't57'
pg_say "  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort)), log $($session.log)"

# The ladder in the provider's shape, three video renditions plus audio: the same count of encoder objects the live
# Twitch answer carried, so the session is the real shape and not a single-rendition stand-in.
$ladder = Join-Path $dir 'ladder.json'
$ladderText = @'
{
  "audio_configurations": { "live": [ { "channels": 2, "codec": "aac", "settings": { "bitrate": 160 }, "track_id": 0 } ], "vod": [] },
  "encoder_configurations": [
    { "type": "obs_x264", "width": 1280, "height": 720, "framerate": { "numerator": 30, "denominator": 1 },
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": 3000, "keyint_sec": 2, "rate_control": "CBR" } },
    { "type": "obs_x264", "width": 852, "height": 480, "framerate": { "numerator": 30, "denominator": 1 },
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": 1000, "keyint_sec": 2, "rate_control": "CBR" } },
    { "type": "obs_x264", "width": 640, "height": 360, "framerate": { "numerator": 30, "denominator": 1 },
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": 500, "keyint_sec": 2, "rate_control": "CBR" } }
  ],
  "ingest_endpoints": [
    { "protocol": "RTMP", "url_template": "rtmp://127.0.0.1:{{PORT}}/live/{stream_key}" }
  ],
  "meta": { "config_id": "00000000-0000-0000-0000-000000000057", "required_encode_resource_estimate_percent": 15,
            "schema_version": "2025-01-25", "service": "pregate" }
}
'@
[System.IO.File]::WriteAllText($ladder, $ladderText.Replace('{{PORT}}', "$($session.port)"))

# Arm destination a - the session's FIRST connection, which is the shape the live report was about - with the
# ladder file, and the Go-Live tick written on (a live key: multitrackEnabled gates the provider request, and
# this destination has no address, so the file is the ladder and nothing is asked).
$ini = Join-Path $dir 'basic.ini'
$cur = [System.IO.File]::ReadAllText($ini)
$anchor = "[Stream-a]`nName=Primary`nEnabled=true`nFollowsProfileService=true"
pg_check $cur.Contains($anchor) 'the installed profile carries the destination-a section this case arms'
$armed = $cur.Replace($anchor, $anchor + "`nEnableMultitrackVideo=true" +
	"`nMultitrackVideoConfigFile=" + $ladder.Replace([char]92, '/'))
[System.IO.File]::WriteAllText($ini, $armed)
$written = [System.IO.File]::ReadAllText($ini)
pg_check ($written -match 'MultitrackVideoConfigFile') 'the primary destination names its ladder file'
pg_check (-not ($written -match '\[Stream-b\]')) 'the session has exactly one destination, so the primary is the multitrack one'

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@8,stop@26,quit@34'

# The wire first: the ingest's own report of the publish. Kept in every version of this case, because the UI
# markers alone would let a change that only prints log lines pass while uploading nothing.
$ingestLog = ''
$readError = ''
$row = $null
for ($i = 0; $i -lt 25; $i++) {
	$row = pg_ingest_path 'live/pregate-a'
	try {
		$fs = [System.IO.File]::Open($session.log, 'Open', 'Read', 'ReadWrite')
		$sr = New-Object System.IO.StreamReader($fs)
		$ingestLog = $sr.ReadToEnd()
		$sr.Dispose()
		$fs.Dispose()
		$readError = ''
	} catch {
		$readError = $_.Exception.Message
	}
	if ($ingestLog -match "is publishing to path 'live/pregate-a'") { break }
	Start-Sleep -Seconds 2
}
if ($readError) { pg_say "  note  the ingest log could not be read: $readError" }
pg_check ($null -ne $row) 'the ingest has the path the multitrack primary publishes to (live/pregate-a)'

$exited = pg_wait_self_exit $proc 150
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't57'
if (-not $log) { pg_ingest_stop $session; pg_check $false 'OBS wrote a log file'; pg_verdict 't57-multitrack-primary-live'; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

$tr = [regex]::Match($ingestLog, '\[path (\S+)\] stream is available and online, (\d+) tracks \(([^)]*)\)')
pg_check ($tr.Success -and [int]$tr.Groups[2].Value -eq 4) "the wire carries the ladder's three renditions plus audio (the ingest saw $(if($tr.Success){$tr.Groups[2].Value}else{'nothing'}) tracks)"
$wire = 'no track count'
if ($tr.Success) { $wire = $tr.Groups[2].Value + ' tracks (' + $tr.Groups[3].Value + ') on ' + $tr.Groups[1].Value }
pg_say "  note  ingest: $wire"

pg_check ($text -match 'a multitrack-video session, ladder file') 'the engine armed the primary destination from its ladder file'
pg_check ($text -match 'multitrack-video session is prepared') 'its session prepared'
pg_check ($text -notmatch 'go live: request') 'no provider request: the file is the ladder (the one line a real request prints)'

# The home of the primary connection's signals - the fix's own witness, printed on the start.
pg_check ($text -match 'its connection is a multitrack-video session') 'the start names the object the primary connection runs on'

# The UI machine, in order: the start slot, the live state, the stop slot, the stop report naming Live.
$m = [regex]::Matches($text, "Streaming destination '([^']+)' is live \((\d+) of (\d+) enabled destinations up\)")
pg_check ($m.Count -ge 1) "the primary connection reached the UI's live state ($($m.Count) 'is live' lines - 0 is the bug: the start signal went to an output that never ran)"
$names = @($m | ForEach-Object { $_.Groups[1].Value })
pg_check ($names -contains 'Primary') "the destination named live is the primary one (the log said: $($names -join ','))"
pg_check ($text -match '==== Streaming Start =') 'the frontend logged the session start'
pg_check ($text -match "Streaming destination 'Primary' stopped after (Live|stopping)") 'the stop report found the connection past Connecting, so the UI had seen the stream start (the state name the runtime carried into the stop)'
pg_check ($text -notmatch "Streaming destination 'Primary' stopped after connecting") 'the connection was never reported stopped straight out of Connecting - that is the wedged shape: the start signal went to an output that never ran'
pg_check ($text -match '==== Streaming Stop =') 'the frontend logged the session stop, so the Stop path ran on the session'
pg_check ($text -notmatch "streaming destination 'Primary' not started") 'the primary connection was started'

$fm = [regex]::Matches($text, 'Total frames output: (\d+)')
pg_check ($fm.Count -ge 1) "the multitrack output reported a frame count ($($fm.Count))"
$zero = @($fm | Where-Object { [int]$_.Groups[1].Value -eq 0 }).Count
$first = 0
if ($fm.Count) { $first = [int]$fm[0].Groups[1].Value }
pg_check ($first -gt 0 -and $zero -eq 0) "the session delivered frames (first count: $first, zero-frame outputs: $zero)"

foreach ($line in (pg_ingest_reject_lines $session)) { pg_say "  note  ingest refused: $line" }
pg_ingest_stop $session
pg_verdict 't57-multitrack-primary-live'
exit $global:PGCODE


