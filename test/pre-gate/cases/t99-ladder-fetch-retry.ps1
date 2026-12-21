# t99 - a provider that stumbles is asked again, and a provider that never answers does NOT get to decide what
# the connection streams: the ladder card is refused, not published on the profile's settings.
#
# PROBLEM (the user's call of 2026-12-17): a destination whose card armed the provider's ladder and whose fetch
# failed used to fall through AdvancedOutput's "continues without its multitrack-video session" branch and upload
# the profile's own encoder set on the profile's key - silently, with one log line. The ask: remove that fallback,
# retry the fetch three times, and show the retrying on the app's footer.
#
# What it pins down, both shapes over the wire and the log:
#   - RECOVERED: the provider answers 503 to the first two ladder requests and the ladder to the third. The start
#     survives on the provider's answer: the footer says "(retry 1 of 3)" and "(retry 2 of 3)" (never a third),
#     the log carries the per-attempt refusal lines, the prepare names the provider answer, the session reaches the
#     UI's live state, and the ingest sees the ladder's 3 tracks (two video renditions plus audio) under this
#     destination's key. The provider's own request log is the witness that the client asked exactly three times.
#   - REFUSED: a provider that answers 503 to every request. The destination is refused outright: the fan-out's
#     refusal line, the card's markNotStarted sentence ("a ladder card is not published as a plain connection"),
#     the footer's gave-up line, and - the point of the whole case - the ingest never sees that destination's key,
#     so no plain-streamed profile encoder took its place. The session's plain primary still comes up ("1 of 2
#     enabled destinations up"), so a refusal refuses a destination and not a session (E6a).
#   - The retired fallback's sentence ("a plain connection - its ladder") and the retired locale keys' sentences
#     ("single encode settings") appear nowhere in either run.
#   - OBS quits by itself and frees every object it made, including the refused destination's prepared-but-never-
#     started session (AGENTS 3b/9.16 - the refusal must not strand encoders).
#
# The provider is test/pre-gate/lib/pregate-provider.ps1 with -FailFirst (the transport failure the retries exist
# for); the port is claimed by binding, the process is started and stopped by this case (AGENTS 9.10). The ladder
# is x264 rows of the fixture canvas (1280x720@30), so no rendition upscales and no NVENC is needed.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't99-ladder-fetch-retry'
	exit $global:PGCODE
}

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe)"
	pg_verdict 't99-ladder-fetch-retry'
	exit $global:PGCODE
}

# One provider per shape, each on a port this case bound (a port someone else serves is theirs, never a kill).
function Start-T99Provider {
	param([int]$FailFirst, [string]$LadderFile, [string]$SeenFile, [string]$Tag)
	foreach ($cand in 41941..41968) {
		if (-not (pg_port_free $cand)) { continue }
		$log = Join-Path $PG.Work ("t99-prov-" + $Tag + ".log")
		$p = Start-Process pwsh -ArgumentList '-NoProfile', '-File', 'test/pre-gate/lib/pregate-provider.ps1',
			'-Port', $cand, '-Ladder', $LadderFile, '-Out', $SeenFile, '-FailFirst', $FailFirst,
			'-TimeoutSec', 300 -WindowStyle Hidden -PassThru `
			-RedirectStandardOutput $log -RedirectStandardError ($log + '.err')
		for ($i = 0; $i -lt 24; $i++) {
			Start-Sleep -Milliseconds 500
			try {
				$r = Invoke-WebRequest -UseBasicParsing -Uri "http://127.0.0.1:$cand/health" -TimeoutSec 2
				$b = if ($r.Content -is [byte[]]) { [System.Text.Encoding]::UTF8.GetString($r.Content) } else { [string]$r.Content }
				if ($r.StatusCode -eq 200 -and $b -eq 'ok') {
					return @{ proc = $p; port = $cand; log = $log }
				}
			} catch {}
		}
		Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
		return $null
	}
	return $null
}

$session = pg_ingest_start -Case 't99' -Paths @('live/pregate-t99-recover')
pg_say "  ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))"

# The provider's answer, in the success shape (flat rows, no top-level status - AGENTS 3e): two video renditions of the
# fixture canvas plus one audio track, so the recovered shape's ingest row is 3 tracks.
$ladderText = @'
{
  "audio_configurations": { "live": [ { "channels": 2, "codec": "aac", "settings": { "bitrate": 160 }, "track_id": 0 } ], "vod": [] },
  "encoder_configurations": [
    { "type": "obs_x264", "width": 1280, "height": 720, "framerate": { "numerator": 30, "denominator": 1 },
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": 2500, "keyint_sec": 2, "rate_control": "CBR" } },
    { "type": "obs_x264", "width": 852, "height": 480, "framerate": { "numerator": 30, "denominator": 1 },
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": 1000, "keyint_sec": 2, "rate_control": "CBR" } }
  ],
  "ingest_endpoints": [ { "protocol": "RTMP", "url_template": "rtmp://127.0.0.1:__PORT__/live/{stream_key}" } ],
  "meta": { "config_id": "pregate-t99-cfg", "required_encode_resource_estimate_percent": 30,
            "schema_version": "2025-01-25", "service": "pregate" }
}
'@
$ladderFile = Join-Path $PG.Work 't99-ladder.json'
[System.IO.File]::WriteAllText($ladderFile, $ladderText.Replace('__PORT__', [string]$session.port))

$readIngest = {
	param($file)
	try {
		$fs = [System.IO.File]::Open($file, 'Open', 'Read', 'ReadWrite')
		$sr = New-Object System.IO.StreamReader($fs)
		$t = $sr.ReadToEnd()
		$sr.Dispose(); $fs.Dispose()
		return $t
	} catch { return '' }
}

# -------------------------------------------------------------- the recovered shape: two 503s, then the ladder
$profile1 = 'pregate-t99-re'
[void](pg_install_profile -Name $profile1 -Destinations 1)
$dir1 = Join-Path $PG.Profiles $profile1
$keyRe = 'pregate-t99-recover'

$seenRe = Join-Path $PG.Work 't99-seen-re.txt'
Remove-Item $seenRe -Force -ErrorAction SilentlyContinue
$provRe = Start-T99Provider -FailFirst 2 -LadderFile $ladderFile -SeenFile $seenRe -Tag 're'
pg_check ($null -ne $provRe) 'the flaky provider is served (bound and started by this case)'
if ($null -eq $provRe) { pg_ingest_stop $session; pg_verdict 't99-ladder-fetch-retry'; exit $global:PGCODE }

# The destination asks its provider: the address sits in the service file verbatim, and the key is the body's
# authentication, never a URL query item (AGENTS 9.1, 9.3). The server stays "auto" - a hand-typed server would
# outrank the provider's own ingest endpoint (BasicOutputHandler turns a non-auto server into custom_rtmp_url, and
# the session then dials that instead of the ladder's url_template: measured 2026-12-17 on this case's first run,
# which tried to publish to rtmp://ladder.test and died on DNS).
[System.IO.File]::WriteAllText((Join-Path $dir1 'service.json'),
	('{"type":"rtmp_custom","settings":{"server":"auto","key":"' + $keyRe +
	'","multitrack_video_configuration_url":"http://127.0.0.1:' + $provRe.port + '/ladder"}}'))

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$proc = pg_start_obs -Profile $profile1 -Collection $profile1 -Actions 'start@8,stop@50,quit@60'

# Liveness is judged at the ingest (the publish line, then a beat for the track count - t43's measurement); the
# OBS log is read once the run has quit itself (AGENTS 3: never end a verification by killing OBS).
$rePath = "live/$keyRe"
$ingestRe = ''
for ($i = 0; $i -lt 40; $i++) {
	$ingestRe = & $readIngest $session.log
	if ($ingestRe -match "is publishing to path '$([regex]::Escape($rePath))'") { break }
	Start-Sleep -Seconds 2
}
Start-Sleep -Seconds 3
$ingestRe = & $readIngest $session.log

$exited = pg_wait_self_exit $proc 200
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't99-recovered'
pg_check ($null -ne $log) 'OBS wrote a log file (recovered run)'
if (-not $log) {
	Stop-Process -Id $provRe.proc.Id -Force -ErrorAction SilentlyContinue
	pg_ingest_stop $session; pg_verdict 't99-ladder-fetch-retry'; exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

$rePosts = 0
if (Test-Path $seenRe) { $rePosts = @([System.IO.File]::ReadAllText($seenRe) -split "`n" | Where-Object { $_.Trim() -ne '' }).Count }
pg_check ($rePosts -eq 3) "the provider was asked exactly three times: 503, 503, ladder ($rePosts request(s))"
pg_check ($text -match "the ladder request for destination 'Primary' failed \(request 1 of 4\)") 'the first failure names itself and the budget'
pg_check ($text -match "the ladder request for destination 'Primary' failed \(request 2 of 4\)") 'the second failure too'
pg_check ($text -notmatch 'request 3 of 4') 'there was no third failure - the third request was the ladder'
pg_check ($text -match 'status bar: Multitrack video: the provider did not answer') 'the footer said it was retrying (the bar prints into the log, so a stale binary cannot fake it)'
pg_check ($text -match '\(retry 1 of 3\)') 'the footer counted retry 1'
pg_check ($text -match '\(retry 2 of 3\)') 'and retry 2'
pg_check ($text -notmatch '\(retry 3 of 3\)') 'and never a third - the provider answered'
pg_check ($text -notmatch 'stayed silent') 'the gave-up sentence is absent when the fetch recovered'
pg_check ($text -match 'go live: answer for http://127\.0\.0\.1:') 'the provider answer arrived'
pg_check ($text -match 'multitrack-video session is prepared') "the session armed from the provider's ladder"
pg_check ($text -match "Streaming destination 'Primary' is live") "the recovered ladder reached the UI's live state"
$trRe = [regex]::Match($ingestRe, '\[path ([^\]]+)\] stream is available and online, (\d+) tracks \(([^)]*)\)')
pg_check ($trRe.Success -and [int]$trRe.Groups[2].Value -eq 3) "the wire carries the ladder's two renditions plus audio (the ingest saw $(if($trRe.Success){$trRe.Groups[2].Value}else{'nothing'}) tracks)"
pg_say "  note  recovered: $rePosts requests, $(if($trRe.Success){$trRe.Groups[2].Value + ' tracks on ' + $trRe.Groups[1].Value}else{'no publish'})"
# The overlay pair of the same run (the dot OnActivate lit, the stop must clear): the last transition is inactive.
$ov = @([regex]::Matches($text, '\[taskbar\] overlay icon: (active|inactive)') | ForEach-Object { $_.Groups[1].Value })
pg_check ($ov.Count -ge 2) "the overlay logged its transitions ($($ov.Count))"
pg_check ($ov[-1] -eq 'inactive') "the last overlay transition was the stop clearing the dot (last was '$($ov[-1])')"
pg_check ($ov -contains 'active') 'and it had been lit by the start'

Stop-Process -Id $provRe.proc.Id -Force -ErrorAction SilentlyContinue


# ------------------------------------------------------------------- the refused shape: every request 503s
# A second destination profile, a second provider. The session's primary is a plain card (its own decision -
# no address at all, so the arming loop never considers it); the extra carries the provider address. The extra's
# four requests all fail, and what must NOT happen is the extra streaming plainly on the profile's encoder and
# key: the ingest must see exactly one path, the plain one.
$profile2 = 'pregate-t99-rf'
[void](pg_install_profile -Name $profile2 -Destinations 2)
$dir2 = Join-Path $PG.Profiles $profile2
$keyA = 'pregate-t99-a'
$keyB = 'pregate-t99-b'

# A fresh ingest for this run: the first run's session never published (its provider's ingest was proved
# separately), and reusing one listener across two OBS sessions invites the second one's handshake to collide
# with whatever the first left half-open - measured 2026-12-17, when the run-2 primary's connect died on
# "HandShake: client signature does not match" against the shared mediamtx. The ladder file is rewritten with
# the new port before the provider starts, because the provider reads it once at startup.
pg_ingest_stop $session
$session = pg_ingest_start -Case 't99-rf' -Paths @('live/pregate-t99-a')
pg_say "  ingest (refused run) is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))"
[System.IO.File]::WriteAllText($ladderFile, $ladderText.Replace('__PORT__', [string]$session.port))

$seenRf = Join-Path $PG.Work 't99-seen-rf.txt'
Remove-Item $seenRf -Force -ErrorAction SilentlyContinue
$provRf = Start-T99Provider -FailFirst 99 -LadderFile $ladderFile -SeenFile $seenRf -Tag 'rf'
pg_check ($null -ne $provRf) 'the down provider is served (bound and started by this case, answering 503 to all)'
if ($null -eq $provRf) { pg_ingest_stop $session; pg_verdict 't99-ladder-fetch-retry'; exit $global:PGCODE }

# a follows the profile service (plain, the session's spine); b owns the service that carries the provider.
[System.IO.File]::WriteAllText((Join-Path $dir2 'service.json'),
	('{"type":"rtmp_custom","settings":{"server":"rtmp://127.0.0.1:' + $session.port + '/live","key":"' + $keyA + '"}}'))
[System.IO.File]::WriteAllText((Join-Path $dir2 'service_b.json'),
	('{"type":"rtmp_custom","settings":{"server":"rtmp://ladderb.test/live","key":"' + $keyB +
	'","multitrack_video_configuration_url":"http://127.0.0.1:' + $provRf.port + '/ladder"}}'))

$crashesBefore2 = pg_crash_names
$logsBefore2 = pg_log_names
$proc2 = pg_start_obs -Profile $profile2 -Collection $profile2 -Actions 'start@8,stop@55,quit@65'

$basePath = "live/$keyA"
$refPath = "live/$keyB"
$ingestRf = ''
for ($i = 0; $i -lt 40; $i++) {
	$ingestRf = & $readIngest $session.log
	if ($ingestRf -match "is publishing to path '$([regex]::Escape($basePath))'") { break }
	Start-Sleep -Seconds 2
}
Start-Sleep -Seconds 3
$ingestRf = & $readIngest $session.log

$exited2 = pg_wait_self_exit $proc2 200
$exitCode2 = -1
if ($exited2) { try { $exitCode2 = $proc2.ExitCode } catch { $exitCode2 = -1 } } else { try { $proc2.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log2 = pg_newest_log $logsBefore2
pg_save_log -Log $log2 -Name 't99-refused'
pg_check ($null -ne $log2) 'OBS wrote a log file (refused run)'
if (-not $log2) {
	Stop-Process -Id $provRf.proc.Id -Force -ErrorAction SilentlyContinue
	pg_ingest_stop $session; pg_verdict 't99-ladder-fetch-retry'; exit $global:PGCODE
}
$text2 = [System.IO.File]::ReadAllText($log2.FullName)
pg_check_shutdown -logText $text2 -crashes (pg_new_crashes $crashesBefore2) -exitCode $exitCode2 -selfExited $exited2

$rfPosts = 0
if (Test-Path $seenRf) { $rfPosts = @([System.IO.File]::ReadAllText($seenRf) -split "`n" | Where-Object { $_.Trim() -ne '' }).Count }
pg_check ($rfPosts -eq 4) "the provider was asked exactly four times: the request plus its three retries ($rfPosts)"
pg_check ($text2 -match '\(retry 3 of 3\)') 'the footer counted the last retry'
pg_check ($text2 -match 'status bar: Multitrack video: the provider stayed silent') 'the footer named the giving-up when it came'
pg_check ($text2 -match "streaming destination 'b' is refused: its ladder did not arrive") 'the fan-out refused the destination whose ladder never arrived'
pg_check ($text2 -match "not started: its ladder was asked \(and retried\) and did not arrive - a ladder card is not published as a plain connection") 'the card-level refusal is spoken and retires the entry'
pg_check ($text2 -match "Streaming destination 'Primary' is live \(1 of 2 enabled destinations up\)") 'the plain primary carries the session - a refusal refuses a destination, not a session (E6a)'
pg_check ($text2 -notmatch 'a plain connection - its ladder') 'the retired fallback sentence is gone from the log'
pg_check ($text2 -notmatch 'single encode settings') 'the retired dialog wording is gone from the log'

pg_check ($ingestRf -match "is publishing to path '$([regex]::Escape($basePath))'") "the plain primary published ($basePath)"
pg_check ($ingestRf -notmatch "path ([^\]]*pregate-t99-b)") 'the refused destination published NOTHING - no plain-streamed profile encoder took its place (the whole point)'
$bTracks = 'nothing'
$trB = [regex]::Match($ingestRf, "\[path [^\]]*$keyB\] stream is available and online, (\d+) tracks")
if ($trB.Success) { $bTracks = $trB.Groups[1].Value }
pg_check ($bTracks -eq 'nothing') "and the ingest holds no track row for the refused key (saw: $bTracks)"
$trA = [regex]::Match($ingestRf, '\[path ([^\]]+)\] stream is available and online, (\d+) tracks \(([^)]*)\)')
pg_say "  note  refused: $rfPosts requests; primary $(if($trA.Success){$trA.Groups[2].Value + ' tracks on ' + $trA.Groups[1].Value}else{'not published'})"

foreach ($line in (pg_ingest_reject_lines $session)) { pg_say "  note  ingest refused: $line" }
Stop-Process -Id $provRf.proc.Id -Force -ErrorAction SilentlyContinue
pg_ingest_stop $session
pg_verdict 't99-ladder-fetch-retry'
exit $global:PGCODE

