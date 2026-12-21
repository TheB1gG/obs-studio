# t101 - changing a track's encoder keeps the rendition you were editing (the round-E regression, AGENTS 9.13).
#
# REPORTED AT THE WINDOW: on a Go-Live card, opening the video-track picker and taking one of the provider's
#   renditions, then changing that rendition's codec in the detail panel under the row - the picker jumped back to the
#   all-renditions overview. The card silently stopped showing the rendition the person had just chosen, and every
#   field the next keystroke would edit belonged to something else. The user's words: "when I change the encoder
#   it jumps back to all renditions".
#
# CAUSE: the codec change rebuilt the **whole Tracks table** instead of the detail host under the one row, and a
#   rebuilt picker re-seats its current index on the list it was filled with - so the row's selection was
#   whatever the fill order put at the top, not what the person had picked. Round E fixed it by owning the
#   panel: the codec's OBSPropertiesView is rebuilt in place (EncoderTrackPanelHandle / propTrackRendition), and the
#   table is left alone. This case is the gate that round-E owed.
#
# WHAT IT SCORES, and why each half is needed:
#   - the rendition survives the codec edit: the picker's own printed `text=` still names the rendition it was set to.
#     Asserted on the **second** rendition of the ladder (not the first): a reset to the overview or to the head of
#     the list both read differently, so the assertion cannot pass by accident (§8 rule 2 - the visible match).
#   - the codec edit itself landed: the codec combo answers with the other codec, or the run above measured a
#     step that did nothing (§8 rule 2's other face).
#   - the rendition came from a real provider answer: the localhost listener the case owns was asked, so the renditions in
#     the picker are provider mirrors and not the pool's authored defs (AGENTS 3e - the ladder is the provider's
#     document, read from the implementation's schema, no top-level status on success).
#   - the session still tears down clean: pg_check_shutdown, which is also the second shape the canvas fix of
#     round F is proved on.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the probe runs in-process, so it needs the rundir binary"
	pg_verdict 't101-rendition-selection-survives-encoder-change'
	exit $global:PGCODE
}

# A port this case claims by binding it (AGENTS 9.10) - a hard-wired port is a port that belongs to someone else.
$port = 0
foreach ($cand in 41933..41952) {
	if (pg_port_free $cand) { $port = $cand; break }
}
pg_check ($port -ne 0) 'a provider port can be bound (41933-41952 were all served by someone else)'
if ($port -eq 0) { pg_verdict 't101-rendition-selection-survives-encoder-change'; exit $global:PGCODE }

$profile = 'pregate-t101-rendition'
[void](pg_install_profile -Name $profile -Destinations 1)
$dir = Join-Path $PG.Profiles $profile
[System.IO.File]::WriteAllText((Join-Path $dir 'service.json'),
	('{"type":"rtmp_custom","settings":{"server":"rtmp://ladder.test/live","key":"pregate-t101",' +
	'"multitrack_video_configuration_url":"http://127.0.0.1:' + $port + '/ladder"}}'))

# Two renditions whose shapes cannot be confused, in the provider's success shape (flat rows, no status object,
# bitrate inside settings, the interpolation points its siblings - AGENTS 3e). The second row is the one the
# case selects, so a reset to the head of the list is a different reading, not the same one.
$ladder = Join-Path $PG.Work 't101-ladder.json'
[System.IO.File]::WriteAllText($ladder, @'
{
  "audio_configurations": { "live": [ { "channels": 2, "codec": "aac", "settings": { "bitrate": 160 }, "track_id": 0 } ], "vod": [] },
  "encoder_configurations": [
    { "type": "obs_x264", "width": 1920, "height": 1080, "framerate": { "numerator": 60, "denominator": 1 },
      "canvas_index": 0, "gpu_scale_type": "bicubic", "bitrate_interpolation_points": [],
      "settings": { "bitrate": 6000, "keyint_sec": 2, "rate_control": "CBR" } },
    { "type": "obs_x264", "width": 854, "height": 480, "framerate": { "numerator": 60, "denominator": 1 },
      "canvas_index": 0, "gpu_scale_type": "bilinear", "bitrate_interpolation_points": [],
      "settings": { "bitrate": 1200, "keyint_sec": 2, "rate_control": "CBR" } }
  ],
  "ingest_endpoints": [ { "url_template": "rtmp://127.0.0.1:19999/live/{key}" } ],
  "meta": { "config_id": "pregate-t101-cfg", "required_encode_resource_estimate_percent": 42,
            "schema_version": "2025-01-25", "service": "IVS" }
}
'@)
$seen = Join-Path $PG.Work 't101-seen.txt'
Remove-Item $seen -Force -ErrorAction SilentlyContinue
$provLog = Join-Path $PG.Work 't101-provider.log'
$prov = Start-Process pwsh -ArgumentList '-NoProfile', '-File', 'test/pre-gate/lib/pregate-provider.ps1',
	'-Port', $port, '-Ladder', $ladder, '-Out', $seen -WindowStyle Hidden -PassThru `
	-RedirectStandardOutput $provLog -RedirectStandardError ($provLog + '.err')
$up = $false
foreach ($try in 1..24) {
	Start-Sleep -Milliseconds 500
	try {
		$r = Invoke-WebRequest -UseBasicParsing -Uri "http://127.0.0.1:$port/health" -TimeoutSec 2
		$body = if ($r.Content -is [byte[]]) { [System.Text.Encoding]::UTF8.GetString($r.Content) } else { [string]$r.Content }
		if ($r.StatusCode -eq 200 -and $body -eq 'ok') { $up = $true; break }
	} catch {}
}
pg_check $up "the provider is served on 127.0.0.1:$port (bound by this case, started by this case)"
if (-not $up) {
	foreach ($l in (Get-Content $provLog, ($provLog + '.err') -Tail 6 -ErrorAction SilentlyContinue)) { pg_say "  provider: $l" }
	Stop-Process -Id $prov.Id -Force -ErrorAction SilentlyContinue
	pg_verdict 't101-rendition-selection-survives-encoder-change'
	exit $global:PGCODE
}

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t101'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

# The chain reads the picker three times: at rest, after the pick, and after the codec edit. The middle read is
# what makes the last one meaningful (it fixes which payload the person had chosen), and the third is the
# regression. Every step is a state a hand can reach on the card - open it, choose a rendition, change its codec.
$steps = @(
	'page:output',
	'tab:0',
	'click:destinationExpander#0',
	'delay:4000',
	'combo:destTrackPick_a_v0',
	'combo:destTrackPick_a_v0:#2',
	'delay:1500',
	'combo:destTrackPick_a_v0',
	'find:destTrackDetail_a_v0Codec:codec-before',
	'combo:destTrackDetail_a_v0Codec:obs_x265',
	'delay:2500',
	'combo:destTrackPick_a_v0',
	'find:destTrackDetail_a_v0Codec:codec-after',
	'close'
) -join ','
$stepsRun = 14

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$env:OBS_PREGATE_UIPROBE = $shots
$env:OBS_PREGATE_UISTEPS = $steps
# The quit has to land after the close (a visible modal refuses it, AGENTS 9.10), and the chain's cost is the
# step budget - measured on a loaded box at ~2.5 s per step.
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'settings@4,quit@95'
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$exited = pg_wait_self_exit $proc 200
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name 't101-rendition'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	Stop-Process -Id $prov.Id -Force -ErrorAction SilentlyContinue
	pg_verdict 't101-rendition-selection-survives-encoder-change'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# The renditions in that picker came from the provider, not from the pool: the listener this case started was asked.
# One JSON object per line is what pregate-provider.ps1 appends per request (the reader t45 uses) - a pattern
# invented here would match nothing and the check would pass on an empty file, which is the same broken-reader
# class AGENTS 8 rule 9 warns about.
$posts = 0
if (Test-Path $seen) {
	$raw = ([System.IO.File]::ReadAllText($seen)).Trim()
	$posts = @($raw -split "`n" | Where-Object { $_.Trim() -ne '' }).Count
}
pg_check ($posts -ge 1) "the card asked its provider, so the picker holds the ladder's renditions ($posts request(s))"

pg_check ($text -match 'pregate-ui armed') 'the UI probe armed'
pg_check ($text -match "pregate-ui step: $stepsRun/$stepsRun") 'the probe ran its whole script (a chain that stops early scores the state before the edit)'
$misses = @([regex]::Matches($text, '(?m)^.*pregate-ui MISS: .*$'))
pg_check ($misses.Count -eq 0) "every step found its widget ($($misses.Count) MISS line(s))"
foreach ($m in [regex]::Matches($text, "(?m)^.*combo: 'destTrackPick_a_v0' .*$")) { pg_say "  note  picker read: $($m.Value.Trim())" }

# The three reads of the picker. The middle one proves the position chose a rendition (index 2, a non-empty payload -
# only the head entry has an empty one), the last one is the regression: the same payload, still chosen.
$reads = @([regex]::Matches($text, "combo: 'destTrackPick_a_v0' \(read\) index=(-?\d+) data='([^']*)'"))
pg_check ($reads.Count -eq 3) "the picker was read three times: at rest, after the pick, after the codec edit ($($reads.Count))"
if ($reads.Count -eq 3) {
	$pickedIndex = [int]$reads[1].Groups[1].Value
	$pickedData = $reads[1].Groups[2].Value
	$heldData = $reads[2].Groups[2].Value
	pg_check ($pickedIndex -eq 2) "the position chose the second rendition of the ladder (index $pickedIndex)"
	pg_check ($pickedData -ne '') "the picked entry is a rendition, not the head (an empty payload is the head's contract)"
	pg_check ($heldData -eq $pickedData -and $heldData -ne '') `
		"the rendition survived the codec change: data still '$heldData' (was '$pickedData'; the overview would read empty)"
	foreach ($line in [regex]::Matches($text, "(?m)^.*GEOM codec-(before|after) .*$")) { pg_say "  note  codec row: $($line.Value.Trim())" }
	# The edit itself landed, or the check above measured a step that did nothing (§8 rule 2's other face).
	$before = @([regex]::Matches($text, "GEOM codec-before .{0,90}destTrackDetail_a_v0Codec.*x264"))
	$after = @([regex]::Matches($text, "GEOM codec-after .{0,90}destTrackDetail_a_v0Codec.*x265"))
	pg_check ($before.Count -eq 1 -and $after.Count -eq 1) `
		"the codec really moved from x264 to x265 (before=$($before.Count) after=$($after.Count))"
}

Stop-Process -Id $prov.Id -Force -ErrorAction SilentlyContinue
pg_verdict 't101-rendition-selection-survives-encoder-change'
exit $global:PGCODE
