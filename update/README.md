# Update feed

These two files are the update feed of this fork. The application asks for
exactly one of them per check and contacts nothing else:

```
https://raw.githubusercontent.com/<owner>/<repo>/HEAD/update/<channel>.json
```

The channel list and the per-file manifest this replaced were read from
obsproject.com and signed with an obsproject key, so a fork build that asked
them could be redirected by infrastructure it does not control. This directory
is in the repository, the client re-validates everything it reads here, and the
address of the repository is a configure-time knob (`UPDATE_GITHUB_OWNER`,
`UPDATE_GITHUB_REPO`, `UPDATE_FEED_REF` in
`frontend/utility/GitHubReleaseFeed.cpp`).

`HEAD` is resolved by GitHub to the default branch, so publishing needs no
client rebuild and bakes no branch name into the binary.

## Why a file and not the GitHub Releases API

The unauthenticated REST API grants 60 requests per hour per IP address, and a
conditional request that answers `304 Not Modified` spends quota like any other
- measured, not assumed. An application that checks on a timer would exhaust it
on a shared or NATed address, and quota exhaustion reads to the user as "no
updates". `raw.githubusercontent.com` is the CDN in front of the repository, so
a check here spends no API quota, and the client asks at most once every four
days (or once per `Help ▸ Check for Updates`).

## Shape

```json
{
  "channel": "beta",
  "tag": "31.1.2-beta7",
  "assets": {
    "windows-x64": "OBS-Studio-31.1.2-beta7-Windows-x64.zip",
    "windows-arm64": "OBS-Studio-31.1.2-beta7-Windows-arm64.zip",
    "macos-apple": "OBS-Studio-31.1.2-beta7-macOS-Apple.dmg",
    "macos-intel": "OBS-Studio-31.1.2-beta7-macOS-Intel.dmg",
    "linux-x86_64": "OBS-Studio-31.1.2-beta7-Ubuntu-26.04-x86_64.deb"
  },
  "notes": "plain text, shown escaped",
  "sha256": "optional; ignored until the feed is signed"
}
```

`"tag": null` is the honest answer of a channel with nothing published on it. It
reports **no updates available**, not a failure - the two are distinguished on
purpose, because "there is nothing yet" and "the question could not be
answered" are different things to tell a person.

## What the client refuses, and why

Every rule below rejects a pointer that is *well-formed JSON* - the file is
data, so it is read as data, and the refusal is written to the log with the
reason:

| Refused | Because |
|---|---|
| `channel` different from the one asked for | a beta answer served to a stable user (or the reverse) is the mistake that matters |
| a `tag` outside `31.1.2`, `31.1.2-beta7`, `31.1.2-rc2` | the repository carries many tags (`test-*`, `test-deps-*`, feature tags). A tag is not a release just because it exists |
| a pre-release `tag` on `stable` | the stable channel is final releases only |
| no entry for this platform in `assets` | offering an update the user cannot download is worse than offering none |
| an archive name that is not a plain file name | the download address is built from it, so it must not carry a path or a host |
| a body that is not JSON, a non-200 answer | read as "the feed could not be read", never as "no updates" |

`sha256` and `notes` are not verified: the feed is unsigned until the release
signing slice lands, so an update is *offered* (with the archive name, the
digest when present, and the release page) rather than installed. That is why
this stage notifies instead of installing.

## Publishing

1. Tag and build the release (`x.y.z` for stable, `x.y.z-betaN` / `x.y.z-rcN`
   for a pre-release) and let the release job upload the archives.
2. Edit this directory: write the tag into the channel's file, and the asset
   names exactly as the release lists them. Add the `sha256` of each archive
   when the signing slice makes digests meaningful.
3. Nothing else. A client picks it up on its next check; `Help ▸ Check for
   Updates` asks now.

Rolling a user back is the same edit with the older tag - a pre-release or
branch build is offered whatever the channel points at, so the direction is not
forced on the people who test.

## What this fork does NOT ask the network for

The update check is the first path that was retargeted; the rest of the
upstream endpoints were retired or moved to this repository in the same pass,
so the rule for the whole frontend is: **a build of this fork talks to this
repository and to the service the user is streaming to, and to nothing else by
default.** One path does not hold yet: adding a Browser Source loads upstream's
demo page, because that one default lives in the `plugins/obs-browser`
submodule — a different repository — and its fix cannot be pinned until that
repository is given the commit. See "What is still upstream's, on purpose".

| Upstream thing | Where it lived | Fork answer |
| --- | --- | --- |
| `branches.json` update feed, per-file CDN manifest, `updater.exe` download | `frontend/OBSApp.cpp`, `frontend/utility/AutoUpdateThread.cpp` | gone — the check reads `update/<channel>.json` here (see above) and offers the release page |
| `patreon/about-box.json` rendered as HTML into Help ▸ About | `frontend/dialogs/OBSAbout.cpp` | gone — the About box renders local strings only |
| `update_studio/whatsnew.json` + CEF intro panel | `frontend/utility/WhatsNewInfoThread.cpp`, `frontend/cmake/feature-whatsnew.cmake` | `ENABLE_WHATSNEW=OFF` by default, and the URL now names this repository's `update/whatsnew.json` so an enablement cannot reach obsproject.com |
| `streaming-services.obsproject.com` provider list download | `plugins/rtmp-services/` (`ENABLE_SERVICE_UPDATES`, `RTMP_SERVICES_URL`) | `ENABLE_SERVICE_UPDATES=OFF` by default — the bundled `plugins/rtmp-services/data/services.json` is authoritative; `RTMP_SERVICES_URL` is `FORCE`d to this repository's `update/rtmp-services`, so no cache can keep the old host. **A build tree configured before this change keeps its cached `ON`** (a cache entry outranks an `option()` default — AGENTS.md section 3h), and such a tree asks the fork path for the package once per start and logs the 404; re-configure it with `-DENABLE_SERVICE_UPDATES=OFF` or start from an empty cache |
| `obsproject.com/obs2_update/win-capture` GPU/driver compatibility package, fetched by game capture at startup | `plugins/win-capture/` (`ENABLE_COMPAT_UPDATES`, `COMPAT_URL`) | `ENABLE_COMPAT_UPDATES=OFF` by default, and the fetch is **refused outright unless `COMPAT_URL` is a fork-owned path** — a cached `ON` next to a cached upstream URL is the state that survived the default, so the guard, not the default, is what keeps the request dead; the bundled `data/compatibility.json` carries the same data |
| `obsproject.com/visual-studio-2022-runtimes` (the old updater's VC++ prompt) | `frontend/obs-main.cpp` | Microsoft's own page (`learn.microsoft.com/.../latest-supported-vc-redist`) — a fork neither hosts nor vouches for a system runtime |
| `assets/images/new_icon_small-r.png` on the OAuth completion page | `frontend/oauth/AuthListener.cpp` | gone — the page is a localhost redirect handed a credential; dressing it with a remote image is pointless egress |
| obsproject.com help portal, website, Discord invite, Patreon donate | `frontend/widgets/OBSBasic_MainControls.cpp`, `OBSAbout.cpp` | retargeted to this repository through `frontend/utility/ForkLinks.hpp` — **the one file that owns every UI-side URL** |
| `obsproject.com/osx_update/updates_$(ARCHS)_v2.xml` + upstream Sparkle signing key | `CMakePresets.json` (`SPARKLE_APPCAST_URL`, `SPARKLE_PUBLIC_KEY`) | blanked. macOS therefore builds without Sparkle: a build that cannot be signed and notarised by this fork must not trust upstream's signing key either. Restore both only with fork-owned key material and a fork-owned appcast |
| `obsproject.com/logs/upload` | `frontend/widgets/OBSBasic_MainControls.cpp` | **kept, with a confirmation first.** The web log analyzer is genuinely useful and rebuilding it is not this fork's job; what the fork refuses is uploading a machine's paths, encoder settings and ingest hostnames as a silent side effect of a menu click |
| `github.com/obsproject/obs-studio/releases` opened by Help ▸ Release Notes | `frontend/widgets/OBSBasic_MainControls.cpp` | `FORK_RELEASES_URL` in `frontend/utility/ForkLinks.hpp`. The version is no longer appended to it either: the running build's version string is a CMake describe (`31.1.2-beta7-291-g19fcda2d2`) and GitHub serves a tag page only at `/releases/tag/<exact-tag>`, so the appended form landed on a 404 — at upstream's site, for a fork user. An upstream **GitHub** URL carries no `obsproject.com` substring, which is how this one survived the first version of the gate |
| Contribute link on a branch this fork does not carry | `frontend/utility/ForkLinks.hpp` | the repository root. The link was `/blob/master/AGENTS.md`; this fork's default branch is `31.1.2-features` and its inherited `master` has no `AGENTS.md` (verified 404 on 2026-12-21). A file link rots with a branch rename, a repository link cannot |
| The AppStream record's identity entries (homepage, bug tracker, donation, release details, Flathub manifest) | `frontend/cmake/linux/com.obsproject.Studio.metainfo.xml.in` | this repository: a software centre that sends a fork build's bug report or release click to another project describes a build that project does not ship. The screenshot image and the translation-project entry stay upstream's (content this fork does not produce), and so do the application id and the developer entry — that is the installed identity of the desktop file, a packaging decision and not a network one |
| The macOS release announcement's link | `.github/workflows/publish.yaml` | this repository. Its sibling input, the appcast `urlPrefix`, is the CDN the signed dmg is hosted on and is parked with the Sparkle slice below |
| A shutdown that silently did not happen | `frontend/widgets/OBSBasic.cpp` | `reportDeferredClose()` names what the close is waiting for — a modal dialog by class and object name, or the background session setup — once per distinct state, because the retry is once per second and a line per retry buries the answer. This is the AGENTS.md 9.14 rule applied to the exit path |
| An account login whose credential exchange runs on somebody else's proxy | `frontend/dialogs/OAuthLogin.cpp`, `OAUTH_BASE_URL` in `frontend/CMakeLists.txt` | **kept, and spoken**: the dialog logs the host it is about to hand the exchange to. `auth.obsproject.com` is the cache default because this fork runs no OAuth proxy, but the services that would dial it (Twitch, YouTube, Restream) are not compiled unless the build is handed their client ids — a fork build with the defaults in `build_x64/CMakeCache.txt` dials none of them. Registering a fork-owned proxy is infrastructure work; hiding the fact that another operator can read the login is not |
| `obsproject.com/browser-source`, the page a new Browser Source opens in CEF | `plugins/obs-browser/obs-browser-plugin.cpp` — **inside the `TheB1gG/obs-browser` submodule, not this repository** | **deferred, and stated.** The blank is commit `f1b0830` on that repo's `refs/heads/fork/31.1.2`; a parent may only pin a commit its submodule remote has actually been given, so the pin stays on that remote's `master` (`8e32490`) until the push lands. `t95` reads the submodule and prints which of the two states the tree carries |

## What is still upstream's, on purpose

Each of these is a decision with a price attached, not a gap the check does not
see. `test/pre-gate/cases/t95-no-upstream-endpoints.ps1` prints every one of
them as a named note, and a new one arrives as a red until it is either fixed
or written into this list with its reason.

* **CEF, at build time only.** The binary set comes from
  `cdn-fastly.obsproject.com`; the address is the `cef` entry of the
  `dependencies` preset in `CMakePresets.json` and the download is
  `cmake/common/buildspec_common.cmake` (there is no `cmake/dependency-cef.cmake`
  in this tree — a rule that names a file that does not exist protects nothing).
  Measured 2026-12-21: `cef_binary_7871_windows_x64.zip` is **328.8 MB** there,
  and the same file name answers 404 on `github.com/obs-daemon/cef_prebuilt` and
  on this fork's own `obs-deps` releases — so removing this host means uploading
  roughly two gigabytes of mirrors across the six pinned platforms first, which
  this fork has not done. What stands between the build and the CDN is the
  `EXPECTED_HASH` on every asset: a changed byte stream **fails the configure**,
  it does not build quietly. No running session ever touches this address, which
  is why it is a packaging remainder and not a network one.
* **obs-deps and Qt6 are no longer remainders.** Both `baseUrl`s in the same
  preset name `github.com/TheB1gG/obs-deps`, per AGENTS.md section 3h's rule that
  the pin lives in one place. An earlier version of this file, and of the gate's
  reason for allowing that preset, claimed otherwise.
* **The Linux Flatpak manifest.** `build-aux/com.obsproject.Studio.json` (the
  application id and the developer entry) and `build-aux/modules/99-cef.json`
  (the same CEF copy) are still upstream's. A fork that publishes no Flatpak
  package has no identity to move yet; moving the id would split the settings
  path of anyone who sideloads one.
* **The GPU/driver knowledge-base links** inside
  `plugins/win-capture/data/compatibility.json`. They are help text a person
  clicks, in a file that is no longer downloaded from anywhere
  (`ENABLE_COMPAT_UPDATES=OFF`, and the fetch refuses a non-fork host). They
  describe GPU and driver behaviour that upstream documented; the fork has no KB
  of its own, and pointing a troubleshooting link at a page that does not exist
  is worse than the honest link.
* **The OAuth proxy** (`OAUTH_BASE_URL`, default `auth.obsproject.com`). See the
  table: the services that would use it are not compiled without client ids, and
  when they are, the login dialog names the host.
* **The Browser Source's default page, until the submodule moves.** A new Browser
  Source opens `https://obsproject.com/browser-source` in CEF, because that default
  is `browser_source_get_defaults()` inside `plugins/obs-browser` — a **submodule**
  of `TheB1gG/obs-browser`, not a file of this repository. The blank exists as
  commit `f1b0830` on that repo's `refs/heads/fork/31.1.2`, and a parent cannot pin
  a commit the submodule remote has never been given: `git submodule update` on a
  fresh clone, and every CI leg's `submodules: recursive` checkout, die on an
  unreachable sha. So the parent pins that remote's `master` (`8e32490`) and this
  sentence is the only thing standing between a reader and the belief that the
  promise above covers this path. `t95` reads the submodule and prints which of the
  two states the tree carries, so this row cannot go stale next to a fixed build.
  Closing it is two commands and an ordering: push the submodule ref, prove the
  server hands out `f1b0830`, then re-pin the parent.
* **The fork's repository settings** — the GitHub `homepage` of
  `TheB1gG/obs-studio` still reads `https://obsproject.com`. That is not code,
  no gate can see it, and it is changed in the repository settings by whoever
  holds the token.

`test/pre-gate/cases/t95-no-upstream-endpoints.ps1` is the gate: it fails a
build whose *runtime* source trees reintroduce one of those endpoints outside
the allow-list (comments, docs, license headers and the log-upload destination
are allowed — what is not allowed is code that asks the network for it).

