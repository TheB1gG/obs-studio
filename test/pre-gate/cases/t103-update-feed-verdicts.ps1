# t103 - the updater's feed answers four different questions with four different words (AGENTS 9.14: a request
# that cannot be honoured is spoken).
#
# The batch replaced the upstream appcast/branch.json machinery with a static per-channel pointer read from this
# repository (frontend/utility/GitHubReleaseFeed.cpp + AutoUpdateThread.cpp), and its promise is that "there is
# no update", "the provider refused", "the feed could not be read" and "here is a newer release" are FOUR answers
# rather than one silence. t95 proves statically that no source line points at an upstream host; nothing proved
# what the running app actually dials, or that a bad answer is distinguishable from a missing one. This case
# pins both.
#
# Why the AUTOMATIC path is the one it drives: `--disable-updater` is what every other gate runs with (a session
# under measurement must not reach the network, and the offer dialog is the visible modal that refuses a scripted
# quit - AGENTS 9.10), and the manual Help ▸ Check path answers EVERY verdict with a dialog. The automatic check
# is the only path that writes its verdict into the log, so pg_start_obs gained a DECLARED -Updater switch for
# this case - a caller that wants the network ask says so by name (AGENTS 9.10: a helper declares what a caller
# may change). The offer scenario still answers its own dialog (`dialog:button=`), because the offer is the one
# answer the automatic path does show, and a case that left it up would be a case that got killed instead of
# producing a shutdown ledger (§3 step 2).
#
# Five launches, the feed base pointed at a listener this case bound and owns:
#   A a newer pointer            -> `update: read <our url>`, then `channel '<c>' offers '99.99.99-beta0'`, and the
#                                  missing digest is spoken; the offer dialog is answered by the probe
#   B a pointer of ANOTHER channel -> `the feed of channel '<c>' was refused:`, naming both channels, and NO offer
#   C nothing listening          -> `could not be read:` with the transport error as its reason, and NO offer
#   D bytes that are not JSON    -> `could not be read:` with the PARSER's words as its reason - the same verdict
#                                  as C and a different sentence, which is what makes the pair checkable
#   E a lower pointer            -> still an OFFER: a build that carries a commit is pre-release by design, so a
#                                  tester can be handed back the build that worked (AutoUpdateThread's own rule)
# The division between "refused" and "could not be read" is the code's, not this file's invention: undecodable
# bytes never became a document (Unavailable), a document that parses and fails the published shape is Rejected.
# The tags are 99.99.99 / 0.0.1 rather than real versions on purpose: the assertions then hold whatever this
# build's own version string is (it is stamped from git describe at configure time, §3 step 2 - and a tag that
# was chosen against a version nobody has configured today is an assertion that quietly stops meaning anything).
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
pg_kill_strays

if (-not (Test-Path $PG.Exe)) {
	pg_skip "no local build at $($PG.Exe) - the feed layer is in the rundir binary"
	pg_verdict 't103-update-feed-verdicts'
	exit $global:PGCODE
}

# Ports claimed by binding them (AGENTS 9.10). $port serves the fixtures; $deadPort is one this case proved free
# and then deliberately did NOT listen on - the Unavailable scenario is about a port, not about a bad file.
$port = 0
foreach ($cand in 41953..41972) { if (pg_port_free $cand) { $port = $cand; break } }
pg_check ($port -ne 0) 'a feed port can be bound (41953-41972 were all served by someone else)'
if ($port -eq 0) { pg_verdict 't103-update-feed-verdicts'; exit $global:PGCODE }
$deadPort = 0
foreach ($cand in ($port + 1)..($port + 20)) { if (pg_port_free $cand) { $deadPort = $cand; break } }
pg_check ($deadPort -ne 0) 'a second, unlistened-to port is free for the unreadable-feed scenario'
if ($deadPort -eq 0) { pg_verdict 't103-update-feed-verdicts'; exit $global:PGCODE }

$profile = 'pregate-t103-feed'
[void](pg_install_profile -Name $profile -Destinations 1)
[void](pg_install_collection -Name $profile)

function pg_feed_json([string]$tag) {
	# The shape the reader validates, copied from the repository's own update/beta.json (§3e: read the writer
	# before writing a fixture): channel, tag, the per-platform asset name, notes.
	return (@'
{
  "channel": "beta",
  "tag": "__TAG__",
  "assets": {
    "windows-x64": "OBS-Studio-__TAG__-Windows-x64.zip",
    "windows-arm64": "OBS-Studio-__TAG__-Windows-arm64.zip",
    "macos-apple": "OBS-Studio-__TAG__-macOS-Apple.dmg",
    "macos-intel": "OBS-Studio-__TAG__-macOS-Intel.dmg",
    "linux-x86_64": "OBS-Studio-__TAG__-Ubuntu-26.04-x86_64.deb"
  },
  "notes": "t103 fixture release. Not a real download."
}
'@).Replace('__TAG__', $tag)
}

function pg_run_feed {
	param([string]$Name, [string]$FeedBase, [string]$FeedText = '', [switch]$Malformed)

	$seen = Join-Path $PG.Work "t103-$Name-seen.txt"
	Remove-Item $seen -Force -ErrorAction SilentlyContinue
	$prov = $null
	if ($FeedText -ne '' -or $Malformed) {
		$feedFile = Join-Path $PG.Work "t103-$Name-feed.json"
		[System.IO.File]::WriteAllText($feedFile, $FeedText)
		$provLog = Join-Path $PG.Work "t103-$Name-listener.log"
		$argv = @('-NoProfile', '-File', 'test/pre-gate/lib/pregate-feed.ps1', '-Port', $port,
			'-Feed', $feedFile, '-Out', $seen, '-TimeoutSec', '150')
		if ($Malformed) { $argv += '-Malformed' }
		$prov = Start-Process pwsh -ArgumentList $argv -WindowStyle Hidden -PassThru `
			-RedirectStandardOutput $provLog -RedirectStandardError ($provLog + '.err')
		$up = $false
		foreach ($try in 1..24) {
			Start-Sleep -Milliseconds 500
			try {
				$r = Invoke-WebRequest -UseBasicParsing -Uri "http://127.0.0.1:$port/health" -TimeoutSec 2
				$b = if ($r.Content -is [byte[]]) { [System.Text.Encoding]::UTF8.GetString($r.Content) } else { [string]$r.Content }
				if ($r.StatusCode -eq 200 -and $b -eq 'ok') { $up = $true; break }
			} catch {}
		}
		pg_check $up "$Name : the feed listener is served on 127.0.0.1:$port"
		if (-not $up) {
			foreach ($l in (Get-Content $provLog, ($provLog + '.err') -Tail 4 -ErrorAction SilentlyContinue)) { pg_say "  note  $Name listener: $l" }
		}
	}

	$crashesBefore = pg_crash_names
	$logsBefore = pg_log_names
	# Each scenario has to actually ASK. The automatic path stamps when it last checked (answering the offer
	# with Remind-me-later is OBSUpdate::No, which writes General/LastUpdateCheck - AutoUpdateThread), and
	# TimedCheckForUpdates then keeps quiet for UPDATE_CHECK_INTERVAL, four days: measured 2026-12-21, where the
	# FIRST scenario of a run spoke all its assertions green and the three that followed read as silent failures
	# of the app rather than a session that never asked. Clear the stamp per launch, in the portable config tree
	# this harness owns (AGENTS 6) - the same reason the case names the sentinel it steps over.
	$gIni = Join-Path (Split-Path $PG.Logs -Parent) 'global.ini'
	if (Test-Path $gIni) {
		$gi = [System.IO.File]::ReadAllText($gIni)
		$cleared = [regex]::Matches($gi, '(?m)^(LastUpdateCheck|SkipUpdateVersion)=.*\r?\n')
		if ($cleared.Count) {
			[System.IO.File]::WriteAllText($gIni, ($gi -replace '(?m)^(LastUpdateCheck|SkipUpdateVersion)=.*\r?\n', ''))
			pg_say "  note  $Name : cleared $($cleared.Count) updater stamp(s) from global.ini"
		}
	}
	$env:OBS_UPDATE_FEED_BASE = $FeedBase
	# The chain answers the offer dialog if this scenario raises one. Asking on every run is deliberate: a step
	# whose widget is absent prints MISS rather than measuring nothing (§8 rule 1), and only scenario A asserts
	# that chain ran.
	$env:OBS_PREGATE_UIPROBE = (Join-Path $PG.Root 'scratch\tmp\uishots\probe-t103')
	$env:OBS_PREGATE_UISTEPS = 'delay:3000,dialog:button=Remind me Later,delay:1500'
	# mainprobe@ arms the chain on the MAIN WINDOW: the offer dialog is a child of it, and answering that dialog
	# is what lets the scripted quit reach OBSBasic::closeEvent at all (a visible modal refuses the close and the
	# refused close is never retried - AGENTS 9.10). A step whose widget is absent prints MISS rather than
	# measuring nothing (§8 rule 1), so asking the chain on the scenarios that raise no dialog is honest: only
	# the offer scenario asserts it answered.
	$proc = pg_start_obs -Profile $profile -Collection $profile -Actions 'mainprobe@5,quit@45' -Updater
	Remove-Item Env:OBS_UPDATE_FEED_BASE, Env:OBS_PREGATE_UIPROBE, Env:OBS_PREGATE_UISTEPS -ErrorAction SilentlyContinue

	$exited = pg_wait_self_exit $proc 110
	$exitCode = -1
	if ($exited) { try { $exitCode = $proc.ExitCode } catch { $exitCode = -1 } }
	else { try { $proc.Kill(); $null } catch {}; Start-Sleep -Seconds 2 }
	Start-Sleep -Seconds 2
	if ($prov) { Stop-Process -Id $prov.Id -Force -ErrorAction SilentlyContinue }

	$log = pg_newest_log $logsBefore
	if ($log) { $null = pg_save_log -Log $log -Name "t103-$Name" }
	$text = if ($log) { [System.IO.File]::ReadAllText($log.FullName) } else { '' }
	$asks = if (Test-Path $seen) { @((Get-Content $seen | Where-Object { $_ })).Count } else { 0 }
	return @{ text = $text; exited = $exited; exitCode = $exitCode; crashes = (pg_new_crashes $crashesBefore); asks = $asks }
}

$base = "http://127.0.0.1:$port"
$dead = "http://127.0.0.1:$deadPort"

# The second way this app turns the updater off is a FILE, not a flag: frontend/obs-main.cpp sets
# opt_disable_updater when BASE_PATH/disable_updater exists, and AGENTS 6 makes this tree carry that sentinel so
# a portable launch never pops an update dialog at the developer mid-gate. With it in place the whole path this
# case measures is silent - Help > Check For Updates sits disabled='no' and TimedCheckForUpdates returns at its
# first line, with no log line to say why (measured 2026-12-21). -Updater drops the command-line flag; the
# sentinel has to be stepped over too, and it goes back in a finally, because a case that died must not leave
# the box with a nagging updater. The move is named on the transcript, the way every other thing this run
# changes outside its own tree (§9.10).
$sentinel = Join-Path $PG.RunDir 'disable_updater'
$sentinelBak = "$sentinel.pregate-t103-off"
$sentinelMoved = $false
try {
	if (Test-Path $sentinel) {
		Move-Item -LiteralPath $sentinel -Destination $sentinelBak -Force
		$sentinelMoved = $true
		pg_say "  note  updater sentinel stepped over for this case: $sentinel -> $sentinelBak"
	} else {
		pg_say "  note  no updater sentinel at $sentinel (the app's own updater gate is already open)"
	}

# --- A: a newer release is offered, by name, and the ask went to THIS host -------------------------------
$a = pg_run_feed -Name 'offer' -FeedBase $base -FeedText (pg_feed_json '99.99.99-beta0')
pg_check_shutdown -logText $a.text -crashes $a.crashes -exitCode $a.exitCode -selfExited $a.exited
pg_check ($a.text -match 'the feed base is overridden by the environment') `
	'the fixture base actually reached the app (without this line the run dialed the real repository and every assertion below is a coincidence)'
pg_check ($a.asks -ge 1) "the app asked the listener this case started ($($a.asks) request(s))"
pg_check ($a.text -match "update: read http://127\.0\.0\.1:$port/") 'the url the reader fetched is named in the log, and it is the fixture host'
pg_check ($a.text -notmatch 'raw\.githubusercontent\.com|api\.github\.com|obsproject\.com') 'no update request left for an upstream host'
pg_check ($a.text -match "offers '99\.99\.99-beta0'") 'the newer release is offered by its tag'
pg_check ($a.text -match 'pregate-ui step: 3/3') 'the probe chain ran to its last step (it is what answers the offer dialog)'
pg_check ($a.text -match 'names no digest and the feed is unsigned') `
	'an asset with no checksum is still offered, but the missing digest is spoken rather than hidden (AGENTS 9.14)'

# --- B: a document that PARSES but is another channel's pointer is REFUSED --------------------------------
# The distinction the code actually draws (GitHubReleaseFeed.cpp): bytes that are not JSON never became a
# document, so that is Unavailable with the parser's own words as its reason (scenario D); a document that
# parses and then fails the published shape is Rejected (lines 276-336: no channel, the wrong channel, a tag
# that is not a string, a tag this fork does not publish, an asset name that is not one of ours). The
# safety property B pins is the one that matters at a version bump: a file that names another channel can
# never be offered as this one's release.
$b = pg_run_feed -Name 'wrong-channel' -FeedBase $base -FeedText ((pg_feed_json '99.99.99-beta0').Replace('"channel": "beta"', '"channel": "stable"'))
pg_check_shutdown -logText $b.text -crashes $b.crashes -exitCode $b.exitCode -selfExited $b.exited
pg_check ($b.text -match 'was refused:') 'a pointer that parses but is not this channel is refused, naming why'
pg_check ($b.text -match "not of 'beta'") 'the refusal names the channel it expected and the one it got'
pg_check ($b.text -notmatch "offers '") 'a refused pointer never becomes an offer'

# --- C: no provider at all is UNREADABLE, with the transport error as its reason --------------------------
$c = pg_run_feed -Name 'unreachable' -FeedBase $dead
pg_check_shutdown -logText $c.text -crashes $c.crashes -exitCode $c.exitCode -selfExited $c.exited
pg_check ($c.text -match 'could not be read:') 'a feed that cannot be fetched is reported as unavailable, not as no-update'
pg_check ($c.text -match 'Could not connect|failed') 'the reason says the transport failed, so it is not confused with a bad document'
pg_check ($c.text -notmatch 'was refused:') 'an unreachable feed is not reported as a rejected document'
pg_check ($c.text -notmatch "offers '") 'an unreachable feed never becomes an offer'

# --- D: bytes that are not JSON are UNREADABLE too, and the reason is the parser's own words --------------
$d = pg_run_feed -Name 'not-json' -FeedBase $base -Malformed
pg_check_shutdown -logText $d.text -crashes $d.crashes -exitCode $d.exitCode -selfExited $d.exited
pg_check ($d.text -match 'could not be read:') 'undecodable bytes are reported as unavailable'
pg_check ($d.text -match 'not readable as JSON') 'and the reason carries the parser verdict, which is what separates it from a dead port'
pg_check ($d.text -notmatch "offers '") 'undecodable bytes never become an offer'

# --- E: a dev build is offered in EITHER direction, by design --------------------------------------------
# AutoUpdateThread's currentIsPreRelease() treats a build that carries a commit as pre-release precisely so a
# tester can be handed back the build that worked (its own comment), so an "older" pointer is an offer here,
# not silence. Asserted as the design says - the day someone makes the comparison one-way, this is the line
# that says which build kinds it changed for.
$e = pg_run_feed -Name 'older' -FeedBase $base -FeedText (pg_feed_json '0.0.1')
pg_check_shutdown -logText $e.text -crashes $e.crashes -exitCode $e.exitCode -selfExited $e.exited
pg_check ($e.text -match "update: read http://127\.0\.0\.1:$port/") 'the lower pointer was read from the fixture'
pg_check ($e.text -match "offers '0\.0\.1'") `
	'a dev build may be handed an older release (currentIsPreRelease covers a build that carries a commit): one-way comparison would strand a tester on the build that broke'

} finally {
	# The sentinel goes back whatever happened below - a FAIL, a throw, a killed runner all land here.
	if ($sentinelMoved) {
		Move-Item -LiteralPath $sentinelBak -Destination $sentinel -Force -ErrorAction SilentlyContinue
		pg_say "  note  updater sentinel restored: $sentinel"
	}
}

pg_verdict 't103-update-feed-verdicts'
exit $global:PGCODE
