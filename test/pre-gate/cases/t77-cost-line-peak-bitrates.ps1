# t77 - the cost a card states is the bandwidth the connection can take.
#
# The report this case exists for (2026-12-01): a card streaming a three-rendition provider ladder stated its
# upload as `8448 kbps` - the profile's one shared stream encoder (8000) plus the profile's audio mix (160)
# plus the service's VOD copy (288). That is the plan the connection does not run, and it is the same shape as
# the encoder clause the header line lost the same day: a number read as the plan, taken from the fallback.
# Two rules came out of the report:
#   - a variable-bitrate encode is counted at the ceiling it can peak at, not at its target: a VBR encode with
#     `max_bitrate` above its `bitrate` uploads up to the ceiling, and a budget built from averages is a
#     budget the wire outgrows (`EncoderUploadBitrateKbps`, whose key table names the plugin for each key);
#   - a card that streams a provider ladder costs the **sum of that ladder**, each rendition at its peak
#     (`MultitrackVideoLadderUploadCost`, built off the rendition `apply_ladder_override` produces - the row the
#     session creates the encoder from).
#
# What it pins down:
#   - the card's cost line, its section summary, the open card's ladder row total and the page's combined
#     upload are one arithmetic, so the numbers add up across the surfaces a user can compare (AGENTS 9.14);
#   - a card whose video slot references a VBR def states the def's ceiling, not its target;
#   - a card seeded from the profile's VBR encoder (the load pass gives every card a definition) states that
#     encoder's ceiling, not its target;
#   - a card with a fetched ladder states the ladder's renditions - a VBR rendition at its ceiling - and the
#     ladder's own audio tracks, and no longer the profile's shared number;
#   - the provider is this case's own listener, and the cards with nothing to ask are never clicked;
#   - the fetch applies nothing: the profile's encoder files are byte-identical, the dialog ends on Cancel,
#     OBS quits by itself and frees what it made (AGENTS 3b).
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the probe runs in-process, so it needs the rundir binary"
	pg_verdict 't77-cost-line-peak-bitrates'
	exit $global:PGCODE
}

# A provider port this case can bind; a port that answers to someone else is that person's, never a kill
# (AGENTS 9.10).
$port = 0
foreach ($cand in 41980..41999) {
	if (pg_port_free $cand) { $port = $cand; break }
}
pg_check ($port -ne 0) 'a provider port can be bound (41980-41999 were all served by someone else)'
if ($port -eq 0) { pg_verdict 't77-cost-line-peak-bitrates'; exit $global:PGCODE }

$profile = 'pregate-t77'
[void](pg_install_profile -Name $profile -Destinations 3)
$dir = Join-Path $PG.Profiles $profile

# Three cards, the three sources the cost line reads.
#   a - a hand-typed endpoint that carries a provider address: the card's fetch brings the ladder, and the
#       ladder's renditions become the card's cost. The provider answers in the success shape: flat rows, no
#       top-level status (AGENTS 3e). One of its rows is **also** in the pool as the card's staged definition
#       (`origin: provider:a`, `provider_row: 720p60`, no override mode), edited to a wider ceiling than the
#       provider sent: that definition is what the encoder of that rendition is built with, so its ceiling is
#       the row's cost - the report of 2026-12-01 is exactly this (the user set `max_bitrate 30000` on a
#       staged 1440p60 row while the card kept counting the provider's 9000). The fixture's arithmetic:
#         4500 CBR  ->  4500   (no ceiling to raise it)
#         3000 VBR sent with max_bitrate 6000, the card's staged definition says 12000  ->  12000 (the def wins)
#         1200 CBR  ->  1200
#       video 17700, audio 160 + 128 = 288, total 17988. The provider's own peak sum is 11988, its target sum
#       8788, and the profile's plain-connection number 8448; printing any of those is the regression named.
#   b - a def with its own video slot, running VBR with a ceiling above its target: 5000 target, 8000 ceiling.
#   c - nothing of its own: the profile's shared stream encoder, which the fixture writes as VBR 8000 with a
#       12000 ceiling.
$key = 'pregate-t77-key'
# The ladder card carries no key on purpose: the page-open pump refuses an empty-key ask, so the provider is
# dialed only by this case's Fetch click and the preview cannot stage the pool before the measured read
# (AGENTS 9.14). The non-ladder cards keep a key because nothing asks a provider through them.
[System.IO.File]::WriteAllText((Join-Path $dir 'service_a.json'),
	('{"type":"rtmp_custom","settings":{"server":"rtmp://cost.test/live","key":"",' +
	'"multitrack_video_configuration_url":"http://127.0.0.1:' + $port + '/ladder"}}'))
[System.IO.File]::WriteAllText((Join-Path $dir 'service_b.json'),
	('{"type":"rtmp_custom","settings":{"server":"rtmp://defs.test/live","key":"' + $key + '"}}'))
[System.IO.File]::WriteAllText((Join-Path $dir 'service_c.json'),
	('{"type":"rtmp_custom","settings":{"server":"rtmp://shared.test/live","key":"' + $key + '"}}'))

# The pool's array key is `defs` (EncoderPool::load), and a pool file that does not carry it makes the pool
# **unusable** - which is a refusal of every destination, not an empty pool.
[System.IO.File]::WriteAllText((Join-Path $dir 'encoders.json'), @'
{
  "version": 1,
  "defs": [
    { "id": "def-vbr", "label": "card b capped encode", "kind": "video", "type": "obs_x264",
      "origin": "user",
      "settings": { "rate_control": "VBR", "bitrate": 5000, "max_bitrate": 8000, "keyint_sec": 2 } },
    { "id": "def-mirror-720", "label": "the 720p60 row of card a, edited", "kind": "video", "type": "obs_x264",
      "origin": "provider:a", "provider_row": "720p60",
      "width": 1280, "height": 720, "framerate": { "numerator": 60, "denominator": 1 }, "canvas_index": 0,
      "settings": { "rate_control": "VBR", "bitrate": 3000, "max_bitrate": 12000, "keyint_sec": 2 } }
  ]
}
'@)
[System.IO.File]::WriteAllText((Join-Path $dir 'stream_encoder_b.json'),
	'{"version": 1, "video": ["def-vbr"], "audio": []}')

# Card a must OWN the endpoint whose file service_a.json describes. pg_install_profile marks every card
# FollowsProfileService=true, and serviceLookup() then resolves the card to the profile's service.json - so the
# multitrack_video_configuration_url written above is never read. The probe stated it plainly
# (own='(not owned: follows the profile's service)', address='(none)', doc='none', fetched='no'), and the cost
# line fell back to the profile's shared encoder: "video 12000 + audio 160 = 12160 kbps (video taken from the
# shared stream encoder)". The ladder was never fetched, so the peak arithmetic this case exists to pin was never
# asked to run - the same per-destination rule AGENTS 9.1 states, and the fix t47 and t85 needed for their cards.
$ini77 = Join-Path $dir 'basic.ini'
$lines77 = [System.IO.File]::ReadAllLines($ini77)
$inA = $false
for ($i = 0; $i -lt $lines77.Count; $i++) {
	if ($lines77[$i] -match '^\[(Stream-\w+)\]') { $inA = ($Matches[1] -eq 'Stream-a') }
	elseif ($inA -and $lines77[$i] -match '^FollowsProfileService=true') {
		$lines77[$i] = 'OwnService=true'
		break
	}
}
[System.IO.File]::WriteAllLines($ini77, $lines77)

# The profile's shared stream encoder, in the legacy location the model reads for a card that references
# nothing: the same VBR shape, so the card states 12000 and not its 8000 target.
[System.IO.File]::WriteAllText((Join-Path $dir 'streamEncoder.json'),
	'{"rate_control": "VBR", "bitrate": 8000, "max_bitrate": 12000, "keyint_sec": 2}')

$ladder = Join-Path $PG.Work 't77-ladder.json'
[System.IO.File]::WriteAllText($ladder, @'
{
  "audio_configurations": { "live": [
      { "channels": 2, "codec": "aac",  "settings": { "bitrate": 160 }, "track_id": 0 },
      { "channels": 2, "codec": "opus", "settings": { "bitrate": 128 }, "track_id": 1 } ], "vod": [] },
  "encoder_configurations": [
    { "type": "obs_x264", "width": 1600, "height": 900, "framerate": { "numerator": 60, "denominator": 1 },
      "canvas_index": 0, "settings": { "bitrate": 4500, "keyint_sec": 2, "rate_control": "CBR" } },
    { "type": "obs_x264", "width": 1280, "height": 720, "framerate": { "numerator": 60, "denominator": 1 },
      "canvas_index": 0, "settings": { "bitrate": 3000, "max_bitrate": 6000, "keyint_sec": 2, "rate_control": "VBR" } },
    { "type": "obs_x264", "width": 854, "height": 480, "framerate": { "numerator": 60, "denominator": 1 },
      "canvas_index": 0, "settings": { "bitrate": 1200, "keyint_sec": 2, "rate_control": "CBR" } }
  ],
  "ingest_endpoints": [ { "url_template": "rtmp://127.0.0.1:19999/live/{key}" } ],
  "meta": { "config_id": "pregate-t77-cfg", "required_encode_resource_estimate_percent": 30,
            "schema_version": "2025-01-25", "service": "IVS" }
}
'@)

$seen = Join-Path $PG.Work 't77-seen.txt'
Remove-Item $seen -Force -ErrorAction SilentlyContinue
$provLog = Join-Path $PG.Work 't77-provider.log'
$prov = Start-Process pwsh -ArgumentList '-NoProfile', '-File', 'test/pre-gate/lib/pregate-provider.ps1',
	'-Port', $port, '-Ladder', $ladder, '-Out', $seen -WindowStyle Hidden -PassThru `
	-RedirectStandardOutput $provLog -RedirectStandardError ($provLog + '.err')
$up = $false
foreach ($try in 1..30) {
	Start-Sleep -Milliseconds 400
	try {
		$r = Invoke-WebRequest -UseBasicParsing -Uri "http://127.0.0.1:$port/health" -TimeoutSec 2
		$b = if ($r.Content -is [byte[]]) { [System.Text.Encoding]::UTF8.GetString($r.Content) } else { [string]$r.Content }
		if ($r.StatusCode -eq 200 -and $b -eq 'ok') { $up = $true; break }
	} catch {}
}
pg_check $up "the provider is served on 127.0.0.1:$port (bound by this case, started by this case)"
if (-not $up) {
	foreach ($l in (Get-Content $provLog, ($provLog + '.err') -Tail 6 -ErrorAction SilentlyContinue)) {
		pg_say "  provider: $l"
	}
	Stop-Process -Id $prov.Id -Force -ErrorAction SilentlyContinue
	pg_verdict 't77-cost-line-peak-bitrates'
	exit $global:PGCODE
}

# A preview applies nothing (invariant 13): the encoder files are the guard, so the arithmetic a card prints
# cannot be paid for by rewriting the pool. The every-load pass of AGENTS 9.13 legitimately seeds a definition
# for a card that owns no video reference, so encoders.json is compared by the provider-owned facts rather than
# byte-for-byte: the fetch itself may only live in the staged dialog model.
$guard = @('streamEncoder.json', 'stream_encoder_b.json') |
	Where-Object { Test-Path (Join-Path $dir $_) }
$before = @{}
foreach ($f in $guard) { $before[$f] = (Get-FileHash (Join-Path $dir $f) -Algorithm SHA256).Hash }
$poolBefore = if (Test-Path (Join-Path $dir 'encoders.json')) {
	(Get-Content -Raw (Join-Path $dir 'encoders.json')) | ConvertFrom-Json
} else { $null }

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t77'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

# Every card opened, and card a read twice - the plain state, then the state after its fetch lands. Only a is
# clicked: a's provider is this case's own listener, and b and c carry no address to ask. `delay:7000` covers
# the fetch's round trip, and the `delay:300` puts the probe's own gap back before the grabs (the shape t45
# measured). The grab of the cost row is the geometry witness: the peak sentence must fit the card.
$steps = @(
	'page:output', 'tab:0',
	'click:destinationExpander#0', 'click:destinationExpander#1', 'click:destinationExpander#2', 'delay:1500',
	'label:destHeaderSummary_b:hdr_b', 'label:destBandwidthRow_b:row_b',
	'label:destHeaderSummary_c:hdr_c', 'label:destBandwidthRow_c:row_c',
	'label:destHeaderSummary_a:hdr_plain', 'label:destBandwidthRow_a:row_plain',
	'label:destinationsTotalBitrate:total_plain',
	'click:destMtvFetch_a', 'delay:1500',
	# A stored provider-row definition can differ from the new answer. Fetch asks which answer each row
	# should run; keep-mine is both the safe default and what this fixture expects. Answering it is not an
	# Apply: it accepts the default without adopting the provider's numbers, while leaving the modal open
	# would park every later step behind a hidden dialog.
	'dialog:accept', 'delay:6000', 'delay:300',
	'label:destHeaderSummary_a:hdr_ladder', 'label:destBandwidthRow_a:row_ladder',
	'label:destMtvNote_a:note_ladder', 'mtv:a', 'label:destinationsTotalBitrate:total_ladder',
	'delay:300',
	# The definitions pane's list, opened after the fetch: its rows print the same rate the card costs, and
	# that is the sentence the user asked for on a track row (round 116).
	'click:encoderDefsToggle', 'delay:500',
	# list:<name> is the dump; list:<name>:<item> TICKS a checkable item (test/ui-probe/README.md), so the
	# capture tag this step used to carry was parsed as an item name - a MISS that silenced the dump the three
	# label assertions below read, and a checkbox mutation had a def carried that name. The rows are labelled
	# by their def (label + rate control + bitrates), which is what those assertions match.
	'list:encoderDefsList',
	'geom:row_ladder', 'grab:row_ladder',
	'win:dialog', 'close'
) -join ','
$stepCount = $steps.Split(',').Count


$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$env:OBS_PREGATE_UIPROBE = $shots
$env:OBS_PREGATE_UISTEPS = $steps
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'settings@3,quit@75'
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$exited = pg_wait_self_exit $proc 130
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2
Stop-Process -Id $prov.Id -Force -ErrorAction SilentlyContinue   # the handle this case launched (AGENTS 9.10)

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name 't77-cost-peak'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't77-cost-line-peak-bitrates'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)
$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

pg_check ($text -match 'pregate-ui armed') 'the UI probe armed (OBS_PREGATE_UIPROBE reached the dialog)'
pg_check ($text -match "pregate-ui step: $stepCount/$stepCount") "the step script ran through its last step ($stepCount)"
$misses = @([regex]::Matches($text, '(?m)^.*pregate-ui MISS: .*$'))
foreach ($m in $misses) { pg_say "  note  probe MISS: $($m.Value.Trim())" }
pg_check ($misses.Count -eq 0) "every probe step found its widget ($($misses.Count) MISS)"

# The probe prints a widget's answer quoted with ' (AGENTS 8 rule 9), so the cost's trailing mark - "the
# provider's ladder, ..." - truncates the printed value at its apostrophe. Every assertion below therefore
# reads the **numbers**, which sit ahead of the mark, and no assertion asks for a word of the mark. The mark is
# a thing the eye judges at the window; the arithmetic is the thing a case can score.
$answersOf = {
	param([string]$widget)
	@([regex]::Matches($text, "(?m)^.*pregate-ui label: '$widget' .*$"))
}
# The last answer is the state after the last step that read the widget.
$textOf = {
	param([string]$widget)
	$all = & $answersOf $widget
	if ($all.Count) { $all[$all.Count - 1].Value } else { '' }
}
# The row prints `video V + audio A = T kbps (mark)`; a shape the reader does not recognise answers -1, so a
# broken reader shows up in the message and not as a green (AGENTS 8 rule 9).
$partsOf = {
	param([string]$line)
	$m = [regex]::Match($line, "video (\d+) \+ audio (\d+) = (\d+) kbps")
	if (-not $m.Success) { return @(-1, -1, -1) }
	@([int]$m.Groups[1].Value, [int]$m.Groups[2].Value, [int]$m.Groups[3].Value)
}


# (a) The def with a ceiling: the card states the rate the encoder can reach, not the rate it aims at.
$rowBLine = & $textOf 'destBandwidthRow_b'
$rowB = & $partsOf $rowBLine
$hdrB = & $textOf 'destHeaderSummary_b'
$totalB = $rowB[2]
pg_check ($rowB[0] -eq 8000) "a VBR def costs its 8000 ceiling, not its 5000 target ($($rowBLine.Trim()))"
pg_check ($rowB[2] -eq ($rowB[0] + $rowB[1])) "card b's row adds up: video $($rowB[0]) + audio $($rowB[1]) = $($rowB[2])"
pg_check ($hdrB -match "(?<!\d)$totalB kbps") "card b's header states its own row total ($($hdrB.Trim()))"
pg_check ($hdrB -notmatch '(?<!\d)5000(?!\d)') "and no card prints the target a capped encode does not cost ($($hdrB.Trim()))"

# (b) The seeded definition: the same rule one source down - the profile's VBR encoder is counted at its ceiling.
$rowCLine = & $textOf 'destBandwidthRow_c'
$rowC = & $partsOf $rowCLine
$hdrC = & $textOf 'destHeaderSummary_c'
$totalC = $rowC[2]
pg_check ($rowC[0] -eq 12000) "the shared VBR encoder costs its 12000 ceiling, not its 8000 target ($($rowCLine.Trim()))"
pg_check ($hdrC -match "(?<!\d)$totalC kbps") "card c's header states its own row total ($($hdrC.Trim()))"

# (c) The ladder: the card's plain state is the profile's number (the shape the report saw), and once the
# provider has answered, the ladder is the cost - each rendition at its peak, the audio of the document.
$rowAPlain = & $partsOf (& $textOf 'destBandwidthRow_a')
pg_say "  note  card a with no ladder in hand: video=$($rowAPlain[0]) audio=$($rowAPlain[1])"

$plainAnswers = (& $answersOf 'destBandwidthRow_a').Count
pg_check ($plainAnswers -ge 2) "card a's row was read twice, plain and ladder ($($plainAnswers))"
$rowL = & $partsOf (& $textOf 'destBandwidthRow_a')
$hdrL = & $textOf 'destHeaderSummary_a'
pg_check ($rowL[0] -eq 17700) ('the ladder costs its renditions at their peaks, and the 720p60 row at the ' +
	"ceiling of the card's staged definition: 4500 + 12000 + 1200 (video=$($rowL[0]), expected 17700)")
pg_check ($rowL[1] -eq 288) "and the ladder's own audio tracks, 160 + 128 (audio=$($rowL[1]))"
pg_check ($rowL[2] -eq 17988) ("the row's total is the peak sum of what the encodes can reach - not the " +
	"provider's own peak sum 11988, its target sum 8788, or the plain-connection 8448 (total=$($rowL[2]))")
pg_check ($hdrL -match '(?<!\d)17988 kbps') "the header states that one cost ($($hdrL.Trim()))"
pg_check ($hdrL -notmatch '(?<!\d)8448(?!\d)') "and the profile's plain-connection number is off the line ($($hdrL.Trim()))"
pg_check ($hdrL -notmatch '(?<!\d)11988(?!\d)') "the provider's own ceiling sum is off the line too: the row's definition outranks it ($($hdrL.Trim()))"
pg_check ($hdrL -match '3 tracks') "the ladder segment is the track count ($($hdrL.Trim()))"
# Count the cost inside the widget's OWN value. The probe prints every answer twice on the line
# (text='…' full='…'), so counting on the raw line doubled it - a reader bug, not a second cost on the header
# (AGENTS 8 rule 9: a broken reader shows up in the message, and the message said "2 in …").
$hdrText = [regex]::Match($hdrL, "text='([^']*)'").Groups[1].Value
$kbpsCount = [regex]::Matches($hdrText, 'kbps').Count
pg_check ($kbpsCount -eq 1) "the cost appears on the header exactly once ($kbpsCount in $($hdrText))"
$note = & $textOf 'destMtvNote_a'
# Name the number the note calls the total. The note reads
#   1600x900@60 4500k + 1280x720@60 3000k + 854x480@60 1200k - audio aac/2ch+opus/2ch = 288 kbps - total 17988 kbps …
# and the first "N kbps" on that line is the AUDIO sum, so an unanchored match compared the audio against the
# row's video+audio total and reported a mismatch while both numbers were right.
$noteTotal = [regex]::Match($note, 'total (\d+) kbps')
pg_check ($noteTotal.Success -and [int]$noteTotal.Groups[1].Value -eq $rowL[2]) `
	("the open card's ladder row totals what the header costs (note=" +
	$(if ($noteTotal.Success) { $noteTotal.Groups[1].Value } else { 'no number' }) + " row=" + $rowL[2] + ")")

# The source of the row's numbers, on the channel that answers it (AGENTS 8 rule 8: read the widget's own
# channel): the probe's `mtv:` verb lists the staged rows with the front of each def id and its state -
# `+` created now, `=` the provider's own bytes, `~` a def whose settings differ from the provider's row.
# The fixture's 720p60 def is edited (`def-mirror-720`, VBR with a 12000 ceiling over the provider's 6000),
# so its row must answer `~`: the definition outranks the provider, and its ceiling is the cost above.
$mtv = @([regex]::Matches($text, "(?m)^.*pregate-ui mtv: .*$"))
$rendA = @($mtv | ForEach-Object { [regex]::Match($_.Value, "renditions='([^']*)'").Groups[1].Value })
$lastRend = if ($rendA.Count) { $rendA[$rendA.Count - 1] } else { '' }
pg_say "  note  card a's staged renditions: '$lastRend'"
pg_check ($lastRend -match '720p60/def-mirr~') `
	("the 720p60 row answers as the card's own definition, not the provider's bytes ($lastRend)")
pg_check ($lastRend -match '900p60/[0-9a-f]{8}\+' -and $lastRend -match '480p60/[0-9a-f]{8}\+') `
	("the two rows no definition covers are staged fresh, each at the provider's rate ($lastRend)")

# (c2) The same arithmetic in words. The definitions pane's list is the surface that names one encode, and the
# user's request of 2026-12-01 is about its text: "Instead of VBR 9 Mb/s I want VBR 9/30 Mb/s". A row that
# printed the target while the card's cost line counted the ceiling stated two numbers for one encode in the
# same dialog, so the pair is printed by the one composer every surface uses
# (`EncoderRateControlPhraseFor`), and a control that ignores its ceiling key keeps a single number - the pair
# is the rate the encode can reach, not decoration.
$defDumps = @([regex]::Matches($text, "(?m)^.*pregate-ui list: 'encoderDefsList' .*$"))
$defDump = if ($defDumps.Count) { $defDumps[$defDumps.Count - 1].Value } else { '' }
pg_say "  note  the definitions list dumped $($defDumps.Count) time(s), $($defDump.Length) char(s)"
pg_check ($defDump -match 'VBR 3/12 Mb/s') `
	("the ladder row the card edited prints its target and its ceiling: expected 'VBR 3/12 Mb/s'")
pg_check ($defDump -match 'VBR 5/8 Mb/s') `
	"so does the card's own definition with a ceiling: expected 'VBR 5/8 Mb/s'"
pg_check ($defDump -match 'CBR 4\.5 Mb/s') `
	"and a CBR rendition prints the one rate it uploads at: expected 'CBR 4.5 Mb/s'"
pg_check ($defDump -notmatch 'CBR [0-9.]+/') `
	"no pair is printed for a control that ignores its ceiling key"

# (d) The page's combined upload is the cards' own numbers added up - the surface a user checks against, and
# the one that a model-only sum left behind (AGENTS 9.14).
$totalAnswers = & $answersOf 'destinationsTotalBitrate'
pg_check ($totalAnswers.Count -ge 2) "the page total was read twice ($($totalAnswers.Count))"
$lastTotal = [regex]::Match($totalAnswers[$totalAnswers.Count - 1].Value, '(\d+) kbps')
$expected = $rowL[2] + $rowB[2] + $rowC[2]
pg_check ($lastTotal.Success -and [int]$lastTotal.Groups[1].Value -eq $expected) `
	"the page's combined upload equals its three cards ($($lastTotal.Groups[1].Value) against $expected)"

# Nothing was applied and nothing streamed. The two codec files may not move at all; encoders.json may gain
# only the AGENTS 9.13 load seed, and even that must not rewrite the fixture's own provider row.
foreach ($f in $guard) {
	$after = (Get-FileHash (Join-Path $dir $f) -Algorithm SHA256).Hash
	pg_check ($after -eq $before[$f]) "the preview left $f byte-identical"
}
$poolAfter = if (Test-Path (Join-Path $dir 'encoders.json')) {
	(Get-Content -Raw (Join-Path $dir 'encoders.json')) | ConvertFrom-Json
} else { $null }
$providerIdsOf = {
	param($pool)
	if (-not $pool -or -not $pool.defs) { return @() }
	@($pool.defs | Where-Object { $_.origin -like 'provider:*' } | ForEach-Object { $_.id })
}
$providerBefore = & $providerIdsOf $poolBefore
$providerAfter = & $providerIdsOf $poolAfter
$providerDrift = @(Compare-Object $providerBefore $providerAfter)
pg_check ($providerDrift.Count -eq 0) `
	("the preview wrote no new provider definition to encoders.json (before: $($providerBefore -join ',') after: $($providerAfter -join ','))")
foreach ($id in @('def-vbr', 'def-mirror-720')) {
	$one = @($poolAfter.defs | Where-Object { $_.id -eq $id })
	$orig = @($poolBefore.defs | Where-Object { $_.id -eq $id })
	pg_check ($one.Count -eq 1 -and $orig.Count -eq 1) "the preview kept $id in the pool file"
	if ($one.Count -eq 1 -and $orig.Count -eq 1) {
		pg_check ($one[0].settings.max_bitrate -eq $orig[0].settings.max_bitrate) `
			"$id still carries its stored ceiling ($($one[0].settings.max_bitrate), not the fetched rows)"
		pg_check ($one[0].origin -eq $orig[0].origin) "$id still carries its stored origin"
	}
}
pg_check ($text -notmatch 'were remaining') 'OBS freed every object it made (AGENTS 3b)'
pg_check ($text -notmatch 'Streaming Start') 'the case streamed nothing'

pg_verdict 't77-cost-line-peak-bitrates'
exit $global:PGCODE

