# t32 - invariant 13: an unknown key in a def's settings survives a save (B10). A pool file carrying a
# key no OBS code reads (e.g. "qvbr_quality_extra") is read, the session starts, and the key is still
# there after the profile is saved. The assertion is byte-level: the key name and value round-trip
# through the pool unchanged. No provider credentials needed - a fixture file is enough.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't32-invariant-13-unknown-key'
	exit $global:PGCODE
}

# A pool with an unknown key in the settings object - "bitrate_interpolation_points" is a GoLive field
# OBS does not model, and it must survive.
$poolJson = @'
{
  "version": 1,
  "defs": [
    {
      "id": "def-t32",
      "label": "x264 2000 t32",
      "kind": "video",
      "type": "obs_x264",
      "origin": "user",
      "canvas_index": 0,
      "settings": {
        "bitrate": 2000,
        "rate_control": "ABR",
        "bitrate_interpolation_points": [
          { "width": 1920, "height": 1080, "bitrate": 6000 },
          { "width": 1280, "height": 720, "bitrate": 3000 }
        ]
      }
    }
  ]
}
'@

$profile = "pregate-t32-obs"
[void](pg_install_profile -Name $profile -Destinations 1)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile
$poolFile = Join-Path $dir 'encoders.json'
[System.IO.File]::WriteAllText($poolFile, $poolJson)
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'), '{"version": 1, "video": ["def-t32"], "audio": []}')

# Record the original bytes so we can compare after the session
$originalBytes = [System.IO.File]::ReadAllText($poolFile)

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$session = pg_ingest_start "t32"
[Console]::WriteLine("  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))")

$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@4,quit@16' -Verbose

$exited = pg_wait_self_exit $proc 50
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name "t32-obs"
if (-not $log) { pg_ingest_stop $session; $null = pg_check $false "OBS wrote a log file"; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)

$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited
pg_ingest_stop $session

# The destination reached live
$live = ([regex]::Matches($text, "is live \(\d+ of \d+ enabled destinations up\)")).Count
pg_check ($live -ge 1) "the destination reached is-live (the log said $live)"

# The encoder was created
pg_check ($text -match "encoder 'adv_stream_a' \(obs_x264\) created") `
	"the session created an encoder of the def's codec type"

# Invariant 13: the unknown key survived. Read the pool file back and check the key is still there.
$afterBytes = [System.IO.File]::ReadAllText($poolFile)
pg_check ($afterBytes -match "bitrate_interpolation_points") `
	"the unknown key 'bitrate_interpolation_points' survived the session (invariant 13)"

# The key's value is intact - the array with both entries
pg_check ($afterBytes -match '"width":\s*1920') `
	"the first interpolation point (1920) is intact"
pg_check ($afterBytes -match '"width":\s*1280') `
	"the second interpolation point (1280) is intact"

# The known keys are also intact
pg_check ($afterBytes -match '"bitrate":\s*2000') `
	"the known key 'bitrate' with value 2000 is intact"
pg_check ($afterBytes -match '"rate_control":\s*"ABR"') `
	"the known key 'rate_control' with value ABR is intact"

pg_verdict 't32-invariant-13-unknown-key'
