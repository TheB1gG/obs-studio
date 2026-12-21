# t95 - the fork's network surface. No runtime code may address upstream's infrastructure: the
# build talks to this repository and to whatever service the user is streaming to, and to nothing
# else by default (update/README.md carries the decision table).
#
# What counts is what would go on the wire: a string literal (or a CMake/preset value) naming an
# upstream host. A GPL copyright header carrying an author's address, a comment that documents
# where something used to live, and a translation file quoting an upstream link are text, not
# egress - so they are not violations, and the case does not ask anyone to delete an attribution.
# The same rule binds the assertions below: a pin reads a destination (a quoted URL, a build flag,
# a function call), never a word. Twice in this batch a pin grepped for 'obsproject.com' or
# 'patron' and went red on the comment that retired the thing - a gate that fails because someone
# explained the fix teaches the next person to delete the explanation.
. (Join-Path $PSScriptRoot '..\lib\pregate.ps1')
Set-Location $PG.Root

# The hosts whose infrastructure a fork build must not address. The upstream
# GitHub forms are named apart from the domain on purpose: 'github.com/obsproject/...'
# carries no 'obsproject.com' substring, so a pattern of the domain alone let a link
# to upstream's releases, tracker or sources walk straight through - which is exactly
# what Help > Release Notes did until this case widened (update/README.md).
$hostPattern = 'obsproject\.com|cdn-fastly|github\.com/obsproject|githubusercontent\.com/obsproject|obsproject\.github\.io'

# A URL that a program can put on the wire: quoted, with an optional wide-string
# prefix, so the check reads destinations and not prose. The host list needs its own
# group - without it the alternation splits the pattern and a URL that continues past
# the host ('.../tools/analyzer') silently fails to match, which is a green that
# measured nothing.
$urlPattern = '"(L?)(https?://[^"]*(' + $hostPattern + ')[^"]*)"'

# Data files hold their destinations unquoted: an AppStream <url> element or a
# workflow scalar is the destination itself, and there is no quote to require around
# it. Same hosts, same prose stripping - which pattern applies follows the file kind
# computed per file below.
$bareUrlPattern = "https?://[^\s`"'<>()]*(?:" + $hostPattern + ")[^\s`"'<>()]*"

# What a comment looks like is a property of the language, and applying one rule to
# every file makes the check blind instead of strict: a '/*' anywhere in a YAML file
# (a glob in a run: step is enough) switched the block-comment state on and never
# switched it off, so everything below it - including the CDN urlPrefix of
# publish.yaml - went unread while the case reported PASS. Each family now strips its
# own comment form and nothing else.
$cFamilyExt = @('.c', '.cc', '.cpp', '.cxx', '.h', '.hpp', '.hxx', '.mm', '.m', '.rc', '.swift')
$hashFamilyExt = @('.cmake', '.yaml', '.yml')
$xmlFamilyExt = @('.xml', '.xml.in')

# The trees whose code ships inside the app (or decides what the build downloads), plus the
# preset file at the root that names the dependency and Sparkle hosts.
$roots = @('frontend', 'libobs', 'plugins', 'shared', 'deps', 'cmake', 'build-aux', '.github', '.')
$rootFiles = @('CMakePresets.json')
# '.in' is named, not '.xml.in': FileInfo.Extension is the segment after the LAST dot,
# so an entry of '.xml.in' matches no file at all - which is how the AppStream template
# sat outside this scan while the list appeared to cover it.
$includeExt = @('.c', '.cc', '.cpp', '.cxx', '.h', '.hpp', '.hxx', '.mm', '.m', '.rc', '.swift',
	'.cmake', '.json', '.xml', '.yaml', '.yml', '.in')
$includeName = @('CMakeLists.txt')

# Known, stated remainders - each one is a decision that is written down rather than a silent
# pass. A hit here prints as a note naming why; a hit anywhere else fails the case.
$allowed = @(
	@{ File = 'frontend[\\/]updater[\\/]'; Why = 'the legacy per-file CDN updater, built only with ENABLE_LEGACY_CDN_UPDATER=ON; the fork check is utility/AutoUpdateThread.cpp' }
	@{ File = 'OBSLogReply\.cpp$'; Why = 'the web log analyzer is kept by the user decision of 2026-12-20' }
	@{ File = 'OBSBasic_MainControls\.cpp$'; Why = 'the log upload destination, gated behind an explicit confirmation' }
	@{ File = 'YoutubeAuth\.cpp$'; Why = 'the YouTube chat placeholder, reachable only with fork-owned OAuth credentials' }
	@{ File = 'frontend[\\/]CMakeLists\.txt$'; Why = 'OAUTH_BASE_URL cache default - the fork runs no OAuth proxy; the services that would dial it are compiled out without client ids, and frontend/dialogs/OAuthLogin.cpp now names the host on the wire (pinned below)' }
	@{ File = 'CMakePresets\.json$'; Why = 'the CEF binary set only - the sole published copy is on the upstream CDN (328.8 MB per platform, measured 2026-12-21) and the fork mirrors nothing, so the configure-time EXPECTED_HASH is what stands between the build and that host. The obs-deps and Qt6 assets beside it are already fork-owned (github.com/TheB1gG/obs-deps), so this allowance names CEF and nothing else' }
	@{ File = 'build-aux[\\/]'; Why = 'the flatpak manifest: the CEF source of 99-cef.json is the same CDN copy the preset names, and the app id is the installed identity of a Linux package this fork does not publish' }
	@{ File = 'win-capture[\\/]data[\\/]compatibility\.json$'; Why = 'the GPU/driver warnings quote upstream knowledge-base articles as help text - text the user clicks, not a destination the app dials; the package that carried it is no longer downloaded (ENABLE_COMPAT_UPDATES=OFF) and the fork has no KB of its own yet' }
	@{ File = 'plugins[\\/]obs-websocket[\\/]docs[\\/]'; Why = 'the generated protocol reference quotes upstream header URLs as API documentation text; it is a reference string in a docs artifact, not a destination' }
	@{ File = '\.github[\\/]workflows[\\/]publish\.yaml$'; Why = 'the macOS Sparkle appcast urlPrefix, parked with the signing slice - the appcast link of the same step names this repository' }
	@{ File = 'com\.obsproject\.Studio\.metainfo\.xml\.in$'; Why = 'the AppStream screenshot image and the crowdin translate entry: content upstream produces and hosts. The identity entries of the same file - homepage, bugtracker, donation, release details, flathub manifest - are pinned to this repository below' }
	@{ File = 'obs-browser-plugin\.cpp$'; Why = 'the Browser Source default URL is the upstream demo page again: the blank lives in the SEPARATE repository TheB1gG/obs-browser as commit f1b0830 on refs/heads/fork/31.1.2, which no fresh clone or CI checkout can fetch until that commit is pushed, so the parent must pin that repo master - the note below reads the submodule and states which of the two behaviours this tree carries' }
)

$scanned = 0
$offenders = @()
$notes = @()

foreach ($root in $roots) {
	if ($root -eq '.') {
		# A file at the repository root that decides what the build downloads and what a
		# macOS build trusts: it sits under none of the scanned trees, so it has to be named.
		$files = @(foreach ($rootFile in $rootFiles) {
				if (Test-Path $rootFile) { Get-Item -LiteralPath $rootFile }
			})
	} else {
		if (-not (Test-Path $root)) { continue }
		$files = @(Get-ChildItem -Path $root -Recurse -File -ErrorAction SilentlyContinue |
			Where-Object { ($includeExt -contains $_.Extension) -or ($includeName -contains $_.Name) })
	}

	foreach ($file in $files) {
		# Translation data quotes upstream links in prose (the NVENC driver help, the
		# translation guide); it is not a destination the program dials.
		if ($file.FullName -match '[\\/]data[\\/]locale[\\/]') { continue }

		$scanned++
		$lines = @(Get-Content -LiteralPath $file.FullName -ErrorAction SilentlyContinue)
		$inBlock = $false
		$inXml = $false

		# Which comment syntax applies is decided by the file, so a YAML '#' comment
		# is not stripped by C rules and a C '/*' does not switch off a whole build
		# spec. A template keeps the syntax of the file it becomes: 'compat-config.h.in'
		# is C with a '.in' extension, and CMakeLists.txt is hash-commented whatever it
		# is called.
		$kind = switch -Regex ($file.Name) {
			'^CMakeLists\.txt$' { 'hash'; break }
			'\.xml\.in$' { 'xml'; break }
			'\.(h|hpp|c|cpp|cxx)(\.in)?$' { 'c'; break }
			default {
				if ($cFamilyExt -contains $file.Extension) { 'c' }
				elseif ($hashFamilyExt -contains $file.Extension) { 'hash' }
				elseif ($xmlFamilyExt -contains $file.Extension) { 'xml' }
				else { 'none' }
			}
		}

		for ($i = 0; $i -lt $lines.Count; $i++) {
			$line = $lines[$i]

			# Strip comments before matching: this batch's comments are full of
			# 'upstream used to fetch <the endpoint>', which is the documentation of
			# the fix and not proof of its absence. A '//' that belongs to a URL is not
			# a comment opener, and a '#' that belongs to a URL fragment or a quoted
			# value is not a comment opener either.
			$code = $line
			switch ($kind) {
				'c' {
					if ($line -match '/\*') { $inBlock = $true }
					if ($inBlock) {
						if ($line -match '\*/') { $inBlock = $false }
						$code = ''
					} elseif ($line -match '^\s*//(?!:)') {
						$code = ''
					} else {
						$code = ($line -replace '(?<!:)//[^"]*$', '')
					}
				}
				'hash' {
					if ($line -match '^\s*#') {
						$code = ''
					} else {
						$code = ($line -replace '\s+#[^"'']*$', '')
					}
				}
				'xml' {
					if ($line -match '<!--') { $inXml = $true }
					if ($inXml) {
						if ($line -match '-->') { $inXml = $false }
						$code = ''
					}
				}
			}
			if ([string]::IsNullOrWhiteSpace($code)) { continue }

			# A C-family destination is a quoted literal; a data or config file holds
			# its destinations bare (an XML element's text, a YAML scalar), so the
			# pattern follows the same file kind the comment rules do.
			$bare = ($kind -ne 'c')
			$hit = [regex]::Matches($code, $(if ($bare) { $bareUrlPattern } else { $urlPattern }))
			if ($hit.Count -eq 0) { continue }

			$found = if ($bare) { $hit[0].Value } else { $hit[0].Groups[2].Value }
			$rel = $file.FullName.Substring($PG.Root.Length + 1) -replace '\\', '/'
			$rule = $allowed | Where-Object { $rel -match $_.File } | Select-Object -First 1
			if ($rule) {
				$notes += "$rel`:$($i + 1) [$($rule.Why)]"
				continue
			}
			$offenders += "$rel`:$($i + 1): $found"
		}
	}
}

pg_say "  scan  $scanned file(s) of code, CMake and preset data over $($roots -join ', ')"
foreach ($note in ($notes | Sort-Object -Unique)) {
	pg_say "  note  allowed remainder - $note"
}
pg_check ($offenders.Count -eq 0) "no runtime code addresses upstream infrastructure ($($offenders -join ' ; '))"

# What a Browser Source loads when a user adds one is decided in ANOTHER repository (MODE.md U1):
# plugins/obs-browser is a submodule of TheB1gG/obs-browser, and the commit that starts it blank
# cannot be pinned by the parent until it sits on a ref of that remote - pinning an unreachable sha
# is what makes every fresh clone and every CI leg die at git submodule update. So the state is READ
# from the submodule instead of promised by a document: this line is what tells a reader which of the
# two behaviours the build in front of them actually ships, and it rewrites itself when the blank
# returns, so the record cannot go stale next to a fixed tree.
$browserPlugin = Join-Path $PG.Root 'plugins/obs-browser/obs-browser-plugin.cpp'
if (Test-Path -LiteralPath $browserPlugin) {
	$blanked = (Get-Content -LiteralPath $browserPlugin -Raw) -match 'obs_data_set_default_string\(settings,\s*"url",\s*""\)'
	# The pin printed is the submodule CHECKOUT, not HEAD: the two differ between a gitlink edit and
	# its commit, and it is the checkout that compiles into the plugin in front of the user.
	$pin = "$(git -C plugins/obs-browser --no-pager rev-parse --short HEAD)"
	if ($blanked) {
		pg_say "  note  browser source default URL: blank, the upstream demo page is retired (submodule at $pin)"
	} else {
		pg_say "  note  browser source default URL: the upstream obsproject.com demo page - the blank is deferred behind the submodule push (U1: f1b0830 on refs/heads/fork/31.1.2, submodule at $pin)"
	}
}

# The positive half. A forbidding grep can be satisfied by moving a string somewhere it does not
# look, so the case also demands the replacements are actually in place - these are the pins that
# turn a later 'cleanup' of this batch into a red instead of a quiet regression.
$about = Get-Content -LiteralPath 'frontend/dialogs/OBSAbout.cpp' -Raw
pg_check ($about -notmatch 'RemoteTextThread') 'the About box fetches nothing: Help > About renders local strings'
# The endpoint and the heading would match this file's own comment, which documents them on
# purpose: pin the replacement instead, which prose cannot satisfy.
pg_check ($about -match 'About\.ForkTitle') 'the About box speaks from the fork strings that replaced the patron list'

$auto = Get-Content -LiteralPath 'frontend/utility/AutoUpdateThread.cpp' -Raw
pg_check ($auto -notmatch 'branches\.json') 'the update check does not read upstream branches.json'
pg_check ($auto -notmatch 'cdn-fastly') 'the update check does not download from the upstream CDN'
pg_check ($auto -match 'GitHubReleaseFeed') 'the update check goes through the fork release feed'

$presets = Get-Content -LiteralPath 'CMakePresets.json' -Raw
$sparkleAppcast = '"SPARKLE_APPCAST_URL":\s*\{\s*"type":\s*"STRING",\s*"value":\s*"https?:'
pg_check ($presets -notmatch $sparkleAppcast) 'no macOS build config trusts an upstream Sparkle appcast'
$sparkleKey = '"SPARKLE_PUBLIC_KEY":\s*\{\s*"type":\s*"STRING",\s*"value":\s*"[A-Za-z0-9+/=]{16,}'
pg_check ($presets -notmatch $sparkleKey) 'no macOS build config carries the upstream Sparkle signing key'

$whatsnew = Get-Content -LiteralPath 'frontend/cmake/feature-whatsnew.cmake' -Raw
pg_check ($whatsnew -match 'option\(ENABLE_WHATSNEW\s+"[^"]*"\s+OFF\)') 'the What is New panel is off by default'

$rtmp = Get-Content -LiteralPath 'plugins/rtmp-services/CMakeLists.txt' -Raw
pg_check ($rtmp -match 'option\(ENABLE_SERVICE_UPDATES\s+"[^"]*"\s+OFF\)') 'the provider list is not downloaded from upstream by default'
pg_check ($rtmp -notmatch '"https://[^"]*obsproject\.com') 'the services package URL does not name upstream'
# The default is not the whole defence: a tree configured before the retarget keeps a cached ON,
# so the fetch has to be refused by the host it would dial, not only by an option a cache outranks.
$compat = Get-Content -LiteralPath 'plugins/win-capture/CMakeLists.txt' -Raw
pg_check ($compat -match 'option\(ENABLE_COMPAT_UPDATES\s+"[^"]*"\s+OFF\)') 'the capture compatibility package is not downloaded by default'
pg_check ($compat -match 'if\(ENABLE_COMPAT_UPDATES AND NOT COMPAT_URL MATCHES') 'the compatibility download is refused unless the host is the fork - a cached ON cannot keep the request alive'

# The feed the check depends on has to exist and stay shaped the way utility/GitHubReleaseFeed.cpp
# validates it, or the whole update path answers 'feed unavailable' and nobody notices.
# The members are the ones the consumer reads: 'channel', 'tag' and 'assets' at the top
# level of the pointer. A pin that reads a member the consumer never reads is a green that
# measures nothing - an earlier version of this block tested '$doc.release.tag', a member
# that has never existed in the format, and passed while saying nothing.
foreach ($channel in @('stable', 'beta')) {
	$path = "update/$channel.json"
	if (-not (Test-Path $path)) {
		pg_check $false "the fork publishes update/$channel.json, which the update check reads"
		continue
	}
	$doc = $null
	try { $doc = Get-Content -LiteralPath $path -Raw | ConvertFrom-Json } catch { }
	pg_check ($null -ne $doc) "update/$channel.json parses as JSON"
	if ($null -eq $doc) { continue }
	pg_check ($doc.channel -eq $channel) "update/$channel.json names its own channel (found '$($doc.channel)')"

	$tag = [string]$doc.tag
	if ([string]::IsNullOrWhiteSpace($tag)) {
		pg_check ($null -eq $doc.tag) "update/$channel.json offers nothing with a null tag, which the client reads as no updates rather than a failure"
		continue
	}
	pg_check ($tag -match '^[0-9]+\.[0-9]+\.[0-9]+(-(beta|rc)[0-9]+)?$') "update/$channel.json carries a tag the client accepts (found '$tag')"
	if ($channel -eq 'stable') {
		pg_check ($tag -notmatch '-') "update/stable.json offers a final release, not a pre-release (found '$tag')"
	}

	$assets = $doc.assets
	pg_check ($null -ne $assets) "update/$channel.json carries an assets object beside the tag"
	if ($null -eq $assets) { continue }
	$names = @($assets.PSObject.Properties.Value)
	$keys = @($assets.PSObject.Properties.Name)
	$bad = @($names | Where-Object { $_ -notmatch '^[A-Za-z0-9._+-]+$' })
	pg_check ($bad.Count -eq 0) "every archive name in update/$channel.json is a plain file name, never a path or a host (found '$($bad -join ', ')')"
	pg_check ($keys -contains 'windows-x64') "update/$channel.json names an archive for the platform this gate runs on (keys: $($keys -join ', '))"
}

# The UI-side destinations. These are the pins that make the widened host list above
# more than a forbidding grep: each one reads the destination a widget asks for, so a
# 'cleanup' that sends Release Notes, the AppStream record or the account login back to
# upstream's infrastructure is a red instead of a quiet regression.
$links = Get-Content -LiteralPath 'frontend/utility/ForkLinks.hpp' -Raw
pg_check ($links -match '#define\s+FORK_RELEASES_URL\s+FORK_REPO_URL\s+"/releases"') 'the release list the fork offers is its own releases page'
pg_check ($links -notmatch '/blob/master/') 'no fork link depends on a branch this repository does not carry'
pg_check ($links -match '#define\s+FORK_CONTRIBUTE_URL\s+FORK_REPO_URL\b') 'the contribute link is the repository itself, which cannot rot with a branch rename'

$main = Get-Content -LiteralPath 'frontend/widgets/OBSBasic_MainControls.cpp' -Raw
pg_check ($main -match 'openUrl\(QUrl\(QString\(FORK_RELEASES_URL\)') 'Help > Release Notes opens the fork release list'
pg_check ($main -notmatch '"https?://[^"]*github\.com/obsproject') 'the main controls open no upstream page out of a literal'

$metainfo = Get-Content -LiteralPath 'frontend/cmake/linux/com.obsproject.Studio.metainfo.xml.in' -Raw
pg_check ($metainfo -match 'type="bugtracker">https://github\.com/TheB1gG/obs-studio/issues') 'the AppStream record sends a fork build bug report to the fork'
pg_check ($metainfo -match 'type="details">https://github\.com/TheB1gG/obs-studio/releases/tag/') 'the AppStream release entry points at the fork release it describes'

$oauth = Get-Content -LiteralPath 'frontend/dialogs/OAuthLogin.cpp' -Raw
pg_check ($oauth -match 'blog\(LOG_WARNING,\s*"oauth:') 'the account login dialog names the host the credential exchange runs on'

$basic = Get-Content -LiteralPath 'frontend/widgets/OBSBasic.cpp' -Raw
pg_check ($basic -match 'reportDeferredClose\(') 'a close that does not happen says what it is waiting for'

pg_verdict 't95-no-upstream-endpoints'
exit $global:PGCODE
