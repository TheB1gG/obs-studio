# t67 - a ladder destination **stopped and restarted inside a live session** keeps its ladder (J1).
#
# Why this case exists. t65 shares renditions across destinations that all start with the fan-out, and round 39 gated
# the destination that is ADDED to a session already up. The shape in between was unmeasured until 2026-11-24: a
# destination that was multitrack in this session, whose connection the user stops, and who then restarts it.
# `StopDestination` stops that destination's session and clears `multitrackActive`, while `multitrackPrepared`
# (the provider was asked) stays set - and `StartDestination` re-asked only on `!multitrackPrepared`, while
# `StartDestinationOutput` serves a session only on `multitrackActive && multitrackSession`. The restart therefore
# fell through to the plain branch: the ingest answered **2 tracks** (the profile's encoder and one audio mix)
# where the same destination had uploaded 4 minutes earlier, and the plain branch's own sentence - "this session's
# prepare phase never asked its ladder" - blamed the prepare phase for a ladder it had in fact asked for.
#
# The fix answers the restart from the ladder document the session already fetched, kept in the destination's
# runtime entry for the life of the session and dropped by the session's end and by an Apply of a card that is not
# uploading. So the provider is asked **once per session** (round 39's rule survives, and with it t24's "restart
# applies": an edited card clears the cache and re-asks), and the restarted connection uploads on the renditions the
# other destination encodes - the join of plan LATE-DESTINATION-JOIN, onto their keyframe grid.
#
# What the case pins: the same destination multitrack **twice** (4 tracks on its path both times, its sharing
# summary printed both times), exactly one ladder ask per destination, the rebuild sentence naming the document,
# no plain connection for a destination that carries a ladder, the running destination's `is live` through it all,
# and a teardown that leaves nothing registered (AGENTS 3b) with no `Missing keyframe` noise (AGENTS 9.16).
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't67-restart-keeps-ladder'
	exit $global:PGCODE
}

$profile = 'pregate-t67'
[void](pg_install_profile -Name $profile -Destinations 2)
$dir = Join-Path $PG.Profiles $profile
$session = pg_ingest_start 't67'
pg_say "  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))"

# t65's overlapping-ladder shape: a and b agree on 1280x720@30 and 640x360@30 and differ in the third rendition, so the
# second connection uploads two renditions on the encodes that exist and encodes one of its own.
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
Write-Ladder $ladderA $session.port 852 480 1000 '00000000-0000-0000-0000-0000000000c7'
Write-Ladder $ladderB $session.port 512 288 300 '00000000-0000-0000-0000-0000000000d7'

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
# Both up at 10 s; 'b' stopped at 16 s (the session stays up on 'a'); 'b' restarted at 30 s - the join onto the
# encodes 'a' has been producing for 20 s. The stop-then-quit teardown is t64's shape, kept out of this case.
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@10,stop-dest:b@16,restart-dest:b@30,stop@46,quit@54'

# The wire is the witness (AGENTS 9.14): the ingest counts tracks per path, and a plain connection answers 2.
$ingestLog = ''
for ($i = 0; $i -lt 26; $i++) {
	try {
		$fs = [System.IO.File]::Open($session.log, 'Open', 'Read', 'ReadWrite')
		$sr = New-Object System.IO.StreamReader($fs)
		$ingestLog = $sr.ReadToEnd()
		$sr.Dispose()
		$fs.Dispose()
	} catch { pg_say "  note  the ingest log could not be read: $($_.Exception.Message)" }
	$pubs = ([regex]::Matches($ingestLog, "is publishing to path 'live/pregate-b'")).Count
	$four = ([regex]::Matches($ingestLog, '\[path live/pregate-b\] stream is available and online, 4 tracks')).Count
	if ($pubs -ge 2 -and $four -ge 2) { break }
	Start-Sleep -Seconds 2
}
foreach ($m in [regex]::Matches($ingestLog, '\[path (\S+)\] stream is available and online, (\d+) tracks \(([^)]*)\)')) {
	pg_say "  note  ingest: $($m.Groups[1].Value) online with $($m.Groups[2].Value) tracks ($($m.Groups[3].Value))"
}

$exited = pg_wait_self_exit $proc 200
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2
# --- assertions
$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't67'
if (-not $log) { pg_ingest_stop $session; pg_check $false 'OBS wrote a log file'; pg_verdict 't67-restart-keeps-ladder'; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# 1. The wire: 'b' multitrack **twice**. The plain shape (2 tracks) is the defect this case exists for.
$bPubs = ([regex]::Matches($ingestLog, "is publishing to path 'live/pregate-b'")).Count
$bFour = ([regex]::Matches($ingestLog, '\[path live/pregate-b\] stream is available and online, 4 tracks')).Count
$bTwo = ([regex]::Matches($ingestLog, '\[path live/pregate-b\] stream is available and online, 2 tracks')).Count
pg_check ($bPubs -ge 2) "destination b published twice - the start and the restart ($bPubs publish line(s))"
pg_check ($bFour -ge 2) "both of b's connections carried the full ladder: 3 video renditions + 1 audio ($bFour at 4 tracks)"
pg_check ($bTwo -eq 0) "no connection of b came back plain (2 tracks is J1's signature, seen $bTwo time(s))"
$aFour = ([regex]::Matches($ingestLog, '\[path live/pregate-a\] stream is available and online, 4 tracks')).Count
pg_check ($aFour -ge 1) "destination a uploaded 4 tracks throughout ($aFour)"

# 2. The restart: it names the document it rebuilt from, asks no provider, and shares like the start did.
$rebuilt = [regex]::Matches($text, 'its connection is restarted inside the session, so it is rebuilt from the ladder document')
pg_check ($rebuilt.Count -eq 1) "the restart names the session's own ladder document as its answer ($($rebuilt.Count) line(s))"
$fetched = [regex]::Matches($text, 'its ladder is fetched now')
pg_check ($fetched.Count -eq 0) "the restart asked no provider - the session's document answered it ($($fetched.Count) fetch line(s))"
$kept = [regex]::Matches($text, 'its ladder document is kept for this session \((\d+) bytes\)')
pg_check ($kept.Count -ge 2) "both destinations' ladder documents were captured for the session ($($kept.Count) line(s))"
foreach ($m in $kept) { pg_say "  note  kept document: $($m.Groups[1].Value) bytes" }
$plain = [regex]::Matches($text, "destination 'Backup': a plain connection")
pg_check ($plain.Count -eq 0) "Backup was never published plainly ($($plain.Count) line(s))"
$summaries = [regex]::Matches($text, "destination 'Backup' encodes (\d+) video encoder\(s\) for its (\d+) rendition\(s\), uploads (\d+) rendition\(s\)")   # the pool's sentence: "... for its N rendition(s), uploads M rendition(s) on encodes ..." (MultitrackVideoOutput.cpp)
pg_check ($summaries.Count -eq 2) "Backup stated its share of the encodes twice - the start and the restart ($($summaries.Count))"
foreach ($s in $summaries) {
	pg_say "  note  Backup: encodes $($s.Groups[1].Value) of $($s.Groups[2].Value) renditions, uploads $($s.Groups[3].Value)"
	pg_check ($s.Groups[1].Value -eq '1' -and $s.Groups[3].Value -eq '2') "Backup encoded 1 rendition and uploaded the 2 the ladders agree on"
}
$bLive = ([regex]::Matches($text, "destination 'Backup' is live")).Count
pg_check ($bLive -ge 2) "Backup reached 'is live' on both connections ($bLive; the UI state machine of AGENTS 9.15)"
pg_check (([regex]::Matches($text, "destination 'Primary' is live")).Count -ge 1) "the destination that kept uploading stayed 'is live' through the join"
$joinAudio = [regex]::Matches($text, "destination 'Backup' joins the rendition set of 'audio:")
pg_check ($joinAudio.Count -ge 2) "the shared audio mix was joined on both of Backup's connections ($($joinAudio.Count))"

# 3. The join leaves no alignment noise and nothing registered (AGENTS 9.16, 3b).
pg_check (([regex]::Matches($text, 'Missing keyframe')).Count -eq 0) 'no keyframe-alignment warning - a shared member is excluded from the joiner view'
pg_check (([regex]::Matches($text, '(\d+) encoder\(s\) were remaining')).Count -eq 0) 'no encoder stayed registered into obs_free_data'

foreach ($line in (pg_ingest_reject_lines $session)) { pg_say "  note  ingest refused: $line" }
pg_ingest_stop $session
pg_verdict 't67-restart-keeps-ladder'
exit $global:PGCODE


