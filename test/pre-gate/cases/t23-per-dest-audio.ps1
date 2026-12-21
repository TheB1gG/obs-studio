# t23 - the retirement of per-destination audio (E5). The card's "Encode this destination's audio separately"
# tick and its bitrate box were removed on 2026-12-15, so this case feeds a profile that still carries the keys
# the widget wrote and scores three things: the loader sweeps them off the disk, the engine creates no audio
# encoder of the destination's own because of them, and the deployed locale no longer holds their words.
# The profile's shared stream audio is 160 kb/s; the override destination asked for 96, and now uploads 160.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

# Install a profile with two destinations: 'a' uses the shared audio, 'b' has an audio override of 96 kb/s.
[void](pg_install_profile -Name "pregate-t23" -Destinations 2 -SharedKbps 2000)
# Add the audio override to destination 'b'.
$iniPath = Join-Path $PG.Profiles "pregate-t23\basic.ini"
$iniText = [System.IO.File]::ReadAllText($iniPath)
if ($iniText -notmatch '\[Stream-b\]') {
	pg_check $false 'profile has a second destination section [Stream-b]'
	exit 1
}
# Insert AudioBitrateOverride=true and AudioBitrate=96 into [Stream-b].
$iniText = $iniText -replace '(\[Stream-b\][^\[]*?)\r?\n', "`$1AudioBitrateOverride=true`nAudioBitrate=96`n"
[System.IO.File]::WriteAllText($iniPath, $iniText)

if (-not (pg_install_collection -Name "pregate-t23")) {
	pg_skip "collection install failed"
	exit 1
}

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$ingest = pg_ingest_start 't23'
# The ports are chosen per run (the API port moves when a relay owns the default), so the transcript names both
# - an ingest that answered on a port nobody printed cannot be interrogated afterwards.
pg_say "  ingst ingest is up (pid $($ingest.proc.Id), RTMP on $($ingest.port), API on $($ingest.apiPort)), log $($ingest.log)"
$quitAt = 45
pg_say "  run   profile=pregate-t23 audio-override-on='b' audio=96kb/s"

$proc = pg_start_obs -Profile "pregate-t23" -Collection "pregate-t23" `
	-Actions "quit@$quitAt" -Stream -Verbose
$live = pg_wait_live -LogsBefore $logsBefore -Want 2 -TimeoutSec 30
if ($live.note) { pg_say ("  note  " + $live.note) }
pg_check $live.ok "the session was really uploading before anything was sampled (2 destination(s) live)"

# Audio is what this round's engine change could have taken away: the per-destination encoder creation is gone,
# so the profile's shared mix has to go up on its own. Scored on the artifact the consumer produces (AGENTS 9.14)
# - the ingest's own online line names every codec it accepted, and a path that came up with video alone is
# exactly what a lost audio encoder looks like from out here.
$byPath = @{}
for ($i = 0; $i -lt 20; $i++) {
	try {
		$fs = [System.IO.File]::Open($ingest.log, 'Open', 'Read', 'ReadWrite')
		$sr = New-Object System.IO.StreamReader($fs)
		$ingestLog = $sr.ReadToEnd()
		$sr.Dispose()
		$fs.Dispose()
	} catch { pg_say "  note  the ingest log could not be read: $($_.Exception.Message)"; break }
	foreach ($m in [regex]::Matches($ingestLog, '\[path (\S+)\] stream is available and online, (\d+) tracks \(([^)]*)\)')) {
		$byPath[$m.Groups[1].Value] = @([int]$m.Groups[2].Value, $m.Groups[3].Value)
	}
	if (@($byPath.Keys | Where-Object { $_ -match 'pregate-[ab]' }).Count -ge 2) { break }
	Start-Sleep -Seconds 2
}
foreach ($k in $byPath.Keys) { pg_say "  note  ingest saw $($byPath[$k][0]) tracks ($($byPath[$k][1])) on $k" }
foreach ($want in @('live/pregate-a', 'live/pregate-b')) {
	$seen = if ($byPath.ContainsKey($want)) { $byPath[$want][1] } else { '(never printed its online line)' }
	pg_check ($seen -match 'Audio') "the shared mix went up on '$want' with no encoder of its own (codecs: $seen)"
}

$exited = pg_wait_self_exit $proc 150
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else {
	try { $proc.Kill(); $null } catch {}
	Start-Sleep -Seconds 2
}
Start-Sleep -Seconds 2
$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't23'
if (-not $log) { pg_ingest_stop $ingest; pg_check $false 'OBS wrote a log file'; return }
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# E5 is retired, so an encoder of the destination's own may appear only because the card names a mix the
# profile's shared encoders do not carry. This card names none, so nothing of its own may be attached: the
# override's number is no longer a reason to create one, and if this goes red the retired path came back.
pg_check ($text -notmatch 'adv_stream_audio_b') `
	"no audio encoder of its own was created for destination 'b' (the log names adv_stream_audio_b - the override path is back)"

# (1) The sweep is SPOKEN, naming the card and the value it dropped (AGENTS 9.14: a setting that cannot be
# honoured is said, never swallowed) - on the profile the harness seeded, not one that never carried the keys.
$sweepLine = [regex]::Match($text, "(?m)^.*dropped its audio bitrate override .*$").Value.Trim()
$sweepShown = if ($sweepLine) { $sweepLine } else { '(no sweep line in the log)' }
pg_check ($sweepLine -match "destination 'b'" -and $sweepLine -match 'AudioBitrateOverride=true' -and
	$sweepLine -match 'AudioBitrate=96') `
	"the profile load swept destination b's audio override and named what it dropped ($sweepShown)"

# (2) The gate is the FILE, not the in-memory config (AGENTS 9.5). The sweep saves during the load, so a key
# still standing here means the sweep never ran, ran over the wrong section, or was rewritten behind it.
$afterText = [System.IO.File]::ReadAllText($iniPath)
$streamB = [regex]::Match($afterText, '(?ms)\[Stream-b\].*?(?=\[|\z)').Value
$streamBFlat = ($streamB -replace '\r?\n', ' | ')
pg_check ($streamB -match 'Name=Backup') "the swept section is the card that was seeded ('$streamBFlat' - the keys it carried are what the sweep line above names)"
pg_check ($streamB -notmatch 'AudioBitrateOverride') "AudioBitrateOverride is gone from [Stream-b] on disk"
pg_check ($streamB -notmatch 'AudioBitrate=') "and so is AudioBitrate ($streamBFlat)"

# (3) The app reads the rundir's locale copy, not the source tree's (§3 step 2's data trap), so the strings that
# gave the two retired ticks their words have to be gone from the deployed file. A retained key is checked in the
# same breath: an unreadable or wrong file would satisfy the absences for free.
$localePath = Join-Path $PG.RunDir 'data\obs-studio\locale\en-US.ini'
$localeText = if (Test-Path $localePath) { [System.IO.File]::ReadAllText($localePath) } else { '' }
# The property this check exists for is the *copy*, not one key: the app reads the rundir's file (§3 step 2's data
# trap), so the deployed bytes have to be the bytes the tree carries. Saying that directly is what makes this
# check outlive a sweep - naming one key as the control went stale on 2026-12-21, when Encoder.Fields left the file
# with the Encoder settings sub-section and the control alone turned red over a deploy that was correct.
# $PG.Root, not a relative hop: $PSScriptRoot is test/pre-gate/cases, so the two levels this line
# carried land in test/ - the reader found no file, printed "source 0" and FAILED a deploy that was
# byte-identical to the tree (measured 2026-12-21: both files sha256 36D4F52854C96125, 157402 bytes).
# A check that can never pass is not a check, and this one hid the very property it exists for.
$srcPath = Join-Path $PG.Root 'frontend\data\locale\en-US.ini'
$srcText = if (Test-Path $srcPath) { [System.IO.File]::ReadAllText($srcPath) } else { '' }
$depLen = [string]$localeText.Length
$srcLen = [string]$srcText.Length
pg_check ($srcText.Length -gt 0 -and $localeText -eq $srcText) `
	"the deployed locale is the file the card reads ($localePath): deployed $depLen char(s), source $srcLen (read from $srcPath)"
# A live key, asked for by the section this card builds, so an unreadable or empty file cannot satisfy the
# absences below for free.
pg_check ($localeText -match [regex]::Escape('Basic.Settings.Stream.Destinations.Encoder.Tracks.Title=')) `
	'the deployed locale still carries the words the tracks section prints'
foreach ($deadKey in @('Destinations.Encoder.Own', 'Destinations.Encoder.ToolTip', 'Destinations.Encoder.Bitrate',
		'Destinations.Encoder.Suffix', 'Destinations.Encoder.Shared', 'Destinations.Encoder.SharedUnknown',
		'Destinations.Encoder.RefsOwn', 'Destinations.Audio.Own', 'Destinations.Audio.ToolTip',
		'Destinations.Audio.Bitrate', 'Destinations.Audio.Suffix', 'Destinations.Audio.Shared',
		'Destinations.Audio.SharedUnknown')) {
	pg_check ($localeText -notmatch [regex]::Escape("Basic.Settings.Stream.$deadKey=")) `
		"the deployed locale carries no '$deadKey' - nothing can build the widget it named"
}

pg_ingest_stop $ingest
pg_verdict 't23-per-dest-audio'
exit $global:PGCODE