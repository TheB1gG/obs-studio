# t70 - the streaming tab's central keyframe interval, on a shared NVENC ladder, has to put frames on the wire
# and come down cleanly.
#
# PROBLEM (measured 2026-11-25 10:37, the portable tree, a real three-card Twitch Go-Live session): the central
# interval was set to 4 s and every part of it worked - one override line per destination, NVENC's own dump
# answering gopLength=240 at 60 fps where the provider asked for keyint_sec 2, and the sharing arithmetic moving
# from "17 video and 3 audio encoder object(s) = 20 encode session(s) before sharing" to "9 encode session(s) - 11
# object(s) are encoded once". The session then published nothing:
#     Output 'rtmp multitrack video': Total frames output: 0
#     Output 'rtmp multitrack video': Total drawn frames: 2465
# for 41 s, and only **3 of the 8** encoder objects NVENC created ever produced a packet
# ("first packet after reconfigure"). The primary's 1080p, 480p, 360p and 160p renditions logged no input texture and
# no packet: they never received a frame. The user pressed Stop; the two extras came down, and the primary's stop
# never reached its rtmp stream - no "stopping", no stats, no stop report - and the app sat on "Stopping…".
#
# ROOT CAUSE: not the interval arithmetic. The interval is what made the renditions **share** (every encoder on one
# grid, so the primary's renditions became the ones the extras join), and sharing exposes the frame-sync view's frame
# lock - scratch/plan/ENCODER-SHARING.md G5 and C1-C3: while `!encoder->start_ts` every frame is dropped unless it
# carries the view's `start_timestamp`, and a view whose members are all inherited owns none and "needs no
# anchor" (`group_view_ready`). So the encoders of a session whose renditions are shared across connections depend on
# the **owner's** anchor landing on a timestamp their delivery path really carries. The hang is downstream of the
# same failure: `rtmp_stop` waits on its `stop_sem` for a send thread that has nothing to send.
# t56 (nvenc, one destination) and t63 (three destinations, shared, x264) are both green over this shape, so the
# defect needs the combination: nvenc + shared renditions + a canvas above every rendition.
#
# What it measures: the override line once per connection; NVENC's own gopLength=240 on every 60 fps rendition; the
# sharing arithmetic (12 video + 3 audio objects, 15 sessions before, 5 sets after); **delivery** - the
# first-packet count equals the encoder-object count, each inside its ring (the live session answered 3 of 8);
# the ingest's 5 tracks on each of the three paths; no output at "Total frames output: 0"; every destination
# "is live" **and** a stop report naming its state - "stopped after live" for an extra, "stopped after stopping"
# for the primary (AGENTS 9.15 gates the state name; a destination that reports nothing at all is the live
# session's hang); and no leak (pg_check_shutdown - AGENTS 3b). Measured on the round-75 build this case is
# GREEN: 6629 frames on each of the three paths, 4 of 4 encoder objects producing a packet. So it is the
# regression gate for the central interval over shared nvenc renditions, and the live session's failure - 3 of 8
# objects encoding, 0 frames on the wire, the primary's stop silent - needs the live ladder's own rows to
# reproduce: 6 renditions per destination, bf 3 with lookahead on the top renditions, rings of 80 and gates of 56.
# The rows are NVENC, so the case skips on a machine without NVIDIA (t56's rule: a skip, never an x264
# substitution). The canvas is raised to 3840x2160@60 so every rendition is a downscale, as it was in the session.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

$nvencDll = Join-Path $PG.RunDir 'obs-plugins\64bit\obs-nvenc.dll'
$gpus = @(Get-CimInstance Win32_VideoController -ErrorAction SilentlyContinue | ForEach-Object { $_.Name })
if (-not (Test-Path $nvencDll)) {
	pg_skip "no obs-nvenc plugin in the rundir ($nvencDll)"
	pg_verdict 't70-central-keyint-shared-nvenc'
	exit $global:PGCODE
}
if (-not ($gpus -match 'NVIDIA')) {
	pg_skip "no NVIDIA GPU on this box (adapters: $($gpus -join ', ')) - the encodes are nvenc's"
	pg_verdict 't70-central-keyint-shared-nvenc'
	exit $global:PGCODE
}
if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't70-central-keyint-shared-nvenc'
	exit $global:PGCODE
}

$profile = 'pregate-t70'
[void](pg_install_profile -Name $profile -Destinations 3)
$dir = Join-Path $PG.Profiles $profile
$session = pg_ingest_start 't70' -Paths @('live/pregate-c')
pg_say "  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))"

# One ladder, four renditions, in the provider's flat shape with settings forwarded verbatim (AGENTS 9.4). Every rendition
# carries keyint_sec 2 - the grid the provider asked for - so the central 4 s is what puts all three connections
# on one identity, as the live session's three Twitch cards were.
$rendition = '"type": "obs_nvenc_h264_tex", "canvas_index": 0, "gpu_scale_type": "OBS_SCALE_BICUBIC", "framerate": { "numerator": 60, "denominator": 1 }, "bitrate_interpolation_points": [], "settings": { "bitrate": {B}, "keyint_sec": 2, "preset": "p5", "tune": "hq", "profile": "high", "rate_control": "CBR", "bf": 2, "adaptive_quantization": true }'
$rows = @()
foreach ($spec in @(@(1920, 1080, 6000), @(1280, 720, 3000), @(852, 480, 1200), @(640, 360, 600))) {
	$rows += ('{ "width": ' + $spec[0] + ', "height": ' + $spec[1] + ', ' + $rendition.Replace('{B}', "$($spec[2])") + ' }')
}
$ladder = Join-Path $dir 'ladder.json'
$ladderText = @'
{
  "audio_configurations": { "live": [ { "channels": 2, "codec": "aac", "settings": { "bitrate": 160 }, "track_id": 0 } ], "vod": [] },
  "encoder_configurations": [
{{ROWS}}
  ],
  "ingest_endpoints": [
    { "protocol": "RTMP", "url_template": "rtmp://127.0.0.1:{{PORT}}/live/{stream_key}" }
  ],
  "meta": { "config_id": "00000000-0000-0000-0000-000000000070", "required_encode_resource_estimate_percent": 10,
            "schema_version": "2025-01-25", "service": "pregate" }
}
'@
$ladderText = $ladderText.Replace('{{ROWS}}', ($rows -join ",`n    ")).Replace('{{PORT}}', "$($session.port)")
[System.IO.File]::WriteAllText($ladder, $ladderText)

# Three rtmp_custom services, one key each: the path is the witness that separates the three publishers, and a
# global first-match read of the ingest log answers whichever session got there first (t63's note).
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
# The canvas the live session ran on, so every rendition is a downscale and the GPU scaling path is the one under test.
$armed = $armed.Replace('BaseCX=1280', 'BaseCX=3840').Replace('BaseCY=720', 'BaseCY=2160')
$armed = $armed.Replace('FPSCommon=30', 'FPSCommon=60').Replace('FPSNum=30', 'FPSNum=60')
# The row under test, written the way the destinations page writes it: [Stream] KeyframeIntervalSec.
$armed = $armed + "`n[Stream]`nKeyframeIntervalSec=4`n"
[System.IO.File]::WriteAllText($ini, $armed)
$written = [System.IO.File]::ReadAllText($ini)
pg_check (([regex]::Matches($written, 'MultitrackVideoConfigFile')).Count -eq 3) 'all three destinations name the same ladder file'
pg_check ($written -match '(?m)^KeyframeIntervalSec=4$') 'the profile carries the central interval the case is about'
pg_check ($written -match '(?m)^BaseCX=3840$') 'the canvas was raised above every rendition'

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@10,stop@38,quit@46'

$ingestLog = ''
$byPath = @{}
for ($i = 0; $i -lt 30; $i++) {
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
	if ($byPath.Count -ge 3) { break }
	Start-Sleep -Seconds 2
}
foreach ($k in $byPath.Keys) { pg_say "  note  ingest saw $($byPath[$k][0]) tracks ($($byPath[$k][1])) on $k" }

$exited = pg_wait_self_exit $proc 190
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't70'
if (-not $log) { pg_ingest_stop $session; pg_check $false 'OBS wrote a log file'; pg_verdict 't70-central-keyint-shared-nvenc'; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited


# --- the central interval, on the encoder and in the log -----------------------------------------------
$override = ([regex]::Matches($text, "encodes a keyframe every 4 s on every video encoder of every streaming connection")).Count
pg_check ($override -eq 3) "each of the three connections states the central interval in force ($override of 3)"

$gops = @{}
foreach ($m in [regex]::Matches($text,
	"\[obs-nvenc: '(multitrack video \S+ video encoder \d+)'\] pipeline params: gopLength=(\d+) frameIntervalP=(\d+) " +
	'bf=(\d+) buf_count=(\d+) output_delay=(\d+)')) {
	$gops[$m.Groups[1].Value] = @{ gop = [int]$m.Groups[2].Value; ring = [int]$m.Groups[5].Value }
}
pg_check ($gops.Count -eq 4) "the ladder's four renditions each built one nvenc encoder object ($($gops.Count) of 4 - more means the renditions did not share)"
foreach ($name in ($gops.Keys | Sort-Object)) {
	pg_say "  note  $name gopLength=$($gops[$name].gop) ring=$($gops[$name].ring)"
	pg_check ($gops[$name].gop -eq 240) "$name encodes a keyframe every 4 s at 60 fps (gopLength=$($gops[$name].gop); the provider asked for 2)"
}

# --- the sharing the interval buys ---------------------------------------------------------------------
$fan = [regex]::Matches($text, 'multitrack-video fan-out: (\d+) destination\(s\) name (\d+) video and (\d+) audio encoder object\(s\) = (\d+) encode session\(s\) before sharing; they encode (\d+) distinct rendition set\(s\), so this session runs (\d+) encode session\(s\) - (\d+) object\(s\) are encoded once')
pg_check ($fan.Count -eq 1) 'the fan-out states its encode-session arithmetic in one line'
if ($fan.Count) {
	$g = $fan[0].Groups
	pg_say "  note  fan-out: $($g[2].Value) video + $($g[3].Value) audio objects, $($g[4].Value) sessions before sharing, $($g[6].Value) after, over $($g[5].Value) set(s)"
	pg_check ([int]$g[2].Value -eq 12 -and [int]$g[3].Value -eq 3) 'three connections over four renditions name 12 video and 3 audio objects'
	pg_check ([int]$g[4].Value -eq 15) "15 encode sessions before sharing (named: $($g[4].Value))"
	pg_check ([int]$g[5].Value -eq 5 -and [int]$g[6].Value -eq 5) "one grid over the same ladder runs 5 encode sessions (named: $($g[6].Value) over $($g[5].Value) sets)"
	pg_check ([int]$g[7].Value -eq 10) "10 objects are encoded once and uploaded by several connections (named: $($g[7].Value))"
}

# --- delivery: every encoder object has to produce a packet --------------------------------------------
$packets = @{}
foreach ($mm in [regex]::Matches($text,
	"\[obs-nvenc: '(multitrack video \S+ video encoder \d+)'\] first packet after reconfigure: pts=\d+ size=\d+ pic_type=\d+ queued=(\d+)")) {
	$packets[$mm.Groups[1].Value] = [int]$mm.Groups[2].Value
}
pg_say "  note  encoder objects: $($gops.Count), objects that produced a packet: $($packets.Count)"
foreach ($name in $gops.Keys) {
	pg_check ($packets.ContainsKey($name)) "$name produced a packet - the live session left 4 of its 8 encoders with no frame at all"
	if ($packets.ContainsKey($name)) {
		pg_check ($packets[$name] -lt $gops[$name].ring) "$name's first packet arrived inside its ring of $($gops[$name].ring) ($($packets[$name]) in flight)"
	}
}
pg_check ($text -notmatch 'nvEncLockBitstream failed') 'no bitstream lock failed'
pg_check ($text -notmatch 'Error encoding with encoder') 'no encoder of the session reported an encode error'
pg_check ($text -notmatch 'no codec header snapshot for track') 'every track published its codec header in time'

# --- the wire ------------------------------------------------------------------------------------------
foreach ($k in @('a', 'b', 'c')) {
	pg_check ($ingestLog -match "is publishing to path 'live/pregate-$k'") "destination $k published to its own path"
	$p = $byPath["live/pregate-$k"]
	pg_check ($null -ne $p -and $p[0] -eq 5) "live/pregate-$k carries the ladder's four renditions plus audio (the ingest saw $(if($p){$p[0]}else{'nothing'}) tracks)"
}

$frames = [regex]::Matches($text, 'Total frames output: (\d+)')
pg_check ($frames.Count -ge 3) "all three multitrack outputs reported a frame count ($($frames.Count))"
$zero = @($frames | Where-Object { [int]$_.Groups[1].Value -eq 0 }).Count
pg_check ($zero -eq 0) "no output delivered zero frames ($zero of $($frames.Count); the live session answered 0 against 2465 drawn)"

# --- the teardown: the live session hung here ----------------------------------------------------------
foreach ($name in @('Primary', 'Backup', 'Third')) {
	pg_check ($text -match "destination '$name' is live") "destination '$name' reached 'is live'"
	# The primary's report names the state it was in when the stop landed ("stopped after stopping"), the extras'
	# their live state - AGENTS 9.15 gates the state name, and the live session's failure is that the primary
	# reported **nothing at all**: no stopping line, no stats, no report, the UI stuck on 'Stopping…'.
	$rep = [regex]::Matches($text, "destination '$name' stopped after (live|stopping)")
	pg_check ($rep.Count -eq 1) "destination '$name' reported its stop (the state named: $(if($rep.Count){$rep[0].Groups[1].Value}else{'nothing - the live session hung here'}))"
	pg_check ($text -notmatch "destination '$name' stopped after connecting") "destination '$name' did not report a stop from a connecting state (AGENTS 9.15)"
}
pg_check ($text -match '==== Streaming Stop') "the session's stop marker landed"
foreach ($line in (pg_ingest_reject_lines $session)) { pg_say "  note  ingest refused: $line" }
pg_ingest_stop $session
pg_verdict 't70-central-keyint-shared-nvenc'
exit $global:PGCODE

