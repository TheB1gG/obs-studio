# t89 - the scene grid dock, measured from inside Qt (AGENTS.md section 8).
#
# The grid is the scene list's icon presentation, a dock of its own since the folder feature replaced the list
# with a tree (f73861b34). That move lost four things at once, and all four were silent:
#
#   * the dock was populated only from the two SceneListMode/SceneGridMode menu entries, so opening it from
#     View > Docks - or restoring it from the saved layout - showed an **empty dock**;
#   * its windowTitle is the locale key Basic.Main.SceneGrid, which no locale file defined, so the dock was
#     **titled with the key** on screen;
#   * the .list-grid rules that paint the cells as buttons lived in the theme and were deleted (67ecd4fb5), and
#     the class property that hooks them went with the old SceneTree, so a populated grid drew **plain text
#     rows**;
#   * the column geometry (equal cell widths, one row height taken from the theme, the scrollbar policy) lived
#     in the old SceneTree::resizeEvent, and a bare QListWidget in IconMode **flows icons** instead.
#
# So this case reads the widget and not the source: the rows exist and match the scene count, the view answers
# as a grid (IconMode + uniform sizes + a grid size, every cell one width and one line tall), the theme's hook
# is set on the frame, the dock's title is a translated string and not a key, the toolbar carries the five
# entries the reference picture shows, and a picked cell moves the **tree's** current scene - the half a picture
# cannot show. The pixels are grabbed as artifacts and their size is printed; the eye judges the look.
#
# Section 6/7 pin the two views the dock's right-click menu offers (2026-12-10): All, the tree's projection this
# dock has always been, and Manual, the list a person builds by dragging scenes out of the Scenes tree. They are
# scored from the QAction the menu shows (never the slot behind it), from the widget and the menu together (a mode
# that moved the rows and left the check marks is the empty-dock class of defect), by the drop's own entry, and by
# the collection file after the quit - including the witness that a drop is a *Copy*: the tree holds the same
# number of scenes before and after one.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the probe runs in-process, so it needs the rundir binary"
	pg_verdict 't89-scene-grid-dock'
	exit $global:PGCODE
}

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t89'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

# Thirteen scenes - the reference grid's count. The number is not nostalgia: the column math only says anything
# once the rows wrap, and a one-scene fixture answers "populated" for every defect listed above.
$sceneNames = @()
for ($i = 1; $i -le 13; $i++) { $sceneNames += "Grid Scene $i" }

$profile = 'pregate-t89-grid'
[void](pg_install_profile -Name $profile -Destinations 1)

$base = [System.IO.File]::ReadAllText((Join-Path $PG.Fixtures 'collection-empty.json')) | ConvertFrom-Json
$template = $base.sources[0]
$sources = @()
$order = @()
$layout = @()
$n = 0
foreach ($name in $sceneNames) {
	$copy = $template | ConvertTo-Json -Depth 20 | ConvertFrom-Json
	$copy.name = $name
	$copy.uuid = "gggg{0:d4}-2222-3333-4444-555566667777" -f $n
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
$base.scene_layout = ($layout | ConvertTo-Json -Compress)

$colPath = Join-Path $PG.Scenes "$profile.json"
if (Test-Path $colPath) { Remove-Item $colPath -Force }
[System.IO.File]::WriteAllText($colPath, ($base | ConvertTo-Json -Depth 30))
pg_say "  note  fixture collection: $($sceneNames.Count) scenes at $colPath"

# ONE comma-separated string (AGENTS 8 rule 8): an array assigned to $env: joins with spaces, and the probe then
# arms a single step holding the whole script and scores the state before every edit.
$steps = @(
	# The arm is the main window's (mainprobe@): this case measures a dock, a toolbar and a menu, so no settings
	# dialog is built to pump the chain. Setup, not measurement: the dock's open state lives in the profile's
	# saved layout, and a previous run that ended with it open would otherwise have this run's first menu press
	# CLOSE it (measured 2026-12-10: every section below the menu then scored a closed dock). The open that is
	# *asserted* is still the menu's own.
	'maindock:sceneGridDock:hide', 'delay:500',
	'mainlabel:sceneGridDock:before',
	# The dock is opened through its toggleViewAction - the Docks menu's own path - and NOT through
	# QDockWidget::setVisible. That is the difference between measuring the product and measuring the test:
	# setupDockAction (frontend/widgets/OBSBasic_Docks.cpp) runs the menu's slot inside a QSignalBlocker over the
	# dock, so the menu emits no visibilityChanged at all, and a grid populated on that signal opens BLANK from
	# the menu while it opens full under maindock:show. The first version of this case used maindock:show and was
	# green over the empty dock the user reported (2026-12-10).
	'mainmenu:sceneGridDock:menuopen', 'delay:900',
	'mainlist:sceneGrid:grid',
	'mainlabel:sceneGridDock:open',
	'mainlabel:sceneGridToolbar:toolbar',
	'mainlabel:scenesToolbar:scenes-bar',
	'main:sceneGridDock:dock-open',
	'main:sceneGrid:grid-only',
	'mainpick:sceneGrid:4', 'delay:600',
	'mainlist:sceneGrid:picked',
	# --- the two views, reached the way a person reaches them -----------------------------------------
	# Every press here is the QAction the dock's right-click menu shows (gridmenu:), not the slot behind it,
	# and gridmode: prints the widget and the menu together: a rows-only assertion was green over the empty
	# dock of 2026-12-10, and a check-mark-only one was green over the collapsed section that kept painting
	# its rows (AGENTS 9.19).
	'gridmode:start',
	# A drop onto a grid that shows all scenes is HONOURED: the scenes join the manual list and the view moves
	# to Manual to show what was dragged. The first design refused that drop and told the person nothing but
	# Qt's mute "no drop" cursor - a target that ignores the enter event is never sent the drop event that
	# could have explained itself - and the feature came back as "the dragging doesn't work" (AGENTS 9.14:
	# honour the request, and speak when you cannot).
	'griddrag:Grid Scene 1:from-all', 'delay:600',
	'gridmode:after-from-all',
	# Back to the empty list the hint line exists for, by the menu's own Clear entry.
	'gridmenu:clear:to-empty', 'delay:600',
	'gridmode:manual-empty',
	# Two names in one drag, kept in drop order. The bytes come from the tree's model and the events are
	# delivered to the grid's viewport - the chain a hand at the mouse travels, not a call into the handler.
	'griddrag:Grid Scene 3+Grid Scene 9:two', 'delay:600',
	'gridmode:manual-two',
	'mainlist:sceneGrid:manual-rows',
	'main:sceneGrid:grid-manual',
	# The one refusal left, and it is spoken: a drag naming a scene this collection has not.
	'griddrag:No Such Scene Nowhere:refused', 'delay:600',
	'gridmode:after-refusal',
	'gridmenu:add:add-current', 'delay:600',
	'gridmode:manual-three',
	'mainpick:sceneGrid:1', 'delay:600',
	'gridmenu:remove:remove-one', 'delay:600',
	'gridmode:manual-two-again',
	'mainlist:sceneGrid:after-remove',
	'gridmenu:all:to-all', 'delay:600',
	'gridmode:all-again',
	# Leave it in Manual with its two dropped scenes, so the quit-time write of the collection file is what
	# section 7 then reads off the artifact.
	'gridmenu:manual:to-manual-again', 'delay:600',
	'gridmode:manual-final',
	'mainmenu:sceneGridDock:menuclose', 'delay:400',
	'mainlabel:sceneGridDock:closed'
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
$null = pg_save_log -Log $log -Name 't89-grid'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't89-scene-grid-dock'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)

$crashes = pg_new_crashes $crashesBefore
$null = pg_check_shutdown -logText $text -crashes $crashes -exitCode $exitCode -selfExited $exited

# --- the probe ran, and reached its last step ----------------------------------------------------------
pg_check ($text -match 'pregate-ui armed') 'the probe armed (OBS_PREGATE_UIPROBE reached the process)'
pg_check ($text -notmatch 'pregate-ui MISS') 'no probe step pointed at a widget this build does not have'
pg_check ($text -match "pregate-ui step: $stepCount/$stepCount") `
	"the chain reached its last step ($stepCount) - one that stopped early scored the state before the edits"


# --- 1. the dock has a real name ---------------------------------------------------------------------
# An untranslated locale key reaches the screen verbatim, which is how the dock read "Basic.Main.SceneGrid"
# while every grep of the .ui looked correct: the .ui is where the key is written, the locale file is where it
# has to exist. So the name is scored off the widget's own windowTitle.
$before = [regex]::Match($text, "(?m)^.*pregate-ui mainlabel: tag='before' .*$").Value
pg_check ($before -ne '') "the closed dock was measured ('$before')"
$open = [regex]::Match($text, "(?m)^.*pregate-ui mainlabel: tag='open' .*$").Value
pg_check ($open -ne '') "the opened dock was measured ('$open')"
if ($open -ne '') {
	$title = [regex]::Match($open, "title='([^']*)'").Groups[1].Value
	pg_check ($title -ne '' -and $title -notmatch 'Basic\.') `
		"the dock carries a real name and not a locale key (title='$title')"
	$visOpen = [regex]::Match($open, "visible='([^']*)'").Groups[1].Value
	pg_check ($visOpen -eq 'yes') "and it is visible once opened (read visible='$visOpen')"
}
if ($before -ne '') {
	$visBefore = [regex]::Match($before, "visible='([^']*)'").Groups[1].Value
	pg_check ($visBefore -eq 'no') "it really was closed before the open (read visible='$visBefore')"
}
$closed = [regex]::Match($text, "(?m)^.*pregate-ui mainlabel: tag='closed' .*$").Value
if ($closed -ne '') {
	$visClosed = [regex]::Match($closed, "visible='([^']*)'").Groups[1].Value
	pg_check ($visClosed -eq 'no') "the same door closes it again (read visible='$visClosed')"
}

# --- 1b. it was the MENU that opened it, and the rows were there because of that ----------------------
# The row count printed on the menu verb's own line is the fact the first version of this case could not see:
# it opened the dock with QDockWidget::setVisible and measured a path no user takes, while the Docks menu - the
# path behind the report - runs through setupDockAction's QSignalBlocker and emits no visibilityChanged. A grid
# that fills itself in on that signal passes the old case and shows the user an empty box.
$menuOpen = [regex]::Match($text, "(?m)^.*pregate-ui mainmenu: tag='menuopen' .*sceneGridDock.*$").Value
pg_check ($menuOpen -ne '') "the dock was opened through the Docks menu's own action ('$menuOpen')"
if ($menuOpen -ne '') {
	$mVis = [regex]::Match($menuOpen, "visible (\w+) -> (\w+)")
	$from = $mVis.Groups[1].Value
	$to = $mVis.Groups[2].Value
	pg_check ($from -eq 'no' -and $to -eq 'yes') `
		"the menu really carried it from closed to open (read visible=$from -> $to)"
	$menuRows = [regex]::Match($menuOpen, "rows=(\d+)").Groups[1].Value
	pg_check ($menuRows -eq "$($sceneNames.Count)") `
		"the cells were there on the menu's own line, so the population does not hang on the signal the menu blocks (rows=$menuRows)"
}

# --- 2. the dock is populated, and as a grid ----------------------------------------------------------
# rows=N is the line the empty dock failed: nothing populated the grid except the two menu entries, so opening
# it any other way showed a box with no rows at all.
$grid = [regex]::Match($text, "(?m)^.*pregate-ui mainlist: tag='grid' list='sceneGrid' rows=.*$").Value
pg_check ($grid -ne '') "the grid was dumped ('$grid')"
if ($grid -ne '') {
	$rows = [regex]::Match($grid, "rows=(\d+)").Groups[1].Value
	pg_check ($rows -eq "$($sceneNames.Count)") "every scene is a cell (rows=$rows, fixture=$($sceneNames.Count))"
	$view = [regex]::Match($grid, "view=(\w+)").Groups[1].Value
	pg_check ($view -eq 'IconMode') "the view is the grid's icon mode (read view='$view')"
	$uniform = [regex]::Match($grid, "uniform=(\w+)").Groups[1].Value
	pg_check ($uniform -eq 'yes') "rows share one size, which is what lets the columns line up (uniform='$uniform')"
	$move = [regex]::Match($grid, "movement=(\w+)").Groups[1].Value
	pg_check ($move -eq 'Static') "the cells do not drift - the tree owns the order (movement='$move')"
	$gs = [regex]::Match($grid, "grid=(\d+)x(\d+)")
	pg_check ([int]$gs.Groups[1].Value -gt 0 -and [int]$gs.Groups[2].Value -gt 0) `
		"the cell grid is set (read grid=$($gs.Groups[1].Value)x$($gs.Groups[2].Value))"
	$hook = [regex]::Match($grid, "hook='([^']*)'").Groups[1].Value
	pg_check ($hook -eq 'list-grid') "the theme's item rules have their hook on the frame (hook='$hook')"
	$gv = [regex]::Match($grid, "visible='([^']*)'").Groups[1].Value
	pg_check ($gv -eq 'yes') "and the grid itself is visible (read visible='$gv')"
	$selectedRow = [regex]::Match($grid, "selected_row=(-?\d+)").Groups[1].Value
	pg_check ($selectedRow -eq '0') "the current scene's cell is selected (read selected_row=$selectedRow)"
}

# The cells, read from the rows the dump printed: one width across the grid, one line tall, one selection. The
# height is the iconSize clause - a reserved 48 px decoration inside a theme-height cell is how the grid came to
# show a band of blank space above every name.
$cellRows = @([regex]::Matches($text, "(?m)^.*pregate-ui mainlist: tag='grid' row \d+ .*$") | ForEach-Object { $_.Value })
pg_check ($cellRows.Count -eq $sceneNames.Count) "every row of the grid was printed (saw $($cellRows.Count))"
$widths = @($cellRows | ForEach-Object { [regex]::Match($_, "cell=(\d+)x\d+").Groups[1].Value } | Select-Object -Unique)
$heights = @($cellRows | ForEach-Object { [regex]::Match($_, "cell=\d+x(\d+)").Groups[1].Value } | Select-Object -Unique)
pg_check ($widths.Count -eq 1) "all cells are one width - the columns are equal (read widths: '$($widths -join ',')')"
pg_check ($heights.Count -eq 1) "all cells are one height (read heights: '$($heights -join ',')')"
if ($heights.Count -ge 1) {
	$cellH = [int]$heights[0]
	pg_check ($cellH -gt 0 -and $cellH -le 40) `
		"a cell is one line tall, so no icon height is reserved above the name (read height=$cellH)"
}
$sel = @($cellRows | Where-Object { $_ -match 'sel=yes' })
pg_check ($sel.Count -eq 1) "exactly one cell is selected, the current scene (saw $($sel.Count))"

#  --- 2b. the columns are the theme's, not slivers -----------------------------------------------------
# ColumnCount rounds the count to the NEARER number of cells, so the invariant is "a cell is never more than a
# third narrower than the theme asked" - and the sizeHint (two columns) is what makes a fresh layout open like
# the reference. `wanted=` is what the theme delivered through the qproperties; a 0 or the class default there
# is a theme that never reached the widget, which is the other way this design broke.
if ($grid -ne '') {
	$wantedW = [regex]::Match($grid, "wanted=(\d+)x\d+").Groups[1].Value
	$cellW = ''
	if ($widths.Count -ge 1) { $cellW = $widths[0] }
	if ($wantedW -match '^\d+$' -and [int]$wantedW -gt 0 -and $cellW -match '^\d+$') {
		$least = [int][math]::Floor(([int]$wantedW * 2) / 3)
		pg_check ([int]$cellW -ge $least -and [int]$cellW -le ([int]$wantedW * 3)) `
			"each cell is the theme's column within the rounding, not a sliver that elides every name (cell=$cellW, wanted=$wantedW, floor=$least)"
		$viewW = [regex]::Match($grid, "size=(\d+)x\d+").Groups[1].Value
		pg_check ([int]$viewW -ge [int]$wantedW) "the dock is at least one cell wide (view=$viewW, wanted=$wantedW)"
		pg_say "  note  grid geometry: view=$viewW cell=$cellW wanted=$wantedW scroll=$([regex]::Match($grid, 'scroll=(\d+)').Groups[1].Value)"
	} else {
		pg_check $false "the grid reported its theme metrics (wanted='$wantedW', cells='$($widths -join ',')')"
	}
}

# --- 3. the toolbar row the reference picture shows ----------------------------------------------------
# The dock's toolbar IS its command surface, and a button that was never added leaves no other trace; the grid
# dock shipped without the filters entry the scene dock's row carries. Counted from the buttons Qt made.
$bar = [regex]::Match($text, "(?m)^.*pregate-ui mainlabel: tag='toolbar' 'sceneGridToolbar' .*$").Value
pg_check ($bar -ne '') "the grid's toolbar was measured ('$bar')"
if ($bar -ne '') {
	$btns = [regex]::Match($bar, "buttons=(\d+)").Groups[1].Value
	$btnList = [regex]::Match($bar, "buttons=\d+ '([^']*)'").Groups[1].Value
	pg_check ($btns -eq '5') "it carries the five entries of the scene dock's own row (read $btns '$btnList')"
	pg_say "  note  grid toolbar: $btnList"

	# The two rows share the scene commands and each dock OWNS its arrows - and the second half is the point. They
	# were the same QActions throughout, which read as tidiness until the grid gained an order of its own: the
	# toolbar's Up/Down were the Scenes dock's actionSceneUp / actionSceneDown, so the arrows under a grid with its
	# own list reordered the **tree** (the report of 2026-12-10, and t92's subject). Comparing the shared prefix is
	# the assertion that catches a grid toolbar losing an entry - the filters button shipped missing from this very
	# row, where "5 buttons" alone would have passed; comparing the last two is the one that refuses to let them be
	# shared again.
	$sbar = [regex]::Match($text, "(?m)^.*pregate-ui mainlabel: tag='scenes-bar' 'scenesToolbar' .*$").Value
	if ($sbar -ne '') {
		$sList = [regex]::Match($sbar, "buttons=\d+ '([^']*)'").Groups[1].Value
		$gBtns = @([regex]::Matches($btnList, '\[([^\]]*)\]') | ForEach-Object { $_.Groups[1].Value })
		$sBtns = @([regex]::Matches($sList, '\[([^\]]*)\]') | ForEach-Object { $_.Groups[1].Value })
		# Entries 1 and 2 are the shared scene commands and must stay button for button. Entry 0 does **not**
		# match, by decision and not by drift: the grid's + is the dock's own add-scene command, while the Scenes
		# dock's is the folder-aware menu button (a folder is a row of the tree, and this grid shows none -
		# AGENTS 9.2). That pair, and the colour of every glyph in both rows, is asserted by
		# t94-scene-grid-add-button; here the count is what catches an entry going missing from this row, which is
		# how the filters button once shipped absent.
		$gShared = $gBtns[1..2] -join '|'
		$sShared = $sBtns[1..2] -join '|'
		pg_check ($gShared -eq $sShared) `
			"the scene commands are the scene dock's own, button for button (grid '$gShared' vs scenes '$sShared')"
		pg_check ($gBtns[0] -eq 'Add Scene') `
			"and the grid's + is a plain add-scene command, not the tree's folder menu (grid reads '$($gBtns[0])')"
		$gUp = $gBtns[3]
		$gDown = $gBtns[4]
		pg_check ($gUp -eq 'Move Up in Grid' -and $gDown -eq 'Move Down in Grid') `
			"and the grid's two arrows are this dock's own commands (grid reads '$gUp' / '$gDown')"
		$sUp = $sBtns[3]
		$sDown = $sBtns[4]
		pg_check ($sUp -ne $gUp -and $sDown -ne $gDown) `
			"while the scene dock keeps its own pair (scenes reads '$sUp' / '$sDown') - two docks sharing one reorder action is one order with two faces"
	} else {
		pg_check $false "the scene dock's toolbar was measured for the comparison ('$sbar')"
	}
}

# --- 4. a cell selects the scene in the app, not only in the widget -------------------------------------
$pick = [regex]::Match($text, "(?m)^.*pregate-ui mainpick: 'sceneGrid' row 4 .*$").Value
pg_check ($pick -ne '') "a cell was picked ('$pick')"
if ($pick -ne '') {
	$treeCurrent = [regex]::Match($pick, "tree_current='([^']*)'").Groups[1].Value
	pg_check ($treeCurrent -eq $sceneNames[4]) `
		"the tree took the grid's pick as its current scene (read '$treeCurrent', expected '$($sceneNames[4])')"
	$gridRow = [regex]::Match($pick, "grid_current_row=(-?\d+)").Groups[1].Value
	pg_check ($gridRow -eq '4') "and the grid agrees on which row that was (read grid_current_row=$gridRow)"
}
$afterRows = @([regex]::Matches($text, "(?m)^.*pregate-ui mainlist: tag='picked' row \d+ .*$") | ForEach-Object { $_.Value })
if ($afterRows.Count -eq $sceneNames.Count) {
	$afterSel = @($afterRows | Where-Object { $_ -match 'sel=yes' })
	pg_check ($afterSel.Count -eq 1 -and $afterSel[0] -match 'row 4 ') `
		"after the pick one cell is selected, and it is the one clicked (saw $($afterSel.Count))"
} else {
	pg_check $false "the grid was re-dumped after the pick (saw $($afterRows.Count) row lines)"
}

# --- 5. the pixels, for the eye ------------------------------------------------------------------------
foreach ($shot in @('dock-open', 'grid-only', 'grid-manual')) {
	$p = Join-Path $shots "$shot.png"
	if (Test-Path $p) {
		$fi = Get-Item $p
		pg_check ($fi.Length -gt 1000) "'$shot.png' carries pixels ($($fi.Length) bytes)"
		pg_say "  note  grab $shot : $p ($($fi.Length) bytes)"
	} else {
		pg_check $false "'$shot.png' was written by the probe"
	}
}

# --- 6. the two views: the right-click menu, the dropped list, and the pair that shows them ------------
#
# The dock's right-click menu is the only surface a person has for either view, so every press here goes to the
# QAction the menu itself shows (gridmenu:), and every state is read from the widget AND the menu together
# (gridmode:). Rows alone were green over the empty dock of 2026-12-10; the check marks alone were green over the
# collapsed section that kept painting its rows (AGENTS 9.19). The two together are the assertion.
$modeStart = [regex]::Match($text, "(?m)^.*pregate-ui gridmode: tag='start' mode=.*rows=.*$").Value
pg_check ($modeStart -ne '') "the grid reported its starting state ('$modeStart')"
if ($modeStart -ne '') {
	pg_check ($modeStart -match 'mode=all\b') `
		"a collection that never touched the feature opens in the All view it always had (read '$modeStart')"
	pg_check ($modeStart -match "rows=$($sceneNames.Count)\b") "and All is still the whole tree (read '$modeStart')"
	pg_check ($modeStart -match 'all_checked=yes' -and $modeStart -match 'manual_checked=no') `
		"the menu's two check marks agree with the widget (read '$modeStart')"
	pg_check ($modeStart -match 'drops=yes') "a scene drag is worth accepting in either view (read '$modeStart')"
	pg_check ($modeStart -match 'add_enabled=no' -and $modeStart -match 'clear_enabled=no') `
		"and the list edits are unavailable where they have nothing to edit (read '$modeStart')"
}
$hintStart = [regex]::Match($text, "(?m)^.*pregate-ui gridmode: tag='start' hint visible=.*$").Value
pg_check ($hintStart -match 'visible=no') "the hint line is silent while the grid shows everything ('$hintStart')"

# The drag onto the All view, on the events themselves. Each field below is one link of the chain a hand at the
# mouse travels - the tree's model, Qt's decision that this widget may be entered at all, the accept chain, the
# action the drag finishes with - and the verb that used to stand in for this called the handler directly and
# was green over a drag that could not land (AGENTS 9.14). Honouring the drop means the grid also moves to
# Manual: the drag asked to see these scenes.
$fromAll = [regex]::Match($text, "(?m)^.*pregate-ui griddrag: tag='from-all' .*$").Value
pg_check ($fromAll -ne '') "a scene was dragged onto the grid while it showed everything ('$fromAll')"
if ($fromAll -ne '') {
	pg_check ($fromAll -match ' mime_text=yes') "the drag carries a form Qt's own pre-target decode check accepts ('$fromAll')"
	pg_check ($fromAll -match ' actions=Copy\|Move') "the tree's model offers Copy, so a reference cannot become a move ('$fromAll')"
	pg_check ($fromAll -match ' enter=yes') "Qt let the drag into the grid ('$fromAll')"
	pg_check ($fromAll -match ' drop_accepted=yes') "and the widget itself answered the drop, which is what action= then means ('$fromAll')"
	pg_check ($fromAll -match ' action=Copy ') "and it finished as Copy - a Move would have deleted the scene from the tree ('$fromAll')"
	pg_check ($fromAll -match ' viewport_drops=yes drop_mode=2\b') "the widget is a drop target in the .ui and not only in the constructor ('$fromAll')"
	pg_check ($fromAll -match ' carried=1\b') "the one name survived the drag's own format ('$fromAll')"
	pg_check ($fromAll -match ' mode=manual\b') "and the grid moved to the view that can show only it ('$fromAll')"
	$treePair = [regex]::Match($fromAll, 'tree_rows=(\d+)->(\d+)')
	pg_check ($treePair.Groups[1].Value -eq $treePair.Groups[2].Value -and $treePair.Groups[1].Value -eq "$($sceneNames.Count)") `
		"the drag referenced the scene and did not move it: the tree held $($sceneNames.Count) before and after (read '$($treePair.Value)')"
}
# The view change is spoken in the log as well as at the window, so a session is readable afterwards (9.14).
$switchLine = [regex]::Match($text, 'Scene Grid: 1 scene\(s\) added by drag - the grid switched to Manual').Value
pg_check ($switchLine -ne '') "and the switch said itself out loud in the log ('$switchLine')"

$afterFromAll = [regex]::Match($text, "(?m)^.*pregate-ui gridmode: tag='after-from-all' mode=.*rows=.*$").Value
pg_check ($afterFromAll -match 'mode=manual\b' -and $afterFromAll -match 'rows=1\b') `
	"one cell in the Manual view, from a drag onto the All view (read '$afterFromAll')"
if ($afterFromAll -ne '') {
	pg_check ($afterFromAll -match 'all_checked=no' -and $afterFromAll -match 'manual_checked=yes') `
		"both check marks moved with the drop, not one (read '$afterFromAll')"
	pg_check ($afterFromAll -match 'clear_enabled=yes') "and the list edits woke up with the view (read '$afterFromAll')"
}
$hintFromAll = [regex]::Match($text, "(?m)^.*pregate-ui gridmode: tag='after-from-all' hint visible=.*$").Value
pg_check ($hintFromAll -match 'visible=no') "a grid with a cell in it needs no explanation ('$hintFromAll')"

# The menu's own Clear brings back the empty list, which is the state the hint line exists to explain.
$manualEmpty = [regex]::Match($text, "(?m)^.*pregate-ui gridmode: tag='manual-empty' mode=.*rows=.*$").Value
pg_check ($manualEmpty -match 'mode=manual\b') "the menu's Clear entry emptied the list ('$manualEmpty')"
if ($manualEmpty -ne '') {
	pg_check ($manualEmpty -match 'rows=0\b') "and Manual holds only what was dropped - nothing yet (read '$manualEmpty')"
	pg_check ($manualEmpty -match 'all_checked=no' -and $manualEmpty -match 'manual_checked=yes') `
		"the view stayed Manual across the clear, which is a list edit and not a mode change (read '$manualEmpty')"
	pg_check ($manualEmpty -match 'drops=yes') "a drop is accepted here ('$manualEmpty')"
	pg_check ($manualEmpty -match 'clear_enabled=no') "Clear is unavailable while the list is empty (read '$manualEmpty')"
}
$hintEmpty = [regex]::Match($text, "(?m)^.*pregate-ui gridmode: tag='manual-empty' hint visible=.*$").Value
pg_check ($hintEmpty -match 'visible=yes') "an empty manual grid explains itself instead of looking broken ('$hintEmpty')"
$hintEmptyText = [regex]::Match($hintEmpty, "text='([^']*)'").Groups[1].Value
pg_check ($hintEmptyText -match 'Drag') "and it says the true thing - to drag scenes in (read text='$hintEmptyText')"

$dropTwo = [regex]::Match($text, "(?m)^.*pregate-ui griddrag: tag='two' .*$").Value
pg_check ($dropTwo -ne '') "two scenes were dragged onto the grid ('$dropTwo')"
if ($dropTwo -ne '') {
	pg_check ($dropTwo -match ' enter=yes move=yes drop_accepted=yes') "the drag entered, moved, and the widget answered the drop ('$dropTwo')"
	pg_check ($dropTwo -match ' action=Copy ') "and finished as Copy ('$dropTwo')"
	pg_check ($dropTwo -match ' carried=2\b') "both names survived the drag's own format ('$dropTwo')"
	# The CopyAction witness, and not decoration: a drop that finished as MoveAction makes the source view
	# delete the rows it handed out, which would cost a person a scene for referencing one.
	$treePair = [regex]::Match($dropTwo, 'tree_rows=(\d+)->(\d+)')
	pg_check ($treePair.Groups[1].Value -eq $treePair.Groups[2].Value -and $treePair.Groups[1].Value -eq "$($sceneNames.Count)") `
		"the drop referenced the scenes and did not move them: the tree held $($sceneNames.Count) before and after (read '$($treePair.Value)')"
}
# The one refusal the grid still makes, and it is spoken: a drag whose names resolve to nothing this collection
# has. It still gets INTO the widget (Qt let it in) and the product then refuses the drop - which is the
# difference between a cursor that says nothing and a line that says why.
$refused = [regex]::Match($text, "(?m)^.*pregate-ui griddrag: tag='refused' .*$").Value
pg_check ($refused -ne '') "a drag naming a scene this collection has not was attempted ('$refused')"
if ($refused -ne '') {
	pg_check ($refused -match ' enter=yes') "the drag still reached the grid, so the refusal is the product's and not Qt's ('$refused')"
	pg_check ($refused -match ' action=none ') "and the drop was refused, so the tree is told to delete nothing ('$refused') - the hint line below is the witness that the product, not Qt, is the one that refused it"
	pg_check ($refused -match ' carried=1\b') "its name still travelled the wire ('$refused')"
	pg_check ($refused -match ' manual=2\b') "and nothing joined the list ('$refused')"
}
$afterRefusal = [regex]::Match($text, "(?m)^.*pregate-ui gridmode: tag='after-refusal' mode=.*rows=.*$").Value
pg_check ($afterRefusal -match 'rows=2\b') "a refused drop changed nothing at all (read '$afterRefusal')"
$hintRefused = [regex]::Match($text, "(?m)^.*pregate-ui gridmode: tag='after-refusal' hint visible=.*$").Value
pg_check ($hintRefused -match 'visible=yes') "and the refusal was said out loud on the dock ('$hintRefused')"
$refText = [regex]::Match($hintRefused, "text='([^']*)'").Groups[1].Value
pg_check ($refText -match 'collection') "naming what it could not find, instead of a cursor that says nothing (read text='$refText')"

$manualGrid = [regex]::Match($text, "(?m)^.*pregate-ui mainlist: tag='manual-rows' list='sceneGrid' rows=.*$").Value
pg_check ($manualGrid -match 'rows=2\b') "the grid draws exactly the two dropped cells ('$manualGrid')"
$manualRows = @([regex]::Matches($text, "(?m)^.*pregate-ui mainlist: tag='manual-rows' row \d+ .*$") | ForEach-Object { $_.Value })
pg_check ($manualRows.Count -eq 2) "one line per cell, and no other scene leaked in (saw $($manualRows.Count))"
if ($manualRows.Count -eq 2) {
	pg_check ($manualRows[0] -match 'Grid Scene 3' -and $manualRows[1] -match 'Grid Scene 9') `
		"in the order they were dropped, which is the list the user built (saw '$($manualRows[0])' then '$($manualRows[1])')"
}

$three = [regex]::Match($text, "(?m)^.*pregate-ui gridmode: tag='manual-three' mode=.*rows=.*$").Value
pg_check ($three -match 'rows=3\b') "Add Current Scene put the scene the tree calls current into the list (read '$three')"
$picked9 = [regex]::Match($text, "(?m)^.*pregate-ui mainpick: .*tree_current='Grid Scene 9'.*$").Value
pg_check ($picked9 -ne '') "the cell that was selected before Remove was the second dropped one ('$picked9')"
# The press only counts as a measurement if the entry was pressable: QAction::trigger() on a disabled action does
# nothing at all, and the first run pressed a greyed-out Remove and then read the unchanged list as if the feature
# had failed (AGENTS 8 rule 2 - the enablement is product state, and this is the round that proved it).
$removePress = [regex]::Match($text, "(?m)^.*pregate-ui gridmenu: tag='remove-one' .*$").Value
pg_check ($removePress -match 'enabled_before=yes') "Remove was enabled when it was pressed, because a cell was selected ('$removePress')"
$twoAgain = [regex]::Match($text, "(?m)^.*pregate-ui gridmode: tag='manual-two-again' mode=.*rows=.*$").Value
pg_check ($twoAgain -match 'rows=2\b') "Remove took that cell out of the list (read '$twoAgain')"
$afterRemove = @([regex]::Matches($text, "(?m)^.*pregate-ui mainlist: tag='after-remove' row \d+ .*$") | ForEach-Object { $_.Value })
pg_check ($afterRemove.Count -eq 2) "and left two cells behind (saw $($afterRemove.Count))"
if ($afterRemove.Count -eq 2) {
	$keptNames = ($afterRemove -join ' ~ ')
	pg_check ($afterRemove[0] -match 'Grid Scene 3' -and $afterRemove[1] -match 'Grid Scene 5') `
		"the right two: Remove took out the selected cell and not its neighbour (saw '$keptNames')"
}

$allAgain = [regex]::Match($text, "(?m)^.*pregate-ui gridmode: tag='all-again' mode=.*rows=.*$").Value
pg_check ($allAgain -match 'mode=all\b' -and $allAgain -match "rows=$($sceneNames.Count)\b") `
	"All mode restores the whole tree, and nothing was lost by visiting Manual (read '$allAgain')"
$hintGone = [regex]::Match($text, "(?m)^.*pregate-ui gridmode: tag='all-again' hint visible=.*$").Value
pg_check ($hintGone -match 'visible=no') "the hint line left with the mode ('$hintGone')"
$manualFinal = [regex]::Match($text, "(?m)^.*pregate-ui gridmode: tag='manual-final' mode=.*rows=.*$").Value
pg_check ($manualFinal -match 'rows=2\b') "and Manual still holds the two scenes it held - a view, not a scratch pad (read '$manualFinal')"

# --- 7. what the session leaves behind: the collection file --------------------------------------------
# The artifact and not a log line about intent (AGENTS 9.14). The mode and the list live in the collection
# because they name scenes that exist only in that file (AGENTS 9.1: a value is stored at the scope the UI
# exposes it) - and a file the app identifies by a key inside it is read back by that key, so this checks the
# name the writer kept (AGENTS 9.21) rather than trusting the --collection argument.
$saved = $null
try {
	$saved = Get-Content $colPath -Raw -Encoding UTF8 | ConvertFrom-Json
} catch {
	pg_say "  note  could not read the collection back: $_"
}
if ($saved) {
	$savedUuids = @($saved.scene_grid_manual | ForEach-Object { $_.uuid })
	pg_say "  note  saved collection: name='$($saved.name)' mode='$($saved.scene_grid_mode)' entries=$($savedUuids.Count)"
	pg_check ([int]$saved.scene_grid_mode -eq 1) `
		"the Manual mode survived the session (scene_grid_mode='$($saved.scene_grid_mode)')"
	pg_check ($savedUuids.Count -eq 2) "and so did the two dropped scenes (read $($savedUuids.Count): '$($savedUuids -join ', ')')"
	pg_check ($savedUuids.Count -eq 2 -and $savedUuids[0] -eq 'gggg0002-2222-3333-4444-555566667777' -and
		  $savedUuids[1] -eq 'gggg0004-2222-3333-4444-555566667777') `
		"they are stored by UUID in drop order - the identity a rename keeps, which a name would not (read '$($savedUuids -join ', ')')"
} else {
	pg_check $false "the collection file could be read back after the run ($colPath)"
}

pg_check ($crashes.Count -eq 0) "no crash report appeared during the run ($($crashes.Count))"
pg_verdict 't89-scene-grid-dock'


