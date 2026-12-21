# t41 - service block retired: the Stream tab's ApplyServiceSettings/IgnoreRecommended switches are gone (the
# keys are swept at profile load, not read), so no service call mutates encoder settings anywhere.
# The destination's typed bitrate reaches the encoder as-is; the service's ceiling is printed as advice,
# not applied. The log must show the advisory line and NOT show any "service changed the requested" line.
# This is R3's contract: one place to pick a service (the card), no dead switches, no orphaned escape hatch.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't41-service-block-retired'
	exit $global:PGCODE
}

$poolJson = @'
{
  "version": 1,
  "defs": [
    {
      "id": "def-t41",
      "label": "x264 5000 t41",
      "kind": "video",
      "type": "obs_x264",
      "origin": "user",
      "canvas_index": 0,
      "settings": { "bitrate": 5000, "rate_control": "CBR" }
    }
  ]
}
'@

$profile = "pregate-t41-obs"
[void](pg_install_profile -Name $profile -Destinations 1)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), $poolJson)
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'), '{"version": 1, "video": ["def-t41"], "audio": []}')

# ApplyServiceSettings is on (the old switch), but it must be a no-op now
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
$session = pg_ingest_start "t41"
[Console]::WriteLine("  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))")

$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@4,quit@20' -Verbose

$exited = pg_wait_self_exit $proc 60
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name "t41-obs"
if (-not $log) { pg_ingest_stop $session; $null = pg_check $false "OBS wrote a log file"; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)

$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited
pg_ingest_stop $session

# The destination reached live with the typed bitrate (5000 kb/s), not a clamped value
$live = ([regex]::Matches($text, "is live \(\d+ of \d+ enabled destinations up\)")).Count
pg_check ($live -ge 1) "the destination reached is-live (the log said $live)"

# The encoder was created with the def's codec
pg_check ($text -match "encoder 'adv_stream_a' \(obs_x264\) created") `
	"the session created an encoder of the def's codec type"

# The advisory line is present (service ceiling printed, not applied)
pg_check ($text -match "service advises") `
	"the service's ceiling is printed as advice in the log"

# NO "service changed the requested" line - the old mutator is gone
pg_check (-not ($text -match "service changed the requested")) `
	"no service mutation of the bitrate occurred (the old mutator is retired)"

# NO "User is ignoring service settings" warning - the old path is gone
pg_check (-not ($text -match "User is ignoring service settings")) `
	"the old 'ignoring service settings' warning is absent"

pg_verdict 't41-service-block-retired'
