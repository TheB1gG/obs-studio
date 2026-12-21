# pregate-feed.ps1 - a localhost release-feed listener ONE case owns, for the updater's feed layer
# (frontend/utility/GitHubReleaseFeed.cpp). It is the feed twin of pregate-provider.ps1: same ownership rule
# (AGENTS 9.10 - the case claims the port by binding it, starts this process, and stops that handle; a port it
# cannot claim is an error naming its owner, never a kill), same self-timeout so a case that died leaves no
# listener behind.
#
# Endpoints
#   GET /<channel>.json   200 + the bytes of -Feed   - the pointer file the reader fetches
#                                                            (feedUrlFor(): <OBS_UPDATE_FEED_BASE>/<channel>.json)
#   GET /health           200 "ok" (text/plain)      - so a case can prove the listener is served BEFORE it
#                                                            launches OBS, and never blames its own code for a
#                                                            provider that never came up
#   anything else         404                        - the case reports what arrived; the listener invents nothing
#
# Every request received is appended to -Out as one line, which is what lets a case assert the app asked THIS
# host: the batch's promise is that no runtime path points at an upstream host, and a static scan (t95) can
# only prove what the source says, not what the running app dialed.
#
# -Feed points at a file the case wrote; -Malformed makes the listener answer with bytes that are not JSON at
# all (the reader's Rejected verdict) while a port nothing listens on is its own case (Unavailable) - the two
# refusals are different answers on purpose, and a gate has to be able to ask for each.
param(
	[Parameter(Mandatory = $true)][int]$Port,
	[Parameter(Mandatory = $true)][string]$Feed,
	[Parameter(Mandatory = $true)][string]$Out,
	[switch]$Malformed,
	[int]$TimeoutSec = 180
)
$ErrorActionPreference = 'Stop'

$body = if ($Malformed) { '{"channel": "beta", "tag": <<< this is not json' } else { [System.IO.File]::ReadAllText($Feed) }
$listener = [System.Net.HttpListener]::new()
# The root prefix, and localhost as well as the loopback name: HttpListener matches a prefix by path *segment*,
# and a client that resolves the name has to reach the same listener (the reason is spelled out in
# pregate-provider.ps1; the failure is a 404 that reads like a dead provider).
$listener.Prefixes.Add("http://127.0.0.1:$Port/")
$listener.Prefixes.Add("http://localhost:$Port/")
try {
	$listener.Start()
} catch {
	Write-Output "FEED_BIND_FAILED $Port : $($_.Exception.Message)"
	exit 3
}
Write-Output "FEED_UP $Port"
$deadline = (Get-Date).AddSeconds($TimeoutSec)

while ((Get-Date) -lt $deadline -and $listener.IsListening) {
	$get = $listener.GetContextAsync()
	while (-not $get.AsyncWaitHandle.WaitOne(2000)) {
		if ((Get-Date) -ge $deadline) { break }
	}
	if (-not $get.IsCompleted) { continue }
	$ctx = $get.Result
	$req = $ctx.Request
	$res = $ctx.Response
	$path = $req.Url.AbsolutePath

	if ($path -like '/health*') {
		$bytes = [System.Text.Encoding]::UTF8.GetBytes('ok')
		$res.ContentType = 'text/plain'
		$res.StatusCode = 200
		$res.OutputStream.Write($bytes, 0, $bytes.Length)
		$res.Close()
		continue
	}

	if ($path -notmatch '^/[A-Za-z0-9._-]+\.json$') {
		Write-Output "FEED_404 $path"
		$res.StatusCode = 404
		$res.Close()
		continue
	}

	# One line per request: the case reads this to prove the ask left the app and reached THIS port, and to
	# count asks (a feed check that fires twice per session is a provider's problem, AGENTS 9.14).
	$line = '{"at":"' + (Get-Date -Format 'o') + '","path":"' + $path + '","host":"' + $req.Headers['Host'] + '"}'
	[System.IO.File]::AppendAllText($Out, $line + "`n")
	Write-Output "FEED_SERVE $path $($body.Length) bytes"

	$bytes = [System.Text.Encoding]::UTF8.GetBytes($body)
	$res.ContentType = 'application/json'
	$res.StatusCode = 200
	$res.OutputStream.Write($bytes, 0, $bytes.Length)
	$res.Close()
}
$listener.Close()
Write-Output 'FEED_DONE'
