# t22 - encoder validation at start. Two sub-cases:
#   (1) a def that names an encoder type no plugin provides is refused at start, naming the codec.
#   (2) a def with CQP rate control gets the "bitrate does not mean what CBR does" warning in the log.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't22-encoder-validation'
	exit $global:PGCODE
}

# --- (1) unavailable encoder type: refused at start ---
$poolBad = @'
{
  "version": 1,
  "defs": [
    {
      "id": "def-bad",
      "label": "nonexistent codec",
      "kind": "video",
      "type": "obs_nonexistent_encoder_xyz",
      "origin": "user",
      "canvas_index": 0,
      "settings": { "bitrate": 1000, "rate_control": "CBR" }
    }
  ]
}
'@

$profile = "pregate-t22-bad"
[void](pg_install_profile -Name $profile -Destinations 1)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), $poolBad)
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'), '{"version": 1, "video": ["def-bad"], "audio": []}')

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$session = pg_ingest_start "t22-bad"
[Console]::WriteLine("  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))")

$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@4,quit@16' -Verbose

$exited = pg_wait_self_exit $proc 45
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name "t22-bad"
if (-not $log) { pg_ingest_stop $session; $null = pg_check $false "OBS wrote a log file (bad)"; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)

$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited
pg_ingest_stop $session

pg_check ($text -match "not started.*obs_nonexistent_encoder_xyz") `
	"the unavailable encoder type was refused at start, naming the codec"
pg_check ($text -notmatch "is live \(\d+ of \d+") `
	"no destination reached is-live (the encoder could not be created)"

# --- (2) CQP rate control: the warning is logged ---
$poolCqp = @'
{
  "version": 1,
  "defs": [
    {
      "id": "def-cqp",
      "label": "x264 CQP",
      "kind": "video",
      "type": "obs_x264",
      "origin": "user",
      "canvas_index": 0,
      "settings": { "bitrate": 2000, "rate_control": "CQP", "cqp_level": 20 }
    }
  ]
}
'@

$profile2 = "pregate-t22-cqp"
[void](pg_install_profile -Name $profile2 -Destinations 1)
[void](pg_install_collection -Name $profile2)
$dir2 = Join-Path $PG.Profiles $profile2
[System.IO.File]::WriteAllText((Join-Path $dir2 'encoders.json'), $poolCqp)
[System.IO.File]::WriteAllText((Join-Path $dir2 'stream_encoder_a.json'), '{"version": 1, "video": ["def-cqp"], "audio": []}')

$crashesBefore2 = pg_crash_names
$logsBefore2 = pg_log_names
$session2 = pg_ingest_start "t22-cqp"
[Console]::WriteLine("  ingst ingest is up (pid $($session2.proc.Id), RTMP on $($session2.port))")

$proc2 = pg_start_obs -Profile $profile2 -Collection $profile2 -Actions 'start@4,quit@20' -Verbose

$exited2 = pg_wait_self_exit $proc2 60
$exitCode2 = -1
if ($exited2) { try { $exitCode2 = $proc2.ExitCode } catch { $exitCode2 = -1 } } else { try { $proc2.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log2 = pg_newest_log $logsBefore2
$null = pg_save_log -Log $log2 -Name "t22-cqp"
if (-not $log2) { pg_ingest_stop $session2; $null = pg_check $false "OBS wrote a log file (cqp)"; exit $global:PGCODE }
$text2 = [System.IO.File]::ReadAllText($log2.FullName)

$null = pg_check_shutdown -logText $text2 -crashes (pg_new_crashes $crashesBefore2) -exitCode $exitCode2 -selfExited $exited2
pg_ingest_stop $session2

pg_check ($text2 -match "rate control 'CQP'.*does not mean what a CBR/VBR/ABR encoder") `
	"the CQP rate control warning was logged"
$live = ([regex]::Matches($text2, "is live \(\d+ of \d+ enabled destinations up\)")).Count
pg_check ($live -ge 1) "the CQP destination still started (the warning is advisory, not a refusal)"

pg_verdict 't22-encoder-validation'
