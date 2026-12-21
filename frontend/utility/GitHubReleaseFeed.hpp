#pragma once

#include <QString>
#include <QStringList>

#include <cstdint>

/* The update feed of this fork.
 *
 * Upstream OBS reads a per-file manifest from obsproject.com, takes its
 * binaries from the obsproject CDN and verifies both against an obsproject
 * signing key. None of that infrastructure belongs to this repository, so a
 * fork build must not depend on it: everything the updater asks for is read
 * from a static pointer file inside this repository instead,
 *
 *   https://raw.githubusercontent.com/<owner>/<repo>/<ref>/update/<channel>.json
 *
 * which is an asset of the CDN behind raw.githubusercontent.com. That keeps the
 * check off the rate-limited GitHub REST API (60 requests per hour per IP
 * address when unauthenticated, and a conditional 304 answer spends quota as
 * well), which is the reason velopack asks the API exactly once.
 *
 * The pointer file is authored by this repository, but it is still data: every
 * field the client acts on is re-validated here - the channel must be the one
 * asked for, the tag must match the channel's shape, and the archive for this
 * platform must be named - so a mistyped, stale or hand-edited pointer is
 * refused with a reason instead of offered to the user.
 */

namespace GitHubRelease {

/* The channels this fork publishes. This list is built in; upstream's
 * branches.json decided it, and a channel is only ever added here and in
 * update/<channel>.json together. */
QStringList channelNames();
bool isKnownChannel(const QString &channel);
/* Map a stored channel onto a published one. An unset value is not a change:
 * only a value the user can actually have chosen is reported as gone. */
QString normalizeChannel(const QString &channel, bool &changed);

/* A release tag, split for comparison. "pre" is empty on a final release and
 * "beta" or "rc" otherwise. */
struct Tag {
	uint32_t major = 0;
	uint32_t minor = 0;
	uint32_t patch = 0;
	QString pre;
	uint32_t preNumber = 0;
	/* The tag as the feed spelled it, minus a leading "v". */
	QString canonical;
};

/* What the pointer file says for one channel. */
struct Pointer {
	QString channel;
	Tag tag;
	QString assetName;
	QString downloadUrl;
	QString releaseUrl;
	/* Release notes. Rendered as escaped text, never as HTML: this is data
	 * fetched from a server, not markup the client owns. */
	QString notes;
	/* Empty until the feed carries a signature and a digest of its own. */
	QString sha256;
};

enum class Result {
	Update,      /* validated, and not the version this build already is */
	Current,     /* validated, nothing to offer (an empty channel answers this) */
	Rejected,    /* the feed answered, but its answer is not usable */
	Unavailable, /* the feed could not be read at all */
};

/* Only the two shapes this fork publishes are accepted: 31.1.2 on any channel,
 * plus 31.1.2-beta7 / 31.1.2-rc2 on the beta channel. Anything else - a
 * "test-*" tag, a "-deps-*" tag, a suffix with no number - is rejected. */
bool parseTag(const QString &text, Tag &out);
bool tagAllowedForChannel(const Tag &tag, const QString &channel);
/* < 0 when a sorts before b, 0 when they are the same release, > 0 after. */
int compareTags(const Tag &a, const Tag &b);

/* Read update/<channel>.json and decide what it offers this build.
 *
 * allowSameVersion is what keeps a beta tester able to move *back*: on a
 * pre-release or an untagged development build any release that is not the one
 * this build was made from is offered, exactly like the manifest path did for a
 * non-default branch. A final build on the stable channel only ever moves
 * forward.
 *
 * reason carries the sentence for every non-Update answer, and every answer is
 * logged, so a session is readable afterwards.
 */
Result checkChannel(const QString &channel, const Tag &current, bool allowSameVersion, Pointer &out, QString &reason);

/* The address the pointer for a channel is read from - for the log, and for
 * the gate that proves no check leaves this repository. */
QString feedUrlFor(const QString &channel);

/* "windows-x64" and friends: the key of the archive this build must take. */
QString platformAssetKey();
} // namespace GitHubRelease
