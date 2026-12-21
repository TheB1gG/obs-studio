# t78 - the audio numbers a card edited, on the wire (round 100).
#
# t77 measures the widgets and the model line; this case is the half that makes the row a promise: the
# [Stream-<id>] audio keys have to decide what the ingest sees, per connection, on plain endpoints with no
# provider involved. Three cards, three answers, one session:
#   - a: the checklist, mixes 1 and 2 ticked ([Stream-a] AudioTracks=3) -> video + TWO audio tracks on its
#     path, in mix order (AGENTS 9.13: the audio reference list is positional);
#   - b: the single-choice row, mix 2 ([Stream-b] AudioTrackIndex=2) -> video + ONE audio track, and the
#     engine creates an encoder of that destination's own on mixer 2, because the profile's shared stream
#     encoder is fed from mix 1 and cannot be re-pointed per connection;
#   - c: the VOD copy, mix 3 ([Stream-c] VodTrackEnabled/VodTrackIndex, the endpoint hand-typed under the
#     EnableCustomServerVodTrack developer switch) -> video + mix 1 + the copy of mix 3, with the copy on the
#     wire slot AFTER the track the connection carries. The old primary path attached a copy at the constant
#     index 1, which on a two-mix connection overwrote the second mix; the slot arithmetic is what this
#     measures.
# The profile names NO mix list, so a mask of 0 on a multi-track endpoint is the one-mix state - the shape
# every profile that used the advanced page's radio row was in, and the case that the attach of no encoder
# used to leave the connection with no audio at all (see AttachStreamEncoders).
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the gate runs the rundir binary"
	pg_verdict 't78-audio-tracks-on-the-wire'
	exit $global:PGCODE
}

$profile = 'pregate-t78'
[void](pg_install_profile -Name $profile -Destinations 3)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile

# The developer switch that lets a hand-typed endpoint state a VOD copy: global.ini, in the portable tree the
# harness launches from (the same file the advanced page reads). Written before the run, so the model resolves
# c's copy the way a user with a typed live.twitch.tv endpoint does.
$global = $PG.Global
$gtext = if (Test-Path $global) { [System.IO.File]::ReadAllText($global) } else { '' }
if ($gtext -notmatch 'EnableCustomServerVodTrack') {
	if ($gtext -notmatch '(?m)^\[General\]') { $gtext += "`n[General]`n" }
	$gtext = $gtext -replace '(?m)^\[General\]', "[General]`nEnableCustomServerVodTrack=true"
	[System.IO.File]::WriteAllText($global, $gtext)
}
pg_say '  note  the developer switch is on: global.ini and the profile [General] both carry it (the form for a)'
# The switch's per-profile form. The profile is the file a fixture writes and the app reads with certainty -
# every [AdvOut] value in it resolves - while a hand-written key in a portable global.ini read as (null) in a
# real session (measured 2026-11-29), which left a hand-typed endpoint with no way to state a VOD copy. The
# model accepts a true answer from either file: StreamingDestinations::vodTrackSwitchEnabled.
$prof = Join-Path $dir 'basic.ini'
$pcur = [System.IO.File]::ReadAllText($prof)
if ($pcur -notmatch '(?m)^EnableCustomServerVodTrack=') {
	if ($pcur -notmatch '(?m)^\[General\]') { $pcur += "`n[General]`n" }
	$pcur = $pcur -replace '(?m)^\[General\]', "[General]`nEnableCustomServerVodTrack=true"
	[System.IO.File]::WriteAllText($prof, $pcur)
}

# The profile: one mix, no mix list, and per-mix bitrates that make the tracks tell apart on the wire.
[System.IO.File]::AppendAllText((Join-Path $dir 'basic.ini'),
	"`n[AdvOut]`nTrackIndex=1`nStreamMultiTrackAudioMixes=0`nVodTrackEnabled=false`nVodTrackIndex=3`nTrack1Bitrate=160`nTrack2Bitrate=128`nTrack3Bitrate=96`nTrack4Bitrate=64`n")

# Every card owns a hand-typed endpoint on this case's ingest, on its own path/key, and writes its own audio
# answer into [Stream-<id>].
$ini = Join-Path $dir 'basic.ini'
$cur = [System.IO.File]::ReadAllText($ini)
$aAnchor = "[Stream-a]`nName=Primary`nEnabled=true`nFollowsProfileService=true"
pg_check $cur.Contains($aAnchor) 'the installed profile carries destination a'
$cur = $cur.Replace($aAnchor, $aAnchor.Replace('FollowsProfileService=true', 'OwnService=true'))
# a: a mix list of 1 and 2, plus a VOD copy of mix 4 - a number the profile's archive encoder (mix 3) does
# not carry, so the connection has to own the copy.
$cur = $cur.Replace("[Stream-a]`nName=Primary`nEnabled=true`nOwnService=true",
	"[Stream-a]`nName=Primary`nEnabled=true`nOwnService=true`nAudioTracks=3`nVodTrackEnabled=true`nVodTrackIndex=4")
# b: one mix of its own (the profile's shared stream audio is fed from mix 1), no list, no copy.
$cur = $cur.Replace("[Stream-b]`nName=Backup`nEnabled=true`nOwnService=true",
	"[Stream-b]`nName=Backup`nEnabled=true`nOwnService=true`nAudioTrackIndex=2")
# c: nothing of its own - the profile's single mix, and no copy (the card never touched the row).
[System.IO.File]::WriteAllText($ini, $cur)
$check = [System.IO.File]::ReadAllText($ini)
pg_check ($check -match 'AudioTracks=3') 'a names its mix list'
pg_check ($check -match 'VodTrackIndex=4') 'a names the mix its VOD copy is of'
pg_check ($check -match 'AudioTrackIndex=2') 'b names one mix'
# c's own section, read as a block: the check is "this card wrote no VOD row", and a profile-wide match of
# the key would answer a question about a's card (a writes it, on purpose).
$cBlock = [regex]::Match($check, "(?ms)^\[Stream-c\]\r?\n(.*?)(?=^\[|\z)").Groups[1].Value
pg_check ($cBlock -notmatch '(?m)^VodTrackEnabled=') 'c writes no VOD row, so its connection carries no copy'
pg_check ($cBlock -notmatch '(?m)^AudioTrack') 'and no mix list of its own'

$session = pg_ingest_start -Case 't78' -Paths @('live/pregate-t78-a', 'live/pregate-t78-b', 'live/pregate-t78-c')
$server = "rtmp://127.0.0.1:$($session.port)/live"
foreach ($who in @('a', 'b', 'c')) {
	[System.IO.File]::WriteAllText((Join-Path $dir "service_$who.json"),
		"{`"type`":`"rtmp_custom`",`"settings`":{`"server`":`"$server`",`"key`":`"pregate-t78-$who`"}}")
}


$pathA = 'live/pregate-t78-a'
$pathB = 'live/pregate-t78-b'
$pathC = 'live/pregate-t78-c'

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'start@8,stop@44,quit@54'

# Break on the publish lines, not the handshake: the track list lands a beat behind (t48/t49's measured order).
$ingestLog = ''
$readIngest = {
	try {
		$fs = [System.IO.File]::Open($session.log, 'Open', 'Read', 'ReadWrite')
		$sr = New-Object System.IO.StreamReader($fs)
		$t = $sr.ReadToEnd()
		$sr.Dispose(); $fs.Dispose()
		return $t
	} catch { return '' }
}
for ($i = 0; $i -lt 22; $i++) {
	$ingestLog = & $readIngest
	if (($ingestLog -match "publishing to path '$pathA'") -and ($ingestLog -match "publishing to path '$pathB'") -and
	    ($ingestLog -match "publishing to path '$pathC'")) { break }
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
function pg_path([string]$k) { if ($byPath.ContainsKey($k)) { return $byPath[$k] } return @(0, 'nothing') }
$tracksA = pg_path $pathA
$tracksB = pg_path $pathB
$tracksC = pg_path $pathC

# The three cards, on the wire. The counts are the ingest's own words about the tracks it was handed, not a
# log line the attaching function prints about its intent (AGENTS 9.14).
pg_check ($tracksA[0] -eq 4) "the checklist's two mixes and the VOD copy went up beside the video, on a (saw $($tracksA[0]): $($tracksA[1]))"
pg_check ($tracksB[0] -eq 2) "the single-choice card went up with one audio track, on b (saw $($tracksB[0]): $($tracksB[1]))"
pg_check ($tracksC[0] -eq 2) "the card that wrote nothing went up with the profile's one mix, on c (saw $($tracksC[0]): $($tracksC[1]))"

$exited = pg_wait_self_exit $proc 200
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2
pg_ingest_stop $session

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name 't78'
if (-not $log) { pg_check $false 'OBS wrote a log file'; pg_verdict 't78-audio-tracks-on-the-wire'; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)
$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited


# The session's own line, per connection: the numbers, the mask, the copy, and whose card they came from.
# The primary's line names itself '(primary)' - the connection, not the card - and says which card answered
# (AGENTS 9.11: a session of several destinations has to be readable from its log).
$aLines = [regex]::Matches($text, "streaming connection '\(primary\)': .*mask 0x3, vod track 4").Count
pg_check ($aLines -ge 1) "the primary's line names a's mask and its VOD copy ($aLines line(s))"
pg_check ($text -match "streaming connection '\(primary\)': .*audio answered by 'a'") 'and names the card the numbers came from'
pg_check ($text -match "streaming connection 'b': .*mix 2, mask 0x0, vod track none") 'b attached the one mix its card chose'
pg_check ($text -match "streaming connection 'c': .*mix 1, mask 0x0, vod track none") 'c attached the profile mix and no copy'
pg_check ($text -notmatch 'the card asked for a VOD copy and got none') 'no card was refused: every copy asked for went up'
pg_check ($text -match "owns its audio encoder 'adv_stream_audio_b' on mix 2") `
	'b needed an encoder of its own, because the profile''s shared stream audio is fed from mix 1'
pg_check ($text -match "owns its VOD-copy audio encoder 'adv_stream_vod_a' on mix 4") `
	'a''s copy is of a mix the profile''s archive encoder does not carry, so it owns one'
pg_check ($text -notmatch 'multitrack-video session is prepared') 'no provider session: these are plain connections'

# The leak witness, printed not asserted (AGENTS 9.17): a card that creates encoders of its own has to give
# them back, and a session that quits with them live is the shape that measures it.
$leak = [regex]::Match($text, '(?m)^.*Number of memory leaks: (\d+)')
$leakText = if ($leak.Success) { $leak.Groups[1].Value } else { '(no line - the run was killed, not quit)' }
pg_say "  note  exit leak count: $leakText"
$remaining = @([regex]::Matches($text, '(?m)^\d+ (?:output|encoder|service)\(s\) were remaining'))
pg_check ($remaining.Count -eq 0) "libobs freed every encoder of the session ($($remaining.Count): $($remaining -join ' | '))"

pg_verdict 't78-audio-tracks-on-the-wire'
exit $global:PGCODE

