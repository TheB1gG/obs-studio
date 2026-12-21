#include "MacUpdateThread.hpp"

#include <OBSApp.hpp>
#include <utility/WhatsNewInfoThread.hpp>

#include <qt-wrappers.hpp>

#include "moc_MacUpdateThread.cpp"

/* The channel a build falls back to when nothing was chosen, or when the chosen
 * one is not published. The channel list itself is built in
 * (OBSApp::GetBranches): this thread used to fetch it from
 * obsproject.com/update_studio/branches.json, and a server that names the
 * channels also names what a fork build may be pointed at. */
static const char *MAC_DEFAULT_BRANCH = "stable";

bool GetBranch(std::string &selectedBranch)
{
	const char *config_branch = config_get_string(App()->GetAppConfig(), "General", "UpdateBranch");
	if (!config_branch)
		return true;

	bool found = false;
	for (const UpdateBranch &branch : App()->GetBranches()) {
		if (branch.name != config_branch)
			continue;
		/* A channel that is found but disabled will just silently fall back to
		 * the default. But if the channel was removed entirely, the user should
		 * be warned, so leave this false *only* if the channel was removed. */
		found = true;

		if (branch.is_enabled) {
			selectedBranch = branch.name.toStdString();
		}
		break;
	}

	return found;
}

void MacUpdateThread::infoMsg(const QString &title, const QString &text)
{
	OBSMessageBox::information(App()->GetMainWindow(), title, text);
}

void MacUpdateThread::info(const QString &title, const QString &text)
{
	QMetaObject::invokeMethod(this, "infoMsg", Qt::BlockingQueuedConnection, Q_ARG(QString, title),
				  Q_ARG(QString, text));
}

void MacUpdateThread::run()
try {
	std::string branch = MAC_DEFAULT_BRANCH;
	const QString configured = QT_UTF8(config_get_string(App()->GetAppConfig(), "General", "UpdateBranch"));

	/* ----------------------------------- *
	 * Validate channel selection          */

	if (!GetBranch(branch)) {
		blog(LOG_WARNING, "update: the update channel '%s' is not published by this repository; using '%s'",
		     configured.toStdString().c_str(), branch.c_str());
		config_set_string(App()->GetAppConfig(), "General", "UpdateBranch", MAC_DEFAULT_BRANCH);
		info(QTStr("Updater.BranchNotFound.Title"), QTStr("Updater.BranchNotFound.Text"));
	}

	emit Result(QString::fromStdString(branch), manualUpdate);

} catch (std::string &text) {
	blog(LOG_WARNING, "%s: %s", __FUNCTION__, text.c_str());
}
