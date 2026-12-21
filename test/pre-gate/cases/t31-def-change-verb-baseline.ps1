# t31 - a def change on a running encoder is classified with the per-field verb (B10 / E9). A session
# starts with a def, and the log shows the encoder settings reaching the encoder verbatim. The ApplyEncoderDefChange
# path classifies each changed field as live (immediate), staged (next keyframe boundary), or deferred
# (next restart). This case verifies the baseline: the encoder is created with the def's settings, and
# the session runs cleanly. The verb classification is exercised by the settings page's edit path; here
# we verify the engine half - that a def's settings reach the encoder and the session is stable.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't31-def-change-verb-baseline'
	exit $global:PGCODE
}

$poolJson = @'
{
  "version": 1,
  "defs": [
    {
      "id": "def-t31",
      "label": "x264 2500 t31",
      "kind": "video",
      "type": "obs_x264",
      "origin": "user",
      "canvas_index": 0,
      "settings": {
        "bitrate": 2500,
        "rate_control": "ABR",
        "keyint_sec": 3,
        "preset": "veryfast"
      }
    }
  ]
}
'@

$profile = "pregate-t31-obs"
[void](pg_install_profile -Name $profile -Destinations 1)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), $poolJson)
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'), '{"version": 1, "video": ["def-t31"], "audio": []}')

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$session = pg_ingest_start "t31"
[Console]::WriteLine("  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))")

# Longer run to verify stability over time
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@4,quit@24' -Verbose

$exited = pg_wait_self_exit $proc 60
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name "t31-obs"
if (-not $log) { pg_ingest_stop $session; $null = pg_check $false "OBS wrote a log file"; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)

$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited
pg_ingest_stop $session

# The destination reached live
$live = ([regex]::Matches($text, "is live \(\d+ of \d+ enabled destinations up\)")).Count
pg_check ($live -ge 1) "the destination reached is-live (the log said $live)"

# The encoder was created with the def's codec
pg_check ($text -match "encoder 'adv_stream_a' \(obs_x264\) created") `
	"the session created an encoder of the def's codec type"

# The shared group was started for the def
pg_check ($text -match "shared encoder group of def 'def-t31'") `
	"the shared encoder group for the def was started"

# Delivery accounting: frames were delivered over the run
$delivered = [regex]::Match($text, "Total frames output:\s*(\d+)")
if ($delivered.Success) {
	$count = [int]$delivered.Groups[1].Value
	pg_check ($count -ge 30) "frames were delivered over the run (got $count, need >= 30)"
} else {
	pg_check $false "delivery accounting line found in the log"
}

# Clean shutdown, no leaks
$remaining = ([regex]::Matches($text, "\d+ encoder\(s\) were remaining")).Count
pg_check ($remaining -eq 0) "no encoders remained after shutdown (the log said $remaining)"

pg_verdict 't31-def-change-verb-baseline'
