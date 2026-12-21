# t33 - pool-reference integrity. (a) a destination whose reference file names a def that is not in the
# pool refuses to start with the id named, while its sibling on a valid def streams normally; the log
# must never say "using profile defaults" - there is no silent fallback. The multi-slot halves of the
# plan's t33 (one def at two slots) join this case when the track-set step attaches more than one slot.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't33-pool-reference-integrity'
	exit $global:PGCODE
}

$profile = 'pregate-t33'
[void](pg_install_profile -Name $profile -Destinations 2)
$dir = Join-Path $PG.Profiles $profile
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), @'
{
  "version": 1,
  "defs": [
    {
      "id": "def-b",
      "label": "x264 900",
      "kind": "video",
      "type": "obs_x264",
      "origin": "user",
      "canvas_index": 0,
      "settings": { "bitrate": 900, "rate_control": "CBR" }
    }
  ]
}
'@)
# destination b references a third id that the pool does not carry; a (the primary) names a valid def
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'), '{"version": 1, "video": ["def-b"], "audio": []}')
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_b.json'), '{"version": 1, "video": ["def-missing"], "audio": []}')

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$session = pg_ingest_start 't33'
pg_say "  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort)), log $($session.log)"

$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@6,quit@34' -Verbose

$exited = pg_wait_self_exit $proc 150
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't33'
if (-not $log) { pg_ingest_stop $session; pg_check $false 'OBS wrote a log file'; pg_verdict 't33-pool-reference-integrity'; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)

pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# (a) the refusal names the dangling id, and nothing is created for that destination
pg_check ($text -match "def-missing") "the refusal names the dangling id def-missing"
pg_check ($text -notmatch "encoder 'adv_stream_b' \(") "no encoder object was created for the refused destination"
# ...while the sibling on a valid def streams normally, on an encoder built from its def
$live = ([regex]::Matches($text, "is live \(\d+ of \d+ enabled destinations up\)")).Count
pg_check ($live -ge 1) "the sibling destination reached is-live (the log said $live)"
pg_check ($text -match "encoder 'adv_stream_a' \(obs_x264\) created") "the sibling's encoder was created from its def"
# and there is no silent fallback to the profile's shared encoder
pg_check ($text -notmatch "using profile defaults") "the log never says using profile defaults"

foreach ($line in (pg_ingest_reject_lines $session)) { pg_say "  note  ingest refused: $line" }
pg_ingest_stop $session
pg_verdict 't33-pool-reference-integrity'
exit $global:PGCODE
