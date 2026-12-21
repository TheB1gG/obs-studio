# t81 - two independent recordings from one press of Record, the second carrying two video tracks and two
# audio tracks (B25).
#
# The profile's own recorder is recording 1 and keeps every home it always had. A `[Recording-2]` section
# of the profile adds a second file of its own: its own output, its own video slot list (from
# recording_2_encoder.json, positional - AGENTS 9.13), its own set of audio mixes, and - the part this
# fork has already been burned on once with a stream it could not stop - its own signal homes on that one
# output (AGENTS 9.15).
#
# The witness is the pair of FILES, read with ffprobe after OBS quit by itself: the first holds one video
# stream and one audio stream, the second holds two and two at the sizes its own configuration named. A
# log that says two while the file holds one is exactly what this case exists to catch (AGENTS 9.14:
# measure the artifact the consumer produces, never the call that asked for it), and the shutdown census
# is what proves the second recording's encoders and output were released rather than left registered
# into obs_free_data (AGENTS 3b).
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

$caseName = 't81-two-independent-recordings'

if (-not (Get-Command ffprobe -ErrorAction SilentlyContinue)) {
	pg_skip 'ffprobe is not on PATH: the track counts of the two files cannot be read'
	pg_verdict $caseName
	exit $global:PGCODE
}

$poolJson = @'
{
  "version": 1,
  "defs": [
    {
      "id": "def-t81-main",
      "label": "x264 720p t81 main",
      "kind": "video",
      "type": "obs_x264",
      "origin": "user",
      "canvas_index": 0,
      "width": 1280,
      "height": 720,
      "settings": { "bitrate": 2000, "rate_control": "ABR" }
    },
    {
      "id": "def-t81-small",
      "label": "x264 360p t81 small",
      "kind": "video",
      "type": "obs_x264",
      "origin": "user",
      "canvas_index": 0,
      "width": 640,
      "height": 360,
      "settings": { "bitrate": 600, "rate_control": "ABR" }
    }
  ]
}
'@

$profile = 'pregate-t81-recs'
[void](pg_install_profile -Name $profile -Destinations 1)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), $poolJson)
# Only the SECOND recording has a reference file: recording 1 stays the single-track shape, so the two
# files differ in their track counts by construction and not by accident.
[System.IO.File]::WriteAllText((Join-Path $dir 'recording_2_encoder.json'),
	'{ "version": 1, "video": [ "def-t81-main", "def-t81-small" ], "audio": [] }')

# Recording 1: MKV with its own x264 encoder on mix 1 only (the fixture ships hybrid_mp4 and
# RecEncoder=none, so both keys are written). Recording 2 inherits that folder and container, takes mixes
# 1 and 2 (Tracks=3 - the same bitmask AdvOut/RecTracks uses), and names two video definitions.
$iniPath = Join-Path $dir 'basic.ini'
$ini = [System.IO.File]::ReadAllText($iniPath)
$ini = $ini -replace '(?m)^RecFormat2=.*$', 'RecFormat2=mkv'
$ini = $ini -replace '(?m)^RecEncoder=.*$', 'RecEncoder=obs_x264'
$ini = $ini -replace '(?m)^RecTracks=.*$', 'RecTracks=1'
if ($ini -notmatch '(?m)^\[Recording-2\]') {
	$ini += "`r`n[Recording-2]`r`nName=Second MKV`r`nFormat=mkv`r`nTracks=3`r`n"
}
# Recording 3 names NO reference file: it records the profile's own encoder rather than a set of its own -
# one encode feeding three files, which is the branch a two-recording case would leave never run.
if ($ini -notmatch '(?m)^\[Recording-3\]') {
	$ini += "`r`n[Recording-3]`r`nName=Shared Encode MKV`r`nFormat=mkv`r`nTracks=1`r`n"
}
[System.IO.File]::WriteAllText($iniPath, $ini)

# A stale file from an earlier run would become this case's witness, so the folder starts empty.
Get-ChildItem $PG.Rec -Filter '*.mkv' -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names

$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'rec-stop@18,quit@24' -Record -Verbose

$exited = pg_wait_self_exit $proc 90
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name 't81-obs'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict $caseName
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)

$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# --- the primary recorder, which must not have changed at all -----------------------------------
pg_check ($text -match '==== Recording Start ') 'recording 1 started (--startrecording)'
pg_check ($text -match '==== Recording Stop ') 'recording 1 stopped by itself, so its file was finalized'

# --- what the second recorder said it built ------------------------------------------------------
pg_check ($text -match "recording 'Second MKV': writing '") `
	'the second recording was built and named the file it writes'
pg_check ($text -match "recording 'Second MKV': writing '[^']*\.mkv' \(mkv\) with 2 video track\(s\) and 2 audio track\(s\)") `
	'the second recording states 2 video tracks and 2 audio tracks'
pg_check ($text -match 'recordings: 2 additional file\(s\) started, 3 recording\(s\) in all') `
	'the session-level count names all three recordings'
pg_check ($text -match "recording 'Shared Encode MKV': writing '[^']*\.mkv' \(mkv\) with 1 video track\(s\) and 1 audio track\(s\)") `
	'the third recording states one video track and one audio track'
pg_check ($text -match "recording 'Shared Encode MKV': no encoder reference of its own") `
	'the third recording says it records the profile encoder rather than a set of its own'
pg_check ($text -match "recording 'Shared Encode MKV': file is open") `
	'the third recording reported its own start on its own output'
pg_check ($text -match "recording 'Shared Encode MKV': file closed") `
	'the third recording reported its own stop, which is where its trailer is written'
pg_check ($text -match "recording 'Second MKV': file is open") `
	'the second recording reported its own start on its own output'
pg_check ($text -match "recording 'Second MKV': file closed") `
	'the second recording reported its own stop, which is where its trailer is written'

# Every refusal that would have left one file where two were asked for. The phrase list is anchored on THIS
# recording's own name: a bare "could not be created" also appears in the DeckLink iterator's sentence, and
# the first run of this case blamed that - an assertion that reads another subsystem's words is not a
# measurement (AGENTS 8, rule 2: read the widget's own channel, the visible match).
$mine = "recording 'Second MKV'"
$refusals = @(Get-Content -LiteralPath $log.FullName |
	      Where-Object { $_ -match ([regex]::Escape($mine) + '.*(not started|could not be|failed|cannot)') })
pg_check ($refusals.Count -eq 0) "the second recording refused nothing (log said $($refusals.Count): $($refusals -join ' | '))"

# --- what the two files actually hold ------------------------------------------------------------
$files = @(Get-ChildItem $PG.Rec -Filter '*.mkv' -ErrorAction SilentlyContinue | Sort-Object LastWriteTime)
if ($files.Count -lt 3) {
	pg_check $false "three recording files were written to $($PG.Rec) (found $($files.Count))"
	pg_verdict $caseName
	exit $global:PGCODE
}
pg_check $true "three recording files were written ($($files.Count))"

$m = [regex]::Match($text, "recording 'Second MKV': writing '([^']*)'")
# Bound by leaf name, not by the full path: the log carries the path with forward slashes (libobs builds it
# that way) and Get-ChildItem answers with backslashes, so a full-path -eq matches nothing and blames a run
# that is green - the reader, not the recording, was wrong here first.
$extraLeaf = if ($m.Success) { Split-Path $m.Groups[1].Value -Leaf } else { '' }
$ms = [regex]::Match($text, "recording 'Shared Encode MKV': writing '([^']*)'")
$sharedLeaf = if ($ms.Success) { Split-Path $ms.Groups[1].Value -Leaf } else { '' }
$extra = $files | Where-Object { $_.Name -eq $extraLeaf } | Select-Object -First 1
$shared = $files | Where-Object { $_.Name -eq $sharedLeaf } | Select-Object -First 1
$first = $files | Where-Object { $_.Name -ne $extraLeaf -and $_.Name -ne $sharedLeaf } |
	Select-Object -Last 1
pg_check ($null -ne $extra) "the file the second recording named is among those written ('$extraLeaf')"
pg_check ($null -ne $shared) "the file the third recording named is among those written ('$sharedLeaf')"
pg_check ($null -ne $first) 'the profile recorder wrote a file of its own, beside them'
if (-not $extra -or -not $shared -or -not $first) {
	pg_verdict $caseName
	exit $global:PGCODE
}

function Get-Tally([string]$path) {
	# Read as JSON, not as csv with a regex: the row order is ffprobe's choice (t71's lesson).
	$json = @(& ffprobe -v error -show_entries stream=codec_type,codec_name,width,height -of json $path 2>$null) -join "`n"
	try {
		$s = @((ConvertFrom-Json $json).streams)
	} catch {
		pg_say "  note  ffprobe answered: $json"
		return $null
	}
	foreach ($st in $s) {
		pg_say ('  note  {0} stream {1}: {2}/{3} {4}x{5}' -f (Split-Path $path -Leaf), $st.index,
			$st.codec_type, $st.codec_name, $st.width, $st.height)
	}
	return [pscustomobject]@{
		video = @($s | Where-Object { $_.codec_type -eq 'video' })
		audio = @($s | Where-Object { $_.codec_type -eq 'audio' })
	}
}

$t1 = Get-Tally $first.FullName
$t2 = Get-Tally $extra.FullName
if (-not $t1 -or -not $t2) {
	pg_check $false 'ffprobe read both files'
	pg_verdict $caseName
	exit $global:PGCODE
}

pg_check ($t1.video.Count -eq 1) "recording 1 carries one video stream (ffprobe said $($t1.video.Count))"
pg_check ($t1.audio.Count -eq 1) "recording 1 carries one audio mix (ffprobe said $($t1.audio.Count))"
pg_check ($t2.video.Count -eq 2) "recording 2 carries two video streams (ffprobe said $($t2.video.Count))"
pg_check ($t2.audio.Count -eq 2) "recording 2 carries two audio mixes (ffprobe said $($t2.audio.Count))"

$sizes = ($t2.video | ForEach-Object { "$($_.width)x$($_.height)" }) -join ','
pg_check ($sizes.Contains('1280x720')) "recording 2's first track is the 1280x720 definition (sizes: $sizes)"
pg_check ($sizes.Contains('640x360')) "recording 2's second track is the 640x360 definition (sizes: $sizes)"

$t3 = Get-Tally $shared.FullName
if (-not $t3) {
	pg_check $false 'ffprobe read the third file'
	pg_verdict $caseName
	exit $global:PGCODE
}
pg_check ($t3.video.Count -eq 1) "recording 3 carries one video stream (ffprobe said $($t3.video.Count))"
pg_check ($t3.audio.Count -eq 1) "recording 3 carries one audio mix (ffprobe said $($t3.audio.Count))"

# Three recordings, three files: the same second produced them, so a name collision is the failure mode, and
# distinct names plus distinct contents are what separate "three recordings" from "one file opened thrice".
$names = @($first.Name, $extra.Name, $shared.Name) | Sort-Object -Unique
pg_check ($names.Count -eq 3) "the three recordings wrote three different files ($($names -join ' / '))"
pg_say ("  note  recording 1: {0} ({1} KiB); recording 2: {2} ({3} KiB); recording 3: {4} ({5} KiB)" -f `
	$first.Name, [math]::Round($first.Length / 1kb), $extra.Name, [math]::Round($extra.Length / 1kb),
	$shared.Name, [math]::Round($shared.Length / 1kb))

$remaining = ([regex]::Matches($text, '\d+ (output|encoder|service)\(s\) were remaining')).Count
pg_check ($remaining -eq 0) "nothing remained registered at shutdown (the log said $remaining)"

pg_verdict $caseName
exit $global:PGCODE
