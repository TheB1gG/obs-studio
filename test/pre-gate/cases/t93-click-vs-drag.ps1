# t93 - a short click activates a scene, a press that rearranges does not, and neither does a right-click.
#
# The report this case exists for (2026-12-10, at the window):
#
#   "I want that a short click in the scene grid and scene tree activates a scene; if I press long and drag a
#    scene to rearrange the tree or grid it should not activate the scene."
#
# What the code actually did, on both surfaces and on the way **down**: QAbstractItemView sets the current item
# inside mousePressEvent, and both docks follow their selection. The Scenes tree reached the app through
# SceneTree::onItemSelectionChanged (currentChanged) and the grid through OBSBasic's currentItemChanged lambda,
# each of which lands on OBSBasic::SetCurrentScene - which, outside studio mode, is TransitionToScene. So the
# press that began a rearrange had already cut to the dragged scene before a single row moved: with a stream up,
# dragging a scene to the bottom of the list put it on air, and the session log printed "User switched to scene"
# for a gesture whose whole purpose was housekeeping. The right button did the same on its way to a context menu
# (open a scene's menu, and the preview moved under the cursor), and the comment at the tree's clicked handler -
# "Only mark scene active on left-click" - is why it read as handled: clicked fires on the release, and the line
# behind it only records last-used for sorting.
#
# The fix, and therefore what this case measures:
#   (a) components/PressGesture.hpp - one definition of the difference, classified against
#       QApplication::startDragDistance(), the number Qt's own drag-start uses;
#   (b) SceneTreeView and SceneGridList arm a gesture on a plain left press **on an item**, let Qt select as it
#       always has (suppressing the selection would leave a drag with nothing to drag), and announce the verdict
#       at the release; while it is outstanding the app keeps the scene it has;
#   (c) a click activates the item the **press** landed on, not the current index - currentChanged does not fire
#       for a press on the item that is already current, and after a rearrange the highlight is left on the
#       dropped row, so a click there is the person finally choosing it;
#   (d) the right button never activates, and the context menu loses nothing because it takes its subject from
#       the cursor position (SceneTree::SceneNameAt / the cell under the point);
#   (e) the grid gained the drag that makes its half of the sentence possible: a cell now travels inside
#       manualUuids on a private MIME format carrying this widget's identity, answered by its own
#       dragEnter/dragMove/drop, and the move never goes through Qt's model (a drop finishing as MoveAction would
#       delete the entry instead of moving it).
#
# Why each line carries the widget's own pending/classified fields and not only switched=: a guard that works and
# a wire that was never connected both answer "nothing switched", which is AGENTS 8 rule 2's green over a
# measurement that never happened. pending_mid= is the proof the press landed and the mechanism was engaged,
# drag_classified= the proof the move was read as a rearrange, order_moved= the proof the rearrange really
# happened, and pending_after= the proof the release closed the gesture (a flag left up locks the surface out of
# ever activating again).
#
# The log count at the end is the same rule from the other side: the app's own "User switched to scene" line is
# the artifact, and it must appear exactly once for each of the four choosing gestures and not once for the four
# that did not choose anything.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the probe runs in-process, so it needs the rundir binary"
	pg_verdict 't93-click-vs-drag'
	exit $global:PGCODE
}

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t93'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

$sceneNames = @()
for ($i = 1; $i -le 5; $i++) { $sceneNames += "Gesture Scene $i" }

$profile = 'pregate-t93-click-drag'
[void](pg_install_profile -Name $profile -Destinations 1)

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
# The internal name is the collection's identity, not its file name: OBSBasic::RefreshSceneCollectionCache keys
# the map on the JSON's own "name" member with try_emplace, so two copied fixtures that share the key make the
# first file the directory walk reaches the owner of the name - and the second is never opened at all, in silence
# (AGENTS 9.21, and the reason every case that copies collection-empty.json rewrites this key: a gesture step in
# such a case reads the OTHER collection's scenes and answers MISS).
$base.name = $profile
$base.sources = $sources
$base.scene_order = ($order | ConvertTo-Json -Compress)
$base.current_scene = $sceneNames[0]
$base.current_program_scene = $sceneNames[0]
# -Depth 10 and not the default 2: an under-deep ConvertTo-Json writes nested values as type names, and the
# product then builds a tree the fixture never described (measured the same day on t91's folder).
$base.scene_layout = ($layout | ConvertTo-Json -Compress -Depth 10)

$colPath = Join-Path $PG.Scenes "$profile.json"
if (Test-Path $colPath) { Remove-Item $colPath -Force }
[System.IO.File]::WriteAllText($colPath, ($base | ConvertTo-Json -Depth 30))
pg_say "  note  fixture collection: $($sceneNames.Count) scenes at $colPath"

# ONE comma-separated string (AGENTS 8 rule 8): an array assigned to $env: joins with spaces, the probe then arms a
# single step holding the whole script, and every gesture below would be scored in the state before it ran.
#
# The eight gestures, what each must leave, and the half it must leave alone:
#   tree click  Scene 3      current -> Scene 3        the order stands still
#   tree drag   Scene 4      current STAYS Scene 3     the order moves (Scene 4 to the end)
#   tree click  Scene 4      current -> Scene 4        <- the row a drag left highlighted, now chosen: the case
#                                                        where currentChanged fires no more, and a release that
#                                                        waited on it would leave the scene unreachable
#   tree right  Scene 5      current STAYS Scene 4     the menu still names Scene 5 as its subject
#   griddrag seed 1+2+3      the grid takes its Manual list the way a person does
#   grid click  Scene 2      current -> Scene 2
#   grid drag   Scene 1      current STAYS Scene 2     the grid list moves (Scene 1 after Scene 2)
#   grid click  Scene 1      current -> Scene 1        the dragged cell, chosen at last
#   grid right  Scene 3      current STAYS Scene 1     the cell under the cursor is still the menu's subject
#
# The dragged subjects are never the scene that is current at that moment: "nothing switched" is only evidence
# when there was something to switch away from.
$steps = @(
	'maindock:sceneGridDock:hide', 'delay:500',
	'mainmenu:sceneGridDock:menuopen', 'delay:900',
	'gridmode:shown', 'delay:300',
	'scenegesture:click+Gesture Scene 3:tree-click', 'delay:600',
	'scenegesture:drag+Gesture Scene 4:tree-drag', 'delay:700',
	'scenegesture:click+Gesture Scene 4:tree-choose-dragged', 'delay:600',
	'scenegesture:right+Gesture Scene 5:tree-right', 'delay:600',
	'griddrag:Gesture Scene 1+Gesture Scene 2+Gesture Scene 3:seed', 'delay:900',
	'gridmode:seeded', 'delay:300',
	'gridgesture:click+Gesture Scene 2:grid-click', 'delay:600',
	'gridgesture:drag+Gesture Scene 1:grid-drag', 'delay:700',
	'gridgesture:click+Gesture Scene 1:grid-choose-dragged', 'delay:600',
	'gridgesture:right+Gesture Scene 3:grid-right', 'delay:600',
	'main:sceneGrid'
) -join ','
$stepCount = $steps.Split(',').Count

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names

$env:OBS_PREGATE_UIPROBE = $shots
$env:OBS_PREGATE_UISTEPS = $steps
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'mainprobe@3,quit@120'
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$exited = pg_wait_self_exit $proc 200
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $null = $proc.Kill() } catch { }; Start-Sleep -Seconds 2 }

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name 't93-click-vs-drag'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't93-click-vs-drag'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)

$crashes = pg_new_crashes $crashesBefore
$null = pg_check_shutdown -logText $text -crashes $crashes -exitCode $exitCode -selfExited $exited

# The counter the shutdown ledger prints. This case touches no encoder, output or service, so anything above the
# profile's idle baseline came from the docks - and naming the number is what lets the next reader tell a
# scene-grid leak from the profile's standing debt (AGENTS 2a step 4).
$leakLine = [regex]::Match($text, 'Number of memory leaks: (\d+)').Groups[1].Value
pg_say "  note  shutdown leak counter: '$leakLine'"

# --- the probe ran, and reached its last step ----------------------------------------------------------
pg_check ($text -match 'pregate-ui armed') 'the probe armed (OBS_PREGATE_UIPROBE reached the process)'
pg_check ($text -notmatch 'pregate-ui MISS') 'no probe step pointed at a widget this build does not have'
pg_check ($text -match "pregate-ui step: $stepCount/$stepCount") `
	"the chain reached its last step ($stepCount) - one that stopped early scored the gestures before they ran"

# --- the grid got its list the way a person gives it one ----------------------------------------------
$seed = [regex]::Match($text, "(?m)^.*pregate-ui griddrag: tag='seed' .*$").Value
pg_check ($seed -ne '') "the grid list was seeded by a scene drag ('$seed')"
if ($seed -ne '') {
	$seedManual = [regex]::Match($seed, '\bmanual=(\d+)').Groups[1].Value
	pg_check ($seedManual -eq '3') "three scenes joined the grid list (manual=$seedManual)"
}

# --- the eight gestures, each on its own line ----------------------------------------------------------
# Values carry spaces ("Gesture Scene 3"), so each is read anchored on the FOLLOWING field name and not on \S+ -
# the \S form stops at the first space and compares an empty string against a name, which is the reader's bug and
# not the widget's (AGENTS 8 rule 9).
#
# `into` is the scene the app must be showing once the gesture is over. Every drag's `into` is the scene that was
# already showing when the finger arrived: "nothing switched" is only evidence when there was something to switch
# away from, which is why the dragged subjects are never the current scene.
$expects = @(
	@{ tag = 'tree-click'; surface = 'tree'; mode = 'click'; subject = 'Gesture Scene 3';
		classified = 'n/a'; switched = 'yes'; moved = 'no'; into = 'Gesture Scene 3' },
	@{ tag = 'tree-drag'; surface = 'tree'; mode = 'drag'; subject = 'Gesture Scene 4';
		classified = 'yes'; switched = 'no'; moved = 'yes'; into = 'Gesture Scene 3';
		via = 'model'; drop = 'yes' },
	@{ tag = 'tree-choose-dragged'; surface = 'tree'; mode = 'click'; subject = 'Gesture Scene 4';
		classified = 'n/a'; switched = 'yes'; moved = 'no'; into = 'Gesture Scene 4' },
	@{ tag = 'tree-right'; surface = 'tree'; mode = 'right'; subject = 'Gesture Scene 5';
		classified = 'n/a'; switched = 'no'; moved = 'no'; into = 'Gesture Scene 4';
		menu = 'Gesture Scene 5' },
	@{ tag = 'grid-click'; surface = 'grid'; mode = 'click'; subject = 'Gesture Scene 2';
		classified = 'n/a'; switched = 'yes'; moved = 'no'; into = 'Gesture Scene 2' },
	@{ tag = 'grid-drag'; surface = 'grid'; mode = 'drag'; subject = 'Gesture Scene 1';
		classified = 'yes'; switched = 'no'; moved = 'yes'; into = 'Gesture Scene 2';
		via = 'widget'; drop = 'yes' },
	@{ tag = 'grid-choose-dragged'; surface = 'grid'; mode = 'click'; subject = 'Gesture Scene 1';
		classified = 'n/a'; switched = 'yes'; moved = 'no'; into = 'Gesture Scene 1' },
	@{ tag = 'grid-right'; surface = 'grid'; mode = 'right'; subject = 'Gesture Scene 3';
		classified = 'n/a'; switched = 'no'; moved = 'no'; into = 'Gesture Scene 1';
		menu = 'Gesture Scene 3' }
)
foreach ($e in $expects) {
	$line = [regex]::Match($text, "(?m)^.*pregate-ui (scenegesture|gridgesture): tag='$($e.tag)' .*$").Value
	if ($line -eq '') {
		pg_check $false "the '$($e.tag)' gesture was measured at all (no gesture line in the log)"
		continue
	}

	$gotSurface = [regex]::Match($line, '\bsurface=(\S+)').Groups[1].Value
	pg_check ($gotSurface -eq $e.surface) "'$($e.tag)': surface=$($e.surface) (read '$gotSurface')"
	$gotMode = [regex]::Match($line, '\bmode=(\S+)').Groups[1].Value
	pg_check ($gotMode -eq $e.mode) "'$($e.tag)': mode=$($e.mode) (read '$gotMode')"
	$gotSubject = [regex]::Match($line, "\bsubject='(.*?)' widget_target=").Groups[1].Value
	pg_check ($gotSubject -eq $e.subject) `
		"'$($e.tag)': the gesture landed on '$($e.subject)' (read '$gotSubject') - a miss arms nothing and measures nothing"

	# The widget's OWN read of what it armed, beside the name the step asked for. Read from the widget and not
	# from the step's own lookup, because a press that quietly hit its neighbour would still print a clean
	# switched= about the wrong row (AGENTS 8 rule 2: assert on the channel the widget actually answers on).
	$gotMatch = [regex]::Match($line, '\btarget_match=(\S+)').Groups[1].Value
	if ($e.mode -eq 'right') {
		pg_check ($gotMatch -eq 'n/a') "'$($e.tag)': a right press arms no activation subject at all (target_match=$gotMatch)"
	} else {
		pg_check ($gotMatch -eq 'yes') "'$($e.tag)': the widget itself says it armed that row/cell (target_match=$gotMatch)"
	}

	# The mechanism and not merely the absence of a symptom: a guard that works and a wire that was never
	# connected both answer switched=no (AGENTS 8 rule 2).
	$gotPending = [regex]::Match($line, '\bpending_mid=(\S+)').Groups[1].Value
	pg_check ($gotPending -eq 'yes') `
		"'$($e.tag)': the widget held the decision open while the gesture ran (pending_mid=$gotPending)"
	$gotAfter = [regex]::Match($line, '\bpending_after=(\S+)').Groups[1].Value
	pg_check ($gotAfter -eq 'no') `
		"'$($e.tag)': the release closed the gesture - a flag left up would lock the surface out of activating again (pending_after=$gotAfter)"
	$gotClass = [regex]::Match($line, '\bdrag_classified=(\S+)').Groups[1].Value
	pg_check ($gotClass -eq $e.classified) "'$($e.tag)': drag_classified=$($e.classified) (read '$gotClass')"

	$gotSwitch = [regex]::Match($line, '\bswitched=(\S+)').Groups[1].Value
	pg_check ($gotSwitch -eq $e.switched) "'$($e.tag)': switched=$($e.switched) - the rule this case exists for (read '$gotSwitch')"
	$gotInto = [regex]::Match($line, "current='.*?'->'(.*?)' switched=").Groups[1].Value
	pg_check ($gotInto -eq $e.into) "'$($e.tag)': the scene left showing is '$($e.into)' (read '$gotInto')"

	$gotMoved = [regex]::Match($line, '\border_moved=(\S+)').Groups[1].Value
	pg_check ($gotMoved -eq $e.moved) `
		"'$($e.tag)': order_moved=$($e.moved) - a rearrange must really rearrange, a click must not (read '$gotMoved')"

	if ($e.ContainsKey('via')) {
		$gotVia = [regex]::Match($line, '\bvia=(\S+)').Groups[1].Value
		pg_check ($gotVia -eq $e.via) "'$($e.tag)': the rows moved through $($e.via), the product's own path (read '$gotVia')"
		$gotDrop = [regex]::Match($line, '\bdrop_accepted=(\S+)').Groups[1].Value
		pg_check ($gotDrop -eq $e.drop) "'$($e.tag)': the drag was accepted by the target (drop_accepted=$gotDrop)"
	}
	if ($e.ContainsKey('menu')) {
		$gotMenu = [regex]::Match($line, "\bmenu_target='(.*?)'").Groups[1].Value
		pg_check ($gotMenu -eq $e.menu) `
			"'$($e.tag)': the context menu still takes '$($e.menu)' as its subject, without the press having activated it (read '$gotMenu')"
	}
}

# --- the app's own witness, counted --------------------------------------------------------------------
# switched= says what the widget believed; this says what the application DID. "User switched to scene" is the
# line OBSBasic::SetCurrentScene prints for a choice, so the four choosing gestures owe one line each and the four
# that chose nothing owe none - the artifact the consumer produces, not the call that asked (AGENTS 9.14, and 8
# rule 2's two channels: a green over one channel measures nothing).
$switchCounts = @{}
foreach ($m in [regex]::Matches($text, "User switched to scene '([^']+)'")) {
	$name = $m.Groups[1].Value
	if ($switchCounts.ContainsKey($name)) {
		$switchCounts[$name] = $switchCounts[$name] + 1
	} else {
		$switchCounts[$name] = 1
	}
}
$printed = ($switchCounts.GetEnumerator() | Sort-Object Name | ForEach-Object { "$($_.Key)=$($_.Value)" }) -join '  '
pg_say "  note  switch lines: $printed"

foreach ($want in @(@{ n = 'Gesture Scene 2'; c = 1 }, @{ n = 'Gesture Scene 3'; c = 1 },
		    @{ n = 'Gesture Scene 4'; c = 1 }, @{ n = 'Gesture Scene 5'; c = 0 })) {
	$got = 0
	if ($switchCounts.ContainsKey($want.n)) { $got = $switchCounts[$want.n] }
	pg_check ($got -eq $want.c) "the app switched to '$($want.n)' exactly $($want.c) time(s) (read $got)"
}

# Scene 1 is the collection's first scene, so the load may name it as well as the grid's choosing gesture; what
# must hold either way is that the click put it on screen, and that nothing did it a second time behind the
# probe's back.
$gotOne = 0
if ($switchCounts.ContainsKey('Gesture Scene 1')) { $gotOne = $switchCounts['Gesture Scene 1'] }
pg_check ($gotOne -ge 1 -and $gotOne -le 2) `
	"the app switched to 'Gesture Scene 1' for the click that chose the dragged cell (read $gotOne, ceiling 2 = the load's own line plus it)"

pg_say "  note  grabs and log copy: $shots"
pg_verdict 't93-click-vs-drag'
