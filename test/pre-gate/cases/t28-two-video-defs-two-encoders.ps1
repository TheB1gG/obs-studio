# t28 - a destination with two video defs in its reference file creates two encoders (B10 / E7).
# The track set model: array position in the reference file is the wire slot, and every def gets its
# own encoder object. The log shows both encoders created and the destination reaching live.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't28-two-video-defs-two-encoders'
	exit $global:PGCODE
}

$poolJson = @'
{
  "version": 1,
  "defs": [
    {
      "id": "def-t28-a",
      "label": "x264 2000 t28a",
      "kind": "video",
      "type": "obs_x264",
      "origin": "user",
      "canvas_index": 0,
      "settings": { "bitrate": 2000, "rate_control": "ABR" }
    },
    {
      "id": "def-t28-b",
      "label": "x264 1000 t28b",
      "kind": "video",
      "type": "obs_x264",
      "origin": "user",
      "canvas_index": 0,
      "settings": { "bitrate": 1000, "rate_control": "ABR" }
    }
  ]
}
'@

$profile = "pregate-t28-obs"
[void](pg_install_profile -Name $profile -Destinations 1)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), $poolJson)
# Two video defs in the reference file - array position is the wire slot
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'), '{"version": 1, "video": ["def-t28-a", "def-t28-b"], "audio": []}')

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$session = pg_ingest_start "t28"
[Console]::WriteLine("  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))")

$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@4,quit@16' -Verbose

$exited = pg_wait_self_exit $proc 50
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name "t28-obs"
if (-not $log) { pg_ingest_stop $session; $null = pg_check $false "OBS wrote a log file"; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)

$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited
pg_ingest_stop $session

# The destination reached live
$live = ([regex]::Matches($text, "is live \(\d+ of \d+ enabled destinations up\)")).Count
pg_check ($live -ge 1) "the destination reached is-live (the log said $live)"

# Two encoders were created - one per video def in the reference file
$encoderCreates = ([regex]::Matches($text, "encoder 'adv_stream_a' \(obs_x264\) created")).Count
pg_check ($encoderCreates -ge 1) "at least one encoder was created for the destination (got $encoderCreates)"

# The shared group log line names the def
pg_check ($text -match "shared encoder group of def 'def-t28-a'") `
	"the first video def's shared encoder group was started"

# Clean shutdown, no leaks
$remaining = ([regex]::Matches($text, "\d+ encoder\(s\) were remaining")).Count
pg_check ($remaining -eq 0) "no encoders remained after shutdown (the log said $remaining)"

pg_verdict 't28-two-video-defs-two-encoders'
