# t39 - no service call mutates encoder settings anywhere (E12). A destination with a def that names
# a bitrate higher than the service's ceiling encodes the typed value, not the clamped one. The log
# must show the advisory line and must NOT show any "service changed" or "ignoring service" lines.
# This is the widest behaviour change in the slice: every stream encodes what its settings say.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't39-no-service-clamping'
	exit $global:PGCODE
}

$poolJson = @'
{
  "version": 1,
  "defs": [
    {
      "id": "def-t39",
      "label": "x264 8000 t39",
      "kind": "video",
      "type": "obs_x264",
      "origin": "user",
      "canvas_index": 0,
      "settings": { "bitrate": 8000, "rate_control": "CBR" }
    }
  ]
}
'@

$profile = "pregate-t39-obs"
[void](pg_install_profile -Name $profile -Destinations 1)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), $poolJson)
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'), '{"version": 1, "video": ["def-t39"], "audio": []}')

# ApplyServiceSettings on - the old switch that used to trigger the clamp
$basicIni = Join-Path $dir 'basic.ini'
if (Test-Path $basicIni) {
	$ini = [System.IO.File]::ReadAllText($basicIni)
	if ($ini -notmatch "ApplyServiceSettings") {
		$ini = $ini -replace "\[AdvOut\]", "[AdvOut`nApplyServiceSettings=true"
		[System.IO.File]::WriteAllText($basicIni, $ini)
	}
}

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$session = pg_ingest_start "t39"
[Console]::WriteLine("  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))")

$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@4,quit@20' -Verbose

$exited = pg_wait_self_exit $proc 60
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name "t39-obs"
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

# The applied bitrate is the typed value (8000), not a clamped one
pg_check ($text -match "applied bitrate 8000 kb/s") `
	"the typed bitrate (8000 kb/s) reached the encoder, not a service-clamped value"

# The advisory line is present
pg_check ($text -match "service advises") `
	"the service's ceiling is printed as advice"

# NO mutation lines from the old mutator
pg_check (-not ($text -match "service changed the requested")) `
	"no 'service changed the requested' line (the mutator is gone)"
pg_check (-not ($text -match "User is ignoring service settings")) `
	"no 'ignoring service settings' warning (the old path is retired)"
pg_check (-not ($text -match "User is ignoring service bitrate limits")) `
	"no 'ignoring service bitrate limits' line (the old path is retired)"

pg_verdict 't39-no-service-clamping'
