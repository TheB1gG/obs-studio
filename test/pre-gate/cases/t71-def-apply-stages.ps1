# t71 - a definition edit survives the dialog's Apply, and Apply asks NOTHING (AGENTS.md 9.14, 9.12, 9.11)
#
# History, so the shape is not "improved" back. The report of 2026-11-25 was "it is not possible to change the
# encoder settings in the encoder definitions: I change NVENC's preset from P2 to P7 and it snaps back to P2 if I
# click apply". Measured, the write path was sound - the form's own buffer carried the new value, and "Apply to
# definition" staged it. What dropped the edit was the **Apply at the bottom of the Settings dialog**: it writes
# encoders.json from `destinationEdits`, and an unstaged form is not in that model - no box, no log line, no
# refusal, the pane just kept showing the value that had been dropped, which is what reads as a snap-back. The
# probe's `json:` verb is what separated the two: it prints `obs_data_get_json(view->GetSettings())`, the exact
# buffer the staging reads. The fix gave the dialog's Apply the pane's own staging closure
# (EncoderPoolPane::stageEdits, run by OBSBasicSettings::StagePendingEncoderDefEdits at the top of
# SaveDestinationsSettings), so one code path answers for both surfaces.
#
# The next round's answer was a modal box: Apply on a provider ladder row asked "the provider's numbers encode -
# are you sure?", and its Yes staged. The user's word of 2026-11-26 ended that: "remove the popups, they are
# redundant. If I already did chose ladder override and which destinations I don't need to get asked that again.
# And the worst thing is that this popup resets every change I did before."
#
# Both halves of that sentence are structural. **Redundant**: the fan-out (this definition is named by N slots on
# M cards, so the change lands on every consumer) and the provider row's arithmetic are printed on the pane above
# the buttons before the press - Attr.NamedBy, Attr.SharedRendition, Attr.Override with its mode and cards,
# Attr.MirrorClobber - and the ladder override is a **stored** choice, the mode's dropdown and the destination
# list. A box on Apply asks a question the page has already answered, on every press. **The reset**:
# QMessageBox::exec runs a nested event loop; a rebuild's deferred deleteLater is processed inside it, and a
# closure that then returns false stages nothing - the edits die with the widgets they were typed into. The crash
# of 2026-11-26 (c0000005 reading the form after the box, crash report 06-50-40) and the loss of 2026-11-25
# (Apply that staged nothing) are the same shape.
#
# The shapes this case pins now:
#
#   1. a definition **no provider owns** (origin "user", named by no slot): Apply stages it and asks nothing.
#   2. a **provider ladder row** named by no slot: Apply stages it with **no box at all**, and encoders.json
#      carries the new bitrate.
#   3. the pane's override row is the one surface that decides the mode: pick "dedicated" on
#      `encoderDefOverrideMode`, tick a card on `encoderDefOverrideCards`, Apply - encoders.json carries
#      `ladder_override: "dedicated"` and `override_destinations: [<the card's id>]`. Chosen once, stored.
#   4. a **second** Apply on the same row stages again and asks nothing: the state is on the definition, not on
#      the press.
#   5. a **field's own signal** stages the form - the pane's "Apply to definition" button was removed on
#      2026-12-09, because two surfaces that stage one form is what read as "which Apply do I press?" - and the
#      log names **which surface** ran, so the file's move is readable from the run's own log. The proof is an
#      ordering: the list row carries the new bitrate BEFORE the dialog's Apply is pressed (scored by line
#      index in 5b below, because the same `data:` line prints twice in this run).
#   5b. the uncommitted-work flag is **per pane**, and the probe prints it (`defpane:` -> form_edited=): clear
#      before a field is touched, set by the field, and therefore the dialog's Apply stages no form nobody
#      opened. The old shape lit one QLabel for **every** pane from a single edit, so Apply staged a pane the
#      user never visited and wrote a settings object onto a definition that had none.
#   6. **no modal box fires anywhere in the chain** (the probe's `dialog:` verb pressed nothing) and no refusal
#      line is written. That is this round's gate: it stops a confirmation box being added back to a staging
#      path, where its nested event loop would reset the form again.
#
# The step chain keeps a `delay:` after every `apply`: the press is queued, and the staging runs on the dialog's
# own event loop. `dialog:accept` stays in the probe for the surfaces that keep a box (the dialog's
# confirm-changes, the codec dropdown's two asks) - and the probe's note matters: `dialog:accept` answers a
# QMessageBox::question with result 1, which is neither Yes (0x4000) nor No (0x10000), so a handler comparing
# against Yes takes its refusal branch. The first three runs of the 2026-11-26 investigation measured a refusal
# while meaning to accept.
#
# Rows: the pool's defs come in file order and the profile's shared encode is appended last (t69's fixture is the
# proof), so row 0 is the ladder row and row 1 the free one in this fixture.

. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the probe runs in-process, so it needs the rundir binary"
	pg_verdict 't71-def-apply-stages'
	exit $global:PGCODE
}

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t71'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

# The fixture's two rows are the two classes. Both carry a "settings" object: a def with none opens a form whose
# x264 Bitrate row is not there (the rate-control group is what the stored settings expand), and the first run of
# this case missed its write on row 0 for exactly that reason - which showed up downstream as "the provider
# question never opened", because Apply with nothing pending asks nothing.
$poolJson = @'
{
  "version": 1,
  "defs": [
    { "id": "def-mirror-1080", "label": "1080p60 provider a", "kind": "video", "type": "obs_x264",
      "origin": "provider:a", "provider_row": "1080p60", "canvas_index": 0,
      "width": 1920, "height": 1080, "framerate": { "numerator": 60, "denominator": 1 },
      "settings": { "bitrate": 3000, "rate_control": "CBR" } },
    { "id": "def-free", "label": "nothing names me", "kind": "video", "type": "obs_x264", "origin": "user",
      "canvas_index": 0, "settings": { "bitrate": 1200, "rate_control": "CBR" } },
    { "id": "def-untouched", "label": "no step selects me", "kind": "video", "type": "obs_x264", "origin": "user",
      "canvas_index": 0, "settings": { "bitrate": 777, "rate_control": "CBR" } }
  ]
}
'@

$profile = 'pregate-t71-apply'
[void](pg_install_profile -Name $profile -Destinations 1)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), $poolJson)

$steps = @(
	'page:output', 'tab:0', 'click:encoderDefsToggle', 'delay:900',
	# The pane's own flag before any hand touched a field: a detail rebuild reads the definition, so
	# nothing is uncommitted yet - and a flag that lights by itself is the shared-flag defect returned.
	'defpane:encoderDefsList',
	# A - the free definition: the **field's own signal** stages it, and the dialog's Apply asks nothing
	'pick:encoderDefsList:1', 'delay:900', 'field:encoderDefView:Bitrate=4321', 'delay:700',
	'json:encoderDefView', 'data:encoderDefsList:1', 'defpane:encoderDefsList', 'apply', 'delay:1200',
	# B - the provider ladder row: no box, and the override row is the choice. The combo is picked by its
	#     entry's data ("dedicated") rather than by the locale's wording; the card is ticked by a substring of
	#     its name, and the dump after the tick is the read the assertions score.
	'pick:encoderDefsList:0', 'delay:900',
	'combo:encoderDefOverrideMode:dedicated', 'delay:400',
	# The card is ticked by its **name**, which is what the probe's list verb matches (README's
	# `list:<name>:<item>[=0]` row): the first run of this case passed `:1`, an index, and the verb answered
	# `MISS: no item '1' ... (items: Primary)` - a step that misses asserts nothing, and the dump below then
	# read `Primary=off`, which the case scored as a broken widget.
	'list:encoderDefOverrideCards:Primary', 'delay:300', 'list:encoderDefOverrideCards',
	'label:encoderDefOverrideTitle', 'label:encoderDefAttribution', 'delay:400',
	'field:encoderDefView:Bitrate=5678', 'delay:700',
	'json:encoderDefView', 'apply', 'delay:1500',
	# The attribution after the Apply: the mode and the cards are a **stored** state on the definition, and the
	# sentence the pane prints is built from that state - read before Apply it describes the def as saved
	# ("Mirrors Primary"), which is the truth of that moment. Both reads are kept: the one before the press is
	# the pending marker's channel, this one is the override the file will carry.
	'label:encoderDefAttribution:after-apply', 'delay:400',
	# The attribution block shows ONE sentence and keeps the rest behind the named disclosure (AGENTS 9.18:
	# the block above the property form is its height budget), so the override sentence is reached the way a
	# person reaches it - by opening the block - and the state the pane computed is read from the witness
	# line `defpane:` prints. Asserting the collapsed label for a sentence the design puts in the expanded
	# block measures the height budget, not the override.
	'click:encoderDefAttributionMore', 'delay:600', 'label:encoderDefAttribution:expanded',
	'defpane:encoderDefsList',
	# C - the same row a second time: asked nothing, staged again
	'pick:encoderDefsList:0', 'delay:900', 'field:encoderDefView:Bitrate=7777', 'delay:700',
	'json:encoderDefView', 'apply', 'delay:1500', 'data:encoderDefsList:0',
	# D - the retired button's replacement: write the field, then read the LIST ROW and the pane's own
	#     witness with **no press of any kind** between them. Under the old shape the row still carried the
	#     previous value here, because only a press moved the form's value into the pool; the row is the
	#     pool's surface (AGENTS 9.13), so its text is the proof the field's signal did the staging.
	'pick:encoderDefsList:1', 'delay:900', 'field:encoderDefView:Bitrate=1234', 'delay:700',
	'data:encoderDefsList:1', 'defpane:encoderDefsList',
	'delay:600', 'apply', 'delay:1500', 'close'
) -join ','

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names

$env:OBS_PREGATE_UIPROBE = $shots
$env:OBS_PREGATE_UISTEPS = $steps
# quit@80 sits past the chain (its delays and 300 ms steps run to ~40 s) so the verdict rests on a session that
# closed itself (AGENTS 3: never finish a run by killing OBS).
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'settings@3,quit@80'
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$exited = pg_wait_self_exit $proc 170
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name 't71-apply-stages'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't71-def-apply-stages'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)
$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# 1. The probe ran, and every step found its widget. Reaching the last step is also the proof the chain was never
#    parked inside a modal: a chain that parks on `apply` never prints the steps after it.
pg_check ($text -match 'pregate-ui armed') 'the UI probe armed (OBS_PREGATE_UIPROBE reached the dialog)'
$stepCount = $steps.Split(',').Count
pg_check ($text -match "pregate-ui step: $stepCount/$stepCount") `
	"the step script ran through its last step ($stepCount steps)"
$misses = @([regex]::Matches($text, '(?m)^.*pregate-ui MISS: .*$'))
pg_check ($misses.Count -eq 0) ('no step missed (' + $misses.Count + ': ' +
	(($misses | ForEach-Object { $_.Value.Trim() }) -join ' | ') + ')')

# 2. No popup. This is the round's own assertion: the probe's `dialog:` verb pressed nothing, the refusal
#    sentence the box wrote on its No is gone, and so is the label that carried it on the pane.
$boxes = @([regex]::Matches($text, "pregate-ui dialog: pressed '(&\w+)' on '"))
pg_check ($boxes.Count -eq 0) ('Apply opened no modal box at all (' + $boxes.Count + ': ' +
	(($boxes | ForEach-Object { $_.Groups[1].Value }) -join ',') + ')')
pg_check ($text -notmatch 'was refused') 'the refusal sentence is gone: nothing refuses an edit any more'
pg_check ($text -notmatch 'encoderDefRefused') 'the refusal label is gone with the box that wrote it'

# 3. The form's own buffer carried every write (`json:` prints obs_data_get_json of the form's settings - the
#    exact buffer the staging reads), so a file that disagrees is the staging's failure and not the widget's.
$json = @([regex]::Matches($text, "(?m)^.*pregate-ui json: 'encoderDefView' stored settings \(\d+ bytes\) = (.*?)\s*$") |
	ForEach-Object { $_.Groups[1].Value })
# The count comes from the step script, not from a constant: the chain reads the form buffer three times
# (A, B, C). The fourth write, D, is scored elsewhere - on the **list row** it moved and on the staging line
# its field's signal printed - because with the pane's Apply button retired there is no press left to read a
# buffer for. The hardcoded 4 asked for a read the script never issues; every run of this case, back to
# 2026-11-26, printed 3.
$jsonSteps = ([regex]::Matches($steps, 'json:encoderDefView')).Count
pg_check ($json.Count -eq $jsonSteps) ("the form buffer was printed at every write ($($json.Count) times, the script asks for $jsonSteps)")
if ($json.Count -ge 3) {
	pg_check ($json[0] -match '"bitrate":\s*4321') "the free definition's form held 4321 before Apply ($($json[0]))"
	pg_check ($json[1] -match '"bitrate":\s*5678') "the ladder row's form held 5678 before Apply ($($json[1]))"
	pg_check ($json[2] -match '"bitrate":\s*7777') "the second press on the same row held 7777 ($($json[2]))"
}

# 4. The override row answered on its own widgets, and round 79b's locale-key paint stays pinned: the mode combo
#    answers with its entry's data, the destination list prints the id behind the card name, the section's title
#    is a resolved string, and the attribution states the mode instead of the "changes no stream" sentence.
# The combo's own note shape: the probe prints `combo: '<name>' -> '<entry text>' data='<value>'` (README's
# `combo:` row) - the case scraped an older `= '…' (entry N data='…')` shape and captured nothing, which it
# then reported as a combo that answered no mode. The mode is scored on the stored value, not the words.
$mode = @([regex]::Matches($text,
	"(?m)^.*pregate-ui combo: 'encoderDefOverrideMode' -> '[^']*' data='([^']*)'") |
	ForEach-Object { $_.Groups[1].Value })
pg_check (($mode -join ',') -match 'dedicated') ("the mode combo answered dedicated ($($mode -join ','))")
# The destination ids the fixtures build are letters (a, b, c), not numbers: the id behind the card name is
# what the note prints, so the pattern takes any id.
pg_check ($text -match "list: 'encoderDefOverrideCards' item '[^']*' checked=yes data='[a-z0-9]+'") `
	'the destination list ticks a real card and prints the id behind its name'
$cards = @([regex]::Matches($text, "(?m)^.*pregate-ui list: 'encoderDefOverrideCards' \d+ item\(s\): (.*)$") |
	ForEach-Object { $_.Groups[1].Value })
pg_check ($cards.Count -ge 1) 'the card list was dumped after the tick'
if ($cards.Count -ge 1) {
	pg_check ($cards[-1] -match '=on data=') "the dump shows the ticked item ($($cards[-1]))"
	pg_check ($cards[-1] -notmatch 'No streaming') "the list holds cards, not the filler ($($cards[-1]))"
}
$labels = @([regex]::Matches($text, "(?m)^.*pregate-ui label: 'encoderDefOverrideTitle' text='([^']*)'") |
	ForEach-Object { $_.Groups[1].Value })
pg_check ($labels.Count -ge 1) 'the override section announced its title on the widget'
if ($labels.Count -ge 1) {
	pg_check ($labels[-1] -notmatch 'Basic\.Settings') "the title's locale key resolves ($($labels[-1]))"
	pg_check ($labels[-1].Length -gt 0) 'the title is not empty'
}
$why = @([regex]::Matches($text, "(?m)^.*pregate-ui label: 'encoderDefAttribution' text='([^']*)'") |
	ForEach-Object { $_.Groups[1].Value })
pg_check ($why.Count -ge 1) 'the attribution block printed on the chosen row'
if ($why.Count -ge 1) {
	pg_check ($why[-1] -notmatch 'no stream') 'an override definition stops reading as an edit that changes no stream'
}
# The override sentence is the block's SECOND line. The collapsed label carries only `lines.first()` (the
# mirror sentence, AGENTS 9.18's height budget), and the opened disclosure's text is joined with newlines -
# which OBS's logger writes as **separate records**, so a `text='…'` capture ends at the first newline and
# can never reach it. Search the whole text, which is what t69's attribution checks do and why (its comment
# names the probe's multi-line trap), and pin the mode word and the chosen card beside the sentence: the
# check then answers "which override, on whose card", not merely that some line mentions one.
pg_check ($text -match 'Ladder override') 'the opened attribution states the ladder override on the chosen row'
# The companion to the mode's DATA check above. That one proves the slot stores 'dedicated'; this one proves the
# control says so in words a person can read, on the channel the widget actually answers on (AGENTS 8 rule 2).
# The probe prints the entry it selected:
#   pregate-ui combo: 'encoderDefOverrideMode' -> 'Override my destinations only (an encode session of its own)' data='dedicated'
# The old pattern grepped a different sentence - "ladder override (dedicated encode): …", composed in
# OBSBasicSettings_Destinations.cpp on the **fetched ladder row** - which this scenario never reaches, because it
# stages an override on a hand-made definition without asking a provider. So the check could only ever be red on
# wording it never had a chance to print. The card the tick chose is asserted above (the
# encoderDefOverrideCards item), and the pane's own computed state below (the defpane: reasons witness).
pg_check ($text -match "(?m)^.*pregate-ui combo: 'encoderDefOverrideMode' -> '[^']*encode session of its own[^']*' data='dedicated'") `
	'the dedicated mode is stated in the words the product speaks, not only by its data'
# The pane's own computed state, read from the witness line `defpane:` prints: the override is not inferred
# from encoders.json, it is what the pane worked out (AGENTS 9.2). The tick's card must appear by name.
pg_check ($text -match "(?m)^.*defpane: pane \d+ .*id='def-mirror-1080'.*reasons\{[^}]*override=yes[^}]*dedicated=yes") `
	'the pane computed the dedicated override on the row it shows (the reasons witness)'
pg_check ($text -match "reasons\{[^}]*override_cards='[^']*Primary[^']*'") `
	'the reasons name the card the tick chose, by its display name'


# 5. The two surfaces a definition's form now has - the field's own signal, and the dialog's Apply as the net
#    under it - and the log names **which one** ran (AGENTS 9.11: a run is readable from its file). The total
#    count is deliberately not pinned: a field answers per keystroke and stages per keystroke, and asserting a
#    number here rewards noise instead of behaviour (AGENTS 9.16's logging rule, same reasoning).
$staged = @([regex]::Matches($text, "encoder defs: staged the form of definition '([^']+)' \(([^)]+)\)"))
$byField = @($staged | Where-Object { $_.Groups[2].Value -like 'a field of the form*' })
$byApply = @($staged | Where-Object { $_.Groups[2].Value -like "the dialog's Apply*" })
pg_check ($byField.Count -ge 4) "each edited field staged itself with no press ($($byField.Count) field lines)"
pg_check ($byApply.Count -ge 3) "the dialog's Apply ran as the net under them ($($byApply.Count) Apply lines)"
pg_check (@($byField | Where-Object { $_.Groups[1].Value -eq 'def-free' }).Count -ge 1) `
	'a keystroke in the free definition reached the pool on its own signal'
pg_check (@($byApply | Where-Object { $_.Groups[1].Value -eq 'def-mirror-1080' }).Count -ge 1) `
	'the dialog still stages on its own account - the net under the field signals is not dead code'
# The staging line names the surface AND what it staged ("... (the dialog's Apply as a dedicated ladder
# override on 1 card(s))" - AGENTS 9.11 wants the source spoken), so these are prefixes, not full matches.
# The retired surface leaves no trace in any channel, log included (AGENTS 9.5: a retired thing sweeps its
# names, and this line used to print its label).
pg_check ($text -notmatch 'Apply to definition') 'the retired button names nothing in the log'
pg_check ($text -notmatch 'encoderDefPending') 'the retired hint widget is gone from every dump'

# 5b. The ordering that IS this round: the list row carried the new bitrate **before** the dialog was pressed.
#     Line indices rather than step tags - the same `data:` line prints twice in this run, and a case that
#     scores the wrong one measures a state that no longer exists (AGENTS 8 rule 9: the witness is the value).
function Find-LastLineIndex {
	param([string]$pattern)
	$found = -1
	for ($i = 0; $i -lt $script:logLines.Count; $i++) {
		if ($script:logLines[$i] -match $pattern) { $found = $i }
	}
	return $found
}
$script:logLines = $text -split "`n"
$rowRead = -1
for ($i = 0; $i -lt $script:logLines.Count; $i++) {
	# The row's own label carries an apostrophe - "720p30 (the session's) x264 CBR 1234" - so the text
	# cannot be spanned with [^']* (AGENTS 8 rule 9: a probe field value is quoted with ', and an apostrophe
	# inside a string the probe prints truncates the match). The UserRole to the left pins which row this
	# is, and . cannot cross a line, so the read stays inside the one data: line it came from.
	if ($script:logLines[$i] -match "data: 'encoderDefsList' row 1 UserRole='def-free' text='.*1234") {
		$rowRead = $i
		break
	}
}
$fieldStage = Find-LastLineIndex "staged the form of definition 'def-free' \(a field of the form"
$applyStage = Find-LastLineIndex "staged the form of definition 'def-free' \(the dialog's Apply"
pg_check ($rowRead -ge 0) 'the list row printed the bitrate a field was typed into, with no press before it'
pg_check ($fieldStage -ge 0 -and $rowRead -ge 0 -and $fieldStage -lt $rowRead) `
	"the field staged the pool before the row was read (staging at line $fieldStage, row read at $rowRead)"
pg_check ($applyStage -gt $rowRead) `
	"the dialog's Apply came after the row was already right (Apply at line $applyStage, row read at $rowRead)"

# 5c. The per-pane flag, printed by the probe's own witness (AGENTS 9.12). The first read is the state before
#     any hand touched a field: a flag that lights by itself is the shared-flag defect back, and the pane that
#     lights alone is the one whose form wrote to the file.
$flags = @([regex]::Matches($text, "defpane: pane \d+ [^\r\n]*form_edited='(yes|no)'") |
	ForEach-Object { $_.Groups[1].Value })
pg_check ($flags.Count -ge 3) "the pane printed its uncommitted-work flag at every read ($($flags.Count))"
if ($flags.Count -ge 1) {
	pg_check ($flags[0] -eq 'no') "the flag was clear before any field was touched ($($flags[0]))"
}
pg_check ($flags -contains 'yes') 'a field edit raised the flag on the pane that holds the form'
# (The message is double-quoted: a single-quoted string containing "file's" closes at the apostrophe, and the
#  rest of the line runs as a command - the first run of this case ended in ERROR at this line, with the
#  parser's complaint pointing at the bareword "s" left behind.)
pg_check ($text -match 'as a dedicated ladder override on \d+ card\(s\)') `
	"the staging line names the mode and the cards, so the file's override is readable from the log"

# 6. The artifact the resolver reads: encoders.json, parsed as JSON. (The first version of this case used lazy
#    regex spans and the first [\s\S]* walked into the neighbour's settings - the file is structured, parse it.)
$file = Join-Path $dir 'encoders.json'
pg_check (Test-Path $file) 'encoders.json exists after the dialog closed'
$pool = if (Test-Path $file) { [System.IO.File]::ReadAllText($file) } else { '' }
$doc = $null
if ($pool) { try { $doc = $pool | ConvertFrom-Json } catch { $doc = $null } }
pg_check ($null -ne $doc -and @($doc.defs).Count -ge 2) ("encoders.json parses and carries the fixture's defs (" +
	@($doc.defs).Count + ' defs)')
$defOf = {
	param($id)
	@($doc.defs) | Where-Object { $_.id -eq $id } | Select-Object -First 1
}
$free = & $defOf 'def-free'
$mirror = & $defOf 'def-mirror-1080'
pg_check ($null -ne $free -and $null -ne $mirror) 'both fixture definitions are in the file the resolver reads'
pg_check ("$($free.settings.bitrate)" -eq '1234') "the free definition carries the last write ($($free.settings.bitrate))"
pg_check ("$($mirror.settings.bitrate)" -eq '7777') "the ladder row carries the second write ($($mirror.settings.bitrate))"
# The provider row is still a provider row: the override is a state on the **same** definition, and the origin the
# next fetch matches on is intact (AGENTS 9.4: the provider's data is stored and forwarded).
pg_check ("$($mirror.origin)" -eq 'provider:a') "the definition kept its provider origin ($($mirror.origin))"
pg_check ("$($mirror.provider_row)" -eq '1080p60') "the definition kept its provider row ($($mirror.provider_row))"
pg_check ("$($mirror.ladder_override)" -eq 'dedicated') "the override mode is in the file ($($mirror.ladder_override))"
$oc = @($mirror.override_destinations) | ForEach-Object { "$_" }
pg_check ($oc.Count -ge 1) "the override names the card(s) it applies to ($($oc -join ','))"
pg_check ($oc -notmatch 'None') "the file carries ids, never a widget label ($($oc -join ','))"
pg_check ("$($free.ladder_override)" -eq '') "the free definition carries no override ($($free.ladder_override))"
pg_check ($pool -notmatch '9999') 'the retired refusal value reaches no file'
# The definition no step ever selected. The dialog's Apply stages **only the panes that carry the flag**, so
# this row has to reach the file exactly as the fixture wrote it: the old shared `pending` QLabel was lit on
# every pane by one edit, and Apply then staged a form nobody had opened (AGENTS 9.12, measured 2026-12-09).
$untouched = & $defOf 'def-untouched'
pg_check ($null -ne $untouched) 'the definition no step selected survived the write'
pg_check ("$($untouched.settings.bitrate)" -eq '777') "it kept the bitrate it shipped with ($($untouched.settings.bitrate))"
pg_check ($text -notmatch "staged the form of definition 'def-untouched'") `
	'no pane staged a definition nobody selected - the Apply stages per pane, not for all of them'
# The same read as the ordering check above, and the same apostrophe rule (AGENTS 8 rule 9): the row's text
# holds "the session's", so the value is matched with . and the line that answered goes into the message - a
# green that prints nothing cannot be told apart from a reader that never found the line (8 rule 2).
$row1234 = @($script:logLines | Where-Object {
	$_ -match "data: 'encoderDefsList' row 1 UserRole='def-free' text='.*1234" }) | Select-Object -First 1
pg_check ($null -ne $row1234) ('the list row the pool feeds prints the staged bitrate (' + $row1234 + ')')

pg_verdict 't71-def-apply-stages'
exit $global:PGCODE
