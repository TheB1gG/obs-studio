/******************************************************************************
    Copyright (C) 2026 by the OBS Studio fork contributors

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 2 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program.  If not, see <http://www.gnu.org/licenses/>.
 ******************************************************************************/

/*
 * Fork-owned outbound links — the one place a UI-side URL lives.
 *
 * Upstream's frontend hands its own website, help portal, Discord invite,
 * Patreon about-box, update server and CDN copies of OS runtime packages to
 * the browser from a dozen call sites scattered over the frontend. That is
 * correct for upstream and wrong for a fork: every one of those destinations
 * is somebody else's infrastructure, is a network request this build makes
 * about the person using it, and is a page that decides what a local dialog
 * says. So every link the frontend opens goes through here, and the question
 * "does this build still point at obsproject.com?" is answered by reading one
 * file — which is also what the static gate greps.
 */

#pragma once

/* The repository this build ships from: the source, the issue tracker and the
 * releases a build updates from all live here. */
#define FORK_REPO_URL "https://github.com/TheB1gG/obs-studio"
#define FORK_REPO_DISPLAY "TheB1gG/obs-studio"

/* The release list the update check offers and Help > Release Notes opens.
 *
 * It is /releases and NOT /releases/<version>: the running build's version
 * string is a CMake describe (31.1.2-beta7-291-g19fcda2d2), and GitHub serves a
 * tag page only at /releases/tag/<exact-tag>, so appending the describe to any
 * base lands on a 404. Upstream shipped exactly that broken append against its
 * own repository, where it 404s too. A link that must resolve for a build of any
 * age is a list, not a tag. */
#define FORK_RELEASES_URL FORK_REPO_URL "/releases"

/* Help: upstream's help portal answers questions about upstream's builds. For
 * a fork, the place a problem is actually triaged is its own issue tracker. */
#define FORK_HELP_URL FORK_REPO_URL "/issues"
#define FORK_DISCUSSIONS_URL FORK_REPO_URL "/discussions"

/* Contribution: the operating rules of this repository are its onboarding
 * document and the thing a contributor has to read first - but a file link has
 * to name a branch, and this fork's AGENTS.md lives on 31.1.2-features, not on
 * the master the fork inherited from upstream (verified 404 on 2026-12-21).
 * Until the fork has a contribution page of its own, the repository root is the
 * honest destination: it is the one URL here that cannot rot with a branch
 * rename. */
#define FORK_CONTRIBUTE_URL FORK_REPO_URL

/* Sponsoring: upstream's Patreon funds upstream, so a fork build that links to
 * it claims a sponsorship that does not exist. Point this at the fork's own
 * sponsor page once one exists; the repository is the honest placeholder. */
#define FORK_DONATE_URL FORK_REPO_URL

/* The update check does NOT read this file: it builds its feed and release-page
 * URLs from the UPDATE_GITHUB_OWNER / UPDATE_GITHUB_REPO / UPDATE_FEED_REF
 * macros in utility/GitHubReleaseFeed.cpp, because those are what the packaging
 * of a given release sets. Keep the owner and repo above in step with them -
 * the fork's releases page is named in two places by design, and the two
 * disagreeing is the bug this note exists to prevent. */
