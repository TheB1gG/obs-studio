# t27 - one-session-per-destination (E6/B9): two destinations started together both reach is-live with
# their own session. The old fan-out early return that logged "one multitrack-video session per
# destination comes with a later step" must NOT appear in the log. This is the local-ingest form:
# two plain RTMP destinations (no negotiating service), which proves the singleton is gone. The
# negotiating half (two multitrack services at once) needs real provider credentials and is a
# documented SKIP in CI-PENDING.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't27-one-session-per-destination'
	exit $global:PGCODE
}

$poolJson = @'
{
  "version": 1,
  "defs": [
    {
      "id": "def-t27-a",
      "label": "x264 1000 t27a",
      "kind": "video",
      "type": "obs_x264",
      "origin": "user",
      "canvas_index": 0,
      "settings": { "bitrate": 1000, "rate_control": "CBR" }
    },
    {
      "id": "def-t27-b",
      "label": "x264 900 t27b",
      "kind": "video",
      "type": "obs_x264",
      "origin": "user",
      "canvas_index": 0,
      "settings": { "bitrate": 900, "rate_control": "CBR" }
    }
  ]
}
'@

$profile = "pregate-t27-obs"
[void](pg_install_profile -Name $profile -Destinations 2)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), $poolJson)
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'), '{"version": 1, "video": ["def-t27-a"], "audio": []}')
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_b.json'), '{"version": 1, "video": ["def-t27-b"], "audio": []}')

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$session = pg_ingest_start "t27"
[Console]::WriteLine("  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))")

$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@4,quit@20' -Verbose

$exited = pg_wait_self_exit $proc 60
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name "t27-obs"
if (-not $log) { pg_ingest_stop $session; $null = pg_check $false "OBS wrote a log file"; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)

$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited
pg_ingest_stop $session

# Both destinations reached is-live
$live = ([regex]::Matches($text, "is live \(\d+ of \d+ enabled destinations up\)")).Count
pg_check ($live -ge 2) "both destinations reached is-live (the log said $live, expected >= 2)"

# The old skip line must NOT appear (E6: the singleton is gone)
pg_check (-not ($text -match "one multitrack-video session per destination comes with a later step")) `
	"the old fan-out early-return line is absent (E6: one session per destination)"

# Both encoders were created
pg_check ($text -match "encoder 'adv_stream_a' \(obs_x264\) created") `
	"dest A's encoder was created"
pg_check ($text -match "encoder 'adv_stream_b' \(obs_x264\) created") `
	"dest B's encoder was created"

# Both applied their def's bitrate
pg_check ($text -match "applied bitrate 1000 kb/s") `
	"dest A's applied bitrate is the def's value (1000 kb/s)"
pg_check ($text -match "applied bitrate 900 kb/s") `
	"dest B's applied bitrate is the def's value (900 kb/s)"

pg_verdict 't27-one-session-per-destination'