# t24 - restart-applies (B6/D5): a deferred field change takes effect when the destination restarts,
# not mid-session. Two destinations start; dest B is restarted at t=20. After the restart, B's encoder
# is re-created from its def (the log names the codec and bitrate). Dest A is untouched throughout.
# The "applies on next start" contract must be literally true: no live mutation, a fresh instance after.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't24-restart-applies'
	exit $global:PGCODE
}

$poolJson = @'
{
  "version": 1,
  "defs": [
    {
      "id": "def-t24-a",
      "label": "x264 1200 t24a",
      "kind": "video",
      "type": "obs_x264",
      "origin": "user",
      "canvas_index": 0,
      "settings": { "bitrate": 1200, "rate_control": "CBR" }
    },
    {
      "id": "def-t24-b",
      "label": "x264 800 t24b",
      "kind": "video",
      "type": "obs_x264",
      "origin": "user",
      "canvas_index": 0,
      "settings": { "bitrate": 800, "rate_control": "CBR" }
    }
  ]
}
'@

$profile = "pregate-t24-obs"
[void](pg_install_profile -Name $profile -Destinations 2)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), $poolJson)
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'), '{"version": 1, "video": ["def-t24-a"], "audio": []}')
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_b.json'), '{"version": 1, "video": ["def-t24-b"], "audio": []}')

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$session = pg_ingest_start "t24"
[Console]::WriteLine("  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))")

$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@4,restart-dest:b@20,quit@36' -Verbose

$exited = pg_wait_self_exit $proc 70
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name "t24-obs"
if (-not $log) { pg_ingest_stop $session; $null = pg_check $false "OBS wrote a log file"; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)

$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited
pg_ingest_stop $session

# Three "is live" events: A starts, B starts, B restarts
$live = ([regex]::Matches($text, "is live \(\d+ of \d+ enabled destinations up\)")).Count
pg_check ($live -ge 3) "the session came up with two destinations and B restarted (the log said $live is-live lines, expected >= 3)"

# B's encoder was re-created after the restart with the def's codec
$createdB = ([regex]::Matches($text, "encoder 'adv_stream_b' \(obs_x264\) created")).Count
pg_check ($createdB -ge 2) "dest B's encoder was created at start AND re-created after restart (the log said $createdB creates, expected >= 2)"

# A's encoder was created exactly once (untouched throughout)
$createdA = ([regex]::Matches($text, "encoder 'adv_stream_a' \(obs_x264\) created")).Count
pg_check ($createdA -eq 1) "dest A's encoder was created exactly once, untouched by B's restart (the log said $createdA)"

# The applied bitrate for B is the def's value (800), not a stale one
pg_check ($text -match "streaming destination '.*b.*': encoder 'obs_x264', applied bitrate 800 kb/s") `
	"the log names dest B's applied bitrate as the def's value (800 kb/s)"

# No mid-session mutation lines
pg_check (-not ($text -match "applied live:.*bitrate")) `
	"no live-mutation line appeared (a restart, not a hot-swap, is what applies the value)"

pg_verdict 't24-restart-applies'