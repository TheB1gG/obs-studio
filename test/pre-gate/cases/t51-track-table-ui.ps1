# t51 - the card's track table puts a second video track on a plain connection (B11, the UI half).
#
# t50 proved the engine: a reference file naming two video slots becomes two encoder objects and two H264
# tracks on one plain RTMP connection. This case is the surface that **writes** that file: the probe clicks
# "Add video track" on the card, presses Apply, and the session that follows must show what the card said.
# That is the chain AGENTS 9.2 asks for - the widget is the source of truth for what the UI offers, and a
# probe-driven change ships with an assertion.
#
# The interaction this case used to drive - pick an existing pool definition in the new row's picker - is not
# one the UI offers, and was removed on purpose (the user's word of 2026-12-22, restating 2026-12-01's decision
# A). On a card without the GoLive API a track is authored exactly two ways: (1) Add video track / Add audio
# track, which makes the row a definition of its OWN (CreateTrackEncoderDef,
# OBSBasicSettings_Destinations.cpp - "a new track takes an encoder of its own"), and (2) importing a JSON in
# the provider's ladder schema, which arms the rendition route instead of this one. The row's picker is
# therefore the card's own defs plus the head entry, never the pool's menu: the fallbacks that seeded a slot
# with the profile's stream encoder, or with "any video def of the pool", are both gone because they shared an
# encode nobody asked for and moved a bitstream between connections (AGENTS 9.16). What this case now pins is
# that the removal holds and is not an accident of an empty pool: the fixture's two defs must be loaded
# (defpane: firstIds) and must NOT be on offer in the row (label: choices), and the two slots must name two
# different definitions the card made itself.
#
# What it pins down:
#   - the section is reachable on a card that names **nothing** (the old one appeared only once the card
#     already named more than one def, so "add a second track" was unreachable from the starting state);
#   - the model moves under the widget: the `mtv:` line reads video_tracks='1', then '2' after the click -
#     a control that only drew a row would leave the sequence at 1,1;
#   - Apply writes the reference file it staged, with the two definitions the card created sitting at the
#     slots' positions (invariant 8: nothing reaches the disk on a signal);
#   - the wire carries 3 tracks (H264, H264, MPEG-4 Audio) on a's path and 2 on b's, on the keys the cards
#     hold, with the GoLive API off on both - no provider request, no multitrack session;
#   - the in-place restatement: the probe chain runs **past** the staged edits. The page rebuild a staged
#     edit used to schedule collapses the card and stopped the chain (the open defect in
#     scratch/plan/SLICE5-MTV-LOOK.md), so the steps after the click are the measurement of that fix, and a
#     MISS line is a failure;
#   - pg_check_shutdown clean: the encoders the UI asked for are handed back on the keys they joined (§3b).
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the gate runs the rundir binary"
	pg_verdict 't51-track-table-ui'
	exit $global:PGCODE
}

$profile = 'pregate-t51'
[void](pg_install_profile -Name $profile -Destinations 2)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile

# The pool the card picks from. No stream_encoder_a.json: the card starts naming nothing, which is the
# state the old section refused to show its add buttons in.
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), @'
{
  "version": 1,
  "defs": [
    { "id": "def-wide", "label": "1080p30 x264", "kind": "video", "type": "obs_x264", "origin": "user",
      "canvas_index": 0, "width": 1920, "height": 1080,
      "framerate": { "numerator": 30, "denominator": 1 },
      "settings": { "bitrate": 3000, "rate_control": "CBR", "keyint_sec": 2 } },
    { "id": "def-narrow", "label": "360p30 x264", "kind": "video", "type": "obs_x264", "origin": "user",
      "canvas_index": 0, "width": 640, "height": 360,
      "framerate": { "numerator": 30, "denominator": 1 },
      "settings": { "bitrate": 700, "rate_control": "CBR", "keyint_sec": 2 } }
  ]
}
'@)

# a owns its service and carries the GoLive tick off; b follows the same rule so neither asks a provider.
$ini = Join-Path $dir 'basic.ini'
$aAnchor = "[Stream-a]`nName=Primary`nEnabled=true`nFollowsProfileService=true"
$bAnchor = "[Stream-b]`nName=Backup`nEnabled=true`nOwnService=true"
$cur = [System.IO.File]::ReadAllText($ini)
pg_check $cur.Contains($aAnchor) 'the installed profile carries destination a'
$withA = $cur.Replace($aAnchor, ($aAnchor.Replace('FollowsProfileService=true', 'OwnService=true') +
	"`nEnableMultitrackVideo=false"))
$withAB = $withA.Replace($bAnchor, ($bAnchor + "`nEnableMultitrackVideo=false"))
pg_check $withAB.Contains($bAnchor) 'the installed profile carries destination b'
[System.IO.File]::WriteAllText($ini, $withAB)

$session = pg_ingest_start -Case 't51' -Paths @('live/pregate-t51-key-a', 'live/pregate-t51-key-b')
$server = "rtmp://127.0.0.1:$($session.port)/live"
[System.IO.File]::WriteAllText((Join-Path $dir 'service_a.json'),
	"{`"type`":`"rtmp_custom`",`"settings`":{`"server`":`"$server`",`"key`":`"pregate-t51-key-a`"}}")
[System.IO.File]::WriteAllText((Join-Path $dir 'service_b.json'),
	"{`"type`":`"rtmp_custom`",`"settings`":{`"server`":`"$server`",`"key`":`"pregate-t51-key-b`"}}")

# The table, driven the way a hand drives it: open the card, read the section, add a slot, pick a def in the
# new row, apply. The mtv: reads sit before and after each staged edit - the sequence is what scores the
# widget as a real control and not a drawing.
$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t51'
$steps = @(
	'page:output', 'tab:0',
	'click:destinationExpander#0', 'delay:400',
	'find:destTrackAddVideo_a', 'find:destTrackRow_a_v0', 'label:destTrackNote_a',
	'mtv:a',
	'click:destTrackAddVideo_a', 'delay:400',
	'mtv:a',
	# One click, not two. The load pass seeds this card a video definition of its own (AGENTS 9.13:
	# migrateSharedCardsToOwnDefs runs on every load), so the card starts at ONE track and a single click on
	# "Add video track" is what asks for the SECOND one - which is what this case is named for. The step list
	# used to click twice because the card used to start at zero slots; under seeding that produced three video
	# tracks and made every downstream count one too many.
	# The two witnesses of the two-routes rule in the header, both read off the channel the widget answers on
	# (AGENTS 8 rule 2). label: on a combo prints choices='N of M: 0:<head> | 1:<label>=<id> | ...', which is
	# what shows a foreign pool def is not on offer; defpane: prints poolDefs= and firstIds=, which is what
	# shows the pool is not empty. The pair matters: either half alone is green for the wrong reason.
	# There is deliberately no combo: step here - the picker offers no entry the case could name in advance
	# (both of the card's own defs carry the same generated label), and the old combo:pick of def-narrow was
	# the interaction decision A removed, which is why it answered MISS.
	'label:destTrackPick_a_v1', 'delay:200',
	'defpane:encoderDefsList',
	'mtv:a',
	'find:destTrackRow_a_v1', 'grab:table',
	'apply', 'delay:800',
	'close'
) -join ','
$stepCount = ($steps -split ',').Count

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$env:OBS_PREGATE_UIPROBE = $shots
$env:OBS_PREGATE_UISTEPS = $steps
# settings@3 opens the dialog the probe drives; the stream starts at 30 s, well after the last step, so what
# the session uploads is what the table staged and Apply wrote.
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'settings@3,start@30,stop@52,quit@60'
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$pathA = 'live/pregate-t51-key-a'
$pathB = 'live/pregate-t51-key-b'
$readIngest = {
	try {
		$fs = [System.IO.File]::Open($session.log, 'Open', 'Read', 'ReadWrite')
		$sr = New-Object System.IO.StreamReader($fs)
		$t = $sr.ReadToEnd()
		$sr.Dispose()
		$fs.Dispose()
		return $t
	} catch { return '' }
}
$ingestLog = ''
for ($i = 0; $i -lt 22; $i++) {
	$ingestLog = & $readIngest
	if (($ingestLog -match "is publishing to path '$pathA'") -and
	    ($ingestLog -match "is publishing to path '$pathB'")) { break }
	Start-Sleep -Seconds 2
}
Start-Sleep -Seconds 3
$ingestLog = & $readIngest

$byPath = @{}
foreach ($m in [regex]::Matches($ingestLog, '\[path (\S+)\] stream is available and online, (\d+) tracks \(([^)]*)\)')) {
	$byPath[$m.Groups[1].Value] = @([int]$m.Groups[2].Value, $m.Groups[3].Value)
}
foreach ($k in $byPath.Keys) { pg_say "  note  ingest saw $($byPath[$k][0]) tracks ($($byPath[$k][1])) on $k" }
foreach ($line in (pg_ingest_reject_lines $session)) { pg_say "  note  ingest said: $line" }

$tracksA = @(0, 'nothing')
$tracksB = @(0, 'nothing')
if ($byPath.ContainsKey($pathA)) { $tracksA = $byPath[$pathA] }
if ($byPath.ContainsKey($pathB)) { $tracksB = $byPath[$pathB] }
# The click is what added the slot: a card whose button did nothing uploads two tracks here as one.
pg_check ($tracksA[0] -eq 3) "the slot the card added is on the wire: video + the added video + audio (saw $($tracksA[0]): $($tracksA[1]))"
pg_check ($tracksA[1] -match 'H264.*H264') "both video tracks are encoded, not one sent twice (saw $($tracksA[1]))"
pg_check ($tracksB[0] -eq 2) "the card the load pass seeded uploads one video track of its own plus the audio mix (saw $($tracksB[0]): $($tracksB[1]))"
pg_check ($ingestLog -match ([regex]::Escape($pathA))) "a publishes on its own key ($pathA)"
pg_check ($ingestLog -match ([regex]::Escape($pathB))) "and b on its own key ($pathB)"

# The file Apply wrote - the card's pick, at the slot's position. Nothing reaches the disk on a signal
# (invariant 8), so a file that names the def is the proof the staged edit went through Apply.
$refsPath = Join-Path $dir 'stream_encoder_a.json'
pg_check (Test-Path $refsPath) 'Apply wrote the reference file the card staged'
$vids = @()
if (Test-Path $refsPath) {
	$refs = Get-Content $refsPath -Raw | ConvertFrom-Json
	$vids = @($refs.video)
}
pg_check ($vids.Count -eq 2) "the file names two video slots (saw $($vids.Count): $($vids -join ', '))"
# The file-side half of the picker rule: each slot names a definition of the card's OWN. Two different ids
# (one encode per track, AGENTS 9.16), both real pool members after Apply, and neither one of the fixture's
# pool defs - a slot naming a def it did not create is exactly the shared-encode fallback decision A removed.
$poolIds = @()
$poolPath = Join-Path $dir 'encoders.json'
if (Test-Path $poolPath) {
	$poolIds = @(((Get-Content $poolPath -Raw | ConvertFrom-Json).defs | ForEach-Object { [string]$_.id }))
}
pg_check ($vids.Count -eq 2 -and $vids[0] -ne $vids[1]) `
	"the two slots name two definitions of their own, not one encode shared ($($vids -join ', '))"
pg_check ($vids.Count -eq 2 -and -not ($vids -contains 'def-wide') -and -not ($vids -contains 'def-narrow')) `
	"no slot reached into the pool for a definition it did not create ($($vids -join ', '))"
pg_check ($vids.Count -eq 2 -and -not @($vids | Where-Object { $poolIds -notcontains $_ }).Count) `
	"every slot's definition is a real pool member after Apply (pool: $($poolIds -join ', '))"

$exited = pg_wait_self_exit $proc 200
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2
pg_ingest_stop $session

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't51'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't51-track-table-ui'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# The probe chain has to have run **past** the staged edits: the page rebuild a staged edit used to schedule
# stopped it (scratch/plan/SLICE5-MTV-LOOK.md), so the trace depth is the measurement of the in-place
# restatement, and a MISS is a step that measured nothing.
$lastStep = 0
foreach ($m in [regex]::Matches($text, 'pregate-ui step: (\d+)/')) { $lastStep = [Math]::Max($lastStep, [int]$m.Groups[1].Value) }
pg_check ($text -match 'pregate-ui armed') 'the probe armed, so the widget steps below ran'
pg_check ($lastStep -ge ($stepCount - 2)) "the chain ran to the end of the script (step $lastStep of $stepCount)"
pg_check ($text -notmatch 'pregate-ui MISS') 'every step found its widget'
# The probe's click verb queues the press onto the next event-loop turn and prints "queued a click on"
# (test/ui-probe/README.md, the modal-dialog rule) - the old "clicked '<name>'" wording no longer appears.
pg_check ($text -match "(?:clicked|queued a click on) 'destTrackAddVideo_a' enabled=yes") `
	'the add button was there and live on a card that named nothing'
# The picker's contract, read off the widget's own choices= dump and not off a label: the head entry plus one
# entry per definition the card owns, and none of the pool's foreign defs - while the pool itself does hold
# them. The pair is the point: either half alone is green for the wrong reason (an empty pool also offers no
# foreign def, and a loaded pool says nothing about what the row offers). Ids are matched, never label wording -
# the labels carry an apostrophe and a bitrate that AGENTS 9.14 keeps moving (AGENTS 8 rule 9). encoderDefsList
# exists twice (AGENTS 8 rule 4), so the pool witness is pinned to the video pane by kind=video.
$pickDump = ''
foreach ($m in [regex]::Matches($text, "pregate-ui label: 'destTrackPick_a_v1'[^\r\n]*")) { $pickDump = $m.Value }
$pgEntries = 0
if ($pickDump -match "choices='\d+ of (\d+):") { $pgEntries = [int]$Matches[1] }
$pgIds = @([regex]::Matches($pickDump, '=([0-9a-f]{32})') | ForEach-Object { $_.Groups[1].Value })
pg_check ($pickDump -match 'no definition: this entry takes the track out of the list') `
	'the row keeps the head entry that takes the track out of the list (AGENTS 9.13 - a hole is never a null entry)'
pg_check ($pgEntries -ge 3 -and $pgIds.Count -ge 2) `
	"the added row gained a definition of its own, so the picker holds head + 2 defs (saw $pgEntries entries, $($pgIds.Count) ids)"
pg_check ($pickDump -notmatch 'def-wide|def-narrow') `
	'the pool is not the row''s menu: no foreign definition is offered for a track to borrow'
$paneVideo = ''
foreach ($m in [regex]::Matches($text, 'pregate-ui defpane:[^\r\n]*kind=video[^\r\n]*')) { $paneVideo = $m.Value }
$pgPoolDefs = '?'
if ($paneVideo -match 'poolDefs=(\d+)') { $pgPoolDefs = $Matches[1] }
pg_check ($paneVideo -match 'usable=yes' -and $paneVideo -match "firstIds='def-wide,def-narrow") `
	"the fixture's two defs are loaded in the pool, so the picker's silence above is the rule and not an empty pool (poolDefs=$pgPoolDefs)"

$vt = @()
foreach ($m in [regex]::Matches($text, "video_tracks='(\d+)'")) { $vt += $m.Groups[1].Value }
# The sequence the seeded card produces: one track at rest (the load pass seeded it), two after the single add.
# The old 1,1,2,2 was the pre-seeding shape, where the first click only filled the empty slot zero.
pg_check (($vt -join ',') -eq '1,2,2') "the model moved under the widget: video_tracks went 1, then 2 as the second slot was named (saw $($vt -join ','))"
pg_check ($text -match '2 video encoder objects for 2 video tracks on one connection') `
	'the session built one encoder object per slot the table named'
pg_check ($text -notmatch 'multitrack-video session') 'no provider session - the GoLive API is off on both cards'

pg_verdict 't51-track-table-ui'
exit $global:PGCODE


