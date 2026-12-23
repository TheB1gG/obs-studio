# t107 - a provider-tagged definition with no card claim is an orphan, not a live ladder mirror.
# The second definition has an explicit rendition claim and must remain owned and non-deletable.

. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the probe runs in-process"
	pg_verdict 't107-orphan-attribution'
	exit $global:PGCODE
}

$profile = 'pregate-t107-orphan'
[void](pg_install_profile -Name $profile -Destinations 1)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile

$poolJson = @'
{
  "version": 1,
  "defs": [
    { "id": "def-orphan", "label": "orphan provider row", "kind": "video", "type": "obs_x264",
      "origin": "provider:a", "provider_row": "orphan", "canvas_index": 0,
      "width": 1280, "height": 720, "framerate": { "numerator": 30, "denominator": 1 },
      "settings": { "bitrate": 2500, "rate_control": "CBR" } },
    { "id": "def-claimed", "label": "claimed provider row", "kind": "video", "type": "obs_x264",
      "origin": "provider:a", "provider_row": "claimed", "canvas_index": 0,
      "width": 1280, "height": 720, "framerate": { "numerator": 30, "denominator": 1 },
      "settings": { "bitrate": 3000, "rate_control": "CBR" } }
  ]
}
'@
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), $poolJson)
[System.IO.File]::WriteAllText((Join-Path $dir 'streamEncoder.json'),
	'{"version": 1, "name": "obs_x264", "bitrate": 6000, "rate_control": "CBR"}')
# Only def-claimed is claimed by card a. def-orphan deliberately has no reference anywhere.
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'),
	'{"version": 1, "video": [], "audio": [], "renditions": ["def-claimed"]}')
[System.IO.File]::WriteAllText((Join-Path $dir 'recording_encoder.json'),
	'{"version": 1, "video": [], "audio": []}')

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t107'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

$steps = @(
	'page:output', 'tab:0',
	'click:encoderDefsToggle', 'delay:500',
	'pick:encoderDefsList:0', 'delay:700',
	'defpane:encoderDefsList', 'label:encoderDefAttribution:orphan',
	'find:encoderDefDeleteHint:orphan-delete', 'label:encoderDefDeleteHint:orphan-delete',
	'pick:encoderDefsList:1', 'delay:700',
	'defpane:encoderDefsList', 'label:encoderDefAttribution:claimed',
	'find:encoderDefDeleteReason:claimed-delete', 'label:encoderDefDeleteReason:claimed-delete',
	'close'
) -join ','

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$env:OBS_PREGATE_UIPROBE = $shots
$env:OBS_PREGATE_UISTEPS = $steps

$chainMs = 0
$stepCount = ($steps -split ',').Count
foreach ($one in ($steps -split ',')) {
	if ($one -match '^delay:(\d+)$') { $chainMs += [Math]::Max(700, [int]$Matches[1]) }
	elseif ($one -match '^(page|tab):') { $chainMs += 1200 }
	else { $chainMs += 700 }
}
$quitAt = [Math]::Ceiling((3000 + $chainMs + 25000) / 1000.0)
pg_say "  note  chain: $stepCount steps, quit scheduled at $quitAt s"

$proc = pg_start_obs -Profile $profile -Collection $profile -Actions ('settings@3,quit@' + $quitAt)
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$exited = pg_wait_self_exit $proc 120
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name 't107-orphan'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't107-orphan-attribution'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)
$lines = [System.IO.File]::ReadAllLines($log.FullName)
$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

pg_check ($text -match 'pregate-ui armed') 'the UI probe armed'
pg_check ($text -match "pregate-ui step: $stepCount/$stepCount") `
	"the step script reached its last step ($stepCount steps)"
$misses = @([regex]::Matches($text, '(?m)^.*pregate-ui MISS: .*$'))
pg_check ($misses.Count -eq 0) "every requested attribution widget exists ($($misses.Count) MISS)"

$orphanPane = @($lines | Where-Object { $_ -match "defpane:.*id='def-orphan'" }) | Select-Object -Last 1
$claimedPane = @($lines | Where-Object { $_ -match "defpane:.*id='def-claimed'" }) | Select-Object -Last 1
pg_check ([bool]$orphanPane) 'the orphan row answered through defpane'
pg_check ([bool]$claimedPane) 'the claimed row answered through defpane'
if ($orphanPane) {
	pg_check ($orphanPane -match 'ladder_owned=no') 'the unclaimed provider tag does not make the row owned'
	pg_check ($orphanPane -match 'deletable=yes') 'the orphan is offered by the cleanup predicate'
}
if ($claimedPane) {
	pg_check ($claimedPane -match 'ladder_owned=yes') 'the explicit rendition claim keeps the mirror owned'
	pg_check ($claimedPane -match "ladder_row='claimed'") 'the claimed row keeps its provider row identity'
	pg_check ($claimedPane -match 'deletable=no') 'the claimed mirror is not offered for deletion'
}

$orphanAttr = @($lines | Where-Object { $_ -match "label: 'encoderDefAttribution'.*safe to delete" }) | Select-Object -First 1
$claimedAttr = @($lines | Where-Object { $_ -match "label: 'encoderDefAttribution'.*Mirrors" }) | Select-Object -First 1
pg_check ([bool]$orphanAttr) 'the orphan reads as free to delete, not as a live mirror'
pg_check ([bool]$claimedAttr) 'the claimed row still reads as a provider-ladder mirror'
pg_check ($text -match 'encoderDefDeleteHint.*Nothing uses this definition') `
	'the orphan carries the free-delete hint'
pg_check ($text -match 'encoderDefDeleteReason.*provider ladder') `
	'the claimed mirror carries the ladder-owned refusal'

pg_verdict 't107-orphan-attribution'
exit $global:PGCODE
