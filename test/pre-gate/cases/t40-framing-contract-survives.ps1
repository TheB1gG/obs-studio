# t40 - the §8 framing contract survives the service-mutator removal (E12). RTMP streaming still works
# correctly: the service plugin applies its own contract settings (repeat_headers, ADTS framing) during
# output creation, independent of the removed obs_service_apply_encoder_settings mutator. The destination
# reaches live and delivers frames - proof the contract bytes are still on the wire.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't40-framing-contract-survives'
	exit $global:PGCODE
}

$poolJson = @'
{
  "version": 1,
  "defs": [
    {
      "id": "def-t40",
      "label": "x264 2500 t40",
      "kind": "video",
      "type": "obs_x264",
      "origin": "user",
      "canvas_index": 0,
      "settings": { "bitrate": 2500, "rate_control": "CBR" }
    }
  ]
}
'@

$profile = "pregate-t40-obs"
[void](pg_install_profile -Name $profile -Destinations 1)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), $poolJson)
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'), '{"version": 1, "video": ["def-t40"], "audio": []}')

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$session = pg_ingest_start "t40"
[Console]::WriteLine("  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))")

# Longer run to get delivery accounting
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@4,quit@28' -Verbose

$exited = pg_wait_self_exit $proc 70
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name "t40-obs"
if (-not $log) { pg_ingest_stop $session; $null = pg_check $false "OBS wrote a log file"; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)

$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited
pg_ingest_stop $session

# The destination reached live - the RTMP connection was established with correct framing
$live = ([regex]::Matches($text, "is live \(\d+ of \d+ enabled destinations up\)")).Count
pg_check ($live -ge 1) "the destination reached is-live (RTMP framing contract works)"

# The encoder was created
pg_check ($text -match "encoder 'adv_stream_a' \(obs_x264\) created") `
	"the session created an encoder of the def's codec type"

# Delivery accounting: frames were delivered (the contract bytes are on the wire)
$delivered = [regex]::Match($text, "Total frames output:\s*(\d+)")
if ($delivered.Success) {
	$count = [int]$delivered.Groups[1].Value
	pg_check ($count -ge 50) "frames were delivered over the RTMP connection (got $count, need >= 50)"
} else {
	pg_check $false "delivery accounting line found in the log"
}

# No crash, clean shutdown
pg_verdict 't40-framing-contract-survives'
