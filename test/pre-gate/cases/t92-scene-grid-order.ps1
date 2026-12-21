# t92 - the two scene orders stay two: this dock's arrows move the GRID, never the Scenes list (AGENTS 9.14).
#
# The report this case exists for (2026-12-10, at the window, straight after the reorder crash was fixed):
#
#   "While I reorder stuff in the scene grid and use the arrow up and down of the scene grid dock, it reorders
#    them also in the scene tree dock even though I never clicked anything there."
#
# Root cause, in the tree: OBSBasic.ui gave the grid dock's toolbar <addaction name="actionSceneUp"/> and
# <addaction name="actionSceneDown"/> - the very two QActions of the **Scenes** dock, auto-connected to
# OBSBasic::on_actionSceneUp_triggered / on_actionSceneDown_triggered, which reorder the tree's model and rewrite
# scene_order / scene_layout. That was coherent while the grid was only a projection of the tree: there was one
# order, and two faces of it. The dock then gained a Manual list of its own - the UUIDs a person dropped, in drop
# order, persisted as scene_grid_manual beside scene_layout - and the toolbar kept pointing at the other dock's
# order. Two docks sharing one reorder QAction is one order with two faces, and the person at the grid found that
# out by pressing an arrow and watching the Scenes list move.
#
# The fix, and therefore what this case measures:
#   (a) SceneGridList::MoveCurrentSceneUp/Down reorder manualUuids alone - no scene, no tree row, no selection;
#   (b) OBSBasic::SetupSceneGridToolbar takes the tree's pair out of this toolbar and puts the dock's own
#       sceneGridUpAction / sceneGridDownAction in their place;
#   (c) RestateSceneGridMode greys those two in the All view - where the grid has no order of its own - and puts
#       the reason on their tooltip (AGENTS 9.2 and 9.14: a control the user cannot use is a control they do not
#       have, and a refusal is spoken).
#
# Why every step reads BOTH orders: independence is a relation between two surfaces. A gate that looked only at
# the grid would have been green over the bug this case exists for - the grid did move, that was never the
# problem; what made it a bug is that the tree moved too. So gridmove: prints grid=A->B and tree=A->B around one
# press, and the tree's own command is followed by a gridmode: line that must show the grid list unmoved.
#
# The end state is deliberately two different orders in one file - the grid's list ends [2,1,4,3] while the
# tree's top level ends [2,1,3,4,5] - so a coupling in either direction breaks an artifact assertion, not only a
# live one (AGENTS 9.14: gate the artifact the consumer produces).
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the probe runs in-process, so it needs the rundir binary"
	pg_verdict 't92-scene-grid-order'
	exit $global:PGCODE
}

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t92'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

$sceneNames = @()
for ($i = 1; $i -le 5; $i++) { $sceneNames += "Grid Order $i" }

$profile = 'pregate-t92-grid-order'
[void](pg_install_profile -Name $profile -Destinations 1)

$base = [System.IO.File]::ReadAllText((Join-Path $PG.Fixtures 'collection-empty.json')) | ConvertFrom-Json
$sources = @()
$order = @()
$layout = @()
$n = 0
foreach ($name in $sceneNames) {
	$copy = $base.sources[0] | ConvertTo-Json -Depth 20 | ConvertFrom-Json
	$copy.name = $name
	$copy.uuid = "jjjj{0:d4}-2222-3333-4444-555566667777" -f $n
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
# -Depth 10 and not the default 2: an under-deep ConvertTo-Json writes nested values as type names, and the
# product then builds a tree the fixture never described (measured the same day on t91's folder).
$base.scene_layout = ($layout | ConvertTo-Json -Compress -Depth 10)

$colPath = Join-Path $PG.Scenes "$profile.json"
if (Test-Path $colPath) { Remove-Item $colPath -Force }
[System.IO.File]::WriteAllText($colPath, ($base | ConvertTo-Json -Depth 30))
pg_say "  note  fixture collection: $($sceneNames.Count) scenes at $colPath"

# ONE comma-separated string (AGENTS 8 rule 8): an array assigned to $env: joins with spaces and the probe then
# arms a single step holding the whole script, scoring the state before every move.
#
# The grid's list is seeded by the **drag** and not by a hand-written scene_grid_manual: the list stores runtime
# UUIDs, and a fixture that guessed them would assert a list the product never resolved. The drop is also the path
# a person uses, and t89 already proves it lands.
#
# State each step must leave, and the half it must leave untouched:
#   start                tree 1 2 3 4 5    grid (empty, All view)
#   seed  1+2+3+4        tree unchanged    grid 1 2 3 4            (Manual view)
#   down  cell 1         tree unchanged    grid 2 1 3 4            <- the command that moved the tree before
#   down  cell 3         tree unchanged    grid 2 1 4 3            (a second cell: the move follows the highlight)
#   up    cell 2         tree unchanged    grid 2 1 4 3            moved=no - cell 2 is already first
#   tree down scene 1    tree 2 1 3 4 5    grid 2 1 4 3            <- and now the other direction
#   menu All             tree unchanged    grid list unchanged, arrows greyed
#   down  cell 1         tree unchanged    grid unchanged          enabled=no - the All view has no order to move
$steps = @(
	'maindock:sceneGridDock:hide', 'delay:500',
	'mainmenu:sceneGridDock:menuopen', 'delay:900',
	'griddrag:Grid Order 1+Grid Order 2+Grid Order 3+Grid Order 4:seed', 'delay:800',
	'gridmode:seeded', 'delay:400',
	'gridmove:down+Grid Order 1:down-first', 'delay:500',
	'gridmove:down+Grid Order 3:down-third', 'delay:500',
	'gridmove:up+Grid Order 2:edge-up', 'delay:500',
	# The tree's own command, then the read of the grid that must show it untouched by that command.
	'scenemove:down+Grid Order 1:tree-down', 'delay:600',
	'gridmode:after-tree-move', 'delay:400',
	'gridmenu:all:to-all', 'delay:800',
	'gridmode:in-all', 'delay:400',
	'gridmove:down+Grid Order 1:all-refused', 'delay:500',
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
$null = pg_save_log -Log $log -Name 't92-grid-order'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't92-scene-grid-order'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)

$crashes = pg_new_crashes $crashesBefore
$null = pg_check_shutdown -logText $text -crashes $crashes -exitCode $exitCode -selfExited $exited

# The counter the shutdown ledger prints. This case touches no encoder, output or service, so anything above the
# profile's idle baseline here came from the docks - and naming the number on the record is what lets the next
# reader tell a scene-grid leak from the profile's standing debt (AGENTS 2a step 4).
$leakLine = [regex]::Match($text, 'Number of memory leaks: (\d+)').Groups[1].Value
pg_say "  note  shutdown leak counter: '$leakLine'"

# --- the probe ran, and reached its last step ----------------------------------------------------------
pg_check ($text -match 'pregate-ui armed') 'the probe armed (OBS_PREGATE_UIPROBE reached the process)'
pg_check ($text -notmatch 'pregate-ui MISS') 'no probe step pointed at a widget this build does not have'
pg_check ($text -match "pregate-ui step: $stepCount/$stepCount") `
	"the chain reached its last step ($stepCount) - one that stopped early scored the orders before the moves"

# --- the seed: the grid got its own list through the drag a person uses ---------------------------------
$treeAtStart = 'Grid Order 1|Grid Order 2|Grid Order 3|Grid Order 4|Grid Order 5'
$treeAfterMove = 'Grid Order 2|Grid Order 1|Grid Order 3|Grid Order 4|Grid Order 5'
$gridAfterSeed = 'Grid Order 1|Grid Order 2|Grid Order 3|Grid Order 4'
$gridAfterFirst = 'Grid Order 2|Grid Order 1|Grid Order 3|Grid Order 4'
$gridAfterSecond = 'Grid Order 2|Grid Order 1|Grid Order 4|Grid Order 3'

$seed = [regex]::Match($text, "(?m)^.*pregate-ui griddrag: tag='seed' .*$").Value
pg_check ($seed -ne '') "the grid list was seeded by a scene drag ('$seed')"
if ($seed -ne '') {
	$seedMode = [regex]::Match($seed, '\bmode=(\S+)').Groups[1].Value
	pg_check ($seedMode -eq 'manual') "the drag moved the dock to the view that has its own order (mode=$seedMode)"
	$seedManual = [regex]::Match($seed, '\bmanual=(\d+)').Groups[1].Value
	pg_check ($seedManual -eq '4') "four scenes joined the grid list (manual=$seedManual)"
	$seedRows = [regex]::Match($seed, '\btree_rows=(\d+)->(\d+)')
	pg_check ($seedRows.Groups[1].Value -eq $seedRows.Groups[2].Value) `
		"and the drag took no scene out of the tree (tree_rows=$($seedRows.Groups[1].Value)->$($seedRows.Groups[2].Value))"
}

# --- every arrow press, both orders read around it -----------------------------------------------------
# The values carry spaces inside them ("Grid Order 1|Grid Order 2"), so each order is read anchored on the
# FOLLOWING field name and not on \S+ - the \S form would stop at the first space and compare an empty string
# against a name, which is the reader bug, not the widget's (AGENTS 8 rule 9).
$expects = @(
	@{ tag = 'down-first'; dir = 'down'; action = 'sceneGridDownAction'; enabled = 'yes'; mode = 'manual';
		moved = 'yes'; tree_moved = 'no'; grid = "$gridAfterSeed->$gridAfterFirst";
		tree = "$treeAtStart->$treeAtStart"; tip = 'Scenes list order is not touched' },
	@{ tag = 'down-third'; dir = 'down'; action = 'sceneGridDownAction'; enabled = 'yes'; mode = 'manual';
		moved = 'yes'; tree_moved = 'no'; grid = "$gridAfterFirst->$gridAfterSecond";
		tree = "$treeAtStart->$treeAtStart"; tip = 'Scenes list order is not touched' },
	@{ tag = 'edge-up'; dir = 'up'; action = 'sceneGridUpAction'; enabled = 'yes'; mode = 'manual';
		moved = 'no'; tree_moved = 'no'; grid = "$gridAfterSecond->$gridAfterSecond";
		tree = "$treeAtStart->$treeAtStart"; tip = 'Scenes list order is not touched' },
	@{ tag = 'all-refused'; dir = 'down'; action = 'sceneGridDownAction'; enabled = 'no'; mode = 'all';
		moved = 'no'; tree_moved = 'no'; grid = "$gridAfterSecond->$gridAfterSecond";
		tree = "$treeAfterMove->$treeAfterMove"; tip = 'No grid order to move' }
)
foreach ($e in $expects) {
	$line = [regex]::Match($text, "(?m)^.*pregate-ui gridmove: tag='$($e.tag)' .*$").Value
	if ($line -eq '') {
		pg_check $false "the '$($e.tag)' press was measured at all (no gridmove line in the log)"
		continue
	}
	foreach ($f in 'dir', 'mode', 'moved', 'tree_moved', 'action') {
		$got = [regex]::Match($line, "\b$f=(\S+)").Groups[1].Value
		pg_check ($got -eq $e[$f]) "'$($e.tag)': $f=$($e[$f]) (read '$got')"
	}
	$gotEnabled = [regex]::Match($line, '\benabled_before=(\S+)').Groups[1].Value
	pg_check ($gotEnabled -eq $e.enabled) "'$($e.tag)': enabled_before=$($e.enabled) (read '$gotEnabled')"
	$g = [regex]::Match($line, '\bgrid=(.*?) tree=').Groups[1].Value
	pg_check ($g -eq $e.grid) "'$($e.tag)': the grid order (read '$g', want '$($e.grid)')"
	$t = [regex]::Match($line, '\btree=(.*?) cells=').Groups[1].Value
	pg_check ($t -eq $e.tree) "'$($e.tag)': the tree order, which this dock's arrow must never touch (read '$t', want '$($e.tree)')"
	$cells = [regex]::Match($line, '\bcells=(\d+)->(\d+)')
	pg_check ($cells.Groups[1].Value -eq $cells.Groups[2].Value) `
		"'$($e.tag)': no cell was gained or lost by the press (cells=$($cells.Groups[1].Value)->$($cells.Groups[2].Value))"
	pg_check ($line -match [regex]::Escape($e.tip)) `
		"'$($e.tag)': the button says on screen what it moves (tip lacks '$($e.tip)')"
}

# --- the mode's other halves, read on the state verb ----------------------------------------------------
# gridmode: is the witness that does not press anything: the view, the list the dock owns, and the two arrows'
# enablement, on one line. Asserted as a **pair** (AGENTS 9.19): after-tree-move has to show the Manual view still
# holding the list the ARROWS made, unchanged by the tree command that ran immediately before it - that is the
# tree-to-grid half of independence, which the gridmove lines cannot show because their press is the grid's - and
# in-all has to show the arrows greyed rather than live and reaching into the other dock's order.
$states = @(
	@{ tag = 'seeded'; mode = 'manual'; list = $gridAfterSeed; up = 'yes'; down = 'yes' },
	@{ tag = 'after-tree-move'; mode = 'manual'; list = $gridAfterSecond; up = 'yes'; down = 'yes' },
	@{ tag = 'in-all'; mode = 'all'; list = $gridAfterSecond; up = 'no'; down = 'no' }
)
foreach ($s in $states) {
	$line = [regex]::Match($text, "(?m)^.*pregate-ui gridmode: tag='$($s.tag)' .*$").Value
	if ($line -eq '') {
		pg_check $false "the grid's state was read at '$($s.tag)' (no gridmode line in the log)"
		continue
	}
	$gotMode = [regex]::Match($line, '\bmode=(\S+)').Groups[1].Value
	pg_check ($gotMode -eq $s.mode) "'$($s.tag)': mode=$($s.mode) (read '$gotMode')"
	$gotList = [regex]::Match($line, '\blist=(.*?) all_checked=').Groups[1].Value
	pg_check ($gotList -eq $s.list) "'$($s.tag)': the grid list is still what its own arrows made (read '$gotList', want '$($s.list)')"
	foreach ($f in 'up_enabled', 'down_enabled') {
		$want = $s.up
		if ($f -eq 'down_enabled') { $want = $s.down }
		$got = [regex]::Match($line, "\b$f=(\S+)").Groups[1].Value
		pg_check ($got -eq $want) "'$($s.tag)': $f=$want (read '$got')"
	}
}

# The tree command has to have actually moved something, or the grid read beside it is a coincidence and not a
# comparison. top_level= is kept because it is the same shape t91 pins: a top-level scene, the one that crashed.
$treeCmd = [regex]::Match($text, "(?m)^.*pregate-ui scenemove: tag='tree-down' .*$").Value
pg_check ($treeCmd -ne '') "the Scenes dock's own Move Down ran for the other direction ('$treeCmd')"
if ($treeCmd -ne '') {
	$cmdMoved = [regex]::Match($treeCmd, '\bmoved=(\S+)').Groups[1].Value
	pg_check ($cmdMoved -eq 'yes') "and it moved the tree (moved=$cmdMoved)"
	$cmdTop = [regex]::Match($treeCmd, '\btop_level=(\S+)').Groups[1].Value
	pg_check ($cmdTop -eq 'yes') "on a top-level scene, the shape that crashed (top_level=$cmdTop)"
}

# --- the artifact: the file the next launch reads -------------------------------------------------------
# Two orders in one collection file, and they are DIFFERENT: the grid's list ends [2,1,4,3] while the tree's top
# level ends [2,1,3,4,5]. That difference is the design, written down - any change that couples the two again
# (one dock's command reaching into the other's storage) breaks one of these two lines, and the third check
# refuses the coincidence in words. scene_grid_mode is 0 because the run left the dock showing All; the view is
# saved and the list survives it (OBSBasic::SaveProjectSettings writes both keys, mode and list, independently).
if (Test-Path $colPath) {
	$saved = [System.IO.File]::ReadAllText($colPath) | ConvertFrom-Json

	# Names come from the file's own uuid->name map: the list stores the runtime UUIDs the drag resolved, so
	# reading the saved sources is the only honest way to say which scene each entry is.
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
	$wantGrid = @('Grid Order 2', 'Grid Order 1', 'Grid Order 4', 'Grid Order 3')
	$gridDrift = @(Compare-Object $wantGrid $savedGrid -SyncWindow 0 -PassThru)
	pg_check ($gridDrift.Count -eq 0) `
		"the file carries the grid order the dock's own arrows produced (grid=[$($savedGrid -join ', ')]; drift=[$($gridDrift -join ', ')])"

	$savedLayout = $saved.scene_layout
	if ($savedLayout -isnot [string]) { $savedLayout = $savedLayout | ConvertTo-Json -Compress -Depth 10 }
	$items = @($savedLayout | ConvertFrom-Json)
	$savedTop = @($items | ForEach-Object { $_.name })
	$wantTop = @('Grid Order 2', 'Grid Order 1', 'Grid Order 3', 'Grid Order 4', 'Grid Order 5')
	$treeDrift = @(Compare-Object $wantTop $savedTop -SyncWindow 0 -PassThru)
	pg_check ($treeDrift.Count -eq 0) `
		"and the Scenes list order the tree command produced (tree=[$($savedTop -join ', ')]; drift=[$($treeDrift -join ', ')])"

	$coupled = $true
	for ($i = 0; $i -lt 4; $i++) {
		if ($savedGrid[$i] -ne $savedTop[$i]) { $coupled = $false }
	}
	$treeFour = $savedTop[0..3] -join ', '
	pg_check (-not $coupled) `
		"the two orders in the file are different orders (grid=[$($savedGrid -join ', ')] against the tree's first four [$treeFour]) - equality would mean the docks share one order again"

	$savedMode = $saved.scene_grid_mode
	pg_check ($savedMode -eq 0) "the view the person left the dock in is the one written (scene_grid_mode=$savedMode, want 0 = All)"
	$savedCount = @($saved.sources).Count
	pg_check ($savedCount -eq $sceneNames.Count) "no scene was lost on the way (sources=$savedCount)"
} else {
	pg_check $false "the collection file is still there to read ($colPath)"
}

pg_say "  note  grabs and log copy: $shots"
pg_verdict 't92-scene-grid-order'