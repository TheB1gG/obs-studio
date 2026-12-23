# t69 - the encoder-definitions pane's attribution and its detail column, measured from inside Qt
# (AGENTS.md section 8). The pane answers "who uses this definition, and may I delete it", and every sentence
# of that answer is model-backed (EncoderDefReasonsFor): round 59 replaced a single "unused" badge with it.
# The probe run scores what the running dialog says, in a pool that carries all five classes at once - two
# provider ladder rows of card a (origin "provider:a" + provider_row) named by no slot, a def a card's track
# slot names, a def the recorder names, a def nothing names (the row that says "safe to delete", and the one
# the shape fields are edited on), and a second def nothing names that exists to have its **codec** swapped (a
# def any consumer names makes the pane open a modal confirmation, which a synchronous click: cannot answer).
# The pool's former sixth class is gone and stays gone: the profile's shared encode used to appear as a
# definition of its own, "profile_stream_video", which StreamingDestinations now sweeps (retired_profile_def_id
# + migrateProfileAliasRefs) because an entry rebuilt from streamEncoder.json on every load was not a definition
# anyone created and could not be deleted (AGENTS 9.5). It owns no row, so no step here visits one.
#
# Asserted, in order:
#   1. the probe armed, ran its last step, and missed no step (a MISS is a name the build does not have);
#   2. the attribution states every class, and the ladder row's tooltip carries the full route sentence
#      (the visible block is short by height budget, the tooltip is where the whole text lives);
#   3. the delete-reason surfaces exist under their two object names - encoderDefDeleteReason on the ladder
#      row, encoderDefDeleteHint on the free one (a greyed button with no sentence is AGENTS 9.14's shape);
#   4. no ghost: after six rebuilds the dump names each of encoderDefCopy,
#      encoderDefDelete, encoderDefButtons, encoderDefAttribution, encoderDefView and encoderDefsList exactly
#      once, and answers **nothing** for encoderDefApply and encoderDefPending - the pane's second Apply button
#      and its not-applied-yet label were retired on 2026-12-09, and a deleteLater'd ghost stays findable for
#      the dialog's life, so their absence is asserted, not assumed (AGENTS 8 rule 3, 9.5).
#      This is the doubled bottom row of the 2026-11-24 screenshot: a nested layout added with
#      addLayout() is a QLayoutItem with no widget, so the old teardown hid nothing and Qt deleted none of
#      the previous run's buttons - every pick left another row painted on the column;
#   5. the grabs have real pixels, and OBS closed itself with no crash report and no leaked object;
#   6. the edit path, driven through the form's own signal chain: the probe writes the Bitrate row of the
#      selected definition (field: - the form's fields carry no object name), reads it back, and the number is
#      still there (the report of 2026-11-24: "as soon as I try to change anything it snaps back to what it was
#      before", the form's Changed signal rebuilding the column from the stored def); the pane's own witness
#      says form_edited='yes'; the **list row prints the new bitrate with no press between the write and the
#      read** (the staging is the signal's job now, AGENTS 9.12); the commit leaves the number standing; and a
#      form-build line count catches the rebuild loop that killed the app of heap corruption, 0xc0000374.
#
#   7. the geometry the eye cannot settle: the form's rect against the top of its own button row and the row
#      against the delete-reason line below it, both asserted at 0 overlap. The report of 2026-11-24 was
#      exactly this ("make a copy and delete, they still clip over the color range box"), measured 9 px on this
#      fixture and ~54 px on twitch_test_provider: the view pinned its height to its content - the shared
#      builder's setScrolling(false) turns into setMinimumHeight(form height) on every refresh, and an explicit
#      minimum beats any size policy - so the column's layout pushed the rows placed after it up under it.
#   8. the height budget of that column, spent (rounds 63-64): the attribution block of a multi-sentence row
#      shows its first sentence and a disclosure toggle that opens the rest in place, and the property form has
#      **no viewport** - the defs list sits above the fields, so the form's rect is its content height and the
#      rows under it keep their space. The block above a form is its height budget (AGENTS 9.18), and a form in
#      a fixed-height side column is the shape that produced all three reports.
#   9. the defs list is tall enough that a rendition is picked without scrolling it (round 65).
#   9. the defs list is tall enough that a rendition is picked without scrolling it (round 65).
#  10. the shape row above the plugin's fields (rounds 66-67): the **encoder** by its display name and the
#      Rescale Output trio - the downscale **filter**, the **size**, the **frame rate** - as the dropdowns of
#      the advanced streaming tab, their lists computed from the canvas and from the frame rate OBS is really
#      running (the user's request of 2026-11-24). Asserted on the widgets: the row exists once and paints
#      above the form with 0 overlap; each list is printed by its combo - the size list the canvas divided by
#      the advanced output's factors, the rate list the session rate divided by an integer, the filter list the
#      Video tab's seven with the OBS_SCALE_* spelling each entry carries - and the sentence under the row
#      agrees with the head entry's own numbers; every pick lands on the entry's **data**, not on its words; a
#      size the list cannot offer goes in as **typed** text and is spoken as above the canvas, on the box's
#      tooltip and in the sentence, in the words the log prints; a codec swap is announced with both ids and
#      the settings that go with the old codec, and the rebuilt combo and the list row carry the new one; and
#      encoders.json - the file the resolver reads - carries the size, the filter, the rate as the exact pair of
#      the session rate over the divisor picked, the new type, the dropped settings of the swapped def and the
#      kept settings of the def whose codec did not move. The wire half of these fields is
#      t53-def-shape-on-the-wire.
#  11. the **color trio** in one row, under the Rescale Output row (round 68): Color Format, Color Space and
#      Color Range are three of the encoder form's rows, and the request of 2026-11-25 is to put them on one
#      line, move that line up, and print the text **beside** each box in a word short enough for the row to
#      stay one line high. Asserted: exactly one box of each (the form's own rows are skipped, not left behind),
#      the three tops agreeing within 4 px and their lefts in the order asked, the row inside the form and no
#      wider than it, its top clearing the rescale box and painting over nothing; each cell's label visible, on
#      its box's middle, to its left and not under it, printing the locale's short word **as the rundir's copy
#      of the file says it** and the field's own description as its tooltip; the three writes read back from the
#      boxes (the text beside the box is the address `field:` walks into a grouped row's cells), and each picked
#      entry's **data** - read off the printed list, never a remembered enum value - in encoders.json.

. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the probe runs in-process, so it needs the rundir binary"
	pg_verdict 't69-def-attribution'
	exit $global:PGCODE
}

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t69'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

# One def per attribution class. The ids are the ones the reference files name, so "who uses it" is a fact of
# the fixture and not of a previous run: def-card is card b's video slot, def-rec is the recorder's, def-free
# is nobody's, and the two provider rows belong to card a's ladder.
$poolJson = @'
{
  "version": 1,
  "defs": [
    { "id": "def-mirror-1080", "label": "1080p60 provider a", "kind": "video", "type": "obs_x264",
      "origin": "provider:a", "provider_row": "1080p60", "canvas_index": 0,
      "width": 1920, "height": 1080, "framerate": { "numerator": 60, "denominator": 1 },
      "settings": { "bitrate": 6000, "rate_control": "CBR" } },
    { "id": "def-mirror-720", "label": "720p30 provider a", "kind": "video", "type": "obs_x264",
      "origin": "provider:a", "provider_row": "720p30", "canvas_index": 0,
      "width": 1280, "height": 720, "framerate": { "numerator": 30, "denominator": 1 },
      "settings": { "bitrate": 2500, "rate_control": "CBR" } },
    { "id": "def-card", "label": "card b video", "kind": "video", "type": "obs_x264", "origin": "user",
      "canvas_index": 0, "settings": { "bitrate": 4500, "rate_control": "CBR" } },
    { "id": "def-rec", "label": "recorder video", "kind": "video", "type": "obs_x264", "origin": "user",
      "canvas_index": 0, "settings": { "bitrate": 8000, "rate_control": "CBR" } },
    { "id": "def-free", "label": "nothing names me", "kind": "video", "type": "obs_x264", "origin": "user",
      "canvas_index": 0, "settings": { "bitrate": 1200, "rate_control": "CBR" } },
    { "id": "def-swap", "label": "swap my codec", "kind": "video", "type": "obs_x264", "origin": "user",
      "canvas_index": 0, "settings": { "bitrate": 7777, "rate_control": "CBR" } }
  ]
}
'@

$profile = 'pregate-t69-attr'
[void](pg_install_profile -Name $profile -Destinations 2)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile

# streamEncoder.json is still the profile's shared encoder: StreamingDestinations::profileStreamEncoder()
# seeds from this file plus [AdvOut]/Encoder the connection of every card that names no definition. What it no
# longer owns is a row of the definitions list - the "profile_stream_video" alias is retired and swept - so the
# file is written to keep that fallback real, and no step visits a pool row for it.
[System.IO.File]::WriteAllText((Join-Path $dir 'streamEncoder.json'),
	'{"version": 1, "name": "obs_x264", "bitrate": 6000, "rate_control": "CBR"}')
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), $poolJson)
# Card b's video slot names def-card: the slot is a wire position (AGENTS 9.13), which is what makes the def
# the encode and what stops the ladder fetch from replacing it (AGENTS 9.11's precedence).
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_b.json'),
	'{"version": 1, "video": ["def-card"], "audio": []}')
# Card a's ladder CLAIM, without which the two mirror rows above are not mirrors at all. An origin tag is not
# what makes a def somebody's: a fetch that matched a rendition onto a def that already existed keeps that
# def's original origin, often another card's (EncoderRefs::renditions' comment, measured 2026-12-19 - card b
# reusing five of card a's renditions). The claim is the `renditions` list, and the pane reads it through
# OBSBasicSettings::DestinationClaimingRendition, so a fixture that wrote the tag and no list described an
# ORPHAN and the mirror row's delete label - chosen by `deletable` (OBSBasicSettings_EncoderPool.cpp) - came
# out as the orphan's, which is the `encoderDefDeleteHint` this case does not ask for at step 'reason-mirror'.
# `video` stays empty on purpose: a ladder arms the video, so migrateSharedCardsToOwnDefs leaves the list
# empty for this card (AGENTS 9.13) and the fixture is stable across loads.
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_a.json'),
	'{"version": 1, "video": [], "audio": [], "renditions": ["def-mirror-1080", "def-mirror-720"]}')
[System.IO.File]::WriteAllText((Join-Path $dir 'recording_encoder.json'),
	'{"version": 1, "video": ["def-rec"], "audio": []}')

# Every row of the list is visited and its attribution block printed: the row order is the pool's, so the
# assertions read the union of the six answers and never depend on which row landed where. The find: steps
# name the two delete-reason labels on the row whose answer is theirs, and the geometry dump runs after six
# rebuilds of the column - which is where a leaked button row shows up.
$steps = @(
	'page:output', 'tab:0',
	'click:encoderDefsToggle', 'delay:500',
	'pick:encoderDefsList:0', 'delay:400', 'label:encoderDefAttribution:r0',
	'pick:encoderDefsList:1', 'delay:400', 'label:encoderDefAttribution:r1',
	'find:encoderDefDeleteReason:reason-mirror',
	# 8. The height budget (rounds 63-64): a multi-sentence attribution shows its **first** sentence and a
	#    disclosure toggle, because the block above the property form is the form's height budget (AGENTS 9.18)
	#    - and the form is no longer in a viewport at all, so the budget question is settled at the layout.
	#    Collapsed and expanded are two geometry dumps; the toggle's own text is read twice, which is how the
	#    swap is scored on a widget rather than on a label whose multi-line text splits across log records.
	'label:encoderDefAttribution:collapsed', 'label:encoderDefAttributionMore:toggle-collapsed',
	'geom:collapsed',
	'click:encoderDefAttributionMore', 'delay:400',
	'label:encoderDefAttribution:expanded', 'label:encoderDefAttributionMore:toggle-expanded', 'geom:expanded',
	'pick:encoderDefsList:2', 'delay:400', 'label:encoderDefAttribution:r2',
	'pick:encoderDefsList:3', 'delay:400', 'label:encoderDefAttribution:r3',
	'pick:encoderDefsList:4', 'delay:400', 'label:encoderDefAttribution:r4',
	'find:encoderDefDeleteHint:reason-free',
	# There is no seventh row to visit, and this is where the case's first run (2026-12-11) said MISS. The
	# pool used to carry the profile's shared encode as a definition of its own under the fixed id
	# "profile_stream_video"; that class is retired - StreamingDestinations names it retired_profile_def_id
	# and migrateProfileAliasRefs sweeps it out of encoders.json, because an entry rebuilt from
	# streamEncoder.json on every load was not a definition anyone created and could not be deleted
	# (AGENTS 9.5). The six fixture rows are the whole list, and the header's promise that every row of it is
	# visited is kept by reading row 5 here - the row whose codec is later swapped, whose attribution nothing
	# used to print.
	'pick:encoderDefsList:5', 'delay:400', 'label:encoderDefAttribution:r5',
	# 7. The edit path, driven through the form's own signal chain. The fields the form builds from the
	#    plugin's obs_properties_t carry no object name, so the probe addresses the row by the label the
	#    user reads (`field:`). This is the sequence the report of 2026-11-24 died in: the write snapped back
	#    as it was made. Row 4 is def-free (the stored bitrate 1200, named by nothing). The number has to
	#    reach the **list row** with no press between the write and the read - the pane's own "Apply to
	#    definition" was retired on 2026-12-09, and the row is the pool's surface (AGENTS 9.13).
	'pick:encoderDefsList:4', 'delay:600',
	'field:encoderDefView:Bitrate',
	'field:encoderDefView:Bitrate=4321',
	'delay:600', 'field:encoderDefView:Bitrate', 'defpane:encoderDefsList',
	'field:encoderDefView:Bitrate', 'row:encoderDefsList:after-field',
	# 10. The shape row (round 66) - the encoder, the size and the frame rate, above the plugin's fields.
	#     The same row 4, whose stored shape is "nothing" (no width, no height, no framerate key): write
	#     640x360 at 15/1 and read the sentence under the row name them; go over the canvas (1920x1080 on a
	#     1280x720 session) and read the refusal spoken; come back to the size that fits and stage it. The
	#     codec swap runs on row 5 - the definition no slot and no recorder names, so Apply asks no question -
	#     obs_x264 -> obs_x265: the note names both codecs and the settings drop, the rebuilt form is the new
	#     codec's field set, and the list row says which encoder it is now. The last step is the dialog's
	#     Apply (not Cancel), so encoders.json carries the staged definitions and the case reads the file the
	#     resolver reads (AGENTS 9.14: the artifact, not the call).
	# 10. The shape row (round 67) - the encoder by name, and the Rescale Output trio (filter, size,
	#     rate) above the plugin's fields. Row 4's stored shape is "nothing", so its three dropdowns open
	#     on their head entries; pick 640x360 at the divisor-2 rate with Lanczos, go over the canvas by
	#     typing a size the list cannot offer (1920x1080 on a 1280x720 session), come back and stage it.
	'label:encoderDefType:codec-row4', 'label:encoderDefShapeNote:note-row4',
	'label:encoderDefRes:res-open', 'label:encoderDefFps:fps-open', 'label:encoderDefScale:scale-open',
	'combo:encoderDefRes:640x360', 'delay:400', 'label:encoderDefScale:scale-downscale',
	'combo:encoderDefFps:15', 'combo:encoderDefScale:OBS_SCALE_LANCZOS',
	'label:encoderDefShapeNote:note-shape',
	'combo:encoderDefRes:1920x1080',
	'label:encoderDefShapeNote:note-over', 'label:encoderDefRes:res-over',
	'combo:encoderDefRes:640x360',
	# 11. The color trio (round 68): the encoder form's Color Format / Color Space / Color Range lists as ONE
	#     row, hoisted to the top of the form, i.e. directly under the Rescale Output row. The boxes are the
	#     form's own widgets (libobs adds them for every video encoder) and they carry object names now, so the
	#     row is measured as geometry and written as a field, on the row whose codec stays obs_x264.
	'label:color_formatEncProp:color-open', 'label:color_spaceEncProp:color-space-open',
	'label:color_rangeEncProp:color-range-open',
	'label:color_formatEncPropLabel:label-format', 'label:color_spaceEncPropLabel:label-space',
	'label:color_rangeEncPropLabel:label-range',
	#     The write's address is the text **beside** the box - the short word the page prints, which is what a
	#     person reads and types, and what `field:` matches against a grouped row's cell.
	'field:encoderDefView:Space=sRGB', 'field:encoderDefView:Range=Full', 'field:encoderDefView:Format=I444',
	'delay:400',
	'field:encoderDefView:Space', 'field:encoderDefView:Range', 'field:encoderDefView:Format',
	'find:encoderDefColorRow:colorrow',
	'defpane:encoderDefsList', 'delay:300', 'row:encoderDefsList:after-shape',
	# The codec swap runs on row 5 (def-swap) - the definition no slot and no recorder names. That matters:
	# AskEncoderDefFanOut opens a modal box for a def that ANY consumer names (the recorder counts), and
	# click: runs synchronously - the first run of round 66 pressed Apply on the recorder's def, the box
	# opened inside the click, and the step chain froze there until the scripted quit closed the app.
	'pick:encoderDefsList:5', 'delay:600', 'find:encoderDefDeleteHint:reason-swap',
	'label:encoderDefType:codec-row5-before',
	# The pick stages on its own signal and queues the rebuild that builds the new codec's field set -
	# there is no second press to wait for, so the delay covers the deferred rebuild alone.
	'combo:encoderDefType:obs_x265', 'delay:1500', 'label:encoderDefShapeNote:note-codec',
	'label:encoderDefType:codec-row5-after', 'row:encoderDefsList:after-codec',
	# 12. "Add video encoder…" asks for a name only (round 69). The click is queued - the first run of this
	#     section pressed the button synchronously and parked the step chain inside QInputDialog::getText,
	#     which runs its nested event loop inside the handler, exactly as the fan-out box did in round 66.
	'click:encoderDefsAddVideo', 'delay:600',
	'dialog:text=g69 name only', 'delay:1200',
	'label:encoderDefType:name-only-codec', 'data:encoderDefsList:6', 'geom:nameonly',
	'delay:1000', 'geom:attr', 'defpane:encoderDefsList', 'grab:attr', 'win:attr-win',
	'apply'
) -join ','

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names

$env:OBS_PREGATE_UIPROBE = $shots
$env:OBS_PREGATE_UISTEPS = $steps
# settings@3 opens the dialog through the menu action; the last step is the dialog's **Apply** (round 66): the
# pane stages and Apply is what writes encoders.json, which is what the case then reads - the artifact the
# resolver reads, not a log line about an intent (AGENTS 9.14). The step chain ends with the dialog, so every
# read of the run sits before it. quit@95 runs the real shutdown, so the verdict sits on a session that closed
# (AGENTS 3: never finish a run by killing OBS) - and it has to sit past the chain: 77 steps of 300..1200 ms run
# to ~75 s, and the first run of round 66 had quit@45 fire mid-chain, which closed the app at step 68 and cost
# the case its last nine steps, its geometry dump and its grabs (a scripted quit that outruns the chain is a
# verdict on a run that never finished, so the number is derived from the step list, not remembered).
# The number comes from the step list, as the note above insists, and not from memory. Its constants come from
# this case's own measured run, not from the probe's timer: 93 steps took 56.7 s (14:37:50.6 to 14:38:47.3),
# i.e. 0.61 s per step - the 300 ms interval plus the work the step itself does and the deferred rebuild pass a
# pick queues behind it. Costing a step at its 300 ms timer is what made the first version of this line fire the
# quit at t+57 s, five seconds before step 93 ran, and turn one timing fact into eleven reds. So: 700 ms per
# step, a delay: step costs at least that much too, a page:/tab: switch 1200 ms, plus the 3 s the dialog's open
# costs and a 25 s margin for Apply's write and a shutdown that must not be killed (AGENTS 3).
$chainMs = 0
$stepCount = ($steps -split ',').Count
foreach ($one in ($steps -split ',')) {
	if ($one -match '^delay:(\d+)$') { $chainMs += [Math]::Max(700, [int]$Matches[1]) }
	elseif ($one -match '^(page|tab):') { $chainMs += 1200 }
	else { $chainMs += 700 }
}
$quitAt = [Math]::Ceiling((3000 + $chainMs + 25000) / 1000.0)
pg_say "  note  chain: $stepCount steps, modelled $chainMs ms, quit scheduled at $quitAt s"
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions ('settings@3,quit@' + $quitAt)
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$exited = pg_wait_self_exit $proc 170
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name 't69-attr'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't69-def-attribution'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)

# The quit must not outrun the chain, and that is now a check rather than something the number above is trusted
# to get right: a scripted quit that lands mid-chain closes the app under a widget a later step is about to
# measure, and every one of those steps then reports the state of a run that never happened (measured on this
# round's first run: quit at t+57 s, step 93/93 at t+62 s, and the geometry dump of a form being destroyed took
# the case's overlap check with it). The probe prints its own completion line and the runner prints the quit, so
# the two timestamps in the log are the witness - and both are printed into the message, because an empty value
# is how a broken reader hides (AGENTS 8 rule 9).
$chainLines = $text -split "`n"
$doneLine = @($chainLines | Where-Object { $_ -match 'pregate-ui done: ' }) | Select-Object -First 1
$quitLine = @($chainLines | Where-Object { $_ -match "pregate: running 'quit'" }) | Select-Object -First 1
$doneCount = if ($doneLine) { [int]([regex]::Match($doneLine, 'done: (\d+) step').Groups[1].Value) } else { -1 }
pg_check ($doneCount -eq $stepCount) "the probe ran every step of its script (done says $doneCount, the script has $stepCount)"
$doneStamp = if ($doneLine) { [regex]::Match($doneLine, '\d\d:\d\d:\d\d\.\d+').Value } else { 'ABSENT' }
$quitStamp = if ($quitLine) { [regex]::Match($quitLine, '\d\d:\d\d:\d\d\.\d+').Value } else { 'ABSENT' }
pg_check ($doneStamp -ne 'ABSENT' -and $quitStamp -ne 'ABSENT' -and ($doneStamp.CompareTo($quitStamp) -lt 0)) `
	"the chain finished before the quit closed the app (done at $doneStamp, quit at $quitStamp)"

$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited


# 1. The probe ran, and every step found its widget.
pg_check ($text -match 'pregate-ui armed') 'the UI probe armed (OBS_PREGATE_UIPROBE reached the dialog)'
$stepCount = $steps.Split(',').Count
pg_check ($text -match "pregate-ui step: $stepCount/$stepCount") `
	"the step script ran through its last step ($stepCount steps)"
$misses = @([regex]::Matches($text, '(?m)^.*pregate-ui MISS: .*$'))
pg_check ($misses.Count -eq 0) ('no step missed (' + $misses.Count + ': ' +
	(($misses | ForEach-Object { $_.Value.Trim() }) -join ' | ') + ')')

# 2. Every attribution class is stated, in the union of the six rows' answers. The visible block carries the
#    short sentences and the tooltip the whole text, which label: prints as full= - and a multi-line tooltip
#    is split across log records (the probe's own trap, README), so both are searched in the whole text.
foreach ($pair in @(
	@('the shared encode', 'shared encode'),
	@('the ladder row and its label', 'ladder, row 1080p60'),
	@('that a ladder row definition encodes on this card', 'These numbers encode'),
	@('the route of these numbers to other cards', 'override mode'),
	@('the route in full (tooltip)', 'Upload section'),
	@('the recorder', 'The recorder also uses this definition'),
	@('the free definition', 'safe to delete'))) {
	pg_check ($text -match [regex]::Escape($pair[1])) `
		("the attribution states " + $pair[0] + " (looking for '" + $pair[1] + "')")
}

# 3. The pane resolves the row it shows, and its detail column is the built form - not the empty-list hint.
$dp = [regex]::Match($text, '(?m)^.*pregate-ui defpane: (.*)$')
pg_check ($dp.Success) 'the pool pane reported its own state (defpane: pane 0)'
$dl = $dp.Groups[1].Value.Trim()
pg_check ($dl -notmatch 'resolves=NO') "the selected definition resolves in the pool ($dl)"
$items = [regex]::Match($dl, 'detailItems=(\d+)')
pg_check ($items.Success -and [int]$items.Groups[1].Value -ge 6) ("the detail column renders header, meta," +
	" attribution, fields, buttons and the reason (detailItems=" +
	$(if ($items.Success) { $items.Groups[1].Value } else { 'none' }) + ", expected 6)")

# 4. No ghost: the teardown hides what it replaces, so the dump names each of the column's own widgets once.
#    Six picks ran before this dump; the shape that shipped (a nested addLayout() row) left one visible copy
#    of Apply/Copy/Delete per pick, and the page read as a doubled bottom bar.
$geom = @([regex]::Matches($text, '(?m)^.*pregate-ui GEOM attr \| (.*)$') |
	ForEach-Object { $_.Groups[1].Value.Trim() })
pg_check ($geom.Count -gt 0) 'the attr geometry dump exists'
foreach ($name in @('encoderDefsList', 'encoderDefView', 'encoderDefButtons',
		    'encoderDefCopy', 'encoderDefDelete', 'encoderDefAttribution')) {
	$seen = @($geom | Where-Object { (($_ -split '\s+')[1]) -eq $name })
	pg_check ($seen.Count -eq 1) ("the detail column holds exactly one '$name' after six rebuilds" +
		" ($($seen.Count))")
}
# A retired widget is retired in the dump as well: neither name may answer at all, visible or hidden. A
# deleteLater'd ghost stays findable for the dialog's whole life (AGENTS 8 rule 3), and "the button is gone"
# is the kind of claim a suite should refuse to take on trust (AGENTS 9.5).
foreach ($gone in @('encoderDefApply', 'encoderDefPending')) {
	$ghosts = @($geom | Where-Object { (($_ -split '\s+')[1]) -eq $gone })
	pg_check ($ghosts.Count -eq 0) ("the retired '$gone' answers nowhere in the column ($($ghosts.Count))")
}

# 5. The grabs exist with real pixels.
$grabbed = @([regex]::Matches($text, 'pregate-ui (?:grab|shot|win): wrote (\S+\.png)'))
pg_check ($grabbed.Count -ge 2) "the probe wrote its grabs ($($grabbed.Count))"
$paths = @($grabbed | ForEach-Object { $_.Groups[1].Value })
$missing = @($paths | Where-Object { -not (Test-Path -LiteralPath $_) })
pg_check ($missing.Count -eq 0) "every logged grab file exists ($($missing -join ', '))"
$tiny = @($paths | Where-Object {
	(Test-Path -LiteralPath $_) -and ((Get-Item -LiteralPath $_).Length -lt 1000)
})
pg_check ($tiny.Count -eq 0) "no grab is an empty pixmap ($($tiny -join ', '))"

# 6. The edit path: the write lands in the form and stays there, **and the pool gains it without a press** -
#    the list row prints the new number while the dialog is still open and untouched. This is the sequence of
#    the report of 2026-11-24: every field snapped back as it was edited (the form's own Changed signal
#    rebuilt the column from the stored definition), and the pane's Apply ended the process with heap
#    corruption - 0xc0000374, bfree() on the text obs_data_get_json allocates with malloc. Both buttons are
#    gone now; the signal is the only staging surface (AGENTS 9.12).
$lines = [System.IO.File]::ReadAllLines($log.FullName)
$writeAt = -1
for ($i = 0; $i -lt $lines.Count; $i++) {
	if ($lines[$i] -match "field: 'encoderDefView' row 'Bitrate' set 1200 -> '4321'") { $writeAt = $i; break }
}
pg_check ($writeAt -ge 0) "the probe wrote the form's Bitrate row (no set note in the log)"
if ($writeAt -ge 0) {
	# The commit is the dialog's Apply, the last step of the chain: it is the line that separates "the
	# model has it" from "the profile has it", so the reads before it are the ones this case scores.
	$applyAt = -1
	for ($i = $writeAt; $i -lt $lines.Count; $i++) {
		if ($lines[$i] -match "step: \d+/\d+ 'apply'") { $applyAt = $i; break }
	}
	pg_check ($applyAt -ge 0) 'the Settings Apply step ran, so the chain outlived the write'
	$reads = [System.Collections.Generic.List[object]]::new()
	for ($i = $writeAt + 1; $i -lt $lines.Count; $i++) {
		if ($lines[$i] -match "field: 'encoderDefView' row 'Bitrate' = '(\d+)'") {
			$reads.Add([pscustomobject]@{ at = $i; value = $Matches[1]; before = ($applyAt -lt 0 -or $i -lt $applyAt) })
		}
	}
	$between = @($reads | Where-Object { $_.before })
	pg_check ($between.Count -ge 1) 'the form was read back after the write'
	pg_check (@($between | Where-Object { $_.value -ne '4321' }).Count -eq 0) (
		'the edit survives: no read of the form after the write answers with the stored value (' +
		(($between | ForEach-Object { $_.value }) -join ', ') + ')')
	# There is deliberately no read of the form after the commit here. `apply` is the script's last step and
	# it is the dialog's accept(), which CLOSES the dialog - so no step can address a widget of a dialog that
	# is gone, and the check that demanded one ("the commit left the number standing") stood red on this
	# case's first complete run while the number was in fact committed. The commit is scored on the artifact
	# the resolver reads, beside the other file checks, below (AGENTS 9.14).
}
# The pane states its own uncommitted state on the witness the probe prints (AGENTS 9.12: a value edit
# restates, it does not rebuild). The QLabel that used to carry this sentence was retired with the pane's
# Apply button on 2026-12-09 - the flag behind it is per pane now, and this is the channel that reads it.
pg_check ($text -match "defpane: pane \d+ [^\r\n]*form_edited='yes'") `
	'the pane reports that its form holds work the profile does not, after an edit by the user'
# The list row is the pool's own answer, and it moved **with no press in between**: its compact line carries
# the definition's bitrate, so this scores the staging on the widget the pool feeds, not on a log line about
# an intent (AGENTS 9.14).
pg_check ($text -match '4321 kb/s') 'the list row carries the bitrate a field was typed into, before any press'
# A rebuild loop is loud in the log: the shared property form logs one "Unknown property combobox-editable"
# for every property of every form it builds. Six picks and one Apply build a handful of forms; the failing
# session of 2026-11-24 logged 139 of these lines in 200 ms - one form per event-loop turn, each pass tearing
# down the column the previous one had built.
$storm = @([regex]::Matches($text, 'Unknown property combobox-editable')).Count
pg_say "  note  property-form build lines in the log: $storm (a rebuild loop runs into the hundreds)"
pg_check ($storm -lt 60) "no def-pane rebuild loop ($storm lines, ceiling 60)"

# The form's rect against the top of its own button row - printed **and** asserted. The overlap is the number
# the report of 2026-11-24 was about ("make a copy and delete, they still clip over the color range box"):
# 9 px on this fixture and ~54 px on twitch_test_provider before the fix, because the view's minimum height
# was the full form (CreateEncoderPropertyView's setScrolling(false) -> setMinimumHeight(content) on every
# refresh) and the column's layout honoured it by pushing the rows placed after the view up under it. 0 is the
# contract: the form is a scroll area, and the actions and the reason line are its own rows.
# Cast, not just collect: an empty pipeline yields $null, and [regex]::Match($null, …) throws a
# ParentContainsErrorRecordException that ends the case before its own verdict - which is how this case's first
# run turned one missing dump line into an ERROR and lost every check after it (AGENTS 8 rule 9: the reader is
# the suspect when the value prints empty). An empty string matches nothing, and the guards below already know
# how to report that as a FAIL with its evidence.
$viewLine = [string](@($geom | Where-Object { (($_ -split '\s+')[1]) -eq 'encoderDefView' }) |
	Select-Object -First 1)
$btnLine = [string](@($geom | Where-Object { (($_ -split '\s+')[1]) -eq 'encoderDefButtons' }) |
	Select-Object -First 1)
$whyLine = [string](@($geom | Where-Object { (($_ -split '\s+')[1]) -match '^encoderDefDelete(Reason|Hint)$' }) |
	Select-Object -First 1)
if (-not ($viewLine -and $btnLine)) {
	pg_check $false 'the geometry dump names the form and its button row'
} else {
	$vm = [regex]::Match($viewLine, 'geo=\(\s*(\d+),\s*(\d+)\s+(\d+)x\s*(\d+)\)')
	$bm = [regex]::Match($btnLine, 'geo=\(\s*(\d+),\s*(\d+)\s+(\d+)x\s*(\d+)\)')
	if (-not ($vm.Success -and $bm.Success)) {
		pg_check $false 'both geometry lines carry a geo=(x y WxH) rect'
	} else {
		$viewBottom = [int]$vm.Groups[2].Value + [int]$vm.Groups[4].Value
		$btnTop = [int]$bm.Groups[2].Value
		$overlap = [Math]::Max(0, $viewBottom - $btnTop)
		pg_say ("  form " + $vm.Groups[3].Value.Trim() + "x" + $vm.Groups[4].Value.Trim() +
			" ends at y=$viewBottom; its button row starts at y=$btnTop (overlap=$overlap px)")
		pg_check ($overlap -eq 0) "the def form leaves its own rows their space (overlap $overlap px)"
		if ($whyLine) {
			$wm = [regex]::Match($whyLine, 'geo=\(\s*(\d+),\s*(\d+)\s+(\d+)x\s*(\d+)\)')
			if ($wm.Success) {
				$whyTop = [int]$wm.Groups[2].Value
				$btnBottom = $btnTop + [int]$bm.Groups[4].Value
				$stack = [Math]::Max(0, $btnBottom - $whyTop)
				pg_say "  button row ends at y=$btnBottom; the reason line starts at y=$whyTop (overlap=$stack px)"
				pg_check ($stack -eq 0) "the button row leaves the reason line its space (overlap $stack px)"
			}
		}
	}
}
# 8. The height budget. A def with several attribution sentences shows **one** of them plus a disclosure
#    toggle, and the toggle opens the rest in place - because the block above the scroll area IS the form's
#    height budget (AGENTS 9.18). The report of 2026-11-24, right after the overlap was fixed: "the area with
#    the settings where you added the scrolling is too tiny". Measured on twitch_test_provider: the four
#    sentences of a ladder row wrapped to 90 px of a 538 px column, header and meta took 51 px, the action row
#    and the delete-reason sentence 60 px, and the NVENC property form was left with 123 px of the 360 px it
#    wants. One sentence is 17 px, so the form gets the rest.
function Get-GeomLine($dump, $name, $visibleOnly = $false) {
	# A rebuilt detail column leaves the previous row's widgets alive and **hidden** (AGENTS 8 rule 3), so a
	# name can answer from a ghost. The height-budget assertions are about the row the user is looking at,
	# which is the visible one.
	$rows = @($dump | Where-Object { (($_ -split '\s+')[1]) -eq $name })
	if ($visibleOnly) {
		$rows = @($rows | Where-Object { $_ -notmatch 'HIDDEN' })
	}
	$rows | Select-Object -First 1
}
$collapsed = @([regex]::Matches($text, '(?m)^.*pregate-ui GEOM collapsed \| (.*)$') |
	ForEach-Object { $_.Groups[1].Value.Trim() })
$expanded = @([regex]::Matches($text, '(?m)^.*pregate-ui GEOM expanded \| (.*)$') |
	ForEach-Object { $_.Groups[1].Value.Trim() })
pg_check ($collapsed.Count -gt 0 -and $expanded.Count -gt 0) (
	"both height-budget dumps exist (collapsed=$($collapsed.Count) expanded=$($expanded.Count))")
$toggle = Get-GeomLine $collapsed 'encoderDefAttributionMore' $true
pg_check ([bool]$toggle) 'a multi-sentence row carries the disclosure toggle (encoderDefAttributionMore)'
# The toggle's two states, read off the widget and not off a side effect: `label:` on a QToolButton answers
# with its text (the probe gained that branch this round - it used to print "(no text: a QToolButton shows no
# text of its own)", and the assertions below passed by matching the tooltip and the click line, which is a
# green over a state that was never measured).
pg_check ($text -match "encoderDefAttributionMore'[^`n]*text='Show all") `
	'the collapsed toggle offers the rest of the sentences'
pg_check ($text -match "encoderDefAttributionMore'[^`n]*text='Show only the first") `
	'the expanded toggle offers the collapse back'
$attrToggles = @($geom | Where-Object {
		(($_ -split '\s+')[1]) -eq 'encoderDefAttributionMore' -and $_ -notmatch 'HIDDEN'
	})
pg_check ($attrToggles.Count -eq 0) (
	"the one-sentence row offers no toggle - the disclosure is per row, not a permanent row of the column" +
	" ($($attrToggles.Count))")
$ch = [regex]::Match((Get-GeomLine $collapsed 'encoderDefAttribution'), 'geo=\(\s*\d+,\s*\d+\s+\d+x\s*(\d+)\)')
$eh = [regex]::Match((Get-GeomLine $expanded 'encoderDefAttribution'), 'geo=\(\s*\d+,\s*\d+\s+\d+x\s*(\d+)\)')
if (-not ($ch.Success -and $eh.Success)) {
	pg_check $false "both dumps carry the attribution block's rect"
} else {
	$chH = [int]$ch.Groups[1].Value
	$ehH = [int]$eh.Groups[1].Value
	pg_say "  attribution block: collapsed=${chH}px expanded=${ehH}px (one sentence visible of four)"
	pg_check ($chH -le 40) "the collapsed block costs one sentence (${chH}px, ceiling 40)"
	pg_check ($ehH -gt $chH) "the toggle opens the rest in place (${chH}px -> ${ehH}px)"
}
# And the form is the one that profits: it has **no viewport** - the pane puts the defs list above the fields,
# so the form is painted at its content height and the pair above is the contract that keeps the rows under it
# out of its rect. The dump is taken on the row whose codec was swapped to obs_x265, so the field set is the new
# codec's; either way the form's rect must equal its content hint: a rect shorter than the hint means a scroll
# area came back, which is the shape the user rejected twice ("too tiny", then "clips again ... remove the
# scrolling completely").
$vh = [regex]::Match($viewLine, 'geo=\(\s*\d+,\s*\d+\s+\d+x\s*(\d+)\).*hint=\(\s*\d+,\s*(\d+)\)')
if ($vh.Success) {
	$formH = [int]$vh.Groups[1].Value
	$hintH = [int]$vh.Groups[2].Value
	pg_say "  form rect ${formH}px tall, its content hint ${hintH}px (no viewport: the two must agree)"
	pg_check ($formH -ge $hintH) "the form paints every field it has - no viewport, no scroll (${formH}px >= ${hintH}px)"
} else {
	pg_check $false 'the geometry dump carries the form rect and its size hint'
}
# 9. The list's floor (round 65): 3x the 72 px the stack opened with, because picking a rendition out of the
#    list must not scroll the list. 216 px is 7 one-line rows (28 px each) - the whole definition list of a
#    real ladder profile (the twitch3 card: 7 defs).
$listLine = Get-GeomLine $geom 'encoderDefsList' $true
if (-not $listLine) {
	pg_check $false 'the defs list answers the geometry dump by name'
} else {
	$lm = [regex]::Match($listLine, 'geo=\(\s*\d+,\s*\d+\s+(\d+)x\s*(\d+)\)')
	if (-not $lm.Success) {
		pg_check $false 'the geometry dump carries the defs list rect'
	} else {
		$listW = [int]$lm.Groups[1].Value
		$listH = [int]$lm.Groups[2].Value
		pg_say "  defs list ${listW}x${listH} (floor 216px = 3x72: the 7 one-line rows of a ladder profile)"
		pg_check ($listH -ge 216) "the defs list is at least its 216px floor (${listH}px)"
	}
}
# 10. The shape row (round 66): the encoder, the resolution and the frame rate, above the plugin's fields.
#     The request of 2026-11-24: "I need Encoder over the Rate Control config Box, so I can change between
#     nvenc, x264, qsv and so on. Then I need over color format a resolution and FPS box, so I can change that
#     for the rendition." The widgets are legal because the consumers exist (AGENTS 9.14): def->type is the first
#     argument of the create call in CreateDestinationVideoEncoder and AcquireSharedEncoder, def->width/height is
#     ApplyEncoderShapeSize's request, def->framerate is EncoderShapeFrameRateDivisor's target - and
#     t53-def-shape-on-the-wire scores all three on the wire (ffprobe of the live path). What this case owns is
#     the pane: the row exists once, sits above the form with no overlap, opens on the codec the definition
#     names, takes the numbers without snapping back, says the over-canvas refusal out loud, swaps the codec's
#     field set and its settings on Apply, and lands every number in encoders.json - the file the resolver reads.
$shapeLine = Get-GeomLine $geom 'encoderDefShape' $true
pg_check ([bool]$shapeLine) 'the shape row answers the geometry dump by name (encoderDefShape)'
foreach ($name in @('encoderDefShape', 'encoderDefType', 'encoderDefResBox', 'encoderDefScale', 'encoderDefRes',
		    'encoderDefFps', 'encoderDefShapeNote')) {
	$seen = @($geom | Where-Object { (($_ -split '\s+')[1]) -eq $name })
	pg_check ($seen.Count -eq 1) ("the detail column holds exactly one '$name' after the eight rebuilds ($($seen.Count))")
}
$shapeNoteLine = Get-GeomLine $geom 'encoderDefShapeNote' $true
if ($shapeNoteLine -match 'WIDE') {
	pg_check $false "the shape sentence does not force the column past the dialog edge ($shapeNoteLine)"
}
if ($shapeLine -and $viewLine) {
	$sm = [regex]::Match($shapeLine, 'geo=\(\s*(\d+),\s*(\d+)\s+(\d+)x\s*(\d+)\)')
	$svm = [regex]::Match($viewLine, 'geo=\(\s*\d+,\s*(\d+)\s+\d+x\s*\d+\)')
	if (-not ($sm.Success -and $svm.Success)) {
		pg_check $false 'the geometry dump carries the shape row rect and the form top'
	} else {
		$shapeBottom = [int]$sm.Groups[2].Value + [int]$sm.Groups[4].Value
		$formTop = [int]$svm.Groups[1].Value
		$shapeOverlap = [Math]::Max(0, $shapeBottom - $formTop)
		pg_say "  shape row ends at y=$shapeBottom; the form starts at y=$formTop (overlap=$shapeOverlap px)"
		pg_check ($shapeOverlap -eq 0) ('the shape row paints above the form, not over it - Rate Control and the' +
			" colour format stay readable ($shapeOverlap px overlap)")
	}
}
# The codec combo: its entry list is the widget's own channel (AGENTS 8 rule 2), so the opening index is
# compared against the entries and the last read is the state after Apply. The reads in the run, in order: the
# opening on row 4, the swap row before the pick, the same row after the combo write, and the row after Apply.
$typeReads = @($lines | Where-Object { $_ -match "label: 'encoderDefType'" })
pg_check ($typeReads.Count -ge 3) ("the encoder combo was read at the opening, before the swap and after it ($($typeReads.Count))")
if ($typeReads.Count -ge 3) {
	$cm = [regex]::Match($typeReads[0], "choices='(\d+) of (\d+): ([^']*)'")
	if (-not $cm.Success) {
		pg_check $false 'the encoder combo printed its entry list (choices=)'
	} else {
		$cur = [int]$cm.Groups[1].Value
		$total = [int]$cm.Groups[2].Value
		$entries = @($cm.Groups[3].Value -split ' \| ')
		pg_say "  encoder combo: $total entries, the definition opens on index $cur ($($entries[$cur]))"
		pg_check ($total -ge 2) "the list offers more than one encoder of the definition's kind ($total)"
		pg_check ($entries[$cur] -match '=obs_x264$') ("a definition opens the combo on the codec it stores, and the" +
			" entry carries the id ($($entries[$cur]))")
		pg_check ($entries[$cur] -notmatch '^\d+:obs_x264=') ("the entry is labelled with the plugin's own name," +
			" not the raw codec id ($($entries[$cur]))")
		$x265 = @($entries | Where-Object { $_ -match '=obs_x265$' })
		pg_check ($x265.Count -eq 1) ("the list offers obs_x265 exactly once, so a swap is offerable to a codec that" +
			" exists ($($x265.Count))")
	}
	# The swap row's own read is the one that answers with the codec the pick staged. The LAST combo read of
	# the run is a different row - the definition the Add made, obs_x264 at its own index - and scraping
	# `$typeReads[-1]` reported "9:x264=obs_x264" over a pane that had rebuilt on x265: the step-84 read, the
	# list row (`'swap my codec · x265 · safe to delete'`) and encoders.json all say x265. A check must name
	# the row its channel belongs to (AGENTS 8 rule 2).
	$swapRead = @($typeReads | Where-Object { $_ -match "text='x265'" }) | Select-Object -Last 1
	# pg_check's first parameter is [bool]: handing it a matched string dies with an argument-transformation
	# error ("System.String cannot be converted to System.Boolean") and the case ends in ERROR, which is a
	# hole - the run reports nothing about the behaviour it drove. Ask the question as a boolean.
	pg_check ([bool]$swapRead) 'a read of the encoder combo answers with the swapped codec (the rebuild shows x265)'
	$lastChoices = if ($swapRead) { [regex]::Match($swapRead, "choices='(\d+) of \d+: ([^']*)'") } else { [regex]::Match('', "choices=''") }
	pg_check ($lastChoices.Success) 'the swap row printed its entry list on the read that answers x265'
	if ($lastChoices.Success) {
		$le = @($lastChoices.Groups[2].Value -split ' \| ')
		$lcur = [int]$lastChoices.Groups[1].Value
		pg_check ($le[$lcur] -match '=obs_x265$') ('after Apply the rebuilt combo sits on the codec the definition' +
			' now carries (' + $le[$lcur] + ')')
		pg_check ($le[$lcur] -notmatch '^\d*:obs_x265=') 'the rebuilt entry reads as a name, not as the raw id'
	}
	# The two channels that carry the swap without a combo dump: the staging line the pane wrote, naming the
	# definition, and the list row the pool feeds.
	pg_check ($text -match "staged the form of definition 'def-swap'") 'the swap was staged, naming the definition'
	# .* and not [^']* : the row's own compact line says "720p30 (the session's)", and an apostrophe inside a
	# value the probe quotes with ' cuts a negated class short (AGENTS 8 rule 9) - the check then reported the
	# row missing while the row was there and correct. The line cannot cross a newline, so . stays inside it.
	pg_check ($text -match "current row 5 of \d+: '.*x265") 'the list row the pool feeds says which encoder the definition is now'
}
# The numbers, picked through the dropdowns' own channel: `combo:` matches by text first and by item data
# second, and the note prints the data - so a pick of "Lanczos (Sharpened scaling, 36 samples)" is scored
# on the OBS_SCALE_LANCZOS the model stores, and not on the words (AGENTS 8 rule 2).
foreach ($pair in @(@('encoderDefRes', "'640x360' data='640x360'"), @('encoderDefFps', "'15' data='2'"),
		    @('encoderDefScale', "data='OBS_SCALE_LANCZOS'"))) {
	pg_check ($text -match ("combo: '" + $pair[0] + "' -> [^`n]*" + [regex]::Escape($pair[1]))) `
		("the probe's pick in " + $pair[0] + " sits on the entry that carries " + $pair[1])
}
# The over-canvas request is a typed size, not an entry: 1920x1080 is no factor of a 1280x720 canvas, so the
# editable box's own path is the one the user's keyboard takes. The note says `(typed)`; the index is the
# slot Qt inserted the new item at (setCurrentText adds a dataless item there and does not move currentIndex,
# so no currentIndexChanged follows a typed size - which is why the box's text, not its entry data, is read).
pg_check ($text -match "combo: 'encoderDefRes' \(typed\) -> '1920x1080'") `
	'the size box accepts a size its list cannot offer, as the advanced output Rescale Output box does'
# The three dropdowns are lists, and their entries are the channel that carries the promise (AGENTS 9.14):
# the size list is the canvas divided by the advanced output's factors, the rate list is the rate OBS is
# really running divided by an integer, and the filter list is the Video tab's seven with the model's own
# spelling. Each is asserted on the printed entries, so a list computed from a remembered canvas or a rate
# that is not the live one fails here instead of on somebody's stream.
$resOpenLine = @($lines | Where-Object { $_ -match "label: 'encoderDefRes'" }) | Select-Object -First 1
$resList = [regex]::Match($resOpenLine, "choices='(.*)' checked='")
pg_check ($resList.Success) 'the size dropdown printed its entry list'
if ($resList.Success) {
	$re = @(($resList.Groups[1].Value -replace '^\d+ of \d+: ', '') -split ' \| ')
	pg_say "  size list: $($re.Count) entries ($($re[0]); $($re[1]))"
	pg_check (($re | Where-Object { $_ -match '^0:.*=0x0$' }).Count -eq 1) `
		'the head entry stores 0x0 - the session canvas, no size named'
	# The head entry names the STATE, not the number - a deliberate move, not a loss: the box is six
	# characters wide, and an entry carrying the canvas read as "Same as the sessio…" (see the comment on
	# EncoderShapeResolutionEntries, which records the change and why AGENTS 9.14's one-sentence rule put
	# the number elsewhere). The canvas this entry means is spoken by the sentence under the row, which
	# this case asserts three checks below and again by name - so the pair is asserted here rather than
	# the canvas being scraped out of a label that was moved on purpose.
	pg_check ($re[0] -match 'Same as the session') `
		'the head entry names the state it stores - the canvas it means is spoken by the sentence under the row'
	pg_check (($re | Where-Object { $_ -match '=1280x720$' }).Count -eq 1) 'the canvas itself is an entry (the factor 1.0)'
	pg_check (($re | Where-Object { $_ -match '=640x360$' }).Count -eq 1) 'the halved canvas is an entry - the one the step picks'
}
$fpsOpenLine = @($lines | Where-Object { $_ -match "label: 'encoderDefFps'" }) | Select-Object -First 1
$fpsList = [regex]::Match($fpsOpenLine, "choices='(.*)' checked='")
pg_check ($fpsList.Success) 'the frame-rate dropdown printed its entry list'
if ($fpsList.Success) {
	$fe = @(($fpsList.Groups[1].Value -replace '^\d+ of \d+: ', '') -split ' \| ')
	pg_say "  frame-rate list: $($fe -join ', ')"
	pg_check (($fe | Where-Object { $_ -match '^0:.*=0$' }).Count -eq 1) `
		'the head entry stores the divisor 0 - the session rate, no rate named'
	pg_check (($fe | Where-Object { $_ -match '^1:.*=1$' }).Count -eq 1) 'the session rate is the first divisor entry'
	pg_check (($fe | Where-Object { $_ -match '^2:.*=2$' }).Count -eq 1) 'half the session rate is offered: a rate is delivered by dividing'
	$headRate = [regex]::Match($fe[0], '\(([^)]+) fps\)')
	if ($headRate.Success) {
		pg_check ($text -match [regex]::Escape("the session is 1280x720, $($headRate.Groups[1].Value) fps")) `
			'the head entry and the sentence under the row agree on the rate OBS is really running'
	}
}
$scaleOpenLine = @($lines | Where-Object { $_ -match "label: 'encoderDefScale'" }) | Select-Object -First 1
$scaleList = [regex]::Match($scaleOpenLine, "choices='(.*)' checked='")
pg_check ($scaleList.Success) 'the downscale-filter dropdown printed its entry list'
if ($scaleList.Success) {
	$se = @(($scaleList.Groups[1].Value -replace '^\d+ of \d+: ', '') -split ' \| ')
	pg_say "  no-downscale filter list: $($se.Count) entries (head: $($se[0]))"
	pg_check ($se.Count -eq 1) 'a size that filters no pixel shuts the box to one preserved entry'
	pg_check ($scaleOpenLine -match "enabled='no'") 'the no-downscale box is disabled, not merely empty'
	pg_check ($se[0] -match '=OBS_SCALE_BICUBIC$') 'the disabled entry preserves the effective Bicubic fallback in its data'
}

# The first read is intentionally before the size pick: it scores the no-downscale state. Read the same widget
# again after 640x360 so the enabled half of the contract is measured on the widget, not inferred from the later pick.
$scaleDownAt = -1
for ($i = 0; $i -lt $lines.Count; $i++) {
	if ($lines[$i] -match "pregate-ui step: \d+/\d+ 'label:encoderDefScale:scale-downscale'") { $scaleDownAt = $i; break }
}
$scaleDownLine = ''
if ($scaleDownAt -ge 0) {
	for ($i = $scaleDownAt + 1; $i -lt $lines.Count; $i++) {
		if ($lines[$i] -match "pregate-ui label: 'encoderDefScale'") { $scaleDownLine = $lines[$i]; break }
		if ($lines[$i] -match 'pregate-ui step:') { break }
	}
}
pg_check ([bool]$scaleDownLine) 'the post-640x360 filter list was read from the same widget'
if ($scaleDownLine) {
	$scaleDownList = [regex]::Match($scaleDownLine, "choices='(.*)' checked='")
	pg_check ($scaleDownList.Success) 'the reopened downscale-filter dropdown printed its entry list'
	if ($scaleDownList.Success) {
		$sd = @(($scaleDownList.Groups[1].Value -replace '^\d+ of \d+: ', '') -split ' \| ')
		pg_say "  reopened filter list: $($sd.Count) entries (head: $($sd[0]))"
		pg_check ($sd.Count -eq 8) ("a real downscale restores the profile's choice plus the Video tab's seven ($($sd.Count))")
		pg_check ($scaleDownLine -match "enabled='yes'") 'the reopened filter box accepts keyboard input'
		pg_check (($sd | Where-Object { $_ -match '=OBS_SCALE_LANCZOS$' }).Count -eq 1) `
			'the entry that reads "Lanczos" carries the OBS_SCALE_* spelling the pool resolves'
		pg_check ($sd[0] -notmatch '=') 'the normal head entry names no explicit scaler'
	}
}
# The sentence under the row is the row's own restatement: it names what the user typed and the session's
# numbers the request is measured against, before Apply is pressed.
pg_check ($text -match "label: 'encoderDefShapeNote'[^`n]*640x360") `
	'the sentence under the shape row names the size that was typed'
pg_check ($text -match "label: 'encoderDefShapeNote'[^`n]*15 fps") `
	'the sentence names the frame rate that was typed'
pg_check ($text -match "label: 'encoderDefShapeNote'[^`n]*1280x720") `
	'the sentence names the session canvas the request is measured against'
# A request above the canvas is spoken on two surfaces (AGENTS 9.14: a number the app cannot honour is said, and
# a silent clamp teaches the user that the number is decorative): the box's own tooltip swaps, and the sentence
# carries the words the log will print for the same request (ApplyEncoderShapeSize logs "names WxH, above the
# canvas CxDy - OBS encodes from the canvas and keeps the size as named").
pg_check ($text -match "label: 'encoderDefRes'[^`n]*full='This size is above the canvas") `
	'the size box says "above the canvas" in its own tooltip while 1920x1080 is chosen on a 1280x720 session'
pg_check ($text -match "label: 'encoderDefRes'[^`n]*full='The size this rendition encodes at") `
	'the same box states its plain rule before any over-canvas request: the tooltip is the field speaking'
pg_check ($text -match "label: 'encoderDefFps'[^`n]*full='The frame rate this rendition encodes at") `
	'the rate box states, in its own tooltip, that its list is built from the session rate'
pg_check ($text -match 'above the canvas 1280x720') `
	'the shape sentence names the canvas that the request is above'
# The read that belongs to the SHAPE chain, not the last read the run happens to have made. The chain
# does not end here: it goes on into the codec pick, and that pick legitimately queues the one pane
# rebuild §9.12 reserves for it - the rebuild builds a fresh pane whose form holds nothing the model
# lacks, so its flag is false by construction - and the dialog's Apply, the script's final step, then
# clears the flag for every pane. Reading [-1] asked the shape edits to be proved by a measurement
# taken after both of those, and scored a state neither of them was about (AGENTS 8 rule 2: assert the
# channel the widget answers on). The shape chain's own window closes at its codec step.
$codecStep = -1
for ($i = 0; $i -lt $lines.Count; $i++) {
	if ($lines[$i] -match "step: \d+/\d+ 'combo:encoderDefType") { $codecStep = $i; break }
}
$shapeScope = if ($codecStep -gt 0) { $lines[0..($codecStep - 1)] } else { $lines }
$shapeFlags = @([regex]::Matches(($shapeScope -join "`n"), "defpane: pane \d+ [^\r\n]*form_edited='(yes|no)'") |
	ForEach-Object { $_.Groups[1].Value })
$chainScope = if ($codecStep -gt 0) { 'before the codec pick' } else { 'whole run, no codec step found' }
pg_check ($shapeFlags.Count -ge 1) "the pane printed its flag inside the shape chain ($($shapeFlags.Count) read(s), $chainScope)"
if ($shapeFlags.Count -ge 1) {
	$lastFlag = $shapeFlags[-1]
	pg_check ($lastFlag -eq 'yes') ('the shape edits staged the definition on their own signal - no press, ' +
		"no rebuild (the shape chain's last read said '$lastFlag')")
}
# 11. The color trio in ONE row, under the Rescale Output row (round 68). The request of 2026-11-25: "put Color
#     format, color space and color range in the same row and then move that under rescale output". The boxes are
#     built by the form's own AddList - same entries, same item data, same value-changed chain - and named by the
#     row builder, so they are scored as geometry, written as fields, and landed in the file the resolver reads.
function Get-GeomRect($line) {
	if (-not $line) { return $null }
	$m = [regex]::Match($line, 'geo=\(\s*(\d+),\s*(\d+)\s+(\d+)x\s*(\d+)\)')
	if (-not $m.Success) { return $null }
	@{ x = [int]$m.Groups[1].Value; y = [int]$m.Groups[2].Value; w = [int]$m.Groups[3].Value; h = [int]$m.Groups[4].Value }
}
$trioNames = @('color_formatEncProp', 'color_spaceEncProp', 'color_rangeEncProp')
foreach ($name in $trioNames) {
	$seen = @($geom | Where-Object { (($_ -split '\s+')[1]) -eq $name })
	pg_check ($seen.Count -eq 1) ("the form carries exactly one '$name' - one row, and no leftover of the three" +
		" rows this replaces ($($seen.Count))")
	if ($seen.Count -eq 1 -and ($seen[0] -match 'HIDDEN')) {
		pg_check $false "the '$name' box is the row the user sees, not a hidden ghost ($($seen[0]))"
	}
}
$colorRowLine = Get-GeomLine $geom 'encoderDefColorRow' $true
pg_check ([bool]$colorRowLine) 'the color row answers the geometry dump by name (encoderDefColorRow)'
$trio = @()
foreach ($name in $trioNames) {
	$r = Get-GeomRect (Get-GeomLine $geom $name $true)
	if ($r) { $trio += , $r }
}
$rowRect = Get-GeomRect $colorRowLine
if ($trio.Count -eq 3) {
	$tops = @($trio | ForEach-Object { $_.y })
	$lefts = @($trio | ForEach-Object { $_.x })
	$spread = ($tops | Measure-Object -Maximum).Maximum - ($tops | Measure-Object -Minimum).Minimum
	pg_say "  trio tops: y=$($tops -join ', ') (spread $spread px); lefts: x=$($lefts -join ', ')"
	pg_check ($spread -le 4) ("the three boxes are one row - their tops agree within 4 px (spread $spread px)")
	pg_check (($lefts -join ',') -eq (($lefts | Sort-Object) -join ',')) `
		('the boxes sit in the order the row was asked for - format, space, range (lefts ' + ($lefts -join ', ') + ')')
}
if ($rowRect -and $viewLine -and $shapeLine) {
	$vRect = Get-GeomRect $viewLine
	$sRect = Get-GeomRect $shapeLine
	$resRect = Get-GeomRect (Get-GeomLine $geom 'encoderDefResBox' $true)
	$noteRect = Get-GeomRect (Get-GeomLine $geom 'encoderDefShapeNote' $true)
	pg_say "  color row: $($rowRect.w)x$($rowRect.h) at ($($rowRect.x),$($rowRect.y)); form $($vRect.w)x$($vRect.h) at y=$($vRect.y)"
	pg_check ($rowRect.y -ge $vRect.y -and ($rowRect.y + $rowRect.h) -le ($vRect.y + $vRect.h)) `
		("the color row is inside the form it belongs to (row y=$($rowRect.y) in form y=$($vRect.y)..$($vRect.y + $vRect.h))")
	pg_check ($rowRect.x -ge $vRect.x -and ($rowRect.x + $rowRect.w) -le ($vRect.x + $vRect.w)) `
		("the row is no wider than the form (row x=$($rowRect.x)..$($rowRect.x + $rowRect.w), form width $($vRect.w)px)")
	if ($resRect) {
		$resBottom = $resRect.y + $resRect.h
		pg_say "  Rescale Output box ends at y=$resBottom; the color row starts at y=$($rowRect.y) (gap $($rowRect.y - $resBottom) px)"
		pg_check ($rowRect.y -ge $resBottom) ("the color row sits under the Rescale Output row, not over it" +
			" (gap $($rowRect.y - $resBottom) px)")
	}
	if ($noteRect) {
		$noteOverlap = [Math]::Max(0, ($noteRect.y + $noteRect.h) - $rowRect.y)
		pg_check ($noteOverlap -eq 0) "the color row paints over nothing above it - not the shape sentence ($noteOverlap px)"
	}
	$shapeOverlap = [Math]::Max(0, ($sRect.y + $sRect.h) - $rowRect.y)
	pg_check ($shapeOverlap -eq 0) "the color row leaves the shape row above it its space ($shapeOverlap px)"
}
# The words beside the boxes are the second half of the request: "the text for color format, color space and
# color range should be short enough that you can put the text and the comboboxes in the same row". So each cell
# is scored as a pair on one line - the label's middle on the box's middle, its right edge clear of the box's
# left - because a stack of label-over-box is two lines tall and the row's height is what AGENTS 9.18 spends on
# the fields that must stay painted. The short word is the page's, taken from the locale file **the app reads**
# (the rundir's copy: a data-only change that skipped the build's copy step shows up here, AGENTS 3 step 2), and
# the field's own description is the label's tooltip - the encoder owns its vocabulary and the frontend renames
# none of it, so the long word is one hover away (AGENTS 9.14: the word the user reads is expandable).
$localeFile = Join-Path $PG.RunDir 'data\obs-studio\locale\en-US.ini'
pg_check (Test-Path -LiteralPath $localeFile) ("the locale file the app reads is where the rundir puts it (" +
	$localeFile + ")")
$trioShort = [ordered]@{color_format = 'Format'; color_space = 'Space'; color_range = 'Range' }
$trioDesc = [ordered]@{color_format = 'Color Format'; color_space = 'Color Space'; color_range = 'Color Range' }
$trioKey = [ordered]@{
	color_format = 'Basic.Settings.Output.EncoderDefs.Shape.ColorFormat'
	color_space = 'Basic.Settings.Output.EncoderDefs.Shape.ColorSpace'
	color_range = 'Basic.Settings.Output.EncoderDefs.Shape.ColorRange'
}
foreach ($prop in $trioShort.Keys) {
	$key = $trioKey[$prop]
	$word = $null
	if (Test-Path -LiteralPath $localeFile) {
		$iniLine = @(Select-String -Path $localeFile -Pattern ('^' + [regex]::Escape($key) + '=')) |
			Select-Object -First 1
		if ($iniLine) { $word = ($iniLine.Line -split '=', 2)[1].Trim('"') }
	}
	$labNote = @($lines | Where-Object { $_ -match ("label: '" + $prop + "EncPropLabel'") }) | Select-Object -First 1
	if (-not $labNote) { pg_check $false ("the label of the $prop cell printed no line - the row names it, so " +
		"the probe can read the word the user sees"); continue }
	$shown = [regex]::Match($labNote, "text='([^']*)'").Groups[1].Value
	$tip = [regex]::Match($labNote, "full='([^']*)'").Groups[1].Value
	$visible = [regex]::Match($labNote, "visible='([^']*)'").Groups[1].Value
	pg_say ("  label of $prop prints '" + $shown + "' tooltip='" + $tip + "' visible=" +
		$visible + " (locale '$word')")
	pg_check ($visible -eq 'yes') "the label of the $prop cell is visible - a word the user does not see is not a label"
	pg_check ($shown -eq $trioShort[$prop]) ("the text beside the $prop box is '" + $shown +
		"', not the short word this page fits in a row of three pairs ('" + $trioShort[$prop] + "')")
	if ($null -ne $word) {
		pg_check ($shown -eq $word) ("the label prints '" + $shown + "' while the rundir's locale " +
			"says '" + $word + "' for $key - the app reads that copy, so the file the build deployed is the compare")
	} else {
		pg_check $false "the rundir's locale carries no $key - the row's words have no source"
	}
	pg_check ($tip -like "*$($trioDesc[$prop])*") ("the label's tooltip is '" + $tip + "', not the " +
		"field's own description '$($trioDesc[$prop])' - a short word has to be expandable")
	# The pair on one line: label to the left of its box, vertically centred on it, with no part of the label
	# under the box.
	$labLine = Get-GeomLine $geom "${prop}EncPropLabel" $true
	$boxLine = Get-GeomLine $geom "${prop}EncProp" $true
	if (-not $labLine) { pg_check $false "the label of the $prop cell answers no geometry line"; continue }
	$lr = Get-GeomRect $labLine
	$br = Get-GeomRect $boxLine
	if (-not $lr -or -not $br) { pg_check $false "the $prop cell prints no parsable rect pair"; continue }
	$mid = [Math]::Abs(($lr.y + $lr.h / 2) - ($br.y + $br.h / 2))
	$gap = $br.x - ($lr.x + $lr.w)
	pg_say ("  $prop pair: label x=$($lr.x)..$($lr.x + $lr.w) y=$($lr.y)  box x=$($br.x) y=$($br.y) (mid off " +
		"$([Math]::Round($mid, 1)) px, gap $gap px)")
	pg_check ($mid -le 6) ("the label of $prop sits " + ([Math]::Round($mid, 1)).ToString() + " px off its box's" +
		" middle - the text and the combobox are not in the same row")
	pg_check ($gap -ge 0) ("the label of $prop runs " + (-$gap) + " px under its box - the pair overlaps, so the" +
		" text is not readable beside the box")
}
# The write is driven through the widget's own setter - the chain the def pane's defect of 2026-11-24 died in - and
# its address is the text **beside** the box: a grouped row has no label-role entry, so `field:` walks the cells,
# which is what makes the trio gateable as a field and not only as pixels.
pg_check ($text -match "field: 'encoderDefView' row 'Space' set [^`n]* -> 'sRGB'") `
	'the trio write lands in the box: the row is found by the short word beside it, and sRGB is what reads back'
pg_check ($text -match "field: 'encoderDefView' row 'Range' set [^`n]* -> 'Full'") `
	'the color range box takes the pick and keeps it'
pg_check ($text -match "field: 'encoderDefView' row 'Format' set [^`n]* -> 'YUV 4:4:4 \(8-bit\)'") `
	'the color format box takes the pick the entry data names, and shows the entry the user reads'
# The entry lists are the boxes' own channel (AGENTS 8 rule 2): what a codec accepts is what its list offers, and
# the number the file must carry is the entry's data, read off this printed line - so the case quotes no enum
# constant of libobs (AGENTS 9.9).
$rangeOpenLine = @($lines | Where-Object { $_ -match "label: 'color_rangeEncProp'" }) | Select-Object -First 1
$rangeList = [regex]::Match($rangeOpenLine, "choices='(.*)' checked='")
pg_check ($rangeList.Success) 'the color range box printed its entry list'
if ($rangeList.Success) {
	$rle = @(($rangeList.Groups[1].Value -replace '^\d+ of \d+: ', '') -split ' \| ')
	pg_say "  color range list: $($rle -join ', ')"
	pg_check (@($rle | Where-Object { $_ -match ':Full=' }).Count -eq 1) 'the range list offers Full, the entry the step picks'
}
$spaceOpenLine = @($lines | Where-Object { $_ -match "label: 'color_spaceEncProp'" }) | Select-Object -First 1
$spaceList = [regex]::Match($spaceOpenLine, "choices='(.*)' checked='")
pg_check ($spaceList.Success) 'the color space box printed its entry list'
if ($spaceList.Success) {
	$sle = @(($spaceList.Groups[1].Value -replace '^\d+ of \d+: ', '') -split ' \| ')
	pg_say "  color space list: $($sle.Count) entries ($($sle[0]))"
	pg_check (@($sle | Where-Object { $_ -match ':sRGB=' }).Count -eq 1) 'the space list offers sRGB, the entry the step picks'
}
$formatOpenLine = @($lines | Where-Object { $_ -match "label: 'color_formatEncProp'" }) | Select-Object -First 1
$formatList = [regex]::Match($formatOpenLine, "choices='(.*)' checked='")
pg_check ($formatList.Success) 'the color format box printed its entry list'
if ($formatList.Success) {
	$fle = @(($formatList.Groups[1].Value -replace '^\d+ of \d+: ', '') -split ' \| ')
	pg_say ("  color format list: $($fle.Count) entries ($($fle -join ', ')) - the formats this codec accepts," +
		" probed from its own caps")
	pg_check ($fle.Count -ge 1) 'the format box offers at least the format this encoder encodes'
}
# The codec swap, spoken before it is staged: both ids and the settings that go with the old codec.
pg_check ($text -match 'changes from obs_x264 to obs_x265') `
	'the note names both codecs as soon as the combo moves (the fields below become the new ones)'
pg_check ($text -match 'are dropped with it') `
	'the note says the settings of the previous codec go with it - the pool forwards settings verbatim'
pg_check ($text -match 'after-codec:[^\n]*x265') `
	'the list row - the widget the pool feeds - names the codec the definition now carries'
# encoders.json: the file the resolver reads. The definition whose codec did not change keeps the settings the
# earlier step staged; the one whose codec swapped carries the new type and no settings object, and gains no
# shape key it was never given. This is the whole promise of the pane, measured on the artifact.
$poolFile = Join-Path $dir 'encoders.json'
pg_check (Test-Path -LiteralPath $poolFile) 'the Apply of the dialog wrote encoders.json (the last probe step, not Cancel)'
if (Test-Path -LiteralPath $poolFile) {
	$after = (Get-Content -LiteralPath $poolFile -Raw | ConvertFrom-Json).defs
	$freeDef = $after | Where-Object { $_.id -eq 'def-free' }
	$swapDef = $after | Where-Object { $_.id -eq 'def-swap' }
	pg_check ([bool]$freeDef -and [bool]$swapDef) 'both edited definitions are still in the pool'
	if ($freeDef) {
		pg_say ("  def-free after Apply: type=" + $freeDef.type + " " + $freeDef.width + "x" + $freeDef.height +
			" fps=" + $freeDef.framerate.numerator + "/" + $freeDef.framerate.denominator +
			" bitrate=" + $freeDef.settings.bitrate + " scale=" + $freeDef.gpu_scale_type)
		pg_check ($freeDef.width -eq 640 -and $freeDef.height -eq 360) `
			("the size the pane wrote is in the file (" + $freeDef.width + "x" + $freeDef.height + ")")
		pg_check ($freeDef.framerate.numerator -eq 30 -and $freeDef.framerate.denominator -eq 2) `
			("the frame rate is the session's rate over the divisor the box offered (" + $freeDef.framerate.numerator + "/" +
			$freeDef.framerate.denominator + " = 15 fps)")
		pg_check ($freeDef.gpu_scale_type -eq 'OBS_SCALE_LANCZOS') `
			("the filter picked in the dropdown is in the file, in the spelling the pool resolves (" +
			$freeDef.gpu_scale_type + ")")
		pg_check ($freeDef.settings.bitrate -eq 4321) `
			("a definition that keeps its codec keeps its settings (bitrate " + $freeDef.settings.bitrate + ")")
		# The color trio is staged with the rest of the form's settings, and the number the file carries is the
		# picked entry's **data** - read off the list the box printed, so this case quotes no enum constant of
		# libobs and survives a change of the core's values (AGENTS 9.9: the relation, not the machine's number).
		$fullEntry = [regex]::Match($rangeList.Groups[1].Value, ':Full=\d+')
		$srgbEntry = [regex]::Match($spaceList.Groups[1].Value, ':sRGB=\d+')
		pg_say ("  def-free color in the file: format=" + $freeDef.settings.color_format + " space=" +
			$freeDef.settings.color_space + " range=" + $freeDef.settings.color_range)
		pg_check ($fullEntry.Success -and $null -ne $freeDef.settings.color_range -and
			$freeDef.settings.color_range -eq [int]($fullEntry.Value -replace '^:Full=', '')) `
			("the range the box stores is what the file carries (" + $freeDef.settings.color_range + " is the data of" +
			" '" + $fullEntry.Value + "')")
		pg_check ($srgbEntry.Success -and $null -ne $freeDef.settings.color_space -and
			$freeDef.settings.color_space -eq [int]($srgbEntry.Value -replace '^:sRGB=', '')) `
			("the space the box stores is what the file carries (" + $freeDef.settings.color_space + " is the data of" +
			" '" + $srgbEntry.Value + "')")
		# The write's address is a label, and a label can be a substring of another row's words: the first run of
		# round 68 wrote "sRGB" into x264's "x264 Options (separated by space)" line edit, because that label
		# contains the word the step asked for. The box whose label *states* the word must win, and the proof is
		# that no string-valued key of the definition carries the value the combo write put in.
		$stray = @($freeDef.settings.PSObject.Properties |
			Where-Object { $_.Value -is [string] -and $_.Value -eq 'sRGB' })
		pg_check ($stray.Count -eq 0) ("a settings key carries the string 'sRGB' (" +
			(($stray | ForEach-Object { $_.Name }) -join ', ') + ") - the trio write went to a row whose label " +
			"merely contains the word, not to the box that states it")
		# The format the step **picked**, not the format the box sat on: Apply stages the keys the user moved,
		# and a def whose format box was never touched carries no color_format key at all - the encoder's own
		# defaults callback is what the resolver then reads. An assertion that the untouched box's value is in
		# the file described a write that never happens (the first run of round 68 failed on exactly that).
		$fmtEntry = [regex]::Match($formatList.Groups[1].Value, ':YUV 4:4:4 \(8-bit\)=([A-Za-z0-9_]+)')
		pg_check ($fmtEntry.Success -and $null -ne $freeDef.settings.color_format -and
			$freeDef.settings.color_format -eq $fmtEntry.Groups[1].Value) `
			("the format picked in the box is in the file as the entry's data (" + $freeDef.settings.color_format +
			" is the data of '" + $fmtEntry.Value + "')")
	}
	if ($swapDef) {
		pg_say ("  def-swap after Apply: type=" + $swapDef.type + " settings=" + ($null -eq $swapDef.settings))
		pg_check ($swapDef.type -eq 'obs_x265') ("the codec swap is in the file (" + $swapDef.type + ")")
		pg_check ($null -eq $swapDef.settings) `
			'the swap dropped the settings object of the previous codec, so its keys never reach x265'
		pg_check ($null -eq $swapDef.width) 'a definition never given a size gains none from editing the codec'
	}
}
# 12. "Add video encoder…" (round 69). The request of 2026-11-25: "Ask me only for the name and not for the
#     encoder instead prefil it with x264 default settings and open the encoder settings directly at the buttom".
#     Three facts, each on the channel that answers it: the dialog that OPENED is the name prompt (its window
#     title, compared with the rundir's own locale copy, and the codec chooser's title nowhere in the run); the
#     form at the bottom is the NEW definition's (its Encoder box reads x264, while the def open before the press
#     was the x265 one); and the entry the file carries names obs_x264 with **no settings of its own** - the
#     codec's defaults callback is what the resolver reads, and pinning today's numbers into the JSON would
#     freeze values that belong to the plugin. The file is the artifact (AGENTS 9.14), so the definition is
#     scored there and not on a log line about it.
$nameTitleKey = 'Basic.Settings.Output.EncoderDefs.Name.Title'
$codecTitleKey = 'Basic.Settings.Output.EncoderDefs.ChooseCodec.Title'
function Get-LocaleWord($key) {
	$iniLine = @(Select-String -Path $localeFile -Pattern ('^' + [regex]::Escape($key) + '=')) |
		Select-Object -First 1
	if (-not $iniLine) { return $null }
	return ($iniLine.Line -split '=', 2)[1].Trim('"')
}
$nameTitle = Get-LocaleWord $nameTitleKey
$codecTitle = Get-LocaleWord $codecTitleKey
pg_check ($null -ne $nameTitle) "the rundir's locale carries $nameTitleKey - the prompt's wording has no source"
$dlg = @($lines | Where-Object { $_ -match "dialog: typed 'g69 name only' into " }) | Select-Object -First 1
pg_check ([bool]$dlg) "the Add flow answered a modal prompt by typing the name (no dialog: note in the log)"
if ($dlg) {
	pg_say ('  ' + [regex]::Match($dlg, 'dialog: .*').Value)
	$shownTitle = [regex]::Match($dlg, "into '([^']*)'").Groups[1].Value
	$prefill = [regex]::Match($dlg, "prefill was '([^']*)'").Groups[1].Value
	if ($null -ne $nameTitle) {
		pg_check ($shownTitle -eq $nameTitle) ("the prompt the button opened is '$shownTitle', not this page's " +
			"name prompt '$nameTitle'")
	}
	pg_check ($prefill -eq 'x264') ("the name field is prefilled with the codec's display name ('$prefill'), so " +
		"OK alone gives a definition the name of what it encodes")
}
if ($null -ne $codecTitle) {
	$codecSeen = @($lines | Where-Object { $_ -like "*$codecTitle*" })
	pg_check ($codecSeen.Count -eq 0) ("the codec chooser ran in this session ($($codecSeen.Count) line(s) name " +
		"'$codecTitle') - the Add flow answers that question itself")
}
$boxNotes = @($lines | Where-Object { $_ -match "label: 'encoderDefType'" })
pg_check ($boxNotes.Count -ge 1) 'the Encoder box of the form under the list printed its state'
if ($boxNotes.Count -ge 1) {
	$lastBox = $boxNotes[-1]
	$boxText = [regex]::Match($lastBox, "text='([^']*)'").Groups[1].Value
	pg_say "  the form after the Add: Encoder box reads '$boxText'"
	pg_check ($boxText -match 'x264') ("the settings that opened are the new definition's (the Encoder box reads " +
		"'$boxText'; the definition open before the press was the x265 one)")
}
$geomNew = @([regex]::Matches($text, '(?m)^.*pregate-ui GEOM nameonly \| (.*)$') |
	ForEach-Object { $_.Groups[1].Value.Trim() })
pg_check ($geomNew.Count -gt 0) 'the form that opened answers a geometry dump of its own (geom:nameonly)'
foreach ($name in @('encoderDefButtons', 'encoderDefType', 'encoderDefColorRow')) {
	$seen = @($geomNew | Where-Object { (($_ -split '\s+')[1]) -eq $name })
	pg_check ($seen.Count -eq 1) "the form that opened holds exactly one '$name' ($($seen.Count))"
	if ($seen.Count -eq 1) {
		pg_check (-not ($seen[0] -match 'HIDDEN')) ("the '$name' of the form that opened is on screen, not a" +
			" hidden ghost ($($seen[0]))")
	}
}
if (Test-Path -LiteralPath $poolFile) {
	$final = (Get-Content -LiteralPath $poolFile -Raw | ConvertFrom-Json).defs
	$newDefs = @($final | Where-Object { $_.label -eq 'g69 name only' })
	pg_check ($newDefs.Count -eq 1) "the pool gained exactly one 'g69 name only' definition ($($newDefs.Count))"
	if ($newDefs.Count -eq 1) {
		$nd = $newDefs[0]
		pg_say ('  the new definition in the file: id=' + $nd.id + ' type=' + $nd.type + ' origin=' + $nd.origin +
			' settings=' + ($null -eq $nd.settings))
		pg_check ($nd.type -eq 'obs_x264') ("the definition the Add made encodes with '" + $nd.type + "'")
		# What the new definition pins, read as the keys the file carries. `EncoderPool`'s writer has always
		# emitted a "settings" key (rawFromDef normalizes a def with none to {}), so "$null -eq settings"
		# is unsatisfiable and was the check's own bug. The pane's Add makes a def that names no key, so the
		# codec's defaults are what the form under the list shows - the intent, stated on the real channel.
		$pinKeys = @($nd.settings.PSObject.Properties.Name) | Sort-Object
		pg_check ($pinKeys.Count -eq 0) ('a definition the Add made pins no settings keys, so the codec supplies' +
			' the defaults the form shows (it pins: ' + ($pinKeys -join ',') + '))')
		pg_check ($null -eq $nd.width -and $null -eq $nd.height -and $null -eq $nd.framerate) `
			'the new definition names no size and no rate, so it encodes at the session canvas and rate'
		# The ids the fixture already owns. "profile_stream_video" left this list with the alias itself
		# (StreamingDestinations::migrateProfileAliasRefs sweeps it, AGENTS 9.5), and the two ladder rows
		# joined it: the Add makes a definition of its own, so a pool that grew back a row the profile
		# invented for itself now fails here instead of being excused by the old entry's presence.
		$fixtureIds = @('def-card', 'def-rec', 'def-free', 'def-swap', 'def-mirror-1080', 'def-mirror-720')
		pg_check ($fixtureIds -notcontains $nd.id) ("the new definition has an id of its own ($($nd.id))")
	}
	# The swap's artifact, on the document the resolver reads: the pick stages on the pick and the Apply
	# writes it, so "the codec changed" is a fact of this file. The settings the old codec stored are gone
	# with it - the pane's note says so out loud now (the writer leaves "settings" as the empty object).
	# The commit itself, on the file the resolver reads: the Bitrate row was typed into the form mid-script
	# and the dialog's accept() is what writes encoders.json, so "the number survived the commit" is a fact of
	# this file. The old form of the check asked for a read of the form after Apply - impossible, because
	# Apply closes the dialog - and scored a commit it could not observe (AGENTS 9.14).
	$committedFree = @($final | Where-Object { $_.id -eq 'def-free' })
	$committedBitrate = "$($committedFree[0].settings.bitrate)"
	pg_check ($committedFree.Count -eq 1 -and $committedBitrate -eq '4321') `
		("the commit left the number standing in the file the resolver reads (def-free bitrate = '$committedBitrate')")
	$swapped = @($final | Where-Object { $_.id -eq 'def-swap' })
	pg_check ($swapped.Count -eq 1 -and "$($swapped[0].type)" -eq 'obs_x265') `
		("encoders.json carries the swapped codec ($($swapped[0].type))")
	if ($swapped.Count -eq 1) {
		$swapKeys = @($swapped[0].settings.PSObject.Properties.Name)
		pg_check ($swapKeys -notcontains 'bitrate') ("the old codec's stored settings went with it (keys left: $($swapKeys -join ','))")
	}
}

pg_say "  note  grabs of this run: $shots (the OBS log copy carries every GEOM and label line)"

pg_verdict 't69-def-attribution'
exit $global:PGCODE

