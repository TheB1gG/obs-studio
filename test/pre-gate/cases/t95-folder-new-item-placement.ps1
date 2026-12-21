# t95 - a scene or folder created FROM A FOLDER lands at that folder's front, and the newest thing there is
# still at the front after the next re-sort (AGENTS 9.14, 9.2; the report of 2026-12-11).
#
# The report:
#
#   "If I right click a folder in the scene tree and click add 'add Folder' it adds the folder at the complete
#    bottom of the list. I want that in that case the scene gets added inside the folder on the top if we don't
#    sort or sort by last used, since adding a new scene makes it the latest used which should sort it to the top"
#
# Three defects in one row of the folder's context menu, all of them silent.
#
# (a) The parent. "Add Scene" ran on_actionAddScene_triggered, which hands the tree no folder at all:
#     SceneTree::AddScene then resolved FindOrCreateFolderPath("") - the invisible root - and the new scene
#     joined the END of the top-level list, OUTSIDE the folder the person had right-clicked. "Add Folder" did
#     read a parent, but only *after* its own name modal had closed (FolderPathAt(pos) inside the lambda): a
#     second read of a question the menu had already answered, against a point the view may no longer resolve -
#     and that function's fallback is the view's current row, not "the row the menu was opened on".
# (b) The position. AddScene and AddFolder both ended in appendRow. A creation is the newest thing a container
#     holds, and under the two orders that are the person's own - "No Order" and "By Last Used" - the newest
#     belongs at the front. Pinned rows keep the front under every mode (ApplyFolderSort puts them there), so
#     the front of a manual folder whose first child is pinned is row 1, not row 0 - which is what row= here
#     asserts, rather than a bare "not at the bottom" a fixture without a pinned row could not tell apart.
# (c) The sort's own key. ApplyFolderSort's last-used branch compares SceneLastUsedRole, and only
#     MarkSceneActive writes it - for the scene being switched to, and only for scene rows. A row that has
#     never been current answers toInt() == 0, so the descending compare puts the newest thing the folder holds
#     at its BOTTOM: (b) alone would place a new row at the front and the next switch would drop it. That is
#     the half the person reads as "the app ignores the order I picked", and it is why the creating call
#     advances the same counter the switch does. after-use is the assertion that pins it: the sub-folder made
#     between two uses has to outrank the fixture scene that was never used at all.
#
# What this case also holds still, because it is the other half of the rule and a gate that read only the
# folder could not see it: a top-level add still joins the END of the root list (the user's call of
# 2026-12-11 - the ask was about the folder they right-clicked), and an alphabetical folder is placed by its
# own sort rather than jumped to the front. top_rows= on every line is the root's count around each creation,
# so a creation leaking into the root, or a root that stopped appending, shows up on the line that created it.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the probe runs in-process, so it needs the rundir binary"
	pg_verdict 't95-folder-new-item-placement'
	exit $global:PGCODE
}

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t95'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

$profile = 'pregate-t95-folder-add'
[void](pg_install_profile -Name $profile -Destinations 1)

# Ten scenes, six of them inside four folders - one folder per sort mode, one pinned first child, and one
# folder collapsed so the expansion promise has somewhere to be seen missing.
$topNames = @('R169 Top One', 'R169 Top Two')
$manualNames = @('M Pinned', 'M Alpha', 'M Beta')
$lastUsedNames = @('L One', 'L Two')
$alphaNames = @('Beta', 'Delta')
$shutNames = @('S One')
$allNames = $topNames + $manualNames + $lastUsedNames + $alphaNames + $shutNames

# The fixture writes the name key it is filed under (AGENTS 9.21): the collection cache keys on the JSON
# 'name', so a copied fixture that keeps another file's name is shadowed by it in silence and the case would
# drive a tree it never loaded.
$base = [System.IO.File]::ReadAllText((Join-Path $PG.Fixtures 'collection-empty.json')) | ConvertFrom-Json
$sources = @()
$n = 0
foreach ($name in $allNames) {
	$copy = $base.sources[0] | ConvertTo-Json -Depth 20 | ConvertFrom-Json
	$copy.name = $name
	$copy.uuid = "ff16{0:d4}-2222-3333-4444-555566667777" -f $n
	$sources += $copy
	$n++
}

function New-SceneEntry2([string]$name, [bool]$pinned = $false) {
	$e = [ordered]@{ name = $name; type = 'scene' }
	if ($pinned) { $e['pinned'] = $true }
	return [pscustomobject]$e
}
function New-FolderEntry2([string]$name, $children, [int]$sortMode = 0, [int]$displayMode = 0) {
	$f = [ordered]@{ name = $name; type = 'folder'; children = @($children) }
	if ($sortMode -ne 0) { $f['sortMode'] = $sortMode }
	if ($displayMode -ne 0) { $f['displayMode'] = $displayMode }
	return [pscustomobject]$f
}

$layout = @(
	[pscustomobject]@{ name = $topNames[0]; type = 'scene' },
	[pscustomobject]@{ name = $topNames[1]; type = 'scene' },
	(New-FolderEntry2 'R169 Manual Box' @((New-SceneEntry2 $manualNames[0] $true),
					      (New-SceneEntry2 $manualNames[1]),
					      (New-SceneEntry2 $manualNames[2]))),
	(New-FolderEntry2 'R169 Last Used Box' @((New-SceneEntry2 $lastUsedNames[0]),
						  (New-SceneEntry2 $lastUsedNames[1])) -sortMode 3),
	(New-FolderEntry2 'R169 Alpha Box' @((New-SceneEntry2 $alphaNames[0]),
					      (New-SceneEntry2 $alphaNames[1])) -sortMode 1),
	(New-FolderEntry2 'R169 Shut Box' @((New-SceneEntry2 $shutNames[0])) -displayMode 2)
)

$base.name = $profile
$base.sources = $sources
$base.scene_order = @($allNames | ForEach-Object { [pscustomobject]@{ name = $_ } })
$base.current_scene = $allNames[0]
$base.current_program_scene = $allNames[0]
# -Depth 10 and not the default: an under-deep ConvertTo-Json writes nested values as type names, and the
# product then builds a tree the fixture never described (AGENTS 8; measured on t91's folder).
$base.scene_layout = ($layout | ConvertTo-Json -Compress -Depth 10)

$colPath = Join-Path $PG.Scenes "$profile.json"
if (Test-Path $colPath) { Remove-Item $colPath -Force }
[System.IO.File]::WriteAllText($colPath, ($base | ConvertTo-Json -Depth 30))
pg_say "  note  fixture collection: $($allNames.Count) scenes, 4 folders, at $colPath"

# ONE comma-separated string (AGENTS 8 rule 8): a PowerShell array assigned to $env: joins with SPACES, and the
# probe then arms a single step holding the whole script - a green over the tree as it was before every edit.
#
# The state each step must leave, in the order the tree is walked:
#   sub-manual    Manual Box   [M Pinned(p), R169 New Sub, M Alpha, M Beta]        - row 1, not the bottom
#   scene-manual  Manual Box   [M Pinned(p), R169 Fresh Scene, R169 New Sub, ...]  - row 1 again
#   lu-1, lu-2    Last Used Box  each new scene at row 0, newest first
#   lu-front      the same, read back without creating anything
#   use-1         a click switches to L One - the switch is what defers the folder's re-sort
#   lu-sub        the sub-folder made BETWEEN two uses, at the front
#   use-2         a click switches to L Two, which re-sorts on the next turn of the loop
#   after-use     the stamp's verdict: the never-used L One has to sit BELOW the sub-folder just made
#   az            Alpha Box    Charlie lands between Beta and Delta - the sort owns that folder
#   top           a top-level add still joins the END of the root list
#   shut          the collapsed folder opens, so the row just made can actually be seen
$steps = @(
	'folderadd:R169 New Sub+R169 Manual Box:sub-manual', 'delay:500',
	'sceneadd:R169 Fresh Scene+R169 Manual Box:scene-manual', 'delay:700',
	'sceneadd:R169 Late One+R169 Last Used Box:lu-1', 'delay:700',
	'sceneadd:R169 Late Two+R169 Last Used Box:lu-2', 'delay:700',
	'folderread:R169 Last Used Box:lu-front', 'delay:300',
	'scenegesture:click+L One:use-1', 'delay:800',
	'folderadd:R169 Late Sub+R169 Last Used Box:lu-sub', 'delay:500',
	'scenegesture:click+L Two:use-2', 'delay:900',
	'folderread:R169 Last Used Box:after-use', 'delay:300',
	'sceneadd:Charlie+R169 Alpha Box:az', 'delay:700',
	'sceneadd:R169 Top Three:top', 'delay:700',
	'sceneadd:R169 Into Shut+R169 Shut Box:shut', 'delay:700'
) -join ','
$stepCount = $steps.Split(',').Count

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names

$env:OBS_PREGATE_UIPROBE = $shots
$env:OBS_PREGATE_UISTEPS = $steps
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'mainprobe@3,quit@80'
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$exited = pg_wait_self_exit $proc 170
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $null = $proc.Kill() } catch { }; Start-Sleep -Seconds 2 }

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name 't95-folder-new-item-placement'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't95-folder-new-item-placement'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)

$crashes = pg_new_crashes $crashesBefore
$null = pg_check_shutdown -logText $text -crashes $crashes -exitCode $exitCode -selfExited $exited

# This case creates scenes and touches no encoder, output or service, so the counter is the docks' own - the
# idle baseline of the review profile, not a teardown claim (AGENTS 3b owns what a nonzero one would mean).
$leakLine = [regex]::Match($text, 'Number of memory leaks: (\d+)').Groups[1].Value
pg_say "  note  shutdown leak counter: '$leakLine'"

pg_check ($text -match 'pregate-ui armed') 'the probe armed (OBS_PREGATE_UIPROBE reached the process)'
pg_check ($text -notmatch 'pregate-ui MISS') 'no probe step pointed at a widget or folder this build does not have'
pg_check ($text -match "pregate-ui step: $stepCount/$stepCount") `
	"the chain reached its last step ($stepCount) - a run that stopped early scored the tree before a creation"

function Get-ProbeLine([string]$probeVerb, [string]$probeTag) {
	return [regex]::Match($text, "(?m)^.*pregate-ui ${probeVerb}: tag='$probeTag' .*$").Value
}
function Get-ProbeField([string]$line, [string]$field) {
	return [regex]::Match($line, "\b$field=(\S+)").Groups[1].Value
}
function Get-ProbeQuoted([string]$line, [string]$field) {
	return [regex]::Match($line, "\b$field='(.*?)'").Groups[1].Value
}


# --- the creations, each scored on the line that made it --------------------------------------------------
# Every row= below is the tree's own read of the container the person right-clicked, taken from the VIEW's
# model - the order painted - and never from a private model or from a log line about intent (AGENTS 9.14).
$creates = @(
	@{ verb = 'folderadd'; tag = 'sub-manual';   name = 'R169 New Sub';     parent = 'R169 Manual Box';    row = '1'; rows = '3->4' },
	@{ verb = 'sceneadd';  tag = 'scene-manual'; name = 'R169 Fresh Scene'; parent = 'R169 Manual Box';    row = '1'; rows = '4->5' },
	@{ verb = 'sceneadd';  tag = 'lu-1';         name = 'R169 Late One';    parent = 'R169 Last Used Box'; row = '0'; rows = '2->3' },
	@{ verb = 'sceneadd';  tag = 'lu-2';         name = 'R169 Late Two';    parent = 'R169 Last Used Box'; row = '0'; rows = '3->4' },
	@{ verb = 'sceneadd';  tag = 'az';           name = 'Charlie';          parent = 'R169 Alpha Box';     row = '1'; rows = '2->3'; sort = 'az' },
	@{ verb = 'sceneadd';  tag = 'shut';         name = 'R169 Into Shut';   parent = 'R169 Shut Box';      row = '0'; rows = '1->2'; expanded = 'yes' }
)
foreach ($c in $creates) {
	$line = Get-ProbeLine $c.verb $c.tag
	if ($line -eq '') {
		pg_check $false "the '$($c.tag)' creation was measured at all (no $($c.verb) line in the log)"
		continue
	}
	$gotName = Get-ProbeQuoted $line 'created'
	$gotParent = Get-ProbeQuoted $line 'parent'
	$gotPresent = Get-ProbeField $line 'present'
	$gotRow = Get-ProbeField $line 'row'
	$gotRows = [regex]::Match($line, '\brows=(\S+)').Groups[1].Value
	$gotTop = [regex]::Match($line, '\btop_rows=(\S+)').Groups[1].Value
	pg_check ($gotName -eq $c.name) "'$($c.tag)': the flow made '$($c.name)' (read '$gotName')"
	pg_check ($gotParent -eq $c.parent) `
		"'$($c.tag)': it went INSIDE '$($c.parent)' (read '$gotParent') - the other half of the ask is that it is not at the top level"
	pg_check ($gotPresent -eq 'yes') "'$($c.tag)': the row is there to be found (present=$gotPresent)"
	pg_check ($gotRow -eq $c.row) "'$($c.tag)': it sits at row $($c.row) of that folder (read row=$gotRow)"
	pg_check ($gotRows -eq $c.rows) "'$($c.tag)': the container grew by exactly one (rows=$gotRows, want $($c.rows))"
	# Not a literal count: the root grows earlier in the script (the top-level add), and a hard-coded pair
	# failed the 'shut' create on a tree that had behaved - the assertion is the relation, no growth.
	$topPair = @($gotTop -split '->')
	pg_check (($topPair.Count -eq 2) -and ($topPair[0] -eq $topPair[1])) `
		"'$($c.tag)': the top level gained nothing from a folder add (top_rows=$gotTop)"
	if ($c.ContainsKey('sort')) {
		$gotSort = Get-ProbeField $line 'sort'
		pg_check ($gotSort -eq $c.sort) "'$($c.tag)': the folder was in the order the fixture set ($($c.sort); read $gotSort)"
	}
	if ($c.ContainsKey('expanded')) {
		# The promise the collapsed folder is here for: a row created inside a folder nobody can open is a
		# press that produced nothing the person can see (AGENTS 9.14).
		$gotExpanded = Get-ProbeField $line 'expanded'
		pg_check ($gotExpanded -eq 'yes') "'$($c.tag)': the collapsed folder was opened so the new row is visible (expanded=$gotExpanded)"
	}
}

# --- newest first, read back without creating anything -----------------------------------------------------
$front = Get-ProbeLine 'folderread' 'lu-front'
if ($front -eq '') {
	pg_check $false 'the last-used folder was read after its two adds (no folderread line)'
} else {
	$frontSiblings = Get-ProbeQuoted $front 'siblings'
	pg_check ($frontSiblings -like 'R169 Late Two|R169 Late One|*') `
		"the two new scenes hold the front of a by-last-used folder, newest first (siblings='$frontSiblings')"
}

# --- the two switches the re-sort hangs on ------------------------------------------------------------------
# Not decoration: MarkSceneActive defers its folder's ApplyFolderSort onto the next turn of the loop, so
# without a real switch the read below would score an unsorted folder and pass for the wrong reason.
foreach ($u in @(@{ tag = 'use-1'; scene = 'L One' }, @{ tag = 'use-2'; scene = 'L Two' })) {
	$line = Get-ProbeLine 'scenegesture' $u.tag
	if ($line -eq '') {
		pg_check $false "the '$($u.tag)' click was measured (no scenegesture line)"
		continue
	}
	$sw = Get-ProbeField $line 'switched'
	pg_check ($sw -eq 'yes') `
		"'$($u.tag)': clicking '$($u.scene)' made it current (switched=$sw) - no switch, no re-sort, no test of the stamp"
}


# --- the stamp: a creation outranks a scene that was never used ---------------------------------------------
# The sub-folder was made BETWEEN two uses of two fixture scenes, and the second click re-sorted the folder on
# the next turn of the loop. A folder carries no recency of its own - nothing ever switches to it, so
# MarkSceneActive never writes one - which means the old shape answers 0 here and lands BELOW the used L One.
# At the moment of the insert both answers are row 0, so this read is the only one in the case that can tell
# the two apart, and it is why the creating call advances the same counter the switch does.
$afterUse = Get-ProbeLine 'folderread' 'after-use'
if ($afterUse -eq '') {
	pg_check $false 'the last-used folder was read after the second switch (no folderread line)'
} else {
	$auSiblings = Get-ProbeQuoted $afterUse 'siblings'
	$auList = @($auSiblings -split '\|')
	$subPos = $auList.IndexOf('R169 Late Sub')
	$usedPos = $auList.IndexOf('L One')
	pg_check ($subPos -ge 0) "the sub-folder survived the re-sort at all (siblings='$auSiblings')"
	pg_check ($usedPos -ge 0) "the used fixture scene is there to compare against (siblings='$auSiblings')"
	pg_check (($subPos -ge 0) -and ($usedPos -ge 0) -and ($subPos -lt $usedPos)) `
		"a creation outranks a scene that was never used: 'R169 Late Sub' at $subPos must sit above 'L One' at $usedPos (siblings='$auSiblings')"
	pg_say "  note  last-used order after two switches: $auSiblings"
}

# --- an alphabetical folder is ordered by its sort, not by the creation --------------------------------------
$azLine = Get-ProbeLine 'sceneadd' 'az'
if ($azLine -ne '') {
	$azSiblings = Get-ProbeQuoted $azLine 'siblings'
	pg_check ($azSiblings -eq 'Beta|Charlie|Delta') `
		"A to Z keeps ownership of the position - the new scene is where its NAME belongs, not at the front (siblings='$azSiblings')"
}

# --- the top level still appends (the other half of the user's call) ----------------------------------------
$topLine = Get-ProbeLine 'sceneadd' 'top'
if ($topLine -eq '') {
	pg_check $false 'the top-level add was measured (no sceneadd line for tag=top)'
} else {
	$topParent = Get-ProbeQuoted $topLine 'parent'
	$topRows = [regex]::Match($topLine, '\brows=(\S+)').Groups[1].Value
	$topRow = Get-ProbeField $topLine 'row'
	pg_check ($topParent -eq '(top level)') "a plain add still lands at the top level (parent='$topParent')"
	pg_check ($topRows -eq '6->7') "and the root grew by one (rows=$topRows)"
	pg_check ($topRow -eq '6') `
		"it joined the END of that list (row=$topRow of 7) - the front-of-list promise is a folder's own, not the tree's"
}


# --- the artifact: what the next launch reads ---------------------------------------------------------------
# The live reads above are the session; the file is the promise. scene_layout is what rebuilds the folders and
# their order next time, so a placement that lived only in memory would pass every read above and put the new
# rows somewhere else on the next open (AGENTS 9.14 - gate the artifact the consumer produces).
if (Test-Path $colPath) {
	$saved = [System.IO.File]::ReadAllText($colPath) | ConvertFrom-Json

	$savedNames = @($saved.sources | ForEach-Object { $_.name })
	$createdScenes = @('R169 Fresh Scene', 'R169 Late One', 'R169 Late Two', 'Charlie', 'R169 Top Three',
			   'R169 Into Shut')
	$missing = @($createdScenes | Where-Object { $savedNames -notcontains $_ })
	pg_check ($missing.Count -eq 0) "every created scene is in the collection file (missing=[$($missing -join ', ')])"
	pg_check (@($saved.sources).Count -eq ($allNames.Count + $createdScenes.Count)) `
		"and no scene was lost on the way (sources=$(@($saved.sources).Count), want $($allNames.Count + $createdScenes.Count))"

	$savedLayout = $saved.scene_layout
	if ($savedLayout -isnot [string]) { $savedLayout = $savedLayout | ConvertTo-Json -Compress -Depth 10 }
	$items = @($savedLayout | ConvertFrom-Json)

	$rootScenes = @($items | Where-Object { $_.type -eq 'scene' } | ForEach-Object { $_.name })
	pg_check ($rootScenes.Count -eq 3 -and $rootScenes[-1] -eq 'R169 Top Three') `
		"the file's root holds three scenes and ends with the one added there (root=[$($rootScenes -join ', ')])"

	$wantKids = @{
		'R169 Manual Box'   = @('M Pinned', 'R169 Fresh Scene', 'R169 New Sub', 'M Alpha', 'M Beta')
		'R169 Alpha Box'    = @('Beta', 'Charlie', 'Delta')
	}
	foreach ($fname in @('R169 Manual Box', 'R169 Alpha Box')) {
		$f = @($items | Where-Object { $_.type -eq 'folder' -and $_.name -eq $fname })
		if ($f.Count -ne 1) {
			pg_check $false "$fname is in the file exactly once (found $($f.Count))"
			continue
		}
		$kids = @($f[0].children | ForEach-Object { $_.name })
		$want = $wantKids[$fname]
		$drift = @(Compare-Object $want $kids -SyncWindow 0 -PassThru)
		pg_check ($drift.Count -eq 0) `
			"$fname holds its new rows in the order the tree painted them (children=[$($kids -join ', ')]; want=[$($want -join ', ')]; drift=[$($drift -join ', ')])"
	}

	$lu = @($items | Where-Object { $_.type -eq 'folder' -and $_.name -eq 'R169 Last Used Box' })
	if ($lu.Count -ne 1) {
		pg_check $false 'R169 Last Used Box is in the file exactly once'
	} else {
		$luKids = @($lu[0].children | ForEach-Object { $_.name })
		$luPos = $luKids.IndexOf('R169 Late Sub')
		$onePos = $luKids.IndexOf('L One')
		pg_check ($luKids.Count -eq 5) "R169 Last Used Box kept all five of its rows (children=[$($luKids -join ', ')])"
		pg_check (($luPos -ge 0) -and ($onePos -ge 0) -and ($luPos -lt $onePos)) `
			"the saved order still ranks the new sub-folder above the scene that was never used (sub=$luPos, 'L One'=$onePos; children=[$($luKids -join ', ')])"
		pg_say "  note  saved last-used order: $($luKids -join ' | ')"
	}
} else {
	pg_check $false "the collection file is still there to read ($colPath)"
}

pg_say "  note  grabs and log copy: $shots"
pg_verdict 't95-folder-new-item-placement'

