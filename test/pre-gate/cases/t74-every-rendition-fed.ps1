# t74 - every rendition of a SHARED ladder gets frames: the wire, not the call that asked for it.
#
# PROBLEM this pins down (measured 2026-11-26, the session that ran on the binary at 4d72168b8): three
# destinations, 9 video encoders over 11 renditions, the video thread rendering 174890 frames - and all
# three connections closed at "Output 'rtmp multitrack video': Total frames output: 0". An encoder that
# produced nothing reported "not being fed any frames" at its stop; every view it belonged to was anchored
# (start_timestamp set), so a producer that restarted its own counter was not involved (AGENTS 3d) and no
# consumer was starving (AGENTS 9.16). The cause sat in the start contract of a view whose members are
# shared: an owned member demanded its view's anchor frame (check_encoder_group_start returns false for a
# view that has none) while an inherited member demanded its own, and an encoder shared between two
# connections is handed to its consumers only once the FIRST of them has started - so the second view's
# anchor could never arrive, and the two demands together starve every connection that joins an encode.
# Fixed at libobs level: ownership of an anchor follows creation (obs_encoder_set_group registers the
# creating view in encoder->starter_group), and an inherited view demands nothing.
#
# The case is the wire side of that: a fan-out whose ladders share renditions (so creation and start order
# diverge across the three connections) must put EVERY rendition on the wire.
#
# What is asserted, and on which channel:
#   - each of the three paths carries all 4 tracks of its ladder (3 video renditions + 1 audio): mediamtx
#     parses what arrived, so a rendition that encoded nothing is a missing track - the per-rendition measurement
#     the 2026-11-26 session failed (t56's shape);
#   - no connection's stop reports "Total frames output: 0", and none reports the 1-frame trickle a
#     keyframe-starved connection shows (t56's live failure);
#   - the keyframe grid of every connection stayed intact: no "Missing keyframe ... for encoder" warning
#     for any track - the alignment check runs per view, so an unanchored join reports there;
#   - the sharing really ran: 9 video + 3 audio objects named, 12 encode sessions before sharing, 6
#     distinct shared sets after (5 video renditions + 1 audio mix), 6 objects uploaded on an encode that
#     already existed. A green over a session that shared nothing would measure a shape the defect
#     cannot reach;
#   - clean teardown, no crash report, no "were remaining" line (AGENTS 3b).
$caseName = 't74-every-rendition-fed'
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict $caseName
	exit $global:PGCODE
}

$profile = 'pregate-t74'
[void](pg_install_profile -Name $profile -Destinations 3)
$dir = Join-Path $PG.Profiles $profile
$session = pg_ingest_start 't74' -Paths @('live/pregate-c')
pg_say "  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))"

# Three ladders, flat in the provider's shape (AGENTS 3e). All three name 1280x720@30 and 640x360@30, so
# those two renditions are shared by all three connections; each ladder's third rendition is its own (852x480,
# 512x288, 1024x576) - which is what makes one connection the creator of an encode another one starts
# first, the pair the anchor contract has to get right.
function Write-Ladder([string]$path, [int]$port, [int]$w, [int]$h, [int]$kbps, [string]$configId) {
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
	$text = $text.Replace('{{PORT}}', "$port").Replace('__W__', "$w").Replace('__H__', "$h").Replace(
		'__KB__', "$kbps").Replace('__CID__', $configId)
	[System.IO.File]::WriteAllText($path, $text)
}

$ladderA = Join-Path $dir 'ladder-a.json'
$ladderB = Join-Path $dir 'ladder-b.json'
$ladderC = Join-Path $dir 'ladder-c.json'
Write-Ladder $ladderA $session.port 852 480 1000 '00000000-0000-0000-0000-000000000074'
Write-Ladder $ladderB $session.port 512 288 400 '00000000-0000-0000-0000-000000000174'
Write-Ladder $ladderC $session.port 1024 576 1500 '00000000-0000-0000-0000-000000000274'

foreach ($spec in @(@('service.json', 'pregate-a'), @('service_b.json', 'pregate-b'), @('service_c.json', 'pregate-c'))) {
	[System.IO.File]::WriteAllText((Join-Path $dir $spec[0]),
		('{"type":"rtmp_custom","settings":{"server":"rtmp://127.0.0.1:' + $session.port +
		'/live","key":"' + $spec[1] + '"}}'))
}

$ini = Join-Path $dir 'basic.ini'
$cur = [System.IO.File]::ReadAllText($ini)
$anchors = @(@("[Stream-a]`nName=Primary`nEnabled=true`nFollowsProfileService=true", $ladderA),
	@("[Stream-b]`nName=Backup`nEnabled=true`nOwnService=true", $ladderB),
	@("[Stream-c]`nName=Third`nEnabled=true`nOwnService=true", $ladderC))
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

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@10,stop@40,quit@48'

# Watch the wire while the session is up: the per-path publish line is the record of what the encoders
# handed the muxers, and the API row is the live byte counter.
$ingestLog = ''
$byPath = @{}
$published = @{}
for ($i = 0; $i -lt 22; $i++) {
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

$exited = pg_wait_self_exit $proc 150
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't74'
if (-not $log) { pg_ingest_stop $session; pg_check $false 'OBS wrote a log file'; pg_verdict $caseName; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited



# Every rendition on the wire: three video tracks of its ladder plus the audio mix, per path. A rendition that got
# no frames never parses as a track, which is the per-rendition half of the 2026-11-26 failure.
foreach ($k in @('a', 'b', 'c')) {
	$p = $byPath["live/pregate-$k"]
	pg_check ($published.Count -eq 0 -or $published[$k]) "destination $k published on its own path (the ingest saw it)"
	if ($p) {
		pg_check ($p[0] -eq 4) "destination $k uploaded 4 tracks - 3 video renditions + 1 audio ($($p[0]) seen: $($p[1]))"
		pg_check (([regex]::Matches($p[1], 'H264')).Count -eq 3) "all three of destination $k's video renditions parsed as H264 (the ingest listed: $($p[1]))"
		pg_check ($p[1] -match 'MPEG-4 Audio') "destination $k's audio rendition is on the wire (the ingest listed: $($p[1]))"
	}
}

# The session's own counters: no connection at 0 (the 2026-11-26 witness) and no connection at the
# 1-frame trickle of a keyframe-starved join (t56's live failure).
$frames = [regex]::Matches($text, 'Total frames output: (\d+)')
pg_check ($frames.Count -ge 3) "each of the three connections reported its frame count ($($frames.Count) lines)"
$zero = @($frames | Where-Object { [int]$_.Groups[1].Value -eq 0 }).Count
pg_check ($zero -eq 0) "no connection delivered zero frames ($zero of $($frames.Count); the 2026-11-26 run was all zeros)"
$trickle = @($frames | Where-Object { [int]$_.Groups[1].Value -lt 30 }).Count
pg_check ($trickle -eq 0) "no connection delivered a trickle under 30 frames ($trickle of $($frames.Count); a 30 s session at 30 fps is ~900)"

# The grid stayed intact for every track of every view - the alignment check is per view, so a join that
# never got its anchor's keyframe reports here.
$missing = [regex]::Matches($text, "Missing keyframe with pts \d+ for encoder '([^']+)' \(track: \d+\)")
pg_check ($missing.Count -eq 0) "no track of any connection missed a keyframe on the grid ($($missing.Count) warning(s))"
foreach ($m in $missing) { pg_say "  note  missing keyframe: $($m.Groups[1].Value)" }

# The sharing has to be real: 9 video + 3 audio named, 12 before sharing, 6 sets after (5 distinct video
# renditions + 1 audio mix), 6 objects uploaded on an encode that already existed.
$fan = [regex]::Match($text, 'multitrack-video fan-out: (\d+) destination\(s\) name (\d+) video and (\d+) audio encoder object\(s\) = (\d+) encode session\(s\) before sharing; they encode (\d+) distinct rendition set\(s\), so this session runs (\d+) encode session\(s\) - (\d+) object\(s\) are encoded once')
pg_check $fan.Success 'the fan-out stated its encode-session arithmetic'
if ($fan.Success) {
	$g = $fan.Groups
	pg_say "  note  fan-out: $($g[2].Value) video + $($g[3].Value) audio named = $($g[4].Value) before sharing, $($g[6].Value) sets after, $($g[7].Value) uploaded"
	pg_check ($g[2].Value -eq 9 -and $g[3].Value -eq 3 -and $g[4].Value -eq 12) '9 video and 3 audio objects named, 12 encode sessions before sharing'
	pg_check ($g[5].Value -eq 6 -and $g[6].Value -eq 6) '6 shared sets carry the session: 5 distinct video renditions + 1 audio mix'
	pg_check ($g[7].Value -eq 6) '6 objects are uploaded on an encode another connection made - the joins the anchor contract has to serve'
}

$live = ([regex]::Matches($text, 'is live \(\d+ of \d+ enabled destinations up\)')).Count
pg_check ($live -ge 3) "all three cards reached 'is live' ($live)"

foreach ($line in (pg_ingest_reject_lines $session)) { pg_say "  note  ingest refused: $line" }
pg_ingest_stop $session
pg_verdict $caseName
exit $global:PGCODE
