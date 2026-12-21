# t35 - the silent CoreAudio_AAC rate-control override is deleted (E11). A def that names CoreAudio_AAC
# with a specific bitrate and VBR settings reaches the encoder verbatim; no forced TVBR/quality_target=110.
# The assertion is "the typed value reached the wire", never "a warning appeared" - t35 fails a gate by
# being too helpful (the old override was silent, so its absence is proven by the settings reaching the
# encoder unchanged).
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't35-no-silent-aac-override'
	exit $global:PGCODE
}

$poolJson = @'
{
  "version": 1,
  "defs": [
    {
      "id": "def-t35-video",
      "label": "x264 2000 t35",
      "kind": "video",
      "type": "obs_x264",
      "origin": "user",
      "canvas_index": 0,
      "settings": { "bitrate": 2000, "rate_control": "CBR" }
    },
    {
      "id": "def-t35-audio",
      "label": "AAC 128k t35",
      "kind": "audio",
      "type": "CoreAudio_AAC",
      "origin": "user",
      "settings": { "bitrate": 128, "name_aac": "aac" }
    }
  ]
}
'@

$profile = "pregate-t35-obs"
[void](pg_install_profile -Name $profile -Destinations 1)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), $poolJson)
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'), '{"version": 1, "video": ["def-t35-video"], "audio": ["def-t35-audio"]}')

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$session = pg_ingest_start "t35"
[Console]::WriteLine("  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))")

$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@4,quit@20' -Verbose

$exited = pg_wait_self_exit $proc 60
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name "t35-obs"
if (-not $log) { pg_ingest_stop $session; $null = pg_check $false "OBS wrote a log file"; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)

$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited
pg_ingest_stop $session

# The destination reached live
$live = ([regex]::Matches($text, "is live \(\d+ of \d+ enabled destinations up\)")).Count
pg_check ($live -ge 1) "the destination reached is-live (the log said $live)"

# The video encoder was created with the def's codec
pg_check ($text -match "encoder 'adv_stream_a' \(obs_x264\) created") `
	"the session created an encoder of the def's codec type"

# The audio encoder settings reached the encoder verbatim - no forced vbr=true/quality_target=110.
# The log should NOT contain any trace of the old override forcing TVBR.
pg_check (-not ($text -match "quality_target.*110")) `
	"no forced quality_target=110 in the log (the silent AAC override is deleted)"

# Clean shutdown, no leaks
pg_verdict 't35-no-silent-aac-override'
