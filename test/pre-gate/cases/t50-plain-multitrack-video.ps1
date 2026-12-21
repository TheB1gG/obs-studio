# t50 - several video tracks on one plain connection (B11, the engine half).
#
# A destination's reference file (stream_encoder_<id>.json) has named a **list** of video defs for as long as the
# pool has existed, and the engine took `videoDefs.front()` and logged "the rest come with the track-set step".
# The wire was never the limit: the fork's rtmp output keys its video headers by track index and a multitrack
# ladder publishes several video tracks over one connection (t48 measures 2 x H264). This case is the plain
# version: no provider, no ladder, a hand-written profile naming two video slots - the shape §9.11 says the
# profile is the interface for, and the half of B11 the card UI (the other half) will write the same way.
#
# What it pins down:
#   - destination a names two video slots: the ingest must see **3 tracks (H264, H264, MPEG-4 Audio)** on a
#     plain RTMP connection - two encoder objects, two encode passes, one connection ("one def on two slots is
#     two encoder objects", StreamingDestinations::encoderUse);
#   - destination b names nothing in its fixture, so the load pass seeds it a definition of its own (AGENTS 9.13)
#     and it still uploads **2 tracks** - one video plus the audio mix - so a card asking for more never
#   - the slot is a distinct object: the log names the second one by its slot-qualified name, and the
#     "track-set step" line is gone - asserted, not assumed;
#   - **the accounting**: pg_check_shutdown must be clean. An extra encoder that is created and never released
#     stays registered until obs_free_data(), which runs after obs_shutdown() unloaded the encoder plugins - the
#     §3b crash. The release walks the groups by consumer key and matches "<id>#<track>", so this case is the
#     proof that a slot is handed back on the key it joined;
#   - the publishes ride the keys the cards hold, and OBS quits by itself (AGENTS 3, 6).
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the gate runs the rundir binary"
	pg_verdict 't50-plain-multitrack-video'
	exit $global:PGCODE
}

$profile = 'pregate-t50'
[void](pg_install_profile -Name $profile -Destinations 2)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile

# Two video defs, and a destination that names both slots.
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), @'
{
  "version": 1,
  "defs": [
    { "id": "def-wide", "label": "1080p30 x264", "kind": "video", "type": "obs_x264", "origin": "user",
      "canvas_index": 0, "width": 1920, "height": 1080,
      "framerate": { "numerator": 30, "denominator": 1 },
      "settings": { "bitrate": 3000, "rate_control": "CBR", "keyint_sec": 2 } },
    { "id": "def-narrow", "label": "360p30 x264", "kind": "video", "type": "obs_x264", "origin": "user",
      "canvas_index": 0, "width": 640, "height": 360,
      "framerate": { "numerator": 30, "denominator": 1 },
      "settings": { "bitrate": 700, "rate_control": "CBR", "keyint_sec": 2 } }
  ]
}
'@)
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'),
	"{`"version`":1,`"video`":[`"def-wide`",`"def-narrow`"],`"audio`":[]}")

# a owns its service and carries the GoLive tick off: several tracks to a service that is asked nothing.
$ini = Join-Path $dir 'basic.ini'
$aAnchor = "[Stream-a]`nName=Primary`nEnabled=true`nFollowsProfileService=true"
$bAnchor = "[Stream-b]`nName=Backup`nEnabled=true`nOwnService=true"
$cur = [System.IO.File]::ReadAllText($ini)
pg_check $cur.Contains($aAnchor) 'the installed profile carries destination a'
$withA = $cur.Replace($aAnchor, ($aAnchor.Replace('FollowsProfileService=true', 'OwnService=true') +
	"`nEnableMultitrackVideo=false"))
pg_check $withA.Contains($bAnchor) 'the installed profile carries destination b'
[System.IO.File]::WriteAllText($ini, $withA)

$session = pg_ingest_start -Case 't50' -Paths @('live/pregate-t50-key-a', 'live/pregate-t50-key-b')
$server = "rtmp://127.0.0.1:$($session.port)/live"
[System.IO.File]::WriteAllText((Join-Path $dir 'service_a.json'),
	"{`"type`":`"rtmp_custom`",`"settings`":{`"server`":`"$server`",`"key`":`"pregate-t50-key-a`"}}")
[System.IO.File]::WriteAllText((Join-Path $dir 'service_b.json'),
	"{`"type`":`"rtmp_custom`",`"settings`":{`"server`":`"$server`",`"key`":`"pregate-t50-key-b`"}}")

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@8,stop@36,quit@44'

$pathA = 'live/pregate-t50-key-a'
$pathB = 'live/pregate-t50-key-b'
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
	if (($ingestLog -match "is publishing to path '$pathA'") -and
	    ($ingestLog -match "is publishing to path '$pathB'")) { break }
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

$tracksA = @(0, 'nothing')
$tracksB = @(0, 'nothing')
if ($byPath.ContainsKey($pathA)) { $tracksA = $byPath[$pathA] }
if ($byPath.ContainsKey($pathB)) { $tracksB = $byPath[$pathB] }
pg_check ($tracksA[0] -eq 3) "the two video slots plus the audio mix are on the wire, on one plain connection (saw $($tracksA[0]): $($tracksA[1]))"
pg_check ($tracksA[1] -match 'H264.*H264') "both video tracks are encoded, not one sent twice under the hood ($($tracksA[1]))"
# The card that named nothing was seeded a definition of its own on load and keeps one video track: a
# destination asking for more
# never retunes what another destination uploads.
pg_check ($tracksB[0] -eq 2) "the destination that names no slots still uploads one video and one audio (saw $($tracksB[0]): $($tracksB[1]))"
pg_check ($ingestLog -match ([regex]::Escape($pathA))) "a publishes on the key the card holds ($pathA)"
pg_check ($ingestLog -match ([regex]::Escape($pathB))) "and b on its own key ($pathB)"

$exited = pg_wait_self_exit $proc 180
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2
pg_ingest_stop $session

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't50'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't50-plain-multitrack-video'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)
# The accounting proof: an encoder object built for a slot and never released stays registered until
# obs_free_data(), which runs after the encoder plugins were unloaded - so a leak here is the §3b crash, and
# this check is what sees it.
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

pg_check ($text -match '2 video encoder objects for 2 video tracks on one connection') `
	'the session names the two encoder objects it built for the slots'
# The sentence the engine prints lives in AttachStreamEncoders (AdvancedOutput.cpp) and reads, verbatim:
#   streaming connection '(primary)': 2 video encoder(s), 1 audio track(s) attached (mix 1, mask 0x1, vod track none), endpoint protocol 'RTMP', audio answered by 'a'
# Two things the old grep got wrong, both visible only in the log and not in the source comment that still
# quotes the retired wording: the noun is TRACK, not MIX (AGENTS 3e - the API and the tracks are two features,
# a track is not a mix), and the plural marker is printed **literally** as "(s)" - so it must be escaped, or
# the pattern asks for a capture group that matches nothing. The wire here is correct either way (the ingest
# counts H264, H264, MPEG-4 Audio on this connection), which is why this was the only red in the case.
pg_check ($text -match '2 video encoder\(s\), 1 audio track\(s\) attached') `
	'the connection states two video tracks going up'
pg_check ($text -notmatch 'the rest come with the track-set step') `
	'the line that used to wave the extra slots away is gone, asserted not assumed'
pg_check ($text -notmatch 'multitrack-video session') 'no provider session - these tracks went up on plain connections'

pg_verdict 't50-plain-multitrack-video'
exit $global:PGCODE

