# t84 - a colour format is offered only where the adapter has ANSWERED for it.
#
# What this case is for. A "Color Format" entry is a promise: the user picks RGB on a definition, the profile
# stores it, the log quotes it - and if the encoder cannot be fed that layout, the stream carries something
# else. That is the defect class AGENTS 9.14 forbids, and this fork shipped it on QSV H.264: measured
# 2026-12-05, a definition naming GBRA on obs_qsv11_v2 produced yuv420p / tv / bt709 (t83's named SKIP), and
# nothing on the page said the request had died. The answer has two halves, and this case pins both:
#
#   (a) the encoder must not OFFER what it cannot deliver. For QSV the delivery decision is the plugin's own
#       get_video_info (libobs filters the dropdown by asking it, through add_encoder_color_properties ->
#       encoder_accepts_format), so H.264 - whose table accepts NV12 and nothing else - must show no RGB
#       entry at all. HEVC's question is not a table: the Y410 carrier every 4:4:4 and identity-RGB ask rides
#       is a capability of THIS adapter, which the plugin asks MFX about at load (obs-qsv-test.cpp ->
#       struct rgb444_caps) and prints. So the offer is scored against the probe's own printed answer, in the
#       same session, in both directions: an entry present after the probe said unsupported is a lie to the
#       user, and an entry missing after it said supported is a feature that quietly disappeared.
#   (b) NVENC's identity-RGB route (round 159) keeps its entry: GBRA is what that encoder is fed, and a
#       regression there would otherwise surface only as someone's 4:2:0 recording.
#
# Why the widget and not the code. The list the dropdown prints IS the product's answer (AGENTS 9.2): a probe
# step reads it off the QComboBox with each entry's DATA printed (`label:color_formatEncProp` -> the probe's
# choices= channel), so the case compares the values the model stores, never menu wording and never a
# remembered libobs enum (AGENTS 9.9).
#
# A case that cannot go red measures nothing, so -SelfTest re-scores the SAME printed lists with the two QSV
# expectations exchanged and refuses unless the reader catches it.
#
# -Probe prints the measured lists without asserting.
param(
	[string[]]$Cells = @(),
	[switch]$Probe,
	[switch]$SelfTest
)

. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

$caseName = 't84-rgb-offer'
if (-not (Test-Path $PG.Exe)) { pg_skip "no local build at $($PG.Exe) - the gate runs the rundir binary"; pg_verdict $caseName; exit $global:PGCODE }

# --- the table --------------------------------------------------------------------------------------------
# 'require' is what the dropdown MUST offer, 'forbid' what it MUST NOT. 'probe' names which line of the
# plugin's capability detection the cell is scored against: when that line says unsupported, the required
# entries become forbidden instead - the offer follows the adapter, which is the whole claim.
$RGB_FAMILY = @('BGRA', 'GBRA', 'GBRP', 'GBR10', 'R10P', 'GBRP12')
$C444 = @('I444', 'Y410')

$CELL_ROWS = @(
	@{ id = 'qsv-h264'; encoder = 'obs_qsv11_v2'; probe = 'AVC';
	   require = @(); forbid = @($RGB_FAMILY + $C444) },
	@{ id = 'qsv-hevc'; encoder = 'obs_qsv11_hevc'; probe = 'HEVC';
	   require = @('GBRA', 'Y410'); forbid = @() },
	@{ id = 'nvenc-h264'; encoder = 'obs_nvenc_h264_tex'; probe = $null;
	   require = @('GBRA'); forbid = @() },
	@{ id = 'nvenc-hevc'; encoder = 'obs_nvenc_hevc_tex'; probe = $null;
	   require = @('GBRA'); forbid = @() },
	# The batch's two named open defects, staged as rows so their colour form gets MEASURED even though no
	# claim is made on it: obs-x264/obs-x265 still register a concrete color_space/color_range (their own
	# read_color_settings publishes it as the encoder's preference, which is why the libobs has_user_value
	# gate does not reach them - scratch/plan/MODE.md round 101). Scoring them like the four rows above
	# would make this case red on a product decision that has not been taken yet; scoring them with no
	# claim at all would hide it. So their lists are printed, not judged (colourClaim = 'print'): the
	# transcript carries what the form offers and what it stands on, and when the software encoders are
	# fixed the row moves to the judged side of the table instead of someone deleting a red.
	@{ id = 'x264'; encoder = 'obs_x264'; probe = $null; require = @(); forbid = @(); colourClaim = 'print' },
	@{ id = 'x265'; encoder = 'obs_x265'; probe = $null; require = @(); forbid = @(); colourClaim = 'print' }
)
if ($Cells.Count) {
	$CELL_ROWS = @($CELL_ROWS | Where-Object { $Cells -contains $_.id })
	if (-not $CELL_ROWS.Count) { pg_check $false "no cell matched -Cells ($($Cells -join ','))"; pg_verdict $caseName; exit $global:PGCODE }
}

# The plugin's own words at load - one line per Intel adapter per codec. A box with no Intel adapter prints
# nothing, and that is named below rather than scored as an empty offer.
$PROBE_HEAD = '\[qsv\] 4:4:4/RGB capability detection:'
$PROBE_LINES = @{ HEVC = 'HEVC Y410 \(4:4:4 / identity-RGB carrier\):\s*(supported|unsupported)';
		  AVC  = 'AVC\s+Y410 \(4:4:4 input\):\s*(supported|unsupported)' }

# --- the reading side -------------------------------------------------------------------------------------
# One entry of the probe's choices= channel reads "<i>:<label>=<data>"; the data is what encoders.json stores
# and what the encoder is finally asked for, so it is what the case compares (AGENTS 8 rule 2).
function Get-OfferedFormats {
	param([string]$Line)
	if (-not $Line) { return @() }
	$m = [regex]::Match($Line, "choices='(.*)' checked='")
	if (-not $m.Success) { return @() }
	$entries = @(($m.Groups[1].Value -replace '^\d+ of \d+: ', '') -split ' \| ')
	return @($entries | ForEach-Object { ($_ -replace '^.*?=', '').Trim() })
}

function Test-OfferCell {
	param($Cell, [string[]]$Formats, $ProbeAnswer)

	$fails = @()
	$notes = @()
	$have = @($Formats | ForEach-Object { $_.ToUpperInvariant() })
	$require = @($Cell.require)
	$forbid = @($Cell.forbid)

	if ($Cell.probe) {
		if ($null -eq $ProbeAnswer) {
			$fails += "$($Cell.id): the plugin printed no '$($Cell.probe)' line of its 4:4:4/RGB capability detection, so this offer has no witness in this session"
		} elseif (-not $ProbeAnswer) {
			$forbid = @(@($require + $forbid) | Select-Object -Unique)
			$require = @()
			$notes += "$($Cell.id): the adapter probe refused the carrier, so the offer must be empty of the family"
		} else {
			$notes += "$($Cell.id): the adapter probe confirmed the carrier, so the offer must carry the family"
		}
	}

	foreach ($want in $require) {
		if ($have -notcontains $want.ToUpperInvariant()) {
			$fails += "$($Cell.id) ($($Cell.encoder)): the dropdown does not offer $want although $(if ($Cell.probe) { 'the adapter probe answered supported' } else { 'this encoder encodes it' }) - offered: $($have -join ',')"
		}
	}
	foreach ($no in $forbid) {
		if ($have -contains $no.ToUpperInvariant()) {
			$fails += "$($Cell.id) ($($Cell.encoder)): the dropdown offers $no, a format this encoder cannot be fed$(if ($Cell.probe) { ' - the adapter probe refused the carrier it would ride' }) - a request that cannot be honoured must never be offered"
		}
	}
	if (-not $have.Count) {
		$fails += "$($Cell.id) ($($Cell.encoder)): the Color Format box printed no entries at all - the reader measured nothing"
	}
	return @{ fails = $fails; notes = $notes; have = $have }
}

# The colour lists, the second question this case asks (rounds 100/101). add_encoder_color_properties
# (libobs/obs-encoder.c) gives every encoder's Color Space and Color Range combo a
# "Default (the video mode's)" entry, and the plugins' own registered defaults for those two keys are what
# this batch has been chasing (obs-nvenc and obs-qsv11 now register *_DEFAULT; obs-x264/x265 still register a
# concrete pair and are the batch's named open defect). Two claims live in those entries and NEITHER is
# visible from the wire:
#
#   (a) "follow the video mode" has to be a choice the user can make (AGENTS 9.2 - a value with no widget is a
#       value that cannot be set), so the entry must be THERE, and FIRST: the form shows the entry the
#       settings' value names, and with nothing written in the profile that is the plugin's registered
#       default. A list whose first entry is a concrete matrix therefore displayed "Rec. 709" as a decision
#       while the encode followed the canvas - the display and the behaviour a whole entry apart.
#   (b) the Default entry must store a number no other entry stores. A "Default" that shares the value of
#       "Partial" is a second name for a concrete choice, and the profile would then carry the lie the other
#       way round: the user picks "follow the video mode" and gets limited range written down.
#
# Read off the widget with each entry's label AND its data (the data is what encoders.json and the profile
# store, so it is what gets compared - AGENTS 8 rule 2), never off menu wording alone and never off a
# remembered libobs enum (AGENTS 9.9).
# The two colour lists and the label their first entry must carry. The expectation is derived from THIS
# case's own fixture - [Video] ColorSpace=709 / ColorRange=Partial in fixtures/profile-basic.ini - because
# the claim under test is "the row names what the video mode really resolves to", and a reading that
# remembered libobs' enums instead of the profile would not be testing that (AGENTS 9.9). The opposite
# pair (601/Full) goes through the same widget in t98-colour-default-label: two cases, two video modes,
# which is what makes "it tracks the mode" a measurement instead of a constant that happens to fit.
$COLOUR_LISTS = @(
	@{ key = 'color_spaceEncProp'; tag = 'cs'; require = @('Default', 'Rec. 709', 'Rec. 601');
	   expect = 'Rec. 709 (default)' },
	@{ key = 'color_rangeEncProp'; tag = 'cr'; require = @('Default', 'Partial', 'Full');
	   expect = 'Partial (Limited) (default)' }
)

# The probe prints a combo as choices='<cur> of <n>: 0:<label>=<data> | 1:<label>=<data> | ...'. Keep the
# label, the data and the printed index: the index is the layout claim, the data is the stored claim, and the
# label is only ever matched loosely ('Default*') because wording is not the product's contract.
function Get-OfferedEntries {
	param([string]$Line)
	if (-not $Line) { return @() }
	$m = [regex]::Match($Line, "choices='(.*)' checked='")
	if (-not $m.Success) { return @() }
	$body = ($m.Groups[1].Value -replace '^\d+ of \d+: ', '')
	@(($body -split ' \| ' | ForEach-Object {
			$e = $_
			$idxm = [regex]::Match($e, '^(\d+):')
			$eq = $e.LastIndexOf('=')
			if ($eq -lt 0) { return $null }
			$label = $e.Substring(0, $eq)
			if ($idxm.Success) { $label = $label.Substring($idxm.Length) }
			@{ i = $(if ($idxm.Success) { [int]$idxm.Groups[1].Value } else { -1 })
			   label = $label.Trim()
			   data = $e.Substring($eq + 1).Trim() }
		}) | Where-Object { $null -ne $_ })
}

function Get-CurrentIndex {
	param([string]$Line)
	if (-not $Line) { return -1 }
	$m = [regex]::Match($Line, "choices='(\d+) of \d+: ")
	if (-not $m.Success) { return -1 }
	return [int]$m.Groups[1].Value
}

function Test-ColourOffer {
	param([string]$Id, [string]$Encoder, [string]$KeyName, [object[]]$Entries, [int]$Current,
	      [string[]]$Require, [switch]$ForbidDefault, [string]$Expect = '')

	$fails = @(); $notes = @()
	$shown = @($Entries | ForEach-Object { "$($_.i):$($_.label)=$($_.data)" })
	if (-not $Entries.Count) {
		$fails += "$Id ($Encoder): the $KeyName box printed no entries at all - the reader measured nothing"
		return @{ fails = $fails; notes = $notes; shown = $shown }
	}
	$labels = @($Entries | ForEach-Object { $_.label })
	foreach ($want in $Require) {
		if (-not (@($labels | Where-Object { $_ -like "*$want*" }).Count)) {
			$fails += "$Id ($Encoder): the $KeyName list offers no entry naming '$want' - offered: $($shown -join ' | ')"
		}
	}
	# The row that means "follow the video mode" is identified by the marker its own label carries - a
	# label contract read off the widget, never a remembered libobs enum (AGENTS 9.9). Both spellings are
	# accepted: the named one ("Rec. 709 (default)"), and the fallback a form built with no video mode to
	# read still prints ("Default (the video mode's)"), so a pre-reset form is not judged a defect for
	# saying honestly that it cannot answer.
	$defs = @($Entries | Where-Object { $_.label -like '*(default)' -or $_.label -like 'Default*' })
	if ($ForbidDefault) {
		if ($defs.Count) {
			$fails += "$Id ($Encoder): the $KeyName list carries a follow-the-video-mode entry, which this falsification forbids"
		}
		return @{ fails = $fails; notes = $notes; shown = $shown }
	}
	if ($defs.Count -ne 1) {
		$fails += "$Id ($Encoder): the $KeyName list carries $($defs.Count) entries marked as follow-the-video-mode; exactly one is allowed - offered: $($shown -join ' | ')"
	} else {
		$def = $defs[0]
		if ($def.i -ne 0) {
			$fails += "$Id ($Encoder): the $KeyName list's Default entry sits at index $($def.i) instead of first - the form shows the entry the settings name, and with nothing written that is the plugin's own default, so a concrete entry ahead of it displays a choice nobody made"
		}
		$clash = @($Entries | Where-Object { $_ -ne $def -and "$($_.data)" -eq "$($def.data)" })
		if ($clash.Count) {
			$fails += "$Id ($Encoder): the $KeyName Default entry stores '$($def.data)', the same value as '$($clash[0].label)' - picking follow-the-video-mode would write that concrete choice into the profile"
		}
		# The claim this round adds: the row must say WHICH value the video mode carries, in the words
		# this profile's [Video] pair makes true - not merely that a default exists. A row that reads
		# "Default (the video mode's)" over a 709/Partial canvas states a non-answer while the encode has
		# a definite one, which is the AGENTS 9.20 defect this is the gate for.
		if ($Expect -and ($def.label -cne $Expect)) {
			$fails += "$Id ($Encoder): the $KeyName row that means follow-the-video-mode reads '$($def.label)', but this profile's [Video] pair makes the value really in use '$Expect' - the row names a default instead of the setting behind it"
		}
		# And whatever it names, the same list must offer that value as a plain entry: the pair is one
		# value with two lifetimes - follow the mode, or pin it. A named default with no plain twin would
		# be a value the row points at that the user can neither compare against nor fix.
		if ($def.label -like '*(default)') {
			$plain = $def.label.Substring(0, $def.label.Length - ' (default)'.Length)
			$peers = @($Entries | Where-Object { $_ -ne $def -and $_.label -eq $plain })
			if (-not $peers.Count) {
				$fails += "$Id ($Encoder): the $KeyName default row names '$plain' as the value the video mode carries, but the list holds no plain entry of that name - the row points at a value the user cannot pin or compare"
			}
		}
	}
	# Nothing is written in this def's settings, so the entry the form STANDS ON is the plugin's registered
	# default: after this batch every encoder measured here has no opinion about colour, and must be seen
	# standing on the Default row rather than on a matrix it never reads.
	$at = @($Entries | Where-Object { $_.i -eq $Current })
	if ($at.Count) {
		if ($at[0].label -notlike '*(default)' -and $at[0].label -notlike 'Default*') {
			$fails += "$Id ($Encoder): the $KeyName form shows '$($at[0].label)' although the definition writes no colour setting - the plugin still registers a concrete default for that key, so the display names a decision nobody made while the encode follows the video mode"
		}
	} else {
		$notes += "${Id}: the $KeyName combo printed no current index ('$Current'), so the displayed entry could not be read"
	}
	$notes += "${Id}: $KeyName offers [" + ($shown -join ', ') + "]"
	@{ fails = $fails; notes = $notes; shown = $shown; entries = $Entries }
}

# --- one OBS session, every definition in one pane ---------------------------------------------------------
# The definitions are staged through the files the pool reads (t83's shape: encoders.json plus
# recording_encoder.json naming them), because the recording pane then lists exactly those rows and no codec
# swap is needed - swapping the codec of a definition a consumer names opens the fan-out box, and a box opened
# inside a queued click parks the whole step chain (t69's round-66 lesson).
$profile = 'pregate-t84'
$dir = Join-Path $PG.Profiles $profile
$shots = Join-Path $PG.Work 't84-rgb-offer'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

[void](pg_install_profile -Name $profile -Destinations 1)

# What the two rows must say is derived from the profile the app is about to load, not remembered: the claim
# under test is "the default row names the video mode", so the case has to read the video mode the way the
# app does - from [Video] in the profile file (AGENTS 9.9). The words are the case's OWN statement of what
# libobs prints for that value (get_video_colorspace_name in media-io/video-io.h, and this list's own
# spelling of the range): if the product's wording moves, this goes red, which is the point.
# An unknown token is a red, never a silent empty expectation: [Video] ColorSpace with a spelling
# GetVideoColorSpaceFromName (frontend/widgets/OBSBasic.cpp) does not know becomes sRGB, and a label
# compared against nothing measures nothing (AGENTS 8 rule 2).
$iniText = [System.IO.File]::ReadAllText((Join-Path $dir 'basic.ini'))
$videoSpace = ([regex]::Match($iniText, '(?m)^ColorSpace=(.*)$')).Groups[1].Value.Trim()
$videoRange = ([regex]::Match($iniText, '(?m)^ColorRange=(.*)$')).Groups[1].Value.Trim()
$CS_WORDS = @{ '601' = 'Rec. 601 (default)'; '709' = 'Rec. 709 (default)'; '2100PQ' = 'Rec. 2100 (PQ) (default)';
	       '2100HLG' = 'Rec. 2100 (HLG) (default)' }
$CR_WORDS = @{ 'Full' = 'Full (default)'; 'Partial' = 'Partial (Limited) (default)' }
if (-not $CS_WORDS.ContainsKey($videoSpace)) {
	pg_check $false "this profile's [Video] ColorSpace is '$videoSpace', which the case has no expected label for - the app knows 601/709/2100PQ/2100HLG and falls back to sRGB for anything else, so the row's wording here is not pinned"
}
if (-not $CR_WORDS.ContainsKey($videoRange)) {
	pg_check $false "this profile's [Video] ColorRange is '$videoRange', which the case has no expected label for - the app resolves Full to Full and everything else to Partial, so the row's wording here is not pinned"
}
foreach ($cl in $COLOUR_LISTS) {
	$cl.expect = if ($cl.key -eq 'color_spaceEncProp') { $CS_WORDS[$videoSpace] } else { $CR_WORDS[$videoRange] }
}
pg_say "  meas  the profile's video mode is ColorSpace=$videoSpace ColorRange=$videoRange, so the two rows must read '$($COLOUR_LISTS[0].expect)' and '$($COLOUR_LISTS[1].expect)'"

$defs = @()
$ids = @()
foreach ($row in $CELL_ROWS) {
	$defId = 'def-' + $row.id
	$ids += $defId
	$defs += [ordered]@{ id = $defId; label = "t84 $($row.id)"; kind = 'video'; type = $row.encoder;
			      origin = 'user'; canvas_index = 0 }
}
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'),
	(@{ version = 1; defs = $defs } | ConvertTo-Json -Depth 8))
[System.IO.File]::WriteAllText((Join-Path $dir 'recording_encoder.json'),
	(@{ version = 1; video = $ids; audio = @() } | ConvertTo-Json -Depth 8))

$steps = @('page:output', 'tab:1', 'delay:800')
for ($i = 0; $i -lt $CELL_ROWS.Count; $i++) {
	$steps += "pick:encoderDefsList:$i"
	$steps += 'delay:600'
	$steps += "label:color_formatEncProp:fmt-$($CELL_ROWS[$i].id)"
	$steps += "label:encoderDefType:type-$($CELL_ROWS[$i].id)"
	foreach ($cl in $COLOUR_LISTS) {
		$steps += "label:$($cl.key):$($cl.tag)-$($CELL_ROWS[$i].id)"
	}
}
# The codec combo of the last form: its entries are the encoder ids this build registered, which is how a cell
# whose encoder is absent on this box is skipped BY NAME instead of being scored as an empty offer.
$steps += 'label:encoderDefType:codec-list'
$steps += 'close'
$steps = $steps -join ','

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names

$env:OBS_PREGATE_UIPROBE = $shots
$env:OBS_PREGATE_UISTEPS = $steps
# quit@N has to sit past the chain: a scripted quit that outruns the steps scores a run that never finished,
# and AGENTS 3 forbids finishing a verification run by killing OBS. Each step costs at least the probe's
# 300 ms gap and the delays above add 2 s, so the budget is derived from the step count, not remembered.
$quitAt = 35 + [int](($steps.Split(',').Count * 0.8))
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions "settings@3,quit@$quitAt"
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$exited = pg_wait_self_exit $proc ($quitAt + 120)
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name 't84-rgb-offer'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict $caseName; exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)
$lines = @($text -split "`r?`n")
$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# --- the probe ran -----------------------------------------------------------------------------------------
pg_check ($text -match 'pregate-ui armed') 'the UI probe armed (OBS_PREGATE_UIPROBE reached the dialog)'
$stepCount = $steps.Split(',').Count
pg_check ($text -match "pregate-ui step: $stepCount/$stepCount") `
	"the step script ran through its last step ($stepCount steps)"
$misses = @([regex]::Matches($text, '(?m)^.*pregate-ui MISS: .*$'))
foreach ($m in $misses) { pg_say "  note  missed step: $($m.Value.Trim())" }

# The two note channels, in the order the script asked for them: one Color Format list and one codec combo per
# definition row. The pairing is by ORDER (ProbeNote prints the verb and the widget, not the step tag), and it is
# PROVED by the codec combo's current entry - the form that answers must be the form of the definition the row
# names, so a cell whose combo shows another encoder is refused instead of scored against the wrong list.
$fmtLines = @($lines | Where-Object { $_ -match "pregate-ui label: 'color_formatEncProp'" })
$typeLines = @($lines | Where-Object { $_ -match "pregate-ui label: 'encoderDefType'" })
# One line per (colour list, definition row), collected per object name. The pairing with a row is by ORDER
# and is PROVED below by that row's encoderDefType line, exactly as the Color Format side does it: a form
# that answers for the wrong encoder is refused rather than scored.
$colourLines = @{}
foreach ($cl in $COLOUR_LISTS) {
	$colourLines[$cl.tag] = @($lines | Where-Object { $_ -match "pregate-ui label: '$($cl.key)'" })
}

function Get-CurrentChoice {
	param([string]$Line)
	if (-not $Line) { return '' }
	$m = [regex]::Match($Line, "choices='(\d+) of \d+: (.*)' checked='")
	if (-not $m.Success) { return '' }
	$entries = @($m.Groups[2].Value -split ' \| ')
	$cur = [int]$m.Groups[1].Value
	if ($cur -lt 0 -or $cur -ge $entries.Count) { return '' }
	return (($entries[$cur] -replace '^.*?=', '')).Trim()
}

# Every encoder id this build registered, read off the codec combo's own entries.
$registered = @{}
foreach ($l in $typeLines) {
	foreach ($e in (Get-OfferedFormats $l)) { $registered[$e.ToLowerInvariant()] = $true }
}
pg_say "  note  the codec combo printed $(@($registered.Keys).Count) encoder id(s) off the widget"

# The plugin's capability verdict, per codec, aggregated over every adapter line it printed.
function Get-ProbeAnswer([string]$logText, [string]$codec) {
	$m = [regex]::Matches($logText, $PROBE_LINES[$codec])
	if (-not $m.Count) { return $null }
	foreach ($one in $m) { if ($one.Groups[1].Value -eq 'supported') { return $true } }
	return $false
}
foreach ($codec in @('HEVC', 'AVC')) {
	$ans = Get-ProbeAnswer $text $codec
	$shown = if ($null -eq $ans) { '(no line printed - no Intel adapter, or the probe did not run)' } elseif ($ans) { 'supported' } else { 'unsupported' }
	pg_say "  meas  qsv $codec Y410 carrier, per the plugin's own capability detection: $shown"
}

# --- the offers --------------------------------------------------------------------------------------------
$results = @{}
$measured = 0
$skipped = @()
for ($i = 0; $i -lt $CELL_ROWS.Count; $i++) {
	$row = $CELL_ROWS[$i]
	if ($registered.Count -and -not $registered.ContainsKey($row.encoder.ToLowerInvariant())) {
		$skipped += "$($row.id) - this build registered no encoder '$($row.encoder)' (the codec combo's entries are the witness), so there is no dropdown to read"
		pg_say "  SKIP  $($skipped[-1])"
		continue
	}
	$fmtLine = if ($i -lt $fmtLines.Count) { $fmtLines[$i] } else { $null }
	$typeLine = if ($i -lt $typeLines.Count) { $typeLines[$i] } else { $null }
	if (-not $fmtLine) {
		$missed = @($misses | Where-Object { $_.Value -match ("fmt-" + [regex]::Escape($row.id)) }).Count -gt 0
		$why = if ($missed) { 'the step missed its widget (see the MISS line above)' } else { 'no Color Format line came back for this row at all' }
		$skipped += "$($row.id) - the def form of '$($row.encoder)' printed no Color Format entry list: $why"
		pg_say "  note  skipped: $($skipped[-1])"
		continue
	}
	$shownEncoder = Get-CurrentChoice $typeLine
	if ($shownEncoder -and ($shownEncoder.ToLowerInvariant() -ne $row.encoder.ToLowerInvariant())) {
		pg_check $false "$($row.id): the form that answered belongs to '$shownEncoder', not to the definition's '$($row.encoder)' - the row pairing broke, so this cell is not measurable"
		continue
	}
	$formats = @(Get-OfferedFormats $fmtLine)
	$answer = if ($row.probe) { Get-ProbeAnswer $text $row.probe } else { $null }
	$t = Test-OfferCell -Cell $row -Formats $formats -ProbeAnswer $answer
	$results[$row.id] = @{ row = $row; result = $t; formats = $formats }
	$measured++
	if ($Probe) {
		pg_say ("  meas  {0}: {1} ({2} entries: {3})" -f $row.id, $row.encoder, $formats.Count, ($formats -join ','))
		continue
	}
	foreach ($n in $t.notes) { pg_say "  note  $n" }
	pg_say ("  meas  {0}: {1} offers {2} format(s): {3}" -f $row.id, $row.encoder, $formats.Count, ($formats -join ','))
	foreach ($f in $t.fails) { pg_check $false $f }
	if (-not $t.fails.Count) { pg_check $true "$($row.id): the dropdown offers exactly what this encoder can be fed on this adapter" }
}

# --- the colour lists ----------------------------------------------------------------------------------------
# Scored only for rows whose encoder this build registered (the codec combo's own entries are the witness, the
# same rule as the offer section): an encoder absent on this box has no form to read, and that is a named skip.
$colourResults = @{}
$colourMeasured = 0
foreach ($cl in $COLOUR_LISTS) {
	$ls = @($colourLines[$cl.tag])
	for ($i = 0; $i -lt $CELL_ROWS.Count; $i++) {
		$row = $CELL_ROWS[$i]
		if ($registered.Count -and -not $registered.ContainsKey($row.encoder.ToLowerInvariant())) { continue }
		$line = if ($i -lt $ls.Count) { $ls[$i] } else { $null }
		if (-not $line) {
			$missed = @($misses | Where-Object { $_.Value -match ("$($cl.tag)-" + [regex]::Escape($row.id)) }).Count -gt 0
			$why = if ($missed) { 'the step missed its widget (see the MISS line above)' } else { 'no line came back for this row at all' }
			pg_say "  note  skipped: $($row.id) $($cl.key) - the def form of '$($row.encoder)' printed no colour entry list: $why"
			continue
		}
		$typeLine = if ($i -lt $typeLines.Count) { $typeLines[$i] } else { $null }
		$shownEncoder = Get-CurrentChoice $typeLine
		if ($shownEncoder -and ($shownEncoder.ToLowerInvariant() -ne $row.encoder.ToLowerInvariant())) {
			pg_check $false "$($row.id) $($cl.key): the form that answered belongs to '$shownEncoder', not to the definition's '$($row.encoder)' - the row pairing broke, so this cell is not measurable"
			continue
		}
		$ents = @(Get-OfferedEntries $line)
		$cur = Get-CurrentIndex $line
		$t = Test-ColourOffer -Id $row.id -Encoder $row.encoder -KeyName $cl.key -Entries $ents -Current $cur `
			-Require $cl.require -Expect $cl.expect
		$colourResults["$($row.id)/$($cl.key)"] = @{ row = $row; cl = $cl; result = $t; entries = $ents; current = $cur }
		$colourMeasured++
		# A print row is measured, never judged: the encoder behind it still registers a concrete colour
		# default, and that is the batch's open product decision (see the rows). Its findings are printed as
		# what they are, so the transcript says "this form stands on Rec. 709" instead of hiding it behind a
		# red or hiding it behind a silence - and when the decision is taken, the sentences disappear.
		if ($row.colourClaim -eq 'print') {
			pg_say ("  meas  {0} {1}: current index {2}, entries [{3}]" -f $row.id, $cl.key, $cur, ($t.shown -join ', '))
			foreach ($f in $t.fails) { pg_say "  note  unjudged on this row (the software encoder's own colour default): $f" }
			continue
		}
		foreach ($n in $t.notes) { pg_say "  note  $n" }
		if ($Probe) {
			pg_say ("  meas  {0} {1}: current index {2}, entries [{3}]" -f $row.id, $cl.key, $cur, ($t.shown -join ', '))
			continue
		}
		foreach ($f in $t.fails) { pg_check $false $f }
		if (-not $t.fails.Count) { pg_check $true "$($row.id) $($cl.key): the list offers follow-the-video-mode first, names the value the video mode really carries, stores it as a value no other entry has, and the form stands on it" }
	}
}
# Format offers measured while not one colour list answered means the case read a channel nobody was talking
# on (AGENTS 8 rule 2) - so the asymmetry is a red, never a quiet zero.
if ($measured -and -not $colourMeasured) {
	pg_check $false "$measured Color Format offer(s) were measured but not one colour list answered - the colour combos printed nothing, so half the case judged nothing"
}

# The witness the QSV claims rest on has to be present when a QSV cell was scored: an offer that agrees with
# nothing printed is a table, and this round exists to stop keying the offer off a table.
$qsvScored = @($CELL_ROWS | Where-Object { $_.probe -and $results.ContainsKey($_.id) }).Count
if ($qsvScored -and (-not ($text -match $PROBE_HEAD))) {
	pg_check $false "$qsvScored QSV offer(s) were scored but the plugin printed no '$PROBE_HEAD' line - the offer has no capability witness in this session"
}

# --- the reader itself -------------------------------------------------------------------------------------
# Same rule as t83: re-score the SAME printed lists with the two QSV expectations exchanged. The H.264 list must
# go red when GBRA is demanded of it, and the HEVC list must go red when RGB is forbidden on it (on a box whose
# probe confirmed the carrier, it carries them). A reader that cannot go red is not reading.
if ($SelfTest) {
	$caught = 0
	$h264 = $results['qsv-h264']
	$hevc = $results['qsv-hevc']
	if ($h264) {
		$t1 = Test-OfferCell -Cell @{ id = 'qsv-h264!selftest'; encoder = $h264.row.encoder; probe = $null;
					      require = @('GBRA'); forbid = @() } -Formats $h264.formats -ProbeAnswer $null
		if ($t1.fails.Count) {
			$caught++
			pg_say "  note  self-test: demanding GBRA from the H.264 list made it red ($($t1.fails.Count) finding(s))"
		}
	}
	if ($hevc) {
		$t2 = Test-OfferCell -Cell @{ id = 'qsv-hevc!selftest'; encoder = $hevc.row.encoder; probe = $null;
					      require = @(); forbid = @($RGB_FAMILY + $C444) } -Formats $hevc.formats -ProbeAnswer $null
		if ($t2.fails.Count) {
			$caught++
			pg_say "  note  self-test: forbidding RGB on the HEVC list made it red ($($t2.fails.Count) finding(s))"
		}
	}
	if ($caught -lt 2) {
		pg_check $false "self-test: only $caught of 2 falsifications went red - the offer reader is not looking at the entries (a QSV cell absent on this box is a named skip above, not an excuse here)"
	} else {
		pg_check $true 'self-test: both falsifications were caught, so the entry lists are really being read'
	}

	# The colour reader gets the same treatment, on the SAME printed entries: (i) score a Color Range list
	# against the Color Space requirements - a range list names no 'Rec. 709', so a reader that is not really
	# looking at the labels would call that a match; (ii) score a healthy Color Space list with the Default
	# entry FORBIDDEN - a reader that never looks for it would call that clean as well. The pair is taken from
	# whatever the box registered (an encoder absent here has no list to falsify, which is why the expected
	# count is derived and an empty colour side is named rather than excused).
	$ccaught = 0
	# Only a JUDGED row may be falsified: a print row carries no claim, so scoring it proves nothing about
	# the reader's bite (and its x264/x265 list is not the one this round's fix touched).
	$pick = { param($key) @($colourResults.GetEnumerator() | Where-Object { ($_.Key -like "*/$key") -and
				       ($_.Value.row.colourClaim -ne 'print') } | Select-Object -First 1) }
	$crOne = & $pick 'color_rangeEncProp'
	$csOne = & $pick 'color_spaceEncProp'
	$cr = if ($crOne.Count) { $crOne[0].Value } else { $null }
	$cs = if ($csOne.Count) { $csOne[0].Value } else { $null }
	$cwant = 0
	if ($cr) {
		$cwant++
		$t3 = Test-ColourOffer -Id 'colour!selftest' -Encoder $cr.row.encoder -KeyName 'color_rangeEncProp(scored as a space list)' `
			-Entries $cr.entries -Current $cr.current -Require @('Rec. 709', 'Rec. 601')
		if ($t3.fails.Count) {
			$ccaught++
			pg_say "  note  self-test: scoring a range list against the space requirements made it red ($($t3.fails.Count) finding(s))"
		}
	}
	if ($cs) {
		$cwant++
		$t4 = Test-ColourOffer -Id 'colour!selftest' -Encoder $cs.row.encoder -KeyName 'color_spaceEncProp' `
			-Entries $cs.entries -Current $cs.current -Require @() -ForbidDefault
		if ($t4.fails.Count) {
			$ccaught++
			pg_say "  note  self-test: forbidding the Default entry on a space list made it red ($($t4.fails.Count) finding(s))"
		}
	}
	# (iii) the SAME entries with the combo moved one row down. This is the falsification of the claim this
	# round was written for: an instrument that cannot tell "the form stands on Default" from "the form
	# stands on Rec. 709" would have scored QSV's display defect of 2026-12-06 green, because the list it
	# reads is identical in both states - only the entry the settings name moves.
	if ($cs -and $cs.entries.Count -and (($cs.current + 1) -lt $cs.entries.Count)) {
		$cwant++
		$t5 = Test-ColourOffer -Id 'colour!selftest' -Encoder $cs.row.encoder `
			-KeyName 'color_spaceEncProp(form moved one entry down)' -Entries $cs.entries `
			-Current ($cs.current + 1) -Require $cs.cl.require
		if ($t5.fails.Count) {
			$ccaught++
			pg_say "  note  self-test: pointing the same combo one entry further down made it red ($($t5.fails.Count) finding(s))"
		}
	}
	# (iv) the SAME entries with the OTHER matrix named as this mode's value. This is the falsification of
	# the claim this round adds: a reader that only checked "one entry carries the (default) marker" would
	# score a row that names the wrong value green - and a label hardcoded to one matrix would score green
	# here too, which is why the pair with t98-colour-default-label (the same widget under the opposite
	# [Video] pair) is what turns "the row has a name" into "the row follows the video mode".
	if ($cs) {
		$cwant++
		$wrong = @($CS_WORDS.Values | Where-Object { $_ -ne $cs.cl.expect })[0]
		$t6 = Test-ColourOffer -Id 'colour!selftest' -Encoder $cs.row.encoder `
			-KeyName "color_spaceEncProp(asked for '$wrong')" -Entries $cs.entries `
			-Current $cs.current -Require $cs.cl.require -Expect $wrong
		if ($t6.fails.Count) {
			$ccaught++
			pg_say "  note  self-test: naming a different matrix as this mode's value made it red ($($t6.fails.Count) finding(s))"
		}
	}
	if ($colourMeasured -and -not $cwant) {
		pg_check $false "$colourMeasured colour list(s) were scored but neither falsification had a list to run on - the reader has never been challenged"
	} elseif ($cwant -and $ccaught -lt $cwant) {
		pg_check $false "self-test: only $ccaught of $cwant colour falsifications went red - the colour entry reader is not looking at the labels, the Default entry, or the entry the form stands on"
	} elseif ($cwant) {
		pg_check $true "self-test: all $cwant colour falsifications were caught, so the colour entry lists are really being read"
	} else {
		pg_say '  note  self-test: no colour list was measured on this box, so the colour reader has no falsification to run'
	}
}

$skippedCount = $skipped.Count
pg_say "  note  measured $measured of $($CELL_ROWS.Count) cell(s); skipped $skippedCount"
foreach ($s in $skipped) { pg_say "  note    skipped: $s" }
if (-not $measured) { pg_check $false 'not one offer was measured - every cell was skipped, which is not a pass either' }

pg_kill_strays
pg_verdict $caseName
exit $global:PGCODE




