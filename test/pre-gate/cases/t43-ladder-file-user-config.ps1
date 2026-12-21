# t43 - a destination whose ladder comes from a **file** and one whose ladder comes from the **profile's own
# document** drive real multitrack sessions with no request and no provider. The fixture profile's services are
# rtmp_custom and carry no configuration URL, so PrepareStreaming takes its custom_config_only branch
# (MultitrackVideoOutput.cpp) for both and never sends a POST. It pins down:
#   - the file is what runs: "Using custom go live config" is in the log and "go live: request" is not (the
#     single info line a real provider round trip prints - the request/response bodies it used to print are on
#     DEBUG now, so this is the line that means "a request left the app");
#   - the ladder document - the key the Stream tab's retired expert JSON box used to own, [Stream-<id>] with
#     the [Stream1] inheritance behind it - arms a session on its own presence, and the engine names it. This
#     is the regression pin: the round that retired the box also deleted the reader, and a destination with a
#     hand-typed endpoint (no provider address) and no ladder file was left streaming plain RTMP with its
#     ladder sitting in the profile;
#   - a config the user supplies is used exactly as written. The auto-mode bound - the policy that keeps the
#     provider's lookahead on the top rendition only, because lookahead on four of five renditions overran the nvenc
#     bitstream ring and self-stopped a live session at 0 frames (measured 2026-11-19, nvenc.c:1409-1446) -
#     must NOT fire here: renditions 2 and 3 of the file ladder carry the lookahead pair precisely to prove that;
#   - both sessions deliver frames (a self-stop reports "Total frames output: 0") and release every encoder they
#     created: pg_check_shutdown fails on any "were remaining" line (AGENTS section 3b);
#   - the loader sweeps the retired expert-JSON checkbox key (MultitrackVideoConfigOverrideEnabled) out of
#     [Stream1] and every [Stream-<id>], **keeps** the Go-Live tick key (EnableMultitrackVideo - it is read
#     again: multitrackEnabled gates the provider request per destination, AGENTS 3e), and leaves the ladder
#     document alone (AGENTS 9.5: a retired switch goes, a value that is read stays; AGENTS 9.11: a retired
#     widget must not retire the value its replacement does not produce).
# The rows are x264 so the case runs on a machine with no NVENC. The fixture profile's canvas is 1280x720@30,
# so no row asks for an upscale and no frame-rate divisor is involved.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't43-ladder-file-user-config'
	exit $global:PGCODE
}

$profile = 'pregate-t43'
[void](pg_install_profile -Name $profile -Destinations 2)
$dir = Join-Path $PG.Profiles $profile
$session = pg_ingest_start 't43'
pg_say ("  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort)" +
	$(if ($session.apiMoved) { ', moved off the yml''s port - it was served by someone else' } else { '' }) +
	"), log $($session.log)")

# The ladder in the provider's own shape (schema 2025-01-25: flat rows, settings handed to the encoder
# verbatim, ingest endpoints carrying the url template the session dials).
$ladder = Join-Path $dir 'ladder.json'
$ladderText = @'
{
  "audio_configurations": { "live": [ { "channels": 2, "codec": "aac", "settings": { "bitrate": 160 }, "track_id": 0 } ], "vod": [] },
  "encoder_configurations": [
    { "type": "obs_x264", "width": 1280, "height": 720, "framerate": { "numerator": 30, "denominator": 1 },
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": 4500, "keyint_sec": 2, "rate_control": "CBR" } },
    { "type": "obs_x264", "width": 852, "height": 480, "framerate": { "numerator": 30, "denominator": 1 },
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": 1000, "keyint_sec": 2, "rate_control": "CBR", "lookahead": true, "opts": "lookaheadDepth=2" } },
    { "type": "obs_x264", "width": 640, "height": 360, "framerate": { "numerator": 30, "denominator": 1 },
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": 500, "keyint_sec": 2, "rate_control": "CBR", "lookahead": true, "opts": "lookaheadDepth=2" } }
  ],
  "ingest_endpoints": [
    { "protocol": "RTMP", "url_template": "rtmp://127.0.0.1:{{PORT}}/live/{stream_key}" }
  ],
  "meta": { "config_id": "00000000-0000-0000-0000-000000000043", "required_encode_resource_estimate_percent": 15,
            "schema_version": "2025-01-25", "service": "pregate" }
}
'@
[System.IO.File]::WriteAllText($ladder, $ladderText.Replace('{{PORT}}', "$($session.port)"))

# Arm it: the destination's ladder is its file, and the ladder is the switch. The Go-Live tick
# (EnableMultitrackVideo) is a live key again - multitrackEnabled reads it per destination and it gates the
# provider request (AGENTS 3e) - so the fixture writes it **on**, in the destination's own section and in
# [Stream1]. The case then pins three things: a ticked card with a ladder file arms a session (the request has
# nothing to ask, the file is the ladder), the engine says so in the log, and the loader leaves the live key
# alone while it sweeps the checkbox key that has no reader. A path separator is spelled [char]92 here
# because the file-edit tool doubles a backslash on the way
# in, and a mangled -replace pattern is a fixture that writes the wrong path.
$ini = Join-Path $dir 'basic.ini'
$cur = [System.IO.File]::ReadAllText($ini)
$anchor = "[Stream-a]`nName=Primary`nEnabled=true`nFollowsProfileService=true"
pg_check $cur.Contains($anchor) 'the installed profile carries the destination-a section this case arms'
$stream1 = "[Stream1]"
pg_check $cur.Contains($stream1) 'the installed profile carries the [Stream1] block this case arms'
$armed = $cur.Replace($anchor, $anchor + "`nEnableMultitrackVideo=true" +
	"`nMultitrackVideoConfigFile=" + $ladder.Replace([char]92, '/')).Replace(
	$stream1, $stream1 + "`nEnableMultitrackVideo=true")
[System.IO.File]::WriteAllText($ini, $armed)
$written = [System.IO.File]::ReadAllText($ini)
pg_check ($written -match 'MultitrackVideoConfigFile') 'the destination names its ladder file'
$dead = ([regex]::Matches($written, 'EnableMultitrackVideo')).Count
pg_check ($dead -eq 2) "the fixture carries the tick key twice, in the section and in [Stream1] (it has $dead)"

# Destination b carries the same kind of ladder in the other transport: the profile's own document, the key
# the Stream tab's expert JSON box used to own. For a destination with a hand-typed endpoint - service_b.json,
# no provider address - this is its ONLY ladder, and it is the regression this case pins: the round that
# retired the box deleted the reader with it, and the profile kept streaming plain RTMP with a full ladder
# sitting in it. Written on one line, because the config file is line-based; the box's checkbox key
# (MultitrackVideoConfigOverrideEnabled) goes in as well - it has no widget and no reader left, so the loader
# has to sweep it, and the case proves the sweep reaches a per-destination section and not just [Stream1].
$docB = '{"audio_configurations":{"live":[{"channels":2,"codec":"aac","settings":{"bitrate":128},"track_id":0}],"vod":[]},"encoder_configurations":[{"type":"obs_x264","width":1280,"height":720,"framerate":{"numerator":30,"denominator":1},"canvas_index":0,"bitrate_interpolation_points":[],"settings":{"bitrate":3000,"keyint_sec":2,"rate_control":"CBR"}},{"type":"obs_x264","width":640,"height":360,"framerate":{"numerator":30,"denominator":1},"canvas_index":0,"bitrate_interpolation_points":[],"settings":{"bitrate":900,"keyint_sec":2,"rate_control":"CBR"}}],"ingest_endpoints":[{"protocol":"RTMP","url_template":"rtmp://127.0.0.1:{{PORT}}/live/{stream_key}"}],"meta":{"config_id":"00000000-0000-0000-0000-000000000434","required_encode_resource_estimate_percent":5,"schema_version":"2025-01-25","service":"pregate"}}'
$bAnchor = "[Stream-b]`nName=Backup`nEnabled=true`nOwnService=true"
$curB = [System.IO.File]::ReadAllText($ini)
pg_check $curB.Contains($bAnchor) 'the installed profile carries the destination-b section this case arms'
$withB = $curB.Replace($bAnchor, ($bAnchor + "`nEnableMultitrackVideo=true" +
	"`nMultitrackVideoConfigOverrideEnabled=true" +
	"`nMultitrackVideoConfigOverride=" + $docB.Replace('{{PORT}}', "$($session.port)")))
[System.IO.File]::WriteAllText($ini, $withB)
$armedB = [System.IO.File]::ReadAllText($ini)
pg_check ($armedB -match 'MultitrackVideoConfigOverrideEnabled') 'the fixture carries the box''s retired checkbox key'
pg_check (([regex]::Matches($armedB, 'MultitrackVideoConfigOverride')).Count -ge 1) 'destination b carries its ladder document'
pg_check (([regex]::Matches($armedB, 'EnableMultitrackVideo')).Count -eq 3) 'the tick key now sits in three places'

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@8,stop@30,quit@38'

# The wire is the witness here: the ingest's own report of the publish names the track count, and the API path
# row appears when the client sets the path up while the log line lands a second later and reaches the
# redirected file behind the writer's buffer - so both are polled in one loop while the session is up
# (start@8, stop@30). This case used to state that "the multitrack path never writes the fan-out's is live
# line" as a property of the path. It was not a property: it was the primary connection's signals sitting on an
# output that shape never starts (AGENTS 9.15). b's line was always there, which is what made the primary's
# absence read as the shape of the code; t57-multitrack-primary-live gates the UI marker now.
$ingestLog = ''
$readError = ''
$row = $null
$rowB = $null
for ($i = 0; $i -lt 25; $i++) {
	$row = pg_ingest_path 'live/pregate-a'
	$rowB = pg_ingest_path 'live/pregate-b'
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
	if (($ingestLog -match "is publishing to path 'live/pregate-a'") -and
	    ($ingestLog -match "is publishing to path 'live/pregate-b'")) { break }
	Start-Sleep -Seconds 2
}
if ($readError) { pg_say "  note  the ingest log could not be read: $readError" }
pg_check ($null -ne $row) 'the ingest has the path the multitrack session publishes to (live/pregate-a)'
# The ingest parsed each multitrack stream and counted its tracks: for the file ladder, three video renditions
# plus audio (4); for the document, two renditions plus audio (3). Each "stream is available and online, N
# tracks" line names its path in the prefix ([path live/pregate-a]), which is the only safe binding: the
# counts arrive in publisher order, so a global first-match regex answers whichever session got there first
# (measured 2026-11-21: it named b's 3 tracks and the a-only assertion failed on a run where both were up).
$byPath = @{}
foreach ($m in [regex]::Matches($ingestLog, '\[path (\S+)\] stream is available and online, (\d+) tracks \(([^)]*)\)')) {
	$byPath[$m.Groups[1].Value] = @([int]$m.Groups[2].Value, $m.Groups[3].Value)
}
foreach ($k in $byPath.Keys) { pg_say "  note  ingest saw $($byPath[$k][0]) tracks ($($byPath[$k][1])) on $k" }
$a = $byPath['live/pregate-a']
pg_check ($null -ne $a) 'the ingest logged the file ladder''s publish on live/pregate-a'
pg_check ($a[0] -eq 4) "the file ladder's three renditions plus audio are on the wire (the ingest saw $(if($a){$a[0]}else{'nothing'}) tracks: $(if($a){$a[1]}))"

# Destination b's ladder is the profile's own document, and the proof is on the wire: its own path, with the
# document's two video renditions plus audio - the shape the document names, not anything the code derives.
pg_check ($null -ne $rowB) "the ingest has destination b's path (live/pregate-b), armed by its ladder document"
$b = $byPath['live/pregate-b']
pg_check ($null -ne $b) 'the ingest logged the document ladder''s publish on live/pregate-b'
pg_check ($b[0] -eq 3) "the document's two renditions plus audio are on the wire (the ingest saw $(if($b){$b[0]}else{'nothing'}) tracks: $(if($b){$b[1]}))"

$exited = pg_wait_self_exit $proc 150
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't43'
if (-not $log) { pg_ingest_stop $session; pg_check $false 'OBS wrote a log file'; pg_verdict 't43-ladder-file-user-config'; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# The profile-load sweep: the retired expert-JSON checkbox key is gone from every section it was written in,
# the ladder document that box used to switch on is read by the engine so it stays, and the Go-Live tick is
# **kept** - [Stream-<id>] EnableMultitrackVideo is read again (multitrackEnabled gates the provider request
# per destination, AGENTS 3e), so a sweep that ate it would silently turn a card's unticked box back on at the
# next launch (AGENTS 9.11: a retired widget must not retire the value its replacement does not produce). The
# file is read after the run because the loader saves the profile only when something changed - and the sweep
# is that change.
$swept = [System.IO.File]::ReadAllText($ini)
$liveAfter = ([regex]::Matches($swept, 'EnableMultitrackVideo')).Count
pg_check ($liveAfter -eq 3) "the live Go-Live tick is left in all three places it was written ($liveAfter of 3; 0 is the sweep that ate a setting the user can still reach)"
# The expert JSON box's own checkbox key has no widget and no reader, so it is swept with the box
# (AGENTS 9.5). The document it used to switch on is read by the engine, so it stays: a sweep that ate it
# would eat the user's ladder, which is exactly the bug this round fixes.
$boxKey = ([regex]::Matches($swept, 'MultitrackVideoConfigOverrideEnabled')).Count
pg_check ($boxKey -eq 0) "the retired expert-JSON checkbox key is swept from the destination section ($boxKey left)"
$docAfter = ([regex]::Matches($swept, 'MultitrackVideoConfigOverride=')).Count
pg_check ($docAfter -eq 1) "destination b's ladder document survived the sweep ($docAfter left - 1 is the ladder, 0 is the bug)"


pg_check ($text -match 'Using custom go live config') 'the session ran the ladder file'
pg_check ($text -notmatch 'go live: request') 'no request was sent: a destination with no configuration URL and a ladder file is served offline (the one line a real request prints)'
pg_check ($text -notmatch 'bounded the provider ladder') 'the user-supplied ladder was used as written: the bound is a provider-ladder policy, never a user-config policy'
pg_check ($text -match 'multitrack-video session is prepared') 'the session prepared'

# The ladder is the switch: the engine names every destination that owns a session and what its ladder is. The
# tick is written on in this fixture, so it gates nothing and asks for nothing - the file is the ladder, and
# that is what the line has to name (AGENTS 3e: the tick gates the request, never a track).
pg_check $text.Contains('a multitrack-video session, ladder file') 'the engine armed the file destination from its ladder, with the tick on'
# The document arms a session too, and the engine names it as the source: a run that reads the ladder from
# the profile must say so, because the same key was, one round ago, the profile's dead weight.
pg_check $text.Contains("a multitrack-video session, ladder the profile's own document") 'the engine armed the document destination by naming the document as its ladder'
pg_check ($text -match "streaming destination 'Backup': the multitrack ladder is the profile's own document") 'the session names the document and its size, so the source of the encoder set is not a guess'
pg_check ($text -notmatch "streaming destination 'Primary': the multitrack ladder is the profile's own document") 'the file destination keeps its file: the document is the second source, never the first'
pg_check (([regex]::Matches($text, 'multitrack-video session is prepared')).Count -ge 2) 'both destinations prepared their sessions'

$m = [regex]::Matches($text, 'Total frames output: (\d+)')
pg_check ($m.Count -ge 2) "both multitrack outputs reported a frame count ($($m.Count))"
$frames = 0
if ($m.Count) { $frames = [int]$m[0].Groups[1].Value }
$zero = @($m | Where-Object { [int]$_.Groups[1].Value -eq 0 }).Count
pg_check ($frames -gt 0 -and $zero -eq 0) "every session delivered frames (first count: $frames, zero-frame outputs: $zero; the ring overflow self-stops at 0)"

# S3: the two ladder sources share their renditions - the file's three and the document's two agree on two of them -
# so **3** encoder objects carry the auto-mode NV12 default for **5** rendition slots. The wire proof of the slots is
# the track counts above (4 tracks on the file's path, 3 on the document's); this is the proof of the objects.
# 5 objects would be the unshared shape; 0 would be nothing built.
$pin = ([regex]::Matches($text, 'color format set to NV12')).Count
pg_check ($pin -eq 3) "the 3 distinct renditions of the two ladders got the auto-mode NV12 default ($pin encoder objects built for 5 rendition slots; 5 is the unshared shape, 0 is nothing built)"
# The pool's own sentence (MultitrackVideoOutput.cpp's "encodes %zu video encoder(s) for its %zu rendition(s), "
# "uploads %zu rendition(s) on encodes a connection before it made, ..."): the codec-substitution work grew the
# clause after "uploads", so a regex anchored on the old " and uploads " form reads zero shares and the case
# then reports "0 built, 0 uploaded" over a session that shared correctly (AGENTS 8 rule 2: a check on a
# channel the producer does not answer on measures nothing).
$shares = [regex]::Matches($text, "destination '([^']+)' encodes (\d+) video encoder\(s\) for its (\d+) rendition\(s\), uploads (\d+) rendition\(s\)")
foreach ($s in $shares) { pg_say "  note  $($s.Groups[1].Value): encodes $($s.Groups[2].Value) of $($s.Groups[3].Value) renditions, uploads $($s.Groups[4].Value) on a shared encode" }
pg_check ($shares.Count -ge 2) 'both ladder sources state their share of the encodes'
$createdVideo = 0
$inheritedVideo = 0
foreach ($s in $shares) { $createdVideo += [int]$s.Groups[2].Value; $inheritedVideo += [int]$s.Groups[4].Value }
pg_check ($createdVideo -eq 3 -and $inheritedVideo -eq 2) "3 encoder objects encode the 5 renditions of both ladders ($createdVideo built, $inheritedVideo uploaded on them)"
if ($text -match '\[obs-nvenc') {
	pg_check ($text -notmatch 'format:\s+P010') 'no nvenc encoder of the session resolved to P010'
} else {
	pg_say '  note  no nvenc encoder in this run (the ladder is x264): the resolved-format dump is not checked'
}

pg_check ($text -match 'Connection to rtmp://127\.0\.0\.1:\d+/live \([^)]*\) successful') 'the multitrack output connected to the local ingest'

foreach ($line in (pg_ingest_reject_lines $session)) { pg_say "  note  ingest refused: $line" }
pg_ingest_stop $session
pg_verdict 't43-ladder-file-user-config'
exit $global:PGCODE
