# t104 - the Tracks section's ladder import: a hand-typed endpoint can be handed a provider-shaped ladder
#        JSON, and a predefined service must not be offered the control.
#
# The document this writes is [Stream-<id>] MultitrackVideoConfigOverride - the key the session feeds as
# custom_config when the destination carries no provider address to ask (BasicOutputHandler's precedence: the
# developer-mode ladder file, then the provider, then this document), and the reader of which AGENTS 9.11 kept
# when the Stream tab's expert JSON box was retired. The reader has been in the tree since; the widget is what
# never landed, so until now the only way to give a custom destination a ladder was to edit basic.ini by hand.
#
# What it pins down, in the order the person meets it:
#   - custom-only visibility: the row is **shown** on the card whose endpoint resolved to rtmp_custom and
#     **hidden** on the card that resolved to rtmp_common, with BOTH cards open so the second reading is the
#     rule and not a collapsed section (AGENTS 9.2: the widget is the source of truth for what the UI offers;
#     AGENTS 9.18: a widget hidden by its parent proves nothing about a rule);
#   - a refusal is a refusal and not a half-import: a path that does not exist and a JSON object with no
#     encoder_configurations each leave doc='none', ladder_doc='0' and video_tracks='1' exactly where they
#     were, name themselves on the row and in the log, and leave Remove disabled - the button is enabled by
#     the **state**, never by text a person typed into a field;
#   - a valid document arms the rendition route: doc='usable', ladder_doc='2', video_tracks 1 -> 2 and
#     golive='yes'. The tick is written by the import because hasMultitrackLadder() is the tick AND a source,
#     so an import that left the tick at its custom-card default (off, there being nothing to ask) would put
#     the ladder on the card and the profile's one encode on the wire - the AGENTS 9.14 lie;
#   - one parser answers both sides: the rendition count on the row comes from ladderDocumentStateOf(), the
#     same function the arming test and create_video_encoders are built on (AGENTS 9.14);
#   - Remove takes it back: doc='none', ladder_doc='0', video_tracks='1';
#   - Apply persists (invariant 8): basic.ini carries the document and its source after the quit;
#   - Cancel writes nothing: a second profile, the same import, and `close` (the probe's Cancel) instead of
#     `apply` - the two keys are **absent** from that profile's basic.ini. The absence of the keys is the
#     channel, not a file hash: OBS rewrites basic.ini at quit on its own, so a hash would compare the wrong
#     thing (AGENTS 8 rule 2: assert the channel the subject answers on).
#
# No ingest and no session: every claim here is a widget state, a model read or a profile key, and the gate
# runs on a loaded box for that reason (§3's idle rule belongs to the frame count). The wire half of this same
# document is t43 (a ladder from a file) and t48 (a ladder from a stored document), which drive real
# multitrack sessions off the very key this control writes.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the gate runs the rundir binary"
	pg_verdict 't104-ladder-import-custom'
	exit $global:PGCODE
}

$scratchDir = Join-Path $PG.Root 'scratch\tmp\t104'
[void](New-Item -ItemType Directory -Force -Path $scratchDir)
$goodPath = Join-Path $scratchDir 'ladder-good.json'
$badPath = Join-Path $scratchDir 'ladder-not-a-ladder.json'
$missingPath = Join-Path $scratchDir 'ladder-does-not-exist.json'

# The provider's own shape, read from the implementation and not invented (AGENTS 3e): the ladder is
# encoder_configurations[], an entry is **flat** (type/width/height/framerate/gpu_scale_type/canvas_index with
# the quality knobs inside settings{}), the bitrate is settings.bitrate, bitrate_interpolation_points is a
# sibling of settings, and a successful answer carries **no** top-level status - that is the rejection shape.
[System.IO.File]::WriteAllText($goodPath, @'
{
  "audio_configurations": { "live": [ { "channels": 2, "bitrate": 128, "codec": "aac" } ], "vod": [] },
  "encoder_configurations": [
    { "type": "obs_x264", "width": 1280, "height": 720,
      "framerate": { "numerator": 30, "denominator": 1 },
      "gpu_scale_type": "bilinear", "canvas_index": 0,
      "bitrate_interpolation_points": [0, 60, 100],
      "settings": { "bitrate": 3000, "rate_control": "CBR", "keyint_sec": 2, "preset": "veryfast" } },
    { "type": "obs_x264", "width": 640, "height": 360,
      "framerate": { "numerator": 30, "denominator": 1 },
      "gpu_scale_type": "bilinear", "canvas_index": 0,
      "bitrate_interpolation_points": [0, 60, 100],
      "settings": { "bitrate": 700, "rate_control": "CBR", "keyint_sec": 2, "preset": "veryfast" } }
  ],
  "ingest_endpoints": [ { "url": "rtmp://127.0.0.1:1/live/{stream_key}", "authentication": "fixture-key" } ],
  "meta": { "config_id": "pregate-t104", "schema_version": "2025-01-25", "service": "PRE-GATE",
            "required_encode_resource_estimate_percent": 10 }
}
'@)
# A JSON object that is not a ladder - the shape the retired box left profiles in, and the one the session
# refuses with "Missing video encoder configurations". The gate demands the refusal, not the fallback.
[System.IO.File]::WriteAllText($badPath, '{"meta":{"config_id":"pregate-t104"},"audio_configurations":{"live":[]}}')

$profile = 'pregate-t104'
$cancelProfile = 'pregate-t104-cancel'
foreach ($who in @($profile, $cancelProfile)) {
	[void](pg_install_profile -Name $who -Destinations 2)
	[void](pg_install_collection -Name $who)
	$dir = Join-Path $PG.Profiles $who
	$ini = Join-Path $dir 'basic.ini'

	# a owns a hand-typed endpoint - the card the control is for; b owns a service of the predefined type,
	# which is the state the row must stay hidden on. Neither carries the GoLive tick: a's answer has to come
	# from the rule (nothing to ask, so off) for the import writing it on to be the measurement, and b is
	# switched off outright so that this case sends nothing anywhere.
	$aAnchor = "[Stream-a]`nName=Primary`nEnabled=true`nFollowsProfileService=true"
	$bAnchor = "[Stream-b]`nName=Backup`nEnabled=true`nOwnService=true"
	$cur = [System.IO.File]::ReadAllText($ini)
	pg_check $cur.Contains($aAnchor) "the installed profile of $who carries destination a"
	pg_check $cur.Contains($bAnchor) "the installed profile of $who carries destination b"
	$withA = $cur.Replace($aAnchor, ($aAnchor.Replace('FollowsProfileService=true', 'OwnService=true')))
	$withAB = $withA.Replace($bAnchor, ($bAnchor + "`nEnableMultitrackVideo=false"))
	[System.IO.File]::WriteAllText($ini, $withAB)

	[System.IO.File]::WriteAllText((Join-Path $dir 'service_a.json'),
		'{"type":"rtmp_custom","settings":{"server":"rtmp://127.0.0.1:1/live/{stream_key}","key":"pregate-t104-key-a"}}')
	[System.IO.File]::WriteAllText((Join-Path $dir 'service_b.json'),
		'{"type":"rtmp_common","settings":{"server":"rtmp://127.0.0.1:1/live","key":"pregate-t104-key-b","service":"Test"}}')
}

# One probe launch, its log handed back through a file. The checks print into the transcript as they run, so
# the function must not also return the log text: a PowerShell function that emits lines AND returns a value
# hands its caller an array of both (AGENTS 8 rule 8's family - the quiet reader that reports success).
function Run-Probe {
	param([string]$Prof, [string]$Tag, [string[]]$StepList, [string]$OutFile, [int]$QuitAt = 55)

	$steps = $StepList -join ','
	$count = ($steps -split ',').Count
	$shots = Join-Path $PG.Root "scratch\tmp\uishots\probe-t104-$Tag"
	$crashesBefore = pg_crash_names
	$logsBefore = pg_log_names
	$env:OBS_PREGATE_UIPROBE = $shots
	$env:OBS_PREGATE_UISTEPS = $steps
	$proc = pg_start_obs -Profile $Prof -Collection $Prof -Actions "settings@3,quit@$QuitAt"
	Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

	$exited = pg_wait_self_exit $proc 200
	$exitCode = -1
	if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
	else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
	Start-Sleep -Seconds 2

	$log = pg_newest_log $logsBefore
	pg_save_log -Log $log -Name "t104-$Tag"
	if (-not $log) {
		pg_check $false "OBS wrote a log file for $Tag"
		return
	}
	$text = [System.IO.File]::ReadAllText($log.FullName)
	[System.IO.File]::WriteAllText($OutFile, $text)
	pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

	$lastStep = 0
	foreach ($m in [regex]::Matches($text, 'pregate-ui step: (\d+)/')) { $lastStep = [Math]::Max($lastStep, [int]$m.Groups[1].Value) }
	pg_check ($text -match 'pregate-ui armed') "the probe armed for $Tag, so the widget steps below ran"
	pg_check ($lastStep -ge ($count - 2)) "the chain ran to the end of its script for $Tag (step $lastStep of $count)"
	pg_check ($text -notmatch 'pregate-ui MISS') "every step found its widget for $Tag"
}

function MtvOf {
	param([string]$t, [string]$id)
	@([regex]::Matches($t, "(?m)^.*pregate-ui mtv: '$id' .*$") | ForEach-Object { $_.Value.Trim() })
}

# One field out of one mtv: line, quoted with ' by the probe. Empty when the column is missing, which the
# caller's message prints - a broken reader and a broken widget must not read the same (AGENTS 8 rule 9).
function FieldOf {
	param([string]$line, [string]$field)
	$m = [regex]::Match($line, [regex]::Escape("$field='") + "([^']*)'")
	if ($m.Success) { return $m.Groups[1].Value }
	return ''
}

# --------------------------------------------------------------------------- the apply run
Run-Probe -Prof $profile -Tag 'apply' -OutFile (Join-Path $scratchDir 'run1-obs.log') -StepList @(
	'page:output', 'tab:0',
	'click:destinationExpander#0', 'click:destinationExpander#1', 'delay:700',
	'mtv:a', 'mtv:b',
	'click:destLadderImportClearButton_a', 'delay:300',
	"text:destLadderImportPath_a:$missingPath", 'delay:500', 'mtv:a',
	"text:destLadderImportPath_a:$badPath", 'delay:500', 'mtv:a',
	"text:destLadderImportPath_a:$goodPath", 'delay:900', 'mtv:a', 'label:destLadderImportState_a',
	'click:destLadderImportClearButton_a', 'delay:900', 'mtv:a',
	"text:destLadderImportPath_a:$goodPath", 'delay:900', 'mtv:a',
	'apply', 'delay:1500',
	'close'
)

# MtvOf hands back an array; the call sites wrap it in @() because PowerShell **unrolls a single-element
# array into the string itself**, and then $lines[0] is a character rather than a line - which reads as an
# absent column on a widget line that carries it (the first run of this case blamed import_row on a provider
# card whose line in fact said import_row='hidden'; AGENTS 8 rule 9's family: a broken reader, not a broken
# widget, and the message printing '' rather than 'hidden' is what showed it).
$text = [System.IO.File]::ReadAllText((Join-Path $scratchDir 'run1-obs.log'))
$mtvA = @(MtvOf $text 'a')
$mtvB = @(MtvOf $text 'b')
pg_check ($mtvA.Count -ge 6) "the card was read at each state of the import (saw $($mtvA.Count) of 6 mtv: lines for a)"
pg_check ($mtvB.Count -ge 1) 'the provider card was read too, so the visibility pair below is a pair'
if ($mtvA.Count -lt 6 -or $mtvB.Count -lt 1) {
	pg_verdict 't104-ladder-import-custom'
	exit $global:PGCODE
}

# ---- the two cards, both open: the rule owns the row (AGENTS 9.2, AGENTS 9.18)
$atRest = $mtvA[0]
$customA = FieldOf $atRest 'custom'
$rowA = FieldOf $atRest 'import_row'
$doc0 = FieldOf $atRest 'doc_staged'
$vt0 = FieldOf $atRest 'video_tracks'
	# tick= is the widget's own state; golive= is the arming read, whose default for an absent key is **on**
	# on purpose (AGENTS 3e: a profile that never carried the key streamed the ladder it always streamed).
	# The card the case starts on carries no key, so the honest expectation is the widget: off, because a
	# hand-typed endpoint has nothing to ask.
$tick0 = FieldOf $atRest 'tick'
pg_check ($customA -eq 'yes') "the hand-typed endpoint is a custom one (custom='$customA')"
pg_check ($rowA -eq 'shown') "the import row is on the custom card (import_row='$rowA')"
pg_check ($doc0 -eq 'none' -and $vt0 -eq '1' -and $tick0 -eq 'no') `
	"the card starts with no ladder, one video track and the tick at its nothing-to-ask default (doc_staged='$doc0' video_tracks='$vt0' tick='$tick0')"

$provider = $mtvB[0]
$customB = FieldOf $provider 'custom'
$rowB = FieldOf $provider 'import_row'
pg_check ($customB -eq 'no') "the predefined service is not a custom endpoint (custom='$customB')"
pg_check ($rowB -eq 'hidden') `
	"the import row stays off the provider card while its own card is open, so the reading is the rule and not a collapsed section (import_row='$rowB')"

# ---- nothing to take away yet: the button answers the state, not the field's text
$clearClicks = @([regex]::Matches($text, "(?:clicked|queued a click on) 'destLadderImportClearButton_a' enabled=(\w+)") |
	ForEach-Object { $_.Groups[1].Value })
$clearDisabled = @($clearClicks | Where-Object { $_ -eq 'no' }).Count
$clearEnabled = @($clearClicks | Where-Object { $_ -eq 'yes' }).Count
pg_check ($clearClicks.Count -ge 2 -and $clearDisabled -ge 1) `
	"Remove is disabled while the card holds no ladder (click states: $($clearClicks -join ','))"

# ---- refusal one: a path that does not exist leaves the card exactly as it was
$afterMissing = $mtvA[1]
$missDoc = FieldOf $afterMissing 'doc_staged'
$missVt = FieldOf $afterMissing 'video_tracks'
$missTick = FieldOf $afterMissing 'tick'
$missState = FieldOf $afterMissing 'import_state'
pg_check ($missDoc -eq 'none' -and $missVt -eq '1' -and $missTick -eq 'no') `
	"an unreadable file armed nothing: the ladder, the track count and the tick all stayed (doc_staged='$missDoc' video_tracks='$missVt' tick='$missTick')"
pg_check ($missState -match 'could not be read') "the row says the file was not readable (import_state='$missState')"
pg_check ($text -match 'could not be read, so no ladder was imported') 'the log names the same refusal, so the session is readable afterwards'

# ---- refusal two: valid JSON that is not a ladder
$afterBad = $mtvA[2]
$badDoc = FieldOf $afterBad 'doc_staged'
$badLadder = FieldOf $afterBad 'ladder_doc'
$badVt = FieldOf $afterBad 'video_tracks'
$badState = FieldOf $afterBad 'import_state'
pg_check ($badDoc -eq 'none' -and $badLadder -eq '0' -and $badVt -eq '1') `
	"a document with no encoder configurations arms nothing - the shape the retired box left profiles in (doc_staged='$badDoc' ladder_doc='$badLadder' video_tracks='$badVt')"
pg_check ($badState -match 'not a ladder') "the row says it is not a ladder, in the words the person reads (import_state='$badState')"
pg_check ($text -match 'carries no encoder configurations, so it is not a ladder and arms nothing') `
	'and the log carries the reason instead of a silent no-op (AGENTS 9.11)'

# ---- accepted: the document becomes the connection's video
$afterGood = $mtvA[3]
$goodDoc = FieldOf $afterGood 'doc_staged'
$goodLadder = FieldOf $afterGood 'ladder_doc'
$goodVt = FieldOf $afterGood 'video_tracks'
$goodTick = FieldOf $afterGood 'tick'
$goodFile = FieldOf $afterGood 'import_file'
$goodState = FieldOf $afterGood 'import_state'
pg_check ($goodDoc -eq 'usable' -and $goodLadder -eq '2') `
	"the imported document is the ladder a prepare will run, counted by the parser the prepare uses (doc_staged='$goodDoc' ladder_doc='$goodLadder')"
pg_check ($goodVt -eq '2' -and $goodTick -eq 'yes') `
	"the card moved to the rendition route: two video tracks on the wire, and the tick that arms them written (video_tracks='$goodVt' tick='$goodTick')"
pg_check ($goodFile -eq $goodPath) "the field still names the file the person pointed at (import_file='$goodFile')"
pg_check ($goodState -match '2') "the row states the rendition count it was given (import_state='$goodState')"
$importLines = @([regex]::Matches($text, 'imported a provider ladder from')).Count
pg_check ($text -match '2 video rendition\(s\), no provider request') `
	"the log names the file, both numbers, and that no provider was dialed ($importLines import line(s))"
pg_check ($text -notmatch 'go live: request') 'not one provider request left this app for an imported ladder'
pg_check ($text -match "pregate-ui label: 'destLadderImportState_a'") 'the state line was read off the widget, not only off the model'

# ---- Remove takes it back
$afterClear = $mtvA[4]
$clearDoc = FieldOf $afterClear 'doc_staged'
$clearLadder = FieldOf $afterClear 'ladder_doc'
$clearVt = FieldOf $afterClear 'video_tracks'
$clearFile = FieldOf $afterClear 'import_file'
pg_check ($clearDoc -eq 'none' -and $clearLadder -eq '0' -and $clearVt -eq '1') `
	"Remove left the card plain again (doc_staged='$clearDoc' ladder_doc='$clearLadder' video_tracks='$clearVt')"
pg_check ($clearFile -eq '(none)') "the field was cleared with the document (import_file='$clearFile')"
pg_check ($clearEnabled -ge 1) 'and Remove was live by the time it was pressed, because a ladder was in hand then'
pg_check ($text -match 'was removed, so this card uploads the tracks on its own rows again') 'and the log said so'

# ---- re-imported for the Apply; Apply is what writes the profile (invariant 8)
$lastA = $mtvA[-1]
$lastDoc = FieldOf $lastA 'doc_staged'
$lastLadder = FieldOf $lastA 'ladder_doc'
pg_check ($lastDoc -eq 'usable' -and $lastLadder -eq '2') `
	"the second import re-armed the ladder before Apply (doc_staged='$lastDoc' ladder_doc='$lastLadder')"

$iniText = [System.IO.File]::ReadAllText((Join-Path (Join-Path $PG.Profiles $profile) 'basic.ini'))
pg_check ($iniText -match 'MultitrackVideoConfigOverride="?\{') 'Apply wrote the document itself into [Stream-a] of basic.ini'
pg_check ($iniText -match '"encoder_configurations"') 'and it is the provider-shaped document, stored on the one line an INI value needs'
pg_check ($iniText -match 'MultitrackVideoConfigOverrideSource=.*ladder-good\.json') 'and it names the file the ladder came from'
pg_check ($iniText -match 'EnableMultitrackVideo=true') 'and the tick the import armed is what the profile now carries'

# --------------------------------------------------------------------------- the cancel run
Run-Probe -Prof $cancelProfile -Tag 'cancel' -OutFile (Join-Path $scratchDir 'run2-obs.log') -QuitAt 40 -StepList @(
	'page:output', 'tab:0',
	'click:destinationExpander#0', 'delay:700',
	"text:destLadderImportPath_a:$goodPath", 'delay:900', 'mtv:a',
	'close'
)

$cancelText = [System.IO.File]::ReadAllText((Join-Path $scratchDir 'run2-obs.log'))
$cancelMtv = @(MtvOf $cancelText 'a')
$cancelDoc = if ($cancelMtv.Count -ge 1) { FieldOf $cancelMtv[0] 'doc_staged' } else { '(no line)' }
pg_check ($cancelDoc -eq 'usable') `
	"the Cancel run really imported the ladder in the dialog first, so the absence below is Cancel and not a step that never ran (doc_staged='$cancelDoc')"
$cancelIni = [System.IO.File]::ReadAllText((Join-Path (Join-Path $PG.Profiles $cancelProfile) 'basic.ini'))
pg_check ($cancelIni -notmatch 'MultitrackVideoConfigOverride') `
	'Cancel wrote no ladder document into the profile - the staged pair died with the dialog'
pg_check ($cancelIni -notmatch 'EnableMultitrackVideo=true') 'and it did not leave the card switched on either'

pg_verdict 't104-ladder-import-custom'
exit $global:PGCODE
