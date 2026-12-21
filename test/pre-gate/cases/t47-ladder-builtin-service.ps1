# t47 - the address a card asks is one read, and it includes the address a built-in service ships.
#
# The report this case exists for: a destination pointed at Twitch - the provider that ships a ladder address in
# services.json - was refused its fetch: the button was disabled and said "This destination carries no provider
# address to ask", and the prepare path listed no multitrack session for the destination. The card's address
# field showed the shipped URL as its placeholder, so the page knew the value and the read that gates the button
# did not.
#
# What it pins down:
#   - one read answers both questions (which address, and whether there is one): StreamingDestinations::
#     multitrackLadderAddress - the destination's own value first (a staged edit counts), else the address the
#     service ships, which is the object rtmp-common.c fills from services.json and the one
#     MultitrackVideoAutoConfigURL() dials at stream start. Two reads of the address describe two machines
#     (AGENTS 9.1), and a card that disables itself on an incomplete read is a feature the user cannot reach
#     (AGENTS 9.2);
#   - the card names the endpoint it will contact: the fetch button's tooltip carries the address (scored off
#     full='..'), and the address field's placeholder carries the same value for a destination that set none;
#   - a destination with no address at all stays refused, in words, and its button stays disabled - the fix does
#     not make a card offer a fetch it cannot perform;
#   - the card's own address still wins, and is the endpoint asked: the local provider receives exactly one
#     request with this destination's key in the body and nothing in the URL (AGENTS 9.3);
#   - the built-in card is **never clicked**: its shipped address is a real provider, and a gate must not dial a
#     third party. The state question is answered by the probe's state channels, not by pressing (AGENTS 8);
#   - nothing is applied and nothing streams: the encoder files are byte-identical, the dialog ends on Cancel,
#     OBS quits by itself and frees what it made (AGENTS 3b).
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the probe runs in-process, so it needs the rundir binary"
	pg_verdict 't47-ladder-builtin-service'
	exit $global:PGCODE
}

# A provider port this case can bind; a port that answers to someone else is that person's, never a kill
# (AGENTS 9.10).
$port = 0
foreach ($cand in 41960..41979) {
	if (pg_port_free $cand) { $port = $cand; break }
}
pg_check ($port -ne 0) 'a provider port can be bound (41960-41979 were all served by someone else)'
if ($port -eq 0) { pg_verdict 't47-ladder-builtin-service'; exit $global:PGCODE }

$profile = 'pregate-t47'
[void](pg_install_profile -Name $profile -Destinations 3)
$dir = Join-Path $PG.Profiles $profile

# Three destinations, three shapes of "where is the address".
#   a - the profile's service is a built-in one: type `rtmp_common` with a `service` name ("Twitch"), which is
#       the shape OBS writes for a service picked from the list (the `rtmp_custom` type is the hand-typed
#       advanced form and carries no provider metadata at all - a first draft of this fixture used it and the
#       probe's mtv: verb named the empty settings address, which is what told the two types apart).
#       rtmp-common.c's copy_info_to_settings() copies services.json's multitrack_video_configuration_url into
#       the settings of the service it creates, so nothing is written on the card and the address is there.
#   b - a hand-typed endpoint with no address: the destination that genuinely has no provider to ask.
#   c - a hand-typed endpoint with the case's own address: the destination whose fetch is proven on the wire.
$keyTwitch = 'pregate-t47-key-twitch'
$keyCustom = 'pregate-t47-key-custom'
[System.IO.File]::WriteAllText((Join-Path $dir 'service.json'),
	('{"type":"rtmp_common","settings":{"service":"Twitch","server":"auto","key":"' + $keyTwitch + '"}}'))
[System.IO.File]::WriteAllText((Join-Path $dir 'service_b.json'),
	('{"type":"rtmp_custom","settings":{"server":"rtmp://noaddr.test/live","key":"' + $keyCustom + '"}}'))
[System.IO.File]::WriteAllText((Join-Path $dir 'service_c.json'),
	('{"type":"rtmp_custom","settings":{"server":"rtmp://ladder.test/live","key":"' + $keyCustom +
	'","multitrack_video_configuration_url":"http://127.0.0.1:' + $port + '/ladder"}}'))

# The provider's answer, in the success shape: flat rows, no top-level status (a status object is the
# provider's rejection shape - AGENTS 3e).
$ladder = Join-Path $PG.Work 't47-ladder.json'
[System.IO.File]::WriteAllText($ladder, @'
{
  "audio_configurations": { "live": [ { "channels": 2, "codec": "aac", "settings": { "bitrate": 160 }, "track_id": 0 } ], "vod": [] },
  "encoder_configurations": [
    { "type": "obs_x264", "width": 1600, "height": 900, "framerate": { "numerator": 30, "denominator": 1 },
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": 4500, "keyint_sec": 2, "rate_control": "CBR" } }
  ],
  "ingest_endpoints": [ { "url_template": "rtmp://127.0.0.1:19999/live/{key}" } ],
  "meta": { "config_id": "pregate-t47-cfg", "required_encode_resource_estimate_percent": 30,
            "schema_version": "2025-01-25", "service": "IVS" }
}
'@)

$seen = Join-Path $PG.Work 't47-seen.txt'
Remove-Item $seen -Force -ErrorAction SilentlyContinue
$provLog = Join-Path $PG.Work 't47-provider.log'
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
	pg_verdict 't47-ladder-builtin-service'
	exit $global:PGCODE
}

# A preview applies nothing (invariant 13): the profile's encoder files are the guard.
$guard = @('streamEncoder.json', 'encoders.json') | Where-Object { Test-Path (Join-Path $dir $_) }
$before = @{}
foreach ($f in $guard) { $before[$f] = (Get-FileHash (Join-Path $dir $f) -Algorithm SHA256).Hash }

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t47'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

# The three cards opened, each fetch button read through the probe's state channels (enabled=, full=,
# placeholder=), and only destination c clicked - c's provider is this case's own listener. The delay:7000 sets
# the gap for every step after it, so the probe's own 300 ms is put back before the grabs (measured in t45).
$steps = @(
	'page:output', 'tab:0',
	'click:destinationExpander#0', 'click:destinationExpander#1', 'click:destinationExpander#2', 'delay:1500',
	'mtv:a', 'mtv:b', 'mtv:c',
	# The endpoint choice of the card that follows the profile's service, its header line, its ladder box
	# and its provider field (round 28f removed the dedicated "the profile's service" entry: the card has
	# to read as the provider entry, show the profile's provider, keep its box unticked, and say the
	# endpoint in its header without naming the mechanism). Card c owns an endpoint and is read through
	# the same two channels, so the pair carries both shapes.
	'label:destinationEndpointChoice#0:ep_a', 'label:destinationEndpointProvider#0:prov_a',
	'label:destHeaderSummary_a:hdr_a', 'label:destMtvConfigUrlOverride_a:ovr_a',
	'label:destinationEndpointChoice#2:ep_c', 'label:destHeaderSummary_c:hdr_c',
	'label:destMtvFetch_a:builtin', 'label:destMtvConfigUrl_a:builtin',
	'label:destMtvFetch_b:noaddr', 'label:destMtvConfigUrl_b:noaddr',
	'label:destMtvFetch_c:own', 'label:destMtvConfigUrl_c:own',
	'click:destMtvFetch_c', 'delay:7000',
	'label:destMtvNote_c:preview', 'label:destMtvFetchStatus_c:preview',
	'delay:300',
	'geom:preview', 'grab:preview',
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
$null = pg_save_log -Log $log -Name 't47-builtin-ladder'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't47-ladder-builtin-service'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)
$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited

# The probe ran, and every step found its widget.
pg_check ($text -match 'pregate-ui armed') 'the UI probe armed (OBS_PREGATE_UIPROBE reached the dialog)'
pg_check ($text -match "pregate-ui step: $stepCount/$stepCount") "the step script ran through its last step ($stepCount)"
$misses = @([regex]::Matches($text, '(?m)^.*pregate-ui MISS: .*$'))
foreach ($m in $misses) { pg_say "  note  probe MISS: $($m.Value.Trim())" }
pg_check ($misses.Count -eq 0) "every probe step found its widget ($($misses.Count) MISS)"

# The verb's answer line, not the trace line: a widget read twice is scored on its last answer.
$lineOf = {
	param([string]$widget)
	$all = @([regex]::Matches($text, "(?m)^.*pregate-ui label: '$widget' .*$"))
	if ($all.Count) { $all[$all.Count - 1].Value } else { '' }
}

# A widget's whole answer, not only its first line. The probe prints `full='<tooltip>'` before the state
# fields, and the endpoint combo composes that tooltip as base + note with a blank line between them - and the
# log writer stamps every physical line of a multi-line entry with the entry's own timestamp. So `choices=` and
# `checked=` arrive on continuation records that carry the same timestamp as the label line, and a single-line
# read answers with the tooltip's first sentence and nothing else (measured on the first 28f run: the choices
# assertion failed on a list that was in the log). A block is therefore the label line plus every following line
# stamped with that same timestamp - and a lookahead anchored right after the widget name matches nothing,
# because the rest of the label line is in the way (the first draft of this reader did exactly that).
$blockOf = {
	param([string]$widget)
	$all = @([regex]::Matches(
			$text,
			"(?m)^(\d\d:\d\d:\d\d\.\d\d\d): pregate-ui label: '$widget'[^\r\n]*(?:\r?\n\1:[^\r\n]*)*"))
	if ($all.Count) { $all[$all.Count - 1].Value } else { '' }
}

# (a) The built-in service: the fetch is offered, and the offer names the address the service ships.
$builtIn = & $lineOf 'destMtvFetch_a'
pg_check ($builtIn -match "enabled='yes'") `
	"the built-in service's card offers the fetch - the address it ships counts ($($builtIn.Trim()))"
pg_check ($builtIn -match 'ingest\.twitch\.tv') 'the button names the endpoint the click would contact, the one Twitch ships'
pg_check ($builtIn -notmatch 'no provider address') 'and a Twitch card does not say it has no provider to ask'
$builtInField = & $lineOf 'destMtvConfigUrl_a'
pg_check ($builtInField -match "placeholder='https://ingest\.twitch\.tv") `
	"the address field is empty and visibly means 'ask there' ($($builtInField.Trim()))"

# The resolved address from the code's own mouth (the probe's `mtv:` verb): what the switch reads, and from
# which source. The three shapes separate here - a shipped address, no address, the destination's own value.
$mtvOf = {
	param([string]$id)
	$all = @([regex]::Matches($text, "(?m)^.*pregate-ui mtv: '$id' .*$"))
	if ($all.Count) { $all[$all.Count - 1].Value } else { '' }
}
$mtvA = & $mtvOf 'a'
pg_check ($mtvA -match "address='https://ingest\.twitch\.tv") `
	"the built-in service's shipped address is this destination's ladder address ($($mtvA.Trim()))"
pg_check ($mtvA -match "service_setting='https://ingest\.twitch\.tv") `
	'the source is the service itself - the address rtmp-common copied out of services.json, not a value the card wrote'
pg_check ($mtvA -notmatch 'no service object') 'the destination resolves to a service object, which is what the read asks'

# (a2) The endpoint list, round 28f: the profile-following state has no entry of its own. Every card is
# offered the same three answers, none of them naming the profile, and the card that follows the profile's
# built-in service reads as the provider entry - the entry naming the connection, not a fourth state the user
# has to understand. Its provider field shows the profile's provider, and its box starts unticked because the
# card owns no address (the fall-through read ticked it in round 28d).
$epA = (& $blockOf 'destinationEndpointChoice#0').Trim()
$choices = [regex]::Match($epA, "choices='([^']*)'").Groups[1].Value
# The probe renders a combo's entries as "index of N: 0:Text=count | 1:Text=count | ..." - each entry carries
# its own count now, so the pattern must not assume the entry text ends at the " | " separator.
pg_check ($choices -match '3: 0:A provider OBS knows(=\d+)? \| 1:My own RTMP/SRT/RIST server(=\d+)? \| 2:No endpoint yet') `
	"the endpoint list is the three answers, in order ($choices)"
pg_check ($choices -notmatch '(?i)profile') "and no entry of it names the profile ($choices)"
pg_check ($epA -match "text='A provider OBS knows'" -and $epA -match "choices='0 of 3") `
	"the card that follows the profile's built-in service sits on the provider entry ($($epA -replace '\s+', ' '))"
$provA = (& $lineOf 'destinationEndpointProvider#0').Trim()
pg_check ($provA -match "text='Twitch'" -and $provA -match "visible='yes'") `
	"and the provider the profile's service names is shown on the card, not merely present ($($provA -replace '\s+', ' '))"
$ovrA = (& $lineOf 'destMtvConfigUrlOverride_a').Trim()
pg_check ($ovrA -match "checked='no'") "a card that owns no address starts with the box unticked ($($ovrA -replace '\s+', ' '))"
$hdrA = (& $lineOf 'destHeaderSummary_a').Trim()
pg_check ($hdrA -match 'Twitch') "the header line names the endpoint the card streams through ($($hdrA -replace '\s+', ' '))"
pg_check ($hdrA -notmatch '(?i)profile default') "and it does not advertise which file the values come from ($($hdrA -replace '\s+', ' '))"

# (c2) The card that owns an endpoint is read through the same channels, so the two cards carry both shapes.
$epC = (& $blockOf 'destinationEndpointChoice#2').Trim()
pg_check ($epC -match "text='My own RTMP/SRT/RIST server'" -and $epC -match "choices='[0-9]+ of 3") `
	"a card with a server of its own sits on that entry, in the same three-entry list ($($epC -replace '\s+', ' '))"
$hdrC = (& $lineOf 'destHeaderSummary_c').Trim()
pg_check ($hdrC -match 'rtmp://ladder\.test/live') "and its header states the address its own service file carries, bare of any mechanism word ($($hdrC -replace '\s+', ' '))"

# (b) No address anywhere: the refusal stays, in words, with the button disabled.

# (b) No address anywhere: the refusal stays, in words, with the button disabled.
$noAddr = & $lineOf 'destMtvFetch_b'
pg_check ($noAddr -match "enabled='no'") "a destination with no address is not offered a fetch ($($noAddr.Trim()))"
pg_check ($noAddr -match 'no provider address') 'and the button says why, on the card'
pg_check ((& $lineOf 'destMtvConfigUrl_b') -match "placeholder='the address this service ships") `
	'and the field says so in words, because its service ships no address to show'
pg_check ((& $mtvOf 'b') -match "address='\(none\)'") `
	"and the read resolves to none for a hand-typed endpoint with no address ($((& $mtvOf 'b').Trim()))"

# (c) The destination's own address wins: enabled, named, and the click reaches this case's provider.
$own = & $lineOf 'destMtvFetch_c'
pg_check ($own -match "enabled='yes'") "a card with an address of its own offers the fetch ($($own.Trim()))"
pg_check ($own -match "127\.0\.0\.1:$port") 'the tooltip names the address of this destination, not the service's'
pg_check ((& $lineOf 'destMtvConfigUrl_c') -match "text='http://127\.0\.0\.1:$port/ladder'") `
	'and the field carries it as the destination's own value'
$mtvC = & $mtvOf 'c'
pg_check ($mtvC -match "address='http://127\.0\.0\.1:$port/ladder") "the destination's own address is what resolves ($($mtvC.Trim()))"
pg_check ($mtvC -match "own='http://127\.0\.0\.1:$port/ladder") 'and it resolves from the destination, the first source of the read'

$raw = ''
if (Test-Path $seen) { $raw = ([System.IO.File]::ReadAllText($seen)).Trim() }
$posts = @($raw -split "`n" | Where-Object { $_.Trim() -ne '' })
pg_check ($posts.Count -eq 1) `
	"the provider was asked exactly once, by the card that has an address ($($posts.Count) request(s))"
if ($posts.Count -ge 1) {
	$body = $posts[0] | ConvertFrom-Json
	pg_check ($body.authentication -eq $keyCustom) 'the stream key is in the request body (PostData::authentication)'
	pg_check ($body.service -eq 'IVS') "the request names the provider ($($body.service))"
}
$preview = & $lineOf 'destMtvNote_c'
pg_check ($preview -match '1600x900@30') "the provider's rendition is on the card as a preview ($($preview.Trim()))"
pg_check ($preview -match 'fetched preview') 'and the line says it is a preview, not a plan the stream runs'
pg_check ((& $lineOf 'destMtvFetchStatus_c') -match "text=''") 'the fetch reported no failure'

# The keys never reach the log: the request is logged censored, and both fixture keys are known strings.
foreach ($k in @($keyTwitch, $keyCustom)) {
	pg_check ($text -notmatch [regex]::Escape($k)) "a fixture key of this run is absent from the log ($($k.Substring(0, 12))...)"
}

# Nothing applied, nothing created.
foreach ($f in $guard) {
	$after = (Get-FileHash (Join-Path $dir $f) -Algorithm SHA256).Hash
	pg_check ($after -eq $before[$f]) "the preview left $f byte-identical"
}
pg_check ($text -match 'pregate-ui close: clicked close \(the staged edits dropped\)') `
	'the dialog ended on Cancel: no staged value was written'

$grabs = @(Get-ChildItem $shots -Filter '*.png' -ErrorAction SilentlyContinue | Where-Object { $_.Length -gt 0 })
pg_check ($grabs.Count -ge 2) "the probe wrote its grabs ($($grabs.Count) non-empty png)"

pg_verdict 't47-ladder-builtin-service'
exit $global:PGCODE

