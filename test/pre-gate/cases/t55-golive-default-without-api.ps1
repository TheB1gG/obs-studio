# t55 - the "Enable GoLive API" tick starts off for every destination we have no GoLive API for.
#
# What it pins down:
#   - the tick's default is the endpoint's own answer (StreamingDestinations::multitrackTickState): on where a
#     ladder exists to ask for - the address the service ships, one written on the card, a developer-mode ladder
#     file - and off where there is nothing to request. A hand-typed endpoint and a provider that ships no
#     address no longer open with a switch that can only refuse (AGENTS 9.2: the widget is the source of truth
#     for what the UI offers, and it has to say what is true);
#   - an explicit [Stream-<id>] EnableMultitrackVideo outranks the rule in both directions, so a choice the user
#     made keeps winning;
#   - **the stream does not move**: the arming read (multitrackEnabled, absent = on) is printed beside the tick
#     on the same probe line, and for the no-API card it stays 'yes' while the widget shows 'no' - the pair is
#     the whole point, and a case that scored one of the two could not tell a truthful default from a behaviour
#     change (the probe's api_known=/tick=/golive= triple);
#   - the tick is the way in: pressing it on a card with nothing known reveals the provider group (the fetch row
#     and the address row), so "off" is not a dead end - it is the state before the user hands the destination
#     an address;
#   - a default writes nothing: the dialog ends on Cancel and the profile carries exactly the fixture's one
#     explicit key, so opening Settings does not turn a display rule into stored state (AGENTS 9.1/9.5 - the
#     profile is the interface);
#   - OBS quits by itself and frees every object it made (AGENTS 3b).
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the probe runs in-process, so it needs the rundir binary"
	pg_verdict 't55-golive-default-without-api'
	exit $global:PGCODE
}

$profile = 'pregate-t55-golive'
[void](pg_install_profile -Name $profile -Destinations 4)
[void](pg_install_collection -Name $profile)
$dir = Join-Path $PG.Profiles $profile

# Card a follows the profile's service, and that service ships a ladder address - the shape of a provider we
# know (services.json for Twitch/IVS, rtmp-common.c copying the field into the service it creates). Its card
# has something to ask, so the tick opens on. The port is never dialed by this case: no fetch is clicked.
[System.IO.File]::WriteAllText((Join-Path $dir 'service.json'),
	'{"type":"rtmp_custom","settings":{"server":"rtmp://ladder.test/live","key":"pregate-t55-a",' +
	'"multitrack_video_configuration_url":"http://127.0.0.1:41941/ladder"}}')

# Card b owns an endpoint typed by hand: server and key, no address anywhere. Nothing is known, so the tick
# opens off.
[System.IO.File]::WriteAllText((Join-Path $dir 'service_b.json'),
	'{"type":"rtmp_custom","settings":{"server":"rtmp://ladder.test/live","key":"pregate-t55-b"}}')

# Card c owns an endpoint with no address **and** carries a developer-mode ladder file: the session reads that
# ladder without asking anyone, so this destination has a ladder and the tick stays on. This is the shape of
# t43's fixture, which the new default must not switch off.
$ladder = Join-Path $PG.Work 't55-ladder-file.json'
[System.IO.File]::WriteAllText($ladder, @'
{
  "encoder_configurations": [
    { "type": "obs_x264", "width": 1280, "height": 720, "framerate": { "numerator": 60, "denominator": 1 },
      "canvas_index": 0, "settings": { "bitrate": 3000 } }
  ],
  "audio_configurations": { "live": [ { "channels": 2, "codec": "aac", "settings": { "bitrate": 160 }, "track_id": 0 } ], "vod": [] },
  "meta": { "schema_version": "2025-01-25", "service": "IVS" }
}
'@)
[System.IO.File]::WriteAllText((Join-Path $dir 'service_c.json'),
	'{"type":"rtmp_custom","settings":{"server":"rtmp://ladder.test/live","key":"pregate-t55-c"}}')

# Card d has nothing known **and** the explicit key: a user's choice, which outranks the rule. It owns a real
# endpoint (a card with OwnService=true and no service file resolves no service at all, and its key row - the
# row the tick sits on - is then hidden, which is not the state this assertion is about).
[System.IO.File]::WriteAllText((Join-Path $dir 'service_d.json'),
	'{"type":"rtmp_custom","settings":{"server":"rtmp://ladder.test/live","key":"pregate-t55-d"}}')
$ini = Join-Path $dir 'basic.ini'
$cur = [System.IO.File]::ReadAllText($ini)
$cAnchor = "[Stream-c]`nName=Third`nEnabled=true`nOwnService=true"
$dAnchor = "[Stream-d]`nName=Fourth`nEnabled=true`nOwnService=true"
pg_check $cur.Contains($cAnchor) 'the installed profile carries destination c'
pg_check $cur.Contains($dAnchor) 'and destination d'
$armed = $cur.Replace($cAnchor, ($cAnchor + "`nMultitrackVideoConfigFile=" + $ladder.Replace([char]92, '/')))
$armed = $armed.Replace($dAnchor, ($dAnchor + "`nEnableMultitrackVideo=true"))
[System.IO.File]::WriteAllText($ini, $armed)

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t55'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

# One card per block: the model line (mtv:) and the widget (label: reads checked= and the tooltip, pressing
# nothing). b's block keeps its presses contiguous, because the expander toggles - opening it again closes it.
$steps = @(
	'page:output', 'tab:0',
	'click:destinationExpander#0', 'delay:400',
	'mtv:a', 'label:destGoLiveEnable_a',
	# Round 120: an opened card reveals Service and Tracks only, and these two rows sit in the provider
	# submenu *inside* Service. The section's chevron is therefore part of the reaching, not of the
	# answer: without it every row below would read HIDDEN because of the collapse, and the case's point -
	# that a known provider keeps the group and an unknown one takes it away - would go unmeasured.
	'click:destGoLiveToggle_a', 'delay:400',
	'find:destMtvFetchRow_a:api-known', 'find:destMtvConfigUrlRow_a:api-known',
	'click:destinationExpander#1', 'delay:400',
	'mtv:b', 'label:destGoLiveEnable_b',
	'click:destGoLiveToggle_b', 'delay:400',
	'find:destMtvFetchRow_b:no-api', 'find:destMtvConfigUrlRow_b:no-api',
	'check:destGoLiveEnable_b:1', 'delay:400',
	'mtv:b', 'label:destGoLiveEnable_b', 'find:destMtvFetchRow_b:pressed-on',
	'check:destGoLiveEnable_b:0', 'delay:400',
	'mtv:b', 'find:destMtvFetchRow_b:pressed-off',
	'click:destinationExpander#2', 'delay:400',
	'mtv:c', 'label:destGoLiveEnable_c',
	'click:destinationExpander#3', 'delay:400',
	'mtv:d', 'label:destGoLiveEnable_d',
	'grab:no-api', 'close'
) -join ','
$stepCount = ($steps -split ',').Count

# The load pass now seeds a definition for every card (AGENTS 9.13: migrateSharedCardsToOwnDefs runs on every
# load and is idempotent by the reference file it writes), so stream_encoder_<id>.json exists BEFORE the dialog
# ever opens. The check at the foot of this case used to be "no such file appeared", which the seeding made
# unfalsifiable - the file is there whether or not Cancel wrote anything, so the assertion had quietly stopped
# measuring the thing it exists to guarantee: that a display default never becomes stored encoder state
# (AGENTS 9.1 / 9.5, the profile is the interface between runs). Measure it as a delta instead: one control
# launch that never opens Settings establishes exactly what loading alone writes, and the dialog run below has
# to leave those same bytes untouched.
function pg_encoder_state([string]$directory)
{
	$state = [ordered]@{}
	foreach ($f in @(Get-ChildItem $directory -File -EA SilentlyContinue |
			Where-Object { $_.Name -match '^(stream_encoder_.*|recording_encoder|encoders)\.json$' } |
			Sort-Object Name)) {
		$state[$f.Name] = (Get-FileHash -LiteralPath $f.FullName -Algorithm SHA256).Hash
	}
	return $state
}

$ctl = pg_start_obs -Profile $profile -Collection $profile -Actions 'quit@25'
if (-not (pg_wait_self_exit $ctl 90)) { try { $ctl.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2
$baseline = pg_encoder_state $dir
$baseText = ($baseline.Keys | ForEach-Object { "$_=$($baseline[$_].Substring(0, 8))" }) -join ', '
pg_say "  note  control launch (no dialog) left $($baseline.Count) encoder-state file(s): $baseText"

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$env:OBS_PREGATE_UIPROBE = $shots
$env:OBS_PREGATE_UISTEPS = $steps
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'settings@3,quit@55'
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$exited = pg_wait_self_exit $proc 110
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2

$log = pg_newest_log $logsBefore
pg_save_log -Log $log -Name 't55-golive'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't55-golive-default-without-api'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)
pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

pg_check ($text -match 'pregate-ui armed') 'the UI probe armed (OBS_PREGATE_UIPROBE reached the dialog)'
$lastStep = 0
foreach ($m in [regex]::Matches($text, 'pregate-ui step: (\d+)/')) { $lastStep = [Math]::Max($lastStep, [int]$m.Groups[1].Value) }
pg_check ($lastStep -ge ($stepCount - 2)) "the chain ran to the end of the script (step $lastStep of $stepCount)"
$misses = @([regex]::Matches($text, '(?m)^.*pregate-ui MISS: .*$'))
foreach ($m in $misses) { pg_say "  note  probe MISS: $($m.Value.Trim())" }
pg_check ($misses.Count -eq 0) "every step found its widget ($($misses.Count) MISS)"

# The model lines, in the order the script asked for them: a (known), b three times (default, pressed on,
# pressed off), c (ladder file), d (explicit key).
function pg_mtv_lines([string]$id) {
	return @([regex]::Matches($text, "(?m)^.*pregate-ui mtv: '$id' .*$") | ForEach-Object { $_.Value.Trim() })
}
function pg_field([string]$line, [string]$name) {
	return [regex]::Match($line, "$name='([^']*)'").Groups[1].Value
}
$ma = @(pg_mtv_lines 'a')
$mb = @(pg_mtv_lines 'b')
$mc = @(pg_mtv_lines 'c')
$md = @(pg_mtv_lines 'd')
pg_check ($ma.Count -eq 1) "card a's model line was printed ($($ma.Count))"
pg_check ($mb.Count -eq 3) "card b's model line was printed three times ($($mb.Count))"
pg_check ($mc.Count -eq 1) "card c's model line was printed ($($mc.Count))"
pg_check ($md.Count -eq 1) "card d's model line was printed ($($md.Count))"
if ($ma.Count -lt 1 -or $mb.Count -lt 3 -or $mc.Count -lt 1 -or $md.Count -lt 1) {
	pg_verdict 't55-golive-default-without-api'
	exit $global:PGCODE
}

# The triple, read off the model: the fact, the widget's answer, the arming read.
pg_check ((pg_field $ma[0] 'api_known') -eq 'yes') "a provider that ships an address is known ('$(pg_field $ma[0] api_known)')"
pg_check ((pg_field $ma[0] 'tick') -eq 'yes') "and its card opens with the switch on ('$(pg_field $ma[0] tick)')"
pg_check ((pg_field $mb[0] 'api_known') -eq 'no') "a hand-typed endpoint is not known ('$(pg_field $mb[0] api_known)')"
pg_check ((pg_field $mb[0] 'tick') -eq 'no') "so its card opens with the switch off ('$(pg_field $mb[0] tick)')"
pg_check ((pg_field $mc[0] 'api_known') -eq 'yes') "a developer-mode ladder file is a ladder ('$(pg_field $mc[0] api_known)')"
pg_check ((pg_field $mc[0] 'tick') -eq 'yes') "so that card keeps the switch on ('$(pg_field $mc[0] tick)')"
pg_check ((pg_field $md[0] 'api_known') -eq 'no') "an explicit key does not make an endpoint known ('$(pg_field $md[0] api_known)')"
pg_check ((pg_field $md[0] 'tick') -eq 'yes') "and the stored choice outranks the rule ('$(pg_field $md[0] tick)')"

# The half that makes this a display rule and not a behaviour change: the arming read keeps "absent means on",
# so the destination that streams plainly is the destination that had no ladder before the tick moved.
pg_check ((pg_field $mb[0] 'golive') -eq 'yes') `
	"the arming read of the no-API card is unchanged ('$(pg_field $mb[0] golive)'): the tick moved, the stream did not"
pg_say "  note  card b: api_known='no' tick='no' golive='$(pg_field $mb[0] golive)' - the pair this case exists to pin"

# The widget as the user sees it: checked=, the tooltip that says why, and the visibility of the tick itself.
function pg_label_records([string]$name) {
	return @([regex]::Matches($text, "(?s)pregate-ui label: '$name' text='.*?visible='(?:yes|no)'") |
		ForEach-Object { $_.Value })
}
$la = @(pg_label_records 'destGoLiveEnable_a')
$lb = @(pg_label_records 'destGoLiveEnable_b')
$lc = @(pg_label_records 'destGoLiveEnable_c')
$ld = @(pg_label_records 'destGoLiveEnable_d')
pg_check ($la.Count -ge 1 -and $la[0] -match "checked='yes'") "card a's checkbox shows the switch on ('$($la[0])')"
pg_check ($lb.Count -ge 2) "card b's checkbox was read in both states ($($lb.Count) reads)"
if ($lb.Count -ge 2) {
	pg_check ($lb[0] -match "checked='no'") "card b's checkbox shows the switch off ('$($lb[0])')"
	pg_check ($lb[0] -match 'no GoLive API to ask') "and its tooltip names the reason, in the card's own words"
	pg_check ($lb[1] -match "checked='yes'") "pressing the tick on b puts it on ('$($lb[1])')"
}
pg_check ($lc.Count -ge 1 -and $lc[0] -match "checked='yes'") "card c's checkbox shows the switch on ('$($lc[0])')"
pg_check ($ld.Count -ge 1 -and $ld[0] -match "checked='yes'") "card d's checkbox shows the switch on ('$($ld[0])')"
$hidden = @()
foreach ($l in @($la, $lb, $lc, $ld)) {
	if ($l.Count -and $l[0] -notmatch "visible='yes'") { $hidden += $l[0] }
}
pg_check ($hidden.Count -eq 0) "the tick sits on every open card, not behind a collapsed section ($($hidden.Count))"

# The provider group behind the tick: kept for a known provider, hidden for an unknown one, revealed by the
# press and taken away again - the geometry dump per tag, the way t42 reads it.
$byTag = @{}
foreach ($m in [regex]::Matches($text, '(?m)^.*pregate-ui GEOM (\S+) \| (.*)$')) {
	$tag = $m.Groups[1].Value
	if (-not $byTag.ContainsKey($tag)) { $byTag[$tag] = [System.Collections.Generic.List[string]]::new() }
	$byTag[$tag].Add($m.Groups[2].Value)
}
function pg_row_line([string]$tag, [string]$name) {
	if (-not $byTag.ContainsKey($tag)) { return '' }
	$lines = @($byTag[$tag] | Where-Object { $_ -match $name })
	if ($lines.Count) { return $lines[0] }
	return ''
}
$fetchKnownA = pg_row_line 'api-known' 'destMtvFetchRow_a'
pg_check ($fetchKnownA -ne '' -and $fetchKnownA -notmatch 'HIDDEN') "a known provider keeps the fetch row ('$fetchKnownA')"
$fetchNoApi = pg_row_line 'no-api' 'destMtvFetchRow_b'
pg_check ($fetchNoApi -match 'HIDDEN') "an unknown provider hides the row that could only refuse ('$fetchNoApi')"
$urlNoApi = pg_row_line 'no-api' 'destMtvConfigUrlRow_b'
pg_check ($urlNoApi -match 'HIDDEN') "and the address row with it ('$urlNoApi')"
$fetchOn = pg_row_line 'pressed-on' 'destMtvFetchRow_b'
pg_check ($fetchOn -ne '' -and $fetchOn -notmatch 'HIDDEN') "the tick is the way in: pressing it reveals the group ('$fetchOn')"
$fetchOff = pg_row_line 'pressed-off' 'destMtvFetchRow_b'
pg_check ($fetchOff -match 'HIDDEN') "and pressing it back takes the group away ('$fetchOff')"
$mtvOn = pg_field $mb[1] 'tick'
$mtvOff = pg_field $mb[2] 'tick'
pg_check ($mtvOn -eq 'yes' -and $mtvOff -eq 'no') "the model moved under the presses (tick '$mtvOn' then '$mtvOff')"

# Nothing was written: the dialog ended on Cancel, and a display default is not stored state. The fixture's one
# explicit key (card d) is the only EnableMultitrackVideo line the profile carries - a page that persisted its
# own defaults would show up here as four.
$kept = [System.IO.File]::ReadAllText($ini)
$keys = @([regex]::Matches($kept, '(?m)^EnableMultitrackVideo=.*$'))
pg_check ($keys.Count -eq 1) "the profile carries the fixture's one explicit key, not one per card ($($keys.Count))"
pg_check ($kept -match 'EnableMultitrackVideo=true') 'and it is the choice card d was given'
# Cancel must have written nothing: the same set of encoder-state files, each carrying the bytes the control
# launch left behind. A page that persisted its own tick default shows up here as a new file, a changed hash,
# or a removed one - none of which the old "no file appeared" check could see once loading started seeding.
$after = pg_encoder_state $dir
$delta = @()
foreach ($k in $after.Keys) {
	if (-not $baseline.Contains($k)) { $delta += "$k (new)" }
	elseif ($baseline[$k] -ne $after[$k]) { $delta += "$k (changed)" }
}
foreach ($k in $baseline.Keys) { if (-not $after.Contains($k)) { $delta += "$k (removed)" } }
$afterText = ($after.Keys | ForEach-Object { "$_=$($after[$_].Substring(0, 8))" }) -join ', '
pg_say "  note  after the dialog and Cancel: $afterText"
pg_check ($delta.Count -eq 0) `
	"Cancel wrote no encoder state beyond what loading writes ($($delta -join ', '))"
foreach ($f in @('service.json', 'service_b.json', 'service_c.json', 'service_d.json')) {
	$p = Join-Path $dir $f
	if (Test-Path $p) {
		$body = [System.IO.File]::ReadAllText($p)
		pg_check ($body -notmatch 'EnableMultitrackVideo') "the profile key stays out of the service file $f (AGENTS 9.1)"
	}
}

pg_verdict 't55-golive-default-without-api'
exit $global:PGCODE


