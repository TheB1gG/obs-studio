# t19 - shared group. Two destinations that reference the same encoder def must run on ONE encoder:
# the group starts once, the second consumer joins it (no second create), both paths publish, and the
# group is torn down when the last consumer stops - nothing left over at quit.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't19-shared-group-one-encoder'
	exit $global:PGCODE
}

$profile = 'pregate-t19'
[void](pg_install_profile -Name $profile -Destinations 2)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), @'
{
  "version": 1,
  "defs": [
    {
      "id": "def-a",
      "label": "x264 900 shared",
      "kind": "video",
      "type": "obs_x264",
      "origin": "user",
      "canvas_index": 0,
      "settings": { "bitrate": 900, "rate_control": "CBR" }
    }
  ]
}
'@)
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'), '{"version": 1, "video": ["def-a"], "audio": []}')
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_b.json'), '{"version": 1, "video": ["def-a"], "audio": []}')

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$session = pg_ingest_start 't19'
pg_say "  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort)), log $($session.log)"

$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@6,quit@42' -Verbose

$live = pg_wait_live -LogsBefore $logsBefore -Want 2 -TimeoutSec 40
if ($live.note) { pg_say ("  note  " + $live.note) }
pg_check $live.ok 'both destinations reached is-live while the run was up'

$exited = pg_wait_self_exit $proc 150
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't19'
if (-not $log) { pg_ingest_stop $session; pg_check $false 'OBS wrote a log file'; pg_verdict 't19-shared-group-one-encoder'; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)

pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# One group, one encoder: the first consumer starts it, the second joins instead of creating.
pg_check ($text -match "starts the shared encoder group of def 'def-a'") "the first destination started the shared group"
pg_check ($text -match "joins the shared encoder group of def 'def-a' \(2 consumers\)") "the second destination joined the group"
$creates = ([regex]::Matches($text, "encoder 'adv_stream_[ab]' \(obs_x264\) created")).Count
pg_check ($creates -eq 1) "exactly one encoder was created for the two destinations (the log said $creates)"
# The shared video encoder is gone at shutdown. On a quit-while-streaming run the group map dies with the
# AdvancedOutput object (no explicit teardown line), so the observable proof is the encoder's own destroyed
# line - paired with the no-leftover-objects check above, that is the group being torn down.
pg_check ($text -match "encoder 'adv_stream_a' destroyed") "the shared group's encoder was torn down at shutdown"

$liveCount = ([regex]::Matches($text, "is live \(\d+ of \d+ enabled destinations up\)")).Count
pg_check ($liveCount -ge 2) "both destinations are live in the log (the log said $liveCount)"

foreach ($line in (pg_ingest_reject_lines $session)) { pg_say "  note  ingest refused: $line" }
pg_ingest_stop $session
pg_verdict 't19-shared-group-one-encoder'
exit $global:PGCODE
