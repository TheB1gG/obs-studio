# t49 - several audio mixes on a plain connection: the endpoint's own support, no provider involved.
#
# Why this case exists. The GoLive API and the number of tracks a connection carries are two features
# (AGENTS 3e): the API is the provider's settings request and the temporary key it hands back, and a service
# that cannot use such a key has no use for it - while sending more than one audio track to a service is a
# valid thing to want from a plain RTMP endpoint. Until this round the frontend answered that question from
# the protocol name in two places (OBSBasicSettings::AllowsMultiTrack and AdvancedOutput::allowsMultiTrack,
# both SRT/RIST only), so a user streaming RTMP was never shown the mix checklist and the session attached
# one mix - a hard block on a wire that can carry the tracks: plugins/obs-outputs/flv-mux.c writes the
# enhanced-RTMP multitrack audio packets (AUDIO_PACKETTYPE_MULTITRACK, MULTITRACKTYPE_MANY_TRACKS) and
# rtmp-stream.h keeps audio_headers[MAX_OUTPUT_AUDIO_ENCODERS], which is what a multitrack-video ladder
# publishes over one RTMP connection today.
#
# What it pins down, on the wire and in the log:
#   - two destinations, both hand-typed endpoints on this case's own ingest, neither carrying a provider
#     address, a ladder file, or a ladder document - the plain path, with the GoLive API switched OFF on one
#     of them so the two shapes of "no session" are both measured;
#   - two audio mixes selected ([AdvOut] StreamMultiTrackAudioMixes=3, the audio page's own shape): each path
#     must arrive at the ingest with three tracks (the shared video plus the two mixes) - the answer to "can
#     a plain endpoint carry several audio tracks", the muxer's answer, not the API's;
#   - no multitrack-video session line for either destination: the tracks went up on plain connections;
#   - the publishes use the keys the cards hold, and the session tears itself down (AGENTS 3b, 3, 6).
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the gate runs the rundir binary"
	pg_verdict 't49-plain-multitrack-audio'
	exit $global:PGCODE
}

$profile = 'pregate-t49'
[void](pg_install_profile -Name $profile -Destinations 2)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile

# Two mixes, written the way the audio page writes them.
[System.IO.File]::AppendAllText((Join-Path $dir 'basic.ini'),
	"`n[AdvOut]`nStreamMultiTrackAudioMixes=3`nTrack1Bitrate=160`nTrack2Bitrate=128`nTrackIndex=1`n")

# a owns its service too (the installer makes the first destination follow the profile's, whose key is the
# ingest's default path - and this case scores both cards on the paths it configured itself).
$ini = Join-Path $dir 'basic.ini'
$aAnchor = "[Stream-a]`nName=Primary`nEnabled=true`nFollowsProfileService=true"
$bAnchor = "[Stream-b]`nName=Backup`nEnabled=true`nOwnService=true"
$curIni = [System.IO.File]::ReadAllText($ini)
pg_check $curIni.Contains($aAnchor) 'the installed profile carries destination a, following the profile service'
$withA = $curIni.Replace($aAnchor, $aAnchor.Replace('FollowsProfileService=true', 'OwnService=true'))
pg_check $withA.Contains($bAnchor) 'the installed profile carries destination b'
[System.IO.File]::WriteAllText($ini, $withA.Replace($bAnchor, ($bAnchor + "`nEnableMultitrackVideo=false")))

$session = pg_ingest_start -Case 't49' -Paths @('live/pregate-t49-key-a', 'live/pregate-t49-key-b')
$server = "rtmp://127.0.0.1:$($session.port)/live"
[System.IO.File]::WriteAllText((Join-Path $dir 'service_a.json'),
	"{`"type`":`"rtmp_custom`",`"settings`":{`"server`":`"$server`",`"key`":`"pregate-t49-key-a`"}}")
[System.IO.File]::WriteAllText((Join-Path $dir 'service_b.json'),
	"{`"type`":`"rtmp_custom`",`"settings`":{`"server`":`"$server`",`"key`":`"pregate-t49-key-b`"}}")

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@8,stop@34,quit@42'

$pathA = 'live/pregate-t49-key-a'
$pathB = 'live/pregate-t49-key-b'
$ingestLog = ''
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
# Break on the publish lines, not the API rows: the track count lands a beat behind the handshake (t48).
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
pg_check ($tracksA[0] -eq 3) "the plain RTMP connection carries the shared video and both mixes (saw $($tracksA[0]): $($tracksA[1]))"
pg_check ($tracksB[0] -eq 3) "and so does the connection whose GoLive switch is off (saw $($tracksB[0]): $($tracksB[1]))"
pg_check ($ingestLog -match ([regex]::Escape($pathA))) "a publishes on the key the card holds ($pathA)"
pg_check ($ingestLog -match ([regex]::Escape($pathB))) "and b on its own key ($pathB)"

$exited = pg_wait_self_exit $proc 180
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2
pg_ingest_stop $session

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't49'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't49-plain-multitrack-audio'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# The tracks went up on plain connections: no provider, no ladder, no session. And the session's
# plain-connection line stays quiet here - both cards have nothing to ask, so the tick changed no outcome,
# which is the half of the logging rule that keeps a session log free of lines about decisions nobody made.
pg_check ($text -notmatch 'multitrack-video session') 'no multitrack-video session was armed - these are plain connections'
pg_check ($text -notmatch 'GetClientConfiguration') 'no provider was asked'
pg_check ($text -notmatch 'a plain connection - the GoLive API is switched off') `
	'the plain-connection line names only a tick that changed the outcome, and here it changed nothing'
# The session states, per connection, how many tracks it attached, the mix and the mask that produced them,
# whose numbers they are, and which endpoint decided the shape - so a log of a page of destinations with mixed
# endpoints reads without the code in front of the reader (AGENTS 9.11), and a number a card edited has a
# witness on the wire (AGENTS 9.14). Round 100 rewrote this line: the mask and the mix are now the CARD's
# answer ([Stream-<id>] AudioTracks / AudioTrackIndex, the profile's [AdvOut] behind them), and t77 gates the
# card keys while this case keeps the profile-wide answer - both cards of this fixture write no audio key of
# their own, so `audio answered by` names the destination whose card was read and the mask is 0x3.
pg_check (([regex]::Matches($text, 'audio track\(s\) attached \(mix \d+, mask 0x3, vod track none\)')).Count -ge 2) `
	"each connection named its tracks, its mix and the profile's mask ($(([regex]::Matches($text, 'audio track\(s\) attached')).Count))"
pg_check ($text -match "2 audio track\(s\) attached \(mix 1, mask 0x3, vod track none\), endpoint protocol 'rtmp'") `
	'two mixes on an rtmp endpoint, said out loud'
pg_check ($text -match "audio answered by 'a'") 'the line names the card whose numbers the connection used'

pg_verdict 't49-plain-multitrack-audio'
exit $global:PGCODE

