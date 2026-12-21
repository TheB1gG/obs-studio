# t68 - the "override GoLive API URL" box is a view of the address the CARD wrote, not of the one its provider ships.
#
# The report this case exists for (the user's words, 2026-11-24): "every time I open a destination which does have
# golive API active, override GoLive API URL is always checked even though I never checked that, and even if I uncheck
# it, press apply and reopen settings it is checked again".
#
# The mechanism it pins down:
#   - ownServiceSetting() answers the checkbox's question - "did this destination write the key": the staged settings,
#     else the destination's own service_<id>.json, never the service object. createService() runs rtmp-common.c's
#     copy_info_to_settings(), which fills services.json's multitrack_video_configuration_url into the settings of a
#     built-in provider, so the effective read (multitrackLadderAddress: own first, shipped second) speaks for the
#     STREAM. Read it for the widget and the box ticks on every built-in card, the field is prefilled with the
#     provider's URL, un-ticking clears a key the file never held, and reopening ticks it again - which is the report.
#     AGENTS 9.1 asks for one read per question; this card poses two questions and they have two owners.
#   - the shipped address keeps its jobs: the field's greyed placeholder, the fetch button's tooltip, and the ladder
#     that arms the session - a card with an unticked box is still a multitrack card (t47 pins that address read).
#   - the carry across an endpoint change writes what the user typed and NOTHING for a card that typed nothing:
#     prefilled, the field turned the provider's own URL into the card's value (applyFields), and from then on the box
#     was ticked by the code's own write - the second half of the report.
#   - THREE passes, because the claim is about a file and about a card built from it. Each pass ends on Cancel, so
#     what Apply wrote is read off disk at the pass boundary - one pass cannot see a file state it overwrites later
#     (measured on this case's first draft: the typed-address assertion read the file after the un-tick, and went red
#     over a binary that wrote it).
#       pass 1: the state as the card opens, the box as the field's gate, then tick -> type -> Apply.
#       pass 2: the REOPENED card shows the written value (the tick is a view of the file), then un-tick -> Apply.
#       pass 3: the REOPENED card of a cleared file - the user's reproduction: unticked, empty, the provider's address
#               greyed - then an endpoint change on a card that typed nothing.
#   - the built-in card's fetch is never clicked (a gate must not dial a third party), nothing streams, every dialog
#     ends on Cancel, and OBS quits by itself and frees what it made (AGENTS 3b: `were remaining` fails the case).
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the probe runs in-process, so it needs the rundir binary"
	pg_verdict 't68-override-box-own-address'
	exit $global:PGCODE
}

$profile = 'pregate-t68'
[void](pg_install_profile -Name $profile -Destinations 3)
$dir = Join-Path $PG.Profiles $profile

# Three shapes of "whose address is this".
#   a - follows the profile's service: the shape t47 pins, kept here so every pass reads the same page.
#   b - the report: OwnService=true and a BUILT-IN provider in its own file. The provider ships an address (Twitch,
#       services.json); the card wrote nothing. This is the card whose box came up ticked every time.
#   c - OwnService=true and an address of its own: the box must be ticked and the field prefilled, because the tick
#       is a view of the file and not a control that is stuck off.
$shipped = 'https://ingest.twitch.tv/api/v3/GetClientConfiguration'
$shippedIvs = 'https://ingest.contribute.live-video.net/api/v3/GetClientConfiguration'
$typed = 'http://ladder.test/api/v3/GetClientConfiguration'   # a fixture name: nothing is dialed in this case
$svcB = Join-Path $dir 'service_b.json'
[System.IO.File]::WriteAllText($svcB,
	'{"type":"rtmp_common","settings":{"service":"Twitch","protocol":"RTMP","server":"auto","key":"pregate-t68-key-b"}}')
[System.IO.File]::WriteAllText((Join-Path $dir 'service_c.json'),
	('{"type":"rtmp_custom","settings":{"server":"rtmp://ladder.test/live","key":"pregate-t68-key-c","multitrack_video_configuration_url":"' +
	$typed + '"}}'))

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t68'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null
$crashesBefore = pg_crash_names

# One OBS pass: the probe drives the dialog, the app quits on its own path, the log is collected. Every probe verb
# addresses the dialog of its own pass, so the pass boundary is where the profile files are read.
function Run-Pass {
	param([string]$Steps, [string]$Actions, [string]$Name)
	$logsBefore = pg_log_names
	$env:OBS_PREGATE_UIPROBE = $shots
	$env:OBS_PREGATE_UISTEPS = $Steps
	$proc = pg_start_obs -Profile $profile -Collection $profile -Actions $Actions
	Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue
	$exited = pg_wait_self_exit $proc 130
	$exitCode = -1
	if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
	else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
	Start-Sleep -Seconds 2
	$log = pg_newest_log $logsBefore
	$null = pg_save_log -Log $log -Name $Name
	if (-not $log) { return @{ text = ''; exited = $exited; exitCode = $exitCode } }
	return @{ text = [System.IO.File]::ReadAllText($log.FullName); exited = $exited; exitCode = $exitCode }
}


# The readers. `label:` prints text=, full=, placeholder=, checked=, enabled=, visible= for one named widget, and a
# multi-line tooltip is stamped with the same timestamp on every physical line - so a read is the label line plus its
# continuation records (the shape t47 worked out). Repeated reads of one widget arrive as further lines in the order
# the steps ran, which is how a pass that measures the same box four times is read back.
function LabelLines {
	param([string]$text, [string]$widget)
	@([regex]::Matches($text,
			"(?m)^(\d\d:\d\d:\d\d\.\d\d\d): pregate-ui label: '$widget'[^\r\n]*(?:\r?\n\1:[^\r\n]*)*")) |
	ForEach-Object { $_.Value }
}
function MtvLines {
	param([string]$text, [string]$id)
	@([regex]::Matches($text, "(?m)^.*pregate-ui mtv: '$id' .*$")) | ForEach-Object { $_.Value }
}
function LastLine {
	param([string]$text, [string]$pattern)
	$m = @([regex]::Matches($text, $pattern))
	if ($m.Count) { $m[$m.Count - 1].Value } else { '' }
}
function Flat { param([string]$s) ($s -replace '\s+', ' ') }

# Every pass is scored the same way: it self-exited, the probe armed, its last step ran (so the dialog showed and
# went away), no step missed, and nothing leaked. A pass whose probe never armed measured nothing (AGENTS 8), and a
# pass that never reached its last step scored the state before the edit (AGENTS 9.12).
function Check-Pass {
	param([string]$Name, $run, [string]$text, [int]$steps)
	$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $run.exitCode -selfExited $run.exited
	pg_check ($text -match 'pregate-ui armed') "${Name}: the UI probe armed, so the dialog really showed"
	pg_check ($text -match "pregate-ui step: $steps/$steps") "${Name}: the probe ran its last step (step: $steps/$steps)"
	pg_check ($text -notmatch 'pregate-ui MISS') "${Name}: no step addressed a widget the page does not have"
	pg_check ($text -notmatch '\d+ (output|encoder|service)s? were remaining') "${Name}: freed every object it made (AGENTS 3b)"
}

# --------------------------------------------------------------- pass 1: the card as it opens, then the write
# Round 120 moved these rows behind a chevron of their own: an opened card reveals Service and Tracks only,
# and the address field, its override box and the fetch row all live in the provider submenu inside Service.
# Each pass opens that section with the card, so `check:`/`text:` reach a row the user could reach, and the
# `visible='yes'` read below is the tick's doing and not the collapse being undone by accident.
$steps1 = @(
	'page:output', 'tab:0',
	'click:destinationExpander#1', 'click:destinationExpander#2', 'click:destGoLiveToggle_b',
	'click:destGoLiveToggle_c', 'delay:1500',
	# the state as the card opens: b owns a built-in provider and wrote nothing, c wrote an address
	'label:destMtvConfigUrlOverride_b', 'label:destMtvConfigUrl_b', 'label:destMtvFetch_b',
	'label:destMtvConfigUrlOverride_c', 'label:destMtvConfigUrl_c', 'mtv:b',
	# the box is the field's gate
	'check:destMtvConfigUrlOverride_b:1', 'label:destMtvConfigUrlRow_b',
	# type an address of the case's own and Apply: the value becomes the card's
	('text:destMtvConfigUrl_b:' + $typed), 'apply', 'delay:1500', 'mtv:b', 'label:destMtvConfigUrlOverride_b',
	'grab:pass1', 'win:pass1', 'close'
) -join ','
$n1 = $steps1.Split(',').Count
$run1 = Run-Pass -Steps $steps1 -Actions 'settings@3,quit@70' -Name 't68-pass1-open-write'
if (-not $run1.text) {
	pg_check $false 'pass 1 wrote a log file'
	pg_verdict 't68-override-box-own-address'
	exit $global:PGCODE
}
& Check-Pass 'pass1' $run1 $run1.text $n1
$t1 = $run1.text

# (1) The card that owns a built-in provider and wrote nothing: the box is OFF, the field is EMPTY, and the shipped
#     address is stated - not entered. This is the assertion the report is about.
$ovr1 = @(& LabelLines $t1 'destMtvConfigUrlOverride_b')
$fld1 = @(& LabelLines $t1 'destMtvConfigUrl_b')
$mtv1 = @(& MtvLines $t1 'b')
pg_check ($ovr1.Count -ge 2 -and $fld1.Count -ge 1 -and $mtv1.Count -ge 2) "both phases answered ($($ovr1.Count) box reads, $($fld1.Count) field reads, $($mtv1.Count) address reads)"
if ($ovr1.Count) {
	pg_check ($ovr1[0] -match "checked='no'") "a built-in card that wrote nothing opens with the box unticked ($(Flat $ovr1[0]))"
}
if ($fld1.Count) {
	pg_check ($fld1[0] -match "text='' ") "and its field holds no value ($(Flat $fld1[0]))"
	pg_check ($fld1[0] -match "placeholder='$([regex]::Escape($shipped))") 'with the address the provider ships as its greyed placeholder'
}
if ($mtv1.Count) {
	pg_check ($mtv1[0] -match "own='\(empty\)") "the model says the card carries nothing of its own ($(Flat $mtv1[0]))"
	pg_check ($mtv1[0] -match "address='$([regex]::Escape($shipped))") 'while the address the stream dials stays the one the provider ships'
	pg_check ($mtv1[0] -match "service_setting='$([regex]::Escape($shipped))") 'and it is named as the service source, not as the card value'
}
$fetch1 = & LastLine $t1 "(?m)^.*pregate-ui label: 'destMtvFetch_b'[^\r\n]*"
pg_check ($fetch1 -match "enabled='yes'") "the shipped address still arms the ladder: the fetch is offered ($(Flat $fetch1))"
pg_check ($fetch1 -match 'ingest\.twitch\.tv') 'and the button names the endpoint an unticked box falls back to'
pg_check ($t1 -notmatch "pregate-ui click: 'destMtvFetch_b'") 'the built-in card was never clicked - this case dials no third party'

# The tick is a view of the file, not a control stuck off: the card that DID write an address opens ticked, filled.
$ovrC = & LastLine $t1 "(?m)^.*pregate-ui label: 'destMtvConfigUrlOverride_c'[^\r\n]*"
$fldC = & LastLine $t1 "(?m)^.*pregate-ui label: 'destMtvConfigUrl_c'[^\r\n]*"
pg_check ($ovrC -match "checked='yes'") "a card whose own file carries the address opens ticked ($(Flat $ovrC))"
pg_check ($fldC -match "text='$([regex]::Escape($typed))'") 'and its field shows the value it wrote'

# (2) The box is the field's gate: ticking reveals the row the card hides.
$row1 = & LastLine $t1 "(?m)^.*pregate-ui label: 'destMtvConfigUrlRow_b'[^\r\n]*"
pg_check ($row1 -match "visible='yes'") "ticking puts the address row back ($(Flat $row1))"

# (3) Typed and Applied: the model names the value as the card's and the box stays ticked - and the file, read at
#     this pass boundary, carries the key. This is the write the widget exists for.
if ($ovr1.Count -ge 2) { pg_check ($ovr1[1] -match "checked='yes'") "the box stays ticked over a value the card wrote ($(Flat $ovr1[1]))" }
if ($mtv1.Count -ge 2) { pg_check ($mtv1[1] -match "own='$([regex]::Escape($typed))'") "and the read answers from the card ($(Flat $mtv1[1]))" }
$afterType = [System.IO.File]::ReadAllText($svcB)
pg_check ($afterType -match [regex]::Escape($typed)) 'Apply wrote the typed address into the destination''s own service file'
pg_check ($afterType -match '"server":"auto"') 'and the write kept the endpoint the card describes'

# ------------------------------------------------------------- pass 2: the REOPENED card shows the written value
# A card built from a file that carries the key must come back ticked and filled - the box is a view of the file in
# both directions. Then un-tick and Apply: the key leaves the file.
$steps2 = @(
	'page:output', 'tab:0', 'click:destinationExpander#1', 'click:destGoLiveToggle_b', 'delay:1500',
	'label:destMtvConfigUrlOverride_b', 'label:destMtvConfigUrl_b', 'mtv:b',
	'check:destMtvConfigUrlOverride_b:0', 'apply', 'delay:1500', 'mtv:b', 'label:destMtvConfigUrl_b',
	'label:destMtvConfigUrlOverride_b',
	'grab:pass2', 'close'
) -join ','
$n2 = $steps2.Split(',').Count
$run2 = Run-Pass -Steps $steps2 -Actions 'settings@3,quit@45' -Name 't68-pass2-reopen-typed-clear'
if (-not $run2.text) {
	pg_check $false 'pass 2 wrote a log file'
	pg_verdict 't68-override-box-own-address'
	exit $global:PGCODE
}
& Check-Pass 'pass2' $run2 $run2.text $n2
$t2 = $run2.text
$ovr2 = @(& LabelLines $t2 'destMtvConfigUrlOverride_b')
$fld2 = @(& LabelLines $t2 'destMtvConfigUrl_b')
$mtv2 = @(& MtvLines $t2 'b')
pg_check ($ovr2.Count -ge 1 -and $fld2.Count -ge 2 -and $mtv2.Count -ge 2) "pass 2 measured both states ($($ovr2.Count) box reads, $($fld2.Count) field reads, $($mtv2.Count) address reads)"
if ($ovr2.Count) {
	pg_check ($ovr2[0] -match "checked='yes'") "REOPENED over a file that carries the key, the box is ticked ($(Flat $ovr2[0]))"
}
if ($fld2.Count) {
	pg_check ($fld2[0] -match "text='$([regex]::Escape($typed))'") "REOPENED: and the field shows the address that was written"
	pg_check ($fld2[-1] -match "text='' ") "after the un-tick the field is empty again ($(Flat $fld2[-1]))"
	pg_check ($fld2[-1] -match "placeholder='$([regex]::Escape($shipped))") 'naming where the request goes instead'
}
if ($mtv2.Count) {
	pg_check ($mtv2[0] -match "own='$([regex]::Escape($typed))'") "REOPENED: the model reads the value from the card's own file"
	pg_check ($mtv2[-1] -match "own='\(empty\)") 'after the un-tick the card carries nothing again'
	pg_check ($mtv2[-1] -match "address='$([regex]::Escape($shipped))") "while the address the stream dials goes back to the provider's"
}
if ($ovr2.Count -ge 2) { pg_check ($ovr2[1] -match "checked='no'") "and the box answers unticked after the un-tick ($(Flat $ovr2[1]))" }
$afterClear = [System.IO.File]::ReadAllText($svcB)
pg_check ($afterClear -notmatch 'multitrack_video_configuration_url') 'un-ticking removed the key from the file - no empty address is stored'

# ----------------------------------------- pass 3: the REOPENED cleared card (the report), then an endpoint change
# Pass 2 Applied an un-tick, so this card's file carries no key. A card built from that file is the state the user
# reached by "uncheck, Apply, reopen" - and the box came back ticked for them. Then the endpoint change: a card that
# typed nothing must not have the new provider's shipped address written into its file, which is what a prefilled
# field did (applyFields carries "the address the user typed", and prefilling it made the provider the typist).
$steps3 = @(
	'page:output', 'tab:0', 'click:destinationExpander#1', 'click:destGoLiveToggle_b', 'delay:1500',
	'label:destMtvConfigUrlOverride_b', 'label:destMtvConfigUrl_b', 'label:destMtvFetch_b', 'mtv:b',
	'combo:destinationEndpointProvider#1:Amazon IVS', 'delay:1500', 'mtv:b',
	'apply', 'delay:1500', 'mtv:b', 'label:destMtvConfigUrlOverride_b',
	'grab:pass3', 'close'
) -join ','
$n3 = $steps3.Split(',').Count
$run3 = Run-Pass -Steps $steps3 -Actions 'settings@3,quit@55' -Name 't68-pass3-reopened-cleared'
if (-not $run3.text) {
	pg_check $false 'pass 3 wrote a log file'
	pg_verdict 't68-override-box-own-address'
	exit $global:PGCODE
}
& Check-Pass 'pass3' $run3 $run3.text $n3
$t3 = $run3.text
$ovr3 = @(& LabelLines $t3 'destMtvConfigUrlOverride_b')
$fld3 = @(& LabelLines $t3 'destMtvConfigUrl_b')
$mtv3 = @(& MtvLines $t3 'b')
pg_check ($ovr3.Count -ge 2 -and $fld3.Count -ge 1 -and $mtv3.Count -ge 3) "pass 3 measured the reopened card and the endpoint change ($($ovr3.Count) box reads, $($fld3.Count) field reads, $($mtv3.Count) address reads)"
if ($ovr3.Count) {
	pg_check ($ovr3[0] -match "checked='no'") "REOPENED over a cleared file the box is unticked - the report's exact shape ($(Flat $ovr3[0]))"
}
if ($fld3.Count) {
	pg_check ($fld3[0] -match "text='' ") 'REOPENED: the field is empty, so there is nothing the user has to notice and clean'
	pg_check ($fld3[0] -match "placeholder='$([regex]::Escape($shipped))") 'REOPENED: and the provider address is stated greyed, not entered'
}
if ($mtv3.Count) {
	pg_check ($mtv3[0] -match "own='\(empty\)") 'REOPENED: the model carries nothing of its own'
	pg_check ($mtv3[0] -match "address='$([regex]::Escape($shipped))") 'REOPENED: while the ladder stays the provider address, so the card still streams multitrack'
}
$fetch3 = & LastLine $t3 "(?m)^.*pregate-ui label: 'destMtvFetch_b'[^\r\n]*"
pg_check ($fetch3 -match "enabled='yes'") "REOPENED: and the fetch stays offered ($(Flat $fetch3))"
pg_check ($t3 -notmatch "pregate-ui click: 'destMtvFetch_b'") 'and pass 3 dialed no provider either'

# The endpoint change: the new provider ships its own address, the card wrote none, and the file stays key-free.
if ($mtv3.Count -ge 3) {
	pg_check ($mtv3[1] -match "staged='$([regex]::Escape($shippedIvs))") "the provider just picked is the staged view the card reads, before Apply (AGENTS 9.1) ($(Flat $mtv3[1]))"
	pg_check ($mtv3[2] -match "address='$([regex]::Escape($shippedIvs))") "after Apply the new provider's shipped address is what the stream will ask ($(Flat $mtv3[2]))"
	pg_check ($mtv3[2] -match "own='\(empty\)") 'and the card carries nothing of its own across the change'
}
if ($ovr3.Count -ge 2) { pg_check ($ovr3[1] -match "checked='no'") "the box stays unticked across the endpoint change ($(Flat $ovr3[1]))" }
$afterEndpoint = [System.IO.File]::ReadAllText($svcB)
pg_check ($afterEndpoint -notmatch 'multitrack_video_configuration_url') 'the endpoint change wrote NO ladder address into the file'
pg_check ($afterEndpoint -match 'Amazon IVS') 'and the endpoint change itself landed, so the assertion is about the key and not a refused write'

pg_verdict 't68-override-box-own-address'
exit $global:PGCODE

pg_check ($afterClear -match '"server":"auto"') 'and un-ticking left the endpoint alone (no service detach, no stream-key rewrite)'
