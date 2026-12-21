#include "OBSAbout.hpp"

#include <widgets/OBSBasic.hpp>

#include <utility/ForkLinks.hpp>

#include <qt-wrappers.hpp>

#include "moc_OBSAbout.cpp"

extern bool steam;

OBSAbout::OBSAbout(QWidget *parent) : QDialog(parent), ui(new Ui::OBSAbout)
{
	setWindowFlags(windowFlags() & ~Qt::WindowContextHelpButtonHint);

	ui->setupUi(this);

	QString bitness;

	if (sizeof(void *) == 4)
		bitness = " (32 bit)";
	else if (sizeof(void *) == 8)
		bitness = " (64 bit)";

	QString ver = obs_get_version_string();

	ui->version->setText(ver + bitness);

	ui->contribute->setText(QTStr("About.Contribute"));

	if (steam) {
		delete ui->donate;
	} else {
		/* Upstream's donate link goes to obsproject.com/contribute, which is upstream's
		 * funding page: a fork build pointing a user at it asks them to fund the wrong
		 * project. The destination is the fork's own repository until it has a sponsor
		 * page of its own (utility/ForkLinks.hpp). */
		ui->donate->setText(
			QString("&nbsp;&nbsp;<a href='%1'>%2</a>").arg(FORK_DONATE_URL, QTStr("About.Donate")));
		ui->donate->setTextInteractionFlags(Qt::TextBrowserInteraction);
		ui->donate->setOpenExternalLinks(true);
	}

	ui->getInvolved->setText(
		QString("&nbsp;&nbsp;<a href='%1'>%2</a>").arg(FORK_CONTRIBUTE_URL, QTStr("About.GetInvolved")));
	ui->getInvolved->setTextInteractionFlags(Qt::TextBrowserInteraction);
	ui->getInvolved->setOpenExternalLinks(true);

	ui->about->setText("<a href='#'>" + QTStr("About") + "</a>");
	ui->authors->setText("<a href='#'>" + QTStr("About.Authors") + "</a>");
	ui->license->setText("<a href='#'>" + QTStr("About.License") + "</a>");

	ui->name->setProperty("class", "text-heading");
	ui->version->setProperty("class", "text-large");
	ui->about->setProperty("class", "bg-base");
	ui->authors->setProperty("class", "bg-base");
	ui->license->setProperty("class", "bg-base");
	ui->info->setProperty("class", "");

	connect(ui->about, &ClickableLabel::clicked, this, &OBSAbout::ShowAbout);
	connect(ui->authors, &ClickableLabel::clicked, this, &OBSAbout::ShowAuthors);
	connect(ui->license, &ClickableLabel::clicked, this, &OBSAbout::ShowLicense);

	/* Fork build: the About box carries no remote content.
	 *
	 * Upstream fetched https://obsproject.com/patreon/about-box.json every time this dialog
	 * opened and painted the answer as HTML, so a page owned by obsproject.com decided what a
	 * local dialog said — its sponsors, its wording, its links, and whatever markup it
	 * returned that day. A fork build is not sponsored by that page and has no say over it,
	 * and rendering a third party's HTML inside the app is an attack surface nobody asked
	 * for. The page now speaks from strings this binary carries (see ShowAbout), and opening
	 * it puts nothing on the network. */
	ShowAbout();
}

void OBSAbout::ShowAbout()
{
	/* The fork's own identity and where its releases live: the two facts the upstream
	 * patron list used to crowd out. */
	const QString text =
		QString("<h1>%1</h1><p>%2</p><p><a href=\"%3\">%4</a></p>")
			.arg(QTStr("About.ForkTitle"), QTStr("About.ForkNote"), FORK_REPO_URL, FORK_REPO_DISPLAY);

	ui->textBrowser->setHtml(text);
}

void OBSAbout::ShowAuthors()
{
	std::string path;
	QString error = QTStr("About.Error").arg(FORK_REPO_URL "/blob/master/AUTHORS");

#ifdef __APPLE__
	if (!GetDataFilePath("AUTHORS", path)) {
#else
	if (!GetDataFilePath("authors/AUTHORS", path)) {
#endif
		ui->textBrowser->setPlainText(error);
		return;
	}

	ui->textBrowser->setPlainText(QString::fromStdString(path));

	BPtr<char> text = os_quick_read_utf8_file(path.c_str());

	if (!text || !*text) {
		ui->textBrowser->setPlainText(error);
		return;
	}

	ui->textBrowser->setPlainText(QT_UTF8(text));
}

void OBSAbout::ShowLicense()
{
	std::string path;
	QString error = QTStr("About.Error").arg(FORK_REPO_URL "/blob/master/COPYING");

	if (!GetDataFilePath("license/gplv2.txt", path)) {
		ui->textBrowser->setPlainText(error);
		return;
	}

	BPtr<char> text = os_quick_read_utf8_file(path.c_str());

	if (!text || !*text) {
		ui->textBrowser->setPlainText(error);
		return;
	}

	ui->textBrowser->setPlainText(QT_UTF8(text));
}
