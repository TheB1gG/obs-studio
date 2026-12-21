# t97 - the NVENC resize headroom as ONE resolution box you pick or type, on every form that edits it
# (AGENTS.md section 8, and the invariants of 9.2, 9.11, 9.14 and 9.5).
#
# What the round changed. plugins/obs-nvenc/nvenc-properties.c offers `max_encode_width` and
# `max_encode_height` as two free-typed integers - the buffer area an NVENC session is sized with at init so a
# live resize has somewhere to grow into. Two boxes you type into cannot name a size anyone agrees on, and a
# pair left half-empty reserves nothing at all. The pair is now edited as ONE resolution box - the standard sizes
# listed, any other typed, exactly like the Rescale output resolution box on the advanced pages -
# (OBSBasicSettings::InstallEncoderHeadroomRow), and the codec's two rows are taken out of **every** encoder
# form this dialog builds: the removal hangs on EncoderFormProperties, the single property fetch that the
# definitions pane, both destination-card forms and the advanced Streaming/Recording panes all share. The value
# did not move - the same two keys inside the definition's own `settings`, which is where nvenc.c reads them
# (9.11: the control changed, the value kept a widget that produces it).
#
# Asserted, in order:
#   1. the probe armed, ran its last step, missed nothing, and the app closed itself with no crash report and a
#      clean shutdown ledger (2a step 4: the leak counters exist only on a real close);
#   2. the two rows are gone from this form AND were there to be taken. The absence is the probe's
#      headroom_labels=0 - no label anywhere in the settings dialog still says "resize headroom", which is also
#      the cross-surface witness: a card's def form or an advanced pane left showing the pair is counted here.
#      The proof they existed is the prune's own log line, printed only when obs_properties_get() FOUND the key:
#      absence alone is equally a green for a build whose NVENC never loaded, which is 8 rule 2's defect;
#   3. the row is ONE typable box: editable=yes with the resolution pattern on its line edit, its head entry names
#      the reservation OBS makes for itself, and the entries below it are the eight sizes asked for, 8K downwards
#      (the list is the convenience and the keyboard is the escape from it - a size is still never two half-values,
#      because there is one field to mistype and a validator that will not take a size without both halves); and
#      the row is
#      a row OF the plugin's own form, set directly above its rate control row - carried by the records the placing
#      code wrote on the widget (in_form/placement/anchor/above/row), because placement is layout order and never
#      a rect comparison (9.18, and the user's ask of 2026-12-12);
#   3c. the head entry says its sentence in the LIST and shows a NUMBER in the FIELD - the picture OBS actually
#      reserves, marked as OBS's own in displayText() and absent from the editable string the validator and the
#      commit read - and the first click on the field opens the list (the ask of 2026-12-13, both measured on the
#      widget's own channel; the pair stays swept, which is what makes the number a display and not a claim);
#   3d. the number is **per video track** (the correction of 2026-12-13): a track configured for 640x360 on this
#      1280x720 session shows 640x360, and the same track with a 1920x1080 resolution override shows 1920x1080 -
#      the larger of THAT track's configured resolution and THAT track's override, never the session's frame; and
#   3e. the number **follows** those two fields while the row stands (round 13, the report of 2026-12-19): moving
#      the definition's own resolution to 1280x720 and then arming its resolution override at 3840x2160 moves the
#      figure in the field and the floor the row recorded with it, and un-arming brings it back - because a value
#      derived from fields the person edits is restated on every change of them, never computed where the widget
#      was created (AGENTS 9.1; a build-time read cannot tell a restatement from a rebuild, which is how the stale
#      2560x1440 under a 3840x2160 override stayed green);
#   4. a pick reaches the artifact the consumer reads: encoders.json carries the pair for the definition that
#      picked it and NEITHER key for the one cleared to the head entry, while the codec's own settings survive
#      both writes (9.14 gates on the file, not on a line a function prints about its intent; 9.5 sweeps);
#   5. a pick below the composited picture is SPOKEN on the row, in the rundir locale's own words (9.14: a
#      silent clamp teaches the user the number is decorative), and a pick that matches it keeps the sentence
#      shut - a warning that fires for nothing is one that gets ignored;
#   6. a pair the list does not hold - the 2560x1600 seeded before the launch, which is neither a listed size nor
#      this canvas - stays the value the box shows,
#      marked as what it is, instead of being reset to the head entry (9.11 from the other side);
#   7. the keyboard reaches the file: a size typed into the box and committed by Enter is the pair the row carries
#      and the pair Apply writes, while a size past the codec's own ceiling and a text that can never become a
#      size are both REFUSED - the sentence on the row says so and the stored pair does not move. A typable box
#      that wrote whatever it was handed is the half-value this row was built to retire (9.14).

. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the probe runs in-process, so it needs the rundir binary"
	pg_verdict 't97-def-headroom-picklist'
	exit $global:PGCODE
}

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t97'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

# Five NVENC definitions and nothing else: the row exists only for a codec that answers for the pair, and more
# than one row keeps every pick below unambiguous. The second carries a headroom this canvas's list cannot offer,
# seeded BEFORE the launch - the only way that state can be produced now that nothing is typed into the row. The
# last two exist for the per-track rule the user corrected on 2026-12-13: both are configured for 640x360 on this
# 1280x720 session, one with a resolution override at 1920x1080 and one without, so the box cannot pass by reading
# the SESSION's output resolution at anybody - the first must show 640x360 and the second 1920x1080.
$poolJson = @'
{
  "version": 1,
  "defs": [
    { "id": "def-hr", "label": "nvenc no headroom", "kind": "video", "type": "obs_nvenc_h264_tex",
      "origin": "user", "canvas_index": 0,
      "settings": { "bitrate": 4500, "rate_control": "CBR" } },
    { "id": "def-hr-authored", "label": "nvenc own headroom", "kind": "video", "type": "obs_nvenc_h264_tex",
      "origin": "user", "canvas_index": 0,
      "settings": { "bitrate": 6000, "rate_control": "CBR",
                    "max_encode_width": 2560, "max_encode_height": 1600 } },
    { "id": "def-hr-rendition", "label": "nvenc rendition headroom", "kind": "video", "type": "obs_nvenc_h264_tex",
      "origin": "user", "canvas_index": 0,
      "settings": { "bitrate": 5000, "rate_control": "CBR",
                    "max_encode_width": 3840, "max_encode_height": 2160 } },
    { "id": "def-hr-track", "label": "nvenc track 640x360", "kind": "video", "type": "obs_nvenc_h264_tex",
      "origin": "user", "canvas_index": 0, "width": 640, "height": 360,
      "settings": { "bitrate": 3000, "rate_control": "CBR" } },
    { "id": "def-hr-track-override", "label": "nvenc track 640x360 with 1920x1080 override", "kind": "video",
      "type": "obs_nvenc_h264_tex", "origin": "user", "canvas_index": 0, "width": 640, "height": 360,
      "live_shape_override": true, "live_shape_width": 1920, "live_shape_height": 1080,
      "settings": { "bitrate": 3500, "rate_control": "CBR" } }
  ]
}
'@

$profile = 'pregate-t97-headroom'
[void](pg_install_profile -Name $profile -Destinations 2)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), $poolJson)

# Every size picked below is an entry the box really lists; the typed ones are sizes it deliberately does not hold. The head
# entry is matched by its TEXT, because its item data is a QSize and findData() would not answer a string. The
# step list is ONE comma-separated string (8 rule 8): an array handed to $env: joins with spaces, the probe then
# arms a single step holding the whole script, and every reading below would report the state before the edits.
$steps = @(
	'page:output', 'tab:0',
	'click:encoderDefsToggle', 'delay:500',
	'pick:encoderDefsList:0', 'delay:700',
	'field:encoderDefView:B-Frame as Reference',
	'headroom:encoderDefHeadroom:open',
	# The first click is the look-at-the-list click (the ask of 2026-12-13): the probe presses the field with the
	# left button and asks the combo whether a popup exists, which is the only way to measure a rule that lives
	# inside the field's own mousePressEvent.
	'headroom:encoderDefHeadroom:click',
	'combo:encoderDefHeadroom:1280x720', 'delay:400', 'headroom:encoderDefHeadroom:same',
	'combo:encoderDefHeadroom:640x360', 'delay:400', 'headroom:encoderDefHeadroom:below',
	'combo:encoderDefHeadroom:1280x720', 'delay:400', 'headroom:encoderDefHeadroom:final', 'headroom:encoderDefHeadroom:typed=4096x2160', 'delay:400',
	'combo:encoderDefHeadroom:12x3y', 'delay:400', 'headroom:encoderDefHeadroom:badtext', 'delay:400',
	'headroom:encoderDefHeadroom:toobig=20000x20000', 'delay:400',
	# Put the definition back to 1280x720 with the TYPED form, not `combo:`: after a typed size the index still
	# carries the row it was on, so setting it to that same row is the 9.19 case that fires no signal at all - the
	# step would print its own success note and change nothing, and the file assertion below would blame the row.
	'headroom:encoderDefHeadroom:restored=1280x720', 'delay:400',
	'pick:encoderDefsList:1', 'delay:700',
	'headroom:encoderDefHeadroom:authored',
	'pick:encoderDefsList:2', 'delay:700',
	'headroom:encoderDefHeadroom:rendition',
	'pick:encoderDefsList:1', 'delay:700',
	'combo:encoderDefHeadroom:Same as the highest configured resolution of this video track', 'delay:400',
	'headroom:encoderDefHeadroom:cleared',
	# The gesture that used to take the keyboard away (the ask of 2026-12-13): focus the field, open the list, and
	# steer it with two Down keys. The row restates as the keys move it off the head entry - the (auto) mark goes
	# away - and that restatement must not move the combo, close the popup, or drop the focus. The step is
	# self-cleaning: it puts the row back on the head entry, and the head entry commits nothing. The read after it
	# is the witness that the next legs measure the same cleared row.
	'headroom:encoderDefHeadroom:arrow', 'delay:400', 'headroom:encoderDefHeadroom:arrowback',
	# The two per-track definitions (the correction of 2026-12-13): both are configured for 640x360 on this
	# 1280x720 session, one of them with its resolution override enabled at 1920x1080. Selecting one is what
	# rebuilds the form and, with it, the row - so the number read here is the one the pool's arithmetic gave for
	# THIS track, not the one the session frame would have produced for every track alike.
	'pick:encoderDefsList:3', 'delay:700', 'headroom:encoderDefHeadroom:tracksmall',
	'pick:encoderDefsList:4', 'delay:700', 'headroom:encoderDefHeadroom:trackover',
	# 3e. The FOLLOW (round 13, the report of 2026-12-19). Every read above selects a definition and asks the row
	# what it computed when the form was built - which a stale row passes happily, because the number it prints
	# was right at that moment: the card that showed 2560x1440 under an override armed to 3840x2160 was measured
	# at nobody's transition. These steps drive the two fields the number is read from WHILE the row stands, so
	# only a restatement can answer them. The definition here is def-hr-track (640x360, no override): its own
	# size moves to 1280x720, the override is then armed and sized 3840x2160 - the bigger half - and taken off
	# again, which is the state the user reached by hand.
	'pick:encoderDefsList:3', 'delay:800', 'headroom:encoderDefHeadroom:before-follow',
	'combo:encoderDefRes:1280x720', 'delay:700', 'headroom:encoderDefHeadroom:shape-moved',
	'check:encoderDefLiveTick:1', 'delay:700',
	'combo:encoderDefLiveRes:3840x2160', 'delay:700', 'headroom:encoderDefHeadroom:override-on',
	'check:encoderDefLiveTick:0', 'delay:700', 'headroom:encoderDefHeadroom:override-off',
	'apply'
) -join ','

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names

$env:OBS_PREGATE_UIPROBE = $shots
$env:OBS_PREGATE_UISTEPS = $steps

# The quit is derived from the step list, never remembered: a scripted quit that outruns the chain closes the
# app under a widget a later step is about to measure, and every one of those steps then reports a run that
# never happened.
$chainMs = 0
$stepCount = ($steps -split ',').Count
foreach ($one in ($steps -split ',')) {
	if ($one -match '^delay:(\d+)$') { $chainMs += [Math]::Max(700, [int]$Matches[1]) }
	elseif ($one -match '^(page|tab):') { $chainMs += 1200 }
	else { $chainMs += 700 }
}
$quitAt = [Math]::Ceiling((3000 + $chainMs + 25000) / 1000.0)
pg_say "  note  chain: $stepCount steps, modelled $chainMs ms, quit scheduled at $quitAt s"
# -Verbose because the prune line the assertions below read is debug: without --verbose the file a case
# reads never carries it and the pair of checks turns vacuous.
$proc = pg_start_obs -Profile $profile -Collection $profile -Verbose -Actions ('settings@3,quit@' + $quitAt)
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$exited = pg_wait_self_exit $proc 150
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$saved = pg_save_log -Log $log -Name 't97-headroom'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't97-def-headroom-picklist'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)
$lines = $text -split "`n"

function CapOf([string]$tag) {
	$one = @($lines | Where-Object { $_ -match "pregate-ui headroom: tag='$tag' " }) | Select-Object -Last 1
	if (-not $one) { return "(no headroom line tagged '$tag')" }
	return $one.Trim()
}
function CapHas([string]$tag, [string]$needle) {
	return (CapOf $tag).Contains($needle)
}

# 1. The run measured what it claims to.
$doneLine = @($lines | Where-Object { $_ -match 'pregate-ui done: ' }) | Select-Object -First 1
$quitLine = @($lines | Where-Object { $_ -match "pregate: running 'quit'" }) | Select-Object -First 1
$doneCount = if ($doneLine) { [int]([regex]::Match($doneLine, 'done: (\d+) step').Groups[1].Value) } else { -1 }
pg_check ($doneCount -eq $stepCount) "the probe ran every step of its script (done says $doneCount, the script has $stepCount)"
$doneStamp = if ($doneLine) { [regex]::Match($doneLine, '\d\d:\d\d:\d\d\.\d+').Value } else { 'ABSENT' }
$quitStamp = if ($quitLine) { [regex]::Match($quitLine, '\d\d:\d\d:\d\d\.\d+').Value } else { 'ABSENT' }
pg_check ($doneStamp -ne 'ABSENT' -and $quitStamp -ne 'ABSENT' -and ($doneStamp.CompareTo($quitStamp) -lt 0)) `
	"the chain finished before the quit closed the app (done at $doneStamp, quit at $quitStamp)"
$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited
pg_check ($text -match 'pregate-ui armed') 'the UI probe armed (OBS_PREGATE_UIPROBE reached the dialog)'
pg_check ($text -match "pregate-ui step: $stepCount/$stepCount") "the step script ran through its last step ($stepCount steps)"
$misses = @([regex]::Matches($text, '(?m)^.*pregate-ui MISS: .*$'))
pg_check ($misses.Count -eq 0) ('no step missed (' + $misses.Count + ': ' +
	(($misses | ForEach-Object { $_.Value.Trim() }) -join ' | ') + ')')

# 1a. 'B-Frame as Reference' on the NVENC **H.264** form (the ask of 2026-12-17). The plugin used to
# hide this row for H.264 behind a decoder-compatibility note while nvenc.c always wrote
# useBFramesAsRef into the h264 config; the row now shows for every codec whose own caps query
# reports bref modes. The step's existence is already gated by the MISS check above (the fixture's
# five defs are all obs_nvenc_h264_tex, so a MISS here names the H.264 form specifically); these
# two read the row's content. The property form is reached by the label the user reads (the probe's
# field: verb - the form's rows live in two panes and the EncProp name lookup is the wrong channel
# here, which is what the 03:07 run measured). Only 'Disabled' is named - the mode list itself is
# the machine's NVENC caps answer, and a gate must not hardcode another box's GPU (9.9).
$brefRow = [regex]::Match($text, "(?m)^.*field: 'encoderDefView' row 'B-Frame as Reference' .*$")
pg_check ($brefRow.Success -and $brefRow.Value -match "= '[^']+'" -and $brefRow.Value -match 'QComboBox') `
	("the NVENC H.264 def form offers B-Frame as Reference as a choice with a current selection - " +
	 'the row HEVC and AV1 always had (' + $(if ($brefRow.Success) { $brefRow.Value.Trim() } else { 'ABSENT' }) + ')')
pg_check ($brefRow.Success -and $brefRow.Value -match '0:Disabled') `
	("and the list's first entry is Disabled, the mode the property adds unconditionally (" +
	 ($(if ($brefRow.Success) { $brefRow.Value.Trim() } else { 'ABSENT' })) + ')')

# 2. The codec's two rows are gone, and were there to be taken. The prune line prints only for a key
# obs_properties_get() actually found, so the pair of lines is what separates "this app removed them" from
# "NVENC never loaded" - a bare absence is green for both, and only one of them is the change under test.
pg_check ($text -match 'offers max_encode_width as a free-typed number') `
	'NVENC registered max_encode_width and this app took the row out of the form (the prune names a key it found)'
pg_check ($text -match 'offers max_encode_height as a free-typed number') `
	'and the same for max_encode_height - both halves, or a form could keep one of the two number boxes'

$open = CapOf 'open'
pg_check (CapHas 'open' 'headroom_labels=0') `
	"no form in the settings dialog still offers the two typed boxes - a card's def form or an advanced pane left showing them is counted by this same read ($open)"

# 3. A list, not a field to type into.
pg_check (CapHas 'open' 'editable=yes') "the size is typed as well as picked - one box, like the Rescale output resolution, so a half-value cannot be left behind ($open)"
pg_check (CapHas 'open' "head='Same as the highest configured resolution of this video track'") "the head entry names the reservation OBS makes for itself, which is what the top row now promises ($open)"
$entries = [int]([regex]::Match($open, 'entries=(\d+)').Groups[1].Value)
pg_check ($entries -eq 9) "the box lists the head entry plus exactly the eight sizes asked for, 8K downwards (entries=$entries)"
pg_check (CapHas 'open' "entries_order='Same as the highest configured resolution of this video track|7680x4320|5120x2880|3840x2160|2560x1440|1920x1080|1280x720|960x540|640x360'") `
	"and they are those eight sizes in that order, largest first - a list a person can read off the box and a gate can hold to ($open)"
pg_check ((CapHas 'open' "typed='1280x720'") -and (CapHas 'open' 'w=0') -and (CapHas 'open' 'h=0') -and
	(CapHas 'open' 'mark_shown=yes')) `
	'a definition that names nothing opens on the head entry - the field carries OBS s own number, the pair is empty and the mark is up, which is the state it is stored in rather than a default the box invented (9.19)'

# 3a. The head entry says its sentence in the LIST and shows a NUMBER in the FIELD. This is the ask of
# 2026-12-13 ("display the actual resolution that gets used as maximum, and make only that part editable"): the
# derived picture is what the person needs to see, and the words belong to the row rather than to the string the
# keyboard edits. The mark beside it is the difference between "OBS chose this" and "I typed this", and it must
# live in displayText() only - a commit that read the mark would read a size that is not a claim (9.14).
$openField = [regex]::Match($open, "typed='([^']*)'").Groups[1].Value
pg_check ($openField -match '^\d+x\d+$') `
	"the head entry shows the resolution OBS actually reserves as an editable size, not as the sentence ('$openField')"
pg_check (CapHas 'open' "typed_state=no") `
	"and the row knows those digits are its own, not the person's - a click away from here must not turn them into an explicit reservation ($open)"
pg_check (CapHas 'open' "floor='1280x720'") `
	"the number is the one the create path reserves with, asked of the pool's own arithmetic rather than re-derived from the canvas (9.14) ($open)"
# The mark that names the number as OBS's own has to sit OUTSIDE the editable string: this Qt's QLineEdit has no
# prefix/suffix, and the whole point of the round is that the field holds a size and nothing else - so the gate
# reads the label's own text and its own shown state beside the field's text.
pg_check ((CapHas 'open' "mark='(auto)'") -and (CapHas 'open' 'mark_shown=yes')) `
	"the derived number is marked as OBS's own, in a label beside the field rather than in the string the commit reads ($open)"
pg_check (-not (CapHas 'open' "typed='(auto)'")) `
	"and the mark never leaks into the editable text, where it would be parsed as a size that is not a claim ($open)"
$click = CapOf 'click'
# Three promises about ONE physical click on a derived row, each read from the widget's own record and none from a
# desktop state the harness deliberately never raises (9.10). The report of 2026-12-13 read "auto vanished and the
# focus of the box too" - and both halves of it are code, not luck: QLineEdit hands over the keyboard inside its own
# press handler, so a press the field swallows to open a list leaves a field nobody can type into; and a list shown
# while the button is STILL down arrives positioned with its current row under the cursor, so the release of that same
# click answers to that row - one click then both opened the list and chose a size, which is the (auto) mark vanishing.
pg_check (CapHas 'click' 'press_handled=1') `
  "the first click lets the line edit handle its own press - that handler is the one that takes the keyboard, so a field that never saw the press cannot hold the focus ($click)"
pg_check (CapHas 'click' 'opens_at_click=1') `
  "and the same click opens the list, on the release that completes it - never under the still-held button ($click)"
	pg_check ((CapHas 'click' 'mark_shown_after=yes') -and (CapHas 'click' 'index_after=0') -and (CapHas 'click' 'w_after=0') -and (CapHas 'click' 'h_after=0')) `
  "a click into the box is not a claim on the size: the derived number keeps its (auto) mark, stays on the head entry and writes nothing ($click)"
pg_check ((CapHas 'click' 'moved=no') -and (CapHas 'click' 'resized=no') -and (CapHas 'click' 'combo_move_events=0') -and (CapHas 'click' 'combo_resize_events=0')) `
  "and the click never moves the control it labels - Qt dismisses an open list on exactly those two events ($click)"
pg_say "  note  click read (popup visibility and focus stay desktop readings on a window the harness never raises): $click"

# 3b. Where the form put the row - the request itself (2026-12-12: "put Maximum encode buffers on top of
# rate control"), scored on the channel that decides it: the records the placing code wrote on the widget as it
# set it into the form's own QFormLayout (AGENTS 9.18 - layout order, never a rect comparison). in_form is the
# half that separates "a row of the plugin's form" from "a box someone parked under it", which is precisely what
# shipped until this round: the row was correct, and it sat after the encode settings.
pg_check (CapHas 'open' 'in_form=yes') `
	"the row is a row of the plugin's own form, not a box trailing it ($open)"
pg_check (CapHas 'open' "placement='above'") `
	"the form placed it above a named property, not at the end of the walk ($open)"
pg_check (CapHas 'open' "anchor='rate_control'") "the property it was set above is the rate control one ($open)"
pg_check (CapHas 'open' "above='Rate Control'") `
	"and it is really NVENC's own field being sat on - the plugin's words for that row, not a label this app wrote ($open)"
$rowIndex = [int]([regex]::Match($open, 'row=(\d+)').Groups[1].Value)
pg_check ($rowIndex -ge 0 -and $rowIndex -le 2) `
	"it lands at the head of the form's field order, where the typed pair used to be read (row=$rowIndex)"

# 4/5. The pick, the sentence it owes, and the value the file must carry.
$same = CapOf 'same'
pg_check ((CapHas 'same' "current='1280x720'") -and (CapHas 'same' 'w=1280') -and (CapHas 'same' 'h=720')) `
	"a pick names the size the plugin reads it as ($same)"
pg_check (CapHas 'same' "note=''") "reserving exactly what the session composites needs no warning, so the row keeps its sentence shut ($same)"

$below = CapOf 'below'
pg_check ((CapHas 'below' 'w=640') -and (CapHas 'below' 'h=360')) "the smaller pick is the value the box holds ($below)"
pg_check (CapHas 'below' 'This video track runs 1280x720') `
	"a reservation below the picture this track can run is SPOKEN on the row, not applied in silence (9.14) ($below)"

$fin = CapOf 'final'
pg_check ((CapHas 'final' "current='1280x720'") -and (CapHas 'final' "note=''")) `
	"the last pick is what the form holds when Apply writes, with nothing left to warn about ($fin)"

# 7. The keyboard, end to end: a typed size reaches the row that writes the file, and the two texts that cannot be
#    a promise are REFUSED - the sentence on the row says so and the stored pair does not move (9.14: an edited
#    number is a promise the engine keeps, and a refusal is spoken; a box that wrote whatever it was handed is the
#    half-value this row was built to retire).
$tk = CapOf 'typed'
pg_check ((CapHas 'typed' "typed='4096x2160'") -and (CapHas 'typed' 'typed_state=yes') -and
	(CapHas 'typed' 'w=4096') -and (CapHas 'typed' 'h=2160')) `
	"a size typed into the box and committed by Enter is the pair the row carries - 4096x2160, which no entry lists, and the row knows the digits came from the keyboard ($tk)"
pg_check ((CapHas 'typed' 'entries=9') -and (CapHas 'typed' "note=''")) `
	"and it neither appended itself to the list (one control, one pair - 9.11) nor earned a warning it does not need ($tk)"

$bj = CapOf 'badtext'
pg_check ((CapHas 'badtext' "current='12x3y'") -and (CapHas 'badtext' 'w=4096') -and (CapHas 'badtext' 'h=2160')) `
	"text that can never be a size is not written: the box shows what the fingers typed, the row keeps the last real pair ($bj)"
pg_check (CapHas 'badtext' "note='Type the size as WIDTHxHEIGHT") `
	"and the refusal is spoken on the row rather than swallowed ($bj)"

$tb = CapOf 'toobig'
pg_check ((CapHas 'toobig' 'w=4096') -and (CapHas 'toobig' 'h=2160') -and
	(CapHas 'toobig' "note='A buffer above 16384x16384")) `
	"a size past the codec's own ceiling is refused, spoken and never stored, so no session dies at init over a promise OBS made ($tb)"

# 5b. The mark may not move the control it labels (the ask of 2026-12-13).
# Arrowing through the list - or typing a size the list already holds - takes the row from "this number is OBS's" to
# "this number is mine". The first version of that restatement HID the (auto) label: its grid column collapsed, the
# combo was resized, and Qt closes a QComboBox popup the moment its combo moves, so the list vanished under the keys
# and the field lost focus with it ("as soon as you type or try to use the drop down the auto disappears causing the
# UI to rebuild making the drop down and field losing focus"). The mark is painted on and off now instead of shown,
# so the promise the row makes is geometric - and a geometric promise is gateable in a way a feeling at the window is
# not. The first two checks exist to prove the gesture HAPPENED (8 rule 2): a row whose mark never flipped would let
# every geometric claim below pass on a frozen widget. The gate is the Move/Resize the combo RECEIVED, not the
# popup's visibility: QComboBoxPrivateContainer closes a list on exactly those two events, and counting them works on
# the desktop of a suite run, which never raises the window (9.10) - the first version of this leg gated the popup and
# earned a red over a list the window manager had never drawn. The A/B that proves these four legs are not decoration
# was run on 2026-12-13: with the old hide/show mark, the SAME two keys grew the combo from 513 px to 543 px (the
# width of the mark's column) and the combo received 2 Moves and 2 Resizes; with the painted mark every counter reads 0.
$arrow = CapOf 'arrow'
pg_check (CapHas 'arrow' 'combo_move_events=0') 'the combo was never MOVED during the gesture' `
	"Qt dismisses an open list on exactly this event, so the popup would have closed: '$arrow'"
pg_check (CapHas 'arrow' 'mark_shown_before=yes') 'the row began on the head entry with the mark up' `
	"the gesture had no state to flip: '$arrow'"
pg_check (CapHas 'arrow' 'mark_shown_after=no') 'the two keys moved the row off the head entry' `
	"the arrows changed no state, so the survival checks would be a green over no gesture: '$arrow'"
pg_check (CapHas 'arrow' 'combo_resize_events=0') 'the combo was never RESIZED during the gesture' `
	"Qt dismisses an open list on exactly this event, so the popup would have closed: '$arrow'"
pg_check (CapHas 'arrow' 'moved=no') 'a restatement inside the row does not move the combo' `
	"the combo's position changed across the gesture: '$arrow'"
pg_check (CapHas 'arrow' 'resized=no') 'a restatement inside the row does not resize the combo' `
	"the combo's size changed across the gesture - the mark's column collapsed again: '$arrow'"
# What the desktop made of the popup and of the keyboard is printed, not gated: the harness never raises the window
# it measures (9.10), so a Qt::Popup over it and a focus reading inside it are the things the person at the desk
# confirms - gating them would dress a desktop state as a code property (8 rule 2).
pg_say "  note  arrow gesture (popup visibility and focus are desktop readings): $arrow"
pg_check (CapHas 'arrow' 'restored=yes') 'the measurement left the row where it found it' `
	"a step that commits the rendition it arrowed to decides what the next step measures: '$arrow'"
$arrowBack = CapOf 'arrowback'
pg_check ((CapHas 'arrowback' "typed='1280x720'") -and (CapHas 'arrowback' 'w=0') -and (CapHas 'arrowback' 'h=0')) `
	'the keyboard leg left the cleared row behind, so the artifact leg below measures what it always measured' `
	"$arrowBack"

# 6. The pair seeded before the launch that the box cannot list, and the one it can.
$auth = CapOf 'authored'
pg_check ((CapHas 'authored' 'w=2560') -and (CapHas 'authored' 'h=1600')) `
	"an off-list headroom a definition authored is honoured, never reset to the head entry ($auth)"
pg_check (CapHas 'authored' '(the value stored here)') `
	"and the list says whose value it is, instead of presenting it as a size the canvas can run ($auth)"

$rendition = CapOf 'rendition'
pg_check ((CapHas 'rendition' "current='3840x2160'") -and (CapHas 'rendition' 'w=3840') -and (CapHas 'rendition' 'h=2160')) `
	"a stored pair that IS one of the standard renditions resolves to that entry ($rendition)"
pg_check (-not (CapHas 'rendition' '(the value stored here)')) `
	"and is not marked as an authored oddity, which would offer one size twice under two wordings ($rendition)"
pg_check (CapHas 'rendition' 'mark_shown=no') `
	"and carries no auto mark either: a size the list names is the person's choice, and marking it OBS's own would put the two states in one picture ($rendition)"
$openEntries = [int]([regex]::Match($open, 'entries=(\d+)').Groups[1].Value)
$rungEntries = [int]([regex]::Match($rendition, 'entries=(\d+)').Groups[1].Value)
pg_check ($openEntries -gt 0 -and $rungEntries -eq $openEntries) `
	"the box keeps no duplicate entry for one size, and its length is the same whatever is compositing - no canvas row is injected now that the head entry promises exactly that (open=$openEntries, rendition=$rungEntries)"

$clr = CapOf 'cleared'
pg_check ((CapHas 'cleared' 'w=0') -and (CapHas 'cleared' 'h=0')) "the head entry takes the reservation away ($clr)"
pg_check (CapHas 'cleared' "note=''") "with nothing reserved there is nothing to say ($clr)"
# The trap this whole shape nearly shipped: the head entry's field carries a real number (the picture OBS
# reserves), so any commit path that parses the field instead of asking who wrote it would turn "OBS decides" into
# an explicit pair the file then claims the person chose. The digits stay a display: typed_state=no and the pair
# stays swept.
$clrField = [regex]::Match($clr, "typed='([^']*)'").Groups[1].Value
pg_check (($clrField -match '^\d+x\d+$') -and (CapHas 'cleared' 'typed_state=no') -and (CapHas 'cleared' 'w=0')) `
	"picking the head entry leaves the field showing OBS's own number with the pair still empty - a number the row produced is not a claim waiting for a click away ($clrField / $clr)"

# 3d. PER VIDEO TRACK - the correction of 2026-12-13, and the leg the whole feature was missing. The maximum
# encode buffer is a property of ONE track, read from that track's own two pictures: the resolution configured for
# it (its rescale output) and, when its resolution override is enabled, the size that override names - whichever is
# bigger. The user's words: "A 1080p track without an enabled resolution override would default to a maximum encode
# buffer of 1920x1080, a 720p track would have 1280x720 and so on." Both fixtures run on this 1280x720 session, so a
# box that sized a track against the session frame - which is what shipped until this round, because the empty
# override half fell through to the pipeline frame - fails here on the first check and cannot be argued green.
$tsmall = CapOf 'tracksmall'
pg_check ((CapHas 'tracksmall' "typed='640x360'") -and (CapHas 'tracksmall' "floor='640x360'")) `
	"a track configured for 640x360 shows ITS OWN resolution as the buffer OBS reserves, not the 1280x720 the session composites ($tsmall)"
pg_check ((CapHas 'tracksmall' 'w=0') -and (CapHas 'tracksmall' 'h=0') -and (CapHas 'tracksmall' 'typed_state=no')) `
	"and it stays OBS s own number rather than a stored pair - the plugin sizes that session at 640x360 by itself, so nothing is claimed in the file ($tsmall)"
$tover = CapOf 'trackover'
pg_check ((CapHas 'trackover' "floor='1920x1080'") -and (CapHas 'trackover' "typed='1920x1080'")) `
	"the same track with its resolution override enabled at 1920x1080 shows the BIGGER of its two pictures ($tover)"
pg_check ((CapHas 'trackover' 'w=0') -and (CapHas 'trackover' 'h=0') -and (CapHas 'trackover' 'mark_shown=yes')) `
	"and the override half is still OBS s arithmetic, marked as such: a track that can be switched up reserves the larger picture without anyone typing it ($tover)"
pg_say "  note  per-track reads: $tsmall"
pg_say "  note  per-track reads: $tover"

# 3e. The FOLLOW (round 13, the report of 2026-12-19 - "the resolution override is at 3840x2160 [but] the maximum
# encode buffers still displays 2560x1440"). The number a head entry carries is not a stored value and not the
# session frame: it is EncoderShapeResizeHeadroomFloor's reading of THIS definition - the larger of its configured
# resolution and the size its resolution override names. AGENTS 9.1 therefore binds it: a state derived from an
# editable value is restated on every change of the fields it derives from, never where the widget is created. The
# case that shipped measured the number at build time only (the two reads above select a def and read the row as the
# form left it), which is precisely how a row that never re-reads the pool stayed green.
#
# Each check reads BOTH channels the row owns - the digits in the field and the pair the row recorded as its own
# floor (propHeadroomFloorW/H) - because a field that kept an old number beside a new floor is the half-fixed state,
# and a verdict taken from one of them alone measures nothing (8 rule 2). The last pair is the state the user
# reached by hand: the override armed at 3840x2160 over a 1280x720 track.
$f0 = CapOf 'before-follow'
pg_check ((CapHas 'before-follow' "typed='640x360'") -and (CapHas 'before-follow' "floor='640x360'")) `
	"the row opens on the track s own 640x360, with that pair recorded as the floor it measures against ($f0)"
$f1 = CapOf 'shape-moved'
pg_check ((CapHas 'shape-moved' "typed='1280x720'") -and (CapHas 'shape-moved' "floor='1280x720'")) `
	"moving the definition s own resolution to 1280x720 moves the buffers row with it, with no rebuild in between ($f1)"
$f2 = CapOf 'override-on'
pg_check ((CapHas 'override-on' "typed='3840x2160'") -and (CapHas 'override-on' "floor='3840x2160'")) `
	"arming the resolution override at 3840x2160 makes the row name the bigger of the two pictures - the number the create path reserves buffers for (the 2026-12-19 defect) ($f2)"
pg_check ((CapHas 'override-on' 'typed_state=no') -and (CapHas 'override-on' 'mark_shown=yes') -and
	(CapHas 'override-on' 'w=0') -and (CapHas 'override-on' 'h=0')) `
	"and the number it moved to is still marked OBS s own with nothing committed - a restatement must not turn the track s picture into a reservation the person is now held to ($f2)"
$f3 = CapOf 'override-off'
pg_check ((CapHas 'override-off' "typed='1280x720'") -and (CapHas 'override-off' "floor='1280x720'")) `
	"and taking the tick back off brings it back - the row follows the state in both directions, so it cannot strand a promise about a picture this encode no longer runs ($f3)"
pg_say "  note  follow reads: $f1 / $f2 / $f3"

# 4 (the artifact). The file the pool is read from, after the dialog's Apply - both halves of the promise:
# the chosen pair IN, the cleared pair GONE, and the codec's own settings untouched by either write
# (AGENTS 9.5: removal is not finished until the key is swept; 9.14: gate what the consumer reads).
$poolFile = Join-Path $dir 'encoders.json'
pg_check (Test-Path -LiteralPath $poolFile) 'Apply wrote encoders.json, the document the pool is read from'
if (Test-Path -LiteralPath $poolFile) {
	$doc = Get-Content -LiteralPath $poolFile -Raw | ConvertFrom-Json
	$kept = @($doc.defs | Where-Object { $_.id -eq 'def-hr' })
	$clearedDef = @($doc.defs | Where-Object { $_.id -eq 'def-hr-authored' })
	$ids = @($doc.defs | ForEach-Object { $_.id })
	$missing = @('def-hr', 'def-hr-authored', 'def-hr-rendition', 'def-hr-track', 'def-hr-track-override') |
		Where-Object { $ids -notcontains $_ }
	pg_check ($missing.Count -eq 0) `
		"the five fixture definitions all survived the write (missing: $($missing -join ',') / ids: $($ids -join ','))"
	pg_check ((@($ids | Select-Object -Unique)).Count -eq $ids.Count) `
		"and the pool carries no duplicate id ($($ids.Count) defs, $(@($ids | Select-Object -Unique)).Count distinct)"
	if ($kept.Count -eq 1) {
		$ks = $kept[0].settings
		$kw = "$($ks.max_encode_width)"
		$kh = "$($ks.max_encode_height)"
		pg_check ($kw -eq '1280' -and $kh -eq '720') `
			"the pick landed in the settings object the plugin reads (max_encode_width='$kw' max_encode_height='$kh')"
		$knames = @($ks.PSObject.Properties.Name)
		pg_check ($knames -contains 'bitrate') "and the write left the codec's own settings in place ($($knames -join ','))"
	}
	if ($clearedDef.Count -eq 1) {
		$cs = $clearedDef[0].settings
		$cnames = @($cs.PSObject.Properties.Name)
		$left = $cnames -join ','
		pg_check (($cnames -notcontains 'max_encode_width') -and ($cnames -notcontains 'max_encode_height')) `
			"clearing SWEPT both keys out of the file - a stored pair sizes the session of a definition whose owner took the row back (left: $left)"
		pg_check ($cnames -contains 'bitrate') "and the sweep took nothing else with it (left: $left)"
	}
}

pg_say "  note  grabs and the saved log copy of every headroom: line: $shots ($saved)"

pg_verdict 't97-def-headroom-picklist'
exit $global:PGCODE


