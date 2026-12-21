# t56 - a provider-shaped NVENC ladder whose top rendition asks for lookahead has to survive the bitstream ring.
#
# PROBLEM (measured 2026-11-23 04:33, the portable tree, a real Twitch Go-Live session): the session armed and
# the provider answered - "a multitrack-video session, ladder https://ingest.twitch.tv/api/v3/
# GetClientConfiguration", "Using stream key supplied by autoconfig", four video encoders, "Connection to
# rtmp://ingest.global-contribute.live-video.net/app successful". Then, 68 ms after the top track's first
# packet:
#   nvEncLockBitstream failed (err=10) after 18 queued frame(s) (buf_count=20)
#   Error encoding with encoder 'multitrack video <tag> video encoder 0'
#   [rtmp multitrack video] no codec header snapshot for track 0 within 2 seconds   ->  Total frames output: 1
#
# ROOT CAUSE: the top rendition's settings, and a clamp applied to a flag instead of to the config. The answer of
# 2026-11-23 names preset p6, tune hq, multipass qres, profile high, bf 2, lookahead true, opts
# "lookaheadDepth=2" on the 1280x720 rendition; the answer of 2026-11-22 named p5 with lookaheadDepth=4 on every
# rendition. bound_provider_ladder (MultitrackVideoOutput.cpp) leaves the top rendition's lookahead alone by design, so
# the pair reaches the encoder verbatim (AGENTS 9.4). In init_encoder_base the depth token sets rc_lookahead=2
# and the ring is sized from it: pipeline_depth = frameIntervalP(3)+2 = 5, buf_count = 4*5 = 20, output_delay
# = 2*5+16 = 26, clamped to buf_count-2 = 18. The clamp meant to keep the config inside that ring then
# computes lkd_bound = 20/2 - 3 - 8 = -1 and gives up - clearing only the local lookahead flag. The two config
# fields it is clamping (rcParams.enableLookahead / rcParams.lookaheadDepth) are written in the success branch
# and nowhere else, so the session is created with the p6/hq preset's own lookahead depth of 16: a driver
# pipeline around 19 frames deep, a ring of 20 slots, and a gate that opens at 18. The encoder's own settings
# dump is the witness, printed beside the ring it was given: "lookahead:    false (16 frames)". The driver has
# no free bitstream buffer, the lock fails, get_encoded_packet() returns false, libobs logs the encode error,
# track 0 never produces a codec header, and the multitrack output's own two-second header watchdog
# (rtmp-stream.c, "no codec header snapshot for track %zu") takes the whole session down. The three lower
# renditions print "lookahead: false (0 frames)" with a ring of 12 and encode fine - exactly one track dies, which
# is why a session that looks healthy in every line before the first packet publishes nothing.
#
# The reproduction is offline and deterministic: the same rows in a **ladder file**
# (MultitrackVideoConfigFile). A config the user supplies is never passed through bound_provider_ladder - t43
# pins that - so the file is a faithful twin of the provider's 2026-11-23 answer, needing no network, no
# provider and no stream key. The fixture canvas is 1280x720@30, so the top rendition equals the canvas exactly as
# it did in the live session ("Scaled resolution matches output resolution, scaling disabled").
#
# What it pins down:
#   - the config and the ring agree: an encoder whose settings say lookahead is off carries a lookahead depth of
#     0, and one that says it is on carries a depth the ring it was sized for can hold - the lkd_bound rule,
#     measured from the log rather than asserted from the source;
#   - the top rendition's opts reach the encoder verbatim, so a green run cannot mean the fixture quietly changed;
#   - the lock survives: no "nvEncLockBitstream failed", no "Error encoding with encoder", and every first
#     packet arrives with fewer frames in flight than the ring has slots;
#   - the wire carries the ladder: the ingest sees 5 tracks (the four renditions plus audio) under this case's key,
#     and no output delivers zero frames - the live failure ended at "Total frames output: 1";
#   - the session armed from the file (no request, no bound), and OBS quit by itself with nothing leaked
#     (AGENTS 3b, 3, 6).
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the gate runs the rundir binary"
	pg_verdict 't56-nvenc-ring-depth'
	exit $global:PGCODE
}
if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't56-nvenc-ring-depth'
	exit $global:PGCODE
}
# The case is about the nvenc bitstream ring, so it is only a measurement on a machine that has nvenc. The
# plugin is the rundir's own ($PG.RunDir/obs-plugins/64bit, the folder the loader reads beside the executable's
# bin/64bit) and the adapter has to be NVIDIA's - a skip, never a silent x264 substitution: t43 already covers
# the ladder-file mechanics.
$nvencDll = Join-Path $PG.RunDir 'obs-plugins\64bit\obs-nvenc.dll'
$gpus = @(Get-CimInstance Win32_VideoController -ErrorAction SilentlyContinue | ForEach-Object { $_.Name })
if (-not (Test-Path $nvencDll)) {
	pg_skip "no obs-nvenc plugin in the rundir ($nvencDll)"
	pg_verdict 't56-nvenc-ring-depth'
	exit $global:PGCODE
}
if (-not ($gpus -match 'NVIDIA')) {
	pg_skip "no NVIDIA GPU on this box (adapters: $($gpus -join ', ')) - the ring is nvenc's"
	pg_verdict 't56-nvenc-ring-depth'
	exit $global:PGCODE
}

$profile = 'pregate-t56'
[void](pg_install_profile -Name $profile -Destinations 1)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile
$session = pg_ingest_start 't56'
pg_say ("  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort)), log $($session.log)")

# The provider's 2026-11-23 answer, rendition for rendition, in the provider's own flat shape with settings forwarded
# verbatim (AGENTS 9.4): the top rendition keeps the lookahead pair, the rest run without it.
$ladder = Join-Path $dir 'ladder.json'
$ladderText = @'
{
  "audio_configurations": { "live": [ { "channels": 2, "codec": "aac", "settings": { "bitrate": 160 }, "track_id": 0 } ], "vod": [] },
  "encoder_configurations": [
    { "type": "obs_nvenc_h264_tex", "width": 1280, "height": 720, "framerate": { "numerator": 30, "denominator": 1 },
      "canvas_index": 0, "gpu_scale_type": "OBS_SCALE_BICUBIC", "bitrate_interpolation_points": [0, 2250, 3000, 4500],
      "settings": { "bitrate": 4500, "rate_control": "CBR", "keyint_sec": 2, "preset": "p6", "tune": "hq",
                    "multipass": "qres", "profile": "high", "adaptive_quantization": true, "bf": 2,
                    "lookahead": true, "opts": "lookaheadDepth=2" } },
    { "type": "obs_nvenc_h264_tex", "width": 852, "height": 480, "framerate": { "numerator": 30, "denominator": 1 },
      "canvas_index": 0, "gpu_scale_type": "OBS_SCALE_BILINEAR", "bitrate_interpolation_points": [0, 1000, 1000, 1000],
      "settings": { "bitrate": 1000, "rate_control": "CBR", "keyint_sec": 2, "preset": "p5", "tune": "hq",
                    "multipass": "qres", "profile": "high", "adaptive_quantization": false, "bf": 2,
                    "lookahead": false } },
    { "type": "obs_nvenc_h264_tex", "width": 640, "height": 360, "framerate": { "numerator": 30, "denominator": 1 },
      "canvas_index": 0, "gpu_scale_type": "OBS_SCALE_BICUBIC", "bitrate_interpolation_points": [0, 500, 500, 500],
      "settings": { "bitrate": 500, "rate_control": "CBR", "keyint_sec": 2, "preset": "p5", "tune": "hq",
                    "multipass": "qres", "profile": "main", "adaptive_quantization": false, "bf": 2,
                    "lookahead": false } },
    { "type": "obs_nvenc_h264_tex", "width": 284, "height": 160, "framerate": { "numerator": 30, "denominator": 1 },
      "canvas_index": 0, "gpu_scale_type": "OBS_SCALE_BILINEAR", "bitrate_interpolation_points": [0, 200, 200, 200],
      "settings": { "bitrate": 200, "rate_control": "CBR", "keyint_sec": 2, "preset": "p5", "tune": "hq",
                    "multipass": "qres", "profile": "main", "adaptive_quantization": false, "bf": 2,
                    "lookahead": false } }
  ],
  "ingest_endpoints": [
    { "protocol": "RTMP", "url_template": "rtmp://127.0.0.1:{{PORT}}/live/{stream_key}" }
  ],
  "meta": { "config_id": "00000000-0000-0000-0000-000000000556", "required_encode_resource_estimate_percent": 3,
            "schema_version": "2025-01-25", "service": "pregate" }
}
'@
[System.IO.File]::WriteAllText($ladder, $ladderText.Replace('{{PORT}}', "$($session.port)"))

# Arm destination a from the file. A path separator is spelled [char]92 because the file-edit tool doubles a
# backslash on the way in (AGENTS 2), and a mangled path is a fixture that arms nothing.
$ini = Join-Path $dir 'basic.ini'
$cur = [System.IO.File]::ReadAllText($ini)
$anchor = "[Stream-a]`nName=Primary`nEnabled=true`nFollowsProfileService=true"
pg_check $cur.Contains($anchor) 'the installed profile carries the destination-a section this case arms'
$armed = $cur.Replace($anchor, $anchor + "`nMultitrackVideoConfigFile=" + $ladder.Replace([char]92, '/'))
[System.IO.File]::WriteAllText($ini, $armed)
$written = [System.IO.File]::ReadAllText($ini)
pg_check $written.Contains($ladder.Replace([char]92, '/')) 'the destination names its ladder file'

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@8,stop@30,quit@38'

# Liveness at the ingest: the gate measures the wire, not the call (AGENTS 9.14). The multitrack path never
# writes the fan-out's "is live" line, and the ingest's track-count line lands a second after the API path row
# and reaches the redirected file behind the writer's buffer - so both are polled in one loop while the session
# is up (start@8, stop@30).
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
# The path is in the line's own prefix ([path live/pregate-a]), which is the only binding that separates two
# publishers (AGENTS 9.11).
$byPath = @{}
foreach ($m in [regex]::Matches($ingestLog, '\[path (\S+)\] stream is available and online, (\d+) tracks \(([^)]*)\)')) {
	$byPath[$m.Groups[1].Value] = @([int]$m.Groups[2].Value, $m.Groups[3].Value)
}
foreach ($k in $byPath.Keys) { pg_say "  note  ingest saw $($byPath[$k][0]) tracks ($($byPath[$k][1])) on $k" }

$exited = pg_wait_self_exit $proc 150
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2
pg_ingest_stop $session

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't56'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't56-nvenc-ring-depth'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# The ladder armed the session, verbatim and offline.
pg_check ($text -match 'Using custom go live config') 'the session ran the ladder file'
pg_check ($text -notmatch 'go live: request') 'no request was sent: the file is the ladder (the one line a real request prints)'
pg_check ($text -notmatch 'bounded the provider ladder') `
	'the bound is a provider-ladder policy: a config the user supplies reaches the encoder as written (t43)'
pg_check $text.Contains('a multitrack-video session, ladder file') 'the engine armed the file destination'
pg_check ($text -match 'user opts:\s+lookaheadDepth=2') `
	"the top rendition's depth token reached the encoder verbatim (AGENTS 9.4), so a green run measured the live config"

# The ring each encoder was given, and the lookahead depth the config it was created with carries. Both come
# from the encoder's own lines, so the agreement between them is measured and not asserted from the source.
$rings = @{}
foreach ($m in [regex]::Matches($text, `
	"\[obs-nvenc: '(multitrack video \S+ video encoder \d+)'\] pipeline params: gopLength=(\d+) frameIntervalP=(\d+) " +
	'bf=(\d+) buf_count=(\d+) output_delay=(\d+)')) {
	$rings[$m.Groups[1].Value] = @{
		fip    = [int]$m.Groups[3].Value
		bf     = [int]$m.Groups[4].Value
		ring   = [int]$m.Groups[5].Value
		gate   = [int]$m.Groups[6].Value
		flag   = '?'
		depth  = -1
		preset = '?'
	}
}
$blk = ''
foreach ($line in ($text -split "\r?\n")) {
	if ($line -match "\[obs-nvenc: '(multitrack video \S+ video encoder \d+)'\] settings:") { $blk = $Matches[1]; continue }
	if (-not $blk) { continue }
	if (-not $rings.ContainsKey($blk)) { $blk = ''; continue }
	# A log line whose content does not start with a tab closes the settings block.
	if ($line -match '^\d\d:\d\d:\d\d\.\d\d\d: ' -and $line -notmatch '^\d\d:\d\d:\d\d\.\d\d\d: \t') { $blk = ''; continue }
	if ($line -match 'lookahead:\s+(true|false) \((\d+) frames\)') {
		$rings[$blk].flag = $Matches[1]
		$rings[$blk].depth = [int]$Matches[2]
	} elseif ($line -match 'preset:\s+(\S+)') {
		$rings[$blk].preset = $Matches[1]
	}
}
pg_check ($rings.Count -eq 4) "the ladder's four renditions each produced an nvenc encoder with a pipeline line ($($rings.Count))"
if ($rings.Count -ne 4) {
	pg_verdict 't56-nvenc-ring-depth'
	exit $global:PGCODE
}

foreach ($name in ($rings.Keys | Sort-Object)) {
	$e = $rings[$name]
	pg_say "  note  $name preset=$($e.preset) ring=$($e.ring) gate=$($e.gate) frameIntervalP=$($e.fip) lookahead=$($e.flag) ($($e.depth) frames)"
	pg_check ($e.flag -ne '?') "$name printed its lookahead state, so the config it was created with is readable"
	# The rule the encoder's own clamp states. A config that cannot fit the ring has to say the depth is gone:
	# a local flag reading false beside a nonzero config depth is the pair that outlived the ring on 2026-11-23.
	if ($e.flag -eq 'false') {
		pg_check ($e.depth -eq 0) `
			"$name says lookahead is off and its config carries depth $($e.depth) - the clamp has to reach the config"
	} else {
		pg_check (($e.ring / 2 - $e.fip - 8) -ge $e.depth) "$name's lookahead depth $($e.depth) fits its ring of $($e.ring)"
		pg_check ($e.ring -ge 2 * ($e.fip + $e.depth) + 8) "$name's ring of $($e.ring) holds twice the pipeline its gate opens for"
	}
	pg_check ($e.gate -le $e.ring - 2) "$name's gate ($($e.gate)) leaves its ring of $($e.ring) two slots"
}

# The wire, in the order the failure arrived: no lock failure, no encode error, no header watchdog.
pg_check ($text -notmatch 'nvEncLockBitstream failed') 'no bitstream lock failed (the live run failed at err=10, 18 of 20)'
pg_check ($text -notmatch 'Error encoding with encoder') 'no encoder of the session reported an encode error'
pg_check ($text -notmatch 'no codec header snapshot for track') 'every track published its codec header in time'
foreach ($m in [regex]::Matches($text, `
	"\[obs-nvenc: '(multitrack video \S+ video encoder \d+)'\] first packet after reconfigure: pts=\d+ size=\d+ pic_type=\d+ queued=(\d+)")) {
	$name = $m.Groups[1].Value
	$queued = [int]$m.Groups[2].Value
	if ($rings.ContainsKey($name)) {
		$ring = $rings[$name].ring
		pg_say "  note  ${name}: first packet with $queued of $ring slots in flight"
		pg_check ($queued -lt $ring) "$name produced its first packet inside its ring ($queued of $ring)"
	}
}

# The four renditions plus audio on the wire - the live session published nothing.
$a = $byPath['live/pregate-a']
pg_check ($null -ne $row) 'the ingest has the path this case publishes to (live/pregate-a)'
pg_check ($null -ne $a) 'the ingest logged the publish on live/pregate-a'
if ($a) {
	pg_check ($a[0] -eq 5) "the ladder's four renditions plus audio are on the wire (the ingest saw $($a[0]) tracks: $($a[1]))"
	pg_check (([regex]::Matches($a[1], 'H264')).Count -eq 4) "four H264 video tracks were parsed (the ingest listed: $($a[1]))"
	pg_check ($a[1] -match 'MPEG-4 Audio') "the audio rendition is on the wire (the ingest listed: $($a[1]))"
}
foreach ($line in (pg_ingest_reject_lines $session)) { pg_say "  note  ingest refused: $line" }

$frames = [regex]::Matches($text, 'Total frames output: (\d+)')
pg_check ($frames.Count -ge 1) "the multitrack output reported a frame count ($($frames.Count))"
$zero = @($frames | Where-Object { [int]$_.Groups[1].Value -eq 0 }).Count
pg_check ($zero -eq 0) "no multitrack output delivered zero frames ($zero of $($frames.Count); the live run ended at 1)"

pg_verdict 't56-nvenc-ring-depth'
exit $global:PGCODE
