# t48 - a destination that has a provider to ask DOES ask it: the profile's ladder document never outranks the
# GetClientConfiguration answer, and a document that is not a ladder arms nothing.
#
# PROBLEM (measured 2026-11-22, the user's twitch_test profile, non-portable run): a destination on the built-in
# Twitch service - which ships https://ingest.twitch.tv/api/v3/GetClientConfiguration - streamed as a plain RTMP
# connection: the encoder set was the profile's shared stream encoder and the stream key was the profile's own,
# not the key the provider hands back.
#
# ROOT CAUSE: two defects in one read. (a) The profile carried MultitrackVideoConfigOverride - the text the
# Stream tab's retired expert JSON box used to own - and PrepareMultitrackSession fed it to the session as
# custom_config whenever no ladder file was set, so the provider was never asked ("the multitrack ladder is the
# profile's own document (5631 bytes, no provider request)" in the same run that had logged the ladder ADDRESS).
# (b) The box stored its text WRAPPED ({"text":"<document>"}, written by SaveConfigText and read back by
# DeserializeConfigText = obs_data_get_string(data,"text")), and the reader re-added for the profile key read
# the raw value: the wrapper reached the provider-document parser, which found one member named "text" and no
# encoder_configurations at all. create_video_encoders() then threw ("MultitrackVideoOutput: Missing video
# encoder configurations"), the destination was refused, and the session went up plainly - the silent half of
# the bug, with no line saying that the key which published was the one in the profile.
#
# This case pins the fix on the wire:
#   - Primary: a provider address of its own AND a wrapper document with no encoder rows. The provider is asked
#     (its request carries this destination's key), the provider's ladder drives the encoders, "Using stream
#     key supplied by autoconfig" names the key exchange, and the ingest sees the publish under the PROVIDER's
#     key and never under the profile's. The deferral and the refusal of the document are log lines this case
#     asserts, so the session is readable from its log (AGENTS 9.11).
#   - Backup: no provider address, the wrapper shape with a full ladder. Unwrapped it is the ladder, and the
#     ingest sees the document's own track count - the AGENTS 9.11 feature, kept.
#   - Third: no provider address, a RAW (hand-written) full ladder: the unwrap must not break the shape the
#     gate fixtures and hand-edited profiles carry.
# The rows are x264, the fixture canvas is 1280x720@30, so no rendition upscales.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't48-ladder-document-yields'
	exit $global:PGCODE
}

# Ports the case binds for itself; a port someone else serves is theirs, never a kill (AGENTS 9.10).
$port = 0
foreach ($cand in 41980..41999) {
	if (pg_port_free $cand) { $port = $cand; break }
}
pg_check ($port -ne 0) 'a provider port can be bound (41980-41999 were all served by someone else)'
if ($port -eq 0) { pg_verdict 't48-ladder-document-yields'; exit $global:PGCODE }

$profile = 'pregate-t48'
[void](pg_install_profile -Name $profile -Destinations 4)
$dir = Join-Path $PG.Profiles $profile

# The keys, named before the ingest starts: the publish path IS the key, and the ingest lists its paths on
# purpose, so the case declares what it is about to publish to - including the key the provider hands back,
# which is the point of the run.
$autoKey = 'pregate-t48-autoconfig-key'
$profileKeyA = 'pregate-t48-profile-key-a'
$session = pg_ingest_start -Case 't48' -Paths @("live/$autoKey", 'live/pregate-t48-key-b', 'live/pregate-t48-key-c', 'live/pregate-t48-key-d')
pg_say "  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort), log $($session.log))"

# The provider's answer, in the success shape: flat rows, no top-level status (AGENTS 3e), and an ingest
# endpoint carrying the key the publish must use - the field the whole defect turns on, because the provider is
# who supplies it (endpoint.authentication, MultitrackVideoOutput.cpp).
$ladder = Join-Path $PG.Work 't48-ladder.json'
[System.IO.File]::WriteAllText($ladder, (@'
{
  "audio_configurations": { "live": [ { "channels": 2, "codec": "aac", "settings": { "bitrate": 128 }, "track_id": 0 } ], "vod": [] },
  "encoder_configurations": [
    { "type": "obs_x264", "width": 1280, "height": 720, "framerate": { "numerator": 30, "denominator": 1 },
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": 3000, "keyint_sec": 2, "rate_control": "CBR" } },
    { "type": "obs_x264", "width": 640, "height": 360, "framerate": { "numerator": 30, "denominator": 1 },
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": 900, "keyint_sec": 2, "rate_control": "CBR" } }
  ],
  "ingest_endpoints": [
    { "protocol": "RTMP", "url_template": "rtmp://127.0.0.1:{{INGEST}}/live/{stream_key}", "authentication": "{{AUTOKEY}}" }
  ],
  "meta": { "config_id": "00000000-0000-0000-0000-000000000448", "required_encode_resource_estimate_percent": 10,
            "schema_version": "2025-01-25", "service": "pregate" }
}
'@).Replace('{{INGEST}}', "$($session.port)").Replace('{{AUTOKEY}}', $autoKey))

# The provider the case owns: it answers the ladder and records the request bodies, which is how the key the
# destination claims gets scored (the stream key is PostData::authentication, AGENTS 3e/9.3).
$seen = Join-Path $PG.Work 't48-seen.txt'
Remove-Item $seen -Force -ErrorAction SilentlyContinue
$provLog = Join-Path $PG.Work 't48-provider.log'
$prov = Start-Process pwsh -ArgumentList '-NoProfile', '-File', 'test/pre-gate/lib/pregate-provider.ps1',
	'-Port', $port, '-Ladder', $ladder, '-Out', $seen -WindowStyle Hidden -PassThru `
	-RedirectStandardOutput $provLog -RedirectStandardError ($provLog + '.err')
$up = $false
foreach ($try in 1..30) {
	Start-Sleep -Milliseconds 400
	try {
		$r = Invoke-WebRequest -UseBasicParsing -Uri "http://127.0.0.1:$port/health" -TimeoutSec 2
		$b = if ($r.Content -is [byte[]]) { [System.Text.Encoding]::UTF8.GetString($r.Content) } else { [string]$r.Content }
		if ($r.StatusCode -eq 200 -and $b -eq 'ok') { $up = $true; break }
	} catch {}
}
pg_check $up "the provider is served on 127.0.0.1:$port (bound and started by this case)"
if (-not $up) {
	foreach ($l in (Get-Content $provLog, ($provLog + '.err') -Tail 6 -ErrorAction SilentlyContinue)) { pg_say "  provider: $l" }
	Stop-Process -Id $prov.Id -Force -ErrorAction SilentlyContinue
	pg_ingest_stop $session
	pg_verdict 't48-ladder-document-yields'
	exit $global:PGCODE
}

# Three destinations, three shapes of "where does the ladder come from", all on hand-typed endpoints so the
# provider in play is this case's own. a owns its service (that is what lets it carry a configuration URL of
# its own), b and c own theirs and carry no URL, so only a document can arm them.
$server = "rtmp://127.0.0.1:$($session.port)/live"
[System.IO.File]::WriteAllText((Join-Path $dir 'service_a.json'),
	("{`"type`":`"rtmp_custom`",`"settings`":{`"server`":`"$server`",`"key`":`"$profileKeyA`"," +
		"`"multitrack_video_configuration_url`":`"http://127.0.0.1:$port/ladder`"}}"))
[System.IO.File]::WriteAllText((Join-Path $dir 'service_b.json'),
	"{`"type`":`"rtmp_custom`",`"settings`":{`"server`":`"$server`",`"key`":`"pregate-t48-key-b`"}}")
[System.IO.File]::WriteAllText((Join-Path $dir 'service_c.json'),
	"{`"type`":`"rtmp_custom`",`"settings`":{`"server`":`"$server`",`"key`":`"pregate-t48-key-c`"}}")
# d - the destination whose card switched the GoLive API **off** while it carries both ladder sources: a
# provider address of its own and a two-rendition document. The tick is a real switch and not a visibility one, so
# this destination publishes on the key the card holds, with the encoders the card names (1 video + 1 audio),
# adds no request to the provider, and says so in the session log. The temporary key the provider hands back is
# the API's to give, so an off card must never publish on it (AGENTS 3e: the API and the tracks are separate
# things).
[System.IO.File]::WriteAllText((Join-Path $dir 'service_d.json'),
	("{`"type`":`"rtmp_custom`",`"settings`":{`"server`":`"$server`",`"key`":`"pregate-t48-key-d`"," +
		"`"multitrack_video_configuration_url`":`"http://127.0.0.1:$port/ladder-d`"}}"))

# The documents. The wrapper is built with ConvertTo-Json, because that is the shape the retired box's writer
# produced - {"text":"<json>"} with the inner quotes escaped - and hand-escaping it here is how a fixture ends
# up testing a shape no profile has ever carried.
$docNoRows = '{"meta":{"config_id":"00000000-0000-0000-0000-000000000a01","schema_version":"2025-01-25","service":"pregate"},"ingest_endpoints":[],"audio_configurations":{"live":[],"vod":[]}}'
$docTwoRenditions = '{"audio_configurations":{"live":[{"channels":2,"codec":"aac","settings":{"bitrate":128},"track_id":0}],"vod":[]},"encoder_configurations":[{"type":"obs_x264","width":1280,"height":720,"framerate":{"numerator":30,"denominator":1},"canvas_index":0,"bitrate_interpolation_points":[],"settings":{"bitrate":2500,"keyint_sec":2,"rate_control":"CBR"}},{"type":"obs_x264","width":640,"height":360,"framerate":{"numerator":30,"denominator":1},"canvas_index":0,"bitrate_interpolation_points":[],"settings":{"bitrate":700,"keyint_sec":2,"rate_control":"CBR"}}],"ingest_endpoints":[{"protocol":"RTMP","url_template":"rtmp://127.0.0.1:' +
	$session.port + '/live/{stream_key}"}],"meta":{"config_id":"00000000-0000-0000-0000-000000000a02","required_encode_resource_estimate_percent":5,"schema_version":"2025-01-25","service":"pregate"}}'
$docOneRendition = '{"audio_configurations":{"live":[{"channels":2,"codec":"aac","settings":{"bitrate":128},"track_id":0}],"vod":[]},"encoder_configurations":[{"type":"obs_x264","width":1280,"height":720,"framerate":{"numerator":30,"denominator":1},"canvas_index":0,"bitrate_interpolation_points":[],"settings":{"bitrate":1800,"keyint_sec":2,"rate_control":"CBR"}}],"ingest_endpoints":[{"protocol":"RTMP","url_template":"rtmp://127.0.0.1:' +
	$session.port + '/live/{stream_key}"}],"meta":{"config_id":"00000000-0000-0000-0000-000000000a03","required_encode_resource_estimate_percent":5,"schema_version":"2025-01-25","service":"pregate"}}'
$wrap = { param($inner) '{"text":' + ($inner | ConvertTo-Json -Compress) + '}' }

$ini = Join-Path $dir 'basic.ini'
$cur = [System.IO.File]::ReadAllText($ini)
$aAnchor = "[Stream-a]`nName=Primary`nEnabled=true`nFollowsProfileService=true"
pg_check $cur.Contains($aAnchor) 'the installed profile carries destination a, following the profile service'
# a owns its service: that is how it carries a provider address the profile service does not have.
$withA = $cur.Replace($aAnchor, ($aAnchor.Replace('FollowsProfileService=true', 'OwnService=true') +
	"`nMultitrackVideoConfigOverride=" + (& $wrap $docNoRows)))
$bAnchor = "[Stream-b]`nName=Backup`nEnabled=true`nOwnService=true"
pg_check $cur.Contains($bAnchor) 'the installed profile carries destination b'
$withB = $withA.Replace($bAnchor, ($bAnchor + "`nMultitrackVideoConfigOverride=" + (& $wrap $docTwoRenditions)))
$cAnchor = "[Stream-c]`nName=Third`nEnabled=true`nOwnService=true"
pg_check $cur.Contains($cAnchor) 'the installed profile carries destination c'
$withC = $withB.Replace($cAnchor, ($cAnchor + "`nMultitrackVideoConfigOverride=" + $docOneRendition))
# d gets the tick in its profile section - the shape Apply writes - beside a two-rendition document of its own. The
# key's absence means on (the migration rule: a profile that never carried it keeps streaming the ladder it
# always streamed), so the case has to write `false` to test off, and writes it the way the card does.
$dAnchor = "[Stream-d]`nName=Fourth`nEnabled=true`nOwnService=true"
pg_check $withC.Contains($dAnchor) 'the installed profile carries destination d'
[System.IO.File]::WriteAllText($ini, ($withC.Replace($dAnchor, ($dAnchor +
	"`nEnableMultitrackVideo=false`nMultitrackVideoConfigOverride=" + (& $wrap $docTwoRenditions)))))

$armed = [System.IO.File]::ReadAllText($ini)
pg_check (([regex]::Matches($armed, 'MultitrackVideoConfigOverride=')).Count -eq 4) 'all four destinations carry a ladder document'
pg_check ($armed -match 'EnableMultitrackVideo=false') 'd carries the card''s GoLive switch, switched off'
pg_check ($armed -match 'MultitrackVideoConfigOverride=\{"text"') 'a and b carry the box''s own storage shape (the wrapper)'
pg_check ($armed -match 'MultitrackVideoConfigOverride=\{"audio_configurations"') 'c carries the raw document a hand-edited profile writes'


# Run it: all three destinations go up, long enough for three publishes to be counted at the ingest.
$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@8,stop@40,quit@48'

# Liveness is judged at the ingest: the multitrack path writes no "is live" line, and the publish path names
# the key that published - which is the whole point of this case. Each path is polled while the session is up,
# because the API row appears when the client sets the path up and the track count lands a second later behind
# the writer's buffer (the pattern t43 measures).
$autoPath = "live/$autoKey"
$bPath = 'live/pregate-t48-key-b'
$cPath = 'live/pregate-t48-key-c'
$dPath = 'live/pregate-t48-key-d'
$profilePath = "live/$profileKeyA"

$ingestLog = ''
$rowAuto = $null
$rowB = $null
$rowC = $null
$rowD = $null
$readIngest = {
	try {
		$fs = [System.IO.File]::Open($session.log, 'Open', 'Read', 'ReadWrite')
		$sr = New-Object System.IO.StreamReader($fs)
		$t = $sr.ReadToEnd()
		$sr.Dispose()
		$fs.Dispose()
		return $t
	} catch { return '' }
}
for ($i = 0; $i -lt 25; $i++) {
	$ingestLog = & $readIngest
	$rowAuto = pg_ingest_path $autoPath
	$rowB = pg_ingest_path $bPath
	$rowC = pg_ingest_path $cPath
	$rowD = pg_ingest_path $dPath
	# The break is on the publish line, not on the API row: the row exists the moment the client sets the
	# path up, the publish line when the handshake is through, and the track count a beat after that - a
	# loop that breaks on the rows scores counts that have not been written yet (measured on the second
	# t48 run: all three paths were up, all three counts read as nothing).
	if (($ingestLog -match "is publishing to path '$autoPath'") -and
	    ($ingestLog -match "is publishing to path '$bPath'") -and
	    ($ingestLog -match "is publishing to path '$cPath'") -and
	    ($ingestLog -match "is publishing to path '$dPath'")) { break }
	Start-Sleep -Seconds 2
}
Start-Sleep -Seconds 3
$ingestLog = & $readIngest
pg_check ($null -ne $rowAuto) "the ingest has destination a's publish under the PROVIDER's key ($autoPath)"
pg_check ($null -ne $rowB) "the ingest has destination b's publish ($bPath), armed by its wrapper document"
pg_check ($null -ne $rowC) "the ingest has destination c's publish ($cPath), armed by its raw document"
pg_check ($null -ne $rowD) "the ingest has destination d's publish ($dPath) - the card that switched the API off still streams, on its own key"
# The listener's own refusals, printed where a missing path is being scored: "path '…' is not configured" is a
# config fact about the ingest and names the key that published, so it belongs next to the checks it explains.
foreach ($line in (pg_ingest_reject_lines $session)) { pg_say "  note  ingest said: $line" }

$byPath = @{}
foreach ($m in [regex]::Matches($ingestLog, '\[path (\S+)\] stream is available and online, (\d+) tracks \(([^)]*)\)')) {
	$byPath[$m.Groups[1].Value] = @([int]$m.Groups[2].Value, $m.Groups[3].Value)
}
foreach ($k in $byPath.Keys) { pg_say "  note  ingest saw $($byPath[$k][0]) tracks ($($byPath[$k][1])) on $k" }

# Each path's row is a [count, tracks] pair; a path the ingest never logged is scored as 0 tracks, so an
# absent publish reports as a FAIL with the count it did not reach and never as a script error (the first t48
# run died indexing a $null and printed no witness for the publishes that did arrive).
$aTracks = @(0, 'nothing')
$bTracks = @(0, 'nothing')
$cTracks = @(0, 'nothing')
$dTracks = @(0, 'nothing')
if ($byPath.ContainsKey($autoPath)) { $aTracks = $byPath[$autoPath] }
if ($byPath.ContainsKey($bPath)) { $bTracks = $byPath[$bPath] }
if ($byPath.ContainsKey($cPath)) { $cTracks = $byPath[$cPath] }
if ($byPath.ContainsKey($dPath)) { $dTracks = $byPath[$dPath] }
pg_check ($aTracks[0] -eq 3) "the provider's two renditions plus audio are on the wire (saw $($aTracks[0]): $($aTracks[1]))"
pg_check ($bTracks[0] -eq 3) "the wrapper document's two renditions plus audio drove b (saw $($bTracks[0]): $($bTracks[1]))"
pg_check ($cTracks[0] -eq 2) "the raw document's one rendition plus audio drove c (saw $($cTracks[0]): $($cTracks[1]))"
# d carries the same two-rendition document as b and a provider address, and its card switched the API off: the
# ladder must be absent from the wire, and what remains is the card's own single video plus one audio mix.
# This is the check that separates a real switch from a visibility one - a tick that only hid the rows would
# publish b's 3 tracks here.
pg_check ($dTracks[0] -eq 2) "the destination with the API off carries the card's tracks, not the ladder's (saw $($dTracks[0]): $($dTracks[1]))"

# The key the profile carries must not be on the wire: a publish on it is the plain-RTMP session the defect
# produced, with the profile's encoder and the profile's key.
pg_check ($ingestLog -notmatch ([regex]::Escape($profilePath))) `
	"the profile's own key never published ($profilePath) - before the fix that is what went to the provider"

$exited = pg_wait_self_exit $proc 180
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2
Stop-Process -Id $prov.Id -Force -ErrorAction SilentlyContinue   # the provider this case launched (AGENTS 9.10)

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't48'
if (-not $log) {
	pg_ingest_stop $session
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't48-ladder-document-yields'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited


# The session names, in its own log, which source drove each destination (AGENTS 9.11: a session must be
# readable from its log, not from the code).
pg_check ($text -match 'Using stream key supplied by autoconfig') `
	'the publish key came from the provider answer, not from the profile'
pg_check ($text -match "streaming destination 'Primary': its ladder is the provider at http://127\.0\.0\.1:$port/ladder, not the profile's own document") `
	'the deferral is named: a destination with an address to ask asks it'
pg_check ($text -match "streaming destination 'Primary': its profile ladder document \(MultitrackVideoConfigOverride\) carries no encoder configurations") `
	'the document that is not a ladder is refused out loud, not by a silent fallback'
pg_check ($text -notmatch "streaming destination 'Primary': the multitrack ladder is the profile's own document") `
	"and the document did not drive a - the line the 2026-11-22 run logged for the destination that had an address is gone"
$docBytes = '0'
if ($text -match "streaming destination 'Backup': the multitrack ladder is the profile's own document \((\d+) bytes") {
	$docBytes = $Matches[1]
}
pg_check ([int]$docBytes -gt 0) "a wrapper document with rows is unwrapped and drives its destination ($docBytes bytes)"
pg_check ($text -notmatch 'Missing video encoder configurations') 'no session was refused for a missing encoder set'
pg_check ($text -match 'a multitrack-video session, ladder http://127\.0\.0\.1:') 'the arming line names the provider as a ladder'
pg_check ($text -match "a multitrack-video session, ladder the profile's own document") 'and the document as the other one'
pg_check (([regex]::Matches($text, 'multitrack-video session is prepared')).Count -ge 3) 'all three destinations prepared their sessions'
# The API off is a decision the session obeys, and the log has to read that way: the plain publish names the
# tick, exactly three sessions armed (not four), and d's provider address appears nowhere - an armed session
# prints the address it dialled, and the provider's own request log below stays at one request.
pg_check ($text -match "streaming destination 'Fourth': a plain connection - the GoLive API is switched off") `
	'the destination that switched the API off is named as a plain connection, not read as a refused fetch'
pg_check (([regex]::Matches($text, 'multitrack-video session is prepared')).Count -eq 3) `
	'exactly three sessions armed - the destination with the tick off armed none'
pg_check ($text -notmatch 'ladder-d') "d's provider address is in no session line: no request was made to it"

$m = [regex]::Matches($text, 'Total frames output: (\d+)')
pg_check ($m.Count -ge 3) "all three multitrack outputs reported a frame count ($($m.Count))"
$zero = @($m | Where-Object { [int]$_.Groups[1].Value -eq 0 }).Count
pg_check ($zero -eq 0) "no session delivered zero frames ($zero of $($m.Count))"

# The provider was asked by exactly the destination that carries an address, and asked with that destination's
# own key: the key travels in the request body, never the URL (AGENTS 9.3).
$raw = ''
if (Test-Path $seen) { $raw = ([System.IO.File]::ReadAllText($seen)).Trim() }
$posts = @($raw -split "`n" | Where-Object { $_.Trim() -ne '' })
pg_check ($posts.Count -eq 1) "the provider was asked exactly once, by a - d carries an address and a document and its tick off added no request ($($posts.Count) request(s))"
if ($posts.Count -ge 1) {
	$body = $posts[0] | ConvertFrom-Json
	pg_check ($body.authentication -eq $profileKeyA) "the claim carried a's own key ($($body.authentication))"
}

foreach ($line in (pg_ingest_reject_lines $session)) { pg_say "  note  ingest refused: $line" }
pg_ingest_stop $session
pg_verdict 't48-ladder-document-yields'
exit $global:PGCODE

