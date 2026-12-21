# t95 - the card's own track field keeps its keyboard: the in-place restatement of a definition's
# plugin field (AGENTS 9.12; the report of 2026-12-16).
#
# "On the Tracks on this connection submenu and there the encoder settings: typing into the bitrate
# field resets every keystroke the UI. So the field is not in focus. You have to type one number,
# then you are kicked out of focus and you have to click into the field again, can type the next
# number and get kicked out again." The row's property form carried the defect the def pane fixed on
# 2026-11-24: its OBSPropertiesView::Changed handler queued RestateDestinationTracks(), whose
# rebuild() emptied the table's layout with takeAt(0)+RemoveWidgetForDeletion - and that layout
# holds the row's own detail host, so the widget under the cursor was destroyed by one digit. The
# VALUE alone cannot see this: the staged number lives in the model, so a rebuilt form prints it
# again (and the old widget lives on as a hidden ghost, AGENTS 8 rule 3). The channel that separates
# the fix from the bug is the field's IDENTITY - the @0x address the field: note prints - beside the
# probe chain running past the write.
#
# What it pins down:
#   - the write lands and stays: field:destTrackDetail_a_v0View:Bitrate=4321 reads back '4321';
#   - the widget read before the write and the widget read after it are **the same object** (the
#     addresses match) - the shipped defect answered with a new address;
#   - the write disturbed no row: mtv:a's video_tracks stays '1' (a field edit is not structural);
#   - the chain runs to the last step with no MISS - a destroyed widget that the next step addresses
#     is t51's fingerprint of the page rebuild this path used to hide behind (AGENTS 8 rule 2);
#   - the artifact the resolver reads: encoders.json carries "bitrate": 4321 after Apply
#     (AGENTS 9.14, invariant 8 - nothing reaches the disk on a signal);
#   - pg_check_shutdown clean: no crash report and a zero leak ledger (§2a step 4) - no session is
#     opened here, so the two lines this case prints about teardown are the only ones a settings
#     round produces.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the gate runs the rundir binary"
	pg_verdict 't95-card-bitrate-keystroke'
	exit $global:PGCODE
}

$profile = 'pregate-t95'
[void](pg_install_profile -Name $profile -Destinations 2)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile

# The pool and the reference file: slot 0 of a names def-wide from the load, so its row's detail
# panel - and the Bitrate field inside it - is built before any step runs (t50's file shape).
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), @'
{
  "version": 1,
  "defs": [
    { "id": "def-wide", "label": "1080p30 x264", "kind": "video", "type": "obs_x264", "origin": "user",
      "canvas_index": 0, "width": 1920, "height": 1080,
      "framerate": { "numerator": 30, "denominator": 1 },
      "settings": { "bitrate": 3000, "rate_control": "CBR", "keyint_sec": 2 } }
  ]
}
'@)
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'),
	"{`"version`":1,`"video`":[`"def-wide`"],`"audio`":[]}")

# a owns its service and carries the GoLive tick off: this is one card's field, no provider is asked
# (the pump on page open dials nobody - §3e's per-destination switch, and no address to ask).
$ini = Join-Path $dir 'basic.ini'
$aAnchor = "[Stream-a]`nName=Primary`nEnabled=true`nFollowsProfileService=true"
$cur = [System.IO.File]::ReadAllText($ini)
pg_check $cur.Contains($aAnchor) 'the installed profile carries destination a'
[System.IO.File]::WriteAllText($ini, $cur.Replace($aAnchor, ($aAnchor.Replace('FollowsProfileService=true',
	'OwnService=true') + "`nEnableMultitrackVideo=false")))
[System.IO.File]::WriteAllText((Join-Path $dir 'service_a.json'),
	"{`"type`":`"rtmp_custom`",`"settings`":{`"server`":`"rtmp://127.0.0.1:1/live`",`"key`":`"pregate-t95-key-a`"}}")

# One comma-separated string, never an array on the env (AGENTS 8 rule 8 - the join is the case's
# own witness: a whole script arriving as ONE step prints MISS and measures the state before it).
$steps = @(
	'page:output', 'tab:0',
	'click:destinationExpander#0', 'delay:500',
	'find:destTrackRow_a_v0', 'find:destTrackDetail_a_v0View',
	'field:destTrackDetail_a_v0View:Bitrate',
	'field:destTrackDetail_a_v0View:Bitrate=4321',
	'delay:600',
	'field:destTrackDetail_a_v0View:Bitrate',
	'label:destBandwidthRow_a',
	'mtv:a',
	'apply', 'delay:800',
	'close'
) -join ','
$stepCount = ($steps -split ',').Count

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t95'
$env:OBS_PREGATE_UIPROBE = $shots
$env:OBS_PREGATE_UISTEPS = $steps
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'settings@3,quit@60'
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$exited = pg_wait_self_exit $proc 120
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't95'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't95-card-bitrate-keystroke'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# The probe chain has to have run past the write: a step addressing a widget of a table that was
# torn down mid-chain is the shape AGENTS 9.12 destroyed twice.
$lastStep = 0
foreach ($m in [regex]::Matches($text, 'pregate-ui step: (\d+)/')) { $lastStep = [Math]::Max($lastStep, [int]$m.Groups[1].Value) }
pg_check ($text -match 'pregate-ui armed') 'the probe armed, so the widget steps below ran'
pg_check ($lastStep -ge ($stepCount - 2)) "the chain ran to the end of the script (step $lastStep of $stepCount)"
pg_check ($text -notmatch 'pregate-ui MISS') 'every step found its widget'

pg_check ($text -match "field: 'destTrackDetail_a_v0View' row 'Bitrate' set \d+ -> '4321'") `
	'the probe wrote the Bitrate row of the card form through the widget own setter (no set note in the log)'

# The identity channel (the head of this file): read 1 sits before the write, the last read 600 ms
# after it. Both print value, class and the @0x address of the field widget.
$reads = @([regex]::Matches($text, "field: 'destTrackDetail_a_v0View' row 'Bitrate' = '(\d+)' \(([^)]*)\) @0x([0-9a-f]+)"))
pg_check ($reads.Count -ge 2) "the Bitrate row was read before and after the write (saw $($reads.Count) reads)"
if ($reads.Count -ge 2) {
	$v1 = $reads[0].Groups[1].Value
	$a1 = $reads[0].Groups[3].Value
	$vN = $reads[-1].Groups[1].Value
	$aN = $reads[-1].Groups[3].Value
	pg_say "  note  the two reads: '$v1' @0x$a1 then '$vN' @0x$aN"
	pg_check ($vN -eq '4321') "the edit survives the write's own restatement (the last read answered '$vN', expected 4321)"
	pg_check ($a1 -eq $aN) 'the field is the SAME widget across its Changed signal - a row destroyed and rebuilt hands out a new address and the keyboard dies with the old one'
} else {
	pg_check $false 'the Bitrate read lines carry a class and an @0x address'
}

# The write moved no row: the card still names exactly one video slot (a field edit is not a
# structural edit - the relayout this path used to run rebuilt every row of the table).
$vt = @()
foreach ($m in [regex]::Matches($text, "video_tracks='(\d+)'")) { $vt += $m.Groups[1].Value }
pg_check (($vt.Count -ge 1) -and (@($vt | Where-Object { $_ -ne '1' }).Count -eq 0)) "video_tracks stayed 1 across the keystroke (saw $($vt -join ','))"

# The artifact the resolver reads (AGENTS 9.14, invariant 8): Apply is what commits the staged def.
$json = Join-Path $dir 'encoders.json'
pg_check (Test-Path $json) 'Apply left an encoders.json behind'
$stored = ''
if (Test-Path $json) { $stored = [System.IO.File]::ReadAllText($json) }
pg_check ($stored -match '"bitrate":\s*4321') 'the committed encoders.json carries the number typed into the card field'

# The rebuild-loop fingerprint beside the identity assertion - printed, not asserted (t69 owns the
# asserted form; this card builds its two property forms once each and the count is the witness).
$storm = @([regex]::Matches($text, 'Unknown property combobox-editable')).Count
pg_say "  note  property-form build lines in the log: $storm (a rebuild loop runs into the hundreds)"

pg_verdict 't95-card-bitrate-keystroke'
exit $global:PGCODE