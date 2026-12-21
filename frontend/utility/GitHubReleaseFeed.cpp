#include "GitHubReleaseFeed.hpp"

#include <utility/RemoteTextThread.hpp>
#include <utility/update-helpers.hpp>

#include <qt-wrappers.hpp>

#include <util/base.h>

#include <QRegularExpression>

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

using namespace std;
using nlohmann::json;

/* The repository that publishes this fork, and the ref its pointer files are
 * read from. Both are configure-time knobs so a downstream build can name its
 * own repository without a line of code changing.
 *
 * HEAD is the default because GitHub resolves it to the repository's default
 * branch: publishing a new pointer then needs no client rebuild and bakes no
 * branch name into the binary. */
#ifndef UPDATE_GITHUB_OWNER
#define UPDATE_GITHUB_OWNER "TheB1gG"
#endif

#ifndef UPDATE_GITHUB_REPO
#define UPDATE_GITHUB_REPO "obs-studio"
#endif

#ifndef UPDATE_FEED_REF
#define UPDATE_FEED_REF "HEAD"
#endif

namespace GitHubRelease {

namespace {

/* How long a single check may take. The answer is a few hundred bytes served by
 * a CDN, so a slow answer means the network is gone - and the caller already
 * has a dialog open that somebody is waiting on. */
constexpr int feedTimeoutSec = 10;

/* Only a development harness sets this. It is named in the log on every fetch,
 * because a feed the user cannot see in the UI is still a request the session
 * makes (AGENTS 9.14: a value that is honoured has to be spoken). */
constexpr const char *feedOverrideEnv = "OBS_UPDATE_FEED_BASE";

string feedBase()
{
	const QByteArray overridden = qgetenv(feedOverrideEnv);
	if (!overridden.isEmpty()) {
		blog(LOG_WARNING, "update: the feed base is overridden by the environment: %s", overridden.constData());
		return overridden.toStdString();
	}

	return strprintf("https://raw.githubusercontent.com/%s/%s/%s/update", UPDATE_GITHUB_OWNER, UPDATE_GITHUB_REPO,
			 UPDATE_FEED_REF);
}

QString repositorySlug()
{
	return QString::fromLatin1(UPDATE_GITHUB_OWNER) + QLatin1Char('/') + QString::fromLatin1(UPDATE_GITHUB_REPO);
}

/* An asset name may only ever be a file name: the download address is built
 * from it, so a pointer that smuggles a path or a host in here would send the
 * client somewhere this repository never published. */
bool isPlainFileName(const QString &name)
{
	static const QRegularExpression pattern("^[A-Za-z0-9._+-]+$");
	return !name.isEmpty() && pattern.match(name).hasMatch();
}

/* Read the pointer of one channel. Every failure answers with the sentence that
 * says what happened, because the difference between "there is nothing here"
 * and "the question could not be answered" is the difference the user is told
 * about. */
bool readPointer(const QString &url, json &out, QString &reason)
{
	string body;
	string error;
	long responseCode = 0;

	const bool transferred = GetRemoteFile(QT_TO_UTF8(url), body, error, &responseCode, nullptr, "GET", nullptr,
					       std::vector<std::string>(), nullptr, feedTimeoutSec, false);

	if (!transferred) {
		reason = QStringLiteral("the request for %1 failed: %2").arg(url, QT_UTF8(error.c_str()));
		return false;
	}

	if (responseCode == 404) {
		reason = QStringLiteral("%1 does not exist (HTTP 404): this repository has not published that channel")
				 .arg(url);
		return false;
	}

	if (responseCode == 403 || responseCode == 429) {
		reason = QStringLiteral("%1 refused the request (HTTP %2): the host is rate limiting this address")
				 .arg(url)
				 .arg(static_cast<int>(responseCode));
		return false;
	}

	/* file:// is how the gate feeds a fixture pointer without a server or a
	 * network: that transport succeeds without ever carrying an HTTP status,
	 * so a zero means "no status", not "a wrong answer". Over https a zero
	 * never happens, and every other non-200 is still refused. */
	if (responseCode != 200 && responseCode != 0) {
		reason = QStringLiteral("%1 answered HTTP %2").arg(url).arg(static_cast<int>(responseCode));
		return false;
	}

	try {
		out = json::parse(body);
	} catch (json::exception &e) {
		reason = QStringLiteral("%1 is not readable as JSON (%2)").arg(url, QT_UTF8(e.what()));
		return false;
	}

	blog(LOG_INFO, "update: read %s (%d bytes, HTTP %d)", url.toStdString().c_str(), static_cast<int>(body.size()),
	     static_cast<int>(responseCode));
	return true;
}

/* A member of a JSON object read as a string. A member that is absent or null
 * answers false with an empty value; a member that is neither answers false
 * with wrongType set, so the caller refuses on it instead of acting on a value
 * that was never a string. */
bool stringMember(const json &object, const char *name, QString &value, bool &wrongType)
{
	value = QString();
	wrongType = false;

	if (!object.is_object() || !object.contains(name))
		return false;

	const json &member = object.at(name);
	if (member.is_null())
		return false;
	if (!member.is_string()) {
		wrongType = true;
		return false;
	}

	value = QString::fromUtf8(member.get<string>().c_str());
	return true;
}

} // namespace

QStringList channelNames()
{
	return {QStringLiteral("stable"), QStringLiteral("beta")};
}

bool isKnownChannel(const QString &channel)
{
	return channelNames().contains(channel);
}

QString normalizeChannel(const QString &channel, bool &changed)
{
	const QString wanted = channel.trimmed();

	if (wanted.isEmpty()) {
		/* Nothing was ever chosen: that is the default, not a removed
		 * channel, so it is not reported to the user as one. */
		changed = false;
		return QStringLiteral("stable");
	}

	changed = !isKnownChannel(wanted);
	return changed ? QStringLiteral("stable") : wanted;
}

bool parseTag(const QString &text, Tag &out)
{
	/* Anchored at both ends: a tag this expression accepts is a release this
	 * fork publishes. Anything else - a "test-deps-2026-11-28" tag, a feature
	 * tag, a suffix with no number - is not a release, whatever the feed says. */
	static const QRegularExpression full("^v?(\\d+)\\.(\\d+)\\.(\\d+)(?:-(beta|rc)(\\d+))?$");

	const QString tag = text.trimmed();
	const QRegularExpressionMatch match = full.match(tag);
	if (!match.hasMatch())
		return false;

	out.major = match.captured(1).toUInt();
	out.minor = match.captured(2).toUInt();
	out.patch = match.captured(3).toUInt();
	out.pre = match.captured(4);
	out.preNumber = out.pre.isEmpty() ? 0U : match.captured(5).toUInt();
	out.canonical = tag.startsWith(QLatin1Char('v')) ? tag.mid(1) : tag;

	return true;
}

bool tagAllowedForChannel(const Tag &tag, const QString &channel)
{
	if (channel == QStringLiteral("stable"))
		return tag.pre.isEmpty();

	/* The beta channel carries the pre-releases and, once one exists, the
	 * final release they graduated into. */
	return channel == QStringLiteral("beta");
}

int compareTags(const Tag &a, const Tag &b)
{
	if (a.major != b.major)
		return a.major < b.major ? -1 : 1;
	if (a.minor != b.minor)
		return a.minor < b.minor ? -1 : 1;
	if (a.patch != b.patch)
		return a.patch < b.patch ? -1 : 1;

	/* Same triple: a final release outranks every pre-release of it. */
	if (a.pre.isEmpty() != b.pre.isEmpty())
		return a.pre.isEmpty() ? 1 : -1;
	if (a.pre == b.pre)
		return a.preNumber == b.preNumber ? 0 : (a.preNumber < b.preNumber ? -1 : 1);

	/* Two pre-release kinds of one version: "beta" before "rc", which is also
	 * the order they are published in. */
	return a.pre < b.pre ? -1 : 1;
}

QString platformAssetKey()
{
#if defined(_WIN32)
#if defined(_M_ARM64) || defined(__aarch64__)
	return QStringLiteral("windows-arm64");
#else
	return QStringLiteral("windows-x64");
#endif
#elif defined(__APPLE__)
#if defined(__aarch64__)
	return QStringLiteral("macos-apple");
#else
	return QStringLiteral("macos-intel");
#endif
#elif defined(__linux__)
	return QStringLiteral("linux-x86_64");
#else
	return QString();
#endif
}

QString feedUrlFor(const QString &channel)
{
	return QT_UTF8(feedBase().c_str()) + QLatin1Char('/') + channel + QStringLiteral(".json");
}

Result checkChannel(const QString &channel, const Tag &current, bool allowSameVersion, Pointer &out, QString &reason)
{
	out = Pointer();

	const QString url = feedUrlFor(channel);
	json pointer;
	if (!readPointer(url, pointer, reason))
		return Result::Unavailable;

	bool wrongType = false;

	QString offered;
	stringMember(pointer, "channel", offered, wrongType);
	offered = offered.trimmed();

	if (wrongType || offered.isEmpty()) {
		reason = QStringLiteral("%1 names no channel").arg(url);
		return Result::Rejected;
	}

	if (offered != channel) {
		reason = QStringLiteral("%1 is the pointer of channel '%2', not of '%3'").arg(url, offered, channel);
		return Result::Rejected;
	}

	QString tagged;
	stringMember(pointer, "tag", tagged, wrongType);
	tagged = tagged.trimmed();

	if (wrongType) {
		reason = QStringLiteral("%1 carries a 'tag' that is not a string").arg(url);
		return Result::Rejected;
	}

	if (tagged.isEmpty()) {
		/* The honest answer of a channel with nothing published on it: not an
		 * error, and nothing to nag the user about. */
		reason = QStringLiteral("channel '%1' carries no release yet").arg(channel);
		blog(LOG_INFO, "update: %s", reason.toStdString().c_str());
		return Result::Current;
	}

	if (!parseTag(tagged, out.tag)) {
		reason = QStringLiteral("the tag '%1' of %2 is not a release this fork publishes "
					"(expected 31.1.2, 31.1.2-beta7 or 31.1.2-rc2)")
				 .arg(tagged, url);
		return Result::Rejected;
	}

	if (!tagAllowedForChannel(out.tag, channel)) {
		reason =
			QStringLiteral("the tag '%1' is not a release of channel '%2'").arg(out.tag.canonical, channel);
		return Result::Rejected;
	}

	const QString assetKey = platformAssetKey();
	if (assetKey.isEmpty()) {
		reason = QStringLiteral("this platform has no archive key in the update feed");
		return Result::Rejected;
	}

	const json assets = (pointer.contains("assets") && pointer.at("assets").is_object()) ? pointer.at("assets")
											     : json::object();

	stringMember(assets, QT_TO_UTF8(assetKey), out.assetName, wrongType);
	out.assetName = out.assetName.trimmed();

	if (wrongType || out.assetName.isEmpty()) {
		reason = QStringLiteral("the release '%1' names no %2 archive in its 'assets' object")
				 .arg(out.tag.canonical, assetKey);
		return Result::Rejected;
	}

	if (!isPlainFileName(out.assetName)) {
		reason = QStringLiteral("the archive name '%1' of the release '%2' is not a plain file name")
				 .arg(out.assetName, out.tag.canonical);
		return Result::Rejected;
	}

	out.channel = channel;
	out.releaseUrl =
		QStringLiteral("https://github.com/%1/releases/tag/%2").arg(repositorySlug(), out.tag.canonical);
	out.downloadUrl = QStringLiteral("https://github.com/%1/releases/download/%2/%3")
				  .arg(repositorySlug(), out.tag.canonical, out.assetName);

	stringMember(pointer, "notes", out.notes, wrongType);
	stringMember(pointer, "sha256", out.sha256, wrongType);

	const int order = compareTags(out.tag, current);
	if (order == 0) {
		reason = QStringLiteral("channel '%1' points at '%2', which is the version this build already is")
				 .arg(channel, out.tag.canonical);
		blog(LOG_INFO, "update: %s", reason.toStdString().c_str());
		return Result::Current;
	}

	if (!allowSameVersion && order < 0) {
		reason = QStringLiteral("channel '%1' points at '%2', which is older than this build")
				 .arg(channel, out.tag.canonical);
		blog(LOG_INFO, "update: %s", reason.toStdString().c_str());
		return Result::Current;
	}

	if (out.sha256.trimmed().isEmpty()) {
		blog(LOG_INFO,
		     "update: the archive '%s' names no digest and the feed is unsigned: "
		     "the release page is offered, so a person decides",
		     out.assetName.toStdString().c_str());
	}

	blog(LOG_INFO, "update: channel '%s' offers '%s' (%s)", channel.toStdString().c_str(),
	     out.tag.canonical.toStdString().c_str(), out.downloadUrl.toStdString().c_str());

	return Result::Update;
}
} // namespace GitHubRelease
