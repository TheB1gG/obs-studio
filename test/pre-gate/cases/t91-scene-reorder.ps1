# t91 - the Scenes dock's Order commands, measured on the wire the menu uses (AGENTS.md section 8).
#
# The crash this case exists for (2026-12-10 17-42:10, review session, portable tree):
#
#   Unhandled exception: c0000005
#   Fault address: ...qt6gui.dll
#   obs64.exe!SceneTree::MoveSceneDown+0xaa
#   obs64.exe!OBSBasic::on_actionSceneDown_triggered+0x29
#
# The four reorder functions of the tree-based Scenes dock asked a QStandardItem for its parent and then
# dereferenced the answer. QStandardItem::parent() is **null** for a child of the invisible root, and that is
# every scene that is not inside a folder - so Edit > Order > Move Down on a plain scene was a null this
# pointer inside QtGui. The same file proves the rule was known: RemoveScene carries the comment "Top-level
# item: parent() is null for the children of the invisible root" and handles it, and MoveSceneToFolder has
# resolved it by hand since it was written. SceneTree::ReorderParentOf is now the one answer the four read.
#
# Why the case asserts top_level=: the defect is shape-specific. A gate that reordered a scene sitting **in a
# folder** walks the branch that always worked and reports green over the one that died, so every step names
# whether the moved scene was at the top level, and the folder's own scene is moved as the pair's other half
# (AGENTS 9.14: gate the artifact the consumer produces - here the order the tree painted and, after the quit,
# the scene_layout the collection file carries - never the log line a function prints about its own intent).
#
# Why via= is asserted and not assumed: up/down are pressed on the **QAction the menu carries**
# (actionSceneUp / actionSceneDown, auto-connected to OBSBasic::on_actionSceneUp_triggered /
# on_actionSceneDown_triggered - the pair the crash came through). They carry no keyboard shortcut, and the hotkey
# list registers no scene-move id: the Edit > Order entries and the two dock toolbars are the whole surface, which
# is why the Scene Grid dock's toolbar holding this same pair was a bug and not a shortcut (see t92).
# top/bottom have no persistent QAction at all: the scenes dock builds them into its context menu per popup,
# and the identically-named ui->actionMoveToTop / actionMoveToBottom belong to the **Sources** dock and
# reorder a scene *item* - pressing those would have measured another dock entirely and shuffled the sources
# of the current scene while reporting the scene order unchanged. They run the tree's own call and print
# via=direct.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the probe runs in-process, so it needs the rundir binary"
	pg_verdict 't91-scene-reorder'
	exit $global:PGCODE
}

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t91'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

# Six top-level scenes plus one folder holding one scene: the two shapes the reorder takes, in one fixture.
$topNames = @()
for ($i = 1; $i -le 6; $i++) { $topNames += "Order Scene $i" }
$nested = 'Order Nested'
$allNames = $topNames + @($nested)

$profile = 'pregate-t91-order'
[void](pg_install_profile -Name $profile -Destinations 1)

$base = [System.IO.File]::ReadAllText((Join-Path $PG.Fixtures 'collection-empty.json')) | ConvertFrom-Json
$sources = @()
$order = @()
$n = 0
foreach ($name in $allNames) {
	$copy = $base.sources[0] | ConvertTo-Json -Depth 20 | ConvertFrom-Json
	$copy.name = $name
	$copy.uuid = "hhhh{0:d4}-2222-3333-4444-555566667777" -f $n
	$sources += $copy
	$order += [pscustomobject]@{ name = $name }
	$n++
}
$layout = @()
foreach ($name in $topNames) { $layout += [pscustomobject]@{ name = $name; type = 'scene' } }
$layout += [pscustomobject]@{ name = 'Order Folder'; type = 'folder'; children = @(
	[pscustomobject]@{ name = $nested; type = 'scene' }) }

$base.name = $profile
$base.sources = $sources
$base.scene_order = $order
$base.current_scene = $topNames[0]
$base.current_program_scene = $topNames[0]
$base.scene_layout = ($layout | ConvertTo-Json -Compress -Depth 10)

$colPath = Join-Path $PG.Scenes "$profile.json"
if (Test-Path $colPath) { Remove-Item $colPath -Force }
[System.IO.File]::WriteAllText($colPath, ($base | ConvertTo-Json -Depth 30))
pg_say "  note  fixture collection: $($topNames.Count) top-level + 1 nested at $colPath"

# ONE comma-separated string (AGENTS 8 rule 8). Order of the moves and what each must do to the top-level list:
#   start            S1 S2 S3 S4 S5 S6 | Folder
#   down  S2   yes   S1 S3 S2 S4 S5 S6
#   up    S2   yes   S1 S2 S3 S4 S5 S6
#   bottom S1  yes   S2 S3 S4 S5 S6 S1
#   top   S1   yes   S1 S2 S3 S4 S5 S6
#   up    S1   no    (S1 is back at row 0 here - the honest end case: a move that must NOT happen)
#   down  S1   yes   S2 S1 S3 S4 S5 S6 Folder   <- the state the file must carry after the quit
# -Depth on the layout's ConvertTo-Json is not decoration: the default is 2, which serializes the folder's
# children as "System.Collections.Hashtable[]" - the product then reads a folder with no children and appends
# the scene at the top level, and the case starts asserting a tree that never existed (measured 2026-12-10:
# four of this case's seven reds were that fixture line, not the product).
#   up    Nested n/a (row 0 of its folder - the folder shape, which never crashed)
$steps = @(
	'scenemove:down+Order Scene 2:down-s2', 'delay:400',
	'scenemove:up+Order Scene 2:up-s2', 'delay:400',
	'scenemove:bottom+Order Scene 1:bottom-s1', 'delay:400',
	'scenemove:top+Order Scene 1:top-s1', 'delay:400',
	'scenemove:up+Order Scene 1:end-up', 'delay:400',
	'scenemove:down+Order Scene 1:down-final', 'delay:400',
	'scenemove:up+Order Nested:nested-up', 'delay:400',
	'main:scenes'
) -join ','
$stepCount = $steps.Split(',').Count

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names

$env:OBS_PREGATE_UIPROBE = $shots
$env:OBS_PREGATE_UISTEPS = $steps
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'mainprobe@3,quit@75'
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$exited = pg_wait_self_exit $proc 150
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $null = $proc.Kill() } catch { }; Start-Sleep -Seconds 2 }

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name 't91-order'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't91-scene-reorder'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)

$crashes = pg_new_crashes $crashesBefore
$null = pg_check_shutdown -logText $text -crashes $crashes -exitCode $exitCode -selfExited $exited

# --- the probe ran, and reached its last step ----------------------------------------------------------
pg_check ($text -match 'pregate-ui armed') 'the probe armed (OBS_PREGATE_UIPROBE reached the process)'
pg_check ($text -notmatch 'pregate-ui MISS') 'no probe step pointed at a widget this build does not have'
pg_check ($text -match "pregate-ui step: $stepCount/$stepCount") `
	"the chain reached its last step ($stepCount) - one that stopped early scored the order before the moves"

# --- every move, field by field ------------------------------------------------------------------------
# rows=A->A equality on each line is the witness that the row takeRow() lifted out came back, and moved= is what
# says the command reordered something at all. end-up asserts moved=no on purpose: the top scene has
# nowhere to go, and a step that moves nothing for the right reason has to be distinguishable from one that does
# it for the wrong one (a green that cannot fail is the griddrop lesson of the same day).
$expects = @(
	@{ tag = 'down-s2'; top = 'yes'; moved = 'yes'; via = 'action'; enabled = 'yes' },
	@{ tag = 'up-s2'; top = 'yes'; moved = 'yes'; via = 'action'; enabled = 'yes' },
	@{ tag = 'bottom-s1'; top = 'yes'; moved = 'yes'; via = 'direct'; enabled = 'n/a' },
	@{ tag = 'top-s1'; top = 'yes'; moved = 'yes'; via = 'direct'; enabled = 'n/a' },
	@{ tag = 'end-up'; top = 'yes'; moved = 'no'; via = 'action'; enabled = 'yes' },
	@{ tag = 'down-final'; top = 'yes'; moved = 'yes'; via = 'action'; enabled = 'yes' },
	@{ tag = 'nested-up'; top = 'no'; moved = 'no'; via = 'action'; enabled = 'yes' }
)
foreach ($e in $expects) {
	$line = [regex]::Match($text, "(?m)^.*pregate-ui scenemove: tag='$($e.tag)' .*$").Value
	if ($line -eq '') {
		pg_check $false "the '$($e.tag)' move was measured at all (no scenemove line in the log)"
		continue
	}
	$want = @{ top_level = $e.top; moved = $e.moved; via = $e.via; enabled_before = $e.enabled }
	foreach ($f in 'top_level', 'moved', 'via', 'enabled_before') {
		$got = [regex]::Match($line, "\b$f=(\S+)").Groups[1].Value
		pg_check ($got -eq $want[$f]) "'$($e.tag)': $f=$($want[$f]) (read '$got')"
	}
	$rows = [regex]::Match($line, '\brows=(\d+)->(\d+)')
	pg_check ($rows.Groups[1].Value -eq $rows.Groups[2].Value) `
		"'$($e.tag)': no scene was lost by the move (rows=$($rows.Groups[1].Value)->$($rows.Groups[2].Value))"
	pg_check ($rows.Groups[1].Value -eq "$($allNames.Count)") `
		"'$($e.tag)': the tree still holds every fixture scene (rows=$($rows.Groups[1].Value))"
}

# Name the crash's own command on the record, so a future reader finds the stack's answer by grepping the case:
# Move Down, top level, through the menu's QAction.
$downLine = [regex]::Match($text, "(?m)^.*pregate-ui scenemove: tag='down-final' .*$").Value
pg_check ($downLine -match 'top_level=yes' -and $downLine -match 'moved=yes' -and $downLine -match 'via=action') `
	"the command that crashed is the one that ran here: Move Down on a top-level scene ('$downLine')"

# --- the artifact: what the collection file says after the quit ----------------------------------------
# The action path saves the project the way the user's click does, and the quit writes the collection;
# scene_layout is the order the tree paints next time it opens. Read the file, not a log line about intent
# (AGENTS 9.14).
if (Test-Path $colPath) {
	$saved = [System.IO.File]::ReadAllText($colPath) | ConvertFrom-Json
	$savedLayout = $saved.scene_layout
	if ($savedLayout -isnot [string]) { $savedLayout = $savedLayout | ConvertTo-Json -Compress -Depth 10 }
	$items = @($savedLayout | ConvertFrom-Json)
	$savedTop = @($items | Where-Object { $_.type -eq 'scene' } | ForEach-Object { $_.name })
	$wantTop = @('Order Scene 2', 'Order Scene 1', 'Order Scene 3', 'Order Scene 4', 'Order Scene 5', 'Order Scene 6')
	$drift = @(Compare-Object $wantTop $savedTop -SyncWindow 0 -PassThru)
	pg_check ($drift.Count -eq 0) `
		"the file carries the moved order (top-level=[$($savedTop -join ', ')]; drift=[$($drift -join ', ')])"
	$folders = @($items | Where-Object { $_.type -eq 'folder' })
	pg_check ($folders.Count -eq 1 -and @($folders[0].children).Count -eq 1) `
		"the folder and the scene inside it survived the reorders (folders=$($folders.Count))"
	$savedScenes = @($saved.sources | ForEach-Object { $_.name })
	pg_check ($savedScenes.Count -eq $allNames.Count) `
		"no scene was dropped by a takeRow that never came back (sources=$($savedScenes.Count))"
} else {
	pg_check $false "the collection file is still there to read ($colPath)"
}

pg_say "  note  grabs and log copy: $shots"
pg_verdict 't91-scene-reorder'
