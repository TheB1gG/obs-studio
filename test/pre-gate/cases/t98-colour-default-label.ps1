# t98 - the colour row that means "follow the video mode" must NAME the value it follows.
#
# What this case is for. add_encoder_color_properties (libobs/obs-encoder.c) gives every video encoder's
# Color Space and Color Range combo a first entry meaning "nobody chose a colour - the video mode decides".
# Its label used to read "Default (the video mode's)", which states that a default exists and withholds the
# only fact the user wanted: WHAT the video mode is. The encode has a definite answer (a matrix and a range
# are being applied to every frame), so the form stood on a non-answer - the class AGENTS 9.20 names: a
# registered default is a display as well as a value. The row now carries the resolved value with
# "(default)" behind it:
#
#     Color Space:  Rec. 601 (default) | Rec. 709 | Rec. 601 | sRGB | ...
#     Color Range:  Full (default)     | Partial (Limited) | Full
#
# and its DATA stays the enum's DEFAULT member, which is what keeps the encode following the mode instead
# of pinning a number (the claim t84 calls (b): the default entry stores a value no other entry has).
#
# Why two sessions. One session under one video mode cannot tell "the row names the video mode" from "the
# row carries a constant that happens to fit this profile" - t84 runs 709/Partial, so a label hardcoded to
# "Rec. 709 (default)" would score green there forever. This case opens the SAME widget twice, once per mode
# (601/Full, then 709/Partial), and demands the opposite pair of names. A label that ignores the video mode
# fails one of the two passes; that relation, not a single reading, is the product claim (AGENTS 9.14: gate
# the delivered effect; AGENTS 8 rule 2: read the channel the widget answers on - here the QComboBox's own
# entries, label AND data, never a remembered libobs enum per AGENTS 9.9).
#
# The rows scored are two hardware encoders and obs_x264. The hardware rows carry the full claim including
# "the form STANDS on that entry"; x264 is a print row exactly as t84 makes it (it still registers a
# concrete colour default - the batch's named open defect), and it is the row that guarantees the label
# claim is measured on a box with neither an Intel nor an NVIDIA adapter present, because all three lists
# come from the one libobs injection.
#
# -Probe prints what the rows say without asserting.
param(
	[switch]$Probe
)

. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

$caseName = 't98-colour-default-label'
if (-not (Test-Path $PG.Exe)) { pg_skip "no local build at $($PG.Exe) - the gate runs the rundir binary"; pg_verdict $caseName; exit $global:PGCODE }

# The two video modes and the words each must produce. [Video] ColorSpace is a STRING ('601', '709', ...)
# read by GetVideoColorSpaceFromName (frontend/widgets/OBSBasic.cpp), and [Video] ColorRange a string that
# becomes VIDEO_RANGE_FULL only when it says Full - so these are the app's own vocabulary, and the expected
# labels are this case's independent statement of what the row has to print (obs.c's reset line and
# get_video_colorspace_name in media-io/video-io.h say the same words for the same value).
$MODES = @(
	@{ token = '601full'; ColorSpace = '601'; ColorRange = 'Full';
	   csExpect = 'Rec. 601 (default)'; crExpect = 'Full (default)';
	   csRequire = @('Rec. 709', 'Rec. 601', 'sRGB'); crRequire = @('Partial (Limited)', 'Full') },
	@{ token = '709part'; ColorSpace = '709'; ColorRange = 'Partial';
	   csExpect = 'Rec. 709 (default)'; crExpect = 'Partial (Limited) (default)';
	   csRequire = @('Rec. 709', 'Rec. 601', 'sRGB'); crRequire = @('Partial (Limited)', 'Full') }
)

$ROWS = @(
	@{ id = 'qsv-h264';   encoder = 'obs_qsv11_v2';       judge = $true },
	@{ id = 'nvenc-h264'; encoder = 'obs_nvenc_h264_tex'; judge = $true },
	@{ id = 'x264';       encoder = 'obs_x264';           judge = $false }
)
# The probe prints a combo as choices='<cur> of <n>: 0:<label>=<data> | 1:<label>=<data> | ...'. The same
# readers t84 uses, copied rather than shared so a change to one case cannot silently disarm the other.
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

# One colour list, one expectation. Every claim sits on the entry that carries the (default) marker, plus the
# two structural claims that make the marker mean something: it alone stores its value (so choosing it writes
# no decision into the profile), and the list also carries that value as a plain entry (so the name the row
# prints is a value the user can pin, not a word only this row uses).
function Test-DefaultRow {
param([string]$Id, [string]$Encoder, [string]$KeyName, [object[]]$Entries, [int]$Current,
      [string]$Expect, [string[]]$Require, [switch]$StandsOn)

	$fails = @(); $notes = @()
	$shown = @($Entries | ForEach-Object { "$($_.i):$($_.label)=$($_.data)" })
	if (-not $Entries.Count) {
		$fails += "$Id ($Encoder): the $KeyName box printed no entries at all - the reader measured nothing"
		return @{ fails = $fails; notes = $notes; shown = $shown; def = $null }
	}
	foreach ($want in $Require) {
		if (-not (@($Entries | Where-Object { $_.label -like "*$want*" }).Count)) {
			$fails += "$Id ($Encoder): the $KeyName list offers no plain entry naming '$want' - offered: $($shown -join ' | ')"
		}
	}
	$defs = @($Entries | Where-Object { $_.label -like '*(default)' -or $_.label -like 'Default*' })
	if ($defs.Count -ne 1) {
		$fails += "$Id ($Encoder): the $KeyName list carries $($defs.Count) entries marked as follow-the-video-mode; exactly one is allowed - offered: $($shown -join ' | ')"
		return @{ fails = $fails; notes = $notes; shown = $shown; def = $null }
	}
	$def = $defs[0]
	# The claim this case exists for, read exactly. The old fallback spelling is NOT accepted here: a dialog
	# never opens before reset_video, so a row still reading "Default (the video mode's)" is the behaviour
	# this round replaced rather than a legitimate state to forgive.
	if ($def.label -cne $Expect) {
		$fails += "$Id ($Encoder): the $KeyName row that means follow-the-video-mode reads '$($def.label)', but this session's [Video] pair makes the value really in use '$Expect' - the row names a default instead of the setting behind it"
	}
	if ($def.i -ne 0) {
		$fails += "$Id ($Encoder): the $KeyName default row sits at index $($def.i) instead of first - with nothing written in the settings, the entry the form stands on is the one a list built without a default would show first"
	}
	$clash = @($Entries | Where-Object { $_ -ne $def -and "$($_.data)" -eq "$($def.data)" })
	if ($clash.Count) {
		$fails += "$Id ($Encoder): the $KeyName default row stores '$($def.data)', the same value as '$($clash[0].label)' - choosing follow-the-video-mode would write that concrete decision into the profile"
	}
	if ($def.label -like '*(default)') {
		$plain = $def.label.Substring(0, $def.label.Length - ' (default)'.Length)
		if (-not (@($Entries | Where-Object { $_ -ne $def -and $_.label -eq $plain }).Count)) {
			$fails += "$Id ($Encoder): the $KeyName default row names '$plain' as the value the video mode carries, but the list holds no plain entry of that name - the row points at a value the user can neither pin nor compare"
		}
	}
	if ($StandsOn) {
		$at = @($Entries | Where-Object { $_.i -eq $Current })
		if (-not $at.Count) {
			$notes += "${Id}: the $KeyName combo printed no current index ('$Current'), so the displayed entry could not be read"
		} elseif ($at[0].label -cne $Expect) {
			$fails += "$Id ($Encoder): the $KeyName form shows '$($at[0].label)' although the definition writes no colour setting - the plugin still registers a concrete default for that key, so the display names a decision nobody made while the encode follows the video mode"
		}
	}
	$notes += "${Id}: $KeyName stands on index $Current, default row is '$($def.label)=$($def.data)'"
	@{ fails = $fails; notes = $notes; shown = $shown; def = $def }
}

# --- one session per video mode ----------------------------------------------------------------------------
# Each pass installs its own profile so the two modes cannot share a config, writes [Video] the way t82 does
# (a -replace on the fixture's own text, so a fixture change moves both passes together), and reads the value
# back before launching: a mode that never landed would make the pass's expectation a guess.
$measured = 0
$labelsSeen = @{}

foreach ($mode in $MODES) {
	$profile = "pregate-t98-$($mode.token)"
	$dir = Join-Path $PG.Profiles $profile
	$shots = Join-Path $PG.Work "t98-colour-default-label-$($mode.token)"
	if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
	New-Item -ItemType Directory -Force -Path $shots | Out-Null

	[void](pg_install_profile -Name $profile -Destinations 1)

	$iniPath = Join-Path $dir 'basic.ini'
	$ini = [System.IO.File]::ReadAllText($iniPath)
	$ini = $ini -replace '(?m)^ColorSpace=.*$', ('ColorSpace=' + $mode.ColorSpace)
	$ini = $ini -replace '(?m)^ColorRange=.*$', ('ColorRange=' + $mode.ColorRange)
	[System.IO.File]::WriteAllText($iniPath, $ini)
	$readBack = [System.IO.File]::ReadAllText($iniPath)
	$gotSpace = ([regex]::Match($readBack, '(?m)^ColorSpace=(.*)$')).Groups[1].Value.Trim()
	$gotRange = ([regex]::Match($readBack, '(?m)^ColorRange=(.*)$')).Groups[1].Value.Trim()
	if ($gotSpace -ne $mode.ColorSpace -or $gotRange -ne $mode.ColorRange) {
		pg_check $false "the '$($mode.token)' pass could not write its video mode: [Video] reads '$gotSpace'/'$gotRange' after the edit, not '$($mode.ColorSpace)'/'$($mode.ColorRange)' - the labels below would be scored against a mode the app never loaded"
		pg_verdict $caseName; exit $global:PGCODE
	}

	$defs = @()
	$ids = @()
	foreach ($row in $ROWS) {
		$defId = 'def-' + $row.id
		$ids += $defId
		$defs += [ordered]@{ id = $defId; label = "t98 $($row.id)"; kind = 'video'; type = $row.encoder;
				      origin = 'user'; canvas_index = 0 }
	}
	[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'),
		(@{ version = 1; defs = $defs } | ConvertTo-Json -Depth 8))
	[System.IO.File]::WriteAllText((Join-Path $dir 'recording_encoder.json'),
		(@{ version = 1; video = $ids; audio = @() } | ConvertTo-Json -Depth 8))

	$steps = @('page:output', 'tab:1', 'delay:800')
	for ($i = 0; $i -lt $ROWS.Count; $i++) {
		$steps += "pick:encoderDefsList:$i"
		$steps += 'delay:600'
		$steps += "label:encoderDefType:type-$($ROWS[$i].id)"
		$steps += "label:color_spaceEncProp:cs-$($ROWS[$i].id)"
		$steps += "label:color_rangeEncProp:cr-$($ROWS[$i].id)"
	}
	$steps += 'label:encoderDefType:codec-list'
	$steps += 'close'
	$steps = $steps -join ','

	pg_say "--- video mode ColorSpace=$gotSpace ColorRange=$gotRange ---"

	$crashesBefore = pg_crash_names
	$logsBefore = pg_log_names
	$env:OBS_PREGATE_UIPROBE = $shots
	$env:OBS_PREGATE_UISTEPS = $steps
	# The quit has to sit past the chain (AGENTS 3: never finish a run by killing OBS), so the budget is
	# derived from the step count, as t84 derives its own.
	$quitAt = 30 + [int](($steps.Split(',').Count * 0.8))
	$proc = pg_start_obs -Profile $profile -Collection $profile -Actions "settings@3,quit@$quitAt"
	Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

	$exited = pg_wait_self_exit $proc ($quitAt + 120)
	$exitCode = -1
	if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
	else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
	Start-Sleep -Seconds 2

	$log = pg_newest_log $logsBefore
	$null = pg_save_log -Log $log -Name "t98-colour-default-label-$($mode.token)"
	if (-not $log) {
		pg_check $false "the '$($mode.token)' pass wrote no log file"
		pg_verdict $caseName; exit $global:PGCODE
	}
	$text = [System.IO.File]::ReadAllText($log.FullName)
	$lines = @($text -split "`r?`n")
	$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

	pg_check ($text -match 'pregate-ui armed') "the '$($mode.token)' pass armed the UI probe"
	$stepCount = $steps.Split(',').Count
	pg_check ($text -match "pregate-ui step: $stepCount/$stepCount") "the '$($mode.token)' pass ran its step script to the last step ($stepCount)"
	$misses = @([regex]::Matches($text, '(?m)^.*pregate-ui MISS: .*$'))
	foreach ($m in $misses) { pg_say "  note  missed step: $($m.Value.Trim())" }

	# Which encoders this build registered, read off the codec combo - the same witness t84 uses, so an
	# encoder absent on this box is a named skip and not an empty list scored as a defect.
	$registered = @{}
	foreach ($l in @($lines | Where-Object { $_ -match "pregate-ui label: 'encoderDefType'" })) {
		foreach ($e in (Get-OfferedEntries $l)) { $registered[$e.data.ToLowerInvariant()] = $true }
	}

	$typeLines = @($lines | Where-Object { $_ -match "pregate-ui label: 'encoderDefType'" })
	$csLines = @($lines | Where-Object { $_ -match "pregate-ui label: 'color_spaceEncProp'" })
	$crLines = @($lines | Where-Object { $_ -match "pregate-ui label: 'color_rangeEncProp'" })

	$passMeasured = 0
	for ($i = 0; $i -lt $ROWS.Count; $i++) {
		$row = $ROWS[$i]
		if ($registered.Count -and -not $registered.ContainsKey($row.encoder.ToLowerInvariant())) {
			pg_say "  SKIP  $($row.id) ($($mode.token)) - this build registered no encoder '$($row.encoder)', so there is no form to read"
			continue
		}
		$csLine = if ($i -lt $csLines.Count) { $csLines[$i] } else { $null }
		$crLine = if ($i -lt $crLines.Count) { $crLines[$i] } else { $null }
		if (-not $csLine -or -not $crLine) {
			$missed = @($misses | Where-Object { $_.Value -match ([regex]::Escape($row.id)) }).Count -gt 0
			$why = if ($missed) { 'the step missed its widget (see the MISS line above)' } else { 'no colour list line came back for this row at all' }
			pg_check $false "$($row.id) ($($mode.token)): the def form of '$($row.encoder)' printed $($why) - the row cannot be scored without it"
			continue
		}
		# A row is paired with its lines by ORDER, and the pairing is PROVED: the form that answered must be
		# the form of the definition the row names, or the labels below belong to another encoder (t84's rule).
		$typeLine = if ($i -lt $typeLines.Count) { $typeLines[$i] } else { $null }
		$shownEncoder = Get-CurrentChoice $typeLine
		if ($shownEncoder -and ($shownEncoder.ToLowerInvariant() -ne $row.encoder.ToLowerInvariant())) {
			pg_check $false "$($row.id) ($($mode.token)): the form that answered belongs to '$shownEncoder', not to the definition's '$($row.encoder)' - the row pairing broke"
			continue
		}
		$passMeasured++
		$measured++
		$sets = @(
			@{ key = 'color_spaceEncProp'; line = $csLine; expect = $mode.csExpect; require = $mode.csRequire },
			@{ key = 'color_rangeEncProp'; line = $crLine; expect = $mode.crExpect; require = $mode.crRequire }
		)
		foreach ($s in $sets) {
			$ents = @(Get-OfferedEntries $s.line)
			$t = Test-DefaultRow -Id $row.id -Encoder $row.encoder -KeyName $s.key -Entries $ents `
				-Current (Get-CurrentIndex $s.line) -Expect $s.expect -Require @($s.require) `
				-StandsOn:($row.judge)
			if ($t.def) { $labelsSeen["$($mode.token)/$($row.id)/$($s.key)"] = $t.def.label }
			pg_say ("  meas  {0} {1} [{2}]: {3}" -f $row.id, $s.key, $mode.token, ($t.shown -join ', '))
			if ($Probe) {
				foreach ($f in $t.fails) { pg_say "  note  not asserted (-Probe): $f" }
				continue
			}
			# The label claims are scored on EVERY row: the two lists are the one libobs injection, whatever
			# the plugin registers for itself. Only "the form stands on it" is the hardware rows' claim,
			# because obs-x264/obs-x265 still register a concrete colour default - t84's named open defect -
			# and judging it here would make a product decision this round did not take into a red.
			foreach ($f in $t.fails) { pg_check $false $f }
			if (-not $t.fails.Count) {
				pg_check $true "$($row.id) $($s.key) [$($mode.token)]: the follow-the-video-mode row is first, reads '$($s.expect)', stores a value no other entry has$(if ($row.judge) { ', and the form stands on it' })"
			}
			foreach ($n in $t.notes) { pg_say "  note  $n" }
		}
	}
	if (-not $passMeasured) {
		pg_check $false "the '$($mode.token)' pass scored not one def form - every row was skipped, so this video mode went unmeasured"
	}
}

# The relation the two passes exist to establish: the same list, under two video modes, printed two different
# names. Asserted as a relation and not only as two values, because a reader that paired each pass with the
# wrong expectation could otherwise be green twice over without ever comparing them.
foreach ($row in $ROWS) {
	foreach ($key in @('color_spaceEncProp', 'color_rangeEncProp')) {
		$a = $labelsSeen["601full/$($row.id)/$key"]
		$b = $labelsSeen["709part/$($row.id)/$key"]
		if (-not ($a -and $b)) { continue }
		if ($a -eq $b) {
			pg_check $false "$($row.id) $key printed '$a' under BOTH video modes - the follow-the-video-mode row carries a name that does not follow anything"
		} else {
			pg_check $true "$($row.id) $key follows the video mode: '$a' under 601/Full, '$b' under 709/Partial"
		}
	}
}
if (-not $measured) { pg_skip "no colour list was read in either pass - nothing on the page could be measured" }

pg_verdict $caseName
exit $global:PGCODE
