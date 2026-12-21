# t54 - a fetched ladder stages encoder defs, and the pool's sharing rule does the arithmetic (B2).
#
# The provider is a localhost HTTP listener the case owns (pregate-provider.ps1, the port claimed by binding
# it - AGENTS 9.10). Two of them, so two destinations can be shown asking for the same encode and for a near
# copy of it:
#
#   a and b ask provider 1, whose ladder is 720p60 at 3000 kb/s and 480p60 at 1200 kb/s;
#   c asks provider 2, whose ladder is 720p60 at **2500** kb/s (the near match) and 360p60 at 600 (new).
#
# What it pins down:
#   - **a fetch creates one def per row**, in the provider's shape: origin "provider:a", provider_row "720p60",
#     and the settings object verbatim (AGENTS 9.4) - the def's id is the probe's, and the file's entry carries
#     the provider's bitrate, not a summary of it;
#   - **the reuse, measured as counts**: b asks the same provider and creates **nothing** - its two rows name
#     the defs a's fetch made. The pool keys its encoder groups by def id (E2), so two destinations naming one
#     def are one encode pass, and that is the fact the card's match row states (B3). This is the user's
#     question from 2026-11-22: "how would we inform the user that we could reuse the 1080p rendition of
#     destination 2"; the answer starts with the app computing it;
#   - **a near match is recorded, not decided for the user**: c's 720p60 differs in bitrate, so the row names
#     the existing def and records `bitrate 3000 vs 2500` - and the def keeps the value the first provider
#     gave, because quietly rewriting a def to a later provider's numbers is the silent change §9.11 forbids;
#   - **a re-fetch is idempotent**: asking provider 1 again creates no def and updates none - the pool's def
#     count is the same number the second time (the profile-alias rule: a refresh, never a pile-up);
#   - **staged is not written**: the defs reach encoders.json through Apply and through nothing else
#     (invariant 8), and the app's log names the counts the card shows, so a session is readable from its log;
#   - OBS quits by itself and frees every object it made (AGENTS 3b).
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the probe runs in-process, so it needs the rundir binary"
	pg_verdict 't54-ladder-stages-defs'
	exit $global:PGCODE
}

# Two provider ports this case can bind. A port the suite wants may belong to a listener it must not kill, so
# each is chosen by binding it, and a port that cannot be claimed is an error naming its owner (AGENTS 9.10).
$ports = @()
foreach ($cand in 41933..41972) {
	if (pg_port_free $cand) { $ports += $cand }
	if ($ports.Count -eq 2) { break }
}
pg_check ($ports.Count -eq 2) "two provider ports can be bound (found $($ports.Count) in 41933-41972)"
if ($ports.Count -lt 2) { pg_verdict 't54-ladder-stages-defs'; exit $global:PGCODE }
$p1 = $ports[0]
$p2 = $ports[1]

$profile = 'pregate-t54'
[void](pg_install_profile -Name $profile -Destinations 3)
$dir = Join-Path $PG.Profiles $profile

# a follows the profile's service, so its address lives in service.json; b and c own their services (the
# fixture writes them OwnService). Every card asks the provider that is in its own endpoint - no global
# override, no built-in service (AGENTS 9.1).
foreach ($d in @('service.json', 'service_b.json', 'service_c.json')) {
	$port = ($d -eq 'service_c.json') ? $p2 : $p1
	[System.IO.File]::WriteAllText((Join-Path $dir $d),
		# The key is deliberately empty. A card that carries both an address and a key asks its
		# provider on its own when Settings opens; this case controls the four fetches through the
		# Fetch button, so the page-open pump must refuse until that press (AGENTS 9.14).
		('{"type":"rtmp_custom","settings":{"server":"rtmp://ladder.test/live","key":"",' +
		'"multitrack_video_configuration_url":"http://127.0.0.1:' +
		$port + '/ladder"}}'))
}

# The two ladders, in the success shape (schema 2025-01-25: flat rows, no top-level status - AGENTS 3e).
$ladder1 = Join-Path $PG.Work 't54-ladder1.json'
[System.IO.File]::WriteAllText($ladder1, @'
{
  "audio_configurations": { "live": [ { "channels": 2, "codec": "aac", "settings": { "bitrate": 160 }, "track_id": 0 } ], "vod": [] },
  "encoder_configurations": [
    { "type": "obs_x264", "width": 1280, "height": 720, "framerate": { "numerator": 60, "denominator": 1 },
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": 3000, "keyint_sec": 2, "rate_control": "CBR" } },
    { "type": "obs_x264", "width": 852, "height": 480, "framerate": { "numerator": 60, "denominator": 1 },
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": 1200, "keyint_sec": 2, "rate_control": "CBR" } }
  ],
  "ingest_endpoints": [ { "url_template": "rtmp://127.0.0.1:19999/live/{key}" } ],
  "meta": { "config_id": "pregate-t54-one", "required_encode_resource_estimate_percent": 42,
            "schema_version": "2025-01-25", "service": "IVS" }
}
'@)
$ladder2 = Join-Path $PG.Work 't54-ladder2.json'
[System.IO.File]::WriteAllText($ladder2, @'
{
  "audio_configurations": { "live": [ { "channels": 2, "codec": "aac", "settings": { "bitrate": 160 }, "track_id": 0 } ], "vod": [] },
  "encoder_configurations": [
    { "type": "obs_x264", "width": 1280, "height": 720, "framerate": { "numerator": 60, "denominator": 1 },
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": 2500, "keyint_sec": 2, "rate_control": "CBR" } },
    { "type": "obs_x264", "width": 640, "height": 360, "framerate": { "numerator": 60, "denominator": 1 },
      "canvas_index": 0, "bitrate_interpolation_points": [],
      "settings": { "bitrate": 600, "keyint_sec": 2, "rate_control": "CBR" } }
  ],
  "ingest_endpoints": [ { "url_template": "rtmp://127.0.0.1:19999/live/{key}" } ],
  "meta": { "config_id": "pregate-t54-two", "required_encode_resource_estimate_percent": 24,
            "schema_version": "2025-01-25", "service": "IVS" }
}
'@)

# The providers: two listeners, each on a port this case bound, each serving one fixture verbatim.
function Start-T54Provider {
	param([int]$Port, [string]$Ladder, [string]$Seen, [string]$Log)
	$proc = Start-Process pwsh -ArgumentList '-NoProfile', '-File', 'test/pre-gate/lib/pregate-provider.ps1',
		'-Port', $Port, '-Ladder', $Ladder, '-Out', $Seen -WindowStyle Hidden -PassThru `
		-RedirectStandardOutput $Log -RedirectStandardError ($Log + '.err')
	foreach ($try in 1..24) {
		Start-Sleep -Milliseconds 500
		try {
			$r = Invoke-WebRequest -UseBasicParsing -Uri "http://127.0.0.1:$Port/health" -TimeoutSec 2
			$body = if ($r.Content -is [byte[]]) { [System.Text.Encoding]::UTF8.GetString($r.Content) } else { [string]$r.Content }
			if ($r.StatusCode -eq 200 -and $body -eq 'ok') { return $proc }
		} catch {}
	}
	foreach ($l in (Get-Content $Log, ($Log + '.err') -Tail 4 -ErrorAction SilentlyContinue)) {
		pg_say "  provider($Port): $l"
	}
	return $null
}
$seen1 = Join-Path $PG.Work 't54-seen1.txt'
$seen2 = Join-Path $PG.Work 't54-seen2.txt'
Remove-Item $seen1, $seen2 -Force -ErrorAction SilentlyContinue
$prov1 = Start-T54Provider -Port $p1 -Ladder $ladder1 -Seen $seen1 -Log (Join-Path $PG.Work 't54-provider1.log')
$prov2 = Start-T54Provider -Port $p2 -Ladder $ladder2 -Seen $seen2 -Log (Join-Path $PG.Work 't54-provider2.log')
pg_check ($null -ne $prov1) "provider 1 is served on 127.0.0.1:$p1 (bound by this case, started by this case)"
pg_check ($null -ne $prov2) "provider 2 is served on 127.0.0.1:$p2"
if (-not $prov1 -or -not $prov2) {
	foreach ($handle in @($prov1, $prov2)) {
		if ($handle) { Stop-Process -Id $handle.Id -Force -ErrorAction SilentlyContinue }
	}
	pg_verdict 't54-ladder-stages-defs'
	exit $global:PGCODE
}

# encoders.json is what Apply writes, and the pool has no file at the start - so its contents at the end are
# the measure of what the fetches staged (invariant 8: Apply, and nothing else).
$poolFile = Join-Path $dir 'encoders.json'
pg_check (-not (Test-Path $poolFile)) 'the profile starts with no encoders.json - the pool is created by Apply'
[void](pg_install_collection -Name $profile)

# a: the first fetch. b: the same provider, the reuse. c: the near match and a new row. a again: idempotent.
# The probe's settle window is 300 ms per step, and a `delay:` sets that interval for every later step - so
# each fetch's 9 s window (the localhost round trip, not the probe's) is followed by `delay:300` to put the
# probe's own spacing back (t45's comment is the same rule; a chain that keeps a 9 s interval runs nine times
# as slow and walks past the scripted quit, which then lands on an open modal dialog and is refused).
$steps = @(
	'page:output', 'tab:0',
	'click:destinationExpander#0', 'delay:1500', 'delay:300',
	'mtv:a',
	'click:destMtvFetch_a', 'delay:9000', 'delay:300',
	'mtv:a', 'defpane:encoderDefsList', 'label:destMtvNote_a', 'label:destMtvFetchStatus_a',
	'click:destinationExpander#1', 'delay:1500', 'delay:300',
	'click:destMtvFetch_b', 'delay:9000', 'delay:300',
	'mtv:b', 'defpane:encoderDefsList', 'label:destMtvNote_b',
	'click:destinationExpander#2', 'delay:1500', 'delay:300',
	'click:destMtvFetch_c', 'delay:9000', 'delay:300',
	'mtv:c', 'defpane:encoderDefsList', 'label:destMtvNote_c',
	'click:destMtvFetch_a', 'delay:9000', 'delay:300',
	'mtv:a', 'defpane:encoderDefsList',
	'geom:defs', 'grab:defs',
	'apply', 'delay:2000', 'delay:300',
	'win:dialog', 'close'
) -join ','
$stepCount = $steps.Split(',').Count

$shots = Join-Path $PG.Root 'scratch\tmp\uishots\probe-t54'
if (Test-Path $shots) { Remove-Item $shots -Recurse -Force }
New-Item -ItemType Directory -Force -Path $shots | Out-Null

$crashesBefore = pg_crash_names
$logsBefore = pg_log_names
$env:OBS_PREGATE_UIPROBE = $shots
$env:OBS_PREGATE_UISTEPS = $steps
$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'settings@3,quit@100'
Remove-Item Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

$exited = pg_wait_self_exit $proc 190
$exitCode = -1
if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
Start-Sleep -Seconds 2
foreach ($handle in @($prov1, $prov2)) { Stop-Process -Id $handle.Id -Force -ErrorAction SilentlyContinue }

$log = pg_newest_log $logsBefore
$null = pg_save_log -Log $log -Name 't54-defs'
if (-not $log) {
	pg_check $false 'OBS wrote a log file'
	pg_verdict 't54-ladder-stages-defs'
	exit $global:PGCODE
}
$text = [System.IO.File]::ReadAllText($log.FullName)
$null = pg_check_shutdown -logText $text -crashes (pg_new_crashes $crashesBefore) -exitCode $exitCode -selfExited $exited


# The probe ran to its last step. A chain that stopped early scored the state before an edit and said nothing
# about the state after it (AGENTS 9.12), so the step count is asserted, not assumed.
pg_check ($text -match 'pregate-ui armed') 'the UI probe armed (OBS_PREGATE_UIPROBE reached the dialog)'
pg_check ($text -match "pregate-ui step: $stepCount/$stepCount") `
	"the step script ran through its last step ($stepCount) - staging defs did not rebuild the page"
$misses = @([regex]::Matches($text, '(?m)^.*pregate-ui MISS: .*$'))
foreach ($m in $misses) { pg_say "  note  probe MISS: $($m.Value.Trim())" }
pg_check ($misses.Count -eq 0) "every probe step found its widget ($($misses.Count) MISS)"

# The staged state, as the model answers it, in the order the fetches ran: a, b, c, a again.
$mtv = @([regex]::Matches($text, "(?m)^.*pregate-ui mtv: .*$"))
$rend = @($mtv | ForEach-Object { [regex]::Match($_.Value, "renditions='([^']*)'").Groups[1].Value })
pg_check ($rend.Count -eq 5) "the probe read the staged renditions five times ($($rend.Count))"
foreach ($r in $rend) { pg_say "  note  renditions='$r'" }
if ($rend.Count -lt 5) { pg_verdict 't54-ladder-stages-defs'; exit $global:PGCODE }

pg_check ($rend[0] -eq '(none staged)') "a card that has not fetched has staged nothing ($($rend[0]))"
pg_check ($rend[1] -match 'n=2 new=2 shared=0 differ=0') `
	"the first fetch made one def per row ($($rend[1]))"
pg_check ($rend[1] -match '720p60/[0-9a-f]{8}\+' -and $rend[1] -match '480p60/[0-9a-f]{8}\+') `
	"and the rows it names are the provider's two, each with the def it created"

# The reuse, as an id pair: the same 8 hex characters under both cards. This is the fact the card's match row
# will state with counts (B3), and the pool's group key (E2) is what makes it one encode pass.
$idA = [regex]::Match($rend[1], '720p60/([0-9a-f]{8})\+').Groups[1].Value
$idB = [regex]::Match($rend[2], '720p60/([0-9a-f]{8})=').Groups[1].Value
pg_check ($rend[2] -match 'n=2 new=0 shared=2 differ=0') `
	"the second card asking the same provider created nothing ($($rend[2]))"
pg_check ($idA -ne '' -and $idA -eq $idB) "and named the def the first card made: $idA vs $idB"

# The near match: same codec, size, rate; a bitrate that differs. The row names the def that exists and is
# marked - it does not add a second def and it does not rewrite the first.
$idC = [regex]::Match($rend[3], '720p60/([0-9a-f]{8})~').Groups[1].Value
pg_check ($rend[3] -match 'n=2 new=1 shared=1 differ=1') `
	"the second provider's ladder: one row new, one row a near match ($($rend[3]))"
pg_check ($idC -ne '' -and $idC -eq $idA) "the near match names the existing def ($idA vs $idC), it does not pile up"
pg_check ($rend[3] -match '360p60/[0-9a-f]{8}\+') "the row no def carries is created"

# Idempotence: asking the same provider again is a refresh.
pg_check ($rend[4] -match 'n=2 new=0 shared=2 differ=0') `
	"the re-fetch of the same ladder created nothing ($($rend[4]))"

# The pool's own count after each fetch. A profile of three cards seeds one own-definition card, so the pool
# has consumers before the first provider answer; the invariant is the **delta** between the four fetches, not
# an obsolete absolute count of a single profile alias (AGENTS 9.13: every destination names a definition of its
# own). The log lines above prove the two provider rows were actually created. The probe's first read follows
# a's fetch, so the four reads are the four fetches' results.
$dp = @([regex]::Matches($text, "(?m)^.*pregate-ui defpane: .*$"))
pg_check ($dp.Count -eq 4) "the pool pane was read after every fetch ($($dp.Count) lines)"
if ($dp.Count -eq 4) {
	$counts = @($dp | ForEach-Object { [int][regex]::Match($_.Value, 'poolDefs=(\d+)').Groups[1].Value })
	foreach ($c in $dp) { pg_say "  note  $($c.Value.Trim())" }
	pg_check ($counts[0] -ge 2) "the pool carries the seeded cards before the first provider answer ($($counts[0]) defs)"
	pg_check ($counts[1] -eq $counts[0]) "the reuse grew it by nothing ($($counts[0]) -> $($counts[1]))"
	pg_check ($counts[2] -eq $counts[1] + 1) "the near match grew it by the one new row ($($counts[1]) -> $($counts[2]))"
	pg_check ($counts[3] -eq $counts[2]) "the re-fetch grew it by nothing - a refresh, never a pile-up ($($counts[2]) -> $($counts[3]))"
}


# The card says it in words, beside the ladder line the fetch already wrote (the note label word-wraps, so the
# staged line is a second row of the same label and the probe prints the label's whole text).
pg_check ($text -match [regex]::Escape('2 rendition(s) staged as encoder definitions: 2 new, 0 named an existing one')) `
	'a card states the defs its fetch created'
pg_check ($text -match [regex]::Escape('2 rendition(s) staged as encoder definitions: 0 new, 2 named an existing one')) `
	'and states the reuse with the same counts the model answers'
pg_check ($text -match [regex]::Escape('2 rendition(s) staged as encoder definitions: 1 new, 1 named an existing one')) `
	'and the near match row by row'
pg_check ($text -match [regex]::Escape('1 of them match a definition whose settings differ')) `
	'and says out loud that one of them differs'

# The fetch's own line reports no failure: staging defs is what the press was for, not an error to report.
$status = @([regex]::Matches($text, "(?m)^.*pregate-ui label: 'destMtvFetchStatus_a' text='.*$"))
$sline = if ($status.Count) { $status[$status.Count - 1].Value } else { '' }
pg_check ($sline -match "text=''") "the fetch reported no failure ($($sline.Trim()))"

# The log carries the same numbers, so a session is readable from its log and not only from the page.
$staged = @([regex]::Matches($text, '(?m)^.*the fetched ladder staged .*$'))
foreach ($l in $staged) { pg_say "  note  $($l.Value.Trim())" }
pg_check ($staged.Count -eq 4) "every fetch logged what it staged ($($staged.Count) lines)"
if ($staged.Count -eq 4) {
	pg_check ($staged[0].Value -match "destination 'a'.*2 rendition\(s\).*2 new, 0 reused, 0 near match\(es\), 0 updated") `
		'the first fetch logs two created'
	pg_check ($staged[1].Value -match "destination 'b'.*0 new, 2 reused, 0 near match\(es\)") `
		'the reuse logs two reused and nothing created'
	pg_check ($staged[2].Value -match "destination 'c'.*1 new, 0 reused, 1 near match\(es\)") `
		'the near match logs one created and one that differs'
	pg_check ($staged[3].Value -match "destination 'a'.*0 new, 2 reused, 0 near match\(es\), 0 updated") `
		'the re-fetch logs neither a creation nor an update'
}

# Apply is what writes the pool (invariant 8), and the file carries the provider's document, not a summary.
pg_check (Test-Path $poolFile) 'Apply wrote encoders.json - the staged defs reach the pool file'
if (Test-Path $poolFile) {
	$poolText = [System.IO.File]::ReadAllText($poolFile)
	$origins = @([regex]::Matches($poolText, '"origin":\s*"provider:([a-z])"'))
	pg_check ($origins.Count -eq 3) "exactly three provider defs are in the file ($($origins.Count)): two for a, one for c"
	foreach ($row in @('720p60', '480p60', '360p60')) {
		pg_check ($poolText -match ('"provider_row":\s*"' + $row + '"')) "the def for the provider's $row row is there"
	}
	pg_check ($poolText -match ('"id":\s*"' + $idA)) "the file's def id is the one the probe named ($idA)"
	pg_check ($poolText -match '"bitrate":\s*3000' -and $poolText -match '"bitrate":\s*1200' -and
		$poolText -match '"bitrate":\s*600') 'the provider settings are stored verbatim (AGENTS 9.4)'
	pg_check ($poolText -notmatch '"bitrate":\s*2500') `
		'the near match did not rewrite the def to the second provider number (AGENTS 9.11)'
	pg_check ($poolText -match '"width":\s*852' -and $poolText -match '"height":\s*480') `
		'the def carries the provider size, which is what B1 then puts on the wire'
	pg_check ($poolText -notmatch 'pregate-t54-key') 'the pool file carries no stream key - a def is a shape, not a plan'
}

pg_verdict 't54-ladder-stages-defs'
exit $global:PGCODE

