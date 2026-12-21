# t29 - a def that names an unavailable encoder type refuses to start with a named reason (B10 / E4).
# The pool carries a def whose "type" names a codec no plugin on this machine provides. The destination
# must refuse to start, naming the codec, and the rest of the session (if any) goes up on its own.
# There is no silent fallback to the shared encoder.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't29-unavailable-encoder-refusal'
	exit $global:PGCODE
}

# A def that names a codec that does not exist on this system. "obs_nonexistent_codec" is guaranteed
# to be unavailable - it is not a real encoder plugin id.
$poolJson = @'
{
  "version": 1,
  "defs": [
    {
      "id": "def-t29-bad",
      "label": "nonexistent codec t29",
      "kind": "video",
      "type": "obs_nonexistent_codec",
      "origin": "user",
      "canvas_index": 0,
      "settings": { "bitrate": 2000, "rate_control": "ABR" }
    }
  ]
}
'@

$profile = "pregate-t29-obs"
[void](pg_install_profile -Name $profile -Destinations 1)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), $poolJson)
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'), '{"version": 1, "video": ["def-t29-bad"], "audio": []}')

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$session = pg_ingest_start "t29"
[Console]::WriteLine("  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))")

$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@4,quit@14' -Verbose

$exited = pg_wait_self_exit $proc 45
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name "t29-obs"
if (-not $log) { pg_ingest_stop $session; $null = pg_check $false "OBS wrote a log file"; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)

$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited
pg_ingest_stop $session

# The destination was refused - the log names the unavailable codec
pg_check ($text -match "not started.*obs_nonexistent_codec") `
	"the destination was refused, naming the unavailable codec"

# The refusal names the def id
pg_check ($text -match "def-t29-bad") `
	"the refusal names the def id"

# No encoder was created for the bad def
pg_check (-not ($text -match "encoder 'adv_stream_a' \(obs_nonexistent_codec\) created")) `
	"no encoder was created for the unavailable codec type"

# The destination did NOT reach live (it was refused)
$live = ([regex]::Matches($text, "is live \(\d+ of \d+ enabled destinations up\)")).Count
pg_check ($live -eq 0) "the refused destination did not reach is-live (the log said $live)"

# Clean shutdown, no leaks
$remaining = ([regex]::Matches($text, "\d+ encoder\(s\) were remaining")).Count
pg_check ($remaining -eq 0) "no encoders remained after shutdown (the log said $remaining)"

pg_verdict 't29-unavailable-encoder-refusal'
