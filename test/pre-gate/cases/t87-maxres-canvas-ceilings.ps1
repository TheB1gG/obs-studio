# t87 - the destination card's "Maximum Video Resolution" ceilings follow the canvas **when the canvas moves**,
# which is when the user presses Apply or OK on the Video page - and not before.
#
# WHY THIS CASE EXISTS. The row offers the sizes and rates a session can be asked for, so its two dropdowns are a
# function of one number: the canvas and frame rate that are running. Both lists were filled once, where the card
# was built, from obs_get_video_info() read at that moment (OBSBasicSettings_Destinations.cpp). The dialog's Apply
# runs OBSBasic::ResetVideo(), the canvas moves underneath the open dialog, and the row kept offering the ceiling
# it opened with. The user's report of 2026-12-07: "I changed in the video tab from 1280x720 to 3840x2160 but it
# shows under maximum video resolution in the drop down still only 1280x720 as max" - so the bigger ladder had to
# be typed, and the row could not even name the picture the provider would be asked about.
#
# The sentence under the row had already been made live-aware in RefreshDestinationLadderState; the lists never
# were, and the card's own closure re-wrote that sentence from values captured at build - the two halves of the
# same mistake. RestateMaxResRow is the row's one writer now, called by the build and by that restatement
# (AGENTS 9.1: one read, one owner, all the widgets that answer that one question; 9.14: one mechanism per
# computation), and SaveSettings reaches it after ResetVideo - which is why the pass exists for Apply and OK and
# for nothing a keystroke does.
#
# WHAT THIS CASE PINS DOWN, in one launch and one card, on four reads of the probe's mtv: line:
#
#   1 the baseline: the fixture runs 1280x720@30, the list's top entry is 1280x720 and live_canvas says the same.
#   2 NOT ON THE FLY: the Video page is moved to 1920x1080@60 and **not** applied; the list and live_canvas must
#     be exactly what read 1 said. A row that tracked keystrokes would pass reads 3 and 4 and fail here - the
#     staged values on that tab are edits the user has not committed, and the row answers about the picture that
#     runs (the same read the Go-Live request itself makes).
#   3 THE APPLY LANDS: after Apply, live_canvas says 1920x1080@60, the size list's top entry is 1920x1080 with
#     1280x720 now an entry below it, the rate decimator starts at 60, and the greyed Auto field's own text moved
#     to 1920x1080 - the row reports the session it is really in.
#   4 IT IS A FUNCTION, NOT A ONE-WAY GROWTH: applying 1280x720@30 back takes the ceiling down again.
#
# Reads 2 and 3 validate each other: if the Video page had never moved, read 3 would equal read 1 and fail; if the
# row tracked keystrokes, read 2 would fail. The canvas behind them is scored the way t59 scores it - on libobs'
# own reset blocks, in document order - because a dropdown that matches a canvas the app never adopted would be a
# well-dressed lie, and 'video mode not applied' must never appear.
#
# Nothing is killed and nothing streams: the run closes its dialog and ends on its own quit action, and
# pg_check_shutdown fails on any "were remaining" line (AGENTS 3b) or a crash report newer than the launch.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
# A review window a human is looking at is not a stray. OBS_PREGATE_KEEP_PID carries its pid (comma-separated)
# when a single case is being driven next to one; the helper names what it left running on the record (AGENTS 9.10:
# a destructive helper declares what a caller may protect, and a flag it does not know is a bind-time failure).
$t87Keep = @()
if ($env:OBS_PREGATE_KEEP_PID) {
	$t87Keep = @($env:OBS_PREGATE_KEEP_PID -split '[,\s]+' | Where-Object { $_ } | ForEach-Object { [int]$_ })
}
pg_kill_strays -ExcludePid $t87Keep

$profile = 'pregate-t87'
[void](pg_install_profile -Name $profile -Destinations 1)
$dir = Join-Path $PG.Profiles $profile
$ini = Join-Path $dir 'basic.ini'

# The two canvases the matrix walks. The fixture starts on the first (profile-basic.ini's [Video]) and both are
# entries LoadResolutionLists adds on every box, so neither combo step can MISS on a smaller screen.
$from = @{ res = '1280x720'; fps = '30' }
$to = @{ res = '1920x1080'; fps = '60' }
pg_say "  note  the row starts at $($from.res)@$($from.fps) and the case applies $($to.res)@$($to.fps) over it"

$steps = @(
	'page:output',
	# The '#' index is 0-based (OBSBasicSettings_UiProbe.cpp: "the part after '#' is not a 0-based index"), and
	# this fixture installs exactly ONE destination card (pg_install_profile -Destinations 1), so asking for the
	# second expander could only MISS: the probe answered "no widget #1 named 'destinationExpander' (1 match(es)
	# of this name)" on three consecutive runs. A bare name reaches the first match, which is card a - the card
	# every mtv: read below asks about.
	'click:destinationExpander', 'delay:400',
	'mtv:a',                                             # read 1: the baseline
	'page:video',
	('combo:baseResolution:' + $to.res), 'delay:400',
	('combo:outputResolution:' + $to.res), 'delay:400',
	('combo:fpsCommon:' + $to.fps), 'delay:400',
	'page:output',
	'mtv:a',                                             # read 2: staged, NOT applied - nothing may have moved
	'page:video',
	'apply', 'delay:2000',
	'page:output',
	'mtv:a',                                             # read 3: applied - the ceilings followed
	'page:video',
	('combo:baseResolution:' + $from.res), 'delay:400',
	('combo:outputResolution:' + $from.res), 'delay:400',
	('combo:fpsCommon:' + $from.fps), 'delay:400',
	'apply', 'delay:2000',
	'page:output',
	'mtv:a',                                             # read 4: applied back down
	'grab:output',
	'close'
)
# ONE comma-separated string: assigning a PowerShell array to $env: joins it with spaces, and the probe would then
# arm a single step holding the whole script (AGENTS 8 rule 8, measured 2026-11-29).
$env:OBS_PREGATE_UISTEPS = ($steps -join ',')
$stepsRun = ($steps -join ',').Split(',').Count

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t87'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$env:OBS_PREGATE_UIPROBE = $shots
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'settings@6,quit@95'
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$exited = pg_wait_self_exit $proc 160
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't87'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't87-maxres-canvas-ceilings'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

pg_check ($text -match 'Settings changed \(') 'the dialog reported an applied change (Apply reached SaveSettings)'
pg_check ($text -match 'pregate-ui armed') 'the UI probe armed (OBS_PREGATE_UIPROBE reached the dialog)'
pg_check ($text -match "pregate-ui step: $stepsRun/$stepsRun") "the step script ran through its last step ($stepsRun steps)"
pg_check ($text -notmatch 'pregate-ui MISS') 'every probe step found its widget (a MISS names the entry that is not there)'
pg_check ($text -notmatch 'video mode not applied') 'no Apply needed the refusal: the video mode was never blocked'

# The canvas the app really adopted, in document order. The startup block is the sequence's head, so the two
# applies are its tail (the scan and its traps are t59's, measured 2026-11-29: every line of the block carries
# its own timestamp prefix, so nothing here may anchor at a line start).
$blocks = @([regex]::Matches($text, 'base resolution:\s+(\d+x\d+)[\s\S]{0,200}?fps:\s+(\d+/\d+)'))
$paired = @($blocks | ForEach-Object { $_.Groups[1].Value + '@' + $_.Groups[2].Value })
pg_say ('  note  reset blocks in document order: ' + ($paired -join ', '))
pg_check ($paired.Count -ge 3) "the startup block and both applies reached libobs ($($paired.Count) block(s))"
$applied = @()
if ($paired.Count -ge 3) { $applied = $paired[($paired.Count - 2)..($paired.Count - 1)] }
pg_check ($applied.Count -eq 2 -and $applied[0] -eq ($to.res + '@' + $to.fps + '/1')) `
	"the first Apply moved the canvas to $($to.res)@$($to.fps) (the block says '$($applied[0])')"
pg_check ($applied.Count -eq 2 -and $applied[1] -eq ($from.res + '@' + $from.fps + '/1')) `
	"the second Apply moved it back to $($from.res)@$($from.fps) (the block says '$($applied[1])')"

function pg_mtv_lines([string]$id)
{
	return @([regex]::Matches($text, "(?m)^.*pregate-ui mtv: '$id' .*$") | ForEach-Object { $_.Value.Trim() })
}
function pg_field([string]$line, [string]$name)
{
	return [regex]::Match($line, "$name='([^']*)'").Groups[1].Value
}

$reads = @(pg_mtv_lines 'a')
pg_check ($reads.Count -eq 4) "the card answered the probe on all four reads ($($reads.Count))"
if ($reads.Count -lt 4) {
	foreach ($r in $reads) { pg_say "  mtv   $r" }
	pg_verdict 't87-maxres-canvas-ceilings'
	exit $global:PGCODE
}
$base = $reads[0]
$staged = $reads[1]
$up = $reads[2]
$down = $reads[3]

# Read 1 - the baseline the fixture stages.
pg_check ((pg_field $base 'live_canvas') -eq ($from.res + '@' + $from.fps + '/1')) `
	"the card opened on the session the fixture starts: $(pg_field $base 'live_canvas')"
$baseItems = pg_field $base 'maxres_items'
$baseTop = ($baseItems -split '\|')[0]
pg_check ($baseTop -eq $from.res) "the size list's ceiling was the canvas it opened with ('$baseTop')"
pg_check ($baseItems -match '640x360') "and halved down from it ('$baseItems')"
$baseFps = pg_field $base 'maxres_fps_items'
pg_check (($baseFps -split '\|')[0] -eq $from.fps) "the rate list's ceiling was the frame rate it opened with ('$baseFps')"
pg_check ((pg_field $base 'size_auto') -eq 'yes') "the row starts in Auto, reporting the session ('$(pg_field $base size_auto)')"
pg_check ((pg_field $base 'claim_size') -eq '(canvas)') "with no claim behind it ('$(pg_field $base claim_size)')"
pg_check ((pg_field $base 'maxres_field') -eq $from.res) "and the field shows the session's picture ('$(pg_field $base maxres_field)')"
pg_say "  note  the row's state on this card: row=$(pg_field $base maxres_row) auto=$(pg_field $base maxres_auto)"

# Read 2 - the requirement the user set: not while I just type there.
pg_check ((pg_field $staged 'maxres_items') -eq $baseItems) `
	"a staged, un-applied Video edit moved no ceiling (stayed '$baseItems', became '$(pg_field $staged maxres_items)')"
pg_check ((pg_field $staged 'maxres_fps_items') -eq $baseFps) `
	"and no rate ceiling (stayed '$baseFps', became '$(pg_field $staged maxres_fps_items)')"
pg_check ((pg_field $staged 'live_canvas') -eq (pg_field $base 'live_canvas')) `
	"the session the row reads is still the one that runs ('$(pg_field $staged live_canvas)')"
# Read 3 - the Apply is what rebuilds it.
pg_check ((pg_field $up 'live_canvas') -eq ($to.res + '@' + $to.fps + '/1')) `
	"the Apply moved the session the row reads: $(pg_field $up 'live_canvas')"
$upItems = pg_field $up 'maxres_items'
$upTop = ($upItems -split '\|')[0]
pg_check ($upTop -ne $baseTop) "the ceiling moved off '$baseTop'"
pg_check ($upTop -eq $to.res) "to the canvas that now runs ('$upTop')"
pg_check ($upItems -match '1280x720') "and the old canvas is an entry inside the list, not its top ('$upItems')"
$upFps = pg_field $up 'maxres_fps_items'
pg_check (($upFps -split '\|')[0] -eq $to.fps) "the rate list's ceiling moved with it ('$baseFps' -> '$upFps')"
pg_check ((pg_field $up 'maxres_field') -eq $to.res) `
	"the greyed Auto field reports the session it belongs to now ('$(pg_field $up maxres_field)')"
pg_check ((pg_field $up 'maxres_info') -match '1920x1080') `
	"and the sentence under the row names it too ('$(pg_field $up maxres_info)')"

# Read 4 - the ceilings are a function of the canvas, not a one-way growth.
$downItems = pg_field $down 'maxres_items'
pg_check (($downItems -split '\|')[0] -eq $from.res) `
	"applying the smaller canvas takes the ceiling back down ('$(($downItems -split '\|')[0])')"
pg_check ((pg_field $down 'maxres_field') -eq $from.res) "and the field's text with it ('$(pg_field $down maxres_field)')"
pg_check ((pg_field $down 'maxres_fps_items') -eq $baseFps) "and the rate list is the one the run started with ('$baseFps')"

# The on-disk truth of the last Apply, beside the widget's claim (AGENTS 9.14: the file and the picture agree).
$finalIni = [System.IO.File]::ReadAllText($ini)
pg_check ($finalIni -match '(?m)^BaseCX=1280') 'the profile kept the canvas that was applied last'
pg_check ($finalIni -match '(?m)^FPSCommon=30') 'and its frame rate'

pg_verdict 't87-maxres-canvas-ceilings'
exit $global:PGCODE


