# t59 - the canvas and frame-rate matrix applies for real: 1920x1080@60, then 1280x720@30, then the box's own
# display mode at 60.
#
# AGENTS 2a (the N mode's resolution rule) and 9.14: a number the user edits must reach the object that runs
# it, and the gate reads the delivered effect, not the call that asked for it. The shape that started this
# (measured 2026-11-23, a real four-destination Go-Live session): Apply wrote BaseCX=3840/FPSCommon=60 into the
# profile, the app kept rendering 1280x720@30, and the log said nothing at all - and the next Go-Live request
# then asked the provider for a 720p30 ladder, which is the correct behaviour of a request that reports the
# live canvas (GoLiveAPI_PostData.cpp reads obs_canvas_get_video_info). t58 pins the session-shaped cause (a
# stream flag left up by a stop order); this case pins the mechanism itself, with no session in front of it, so
# a regression that has nothing to do with a stop order still lands here.
#
# The fixture starts at the canvas pg_install_profile stages (1280 wide, asserted below), so every step of the
# matrix is a real change and no step is a no-op write of the value the page already held.
#
# The score is libobs' own reset block, printed once per successful obs_reset_video: its "base resolution:"
# and "fps:" lines - paired inside the block, see the scan below - must name the canvases in the order they
# were applied.
# BaseCX in the profile file is only a **stored** value - the pair of the two is the whole defect, so the case
# asserts both.
#
# The third step is the box's own display mode, read from Win32_VideoController at run time: baseResolution's
# item list is built from the screen geometries plus 1920x1080 and 1280x720 (LoadResolutionLists' addRes
# calls), so a hardcoded 3840x2160 would MISS on a 1080p box. When the native mode is one of the first two, the
# third step is dropped and the note says so - the case never passes vacuously, it names the steps it ran.
#
# The run closes itself (close, then quit@), launches by the portable/cwd rules (AGENTS 4 and 6), and fails on
# any "were remaining" line (AGENTS 3b). No ingest, no streaming: the case is about the video mode.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

$profile = 'pregate-t59'
[void](pg_install_profile -Name $profile -Destinations 1)
$dir = Join-Path $PG.Profiles $profile
$ini = Join-Path $dir 'basic.ini'

$cur = [System.IO.File]::ReadAllText($ini)
if ($cur -match '(?m)^BaseCX=(\d+)') { $startW = $matches[1] } else { $startW = 'nothing' }
if ($cur -match '(?m)^FPSCommon=(\d+)') { $startFps = $matches[1] } else { $startFps = 'nothing' }
pg_say "  note  the fixture starts at base width $startW, FPSCommon $startFps - the matrix changes from there"
pg_check ($startW -ne '1920') 'the fixture does not start on the first matrix target, so that Apply is a change'

# The box's native display mode: the entry the base-resolution list is guaranteed to carry for an attached
# screen, and the canvas the user wants tests to run at (3840x2160@60 on this box).
$natW = 0
$natH = 0
foreach ($vc in Get-CimInstance Win32_VideoController) {
	$w = 0
	$h = 0
	if ([int]::TryParse([string]$vc.CurrentHorizontalResolution, [ref]$w) -and
	    [int]::TryParse([string]$vc.CurrentVerticalResolution, [ref]$h)) {
		if (($w * $h) -gt ($natW * $natH)) {
			$natW = $w
			$natH = $h
		}
	}
}
$nativeText = ''
if ($natW -gt 0 -and $natH -gt 0) { $nativeText = "$natW" + 'x' + "$natH" }
pg_say "  note  the display mode this box reports: '$nativeText' (the base-resolution list carries the screen geometries)"
# 1920x1080 and 1280x720 are entries LoadResolutionLists adds on every box (its addRes calls), and fpsCommon's
# items are the plain numbers of the .ui file. The 1500 ms after an apply is for the reset, the preview resize
# and the scene-collection migration to land before the page is read again; the probe's own steps are 300 ms
# apart (AGENTS 8 rule 5).
$want = @(
	@{ res = '1920x1080'; fps = '60/1'; tag = 'a' },
	@{ res = '1280x720'; fps = '30/1'; tag = 'b' }
)
$steps = @('page:video', 'label:baseResolution:before', 'label:fpsCommon:before')
foreach ($m in $want) {
	$steps += ('combo:baseResolution:' + $m.res)
	$steps += 'delay:400'
	$steps += ('combo:outputResolution:' + $m.res)
	$steps += 'delay:400'
	$steps += ('combo:fpsCommon:' + $m.fps.Split('/')[0])
	$steps += 'delay:400'
	$steps += 'apply'
	$steps += 'delay:1500'
	$steps += ('label:videoMsg:after-' + $m.tag)
}
if ($nativeText -and $nativeText -ne '1920x1080' -and $nativeText -ne '1280x720') {
	$want += @{ res = $nativeText; fps = '60/1'; tag = 'c' }
	$steps += ('combo:baseResolution:' + $nativeText)
	$steps += 'delay:400'
	$steps += ('combo:outputResolution:' + $nativeText)
	$steps += 'delay:400'
	$steps += 'combo:fpsCommon:60'
	$steps += 'delay:400'
	$steps += 'apply'
	$steps += 'delay:1500'
	$steps += 'label:videoMsg:after-c'
}
$steps += @('pagegeom:video', 'grab:video', 'close')
pg_say ('  note  matrix steps in this run: ' + (($want | ForEach-Object { $_.res + '@' + $_.fps }) -join ', '))

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t59'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

$env:OBS_PREGATE_UIPROBE = $shots
# The step list reaches the probe as ONE comma-separated string: the probe splits the environment value on
# ',' (the separator its verb list uses), while assigning a PowerShell array to $env: joins it with **spaces**.
# Measured 2026-11-29 on this case: the probe armed "1 step(s)", the single step was the whole script, it
# answered `pregate-ui MISS: ... 'video label' is not a settings page`, applied nothing, and the reset blocks
# the case scores never appeared - a red that blamed the product for the harness's own separator.
$env:OBS_PREGATE_UISTEPS = ($steps -join ',')
$stepsRun = $steps.Count
$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'settings@8,quit@60'
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$exited = pg_wait_self_exit $proc 110
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } } else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't59'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't59-canvas-matrix'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited
# The dialog applied, the probe armed and ran to its last step, and every name resolved. A chain that stops
# early scores the state before the edit (AGENTS 9.12), so the last step number is asserted, and a MISS - a
# widget name the page does not have, or a combo entry it does not carry - fails the case.
pg_check ($text -match 'Settings changed \(') 'the dialog reported an applied change'
pg_check ($text -match 'pregate-ui armed') 'the UI probe armed (OBS_PREGATE_UIPROBE reached the dialog)'
pg_check ($text -match "pregate-ui step: $stepsRun/$stepsRun") "the step script ran through its last step ($stepsRun steps)"
pg_check ($text -notmatch 'pregate-ui MISS') 'every probe step found its widget (a MISS names the entry that is not there)'
$msg = ''
$msgs = @([regex]::Matches($text, "label: 'videoMsg' text='([^']*)'") | ForEach-Object { $_.Groups[1].Value })
if ($msgs.Count -gt 0) { $msg = $msgs[-1] }
pg_say "  note  the Video page's message line after the last Apply: '$msg' ($($msgs.Count) label reading(s) over the run)"

# The applied canvases, in the order they were asked for. libobs prints one reset block per successful
# obs_reset_video and the block carries both lines, so pairing them is the effect on the running app - the
# only witness that separates "the profile stores it" from "the canvas is it" (AGENTS 9.14).
#
# Three facts about the block's shape decide how it is scanned, all measured on this case's own log
# (2026-11-29, the run that reported 0 blocks for 3 applies while the profile file carried the last one):
#   - obs.c's reset_video emits the block as ONE blog call with embedded newlines, and the log file's writer
#     stamps **every** resulting line with its own "HH:MM:SS.mmm: " prefix - so "base resolution:" is never at
#     a line start and an anchored `^base resolution:` matches nothing;
#   - each line of the block is prefixed by a **tab** (the format string's `\t`);
#   - the app's startup prints a block of its own for the canvas it opened with (here 1280x720@30), so the
#     matrix is the sequence's **tail**, not its head - comparing from index 0 scored the startup canvas
#     against matrix step 1.
# Pairing canvas and frame rate **inside one block** (one scan, the two groups of the same match) is what
# keeps a block that names only one of the two from pairing against the next block's line.
$blocks = @([regex]::Matches($text, 'base resolution:\s+(\d+x\d+)[\s\S]{0,200}?fps:\s+(\d+/\d+)'))
$paired = @($blocks | ForEach-Object { $_.Groups[1].Value + '@' + $_.Groups[2].Value })
pg_say ('  note  reset blocks in document order: ' + ($paired -join ', '))
pg_check ($paired.Count -ge 1) "the log carries a reset block that names both its canvas and its frame rate ($($paired.Count) block(s))"
pg_check ($paired.Count -ge $want.Count) "every matrix step reached libobs ($($paired.Count) block(s) for $($want.Count) applies)"
$tail = @()
if ($paired.Count -ge $want.Count) { $tail = $paired[($paired.Count - $want.Count)..($paired.Count - 1)] }
pg_say ('  note  the matrix is the tail of that: ' + ($tail -join ', ') + ' (blocks before it: ' +
	($paired.Count - $want.Count) + ')')
for ($i = 0; $i -lt $want.Count; $i++) {
	$expect = $want[$i].res + '@' + $want[$i].fps
	$seen = ''
	if ($i -lt $tail.Count) { $seen = $tail[$i] }
	pg_check ($seen -eq $expect) "matrix step $($i + 1) is the canvas the app renders: $expect (the log says '$seen')"
}
pg_check ($text -notmatch 'video mode not applied') 'no Apply needed the refusal: the video mode was never blocked'

# And the profile keeps what the app applied, for the next launch.
$stored = [System.IO.File]::ReadAllText($ini)
$lastW = $want[-1].res.Split('x')[0]
$lastFps = $want[-1].fps.Split('/')[0]
pg_check ($stored -match ('(?m)^BaseCX=' + $lastW)) "the profile kept the resolution that was applied ($($want[-1].res))"
pg_check ($stored -match ('(?m)^FPSCommon=' + $lastFps)) "the profile kept the frame rate that was applied ($($want[-1].fps))"

pg_verdict 't59-canvas-matrix'
exit $global:PGCODE

