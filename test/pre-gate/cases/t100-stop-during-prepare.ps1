# t100 - a Stop that lands while the session is still asking its providers comes down everything and stays down:
# the taskbar dot is not left lit, and the answered ladder does not late-start a session the user cancelled.
#
# PROBLEM (the user report of 2026-12-17): "I stopped streaming but the OBS icon in the taskbar does still show the
# red dot like OBS is still live". The dot is set by OBSBasic::OnActivate (StreamingStart) and cleared only by
# OnDeactivate - and the clearing pass runs at the end of OBSBasic::StreamingStop(), which the per-destination
# guard returns early from while any runtime entry still counts as running. A session whose ladder fetch is still
# in flight holds entries at Preparing: never started, so no stop signal will ever arrive to retire them, and the
# Stop click - whose synchronous OnDeactivate saw the handler's still-active flags (the Q13 0.35 s lag) - never
# reaches a clearing one. The same window also let the answered ladder late-START a cancelled session.
#
# What it pins down, over the held provider (pregate-provider.ps1 -HoldSec: the ladder request answers after the
# client's 5-second timeout, so the whole start sits in the prepare phase):
#   - the Stop click retires the never-started Preparing entry ("still preparing were retired by the user's Stop")
#     and the deactivation witness names a drained session ("connections running 0");
#   - the taskbar dot: the last [taskbar] overlay transition of the run is inactive, and OnDeactivate's decision
#     line is in the log at all (both are permanent witnesses - platform-windows.cpp and OBSBasic.hpp);
#   - the answered provider does NOT late-start: the drop line names the cancelled Stop as the reason, no
#     "is live" line and no "==== Streaming Start =" marker exist, and the ingest never sees a publish at all;
#   - the retries were on the footer while it lasted (the retry banners 1..3 of 3 are in the log);
#   - OBS quits by itself with a clean shutdown ledger (the prepared-but-never-started session frees its pool
#     leases - AGENTS 9.16's teardown rule measured on the refusal shape).
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't100-stop-during-prepare'
	exit $global:PGCODE
}

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe)"
	pg_verdict 't100-stop-during-prepare'
	exit $global:PGCODE
}

# The held provider, on a port this case bound.
$port = 0
foreach ($cand in 41970..41989) {
	if (pg_port_free $cand) { $port = $cand; break }
}
pg_check ($port -ne 0) 'a provider port can be bound (41970-41989 were all served by someone else)'
if ($port -eq 0) { pg_verdict 't100-stop-during-prepare'; exit $global:PGCODE }

$session = pg_ingest_start 't100'
pg_say "  ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))"

$ladderText = @'
{
  "audio_configurations": { "live": [ { "channels": 2, "codec": "aac", "settings": { "bitrate": 160 }, "track_id": 0 } ], "vod": [] },
  "encoder_configurations": [
    { "type": "obs_x264", "width": 1280, "height": 720, "framerate": { "numerator": 30, "denominator": 1 },
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": 2500, "keyint_sec": 2, "rate_control": "CBR" } }
  ],
  "ingest_endpoints": [ { "url_template": "rtmp://127.0.0.1:__PORT__/live/{stream_key}" } ],
  "meta": { "config_id": "pregate-t100-cfg", "required_encode_resource_estimate_percent": 20,
            "schema_version": "2025-01-25", "service": "pregate" }
}
'@
$ladderFile = Join-Path $PG.Work 't100-ladder.json'
[System.IO.File]::WriteAllText($ladderFile, $ladderText.Replace('__PORT__', [string]$session.port))

$seen = Join-Path $PG.Work 't100-seen.txt'
Remove-Item $seen -Force -ErrorAction SilentlyContinue
$provLog = Join-Path $PG.Work 't100-provider.log'
$prov = Start-Process pwsh -ArgumentList '-NoProfile', '-File', 'test/pre-gate/lib/pregate-provider.ps1',
	'-Port', $port, '-Ladder', $ladderFile, '-Out', $seen, '-HoldSec', 12, '-HoldAfter', 0, '-TimeoutSec', 240 `
	-WindowStyle Hidden -PassThru -RedirectStandardOutput $provLog -RedirectStandardError ($provLog + '.err')
$up = $false
for ($i = 0; $i -lt 24; $i++) {
	Start-Sleep -Milliseconds 500
	try {
		$r = Invoke-WebRequest -UseBasicParsing -Uri "http://127.0.0.1:$port/health" -TimeoutSec 2
		$b = if ($r.Content -is [byte[]]) { [System.Text.Encoding]::UTF8.GetString($r.Content) } else { [string]$r.Content }
		if ($r.StatusCode -eq 200 -and $b -eq 'ok') { $up = $true; break }
	} catch {}
}
pg_check $up "the held provider is served on 127.0.0.1:$port (bound and started by this case)"
if (-not $up) {
	Stop-Process -Id $prov.Id -Force -ErrorAction SilentlyContinue
	pg_ingest_stop $session; pg_verdict 't100-stop-during-prepare'; exit $global:PGCODE
}

# The destination carries the provider address; the profile's service never publishes, because nothing of this
# session is ever supposed to reach the ingest.
$profile = 'pregate-t100'
[void](pg_install_profile -Name $profile -Destinations 1)
$dir = Join-Path $PG.Profiles $profile
$key = 'pregate-t100-cancelled'
[System.IO.File]::WriteAllText((Join-Path $dir 'service.json'),
	('{"type":"rtmp_custom","settings":{"server":"rtmp://ladder.test/live","key":"' + $key +
	'","multitrack_video_configuration_url":"http://127.0.0.1:' + $port + '/ladder"}}'))

# start@8 asks the held provider (the client's 5-second timeout fires, the retries queue behind the sleeps);
# stop@14 lands mid-prepare - after the first retry banner, before any answer; quit@45 lets the last attempt
# fail on its own first, so the drop is measured against a completed prepare, not a killed one.
$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@8,stop@14,quit@45'

$exited = pg_wait_self_exit $proc 200
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2
Stop-Process -Id $prov.Id -Force -ErrorAction SilentlyContinue

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't100'
pg_check ($null -ne $log) 'OBS wrote a log file'
if (-not $log) { pg_ingest_stop $session; pg_verdict 't100-stop-during-prepare'; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# The retries were on the footer while the fetch was alive (the bar prints into the log).
pg_check ($text -match '\(retry 1 of 3\)') 'the footer said it was retrying (retry 1)'
pg_check ($text -match '\(retry 2 of 3\)') 'retry 2 as well'
pg_check ($text -match '\(retry 3 of 3\)') 'and retry 3 - the provider never answered'

# The Stop drained the session's own record: the phantom Preparing entry retired, and the deactivation witness
# names a session with nothing running - the exact inputs that decide the dot.
pg_check ($text -match "still preparing were retired by the user's Stop") 'the Stop retired the never-started preparing entry'
pg_check ($text -match '\[taskbar\] deactivation asked: connections running 0') 'the deactivation witness saw the session drained'

# The dot: the last transition is the clear, and the run saw both halves (a stuck dot is an active line with no
# inactive line after it - t99's recovered run pins the ordinary live-then-clear order).
$ov = @([regex]::Matches($text, '\[taskbar\] overlay icon: (active|inactive)') | ForEach-Object { $_.Groups[1].Value })
pg_check ($ov.Count -ge 1) "the overlay logged its transitions ($($ov.Count))"
pg_check ($ov[-1] -eq 'inactive') "the last overlay transition cleared the dot (last was '$($ov[-1])')"
pg_check (-not ($ov -contains 'active')) "no overlay was ever lit by this run - the session never reached the live state ($($ov -join ','))"

# The cancelled start does not late-start: the drop names the Stop as its reason, and no session markers exist.
pg_check ($text -match 'streaming start dropped: a Stop landed while this session was still preparing') 'the answered prepare dropped instead of late-starting the cancelled session'
pg_check ($text -notmatch "Streaming destination 'Primary' is live") 'no destination reached the UI live state'
pg_check ($text -notmatch '==== Streaming Start =') 'the session never announced a start'

$ingestHasPublish = $false
try {
	$fs = [System.IO.File]::Open($session.log, 'Open', 'Read', 'ReadWrite')
	$sr = New-Object System.IO.StreamReader($fs)
	$ingestText = $sr.ReadToEnd()
	$sr.Dispose(); $fs.Dispose()
	$ingestHasPublish = $ingestText -match 'is publishing to path'
	$publishLine = ([regex]::Match($ingestText, 'is publishing to path [^\r\n]*')).Value
} catch { $ingestText = '' }
pg_check (-not $ingestHasPublish) "the ingest never saw a publish for the cancelled session ($(if($publishLine){$publishLine}else{'nothing'}))"
$seenCount = 0
if (Test-Path $seen) { $seenCount = @([System.IO.File]::ReadAllText($seen) -split "`n" | Where-Object { $_.Trim() -ne '' }).Count }
pg_say "  note  provider saw $seenCount request(s); the client made 4 before refusing"
pg_ingest_stop $session
pg_verdict 't100-stop-during-prepare'
exit $global:PGCODE
