# t80 - the recorder writes two video tracks into one MKV (B13).
#
# recording_encoder.json's `video` list is positional (AGENTS 9.13): entry 0 is the recorder's first
# track, entry 1 the second, and AdvancedOutput::AttachRecordingVideoTracks creates one encoder per
# entry, puts them in one frame-sync view and attaches them at slots 0 and 1 of the recording output.
# The witness is the FILE, read with ffprobe after OBS quit by itself: two video streams at the sizes the
# two definitions named, plus the audio mix the profile selected - because a muxer that wrote one stream
# while the page said two is exactly the failure this case exists to catch (AGENTS 9.14: measure the
# artifact the consumer produces, never the call that asked for it).
#
# The container is the other half of the rule, so the case pins it too: MKV here, and the refusal lines
# that a container which cannot carry them, or a live replay buffer, produce are asserted ABSENT - a
# silent downgrade to one track is what they must never be.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

$caseName = 't80-recording-two-video-tracks-mkv'

if (-not (Get-Command ffprobe -ErrorAction SilentlyContinue)) {
	pg_skip 'ffprobe is not on PATH: the track count of the file cannot be read'
	pg_verdict $caseName
	exit $global:PGCODE
}

$poolJson = @'
{
  "version": 1,
  "defs": [
    {
      "id": "def-t80-main",
      "label": "x264 720p t80 main",
      "kind": "video",
      "type": "obs_x264",
      "origin": "user",
      "canvas_index": 0,
      "width": 1280,
      "height": 720,
      "settings": { "bitrate": 2000, "rate_control": "ABR" }
    },
    {
      "id": "def-t80-small",
      "label": "x264 360p t80 small",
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

$profile = 'pregate-t80-rec'
[void](pg_install_profile -Name $profile -Destinations 1)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), $poolJson)
[System.IO.File]::WriteAllText((Join-Path $dir 'recording_encoder.json'),
	'{ "version": 1, "video": [ "def-t80-main", "def-t80-small" ], "audio": [] }')

# Three profile keys decide whether this is the shape under test: the recorder reads its reference file
# only when it does not follow the stream encoder (RecEncoder=none means "follow"), and only MKV, hybrid
# MP4 and hybrid MOV carry more than one video stream. The fixture ships RecFormat2=hybrid_mp4 and
# RecEncoder=none, so both are written here - MKV because it is the container the ffmpeg muxer had to be
# fixed for.
$iniPath = Join-Path $dir 'basic.ini'
$ini = [System.IO.File]::ReadAllText($iniPath)
$ini = $ini -replace '(?m)^RecFormat2=.*$', 'RecFormat2=mkv'
$ini = $ini -replace '(?m)^RecEncoder=.*$', 'RecEncoder=obs_x264'
$ini = $ini -replace '(?m)^RecTracks=.*$', 'RecTracks=1'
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
$null = pg_save_log -Log $log -Name 't80-obs'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict $caseName
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)

$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# Which half broke, if nothing was written: a recorder that never started and one that started and wrote
# nothing are different bugs, and the file list alone cannot tell them apart.
pg_check ($text -match '==== Recording Start ') 'the recording started (--startrecording)'
pg_check ($text -match '==== Recording Stop ') 'the recording stopped by itself, so the file was finalized'

# --- what the recorder said it built ------------------------------------------------------------
pg_check ($text -match "recording encoder: recording_encoder\.json names pool def 'x264 720p t80 main'") `
	'the recorder took its first track from the reference file'
pg_check ($text -match "recording encoder: video track 2 is pool def 'x264 360p t80 small'") `
	'the second entry became a second encoder, named with the slot it is attached at'
pg_check ($text -match 'recording: 2 video track\(s\) into one file on one frame-sync view') `
	'the two tracks were attached on one view, which is what keeps their keyframes on one anchor'

# Neither refusal may be in play here: the container carries the tracks, and the replay buffer is off.
foreach ($refusal in @('is not a container this build', 'cannot run together', 'could not join the frame-sync view',
		       'could not be named on the recording output', 'no video mode to shape')) {
	pg_check (-not ($text -match [regex]::Escape($refusal))) "no multi-track refusal in the log ('$refusal')"
}

# --- what the file actually holds ---------------------------------------------------------------
# The recording is the artifact: two video streams, each at the size its own definition named, plus the
# profile's audio mix. Read as JSON, not as csv with a regex - the row order is ffprobe's choice, and a
# reader that assumed codec_type came first would blame a green run (t71's lesson).
$file = Get-ChildItem $PG.Rec -Filter '*.mkv' -ErrorAction SilentlyContinue | Sort-Object LastWriteTime |
	Select-Object -Last 1
if (-not $file) {
	pg_check $false "a recording file was written to $($PG.Rec)"
	pg_verdict $caseName
	exit $global:PGCODE
}
pg_check $true "a recording file was written ($($file.Name), $([math]::Round($file.Length / 1kb)) KiB)"

$json = @(& ffprobe -v error -show_entries stream=codec_type,codec_name,width,height,r_frame_rate `
	-of json $file.FullName 2>$null) -join "`n"
$streams = @()
try {
	$streams = @((ConvertFrom-Json $json).streams)
} catch {
	pg_say "  note  ffprobe answered: $json"
}
foreach ($s in $streams) {
	pg_say ("  note  stream {0}: {1}/{2} {3}x{4} @ {5}" -f $s.index, $s.codec_type, $s.codec_name, $s.width,
		$s.height, $s.r_frame_rate)
}
$videos = @($streams | Where-Object { $_.codec_type -eq 'video' })
$audios = @($streams | Where-Object { $_.codec_type -eq 'audio' })

pg_check ($videos.Count -ge 2) "the file carries two video streams (ffprobe said $($videos.Count))"
$videoSizes = ($videos | ForEach-Object { "$($_.width)x$($_.height)" }) -join ','
pg_check ($videoSizes.Contains('1280x720')) "the first track is the 1280x720 definition (sizes: $videoSizes)"
pg_check ($videoSizes.Contains('640x360')) "the second track is the 640x360 definition (sizes: $videoSizes)"
pg_check ($audios.Count -ge 1) "the profile's audio mix is in the file (ffprobe said $($audios.Count))"

# Measured, not asserted: where each track's first keyframe lands. The gap between them is what the
# frame-sync view exists to remove, and the number belongs in the transcript for the next slice that
# changes when the tracks are started.
for ($idx = 0; $idx -lt $videos.Count; $idx++) {
	$pkts = @(& ffprobe -v error -select_streams "v:$idx" -show_entries packet=pts_time,flags `
		-of csv=p=0 $file.FullName 2>$null)
	$keys = @($pkts | Where-Object { $_ -match ',K' } | Select-Object -First 2)
	pg_say "  note  video stream $idx first keyframe packets: '$($keys -join ' / ')' of $($pkts.Count) packets"
}

$remaining = ([regex]::Matches($text, '\d+ (output|encoder|service)\(s\) were remaining')).Count
pg_check ($remaining -eq 0) "nothing remained registered at shutdown (the log said $remaining)"

pg_verdict $caseName
exit $global:PGCODE
