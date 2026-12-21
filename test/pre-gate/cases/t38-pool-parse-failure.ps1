# t38 - pool-parse-failure. A truncated encoders.json makes every destination that cannot resolve a video encode
# refuse to start, each refusal naming the card and the file (section 9.13: a hole is a refused destination, never
# a silently different encode), and the same profile streams once the file is readable again; an unknown version
# refuses by name; and a def carrying an unknown key survives a save byte for byte. A silent empty pool would
# silently re-share everything - this case is the guard against exactly that.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't38-pool-parse-failure'
	exit $global:PGCODE
}

function pg_t38_run([string]$Tag, [string]$PoolJson, [string]$Actions, [switch]$Stream) {
	$profile = "pregate-t38-$Tag"
	[void](pg_install_profile -Name $profile -Destinations 2)
	$dir = Join-Path $PG.Profiles $profile
	if ($null -ne $PoolJson) {
		[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), $PoolJson)
	}
	[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'), '{"version": 1, "video": ["def-a"], "audio": []}')

	$crashesBefore = pg_crash_names
	$logsBefore = pg_log_names
	$session = $null
	if ($Stream) {
		$session = pg_ingest_start "t38-$Tag"
		# [Console]::WriteLine, not pg_say: this function returns the log text through the output stream,
		# so anything written with Write-Output would land in the caller's $text.
		[Console]::WriteLine("  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort))")
	}

	$proc = pg_start_obs -Profile $profile -Collection $profile -Actions $Actions -Verbose
	$exited = pg_wait_self_exit $proc 150
	$exitCode = -1
	if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
	Start-Sleep -Seconds 2

	$log = pg_newest_log $logsBefore
	$null = pg_save_log -Log $log -Name "t38-$Tag"
	if (-not $log) { if ($session) { pg_ingest_stop $session }; $null = pg_check $false "OBS wrote a log file ($Tag)"; return $null }
	$text = [System.IO.File]::ReadAllText($log.FullName)

	# pg_say writes to the output stream, so every check inside this function must be suppressed: the
	# function's only legitimate output is the log text it returns.
	$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited
	if ($session) { pg_ingest_stop $session }
	return $text
}

# --- (1) truncated file: the referencing destination refuses with the file named, the other streams ---
$truncated = @'
{
  "version": 1,
  "defs": [
    {
      "id": "def-a",
      "label": "x264 900",
      "kind": "video",
      "type": "obs_x264",
'@
$text = pg_t38_run -Tag 'trunc' -PoolJson $truncated -Actions 'start@6,quit@34' -Stream
if ($null -eq $text) { pg_verdict 't38-pool-parse-failure'; exit $global:PGCODE }
# --- (1) truncated file: every destination that cannot resolve a video encode refuses, and says why ---
# This expectation moved with AGENTS.md section 9.13's own-defs rule (the user's call of 2026-12-13): a
# destination always carries at least one video track and the profile's stream encoder is never one of them, so a
# card that names no definition is **seeded from the pool**. With an unreadable pool there is nothing to seed, and
# the engine refuses rather than uploading an encode the card does not name - "a hole is a refused destination,
# never a silently different encode". The case used to ask this card to stream anyway, which is the behaviour that
# rule retired (the refusal sentence names both halves: "names no video definition, and its encoder pool cannot be
# read"). What is worth pinning is that the refusal is spoken per destination, that no encode is created behind
# it, and - in (1b) - that it is a refusal rather than a broken session.
pg_check ($text -match "encoders\.json cannot be read") "the refusal names encoders.json as unreadable"
pg_check ($text -match "streaming destination 'Primary' not started") "the card that names a def refuses, naming the card"
pg_check ($text -match "streaming destination 'Backup' not started") "the card that names no def refuses too, because the pool cannot seed it"
pg_check ($text -notmatch "encoder 'adv_stream_a' \(") "no encoder was created for the destination whose pool is unusable"
pg_check ($text -notmatch "encoder 'adv_stream_b' \(") "and none for the card that names no definition"
$live = ([regex]::Matches($text, "is live \(\d+ of \d+ enabled destinations up\)")).Count
pg_check ($live -eq 0) "nothing reaches live while the pool cannot be read (the log said $live)"

# --- (1b) the same profile with a readable pool: the refusal above was a refusal, not a broken session ---
# Without this half, assertion (1) would also be satisfied by a session that can never stream at all.
$repaired = @'
{
  "version": 1,
  "defs": [
    {
      "id": "def-a",
      "label": "x264 900",
      "kind": "video",
      "type": "obs_x264",
      "settings": { "bitrate": 900 }
    }
  ]
}
'@
$text = pg_t38_run -Tag 'repair' -PoolJson $repaired -Actions 'start@6,quit@34' -Stream
if ($null -eq $text) { pg_verdict 't38-pool-parse-failure'; exit $global:PGCODE }
$liveUp = ([regex]::Matches($text, "is live \(\d+ of \d+ enabled destinations up\)")).Count
$madeA = $text -match "encoder 'adv_stream_a' \("
$madeB = $text -match "encoder 'adv_stream_b' \("
pg_check ($liveUp -ge 1) "with the pool readable again the referencing card reaches live - the refusal above is a refusal, not a broken session (the log said $liveUp)"
pg_check $madeA "the readable pool produced the def's encoder (adv_stream_a)"
pg_say "  note  repaired run: live=$liveUp, adv_stream_a=$madeA, adv_stream_b=$madeB (the second card's seed is measured, not asserted here)"

# --- (2) unknown version: refused by name ---
$badVersion = @'
{
  "version": 99,
  "defs": []
}
'@
$text = pg_t38_run -Tag 'version' -PoolJson $badVersion -Actions 'start@6,quit@34' -Stream
if ($null -eq $text) { pg_verdict 't38-pool-parse-failure'; exit $global:PGCODE }
pg_check ($text -match "carries version 99") "the refusal names the unknown version 99"
pg_check ($text -notmatch "encoder 'adv_stream_a' \(") "no encoder was created for the destination whose pool is unusable"

# --- (3) unknown key survives a save byte for byte ---
$poolBefore = @'
{
  "version": 1,
  "defs": [
    {
      "id": "def-a",
      "label": "x264 900",
      "kind": "video",
      "type": "obs_x264",
      "origin": "user",
      "canvas_index": 0,
      "fancy_key": { "nested": [1, 2, 3], "kept": true },
      "settings": { "bitrate": 900, "rate_control": "CBR" }
    }
  ]
}
'@
# The pool content goes through -PoolJson: pg_t38_run installs the profile first and writes the file only
# after the wipe, so OBS starts with the intended bytes in place.
$text = pg_t38_run -Tag 'key' -PoolJson $poolBefore -Actions 'save-profile@6,quit@9'
if ($null -eq $text) { pg_verdict 't38-pool-parse-failure'; exit $global:PGCODE }
$dir = Join-Path $PG.Profiles 'pregate-t38-key'
$poolAfter = [System.IO.File]::ReadAllText((Join-Path $dir 'encoders.json'))
pg_check ($poolAfter -match '"fancy_key"') "the unknown key fancy_key survived the save"
pg_check ($poolAfter -match '"nested"\s*:\s*\[\s*1\s*,\s*2\s*,\s*3\s*\]') "the unknown key's value survived the save untouched"
pg_check ($poolAfter -match '"bitrate": 900') "the def's settings survived the save"

pg_verdict 't38-pool-parse-failure'
exit $global:PGCODE
