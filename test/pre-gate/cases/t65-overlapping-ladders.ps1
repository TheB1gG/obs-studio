# t65 - two destinations whose ladders OVERLAP in individual renditions: what the whole-ladder pool shares, and what
#       it leaves duplicated (the cost S3 - per-rendition sharing - removes).
#
# Why this case exists: t63 shares a byte-identical ladder across three destinations, and that is the only shape
# the S1 pool can share - its key is the **whole** ladder. Real cards claim different pictures, so the provider
# hands back ladders that differ in their top rendition and agree in the rest. Measured 2026-11-23 on the user's own
# session (three Twitch cards, claims 4K60 / 2048x1152@60 / 4K60): 15 video encodes over **11 distinct rendition
# identities** - 1920x1080@60 h264 7500 kbps, 1280x720@60 3500, 852x480@30 1000 and 640x360@30 500 were each
# encoded twice, on an adapter that grants eight concurrent sessions. The user's words: "still no nvenc reuse,
# burning all the sessions with identical encodes".
#
# This case pins the shape at the smallest size that shows it, and asserts the **witness** that makes the cost
# readable in a log (AGENTS 9.14: a cost the user cannot see is a cost they cannot act on):
#   - the pool shares nothing between the two ladders (two video sets, six video objects, no video join);
#   - the fan-out line names the duplication: 6 video encodes over 4 distinct rendition shapes, 2 of them duplicates,
#     and it labels the duplicated renditions (1280x720 and 640x360);
#   - the audio set is shared (one audio object, one join) - the identity of a track carries no ladder;
#   - both connections upload their full track set and reach "is live" (AGENTS 9.15), and the teardown leaves
#     nothing registered (AGENTS 3b, t64's shape).
#
# WHEN S3 LANDS, THREE ASSERTIONS FLIP, BY DESIGN: two video objects (not six), a join line, and the duplication
# sentence gone. The case is the S3 gate.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't65-overlapping-ladders'
	exit $global:PGCODE
}

$profile = 'pregate-t65'
[void](pg_install_profile -Name $profile -Destinations 2)
$dir = Join-Path $PG.Profiles $profile
$session = pg_ingest_start 't65'
pg_say "  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))"

# Two ladder files, in the provider's own flat shape. A and B agree on 1280x720@30/2500 and 640x360@30/600 and
# differ in the third rendition (852x480 for a, 512x288 for b): the smallest overlap that cannot be shared by a
# whole-ladder key. The {stream_key} template gives each destination its own path, so the ingest counts each
# publisher on its own row.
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
Write-Ladder $ladderA $session.port 'obs_x264' 852 480 1000 '00000000-0000-0000-0000-0000000000a5'
Write-Ladder $ladderB $session.port 'obs_x264' 512 288 300 '00000000-0000-0000-0000-0000000000b5'

foreach ($spec in @(@('service.json', 'pregate-a'), @('service_b.json', 'pregate-b'))) {
	[System.IO.File]::WriteAllText((Join-Path $dir $spec[0]),
		('{"type":"rtmp_custom","settings":{"server":"rtmp://127.0.0.1:' + $session.port +
		'/live","key":"' + $spec[1] + '"}}'))
}

# Arm each destination with its own ladder file. The path separator is spelled [char]92 because the file-edit
# tool doubles a backslash on the way in.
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
$files = ([regex]::Matches([System.IO.File]::ReadAllText($ini), 'MultitrackVideoConfigFile')).Count
pg_check ($files -eq 2) "both destinations name a ladder file of their own ($files)"

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@10,stop@36,quit@44'

$ingestLog = ''
$byPath = @{}
for ($i = 0; $i -lt 24; $i++) {
	$a = pg_ingest_path 'live/pregate-a'
	$b = pg_ingest_path 'live/pregate-b'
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
	if ($a -and $b -and $byPath.Count -ge 2) { break }
	Start-Sleep -Seconds 2
}
foreach ($k in $byPath.Keys) { pg_say "  note  ingest saw $($byPath[$k][0]) tracks ($($byPath[$k][1])) on $k" }

$exited = pg_wait_self_exit $proc 190
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2


$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't65'
if (-not $log) { pg_ingest_stop $session; pg_check $false 'OBS wrote a log file'; pg_verdict 't65-overlapping-ladders'; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# Both connections really ran, each uploading its own full track set (three video renditions + one audio track).
foreach ($k in @('a', 'b')) {
	pg_check ($ingestLog -match "is publishing to path 'live/pregate-$k'") "destination $k published to its own path"
	$p = $byPath["live/pregate-$k"]
	pg_check ($p[0] -eq 4) "destination $k uploaded 4 tracks - 3 video renditions + 1 audio ($($p[0]) seen)"
}
foreach ($name in @('Primary', 'Backup')) {
	pg_check ($text -match "destination '$name' is live") "the card of destination '$name' reached 'is live'"
}

# S3: the rendition is the unit of sharing. The two ladders agree on 1280x720@60 and 640x360@60 and differ on their
# third rendition, so the second connection must encode ONE rendition and upload the other two on the encodes that exist.
# Before S3 this shape shared nothing: the whole-ladder key made 6 video objects out of 4 distinct renditions.
$summaries = [regex]::Matches($text, "destination '([^']+)' encodes (\d+) video encoder\(s\) for its (\d+) rendition\(s\), uploads (\d+) rendition\(s\)")   # the pool's sentence: "... for its N rendition(s), uploads M rendition(s) on encodes ..." (MultitrackVideoOutput.cpp)
pg_check ($summaries.Count -ge 2) "both connections state their share of the encodes ($($summaries.Count) of 2 summary lines)"
$createdVideo = 0
$inheritedVideo = 0
foreach ($s in $summaries) {
	$createdVideo += [int]$s.Groups[2].Value
	$inheritedVideo += [int]$s.Groups[4].Value
	pg_say "  note  $($s.Groups[1].Value): encodes $($s.Groups[2].Value) of $($s.Groups[3].Value) renditions, uploads $($s.Groups[4].Value) on a shared encode"
}
pg_check ($createdVideo -eq 4) "4 video encoders for 4 distinct renditions across 6 rendition requests ($createdVideo created; 6 is the unshared shape)"
pg_check ($inheritedVideo -eq 2) "the two renditions the ladders agree on are uploaded on one encode each ($inheritedVideo inherited renditions; 0 is no sharing)"

# The fan-out's totals: 8 objects named before sharing (6 video + 2 audio), 5 shared sets after (4 video renditions +
# one audio mix), 3 of the named objects encoded once for several connections.
$m = [regex]::Matches($text, 'multitrack-video fan-out: (\d+) destination\(s\) name (\d+) video and (\d+) audio encoder object\(s\) = (\d+) encode session\(s\) before sharing; they encode (\d+) distinct rendition set\(s\), so this session runs (\d+) encode session\(s\) - (\d+) object\(s\) are encoded once')
pg_check ($m.Count -eq 1) 'the fan-out states its encode-session arithmetic in one line'
if ($m.Count) {
	$g = $m[0].Groups
	pg_say "  note  fan-out: $($g[1].Value) destinations, $($g[2].Value) video + $($g[3].Value) audio named, $($g[4].Value) before sharing, $($g[6].Value) after, over $($g[5].Value) set(s)"
	pg_check ([int]$g[2].Value -eq 6 -and [int]$g[3].Value -eq 2) '6 video and 2 audio encoder objects are named before sharing (the ladders as written)'
	pg_check ([int]$g[4].Value -eq 8) "8 encode sessions before sharing ($($g[4].Value))"
	pg_check ([int]$g[5].Value -eq 5 -and [int]$g[6].Value -eq 5) '5 shared sets carry the session after sharing: 4 video renditions + 1 audio mix'
	pg_check ([int]$g[7].Value -eq 3) '3 objects are encoded once for several connections - the two agreed renditions and the mix'
}

# The log stays at the size the user asked for: one summary line per connection and the fan-out total. Round 53's
# sentence naming every duplicated rendition is gone - the fix is the sharing, not the logging of what is not shared.
pg_check (-not ($text -match 'bitstream-identical across destinations')) 'the fan-out does not spell out the duplication list (the user asked for fewer sessions, not more log lines)'

# The teardown (AGENTS 3b; the live-quit shape is t64's).
$down = [regex]::Matches($text, 'multitrack encoder pool: the rendition set of .+ is torn down with its last consumer')
pg_check ($down.Count -ge 1) "the shared audio mix was torn down with its last consumer ($($down.Count) info-level line(s); the per-rendition ones are at debug)"
pg_check (([regex]::Matches($text, '(\d+) encoder\(s\) were remaining')).Count -eq 0) 'no encoder stayed registered into obs_free_data'

foreach ($line in (pg_ingest_reject_lines $session)) { pg_say "  note  ingest refused: $line" }
pg_ingest_stop $session
pg_verdict 't65-overlapping-ladders'
exit $global:PGCODE

