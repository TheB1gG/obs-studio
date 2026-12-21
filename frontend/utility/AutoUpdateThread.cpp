#include "AutoUpdateThread.hpp"
#include "ui_OBSUpdate.h"

#include <OBSApp.hpp>
#include <dialogs/OBSUpdate.hpp>
#include <utility/GitHubReleaseFeed.hpp>
#include <utility/update-helpers.hpp>

#include <qt-wrappers.hpp>

#include <QDesktopServices>
#include <QUrl>

#include <time.h>

#include "moc_AutoUpdateThread.cpp"

/* ------------------------------------------------------------------------ *
 *
 * The Windows update check of this fork.
 *
 * It asks the repository that built this program - and nobody else - what the
 * newest release of the chosen channel is, and then lets the person decide.
 * The three addresses this file used to hold (the channel list, the per-file
 * manifest and the updater binary) all lived on obsproject.com and were signed
 * with an obsproject key, so a fork build that asks them can be redirected by
 * somebody who does not build it. None of them is contacted any more.
 *
 * The release archive is not installed by this path yet: the answer to "an
 * update exists" is the release page, spoken out loud rather than a silent
 * download, until the in-place updater reads the archive.
 *
 * ------------------------------------------------------------------------ */

using namespace std;
using namespace GitHubRelease;

/* ------------------------------------------------------------------------ */

static Tag currentBuildTag()
{
	Tag current;
	current.major = LIBOBS_API_MAJOR_VER;
	current.minor = LIBOBS_API_MINOR_VER;
	current.patch = LIBOBS_API_PATCH_VER;
#if OBS_RELEASE_CANDIDATE > 0
	current.pre = QStringLiteral("rc");
	current.preNumber = OBS_RELEASE_CANDIDATE;
#elif OBS_BETA > 0
	current.pre = QStringLiteral("beta");
	current.preNumber = OBS_BETA;
#endif
	current.canonical = QStringLiteral("%1.%2.%3").arg(current.major).arg(current.minor).arg(current.patch);
	if (!current.pre.isEmpty())
		current.canonical += QStringLiteral("-%1%2").arg(current.pre).arg(current.preNumber);

	return current;
}

/* A build made from anything but a published release tag carries a commit, and
 * must be allowed to move in either direction: that is what lets a tester be
 * handed back the build that worked instead of being stuck on the one that
 * broke - the behaviour the manifest path gave a non-default branch. */
static bool currentIsPreRelease()
{
#if OBS_RELEASE_CANDIDATE > 0 || OBS_BETA > 0
	return true;
#else
	return std::char_traits<char>::length(OBS_COMMIT) > 0;
#endif
}

/* The notes arrive from the repository as plain text and are quoted into the
 * dialog as escaped text, never as markup to render: whatever the feed says is
 * content to display, not instructions to follow. */
static QString buildNotesHtml(const Pointer &pointer)
{
	QString text = QTStr("Updater.GitHub.Text");

	text += QStringLiteral("<p><b>%1</b> &rarr; <a href=\"%2\">%3</a></p>")
			.arg(pointer.tag.canonical, pointer.downloadUrl, pointer.assetName);

	if (!pointer.notes.isEmpty())
		text += QStringLiteral("<p>%1</p>").arg(pointer.notes.toHtmlEscaped().replace('\n', "<br/>"));

	if (pointer.sha256.isEmpty())
		text += QStringLiteral("<p><i>%1</i></p>").arg(QTStr("Updater.GitHub.NoChecksum"));
	else
		text += QStringLiteral("<p><i>%1</i><br/><tt>%2</tt></p>")
				.arg(QTStr("Updater.GitHub.Checksum"), pointer.sha256.toHtmlEscaped());

	return text;
}

/* A skip value an older build wrote was a packed integer, not a tag, so it can
 * never name a release again. Left alone it would be a version nobody skipped
 * that is never offered again - drop it and say so. */
static void dropLegacySkipVersion()
{
	const QString skipped = QT_UTF8(config_get_string(App()->GetAppConfig(), "General", "SkipUpdateVersion"));
	if (skipped.isEmpty() || skipped == QStringLiteral("0"))
		return;

	Tag parsed;
	if (parseTag(skipped, parsed))
		return;

	blog(LOG_INFO, "update: dropping the stored skipped version '%s', which names no release",
	     skipped.toStdString().c_str());
	config_set_string(App()->GetAppConfig(), "General", "SkipUpdateVersion", "");
}

/* ------------------------------------------------------------------------ */

void AutoUpdateThread::infoMsg(const QString &title, const QString &text)
{
	OBSMessageBox::information(App()->GetMainWindow(), title, text);
}

void AutoUpdateThread::info(const QString &title, const QString &text)
{
	QMetaObject::invokeMethod(this, "infoMsg", Qt::BlockingQueuedConnection, Q_ARG(QString, title),
				  Q_ARG(QString, text));
}

int AutoUpdateThread::queryUpdateSlot(bool localManualUpdate, const QString &text)
{
	OBSUpdate updateDlg(App()->GetMainWindow(), localManualUpdate, text);
	updateDlg.setReleasePageMode();
	return updateDlg.exec();
}

int AutoUpdateThread::queryUpdate(bool localManualUpdate, const QString &text)
{
	int ret = OBSUpdate::No;
	QMetaObject::invokeMethod(this, "queryUpdateSlot", Qt::BlockingQueuedConnection, Q_RETURN_ARG(int, ret),
				  Q_ARG(bool, localManualUpdate), Q_ARG(QString, text));
	return ret;
}

/* Opening a browser is a GUI operation and the check runs on its own thread, so
 * the request is made on the main thread and answered here. */
void AutoUpdateThread::openUrlSlot(const QString &url)
{
	if (!QDesktopServices::openUrl(QUrl(url, QUrl::TolerantMode)))
		blog(LOG_WARNING, "update: the desktop could not open '%s'", url.toStdString().c_str());
}

void AutoUpdateThread::openUrl(const QString &url)
{
	QMetaObject::invokeMethod(this, "openUrlSlot", Qt::BlockingQueuedConnection, Q_ARG(QString, url));
}

/* ------------------------------------------------------------------------ */

void AutoUpdateThread::run()
try {
	struct FinishedTrigger {
		inline ~FinishedTrigger() { QMetaObject::invokeMethod(App()->GetMainWindow(), "updateCheckFinished"); }
	} finishedTrigger;

	/* ----------------------------------- *
	 * resolve the channel                 */

	bool channelChanged = false;
	const QString configured = QT_UTF8(config_get_string(App()->GetAppConfig(), "General", "UpdateBranch"));
	const QString channel = normalizeChannel(configured, channelChanged);

	if (channelChanged) {
		blog(LOG_WARNING,
		     "update: the update channel '%s' is not published by this repository; "
		     "checking '%s' instead",
		     configured.toStdString().c_str(), channel.toStdString().c_str());
		config_set_string(App()->GetAppConfig(), "General", "UpdateBranch", QT_TO_UTF8(channel));
		if (manualUpdate)
			info(QTStr("Updater.BranchNotFound.Title"), QTStr("Updater.BranchNotFound.Text"));
	}

	/* ----------------------------------- *
	 * ask the repository                  */

	const Tag current = currentBuildTag();
	Pointer pointer;
	QString reason;
	const Result result = checkChannel(channel, current, currentIsPreRelease(), pointer, reason);

	switch (result) {
	case Result::Unavailable:
		/* Deliberately not the same answer as "nothing to offer": a person
		 * who asked by hand deserves to hear that the question could not be
		 * answered, not that there is no update. */
		blog(LOG_WARNING, "update: the feed of channel '%s' could not be read: %s",
		     channel.toStdString().c_str(), reason.toStdString().c_str());
		if (manualUpdate)
			info(QTStr("Updater.FeedUnavailable.Title"), QTStr("Updater.FeedUnavailable.Text").arg(reason));
		return;

	case Result::Rejected:
		blog(LOG_WARNING, "update: the feed of channel '%s' was refused: %s", channel.toStdString().c_str(),
		     reason.toStdString().c_str());
		if (manualUpdate)
			info(QTStr("Updater.FeedRejected.Title"), QTStr("Updater.FeedRejected.Text").arg(reason));
		return;

	case Result::Current:
		if (manualUpdate)
			info(QTStr("Updater.NoUpdatesAvailable.Title"), QTStr("Updater.NoUpdatesAvailable.Text"));
		return;

	case Result::Update:
		break;
	}

	/* ----------------------------------- *
	 * honour a skipped version            */

	dropLegacySkipVersion();
	const QString skipped = QT_UTF8(config_get_string(App()->GetAppConfig(), "General", "SkipUpdateVersion"));
	if (!manualUpdate && !repairMode && skipped == pointer.tag.canonical) {
		blog(LOG_INFO, "update: '%s' was skipped by the user before",
		     pointer.tag.canonical.toStdString().c_str());
		return;
	}

	/* ----------------------------------- *
	 * integrity repair is not expressible */

	if (repairMode) {
		/* Repair compared a hash of every installed file against the manifest
		 * of the release. A GitHub release carries one archive, so there is
		 * nothing to compare file by file until the in-place updater reads
		 * that archive: refuse, rather than run a scan that can only report
		 * failure. */
		info(QTStr("Updater.RepairUnavailable.Title"), QTStr("Updater.RepairUnavailable.Text"));
		return;
	}

	/* ----------------------------------- *
	 * query the user for the update       */

	const int queryResult = queryUpdate(manualUpdate, buildNotesHtml(pointer));

	if (queryResult == OBSUpdate::No) {
		if (!manualUpdate)
			config_set_int(App()->GetAppConfig(), "General", "LastUpdateCheck", (long long)time(nullptr));
		return;

	} else if (queryResult == OBSUpdate::Skip) {
		config_set_string(App()->GetAppConfig(), "General", "SkipUpdateVersion",
				  QT_TO_UTF8(pointer.tag.canonical));
		return;
	}

	/* Yes: the release page, where the archive and its notes are published.
	 * Installing from that archive is the next stage of this work. */
	openUrl(pointer.releaseUrl);

	if (!manualUpdate)
		config_set_int(App()->GetAppConfig(), "General", "LastUpdateCheck", (long long)time(nullptr));

} catch (string &text) {
	blog(LOG_WARNING, "%s: %s", __FUNCTION__, text.c_str());
}
