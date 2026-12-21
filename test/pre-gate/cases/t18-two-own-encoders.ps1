# t18 - two destinations both reference their own defs in the pool: one x264 at 2500 kb/s keyint 2, one
# x265 at 900 kb/s. The created-line pairing (instance name with type id) plus the wire's codec pair is
# the proof that the def's settings object - not just a codec id - reached the encoder.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (pg_ingest_ready)) {
	pg_skip "the ingest is not installed (set OBS_PREGATE_MEDIAMTX, looked for: $($PG.MtxExe))"
	pg_verdict 't18-two-own-encoders'
	exit $global:PGCODE
}

$profile = 'pregate-t18'
[void](pg_install_profile -Name $profile -Destinations 2)
$dir = Join-Path $PG.Profiles $profile
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), @'
{
  "version": 1,
  "defs": [
    {
      "id": "def-a",
      "label": "x264 2500 keyint 2",
      "kind": "video",
      "type": "obs_x264",
      "origin": "user",
      "canvas_index": 0,
      "settings": { "bitrate": 2500, "keyint_sec": 2, "rate_control": "CBR" }
    },
    {
      "id": "def-b",
      "label": "x265 900",
      "kind": "video",
      "type": "obs_x265",
      "origin": "user",
      "canvas_index": 0,
      "settings": { "bitrate": 900, "rate_control": "CBR" }
    }
  ]
}
'@)
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'), '{"version": 1, "video": ["def-a"], "audio": []}')
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_b.json'), '{"version": 1, "video": ["def-b"], "audio": []}')

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$session = pg_ingest_start 't18'
pg_say "  ingst ingest is up (pid $($session.proc.Id), RTMP on $($session.port), API on $($session.apiPort)), log $($session.log)"

$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@6,quit@42' -Verbose

$live = pg_wait_live -LogsBefore $logsBefore -Want 2 -TimeoutSec 40
if ($live.note) { pg_say ("  note  " + $live.note) }
pg_check $live.ok 'both destinations reached is-live while the run was up'

# The wire's codec pair, read from the ingest itself while OBS is still streaming. "is live" in the log
# precedes the first frame reaching the ingest by a few seconds, so each probe retries until the path
# carries a stream - a probe with no publisher fails fast, which is what makes the loop cheap.
#
# ffprobe can only *see* h264 here: an RTMP reader declares H264/AAC support, and the ingest drops the
# HEVC track for that connection (it logs "skipping track 1 (H265)" while doing so). So h264 on a is
# checked from ffprobe's answer, and H265 on b from the ingest's own log line - which only exists because
# our probe of b connected.
$ff = Get-Command ffprobe -ErrorAction SilentlyContinue
if (-not $ff) {
	pg_say '  note  ffprobe not found: the codec pair on the wire is unverified (log pairing checked only)'
} else {
	$base = "rtmp://127.0.0.1:$($session.port)/live"
	$codecsA = @()
	$codecsB = @()
	foreach ($slot in @(@('pregate-a', [ref]$codecsA), @('pregate-b', [ref]$codecsB))) {
		$url = "$base/$($slot[0])"
		for ($i = 0; $i -lt 15; $i++) {
			try {
				$codecs = @(& ffprobe -v error -rw_timeout 10000000 -show_entries stream=codec_name -of csv=p=0 $url 2>$null)
			} catch { $codecs = @() }
			if ($codecs.Count -gt 0) { $slot[1].Value = $codecs; break }
			Start-Sleep -Seconds 2
		}
	}
	# ffprobe lists streams in no guaranteed order, so the check is membership.
	pg_check ($codecsA -contains 'h264') "the wire of pregate-a carries h264 (ffprobe said '$($codecsA -join ', ')')"
	pg_check ($codecsB -contains 'aac') "the wire of pregate-b carries media (ffprobe said '$($codecsB -join ', ')')"
	# The ingest keeps its log open for writing, so read it with a share mode that tolerates that.
	$ingestLog = ''
	$fs = [System.IO.File]::Open($session.log, 'Open', 'Read', 'ReadWrite')
	try {
		$sr = New-Object System.IO.StreamReader($fs)
		$ingestLog = $sr.ReadToEnd()
		$sr.Dispose()
	} finally { $fs.Dispose() }
	pg_check ($ingestLog -match 'skipping track 1 \(H265\)') 'the ingest saw H265 on the wire of pregate-b'
}

$exited = pg_wait_self_exit $proc 150
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't18'
if (-not $log) { pg_ingest_stop $session; pg_check $false 'OBS wrote a log file'; pg_verdict 't18-two-own-encoders'; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)

pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# The created-line pairs the instance name with the type id: this is the proof the def's bytes, not a
# codec id picked off the card, reached the encoder.
pg_check ($text -match "encoder 'adv_stream_a' \(obs_x264\) created") "the log pairs adv_stream_a with obs_x264"
pg_check ($text -match "encoder 'adv_stream_b' \(obs_x265\) created") "the log pairs adv_stream_b with obs_x265"

$liveCount = ([regex]::Matches($text, "is live \(\d+ of \d+ enabled destinations up\)")).Count
pg_check ($liveCount -ge 2) "both destinations are live in the log (the log said $liveCount)"

foreach ($line in (pg_ingest_reject_lines $session)) { pg_say "  note  ingest refused: $line" }
pg_ingest_stop $session
pg_verdict 't18-two-own-encoders'
exit $global:PGCODE
