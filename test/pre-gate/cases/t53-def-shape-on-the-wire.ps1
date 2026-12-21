# t53 - a def's rendition shape reaches the encoder and the wire (B1, the engine half).
#
# A def has carried the provider's shape fields - width, height, framerate, gpu_scale_type, format,
# colorspace, range - since the pool was built, and they are edited through the definition's own property
# form in the encoder-definitions pane. (The fixed destDefWidth_/destCodec* widget names this header once
# quoted went with the card block that carried them; nothing defines them, and this case reads the wire, not
# a widget - which is why they are named here rather than driven. The plain
# per-destination path applied **the profile's** rescale instead: CreateDestinationVideoEncoder and
# AcquireSharedEncoder read AdvOut/RescaleRes and never looked at the def, so a def that named 640x360
# encoded at the canvas. t50 already ships defs that carry shapes and passed while the sizes were ignored -
# which is exactly the gap this case closes.
#
# What it pins down:
#   - **the size a def names is the size on the wire**: ffprobe of a's path says 640x360, not 1280x720. The
#     measurement is the delivered stream, not a call the code made;
#   - **a def that names no shape keeps the profile's picture**: b's path is 1280x720 with divisor 1 - the
#     pre-B1 behaviour, asserted rather than assumed;
#   - **the frame rate divides the session's** the way a ladder row's does: 15 fps from a 30 fps canvas is
#     divisor 2, and the log says so. The arithmetic lives in EncoderShapeFrameRateDivisor, shared with
#     MultitrackVideoOutput's closest_divisor, so one rendition cannot be two rates by path;
#   - **a shape above the canvas is said out loud**: the encoder named 1920x1080 over a 1280x720 canvas and
#     the log carries the warning, because a number the app cannot honour has to be visible;
#   - **the reuse the pool promises**: c's slot one names the same def as a's, so the log shows it *joining*
#     a's group with two consumers - one encode, two connections. That is the fact the card's match row
#     (B2/B3) will print, and the reason a rendition shared between destinations matters at all;
#   - **the accounting**: pg_check_shutdown clean. A scaled encoder is still one object handed back on the
#     key it joined (AGENTS 3b), and OBS quits by itself (AGENTS 3, 6).
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the gate runs the rundir binary"
	pg_verdict 't53-def-shape-on-the-wire'
	exit $global:PGCODE
}

$profile = 'pregate-t53'
[void](pg_install_profile -Name $profile -Destinations 3)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile

# Three defs: one that names a small rendition at a rate the canvas must be divided for, one that names no
# shape at all (the legacy def), and one that asks above the canvas.
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), @'
{
  "version": 1,
  "defs": [
    { "id": "def-small", "label": "360p15 x264", "kind": "video", "type": "obs_x264", "origin": "user",
      "canvas_index": 0, "width": 640, "height": 360,
      "framerate": { "numerator": 15, "denominator": 1 },
      "gpu_scale_type": "OBS_SCALE_BICUBIC",
      "settings": { "bitrate": 700, "rate_control": "CBR", "keyint_sec": 2 } },
    { "id": "def-plain", "label": "no shape, x264", "kind": "video", "type": "obs_x264", "origin": "user",
      "canvas_index": 0,
      "settings": { "bitrate": 1200, "rate_control": "CBR", "keyint_sec": 2 } },
    { "id": "def-wide", "label": "1080p30 x264 (above the canvas)", "kind": "video", "type": "obs_x264",
      "origin": "user", "canvas_index": 0, "width": 1920, "height": 1080,
      "framerate": { "numerator": 30, "denominator": 1 },
      "gpu_scale_type": "OBS_SCALE_BICUBIC",
      "settings": { "bitrate": 2500, "rate_control": "CBR", "keyint_sec": 2 } }
  ]
}
'@)
# a: the small rendition. b: a def with no shape. c: the same small def in slot one - so it joins a's group -
# and the above-canvas one in slot two, which is the multi-track wire t50 measures.
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'),
	"{`"version`":1,`"video`":[`"def-small`"],`"audio`":[]}")
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_b.json'),
	"{`"version`":1,`"video`":[`"def-plain`"],`"audio`":[]}")
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_c.json'),
	"{`"version`":1,`"video`":[`"def-small`",`"def-wide`"],`"audio`":[]}")

# a owns its service and carries the GoLive tick off: these are plain connections, no provider involved.
$ini = Join-Path $dir 'basic.ini'
$aAnchor = "[Stream-a]`nName=Primary`nEnabled=true`nFollowsProfileService=true"
$cur = [System.IO.File]::ReadAllText($ini)
pg_check $cur.Contains($aAnchor) 'the installed profile carries destination a'
[System.IO.File]::WriteAllText($ini, $cur.Replace($aAnchor, ($aAnchor.Replace('FollowsProfileService=true',
	'OwnService=true') + "`nEnableMultitrackVideo=false")))

$session = pg_ingest_start -Case 't53' -Paths @('live/pregate-t53-key-a', 'live/pregate-t53-key-b',
	'live/pregate-t53-key-c')
$server = "rtmp://127.0.0.1:$($session.port)/live"
foreach ($d in @('a', 'b', 'c')) {
	[System.IO.File]::WriteAllText((Join-Path $dir "service_$d.json"),
		"{`"type`":`"rtmp_custom`",`"settings`":{`"server`":`"$server`",`"key`":`"pregate-t53-key-$d`"}}")
}

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@8,stop@70,quit@78'

$live = pg_wait_live -LogsBefore $logsBefore -Want 3 -TimeoutSec 45
if ($live.note) { pg_say ("  note  " + $live.note) }
pg_check $live.ok 'all three destinations reached is-live while the run was up'

$pathA = 'live/pregate-t53-key-a'
$pathB = 'live/pregate-t53-key-b'
$pathC = 'live/pregate-t53-key-c'
$readIngest = {
	try {
		$fs = [System.IO.File]::Open($session.log, 'Open', 'Read', 'ReadWrite')
		$sr = New-Object System.IO.StreamReader($fs)
		$t = $sr.ReadToEnd()
		$sr.Dispose()
		$fs.Dispose()
		return $t
	} catch { return '' }
}
$ingestLog = ''
for ($i = 0; $i -lt 20; $i++) {
	$ingestLog = & $readIngest
	if (($ingestLog -match [regex]::Escape($pathA)) -and ($ingestLog -match [regex]::Escape($pathB)) -and
	    ($ingestLog -match [regex]::Escape($pathC))) { break }
	Start-Sleep -Seconds 2
}
Start-Sleep -Seconds 3
$ingestLog = & $readIngest

$byPath = @{}
foreach ($m in [regex]::Matches($ingestLog, '\[path (\S+)\] stream is available and online, (\d+) tracks \(([^)]*)\)')) {
	$byPath[$m.Groups[1].Value] = @([int]$m.Groups[2].Value, $m.Groups[3].Value)
}
foreach ($k in $byPath.Keys) { pg_say "  note  ingest saw $($byPath[$k][0]) tracks ($($byPath[$k][1])) on $k" }
foreach ($line in (pg_ingest_reject_lines $session)) { pg_say "  note  ingest said: $line" }

$tracks = @{ a = @(0, 'nothing'); b = @(0, 'nothing'); c = @(0, 'nothing') }
if ($byPath.ContainsKey($pathA)) { $tracks.a = $byPath[$pathA] }
if ($byPath.ContainsKey($pathB)) { $tracks.b = $byPath[$pathB] }
if ($byPath.ContainsKey($pathC)) { $tracks.c = $byPath[$pathC] }
pg_check ($tracks.a[0] -eq 2) "a uploads one video and one audio (saw $($tracks.a[0]): $($tracks.a[1]))"
pg_check ($tracks.c[0] -eq 3) "c's two slots plus the audio mix are on one connection (saw $($tracks.c[0]): $($tracks.c[1]))"
pg_check ($tracks.c[1] -match 'H264.*H264') "both of c's video tracks are encoded ($($tracks.c[1]))"

# The delivered picture, read off the wire while OBS is still streaming: the size a def names has to be the
# size the ingest receives. "is live" runs ahead of the first frame, so each probe retries - a probe with no
# publisher fails fast, which is what makes the loop cheap.
$ff = Get-Command ffprobe -ErrorAction SilentlyContinue
if (-not $ff) {
	pg_say '  note  ffprobe not found: the delivered sizes are unverified (the log lines check only)'
} else {
	# The probe URL is the root plus the ingest's **path** ("live/pregate-t53-key-a"), which is what the
	# ingest's own log line names: the publish URL is root + "/live" plus the **key** ("pregate-t53-key-a").
	# Splicing the path onto the publish URL asks for "/live/live/…" and the reader answers "I/O error"
	# (measured: all three probes came back empty and the case failed a green run's own measurement).
	$root = "rtmp://127.0.0.1:$($session.port)"
	# Read the way t18 reads it: no -select_streams, the rtmp demuxer answers nothing for that filter here.
	# The rows are joined into one string before they are tested - PowerShell's -match on an array answers
	# with the matching ELEMENTS, and a bool parameter cannot take that (measured: pg_check threw
	# "System.Object[] cannot convert to Boolean" and the case died with its log checks unreached).
	function Invoke-WireProbe {
		param([string]$Path, [string]$Root)
		for ($i = 0; $i -lt 8; $i++) {
			$rows = @(& ffprobe -v error -rw_timeout 10000000 `
				-show_entries stream=codec_type,codec_name,width,height,r_frame_rate -of csv=p=0 `
				"$Root/$Path" 2>$null)
			$rows = @($rows | Where-Object { "$_".Trim() -ne '' })
			if ($rows.Count) { return $rows }
			Start-Sleep -Seconds 2
		}
		return @()
	}
	$rowA = Invoke-WireProbe -Path $pathA -Root $root
	$rowB = Invoke-WireProbe -Path $pathB -Root $root
	$rowC = Invoke-WireProbe -Path $pathC -Root $root
	$allA = $rowA -join '|'
	$allB = $rowB -join '|'
	$allC = $rowC -join '|'
	pg_say "  note  ffprobe rows: a '$allA', b '$allB', c '$allC'"
	if (-not $rowA.Count) {
		# A probe that answers nothing is the case's blind spot, so print the reader's own words - at a
		# level that shows the complaint, not the banner - instead of failing on a measurement that
		# never happened.
		$why = @(& ffprobe -v warning -rw_timeout 10000000 -show_entries stream=codec_type,codec_name,width,height `
			-of csv=p=0 "$root/$pathA" 2>&1)
		pg_say "  note  ffprobe answered nothing for a; it said: '$($why -join ' / ')'"
	}
	pg_check $allA.Contains('640,360') "the 640x360 def delivers 640x360 on the wire (ffprobe said '$allA')"
	pg_check $allB.Contains('1280,720') "a def with no shape delivers the profile's picture, 1280x720 (ffprobe said '$allB')"
}


$exited = pg_wait_self_exit $proc 180
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2
pg_ingest_stop $session

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't53'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't53-def-shape-on-the-wire'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)

pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# The shape the encoder was given, in the app's own words: the card's number and the wire's number have to be
# comparable from the log alone, and the divisor is the mechanism a frame rate travels by.
pg_check ($text -match 'encoding 640x360 at 15 fps, OBS_SCALE_BICUBIC \(frame-rate divisor 2\)') `
	'the 15 fps rendition of a 30 fps canvas divides by 2, and the log says so'
pg_check ($text -match 'encoding the canvas 1280x720 unscaled \(frame-rate divisor 1\)') `
	'the def that names no shape keeps the profile picture, named as the fallback'
pg_check ($text -match 'encoding 1920x1080 at 30 fps') 'the 1080p def is applied as named, above the canvas'
pg_check ($text -match 'names 1920x1080, above the canvas 1280x720') `
	'a request the app cannot honour is said out loud, not clamped in silence'

# The reuse the pool promises: c's slot one names the same def a names, so it joins a's group - one encode,
# two connections. This is the fact the card's match row will print (B2/B3), so it is measured here.
$joins = @([regex]::Matches($text, "streaming destination '[^']*' (joins|re-joins) the shared encoder group of def 'def-small' \((\d+) consumers?\)"))
foreach ($j in $joins) { pg_say "  note  def-small's group: $($j.Groups[1].Value) by a destination, $($j.Groups[2].Value) consumer(s)" }
pg_check ($joins.Count -ge 2) 'both destinations name the same def, so both join one group'
if ($joins.Count) {
	pg_check ([int]$joins[-1].Groups[2].Value -ge 2) 'the last join reports two consumers of the one encode'
}

pg_verdict 't53-def-shape-on-the-wire'
exit $global:PGCODE
