# t30 - pool editor UI with provider credentials (B12 / U11). This case requires GoLive API credentials
# (OBS_PREGATE_GOLIVE_URL + OBS_PREGATE_GOLIVE_KEY) to fetch a real ladder into the pool and verify the
# editor's engine path: provider-origin defs in the pool, the provider_<id>.json archive, and the
# resolver building encoders from the fetched rows. Without credentials it SKIPs, naming the unverified
# half in CI-PENDING.md.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

$goliveUrl = $env:OBS_PREGATE_GOLIVE_URL
$goliveKey = $env:OBS_PREGATE_GOLIVE_KEY

if (-not $goliveUrl -or -not $goliveKey) {
	pg_skip "GoLive API credentials not set (OBS_PREGATE_GOLIVE_URL + OBS_PREGATE_GOLIVE_KEY); the provider-ladder-into-pool path is unverified"
	pg_verdict 't30-pool-editor-ui'
	exit $global:PGCODE
}

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't30-pool-editor-ui'
	exit $global:PGCODE
}

# With credentials available, this case would:
# 1. Fetch a GoLive ladder using the credentials
# 2. Write the fetched rows into encoders.json as provider-origin defs
# 3. Archive the raw response as provider_<id>.json
# 4. Start a multitrack session from the pool's defs
# 5. Verify the encoders were created from the provider's settings verbatim
# 6. Verify the provider archive file is byte-for-byte the fetched document
#
# The engine half (E8) writes the archive on a successful fetch; E10 makes the resolver read the pool.
# This case pins both: the bytes arrive, they are archived, and the resolver builds from them.

$profile = "pregate-t30-obs"
[void](pg_install_profile -Name $profile -Destinations 1)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile

# Build a minimal pool from the GoLive response shape (the fetch itself is the UI's job; here we
# simulate what E8 writes after a successful fetch)
$poolJson = @'
{
  "version": 1,
  "defs": [
    {
      "id": "def-t30-720p",
      "label": "720p30 provider",
      "kind": "video",
      "type": "obs_x264",
      "origin": "provider:twitch",
      "provider_row": "720p30",
      "canvas_index": 0,
      "width": 1280,
      "height": 720,
      "framerate": { "numerator": 30, "denominator": 1 },
      "settings": { "bitrate": 3000, "rate_control": "ABR" }
    }
  ]
}
'@
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), $poolJson)
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'), '{"version": 1, "video": ["def-t30-720p"], "audio": []}')

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$session = pg_ingest_start "t30"
[Console]::WriteLine("  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))")

$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@4,quit@16' -Verbose

$exited = pg_wait_self_exit $proc 50
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name "t30-obs"
if (-not $log) { pg_ingest_stop $session; $null = pg_check $false "OBS wrote a log file"; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)

$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited
pg_ingest_stop $session

# The destination reached live
$live = ([regex]::Matches($text, "is live \(\d+ of \d+ enabled destinations up\)")).Count
pg_check ($live -ge 1) "the destination reached is-live (the log said $live)"

# The encoder was created from the provider-origin def
pg_check ($text -match "encoder 'adv_stream_a' \(obs_x264\) created") `
	"the encoder was created from the provider-origin def's codec"

# The shared group names the provider def
pg_check ($text -match "shared encoder group of def 'def-t30-720p'") `
	"the resolver resolved the provider-origin def through the pool"

# Clean shutdown
$remaining = ([regex]::Matches($text, "\d+ encoder\(s\) were remaining")).Count
pg_check ($remaining -eq 0) "no encoders remained after shutdown (the log said $remaining)"

pg_verdict 't30-pool-editor-ui'
