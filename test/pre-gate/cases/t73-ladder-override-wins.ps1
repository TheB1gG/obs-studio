# t73 - a card's ladder override wins on the wire, and the log names the source that drove the encode.
#
# WHAT THIS GATES (AGENTS 9.16, the naming rule; the plan's `t50-ladder-override-wins` / `t73` row):
# the def pane's **ladder override** is a definition that outranks the provider's settings for one named
# row on the cards it names (`EncoderPool::ladderOverrides`, consumed by MultitrackVideoOutput). Three
# things have to be true at once, and none of them was gated:
#   - the override's **codec** reaches the encoder that carries the row, so the wire shows it (the
#     provider answers H.264 for 720p30, the def says x265). The witness is the ingest's **per-track codec
#     list** - mediamtx parses each track and prints "3 tracks (H265, H264, MPEG-4 Audio)" - measured
#     2026-11-29. ffprobe over the live path is printed as a note and asserts nothing here: on a
#     multitrack enhanced-RTMP stream it reports an arbitrary subset of the tracks (it answered the 640x360
#     row for the path whose 720p30 row was HEVC, and the 1280x720 row for the other path), so it cannot
#     answer "which codec carries which rendition" - t53's ffprobe assertions are sound because those paths
#     carry one video track each;
#   - it wins **only on the card that carries it**: the second card names the same ladder file and the
#     same row and must stay on the provider's codec - a rule that leaks across cards is the profile-wide
#     control §9.3e forbids;
#   - the **log names the source**: "destination 'Primary' carries 1 ladder override(s) of its pool,
#     which outrank the provider's settings on the rows they name: 720p30 -> obs_x265 (shared where
#     possible)". A session must be readable from its log (§9.11), and the round-76b fingerprint - the
#     summary that printed "carries 2 overrides" and then "0 rendition(s) encode a ladder override" - is the
#     failure this sentence exists to make visible.
#   - the override's codec joins the **sharing identity** (§9.16: codec is in the rendition key): the two cards
#     share their 360p30 rendition and cannot share the 720p30 one, because one of them encodes it HEVC.
#
# The fixture: one ladder file named by BOTH cards (720p30 x264 2500, 360p30 x264 600) and one def in the
# profile's encoders.json carrying provider_row "720p30", type obs_x265, ladder_override "shared",
# override_destinations ["a"]. The score is the ingest's per-path track list, ffprobe of the live paths,
# the fan-out's own arithmetic and the two log sentences - never a widget.
$caseName = 't73-ladder-override-wins'
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict $caseName
	exit $global:PGCODE
}

$profile = 'pregate-t73'
[void](pg_install_profile -Name $profile -Destinations 2)
$dir = Join-Path $PG.Profiles $profile
$session = pg_ingest_start 't73'
pg_say "  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))"

$ladder = Join-Path $dir 'ladder-both.json'
$text = @'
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
  "meta": { "config_id": "00000000-0000-0000-0000-000000000073", "required_encode_resource_estimate_percent": 10,
            "schema_version": "2025-01-25", "service": "pregate" }
}
'@
[System.IO.File]::WriteAllText($ladder, $text.Replace('{{PORT}}', "$($session.port)"))

# The def pool, written the way the pane writes it (EncoderPool::save): a video def whose provider_row is
# the ladder's row, whose type is the codec the provider did not offer, and whose card list is 'a' alone.
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), @'
{
  "version": 1,
  "defs": [
    {
      "id": "t73-override-720p30",
      "label": "720p30 -> x265",
      "kind": "video",
      "type": "obs_x265",
      "origin": "manual",
      "provider_row": "720p30",
      "width": 1280,
      "height": 720,
      "framerate": { "numerator": 30, "denominator": 1 },
      "gpu_scale_type": "OBS_SCALE_BICUBIC",
      "canvas_index": 0,
      "settings": { "rate_control": "CBR", "bitrate": 2000 },
      "ladder_override": "shared",
      "override_destinations": [ "a" ]
    }
  ]
}
'@)

foreach ($spec in @(@('service.json', 'pregate-a'), @('service_b.json', 'pregate-b'))) {
	[System.IO.File]::WriteAllText((Join-Path $dir $spec[0]),
		('{"type":"rtmp_custom","settings":{"server":"rtmp://127.0.0.1:' + $session.port +
		'/live","key":"' + $spec[1] + '"}}'))
}

# Both cards name the SAME ladder file; only 'a' carries the def override (the def's card list).
$ini = Join-Path $dir 'basic.ini'
$cur = [System.IO.File]::ReadAllText($ini)
$anchors = @(@("[Stream-a]`nName=Primary`nEnabled=true`nFollowsProfileService=true", 'a'),
	@("[Stream-b]`nName=Backup`nEnabled=true`nOwnService=true", 'b'))
$armed = $cur
foreach ($pair in $anchors) {
	pg_check $cur.Contains($pair[0]) "the installed profile carries the section this case arms ($($pair[0].Split("`n")[0]))"
	$armed = $armed.Replace($pair[0], $pair[0] + "`nEnableMultitrackVideo=true" +
		"`nMultitrackVideoConfigFile=" + $ladder.Replace([char]92, '/'))
}
$armed = $armed.Replace("[Stream1]", "[Stream1]`nEnableMultitrackVideo=true")
[System.IO.File]::WriteAllText($ini, $armed)
$files = ([regex]::Matches([System.IO.File]::ReadAllText($ini), 'MultitrackVideoConfigFile')).Count
pg_check ($files -eq 2) "both destinations name the ladder file ($files)"

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@10,stop@40,quit@48'

$ingestLog = ''
$byPath = @{}
$published = @{}
for ($i = 0; $i -lt 18; $i++) {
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
	foreach ($k in @('a', 'b')) { if (pg_ingest_path "live/pregate-$k") { $published[$k] = $true } }
	if ($published.Count -ge 2 -and $byPath.Count -ge 2) { break }
	if ($proc.HasExited) { break }
	Start-Sleep -Seconds 2
}
foreach ($k in $byPath.Keys) { pg_say "  note  ingest saw $($byPath[$k][0]) tracks ($($byPath[$k][1])) on $k" }

# The codecs on the wire, read while OBS is still streaming. ffprobe's rows are joined into one string
# before they are tested: PowerShell's -match on an array answers with the matching elements, which a bool
# parameter cannot take (the note t53 carries).
function Invoke-WireProbe {
	param([string]$Path, [string]$Root)
	for ($i = 0; $i -lt 8; $i++) {
		$rows = @(& ffprobe -v error -rw_timeout 10000000 `
			-show_entries stream=codec_type,codec_name,width,height,r_frame_rate -of csv=p=0 `
			"$Root/$Path" 2>$null)
		$rows = @($rows | Where-Object { "$_".Trim() -ne '' })
		if ($rows.Count) { return $rows }
		Start-Sleep -Seconds 2
	}
	return @()
}

$ff = Get-Command ffprobe -ErrorAction SilentlyContinue
$allA = ''
$allB = ''
if (-not $ff) {
	pg_say '  note  ffprobe not found: the delivered codecs are unverified (the ingest and log checks still run)'
} else {
	$root = "rtmp://127.0.0.1:$($session.port)"
	$rowA = Invoke-WireProbe -Path 'live/pregate-a' -Root $root
	$rowB = Invoke-WireProbe -Path 'live/pregate-b' -Root $root
	$allA = $rowA -join '|'
	$allB = $rowB -join '|'
	pg_say "  note  ffprobe rows: a '$allA', b '$allB'"
	if (-not $rowA.Count) {
		$why = @(& ffprobe -v warning -rw_timeout 10000000 -show_entries stream=codec_type,codec_name,width,height `
			-of csv=p=0 "$root/live/pregate-a" 2>&1)
		pg_say "  note  ffprobe answered nothing for a; it said: '$($why -join ' / ')'"
	}
}

$exited = pg_wait_self_exit $proc 150
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't73'
if (-not $log) { pg_ingest_stop $session; pg_check $false 'OBS wrote a log file'; pg_verdict $caseName; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# The wire, per track: the ingest parses each track's codec, so its list is the measurement that separates
# the overridden row from the provider's. Measured on this fixture: a = (H265, H264, MPEG-4 Audio),
# b = (H264, H264, MPEG-4 Audio).
$la = ''
$lb = ''
if ($byPath.ContainsKey('live/pregate-a')) { $la = [string]$byPath['live/pregate-a'][1] }
if ($byPath.ContainsKey('live/pregate-b')) { $lb = [string]$byPath['live/pregate-b'][1] }
pg_check ($la.Contains('H265') -or $la.Contains('HEVC')) "the card with the override uploads the def's codec (the ingest listed: $la)"
pg_check ($la.Contains('H264')) "the row the def does not name keeps the provider's codec on that same connection (the ingest listed: $la)"
pg_check (-not ($lb.Contains('H265') -or $lb.Contains('HEVC'))) "the card WITHOUT the override uploads no HEVC at all - the rule does not leak across cards (the ingest listed: $lb)"
pg_check ($lb.Contains('H264')) "the second card encodes its renditions (the ingest listed: $lb)"
# ffprobe's rows stay a note: its csv field order is codec_name,codec_type,width,height,r_frame_rate (not the
# order -show_entries asks for) and on a multitrack stream it reports only part of the tracks, so it is a
# size witness where it answers and never the codec map.
if ($ff) { pg_say "  note  ffprobe, size witness only: a '$allA', b '$allB'" }

foreach ($k in @('a', 'b')) {
	pg_check ($published.Count -eq 0 -or $published[$k]) "destination $k published on its own path (the ingest saw it)"
	$p = $byPath["live/pregate-$k"]
	if ($p) { pg_check ($p[0] -eq 3) "destination $k uploaded 3 tracks - 2 video renditions + 1 audio ($($p[0]) seen: $($p[1]))" }
}

# The log names the source that drove the encode - and says nothing about an override on the card that
# carries none. This is the sentence §9.11/§9.16 require a session to be readable from.
$named = [regex]::Matches($text, "destination 'Primary' carries (\d+) ladder override\(s\) of its pool[^\r\n]*")
pg_check ($named.Count -ge 1) "the log states that the override card carries its overrides ($($named.Count) line(s))"
if ($named.Count) {
	pg_say "  note  the naming line: $($named[0].Value)"
	pg_check ($named[0].Value -match '720p30 -> obs_x265 \(shared where possible\)') "the naming line says which row, which codec and which sharing mode (it said '$($named[0].Value)')"
}
$other = ([regex]::Matches($text, "destination 'Backup' carries \d+ ladder override\(s\)")).Count
pg_check ($other -eq 0) "the card that names no override says so by silence ($other line(s))"

# The override's codec joins the sharing identity (§9.16): the two cards share 360p30 and cannot share the
# 720p30 rendition, because one of them encodes it HEVC. 4 video + 2 audio named = 6 before sharing; 4 sets
# (a-720-hevc, b-720-h264, the shared 360-h264, the audio mix); 2 objects uploaded on an existing encode.
$fan = [regex]::Match($text, 'multitrack-video fan-out: (\d+) destination\(s\) name (\d+) video and (\d+) audio encoder object\(s\) = (\d+) encode session\(s\) before sharing; they encode (\d+) distinct rendition set\(s\), so this session runs (\d+) encode session\(s\) - (\d+) object\(s\) are encoded once')
pg_check $fan.Success 'the fan-out stated its encode-session arithmetic'
if ($fan.Success) {
	$g = $fan.Groups
	pg_say "  note  fan-out: $($g[2].Value) video + $($g[3].Value) audio named = $($g[4].Value) before sharing, $($g[6].Value) sets after, $($g[7].Value) uploaded"
	pg_check ($g[2].Value -eq 4 -and $g[4].Value -eq 6) '4 video and 2 audio objects named, 6 encode sessions before sharing'
	pg_check ($g[5].Value -eq 4 -and $g[6].Value -eq 4) '4 shared sets: the override codec split the 720p30 rendition, the 360p30 rendition stayed one'
	pg_check ($g[7].Value -eq 2) '2 objects uploaded on an encode that already existed - the shared 360p30 rendition on both cards'
}

$frames = [regex]::Matches($text, 'Total frames output: (\d+)')
pg_check ($frames.Count -ge 2) "both connections reported a frame count ($($frames.Count) lines)"
$zero = @($frames | Where-Object { [int]$_.Groups[1].Value -eq 0 }).Count
pg_check ($zero -eq 0) "no connection delivered zero frames ($zero of $($frames.Count))"
$live = ([regex]::Matches($text, 'is live \(\d+ of \d+ enabled destinations up\)')).Count
pg_check ($live -ge 2) "both cards reached 'is live' ($live)"

# A codec the box cannot open shows up as the app's own refusal - print it, so a red here reads as the
# fixture's encoder choice and not as the override rule.
foreach ($l in [regex]::Matches($text, '[^\r\n]*obs_x265[^\r\n]*(refus|unavailable|not found|failed)[^\r\n]*')) { pg_say "  note  the app said about obs_x265: $($l.Value)" }

foreach ($line in (pg_ingest_reject_lines $session)) { pg_say "  note  ingest refused: $line" }
pg_ingest_stop $session
pg_verdict $caseName
exit $global:PGCODE


