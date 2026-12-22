# t105 - the Rescale rows say, in the Video page's own words, when they scale nothing
# (AGENTS.md section 8, and the invariants of 9.2, 9.14, 9.16 and 9.19).
#
# What the round changed. The Video page has always answered "does this downscale anything?" by disabling its
# downscale filter and standing it on `[Resolutions match, no downscaling required]` - while the two rows on the
# Output tab that ALSO choose a size (an encoder definition's shape row, and the resolution-override row beside
# it) kept offering all eight scaler entries for a size that filters no pixel. The encoder cannot honour those
# eight: gpu_scale_type acts on a scale operation, and a rendition made at the canvas has none. Three surfaces
# therefore grew one rule instead of three notions of "matches" (9.14: one mechanism per computation):
# EncoderShapeNeedsNoDownscale (numbers) and ShapeSizeTextsMatchNoDownscale (the two combo-text surfaces, which
# the Video page now calls too) behind EncoderShapeApplyScaleAvailability, the one writer that takes a filter box
# to the Video page's sentence and back. It sits in the THREE writers that own a filter box's visible halves - the
# def row's restateShape, the override row's applyState, and a destination card's own restate_shape - so the build
# pass carries the state and not only the next edit (9.19), and the two doors of one definition (the definitions
# pane and a card's track row) cannot disagree.
#
# The card's own row is the leg this case was written WITHOUT, and the user found it at the window on 2026-12-22:
# a card whose row named the session's canvas showed the sentence under the row while its filter box still read
# "Bicubic (Sharpened scaling, 16 samples)" with all eight entries to choose from. The case reached the card only
# through EncoderShapeBuildLiveRow - the override row, which the two surfaces DO share - while the card composes
# its PLAIN shape row in OBSBasicSettings_Destinations.cpp with a restatement of its own that wrote the label and
# never the box. A green here therefore scored a widget it had never asked for (8 rule 2), which is why the legs
# below name the card's own object names and why the pair is asserted on both directions.
#
# The same builder then produced a WINDOW. Every widget EncoderShapeBuildLiveRow made was made parentless, and its
# build pass shows the box of an armed override (9.19) - while showing a child of a parentless widget shows THAT
# widget's window. An armed card row was therefore a top-level window for one frame: 496x60, no caption, no title,
# which the desktop paints as a black box named after the executable ("pops up for a split second ... completely
# black", the user's report of 2026-12-23). No verb can see it, because it is created and destroyed inside the
# dialog's constructor, before the step chain exists - so the probe grew the top-level witness (8 rule 1) and the
# section below reads it: a Window-type top-level with neither an object name nor a window title fails this case.
#
# What is deliberately NOT here: a hint beside the file output's Rescale Output row. Every advOutFF*,
# advOutRecRescale* and advOutRescale* widget on the Output tab measures HIDDEN (section 8), so a sentence there
# is a claim no one can read - 9.2's control that changes nothing. The visible Rescale row of this fork is the
# definition's, and that is what this case measures.
#
# Asserted, in order:
#   1. the probe armed, reached the LAST step of its script with no MISS (a chain that dies early scores the
#      state before the edits), and the closed session's ledger is clean - Number of memory leaks: 0 and no
#      `were remaining` line (2a step 4: those lines exist only on a real close);
#   2. the two sides of the comparison are read from the running app, plus a precondition that refuses the
#      mismatch legs on a 640x360 canvas - the one display where this fixture's "smaller" size would BE the
#      canvas and every mismatch below would pass for the wrong reason;
#   3. a definition that names no size shows the sentence on its filter box, shut to ONE entry, with the
#      definition's own scaler kept in the hidden data: disabling must never write a gpu_scale_type the
#      definition did not have, because a scaler that appears moves a rendition's identity and spends a second
#      encoder session (9.16), and turns an inherit into an override;
#   4. BOTH halves at once (9.19): the box is `:dis` and genuinely visible in an opened pane - the sentence on a
#      collapsed box is not a statement anyone can read;
#   5. a definition whose OWN size is below the canvas keeps all eight entries and shows its scaler, while its
#      armed override naming no size shows the sentence beside it - the two boxes answer for their own side of
#      the fold and neither state leaks into the other (9.13);
#   6. the override box returns to eight entries when it is given a size below the canvas, and it comes back ON
#      the filter it was hiding, not on the list's head entry;
#   7. the words are the Video page's, byte for byte, taken from the RUNDIR's en-US.ini (3 step 2's data trap),
#      and no second key for the same sentence exists in the tree;
#   8. the same pair on the destination CARD's own row, which the pane's legs cannot speak for: the card builds
#      its shape row in OBSBasicSettings_Destinations.cpp and restates it in a closure of its own, so it is shut
#      on the card whose definition names no size and open on the card whose definition is made below the canvas;
#   9. no widget of that row escaped into being a window: the probe's top-level witness armed, saw the run's
#      windows, and none of them was a Window-type top-level carrying neither an object name nor a title.

. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the probe runs in-process, so it needs the rundir binary"
	pg_verdict 't105-no-downscale-statement'
	exit $global:PGCODE
}

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t105'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

# Three definitions, each one a state the filter box can be in. Nothing is typed: the box's state is read on the
# pass that BUILDS the form, which is the half 9.19 says a connect cannot cover, so the fixture writes the shapes
# into encoders.json and the picks below measure the restatements.
$poolJson = @'
{
  "version": 1,
  "defs": [
    { "id": "def-canvas", "label": "nvenc at the session size", "kind": "video", "type": "obs_nvenc_h264_tex",
      "origin": "user", "canvas_index": 0,
      "settings": { "bitrate": 4500, "rate_control": "CBR" }, "gpu_scale_type": "OBS_SCALE_LANCZOS" },
    { "id": "def-small-override-none", "label": "nvenc 640x360, override naming nothing", "kind": "video",
      "type": "obs_nvenc_h264_tex", "origin": "user", "canvas_index": 0, "width": 640, "height": 360,
      "live_shape_override": true,
      "settings": { "bitrate": 3000, "rate_control": "CBR" }, "gpu_scale_type": "OBS_SCALE_LANCZOS" },
    { "id": "def-small-override-small", "label": "nvenc 640x360, override 640x360", "kind": "video",
      "type": "obs_nvenc_h264_tex", "origin": "user", "canvas_index": 0, "width": 640, "height": 360,
      "live_shape_override": true, "live_shape_width": 640, "live_shape_height": 360,
      "settings": { "bitrate": 3200, "rate_control": "CBR" }, "gpu_scale_type": "OBS_SCALE_LANCZOS" }
  ]
}
'@

$profile = 'pregate-t105-nodownscale'
[void](pg_install_profile -Name $profile -Destinations 2)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), $poolJson)
# The two cards of the installed profile each name one of the states, so the CARD row is measured on the pass that
# builds it (9.19) and not only after an edit: a names the definition that carries no size (the shut box), b the
# one made below the canvas (the open one). Both cards are plain rtmp_custom endpoints, so no provider is asked
# and the row's own boxes are the authoring route (pg_install_profile's service files).
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'),
	"{`"version`":1,`"video`":[`"def-canvas`"],`"audio`":[]}")
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_b.json'),
	"{`"version`":1,`"video`":[`"def-small-override-none`"],`"audio`":[]}")
# ONE comma-separated string (8 rule 8): an array handed to $env: joins with SPACES, the probe then arms a single
# step holding the whole script, and every reading below would report the state before the edits.
$steps = @(
	'page:output', 'tab:0',
	'click:encoderDefsToggle', 'delay:700',
	# The Video page first: the surface this round's rule came from, and the base/output pair the comparison is
	# measured against. Both come from the build defaults, which since 2026-12-22 put the output AT the canvas -
	# so the page's own box must be standing on the sentence here, which is the shared helper answering on the
	# surface that invented it.
	'page:video', 'delay:700', 'combo:baseResolution', 'combo:outputResolution', 'combo:downscaleFilter',
	'page:output', 'tab:0', 'delay:700',
	# 1. names no size -> the sentence, one entry, the definition's own scaler hidden behind it.
	'pick:encoderDefsList:0', 'delay:900', 'find:encoderDefScale', 'combo:encoderDefScale',
	# 2. own size below the canvas -> eight entries; its override armed and naming nothing -> the sentence.
	# The find: after this pick is the enabled half of the pair below: the dump line for the same box while the
	# definition downscales, which is what tells a shut box from an open one (section 8 rule 2).
	'pick:encoderDefsList:1', 'delay:900', 'combo:encoderDefScale', 'find:encoderDefScale',
	'combo:encoderDefLiveScale', 'find:encoderDefLiveScale',
	# 3. the override given a size below the canvas -> eight entries again, on the filter it was hiding.
	'pick:encoderDefsList:2', 'delay:900', 'combo:encoderDefLiveScale', 'combo:encoderDefScale',
	# 4. the destination card's OWN row - the third writer, and the surface the report of 2026-12-22 named.
	# The Tracks section registers opensWithCard, so the expander click is the one step that puts the box on
	# screen, and the find: after each combo: is the enabled half of the pair (8 rule 2: count=1 beside the
	# sentence does not say the person cannot open the box, and HIDDEN would say nobody can read it).
	'click:destinationExpander#0', 'click:destinationExpander#1', 'delay:900',
	'combo:destTrackDetail_a_v0Scale', 'find:destTrackDetail_a_v0Scale',
	'combo:destTrackDetail_b_v0Scale', 'find:destTrackDetail_b_v0Scale',
	'grab:no-downscale',
	# Apply, then Cancel, then the app closes itself. Both verbs are load-bearing, not tidiness. Apply is what
	# makes the file check below mean something. Cancel is what lets the run END: a Settings dialog left open
	# refuses the main window's close (section 9.10 - OBSBasic::closeEvent returns while insideEventLoop), the
	# quit verb prints ==== Shutting down ====, and the process then sits there until the harness kills it - so
	# obs_shutdown() never completes and the two lines this case reads at the end, Number of memory leaks and
	# the absence of `were remaining`, are never written at all. Measured on this case's first two runs: 27/27
	# steps green, a shutdown header with nothing after it, and a leak assertion on an empty string. Cancel is
	# safe here precisely BECAUSE Apply ran: with nothing staged it closes without the Confirm Changes box.
	'apply', 'delay:700', 'close'
) -join ','

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names

$env:OBS_PREGATE_UIPROBE = $shots
$env:OBS_PREGATE_UISTEPS = $steps

$chainMs = 0
$stepCount = ($steps -split ',').Count
foreach ($one in ($steps -split ',')) {
	if ($one -match '^delay:(\d+)$') { $chainMs += [Math]::Max(700, [int]$Matches[1]) }
	elseif ($one -match '^(page|tab):') { $chainMs += 1200 }
	else { $chainMs += 900 }
}
$quitAt = [Math]::Ceiling((3000 + $chainMs + 25000) / 1000.0)
pg_say "  note  chain: $stepCount steps, modelled $chainMs ms, quit scheduled at $quitAt s"

$proc = pg_start_obs -Profile $profile -Collection $profile -Actions ('settings@3,quit@' + $quitAt)
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$exited = pg_wait_self_exit $proc 150
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name 't105-no-downscale'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't105-no-downscale-statement'
	exit $global:PGCODE
}
# Read the SAVED copy, not the live file: libobs keeps ten logs and rotates, and pg_save_log returns nothing -
# asserting against its return value is a green built on an empty array (measured on the first run of this
# case, which reported 21 failures over a session whose own log had run all 26 steps).
$lines = @()
$kept = Join-Path $PG.Work ($log.Name + '.t105-no-downscale.log')
if (Test-Path $kept) {
	$lines = @([System.IO.File]::ReadAllLines($kept))
} else {
	$lines = @([System.IO.File]::ReadAllLines($log.FullName))
}

function Get-ComboLine([string]$name, [int]$nth) {
	$m = @($script:lines | Where-Object { $_ -match "combo: '$name' \(read\)" })
	if ($m.Count -lt $nth) { return '' }
	return $m[$nth - 1]
}
function Get-Quoted([string]$line, [string]$key) {
	if ($line -match "$key='([^']*)'") { return $Matches[1] }
	return ''
}
function Get-Count([string]$line) {
	if ($line -match 'count=(\d+)') { return [int]$Matches[1] }
	return -1
}
# --- 1. the run happened at all -------------------------------------------------------------
$armed = @($lines | Where-Object { $_ -match 'pregate-ui armed' }).Count
pg_check ($armed -gt 0) 'the probe armed'
$lastStep = ''
foreach ($l in $lines) { if ($l -match 'pregate-ui step: (\d+)/(\d+)') { $lastStep = $Matches[1] + '/' + $Matches[2] } }
pg_check ($lastStep -eq "$stepCount/$stepCount") "the step chain reached its last step (got $lastStep of $stepCount)"
$misses = @($lines | Where-Object { $_ -match 'pregate-ui MISS' }).Count
pg_check ($misses -eq 0) "no step asked for a widget that is not there ($misses MISS)"

$crashes = @(pg_crash_names | Where-Object { $crashesBefore -notcontains $_ })
pg_check ($crashes.Count -eq 0) "no crash report written ($($crashes -join ', '))"
$leakLine = ''
foreach ($l in $lines) { if ($l -match 'Number of memory leaks:\s*(\d+)') { $leakLine = $Matches[1] } }
pg_check ($leakLine -eq '0') "the closed session leaked nothing (Number of memory leaks: $leakLine)"
$remaining = @($lines | Where-Object { $_ -match 'were remaining' }).Count
pg_check ($remaining -eq 0) "no libobs object outlived shutdown ($remaining 'were remaining' lines)"

# --- the two sides of the comparison, read from the app -------------------------------------
$baseLine = Get-ComboLine 'baseResolution' 1
$outLine = Get-ComboLine 'outputResolution' 1
$baseText = Get-Quoted $baseLine 'text'
$outText = Get-Quoted $outLine 'text'
pg_say "  note  canvas=$baseText output=$outText"
pg_check ($baseText -match '^\d+x\d+$') "the canvas size was read from the running app ($baseText)"
# The one machine on which this fixture cannot tell a match from a mismatch: refuse it out loud rather than
# report green legs about a 640x360 canvas (9.14: a gate that cannot fail says nothing).
pg_check ($baseText -ne '640x360') "the canvas is not the fixture's own small size ($baseText)"

# --- the sentence, taken from the file the build actually reads ------------------------------
$localeKey = 'Basic.Settings.Video.DownscaleFilter.Unavailable'
$iniPath = Join-Path $PG.Root 'build_x64\rundir\RelWithDebInfo\data\obs-studio\locale\en-US.ini'
if (-not (Test-Path $iniPath)) {
	$iniPath = Get-ChildItem (Join-Path $PG.Root 'build_x64\rundir') -Recurse -Filter 'en-US.ini' |
		Select-Object -First 1 -ExpandProperty FullName
}
$wanted = ''
foreach ($l in @(Get-Content $iniPath)) { if ($l -match '^Basic\.Settings\.Video\.DownscaleFilter\.Unavailable="?([^"]*)"?$') { $wanted = $Matches[1] } }
pg_say "  note  locale: $wanted"
pg_check ($wanted.Length -gt 0) "the rundir's own locale carries $localeKey"

# --- 3/4. a definition made at the session size ---------------------------------------------
# The picks below are by position, so the case first proves each position holds the definition it thinks it is:
# the load pass seeds a card's own definition (9.13), and a row list that grew behind the fixture's three would
# otherwise have every leg below measure a different widget than its name claims.
$pickLines = @($lines | Where-Object { $_ -match "pick: 'encoderDefsList' row" })
pg_check ($pickLines.Count -ge 3) "the three definitions were picked ($($pickLines.Count) pick lines)"
$wantRows = @('nvenc at the session size', 'nvenc 640x360, override naming nothing', 'nvenc 640x360, override 640x360')
for ($i = 0; $i -lt 3; $i++) {
	if ($i -lt $pickLines.Count) {
		$seen = $pickLines[$i]
		$needle = [regex]::Escape($wantRows[$i])
		pg_check ($seen -match $needle) "row $i is the fixture's '$($wantRows[$i])'"
	} else {
		pg_check ($false) "row $i was never picked"
	}
}

$eqLine = Get-ComboLine 'encoderDefScale' 1
$eqText = Get-Quoted $eqLine 'text'
$eqData = Get-Quoted $eqLine 'data'
$eqCount = Get-Count $eqLine
pg_check ($eqText -eq $wanted) "a def made at the canvas states the Video page's sentence (got $eqText)"
pg_check ($eqCount -eq 1) "and offers nothing else to pick (count=$eqCount)"
pg_check ($eqData -eq 'OBS_SCALE_LANCZOS') "while the definition's own scaler stays hidden behind it, unwritten (data=$eqData)"
$defScaleFinds = @($lines | Where-Object { $_ -match 'GEOM encoderDefScale \|' })
$eqFind = if ($defScaleFinds.Count -ge 1) { $defScaleFinds[0] } else { '' }
# Both halves of the state at once (9.19), and the line has to EXIST first: an empty string satisfies
# -notmatch 'HIDDEN' as happily as a widget that is truly on screen, which is how the first run of this case
# called a missing probe run "the pane was open" (8 rule 2 - a green over a channel that never answered).
pg_check ($eqFind -ne '') 'the dump carried the filter box itself'
# The shut state is read from the probe's own DISABLED mark - the GEOM line's enabled channel (section 8 rule 1:
# a verb or field a gate needs is added to the probe, never inferred from what the box happens to display).
pg_check ($eqFind -match 'DISABLED') 'the box is shut by the rule, not merely empty'
pg_check ($eqFind -notmatch 'HIDDEN') 'and the pane was open, so that is a visible statement'

# --- 5. own size below the canvas: its own box stays open, the override's does not ----------
$ownLine = Get-ComboLine 'encoderDefScale' 2
$ownText = Get-Quoted $ownLine 'text'
$ownCount = Get-Count $ownLine
pg_check ($ownCount -ge 8) "a def below the canvas still gets its filters (count=$ownCount)"
pg_check ($ownText -ne $wanted -and $ownText.Length -gt 0) "and shows its own scaler, not the sentence (got $ownText)"
$ovLine = Get-ComboLine 'encoderDefLiveScale' 1
$ovText = Get-Quoted $ovLine 'text'
$ovData = Get-Quoted $ovLine 'data'
$ovCount = Get-Count $ovLine
pg_check ($ovText -eq $wanted) "while its armed override, naming no size, states the sentence (got $ovText)"
pg_check ($ovCount -eq 1) "and is shut to one entry (count=$ovCount)"
pg_check ($ovData -eq 'OBS_SCALE_LANCZOS') "with the definition's scaler preserved behind it (data=$ovData)"
$ovFind = ''
foreach ($l in $lines) { if ($l -match 'GEOM encoderDefLiveScale \|') { $ovFind = $l } }
pg_check ($ovFind -ne '' -and $ovFind -match 'DISABLED') 'the override box is shut too'

# --- 6/7. the state comes back, and nothing else grew a copy of the sentence ----------------
$backLine = Get-ComboLine 'encoderDefLiveScale' 2
$backText = Get-Quoted $backLine 'text'
$backData = Get-Quoted $backLine 'data'
$backCount = Get-Count $backLine
pg_check ($backCount -ge 8) "an override below the canvas reopens its filter list (count=$backCount)"
pg_check ($backData -eq 'OBS_SCALE_LANCZOS' -and $backText -ne $wanted) "and it returns on the filter it was hiding, not on the list's head (data=$backData)"
$stillLine = Get-ComboLine 'encoderDefScale' 3
$stillCount = Get-Count $stillLine
pg_check ($stillCount -ge 8) "the def's own box never answered for its override's state (count=$stillCount)"
$openFind = if ($defScaleFinds.Count -ge 2) { $defScaleFinds[1] } else { '' }
pg_check ($openFind -ne '' -and $openFind -notmatch 'DISABLED') 'and the box of a def that DOES downscale is open to the keyboard'

# --- 8. the card's own row: the same state, written by the card's own closure ----------------
# The four legs above read encoderDefScale, a widget of the definitions pane. This is the box of a destination
# card's shape row - a different widget, built and restated in OBSBasicSettings_Destinations.cpp - and it is the
# one the user's report of 2026-12-22 was about: the sentence stood under it while it offered eight filters. The
# pane's green said nothing about it, which is the hole in the case, not in the reading (8 rule 2).
$cardShut = Get-ComboLine 'destTrackDetail_a_v0Scale' 1
$cardShutText = Get-Quoted $cardShut 'text'
$cardShutData = Get-Quoted $cardShut 'data'
$cardShutCount = Get-Count $cardShut
pg_check ($cardShutText -eq $wanted) "a card whose row names the canvas states the sentence on its own box (got '$cardShutText')"
pg_check ($cardShutCount -eq 1) "and shuts to one entry (count=$cardShutCount)"
pg_check ($cardShutData -eq 'OBS_SCALE_LANCZOS') "with the definition's scaler kept behind it (data=$cardShutData)"
$cardShutFind = ''
foreach ($l in $lines) { if ($l -match 'GEOM destTrackDetail_a_v0Scale \|') { $cardShutFind = $l } }
pg_check ($cardShutFind -ne '' -and $cardShutFind -match 'DISABLED') "the card's box is shut to the keyboard too (got '$cardShutFind')"
pg_check ($cardShutFind -notmatch 'HIDDEN') 'and it is a box the person can see, not one behind a collapsed section'

$cardOpen = Get-ComboLine 'destTrackDetail_b_v0Scale' 1
$cardOpenText = Get-Quoted $cardOpen 'text'
$cardOpenCount = Get-Count $cardOpen
pg_check ($cardOpenCount -ge 8) "a card row made below the canvas keeps its full filter list (count=$cardOpenCount)"
pg_check ($cardOpenText -ne '' -and $cardOpenText -ne $wanted) "and shows its scaler rather than the sentence (got '$cardOpenText')"
$cardOpenFind = ''
foreach ($l in $lines) { if ($l -match 'GEOM destTrackDetail_b_v0Scale \|') { $cardOpenFind = $l } }
pg_check ($cardOpenFind -ne '' -and $cardOpenFind -notmatch 'DISABLED') "and the box of a card that DOES downscale is open to the keyboard (got '$cardOpenFind')"

# --- 9. no widget escaped into being a window of its own -------------------------------------
# The row whose boxes the legs above measure also owned a window it must never show: the live-override builder
# made every widget it built PARENTLESS, and its build pass shows the box of an armed override (9.19) - while
# showing a child of a parentless widget shows that widget's own window. The row was therefore a top-level window
# for one frame (496x60, no caption, no title, so Windows paints the executable's name) before the caller placed
# it in a layout and reparented it. It reached a person's desktop on 2026-12-23, and no verb in this probe could
# have seen it: it exists only inside the dialog's constructor, before the step chain is armed. The witness is the
# probe's top-level channel (8 rule 1), read on the very run that measures that row.
#
# Both lines are asserted, not one: the armed line is what stops a green over a binary that predates the witness
# (the t44 pattern of 9.10), and a census of zero lines would otherwise satisfy the stray check for free.
$tlArmed = @($lines | Where-Object { $_ -match 'pregate-ui toplevel: armed' }).Count
pg_check ($tlArmed -ge 1) "the top-level witness armed with the run ($tlArmed armed lines)"
$toplevel = @($lines | Where-Object { $_ -match 'pregate-ui toplevel: SHOW' })
pg_check ($toplevel.Count -ge 1) "and it saw the windows the run showed ($($toplevel.Count) SHOW lines)"
# The fingerprint of the defect: a plain Window-type top-level that names itself nowhere. Qt's own popups are
# type=0xb and tooltips 0xd, so the menus and completion lists this run opens are not strays by construction, and
# every window OBS shows on purpose carries a title or an object name.
$escaped = @($toplevel | Where-Object { $_ -match 'type=0x1\b' -and $_ -match "obj='' " -and $_ -match "title='' " })
foreach ($e in $escaped) { pg_say "  stray  $e" }
pg_check ($escaped.Count -eq 0) "no nameless, titleless Window-type top-level appeared ($($escaped.Count) strays)"
$tlClasses = @($toplevel | ForEach-Object { if ($_ -match "class='([^']*)'") { $Matches[1] } } | Sort-Object -Unique)
pg_say "  note  top-level classes shown: $($tlClasses -join ', ')"

# --- the write: a derived state must not reach the file the consumer reads ------------------
# Apply ran as the chain's last step, so what encoders.json holds now is what this dialog's Apply produced.
# The three definitions came in with a scaler each and two of them with sizes; none of that may have moved
# because a filter box happened to be standing on a sentence (9.16: a gpu_scale_type that appears or changes
# moves a rendition's identity and spends a second encoder session; 9.14: the gate is the artifact).
$poolPath = Join-Path $dir 'encoders.json'
pg_check (Test-Path $poolPath) "the pool file is where the fixture put it ($poolPath)"
if (Test-Path $poolPath) {
	$pool = [System.IO.File]::ReadAllText($poolPath) | ConvertFrom-Json
	$byId = @{}
	foreach ($d in $pool.defs) { $byId[$d.id] = $d }
	foreach ($idToCheck in @('def-canvas', 'def-small-override-none', 'def-small-override-small')) {
		$got = $byId[$idToCheck]
		$keptScale = ($null -ne $got) -and ("$($got.gpu_scale_type)" -eq 'OBS_SCALE_LANCZOS')
		pg_check ($keptScale) "$idToCheck still names the scaler it was written with (got $($got.gpu_scale_type))"
	}
	$canvasDef = $byId['def-canvas']
	$gainedSize = ($null -ne $canvasDef) -and ($canvasDef.PSObject.Properties.Name -contains 'width')
	pg_check (-not $gainedSize) 'the def made at the canvas gained no size from a shut filter box'
	$overrideNone = $byId['def-small-override-none']
	$gainedLive = ($null -ne $overrideNone) -and ($overrideNone.PSObject.Properties.Name -contains 'live_shape_width')
	pg_check (-not $gainedLive) 'and the override that names no size stayed nameless in the file'
}

$users = @(git --no-pager grep -l $localeKey -- frontend | ForEach-Object { ($_ -split ':')[-1] })
pg_check ($users.Count -ge 1) "the frontend still asks the one key ($($users -join ', '))"
$strays = @(git --no-pager grep -rn -i -E 'no downscal|resolutions match' -- frontend/settings frontend/data |
	Where-Object { $_ -notmatch 'DownscaleFilter\.Unavailable' }).Count
pg_check ($strays -eq 0) "and no second key or hand-typed copy of the sentence was added ($strays strays)"

pg_verdict 't105-no-downscale-statement'
exit $global:PGCODE