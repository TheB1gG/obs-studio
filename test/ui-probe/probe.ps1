<#
	The native UI probe driver: launches the local portable rundir OBS, opens the settings dialog through
	the pre-gate action hook, runs a step script inside the dialog, and reports what Qt's own layout
	machinery said. The pixels come from QWidget::grab() and the geometry from minimumSizeHint()/sizeHint()/
	minimumWidth(), so no UI Automation, no desktop screenshot and no DPI math are involved - and a grab of
	a scroll area's content widget carries the rows the viewport hides, which is the whole reason this
	exists (AGENTS.md section 8, verbs in the C++ header of OBSBasicSettings_UiProbe.cpp).

	  pwsh -NoProfile -File test/ui-probe/probe.ps1                          # the default pass: Output page
	  pwsh -NoProfile -File test/ui-probe/probe.ps1 -Steps "page:output,tab:1,geom:rec,grab:rec"
	  pwsh -NoProfile -File test/ui-probe/probe.ps1 -Tag narrow -Steps "size:900x620,page:output,geom:narrow,grab:narrow"
	  pwsh -NoProfile -File test/ui-probe/probe.ps1 -Out scratch/tmp/uishots -QuitAt 60 -OpenAt 3
	  pwsh -NoProfile -File test/ui-probe/probe.ps1 -ShowGeom pick0          # full dump of one tag
	  pwsh -NoProfile -File test/ui-probe/probe.ps1 -Profile prebuilt -ReuseProfile   # measure a profile as it stands (a real multitrack ladder)
	  pwsh -NoProfile -File test/ui-probe/probe.ps1 -ExcludePid 31476   # ... and leave the review window a human is judging alive (AGENTS 9.10)
	  pwsh -NoProfile -File test/ui-probe/probe.ps1 -DryRun                  # print the launch, run nothing

	Grabs land in -Out (default scratch/tmp/uishots, AGENTS.md section 5: nothing outside the repository),
	beside <tag>.log - the OBS log of the run, which carries every geometry line. The run ends with a
	scripted quit (OBS_PREGATE_ACTIONS quit@<s>): a killed OBS tests no shutdown at all, and the probe's
	verdicts then cover a session that never closed. Scale/crop a grab with test/ui-probe/imgscale.ps1.
#>
param(
	[string]$Steps = 'page:output,tab:0,geom:out-stream,grab:out-stream,shot:out-stream,win:dialog',
	[string]$Tag = 'run',
	[string]$Out = '',
	[string]$Profile = 'uiprobe',
	# The scene collection to launch with. It defaults to -Profile because the two have always shared a name here
	# (pg_install_collection writes one named after the profile), but a REAL session does not: the review session
	# runs profile `twitch_test_provider` with collection `review-twitch`, and a probe that silently substitutes
	# the profile's own collection measures an empty scene list instead of the scenes the user is looking at -
	# which is precisely the wrong witness for a "the grid is empty" report.
	[string]$Collection = '',
	[int]$Destinations = 1,
	[int]$OpenAt = 3,
	[int]$QuitAt = 40,
	[switch]$ReuseProfile,
	# A process this probe owns but must not stop: the review instance a human is looking at. pg_kill_strays
	# already declares the exclusion (AGENTS 9.10) - without the driver passing it, a probe run closed the
	# window the person at the desk was judging, which is the one thing that rule exists to prevent. It stays
	# named on the record as "left running, it is excluded (a review window)".
	[int[]]$ExcludePid = @(),
	[string]$ShowGeom = '',
	[switch]$DryRun
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
Set-Location $repo
. (Join-Path $repo 'test\pre-gate\lib\pregate.ps1')

$outDir = if ($Out) { $Out } else { Join-Path $repo 'scratch\tmp\uishots' }
# OBS resolves this path from ITS working directory (bin/64bit, AGENTS.md section 4), so hand it an
# absolute one: a relative -Out used to put the grabs under rundir/.../bin/64bit/scratch/...
$outDir = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($outDir)
$actions = "settings@$OpenAt,quit@$QuitAt"
$collection = if ($Collection) { $Collection } else { $Profile }

if ($DryRun) {
	"would run: OBS_PREGATE_UIPROBE=$outDir"
	"         OBS_PREGATE_UISTEPS=$Steps"
	"         OBS_PREGATE_ACTIONS=$actions"
	"         $PSHOME\obs64.exe --portable --profile $Profile --collection $collection --disable-shutdown-check --disable-updater --no-crash-dialog"
	"         (cwd: $($PG.Wd))"
	exit 0
}

New-Item -ItemType Directory -Force -Path $outDir | Out-Null
pg_kill_strays -ExcludePid $ExcludePid
if ($ReuseProfile) {
	# The profile IS the test input here: a pre-built one - a real multitrack ladder, a hand-made pool, a
	# provider endpoint - is measured as it stands. pg_install_profile would rewrite basic.ini from its
	# template and flatten exactly what such a probe is about.
	$ini = Join-Path $PG.Profiles (Join-Path $Profile 'basic.ini')
	if (-not (Test-Path $ini)) {
		throw "-ReuseProfile: no profile at $ini - build it first, or drop the switch"
	}
	"using the profile as it stands: $Profile"
} else {
	[void](pg_install_profile -Name $Profile -Destinations $Destinations)
	[void](pg_install_collection -Name $Profile)
}
$logsBefore = pg_log_names

"launching OBS: $actions, steps=$Steps"
$env:OBS_PREGATE_UIPROBE = $outDir
$env:OBS_PREGATE_UISTEPS = $Steps
$proc = pg_start_obs -Profile $Profile -Collection $collection -Actions $actions
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

# OBS has to close itself (AGENTS.md section 3): the scripted quit is the only shutdown the probe tests, so a
# run that ends in Stop-Process has no teardown behind its verdicts and says so on the record.
$exited = pg_wait_self_exit $proc ($QuitAt + 60)
if (-not $exited) {
	"NOTE: OBS did not quit on its own - killed, so this run tests NO shutdown"
	try { $proc.Kill(); $null } catch {}
	Start-Sleep -Seconds 3
} else {
	"OBS quit by itself (exit $($proc.ExitCode))"
}

$log = pg_newest_log $logsBefore
if (-not $log) { 'no new OBS log found - the launch produced nothing to read'; exit 1 }
$logCopy = Join-Path $outDir "$Tag.log"
Copy-Item -LiteralPath $log.FullName -Destination $logCopy -Force
"text of this run: $logCopy"

$text = [System.IO.File]::ReadAllText($logCopy)
$probe = @($text -split "`r?`n" | Where-Object { $_ -match 'pregate-ui' })
$geom = @($probe | Where-Object { $_ -match 'pregate-ui GEOM' })
$notes = @($probe | Where-Object { $_ -notmatch 'pregate-ui GEOM' })
$miss = @($probe | Where-Object { $_ -match 'pregate-ui MISS' })

"--- probe trace ($($notes.Count) lines, geometry dump: $($geom.Count)) ---"
$notes | ForEach-Object { $_ -replace '^\s*\d+:\d+:\d+\.\d+:\s*', '' }

if ($miss.Count) {
	"--- MISS ($($miss.Count)) - a step asked for a widget that is not there ---"
	$miss | ForEach-Object { $_ -replace '^\s*\d+:\d+:\d+\.\d+:\s*', '' }
}

"--- geometry verdicts ---"
# One group per tag: a `geom`/`pagegeom` step writes a header line (the dialog and root sizes it measured at)
# and one line per widget. The tags are what a step script names each measurement with, so a verdict reads as
# "the narrow dialog clipped 3 widgets" rather than as a line count.
$byTag = @{}
foreach ($line in $geom) {
	if ($line -notmatch 'GEOM\s+(\S+)\s*[|:]') { continue }
	$tag = $matches[1]
	if (-not $byTag.ContainsKey($tag)) { $byTag[$tag] = @{ hdr = ''; wide = @(); below = @(); hidden = 0; rows = 0 } }
	if ($line -match 'GEOM\s+\S+: dialog=') {
		$byTag[$tag].hdr = ($line -replace '^.*GEOM\s+', '')
	} else {
		$byTag[$tag].rows++
		if ($line -match ' WIDE') { $byTag[$tag].wide += ($line -replace '.*GEOM \S+ \| ', '') }
		if ($line -match ' BELOW') { $byTag[$tag].below += ($line -replace '.*GEOM \S+ \| ', '') }
		if ($line -match ' HIDDEN') { $byTag[$tag].hidden++ }
	}
}
foreach ($tag in $byTag.Keys | Sort-Object) {
	$g = $byTag[$tag]
	"{0,-18} {1,4} widgets  WIDE={2}  BELOW={3}  HIDDEN={4}  | {5}" -f `
		$tag, $g.rows, $g.wide.Count, $g.below.Count, $g.hidden, $g.hdr
	foreach ($w in $g.wide) { '    WIDE  ' + $w }
	foreach ($b in $g.below | Select-Object -First 8) { '    BELOW ' + $b }
}
$wideAll = @($byTag.Values | ForEach-Object { $_.wide }).Count
"verdict: $wideAll WIDE and $(@($byTag.Values | ForEach-Object { $_.below }).Count) BELOW over $($byTag.Count) measurement(s)"


if ($ShowGeom) {
	"--- full geometry dump: $ShowGeom ---"
	$geom | Where-Object { $_ -match ("GEOM " + [regex]::Escape($ShowGeom)) } |
		ForEach-Object { $_ -replace '^\s*\d+:\d+:\d+\.\d+:\s*', '' }
}

"--- grabs ---"
Get-ChildItem $outDir -Filter '*.png' | Sort-Object LastWriteTime |
	ForEach-Object { '  {0,-28} {1,9:N0} bytes  {2}' -f $_.Name, $_.Length, $_.LastWriteTime.ToString('HH:mm:ss') }
"exit code: $(if ($miss.Count) { 1 } else { 0 })  (a MISS line is a failed step)"
exit $(if ($miss.Count) { 1 } else { 0 })
