# t94 - the Scene Grid dock's + adds a scene TO THE GRID: no folder menu on that row, and every glyph of both
# rows paints with the themed (white) icon (AGENTS 9.2, 9.22 and the theme-hook rule in ThemeToolbarRow).
#
# The report this case exists for (2026-12-10, at the window, on the review build of round 167):
#
#   "For the Scene Grid we have still the sign Add which lets you add a scene and a Folder which make no sense,
#    since the grid does not have folders. Can you replace that by a normal + which adds directly a scene?
#    2. the - of removeselecteditem and the open scene filters button have for the scene grid the wrong color,
#    they are black instead of white"
#
# Two separate defects, one row.
#
# (a) The + was OBSBasic::CreateSceneAddMenuButton, and OBSBasic.cpp used to hand it to BOTH docks on the
#     reasoning that neighbouring docks must not offer two different + buttons. A folder is a row of the tree -
#     this grid's cells are scenes, one per cell, with no nesting - so the grid's row offered a command whose
#     result that surface cannot show (AGENTS 9.2). The dock now owns its + as a named QAction
#     (sceneGridAddAction -> OBSBasic::AddSceneToGrid), which creates the scene and, in the Manual view, appends
#     it to manualUuids. The append is the part a gate has to prove: the Manual grid shows only what its list
#     holds (SyncSceneGrid walks manualUuids, not the tree), so a + that created a scene without appending it
#     would press, prompt, create - and show the person nothing (AGENTS 9.14).
#
# (b) The colour. OBS themes a toolbar glyph with a stylesheet rule matching the **class** property
#     (.icon-trash, .icon-filter, .icon-up, .icon-down, .icon-plus in frontend/data/themes/Yami.obt), and a
#     stylesheet reads the object it polishes - for a toolbar entry that is the QToolButton, not the QAction.
#     OBSBasic.ui declares the hook on the action, so it landed where the style never looks and the button
#     painted the monochrome SVG the form shipped; the + of that same row was white all along because it is a
#     created QToolButton carrying the property itself. OBSBasic::SetupSceneGridToolbar now carries each
#     action's declared hook onto its button (ThemeToolbarRow) for both rows, and this case reads the rendered
#     pixels of the result: mainlabel's per-entry bl= is the mean luminance of the icon as painted, so "black
#     instead of white" is an assertion and not a look.
#
# Why the tree keeps its menu button and this case checks it: the retirement is the grid's, not the feature's -
# a folder still has to be creatable from the surface that shows folders (AGENTS 9.11: a command is not retired
# before its replacement exists). The two rows therefore differ in their first entry **by design**, and the pair
# of readings below is what stops someone "tidying" them back into one button.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the probe runs in-process, so it needs the rundir binary"
	pg_verdict 't94-scene-grid-add-button'
	exit $global:PGCODE
}

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t94'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

$sceneNames = @()
for ($i = 1; $i -le 3; $i++) { $sceneNames += "Plus Scene $i" }
$addedName = 'Scene From Plus'

$profile = 'pregate-t94-grid-plus'
[void](pg_install_profile -Name $profile -Destinations 1)

# The fixture writes the name key it is filed under (AGENTS 9.21): RefreshSceneCollectionCache keys on the JSON
# 'name', so a copied fixture that keeps another file's name is shadowed by it in silence - and this case would
# then drive the commands of a collection it never loaded (measured on t93 the same day).
$base = [System.IO.File]::ReadAllText((Join-Path $PG.Fixtures 'collection-empty.json')) | ConvertFrom-Json
$sources = @()
$order = @()
$layout = @()
$n = 0
foreach ($name in $sceneNames) {
	$copy = $base.sources[0] | ConvertTo-Json -Depth 20 | ConvertFrom-Json
	$copy.name = $name
	$copy.uuid = "kkkk{0:d4}-2222-3333-4444-555566667777" -f $n
	$sources += $copy
	$order += [pscustomobject]@{ name = $name }
	$layout += [pscustomobject]@{ name = $name; type = 'scene' }
	$n++
}
$base.name = $profile
$base.sources = $sources
$base.scene_order = $order
$base.current_scene = $sceneNames[0]
$base.current_program_scene = $sceneNames[0]
$base.scene_layout = ($layout | ConvertTo-Json -Compress -Depth 10)

$colPath = Join-Path $PG.Scenes "$profile.json"
if (Test-Path $colPath) { Remove-Item $colPath -Force }
[System.IO.File]::WriteAllText($colPath, ($base | ConvertTo-Json -Depth 30))
pg_say "  note  fixture collection: $($sceneNames.Count) scenes at $colPath"

# ONE comma-separated string (AGENTS 8 rule 8).
#
# State each step must leave:
#   seed  1+2              tree 1 2 3       grid 1 2          (Manual view; the drag is the path a person uses)
#   row reads              both toolbars measured, pixels included
#   press +                the modal name prompt is up        (the press is queued, so the script stays free)
#   dialog:text=           the prompt accepted with the new name
#   after-plus             tree 1 2 3 +new   grid 1 2 new     <- the append this case exists for
$steps = @(
	'maindock:sceneGridDock:show', 'delay:600',
	'griddrag:Plus Scene 1+Plus Scene 2:seed', 'delay:900',
	'mainlabel:sceneGridToolbar:gridrow', 'delay:300',
	'mainlabel:scenesToolbar:treerow', 'delay:300',
	'mainclick:sceneGridAddAction:press-plus', 'delay:800',
	"dialog:text=$addedName", 'delay:1800',
	'gridmode:after-plus', 'delay:400',
	'main:sceneGrid'
) -join ','
$stepCount = $steps.Split(',').Count

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names

$env:OBS_PREGATE_UIPROBE = $shots
$env:OBS_PREGATE_UISTEPS = $steps
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'mainprobe@3,quit@95'
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$exited = pg_wait_self_exit $proc 170
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $null = $proc.Kill() } catch { }; Start-Sleep -Seconds 2 }

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name 't94-grid-add-button'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't94-scene-grid-add-button'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)

$crashes = pg_new_crashes $crashesBefore
$null = pg_check_shutdown -logText $text -crashes $crashes -exitCode $exitCode -selfExited $exited

# This case creates a scene and touches no encoder, output or service, so the counter is the docks' own.
$leakLine = [regex]::Match($text, 'Number of memory leaks: (\d+)').Groups[1].Value
pg_say "  note  shutdown leak counter: '$leakLine'"

# --- the probe ran, and reached its last step ----------------------------------------------------------
pg_check ($text -match 'pregate-ui armed') 'the probe armed (OBS_PREGATE_UIPROBE reached the process)'
pg_check ($text -notmatch 'pregate-ui MISS') 'no probe step pointed at a widget this build does not have'
pg_check ($text -match "pregate-ui step: $stepCount/$stepCount") `
	"the chain reached its last step ($stepCount) - a run that stopped at the name prompt scored the row before it"

# --- the seed: a Manual list of two, through the drag a person uses -------------------------------------
$seed = [regex]::Match($text, "(?m)^.*pregate-ui griddrag: tag='seed' .*$").Value
pg_check ($seed -ne '') "the grid was put in the view that owns a list ('$seed')"
if ($seed -ne '') {
	$seedManual = [regex]::Match($seed, '\bmanual=(\d+)').Groups[1].Value
	pg_check ($seedManual -eq '2') "two scenes joined the grid list before the press (manual=$seedManual)"
}

# --- the press, on the widget's own channel (AGENTS 8 rule 2) --------------------------------------------
# What the press will meet is read BEFORE it runs: the named action, its enablement and its label. A case that
# asserted only "a scene appeared" could not tell the dock's own + from the tree's folder menu answering the
# same row - and which of those two the button is, is the whole change.
$press = [regex]::Match($text, "(?m)^.*pregate-ui mainclick: tag='press-plus' .*$").Value
pg_check ($press -ne '') "the dock's + was pressed ('$press')"
pg_check ($press -match "press on action 'sceneGridAddAction'") `
	"and it was the dock's own action and not the tree's shared one (read '$press')"
$pressEnabled = [regex]::Match($press, "\benabled='(.*?)' visible=").Groups[1].Value
$pressText = [regex]::Match($press, "\btext='(.*?)'").Groups[1].Value
pg_check ($pressEnabled -eq 'yes') "the button was live (enabled=$pressEnabled)"
pg_check ($pressText -eq 'Add Scene') "its label is the add-scene command (text='$pressText')"

# The prompt the press opened, and the answer the script gave it. The title is what separates the name prompt
# from any other modal that could have been up (the Settings dialog is modal too, and activeModalWidget answers
# the innermost - so a run that typed into the wrong dialog says so in this line).
$answered = [regex]::Match($text, "(?m)^.*pregate-ui dialog: typed '$addedName' into '.*' .*$").Value
pg_check ($answered -ne '') "the name prompt opened and was answered with '$addedName' ('$answered')"

# --- the effect on the wire: the grid's own list gained the scene ------------------------------------------
# The append is the half the product owes this surface and a shared add-scene flow cannot provide.
$after = [regex]::Match($text, "(?m)^.*pregate-ui gridmode: tag='after-plus' .*$").Value
pg_check ($after -ne '') "the grid was read after the press ('$after')"
if ($after -ne '') {
	$gotMode = [regex]::Match($after, '\bmode=(\S+)').Groups[1].Value
	pg_check ($gotMode -eq 'manual') "in the view that owns a list (mode=$gotMode)"
	$wantList = "$($sceneNames[0])|$($sceneNames[1])|$addedName"
	$gotList = [regex]::Match($after, '\blist=(.*?) all_checked=').Groups[1].Value
	pg_check ($gotList -eq $wantList) "the grid list holds the two dragged scenes AND the one the + made (read '$gotList', want '$wantList')"
	$gotManual = [regex]::Match($after, '\bmanual=(\d+)').Groups[1].Value
	pg_check ($gotManual -eq '3') "the list the dock owns grew by exactly one (manual=$gotManual)"
	$gotRows = [regex]::Match($after, '\brows=(\d+)').Groups[1].Value
	pg_check ($gotRows -eq '3') "and the cells on screen match it (rows=$gotRows)"
	$gotAddEnabled = [regex]::Match($after, '\badd_scene_enabled=(\S+)').Groups[1].Value
	pg_check ($gotAddEnabled -eq 'yes') "the + is live in both views (add_scene_enabled=$gotAddEnabled)"
}

# The session is readable from its log, not only from its pixels (AGENTS 9.14): the append speaks.
pg_check ($text -match "Scene Grid: the \+ created a scene and added it to the grid's list") `
	'the run logged the append, so a session can be read afterwards without the window'

# --- both rows: which button, and what colour it paints in -------------------------------------------------
# The rows differ in their first entry on purpose, and each half is checked: the grid's is an ACTION entry
# (ah=icon-plus - a created menu button has no action to carry a hook), the tree's is the folder-aware menu
# button (an empty label, ah=- and wh=icon-plus), and every glyph either row paints is bright.
#
# bl= is the mean luminance of the opaque pixels of the icon as the button renders it. The dark theme's glyphs are
# white, so the themed answer is ~250 and the unthemed one - the resource SVG the form ships - is 0. Reading the
# pixels of the widget is the only channel here that answers "black instead of white": the .ui is where the hook is
# written, and looking correct there is exactly what hid this defect (AGENTS 8: measure the widget, not the source).
#
# The values are matched lazily against the field names and not with \S+, because a missing icon answers
# "(no icon)" - a string with a space, which a \S class would cut in half and report as a dark glyph that
# simply was not there (AGENTS 8 rule 9: a reader that cannot read the value is the bug, not the widget).
$entryPat = '\[([^\]]*)\]\{al=(.*?) bl=(.*?) ah=(.*?) wh=(.*?)\}'
$rows = @(
	@{ tag = 'gridrow'; object = 'sceneGridToolbar'; first = 'Add Scene'; firstAh = 'icon-plus' },
	@{ tag = 'treerow'; object = 'scenesToolbar'; first = ''; firstAh = '-' }
)
foreach ($r in $rows) {
	$line = [regex]::Match($text, "(?m)^.*pregate-ui mainlabel: tag='$($r.tag)' '$($r.object)' .*$").Value
	if ($line -eq '') {
		pg_check $false "the row was measured (no mainlabel line for $($r.object))"
		continue
	}
	$btnCount = [regex]::Match($line, '\bbuttons=(\d+)').Groups[1].Value
	pg_check ($btnCount -eq '5') "$($r.object): five commands in the row (buttons=$btnCount)"

	$entries = @([regex]::Matches($line, $entryPat))
	pg_check ($entries.Count -eq 5) "$($r.object): every entry carries its colour and its hooks (read $($entries.Count))"
	if ($entries.Count -lt 1) { continue }

	# the first entry, which is the one this change rewires
	$firstLabel = $entries[0].Groups[1].Value
	$firstAh = $entries[0].Groups[4].Value
	pg_check ($firstLabel -eq $r.first) `
		"$($r.object): its + reads '$($r.first)' for this surface (read '$firstLabel') - the grid adds a scene, the tree opens the folder menu"
	pg_check ($firstAh -eq $r.firstAh) `
		"$($r.object): the + is $(if ($r.firstAh -eq '-') { 'the created folder-menu button, which carries no action' } else { 'an action this dock owns' }) (ah=$firstAh)"

	# every painted glyph, bright
	$dark = @()
	foreach ($e in $entries) {
		$bl = $e.Groups[3].Value
		if ($bl -notmatch '^\d+$' -or [int]$bl -lt 200) { $dark += "$($e.Groups[1].Value)=$bl" }
	}
	pg_check ($dark.Count -eq 0) `
		"$($r.object): no button paints black - every glyph measured bright (dark=[$($dark -join ', ')])"
	pg_say "  note  $($r.object): $($line.Substring($line.IndexOf('buttons=')))"
}

# --- the artifact: what the next launch reads ---------------------------------------------------------------
# The scene the + made has to exist in the file (it is a scene of the collection, created by the shared flow) and
# be named by the grid's own key - scene_grid_manual is the list the Manual view rebuilds itself from, so an
# append that lived only in memory would pass every live read above and lose the cell on the next launch.
if (Test-Path $colPath) {
	$saved = [System.IO.File]::ReadAllText($colPath) | ConvertFrom-Json

	$savedNames = @($saved.sources | ForEach-Object { $_.name })
	pg_check ($savedNames -contains $addedName) `
		"the new scene is in the collection file (sources=[$($savedNames -join ', ')])"
	pg_check (@($saved.sources).Count -eq ($sceneNames.Count + 1)) `
		"and no scene was lost on the way (sources=$(@($saved.sources).Count), want $($sceneNames.Count + 1))"

	$nameByUuid = @{}
	foreach ($src in @($saved.sources)) {
		if ($src.uuid) { $nameByUuid[$src.uuid] = $src.name }
	}
	$savedGrid = @()
	if ($saved.scene_grid_manual) {
		foreach ($entry in @($saved.scene_grid_manual)) {
			$u = $entry.uuid
			if ($nameByUuid.ContainsKey($u)) { $savedGrid += $nameByUuid[$u] } else { $savedGrid += "(gone:$u)" }
		}
	}
	$wantGrid = @($sceneNames[0], $sceneNames[1], $addedName)
	$gridDrift = @(Compare-Object $wantGrid $savedGrid -SyncWindow 0 -PassThru)
	pg_check ($gridDrift.Count -eq 0) `
		"the file's scene_grid_manual holds the dragged two and the one the + made (grid=[$($savedGrid -join ', ')]; drift=[$($gridDrift -join ', ')])"
} else {
	pg_check $false "the collection file is still there to read ($colPath)"
}

pg_say "  note  grabs and log copy: $shots"
pg_verdict 't94-scene-grid-add-button'