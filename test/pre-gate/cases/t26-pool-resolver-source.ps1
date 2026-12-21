# t26 - the pool is the resolver's source (B12 / E10). A destination whose reference file names defs
# in the pool encodes what the defs say: the resolver reads the pool, resolves the ids, and builds the
# encoder from the def's settings verbatim. This is the engine half of the pool editor: the UI (U11)
# edits the pool, and this case proves that what the pool says is what reaches the wire.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't26-pool-resolver-source'
	exit $global:PGCODE
}

$poolJson = @'
{
  "version": 1,
  "defs": [
    {
      "id": "def-t26-video",
      "label": "x264 3000 t26",
      "kind": "video",
      "type": "obs_x264",
      "origin": "user",
      "canvas_index": 0,
      "settings": { "bitrate": 3000, "rate_control": "ABR" }
    },
    {
      "id": "def-t26-audio",
      "label": "AAC 192k t26",
      "kind": "audio",
      "type": "aac_encoder",
      "origin": "user",
      "settings": { "bitrate": 192 }
    }
  ]
}
'@

$profile = "pregate-t26-obs"
[void](pg_install_profile -Name $profile -Destinations 1)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), $poolJson)
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'), '{"version": 1, "video": ["def-t26-video"], "audio": ["def-t26-audio"]}')

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$session = pg_ingest_start "t26"
[Console]::WriteLine("  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))")

$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@4,quit@18' -Verbose

$exited = pg_wait_self_exit $proc 55
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name "t26-obs"
if (-not $log) { pg_ingest_stop $session; $null = pg_check $false "OBS wrote a log file"; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)

$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited
pg_ingest_stop $session

# The destination reached live
$live = ([regex]::Matches($text, "is live \(\d+ of \d+ enabled destinations up\)")).Count
pg_check ($live -ge 1) "the destination reached is-live (the log said $live)"

# The video encoder was created from the pool def's settings
pg_check ($text -match "encoder 'adv_stream_a' \(obs_x264\) created") `
	"the video encoder was created from the pool def's codec type"

# The shared group names the def - proof the resolver read the pool
pg_check ($text -match "shared encoder group of def 'def-t26-video'") `
	"the resolver resolved the reference through the pool (def id named in the group)"

# The typed bitrate from the def reached the encoder
pg_check ($text -match "applied bitrate 3000 kb/s") `
	"the def's bitrate (3000 kb/s) reached the encoder"

# Clean shutdown, no leaks
$remaining = ([regex]::Matches($text, "\d+ encoder\(s\) were remaining")).Count
pg_check ($remaining -eq 0) "no encoders remained after shutdown (the log said $remaining)"

pg_verdict 't26-pool-resolver-source'
