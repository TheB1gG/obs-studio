# t90 - the main-controls Normal / Res override pair moves the picture of a RUNNING connection.
#
# The card's second rescale row authors a definition's override picture (round 125 persisted it); this case
# measures the selector. Its promise is that the switch is LIVE: the encoder already uploading changes size,
# frame rate and filter, and the connection is never restarted - which is the difference between the feature
# and "edit the def and press Apply" (t24's restart-on-edit semantics, still asserted there).
#
# What it pins down:
#   - the session STARTS on the picture the card authored: a definition that ticks the override row and fills it
#     is encoded at 960x540/30 from the first frame (the create path reads the same rule the buttons do), while a
#     definition that ticks it and leaves it empty keeps its normal 640x360 - never the canvas;
#   - the create line names WHICH HALF of the definition armed the picture it was built with - the override row
#     for a, the rescale row for b - so a session log separates an authored card from an ignored one without the
#     reader opening the code, and an x264 def asks for no NVENC resize headroom at all;
#   - pressing Normal moves that live connection to 640x360 at 15 fps, read off the wire with ffprobe while OBS
#     is still streaming - the delivered effect, not a call the code made (AGENTS 9.14: a setter whose value the
#     encode ignores is worse than no field);
#   - pressing Res override moves it back to 960x540 at 30 fps, on the SAME connection: both directions are
#     live, and both recompute from the one authored state rather than from an undo stack that drifts;
#   - the switch is not a restart: libobs' own live-rescale line names the encoder it re-pointed, and the
#     ingest is never re-published, so a fix that quietly tore the connection down cannot pass;
#   - a connection whose definitions claim nothing REFUSES the override, in the sentence the user can act on,
#     and its wire does not move;
#   - the buttons' state line (armed / session_choice) is asserted at both stops, so a green over a widget that
#     never changed its mind is not possible;
#   - quit clean, no "were remaining" (AGENTS 3b).
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the gate runs the rundir binary"
	pg_verdict 't90-live-shape-buttons'
	exit $global:PGCODE
}

$profile = 'pregate-t90'
[void](pg_install_profile -Name $profile -Destinations 2)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile

# a runs the def that claims a second picture; b runs the def that ticks the override row and claims nothing,
# which is the state that must be refused rather than silently encoded at the canvas.
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), @'
{
  "version": 1,
  "defs": [
    { "id": "def-claim", "label": "normal 360p15, override 540p30", "kind": "video", "type": "obs_x264",
      "origin": "user", "canvas_index": 0,
      "width": 640, "height": 360,
      "framerate": { "numerator": 15, "denominator": 1 },
      "gpu_scale_type": "OBS_SCALE_BICUBIC",
      "settings": { "bitrate": 700, "rate_control": "CBR", "keyint_sec": 2 },
      "live_shape_override": true,
      "live_shape_width": 960, "live_shape_height": 540,
      "live_shape_framerate": { "numerator": 30, "denominator": 1 },
      "live_shape_gpu_scale_type": "OBS_SCALE_AREA" },
    { "id": "def-empty", "label": "normal 360p15, override ticked and empty", "kind": "video",
      "type": "obs_x264", "origin": "user", "canvas_index": 0,
      "width": 640, "height": 360,
      "framerate": { "numerator": 15, "denominator": 1 },
      "gpu_scale_type": "OBS_SCALE_BICUBIC",
      "settings": { "bitrate": 700, "rate_control": "CBR", "keyint_sec": 2 },
      "live_shape_override": true }
  ]
}
'@)
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'),
	"{`"version`":1,`"video`":[`"def-claim`"],`"audio`":[]}")
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_b.json'),
	"{`"version`":1,`"video`":[`"def-empty`"],`"audio`":[]}")

# Both cards own their service and ask for no ladder: this is the plain transport, the one the pair drives
# when a connection has definitions of its own. The multitrack route is the ladder's own machinery.
$ini = Join-Path $dir 'basic.ini'
$cur = [System.IO.File]::ReadAllText($ini)
$aAnchor = "[Stream-a]`nName=Primary`nEnabled=true`nFollowsProfileService=true"
pg_check $cur.Contains($aAnchor) 'the installed profile carries destination a'
$cur = $cur.Replace($aAnchor, ($aAnchor.Replace('FollowsProfileService=true', 'OwnService=true') +
	"`nEnableMultitrackVideo=false"))
$bAnchor = "[Stream-b]`nName=Backup`nEnabled=true`nOwnService=true"
pg_check $cur.Contains($bAnchor) 'the installed profile carries destination b'
$cur = $cur.Replace($bAnchor, ($bAnchor + "`nEnableMultitrackVideo=false"))
[System.IO.File]::WriteAllText($ini, $cur)

$session = pg_ingest_start -Case 't90' -Paths @('live/pregate-t90-key-a', 'live/pregate-t90-key-b')
$server = "rtmp://127.0.0.1:$($session.port)/live"
foreach ($d in @('a', 'b')) {
	[System.IO.File]::WriteAllText((Join-Path $dir "service_$d.json"),
		"{`"type`":`"rtmp_custom`",`"settings`":{`"server`":`"$server`",`"key`":`"pregate-t90-key-$d`"}}")
}

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names

# The card authors the override picture, so the session starts on it; the two presses then have to move the
# live connection off it and back. Each press is followed by the state line the pair prints. The times are the
# run's own clock, so the probes below wait for the press instead of racing it - the shape that keeps a slow
# start from turning a green run red.
$t0 = Get-Date
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions (
	'start@8,live-shape:0@50,live-shape-state:a@55,live-shape:1@110,live-shape-state:a@115,stop@145,quit@152')

function Wait-RunClock([double]$seconds)
{
	while (((Get-Date) - $t0).TotalSeconds -lt $seconds) {
		Start-Sleep -Milliseconds 250
	}
}

$live = pg_wait_live -LogsBefore $logsBefore -Want 2 -TimeoutSec 60
if ($live.note) { pg_say ('  note  ' + $live.note) }
pg_check $live.ok 'both destinations reached is-live while the run was up'

$root = "rtmp://127.0.0.1:$($session.port)"
$pathA = 'live/pregate-t90-key-a'
$pathB = 'live/pregate-t90-key-b'

# Read the way t18/t53 read it: no -select_streams (the rtmp demuxer answers nothing for that filter here), and
# the rows joined into one string before they are tested - PowerShell's -match on an array returns the matching
# ELEMENTS, which a bool parameter cannot take.
function Invoke-WireProbeUntil
{
	param([string]$Path, [string]$Expect, [int]$BudgetSec)

	$deadline = (Get-Date).AddSeconds($BudgetSec)
	$seen = ''
	while ((Get-Date) -lt $deadline) {
		$rows = @(& ffprobe -v error -rw_timeout 8000000 `
			-show_entries stream=codec_type,codec_name,width,height,r_frame_rate -of csv=p=0 `
			"$root/$Path" 2>$null)
		$rows = @($rows | Where-Object { "$_".Trim() -ne '' })
		$seen = $rows -join '|'
		if ($seen.Contains($Expect)) { return @{ ok = $true; rows = $seen } }
		Start-Sleep -Seconds 2
	}
	return @{ ok = $false; rows = $seen }
}

# A failure message that prints what the reader saw is the only way to tell a broken widget from a broken
# reader (AGENTS 8, rule 9) - so every wire verdict quotes the row it judged.
function First-Line([string]$haystack, [string]$needle)
{
	$hits = @($haystack -split "`n" | Select-String -SimpleMatch $needle)
	if (-not $hits.Count) { return '(no such line)' }
	return "$($hits[0])".Trim()
}

$ff = Get-Command ffprobe -ErrorAction SilentlyContinue
if (-not $ff) {
	pg_say '  note  ffprobe not found: the delivered pictures are unverified (the log lines check only)'
	pg_check $false 'ffprobe is on PATH so the wire is measured and not assumed'
} else {
	# 1. the picture the card authored: the session is built with the override half of the definition, so the
	#    first thing measured is that the create path reads the rule the buttons read (AGENTS 9.14: whichever
	#    path produces the encoder, one mechanism decides its shape).
	$started = Invoke-WireProbeUntil -Path $pathA -Expect '960,540' -BudgetSec 30
	pg_say "  note  wire at start: a '$($started.rows)'"
	pg_check $started.ok "the session starts on the card's override picture 960x540 (saw '$($started.rows)')"
	pg_check ($started.rows.Contains('30/1')) "and on the 30 fps that row claims (saw '$($started.rows)')"

	# The connection whose row is ticked and empty must be sitting on its normal picture, not on the canvas:
	# 1280x720 here would mean an empty claim reached the encoder as 0x0.
	$untouched = Invoke-WireProbeUntil -Path $pathB -Expect '640,360' -BudgetSec 15
	pg_say "  note  wire at start: b '$($untouched.rows)'"
	pg_check $untouched.ok "the empty claim keeps its normal 640x360 rather than running the canvas (saw '$($untouched.rows)')"

	# 2. Normal, pressed at t+50: the SAME connection has to change under the probe.
	Wait-RunClock 53
	$normal = Invoke-WireProbeUntil -Path $pathA -Expect '640,360' -BudgetSec 40
	pg_say "  note  wire after Normal: a '$($normal.rows)'"
	pg_check $normal.ok "Normal moves the live connection to its definition's own 640x360 (saw '$($normal.rows)')"
	pg_check ($normal.rows.Contains('15/1')) "and to the 15 fps that definition names, on the same connection (saw '$($normal.rows)')"

	# 3. Res override, pressed at t+110: the way back, again without a restart.
	Wait-RunClock 113
	$overridden = Invoke-WireProbeUntil -Path $pathA -Expect '960,540' -BudgetSec 40
	pg_say "  note  wire after Res override: a '$($overridden.rows)'"
	pg_check $overridden.ok "Res override moves it back to the claimed 960x540 on the same connection (saw '$($overridden.rows)')"
	pg_check ($overridden.rows.Contains('30/1')) "and to the claimed 30 fps again (saw '$($overridden.rows)')"

	# And the refusing connection never moved, across both presses.
	$bSide = Invoke-WireProbeUntil -Path $pathB -Expect '640,360' -BudgetSec 10
	pg_say "  note  wire after both presses: b '$($bSide.rows)'"
	pg_check $bSide.ok "the connection that claims nothing stayed on its normal 640x360 (saw '$($bSide.rows)')"
}

$exited = pg_wait_self_exit $proc 260
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2
pg_ingest_stop $session

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't90'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't90-live-shape-buttons'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)

pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# The create path read the same rule the buttons do: the encoder was BUILT with the card's override picture,
# named in the app's own words (t53 asserts this line's shape for the normal half).
$createLine = First-Line $text 'encoding 960x540 at 30 fps'
pg_check ($text -match 'encoding 960x540 at 30 fps, OBS_SCALE_AREA \(frame-rate divisor 1\)') `
	"the connection was created on the override picture, filter and divisor (line: $createLine)"

# Which half of the definition armed that picture is said out loud, not left to be inferred: the size and the
# rate are the same two numbers whether they came from the def's rescale row or from its override row, and a
# person reading a session afterwards cannot tell a card that was authored from a card that was ignored
# (AGENTS 9.11). So the create line names the half, and it names it on the line of the encoder it belongs to -
# pairing the phrase with the size is what stops a case being green over a run that attributed both halves to
# whichever destination got there first.
$provOverride = First-Line $text "the picture comes from the definition's override row"
pg_check ($text.Contains("the picture comes from the definition's override row") -and
	$provOverride.Contains('960x540') -and -not $provOverride.Contains('640x360')) `
	"the encoder built on the card's picture says so, on its own line (line: $provOverride)"
$provNormal = First-Line $text "the definition's own rescale row"
pg_check ($text.Contains("the picture comes from the definition's own rescale row") -and
	$provNormal.Contains('640x360') -and -not $provNormal.Contains('960x540')) `
	"and the encoder built on the definition's own picture says that, on its own line (line: $provNormal)"

# The NVENC resize headroom is that plugin's concern and nobody else's: an x264 def that can be switched asks
# for no buffers (EncoderShapeWriteResizeHeadroom). The hardware leg of this pair - the same fixture on
# obs_nvenc_h264_tex, asserting this line beside the plugin's own "resize headroom: user-specified max" - is
# the owed slice; this one only pins that the gate does not spray the keys at encoders that cannot read them.
pg_check (-not $text.Contains('reserves NVENC resize headroom')) `
	'a def that is not NVENC reserves no resize headroom'

# The pair's own words. These lines are program behaviour a person reads after a session, not scaffolding: each
# press names the destination, the picture it now runs, and that the running encoders were what moved.
pg_check ($text -match "live picture: destination 'a' now runs the normal picture on its running encoders") `
	'the Normal press moved a to its definition on the encoders that were already streaming'
pg_check ($text -match "live picture: destination 'a' now runs the override picture on its running encoders") `
	'the Res override press moved a back, on the same running encoders'
$refusal = First-Line $text "destination 'b' keeps the normal picture"
pg_check ($text -match "destination 'b' keeps the normal picture - no definition this connection runs claims an override picture") `
	"the empty claim is refused with the sentence that names what to fill (line: $refusal)"

# The mechanism, in libobs' own line: the setter re-pointed the encoder's mix while it was active. Without this
# the case could be satisfied by an encoder that had been quietly re-created.
pg_check ($text -match 'obs_encoder_set_scaled_size: live rescale for') `
	'the size moved by a live rebind of the encoder mix, not by a restart'

# What the plain transport asked each encoder for: size, the override's own filter, the divisor. The filter is
# asserted on its own channel because the picture would also move if only the size were honoured.
$moveLine = First-Line $text 'takes 960x540'
pg_check ($text -match 'live picture: encoder .+ takes 960x540, filter OBS_SCALE_AREA, frame-rate divisor 1 .at the next keyframe') `
	"the press states 960x540 with the override's own filter, staged on the keyframe grid (line: $moveLine)"
$backLine = First-Line $text 'takes 640x360'
pg_check ($text -match 'live picture: encoder .+ takes 640x360, filter OBS_SCALE_BICUBIC, frame-rate divisor 2 .at the next keyframe') `
	"the return states the definition's picture and divides the session rate on the grid too (line: $backLine)"

# The state the widgets show, read from the connection itself: a press that printed a line and left the state
# untouched cannot pass, and neither can a state that never reached the bar.
$stateOff = First-Line $text "state dest 'a': live=1 running=1 armed=0"
pg_check ($text -match "live picture state dest 'a': live=1 running=1 armed=0 session_choice=normal") `
	"the state after the Normal press reads the choice the session made (line: $stateOff)"
$stateOn = First-Line $text "state dest 'a': live=1 running=1 armed=1"
pg_check ($text -match "live picture state dest 'a': live=1 running=1 armed=1 session_choice=override") `
	"the state after the Res override press reads it back, on the same live connection (line: $stateOn)"

# The session-level sentence: one connection moved, one refused, and the counts say both.
$mixed = First-Line $text 'took the override picture, 1 refused'
pg_check ($text -match 'live picture: 1 connection\(s\) took the override picture, 1 refused') `
	"the session names both halves of a mixed press rather than only the success (line: $mixed)"

# The promise that this was not a restart, measured at the ingest: one publish per path for the whole run. A
# teardown-and-restart would satisfy every wire probe above and still be a different feature.
$ingestText = ''
try {
	$fs = [System.IO.File]::Open($session.log, 'Open', 'Read', 'ReadWrite')
	$sr = New-Object System.IO.StreamReader($fs)
	$ingestText = $sr.ReadToEnd()
	$sr.Dispose()
	$fs.Dispose()
} catch { $ingestText = '' }
$publishesA = ([regex]::Matches($ingestText,
	[regex]::Escape('[path ' + $pathA + '] stream is available and online'))).Count
$publishesB = ([regex]::Matches($ingestText,
	[regex]::Escape('[path ' + $pathB + '] stream is available and online'))).Count
pg_say "  note  ingest saw $publishesA publish(es) on a and $publishesB on b"
pg_check ($publishesA -le 1) "the two presses never re-published a (saw $publishesA publishes)"

pg_verdict 't90-live-shape-buttons'
exit $global:PGCODE
