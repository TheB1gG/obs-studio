# t58 - a resolution and frame-rate change applied **after** a multitrack session takes effect.
#
# The user's shape (measured 2026-11-23, a real Twitch Go-Live session of four destinations): the session came
# down, the Settings page was used to move the canvas from 1280x720@30 to 3840x2160@60, Apply wrote it
# (BaseCX=3840, FPSCommon=60 in the profile) - and the app kept rendering and streaming 1280x720@30, with
# nothing in the log saying so. The Go-Live request of the next start then asked the provider for a 720p30
# ladder, which is correct behaviour: the request reports the live canvas (GoLiveAPI_PostData.cpp reads
# obs_canvas_get_video_info, overridable only by the card's own size/FPS claim), so the provider is asked for
# the picture the app really encodes (AGENTS 9.14). The defect is that the live canvas never moved:
# OBSBasic::ResetVideo() refuses while BasicOutputHandler::Active() is true, and Active() stayed true because
# the stream flag is lowered only by the primary connection's stop handler - which saw the other connections
# still up and wrote "up". AGENTS 9.15 names the rule; SyncStreamFlagWithSession() is its one owner.
#
# What the fixture arranges, so the stop order is the wedging one:
#   a - the primary, a multitrack session on the live ingest: comes up, uploads;
#   b - an extra, a multitrack session on the live ingest: comes up, uploads;
#   c - an extra whose ingest is the API port: TCP connects, the RTMP handshake is never answered, so this
#       connection sits in "connecting" and is the last one to report its stop - exactly the state the
#       primary's stop handler must not read as "the session is still up".
# Then the probe drives the Video tab's real widgets (page:video, combo:baseResolution, combo:fpsCommon, apply)
# and the case scores the effect on the log: libobs' own reset block (base resolution / fps) carrying the NEW
# numbers, after the session's stop marker. The profile file carries the numbers in both shapes, so the file
# alone cannot tell an applied change from a stored one.
#
# The run closes itself (close after apply, quit@), launches by the portable/cwd rules, and fails on any
# "were remaining" line (AGENTS 3b).
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't58-canvas-after-session'
	exit $global:PGCODE
}

$profile = 'pregate-t58'
[void](pg_install_profile -Name $profile -Destinations 3)
$dir = Join-Path $PG.Profiles $profile
$session = pg_ingest_start 't58'
pg_say ("  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort), log $($session.log)")

# One ladder file per destination, in the provider's shape, all rows at the fixture canvas (1280x720@30) so no
# upscale and no frame-rate divisor is involved. a has two video renditions (3 tracks with audio), b one (2), and c
# dials the API port - a listener that accepts the socket and never answers the RTMP handshake.
function pg_t58_ladder([string]$file, [int]$port, [int]$renditions, [string]$configId) {
	$rows = @('    { "type": "obs_x264", "width": 1280, "height": 720, "framerate": { "numerator": 30, "denominator": 1 }, "canvas_index": 0, "bitrate_interpolation_points": [], "settings": { "bitrate": 3000, "keyint_sec": 2, "rate_control": "CBR" } }')
	if ($renditions -gt 1) {
		$rows += '    { "type": "obs_x264", "width": 640, "height": 360, "framerate": { "numerator": 30, "denominator": 1 }, "canvas_index": 0, "bitrate_interpolation_points": [], "settings": { "bitrate": 900, "keyint_sec": 2, "rate_control": "CBR" } }'
	}
	$text = @"
{
  "audio_configurations": { "live": [ { "channels": 2, "codec": "aac", "settings": { "bitrate": 160 }, "track_id": 0 } ], "vod": [] },
  "encoder_configurations": [
$($rows -join ",`n")
  ],
  "ingest_endpoints": [
    { "protocol": "RTMP", "url_template": "rtmp://127.0.0.1:$port/live/{stream_key}" }
  ],
  "meta": { "config_id": "$configId", "required_encode_resource_estimate_percent": 5,
            "schema_version": "2025-01-25", "service": "pregate" }
}
"@
	[System.IO.File]::WriteAllText($file, $text)
}
pg_t58_ladder (Join-Path $dir 'ladder_a.json') $session.port 2 '00000000-0000-0000-0000-000000000581'
pg_t58_ladder (Join-Path $dir 'ladder_b.json') $session.port 1 '00000000-0000-0000-0000-000000000582'
pg_t58_ladder (Join-Path $dir 'ladder_c.json') $session.apiPort 1 '00000000-0000-0000-0000-000000000583'

# Arm each destination with its own ladder file: the ladder is the switch, no provider is asked (AGENTS 3e).
# A path separator is spelled [char]92 because the file-edit tool doubles a backslash on the way in.
$ini = Join-Path $dir 'basic.ini'
$cur = [System.IO.File]::ReadAllText($ini)
$stream1 = '[Stream1]'
$armed = $cur.Replace($stream1, "$stream1`nEnableMultitrackVideo=true")
foreach ($d in @('a', 'b', 'c')) {
	$section = "[Stream-$d]"
	pg_check $armed.Contains($section) "the installed profile carries the destination-$d section this case arms"
	$armed = $armed.Replace($section, "$section" + "`nEnableMultitrackVideo=true" +
		"`nMultitrackVideoConfigFile=" + (Join-Path $dir "ladder_$d.json").Replace([char]92, '/'))
}
[System.IO.File]::WriteAllText($ini, $armed)
$written = [System.IO.File]::ReadAllText($ini)
pg_check (([regex]::Matches($written, 'MultitrackVideoConfigFile')).Count -eq 3) 'all three destinations name a ladder file'
# The canvas this fixture starts on, stated from the file so the assertion below measures a change and not a
# default the fixture never had.
if ($written -match '(?m)^BaseCX=(\d+)') { $before = $matches[1] } else { $before = 'nothing' }
pg_check ($before -eq '1280') "the fixture's base canvas is 1280 wide as the case assumes (it is $before)"

# c's endpoint, written by this case because the case is the one that knows where c must dial: the API port,
# whose listener accepts the TCP socket and never answers the RTMP handshake - the state the primary's stop
# handler must not read as "the session is still up" (AGENTS 9.15). A destination marked OwnService=true
# needs the file that flag names; without it the engine refuses the connection before it can dial anywhere
# ("streaming destination 'c' has no readable service file"), and the run then measures a refusal instead
# of a stalled connection.
[System.IO.File]::WriteAllText((Join-Path $dir 'service_c.json'),
	"{`"type`":`"rtmp_custom`",`"settings`":{`"server`":`"rtmp://127.0.0.1:$($session.apiPort)/live`",`"key`":`"pregate-c`"}}")

# The Video tab, driven through its real widgets, then Apply. The 1500 ms window after apply is for the reset,
# the preview resize and the scene-collection migration to land before the tab is read again.
$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t58'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null
$steps = @(
	'page:video',
	'label:baseResolution:before', 'label:outputResolution:before', 'label:fpsCommon:before',
	'combo:baseResolution:1920x1080', 'delay:400',
	'combo:outputResolution:1920x1080', 'delay:400',
	'combo:fpsCommon:60', 'delay:400',
	'label:baseResolution:staged', 'label:fpsCommon:staged',
	'apply', 'delay:1500',
	'label:videoMsg:after-apply', 'pagegeom:video', 'grab:video',
	'close'
) -join ','
$env:OBS_PREGATE_UIPROBE = $shots
$env:OBS_PREGATE_UISTEPS = $steps
$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@8,stop@30,settings@40,quit@58'
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

# The wire: the primary's two renditions plus audio on its own path, b's single rendition plus audio on its own. c is
# deliberately never up, so only the live paths are counted - and the path prefix is the only safe binding
# between two publishers (t43).
$ingestLog = ''
for ($i = 0; $i -lt 15; $i++) {
	try {
		$fs = [System.IO.File]::Open($session.log, 'Open', 'Read', 'ReadWrite')
		$sr = New-Object System.IO.StreamReader($fs)
		$ingestLog = $sr.ReadToEnd()
		$sr.Dispose()
		$fs.Dispose()
	} catch { $ingestLog = '' }
	if (($ingestLog -match "is publishing to path 'live/pregate-a'") -and
	    ($ingestLog -match "is publishing to path 'live/pregate-b'")) { break }
	Start-Sleep -Seconds 2
}
$byPath = @{}
foreach ($m in [regex]::Matches($ingestLog, '\[path (\S+)\] stream is available and online, (\d+) tracks \(([^)]*)\)')) {
	$byPath[$m.Groups[1].Value] = @([int]$m.Groups[2].Value, $m.Groups[3].Value)
}
foreach ($k in $byPath.Keys) { pg_say "  note  ingest saw $($byPath[$k][0]) tracks ($($byPath[$k][1])) on $k" }
$aTracks = if ($byPath['live/pregate-a']) { $byPath['live/pregate-a'][0] } else { 'nothing' }
$bTracks = if ($byPath['live/pregate-b']) { $byPath['live/pregate-b'][0] } else { 'nothing' }
pg_check ($aTracks -eq 3) "the primary's ladder is on the wire: 2 renditions plus audio (the ingest saw $aTracks tracks)"
pg_check ($bTracks -eq 2) "destination b's ladder is on the wire: 1 rendition plus audio (the ingest saw $bTracks tracks)"

$exited = pg_wait_self_exit $proc 150
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't58'
if (-not $log) {
	pg_ingest_stop $session
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't58-canvas-after-session'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# The session: every connection that came up is reported - the primary's own line included, which is the
# AGENTS 9.15 contract - and the session came down by itself (AGENTS section 3: never finish a run by a kill).
pg_check ($text -match "streaming destination 'Primary' is live") 'the primary connection reported itself live'
pg_check ($text -match '==== Streaming Start ====') 'the streaming-start marker is in the log'
pg_check ($text -match '==== Streaming Stop ====') 'the session came down on its own'
pg_check ($text -match "streaming destination 'Third' stopped after") 'the stalled connection reported its stop'

# The order that decides the flag, printed and not asserted: the wedge needs the primary's stop report to land
# while the stalled connection is still in flight. The property at the end is scored whatever the order was, so
# a run that did not reproduce the order says so in this line instead of passing silently.
$primaryStop = $text.IndexOf("Streaming destination 'Primary' stopped after")
$thirdStop = $text.IndexOf("streaming destination 'Third' stopped after")
pg_say ("  note  stop reports at: primary $primaryStop, the stalled connection $thirdStop " +
	'(the primary first is the shape that left the stream flag up before this round)')
if ($text -match 'streaming session continues after destination') {
	pg_say '  note  the log carries "streaming session continues after destination" - a stop landed with the session still up'
}

# Apply, and its effect. The dialog reported the change it wrote...
# The annotation names every page the Apply wrote, in the dialog's own order - the real line is
# "Settings changed (outputs, video, destinations)" - so the check is that video is one of them, not that it
# stands first: a pattern anchored on the open paren reported "the Video page was not applied" over an Apply
# that did apply, which the reset blocks below go on to prove.
pg_check ($text -match 'Settings changed \([^)]*\bvideo\b[^)]*\)') 'the Video page was applied (Settings changed names video)'
# ...the step script reached its last step (a chain that stops early scores the state before the edit, AGENTS
# 9.12), every named widget answered, and the page says what it says.
pg_check ($text -match 'pregate-ui armed') 'the UI probe armed (OBS_PREGATE_UIPROBE reached the dialog)'
$stepsRun = ($steps -split ',').Count
pg_check ($text -match "pregate-ui step: $stepsRun/$stepsRun") "the step script ran through its last step ($stepsRun steps)"
pg_check ($text -notmatch 'pregate-ui MISS') 'every probe step found its widget'
$videoMsg = ''
if ($text -match "videoMsg.*?text='([^']*)'") { $videoMsg = $matches[1] }
pg_say "  note  the Video page's message line after Apply: '$videoMsg'"
# ...and the canvas the user asked for is the canvas the app renders. libobs prints its reset block on every
# successful obs_reset_video, so a block with the new numbers after the session's stop marker is an applied
# change; BaseCX in the profile file is only a stored one, and the pair is the whole defect.
$stopAt = $text.IndexOf('==== Streaming Stop ====')
$after = $text.Substring([Math]::Max(0, $stopAt))
pg_check ($after -match 'base resolution:\s+1920x1080') 'the resolution that was applied is the resolution the app renders (a reset block with 1920x1080 after the session stop)'
pg_check ($after -match 'fps:\s+60/1') 'the frame rate that was applied is the frame rate the app runs (the reset block names 60/1)'
pg_check ($text -notmatch 'video mode not applied') 'the refusal was never needed: the change went through'
$stored = [System.IO.File]::ReadAllText($ini)
pg_check ($stored -match '(?m)^BaseCX=1920') 'the profile kept the resolution that was applied'
pg_check ($stored -match '(?m)^FPSCommon=60') 'the profile kept the frame rate that was applied'

pg_ingest_stop $session
pg_verdict 't58-canvas-after-session'
exit $global:PGCODE


