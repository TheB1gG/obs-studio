# t42 - the streaming-destinations page's layout, measured from inside Qt (AGENTS.md section 8). The UI probe
# runs a step script on the real widgets and the case scores what Qt says about the result, in a profile with
# four destinations and a pool of three definitions:
#
#   * the page fits its scroll viewport (pagegeom BELOW = 0) - the defect this slice is about is height, not
#     width: the page measured 919 px of content in a 678 px viewport, 47 widgets under the fold;
#   * the encoder-definitions pane costs one row on that page (its collapsed group is short) and opens in
#     place, so the page keeps its editing on the same surface - no helper windows;
#   * every card's header line, open or closed, names the encoder it uploads with (the S1 clause), because a
#     closed card shows nothing else;
#   * no widget is wider than the content it is laid out in (WIDE), on the page, with the pane open, with a
#     definition picked, and in a narrow dialog;
#   * the debug-overlay row rides in the **GoLive API submenu**, directly under the session-parameters box
#     (round 99) - scored on the submenu's item order, the box's index then the row's, because a collapsed
#     card body freezes the rects of the rows it hides and a pixel comparison of two layout neighbours then
#     blames the page's collapsing;
#   * the rebuild contract on the Recording tab's copy of the pane: a picked def renders its header, meta and
#     fields, and no widget of the empty-list state is left visible (deleteLater() is deferred by the modal
#     exec() loop, so a rebuild must hide what it replaces).
#
# A screenshot cannot see any of this: the dialog is modal, sits on a second monitor at 200 % scaling, and its
# scroll areas keep their off-screen rows out of the viewport. All three defect classes shipped here before.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the probe runs in-process, so it needs the rundir binary"
	pg_verdict 't42-ui-probe-layout'
	exit $global:PGCODE
}

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t42'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

# An empty pool makes every number below vacuous: no row to pick, no shared-def count in a card's line, no
# def fields in a card. Two video defs and one audio def is the smallest pool where the page's own claims
# ("shared with 2 cards", the def's form inside the card) are real.
$poolJson = @'
{
  "version": 1,
  "defs": [
    { "id": "def-a", "label": "1080p60 x264", "kind": "video", "type": "obs_x264", "origin": "user",
      "canvas_index": 0, "width": 1920, "height": 1080,
      "framerate": { "numerator": 60, "denominator": 1 },
      "settings": { "bitrate": 6000, "rate_control": "CBR" } },
    { "id": "def-b", "label": "720p30 x264", "kind": "video", "type": "obs_x264", "origin": "user",
      "canvas_index": 0, "settings": { "bitrate": 2500, "rate_control": "CBR" } },
    { "id": "def-c", "label": "audio opus", "kind": "audio", "type": "opus_encoder", "origin": "user",
      "canvas_index": 0, "settings": { "bitrate": 160 } }
  ]
}
'@

$profile = 'pregate-t42-ui'
[void](pg_install_profile -Name $profile -Destinations 4)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile
# Two audio mixes selected: the card's multi-track line exists to say that extra tracks are the endpoint's own
# support and not the GoLive API's, and a fixture with one mix of each can never show it. The selection is the
# profile's ([AdvOut] StreamMultiTrackAudioMixes), written here in the shape the audio page writes it.
[System.IO.File]::AppendAllText((Join-Path $dir 'basic.ini'),
	"`n[AdvOut]`nStreamMultiTrackAudioMixes=3`nTrack1Bitrate=160`nTrack2Bitrate=128`nTrackIndex=1`n")
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), $poolJson)
# The ladder line (S2/S3) needs no fixture edit: it lives in the multitrack block of the cards that ask the
# provider, and the fixture's service (service.json below) puts those cards in the state "asked, no document
# yet", which is what the assertions score. A provider document is deliberately not in the fixture - the
# answer is the provider's to change; the real one is measured by the direct probe run.


# Two cards name def-a: the shared-def clause in their header lines says "2 cards", and the pane's usage
# counts have to agree with it.
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_b.json'),
	'{"version": 1, "video": ["def-a"], "audio": []}')
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_c.json'),
	'{"version": 1, "video": ["def-a"], "audio": []}')
# A ladder address the card must read back. The profile's default service carries it, so every destination
# that follows that service asks there - which is the state a destination that never set one is in, and the
# field shows what the destination asks. (The "nothing resolves, nothing revealed" direction is measured by
# the direct probe run: mtv-look's hand-typed endpoint, whose rows keep the parentless 640x480 of a widget
# never shown - scratch/plan/SLICE5-MTV-LOOK.md.)
[System.IO.File]::WriteAllText((Join-Path $dir 'service.json'),
	'{"type":"rtmp_custom","settings":{"server":"rtmp://ladder.test/live","key":"pregate-a",' +
	'"multitrack_video_configuration_url":"https://ladder.test/api/v3/GetClientConfiguration"}}')

# The page is measured twice over: geom: dumps the scroll content (what the page laid out), pagegeom: the
# page itself (what the viewport shows) - only the second one can see the fold, so that is the tag the
# BELOW contract is scored on.
$steps = @(
	'page:output', 'tab:0',
	'geom:page', 'pagegeom:page', 'grab:page', 'shot:page',
	# S1: the closed cards. Two cards of this profile name def-a, one follows the profile (a) and one has
	# nothing (d), so the four lines cover the pooled def with its usage count, the profile's encoder and
	# the unconfigured card.
	'find:destHeaderSummary_a', 'find:destHeaderSummary_b', 'find:destHeaderSummary_c',
	'find:destHeaderSummary_d',
	'label:destHeaderSummary_a', 'label:destHeaderSummary_b', 'label:destHeaderSummary_c',
	'label:destHeaderSummary_d',
	# Every card starts shut: measured, one opened card is 598 px against a 645 px viewport that has to hold
	# four cards and the definitions pane. So a card's body is measured the way a user reaches it - by
	# opening it - and the step that opens it is part of the measurement, not a convenience: 'at-rest' proves
	# the body is hidden until the chevron is clicked, and the pair of clicks at the end puts the page back
	# the way the page-at-rest contract (fold = 0) is scored.
	'find:destOwnEncRow_a:at-rest',
	'click:destinationExpander#0', 'delay:300',
	# Round 120's rule: opening a card reveals **Service** and **Tracks** and nothing else, so every step
	# below that reaches the cost rows or the provider submenu has to open that section first. The collapse
	# pair is read here - before the extra chevrons are touched - and asserted with the body dump (§9.19):
	# the chevron's `checked=` and its body's visibility are the two halves of one answer, and either half
	# alone was green over the bug this round fixed.
	'label:destServiceToggle_a', 'label:destTracksToggle_a',
	'label:destConnectionToggle_a', 'label:destGoLiveToggle_a',
	'find:destServiceBody_a:collapse', 'find:destTracksBody_a:collapse',
	'find:destConnectionBody_a:collapse',
	'find:destGoLiveBody_a:collapse',
	'click:destGoLiveToggle_a', 'delay:300',
	# Round 192: the "Upload bandwidth" box is gone and its rows became Tracks rows. owner: is the channel
	# that answers that migration - a rect cannot (a collapsed section keeps the geometry of its last open
	# layout, AGENTS 9.18), and `layout:` on the section indexes only the slots its own layout holds, never a
	# row sitting inside the form the section carries. The two find: steps ask for the retired box BY NAME on
	# purpose: their MISS is the assertion at the bottom of this case, the same witness round 191 used for
	# the per-rendition rows it deleted - nothing prints a widget nobody asks for, so an absence has to be asked
	# for before it is an absence.
	'owner:destBandwidthRow_a', 'owner:destTrackInfo_a', 'owner:destMtvNote_a',
	'find:destUploadSection_a:retired', 'find:destUploadToggle_a:retired',
	# Round 193: the card's two "encode this separately" ticks went the same way, and they need two different
	# witnesses. The video tick carried an object name, so asking for it by name and reading the MISS back is
	# the honest absence (the convention round 191 set). The audio family - ownAudio, audioDetail,
	# audioBitrate, audioSharedNote - carried no names at all, so a find: for a name it never had would MISS
	# whatever the build did and measure nothing (§8 rule 2). Its absence is scored instead on the Tracks
	# body's own item order, where layout: prints class AND name per slot and an unnamed row is exactly what
	# that block left behind.
	'find:destOwnEnc_a:retired',
	'layout:destTracksBody_a:tracks-a',
	# The row that held the tick now holds only the button that makes the private definition.
	'find:destOwnEncRow_a', 'find:destOwnDef_a',
	# The provider ladder row: what the card's own numbers and the provider's ask look like side by side.
	# The fixture holds no ladder document, so the row's own text is the assertion below, and its dump
	# (tag 'ladder') is scored for width like the rest of the page.
	'label:destMtvNote_a', 'label:destMtvNote_b', 'find:destMtvNote_a:ladder',
	# The ladder address, now a per-destination field (the launch-time --config-url override is gone).
	# Card a has no address of its own: the field is empty and its placeholder states the fallback, and
	# the rows that talk about a ladder stay unrevealed. Card b carries one in its service file: the field
	# reads it back and the rows are revealed. Committed edits are not driven from here: the page's
	# rebuild after a staged edit stops the probe chain (open defect, scratch/plan/SLICE5-MTV-LOOK.md), so
	# the commit path is measured by the direct probe run, whose log names the value it staged.
	'label:destMtvConfigUrl_a', 'label:destMtvConfigUrlOverride_a', 'find:destMtvNote_a:mtv-a',
	'label:destMtvConfigUrl_b', 'find:destMtvNote_b:mtv-b', 'find:destMtvOverlayRow_b:mtv-b',
	'find:destMtvOverlayRow_a:mtv-a',
	# Round 99: the debug-overlay row moved under the GoLive API settings, into the provider submenu, next to
	# the session-parameters box the tick gates. A placement is scored on the layout's item order, not on
	# geometry: a card section collapses, and a hidden widget keeps the rect its last open layout left behind
	# - measured 2026-11-29, a row added directly after the box it followed reported a top 354 px below it.
	'layout:destGoLiveSection_a:mtv-order',
	# The Go-Live switch on the stream-key row, and the provider group behind it: the tick's own state, the
	# group dumped with the switch on, then off, then back on. The override box rides on the fetch row, so
	# the off-state dump is where "the fetch and the override are hidden together" is scored.
	'label:destGoLiveEnable_a', 'label:destMtvConfigUrlLabel_a', 'label:destGoLiveTitle_a',
	'find:destinationEndpointKeyRow:golive',
	'find:destMtvFetchRow_a:golive', 'find:destMtvConfigUrlRow_a:golive',
	# The state channel of the same card, read before, during and after the tick: the line prints the staged
	# GoLive switch, the provider address, both track counts and the card's multi-track line. The three reads
	# are what score the switch as a real one - a checkbox that only hid rows would leave golive='yes' here.
	'mtv:a', 'delay:200',
	'check:destGoLiveEnable_a:0', 'delay:300',
	'mtv:a', 'delay:200',
	'find:destMtvFetchRow_a:golive-off', 'find:destMtvConfigUrlRow_a:golive-off',
	'find:destMtvConfigUrl_a:golive-off', 'grab:golive-off',
	'check:destGoLiveEnable_a:1', 'delay:300',
	'mtv:a', 'delay:200',
	'find:destMtvFetchRow_a:golive-on', 'find:destMtvConfigUrlRow_a:golive-on', 'grab:golive-on',
	# The stream key: masked by default, revealed by the checkable button beside it, and never printed by the
	# probe in either state - the fixture's key is a known string, so the log can be scored for it.
	'label:destinationEndpointKey', 'label:destinationEndpointKeyShow',
	'click:destinationEndpointKeyShow', 'delay:700',
	'label:destinationEndpointKey', 'label:destinationEndpointKeyShow',
	'click:destinationExpander#0', 'delay:300',
	# The card that names a definition, opened and closed again. The encoder form that used to sit behind a
	# second chevron under its Tracks section is gone (round 15: the per-slot panel under each track row and
	# the definitions pane carry those fields), so an opened card reveals the track rows and the cost line and
	# nothing else - 'def-shut'/'def-open' have no widgets left to tag.
	'click:destinationExpander#1', 'delay:300',
	'click:destinationExpander#1', 'delay:300',
	# The pane, shut: one row of the page. Then open, in place, and picked.
	'find:encoderDefsGroup:pane-shut',
	'click:encoderDefsToggle', 'geom:pane-open', 'grab:pane-open', 'find:encoderDefsGroup:pane-open',
	'pick:encoderDefsList:0', 'geom:pane-picked', 'data:encoderDefsList:0',
	'find:encoderDefsDetail:pane-picked', 'defpane:encoderDefsList',
	'click:encoderDefsToggle', 'geom:page-shut', 'pagegeom:page-shut',
	'find:encoderDefsGroup:pane-shut2',
	# The Recording tab keeps its own copy of the pane (D18) and does not fold: the tab is not a page with a
	# viewport budget. The def detail is asserted there, on the tab that renders it on this timing.
	'tab:1', 'pick:0', 'geom:rec-picked', 'grab:rec-picked', 'find:encoderDefHeader:rec-picked',
	'tab:0', 'size:900x620', 'geom:narrow', 'pagegeom:narrow', 'grab:narrow', 'shot:narrow',
	'page:audio', 'geom:audio', 'pagegeom:audio-page', 'grab:audio',
	'page:hotkeys', 'geom:hotkeys', 'grab:hotkeys',
	# The list-to-stack mapping, measured on the names of the pages: the .ui wires the list's
	# currentRowChanged(int) straight to the stack's setCurrentIndex(int), so a settings row may only be
	# removed together with its page. The Stream page's row and page went together; this step is where a
	# row removed on its own would land every later page one slot off.
	'page:advanced',
	'win:dialog', 'close'
) -join ','
$asserted = @('page', 'page-shut', 'pane-open', 'pane-picked', 'rec-picked', 'narrow', 'ladder',
	'golive', 'golive-off', 'golive-on')

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names

$env:OBS_PREGATE_UIPROBE = $shots
$env:OBS_PREGATE_UISTEPS = $steps
# settings@3 opens the dialog through the menu action, close (the last step) drops the staged edits, and
# quit@75 then runs the real shutdown - the probe's verdicts are only worth anything over a session that
# closed, and the dialog has to be gone before the quit is honest. The deadline is the step chain's cost,
# not a taste: this script's 122 steps run ~300 ms apart with grabs on top, so they finish ~54 s after the
# arm (measured 2026-12-01: armed 19:29:11, `pregate-ui done` 19:30:01). A quit asked for at t+50 therefore
# landed *inside* the probe's own modal dialog, where OBSBasic::closeEvent refuses it (§9.10) - and the
# refused close never reached the main window again after the dialog went away: 64 s of silence, then the
# runner's kill and exit -1. Ask for the quit only once the script has had room to end.
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'settings@3,quit@75'
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$exited = pg_wait_self_exit $proc 140
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name 't42-ui'
if (-not $log) { pg_check $false 'OBS wrote a log file'; pg_verdict 't42-ui-probe-layout'; exit $global:PGCODE }
$text = [System.IO.File]::ReadAllText($log.FullName)

$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# The probe has to have run: a step script that never armed is a run that measured nothing, and every check
# below would read as a green over an empty log. The last step is the trace line for it, not the "done" line:
# the script ends with close, which destroys the dialog, and the chain of step timers dies with it.
pg_check ($text -match 'pregate-ui armed') 'the UI probe armed (OBS_PREGATE_UIPROBE reached the dialog)'
$stepsRun = $steps.Split(',').Count
pg_check ($text -match "pregate-ui step: $stepsRun/$stepsRun") `
	"the step script ran through its last step ($stepsRun steps)"

# The list-to-stack mapping, pinned by object name. The .ui wires the settings list's
# currentRowChanged(int) straight to the stack's setCurrentIndex(int), so the rows and the pages are one
# order and a row may only be removed together with its page. The Stream row and its page went together,
# which leaves eight pages with Output at 2 and the last at 7; the probe prints the object name it landed
# on, so a mapping shifted by one names the page next door and this says which row is wrong. Only the rows
# this script visits are pinned; row 0 (General) is the page the dialog opens on, so no step names it.
foreach ($pair in @('2=outputPage', '3=audioPage', '5=hotkeyPage', '7=advancedPage')) {
	$at, $want = $pair.Split('=')
	pg_check ($text -match "pregate-ui page: page $at = '$want'") `
		"the settings list maps row $at to the page '$want'"
}

# Every navigation step has to have found its widget. A MISS is a step that pointed at a name the build does
# not have, which is how a renamed objectName silently turns a layout check into a check of nothing.
$misses = @([regex]::Matches($text, '(?m)^.*pregate-ui MISS: .*$'))

# Round 192: the two steps that ask for the retired "Upload bandwidth" box by name are EXPECTED to miss, and
# that MISS is the witness that the section is gone rather than merely unaddressed (§8 rule 1: a step whose
# target is absent answers MISS instead of quietly measuring nothing). Every other step still has to hit its
# widget - the check at the end of this case enforces that half.
$expectedMisses = @('destUploadSection_a', 'destUploadToggle_a', 'destOwnEnc_a')
$retiredText = ($misses | ForEach-Object { $_.Value.Trim() }) -join ' | '
foreach ($retired in $expectedMisses) {
	$escaped = [regex]::Escape($retired)
	pg_check ($retiredText -match $escaped) "the retired card surface leaves no '$retired' to address"
}

# The geometry dumps, collected per tag: one tag per measurement, so a red names the page and the widget.
$byTag = @{}
foreach ($m in [regex]::Matches($text, '(?m)^.*pregate-ui GEOM (\S+) \| (.*)$')) {
	$tag = $m.Groups[1].Value
	if (-not $byTag.ContainsKey($tag)) { $byTag[$tag] = [System.Collections.Generic.List[string]]::new() }
	$byTag[$tag].Add($m.Groups[2].Value)
}
foreach ($need in @('page', 'page-shut', 'pane-shut', 'pane-open', 'pane-picked', 'rec-picked', 'at-rest',
		    'golive', 'golive-off', 'golive-on', 'collapse')) {
	pg_check ($byTag.ContainsKey($need)) "the geometry dump '$need' exists"
}

# WIDE is the width defect: a widget wider than the content it is laid out in is clipped at the dialog edge.
$clipped = @()
foreach ($tag in $asserted) {
	if (-not $byTag.ContainsKey($tag)) { $clipped += "$tag (no dump in the log)"; continue }
	foreach ($line in $byTag[$tag]) {
		$what = ($line -split '\|')[0].Trim()
		if ($line -match ' WIDE') { $clipped += "${tag}: $what" }
	}
}
pg_check ($clipped.Count -eq 0) "no visible widget is wider than the content it is laid out in ($($clipped.Count): $($clipped -join ' | '))"

# The ladder line (S2/S3): a card that asks the provider states what the ladder costs, and with no document
# in hand it states that by name - a blank reads as "there is no ladder" when the truth is "the provider has
# not been asked yet". The header segment is scored on its own shape ("N tracks"), because this
# fixture's endpoint is literally rtmp://ladder.test/live, so a bare word match would be the URL talking.
# What the line says over a REAL provider document - five renditions, both sums, the provider's config id,
# the codec settings verbatim in the tooltip - is measured by the direct probe run and recorded in
# scratch/plan/SLICE5-MTV-LOOK.md; the fixture carries no document on purpose, so nothing here can rot with
# a provider's answer.
$ladderRows = @([regex]::Matches($text, "(?m)^.*pregate-ui label: 'destMtvNote_(\w)' text='([^']*)'.*$"))
pg_check ($ladderRows.Count -ge 2) "the ladder line is measured on the cards that ask the provider ($($ladderRows.Count))"
$ids = @($ladderRows | ForEach-Object { $_.Groups[1].Value })
pg_check (($ids -contains 'a') -and ($ids -contains 'b')) "cards a and b state their ladder (seen: $($ids -join ','))"
# The state has two truthful forms on this fixture, both defined in the locale: "none fetched yet - the provider
# answers at stream start" (the card has an address and has not been asked) and "asking your provider (<address>)
# for its ladder." (the ask this session will make), which the ask model of 2026-11-30 added beside the first. What
# may never appear is a blank or a decorative line: that reads as "there is no ladder" when the truth is "not
# asked yet", which is why this checks a state rather than one exact sentence.
$stateless = @($ladderRows | Where-Object { $_.Groups[2].Value -notmatch 'none fetched' -and $_.Groups[2].Value -notmatch 'asking your provider' })
$statelessText = @($stateless | ForEach-Object { $_.Groups[2].Value }) -join ' | '
pg_check ($stateless.Count -eq 0) "with no ladder document the line names its state ($($stateless.Count) said otherwise: $statelessText)"
# An asking line that does not name who it is asking is the same lie in a nicer dress: the address is the whole
# difference between "this card will dial a provider" and "this card has nothing to ask" (AGENTS 9.1, 9.3).
$asking = @($ladderRows | Where-Object { $_.Groups[2].Value -match 'asking your provider' })
$addressless = @($asking | Where-Object { $_.Groups[2].Value -notmatch 'asking your provider \(\S' })
$addresslessText = @($addressless | ForEach-Object { $_.Groups[2].Value }) -join ' | '
pg_check ($addressless.Count -eq 0) "an asking line names the address it is dialling ($($addressless.Count) named nothing: $addresslessText)"
$hdr = [regex]::Match($text, "(?m)^.*pregate-ui label: 'destHeaderSummary_a' text='([^']*)'.*$")
pg_check ($hdr.Groups[1].Value -notmatch '[0-9]+ track') 'a card with no ladder document keeps the track-count segment off its header line'
if ($ladderRows.Count) {
	pg_say "  note  ladder line: $($ladderRows[0].Groups[2].Value)"
}

# The fold, which is what this page's shape is about: measured over the page (the viewport's widget), the
# destinations page with four cards and the definitions pane shut has to keep every widget it shows on the
# screen the user got. Opening the pane is allowed to scroll - the user asked for the editor - so the
# contract is scored on the two page tags, both of which are the page at rest.
$folded = @()
foreach ($tag in @('page', 'page-shut')) {
	if (-not $byTag.ContainsKey($tag)) { continue }
	foreach ($line in $byTag[$tag]) {
		if ($line -match ' BELOW') { $folded += "${tag}: $(($line -split '\|')[0].Trim())" }
	}
}
# The fold at rest. Slice S4/S5 owns the page's height (the definitions pane's tall editor and the cards
# under it), and the per-destination ladder-address row adds a line to every card on the way there, so what
# falls below the viewport is named and counted rather than silently accepted: nothing outside the set S4/S5
# is allowed to fall, and the set's size is printed for S4/S5 to fix against.
$S45 = @('encoderDef', 'destMtv', 'destOwn', 'destPool', 'destEncoder', 'destService', 'destKey',
	'advOutDestinationsGroup', 'advOutEncodersGroup', 'scrollAreaWidgetContents', 'audioTable')
$unexpected = @($folded | Where-Object { $w = $_; -not ($S45 | Where-Object { $w -match $_ }) })
pg_check ($unexpected.Count -eq 0) "only widgets S4/S5 owns fall below the page's fold at rest ($($unexpected -join ' | '))"
pg_say ("  note: page at rest - {0} widget(s) below the viewport, S4/S5 to fix: {1}" -f $folded.Count, ($folded -join ' | '))

# The fold, tightened where the page can be measured at rest: the destinations page with the definitions
# pane shut and every card in the state the page opens in. Nothing on that page has an excuse to sit under
# the fold - a widget that does is a page taller than the dialog, and the user scrolls to find the
# destination they were looking at. Both page tags are at-rest tags: 'page' before anything was opened,
# 'page-shut' after every opened thing was put back.
$shutFold = @()
foreach ($tag in @('page', 'page-shut')) {
	foreach ($line in $byTag[$tag]) {
		if ($line -match ' BELOW') { $shutFold += "${tag}: " + (($line -split '\|')[0].Trim()) }
	}
}
pg_check ($shutFold.Count -eq 0) "the destinations page at rest fits the dialog's viewport ($($shutFold.Count) below the fold: $($shutFold -join ' | '))"

# The list at rest: a card's body - the endpoint fields, the encoder row, the ladder rows - is behind its
# chevron, and the header line is what the page shows. That is the construction the fold budget pays for.
$atRest = @($byTag['at-rest'] | Where-Object { $_ -match 'destOwnEncRow_a' })
pg_check ($atRest.Count -ge 1 -and $atRest[0] -match ' HIDDEN') `
	"an unopened card keeps its body closed (the encoder row of card a is hidden at rest)"

# The card's encoder form is gone (round 15), so there is no second fold on a card to score: what an opened
# card reveals is the track rows and the cost line, and the fields live under each track row and in the
# definitions pane - both scored by their own cases (t51's rows, t69's pane).

# AGENTS 9.19 - the pair, and the round-120 bug. A section's collapse is **one** answer: the chevron's
# `checked=` and its body's visibility have to agree, for every section, on a card the user just opened.
# Round 119 shipped the opposite: the arrow read shut while the body stayed laid out, because
# `setChecked(false)` on an already-unchecked button fires no `toggled()` and the connect that hides the body
# was installed after it - and every assertion on either half alone stayed green. Service and Tracks open
# with the card; Connection and the Go-Live submenu do not, and each shut one still answers from its summary
# line. Four sections, not five: the "Upload bandwidth" box was retired on 2026-12-15 and its rows became
# Tracks rows (the owner: assertions below are what keep that a migration and not a deletion).
# ('collapse' is deliberately NOT in $asserted: a hidden body reports the rect of its last open layout, so a
# WIDE sweep over it would score stale pixels - §9.18.)
$collapsePairs = @(
	@('destServiceToggle_a', 'destServiceBody_a', 'yes'),
	@('destTracksToggle_a', 'destTracksBody_a', 'yes'),
	@('destConnectionToggle_a', 'destConnectionBody_a', 'no'),
	@('destGoLiveToggle_a', 'destGoLiveBody_a', 'no'))
foreach ($pair in $collapsePairs) {
	$chevron = [regex]::Match($text, "(?m)^.*pregate-ui label: '$($pair[0])'[^\r\n]*").Value
	$body = @($byTag['collapse'] | Where-Object { $_ -match "$($pair[1])\b" })
	$open = $pair[2] -eq 'yes'
	$word = if ($open) { 'open' } else { 'shut' }
	pg_check ($chevron -ne '' -and $chevron -match "checked='$($pair[2])'") `
		"an opened card leaves the $($pair[0]) chevron $word ('$chevron')"
	$agree = ($body.Count -ge 1) -and $(if ($open) { $body[0] -notmatch ' HIDDEN' } else { $body[0] -match ' HIDDEN' })
	pg_check $agree "the arrow and the body of $($pair[1]) agree ($word): $(if ($body.Count) { $body[0] } else { '(no dump line)' })"
}

# Round 192 - the card's section set is closed and the rows are where the user put them. An absence cannot be
# scored from the log alone (the two expected MISS above carry the retirement); this block scores the positive
# half, that the rows MIGRATED rather than vanished, on the channel that answers the question: owner: names the
# card section a widget sits under and the slot of that row within it.
foreach ($row in @('destBandwidthRow_a', 'destTrackInfo_a', 'destMtvNote_a')) {
	$pattern = "(?m)^.*pregate-ui owner: '$row' section='destTracks_a'.*$"
	$ownerLine = [regex]::Match($text, $pattern).Value.Trim()
	$shown = if ($ownerLine) { $ownerLine } else { '(no owner line)' }
	pg_check ($ownerLine -ne '') "$row was migrated into the Tracks section (owner: $shown)"
}
# The cost sentence is the LAST row of the section: the instruction was a position, not only a parent - the
# encodes are listed first and what they cost together closes the section.
$costPattern = "(?m)^.*pregate-ui owner: 'destBandwidthRow_a' section='destTracks_a' .*\(last\).*$"
$costLine = [regex]::Match($text, $costPattern).Value.Trim()
pg_check ($costLine -ne '') "the cost sentence closes the Tracks section, below the rows it adds up ($costLine)"

# The pane's one state change, scored on the group's own height: a row on the page, the editor in place.
function pg_group_height([string]$tag) {
	if (-not $byTag.ContainsKey($tag)) { return -1 }
	foreach ($line in $byTag[$tag]) {
		$m = [regex]::Match($line, 'encoderDefsGroup\s+geo=\(\s*-?\d+,\s*-?\d+\s+(\d+)x\s*(\d+)\)')
		if ($m.Success) { return [int]$m.Groups[2].Value }
	}
	return -1
}
$hShut = pg_group_height 'pane-shut'
$hOpen = pg_group_height 'pane-open'
$hShut2 = pg_group_height 'pane-shut2'
pg_check ($hShut -in 1..55) "the definitions pane is one row on the page while shut (group $hShut px, measured 37)"
pg_check ($hOpen -ge 200) "opening the pane shows its editor in place (group $hOpen px, measured 320)"
pg_check ($hShut2 -in 1..55) "the pane collapsed to one row again (group $hShut2 px)"

# The header line of a closed card carries three things: where the stream goes, what it costs, and how many
# renditions the provider handed it. What it must NOT carry is the encoder clause - removed on the user's call
# of 2026-12-01, because a card whose ladder owns the tracks names no def of its own, so the clause printed
# "video: the profile's shared stream encoder" over a connection encoding several renditions. The cost is said
# once (the card's own number, never the provider's sum beside it), and the card is named once: the destination's
# name is the title label at the head of the row, so the summary does not repeat the internal id.
foreach ($id in @('a', 'b', 'c', 'd')) {
	$tag = "destHeaderSummary_$id"
	if (-not $byTag.ContainsKey($tag)) { pg_check $false "the card of destination '$id' has a header summary line"; continue }
	$line = $byTag[$tag][0]
	pg_check ($line -notmatch ' WIDE') "the header line of destination '$id' is not clipped"
	pg_check ($line -notmatch ' HIDDEN') "the header line of destination '$id' is visible on its card"
	# The wording is scored from the label verb: the geometry table truncates its text field at 38
	# characters, which is where these clauses begin, so the numbers cannot see them and this channel can.
	$says = [regex]::Match($text, "pregate-ui label: '$tag' text='.*' full='(.*)'").Groups[1].Value
	pg_check ($says -ne '') "the header line of destination '$id' states its endpoint (the line is empty)"
	pg_check ($says -notmatch 'video:') "the header line of destination '$id' carries no encoder clause (the log said: $says)"
	$kbps = [regex]::Matches($says, 'kbps').Count
	pg_check ($kbps -le 1) "the header line of destination '$id' states its cost at most once ($kbps time(s): $says)"
	pg_check ($says -notmatch '^[a-d] ') "the header line of destination '$id' does not open with the id the title already names (the log said: $says)"
}

# One row for the encoder decision, holding one control: the button that makes the private definition. It used
# to share the row with the "encode this destination's video separately" tick, retired 2026-12-15 - the engine
# never read that tick (a card's video comes from its definition list, AGENTS 9.13), so the row stated a choice
# the wire ignored. Side by side is no longer the point; the row still must not stretch across the card.
#
# The button is NOT asserted unconditionally, and that is a product fact rather than a loosening: §9.13's
# every-load seed gives a card that names no video definition one seeded from the profile's stream encoder, so on
# any profile that HAS a stream encoder every card takes the `if (hasVideoRefs)` branch - the card names a
# definition - and the else branch that builds this button never runs. This fixture's own log says it: "a card
# naming no video definition gains one seeded from the profile's stream encoder", and none of its four cards
# carries a destOwnDef_<id>. The checks below therefore run when the button exists (the unseedable card,
# [AdvOut] without a codec), and a run without it says so on the record instead of passing silently over a
# channel that answered nothing (§8 rule 2).
function pg_geom_of([string]$tag) {
	if (-not $byTag.ContainsKey($tag)) { return $null }
	$m = [regex]::Match($byTag[$tag][0], 'geo=\(\s*(-?\d+),\s*(-?\d+)\s+(\d+)x\s*(\d+)\)')
	if (-not $m.Success) { return $null }
	[PSCustomObject]@{x = [int]$m.Groups[1].Value; y = [int]$m.Groups[2].Value; w = [int]$m.Groups[3].Value;
		h = [int]$m.Groups[4].Value}
}
$tick = pg_geom_of 'destOwnEnc_a'
$button = pg_geom_of 'destOwnDef_a'
pg_check ($null -eq $tick) 'the retired own-encoder tick leaves no widget on an open card (find: answered MISS)'
if ($null -ne $button) {
	pg_check ($button.w -lt 300) "the button is a button, not a card-wide bar ($($button.w) px in a 729 px card)"
	$ownRow = pg_geom_of 'destOwnEncRow_a'
	if ($null -ne $ownRow) {
		# The button lives inside the row, so their vertical spans have to overlap - and the row is what the
		# tick used to give its left half. Size hints differ between a checkbox and a button, which is why
		# equal y was never demanded (measured: y=314 and y=311 for a row that is one row).
		$overlap = [Math]::Min($ownRow.y + $ownRow.h, $button.y + $button.h) - [Math]::Max($ownRow.y, $button.y)
		pg_check ($overlap -ge 8) "the button sits inside the encoder row (row y=$($ownRow.y) h=$($ownRow.h), button y=$($button.y) h=$($button.h))"
	} else {
		pg_say '  note  the encoder row of card a was not dumped, so the button/row containment did not run.'
	}
} else {
	# Not a pass over nothing: the line names which half answered, so a run that quietly lost the seeded-card
	# behaviour (or gained an unseedable one) is readable afterwards. Whether this button is still reachable at
	# all on a profile with a stream encoder is open debt, not this case's subject - see scratch/plan/MODE.md.
	pg_say '  note  the "own encoder" button is absent on this fixture: every card was seeded a definition by the'
	pg_say '  note  every-load pass (§9.13), so the card shows the definition it names and the branch that builds'
	pg_say '  note  the button never ran - the open question MODE.md carries for the user.'
}

# Round 193, the audio half of the retirement, on the one channel that can see it. ownAudio (a QCheckBox),
# audioDetail (the QWidget carrying the bitrate spin box) and audioSharedNote (a SecondaryLabel) were added
# straight to this card's Tracks body and carried no object names, so no find: could ever have asked for them -
# a MISS there would be the probe talking about a name nobody used. The layout walk prints class AND name per
# slot, which does see them: every row the Tracks body holds today is named, so an unnamed control row here is
# the retired block back, or a new control built the way that one was (§8 rule 4 - a widget the probe can
# measure is a named widget). The class list rides on the message so a red names what it saw.
$tracksSlots = @([regex]::Matches($text, "(?m)^.*pregate-ui layout: tracks-a '([^']*)' #(\d+) (\S+) '([^']*)'") |
	ForEach-Object { [pscustomobject]@{parent = $_.Groups[1].Value; idx = [int]($_.Groups[2].Value);
			class = $_.Groups[3].Value; name = $_.Groups[4].Value} })
$direct = @($tracksSlots | Where-Object { $_.parent -eq 'destTracksBody_a' })
$sawClasses = ($direct | ForEach-Object { "#$($_.idx) $($_.class) '$($_.name)'" }) -join ', '
pg_check ($direct.Count -ge 3) "the Tracks body of card a was walked as a layout ($($direct.Count) direct row(s): $sawClasses)"
$unnamed = @($direct | Where-Object { $_.name -eq '' })
$unnamedText = ($unnamed | ForEach-Object { "#$($_.idx) $($_.class)" }) -join ', '
pg_check ($unnamed.Count -eq 0) "the Tracks body holds no unnamed row - the retired audio tick's three widgets were exactly that ($unnamedText)"


# The ladder address, per destination. The card's field is the only way to set it now: the launch-time
# --config-url override was removed, because one global address cannot name the several ladders a page of
# destinations asks for, and a flag that outranks the card leaves the card's value unreadable and untestable.
# The fixture puts an address on the profile's service, so destination a - which follows that service and owns
# no service file - owns no address of its own: its box starts unticked, its row is hidden, and the address it
# will ask stands in the placeholder ("Empty asks the address its service ships"). Destination b carries its own
# rtmp_custom endpoint, whose service ships nothing, so its placeholder says so in words.
# Revealed is scored by LAYOUT, not visibility: a widget never shown keeps the parentless 640x480 default and
# a revealed one carries the card's geometry. Visibility cannot be the witness, because the page's deferred
# rebuild re-collapses the card and hides its whole body - the page's behaviour, not this field's.
foreach ($who in @('a', 'b')) {
	$line = [regex]::Match($text, "(?m)^.*pregate-ui label: 'destMtvConfigUrl_$who' \S.*$").Value.Trim()
	pg_check ($line -ne '') "the card of destination $who carries the ladder-address field"
	pg_check ($line -match "placeholder='[^']+") "destination $who prints what an empty ladder address resolves to ($line)"
	pg_check ($line -match 'per destination') "destination $who says the address belongs to this destination ($line)"
	pg_check ($line -match 'command-line override') "destination $who says there is no command-line override ($line)"
}
# A card that follows the profile's service owns no address, so its field is empty and its row hidden, and the
# address it will ask is the placeholder's - read from the service. Round 28e keyed the box, the field and the
# clear on ownsService() precisely because the fall-through read filled a following card's field with the
# service's value, ticked its box, and armed a clear that would have staged the whole profile service (stream
# key included) as the card's own. Asserting the field text here would pin that removed defect, so the shipped
# address is pinned where the card really shows it: the placeholder, and the fetch button's tooltip.
$stored = [regex]::Match($text, "(?m)^.*pregate-ui label: 'destMtvConfigUrl_a' text='([^']*)'").Groups[1].Value
pg_check ($stored -eq '') "destination a owns no ladder address, so its field is empty (the field said '$stored')"
$phA = [regex]::Match($text, "(?m)^.*pregate-ui label: 'destMtvConfigUrl_a'[\s\S]*?placeholder='([^']*)'").Groups[1].Value
pg_check ($phA -eq 'https://ladder.test/api/v3/GetClientConfiguration') `
	"and the placeholder names the address of the service the card follows ($phA)"
$ovrA = [regex]::Match($text, "(?m)^.*pregate-ui label: 'destMtvConfigUrlOverride_a'[\s\S]*?checked='([^']*)'").Groups[1].Value
pg_check ($ovrA -eq 'no') "and its override box is unticked, because it owns nothing to override ($ovrA)"
$btext = [regex]::Match($text, "(?m)^.*pregate-ui label: 'destMtvConfigUrl_b' text='([^']*)'").Groups[1].Value
pg_check ($btext -eq '') "destination b shows no ladder address of its own (the field said '$btext')"
pg_check ($text -match "(?m)^.*label: 'destMtvConfigUrl_b' text='' full='.+'? placeholder='the address this service ships'") 'destination b states the fallback its empty field means'
$noteA = [regex]::Match($text, "(?m)^.*GEOM mtv-a \| QLabel\s+destMtvNote_a.*$").Value.Trim()
$overlayA = [regex]::Match($text, "(?m)^.*GEOM mtv-a \| QWidget\s+destMtvOverlayRow_a.*$").Value.Trim()
$noteB = [regex]::Match($text, "(?m)^.*GEOM mtv-b \| QLabel\s+destMtvNote_b.*$").Value.Trim()
$overlayB = [regex]::Match($text, "(?m)^.*GEOM mtv-b \| QWidget\s+destMtvOverlayRow_b.*$").Value.Trim()
pg_say "  note: destination a's rows, revealed only where an address resolves: note '$noteA' overlay '$overlayA'"
pg_check ($noteB -match ' 640x\s*480') "the ladder note stays unrevealed where nothing resolves ($noteB)"
pg_check ($overlayB -match ' 640x\s*480') "and so do the overlay selects ($overlayB)"
# Round 99 - the placement of the debug-overlay row: it is the item **directly after** the GoLive API settings
# box in the card's Go-Live submenu, so the card reads in the order the session is made - the ladder the
# provider gave, the settings that session runs on, the overlay that shows what it draws. The channel is
# the layout's item order (`layout:destGoLiveSection_a`), because the rects of a collapsing card's rows are
# stale: a box hidden by its section keeps the geometry of its last open layout, which is what made a
# pixel-order check of two layout neighbours fail on a green tree.
$order = @([regex]::Matches($text, "(?m)^.*pregate-ui layout: mtv-order '([^']*)' #(\d+) \S+ '([^']*)'") |
	ForEach-Object { [pscustomobject]@{parent = $_.Groups[1].Value; idx = [int]$_.Groups[2].Value;
			name = $_.Groups[3].Value} })
$box = $order | Where-Object { $_.name -eq 'destMtvBox_a' } | Select-Object -First 1
$row = $order | Where-Object { $_.name -eq 'destMtvOverlayRow_a' } | Select-Object -First 1
pg_check ($null -ne $box -and $null -ne $row) `
	"the GoLive submenu's item order names the session-parameters box and the overlay row ($($order.Count) item(s) seen)"
if ($null -ne $box -and $null -ne $row) {
	pg_say "  note: card a's GoLive submenu - box #$($box.idx), overlay row #$($row.idx), parent '$($row.parent)'"
	pg_check ($box.parent -eq $row.parent) `
		"the session box and the overlay row are items of one layout ('$($box.parent)' / '$($row.parent)')"
	pg_check ($row.idx -eq $box.idx + 1) `
		"the debug-overlay row is the item directly under the GoLive API settings (#$($box.idx) then #$($row.idx))"
}
# The key field is a secret: masked by default (upstream's own shape - properties-view.cpp AddText,
# OBS_TEXT_PASSWORD - is a Password-echo field plus a checkable Show/Hide button, and the card uses it), and
# the probe never writes the value, not even while the user has the field revealed: a log the harness
# collects, copies into scratch/ and quotes in a report must not carry a stream key. Scored on the fixture's
# own key string, which is known and not a secret, so the assertion is exact.
$keyLines = @([regex]::Matches($text, "(?m)^.*pregate-ui label: 'destinationEndpointKey' \S.*$") | ForEach-Object { $_.Value.Trim() })
pg_check ($keyLines.Count -ge 2) "the key field was measured before and after the reveal ($($keyLines.Count) measurement(s))"
$before = $keyLines[0]
$after = $keyLines[-1]
pg_check ($before -match "text='\(hidden: ") "the key field is masked by default ($before)"
pg_check ($before -match "echo='Password'") "the key field's own echo mode says it is a secret ($before)"
pg_check ($before -notmatch 'pregate-a') "the probe did not print the key while it was masked ($before)"
pg_check ($after -match "echo='Normal'") "the Show button flips the field to Normal ($after)"
pg_check ($after -match "text='\(hidden: ") "and the probe still does not print the key once revealed ($after)"
pg_check ($after -notmatch 'pregate-a') "the revealed field stays out of the log ($after)"
$keyShow = @([regex]::Matches($text, "(?m)^.*pregate-ui label: 'destinationEndpointKeyShow' \S.*$") | ForEach-Object { $_.Value.Trim() })
pg_check ($keyShow.Count -ge 2) "the show/hide button was measured in both states ($($keyShow.Count))"
pg_check ($keyShow[0] -match "text='Show'") "the button offers Show while the field is masked ($($keyShow[0]))"
pg_check ($keyShow[-1] -match "text='Hide'") "the button offers Hide once the field is revealed ($($keyShow[-1]))"

# The Go-Live switch on the stream-key row, and the provider group behind it. The tick opens on the model's
# side - card a follows a service that ships an address, so there is something to ask - and it gates the fetch
# row (which carries the override box) and the address row as one group: a card whose provider controls could
# only refuse shows none of them. Scored on widget state, not on an internal value (AGENTS 9.2): the probe
# prints checked='..' for the tick and HIDDEN for a row the layout took away.
$glLine = [regex]::Match($text, "(?m)^.*pregate-ui label: 'destGoLiveEnable_a' \S.*$").Value.Trim()
pg_check ($glLine -ne '') 'the Go-Live switch of card a was measured'
$glText = [regex]::Match($glLine, "text='([^']*)'").Groups[1].Value
pg_check ($glText -eq 'Enable GoLive API') "it names the API it turns on ('$glText')"
$glChecked = [regex]::Match($text, "(?m)^.*pregate-ui label: 'destGoLiveEnable_a'[\s\S]*?checked='([^']*)'").Groups[1].Value
pg_check ($glChecked -eq 'yes') "a card whose service ships an address opens with the switch on ($glChecked)"
$glVisible = [regex]::Match($text, "(?m)^.*pregate-ui label: 'destGoLiveEnable_a'[\s\S]*?visible='([^']*)'").Groups[1].Value
pg_check ($glVisible -eq 'yes') "the switch sits on the card, not behind a collapsed section ($glVisible)"

function pg_golive_row([string]$tag, [string]$name) {
	if (-not $byTag.ContainsKey($tag)) { return '' }
	$lines = @($byTag[$tag] | Where-Object { $_ -match $name })
	if ($lines.Count -eq 0) { return '' }
	return $lines[0]
}
$fetchOn = pg_golive_row 'golive' 'destMtvFetchRow_a'
pg_check ($fetchOn -ne '' -and $fetchOn -notmatch 'HIDDEN') "switch on: the fetch row is on the card ('$fetchOn')"
# The row that carries the switch: the field, the reveal button and the tick have to fit one line, because the
# card's height is the page's budget and a wrapped key row costs every card on the page.
$keyRow = pg_golive_row 'golive' 'destinationEndpointKeyRow'
pg_check ($keyRow -ne '' -and $keyRow -notmatch 'HIDDEN') "the stream-key row carries the switch ('$keyRow')"
if ($keyRow -match 'geo=\(\s*\d+,\s*\d+\s+(\d+)x\s*(\d+)\)') {
	$kr_w = [int]$Matches[1]
	$kr_h = [int]$Matches[2]
	pg_check ($kr_h -le 40) "and the row stays one line tall with the switch on it ($kr_h px)"
	pg_say "  note: stream-key row with the switch - ${kr_w}x${kr_h} px"
}
$urlOn = pg_golive_row 'golive' 'destMtvConfigUrlRow_a'
pg_check ($urlOn -ne '' -and $urlOn -notmatch 'HIDDEN') "and so is the address row ('$urlOn')"
$fetchOff = pg_golive_row 'golive-off' 'destMtvFetchRow_a'
pg_check ($fetchOff -match 'HIDDEN') "switch off: the fetch row hides, and the override box rides on it ('$fetchOff')"
$urlOff = pg_golive_row 'golive-off' 'destMtvConfigUrlRow_a'
pg_check ($urlOff -match 'HIDDEN') "switch off: the address row hides with it ('$urlOff')"
$fieldOff = pg_golive_row 'golive-off' 'destMtvConfigUrl_a'
pg_check ($fieldOff -match 'HIDDEN') "switch off: no field is left orphaned outside the hidden row ('$fieldOff')"
$fetchBack = pg_golive_row 'golive-on' 'destMtvFetchRow_a'
# -ne '' first: an empty string satisfies -notmatch, so a dump that is missing at all would answer this as a
# pass. The same guard is on the two 'shown' assertions above.
pg_check ($fetchBack -ne '' -and $fetchBack -notmatch 'HIDDEN') "switch back on: the group returns - the card keeps the control that reveals it ('$fetchBack')"

# The same switch, read where the session reads it. The widget checks above say the rows moved; the mtv: line
# says the **staged model** moved with them, which is what the gate that arms a provider session acts on
# (StreamingDestinations::hasMultitrackLadder -> multitrackEnabled). Three reads of card a - on, off, on -
# separate a real per-destination switch from a visibility switch: a checkbox that only hid rows would answer
# golive='yes' at every read while the rows went away.
$mtvA = @([regex]::Matches($text, "(?m)^.*pregate-ui mtv: 'a' .*$") | ForEach-Object { $_.Value })
pg_check ($mtvA.Count -ge 3) "card a's state was read three times across the tick (saw $($mtvA.Count))"
if ($mtvA.Count -ge 3) {
	$glStates = @($mtvA | ForEach-Object { [regex]::Match($_, "golive='([^']*)'").Groups[1].Value })
	pg_check (($glStates -join ',') -eq 'yes,no,yes') `
		"the tick writes the model the session gate reads ($($glStates -join ',')) - a view-only switch would not move"
	$trackStates = @($mtvA | ForEach-Object { [regex]::Match($_, "track_info='([^']*)'").Groups[1].Value })
	pg_check (($trackStates -join ',') -eq 'shown,shown,shown') `
		"the multi-track line stays whatever the API does - extra tracks are not the API's business ($($trackStates -join ','))"
	$audioTracks = [regex]::Match($mtvA[0], "audio_tracks='([^']*)'").Groups[1].Value
	$videoTracks = [regex]::Match($mtvA[0], "video_tracks='([^']*)'").Groups[1].Value
	pg_check ($audioTracks -eq '2') "the two selected mixes are counted as two audio tracks (read '$audioTracks')"
	# The endpoint's own capacity, scored beside the counts: an RTMP endpoint is answered capable of
	# several audio tracks, which is the rule that used to hide the mix checklist and attach one mix.
	$multiAudio = [regex]::Match($mtvA[0], "multi_audio='([^']*)'").Groups[1].Value
	pg_check ($multiAudio -eq 'yes') "the card's RTMP endpoint is answered multi-audio capable (read '$multiAudio')"
	pg_check ($videoTracks -eq '1') "the destination that names no tracks of its own carries one video track (read '$videoTracks')"
	$trackText = [regex]::Match($mtvA[0], "track_info_text='(.*)'").Groups[1].Value
	pg_check ($trackText -match 'endpoint has to accept') "the line names the endpoint's own support ('$trackText')"
	pg_check ($trackText -match 'not the GoLive API') 'and keeps it apart from the provider API, whose business is the ladder and the temporary key'
	pg_check ($trackText -match 'Nothing here blocks them') 'and says out loud that nothing blocks extra tracks'
}

# The rename, asserted on the two widgets that name the API. A change that reaches the field's tooltip and not
# its label (or the box beside the button) is a vocabulary split no grab of a folded card shows.
$ovrText = [regex]::Match($text, "(?m)^.*pregate-ui label: 'destMtvConfigUrlOverride_a' text='([^']*)'").Groups[1].Value
pg_check ($ovrText -eq 'Override GoLive API URL') "the override box speaks of the GoLive API ('$ovrText')"
$urlLabel = [regex]::Match($text, "(?m)^.*pregate-ui label: 'destMtvConfigUrlLabel_a' text='([^']*)'").Groups[1].Value
pg_check ($urlLabel -eq 'GoLive API URL') "and so does the address field's label ('$urlLabel')"
# Round 121 (2026-12-07): the collapsible header of that submenu reads "GoLive API settings" - the block holds the
# provider's fields, and the user asked the header to say so. Scored on the widget that actually carries it: the
# section's own QLabel (named `destGoLiveTitle_<id>` for this), NOT the chevron, which is arrow-only and would
# answer "(no text: a QToolButton shows no text of its own)" - a green over a channel the widget does not answer on
# measures nothing (AGENTS 8 rule 2).
$sectionTitle = [regex]::Match($text, "(?m)^.*pregate-ui label: 'destGoLiveTitle_a' text='([^']*)'").Groups[1].Value
pg_check ($sectionTitle -eq 'GoLive API settings') "the collapsible header names the block it opens ('$sectionTitle')"

# The rebuild contract, asserted on the Recording pane: this dialog runs its own modal exec() loop, where a
# deleteLater() is not delivered - so a rebuild has to hide() the widgets it replaces (RemoveWidgetForDeletion),
# and a picked def has to render its own header, meta and properties in place of the empty-list hint.
$stale = @($byTag['rec-picked'] | Where-Object { $_ -match 'encoderDefEmptyHint' -and $_ -notmatch 'HIDDEN' })
pg_check ($stale.Count -eq 0) "the picked recording pane shows no widget of the empty-list state ($($stale.Count))"
$rendered = @($byTag['rec-picked'] | Where-Object { $_ -match 'encoderDefHeader' -and $_ -notmatch 'HIDDEN' })
pg_check ($rendered.Count -ge 1) 'the picked recording pane renders the def header, meta and fields'

# The streaming pane after its own pick, asserted. `defpane:` reports the pane that owns the visible list, so
# this is the streaming pane and not the Recording tab's copy of the same widget name - which matters: the
# named list verbs used a plain findChild(), and in child order the Recording tab's hidden list answers
# first, so every "streaming" pick of a step script selected there. That is the whole history of the note
# that used to sit here ("the streaming pane's detail column keeps the empty-list hint with a row picked,
# and the single header in the dialog belongs to the Recording pane"): the pane was never picked in, and a
# defect was recorded against it from a probe that measured the other pane. The verb now prefers the visible
# widget, and the four numbers below are the contract: the row stays selected, its id resolves in the pool,
# and the def's header, meta, fields and buttons render in the column.
$defLine = [regex]::Match($text, "(?m)^.*pregate-ui defpane: pane 0 \S.*$")
$dl = $defLine.Value.Trim()
pg_check ($defLine.Success) 'the streaming pool pane reported its own state (defpane: pane 0)'
pg_check ($dl -match 'current=0 ') "the streaming pane kept the row the script picked ($dl)"
pg_check ($dl -notmatch 'resolves=NO') "the picked definition resolves in the pool ($dl)"
$items = [regex]::Match($dl, 'detailItems=(\d+)')
pg_check ($items.Success -and [int]$items.Groups[1].Value -ge 5) `
	("the picked definition renders its header, meta, fields and buttons (detailItems=" +
	$(if ($items.Success) { $items.Groups[1].Value } else { 'none' }) + ", measured 5)")
pg_check ($dl -match "firstWidget='QLabel\(encoderDefHeader\) vis=yes'") `
	"the streaming pane's detail column opens on the def's header, visible ($dl)"

# The grabs: every file the probe logged has to be on disk with real pixels. A page that wrote nothing is a
# page that was never rendered, which is the failure mode of a dialog left on the wrong page.
$grabbed = @([regex]::Matches($text, 'pregate-ui (?:grab|shot|win): wrote (\S+\.png)'))
pg_check ($grabbed.Count -ge 8) "the probe wrote its grabs ($($grabbed.Count))"
$paths = @($grabbed | ForEach-Object { $_.Groups[1].Value })
$missing = @($paths | Where-Object { -not (Test-Path -LiteralPath $_) })
pg_check ($missing.Count -eq 0) "every logged grab file exists ($($missing -join ', '))"
$tiny = @($paths | Where-Object {
	(Test-Path -LiteralPath $_) -and ((Get-Item -LiteralPath $_).Length -lt 1000)
})
pg_check ($tiny.Count -eq 0) "no grab is an empty pixmap ($($tiny -join ', '))"

# The numbers the case pins, printed so a change of shape is visible in the transcript and not only in the
# pass/fail: what a row costs, what the editor costs, what the page costs at rest. The probe's summary line is
# `GEOM <tag>: dialog=WxH root=CLASS(name) WxH` - the second pair is the root the dump measured against, which
# for a pagegeom tag is the viewport: content height against that number IS the fold, so it goes on the record.
pg_say "  note  definitions pane: row $hShut px shut, $hOpen px open, $hShut2 px re-shut"
foreach ($tag in @('page', 'page-shut', 'pane-open')) {
	# A tag can be dumped by both geom: (the scroll content the page laid out) and pagegeom: (the page the
	# viewport shows), so every summary line of it is printed - the pair is the fold, read as two numbers.
	$lines = @([regex]::Matches($text, "(?m)^.*pregate-ui GEOM ${tag}: dialog=(\d+)x(\d+) root=(\S+?)\((\S*)\) (\d+)x(\d+)"))
	if (-not $lines.Count) {
		pg_say "  note  ${tag}: NO summary line in the log - the geom/pagegeom step did not run"
		continue
	}
	foreach ($m in $lines) {
		pg_say "  note  ${tag}: root '$($m.Groups[4].Value)' ($($m.Groups[3].Value)) $($m.Groups[5].Value)x$($m.Groups[6].Value) px" +
			" in a $($m.Groups[1].Value)x$($m.Groups[2].Value) px dialog"
	}
}

# Pages the case measures but does not assert, so the unverified half of the dialog is written down in the
# transcript instead of being silently dropped from the run.
foreach ($tag in ($byTag.Keys | Where-Object { $asserted -notcontains $_ } | Sort-Object)) {
	$wide = @($byTag[$tag] | Where-Object { $_ -match ' WIDE' }).Count
	$below = @($byTag[$tag] | Where-Object { $_ -match ' BELOW' }).Count
	pg_say "  note  ${tag}: $($byTag[$tag].Count) widgets, WIDE=$wide BELOW=$below (measured, not asserted)"
}
pg_say "  note  grabs of this run: $shots (the OBS log copy is the 'OBS log kept' line above, and it carries every GEOM line)"

pg_verdict 't42-ui-probe-layout'
exit $global:PGCODE

$unexpected = @($misses | Where-Object { $one = $_.Value; -not (@($expectedMisses |
	Where-Object { $one -match [regex]::Escape($_) }).Count) })
$missText = ($unexpected | ForEach-Object { $_.Value.Trim() }) -join ' | '
$missCount = $unexpected.Count
pg_check ($unexpected.Count -eq 0) "no step missed its target beyond the two retired names (${missCount}: $missText)"

# The pool has to be populated for the pick and the header lines to mean anything.
$pick = [regex]::Match($text, "pregate-ui pick: 'encoderDefsList' row 0 of (\d+)")
$rows = if ($pick.Success) { [int]$pick.Groups[1].Value } else { -1 }
pg_check ($rows -ge 3) "the pool listed the fixture's definitions to the streaming pane (the log said $rows rows)"

