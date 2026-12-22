#include "OBSBasicSettings.hpp"
#include "OBSBasicSettings_Sections.hpp"

#include <properties-view.hpp>
#include <utility/EncoderPool.hpp>
#include <utility/GoLiveAPI_CensoredJson.hpp>
#include <utility/GoLiveAPI_Network.hpp>
#include <utility/GoLiveAPI_PostData.hpp>
#include <utility/GoLiveConfigCache.hpp>
#include <utility/MultitrackVideoError.hpp>
#include <utility/MultitrackVideoOutput.hpp>
#include <widgets/OBSBasic.hpp>

#include <nlohmann/json.hpp>

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QStandardItemModel>
#include <QCursor>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFile>
#include <QFormLayout>
#include <QGridLayout>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMetaObject>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QSignalBlocker>
#include <QSharedPointer>
#include <QSpinBox>
#include <QTimer>
#include <QThreadPool>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

/* Defined in MultitrackVideoOutput.cpp and declared the same way GoLiveAPI_Network.cpp declares it: the answer
 * says how a pooled task posts its result back to the dialog - queued when the task runs on a worker, direct
 * when it is already on the UI thread. A posted call is discarded with its receiver, which is what makes a
 * fetch that lands after the dialog closed harmless. */
Qt::ConnectionType BlockingConnectionTypeFor(QObject *object);

/* The two entry-text formatters, at file scope and declared in OBSBasicSettings.hpp: the destination card's
 * provider row and the encoder-definition pane's shape row say a size and a frame rate with the same words, and
 * a definition, a track row and a provider rendition name one picture (AGENTS 9.14: one mechanism per
 * computation). They used to be static inside the anonymous namespace below, which made them invisible to the
 * other file - and the header declaration then sat beside an internal definition of the same name, which MSVC
 * answers with C2668 "ambiguous overload" at the call site (measured 2026-11-24, the first build of round 66). */

/* The frame rate of a decimator entry, for the eye: 60000/1001 is 59.94 and not 59.940059, and 30/1 is 30
 * and not 30.000 - the decimals the fraction needs stay and the rest go, so the ladder of a 60 fps session
 * reads 60, 30, 15, 7, 3, which is what libobs produces by dividing the frame-rate numerator by powers of two
 * (the frame-rate divisor of an encoder delivers exactly those rates).
 *
 * The zeros are trimmed AFTER the decimal point only, and the point goes with them: trimming the whole string
 * eats an integer's own zeros, and the first cut of this function printed the ladder as 6, 3, 15, 7, 3, 1 -
 * 60 became "6" and 30 became "3", in the field and in the sentence under it alike. */
QString FpsEntryText(int num, int den)
{
	if (den <= 0)
		den = 1;
	QString text = QString::number(double(num) / double(den), 'f', 3);
	const qsizetype dot = text.indexOf(QLatin1Char('.'));
	if (dot < 0)
		return text;
	qsizetype end = text.size();
	while (end > dot + 1 && text.at(end - 1) == QLatin1Char('0'))
		end--;
	if (end == dot + 1)
		end = dot; /* "30." is 30, point and all */
	text.truncate(end);
	return text;
}

/* One size, written the way the field shows it and the way the claim stores it: "1920x1080". */
QString SizeEntryText(long long width, long long height)
{
	return QStringLiteral("%1x%2").arg(width).arg(height);
}

namespace {

/* A label that answers a left click with a callback. The def summary uses it to list what its count
 * counts (D12 = (c)): no signal, because a class local to this file is not moc-compiled, so the hook is
 * a plain function. */
class ClickableLabel : public ElidedLabel {
public:
	std::function<void()> onClick;

protected:
	void mouseReleaseEvent(QMouseEvent *event) override
	{
		if (event->button() == Qt::LeftButton && onClick)
			onClick();
		ElidedLabel::mouseReleaseEvent(event);
	}
};

/* Grey out a rendition picker's head entry - index 0, the one whose data is empty. The head carries the
 * card's rendition set as a heading, so it stays **readable** on a row that is not allowed to choose it: a
 * QComboBox owns a QStandardItemModel, and the item's flags are the supported way to say "this line is not a
 * selection" without hiding the text the closed control would otherwise lose (AGENTS 9.2: unavailable is
 * stated, never made invisible). */
static void DisableComboHead(QComboBox *pick)
{
	auto *model = qobject_cast<QStandardItemModel *>(pick->model());
	if (!model)
		return;
	QStandardItem *head = model->item(0);
	if (!head)
		return;
	head->setFlags(head->flags() & ~(Qt::ItemIsEnabled | Qt::ItemIsSelectable));
}

/* The private def a card gets when it needs a video definition of its own. The work is the model's
 * (StreamingDestinations::seedVideoDefFromProfile), because the load pass repairs a card that names none with
 * the same seed and the two must not be able to disagree about what "an encoder of its own" means
 * (AGENTS 9.14). The def is seeded from the profile's own streaming encoder - the codec and the settings it
 * streams with today - so the first thing the card encodes on its own is exactly what it encoded before, and
 * every field of it is editable from the card from then on. The card's bitrate override, when it carries one,
 * lands in the seed the way the D11 migration does. False when the profile has no stream encoder to seed
 * from: a def with no codec would be a lie, so the action says why instead of doing nothing silently. */
static bool createPrivateVideoDef(StreamingDestinations &dests, const std::string &name, long long kbps,
				  std::string *newId)
{
	const auto seeded = dests.seedVideoDefFromProfile(name + " video", kbps);
	if (!seeded)
		return false;

	if (newId)
		*newId = *seeded;
	return true;
}

/* Select a stored socket-option value in one of the RTMP plugin's two lists, keeping a value the list no longer
 * holds visible as itself. An adapter that went away since the profile was written has to be shown as the address
 * the card will still ask for - and written back unchanged by the next Apply - rather than being replaced by
 * whatever the list happens to start with, which is what a plain setCurrentText would do. The Advanced page solves
 * the same problem with SetInvalidValue on its own two combos; the two surfaces share the plugin's list, so they
 * share this rule too (AGENTS 9.14). Empty means the plugin's own "default" entry. */
static void SetNetworkComboValue(QComboBox *combo, const QString &value)
{
	if (!combo)
		return;

	const QString wanted = value.isEmpty() ? QStringLiteral("default") : value;
	const int match = combo->findData(wanted);
	if (match >= 0) {
		combo->setCurrentIndex(match);
		return;
	}

	combo->addItem(wanted, wanted);
	combo->setCurrentIndex(combo->count() - 1);
}

/* U6: how far one def has drifted from what the profile streams with - the count of top-level
 * settings keys whose value differs from the profile's encoder, or that exist on only one side. The
 * card prints the number, so a card that started as a copy of the profile reads "same settings"
 * until somebody edits it; 0 is the no-drift answer, not an error. */
static long long defSettingsDiffCount(const EncoderDef &def, const StreamingDestinations &dests)
{
	const auto seed = dests.profileStreamEncoder();
	if (!seed || seed->type.empty())
		return 0;

	long long count = 0;
	for (const auto &kv : def.settings.items()) {
		auto it = seed->settings.find(kv.key());
		if (it == seed->settings.end() || *it != kv.value())
			count++;
	}
	for (const auto &kv : seed->settings.items()) {
		if (def.settings.find(kv.key()) == def.settings.end())
			count++;
	}
	return count;
}

/* SizeEntryText and FpsEntryText moved to file scope in round 66 (they sit above this namespace): the
 * encoder-definition pane's shape row builds the same entry text, so the pair is declared in
 * OBSBasicSettings.hpp and defined once, here. An anonymous-namespace definition is a second, unreachable
 * function next to the declared one, and MSVC answers the call in the other file with C2668 ambiguity. */

/* The line under the "Maximum Video Resolution" row, written from the row's own state: Auto names the
 * session's picture and rate, a claim names the card's. A pair of fields with no sentence under them leaves
 * the user to guess which of the two numbers the provider sees (AGENTS 9.14), and the session's numbers move
 * while the dialog is open - so the sentence is built by a function, called at build time AND on every
 * restatement (RefreshDestinationLadderState), never captured once.
 *
 * `claim_state` is the judgement FollowStaleMaxResClaim made about the claim (its ledger name - the same
 * string the probe prints, so the widget and the test read one currency). A claim that no longer matches the
 * session is said apart from one that matches it, and a claim the card just repaired says so: the number in
 * the field changed under the user, and a silent repair is the §9.14 lie this function exists to avoid. */
static QString MaxResInfoText(bool on, const QString &session_size, const QString &session_fps,
			      const QString &claim_size, const QString &claim_fps,
			      const QString &claim_state = QString())
{
	if (on)
		return QTStr("Basic.Settings.Stream.Destinations.Mtv.MaxRes.Info.Auto")
			.arg(session_size)
			.arg(session_fps);
	if (claim_state == QLatin1String("followed"))
		return QTStr("Basic.Settings.Stream.Destinations.Mtv.MaxRes.Info.ClaimFollowed")
			.arg(claim_size, claim_fps, session_size, session_fps);
	if (claim_state == QLatin1String("chosen") && (claim_size != session_size || claim_fps != session_fps))
		return QTStr("Basic.Settings.Stream.Destinations.Mtv.MaxRes.Info.ClaimStale")
			.arg(claim_size, claim_fps, session_size, session_fps);
	return QTStr("Basic.Settings.Stream.Destinations.Mtv.MaxRes.Info.Claim").arg(claim_size).arg(claim_fps);
}

/* The provenance stamp of a picture claim: the size and rate text the row itself shows, joined with the rate.
 *
 * WHY THE CLAIM NEEDS IT. The staging closures are the only writers of
 * [Stream-<id>] MultitrackVideoRequestCanvas*, so every stored claim looks like a decision - yet un-ticking
 * Auto leaves the field showing the SESSION it had been reporting, and the next commit of that field turns
 * the canvas of the moment into the card's claim. When the profile's [Video] section then moves by some
 * route the app never sees - the .ini edited, the profile copied in, another machine - the card keeps
 * claiming the old picture, the request carries it, and the provider answers with a ladder for a stream that
 * does not exist (measured 2026-12-07: [Stream-a] held 3840x2160 with Auto off while the profile ran
 * BaseCX=1280 BaseCY=720). The stamp is what separates the copy from the choice: a claim equal to its own
 * stamp was copied, and a copy whose session is gone is nobody's decision.
 *
 * One format, written and read here - a second formatter beside these lines is how a comparison starts
 * answering a question its writer never asked (AGENTS 9.14). */
/* The one format of a stamp: the size text the row shows, '@', the rate text it shows. Written by the staging
 * closures, composed by the follow, and split by the comparison - three readers, one writer of the shape
 * (AGENTS 9.14: one mechanism per computation). */
static QString MaxResStampText(const QString &size, const QString &rate)
{
	return QStringLiteral("%1@%2").arg(size, rate);
}

static QString MaxResSessionStamp(long long width, long long height, long long fps_num, long long fps_den)
{
	if (width <= 0 || height <= 0 || fps_num <= 0)
		return QString();
	return MaxResStampText(SizeEntryText(width, height),
			       FpsEntryText(static_cast<int>(fps_num), static_cast<int>(fps_den > 0 ? fps_den : 1)));
}

/* The same stamp for the session that is RUNNING - read from libobs, never from the Video page's widgets,
 * which hold staged edits that are not the canvas (the rule round 111 fixed for the two dropdowns). Empty
 * when no mix exists to answer from: "I could not read it" must never become "it changed". */
static QString MaxResLiveSessionStamp()
{
	obs_video_info live = {};
	if (!obs_get_video_info(&live))
		return QString();
	return MaxResSessionStamp(static_cast<long long>(live.base_width), static_cast<long long>(live.base_height),
				  static_cast<long long>(live.fps_num), static_cast<long long>(live.fps_den));
}

/* The two lists the "Maximum Video Resolution" row offers, and the sentence under it.
 *
 * All three answer one question - what can this session be asked for - and its answer is the canvas and rate
 * that are **running**, which move while the dialog is open: the Video page's Apply runs
 * OBSBasic::ResetVideo(). The row used to read the session once, where it was built, and kept offering the
 * ceiling it opened with (the report of 2026-12-07: the canvas went 1280x720 -> 3840x2160 and the dropdown
 * still stopped at 1280x720, so a 4K ladder could not be picked without typing it). So the lists and the
 * sentence have one writer each, called by the card's build AND by its restatement - never a second copy of
 * the halving or the decimator beside it (AGENTS 9.1: one read, one owner, all the widgets that answer that
 * one question; 9.14: one mechanism per computation).
 *
 * They follow an Apply and nothing else. A keystroke on the Video page is not a canvas change: that tab holds
 * staged edits, and the row asks about the picture that runs - the same read the Go-Live request itself makes.
 *
 * `shown` is the text the field carries afterwards; an empty `shown` keeps whatever the field holds, which is
 * what a row under the user's finger needs - the restatement also runs on an endpoint edit, and wiping a
 * half-typed claim would be a worse bug than the one these fix. A refill that changes nothing touches nothing:
 * the list is compared before it is written, so a card whose canvas has not moved keeps its widgets - and
 * their caret, their selection and their signals - exactly as they were. */
static void ApplyComboEntries(QComboBox *combo, QStringList want, const QString &shown)
{
	const QString keep = shown.isEmpty() ? combo->currentText() : shown;
	if (!keep.isEmpty() && !want.contains(keep))
		want << keep; /* a claim the user typed or picked stays reachable in the list it came from */

	QStringList have;
	for (int i = 0; i < combo->count(); i++)
		have << combo->itemText(i);
	if (have == want && combo->currentText() == keep)
		return;

	/* The row stages on textActivated and on the line edit's editingFinished, neither of which a
	 * programmatic clear/add/set emits - the blocker is the belt, so a refill can never be mistaken for
	 * the user picking a value and staging it (and never dials the provider, whose asks this page
	 * budgets: AGENTS 9.14). */
	const QSignalBlocker block(combo);
	combo->clear();
	combo->addItems(want);
	combo->setCurrentText(keep);
}

/* The sizes one canvas offers: the canvas itself, then its height halved down - the ladders a session of that
 * picture can really deliver. */
static void FillMaxResSizeEntries(QComboBox *combo, int canvasW, int canvasH, const QString &shown)
{
	if (!combo)
		return;

	QStringList want;
	if (canvasW > 0 && canvasH > 0)
		want << SizeEntryText(canvasW, canvasH);
	for (const int height : {2160, 1440, 1080, 720, 360, 240, 160}) {
		if (canvasH <= 0 || height >= canvasH)
			continue;
		/* static_cast, not `long long(...)`: a multi-word type name in a functional cast is not
		 * valid C++ - MSVC parses it, gcc and clang answer "expected primary-expression before
		 * 'long'" (measured on this batch's Linux parity build, 2026-11-23). */
		long long width = (static_cast<long long>(canvasW) * height) / canvasH;
		if (width % 2)
			width += 1; /* a size the scalers and the muxers agree on */
		const QString entry = SizeEntryText(width, height);
		if (!want.contains(entry))
			want << entry;
	}
	ApplyComboEntries(combo, std::move(want), shown);
}

/* The rates one session frame rate offers: the frame-rate decimator, because libobs divides the numerator by
 * powers of two, which is what an encoder with a frame-rate divisor delivers. */
static void FillMaxResFpsEntries(QComboBox *combo, int fpsNum, int fpsDen, const QString &shown)
{
	if (!combo)
		return;
	if (fpsDen <= 0)
		fpsDen = 1;

	QStringList want;
	for (int divisor = 1; divisor <= 64; divisor *= 2) {
		const int num = fpsNum / divisor;
		if (num <= 0 || num < fpsDen)
			break; /* below one frame a second the entry is noise, not a rate */
		const QString entry = FpsEntryText(num, fpsDen);
		if (!want.contains(entry))
			want << entry;
	}
	ApplyComboEntries(combo, std::move(want), shown);
}

/* The row's one writer: what the two fields offer, whether they are open for editing, and the line that says
 * what the provider is being told. All of it comes from one read of the running session and not from the Video
 * page's widgets: those hold staged edits that are not the live session. The row is a promise about what goes
 * out, so a session that moved underneath it has to be answered with the numbers that now run (AGENTS 9.14).
 *
 * The card's build and the card's restatement both call this - which is the whole point: the two used to
 * disagree, because the build captured the canvas into the closure that wrote the sentence.
 *
 * `claimSize`/`claimFps` are the card's own claim, or empty when the card holds none. What the two fields then
 * display follows the tick, which is the row's whole meaning: ticked, the field reports the session (a claim
 * the card still holds wins, exactly as the build decides it); unticked, the field is the user's claim and is
 * never rewritten here - a restatement also runs on an endpoint edit, and wiping a half-typed value would be a
 * worse bug than the one this fixes. */
static void RestateMaxResRow(QCheckBox *autoBox, QComboBox *sizeBox, QComboBox *fpsBox, QLabel *info,
			     const QString &claimSize, const QString &claimFps, const QString &claimState = QString())
{
	if (!autoBox)
		return;

	obs_video_info live = {};
	const bool have = obs_get_video_info(&live);
	const QString session_size = (have && live.base_width > 0) ? SizeEntryText(live.base_width, live.base_height)
								   : QStringLiteral("?");
	const QString session_fps = (have && live.fps_num > 0)
					    ? FpsEntryText(int(live.fps_num), live.fps_den ? int(live.fps_den) : 1)
					    : QStringLiteral("?");

	const bool auto_on = autoBox->isChecked();
	if (sizeBox)
		sizeBox->setEnabled(!auto_on);
	if (fpsBox)
		fpsBox->setEnabled(!auto_on);

	/* With no mix there is nothing to answer from (obs_get_video_info failed), and the lists the card was
	 * built with are the honest state - emptying them would take the row's offers away on a read that
	 * simply could not be made. */
	if (have) {
		/* Auto reports the picture that runs. A stored claim behind Auto is not what the request
		 * carries, so it must not masquerade as the session in the field. Without Auto the field is
		 * the claim, and a repaired claim has to appear as it was repaired - leaving the old text
		 * while the staged key moved is the same drift in the other direction (AGENTS 9.14). */
		const QString shown_size = auto_on ? session_size : (claimSize.isEmpty() ? session_size : claimSize);
		const QString shown_fps = auto_on ? session_fps : (claimFps.isEmpty() ? session_fps : claimFps);
		FillMaxResSizeEntries(sizeBox, int(live.base_width), int(live.base_height), shown_size);
		FillMaxResFpsEntries(fpsBox, int(live.fps_num), live.fps_den ? int(live.fps_den) : 1, shown_fps);
	}

	if (!info)
		return;
	info->setText(MaxResInfoText(auto_on, session_size, session_fps, sizeBox ? sizeBox->currentText() : QString(),
				     fpsBox ? fpsBox->currentText() : QString(), claimState));
}

/* A disabled destination stays fully interactive (its buttons must still work), so it is dimmed with an
 * opacity effect instead of setEnabled(false). */
void DimBlockIfNeeded(QWidget *block, bool dim)
{
	if (!dim && !block->graphicsEffect())
		return;

	auto effect = new QGraphicsOpacityEffect(block);
	effect->setOpacity(dim ? 0.55 : 1.0);
	block->setGraphicsEffect(effect);
}

/* The providers libobs ships, complete and sorted. The Stream settings page offers a curated short list with
 * a "show all" entry, but a second destination is by nature an endpoint that list was not picked for, so the
 * card goes straight to everything the rtmp-services plugin knows about. */
QStringList CommonServiceProviders()
{
	QStringList names;

	obs_properties_t *props = obs_get_service_properties("rtmp_common");
	if (!props)
		return names;

	OBSDataAutoRelease settings = obs_data_create();
	obs_data_set_bool(settings, "show_all", true);
	if (obs_property_t *show_all = obs_properties_get(props, "show_all"))
		obs_property_modified(show_all, settings);

	if (obs_property_t *services = obs_properties_get(props, "service")) {
		const size_t count = obs_property_list_item_count(services);
		for (size_t i = 0; i < count; i++) {
			const char *name = obs_property_list_item_string(services, i);
			if (name && *name)
				names << QString::fromUtf8(name);
		}
	}

	obs_properties_destroy(props);
	names.sort(Qt::CaseInsensitive);
	return names;
}

/* The ingest address and protocol a provider uploads to. libobs answers in two places: the settings object
 * gets the protocol, and the provider's list of ingests is a *list property* whose first entry is the default
 * - which is what the removed Stream settings page preselected in its server combo (UpdateServerList went
 * with that page; the card here builds its own list from this). A provider with
 * no fixed ingest comes back empty, and then the key alone says where the stream goes. */
struct ProviderIngest {
	QString server;
	QString protocol;
};

ProviderIngest ResolveProviderIngest(const QString &provider)
{
	ProviderIngest out;
	if (provider.isEmpty())
		return out;

	obs_properties_t *props = obs_get_service_properties("rtmp_common");
	if (!props)
		return out;

	OBSDataAutoRelease settings = obs_data_create();
	obs_data_set_string(settings, "service", QT_TO_UTF8(provider));
	if (obs_property_t *services = obs_properties_get(props, "service"))
		obs_property_modified(services, settings);

	if (const char *protocol = obs_data_get_string(settings, "protocol"))
		out.protocol = QString::fromUtf8(protocol);
	if (const char *server = obs_data_get_string(settings, "server"))
		out.server = QString::fromUtf8(server);

	if (out.server.isEmpty()) {
		if (obs_property_t *servers = obs_properties_get(props, "server")) {
			const char *first = obs_property_list_item_string(servers, 0);
			if (first && *first)
				out.server = QString::fromUtf8(first);
		}
	}

	obs_properties_destroy(props);
	return out;
}

/* The states a card's endpoint can be in, and the values stored in the profile's endpoint_choice key.
 * NotConfigured, KnownProvider and CustomServer are the three the combo offers. ProfileDefault is not one of
 * them: it is the state of the destination imported from the single-service layout, which follows the profile's
 * service.json and owns no service_<id>.json - a backwards-compatibility fact about where the values come from,
 * not a choice a user makes. The card therefore shows that destination as the entry describing the same
 * connection (the provider entry when the profile's service names a provider, the own-server entry when the
 * profile is on custom), and the value stays stored and read for the profiles that were written with it. */
enum class EndpointChoice : int {
	NotConfigured = 0,
	ProfileDefault, /* the import's state: read and stored, never offered in the combo */
	CustomServer,
	KnownProvider,
};

} // namespace

void OBSBasicSettings::SetupDestinationsPage()
{
	destinationsPageLayout = ui->destinationsPageLayout;
	/* The page lives in a scroll area whose viewport measured 678 px (dialog 981x730), and its content at
	 * four destinations measured 687 px - the fold by 9 px. The margins and the spacing are what a page of
	 * cards can spare: 2 px of top margin and 9 of bottom buy nothing, and 6 px between cards that are
	 * separated by their own frame reads as a gap. Every pixel here is against a measured number. */
	destinationsPageLayout->setContentsMargins(9, 0, 9, 4);
	destinationsPageLayout->setSpacing(4);

	/* The group box title already names this surface, so the paragraph that used to sit under it becomes the
	 * group's tooltip: the explanation is still there, it just stops eating two lines of the Output tab. */
	ui->advOutDestinationsGroup->setToolTip(QTStr("Basic.Settings.Stream.Destinations.Desc"));

	/* The title repeats the tab it sits on - the tab strip already says "Streaming" - and its row costs the
	 * page 20 px of a 645 px viewport whose content measured 656 px with all four destinations shut. The
	 * words go where they still work: the region's accessible name (a QGroupBox with no title has no
	 * accessible group name, so removing the row without that would be an accessibility regression paid by
	 * 20 px) and the tooltip. */
	ui->advOutDestinationsGroup->setAccessibleName(QTStr("Basic.Settings.Stream.Destinations"));
	ui->advOutDestinationsGroup->setTitle(QString());

	/* One bar at the top rather than a button at the bottom of a list: what you reach for first is the thing
	 * that has to be easiest to find, and the running total belongs next to it, not under a scroll. */
	auto bar = new QHBoxLayout;
	addDestinationButton = new QPushButton(QTStr("Basic.Settings.Stream.Destinations.Add"));
	connect(addDestinationButton, &QPushButton::clicked, this, &OBSBasicSettings::AddDestination);
	bar->addWidget(addDestinationButton);
	bar->addStretch();
	destinationsTotalBitrateLabel = new QLabel;
	/* Named for the probe (AGENTS 8 rule 4): the page's combined upload is the number a user checks the
	 * cards against, so a case has to be able to ask the label what it says. */
	destinationsTotalBitrateLabel->setObjectName("destinationsTotalBitrate");
	destinationsTotalBitrateLabel->setToolTip(QTStr("Basic.Settings.Stream.Destinations.TotalUpload.ToolTip"));
	bar->addWidget(destinationsTotalBitrateLabel);
	destinationsPageLayout->addLayout(bar);

	/* One keyframe interval for the whole tab, stated once (EncoderPool.hpp). Encoder sharing keys on the
	 * grid - `rendition_identity` puts the interval into a rendition's identity - so a session whose encoders
	 * each carry the provider's, a definition's, or the plugin's own interval pays for one encode session
	 * per interval. This row sets it for every video encoder a streaming session creates: the profile's
	 * shared encoder, a destination's own, a shared definition's group, and every rendition of a provider
	 * ladder. 0 = "each encoder keeps its own", which is what every profile had before this row existed. */
	auto keyframeRow = new QHBoxLayout;
	keyframeRow->addWidget(new QLabel(QTStr("Basic.Settings.Stream.Destinations.KeyframeInterval")));
	streamKeyframeInterval = new QSpinBox;
	streamKeyframeInterval->setObjectName(QStringLiteral("streamKeyframeInterval"));
	streamKeyframeInterval->setRange(0, 600);
	streamKeyframeInterval->setSpecialValueText(
		QTStr("Basic.Settings.Stream.Destinations.KeyframeInterval.Default"));
	streamKeyframeInterval->setToolTip(QTStr("Basic.Settings.Stream.Destinations.KeyframeInterval.ToolTip"));
	/* A value edit of the page's own: mark the page and let Apply write it. Not MarkDestinationsChanged -
	 * that rebuilds every card, and no card shows this number (AGENTS 9.12). */
	connect(streamKeyframeInterval, &QSpinBox::valueChanged, this, [this](int) {
		destinationsChanged = true;
		EnableApplyButton(true);
	});
	keyframeRow->addWidget(streamKeyframeInterval);
	keyframeRow->addStretch();
	destinationsPageLayout->addLayout(keyframeRow);

	destinationsEmptyLabel = new QLabel(QTStr("Basic.Settings.Stream.Destinations.Empty"));
	destinationsEmptyLabel->setWordWrap(true);
	destinationsEmptyLabel->setAlignment(Qt::AlignCenter);
	destinationsPageLayout->addWidget(destinationsEmptyLabel);

	/* One block per destination, in a container of their own so a rebuild can drop every block without touching
	 * the bar or the empty label. Deliberately not a QListWidget: the item view brings a second scroll area
	 * inside the tab's own one, needs a size hint per item to avoid clipping its own widgets, and shows a
	 * selection highlight on a row that has nothing to select. */
	destinationsBlocks = new QWidget;
	destinationsBlocksLayout = new QVBoxLayout(destinationsBlocks);
	destinationsBlocksLayout->setContentsMargins(0, 0, 0, 0);
	destinationsBlocksLayout->setSpacing(4);
	destinationsPageLayout->addWidget(destinationsBlocks);

	/* While a session is running the blocks also say what each destination is doing: the state lives in
	 * OBSBasic's runtime entries and this page only borrows it, so nothing here can change a session. When no
	 * session is running the state labels stay empty and the page looks exactly like it always did. */
	destinationsStateTimer = new QTimer(this);
	connect(destinationsStateTimer, &QTimer::timeout, this, &OBSBasicSettings::RefreshDestinationStates);
	destinationsStateTimer->start(1000);

	LoadDestinationsSettings();
	RebuildDestinationBlocks();
	RefreshDestinationStates();
	/* The cards are built and the page is complete: ask every provider the page can ask, one answer at a
	 * time, so the numbers a person sees when they open this page are the provider's and not the state
	 * nobody requested. */
	QueueLadderFetchForOpenPage();

	/* U11/D18: the encoder-definitions pane is part of this page - it always was, and the pool it edits is
	 * the pool the cards' encoder lines name. What it is not is a fixed 294 px of a 678 px viewport: it
	 * opens as one header row that prints what exists, and grows in place when asked (S3 of this slice:
	 * the pane used to move into a window of its own, and that is what the user rejected - the editing
	 * belongs where the definitions are read, on the page, not behind a click). */
	SetupEncoderPoolPane(destinationsPageLayout, int(destinationsPageLayout->count()));

	/* The slack of a short page goes under the last thing on it, not into the groups. With the cards shut
	 * the destinations page is now shorter than its 645 px viewport, and a QVBoxLayout with nothing elastic
	 * spends the extra height on its items: the definitions pane's single shut row measured 123 px of frame
	 * around 37 px of content, and a group box stretched by a layout is a frame with nothing in it. The
	 * stretch keeps every group at its size hint - which is also what makes the pane's group height mean
	 * the pane's state, the number t42 scores. */
	destinationsPageLayout->addStretch(1);
}
/* What the provider's ladder says this destination uploads.
 *
 * The document is read from the same two places a prepare reads one: the answer a live session fetched
 * (MultitrackVideoOutput::GetGoLiveConfigJson - the bytes the provider sent, kept for exactly this), and in
 * developer mode the destination's own ladder file, which is the only ladder a card can state before a
 * stream starts. The settings dialog is modal, so a card is never built over a live session; the session
 * source is there for the state labels, which restate while the dialog is closed.
 *
 * The shape is the provider's, measured from a live Twitch fetch (AGENTS 3e): encoder_configurations[]
 * entries are FLAT - width, height, framerate beside a settings object - so the bitrate is settings.bitrate
 * and the sums add that. A top-level status object is the provider's rejection shape and is not read here.
 * The codec extras inside settings (rate_control, preset, profile, bf, multipass, keyint_sec, opts, ...) are
 * printed name=value in sorted key order, verbatim: they are forwarded to the encoder unchanged, and a
 * summary that re-derived them would state numbers the engine never received. */
void OBSBasicSettings::DestinationLadderState(const std::string &id, QString &header, QString &row, QString &details,
					      long long &uploadVideoKbps, long long &uploadAudioKbps)
{
	header.clear();
	row.clear();
	details.clear();
	uploadVideoKbps = 0;
	uploadAudioKbps = 0;

	const StreamingDestinations &destinations = main->Destinations();
	std::string doc;

	if (StreamDestinationRuntime *runtime = main->RuntimeForId(id); runtime && runtime->multitrackSession)
		doc = runtime->multitrackSession->GetGoLiveConfigJson();

	/* A preview the card's fetch brought back ranks below a live session's answer and above a
	 * developer-mode file: the session's document is the plan the stream is running against, the preview
	 * is the plan the user asked for and nothing was applied, and the file is a ladder someone typed. */
	bool preview = false;
	if (doc.empty()) {
		const auto fetched = destinationLadderPreviews.find(id);
		if (fetched != destinationLadderPreviews.end()) {
			doc = fetched->second;
			preview = true;
		}
	}

	if (doc.empty() && MultitrackVideoDeveloperModeEnabled()) {
		const std::string file = destinations.configString(id, "MultitrackVideoConfigFile", "");
		if (!file.empty()) {
			QFile ladder(QString::fromStdString(file));
			if (ladder.open(QIODevice::ReadOnly))
				doc = ladder.readAll().toStdString();
		}
	}

	if (doc.empty()) {
		/* "No ladder" is three states while the dialog is open, and the card has to tell them apart.
		 * The person who switched the provider on has a request on the wire at this very moment; the one
		 * whose request came back with nothing has a provider that did not answer. Measured 2026-12-19 on
		 * the review profile: the tick armed the ask, the round trip died without a line in the log, and
		 * this note went on reading "none fetched yet - the provider answers at stream start" under a tick
		 * the user had just moved - which is how a dead request reads as the app ignoring the switch
		 * (AGENTS 9.14: a request that cannot be honoured is spoken, never left to the silence).
		 *
		 * The address is the staged read, because it is the address the request dials (AGENTS 9.1: one
		 * read, and the card never names an endpoint its own press would not ask). */
		if (destinationLadderFetchInFlight.count(id))
			row = QTStr("Basic.Settings.Stream.Destinations.Ladder.Asking")
				      .arg(QString::fromStdString(destinationEdits.multitrackLadderAddress(id)));
		else if (const auto failed = destinationLadderFailures.find(id);
			 failed != destinationLadderFailures.end() && !failed->second.isEmpty())
			row = QTStr("Basic.Settings.Stream.Destinations.Ladder.NoAnswer").arg(failed->second);
		else
			row = QTStr("Basic.Settings.Stream.Destinations.Ladder.None");
		return;
	}

	nlohmann::json cfg;
	try {
		cfg = nlohmann::json::parse(doc);
	} catch (const nlohmann::json::exception &e) {
		row = QTStr("Basic.Settings.Stream.Destinations.Ladder.Bad").arg(e.what());
		return;
	}

	/* A member that is absent or of the wrong type reads as empty, never as a fault: the provider's
	 * document is input, and a card that crashed on a field it did not expect would let a provider take
	 * down the settings dialog. */
	const auto array = [&cfg](const char *name) -> nlohmann::json {
		auto it = cfg.find(name);
		return (it != cfg.end() && it->is_array()) ? *it : nlohmann::json::array();
	};
	const auto number = [](const nlohmann::json &obj, const char *key) -> qulonglong {
		auto it = obj.find(key);
		return (it != obj.end() && it->is_number()) ? it->get<qulonglong>() : 0;
	};
	const auto object = [](const nlohmann::json &obj, const char *key) -> nlohmann::json {
		auto it = obj.find(key);
		return (it != obj.end() && it->is_object()) ? *it : nlohmann::json::object();
	};
	const auto text = [](const nlohmann::json &obj, const char *key) -> QString {
		auto it = obj.find(key);
		return (it != obj.end() && it->is_string()) ? QString::fromStdString(it->get<std::string>())
							    : QString();
	};
	QStringList names;
	QStringList lines;
	qulonglong videoKbps = 0;
	const nlohmann::json video = array("encoder_configurations");

	for (const auto &entry : video) {
		if (!entry.is_object())
			continue;
		const nlohmann::json settings = object(entry, "settings");
		const qulonglong kbps = number(settings, "bitrate");
		videoKbps += kbps;

		const nlohmann::json framerate = object(entry, "framerate");
		const qulonglong fn = number(framerate, "numerator");
		const qulonglong fd = number(framerate, "denominator");
		const QString rate = (fn && fd && (fn % fd) == 0)
					     ? QString::number(fn / fd)
					     : (fn ? QString("%1/%2").arg(fn).arg(fd ? fd : 1) : QStringLiteral("?"));

		const QString rendition = QString("%1x%2@%3 %4k")
						  .arg(number(entry, "width"))
						  .arg(number(entry, "height"))
						  .arg(rate)
						  .arg(kbps);
		names << rendition;

		/* The provider's own encoder settings, in the provider's names, sorted: what the row shows is
		 * what the encoder receives. */
		QString extras;
		for (const auto &item : settings.items()) {
			if (item.key() == "bitrate")
				continue;
			extras += QString(" %1=%2").arg(QString::fromStdString(item.key()),
							QString::fromStdString(item.value().dump()));
		}
		lines << QString("%1x%2@%3 = %4 kbps  [%5]%6")
				 .arg(number(entry, "width"))
				 .arg(number(entry, "height"))
				 .arg(rate)
				 .arg(kbps)
				 .arg(text(entry, "type"))
				 .arg(extras);
	}

	const nlohmann::json audioCfg = [&]() -> nlohmann::json {
		auto it = cfg.find("audio_configurations");
		if (it == cfg.end() || !it->is_object())
			return nlohmann::json::object();
		auto live = it->find("live");
		return (live != it->end() && live->is_array()) ? *live : nlohmann::json::array();
	}();

	qulonglong audioKbps = 0;
	QStringList codecs;
	for (const auto &entry : audioCfg) {
		if (!entry.is_object())
			continue;
		const qulonglong kbps = number(object(entry, "settings"), "bitrate");
		audioKbps += kbps;

		QString tag = text(entry, "codec");
		const qulonglong channels = number(entry, "channels");
		if (channels)
			tag += QString("/%1ch").arg(channels);
		if (tag.isEmpty())
			tag = QStringLiteral("audio");
		codecs << tag;
		lines << QString("audio %1 = %2 kbps").arg(tag).arg(kbps);
	}

	const qulonglong tracks = static_cast<qulonglong>(video.size());
	const QString configId = text(object(cfg, "meta"), "config_id");

	/* What the connection uploads is not the sum of the provider's targets. Each rendition is the row the
	 * session builds its encoder from - the provider's row with the card's override merged, the same two
	 * steps `ladder_rendition_keys` walks to key the pool - and a variable-rate rendition costs the ceiling its
	 * control honours, because that is the bandwidth it can take. The walk lives in the engine's own file
	 * (`MultitrackVideoLadderUploadCost`), so the card's cost line, this row's total and the page's
	 * combined total are one number and not three arithmetic (AGENTS 9.14). A document that cannot be
	 * walked leaves the provider's own sums standing, which is the total this row printed before. */
	LadderUploadCost ladderCost;
	if (MultitrackVideoLadderUploadCost(doc, destinationEdits.encoderPool().ladderOverrides(id), ladderCost)) {
		uploadVideoKbps = static_cast<long long>(ladderCost.videoKbps);
		uploadAudioKbps = static_cast<long long>(ladderCost.audioKbps);
	} else {
		uploadVideoKbps = static_cast<long long>(videoKbps);
		uploadAudioKbps = static_cast<long long>(audioKbps);
	}
	const qulonglong total = static_cast<qulonglong>(uploadVideoKbps) + static_cast<qulonglong>(uploadAudioKbps);

	/* The header segment of a card's line: the **count** of renditions the provider handed this card.
	 * One rendition is said as one track. The total is computed above and is still passed as the second
	 * argument: translations carry the old "ladder %1 tracks - %2 kbps", and dropping the argument
	 * would leave a literal %2 in their text - the English string is what dropped the cost, because the
	 * card's own number is the one cost on its line (the user's call of 2026-12-01). Filled through
	 * fillPlaceMarkers() so that keeping the argument costs no "QString::arg: Argument missing" line per
	 * card built (39 of them in the session of 2026-12-06). */
	if (tracks)
		header = tracks == 1 ? fillPlaceMarkers(QTStr("Basic.Settings.Stream.Destinations.Ladder.HeaderOne"),
							QString::number(tracks))
				     : fillPlaceMarkers(QTStr("Basic.Settings.Stream.Destinations.Ladder.Header"),
							QString::number(tracks), QString::number(total));

	if (videoKbps) {
		row = QTStr("Basic.Settings.Stream.Destinations.Ladder.Value")
			      .arg(names.join(" + "))
			      .arg(codecs.isEmpty() ? QTStr("Basic.Settings.Stream.Destinations.Ladder.NoAudio")
						    : QString("%1 = %2 kbps").arg(codecs.join("+")).arg(audioKbps))
			      .arg(total);
		/* The provider's own id for this answer: it is what the ingest URL carries as
		 * clientConfigId, so naming it lets a log and a card be matched to each other. */
		if (!configId.isEmpty())
			row += QString(" \xE2\x80\xA2 config %1").arg(configId.left(8));
	} else {
		row = QTStr("Basic.Settings.Stream.Destinations.Ladder.Empty");
	}

	/* Name where the answer came from: the same line under a live session is the plan the stream runs, as
	 * a preview it is offered with nothing created, and from a developer-mode file it is what the user typed.
	 * The card's ladder line is the only place the three can be told apart. */
	if (preview)
		row += QString(" \xE2\x80\xA2 ") + QTStr("Basic.Settings.Stream.Destinations.Ladder.Preview");

	details = lines.join('\n');
}

void OBSBasicSettings::ApplyLadderCost(StreamingDestinations::BitrateBreakdown &cost, long long ladderVideoKbps,
				       long long ladderAudioKbps)
{
	/* A card that streams a ladder uploads the ladder: the renditions the provider named and the audio
	 * tracks of that document, each at the rate it can peak at. The model's plain breakdown is the profile
	 * one shared encoder - the fallback this connection does not run - so it leaves both numbers and the
	 * two marks that say whose encoder they were: a card with a three-rendition ladder that costs 8448
	 * (one shared video encode plus the profile's audio and its VOD copy) states a plan the wire never
	 * carries, which is the report of 2026-12-01 and the same shape as the encoder clause the header line
	 * lost the same day. The audio of a ladder card is the ladder's: the provider's live tracks and its
	 * own VOD copy, not the profile's mixer selection. */
	if (ladderVideoKbps <= 0)
		return;

	cost.videoKbps = ladderVideoKbps;
	cost.audioKbps = ladderAudioKbps;
	cost.shared_video = false;
	cost.own_encoder = false;
}
/* An inline message that has no message must not cost a row: these labels sit in the card's tallest section,
 * and a QFormLayout keeps the height of a row whose field is an empty label - so three messages that are
 * empty almost always cost the section three rows. The widget is hidden with its text and shown when the text
 * arrives, created once and never rebuilt (a rebuild would destroy a line edit halfway through a typed
 * stream key). Call it through the row's widget, which is what the site already holds. */
static void SetInlineMessage(QLabel *box, const QString &text)
{
	if (!box)
		return;

	box->setText(text);
	box->setVisible(!text.isEmpty());
}

namespace {
/* The question one card asks its provider, as one number.
 *
 * It is the **claim**: the address the card dials, the key it sends, the size and rate it claims, the two
 * ceilings, the VOD copy it asks for, and the canvas the request reports - every value the provider builds its
 * ladder out of, read by constructMultitrackClaim and obs_get_video_info, the same reads the request itself
 * uses (AGENTS 9.14: one mechanism per computation).
 *
 * Deliberately NOT the request body. Measured the day this guard was first written: the body also carries this
 * machine's capabilities - free memory, core counts, driver versions - and those move every call. Two commits
 * of one unchanged key 15 s apart logged bodies that differed only in `capabilities.memory.free`
 * (26763264000 against 27729039360), so "the same question" never matched and the belt never fired. A guard
 * that keys on machine telemetry is a guard that never fires; a guard that keys on the claim says something
 * about the provider's answer.
 *
 * Only the hash is kept: the key goes into the string that is hashed and appears nowhere else, so the ledger
 * is not a second home for a stream key in the clear (AGENTS 9.3). */
size_t ladderAskHash(const QString &url, const QString &key, const MultitrackRequestClaim &claim,
		     const obs_video_info *live)
{
	auto opt = [](const auto &v) {
		return v.has_value() ? QString::number(static_cast<long long>(*v)) : QStringLiteral("-");
	};

	QString sig = url + QLatin1Char('\n') + key + QLatin1Char('\n');
	sig += opt(claim.maximum_aggregate_bitrate) + QLatin1Char('\n');
	sig += opt(claim.maximum_video_tracks) + QLatin1Char('\n');
	sig += (claim.request_max_tracks ? QLatin1Char('1') : QLatin1Char('0'));
	sig += QLatin1Char('\n') + opt(claim.vod_track_mixer) + QLatin1Char('\n');
	sig += opt(claim.shape.canvas_width) + QLatin1Char('x') + opt(claim.shape.canvas_height) + QLatin1Char('@');
	sig += opt(claim.shape.fps_numerator) + QLatin1Char('/') + opt(claim.shape.fps_denominator) + QLatin1Char('\n');
	sig += opt(claim.shape.output_width) + QLatin1Char('x') + opt(claim.shape.output_height) + QLatin1Char('\n');
	sig += (claim.shape.spoof_high_end_gpu ? QLatin1Char('1') : QLatin1Char('0'));
	sig += QLatin1Char('\n');
	if (live) {
		sig += QString::number(live->base_width) + QLatin1Char('x') + QString::number(live->base_height) +
		       QLatin1Char('@') + QString::number(live->fps_num) + QLatin1Char('/') +
		       QString::number(live->fps_den);
	}
	return std::hash<std::string>{}(sig.toStdString());
}

/* The floor between the automatic asks of one card, in milliseconds.
 *
 * A claim that keeps moving - a typed number, a provider picked, a tick flipped - converges to one request
 * per floor, and the tail of a burst is not lost: a held ask re-arms the card's own timer for the
 * remainder, so the last change of the burst is the one that dials. A press is a person asking and is never
 * held; the floor guards the asks the page dials by itself. The user's report of 2026-11-30 named why a
 * floor exists at all: "we fetched like 10 times a stream config while I typed. That is too much and may
 * cause that we run in a rate limit or get temporarly banned." */
constexpr int kLadderAskFloorMs = 5000;
} // namespace

/* The two bodies of one Go-Live exchange, for the two inspectors on the GoLive API header line and for the
 * probe's `mtvbody:` verb (round 105).
 *
 * Why a window and not a log line: these bodies were LOG_INFO prints until this batch - a 1.4 KB censored
 * request line plus a 199-line pretty response per fetch - which is what made one Settings open with three
 * ladder cards three quarters log lines (measured 2026-12-06: 741 of 954), and the session log is where a
 * person goes for everything else. They are DEBUG now, and the human question that remains - what do we send
 * that provider, and what did it answer - is a window on the card.
 *
 * Both reads are the ones the product already performs, through the same helpers and nothing else: the
 * request comes from `constructGoLivePostForDestination`, the object FetchDestinationLadder puts on the wire,
 * and the masking comes from `censoredJson`, the same call the logger makes (AGENTS 9.14: one mechanism per
 * computation - a second builder or a second censor written here would be one a future change forgets, and
 * the window would then describe a request nobody sends).
 *
 * Masked by default, because the body carries the destination's stream key and the provider's answer carries
 * the publish key it handed back: a window is a thing that ends up in a screenshot, on a call and in a bug
 * report, and AGENTS 9.3's rule is that a credential travels with the person, not with the picture. The
 * window's own Reveal button un-masks it for the one person standing in front of it. */
QString OBSBasicSettings::GoLiveBodyText(const std::string &id, bool response, bool reveal, QString &error,
					 size_t *uncensored_bytes)
{
	error.clear();
	if (uncensored_bytes)
		*uncensored_bytes = 0;

	if (response) {
		const auto stored = destinationLadderPreviews.find(id);
		if (stored == destinationLadderPreviews.end() || stored->second.empty()) {
			error = QTStr("Basic.Settings.Stream.Destinations.GoLive.Body.NoResponse");
			return {};
		}
		if (uncensored_bytes)
			*uncensored_bytes = stored->second.size();
		/* Prettified by libobs's own writer - the call the DEBUG log line makes - so the window and
		 * the log never show two layouts of one document. A document that does not parse is returned
		 * **verbatim**: a provider that answers with an HTML error page or a truncated body is
		 * exactly the case the window exists for, and swallowing it behind a parse error would hide
		 * the one thing that explains a refusal. */
		obs_data_t *parsed = obs_data_create_from_json(stored->second.c_str());
		if (!parsed)
			return QString::fromUtf8(stored->second.c_str());
		/* obs_data_get_json_pretty hands out a **borrowed** pointer (AGENTS 9.17): copied into the
		 * QString below and released nowhere. The clone censoredJson makes is its own to free. */
		const QString text = reveal ? QString::fromUtf8(obs_data_get_json_pretty(parsed))
					    : censoredJson(parsed, true);
		obs_data_release(parsed);
		return text;
	}

	/* The request this card would send **now**, not the last one it sent: the card's fields are the
	 * question, and a window that showed a stale body would answer one the user is no longer asking.
	 * The same staged model the fetch reads, the same canvas list, the same service - so this is the
	 * body a press would put on the wire if it pressed now. */
	OBSService service = destinationEdits.createService(id);
	if (!service) {
		error = QTStr("Basic.Settings.Stream.Destinations.Fetch.NoService");
		return {};
	}
	std::vector<OBSCanvasAutoRelease> canvases;
	canvases.emplace_back(obs_get_main_canvas());
	OBSDataAutoRelease service_settings = obs_service_get_settings(service.Get());
	const QString stream_key = QString::fromUtf8(obs_data_get_string(service_settings, "key"));

	GoLiveApi::PostData post = constructGoLivePostForDestination(destinationEdits, id, OBSBasic::Get()->Config(),
								     stream_key, canvases);
	nlohmann::json post_json = post;
	if (uncensored_bytes)
		*uncensored_bytes = post_json.dump().size();
	if (reveal)
		return QString::fromStdString(post_json.dump(4));
	return censoredJson(std::move(post_json), true);
}

/* The inspector window for one of the two bodies.
 *
 * Non-modal by design (see the header note on ShowGoLiveBodyWindow): the card stays usable while its text is
 * on screen, and a modal opened from here would also make the main window refuse to close (AGENTS 9.10). It
 * is parented to this dialog, so it is a child in the object tree - the probe reaches the view, the header and
 * the Reveal button by name - and it goes away with the dialog; WA_DeleteOnClose keeps a closed window from
 * lingering as a hidden ghost carrying the last answer (AGENTS 8 rule 3). */
void OBSBasicSettings::ShowGoLiveBodyWindow(const std::string &id, bool response)
{
	const QString suffix = QString::fromStdString(id);
	const QString kind = response ? QStringLiteral("response") : QStringLiteral("post");

	const StreamingDestination *dest = destinationEdits.find(id);
	const QString card = (dest && !dest->name.empty()) ? QString::fromStdString(dest->name) : suffix;

	auto window = new QDialog(this);
	window->setObjectName(QStringLiteral("destinationGoLiveBody_") + suffix + QLatin1Char('_') + kind);
	/* Named for the eye and for the helper that raises a window by title (AGENTS 9.10): "GoLive API
	 * response - Twitch" is findable on a taskbar and addressable by a review tool; "Dialog" is neither. */
	window->setWindowTitle(
		response ? QTStr("Basic.Settings.Stream.Destinations.GoLive.Body.ResponseTitle").arg(card)
			 : QTStr("Basic.Settings.Stream.Destinations.GoLive.Body.RequestTitle").arg(card));
	window->setAttribute(Qt::WA_DeleteOnClose);
	window->resize(760, 560);

	auto layout = new QVBoxLayout(window);
	layout->setContentsMargins(8, 8, 8, 8);
	layout->setSpacing(6);

	auto header = new QLabel(window);
	header->setObjectName(QStringLiteral("destinationGoLiveBodyHeader_") + suffix + QLatin1Char('_') + kind);
	header->setWordWrap(true);
	header->setTextInteractionFlags(Qt::TextSelectableByMouse);

	auto view = new QPlainTextEdit(window);
	view->setObjectName(QStringLiteral("destinationGoLiveBodyView_") + suffix + QLatin1Char('_') + kind);
	view->setReadOnly(true);
	/* No wrapping: a prettified document means what it says by its indentation, and a wrapped rendition reads
	 * as a paragraph. The horizontal bar is the honest answer to a long ingest URL. */
	view->setLineWrapMode(QPlainTextEdit::NoWrap);
	QFont mono(QStringLiteral("Consolas"));
	mono.setStyleHint(QFont::Monospace);
	mono.setFixedPitch(true);
	mono.setPointSize(9);
	view->setFont(mono);

	auto revealButton = new QPushButton(QTStr("Basic.Settings.Stream.Destinations.GoLive.Body.Reveal"), window);
	revealButton->setObjectName(QStringLiteral("destinationGoLiveBodyReveal_") + suffix + QLatin1Char('_') + kind);
	revealButton->setCheckable(true);
	revealButton->setToolTip(QTStr("Basic.Settings.Stream.Destinations.GoLive.Body.Reveal.ToolTip"));

	auto copyButton = new QPushButton(QTStr("Basic.Settings.Stream.Destinations.GoLive.Body.Copy"), window);
	copyButton->setObjectName(QStringLiteral("destinationGoLiveBodyCopy_") + suffix + QLatin1Char('_') + kind);

	/* Standard buttons through the box, so Close/Copy come out laid out and translated the way every
	 * other dialog in this app has them; Reveal is the one control of this window's own. */
	auto buttons = new QDialogButtonBox(QDialogButtonBox::Close, window);
	buttons->addButton(copyButton, QDialogButtonBox::ActionRole);
	buttons->addButton(revealButton, QDialogButtonBox::ResetRole);

	layout->addWidget(header);
	layout->addWidget(view);
	layout->addWidget(buttons);

	/* One closure writes both halves of the window - the text and the sentence that says whose it is,
	 * where it came from and whether it is masked - so the two cannot disagree, and the first render is a
	 * call and not a transition (AGENTS 9.19). */
	auto restate = [this, id, response, view, header, revealButton, card]() {
		const bool reveal = revealButton->isChecked();
		QString error;
		QString text = GoLiveBodyText(id, response, reveal, error);
		if (text.isEmpty())
			text = error;

		QString line;
		if (response) {
			const auto state = destinationLadderCacheStates.find(id);
			const auto age = destinationLadderCacheAges.find(id);
			const bool served = state != destinationLadderCacheStates.end() &&
					    state->second == QLatin1String("hit") &&
					    age != destinationLadderCacheAges.end() && age->second >= 0;
			const QString why =
				served ? QTStr("Basic.Settings.Stream.Destinations.GoLive.Body.ResponseCached")
						 .arg(age->second / 1000)
				       : QTStr("Basic.Settings.Stream.Destinations.GoLive.Body.ResponseFresh");
			line = QTStr("Basic.Settings.Stream.Destinations.GoLive.Body.ResponseLine").arg(card, why);
		} else if (reveal) {
			line = QTStr("Basic.Settings.Stream.Destinations.GoLive.Body.RequestLineRevealed").arg(card);
		} else {
			line = QTStr("Basic.Settings.Stream.Destinations.GoLive.Body.RequestLine").arg(card);
		}

		/* The view declares its own secrecy, the way the stream-key field does: while Reveal is
		 * down the text on screen is the real credential, and the test surface that prints a
		 * widget's text reads this property and refuses to print it (AGENTS 8 rule 8). Written on
		 * every restate, so the state is true on the pass that placed the text and not on the
		 * next paint (AGENTS 9.19). */
		view->setProperty("pregateSecret", reveal);
		view->setPlainText(text);
		header->setText(line);
	};
	restate();

	connect(revealButton, &QPushButton::clicked, window, [restate]() { restate(); });
	connect(copyButton, &QPushButton::clicked, window,
		[view]() { QApplication::clipboard()->setText(view->toPlainText()); });
	connect(buttons, &QDialogButtonBox::accepted, window, &QDialog::close);
	connect(buttons, &QDialogButtonBox::rejected, window, &QDialog::close);

	window->show();
}

/* The one writer of the two inspectors' state. Both halves of each button - shown or not, live or not, and the
 * tooltip that says which reason a dead button has - are written here and nowhere else, from the same reads
 * the rest of the card answers from: the address the card resolves and the tick the session honours.
 *
 * It is called from RefreshDestinationLadderState (every change of an endpoint field) and from the fetch's
 * completion, because the arrival of an answer is the event that turns **Show response data** from "not yet"
 * into a working button - and a state that only an unrelated edit restates is a state the user watches fail to
 * update (AGENTS 9.1). */
void OBSBasicSettings::RestateGoLiveBodyButtons(const std::string &id)
{
	const auto widgets = destinationLadderWidgets.find(id);
	if (widgets == destinationLadderWidgets.end())
		return;

	const QString address = QString::fromStdString(destinationEdits.multitrackLadderAddress(id));
	const bool golive = destinationEdits.multitrackTickState(id, MultitrackVideoDeveloperModeEnabled());

	/* The request can be shown as soon as the card has an address to ask, without dialling it: building
	 * the body is a read. The response needs an answer, and a card that has not received one says so in
	 * the tooltip instead of opening an empty window (AGENTS 9.14: a request that cannot be honoured is
	 * spoken). Both hide with the provider tick, the same switch the fetch row obeys: a destination that
	 * sends nothing has no body to inspect, and a button that opens nothing is a control the user cannot
	 * judge (AGENTS 9.2). */
	if (widgets->second.post_button) {
		widgets->second.post_button->setVisible(golive);
		widgets->second.post_button->setEnabled(!address.isEmpty());
		widgets->second.post_button->setToolTip(
			!address.isEmpty() ? QTStr("Basic.Settings.Stream.Destinations.GoLive.PostData.ToolTip")
					   : QTStr("Basic.Settings.Stream.Destinations.Fetch.NoAddress"));
	}
	if (widgets->second.response_button) {
		const auto answer = destinationLadderPreviews.find(id);
		const bool answered = answer != destinationLadderPreviews.end() && !answer->second.empty();
		widgets->second.response_button->setVisible(golive);
		widgets->second.response_button->setEnabled(answered);
		widgets->second.response_button->setToolTip(
			answered ? QTStr("Basic.Settings.Stream.Destinations.GoLive.ResponseData.ToolTip")
				 : QTStr("Basic.Settings.Stream.Destinations.GoLive.Body.NoResponse"));
	}
}

/* The card's "Fetch recommended settings": ask this destination's provider what it recommends, and show the
 * answer on the card.
 *
 * Nothing here streams and nothing here is applied (invariant 13): the document is kept for the life of the
 * dialog, rendered by DestinationLadderState as a preview, and a stream start asks the provider its own
 * question with the same claim - constructMultitrackClaim is the one place the claim is read, so the preview
 * and the session are answers to the same request and describe the same machine.
 *
 * The request goes out on a pooled thread because DownloadGoLiveConfigRaw blocks: five seconds of GetRemoteFile
 * on the UI thread is a frozen modal dialog, and the prepare path runs the same call off-thread. The answer is
 * posted back with the connection type BlockingConnectionTypeFor names, and every widget is reached through a
 * QPointer, so closing the dialog mid-flight drops the answer instead of writing into destroyed labels. §3c is
 * not implicated: no encoder packet queue is involved, so no libobs lock is taken away from the main thread.
 *
 * The key travels in the request body (GoLiveApi::PostData::authentication), never in the address (AGENTS 9.3):
 * the address is what the log prints in the clear, and the provider's answer is logged censored.
 *
 * `automatic` names who asked. A press and the card's own ask (RequestLadderFetchForDestination) run the same
 * request, stage the same defs and refuse with the same line, so the one difference has to be the one thing
 * said out loud: an answer the user did not ask for arrives with no button press behind it, and the card's status
 * line is where it says so. A press clears the line when it succeeds (the ladder's own rows are the answer); an
 * automatic ask fills it with the count it staged, because nothing was pressed and a silent change on a card the
 * user is reading is a change they cannot attribute. */
void OBSBasicSettings::FetchDestinationLadder(const std::string &id, QPushButton *button, QLabel *status,
					      bool automatic, std::string cached_document)
{
	OBSBasic *main = OBSBasic::Get();

	/* Resolved here, on the UI thread, and from the page's own staged model. `destinationEdits` is a
	 * separate object from `main->Destinations()`: the dialog stages into it and Apply writes it out, so
	 * the endpoint the card's fields describe is only in the staged one. Reading the live model - which an
	 * earlier draft did, under a comment claiming the staged view - asked the last saved provider while
	 * the tooltip above the button named the one just picked, and on a card that had no provider before
	 * the click the fetch answered nothing at all. One read, the staged one, is what the button's own
	 * enablement answers (RefreshDestinationLadderState), so the press cannot dial an endpoint the card
	 * does not show (AGENTS 9.1).
	 *
	 * The key is taken from the same service and travels in the request body (AGENTS 9.3): the address is
	 * what the log prints in the clear, and the provider's answer is logged censored. */
	const QString url = QString::fromStdString(destinationEdits.multitrackLadderAddress(id));
	if (url.isEmpty())
		return;

	/* Translated on this thread: the strings are resolved where the widgets are, and the pooled task only
	 * carries values. */
	const QString label = QTStr("Basic.Settings.Stream.Destinations.Fetch");
	const QString loading = QTStr("Basic.Settings.Stream.Destinations.Fetch.Loading");
	const QString no_service = QTStr("Basic.Settings.Stream.Destinations.Fetch.NoService");

	/* The claim is built where the model lives, so the pooled thread touches no dialog state at all: it
	 * carries a finished request. The canvases and the service references are taken and dropped on this
	 * thread, the way libobs orders them. */
	OBSService service = destinationEdits.createService(id);
	GoLiveApi::PostData post;
	if (service) {
		std::vector<OBSCanvasAutoRelease> canvases;
		canvases.emplace_back(obs_get_main_canvas());
		OBSDataAutoRelease service_settings = obs_service_get_settings(service.Get());
		const QString stream_key = QString::fromUtf8(obs_data_get_string(service_settings, "key"));
		post = constructGoLivePostForDestination(destinationEdits, id, main->Config(), stream_key, canvases);
	}

	/* The card is asking, of its own accord or by a press: the flag is what the edit guards queue behind,
	 * so a claim that moves mid-request asks again afterwards instead of racing an answer that describes
	 * a claim that no longer stands. Cleared on the main thread by the completion below.
	 *
	 * The ledger records the same moment, from the claim this request carries: the count is what the
	 * ask-cadence rules are scored on (`mtv: asks='N'`), and recording it here - the one place a request
	 * goes out - is what makes a press and an automatic ask visible to the same floor.
	 *
	 * An answer served from cache is the one case that must not move the count: nothing left the app, so
	 * the count would stop being the number of requests the provider saw, which is exactly what the
	 * typing-burst gate asserts on. It records the signature alone (NoteLadderAnswered), and the age
	 * beside the state is how a case tells a hit from a fetch that happened to be fast. */
	destinationLadderFetchInFlight.insert(id);
	/* From this line the card says so: the Tracks note names the request that is on the wire, and a refusal
	 * this card was carrying before stops being what the card states (the note's three states - asking,
	 * unanswered, answered - are DestinationLadderState's; the completion below writes the second and clears
	 * all three). Restated here rather than only at the completion because an ask that never comes back is
	 * exactly the case the card has to be honest about. */
	destinationLadderFailures.erase(id);
	RefreshDestinationLadderNote(id);
	const size_t signature = LadderAskSignature(id);
	auto &answer_cache = GoLiveConfig::Cache::Instance();
	if (cached_document.empty())
		NoteLadderAsk(id, signature);
	else
		NoteLadderAnswered(id, signature);

	if (!cached_document.empty()) {
		destinationLadderCacheStates[id] = QStringLiteral("hit");
		destinationLadderCacheAges[id] = answer_cache.AgeMs(url, signature);
	} else if (!automatic) {
		/* A press reads no cache; the age says how old the answer it replaced was, which is the
		 * number a person comparing a press against the page's own ask wants. */
		destinationLadderCacheStates[id] = QStringLiteral("forced");
		destinationLadderCacheAges[id] = answer_cache.AgeMs(url, signature);
	}

	if (button) {
		button->setEnabled(false);
		button->setText(loading);
	}
	if (status)
		SetInlineMessage(status, QString());

	QPointer<OBSBasicSettings> self{this};
	QPointer<QPushButton> guarded_button{button};
	QPointer<QLabel> guarded_status{status};

	QThreadPool::globalInstance()->start([self, guarded_button, guarded_status, id, url, label, no_service, post,
					      service, automatic, cached_document, signature]() {
		std::string document;
		QString problem;

		/* The request was built on the UI thread from the staged endpoint, so this thread runs the
		 * network and reads the answer and nothing else - no dialog state, no model, no canvas. */
		if (!service) {
			problem = no_service;
		} else {
			try {
				/* No parent to ask: a refusal on a card is a line on the card, and the dialog
				 * path of DownloadGoLiveConfig dereferences its parent to compare threads, so
				 * a pooled fetch with no parent dies inside it - the crash t46's rejection mode
				 * measured. The document is the answer, and the verdict is read from it. */
				/* Either the provider's newest word, or the one this app already holds for a
				 * claim that has not moved: the branch is one line wide on purpose, because
				 * everything after it - the verdict read, the staging, the refusal - runs the
				 * same for both, and a cached answer that took its own path would be a card
				 * state no gate ever covers (GoLiveConfigCache.hpp). */
				document = cached_document.empty() ? DownloadGoLiveConfigRaw(url, post, label)
								   : cached_document;
				/* The provider's verdict, read on this side: a document with no rendition in it is
				 * refused and the provider's words go on the card; a document that carries renditions is
				 * previewed with the provider's words beside it, the way the prepare path continues
				 * past a warning it showed the user. */
				const GoLiveDocumentState state = GoLiveDocumentStateOf(document);
				if (!state.has_renditions) {
					problem =
						state.provider_words.isEmpty()
							? QTStr("Basic.Settings.Stream.Destinations.Fetch.NoRenditions")
							: state.provider_words;
					document.clear();
				} else if (!state.provider_words.isEmpty()) {
					problem = state.provider_words;
				}
			} catch (const MultitrackVideoError &error) {
				/* A refusal is a message on the card, not an aborted stream start: this is the
				 * same exception the prepare path turns into "this destination did not go up",
				 * and here nothing is going up. */
				problem = error.error;
			}
		}

		/* Remember what the provider answered, for the 48 hours it says its answer is worth - and only
		 * an answer the card accepted: a refusal, an empty document and a transport failure are the
		 * caller's to report, never a thing to serve a second time. A cached answer is not re-stored,
		 * because its age is the truth about when the provider actually said it
		 * (GoLiveConfigCache.hpp). */
		if (cached_document.empty() && problem.isEmpty() && !document.empty())
			GoLiveConfig::Cache::Instance().Put(url, signature, document);

		if (self) {
			QMetaObject::invokeMethod(
				self,
				[self, guarded_button, guarded_status, id, document, problem, label, automatic]() {
					if (!self)
						return;
					if (!document.empty()) {
						self->destinationLadderPreviews[id] = document;
						/* The staged model carries the same document, so the card's counts stay one
					 * read: videoTrackCount reaches the renditions through
					 * ladderPreviewRenditionCount, the probe prints that same number, and the ladder
					 * line reads the preview beside it (AGENTS 9.1: one read, restated everywhere).
					 * In memory only - a fetched answer is not a setting. */
						self->destinationEdits.setLadderPreview(id, document);
						/* B2: the rows become defs while the answer is in hand, on this
						 * thread - the pool is dialog state and the pooled task above
						 * deliberately touches none of it. Staged: Apply is what writes
						 * encoders.json (invariant 8). */
						self->destinationLadderRenditions[id] =
							self->StageLadderRenditions(id, document, !automatic);
						/* Record which defs this ladder uploads, in the provider's order. It
						 * is model state and not merely dialog state, because five of these
						 * renditions can be definitions another card created first: the origin on
						 * the def can never say they belong to this card, and without this list
						 * a reopen loses them - which is what silenced the sharing annotation
						 * the user reported (EncoderRefs::renditions). Staged, so Apply writes
						 * it and Cancel leaves no trace. */
						std::vector<std::string> rung_defs;
						const auto staged_rows = self->destinationLadderRenditions.find(id);
						if (staged_rows != self->destinationLadderRenditions.end()) {
							for (const LadderRendition &row : staged_rows->second) {
								if (!row.defId.empty())
									rung_defs.push_back(row.defId);
							}
						}
						self->destinationEdits.setLadderRenditionRefs(id, std::move(rung_defs));
						/* The renditions this answer staged **are** this card's video list, so the
						 * Video tracks pickers restate with it: the control the user reaches for after
						 * pressing Fetch has to answer "what is on this connection" with what just
						 * arrived - its head line is the ladder summary, its items the renditions.
						 * The card's own rows only: the page rebuild is not a restatement (§9.12), and
						 * the pickers are filled before they are connected, so restating the list
						 * stages nothing (a fetch is not an edit of a slot). The pool gained defs on the
						 * way, so the restatement's TouchDestinations is also what makes Apply
						 * available to write them - a fetch whose result can only be kept by
						 * editing something else would lose the ladder. The automatic ask is the
					 * exception to the marking, not to the staging: the pool gains the same defs and
					 * the pane shows them, and the page stays clean - opening the page is not an edit
					 * the user made, and a page that enables Apply by itself asks them to confirm a
					 * change they never made.
					 *
					 * A card that holds a ladder uploads one encoder per provider rendition, so the
					 * track the profile's stream encoder seeded onto it names an encode no route
					 * attaches, and its row keeps painting it until the next load unless it goes
					 * here. Only the app's own fabrication is dropped - an authored definition
					 * stays, because it is the plan for the connection this card runs on
						 * the user's own RTMP server or the Go-Live tick off, so the
						 * reference the app seeded onto it is dropped from the STAGED
						 * model here - the card stops showing a track no route attaches
						 * the moment the provider answers, and nothing reaches disk until
						 * Apply (AGENTS 9.13's row-and-count-move-together, 9.5's sweep).
						 * An authored definition is never touched by this. */
						self->destinationEdits.dropSeededVideoRefsForLadderCard(
							id, MultitrackVideoDeveloperModeEnabled());
						self->RestateDestinationTracks(id, !automatic);
						/* A press is a question, the page-open ask is not: when the person
					 * asked what the provider recommends, they also get to say which answer
					 * each rendition runs - the staging kept theirs on every row that
					 * contradicts the document, and this is where the other half of that
					 * choice lives (AGENTS 9.11, 3g: parented to this dialog, never null). */
						if (!automatic) {
							const auto staged = self->destinationLadderRenditions.find(id);
							if (staged != self->destinationLadderRenditions.end())
								self->AskLadderRenditionConflicts(id, staged->second);
						}
					}
					if (guarded_button) {
						guarded_button->setText(label);
						guarded_button->setEnabled(true);
					}
					self->destinationLadderFetchInFlight.erase(id);
					/* The answer that just landed is what makes the response inspector worth
					 * opening, and a refusal is what leaves the card with nothing to
					 * open - so the inspectors' state is restated from this completion,
					 * not only when an unrelated field moves (AGENTS 9.1: the state is
					 * restated on every change of the values it derives from). */
					self->RestateGoLiveBodyButtons(id);
					/* The page-open pump is waiting on this card's answer, so hand it the next
					 * card. A press is not in the pump's ledger: the user asked, and nothing is
					 * queued behind a press. */
					if (automatic)
						self->FinishAutoLadderFetch(id);
					/* The provider's silence is now spoken in the three places a reader looks - the line
					 * under the Fetch button, the Tracks note, and the log. Before this a failed round trip
					 * cost exactly ONE line in the whole session (`go live: request ->`): GetRemoteFile
					 * returns false without logging, this completion dropped `problem` on the floor for the
					 * automatic path, and the card went on describing a stream whose provider nobody had
					 * reached (measured 2026-12-19 on the review profile, which is the log line the user
					 * could only report as "I enable the golive api and still see the old settings").
					 * AGENTS 9.14: a request that cannot be honoured is said out loud. */
					if (!problem.isEmpty()) {
						self->destinationLadderFailures[id] = problem;
						blog(LOG_WARNING,
						     "streaming destination '%s': the provider did not answer%s - %s",
						     id.c_str(), automatic ? ", the card having asked on its own" : "",
						     qPrintable(problem));
						/* One retry of a request that got no answer at all. The measured shape is a
						 * round trip that dies and the next identical request answering in 275 ms, so the
						 * thing worth spending a request on is the dead transport, not a ladder that
						 * disagrees. Once per claim per card (a claim that moves earns its own retry, an
						 * answer clears the pair), and the floor still paces it. A press is never retried:
						 * the person pressing Fetch IS the retry. */
						if (automatic) {
							const size_t sig = self->LadderAskSignature(id);
							const auto tried = self->destinationLadderRetriedAsk.find(id);
							if (tried == self->destinationLadderRetriedAsk.end() ||
							    tried->second != sig) {
								self->destinationLadderRetriedAsk[id] = sig;
								self->RequestLadderFetchForDestination(
									id, 1500,
									"the provider did not answer the first request");
							}
						}
					} else {
						self->destinationLadderFailures.erase(id);
						self->destinationLadderRetriedAsk.erase(id);
					}
					if (guarded_status) {
						if (!problem.isEmpty()) {
							SetInlineMessage(guarded_status, problem);
						} else if (automatic) {
							/* The card asked on its own; the line says so, with the
							 * count it staged, because no press happened that the user
							 * could attribute the new rows to. */
							const auto rows = self->destinationLadderRenditions.find(id);
							SetInlineMessage(
								guarded_status,
								QTStr("Basic.Settings.Stream.Destinations.Ladder.AutoFetched")
									.arg(rows == self->destinationLadderRenditions
												     .end()
										     ? 0
										     : static_cast<int>(
											       rows->second.size())));
						} else {
							SetInlineMessage(guarded_status, QString());
						}
					}
					self->RefreshDestinationLadderNote(id);
				},
				BlockingConnectionTypeFor(self));
		}
	});
}
/* B2: a fetched ladder's video rows become encoder defs.
 *
 * A row IS a def's shape: the codec, the size, the rate, the scaler and the picture preferences, and the
 * settings object verbatim (AGENTS 9.4 - the provider's data is stored and forwarded; a summary that
 * re-derived the codec extras would state numbers the encoder never received). The identity of an encode is
 * the **signature** - codec, size, rate, picture format, and the settings with their key order dropped -
 * because two destinations that fetched the same rendition want the same def, and the pool's sharing rule
 * (E2: the encoder group is keyed by def id) turns "the same def" into "one encode pass for both". That
 * count is the whole reason the card has to say it out loud, so the answer is recorded per row: created,
 * reused, near match with the keys that differ, updated.
 *
 * A def a reference names is never rewritten by a re-fetch: the user's edit outranks a provider's new
 * answer, and the drift is what has to be named. Video rows only - the audio tracks of a session are its
 * own, and B11's audio rows name pool audio defs by the same positional rule. */

namespace {

/* "1080p60"; a rate with a fraction keeps it (59.94). The height is the name's subject, the way the
 * provider's rows and the pool's provider_row field spell them. The arithmetic is the pool's
 * (EncoderPool::providerRowKey), because the session matches a rendition against the same key: a rendition must
 * not be two rows depending on which code spelled its name. */
std::string renditionRow(uint32_t height, int num, int den)
{
	return EncoderPool::providerRowKey(height, num, den);
}
/* The shape of one rendition, in the row's own key: "1440p60" - the same spelling the provider's rows, the
 * pool's `provider_row` and the session's rendition identity use (`EncoderPool::providerRowKey`), so a card's line
 * and the log's rendition name are the same words and a rendition cannot be two rows depending on which code
 * spelled it (AGENTS 9.14's one mechanism).
 *
 * A definition that names no shape encodes at the session's canvas and rate - the size and rate B1 hands the
 * encoder. Printing the absence as a number of its own ("0x0@0", the report of 2026-11-25: *"that Video track
 * still says Profile Stream encoder and a resolution of 0x0@0"*) reads as a size the row invites the user to
 * fix, so the picture that will really be encoded is the one shown, and the mark says whose numbers they are.
 * The model keeps the zeros - they are the request "the session's", and t53 scores the applied shape on the
 * wire.
 *
 * The codec, the rate control and the bitrate are not here. The line that names a whole encode composes them
 * (`defDisplayName`), and this one answers the one question a ladder is read by: which picture. */
QString renditionShapeText(const EncoderDef &def)
{
	uint32_t w = def.width;
	uint32_t h = def.height;
	int num = def.framerateNum;
	int den = def.framerateDen > 0 ? def.framerateDen : 1;
	bool session_shape = false;
	if (w == 0 || h == 0 || num <= 0) {
		obs_video_info ovi;
		if (obs_get_video_info(&ovi)) {
			if (w == 0 && ovi.base_width) {
				w = ovi.base_width;
				session_shape = true;
			}
			if (h == 0 && ovi.base_height) {
				h = ovi.base_height;
				session_shape = true;
			}
			if (num <= 0 && ovi.fps_den) {
				num = (int)ovi.fps_num;
				den = (int)ovi.fps_den;
				session_shape = true;
			}
		}
	}
	if (h == 0 || num <= 0)
		return QString();
	QString text = QString::fromStdString(EncoderPool::providerRowKey(h, num, den));
	if (session_shape)
		text += QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks.Shape.SessionMark");
	return text;
}
/* A definition's shape read as the **claims** it makes, which is what decides whether a definition still is
 * this card's definition of this row: a field it leaves at 0 names nothing, and a field that names nothing
 * agrees with every value the provider sends. That is the same rule the session applies to a rule's guard
 * (EncoderPool::ladderOverrides' `if (rule.width && rule.width != config.width) continue;`) and the same one
 * EncoderDef's header writes ("A field left at 0 is not set"), so the page and the encode answer the question
 * once, the way AGENTS 9.14 asks of one computation.
 *
 * Compared as plain numbers instead, a cleared or lost field reads as a size of 0x0 and orphans the row's own
 * definition: the report of 2026-12-11 had a card whose 360p30 definition carried no height key, so no tier of
 * the matcher could see it, and the next fetch minted a twin of it that nothing but a fresh id distinguished. */
/* Does the definition's frame-rate claim agree with the row's? A rendition is a RATE, not a fraction: the
 * provider answers the same 30 fps row as `60/2` on one card and `30/1` on another (measured 2026-12-19),
 * so comparing the pair raw made one rendition look like two - the defect that minted a twin definition and a
 * second encoder session for one picture. Reduce both sides through the one mechanism. */
bool frameRateClaimsMatch(int defNum, int defDen, int fpsNum, int fpsDen)
{
	if (defNum <= 0)
		return true; /* the def claims no rate, so it contradicts nothing */

	int a = defNum, b = defDen;
	int c = fpsNum, d = fpsDen;
	ReduceFrameRatePair(a, b);
	ReduceFrameRatePair(c, d);
	return a == c && b == d;
}

bool shapeClaimsMatch(const EncoderDef &def, uint32_t width, uint32_t height, int fpsNum, int fpsDen)
{
	if (def.width != 0 && def.width != width)
		return false;
	if (def.height != 0 && def.height != height)
		return false;
	if (!frameRateClaimsMatch(def.framerateNum, def.framerateDen, fpsNum, fpsDen))
		return false;
	return true;
}

/* The same three fields in the words the card's diff column and the log print: what the definition claims
 * where the row says otherwise. Empty means the definition claims nothing that contradicts the row, which is
 * the state the shape row's own "the encoder is made at..." note speaks. */
std::string shapeDriftText(const EncoderDef &def, uint32_t width, uint32_t height, int fpsNum, int fpsDen)
{
	std::string out;
	const auto add = [&out](const std::string &part) {
		out += out.empty() ? "" : ", ";
		out += part;
	};
	if (def.width != 0 && def.width != width)
		add("width " + std::to_string(def.width) + " vs the row's " + std::to_string(width));
	if (def.height != 0 && def.height != height)
		add("height " + std::to_string(def.height) + " vs the row's " + std::to_string(height));
	if (!frameRateClaimsMatch(def.framerateNum, def.framerateDen, fpsNum, fpsDen))
		add("frame rate " + std::to_string(def.framerateNum) + "/" + std::to_string(def.framerateDen) +
		    " vs the row's " + std::to_string(fpsNum) + "/" + std::to_string(fpsDen));
	return out;
}

/* The card a fetched ladder row belongs to, in the words its def's label opens with: the destination's
 * display name, its id when the page has no name for it (a card exists before it is named, and a def outlives
 * a rename).
 *
 * The name is only what a NEW def starts with. The label is editable and a rename is the user's, so nothing
 * here restates a stored label, and the encode's own words - the picture, the codec, the rate control and its
 * number - are derived from the def's fields (`defDisplayName`), which is the only reason the row can say
 * "9 Mb/s" and stay true when the bitrate field moves (AGENTS 9.11: a value the app owns has one owner;
 * 9.14: a number the user edits is a promise). */
std::string ladderRowLabelPrefix(const StreamingDestinations &dests, const std::string &id)
{
	const StreamingDestination *owner = dests.find(id);
	return (owner && !owner->name.empty()) ? owner->name : id;
}

/* What a def decides the encoder produces. The settings go through nlohmann::json, whose object is
 * key-sorted, so a provider that reorders its settings object does not create a second def for one encode. */
std::string renditionSignature(const std::string &type, uint32_t width, uint32_t height, int num, int den,
			       const std::string &format, const std::string &colorspace, const std::string &range,
			       const std::string &scale, const nlohmann::ordered_json &settings)
{
	/* One rate, however it was written (see ReduceFrameRatePair): the row's own label already reduced
	 * it, so a signature that read the raw pair called the provider's `60/2` and `30/1` two renditions
	 * and minted a twin definition for one rendition. */
	ReduceFrameRatePair(num, den);

	const nlohmann::json sorted = settings.is_null() ? nlohmann::json::object() : nlohmann::json(settings);
	return type + "|" + std::to_string(width) + "x" + std::to_string(height) + "|" + std::to_string(num) + "/" +
	       std::to_string(den) + "|" + format + "|" + colorspace + "|" + range + "|" + scale + "|" + sorted.dump();
}

std::string renditionSignature(const EncoderDef &def)
{
	return renditionSignature(def.type, def.width, def.height, def.framerateNum, def.framerateDen, def.format,
				  def.colorspace, def.range, def.gpuScaleType, def.settings);
}

/* The keys that differ, with both values, in the one line the card prints and a case asserts. */
std::string settingsDiff(const nlohmann::ordered_json &mine, const nlohmann::ordered_json &theirs)
{
	const nlohmann::json left = mine.is_object() ? nlohmann::json(mine) : nlohmann::json::object();
	const nlohmann::json right = theirs.is_object() ? nlohmann::json(theirs) : nlohmann::json::object();
	std::vector<std::string> keys;
	for (auto it = left.begin(); it != left.end(); ++it)
		keys.push_back(it.key());
	for (auto it = right.begin(); it != right.end(); ++it)
		keys.push_back(it.key());
	std::sort(keys.begin(), keys.end());
	keys.erase(std::unique(keys.begin(), keys.end()), keys.end());

	const auto value = [](const nlohmann::json &obj, const std::string &key) {
		return obj.contains(key) ? obj[key].dump() : std::string("(absent)");
	};
	std::string out;
	int shown = 0;
	for (const auto &key : keys) {
		if (left.contains(key) && right.contains(key) && left[key] == right[key])
			continue;
		if (shown++ == 3) {
			out += ", ...";
			break;
		}
		if (!out.empty())
			out += ", ";
		out += key + " " + value(left, key) + " vs " + value(right, key);
	}
	return out;
}

std::string jsonString(const nlohmann::json &entry, const char *key)
{
	const auto it = entry.find(key);
	return (it != entry.end() && it->is_string()) ? it->get<std::string>() : std::string();
}

uint32_t jsonNumber(const nlohmann::json &entry, const char *key)
{
	const auto it = entry.find(key);
	return (it != entry.end() && it->is_number_unsigned()) ? it->get<uint32_t>() : 0;
}

} // namespace

/* The words that say what one encode is: its picture, its codec, its rate control, and the number that
 * control reads - in that order, which is the order the questions are asked. One composer for every surface
 * that names an encode, so the card's picker, the card's state line and the definitions pane cannot be three
 * sentences about one encode. See OBSBasicSettings.hpp for why these words are derived and never stored. */
QStringList OBSBasicSettings::EncoderEncodeFactsParts(const EncoderDef &def, bool includeShape) const
{
	QStringList parts;

	/* The picture the encoder will be given - unless the caller resolves that itself (see the flag on
	 * OBSBasicSettings.hpp): the words below are then the codec, the control and its number only.
	 *
	 * An audio definition is not asked. It encodes a mix and has no picture to name, and renditionShapeText()
	 * fills a size-less request from the canvas - which put "2160p60 (the session's)" on a PCM row and an AAC
	 * row in the definitions list (measured 2026-12-05), a number no audio encoder is ever handed. */
	if (includeShape && def.kind == QLatin1String("video")) {
		const QString shape = renditionShapeText(def);
		if (!shape.isEmpty())
			parts << shape;
	}

	/* The codec in the word the plugin's own display name gives it, with the brand cut: the row that
	 * carries a destination, a rendition, a codec, a control and a number has no room for a vendor. The
	 * plugin id stays where it is today - the header's tooltip and the log. */
	const QString codec = QString::fromStdString(EncoderCodecShortName(def.type));
	if (!codec.isEmpty())
		parts << codec;

	/* The rate control and its number, from the pool's resolver: it reads the key the codec's control
	 * actually uses, so a constant-QP encode is named by its QP and not by a bitrate it ignores, and a
	 * def that names neither prints what the plugin is opened with. */
	if (def.kind == QLatin1String("video")) {
		const EncoderRateControlPhrase rc = EncoderRateControlPhraseFor(def.type, def.settings);
		if (!rc.control.empty())
			parts << QString::fromStdString(rc.control);
		if (!rc.value.empty())
			parts << QString::fromStdString(rc.value);
	} else {
		/* An audio track is rate-controlled by its bitrate and nothing else: its plugin has no
		 * `rate_control` key for the resolver to name, so the number is said without a word. */
		if (def.settings.is_object() && def.settings.contains("bitrate") &&
		    def.settings["bitrate"].is_number()) {
			const QString rate =
				QString::fromStdString(EncoderDataRateText(def.settings["bitrate"].get<long long>()));
			if (!rate.isEmpty())
				parts << rate;
		}
	}

	return parts;
}

QString OBSBasicSettings::defDisplayName(const EncoderDef &def, bool includeShape) const
{
	QString name = QString::fromStdString(def.label.empty() ? def.type : def.label);

	/* The app's own generated suffix, healed at the surface and nowhere else: an older fetch stored
	 * "<row> <plugin id>" ("1440p60 obs_nvenc_hevc_tex"), and the plugin id is not a word the user reads -
	 * the facts below name the codec in the plugin's own display word. The stored label is left exactly as
	 * it is (a rename is the user's, and nothing rewrites a value behind their back: AGENTS 9.11). */
	const QString type = QString::fromStdString(def.type);
	if (name.endsWith(QStringLiteral(" ") + type))
		name = name.left(name.length() - type.length() - 1).trimmed();
	if (name == type)
		name.clear(); /* a def with no name of its own: the encode's facts are the name */

	/* The owner in front, when there is exactly one: the card whose ladder produced the row (its `origin`
	 * names it), or the single card whose slot list names the def. A def two cards name is owned by neither,
	 * and prefixing one of them would be a sentence about the wrong connection (AGENTS 9.1: the value is
	 * per destination, so the name is too). */
	const QString owner = EncoderDefOwnerCardName(def);
	if (!owner.isEmpty() && !name.contains(owner, Qt::CaseInsensitive))
		name = name.isEmpty() ? owner : owner + QStringLiteral(" ") + name;

	QStringList text(name);
	for (const QString &part : EncoderEncodeFactsParts(def, includeShape))
		if (!name.contains(part, Qt::CaseInsensitive))
			text << part;
	if (text.size() == 1 && name.isEmpty())
		text << type; /* nothing derived and nothing stored: say the codec id, as before */
	return text.join(QStringLiteral(" "));
}

QString OBSBasicSettings::EncoderDefOwnerCardName(const EncoderDef &def) const
{
	static constexpr std::string_view provider_prefix = "provider:";
	if (def.origin.compare(0, provider_prefix.size(), provider_prefix.data()) == 0) {
		const std::string card = std::string(def.origin.substr(provider_prefix.size()));
		const QString name = QString::fromStdString(ladderRowLabelPrefix(destinationEdits, card));
		/* `ladderRowLabelPrefix` falls back to the id; a card with no name of its own owns nothing to say. */
		const StreamingDestination *dest = destinationEdits.find(card);
		return (dest && !dest->name.empty()) ? name : QString();
	}

	QString owner;
	bool several = false;
	for (const auto &use : destinationEdits.defUsage(def.id)) {
		if (use.destId.empty())
			continue;
		if (owner.isEmpty()) {
			owner = QString::fromStdString(ladderRowLabelPrefix(destinationEdits, use.destId));
			continue;
		}
		if (QString::fromStdString(ladderRowLabelPrefix(destinationEdits, use.destId)) != owner) {
			several = true;
			break;
		}
	}
	return several ? QString() : owner;
}

std::vector<OBSBasicSettings::LadderRendition>
OBSBasicSettings::StageLadderRenditions(const std::string &id, const std::string &document, bool markChanged)
{
	std::vector<LadderRendition> rows;

	nlohmann::json cfg;
	try {
		cfg = nlohmann::json::parse(document);
	} catch (const nlohmann::json::exception &e) {
		blog(LOG_WARNING, "streaming destination '%s': the fetched ladder is not JSON (%s)", id.c_str(),
		     e.what());
		return rows;
	}

	const auto list = cfg.find("encoder_configurations");
	if (list == cfg.end() || !list->is_array())
		return rows;

	EncoderPool &pool = destinationEdits.encoderPool();
	if (!pool.usable()) {
		blog(LOG_WARNING, "streaming destination '%s': the fetched ladder staged nothing - %s", id.c_str(),
		     pool.loadError().c_str());
		return rows;
	}

	const std::string origin = "provider:" + id;
	int created = 0, reused = 0, nearMatch = 0, updated = 0, claimed = 0, adopted = 0;

	/* A fetch answers this card's rendition list wholesale, and the set of definitions that describe those renditions
	 * has to be answered with it: a rendition the provider stopped sending must not leave last answer's definition
	 * still applied to this card (EncoderDef::ladderCards, EncoderPool::clearLadderCards - the same lifetime
	 * rule EncoderRefs::renditions follows, AGENTS 9.5). The tiers below put back what this answer lands. */
	const size_t dropped = pool.clearLadderCards(id);

	for (const auto &entry : *list) {
		if (!entry.is_object())
			continue;

		LadderRendition row;
		const std::string type = jsonString(entry, "type");
		const uint32_t width = jsonNumber(entry, "width");
		const uint32_t height = jsonNumber(entry, "height");
		const std::string format = jsonString(entry, "format");
		const std::string colorspace = jsonString(entry, "colorspace");
		const std::string range = jsonString(entry, "range");
		const std::string scale = jsonString(entry, "gpu_scale_type");
		int fpsNum = 0, fpsDen = 1;
		if (entry.contains("framerate") && entry["framerate"].is_object()) {
			fpsNum = (int)jsonNumber(entry["framerate"], "numerator");
			const uint32_t den = jsonNumber(entry["framerate"], "denominator");
			fpsDen = den > 0 ? (int)den : 1;
		}
		nlohmann::ordered_json settings = nlohmann::ordered_json::object();
		if (entry.contains("settings") && entry["settings"].is_object())
			settings = nlohmann::ordered_json(entry["settings"]);

		row.row = renditionRow(height, fpsNum, fpsDen);
		const std::string signature = renditionSignature(type, width, height, fpsNum, fpsDen, format,
								 colorspace, range, scale, settings);

		/* Decide first, touch the pool afterwards: addDef reallocates the def vector, so no pointer
		 * read here may outlive it. The ids are all the decision needs. */
		/* The rate is compared as a rate, never as the fraction the provider happened to write: the
		 * same 30 fps rendition arrives as `60/2` on one card and `30/1` on another (ReduceFrameRatePair),
		 * and reading the pair raw made the near tier miss, so the fetch minted a twin for a rendition that
		 * is one picture - which is the card's missing "shared by" and a second encoder session on the
		 * adapter. Measured 2026-12-19 on the two 360p30 rows of one profile. */
		int rowNum = fpsNum, rowDen = fpsDen;
		ReduceFrameRatePair(rowNum, rowDen);
		auto sameRate = [&rowNum, &rowDen](const EncoderDef &def) {
			int defNum = def.framerateNum, defDen = def.framerateDen;
			ReduceFrameRatePair(defNum, defDen);
			return defNum == rowNum && defDen == rowDen;
		};

		std::string exact, sameShape, ownRow, ownLabel, claimedBy;
		nlohmann::ordered_json ownSettings;
		for (const EncoderDef &def : pool.defs()) {
			if (def.kind != "video")
				continue;
			if (renditionSignature(def) == signature) {
				exact = def.id;
				break;
			}
			/* This card's own definition of this row is decided by **origin and the provider's row
			 * name**, with the shape as a guard rather than an identity - and two fields this tier must
			 * never compare are the encoder and a size the definition leaves unnamed. An override
			 * exists precisely to substitute the encoder, and a definition whose shape row was cleared
			 * is still the row's own definition; the colour trio is the definition's claim for the same
			 * reason (§9.16 - a shared def supplies it, a card def may leave it to the row). Reading
			 * them here is what minted a second definition for one row: measured 2026-12-11, a card
			 * whose 1080p60 encoder was switched to `obs_x264` while the codec stayed H.264 stopped
			 * matching its own def, and the fetch staged a twin - after which the row's encode was
			 * decided by first-match order, behind the user's back. */
			const bool claimsThisRow = def.origin == origin && def.providerRow == row.row;
			if (claimsThisRow && ownRow.empty() && shapeClaimsMatch(def, width, height, fpsNum, fpsDen)) {
				ownRow = def.id;
				ownLabel = def.label;
				ownSettings = def.settings;
			}
			/* A claim that exists while its guard moved is still a claim: remembered so the create
			 * branch below can refuse to duplicate the row instead of adding a second definition that
			 * competes with it. The pool's order decides, which is the order the session's
			 * ladderOverrides walks - the page and the encode then agree on which one wins. */
			if (claimsThisRow && claimedBy.empty())
				claimedBy = def.id;
			/* A near match stays the same **codec**'s: offering a definition of another codec would let
			 * a fetch change what the provider (or the user's override) chose, and its diff column
			 * reads as a settings difference, not as a codec switch. */
			const bool sameEncodeShape = def.type == type && def.width == width && def.height == height &&
						     sameRate(def) && def.format == format &&
						     def.colorspace == colorspace && def.range == range;
			if (sameEncodeShape && sameShape.empty())
				sameShape = def.id;
		}

		if (!exact.empty()) {
			/* One def, every card that names it: the reuse the card states with its counts. And the
			 * def is now on record as this card's rendition, so the session builds that rendition from the def -
			 * the codec, the settings, the scaler and the colour the card's line reads - instead of
			 * leaving this card on the provider's per-card bytes while its own text promises one
			 * encode with the card that created the def (AGENTS 9.16). */
			row.defId = exact;
			row.shared = true;
			if (pool.stageLadderCard(exact, id))
				adopted++;
			reused++;
		} else if (!ownRow.empty()) {
			/* This card's own def for this row: the provider's row, staged as a definition the
			 * pane can edit, and the label the user renamed stays theirs. */
			row.defId = ownRow;
			row.shared = true;
			const std::string diff = settingsDiff(ownSettings, settings);
			const EncoderDef *ownDef = pool.find(ownRow);
			/* Three states, and the one that loses the user's work is the one this surface exists to
			 * stop (AGENTS 9.11: the fetch must not clobber an override, and an override must not
			 * clobber the fetch):
			 *  - an **override** (a mode the user chose): its settings outrank the provider's, the
			 *    definition is left alone, and the row names the mode it runs in;
			 *  - this card's **staged definition**, edited: those numbers are the encoder of this
			 *    rendition on this card (`EncoderPool::ladderOverrides` hands the def to the session
			 *    as a mirror rule, and the cost line prices the row with it), so the provider's new
			 *    answer does not overwrite them - that would be the loss of an edit that reaches the
			 *    wire. The drift is named in the direction the encode runs (AGENTS 9.14);
			 *  - a definition **nobody edited** (the settings equal the row's): the mirror follows the
			 *    document, which is the contract of a mirror, and the refresh is that contract kept.
			 * The shape keys stay as the def has them: the match that found the row is the match that
			 * protects it, and a rendition that moved out from under a def is a different rendition
			 * (AGENTS 9.1: the value lives at the scope the UI exposes it). */
			if (ownDef && ownDef->overridesCard(id)) {
				/* LadderRendition::diff is a std::string: the fetch's report lines are the log's own
				 * words, not the dialog's - they reach the row's line and the case's grep. */
				row.diff =
					std::string("ladder override (") +
					(ownDef->overridesDedicated() ? "dedicated encode" : "shared where possible") +
					"): your settings, not the provider's";
				row.conflicts = true;
			} else if (ownDef && ownDef->isLadderMirrorOf(id) && !diff.empty()) {
				row.diff = "this row encodes from your definition: " + diff;
				row.conflicts = true;
				nearMatch++;
			} else if (ownDef && ownDef->type != type) {
				/* The user's encoder choice sitting on this card's own definition of the row: a fetch never
			 * writes the provider's encoder back over it (AGENTS 9.11 - a user's edit outranks a
			 * provider's new answer), so the difference is what gets said. Without this branch the
			 * substitution falls through to the raw rewrite below and erases the choice the moment the
			 * ladder is asked again - which is how a card that was told to use x264 would wake up on
			 * the provider's HEVC. */
				row.diff = "this row keeps your definition's encoder: " + ownDef->type +
					   " over the provider's " + type;
				row.conflicts = true;
				nearMatch++;
			} else if (destinationEdits.encoderUse(ownRow).slotCount == 0) {
				/* The refresh of a mirror that no track slot names. It rewrites the definition from the
				 * PROVIDER's entry, and that entry keeps none of the person's own fields - `raw` is rebuilt
				 * from the document with only id/kind/origin/provider_row/label restored - so on a definition
				 * carrying a claim of theirs (a picture override, an override mode, a card list) this line
				 * DELETES that claim from behind them: the encoder then runs the provider's picture while the
				 * row still shows the size their override named, and no line says the override is gone. The
				 * 1440p60 row of 2026-12-19 (live_shape 3840x2160) survived this session only because the
				 * branch never fired. A refresh that would eat someone's work is not a refresh: leave the
				 * definition alone, say what differs, and let a press ask - `AdoptProviderRendition` is the
				 * same rewrite, run on their word (AGENTS 9.11). */
				const bool carriesWork = ownDef && (ownDef->liveShapeArmed() || ownDef->overrides());
				if (carriesWork) {
					row.diff =
						diff.empty()
							? "your picture override on this row, which the provider's answer "
							  "does not carry"
							: "your settings, not the provider's: " + diff;
					row.conflicts = true;
					nearMatch++;
				} else {
					nlohmann::ordered_json raw = entry;
					raw["id"] = ownRow;
					raw["kind"] = "video";
					raw["origin"] = origin;
					raw["provider_row"] = row.row;
					raw["label"] = ownLabel;
					/* Whom this definition describes survives the refresh: `ladder_cards` is the
					 * record of another card's rendition, not a field the provider owns, and losing it
					 * here would quietly split a shared encode on a fetch the user never looked at
					 * (AGENTS 9.16). */
					if (ownDef && !ownDef->ladderCards.empty())
						raw["ladder_cards"] = ownDef->ladderCards;
					if (pool.replaceDefRaw(ownRow, raw))
						row.updated = true;
					updated++;
				}
			} else if (!diff.empty()) {
				row.diff = "your def differs from the provider's answer: " + diff;
				row.conflicts = true;
				nearMatch++;
			}
		} else if (!sameShape.empty()) {
			/* The near match: same codec, size, rate and picture, settings differ. Nothing is
			 * staged - "reuse it" and "keep both" are the user's call (B3), and a fetch that
			 * quietly copied the pool would decide it for them.
			 *
			 * What IS recorded is the reuse itself: the card's row names this definition, so the
			 * encoder of this rendition is that definition, on this card as on the one that created it.
			 * Without the record the session hands this card no rule and the rendition runs the
			 * provider's bytes - a second encode of one picture, and a "shared by" the card prints
			 * from the definition's fields that the adapter never honours (AGENTS 9.16). */
			row.defId = sameShape;
			row.shared = true;
			if (const EncoderDef *def = pool.find(sameShape))
				row.diff = settingsDiff(def->settings, settings);
			if (pool.stageLadderCard(sameShape, id))
				adopted++;
			nearMatch++;
		} else {
			const std::string newId = EncoderPool::newId();
			const std::string label = ladderRowLabelPrefix(destinationEdits, id) + " " + row.row;
			nlohmann::ordered_json raw = entry;
			raw["id"] = newId;
			raw["kind"] = "video";
			raw["origin"] = origin;
			raw["provider_row"] = row.row;
			raw["label"] = label;

			EncoderDef def;
			def.id = newId;
			def.label = label;
			/* The row already has this card's definition and no tier could take it: what the definition
			 * names moved out from under the row. Never mint a twin for that - a second definition
			 * claiming one row leaves the encode to be decided by whichever the pool lists first
			 * (EncoderPool::ladderOverrides answers at the first match), a coin toss the user neither
			 * sees nor sets. Reuse the claim, name the drift on the card, and say it in the log:
			 * correcting the shape is the user's, on the definition's own row. */
			if (!claimedBy.empty()) {
				row.defId = claimedBy;
				row.shared = true;
				if (const EncoderDef *keeper = pool.find(claimedBy)) {
					row.diff = shapeDriftText(*keeper, width, height, fpsNum, fpsDen);
					if (row.diff.empty())
						row.diff = "its own claim, which the row does not contradict";
					blog(LOG_WARNING,
					     "streaming destination '%s': the provider's row '%s' is already "
					     "claimed by encoder definition '%s' (%s) - no second definition was "
					     "staged; the row encodes from it: %s",
					     id.c_str(), row.row.c_str(), keeper->label.c_str(), claimedBy.c_str(),
					     row.diff.c_str());
				}
				claimed++;
				rows.push_back(std::move(row));
				continue;
			}
			def.kind = "video";
			def.type = type;
			def.origin = origin;
			def.providerRow = row.row;
			def.width = width;
			def.height = height;
			def.framerateNum = fpsNum;
			def.framerateDen = fpsDen;
			def.gpuScaleType = scale;
			def.colorspace = colorspace;
			def.range = range;
			def.format = format;
			def.canvasIndex = (int)jsonNumber(entry, "canvas_index");
			def.settings = settings;
			pool.addDef(std::move(def));
			/* addDef rebuilds raw from the struct; the provider's own object goes in behind it, so
			 * a key no OBS code reads survives the save (the pool's verbatim contract). */
			pool.replaceDefRaw(newId, raw);
			row.defId = newId;
			row.created = true;
			created++;
		}

		rows.push_back(std::move(row));
	}

	/* The sentence the card's note gives the person at the window, in the same words, so a session is
	 * readable from its log and not only from the page (AGENTS 9.14). `already claimed` is the refusal: a
	 * row whose own definition exists but whose guard moved reuses that definition instead of gaining a
	 * twin, and the count is what tells the reader the provider's row was not orphaned. `runs a definition
	 * another card made` is the sharing this answer created: the rendition keeps that definition as its encoder,
	 * which is the difference between one session on the adapter and two (AGENTS 9.16). */
	blog(LOG_INFO,
	     "streaming destination '%s': the fetched ladder staged %zu rendition(s) as encoder defs - %d new, "
	     "%d reused, %d near match(es), %d updated, %d already claimed, %d kept your settings, %d run a "
	     "definition another card made (%d released)",
	     id.c_str(), rows.size(), created, reused, nearMatch, updated, claimed,
	     (int)std::count_if(rows.begin(), rows.end(), [](const LadderRendition &r) { return r.conflicts; }),
	     adopted, (int)dropped);

	if (created || updated || adopted || dropped) {
		/* The pool gained entries or its defs changed whom they describe, which is structure: its pane
		 * shows both, and the page is dirty so Apply writes encoders.json (invariant 8). An automatic
		 * ask shows the same rows in the same pane and leaves the page clean - the provider typed them,
		 * not the user, and Apply is the user's act (StageLadderRenditions' markChanged). */
		RebuildEncoderPoolPanes();
		if (markChanged)
			TouchDestinations();
	}
	return rows;
}

/* Take the provider's answer for one rendition, over the definition the person's own edit is holding. This is
 * the ONLY way a fetch removes a definition's `live_shape_*`, `ladder_override` and `override_destinations`:
 * `StageLadderRenditions` refuses to rewrite a definition that carries them (it keeps theirs and names the
 * difference), and this runs the same rewrite when the person says to - which is the difference between a
 * decision and an accident (AGENTS 9.11). The label stays theirs: adopting a provider's numbers is not renaming
 * a thing they named. The card's stored answer is the source, so the bytes adopted are what the provider sent. */
bool OBSBasicSettings::AdoptProviderRendition(const std::string &id, const std::string &defId,
					      const std::string &rowName)
{
	const auto answer = destinationLadderPreviews.find(id);
	if (answer == destinationLadderPreviews.end() || answer->second.empty())
		return false;
	if (defId.empty() || rowName.empty())
		return false;

	nlohmann::json cfg;
	try {
		cfg = nlohmann::json::parse(answer->second);
	} catch (const nlohmann::json::exception &) {
		return false;
	}
	const auto list = cfg.find("encoder_configurations");
	if (list == cfg.end() || !list->is_array())
		return false;

	EncoderPool &pool = destinationEdits.encoderPool();
	const EncoderDef *def = pool.find(defId);
	if (!def)
		return false;
	const std::string keptLabel = def->label;
	const std::string keptOrigin = def->origin;

	for (const auto &entry : *list) {
		if (!entry.is_object())
			continue;
		const uint32_t height = jsonNumber(entry, "height");
		int fpsNum = 0, fpsDen = 1;
		if (entry.contains("framerate") && entry["framerate"].is_object()) {
			fpsNum = (int)jsonNumber(entry["framerate"], "numerator");
			const uint32_t den = jsonNumber(entry["framerate"], "denominator");
			fpsDen = den > 0 ? (int)den : 1;
		}
		if (renditionRow(height, fpsNum, fpsDen) != rowName)
			continue;

		nlohmann::ordered_json raw = entry;
		raw["id"] = defId;
		raw["kind"] = "video";
		raw["origin"] = keptOrigin;
		raw["provider_row"] = rowName;
		raw["label"] = keptLabel;
		/* The reuse record survives. `ladder_cards` is not one of the person's answers - it is the record
		 * of which cards' ladders run this definition, and taking the provider's numbers for a rendition
		 * does not un-make another card's rendition. Dropping it here would silently un-share a rendition the
		 * moment its owning card adopted the provider's answer (AGENTS 9.16). */
		if (!def->ladderCards.empty())
			raw["ladder_cards"] = def->ladderCards;
		if (!pool.replaceDefRaw(defId, raw))
			return false;
		blog(LOG_INFO,
		     "streaming destination '%s': rendition '%s' now runs the provider's answer - definition "
		     "'%s' (%s) was rewritten from the document, its own picture override and settings with it",
		     id.c_str(), rowName.c_str(), keptLabel.c_str(), defId.c_str());
		return true;
	}
	return false;
}

/* The question a press of Fetch asks when the provider's new answer contradicts what the person put on a
 * definition. Staging already keeps THEIRS on every one of those rows (AGENTS 9.11) - what it could not do was
 * say so and offer the other answer, which is how a card can otherwise sit on a picture override nobody chose
 * since the last document arrived. One line per rendition, keep-mine as the default on each row and on the
 * dialog itself (closing it changes nothing), and the two whole-list buttons for one answer across all of them.
 * Called only from a press: the page-open ask must never put a modal in front of someone who fetched nothing,
 * and keep-mine silently is the safe half of that same rule (AGENTS 3g: the parent is this dialog, never null). */
void OBSBasicSettings::AskLadderRenditionConflicts(const std::string &id, const std::vector<LadderRendition> &rows)
{
	std::vector<const LadderRendition *> asking;
	for (const LadderRendition &row : rows) {
		if (row.conflicts && !row.defId.empty())
			asking.push_back(&row);
	}
	if (asking.empty())
		return;

	const StreamingDestination *card = destinationEdits.find(id);
	const QString name = QString::fromStdString(card ? card->name : id);
	const EncoderPool &pool = destinationEdits.encoderPool();

	QDialog dialog(this);
	dialog.setObjectName(QStringLiteral("ladderConflictDialog"));
	dialog.setWindowTitle(QTStr("Basic.Settings.Stream.Destinations.Fetch.Conflict.Title"));
	dialog.setModal(true);

	auto *body = new QVBoxLayout(&dialog);
	body->addWidget(new QLabel(QTStr("Basic.Settings.Stream.Destinations.Fetch.Conflict.Text")
					   .arg(name)
					   .arg(static_cast<qlonglong>(asking.size())),
				   &dialog));

	auto *grid = new QGridLayout();
	body->addLayout(grid);
	grid->addWidget(new QLabel(QTStr("Basic.Settings.Stream.Destinations.Fetch.Conflict.Row"), &dialog), 0, 0);
	grid->addWidget(new QLabel(QTStr("Basic.Settings.Stream.Destinations.Fetch.Conflict.Choice"), &dialog), 0, 1);

	QList<QComboBox *> choices;
	int r = 1;
	for (const LadderRendition *row : asking) {
		const EncoderDef *def = pool.find(row->defId);
		QString what = QString::fromStdString(row->row);
		if (def)
			what += QStringLiteral(" - ") + QString::fromStdString(def->label);

		auto *whatLabel = new QLabel(what, &dialog);
		whatLabel->setObjectName(QStringLiteral("ladderConflictRow_") + QString::number(r));
		whatLabel->setWordWrap(true);
		auto *whyLabel = new QLabel(QString::fromStdString(row->diff), &dialog);
		whyLabel->setObjectName(QStringLiteral("ladderConflictWhy_") + QString::number(r));
		whyLabel->setWordWrap(true);

		auto *choice = new QComboBox(&dialog);
		choice->setObjectName(QStringLiteral("ladderConflictChoice_") + QString::number(r));
		choice->addItem(QTStr("Basic.Settings.Stream.Destinations.Fetch.Conflict.KeepMine"));
		choice->addItem(QTStr("Basic.Settings.Stream.Destinations.Fetch.Conflict.TakeProvider"));
		choice->setCurrentIndex(0);

		auto *left = new QWidget(&dialog);
		auto *leftBox = new QVBoxLayout(left);
		leftBox->setContentsMargins(0, 0, 0, 0);
		leftBox->addWidget(whatLabel);
		leftBox->addWidget(whyLabel);
		grid->addWidget(left, r, 0);
		grid->addWidget(choice, r, 1);
		choices << choice;
		++r;
	}

	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
	auto *keepAll = buttons->addButton(QTStr("Basic.Settings.Stream.Destinations.Fetch.Conflict.KeepAll"),
					   QDialogButtonBox::ActionRole);
	auto *takeAll = buttons->addButton(QTStr("Basic.Settings.Stream.Destinations.Fetch.Conflict.TakeAll"),
					   QDialogButtonBox::ActionRole);
	keepAll->setObjectName(QStringLiteral("ladderConflictKeepAll"));
	takeAll->setObjectName(QStringLiteral("ladderConflictTakeAll"));
	buttons->button(QDialogButtonBox::Ok)->setText(QTStr("Basic.Settings.Stream.Destinations.Fetch.Conflict.Apply"));
	connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
	connect(keepAll, &QPushButton::clicked, &dialog, [&choices]() {
		for (QComboBox *choice : choices)
			choice->setCurrentIndex(0);
	});
	connect(takeAll, &QPushButton::clicked, &dialog, [&choices]() {
		for (QComboBox *choice : choices)
			choice->setCurrentIndex(1);
	});
	body->addWidget(buttons);

	if (dialog.exec() != QDialog::Accepted)
		return;

	int adopted = 0;
	for (qsizetype i = 0; i < choices.size() && i < static_cast<qsizetype>(asking.size()); ++i) {
		if (choices[i]->currentIndex() != 1)
			continue;
		if (AdoptProviderRendition(id, asking[i]->defId, asking[i]->row)) {
			++adopted;
			/* The row's text and the pool's list both quote this definition. */
			RestateCardsNamingDef(asking[i]->defId);
		}
	}
	if (adopted == 0)
		return;

	/* An adoption is an edit the profile has to keep: without this the person presses Fetch, takes the
	 * provider's numbers, and Apply stays grey while the staged pool differs from the file (AGENTS 9.14). */
	TouchDestinations();
	RestateDestinationTracks(id, false, false);
	blog(LOG_INFO, "streaming destination '%s': the person took the provider's answer for %d rendition(s)",
	     id.c_str(), adopted);
}

/* The endpoint moved, so the answer this card holds is the OLD endpoint's, and the video tracks it displays
 * are tracks of a connection this card no longer dials. RefreshDestinationLadderState already drops the
 * fetched **document** when the ask signature moves (the address, the key, the claim and the tick, read by
 * the request's own builder); the **renditions** did not go with it, and they are the half the card shows -
 * DestinationRenditionDefs reads this dialog's staged rows first and falls back to the durable
 * EncoderRefs::renditions and then to an origin sweep, so the old provider's video tracks came back through
 * a tier the preview clear never reached. The report of 2026-12-23: "video tracks which need to be deleted
 * after changing the endpoint. Currently they continue to stay."
 *
 * ONE CARD: the edit happened on this card's endpoint fields, so only its renditions are touched - another
 * card's ladder is another card's answer, and a sweep over the pool would take definitions a second
 * destination still uploads (AGENTS 9.16). STAGED like everything on this page: Apply writes the reference
 * file, Cancel drops it, and the definitions the old ladder made stay in the pool either way - this removes
 * the card's claim on them, never the defs (AGENTS 9.11).
 *
 * THE ASK, on the user's word of 2026-12-23: "If custom encoder configs were set and not only the normal
 * golive api response taken in without any change ask the user if they want to clear the renditions or keep
 * them." A row the fetch made in the provider's shape and recorded nothing about - no `diff`, no `conflicts`
 * - IS that response and goes unasked; anything else carries a setting that is not the provider's, so the
 * person is asked and keep is the default and the escape.
 *
 * LIMIT, stated rather than papered over: the durable tier has no row to read, so after a reopen the
 * question is answered from the def's own origin, and a definition edited in an EARLIER session kept that
 * origin - so an edit made before this dialog opened is not seen here and those renditions go without an
 * ask. The staged tier, which is what a fetch in this session made, is exact.
 */
void OBSBasicSettings::ClearLadderRenditionsForEndpointChange(const std::string &id)
{
	const auto staged = destinationLadderRenditions.find(id);
	std::vector<std::string> named;
	bool custom = false;

	if (staged != destinationLadderRenditions.end()) {
		for (const LadderRendition &row : staged->second) {
			if (!row.defId.empty())
				named.push_back(row.defId);
			/* "the normal golive api response taken in without any change" is a row whose fetch
			 * recorded no difference of its own. Whether the row created a fresh def or matched an
			 * identical one is reuse bookkeeping, not an edit: a provider row that landed on the
			 * profile-seeded def of the same shape still carries only the provider's settings, so
			 * it must clear silently. Only a recorded drift or conflict says the person changed
			 * something here. */
			if (!row.diff.empty() || row.conflicts)
				custom = true;
		}
	} else {
		named = destinationEdits.encoderRefs(id).renditions;
		const EncoderPool &pool = destinationEdits.encoderPool();
		const std::string own_origin = "provider:" + id;
		for (const std::string &def_id : named) {
			const EncoderDef *def = pool.find(def_id);
			if (!def || def->origin != own_origin)
				custom = true;
		}
	}

	if (named.empty())
		return;

	const int count = static_cast<int>(named.size());
	const StreamingDestination *card = destinationEdits.find(id);
	const QString name = QString::fromStdString(card ? card->name : id);
	const bool clear = !custom || AskKeepOrClearRenditions(name, count);

	if (!clear) {
		blog(LOG_INFO,
		     "streaming destination '%s': its endpoint changed and it holds %d rendition(s) carrying "
		     "settings of its own - the person chose to keep them",
		     id.c_str(), count);
		return;
	}

	destinationLadderRenditions.erase(id);
	destinationEdits.setLadderRenditionRefs(id, {});
	/* The picker's ITEMS are built once and RestateRenditionPicker rewrites their text without removing
	 * any, so the list only drops the old renditions on the relayout pass - the one the route change
	 * above already uses (RestateDestinationTrackAuthoring). markChanged is what lets Apply commit the
	 * clearing: a staged change the page cannot commit is a card showing no tracks over a file that still
	 * names them (AGENTS 9.14). */
	RestateDestinationTracks(id, true, true);
	blog(LOG_INFO,
	     "streaming destination '%s': its endpoint changed, so the %d rendition(s) of the connection it "
	     "used to dial are %s; the definitions they named stay in the pool",
	     id.c_str(), count, custom ? "cleared, after being asked" : "cleared");
}

/* One question, two answers, parented to this dialog: AGENTS 3g's rule is that a helper whose path needs a
 * widget is handed one by every caller, because a null parent is a null dereference on the calling thread
 * and not a skip. */
bool OBSBasicSettings::AskKeepOrClearRenditions(const QString &name, int count)
{
	QMessageBox box(this);
	box.setObjectName(QStringLiteral("endpointRenditionDialog"));
	box.setWindowTitle(QTStr("Basic.Settings.Stream.Destinations.EndpointChanged.Renditions.Title"));
	box.setText(QTStr("Basic.Settings.Stream.Destinations.EndpointChanged.Renditions.Text").arg(name).arg(count));

	QPushButton *const clear_button = box.addButton(
		QTStr("Basic.Settings.Stream.Destinations.EndpointChanged.Renditions.Clear"), QMessageBox::AcceptRole);
	QPushButton *const keep_button = box.addButton(
		QTStr("Basic.Settings.Stream.Destinations.EndpointChanged.Renditions.Keep"), QMessageBox::RejectRole);
	clear_button->setObjectName(QStringLiteral("endpointRenditionClear"));
	keep_button->setObjectName(QStringLiteral("endpointRenditionKeep"));
	/* Keep is the default and the escape, for the reason the conflict box states: the safe answer to "did
	 * you mean to lose your settings?" is no, and a window closed by the manager answers its escape button
	 * (AGENTS 9.10's chain). Both setters are QMessageBox's and NOT QDialog's - Qt 6's QDialog declares
	 * neither, which is why the rest of the tree calls them on a message box (UIValidation.cpp,
	 * OBSBasic_Dropfiles.cpp). */
	box.setDefaultButton(keep_button);
	box.setEscapeButton(keep_button);

	box.exec();
	return box.clickedButton() == clear_button;
}

/* The renditions of this card, as the pool knows them. The origin tag B2 wrote ("provider:<id>") is the whole
 * query: it says which destination's fetch made the def, and the def carries the provider's row name, so the
 * card's list is the provider's ladder - not a second copy of the document the app would have to keep in step.
 *
 * Two orders, one list: while this dialog holds the fetch's rows, their order is the provider's; after a reopen
 * the defs are still in the pool (Apply wrote them) and the pool's order is used. A def that is not a video def
 * cannot be a video rendition, so the kind is checked in both paths.
 *
 * The three tiers answer in that order and the LAST one is a reconstruction, never an overruling: the origin
 * tag says which fetch made a def, and a fetch that made it for a ladder the card no longer has made it for a
 * connection this card does not dial. So the sweep runs only where the model has not answered the question -
 * see the test at its foot. */
std::vector<std::string> OBSBasicSettings::DestinationRenditionDefs(const std::string &id)
{
	const EncoderPool &pool = destinationEdits.encoderPool();
	if (!pool.usable())
		return {};

	const std::string origin = "provider:" + id;
	std::vector<std::string> defs;
	const auto staged = destinationLadderRenditions.find(id);
	if (staged != destinationLadderRenditions.end()) {
		for (const LadderRendition &row : staged->second) {
			if (row.defId.empty())
				continue;
			const EncoderDef *def = pool.find(row.defId);
			/* The staged row IS the provenance, so it is not re-filtered by the def's origin.
			 * `StageLadderRenditions` maps a rendition to the def that carries it through three tiers,
			 * and two of them legitimately land on a definition the card already had: the exact
			 * signature match (`exact`, any def in the pool) and the near match (`sameShape`, same
			 * codec, size, rate and picture). Requiring origin "provider:<id>" here threw both
			 * away, and the case that shows it is the provider's TOP rendition: measured 2026-12-19,
			 * card a's ladder came back with 1440p60 through 160p as six origin:"provider:a"
			 * defs while its 3840x2160@60 AV1 rendition was reused from the card's own def and so
			 * vanished from the rendition list - and card c, whose whole ladder reused existing
			 * defs, had no provider:c def at all, so after a successful fetch the card still
			 * offered its one stale track and was judged a plain connection. The durable fallback
			 * below keeps the origin test: after a reopen the staged map is gone, and the origin
			 * is then the only thing that says which defs a ladder made (AGENTS 9.1). */
			if (def && def->kind == "video")
				defs.push_back(row.defId);
		}
	}
	if (defs.empty()) {
		/* The durable tier: what this card's own ladder uploaded the last time the profile was saved.
		 * It has to come before the origin sweep, because a rendition the fetch matched onto an existing
		 * definition kept that definition's origin - often another card's - so the sweep below cannot
		 * see it, and the card loses both its rendition list and the sharing the other card reports
		 * (EncoderRefs::renditions; measured 2026-12-19, where a reopened profile printed no "shared by"
		 * on five renditions that card b really does upload). */
		for (const std::string &did : destinationEdits.encoderRefs(id).renditions) {
			if (std::find(defs.begin(), defs.end(), did) != defs.end())
				continue;
			const EncoderDef *def = pool.find(did);
			if (def && def->kind == "video")
				defs.push_back(did);
		}
	}
	if (defs.empty() && !destinationEdits.encoderRefs(id).renditionsStaged) {
		/* A RECONSTRUCTION must not overrule an ANSWER, and `renditionsStaged` is the model saying it has
		 * answered: the flag is set by every writer of the list - `setLadderRenditionRefs` for a staged one
		 * and the refs parser for a key on disk - and it is written for an EMPTY list too, which is the whole
		 * point of it (EncoderPool.hpp: a provider that stops sending renditions clears the card's stale one
		 * instead of leaving the previous six behind as the proof the card is ladder-armed).
		 *
		 * Without this test the sweep put a cleared ladder straight back. Measured 2026-12-23 on the review
		 * profile: the card whose endpoint moved from a built-in provider to the person's own RTMP/SRT/RIST
		 * server cleared its five renditions - the log's "its endpoint changed, so the 5 rendition(s) of the
		 * connection it used to dial are cleared" - its count line read "1 video, 1 audio" and its cost line
		 * priced the shared stream encoder, and the picker still printed "all renditions: 1440p60 + 1080p60 +
		 * 720p60 + 480p30 + 360p30", because the defs that fetch made were still in the pool under origin
		 * "provider:<id>" and this tier read nothing but the origin. The same hole served the case the flag
		 * was written for: a provider that answers with zero renditions kept showing the ones it used to
		 * send. Both halves are the card claiming tracks of a connection it no longer dials.
		 *
		 * A card the model has never answered keeps the sweep - no reference file, or a file carrying no
		 * `renditions` key, is the plain card's state, and there the origin tag really is the only thing that
		 * says which defs a ladder made (the 2026-12-19 measurement in the durable tier's own comment). */
		for (const EncoderDef &def : pool.defs()) {
			if (def.kind == "video" && def.origin == origin)
				defs.push_back(def.id);
		}
	}
	return defs;
}

/* Which card claims this definition as one of its renditions, or an empty string when no card does -
 * the eligibility half of the origin tag, read from the two lists that name renditions instead of from
 * the tag. The tag answers "which fetch made this definition"; it cannot answer "does any card still
 * upload it", and EncoderDefReasonsFor's ownership is that second question.
 *
 * Two measurements settled it. A fetch whose rendition matched a definition the card already had keeps
 * that definition's origin, which is often another card's (2026-12-19), so the tag names the wrong
 * owner. And after an endpoint change the clear removes the card's claim on the defs and leaves the defs
 * in the pool (AGENTS 9.16: one definition can be what two cards upload), so five defs still tagged
 * "provider:twitch" belonged to nobody - which the tag reported as five rows of a live ladder, and made
 * them undeletable through the one predicate the cleanup sheet reads.
 *
 * The card list is walked in the order the page shows it, and the dialog's staged rows are the fallback:
 * staging writes the durable list through setLadderRenditionRefs, so the two agree whenever a fetch ran,
 * and a staged row that never reached it is still a claim. */
std::string OBSBasicSettings::DestinationClaimingRendition(const std::string &defId) const
{
	if (defId.empty())
		return {};

	for (const StreamingDestination &dest : destinationEdits.destinations()) {
		const auto refs = destinationEdits.encoderRefs(dest.id);
		if (std::find(refs.renditions.begin(), refs.renditions.end(), defId) != refs.renditions.end())
			return dest.id;
	}

	for (const auto &[cardId, rows] : destinationLadderRenditions) {
		for (const LadderRendition &row : rows) {
			if (row.defId == defId)
				return cardId;
		}
	}

	return {};
}

/* The line the picker shows while it is shut: every rendition of this card, by shape, in the provider's order.
 * The user's request of 2026-11-23 is that the control's text answer "what is on this connection" before the
 * list is opened, and the answer is the ladder: 2560x1440@60 + 1920x1080@60. */
QString OBSBasicSettings::DestinationRenditionSummary(const std::string &id)
{
	const EncoderPool &pool = destinationEdits.encoderPool();
	std::vector<std::string> defs = DestinationRenditionDefs(id);
	if (defs.empty())
		return QString();

	QStringList shapes;
	for (const std::string &defId : defs) {
		if (const EncoderDef *def = pool.find(defId))
			shapes << RenditionShapeWithOverride(*def);
	}
	if (shapes.isEmpty())
		return QString();
	return QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks.Renditions")
		.arg(shapes.join(QStringLiteral(" + ")));
}

/* A rendition's picture, then - when the definition's live picture override moves it - the resolution that
 * will really be encoded in parentheses: "1440p60 (2160p60)". The plain shape is the provider's row and the
 * definition's match guard; the override is the second claim on the running encode. Only the pair tells the
 * person what they asked for and what they overrode, and the encoder is built at the second number (the same
 * claim apply_ladder_override folds into the rendition the pool keys - AGENTS 9.14's one mechanism). An override
 * that claims nothing, or one that leaves the picture where the row put it, says nothing in parentheses. */
QString OBSBasicSettings::RenditionShapeWithOverride(const EncoderDef &def) const
{
	const QString row = renditionShapeText(def);
	const auto claim = def.liveShapeClaim();
	if (!claim)
		return row;

	const uint32_t h = claim->height ? claim->height : def.height;
	const int num = claim->fpsNum > 0 ? claim->fpsNum : def.framerateNum;
	const int den = claim->fpsNum > 0 ? (claim->fpsDen > 0 ? claim->fpsDen : 1)
					  : (def.framerateDen > 0 ? def.framerateDen : 1);
	if (h == 0 || num <= 0)
		return row;

	const QString over = QString::fromStdString(EncoderPool::providerRowKey(h, num, den));
	if (row.isEmpty() || row == over)
		return row;
	return row + QStringLiteral(" (") + over + QStringLiteral(")");
}

/* Which destinations share one encode object, exactly as the fan-out decides it at stream start. The group
 * function is the same key the encoder pool acquires on for a provider rendition (so the card cannot promise
 * a sharing the session will not perform - AGENTS 9.16), and a plain definition's id for everything else
 * (the plain path shares one definition's encoder between the cards that name it, AdvancedOutput). Every
 * video definition of every staged card is walked, so two cards that asked the provider for the same rendition
 * - two mirror definitions of one row, named by no slot - are found to be one encode. */
QStringList OBSBasicSettings::DestinationSharedByCards(const EncoderDef &def)
{
	const EncoderPool &pool = destinationEdits.encoderPool();
	if (!pool.usable() || def.kind != QLatin1String("video"))
		return {};

	/* Direct-initialisation, not an assignment: obs_get_main_canvas() hands out a reference
	 * (obs_canvas_get_ref of the main canvas), and OBSRefAutoRelease's constructor adopts what it is given
	 * while its operator= would take a second one (AGENTS 3b). Read the getter's body before deciding who
	 * owns its pointer - the two claim builders above this function adopt the same getter the same way. A raw
	 * pointer here kept one reference alive for the life of the process, which is what every session that
	 * opened this page reported at exit as "1 canvas(s) were remaining" / "Number of memory leaks: 1": the
	 * main canvas stayed registered into obs_free_data(), which runs after obs_shutdown() has torn the
	 * graphics down (AGENTS 9.17 - what a getter stores, it owns; what a getter returns refs, the caller
	 * must return). */
	OBSCanvasAutoRelease canvas{obs_get_main_canvas()};
	const int central_keyint = StreamingKeyframeIntervalSec(main->Config());

	const auto groupOf = [&](const EncoderDef &d, const std::string &cardId) -> std::string {
		if (d.isProviderMirror())
			return MultitrackVideoShareKeyForDef(d, canvas.Get(), central_keyint, cardId);
		return "id:" + d.id;
	};

	const std::string target = groupOf(def, [this, &def]() -> std::string {
		static constexpr std::string_view pp = "provider:";
		if (def.origin.compare(0, pp.size(), pp.data()) == 0)
			return def.origin.substr(pp.size());
		return std::string();
	}());

	QStringList names;
	for (const StreamingDestination &d : destinationEdits.destinations()) {
		const QString card = QString::fromStdString(ladderRowLabelPrefix(destinationEdits, d.id));
		// The renditions this card's fetch staged, plus the definitions its own slot list names: the
		// encodes this card uploads, which is the set the fan-out keys per rendition into the pool.
		std::vector<std::string> ids = DestinationRenditionDefs(d.id);
		for (const std::string &did : destinationEdits.encoderRefs(d.id).video)
			if (std::find(ids.begin(), ids.end(), did) == ids.end())
				ids.push_back(did);
		for (const std::string &did : ids) {
			const EncoderDef *other = pool.find(did);
			if (!other || other->kind != QLatin1String("video"))
				continue;
			if (groupOf(*other, d.id) == target) {
				if (!names.contains(card))
					names << card;
				break;
			}
		}
	}
	return names;
}

/* One video encode, named in the words the user asked for: the picture (with the override beside it), the
 * codec, the rate control and its number, and the cards the encoder pool runs it for. The facts come from the
 * one composer every surface uses (AGENTS 9.14), the sharing from the pool's own key (AGENTS 9.16), so a row
 * here and the encode on the wire are the same encode described once. */
QString OBSBasicSettings::DestinationEncodeLine(const EncoderDef &def, const QStringList &sharedCards) const
{
	QStringList parts;
	const QString shape = RenditionShapeWithOverride(def);
	if (!shape.isEmpty())
		parts << shape;
	for (const QString &part : EncoderEncodeFactsParts(def, /*includeShape=*/false))
		parts << part;

	QString line = parts.join(QStringLiteral(" "));
	/* "shared by" is a fact about the OTHER cards. The set the caller passes always contains the card
	 * whose picker this line is (all three call sites are this card's video picker - filled two ways and
	 * restated in place), so a set of one names a rendition this destination encodes on its own, and
	 * printing its own name beside it advertises a sharing that is not happening (the user's request of
	 * 2026-12-19: a rendition only its own destination uses carries no shared-by at all). Two or more is
	 * the case worth saying, because that one is what saves the adapter an encode. */
	if (sharedCards.size() > 1)
		line += QStringLiteral(" ") + QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks.SharedBy")
						      .arg(sharedCards.join(QStringLiteral(" | ")));
	return line;
}

/* Re-write the lines of one rendition picker from the pool, in place. The head is the ladder summary and every
 * item is its def's shape, so a resolution, a frame rate or a codec the user changed shows up in the control
 * that names it - and nothing else on the card moves: a rebuild takes the spin box out from under the cursor
 * (§9.12), which is why this path exists beside RestateDestinationTracks(). */
void OBSBasicSettings::RestateRenditionPicker(QComboBox *pick, const std::string &id)
{
	if (!pick)
		return;
	const EncoderPool &pool = destinationEdits.encoderPool();
	if (!pool.usable())
		return;

	/* The head entry is the only item of the list whose data is empty: a card that fetched a ladder
	 * shows its rendition set there, and a card that has none shows what its connection does instead.
	 * The item's **text** moves while its empty data keeps meaning "this slot names nothing"
	 * (AGENTS 9.13 - the entry is the slot's removal, never a hole). The ladder is fetched, cleared,
	 * or replaced while the dialog is open, so the restatement rewrites the texts and re-finds the
	 * slot's own choice: the mutation is not an edit, so the signals are blocked and a slot that
	 * names nothing lands back on the head, never on a definition. */
	const QString summary = DestinationRenditionSummary(id);
	const QString picked = pick->currentData().toString();
	{
		const QSignalBlocker block(pick);
		const bool has_head = pick->count() > 0 && pick->itemData(0).toString().isEmpty();
		if (has_head) {
			pick->setItemText(
				0, summary.isEmpty()
					   ? QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks.UnnamedHead")
					   : summary);
			pick->setItemData(0,
					  QTStr(summary.isEmpty() ? "Basic.Settings.Stream.Destinations.Encoder"
								    ".Tracks.UnnamedHeadHint"
								  : "Basic.Settings.Stream.Destinations.Encoder"
								    ".Tracks.RenditionHeadHint"),
					  Qt::ToolTipRole);
		}
		/* The same rule the build path applies, restated because the ladder (and with it the row count)
		 * moves while the dialog is open: the head is a heading on the card's only video row, so it is
		 * readable there but not choosable - unless the ladder carries the video, which makes that row
		 * removable and the head the way out of it (AGENTS 9.13). */
		if (has_head) {
			auto *model = qobject_cast<QStandardItemModel *>(pick->model());
			QStandardItem *head = model ? model->item(0) : nullptr;
			if (head) {
				const bool may_leave = destinationEdits.encoderRefs(id).video.size() > 1 ||
						       destinationEdits.ladderVideoTrackCount(
							       id, MultitrackVideoDeveloperModeEnabled()) > 0;
				head->setFlags(may_leave
						       ? (head->flags() | Qt::ItemIsEnabled | Qt::ItemIsSelectable)
						       : (head->flags() & ~(Qt::ItemIsEnabled | Qt::ItemIsSelectable)));
			}
		}
		for (int i = has_head ? 1 : 0; i < pick->count(); i++) {
			const QString data = pick->itemData(i).toString();
			if (data.isEmpty())
				continue;
			if (const EncoderDef *def = pool.find(data.toStdString())) {
				pick->setItemText(i,
						  def->kind == QLatin1String("video")
							  ? DestinationEncodeLine(*def, DestinationSharedByCards(*def))
							  : defDisplayName(*def));
			}
		}
		const int at = pick->findData(picked);
		pick->setCurrentIndex(at >= 0 ? at : (has_head ? 0 : -1));
	}
}
bool OBSBasicSettings::SlotIsOwnCopy(const std::string &def_id)
{
	const EncoderPool &pool = destinationEdits.encoderPool();
	if (!pool.usable())
		return false;
	const EncoderDef *def = pool.find(def_id);
	if (!def || !def->raw.is_object() || !def->raw.contains("cloned_from"))
		return false;
	return def->raw["cloned_from"].is_string() && !def->raw["cloned_from"].get<std::string>().empty();
}

std::string OBSBasicSettings::CloneDefForSlot(const std::string &id, size_t slot)
{
	EncoderPool &pool = destinationEdits.encoderPool();
	if (!pool.usable())
		return std::string();
	EncoderRefs refs = destinationEdits.encoderRefs(id);
	if (!refs.present || slot >= refs.video.size())
		return std::string();
	std::string cloneId;
	if (!pool.cloneDef(refs.video[slot], &cloneId))
		return std::string();

	/* The copy starts from the codec's own defaults: the fields the panel carries belong to the definition
	 * as it was read, and a copy that kept them would report an edit nobody accepted (the def branch's
	 * rule, copied so the two paths cannot drift). */
	if (const EncoderDef *clone = pool.find(cloneId)) {
		nlohmann::ordered_json cloneRaw = clone->raw;
		if (cloneRaw.contains("settings")) {
			cloneRaw.erase("settings");
			pool.replaceDefRaw(cloneId, std::move(cloneRaw));
		}
	}

	refs.video[slot] = cloneId;
	destinationEdits.setEncoderVideoRefs(id, refs.video);
	TouchDestinations();
	return cloneId;
}

std::string OBSBasicSettings::StageDefEditForSlot(const std::string &id, size_t slot,
						  const std::function<void(nlohmann::ordered_json &)> &edit)
{
	EncoderPool &pool = destinationEdits.encoderPool();
	if (!pool.usable())
		return std::string();
	const EncoderRefs refs = destinationEdits.encoderRefs(id);
	if (!refs.present || slot >= refs.video.size())
		return std::string();
	std::string targetId = refs.video[slot];
	const EncoderDef *def = pool.find(targetId);
	if (!def)
		return std::string();

	/* The offer tier of the track rows: a def that other cards name is shared, so an edit here changes
	 * their streams too. Asked once per def for the life of the dialog - a resolution typed ten times must
	 * not ask ten times - and Cancel stages nothing at all. */
	const auto use = destinationEdits.encoderUse(targetId);
	if (use.cardCount > 1 && defOfferDecided_.count(targetId) == 0) {
		QStringList others;
		for (const StreamingDestinations::DefUsage &u : destinationEdits.defUsage(targetId)) {
			if (!u.video || u.destId == id)
				continue;
			const StreamingDestination *other = destinationEdits.find(u.destId);
			others << QString::fromStdString(other ? other->name : u.destId);
		}
		if (!others.isEmpty()) {
			QMessageBox box(this);
			box.setIcon(QMessageBox::Question);
			box.setWindowTitle(QTStr("Basic.Settings.Stream.Destinations.Encoder.Offer.Title"));
			box.setText(QTStr("Basic.Settings.Stream.Destinations.Encoder.Offer.Text")
					    .arg(QString::fromStdString(def->label.empty() ? def->type : def->label))
					    .arg(QString::fromStdString(def->type))
					    .arg(others.join(QStringLiteral(", "))));
			QPushButton *changeAll =
				box.addButton(QTStr("Basic.Settings.Stream.Destinations.Encoder.Offer.ChangeAll"),
					      QMessageBox::AcceptRole);
			QPushButton *copyButton =
				box.addButton(QTStr("Basic.Settings.Stream.Destinations.Encoder.Offer.Copy"),
					      QMessageBox::ActionRole);
			changeAll->setObjectName("destTrackOfferChangeAll");
			copyButton->setObjectName("destTrackOfferCopy");
			box.exec();

			const QAbstractButton *clicked = box.clickedButton();
			if (clicked == copyButton) {
				targetId = CloneDefForSlot(id, slot);
				if (targetId.empty())
					return std::string();
				def = pool.find(targetId);
				if (!def)
					return std::string();
			} else if (clicked == changeAll) {
				defOfferDecided_.insert(refs.video[slot]);
			} else {
				return std::string();
			}
		}
	}

	nlohmann::ordered_json raw = def->raw;
	edit(raw);
	if (!pool.replaceDefRaw(targetId, std::move(raw))) {
		/* Spoken for the same reason as the def path's refusals: the widgets above have already moved,
		 * and only the log separates a refused write from a write that was never asked for. */
		blog(LOG_WARNING,
		     "Rejected the edit of the definition behind slot %zu of streaming destination '%s': the pool refused the edited entry",
		     slot, id.c_str());
		return std::string();
	}
	TouchDestinations();
	return targetId;
}

/* A track row that names its definition directly - its subject is one of
 * the provider's ladder renditions rather than a position in EncoderRefs::video (kRenditionSlot). No caller passes that
 * value today: the card's per-rendition rows went on 2026-12-14 (the user's call - see the tracks table), so the
 * rendition whose boxes a card shows is the one the owned row's picker holds. The form stays because it is this
 * function's contract for a rendition and it is what a reversal re-attaches; if that look settles elsewhere, this branch
 * and kRenditionSlot leave with it.
 *
 * WHY IT IS NOT THE SLOT PATH WITH A FAKE INDEX. StageDefEditForSlot resolves the definition **from the list**,
 * so a rendition row handed a made-up index would be refused by its bound check and every field on the row would
 * stage nothing - a panel of controls that answer themselves (AGENTS 9.14). And its fan-out offer asks the
 * person before changing other cards' streams: a rendition row lists only definitions whose origin is this card
 * (DestinationRenditionDefs filters on "provider:<id>"), so there is no other card to ask, and the reuse/copy
 * answer would re-point a slot this row does not own. Both halves of the slot path are therefore absent here by
 * the row's own nature, not by a flag that could drift out of step with it. */
std::string OBSBasicSettings::StageDefEditForDef(const std::string &targetId,
						 const std::function<void(nlohmann::ordered_json &)> &edit)
{
	EncoderPool &pool = destinationEdits.encoderPool();
	if (!pool.usable()) {
		/* A row whose edit lands nowhere is a panel of controls that answer themselves: the boxes move,
		 * the sentence under them follows, and the profile never learns. Three returns below were silent
		 * about it, which is why "my override did not stick" was not readable from any log (AGENTS 9.14:
		 * a request that cannot be honoured is spoken). */
		blog(LOG_WARNING,
		     "Rejected the edit of encoder definition '%s': this profile's encoder pool did not load (%s)",
		     targetId.c_str(), pool.loadError().c_str());
		return std::string();
	}
	const EncoderDef *def = pool.find(targetId);
	if (!def) {
		blog(LOG_WARNING,
		     "Rejected the edit of encoder definition '%s': no definition of that id is in this profile's pool",
		     targetId.c_str());
		return std::string();
	}

	nlohmann::ordered_json raw = def->raw;
	edit(raw);
	if (!pool.replaceDefRaw(targetId, std::move(raw))) {
		blog(LOG_WARNING,
		     "Rejected the edit of encoder definition '%s': the pool refused the edited entry (its id must name the definition it replaces)",
		     targetId.c_str());
		return std::string();
	}
	TouchDestinations();
	return targetId;
}

/* Drop the headroom rows whose widget is gone. A card registers one per panel that shows a definition, and its
 * panels are destroyed by several paths - the track table's rebuild, the picker's view-only handler, a whole-page
 * rebuild - so the list is pruned wherever it is touched rather than owned by one of them: a row whose widget has
 * been deleted has nothing to restate, and holding an entry that is merely hidden (a panel whose slot names no
 * definition, a collapsed section) is right - it is the same widget, and it becomes visible again with the number
 * it owes (AGENTS 8 rule 3). */
static void PruneDeadHeadroomRows(std::vector<std::shared_ptr<EncoderHeadroomRowHandle>> &rows)
{
	rows.erase(std::remove_if(rows.begin(), rows.end(),
				  [](const std::shared_ptr<EncoderHeadroomRowHandle> &h) { return !h || !h->row; }),
		   rows.end());
}

/* The settings of the rendition one slot names, below its row. The field set is the plugin's own - the same
 * view the definitions pane and the profile page build (AGENTS 8: not a second form written for it) - so every
 * codec's fields, its help text and its dependencies come from the encoder, and a codec with no plugin here
 * says so by name.
 *
 * An edit stages on the definition, and a definition other cards name is asked about first - the def branch's
 * own offer tier (the same keys, the same two answers), with the row's reuse/copy line as its inline form: the
 * counts above name who else encodes with it, Apply is what writes the pool (invariant 8). Nothing is rebuilt
 * from inside the view's own Changed signal - that is the widget emitting it. */
void OBSBasicSettings::BuildDestinationTrackSettings(QWidget *host, QVBoxLayout *layout, QComboBox *pick,
						     const QString &prefix, const std::string &id, size_t slot,
						     const std::string &def_id)
{
	const EncoderPool &pool = destinationEdits.encoderPool();
	const EncoderDef *def = def_id.empty() || !pool.usable() ? nullptr : pool.find(def_id);
	host->setVisible(def != nullptr);
	if (!def)
		return;

	/* Who the row's subject is: a position in this card's own `EncoderRefs::video`, or one of the
	 * provider's ladder renditions (kRenditionSlot). The card lists no row per rendition any more (the user's call of
	 * 2026-12-14), so the slot form is the only one called today.
	 * The panel is the same for both, because it is one definition with one set of fields and one set of
	 * keys staged into encoders.json (AGENTS 9.14's one mechanism); what differs is **where an edit lands**.
	 * A slot row stages the definition its slot names, so the fan-out offer's "give this one its own copy"
	 * can move that slot, and the reuse/copy radios are the inline form of that answer. A rendition row
	 * stages the definition it names: the ladder, not this card, owns the list (AGENTS 9.13), there is no
	 * slot to re-point, and a clone would lose the `origin: provider:<card>` binding that makes the
	 * definition its rendition's mirror in the first place - which is why that answer is not offered rather
	 * than offered and refused (AGENTS 9.2). */
	const bool via_slot = (slot != kRenditionSlot);

	const auto use = destinationEdits.encoderUse(def->id);
	auto header = new QLabel(defDisplayName(*def));
	header->setObjectName(prefix + QStringLiteral("Header"));
	header->setWordWrap(true);
	header->setToolTip(QString::fromStdString(def->id));
	layout->addWidget(header);

	/* The track's own shape, in the panel's first block (the user's request of 2026-11-25: *"it is not
	 * possible to chose the resolution and encoder"*). The four controls used to be inserted into the
	 * plugin's QFormLayout, which put them (a) inside the codec's scroll area, where the panel's own
	 * scroll position hides them above "Rate Control", (b) among the codec's fields, where they read as
	 * codec options, and (c) at the form's head, because the row lookup by label text never matched the
	 * property id it was given. They are not the codec's settings: they are this track's picture, and
	 * the encoder they select is what decides which form is below. The host is created here and filled
	 * after the staging path exists, and its rows are laid out one label and one field per row so the
	 * sum of the minimums stays under the card column's width (AGENTS 9.18). */
	auto shape = new QWidget;
	shape->setObjectName(prefix + QStringLiteral("Shape"));
	auto shapeGrid = new QGridLayout(shape);
	shapeGrid->setContentsMargins(0, 0, 0, 0);
	shapeGrid->setHorizontalSpacing(8);
	shapeGrid->setVerticalSpacing(4);
	shapeGrid->setColumnStretch(1, 1);
	layout->addWidget(shape);

	/* The pool's fact about this definition, said beside the control that acts on it (the reuse/copy
	 * radios below): the count is the reason those two answers exist, and above the shape it read as a
	 * verdict about the track. Created here, added where it belongs. */
	auto useLine = new QLabel(EncoderUsePhrase(use.slotCount, use.cardCount));
	useLine->setObjectName(prefix + QStringLiteral("Use"));
	useLine->setWordWrap(true);

	/* The codec's own half of the panel, in a host of its own. Everything above this line belongs to the
	 * TRACK - its name, its picture, its counts, its reuse/copy answer; everything inside this host belongs
	 * to the ENCODER TYPE: the warning that names a type this build registers no plugin for, the plugin's
	 * property form, and the resize-headroom row installed into that form.
	 *
	 * WHY THE SPLIT EXISTS. Changing the encoder used to go through RestateDestinationTracks()' relayout,
	 * i.e. the table's whole rebuild, which laid the row out again from the MODEL - and which rendition the
	 * picker is holding is a view, not a model value (Option B of 2026-12-18: the video picker stages
	 * nothing). So picking QSV instead of NVENC dropped the control back onto its head entry, whose text is
	 * literally "all renditions: 1440p60 + 1080p60", and rebuilt the panel under it from the slot's own
	 * definition instead of the rendition on screen - the report of 2026-12-21: "if I change the video
	 * encoder from nvenc to qsv for example it throws me from the specific encoder setting for a rendition
	 * back to the all renditions overview, I think that is caused because you rebuild the complete ui
	 * part". The reporter was right, and the type decides exactly one widget here, so the type now rebuilds
	 * exactly one widget (AGENTS 9.12: a value edit restates in place). */
	auto viewHost = new QWidget;
	viewHost->setObjectName(prefix + QStringLiteral("ViewHost"));
	auto viewHostLayout = new QVBoxLayout(viewHost);
	viewHostLayout->setContentsMargins(0, 0, 0, 0);
	viewHostLayout->setSpacing(4);
	layout->addWidget(viewHost);

	/* The headroom row is a row OF the form, so it dies and is reborn with it. The two callers that move the
	 * picture (the shape row and the live-picture row) therefore ask a holder instead of capturing a widget:
	 * after a codec swap they must restate the NEW row, not the one that was on screen when they were wired
	 * (AGENTS 9.1 - one read, one owner, all the widgets that answer that one question). Empty until the
	 * first build has a row to restate. */
	auto restate_headroom = std::make_shared<std::function<void()>>([] {});

	/* The form's staging path, assigned at the foot of this function (its body reads the shape row's
	 * widgets, which do not exist yet here) and called by the builder below for every form the panel goes
	 * through. A no-op until it is assigned, so a form built before that point is unwired rather than
	 * wired to a dangling capture. */
	auto wire_view = std::make_shared<std::function<void(OBSPropertiesView *)>>([](OBSPropertiesView *) {});

	/* Rebuild ONLY the codec's half of the panel, in place: the form of the definition's current type, the
	 * headroom row installed into it, and the warning for a type this build cannot create. Nothing above or
	 * below this host moves, so the picker keeps the rendition it is showing, the shape row keeps its values
	 * and the keyboard keeps its focus, and the card's other sections never learn that anything happened. */
	auto build_codec_view = [this, id, prefix, viewHostLayout, restate_headroom, wire_view, defId = def->id]() {
		const EncoderPool &live_pool = destinationEdits.encoderPool();
		const EncoderDef *d = live_pool.usable() ? live_pool.find(defId) : nullptr;
		/* Replace what the host holds, never what the card holds - the same takeAt(0) +
		 * RemoveWidgetForDeletion pair the table's own rebuild uses, one level down (AGENTS 9.18's rule
		 * that a rebuild clears only the container it owns). */
		while (QLayoutItem *item = viewHostLayout->takeAt(0)) {
			if (QWidget *w = item->widget())
				RemoveWidgetForDeletion(w);
			delete item;
		}
		*restate_headroom = [] {
		};
		if (!d)
			return;
		/* A codec this build has no encoder for: the settings are stored verbatim and reach the encoder the
		 * moment it exists, so name the type and say what happens to them (the pane's rule). */
		if (QString::fromUtf8(obs_encoder_get_display_name(d->type.c_str())).isEmpty()) {
			auto why = new QLabel(
				QTStr("Basic.Settings.Output.EncoderDefs.NoProps").arg(QString::fromStdString(d->type)));
			why->setObjectName(prefix + QStringLiteral("NoProps"));
			why->setWordWrap(true);
			viewHostLayout->addWidget(why);
		}

		OBSDataAutoRelease settings = EncoderPool::settingsData(*d);
		if (!settings)
			settings = obs_data_create();
		auto view = CreateEncoderPropertyView(d->type.c_str(), settings, true);
		view->setObjectName(prefix + QStringLiteral("View"));
		/* VScrollArea disables the horizontal scrollbar, so an x264 form would push the whole page past the
		 * dialog edge; let it compress and clip (the pane's measured rule). */
		view->setMinimumWidth(0);
		viewHostLayout->addWidget(view);

		/* One resolution box for the resize headroom, picked or typed, the same row the pool editor gives
		 * this very definition - the card and the pane cannot offer two different controls for one pair of
		 * keys, and the codec's two typed boxes are gone from both (the removal is on the shared property
		 * fetch). The card's existing Changed handler stages it: the row writes into the view's own
		 * settings object and fires the view's own signal (AGENTS 9.14).
		 *
		 * The handle is what keeps the row honest: the figure it shows on its head entry is this
		 * definition's largest picture - its configured resolution, or the override's when that is bigger -
		 * so the two fields that move the picture have to move the row too. `restate_headroom` is called by
		 * the shape row and by the override row below, always **after** the stage, because the row re-reads
		 * the staged definition from the pool (the handle's contract and the 2026-12-19 report are in
		 * OBSBasicSettings.hpp; AGENTS 9.1). */
		auto headroom = std::make_shared<EncoderHeadroomRowHandle>();
		const std::string type = d->type;
		InstallEncoderHeadroomRow(
			type.c_str(), view, prefix + QStringLiteral("Headroom"),
			[this, defId] {
				return EncoderShapeResizeHeadroomFloor(destinationEdits.encoderPool().find(defId));
			},
			headroom);
		*restate_headroom = [headroom]() {
			headroom->RestateFromModel();
		};
		/* Register it with the card, so a definition edited on another surface - the encoder-definitions
		 * pane, or another card's shared form - restates this row through the card's in-place walk
		 * (RestateDestinationTracks, AGENTS 9.1/9.16). Prune the rows this pass replaced: a codec swap and
		 * the picker's view-only handler both rebuild a panel without a table rebuild, and a row whose
		 * widget is gone restates nothing anyway (AGENTS 8 rule 3). */
		if (auto table = destinationTrackTables.find(id); table != destinationTrackTables.end()) {
			PruneDeadHeadroomRows(table->second.headroomRows);
			table->second.headroomRows.push_back(headroom);
		}
		/* The form's own staging path, attached to THIS form - see the assignment at the foot of the
		 * function. */
		(*wire_view)(view);
	};

	auto note = SecondaryLabel(QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks.SettingsNote"));
	note->setObjectName(prefix + QStringLiteral("Note"));
	note->setWordWrap(true);
	layout->addWidget(note);

	const std::string built_from = def->id;

	/* Every edit of a field lands through the row's one staging path: the offer tier first (a def that other
	 * cards name is shared, so the change is asked about before it lands on their streams), then the
	 * definition's raw, then the picker's line. Cancel stages nothing and the row visibly returns to the
	 * model; a "copy" answer moves this slot, so the panel is rebuilt deferred to show the definition the
	 * slot names now. */
	auto stage_def = [this, id, slot, via_slot, built_from,
			  pick](const std::function<void(nlohmann::ordered_json &)> &edit) {
		const std::string landed = via_slot ? StageDefEditForSlot(id, slot, edit)
						    : StageDefEditForDef(built_from, edit);
		if (landed.empty()) {
			QTimer::singleShot(0, this, [this, id]() { RestateDestinationTracks(id); });
			return;
		}
		RestateRenditionPicker(pick, id);
		if (landed != built_from)
			QTimer::singleShot(0, this, [this, id]() { RestateDestinationTracks(id); });
	};

	/* The track's shape row goes into the grid created above the plugin's form: the encoder (the codec
	 * whose fields the form below shows), then the filter, the size and the rate - the same four controls
	 * the encoder-definitions pane shows, built by the shared block of OBSBasicSettings_EncoderPool.cpp.
	 * The definition is the object that carries them: the encoder-creation path applies
	 * width/height/framerate/gpu_scale_type from the def, so a number chosen here is a number the encoder
	 * gets, and t53 scores it on the wire (AGENTS 9.14). The labels wrap, because the sentence a row
	 * writes when its request is above the session is long and a horizontal clip would hide the warning
	 * it exists to speak (AGENTS 9.18: the sum of a row's minimums is what overflows). */
	auto shape_label = [](const QString &name, const QString &text) {
		auto lab = new QLabel(text);
		lab->setObjectName(name);
		lab->setWordWrap(true);
		return lab;
	};

	/* The reuse/copy answer of the row (B3): the two things a shared definition can do for this track, with
	 * the counts each one buys. Reuse is the model's default state - the slot names the definition the fetch
	 * made, and one encode pass serves every slot that names it (§9.13). Copy gives this slot a definition of
	 * its own: a second encode pass, its own settings, its own share of the card's cost. The state is read
	 * from the model - the clone carries the pool's cloned_from key - nothing is stored beside it (§9.1), and
	 * both answers go through the same slot re-pointing the fields' offer uses, so a copy made from the
	 * control and a copy made from the offer dialog cannot drift (§9.14). */
	auto match_box = new QWidget;
	match_box->setObjectName(prefix + QStringLiteral("Match"));
	auto match_h = new QHBoxLayout(match_box);
	match_h->setContentsMargins(0, 0, 0, 0);
	match_h->setSpacing(10);
	auto reuse = new QRadioButton(QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks.Match.Reuse"));
	reuse->setObjectName(prefix + QStringLiteral("MatchReuse"));
	auto copy = new QRadioButton(QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks.Match.Copy"));
	copy->setObjectName(prefix + QStringLiteral("MatchCopy"));
	match_h->addWidget(reuse);
	match_h->addWidget(copy);
	match_h->addStretch();
	layout->addWidget(match_box);
	/* A rendition row has no slot to reuse or copy: the two radios would move a reference this row does not
	 * own, and the rendition's definition is fixed to the ladder row by its origin. Built, hidden - never absent,
	 * because a widget a restatement might need has to exist (AGENTS 8 rule 3). */
	match_box->setVisible(via_slot);

	const auto muse = destinationEdits.encoderUse(def->id);
	const bool own_copy = SlotIsOwnCopy(def->id);
	/* A definition this slot alone names has nothing to share: the state is printed, not offered - a control
	 * that cannot change anything is not a choice (§9.2). */
	const bool shareable = muse.slotCount > 1 || muse.cardCount > 1;
	reuse->setChecked(!own_copy);
	copy->setChecked(own_copy);
	/* The copy is offered whenever this slot points at a definition that is not already its own - not
	 * only when that definition is shared. The gate the first version used was `shareable`, and that
	 * switched off the one control on the card that produces an encoder of one's own: the profile's
	 * alias definition is named by exactly one slot on one card, so a card that had just taken a video
	 * track offered nothing at all (the report of 2026-11-25: *"it is not possible to chose the
	 * resolution and encoder"*). A control that cannot change anything is not a choice (AGENTS 9.2),
	 * and the state that has nothing to do is the slot that already owns its copy. */
	copy->setEnabled(!own_copy);

	QString match_note;
	if (own_copy) {
		const std::string parent = def->raw.is_object() && def->raw.contains("cloned_from") &&
							   def->raw["cloned_from"].is_string()
						   ? def->raw["cloned_from"].get<std::string>()
						   : std::string();
		const EncoderDef *parent_def = parent.empty() ? nullptr : pool.find(parent);
		const QString parent_name = parent_def ? QString::fromStdString(parent_def->label.empty()
											? parent_def->type
											: parent_def->label)
						       : QString::fromStdString(parent.empty() ? def->id : parent);
		match_note = QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks.Match.OwnCopy").arg(parent_name);
	} else if (shareable) {
		match_note = QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks.Match.Shared")
				     .arg(EncoderUsePhrase(muse.slotCount, muse.cardCount));
	} else {
		match_note = QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks.Match.Sole");
	}
	auto match_line = SecondaryLabel(match_note);
	match_line->setObjectName(prefix + QStringLiteral("MatchCounts"));
	match_line->setWordWrap(true);
	/* The counts line joins the radios it describes: "in use by N slots on M cards" is the reason the
	 * reuse/copy answer exists, and above the shape block it read as a verdict about the track. */
	layout->addWidget(useLine);
	layout->addWidget(match_line);
	/* The counts line explains the radios above it, so it goes wherever they do. */
	match_line->setVisible(via_slot);

	/* Connected after the initial state is set: setting a radio during the build is not an edit (the picker's
	 * rule). Each answer moves this one slot's reference, and the row is rebuilt deferred because the fields
	 * of the panel then belong to a different definition. */
	connect(reuse, &QRadioButton::toggled, this, [this, id, slot, own_copy](bool on) {
		if (!on || !own_copy)
			return;
		EncoderPool &pl = destinationEdits.encoderPool();
		if (!pl.usable())
			return;
		const EncoderRefs r = destinationEdits.encoderRefs(id);
		if (!r.present || slot >= r.video.size())
			return;
		const std::string cloneId = r.video[slot];
		const EncoderDef *clone = pl.find(cloneId);
		const std::string parent = clone && clone->raw.is_object() && clone->raw.contains("cloned_from") &&
							   clone->raw["cloned_from"].is_string()
						   ? clone->raw["cloned_from"].get<std::string>()
						   : std::string();
		if (parent.empty() || !pl.find(parent))
			return;
		EncoderRefs next = destinationEdits.encoderRefs(id);
		next.video[slot] = parent;
		destinationEdits.setEncoderVideoRefs(id, next.video);
		/* The copy is the pool's to drop now that nothing names it: a definition a reference names is
		 * never removed silently, and this one has just lost its last reference. */
		if (destinationEdits.encoderUse(cloneId).slotCount == 0)
			pl.removeDef(cloneId);
		TouchDestinations();
		QTimer::singleShot(0, this, [this, id]() { RestateDestinationTracks(id); });
	});
	connect(copy, &QRadioButton::toggled, this, [this, id, slot, own_copy](bool on) {
		if (!on || own_copy)
			return;
		if (CloneDefForSlot(id, slot).empty())
			return;
		QTimer::singleShot(0, this, [this, id]() { RestateDestinationTracks(id); });
	});

	/* The session's own canvas and rate - the numbers the engine applies when a definition names no shape
	 * (the encoder is created at the canvas), so they are the reference for a request the session cannot
	 * honour. Read from libobs and not from the Video page's widgets, which hold staged edits that are not
	 * the live session. Kept as int: an int/unsigned comparison is the gcc-only error that kills the Linux
	 * leg (AGENTS 3a). */
	obs_video_info ovi;
	const bool haveSession = obs_get_video_info(&ovi);
	const int canvasW = haveSession ? int(ovi.base_width) : 0;
	const int canvasH = haveSession ? int(ovi.base_height) : 0;
	const int sessionFpsNum = haveSession ? int(ovi.fps_num) : 0;
	const int sessionFpsDen = (haveSession && ovi.fps_den) ? int(ovi.fps_den) : 1;

	/* The four controls, built by the shared shape block of OBSBasicSettings_EncoderPool.cpp: the encoder,
	 * the filter, the size and the rate. The same widgets, the same lists, the same marked entries for a
	 * size or a rate no list contains, the same tooltips, the same sentence under the row and the same
	 * keys staged into encoders.json as the encoder-definitions pane, because both surfaces edit one
	 * definition (AGENTS 9.14): the card used to spell the size and the rate as spin boxes while the pane
	 * spelled them as the advanced output's Rescale Output dropdowns, and the report of 2026-11-25 read
	 * "Having a complete different formatting for the exact same options is confusing." What differs here
	 * is the width budget - a card column is narrower than the pane (9.18) - and the moment an edit
	 * lands: this row stages on the field's own signal, the pane stages on its Apply button (9.12). */
	const EncoderShapeRequest storedShape = EncoderShapeRequest::fromDef(*def);
	/* The codec word the sentence under the shape row names. Shared, because a codec change moves it and the
	 * sentence has to move with it: the note describes the encode, and the encode is the type the definition
	 * carries now (AGENTS 9.14 - a field that changed must reach every widget that quotes it, and AGENTS 9.1's
	 * one read). The combo's own list was filled from the type at build time and needs no restatement: the
	 * person moved that control themselves. */
	auto storedCodec = std::make_shared<QString>(QString::fromStdString(def->type));

	auto codec_combo = new QComboBox;
	codec_combo->setObjectName(prefix + QStringLiteral("Codec"));
	{
		/* The endpoint's own supported-codec list, as an annotation only: a codec the service does not
		 * name stays pickable (D3b), and a destination with no service list passes an empty list, which
		 * marks nothing. */
		QStringList serviceCodecs;
		OBSService service = destinationEdits.createService(id);
		if (service) {
			const char **supported = obs_service_get_supported_video_codecs(service.Get());
			if (supported) {
				for (size_t i = 0; supported[i]; i++)
					serviceCodecs << QString::fromUtf8(supported[i]);
			}
		}
		EncoderShapeCodecEntries(codec_combo, true, *storedCodec, serviceCodecs);
	}

	auto scale_combo = new QComboBox;
	scale_combo->setObjectName(prefix + QStringLiteral("Scale"));
	EncoderShapeScaleEntries(scale_combo, QString::fromStdString(def->gpuScaleType));

	auto res_combo = new QComboBox;
	res_combo->setObjectName(prefix + QStringLiteral("Res"));
	EncoderShapeResolutionEntries(res_combo, canvasW, canvasH, storedShape);

	auto fps_combo = new QComboBox;
	fps_combo->setObjectName(prefix + QStringLiteral("Fps"));
	EncoderShapeFrameRateEntries(fps_combo, sessionFpsNum, sessionFpsDen, storedShape);

	/* The filter, the size and the rate share one row, and the row is designer-sized from the FLOORS: EncoderShapeBoxWidths
	 * sets each box's minimum contents length - 28, 10 and 10 - and the policies and stretch below decide how the
	 * row spends what is left of the column. The split is the user's read of the row, not a rule: the filter at 28
	 * because its labels are sentences ("Bicubic with interpolation (5 texture reads)"), and the size and the rate
	 * at 10 each, which is what "1920x1080" needs to stay readable while typed (that box is editable) and what a
	 * 60000/1001-style rate wants beside it.
	 *
	 * 48 chars is what the row needs at minimum; below that it overflows rather than scrolling, and the symptom is
	 * the rows under this one painting over it - the cue to take chars off these numbers, not to add a scroll area
	 * inside the card (§9.18). */
	EncoderShapeBoxWidths(scale_combo, res_combo, fps_combo, 28, 10, 10);

	/* The filter, the size and the rate in one row, in the order the advanced output's Rescale Output row
	 * puts them and under that row's own label - the row the pane shows, so the two surfaces read as one
	 * control the user already knows. */
	auto res_box = new QWidget;
	res_box->setObjectName(prefix + QStringLiteral("ResBox"));
	auto res_h = new QHBoxLayout(res_box);
	res_h->setContentsMargins(0, 0, 0, 0);
	res_h->setSpacing(6);
	/* All three boxes share the row's slack equally. Two properties decide this, and the last four rounds
	 * stumbled by changing only one of them: the STRETCH on each addWidget distributes the row's leftover space,
	 * and the horizontal SIZE POLICY decides whether a box may take it at all - Fixed (what sat here until now)
	 * pins a combo to its minimum, which is what made the row leave dead space at the end once the widths
	 * themselves read right. Expanding + an equal stretch is the canonical "share what is left" shape, and the
	 * char counts above stay as the floors each box shrinks to when the column runs short (§9.18). Only this row
	 * is affected - the definitions pane's row keeps the shared helper's own policies. */
	res_h->addWidget(scale_combo, 1);
	res_h->addWidget(res_combo, 1);
	res_h->addWidget(fps_combo, 1);
	scale_combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	res_combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	fps_combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

	auto shapeNote = new QLabel;
	shapeNote->setObjectName(prefix + QStringLiteral("ShapeNote"));
	shapeNote->setWordWrap(true);

	/* One read, one sentence, one pair of tooltips: the row states what the encoder will be made at, and
	 * each box says in its own tooltip what it cannot do (AGENTS 9.14: a request that cannot be honoured is
	 * spoken, never a silent clamp). The card passes no codec-change line - the codec combo rebuilds the
	 * row - and no card-count or recorder line, which are the pane's sentences of its own. */
	auto read_shape = [scale_combo, res_combo, fps_combo, storedShape, sessionFpsNum, sessionFpsDen]() {
		return EncoderShapeRead(scale_combo, res_combo, fps_combo, sessionFpsNum, sessionFpsDen, storedShape);
	};
	/* The override row is built below this lambda and read by it, so the two share one struct through a
	 * handle: the sentence under the row has to describe the encode, and the encode is the plain request
	 * with an armed override folded in (EncoderShapeEffectiveRequest, and behind it the per-field rules of
	 * EncoderDef::liveShapeClaim that the ladder itself applies to the rendition). A note that read only the
	 * three boxes above would print the guard while the stream carried the override - the same
	 * self-contradiction AGENTS 9.20 refuses on the muxer's two colour layers. */
	const EncoderShapeRequest storedLive = EncoderShapeRequest::fromLiveDef(*def);
	auto liveRow = std::make_shared<EncoderShapeLiveRow>();
	auto restate_shape = [read_shape, shapeNote, scale_combo, res_combo, fps_combo, storedCodec, storedShape,
			      canvasW, canvasH, sessionFpsNum, sessionFpsDen, liveRow, storedLive]() {
		const EncoderShapeRequest shape = read_shape();
		/* The box and the sentence under it are ONE state, and this lambda is the only writer of both -
		 * the pane's restateShape opens the same way for exactly this reason (AGENTS 9.19: one private
		 * writer applies a state's whole visible set). What shipped here wrote the sentence and left the
		 * filter box alone, so a card whose row names the session's own canvas read "Bicubic (Sharpened
		 * scaling, 16 samples)" under "the downscale filter scales nothing" - the user's report of
		 * 2026-12-22, and the reason the round that unified the rule across the surfaces is not done
		 * until it reaches the third writer: a card builds its shape row here, not in the pane, and the
		 * two only share the list builders and the sentence (9.14: one mechanism per computation, every
		 * widget that states its answer).
		 *
		 * The row's own picture decides its own box: with the tick below armed the encoder scales to the
		 * override and that row answers for it, through the writer in EncoderShapeBuildLiveRow, while
		 * these three boxes stay the ladder row's match guard (AGENTS 9.13). The definition's stored
		 * scaler is passed as the hidden data so a shut box writes no gpu_scale_type the definition did
		 * not name - that would move the rendition's identity and spend a second encode (9.16). */
		EncoderShapeApplyScaleAvailability(scale_combo, canvasW, canvasH, shape,
						   QString::fromStdString(storedShape.scaleType));
		/* The encode this row describes is a stream encoder, which is the noun the sentence uses. The
		 * numbers themselves come from the definition or from the session: nothing reads the retired
		 * [AdvOut] rescale family any more (EncoderShapeSource, EncoderPool.hpp). */
		const bool liveOn = liveRow->tick && liveRow->tick->isChecked();
		const EncoderShapeRequest effective = EncoderShapeEffectiveRequest(shape, liveRow->scale, liveRow->res,
										   liveRow->fps, sessionFpsNum,
										   sessionFpsDen, storedLive, liveOn);
		struct obs_video_info ovi = {0};
		obs_get_video_info(&ovi); /* false with no mix: the fields stay 0 and the words fall back */
		const EncoderShapeResolved consumer = resolveEncoderShape(effective, ovi);
		shapeNote->setText(EncoderShapeNoteLines(effective, *storedCodec, QString(), true, false, canvasW,
							 canvasH, sessionFpsNum, sessionFpsDen, 0, false, consumer,
							 EncoderShapeFamily::Streaming)
					   .join(QStringLiteral(" ")));
		EncoderShapeLimitTooltips(res_combo, fps_combo, shape, canvasW, canvasH, sessionFpsNum, sessionFpsDen);
	};
	/* The row's one staging path: the shape's keys, written the one way the pane writes them, so the file
	 * shape one surface produces is the shape the other reads. A field that names nothing - the session's
	 * size, the session's rate, the profile's filter - writes no key, which is what keeps that meaning,
	 * and t53 scores the numbers on the wire. */
	auto push_shape = [stage_def, read_shape, restate_shape, restate_headroom]() {
		const EncoderShapeRequest shape = read_shape();
		restate_shape();
		stage_def([&shape](nlohmann::ordered_json &raw) {
			EncoderShapeWriteKeys(raw, shape, QString(), std::string());
		});
		/* After the stage, never before: the buffers row reads its number out of the **staged** definition
		 * (EncoderShapeResizeHeadroomFloor over destinationEdits.encoderPool()), so restated on the way in
		 * it would describe the size this field has just left - the half of the 2026-12-19 report the
		 * sentence above did not have, because restate_shape reads the widgets (AGENTS 9.1). */
		(*restate_headroom)();
	};

	connect(scale_combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, push_shape);
	connect(res_combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, push_shape);
	/* Typed text has no entry behind it, so no index moves: the line edit's own signal is the channel a
	 * typed size arrives on, and the sentence under the row has to follow it. */
	connect(res_combo, &QComboBox::editTextChanged, this, [push_shape](const QString &) { push_shape(); });
	connect(fps_combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, push_shape);

	/* The codec is the decision every field in the plugin's form below depends on, and it is the card's
	 * picker because the form has no codec field - the type is what selected this form. */
	connect(codec_combo, &QComboBox::currentIndexChanged, this,
		[this, id, stage_def, codec_combo, build_codec_view, restate_shape, storedCodec](int) {
			const QString type = codec_combo->currentData().toString();
			if (type.isEmpty())
				return;
			stage_def([this, &type](nlohmann::ordered_json &raw) {
				const std::string oldType = raw.contains("type") && raw["type"].is_string()
								    ? raw["type"].get<std::string>()
								    : std::string();
				raw["type"] = type.toStdString();
				/* The old settings belong to the previous codec (the pane's rule): an empty object
			 * tells the encoder to use its own defaults. */
				raw["settings"] = nlohmann::ordered_json::object();
				/* The track's name carries the codec word the card put there, so it moves with the
			 * codec: the row kept reading "x264 (youtube)" after the encoder became NVENC (the
			 * report of 2026-11-25). A name a person typed is left alone. */
				EncoderShapeSyncCodecLabel(raw, oldType, type.toStdString(),
							   destinationEdits.encoderPool());
			});
			/* Only the plugin's form belongs to the new codec, so only the form is rebuilt - deferred, because
		 * this runs inside the combo's own signal and the form being replaced can hold a widget that is
		 * mid-emit (the file's emit rule), and a combo is a pick, not a field under the cursor.
		 *
		 * The table rebuild that used to stand here is what threw the person out of the rendition they were
		 * editing: it laid the row out again from the model, and which rendition the picker holds is a VIEW
		 * (Option B stages nothing), so the control returned to its head entry - "all renditions: ..." - and
		 * the panel under it followed the slot's own definition instead of the rendition on screen (the report of
		 * 2026-12-21). Everything that genuinely follows a codec is restated in place instead: the sentence
		 * under the shape row names the encode, the picker's line quotes the codec, the headroom row reads
		 * the definition, and the card's cost line counts the encoder - none of which changes what the rows
		 * ARE, so relayout stays false (AGENTS 9.12). */
			QTimer::singleShot(0, this, [this, id, build_codec_view, restate_shape, storedCodec, type] {
				*storedCodec = type;
				build_codec_view();
				restate_shape();
				RestateDestinationTracks(id, true, false);
			});
		});

	/* The grid: the encoder in the first row, the rescale row under it, the sentence under that. */
	shapeGrid->addWidget(shape_label(prefix + QStringLiteral("CodecLabel"),
					 QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks.Shape.Encoder")),
			     0, 0);
	shapeGrid->addWidget(codec_combo, 0, 1);
	shapeGrid->addWidget(
		shape_label(prefix + QStringLiteral("RescaleLabel"), QTStr("Basic.Settings.Output.Adv.Rescale")), 1, 0);
	shapeGrid->addWidget(res_box, 1, 1);
	shapeGrid->addWidget(shapeNote, 2, 0, 1, 2);
	restate_shape();

	/* The live picture override: the complete rescale row above, a second time, shown only when this tick is
	 * on (the design call of 2026-12-07 - the override belongs beside the picture it replaces, on the track row
	 * of the card that names the definition, not in a column of the definitions pane).
	 *
	 * WHY THE SAME THREE BUILTERS, NOT A COPY OF THE LINES. This is the row above duplicated, and a duplicate that
	 * drifts is two rules pretending to be one: the lists, the marked entries for a size or rate no list holds,
	 * the editable-size box, the widths, the policies and the per-box limit tooltips all come from the same
	 * functions, so what the user learns about one row is true of the other (AGENTS 9.14: one mechanism per
	 * computation) and the two rows stay pixel-aligned in the same column (9.18).
	 *
	 * WHY A SECOND KEY FAMILY. The three keys above are the ladder row's match guard - a definition whose size
	 * moved out from under the row it was staged from matches nothing and silently stops overriding - so the
	 * override writes live_shape_* instead and leaves the row's own picture in place (EncoderDef::liveShapeOverride).
	 *
	 * WHY PER DEFINITION, AND WHAT THAT COSTS. Every field of this row stages through stage_def, which means the
	 * override lands on the definition and reaches every card that names it; a definition other cards name goes
	 * through the row's existing reuse/copy offer, which is where "change it for all" and "give this destination
	 * its own copy" are already asked (9.13, 9.16). Nothing is invented here.
	 *
	 * WHAT IT DRIVES NOW: the claim reaches the encoders through the one rule
	 * (EncoderPool::LiveShapeArmedForDef), so a definition that ticks this row and fills it is the picture a
	 * new session starts on, and the Normal / Res override pair of the main controls moves a running
	 * connection between the two halves without a restart - which half a connection was BUILT with is named
	 * in its create line (AGENTS 9.11), and both directions are measured by t90.
	 */
	/* Built by the shared block, not by lines spelled here: this row *is* the rescale row above it, and the
	 * encoder-definitions pane builds the same row for the same definition, so the two doors of one
	 * definition stay one control (AGENTS 9.14). What stays here is only what belongs to a card: the object
	 * name prefix, the widths a card column can spend, and the staging closure - which stages the live
	 * family through the card's own `stage_def` and then restates the sentence above, so the note follows
	 * the tick (the build is not a transition - 9.19). */
	EncoderShapeLiveRow live_widgets = EncoderShapeBuildLiveRow(
		prefix, storedLive, def->liveShapeOverride, canvasW, canvasH, sessionFpsNum, sessionFpsDen, this, 28,
		10, 10, [stage_def, restate_shape, restate_headroom](const EncoderShapeRequest &live, bool armed) {
			stage_def([live, armed](nlohmann::ordered_json &raw) {
				EncoderShapeWriteLiveKeys(raw, live, armed);
			});
			restate_shape();
			/* The buffers row's whole purpose is the bigger of the two pictures this row can switch the
			 * encoder to, so ticking the override or moving its size is exactly the event that has to
			 * re-derive it - the report of 2026-12-19, and the reason the call sits after the stage
			 * (AGENTS 9.1). */
			(*restate_headroom)();
		});
	*liveRow = live_widgets;

	shapeGrid->addWidget(live_widgets.tick, 3, 0, 1, 2);
	shapeGrid->addWidget(live_widgets.box, 4, 1);

	/* The sentence under the plain row was written before this row existed; with a stored override it has
	 * to name the override's picture, not the guard's. Construction is not a transition (AGENTS 9.19). */
	restate_shape();

	/* A freshly built OBSPropertiesView can emit Changed on its own first layout pass - a dependent
	 * list's trigger binding fires through WidgetInfo::ControlChanged - and construction is not a
	 * transition (AGENTS 9.19): the pool pane's settle flag, copied so this panel stages nothing, marks
	 * no page dirty, and restates nothing for the values it merely started on. The pane carries the
	 * same flag beside the same reason (OBSBasicSettings_EncoderPool.cpp, the 2026-11-24 loop).
	 *
	 * This is the form's staging path, written once and re-attached for every form the panel goes through:
	 * a codec change builds a new one (build_codec_view above), and a connection made for the first form
	 * would stage the edits of a widget nobody can see any more. The form arrives as the argument, so the
	 * body below it did not change for that. */
	*wire_view = [this, id, slot, via_slot, built_from](OBSPropertiesView *view) {
		auto settling = std::make_shared<bool>(true);
		QTimer::singleShot(0, view, [settling] { *settling = false; });
		connect(view, &OBSPropertiesView::Changed, this,
			[this, id, slot, via_slot, built_from, view, settling] {
				if (*settling)
					return;
				EncoderPool &live = destinationEdits.encoderPool();
				if (!live.usable())
					return;
				/* The definition this slot names **now**: the panel was built from one def, and a fan-out answer
		 * can have moved the slot onto a copy since - the edit belongs to the def the slot points at, not
		 * to the one that was on screen when the view was made. A rendition row has no slot to follow:
		 * the rendition's definition is the one the row was built from, and nothing re-points it
		 * (kRenditionSlot). */
				std::string landed = built_from;
				if (via_slot) {
					const EncoderRefs refs = destinationEdits.encoderRefs(id);
					if (!refs.present || slot >= refs.video.size())
						return;
					landed = refs.video[slot];
				}
				const EncoderDef *current = live.find(landed);
				if (!current)
					return;

				const char *jsonStr = obs_data_get_json(view->GetSettings());
				std::string jsonCopy = jsonStr ? jsonStr : "{}";
				/* Borrowed: the text belongs to the obs_data (see the def pane's Apply for the whole contract) -
		 * copy it out, release nothing. */

				nlohmann::ordered_json edited;
				try {
					auto parsed = nlohmann::ordered_json::parse(jsonCopy);
					if (parsed.is_object())
						edited = std::move(parsed);
				} catch (const nlohmann::json::exception &) {
					return;
				}

				/* The raw document is the pool's verbatim contract: the settings change, every provider key no
		 * OBS code reads stays (AGENTS 9.4). */
				auto raw = current->raw.is_object() ? current->raw : nlohmann::ordered_json::object();
				if (!edited.empty())
					raw["settings"] = std::move(edited);
				else
					raw.erase("settings");
				live.replaceDefRaw(landed, std::move(raw));
				TouchDestinations();

				/* A plugin field is a **value** edit of the definition this row names: the slot still names
		 * that definition, the counts did not move, the shape controls did not move - so the row is
		 * not re-laid-out, it is restated. The picker lines that quote the def (their text embeds the
		 * rate control's number) and the card's cost and header line follow the typed value in place
		 * (AGENTS 9.12, and the pool pane's RestateEncoderDefPane of 2026-11-24: "the row's text is
		 * set, never its widgets"). The full rebuild that used to stand on this line emptied the
		 * table's layout with takeAt(0)+RemoveWidgetForDeletion, and the layout holds this very
		 * panel: one number typed, the widget under the cursor destroyed, the keyboard gone, the
		 * next digit needed another click (the report of 2026-12-16 - "typing into the bitrate field
		 * resets every keystroke the UI ... you have to click into the field again" - and the reason
		 * the panel's own comment promises nothing rebuilds from the view's Changed signal; t95
		 * gates the field's IDENTITY, because a rebuilt row prints the same staged value from a new
		 * widget and a hidden ghost of the old one, AGENTS 8 rule 3).
		 *
		 * The one case here that IS structural: the slot has been re-pointed under this panel (the
		 * fan-out's copy answer moved it while the fields were up), so the fields on screen belong
		 * to a definition the slot no longer names and the row must be built from the one it names
		 * now. That rebuild stays deferred - deleting the widget that is emitting this very signal
		 * would be deleting it mid-emit (the def branch's rule, and AGENTS 8 rule 3). */
				if (landed != built_from)
					QTimer::singleShot(0, this, [this, id] { RestateDestinationTracks(id); });
				else
					RestateDestinationTracks(id, true, false);
			});
	};

	/* Fill the codec's host - the form, its headroom row, the warning for a type this build has no plugin
	 * for - now that the form's staging path exists to be wired into it. */
	build_codec_view();
}

/* Re-state one card's ladder line. The note is the ladder line (see its creation): a fetch that lands while
 * the dialog is open has to reach the label the user is looking at, not rebuild the page - a rebuild under a
 * fetch would take the widgets the completion is about to write into. */
void OBSBasicSettings::RefreshDestinationLadderNote(const std::string &id)
{
	const auto note = destinationLadderNotes.find(id);
	if (note == destinationLadderNotes.end() || !note->second)
		return;

	QString header, row, details;
	long long costVideo = 0, costAudio = 0;
	DestinationLadderState(id, header, row, details, costVideo, costAudio);

	/* B2: the fetch's second answer. The rows are not only previewed any more - they are staged as defs the
	 * track rows can name, so the card says what that did: how many rows, how many defs it added, how many
	 * named one that already existed. The log carries the same numbers, so the card and a session agree on
	 * one count. */
	const auto staged = destinationLadderRenditions.find(id);
	if (staged != destinationLadderRenditions.end() && !staged->second.empty()) {
		int created = 0, shared = 0, nearMatch = 0;
		for (const LadderRendition &rendition : staged->second) {
			if (rendition.created)
				created++;
			else if (rendition.shared)
				shared++;
			if (!rendition.diff.empty())
				nearMatch++;
		}
		row += "\n" + QTStr("Basic.Settings.Stream.Destinations.Ladder.Staged")
				      .arg(int(staged->second.size()))
				      .arg(created)
				      .arg(shared);
		if (nearMatch)
			row += "\n" + QTStr("Basic.Settings.Stream.Destinations.Ladder.StagedNear").arg(nearMatch);
	}
	note->second->setText(row);
	note->second->setToolTip(details);
}

/* Re-state the parts of a card that are a function of one value: the address this destination would ask for
 * its ladder.
 *
 * Four widgets answer that question - the Fetch button (can it be pressed, and where does the press go), the
 * address field (its greyed placeholder is the address the service ships), the ladder note and the box of
 * session parameters (they mean something only when there is a ladder) - and the answer changes under the
 * user's fingers: the endpoint choice, the provider picked out of it, the server line, the key line, the
 * address line. Computing the state at card build is therefore computing the state of the endpoint that
 * happened to be there when the page opened, which is what the user found: switching a destination to "a
 * provider OBS knows" left its Fetch greyed out under "This destination carries no provider address to ask."
 * - the sentence for a destination with no provider, shown on a card that had just acquired one - and the
 * ladder's rows stayed hidden.
 *
 * One read, the staged one, and the same one the click performs (FetchDestinationLadder), so the button
 * cannot promise an endpoint the press does not dial (AGENTS 9.1). The page stages into its own
 * `destinationEdits` - a separate object from `main->Destinations()`, which holds the endpoint as saved - and
 * a card describes the stream as the dialog has it, not as the profile has it. Measured on the first build of
 * this fix: reading the live model left the button disabled under the provider the user had just picked,
 * while the greyed placeholder (read from the staged service) had already moved - the two halves of one state
 * answering two different questions. Apply is what writes the files, and a session then reads the saved one.
 *
 * Nothing is rebuilt: the page is being edited, and a rebuild destroys the very fields whose edits this
 * restates (the rule the endpoint editor states for itself). Visibility is the state that changes. */
/* A line that shows because it has something to say - the address row's refusal, the fetch's status. The
 * Go-Live tick gates the group these belong to; inside the group, the line's own text gates it, so a tick
 * that reveals an empty answer leaves no blank row on the card. */
static void gateGoLiveMessage(const QPointer<QWidget> &row, bool shown)
{
	if (!row)
		return;
	QLabel *label = qobject_cast<QLabel *>(row.data());
	row->setVisible(shown && label && !label->text().isEmpty());
}

/* The provider-shaped JSON that is this card's ladder, and the file it came from. One function writes both
 * halves of what the person sees - the row's visibility and its verdict line - from the staged model alone,
 * because the states the card has to get right ("does this connection run a ladder of its own", "which file
 * is it") move under the fingers: the endpoint choice, a picked provider, the import, the Remove button, and
 * a Cancel that never reaches Apply. Read from destinationEdits, never from the profile - a card describes the
 * stream as the dialog has it (AGENTS 9.1). */
void OBSBasicSettings::RestateDestinationLadderImport(const std::string &id)
{
	const auto widgets = destinationLadderWidgets.find(id);
	if (widgets == destinationLadderWidgets.end())
		return;

	/* A provider card hides the row: there the provider authors the ladder, and a stored document beside a
	 * live GetClientConfiguration request is the state that outranked the provider in the 2026-11-22
	 * session. Built and restated, never conditionally constructed (AGENTS 9.2). */
	const bool custom = destinationEdits.isCustomEndpoint(id);
	if (widgets->second.import_row)
		widgets->second.import_row->setVisible(custom);

	const auto state = destinationEdits.multitrackLadderDocumentState(id);
	const std::string source = destinationEdits.multitrackLadderDocumentSource(id);
	const size_t renditions = destinationEdits.ladderDocumentRenditionCount(id);

	/* Nothing to take away until something is in hand - the field's text is not, because a typed path is a
	 * request, not a state, until the file behind it has been read and accepted. */
	if (widgets->second.import_clear)
		widgets->second.import_clear->setEnabled(state != StreamingDestinations::LadderDocumentState::None);

	if (!custom || !widgets->second.import_state)
		return;

	QLabel *line = widgets->second.import_state.data();
	if (state == StreamingDestinations::LadderDocumentState::Usable) {
		const std::string document = destinationEdits.configString(id, "MultitrackVideoConfigOverride", "");
		line->setText(QTStr("Basic.Settings.Stream.Destinations.Tracks.LadderImport.Usable")
				      .arg(QString::fromStdString(source))
				      .arg(document.size())
				      .arg(static_cast<qulonglong>(renditions)));
	} else if (!source.empty()) {
		/* A file named with no ladder behind it: the half-written state the retired box left profiles
		 * in (AGENTS 9.11), stated rather than shown as though the card held a ladder. */
		line->setText(QTStr("Basic.Settings.Stream.Destinations.Tracks.LadderImport.NotALadder")
				      .arg(QString::fromStdString(source)));
	} else {
		line->setText(QString());
	}
	/* A line that shows because it has something to say - the rule the address row's refusal already
	 * follows, so a card with no import carries no empty row of its own. */
	gateGoLiveMessage(widgets->second.import_state, true);
}

/* One refusal, said twice: on the row for the person standing at it, and in the log for the session that is
 * read afterwards (AGENTS 9.14: a request that cannot be honoured is spoken; AGENTS 9.11: a session must be
 * readable from its log). Nothing is written by any of them, so a Cancel after a refusal leaves the profile
 * exactly as it was - which is what makes the refused import safe to leave on screen. */
static void refuseLadderImport(const std::string &id, const QPointer<QLabel> &line, const QString &path,
			       const char *phrase, const char *why)
{
	blog(LOG_WARNING, "streaming destination '%s': the ladder file '%s' %s, so no ladder was imported", id.c_str(),
	     qPrintable(path), why);
	if (line) {
		line->setText(QTStr(phrase).arg(path));
		line->setVisible(true);
	}
}

bool OBSBasicSettings::ImportDestinationLadder(const std::string &id, const QString &path)
{
	/* find(), never operator[]: the subscript would fabricate a widgets entry for an id this page does not
	 * have, and every restatement loop would then walk a card that does not exist (AGENTS 8 rule 3). */
	QPointer<QLabel> line;
	if (const auto widgets = destinationLadderWidgets.find(id); widgets != destinationLadderWidgets.end())
		line = widgets->second.import_state;

	const QString wanted = path.trimmed();
	if (wanted.isEmpty())
		return false;

	QFile file(wanted);
	if (!file.open(QIODevice::ReadOnly)) {
		refuseLadderImport(id, line, wanted,
				   "Basic.Settings.Stream.Destinations.Tracks.LadderImport.Unreadable",
				   "could not be read");
		return false;
	}
	const QByteArray bytes = file.readAll();
	const std::string document = QString::fromUtf8(bytes).toUtf8().toStdString();

	/* The same verdict the prepare will act on: the parser behind hasMultitrackLadder() and
	 * create_video_encoders(), not a second rule of the card's own (AGENTS 9.14: one mechanism per
	 * computation, or the control accepts what the session later refuses). Two refusals, both named,
	 * because "that is not JSON" and "that JSON is not a ladder" are different things to go and fix - and
	 * a silent no-op would leave the person staring at a card that says nothing. */
	switch (StreamingDestinations::ladderDocumentStateOf(document)) {
	case StreamingDestinations::LadderDocumentState::None:
		refuseLadderImport(id, line, wanted, "Basic.Settings.Stream.Destinations.Tracks.LadderImport.NotJson",
				   "is not a JSON object");
		return false;
	case StreamingDestinations::LadderDocumentState::NotALadder:
		refuseLadderImport(id, line, wanted,
				   "Basic.Settings.Stream.Destinations.Tracks.LadderImport.NotALadder",
				   "carries no encoder configurations, so it is not a ladder and arms nothing");
		return false;
	case StreamingDestinations::LadderDocumentState::Usable:
		break;
	}

	const size_t renditions = StreamingDestinations::ladderDocumentRenditionCountOf(document);

	/* A document that is a ladder is a ladder this connection uploads - and the key that arms the session
	 * for it is the card's own Go-Live tick: hasMultitrackLadder() is the tick AND a source. An import that
	 * left the tick at its endpoint default - off, for a hand-typed server with nothing to ask - would put
	 * the document on the card and the profile's one encode on the wire, which is the AGENTS 9.14 lie this
	 * control exists to close. The tick is written because handing OBS a ladder *is* the decision to run a
	 * multitrack session; the person can still take it back with the tick itself. */
	destinationEdits.setConfigBool(id, "EnableMultitrackVideo", true);
	destinationEdits.setMultitrackLadderDocument(id, document, wanted.toStdString());

	/* One sentence, both numbers: the bytes stored and the renditions the card counts, which is the number
	 * a prepare attaches one video encoder to each of (AGENTS 9.11: the session must be readable from its
	 * log). The path is not a secret, and the document holds none - the publish key is the answer to a
	 * request an imported ladder makes no request for. */
	blog(LOG_INFO,
	     "streaming destination '%s': imported a provider ladder from '%s' (%lld bytes, %zu video "
	     "rendition(s), no provider request)",
	     id.c_str(), qPrintable(wanted), static_cast<long long>(bytes.size()), renditions);

	/* Restate everything the ladder is a function of, in place: the rows and their authoring buttons (the
	 * route moves - the renditions are the video now, so Add Video Track steps aside, AGENTS 9.13), the
	 * ladder note and the cost line, the provider controls, and this row's own verdict. **No provider ask
	 * is armed**: an import is not a change the provider should hear about, and a card with a file and no
	 * address has no one to call (AGENTS 9.14). Nothing here rebuilds the page - the card runs its own
	 * closures, which is what a staged edit does (AGENTS 9.12). */
	RestateDestinationTracks(id);
	RefreshDestinationLadderState(id, true, false);
	RefreshDestinationLadderNote(id);
	RestateDestinationLadderImport(id);
	return true;
}

void OBSBasicSettings::ClearDestinationLadderImport(const std::string &id)
{
	const auto state = destinationEdits.multitrackLadderDocumentState(id);
	const std::string source = destinationEdits.multitrackLadderDocumentSource(id);
	if (state == StreamingDestinations::LadderDocumentState::None && source.empty())
		return;

	destinationEdits.clearMultitrackLadderDocument(id);

	/* The Go-Live tick stays where the person put it: it is their switch, and a Remove that quietly
	 * retired it would be AGENTS 9.11's deletion of a user feature. The card already states, in its own
	 * words, that there is no provider to ask - and with no source left, hasMultitrackLadder() is false,
	 * so the connection runs the tracks on its rows whatever the tick says. */
	blog(LOG_INFO,
	     "streaming destination '%s': the imported ladder from '%s' was removed, so this card uploads the "
	     "tracks on its own rows again",
	     id.c_str(), source.empty() ? "(unnamed)" : source.c_str());

	RestateDestinationTracks(id);
	RefreshDestinationLadderState(id, true, false);
	RefreshDestinationLadderNote(id);
	RestateDestinationLadderImport(id);
}

void OBSBasicSettings::RefreshDestinationLadderState(const std::string &id, bool fromEdit, bool armFetch)
{
	const auto widgets = destinationLadderWidgets.find(id);
	if (widgets == destinationLadderWidgets.end())
		return;

	const QString address = QString::fromStdString(destinationEdits.multitrackLadderAddress(id));

	/* The ladder-import row reads the same endpoint this line resolves, so it is restated here: the row's
	 * whole rule is "is this the person's own server or a provider OBS ships", and that is exactly what the
	 * endpoint choice, the provider pick and the server field change (AGENTS 9.1: one derived state, one
	 * owner, restated on every change of the values it derives from - never remembered from the moment the
	 * page opened). Idempotent, so the card build that also calls it costs nothing. */
	RestateDestinationLadderImport(id);

	/* The address the service ships, read from the service the model resolves (a staged endpoint included).
	 * It is what an unticked box falls back to, what the field's greyed placeholder shows, and what the
	 * box's tooltip has to name: the box is where the user decides which of the two addresses the stream
	 * uses, so the sentence about the fallback belongs on it. */
	QString shipped;
	OBSService service = destinationEdits.createService(id);
	if (service) {
		OBSDataAutoRelease settings = obs_service_get_settings(service.Get());
		shipped = QString::fromUtf8(obs_data_get_string(settings, "multitrack_video_configuration_url"));
	}

	if (widgets->second.fetch) {
		/* Enabled where there is an address to dial and no request is on the wire: while the card is
		 * asking - by a press or on its own - a second press would race the answer the card is about
		 * to show, and a control that is live during the thing it triggers reads as a no-op. */
		widgets->second.fetch->setEnabled(!address.isEmpty() && destinationLadderFetchInFlight.count(id) == 0);
		widgets->second.fetch->setToolTip(
			address.isEmpty() ? QTStr("Basic.Settings.Stream.Destinations.Fetch.NoAddress")
					  : QTStr("Basic.Settings.Stream.Destinations.Fetch.Provider").arg(address));
	}

	if (widgets->second.address) {
		/* The greyed text is the address the service ships, which is what an empty field means:
		 * "ask there". A destination whose service ships none is told so, in words - a blank field
		 * with no hint reads as a field the user forgot to fill. */
		widgets->second.address->setPlaceholderText(
			shipped.isEmpty() ? QTStr("Basic.Settings.Stream.Destinations.MtvConfigUrl.None") : shipped);
	}

	/* The box is the field's gate: ticked, the destination's own address is on screen and editable;
	 * unticked, the row is hidden and the card says where the request goes instead. The row's visibility
	 * is read from the box (the user owns it while the dialog is open), the tooltip from the model (the
	 * address it falls back to moves with the endpoint the fields describe). */
	if (widgets->second.override) {
		widgets->second.override->setToolTip(
			shipped.isEmpty() ? QTStr("Basic.Settings.Stream.Destinations.MtvConfigUrl.Override.NoShipped")
					  : QTStr("Basic.Settings.Stream.Destinations.MtvConfigUrl.Override.ToolTip")
						    .arg(shipped));
		if (widgets->second.address) {
			/* The gate hides the field and its label, never the box: the box is the control that
			 * puts them back, and a row that vanished with its own switch reads as a broken card. */
			const bool shown = widgets->second.override->isChecked();
			widgets->second.address->setVisible(shown);
			if (widgets->second.address_label)
				widgets->second.address_label->setVisible(shown);
		}
	}

	/* The rows about a ladder show when this destination has one to ask. A developer-mode ladder file is a
	 * ladder the session reads without asking anyone, so the box that carries the session's parameters
	 * stays reachable with no address, exactly as the card's build-time rule had it. */
	const bool resolves = !address.isEmpty();
	const QString devLadder = QString::fromUtf8(destinationEdits.configString(id, "MultitrackVideoConfigFile", ""));
	const bool developer_mode = MultitrackVideoDeveloperModeEnabled();
	/* Does this destination have a ladder to ask for (or to read)? The tick's default keys on exactly this,
	 * and the tooltip has to name it: "off because there is nothing to request" is not the sentence "off
	 * because the user declined the provider", and the card is the only place either of them is said. */
	const bool api_known = destinationEdits.multitrackLadderSourcePresent(id, developer_mode);

	/* The card's GoLive tick, restated from the model - not from the widget. The endpoint, the provider
	 * pick, the server text and the address field all change what the card has to ask for, and this is the
	 * one place that answers "is this destination's provider on" (AGENTS 9.1: one read, restated on every
	 * change, never computed where the widget was built). The write itself happens in the checkbox's own
	 * handler, so the restatement has to block the signal: setChecked() emits toggled, whose handler writes
	 * the profile, logs the choice and marks the page dirty - a restatement that did that would write a
	 * profile the user never edited and say in the session log that they had switched a destination off.
	 *
	 * The read is the tick rule, not the stored key: a destination whose endpoint has no ladder to ask for
	 * shows the switch off, and typing an address into the field restates it to on - the field the user
	 * edits is the fact the default is derived from, which is the same rule the fetch button follows. */
	const bool golive = destinationEdits.multitrackTickState(id, developer_mode);
	if (widgets->second.enable && widgets->second.enable->isChecked() != golive) {
		const QSignalBlocker block(widgets->second.enable);
		widgets->second.enable->setChecked(golive);
	}
	if (widgets->second.enable) {
		widgets->second.enable->setToolTip(
			api_known ? QTStr("Basic.Settings.Stream.Destinations.GoLive.Enable.ToolTip")
				  : QTStr("Basic.Settings.Stream.Destinations.GoLive.Enable.NoApi"));
	}

	const auto note = destinationLadderNotes.find(id);
	if (note != destinationLadderNotes.end() && note->second)
		note->second->setVisible(resolves && golive);
	if (widgets->second.overlay_row)
		widgets->second.overlay_row->setVisible(resolves && golive);
	if (widgets->second.box)
		widgets->second.box->setVisible((resolves || !devLadder.isEmpty()) && golive);

	/* The provider group behind the tick: the fetch row (which carries the button and the box that overrides
	 * its address), the address row, and the two lines that answer them. Off, none of them is on the card -
	 * and the same is true of a card that has nothing to ask, because the fetch button is disabled exactly
	 * when there is no address to dial: a row that offers a dead button is a card the user cannot judge.
	 * The two message lines keep their own content gate inside the group (gateGoLiveMessage), so revealing
	 * the group on an empty refusal or an idle fetch leaves no blank row. */
	/* The submenu the tick hands its fields to: the fetch row (which carries the override box), the
	 * address row, the two lines that answer them, and the session parameters. Off, the card shows no
	 * provider row at all - the same rule the individual rows followed before they were grouped, kept
	 * per row so a row that has nothing to say stays hidden inside an open submenu.
	 *
	 * The header line answers the section's question while it is shut - where the request goes - which
	 * is what makes the card scannable with the submenu collapsed. The cast is safe by construction:
	 * the one registration site (BuildDestinationServiceSection) registers a DestinationSection. */
	if (auto *section = static_cast<DestinationSection *>(widgets->second.provider_section.data())) {
		section->setVisible(golive);
		section->setSummary(resolves ? address : QTStr("Basic.Settings.Stream.Destinations.Fetch.NoAddress"));
	}
	if (widgets->second.fetch_row)
		widgets->second.fetch_row->setVisible(golive);
	if (widgets->second.url_row)
		widgets->second.url_row->setVisible(golive);
	/* The two body inspectors ride this section's header line, so the section's own hide takes them off
	 * the card with the tick; the writer still runs here because their enabled state - and the tooltip
	 * naming the reason a dead button is dead - follow events the section's visibility does not carry,
	 * above all an answer landing from the provider (their one writer is that state's only home). */
	RestateGoLiveBodyButtons(id);
	gateGoLiveMessage(widgets->second.url_problem, golive);
	gateGoLiveMessage(widgets->second.fetch_status, golive);

	/* The "Maximum Video Resolution" row sits inside the parameter box, so it shows with the box; its own
	 * state is the Auto checkbox. Everything the row derives - the two lists, whether the fields are open
	 * for editing, the line under them - is a function of the canvas and rate that are RUNNING, and those
	 * move while the dialog is open: this is the pass a Video-page Apply reaches. The lists used to be
	 * filled only where the card was built, so a session that grew from 1280x720 to 3840x2160 kept a
	 * dropdown whose ceiling was the old canvas, and the bigger ladder had to be typed (the report of
	 * 2026-12-07). One writer owns all of it now (RestateMaxResRow, AGENTS 9.1, 9.14). A refusal a typed
	 * value produced stays until the next pick: the endpoint edit that lands here is a different
	 * question. */
	if (auto *maxres_auto = widgets->second.maxres_auto.data()) {
		/* Prove the claim is still about *this* session before the row reads it. A claim copied from a
		 * canvas the profile no longer runs - the [Video] section edited on disk, a profile copied in,
		 * a machine that never showed the UI - has no signal to hook, so the judgement lives in the pass
		 * that asks the question (this build and a Video-page Apply both reach it), and a provable copy
		 * follows the session here. The claim keys are read afterwards for exactly that reason: on the
		 * follow path they have just moved, and a row built from the old numbers would show the picture
		 * the card repaired away. */
		FollowStaleMaxResClaim(id);
		const QString claim_state = destinationMaxResClaimStates[id];

		/* The card's claim, if it holds one; the row decides from the tick whether a field shows this
		 * claim or the session's picture, so the claim alone is what belongs here. */
		const long long claim_w = destinationEdits.configInt(id, "MultitrackVideoRequestCanvasWidth", 0);
		const long long claim_h = destinationEdits.configInt(id, "MultitrackVideoRequestCanvasHeight", 0);
		const long long claim_fn = destinationEdits.configInt(id, "MultitrackVideoRequestFps", 0);
		const long long claim_fd = destinationEdits.configInt(id, "MultitrackVideoRequestFpsDenominator", 1);
		const QString claim_size = (claim_w > 0 && claim_h > 0) ? SizeEntryText(claim_w, claim_h) : QString();
		const QString claim_fps = (claim_fn > 0 && claim_fd > 0) ? FpsEntryText(int(claim_fn), int(claim_fd))
									 : QString();
		RestateMaxResRow(maxres_auto, widgets->second.maxres.data(), widgets->second.maxres_fps.data(),
				 widgets->second.maxres_info.data(), claim_size, claim_fps, claim_state);
	}
	/* The audio rows are derived from the same endpoint this function just re-read, so they move with it:
	 * the checklist for a hand-typed server, the radio row for a provider picked out of the list, and the
	 * VOD row for the services that take a copy. A state derived from a value the user edits is restated on
	 * every change of that value, never computed where the widget was built (AGENTS 9.1) - the endpoint
	 * editor calls this on every keystroke of the server and key lines. */
	RefreshDestinationAudioState(id);

	/* Whether this card authors its own video tracks is derived from the same endpoint and the same tick
	 * this pass just re-read: under an armed ladder the session attaches the provider's renditions and never
	 * consults EncoderRefs::video, so the Add and Remove video controls are not built and the section's
	 * line takes their place. Restated here rather than left to the moment the card was built, because the
	 * tick, the endpoint fields and a ladder answer all move the route while the dialog is open, and a
	 * state computed where the widget was created is the drift AGENTS 9.1 forbids. It re-runs the table's
	 * own rebuild only when the route actually moved, so a keystroke in the server field does not tear the
	 * section down (AGENTS 9.12). */
	RestateDestinationTrackAuthoring(id);

	/* The Tracks note is the other visible half of the same derivation. It states the provider's answer, and
	 * the answer's own state just moved with the tick, the endpoint fields, and the request this pass may be
	 * arming below - so it is restated here, by the one pass that knows an edit landed, rather than being left
	 * to the fetch completion and the moment the card was built (AGENTS 9.1: one derived state, restated on
	 * every change of the values it derives from; AGENTS 9.19: the state that is not a transition has to be
	 * written by hand). Without this the card that switched its provider on still read the note of the state
	 * it opened in. */
	RefreshDestinationLadderNote(id);

	/* The socket-option rows follow the same endpoint: the five values are read by an RTMP output and by no
	 * other, so pointing a card at an SRT gateway has to take the rows away and put the sentence in their
	 * place, in the same pass that moves the audio rows (AGENTS 9.1, 9.2). */
	RefreshDestinationNetworkState(id);

	/* Auto-fetch. Every field this restatement exists for is a value the provider's answer is built
	 * from - the endpoint, the address, the tick, the claimed size and rate - so this is the one place
	 * that knows an edit landed, and the arm belongs here rather than in the dozen handlers: a field
	 * added to the card tomorrow cannot be wired without its answer following it (AGENTS 9.1). The
	 * build-time call never arms (fromEdit=false): the card is being built, and an answer that lands
	 * while its widgets are being wired writes into a card that is not finished. The page as a whole is
	 * fetched once it is built - QueueLadderFetchForOpenPage dials every card with an address, one answer
	 * at a time - so an untouched card is not left showing a count nobody requested, and a card under
	 * construction is not raced. */
	if (fromEdit) {
		/* The answer in hand is the provider's reply to the claim as it stood before this edit, so it
		 * stops being this card's ladder the moment the claim moves: the count drops back to what the
		 * connection really carries and comes again with the newest answer. A number that outlives the
		 * question it answers is the drift AGENTS 9.14 forbids, and the ladder line and the count drop
		 * together because they read the same two homes (AGENTS 9.1).
		 *
		 * The test is the request's own signature, not "a field moved". Rewriting a value that ends up
		 * where it started - a key typed, corrected, and committed as it was - leaves the answer in hand
		 * describing this stream, and dropping a ladder that still applies is the same lie in the other
		 * direction: the card would read "1 video" over a provider's five renditions for no reason. */
		const size_t signature = LadderAskSignature(id);
		const auto asked = destinationLadderAskSignatures.find(id);
		if (asked == destinationLadderAskSignatures.end() || asked->second != signature) {
			destinationEdits.clearLadderPreview(id);
			destinationLadderPreviews.erase(id);
			/* The document was the half that already went. The renditions are the half the card SHOWS,
			 * and they survived it through two fallback tiers, so the old provider's video tracks stayed
			 * on the card of a connection it no longer dials - the report of 2026-12-23. They go with the
			 * document, one card at a time, and a rendition carrying settings of the person's own is
			 * asked for first (ClearLadderRenditionsForEndpointChange). */
			ClearLadderRenditionsForEndpointChange(id);
		}
		/* A typed field does not ask per keystroke: it asks at its commit, the Enter press or the
		 * moment the keyboard leaves it (the endpoint editor passes armFetch=false for its textChanged
		 * path and arms from editingFinished). A pick, a tick and a typed address's commit all arm. */
		if (armFetch)
			RequestLadderFetchForDestination(id);
	}
}

void OBSBasicSettings::NoteLadderAsk(const std::string &id, size_t signature)
{
	if (!ladderAskClock.isValid())
		ladderAskClock.start();
	destinationLadderAskSignatures[id] = signature;
	destinationLadderAskAt[id] = ladderAskClock.elapsed();
	destinationLadderAskCount[id]++;
	destinationLadderAskHeld.erase(id);
	/* The card is asking, so any earlier refusal is history: clear it so the same state returning after
	 * this request is reported rather than deduplicated away (see NoteLadderAskRefusal). */
	destinationLadderAskRefusals.erase(id);
}

void OBSBasicSettings::NoteLadderAnswered(const std::string &id, size_t signature)
{
	/* An answer that cost no request. The signature moves, so the same-question belt fires for the next
	 * identical ask; the count and the floor clock deliberately do not - the count is the number of
	 * requests the provider saw (what the typing-burst gate asserts on), and a card that answered from
	 * memory must not make the following real change wait behind a request that never happened. */
	destinationLadderAskSignatures[id] = signature;
	destinationLadderAskHeld.erase(id);
}

/* Which guard refused this card, said out loud once per change of the reason.
 *
 * RunAutoLadderFetch refuses a request the card is not in a state to make, and every one of those guards
 * returned false with no word - so a card that never dialled its provider was indistinguishable, from the
 * log, from a card whose provider never answered, from a card whose address is empty, and from a card whose
 * Go-Live tick is off. The user's report of 2026-12-19 ("I enable the golive api and still see the old
 * settings") could only be read by attaching a debugger. AGENTS 9.14 makes the refusal a thing that is
 * spoken, and AGENTS 9.1's one-read rule gives the sentence one home: this function, called by the guards.
 *
 * Deduplicated on the reason, not on the timestamp: the arm path runs per keystroke of a typed field, and a
 * line per arm is the flood AGENTS 9.16 refuses. NoteLadderAsk clears the entry, so a refusal that returns
 * after a real ask is reported again rather than being swallowed as a repeat. */
void OBSBasicSettings::NoteLadderAskRefusal(const std::string &id, const char *why)
{
	const auto at = destinationLadderAskRefusals.find(id);
	if (at != destinationLadderAskRefusals.end() && at->second == QString::fromUtf8(why))
		return;
	destinationLadderAskRefusals[id] = QString::fromUtf8(why);
	blog(LOG_INFO, "streaming destination '%s': the ladder ask is refused - %s", id.c_str(), why);
}

/* The signature of the question the card would ask **now**, from the staged model: the endpoint it dials,
 * the key it would send and the claim it would claim. The reads are the request's own
 * (constructMultitrackClaim), so the guard and the wire cannot disagree about what was asked.
 *
 * This runs on the edit path, once per keystroke of a typed field, and it is a handful of config reads and a
 * hash - cheaper by orders of magnitude than the request it can save, and the only way "the question has not
 * moved" can be a fact instead of a guess. */
size_t OBSBasicSettings::LadderAskSignature(const std::string &id)
{
	/* The GoLive tick is part of the **question**, not merely a gate on asking it. The belt in
	 * RunAutoLadderFetch skips an ask whose question it already answered, and a card that was switched off and
	 * back on is not asking the question it asked before: the person has just decided to stream the provider's
	 * ladder, and what they must be shown is the provider's answer to that decision - not one this dialog has
	 * been holding since before the switch. Left out, re-enabling a card is "the same question", the ask is
	 * skipped, and the card keeps a ladder nobody has asked for in the life of the dialog. */
	const bool asks = destinationEdits.multitrackEnabled(id);
	auto fold = [asks](size_t base) {
		return std::hash<std::string>{}(std::to_string(base) + (asks ? "|golive=on" : "|golive=off"));
	};

	const QString url = QString::fromStdString(destinationEdits.multitrackLadderAddress(id));
	OBSService service = destinationEdits.createService(id);
	if (!service)
		return fold(std::hash<std::string>{}(url.toStdString() + '\n' +
						     QStringLiteral("(no service)").toStdString()));

	const MultitrackRequestClaim claim = constructMultitrackClaim(destinationEdits, id, OBSBasic::Get()->Config());
	OBSDataAutoRelease settings = obs_service_get_settings(service.Get());
	const QString stream_key = QString::fromUtf8(obs_data_get_string(settings, "key"));
	obs_video_info live;
	const bool have = obs_get_video_info(&live);
	return fold(ladderAskHash(url, stream_key, claim, have ? &live : nullptr));
}

/* Auto-fetch: one card's request, re-armed by every edit the provider's answer is built from.
 *
 * WHY. A ladder is not a setting the user types - it is the provider's answer to the claim this card
 * carries. The moment the claim moves, what the card shows about the stream is the answer to a question
 * that is no longer being asked. Before this the only way to move the answer was the Fetch button, so a
 * user who picked a provider, typed a key and dialed 1080p30 in the claim row was reading the ladder of
 * the state the page opened in, and nothing on the card said so.
 *
 * HOW. One single-shot timer per card, restarted by every arming edit. The arming edits are the **commits**:
 * a pick out of a list, a tick flipped, a typed field on the Enter press or the moment the keyboard leaves
 * it. A keystroke never arms: the 800 ms re-arm is shorter than the pauses inside typing, and measuring it
 * showed what that costs - a stream key typed at the window dialed ten ladder requests (2026-11-30: "we
 * fetched like 10 times a stream config while I typed. That is too much and may cause that we run in a rate
 * limit or get temporarly banned"). The 800 ms that remains is for the widgets a pick restates behind it,
 * and it is what merges the two signals one combo press emits. The press and the automatic ask are the same code
 * (FetchDestinationLadder) - one address read, one claim builder, one staging pass, one refusal line - so
 * an automatic answer cannot be a shape a press never produces. Nothing is rebuilt here: the fetch's own
 * completion restates the rows, and a page rebuild under a fetch destroys the widgets the answer is about
 * to write into (AGENTS 9.12). */
void OBSBasicSettings::RequestLadderFetchForDestination(const std::string &id, int delayMs, const char *reason)
{
	auto &timer = destinationLadderFetchTimers[id];
	if (!timer) {
		timer = new QTimer(this);
		timer->setSingleShot(true);
		connect(timer, &QTimer::timeout, this, [this, id]() {
			const auto why = destinationLadderAskReasons.find(id);
			RunAutoLadderFetch(id, why != destinationLadderAskReasons.end() ? why->second
											: "the claim changed");
		});
	}
	/* The reason is the LAST edit that armed the timer, read when it fires: one timer per card merges a burst
	 * into one request, and the request has to be named by what asked for it. A card that dialled because the
	 * person switched its provider on and a card that dialled because its claimed size moved are two states, and
	 * the session log is the only place a reader can tell them apart afterwards (AGENTS 9.11). */
	destinationLadderAskReasons[id] = reason ? reason : "the claim changed";
	timer->start(delayMs);
}

/* The request, if the card is in a state worth asking about.
 *
 * Each guard is a state in which the request is a wasted round trip or a lie on the card, and every one is
 * the model's own read - the same reads that decide the button's enablement and the session's arming - so
 * a press and an automatic ask cannot disagree about where the request goes (AGENTS 9.1). */
bool OBSBasicSettings::RunAutoLadderFetch(const std::string &id, const char *reason)
{
	if (loading) {
		NoteLadderAskRefusal(id, "the settings page is still loading");
		return false;
	}

	const auto widgets = destinationLadderWidgets.find(id);
	if (widgets == destinationLadderWidgets.end()) {
		NoteLadderAskRefusal(id, "the card has no widgets - the page rebuilt underneath the ask");
		return false;
	}

	/* A request is already on the wire: the answer to the newest claim is the one worth showing, so
	 * queue the timer again instead of sending a second request beside the first. */
	if (destinationLadderFetchInFlight.count(id)) {
		NoteLadderAskRefusal(id, "a request is already on the wire; the newest claim is re-armed behind it");
		RequestLadderFetchForDestination(id);
		return false;
	}

	/* A destination the card switched off uploads nothing, so its ladder costs a request for a stream
	 * that will not happen; multitrackEnabled is the same read that arms the session. */
	const StreamingDestination *dest = destinationEdits.find(id);
	if (!dest || !dest->enabled) {
		NoteLadderAskRefusal(id, "the destination is switched off");
		return false;
	}
	if (!destinationEdits.multitrackEnabled(id)) {
		NoteLadderAskRefusal(id, "the Go-Live API is switched off for this destination");
		return false;
	}

	const QString url = QString::fromStdString(destinationEdits.multitrackLadderAddress(id));
	if (url.isEmpty()) {
		NoteLadderAskRefusal(id, "this destination carries no provider address to ask");
		return false;
	}

	/* The key travels in the request body (AGENTS 9.3), and a provider refuses a request that carries
	 * none. A card whose key line is empty is a card the user has not finished: the refusal it would
	 * get lands on the card as though they had asked for it. */
	OBSService service = destinationEdits.createService(id);
	if (!service) {
		NoteLadderAskRefusal(
			id, "the destination has no endpoint: no service of its own, and it follows no default");
		return false;
	}
	{
		OBSDataAutoRelease settings = obs_service_get_settings(service.Get());
		if (QString::fromUtf8(obs_data_get_string(settings, "key")).isEmpty()) {
			NoteLadderAskRefusal(
				id, "the stream key is empty, and a provider refuses a request that carries none");
			return false;
		}
	}

	/* Two belts between the guards and the wire, for the provider's own budget. A ladder request leaves
	 * this app and lands on somebody's service, and the page dials them by itself - so the cadence is
	 * ours to manage, not the provider's to absorb. The user's report of 2026-11-30 named the cost:
	 * "we fetched like 10 times a stream config while I typed. That is too much and may cause that we
	 * run in a rate limit or get temporarly banned."
	 *
	 * (a) The same question, already answered. The signature is the claim - the address, the key, the size
	 *     and rate claimed, the two ceilings, the VOD copy, the live canvas - so "the same ask" is decided
	 *     on what the provider is being told and not on this machine's telemetry, which moves every call
	 *     (see ladderAskHash), and an answer in hand is what makes the second request worth nothing:
	 *     nothing on the card can move from a ladder that describes this stream already.
	 * (b) One ask per kLadderAskFloorMs per card. The tail of a burst is not lost: the hold re-arms the
	 *     card's own timer for the remainder, so the last change of the burst is the one that dials.
	 *
	 * A press runs neither belt: FetchDestinationLadder is the person asking, and a person is allowed to
	 * ask again - the provider's answer may be the one they are waiting for. Both belts are visible:
	 * `mtv: asks=` does not move and `ask_held=` names which one held, and each hold is spoken in the log at
	 * info - a deferred ask is a thing that happened, and one line per floor per card is no flood (§9.14's
	 * rule that a request not honoured is said out loud, and §9.16's that the log names the cadence once per
	 * connection and not once per rendition). */
	const size_t signature = LadderAskSignature(id);
	const auto asked = destinationLadderAskSignatures.find(id);
	if (asked != destinationLadderAskSignatures.end() && asked->second == signature &&
	    destinationLadderPreviews.count(id)) {
		destinationLadderAskHeld[id] = QStringLiteral("same-question");
		blog(LOG_INFO,
		     "streaming destination '%s': the ladder ask is held - it repeats the question the last ask answered",
		     id.c_str());
		return false;
	}

	/* (c) The third belt is a memory rather than a timer. The provider says a ladder - and the temporary
	 * publish key that arrives with it - is good for 48 hours, so an answer this app already holds for
	 * this exact claim is the answer the card would have rendered anyway, and the request is worth
	 * nothing but its rate limit. The belt above cannot catch it: destinationLadderAskSignatures is
	 * dialog state and dies when the dialog closes, so closing Settings and opening it again re-dialed
	 * every provider the profile names - measured 2026-12-06 on this box: three ladder cards, three
	 * requests, 741 of that session's 954 log lines, and the same again on the next open.
	 *
	 * A hit still runs the fetch, with the document already in hand: the verdict read, the staging, the
	 * refusal line and the pump completion are then one path, not two that can drift (and a second path
	 * is a state no case covers, AGENTS 9.14). A press never reaches here - FetchDestinationLadder is
	 * the person asking, and a person may ask again. */
	auto &answer_cache = GoLiveConfig::Cache::Instance();
	const qint64 answer_age = answer_cache.AgeMs(url, signature);
	if (auto cached = answer_cache.Take(url, signature)) {
		blog(LOG_INFO,
		     "streaming destination '%s': the ladder was answered from cache - %zu byte(s) the provider sent %lld s ago for the same claim (%s); nobody was asked",
		     id.c_str(), cached->size(), static_cast<long long>(answer_age / 1000), reason);
		FetchDestinationLadder(id, widgets->second.fetch.data(),
				       qobject_cast<QLabel *>(widgets->second.fetch_status.data()), true, *cached);
		return true;
	}
	destinationLadderCacheStates[id] = answer_age < 0 ? QStringLiteral("miss") : QStringLiteral("expired");
	destinationLadderCacheAges[id] = -1;

	const auto at = destinationLadderAskAt.find(id);
	if (at != destinationLadderAskAt.end()) {
		const qint64 age = ladderAskClock.elapsed() - at->second;
		if (age < kLadderAskFloorMs) {
			destinationLadderAskHeld[id] = QStringLiteral("floor");
			blog(LOG_INFO,
			     "streaming destination '%s': the ladder ask is held - the last one went out %lld ms ago, the floor is %d ms",
			     id.c_str(), static_cast<long long>(age), kLadderAskFloorMs);
			RequestLadderFetchForDestination(id, static_cast<int>(kLadderAskFloorMs - age));
			return false;
		}
	}

	/* The log names who asked, because a page and a session must be readable from the log alone
	 * (AGENTS 9.11): the fetch's own line reports what it staged, and this says the page dialed it, and
	 * why - a card that asks because its claim moved and a card that asks because the page opened are
	 * two states, and the answer they get is the same bytes. */
	blog(LOG_INFO, "streaming destination '%s': the card asked its provider on its own - %s", id.c_str(), reason);

	FetchDestinationLadder(id, widgets->second.fetch.data(),
			       qobject_cast<QLabel *>(widgets->second.fetch_status.data()), true);
	return true;
}

/* The page-open pass: queue every card the page built, then dial the asks one at a time.
 *
 * WHY. The card's Tracks line, its ladder note and its picker head all describe the provider's answer, and
 * until now nothing asked the provider until a person found the Fetch button and pressed it - so the
 * numbers a freshly opened page showed were the numbers of a state nobody had requested: "1 video" beside
 * a provider that answers five renditions. The user's word of 2026-11-30 named the state they want to see:
 * "implement the auto fetch, so it should be 5 video and one audio". The claim row's Auto flags mean the
 * request reports the running canvas and rate, so the answer is the one the stream would get, and the card
 * counts it as the renditions a prepare attaches one encoder to (AGENTS 9.14).
 *
 * One at a time, because every ask blocks a pooled thread for up to five seconds and the asks go to the
 * same provider: three cards dialing at once is three slow answers, a queue is three fast ones. The guards
 * are RunAutoLadderFetch's own - loading, in-flight, a disabled destination, the provider switched off, no
 * address, no key - so a refused card costs no request and the pump moves to the next.
 *
 * Nothing here marks the page: the rows the answer stages are the provider's, not an edit of the user's, so
 * Apply stays as the person left it and closing the dialog asks nothing of them.
 */
void OBSBasicSettings::QueueLadderFetchForOpenPage()
{
	destinationLadderAutoQueue.clear();

	for (const StreamingDestination &dest : destinationEdits.destinations()) {
		/* Only a card the page built has the widgets the answer writes into; a destination with no
		 * card is a state this page is not in. */
		if (destinationLadderWidgets.count(dest.id))
			destinationLadderAutoQueue.push_back(dest.id);
	}

	if (destinationLadderAutoQueue.empty())
		return;

	blog(LOG_INFO, "streaming destinations: the page queued %zu provider ladder request(s), one at a time",
	     destinationLadderAutoQueue.size());

	/* The pump starts after the current pass: the page is built while the dialog is loading, and
	 * RunAutoLadderFetch's first guard is `loading`. */
	QTimer::singleShot(0, this, [this]() { PumpAutoLadderFetch(); });
}

void OBSBasicSettings::PumpAutoLadderFetch()
{
	/* The page is still loading: the asks are armed for the state the cards show, so wait for the load
	 * to finish rather than lose the queue on the guard. */
	if (loading) {
		QTimer::singleShot(200, this, [this]() { PumpAutoLadderFetch(); });
		return;
	}

	/* One ask on the wire at a time; the completion of the busy card pumps the next. */
	if (!destinationLadderAutoBusy.empty())
		return;

	while (!destinationLadderAutoQueue.empty()) {
		const std::string id = destinationLadderAutoQueue.front();
		destinationLadderAutoQueue.erase(destinationLadderAutoQueue.begin());

		if (RunAutoLadderFetch(id, "the page opened")) {
			destinationLadderAutoBusy = id;
			return;
		}
	}
}

void OBSBasicSettings::FinishAutoLadderFetch(const std::string &id)
{
	if (destinationLadderAutoBusy == id)
		destinationLadderAutoBusy.clear();

	PumpAutoLadderFetch();
}

/* The audio rows of one card, restated from the model.
 *
 * Two things happen here and nothing else: the shape follows the endpoint (the checklist is a hand-typed
 * endpoint's, the radio row every provider's - so picking a provider moves the row, which is why this runs on
 * every endpoint change and not at build), and the boxes carry the model's numbers. The rows are the sentence:
 * the line that used to sit under them repeated what the ticks show, and it is retired with this (the user's
 * call of 2026-12-01), its facts keeping the homes named at the end of the function.
 *
 * Every write is signal-blocked: a restatement that staged would write the card on a pass where the user
 * touched nothing, and a card that never touched a key must keep following the profile's [AdvOut] values
 * (AGENTS 9.11). The shapes are shown and hidden, never built and destroyed (AGENTS 9.2, 9.12). */
void OBSBasicSettings::RefreshDestinationAudioState(const std::string &id)
{
	const auto widgets = destinationLadderWidgets.find(id);
	if (widgets == destinationLadderWidgets.end())
		return;

	auto &w = widgets->second;
	if (!w.audio_row)
		return; // the card was rebuilt away; a staged page has nothing to restate

	const auto sel = destinationEdits.audioTrackSelection(id);

	if (w.audio_radio_row)
		w.audio_radio_row->setVisible(!sel.multi);
	if (w.audio_check_row)
		w.audio_check_row->setVisible(sel.multi);
	if (w.audio_vod_row)
		w.audio_vod_row->setVisible(sel.vod_available);

	for (size_t i = 0; i < w.audio_radios.size() && i < MAX_AUDIO_MIXES; i++) {
		if (const auto radio = w.audio_radios[i]) {
			const QSignalBlocker block(radio);
			radio->setChecked(!sel.multi && sel.mixer_idx == static_cast<int>(i) + 1);
		}
	}
	for (size_t i = 0; i < w.audio_checks.size() && i < MAX_AUDIO_MIXES; i++) {
		if (const auto check = w.audio_checks[i]) {
			const QSignalBlocker block(check);
			check->setChecked((sel.mask & (1u << i)) != 0);
		}
	}
	if (w.audio_vod_enable) {
		const QSignalBlocker block(w.audio_vod_enable);
		w.audio_vod_enable->setChecked(sel.vod_enabled);
	}
	for (size_t i = 0; i < w.audio_vod_radios.size() && i < MAX_AUDIO_MIXES; i++) {
		if (const auto vod = w.audio_vod_radios[i]) {
			const QSignalBlocker block(vod);
			vod->setChecked(sel.vod_idx == static_cast<int>(i) + 1);
			/* The numbers answer only while the copy is on, and the row says so by going dark -
			 * the advanced page's own shape (its container enables with its checkbox). */
			vod->setEnabled(sel.vod_enabled);
		}
	}

	/* The audio rows state their own answer: the six controls above ARE the sentence (the user's call of
	 * 2026-12-01 - "remove the text under the audio tracks"). What used to sit here (`destAudioNote_<id>`,
	 * the keys `Destinations.Audio.Note.*`) restated what the ticks already show, and every fact it carried
	 * keeps a home that speaks it: the mix and the mask in wire order on the widgets and on the probe's
	 * `mtv:` fields (`audio_mix`, `audio_mask`, `audio_own`, `audio_vod`, `audio_vod_refusal`), which is
	 * where t77-audio-tracks-card scores them; the endpoint's one-section requirement on its own
	 * `destTrackInfo_<id>` line (AGENTS 3e); and the mix a connection uploads when nothing is ticked in the
	 * session log, where the encoders and tracks of a live connection are named. */
}

/* Restate everything about one card's five RTMP socket options that is a function of two things: whether the
 * card decides them, and whether the endpoint and the platform can honour them. One read of the model, called at
 * the end of the card's build and on every change of the fields that decide the endpoint (AGENTS 9.1) - the
 * alternative, computing it where the widgets were built, describes the destination as it was when the page
 * opened and the profile as it was before the Advanced page was last edited. */
void OBSBasicSettings::RefreshDestinationNetworkState(const std::string &id)
{
	const auto found = destinationNetworkWidgets.find(id);
	if (found == destinationNetworkWidgets.end())
		return;
	auto &w = found->second;
	if (!w.override)
		return; // the card was rebuilt away; a staged page has nothing to restate

	const StreamingDestinations::NetworkPolicy profile = destinationEdits.profileNetworkPolicy();
	const StreamingDestinations::NetworkPolicy policy = destinationEdits.networkPolicy(id);

	/* The endpoint this connection will actually open, read from the **staged** model: a card the user has just
	 * pointed at a provider has to answer with that provider (AGENTS 9.1). An RTMP output is the only one of
	 * this fork's endpoints that reads these five values - SRT, RIST and WHIP open their own sockets - so the
	 * rows belong to an RTMP card and the other cards get the sentence that says why they have none
	 * (AGENTS 3e: a capability question has one owner, and it is not a widget). */
	const QString protocol = QString::fromStdString(destinationEdits.serviceProtocol(id));
	const bool rtmp = protocol.compare(QStringLiteral("RTMP"), Qt::CaseInsensitive) == 0 ||
			  protocol.compare(QStringLiteral("RTMPS"), Qt::CaseInsensitive) == 0;
	const bool rtmps = protocol.compare(QStringLiteral("RTMPS"), Qt::CaseInsensitive) == 0;
	/* The two switches exist only in the Windows build of the plugin, which forces them off elsewhere
	 * (rtmp-stream.c's rtmp_update, the #else of its _WIN32 block), so outside Windows the card does not offer
	 * a control that cannot be honoured - it says so once, on the note line. */
#ifdef _WIN32
	const bool windows = true;
#else
	const bool windows = false;
#endif
	const bool overridden = policy.overridden;
	const bool editable = rtmp && overridden;

	/* The tick is the card's decision about the group, and it means nothing for an endpoint that reads none of
	 * the values; the fields stay on screen as the greyed display of what the profile says (AGENTS 9.20). */
	w.override->setVisible(rtmp);
	w.override->setEnabled(rtmp);
	if (w.override->isChecked() != overridden) {
		/* Restated from the model, not from the widget - and blocked, because toggled writes the model and
		 * marks the page dirty: a restatement that did that would write a profile the user never edited (the
		 * same reason the GoLive tick blocks). */
		const QSignalBlocker block(w.override);
		w.override->setChecked(overridden);
	}

	if (w.family_row)
		w.family_row->setVisible(rtmp);
	if (w.bind_row)
		w.bind_row->setVisible(rtmp);
	if (w.dynamic_bitrate_row)
		w.dynamic_bitrate_row->setVisible(rtmp);
	if (w.optimizations_row)
		w.optimizations_row->setVisible(rtmp && windows);
	if (w.pacing_row)
		w.pacing_row->setVisible(rtmp && windows);

	/* Enabled only under the override. A field that looks editable while its value comes from another page is a
	 * number the user learns not to trust (AGENTS 9.14), and a write into it would stage a card value the
	 * engine never reads. The values shown are whichever surface is in force, so the row is the display of the
	 * answer and not only its editor. */
	if (w.family) {
		w.family->setEnabled(editable);
		const QSignalBlocker block(w.family);
		SetNetworkComboValue(w.family, QString::fromStdString(policy.ip_family));
	}
	if (w.bind) {
		w.bind->setEnabled(editable);
		const QSignalBlocker block(w.bind);
		SetNetworkComboValue(w.bind, QString::fromStdString(policy.bind_ip));
	}
	if (w.dynamic_bitrate) {
		w.dynamic_bitrate->setEnabled(editable);
		const QSignalBlocker block(w.dynamic_bitrate);
		w.dynamic_bitrate->setChecked(policy.dynamic_bitrate);
	}
	if (w.optimizations) {
		w.optimizations->setEnabled(editable);
		const QSignalBlocker block(w.optimizations);
		w.optimizations->setChecked(policy.network_optimizations);
	}
	if (w.pacing) {
		w.pacing->setEnabled(editable);
		const QSignalBlocker block(w.pacing);
		w.pacing->setChecked(policy.tcp_pacing);
	}

	/* The grey line under the fields, shown only while the card follows the profile: it names the values in
	 * force and the page that edits them, so a person reading a greyed card is never left to guess whether the
	 * numbers there are the card's. With the override on the fields themselves answer, and the line would only
	 * restate them - the same shape as the reconnect rows above these on the same section. */
	if (w.summary) {
		const bool shown = rtmp && !overridden;
		w.summary->setVisible(shown);
		if (shown) {
			const QString on = QTStr("Basic.Settings.Stream.Destinations.Network.On");
			const QString off = QTStr("Basic.Settings.Stream.Destinations.Network.Off");
			w.summary->setText(fillPlaceMarkers(
				QTStr("Basic.Settings.Stream.Destinations.Network.Follows"),
				QString::fromStdString(profile.bind_ip), QString::fromStdString(profile.ip_family),
				profile.dynamic_bitrate ? on : off, profile.network_optimizations ? on : off,
				profile.tcp_pacing ? on : off));
		}
	}

	/* Every request this card makes that the plugin or libobs will not honour, spoken on the card in the terms
	 * the log will use (AGENTS 9.14: a number that is silently not honoured is a number the user learns to
	 * disbelieve). The four states come from the plugin's own branches in rtmp_update: ip_family is read only
	 * when it is four characters long, new_socket_loop is forced off for an rtmps:// path and off entirely
	 * outside Windows, and dyn_bitrate is turned off when the output carries a delay - and that last one the
	 * plugin does without printing a word, so this line and the connect-time log are its only witnesses. */
	if (w.note) {
		QStringList notes;
		if (!rtmp) {
			notes << fillPlaceMarkers(QTStr("Basic.Settings.Stream.Destinations.Network.NotRtmp"),
						  protocol.isEmpty() ? QStringLiteral("(none)") : protocol);
		} else {
			if (!windows && (policy.network_optimizations || policy.tcp_pacing))
				notes << QTStr("Basic.Settings.Stream.Destinations.Network.NotWindows");
			if (rtmps && policy.network_optimizations)
				notes << QTStr("Basic.Settings.Stream.Destinations.Network.RtmpsSocketLoop");
			if (policy.dynamic_bitrate) {
				/* The delay is the profile's for every connection (there is no per-destination
				 * delay), so it is read from the saved profile - which is what a session runs with.
				 * The Advanced page's own delay field is not applied until Apply, and the engine's
				 * connect-time line is the witness of the value that actually counted. */
				if (config_get_bool(main->Config(), "Output", "DelayEnable"))
					notes << QTStr("Basic.Settings.Stream.Destinations.Network.DelayedBitrate");
				else
					notes << QTStr("Basic.Settings.Stream.Destinations.Network.DynBitrateCap");
			}
		}
		w.note->setText(notes.join(QStringLiteral(" ")));
		w.note->setVisible(!notes.isEmpty());
	}
}

void OBSBasicSettings::RebuildDestinationBlocks()
{
	if (!destinationsBlocksLayout)
		return;

	/* Drop the blocks of the previous run - the bar and the empty label sit in the layout above this one, so
	 * they survive. Their state labels go with them and are remembered again below. */
	while (QLayoutItem *previous = destinationsBlocksLayout->takeAt(0)) {
		if (QWidget *widget = previous->widget())
			RemoveWidgetForDeletion(widget);
		delete previous;
	}
	destinationStateLabels.clear();
	/* The endpoint checks of the cards that are going away, dropped before the widgets they point at:
	 * a stale closure would stage an edit for a card that no longer exists. */
	destinationServiceChecks.clear();

	StreamingDestinations &destinations = destinationEdits;
	const auto list = destinations.destinations();
	const int count = static_cast<int>(list.size());

	for (int index = 0; index < count; index++) {
		const StreamingDestination &dest = list[index];
		const std::string id = dest.id;

		/* A page of four fully opened blocks is what made this unreadable, so a block starts open only if
		 * the user left it open: everything the header line answers (where it goes, what it costs, whether
		 * it is up) is readable shut. The choice is remembered by id, because any structural change rebuilds
		 * the blocks and a rebuild must not reopen what somebody just closed.
		 *
		 * Closed is also the default for every card, the first one included - measured, not stylistic: with
		 * the definitions pane shut, one opened card is 598 px and a shut one is 32 px, so the opened first
		 * card put the other three header lines and the pane under the viewport (content 812 px against
		 * 645 px). A page whose task is to name one of N destinations has to show all N names, and the card
		 * the user is working on is the one they opened, not a preview of it open behind a click. */
		const auto remembered = destinationBlockOpen.find(id);
		const bool open = remembered != destinationBlockOpen.end() ? remembered->second : false;
		destinationBlockOpen[id] = open;

		auto block = new QFrame;
		block->setObjectName("destinationBlock");
		/* A thin frame around each destination: without one, the header line of a block and the section header
		 * of the block above it sit at the same weight and the list reads as one long form. */
		block->setFrameShape(QFrame::StyledPanel);
		block->setFrameShadow(QFrame::Plain);
		auto blockLayout = new QVBoxLayout(block);
		/* 3 px, not 6: a closed card is a header line in a frame, and the page's height is measured
		 * against a viewport (four destinations and the definitions pane shut measured 656 px against
		 * a 645 px content area). The frame is what separates the cards, the padding is not. */
		blockLayout->setContentsMargins(8, 3, 8, 3);
		blockLayout->setSpacing(4);

		/* The header line is the point of the whole block: with everything closed it has to answer which
		 * destination this is, where it goes, what it costs and whether it is up - that is what makes a list
		 * of three or four of them readable at a glance instead of a wall of fields. */
		auto header = new QHBoxLayout;
		header->setContentsMargins(0, 0, 0, 0);
		header->setSpacing(6);

		auto expander = new QToolButton;
		expander->setObjectName("destinationExpander");
		expander->setCheckable(true);
		expander->setChecked(open);
		expander->setAutoRaise(true);
		expander->setArrowType(Qt::DownArrow);
		expander->setToolTip(QTStr("Basic.Settings.Stream.Destinations.Toggle"));

		/* No text on the box: it sits at the head of the line it belongs to, the block dims when it is off and
		 * the state label says the rest. The words stay in the tooltip and the accessible name. */
		auto enable = new QCheckBox;
		/* Named, so the probe can drive it (AGENTS 8 rule 4): the enable tick is a structural edit of the
		 * list, and a destination added to a session that is already up is only gateable if a step can
		 * switch it on. */
		enable->setObjectName("destEnable_" + QString::fromStdString(id));
		enable->setChecked(dest.enabled);
		enable->setToolTip(QTStr("Basic.Settings.Stream.Destinations.Enable"));
		enable->setAccessibleName(QTStr("Basic.Settings.Stream.Destinations.Enable"));
		connect(enable, &QCheckBox::toggled, this, [this, id](bool on) {
			destinationEdits.setEnabled(id, on);
			MarkDestinationsChanged();
		});

		/* Numbered like the mock numbers them: the position in the list is not cosmetic (the first enabled
		 * destination is what the legacy streaming API reports), so the number belongs where the user can see
		 * it while reordering. */
		const QString titleText =
			QString("%1 \xE2\x80\xA2 %2").arg(index + 1).arg(QString::fromStdString(dest.name));
		auto title = new ElidedLabel;
		/* Maximum with a hard cap: a long destination name must not push the rest of the header line out of
		 * the dialog, so it gets this much at most and the label elides what does not fit. */
		title->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
		title->setMaximumWidth(320);
		QFont titleFont = title->font();
		titleFont.setBold(true);
		title->setFont(titleFont);
		title->setFullText(titleText);

		auto summary = new ElidedLabel;
		/* Named for the probe: the header line is the one place a closed card states its encoder, so
		 * t42 asserts the text of this label rather than trusting a screenshot. */
		summary->setObjectName("destHeaderSummary_" + QString::fromStdString(dest.id));
		/* setTextInteractionFlags() replaces the size policy, so the policy has to come after it - otherwise
		 * the label keeps its size hint as a minimum and the tab gets a horizontal scrollbar. */
		summary->setTextInteractionFlags(Qt::TextSelectableByMouse);
		summary->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
		/* The line is "id • where it goes • what it costs"; the cost is the part worth comparing, so the
		 * dots go in the middle of the address rather than over the number. */
		summary->setElideMode(Qt::ElideMiddle);

		/* Filled in by RefreshDestinationStates() while a session runs; stays blank otherwise. */
		auto state = new QLabel;
		state->setWordWrap(false);
		destinationStateLabels[id] = state;

		auto renameButton = new QPushButton(QTStr("Basic.Settings.Stream.Destinations.Rename"));
		connect(renameButton, &QPushButton::clicked, this, [this, id]() { RenameDestination(id); });

		auto removeButton = new QPushButton(QTStr("Basic.Settings.Stream.Destinations.Remove"));
		connect(removeButton, &QPushButton::clicked, this, [this, id]() { RemoveDestination(id); });

		/* The house icon classes rather than drawn glyphs: the theme already ships a matching up/down pair,
		 * so these buttons look like every other pair of them in OBS and follow the theme the user chose. */
		auto moveUp = new QToolButton;
		moveUp->setObjectName("destinationMoveUp");
		moveUp->setAutoRaise(true);
		setClasses(moveUp, "icon-up");
		moveUp->setToolTip(QTStr("Basic.Settings.Stream.Destinations.MoveUp"));
		moveUp->setEnabled(index > 0);
		connect(moveUp, &QToolButton::clicked, this, [this, id]() { MoveDestination(id, -1); });

		auto moveDown = new QToolButton;
		moveDown->setAutoRaise(true);
		setClasses(moveDown, "icon-down");
		moveDown->setToolTip(QTStr("Basic.Settings.Stream.Destinations.MoveDown"));
		moveDown->setEnabled(index + 1 < count);
		connect(moveDown, &QToolButton::clicked, this, [this, id]() { MoveDestination(id, 1); });

		header->addWidget(expander);
		header->addWidget(enable);
		header->addWidget(title);
		header->addWidget(summary, 1);
		header->addWidget(state);
		header->addWidget(renameButton);
		header->addWidget(removeButton);
		header->addWidget(moveUp);
		header->addWidget(moveDown);
		blockLayout->addLayout(header);

		/* Everything under the header in one widget, so the expander has a single thing to hide. */
		auto details = new QWidget;
		auto detailsLayout = new QVBoxLayout(details);
		detailsLayout->setContentsMargins(0, 0, 0, 0);
		detailsLayout->setSpacing(6);
		blockLayout->addWidget(details);
		details->setVisible(open);
		expander->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);

		connect(expander, &QToolButton::toggled, details, &QWidget::setVisible);
		connect(expander, &QToolButton::toggled, this, [this, id](bool on) { destinationBlockOpen[id] = on; });
		connect(expander, &QToolButton::toggled, block,
			[expander](bool open) { expander->setArrowType(open ? Qt::DownArrow : Qt::RightArrow); });

		/* The card's sections, collected as they are built, each with the one answer that decides what the
		 * user sees when they open the card: an **opened** card reveals Service and Tracks and nothing
		 * else (the user's rule of 2026-12-01 - "if I uncollapse a destination only uncollapse service
		 * and tracks on this connection, everything else the user has to uncollapse themself").
		 *
		 * Those two because they are the card's identity - where the stream goes, and which tracks it
		 * carries. The cost breakdown, the provider submenu, the reconnect values and the encoder fields
		 * are details of that, and each of them answers its question from its summary line until
		 * somebody asks for the whole of it.
		 *
		 * The rule runs on **every** open rather than once per build, so reopening a card gives the same
		 * shape instead of the accumulation of every section clicked open since the dialog appeared: the
		 * page's height is measured against a viewport (one opened card measured 598 px against a shut
		 * one's 32 - see `destinationBlockOpen`), and a card that only ever grows is the fold that does
		 * not fold. */
		struct CardSectionRule {
			QPointer<DestinationSection> section;
			bool opensWithCard;
		};
		std::vector<CardSectionRule> cardSections;

		auto registerCardSection = [&cardSections](DestinationSection *section, bool opensWithCard) {
			cardSections.push_back(CardSectionRule{section, opensWithCard});
		};

		/* Where the stream goes, what it costs, and what happens when the link drops: three sub-sections
		 * with a header line of their own, so a destination that needs nothing is read without opening
		 * anything, and the one that needs attention opens only the part that matters. The Service section
		 * is built at the end of the block and inserted at the top: its endpoint editor holds on to this
		 * block's header line and has to re-state it as the fields change, and that line only exists once
		 * the destination's cost is known. */

		/* What the card uploads is computed once, by the cost closure below: the row, the section header
		 * line and the block line all come from that one place. */

		/* The Tracks section: the tracks this connection carries, and the encodes that produce them. */

		auto tracksSection =
			new DestinationSection(QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks.Title"),
					       QStringLiteral("destTracksToggle_") + QString::fromStdString(id));
		/* Named for the probe (AGENTS 8 rule 4): the section's own item order is the witness of where a
		 * row sits on the card, and the only widget that can be asked for it is one with a name. The
		 * toggle is named on the same terms - a section that starts shut has to be openable by the
		 * one step that asks for it, or the fields behind it are unmeasurable. */
		tracksSection->setObjectName(QStringLiteral("destTracks_") + QString::fromStdString(id));
		detailsLayout->addWidget(tracksSection);
		registerCardSection(tracksSection, true);
		auto costForm = new QFormLayout;
		costForm->setContentsMargins(0, 0, 0, 0);
		costForm->setHorizontalSpacing(10);
		costForm->setLabelAlignment(Qt::AlignLeft | Qt::AlignTop);
		costForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
		auto tracksTableLayout = new QVBoxLayout;
		tracksTableLayout->setContentsMargins(0, 0, 0, 0);
		tracksTableLayout->setSpacing(6);
		tracksSection->bodyLayout()->addLayout(tracksTableLayout);

		/* The multi-track line, beside the tracks it qualifies. Extra audio and video
		 * tracks are the endpoint's own support - a plain RTMP/SRT/RIST connection carries what the card
		 * references, and the GoLive API is a different thing: the provider's settings request and the
		 * temporary key it hands back. The line states the requirement and blocks nothing. */
		auto trackInfo = SecondaryLabel(QString());
		trackInfo->setObjectName("destTrackInfo_" + QString::fromStdString(dest.id));
		trackInfo->setWordWrap(true);
		costForm->addRow(trackInfo);
		auto bandwidthRow = SecondaryLabel(QString());
		/* Named for the probe (AGENTS 8 rule 4): the cost a case scores is the row's number, and only a
		 * named widget can be asked for it. */
		bandwidthRow->setObjectName("destBandwidthRow_" + QString::fromStdString(dest.id));
		costForm->addRow(bandwidthRow);

		/* One closure answers "what does this card say it costs", reading the model rather than the
		 * widgets: the row inside the section, the section's header line and the block's own line are all
		 * written from the same numbers, so they cannot disagree. The block's line also carries where the
		 * stream goes, which the endpoint editor restates as its fields change - and neither of the two
		 * rebuilds the card, because a rebuild would throw away a half-typed stream key. */
		auto restate_card = [this, id = dest.id, summary, bandwidthRow, trackInfo]() {
			/* The ladder is read first, once: its header segment, its open-card row, its
			 * per-rendition details and its **sums** all come off one document, and the sums are the
			 * card's cost wherever a ladder owns the connection. */
			QString ladderHeader, ladderRowText, ladderDetails;
			long long ladderVideo = 0, ladderAudio = 0;
			DestinationLadderState(id, ladderHeader, ladderRowText, ladderDetails, ladderVideo,
					       ladderAudio);

			auto bandwidth = destinationEdits.bitrateFor(id);
			ApplyLadderCost(bandwidth, ladderVideo, ladderAudio);

			QString bandwidthText;
			QString totalText;

			if (bandwidth.videoKbps == 0 && bandwidth.audioKbps == 0) {
				bandwidthText = QTStr("Basic.Settings.Stream.Destinations.Bitrate.None");
			} else {
				bandwidthText = QTStr("Basic.Settings.Stream.Destinations.Bitrate.Value")
							.arg(bandwidth.videoKbps)
							.arg(bandwidth.audioKbps)
							.arg(bandwidth.videoKbps + bandwidth.audioKbps);
				/* Which encodes the number is, said once, in the same order the numbers are
				 * read: the provider's ladder, then the defs this card references, then the two
				 * legacy marks. A VBR encode is counted at its ceiling, so the line says the
				 * rate the connection can reach - the mark is what tells a target-sum and a
				 * peak-sum apart when the numbers are the same. */
				if (ladderVideo > 0)
					bandwidthText += QTStr("Basic.Settings.Stream.Destinations.Bitrate.LadderCost");
				else if (bandwidth.owns_encodes)
					bandwidthText += QTStr("Basic.Settings.Stream.Destinations.Bitrate.DefCost");
				else if (bandwidth.own_encoder)
					bandwidthText += QTStr("Basic.Settings.Stream.Destinations.Bitrate.OwnVideo");
				else if (bandwidth.shared_video)
					bandwidthText +=
						QTStr("Basic.Settings.Stream.Destinations.Bitrate.SharedVideo");

				totalText = QString("%1 kbps").arg(bandwidth.videoKbps + bandwidth.audioKbps);
			}

			bandwidthRow->setText(bandwidthText);

			/* The multi-track line, read from the same place as the cost above: a destination that names
			 * no tracks of its own uploads the one shared video encoder, and the audio is the profile's
			 * selected mixes (+ the VOD copy on a service that takes one). Only more than one of a kind
			 * is worth saying out loud, and saying it is all this does - no track is ever removed,
			 * refused, or greyed out over it. */
			const int video_tracks = static_cast<int>(
				destinationEdits.videoTrackCount(id, MultitrackVideoDeveloperModeEnabled()));
			const int audio_tracks = destinationEdits.streamingAudioTrackCount(id);
			if (video_tracks > 1 || audio_tracks > 1) {
				QString info_text = QTStr("Basic.Settings.Stream.Destinations.Tracks.MultiInfo")
							    .arg(video_tracks)
							    .arg(audio_tracks);
				/* An endpoint that negotiates one audio section (WHIP) has nowhere to put a
				 * second mix, so the card states what will actually go up. Stating it is all this
				 * does: no mix is removed, refused, greyed out, or blocked over it (AGENTS 3e). */
				if (audio_tracks > 1 && !destinationEdits.allowsMultiTrackAudio(id))
					info_text +=
						QTStr("Basic.Settings.Stream.Destinations.Tracks.SingleAudioEndpoint");
				trackInfo->setText(info_text);
			} else {
				trackInfo->clear();
			}

			/* The visibility half waits for a parent: this label lives in `costForm`, an uninstalled
			 * QFormLayout that reaches the section body only after the row builders below it, and
			 * show() on a parentless widget opens a top-level window - the untitled ~0.1 s flash at
			 * open, native-destroyed when the form is installed and the label re-parented. Pre-install
			 * the state rides on the label's own default (installed visible when the text branch ran,
			 * the else branch's hide() flag surviving the re-parent); post-install both transitions
			 * are the label's. */
			if (trackInfo->parentWidget() != nullptr)
				trackInfo->setVisible(video_tracks > 1 || audio_tracks > 1);

			/* The card is named **once**: the destination's name is the bold title at the head of the
			 * row, so the summary does not also print the internal id the user never typed - and the
			 * endpoint is stated bare, without "its own:", because the card's question is where the
			 * stream goes and which file the values came from is the import's business (the user's
			 * call of 2026-12-01, which also dropped the duplicate cost below). */
			QString headerText = DestinationEndpointSummary(id);
			if (!totalText.isEmpty())
				headerText += " \xE2\x80\xA2 " + totalText;
			/* The ladder joins the line it belongs to, with its **count** only. The provider's cost is
			 * not appended: the card's own number above is the one cost on the line, and the full
			 * ladder sentence - both sums, the provider's config id, the renditions with the settings
			 * the encoder receives - is the row the open card carries (destMtvNote_<id>), which exists
			 * exactly on the cards that ask. */
			/* The ladder was read at the head of this closure, where its sums became the card's
			 * cost; only its track count joins this line. */
			if (!ladderHeader.isEmpty())
				headerText += " \xE2\x80\xA2 " + ladderHeader;
			/* The encoder clause is off this line (the user's call of 2026-12-01). It named the def of a
			 * card's **first** video slot, and a card whose ladder owns the tracks names no slot of its
			 * own - so over a three-rendition ladder the line read "video: the profile's shared stream
			 * encoder, 8000 kb/s", which is the fallback that connection does not use. A sentence true
			 * of the fallback and read as the plan is worse than no sentence: the encode a card uploads
			 * is on the open card, where the picker's head item, the def line under it, the tracks
			 * section's "N encodes of its own" and the definitions pane's usage list all say it. */
			summary->setFullText(headerText);

			UpdateDestinationsTotal();
		};
		restate_card();

		/* What encodes this destination's video is answered by the reference alone. The card used to ask
		 * the same question twice - a tick that opted out of the shared encode and a bitrate box beside it -
		 * and both were retired on 2026-12-15: the engine never read the tick (a card's video always came
		 * from its definition list, AGENTS 9.13), so the box stated a decision the wire ignored.
		 *
		 * U1: a card that references a def in the pool edits the def itself - its label, its codec, the
		 * plugin's own settings fields - because what reaches the wire is the def's bytes, not a number on
		 * the card. The legacy [Stream-<id>] VideoBitrateOverride/VideoBitrate pair survives only as the
		 * seed of a definition made from an old profile (migrateVideoBitrateOverrides, and the button
		 * below), never as a field. */

		const EncoderRefs destRefs = destinations.encoderRefs(dest.id);
		const bool hasVideoRefs = destRefs.present && !destRefs.video.empty();
		const EncoderDef *referencedDef = nullptr;
		if (hasVideoRefs) {
			const EncoderPool &pool = destinationEdits.encoderPool();
			if (pool.usable())
				referencedDef = pool.find(destRefs.video.front());
		}

		/* The row that carries the button making the private definition. It used to hold the own-encoder
		 * tick on the left and this button on the right, and it keeps its name after the tick went: the
		 * decision it states is still "what encodes this card", and the probe addresses the row by it.
		 * The button was a row of its own once, stretched across the card - a card-wide primary button
		 * reads as a progress bar, and it costs the page a row of height it has a measured budget for. */
		auto ownRow = new QWidget;
		ownRow->setObjectName("destOwnEncRow_" + QString::fromStdString(dest.id));
		auto ownRowLayout = new QHBoxLayout(ownRow);
		ownRowLayout->setContentsMargins(0, 0, 0, 0);
		ownRowLayout->setSpacing(8);

		ownRowLayout->addStretch(1);
		tracksSection->bodyLayout()->addWidget(ownRow);

		if (hasVideoRefs) {
			/* The card no longer carries a second encoder form for the definition its first video
			 * slot names. The per-slot panel under each track row edits exactly that definition -
			 * its codec, its size, its frame rate, the plugin's own fields, and the reuse/copy
			 * answer - and the definitions pane edits it from the pool side (AGENTS 9.13: one
			 * definition, one set of fields, one mechanism). What the card still says is what the
			 * pool cannot give. */
			if (!referencedDef) {
				auto refsProblem = SecondaryLabel(
					QTStr("Basic.Settings.Stream.Destinations.Encoder.RefsUnresolved"));
				tracksSection->bodyLayout()->addWidget(refsProblem);
			}
		} else {

			/* The missing half of per-destination encoders: a card that follows the profile can take an
			 * encoder of its own - a private def seeded from what the profile streams with, so the first
			 * thing it encodes is exactly what it encoded before, and every field of it is editable from
			 * here on. The reference is what the engine reads (U1) - the card has offered no second way to
			 * name an encoder since the own-encoder tick was retired (2026-12-15).
			 *
			 * The button is inline on the card: the answer to "what encodes this" and the editing of
			 * that answer are the same square inches of the same page. */
			auto ownDefButton = new QPushButton(QTStr("Basic.Settings.Stream.Destinations.Encoder.UseOwn"));
			ownDefButton->setObjectName("destOwnDef_" + QString::fromStdString(dest.id));
			ownDefButton->setToolTip(QTStr("Basic.Settings.Stream.Destinations.Encoder.UseOwn.ToolTip"));
			/* The own-encoder row, on its right: the tick that used to sit left of it is retired, so this
			 * button is the whole of the decision the row states. */
			ownRowLayout->addWidget(ownDefButton);

			connect(ownDefButton, &QPushButton::clicked, this, [this, id, name = dest.name]() {
				EncoderPool &pool = destinationEdits.encoderPool();
				const auto policy = destinationEdits.videoBitratePolicy(id);
				std::string newId;
				if (!pool.usable() ||
				    !createPrivateVideoDef(destinationEdits, name, policy.overridden ? policy.kbps : 0,
							   &newId)) {
					blog(LOG_WARNING,
					     "Cannot give streaming destination '%s' its own encoder "
					     "def: the profile has no stream encoder to seed it from",
					     id.c_str());
					return;
				}
				destinationEdits.setEncoderVideoRefs(id, {newId});
				blog(LOG_INFO, "gave streaming destination '%s' its own encoder def (id %s)",
				     id.c_str(), newId.c_str());
				/* Staged, not written: Apply is what writes encoders.json (invariant 8), and the
				 * rebuild this triggers moves the card to the def branch, where the fields are. */
				MarkDestinationsChanged();
			});
		}

		/* The track table - B11's UI half, and the rendition picker of B3: every video slot of this
		 * connection in wire order, each one naming the pool def that feeds it, the card's fetched
		 * renditions as the list, and the chosen rendition's own encoder settings below the row. The engine
		 * reads exactly this list (stream_encoder_<id>.json: array position is the slot), and this is the
		 * surface that closes the gap the checkbox tooltip named - "giving it back the shared encoder needs
		 * the reference removed, which this page does not offer" - the head entry is that removal.
		 *
		 * It is a section of the card, directly under Service (2026-11-23): the tracks a connection carries
		 * belong to the endpoint the card describes, not to the bitrate branch. Rows are editable pickers,
		 * not labels beside a remove button, and every widget carries an object name (AGENTS 8: the names
		 * are the addressing scheme), so t51 drives and asserts them with the probe's combo:/click: verbs.
		 *
		 * Every change goes through RestateDestinationTracks(): the table lays its own rows out again
		 * and the card restates its cost, counts and header line from the staged model. It does not call
		 * MarkDestinationsChanged(): that deferred page rebuild collapses the card the user is editing, so
		 * rows vanish mid-edit, and it destroys the widgets the next probe step addresses - the open defect
		 * recorded in scratch/plan/SLICE5-MTV-LOOK.md. Apply is what writes the file (invariant 8). */

		{
			const QString qid = QString::fromStdString(dest.id);
			const QString pickPrefix = QStringLiteral("destTrackPick_") + qid + QStringLiteral("_");

			DestinationTrackTable &table = destinationTrackTables[dest.id];
			table.section = tracksSection;
			table.restate = [restate_card]() {
				restate_card();
			};

			table.rebuild = [this, id = dest.id, qid, pickPrefix, tracksSection, tracksTableLayout]() {
				/* Only the table's own layout is emptied here: the rows the section carries below the table
				 * (the ladder's answer, the encoder rows, the cost sentence) live in the section body,
				 * and deleting every widget the section holds would take them with them. */
				QLayout *body = tracksTableLayout;
				while (QLayoutItem *item = body->takeAt(0)) {
					if (QWidget *w = item->widget())
						RemoveWidgetForDeletion(w);
					delete item;
				}
				/* The headroom rows the panels below register are dropped when their widget is
				 * gone; the list is not cleared, because a card's encoder-fields row outlives a rows
				 * rebuild and would then stop following the definition it reads (AGENTS 8 rule 3,
				 * and PruneDeadHeadroomRows beside the registrar). */
				PruneDeadHeadroomRows(destinationTrackTables[id].headroomRows);
				const EncoderRefs refs = destinationEdits.encoderRefs(id);
				const EncoderPool &pool = destinationEdits.encoderPool();
				const bool usable_pool = pool.usable();

				/* The video picker is this card's **rendition list**. The rows a fetch staged are pool
				 * defs (B2), so the list is the provider's ladder in the provider's order, and the head
				 * entry - the text the control shows while it is shut - names every rendition of this
				 * card in one line: "all renditions: 2560x1440@60 + 1920x1080@60". The head is also
				 * the state of "no rendition chosen", which is how a card gets the profile's one
				 * encode back: §9.13's rule that the entry is the slot's removal, never a hole in the
				 * list. The pool's remaining video defs follow, so a def made by hand in the
				 * definitions pane stays reachable; nothing is filtered by protocol (E9), and a codec
				 * that only writes local files is stated by the note under the rows. */
				const std::vector<std::string> rendition_defs = DestinationRenditionDefs(id);
				auto picker = [&](const char *kind, size_t slot, const std::string &current,
						  bool is_video, bool head_selectable = true) {
					auto pick = new QComboBox;
					/* The name's tail is the kind's first letter and the slot: _v0, _a1. Rows, delimiters
					 * and pickers share that tail so one scheme addresses a slot (t51's combo: step is
					 * what proved the two had drifted - the rows said _v1, this said _video1). */
					pick->setObjectName(pickPrefix + QString(QChar(*kind)) + QString::number(slot));
					/* A video track names a **real encode** (the user's call of 2026-12-01, made looking at
					 * three cards that all own their encoders: "it is still very unclear to me why those two
					 * entries exist even though they are not used by any destination"). Two of them named the
					 * profile's own stream encoder here: the pool's alias def in the list, and - on a card
					 * with no renditions - the head entry "(the profile's shared encoder)". Neither is a track
					 * of a card. The profile's encoder is what a **connection** with no video track encodes
					 * with, what the recorder's "same as stream" takes, and what a ladder that cannot be
					 * fetched falls back to (AGENTS 9.13's floor); the card says that in its own line, and the
					 * definitions pane keeps the one row that edits it. The head entry that stays names a **state**, never an
					 * encode: the card's rendition set ("all renditions: 2160p60, 1440p60") where it fetched a
					 * ladder, and what the connection does where it did not. A slot leaves the list through its
					 * row's button, and stored references to the alias become real defs on load
					 * (`migrateProfileAliasRefs`), so no legacy path is left behind. */
					const QString summary = is_video ? DestinationRenditionSummary(id) : QString();
					if (is_video) {
						/* The head is the slot's **name-nothing** state and its data is empty, which
						 * is what removes the slot from the list (AGENTS 9.13). A card that fetched a
						 * ladder names its rendition set there; a card that has none states what its
						 * connection waits for a definition of its own: the profile's stream encoder is a
						 * seed, never a track, and no connection is fed by it (AGENTS 9.13). The entry is
						 * greyed on the only video row, where a card must keep one track. */
						pick->addItem(
							summary.isEmpty()
								? QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks"
									".UnnamedHead")
								: summary,
							QString());
						pick->setItemData(
							0,
							QTStr(summary.isEmpty()
								      ? "Basic.Settings.Stream.Destinations.Encoder"
									".Tracks.UnnamedHeadHint"
								      : "Basic.Settings.Stream.Destinations.Encoder"
									".Tracks.RenditionHeadHint"),
							Qt::ToolTipRole);
					}
					if (!head_selectable)
						DisableComboHead(pick);

					for (const std::string &rid : rendition_defs) {
						const EncoderDef *def = pool.find(rid);
						if (def)
							pick->addItem(DestinationEncodeLine(
									      *def, DestinationSharedByCards(*def)),
								      QString::fromStdString(rid));
					}
					if (is_video) {
						/* Destination-scoped (the user's Option B of 2026-12-18): the video
						 * picker lists THIS destination's tracks and nothing else - the
						 * provider's renditions above, plus the definitions this card's own
						 * slots name. The loop this replaced walked the whole pool, so every
						 * card offered every other card's encoder and the recorder's - the
						 * pollution the user objected to. An added slot already carries a
						 * definition of its own (CreateTrackEncoderDef), and the picker no
						 * longer re-points a slot (it is a view now, see the row's connect),
						 * so scoping the list here loses nothing the card can reach. */
						for (const std::string &did : refs.video) {
							const EncoderDef *def = pool.find(did);
							if (!def || def->kind != QLatin1String(kind))
								continue;
							if (std::find(rendition_defs.begin(), rendition_defs.end(),
								      did) != rendition_defs.end())
								continue;
							pick->addItem(DestinationEncodeLine(
									      *def, DestinationSharedByCards(*def)),
								      QString::fromStdString(did));
						}
					} else {
						for (const EncoderDef &def : pool.defs()) {
							if (def.kind != QLatin1String(kind))
								continue;
							if (std::find(rendition_defs.begin(), rendition_defs.end(),
								      def.id) != rendition_defs.end())
								continue;
							pick->addItem(defDisplayName(def),
								      QString::fromStdString(def.id));
						}
					}
					const int at = pick->findData(QString::fromStdString(current));
					/* The head item is the only one whose data is empty - that is how the fill and the
					 * restatement tell it from a def. */
					const bool has_head = pick->count() > 0 &&
							      pick->itemData(0).toString().isEmpty();
					/* Setting the initial selection is not an edit: the picker is filled before it is
					 * connected, so a card built from the model cannot run the stage path for a change
					 * nobody made. A slot that names nothing and has no head entry to show reads **blank**,
					 * not the first def of the list: a control showing a def the slot does not name is a lie
					 * (AGENTS 9.13 - the entry is the slot's removal, never a hole). */
					pick->setCurrentIndex(at >= 0 ? at : (has_head ? 0 : -1));
					/* The item texts are long - "all renditions: 2560x1440@60 + 1920x1080@60",
					 * "twitch_test 1440p60 NVENC HEVC CBR 9 Mb/s" - and a QComboBox grows to fit its items,
					 * which would push the card past the dialog edge (the measured WIDE failure mode of
					 * t42). Bound the control; the popup shows the whole line. */
					pick->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
					pick->setMinimumContentsLength(18);
					pick->setEnabled(usable_pool && pick->count() > (has_head ? 1 : 0));
					return pick;
				};

				/* One row per video slot the card OWNS, and always at least one - also under an
				 * armed ladder. That last clause is the user's call of 2026-12-14, reversing the shape of
				 * 2026-12-13, which showed no row at all when the ladder carried the video. Two
				 * profiles of one build then rendered a different Tracks section and the reason was
				 * a file, not a rule: a card whose reference list held a definition got the picker and
				 * a Go-Live card whose list was empty got nothing, so the real profile looked broken
				 * next to the review profile (measured 2026-12-14: stream_encoder_twitch.json
				 * present in one profile, absent in the other, one binary).
				 *
				 * What the row IS, so it is not the AGENTS 9.14 lie the 2026-12-13 shape was
				 * written to avoid: the ladder path attaches one encoder per rendition (SetupStreaming ->
				 * PrepareMultitrackSession) and never reads this list, so under an armed ladder the
				 * definition named here is the encode of the card for the routes that DO read it - the
				 * Go-Live tick off on the card, or no provider address to ask. Where an address is armed, a provider that stays silent through the retries
				 * refuses the connection outright - the plain-settings fallback that used to answer there was removed on
				 * the user's call of 2026-12-17, so this track never carries a refused ladder's stream.
				 * The note under these rows says exactly that, and
				 * StreamingDestinations::encoderUse counts the entry so the row and the deletability
				 * of the definition it names cannot disagree.
				 *
				 * The head entry therefore stays selectable under a ladder - a card may own nothing
				 * while the renditions still upload - and every guard below tests refs.video, the entries
				 * that exist, and never this row count. */
				/* The route follows the DECISION, not the answer: a ticked card whose endpoint has a
				 * ladder to ask is a Go-Live card while the request is on the wire, and a card that keeps
				 * offering Add / Remove Video Track over the profile's seeded definition in that moment
				 * states a shape the session will refuse (providerLadderOwnsVideoRoute's declaration owns
				 * the measurement and why the seeded reference itself still waits for renditions). */
				const bool ladder_arms_video = destinationEdits.providerLadderOwnsVideoRoute(
					id, MultitrackVideoDeveloperModeEnabled());
				/* Record the route this layout was built for, from the one read that also
				 * decides whether the two authoring buttons exist, so the number and the widgets cannot
				 * disagree. RestateDestinationTrackAuthoring() re-runs this rebuild only when it moves:
				 * the endpoint fields reach a ladder restatement on every keystroke, and the section must
				 * not come down for a route that did not change (AGENTS 9.12). Construction is not a
				 * transition, so the state is written here by hand rather than left to a signal that
				 * never fires for it (AGENTS 9.19). */
				destinationTrackTables[id].authoring_route = ladder_arms_video ? 1 : 0;

				/* The last video row's layout: the "Add Video Track" button is added to it in
				 * the add-bar pass below, so it lands directly right of the dropdown (the
				 * user's order of 2026-12-18: [dropdown] [Add Video Track] [Remove Video
				 * Track]). */
				QHBoxLayout *videoRowLayout = nullptr;
				const size_t video_slots = std::max<size_t>(1, refs.video.size());
				for (size_t slot = 0; slot < video_slots; slot++) {
					auto row = new QWidget;
					row->setObjectName(QStringLiteral("destTrackRow_") + qid + QLatin1String("_v") +
							   QString::number(slot));
					auto h = new QHBoxLayout(row);
					h->setContentsMargins(0, 0, 0, 0);
					h->setSpacing(8);
					/* "Video tracks", the user's wording of 2026-11-23, and the same words for every
					 * slot: the row's subject is the tracks of this connection, not a numbered
					 * encoder. A second slot is "Video tracks 2" so the two rows stay tellable apart
					 * (and the wire position is the number the engine uses). */
					h->addWidget(new QLabel(
						slot == 0
							? QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks"
								".VideoOne")
							: QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks.Video")
								  .arg(int(slot + 1))));
					const std::string current = slot < refs.video.size() ? refs.video[slot]
											     : std::string();
					/* Remember this row (the loop's last row wins) so the card's single "Add
					 * Video Track" button can be inserted between the dropdown and the Remove
					 * in the add-bar pass below (index 2 of [label][dropdown][Remove]). */
					videoRowLayout = h;
					/* Which definition this row SHOWS: the slot's own, or the rendition the person had the
					 * picker on when they moved it (the table's `previewed` - a view the model carries
					 * nowhere). Restoring it here is what keeps every rebuild - the Add/Remove buttons, a
					 * route that moved, a ladder that arrived - inside the track they are working on instead
					 * of dropping them onto the head entry that lists all of them (the report of
					 * 2026-12-21). A memory taken against a definition the slot no longer names is stale,
					 * and the model wins: the reference file is the wire (AGENTS 9.13), a remembered view is
					 * not, and neither is ever staged (Option B: the picker is a view, Apply does not light). */
					std::string shown_def = current;
					bool shown_head = false;
					if (auto t = destinationTrackTables.find(id);
					    t != destinationTrackTables.end()) {
						const auto pv = t->second.previewed.find(slot);
						if (pv != t->second.previewed.end() && pv->second.slot_def == current) {
							if (pv->second.head)
								shown_head = true;
							else if (!pv->second.shown.empty())
								shown_def = pv->second.shown;
						}
					}
					/* The head entry's data is empty, and an empty `current` is exactly how the fill below
					 * chooses it - so a remembered head needs nothing more than clearing the def. */
					if (shown_head)
						shown_def.clear();
					auto pick = picker("video", slot, shown_def, true,
							   refs.video.size() > 1 || ladder_arms_video);
					h->addWidget(pick, 1);
					/* Option B (the user's 2026-12-18): the video picker no longer stages. Its
					 * currentIndexChanged handler is installed below the detail host exists, so
					 * moving it only re-renders the settings panel for the selected track and
					 * touches neither the model nor the page's dirty flag - Add/Remove own the
					 * track set, the panel's fields own the edit. See the connect after
					 * BuildDestinationTrackSettings. */
					/* Every slot's row can leave the list. The way out of a video track used to be the
					 * picker's head entry, and that entry named the profile's own stream encoder - not a
					 * track of this card. Slot one's button therefore empties the list, and the card's own
					 * line says what a connection with no video track encodes with (AGENTS 9.13). It is
					 * offered only when there is a slot to remove, so a press never answers nothing.
					 *
					 * And it is offered only on the route that reads the list (the user's call of
					 * 2026-12-18): under an armed ladder the session attaches one encoder per provider
					 * rendition and never consults EncoderRefs::video, so removing an entry there deleted a
					 * reference the stream ignored while the row it belonged to stayed on screen - a
					 * control whose every answer was "the ladder says no" (AGENTS 9.2). Built, hidden -
					 * never absent - so the ladder arriving or leaving restates the card without a
					 * rebuild of the section (AGENTS 9.12). */
					if ((slot > 0 || slot < refs.video.size()) && !ladder_arms_video) {
						auto del = new QPushButton(
							slot > 0
								? QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks.Remove")
								: QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks.RemoveVideoOne"));
						del->setObjectName(QStringLiteral("destTrackDel_") + qid +
								   QLatin1String("_v") + QString::number(slot));
						/* The floor is the wire, not the list: taking the only own definition away is
						 * refused when nothing else carries the video, because the resolver then refuses the
						 * connection (AGENTS 9.13). The ladder state is not tested here any more - this
						 * button is not built at all under an armed ladder (above), so on the route that
						 * shows it the list IS the wire. Stated on the button rather than hidden, so the row
						 * does not read as broken and the rule is readable (AGENTS 9.2). */
						if (refs.video.size() <= 1) {
							del->setEnabled(false);
							del->setToolTip(
								QTStr("Basic.Settings.Stream.Destinations.Encoder"
								      ".Tracks.RemoveLastHint"));
						}
						connect(del, &QPushButton::clicked, this, [this, id, slot]() {
							EncoderRefs r = destinationEdits.encoderRefs(id);
							if (slot < r.video.size()) {
								r.video.erase(r.video.begin() + long(slot));
								if (r.video.empty() &&
								    destinationEdits.ladderVideoTrackCount(
									    id,
									    MultitrackVideoDeveloperModeEnabled()) == 0)
									return; /* belt: a connection keeps a video track of its own, or its ladder's */
								destinationEdits.setEncoderVideoRefs(id, r.video);
								RestateDestinationTracks(id);
							}
						});
						h->addWidget(del);
					}
					body->addWidget(row);

					/* The settings of the rendition this slot names, in the row's own host below it
					 * (the user's request of 2026-11-23: opening the list and picking a rendition
					 * shows that rendition's encoder settings). Rebuilt from the model on every
					 * restatement, and hidden when the slot names nothing - the widget is the state
					 * (AGENTS 9.2). */
					auto detail = new QWidget;
					const QString detail_prefix = QStringLiteral("destTrackDetail_") + qid +
								      QLatin1String("_v") + QString::number(slot);
					detail->setObjectName(detail_prefix);
					auto detail_layout = new QVBoxLayout(detail);
					detail_layout->setContentsMargins(12, 0, 0, 0);
					detail_layout->setSpacing(4);
					body->addWidget(detail);
					BuildDestinationTrackSettings(detail, detail_layout, pick, detail_prefix, id,
								      shown_def == current ? slot : kRenditionSlot,
								      shown_def);
					/* The view-only handler of Option B (the user's 2026-12-18). Moving the picker
					 * is a VIEW, not an edit: it rebuilds this row's settings panel for the track now
					 * selected and stages nothing - no setEncoderVideoRefs, no TouchDestinations - so
					 * Apply does not light for a selection (the request: "dropdown selection does not
					 * enable Apply"). The definition the panel edits is the definition it shows: the
					 * slot's own def while the picker still names it (so the reuse/copy answer and the
					 * fan-out offer behave), else the named definition through the rendition path
					 * (kRenditionSlot) - so previewing another track cannot quietly edit a different
					 * one, which is the AGENTS 9.14 lie this avoids. The controls inside connect only
					 * after their initial fill, so a fresh panel dirties on construction. */
					const std::string slot_def = current;
					connect(pick, &QComboBox::currentIndexChanged, this,
						[this, id, slot, pick, detail, detail_layout, detail_prefix,
						 slot_def](int) {
							const QString data = pick->currentData().toString();
							const std::string shown = data.isEmpty() ? std::string()
												 : data.toStdString();
							/* The one place this view is learned, so the row's rebuild can put the person
							 * back on the rendition they were reading instead of onto the head entry that lists
							 * them all (the table's `previewed`, and the report of 2026-12-21). Recorded
							 * against the slot's own definition, so a reference moved underneath it
							 * invalidates the memory and the model wins (AGENTS 9.13). */
							if (auto t = destinationTrackTables.find(id);
							    t != destinationTrackTables.end())
								t->second.previewed[slot] =
									DestinationTrackTable::ShownRendition{
										slot_def, shown, shown.empty()};
							while (QLayoutItem *item = detail_layout->takeAt(0)) {
								if (QWidget *w = item->widget())
									RemoveWidgetForDeletion(w);
								delete item;
							}
							const size_t edit_slot = (shown == slot_def) ? slot
												     : kRenditionSlot;
							BuildDestinationTrackSettings(detail, detail_layout, pick,
										      detail_prefix, id, edit_slot,
										      shown);
						});
				}

				/* Which of the two lists reaches the wire, spoken on the card (AGENTS 9.14: a
				 * field the user edits is a promise the engine keeps, and where the engine answers
				 * differently the card says so instead of letting the row read as the stream). Under an
				 * armed ladder the rendition rows below are what upload; a definition named by the
				 * card's own row is the encode of the card on the routes that read the slot list. Shown
				 * only when both are true at once: with no definition of its own the card tells no
				 * lie, and with no ladder the row simply is the stream.
				 *
				 * No apostrophe in the value - the probe prints field values quoted with ' (AGENTS 8
				 * rule 9), and a case asserts this line by its object name. */
				if (ladder_arms_video) {
					auto ladderNote = SecondaryLabel(QTStr("Basic.Settings.Stream.Destinations"
									       ".Encoder.Tracks.LadderOwnNote"));
					ladderNote->setObjectName(QStringLiteral("destTrackLadderNote_") + qid);
					ladderNote->setWordWrap(true);
					body->addWidget(ladderNote);
				}

				/* The provider's renditions carry **no rows of their own** - the user's call of 2026-12-14,
				 * reversing what round 186 restored the same day (`5b3a51f73`, the
				 * `destTrackRow_<id>_r<n>` loop). What the card offers is the round-28q interaction
				 * instead: the one `Video tracks` row above, whose picker lists every rendition, and the
				 * encoder settings of the rendition that picker holds in the detail host under it.
				 *
				 * Why the rows went: they displayed tracks the person cannot act on - no picker, no
				 * Remove, so every answer either control could give was "the ladder says no" (AGENTS
				 * 9.2) - and they showed all of them at once while the dropdown named one, which
				 * read as the card ignoring the choice. The upload is unchanged: the session still
				 * attaches one encoder per rendition, which is what the summary line counts and the note
				 * above states.
				 *
				 * The cost the user accepted with that: a rendition the picker does not hold has no size,
				 * frame-rate or scaler box on the card. Its stored claim is untouched, so an
				 * override made earlier still applies (`MultitrackVideoOutput.cpp`,
				 * `ladder_override_for`), and the encoder-definitions pane still lists the rendition. */

				for (size_t slot = 0; slot < refs.audio.size(); slot++) {
					auto row = new QWidget;
					row->setObjectName(QStringLiteral("destTrackRow_") + qid + QLatin1String("_a") +
							   QString::number(slot));
					auto h = new QHBoxLayout(row);
					h->setContentsMargins(0, 0, 0, 0);
					h->setSpacing(8);
					h->addWidget(new QLabel(
						QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks.Audio")
							.arg(int(slot + 1))));
					auto pick = picker("audio", slot, refs.audio[slot], false);
					h->addWidget(pick, 1);
					connect(pick, &QComboBox::currentIndexChanged, this,
						[this, id](int) { StageDestinationTrackRows(id); });
					auto del = new QPushButton(
						QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks.Remove"));
					del->setObjectName(QStringLiteral("destTrackDel_") + qid + QLatin1String("_a") +
							   QString::number(slot));
					connect(del, &QPushButton::clicked, this, [this, id, slot]() {
						EncoderRefs r = destinationEdits.encoderRefs(id);
						if (slot < r.audio.size()) {
							r.audio.erase(r.audio.begin() + long(slot));
							destinationEdits.setEncoderAudioRefs(id, r.audio);
							RestateDestinationTracks(id);
						}
					});
					h->addWidget(del);
					body->addWidget(row);
				}
				/* The audio rows above are the way OUT of a reference file this OBS could not
				 * read - the load pass leaves such a file alone rather than guess at it, so those stale
				 * entries stay listed and stay removable (AGENTS 9.11: a control is deleted, the escape
				 * from what it stored is not). No streaming card ADDS one any more. */
				auto addBar = new QWidget;
				addBar->setObjectName(QStringLiteral("destTrackAddBar_") + qid);
				auto addH = new QHBoxLayout(addBar);
				addH->setContentsMargins(0, 0, 0, 0);
				addH->setSpacing(6);
				/* "Add audio track" is gone from the streaming card on every route (the user's call of
				 * 2026-12-18, after the audit that asked what the click actually changed): a streaming
				 * connection's audio comes from the card's selected MIXES through AttachStreamEncoders, or
				 * from the provider document through create_audio_encoders - never from EncoderRefs::audio,
				 * so the button added a row that named no encoder the wire carried, inflated the card's
				 * cost line, and let EncoderPool::resolve() refuse the connection over an id whose track was
				 * never attached. The mixes row is where audio is authored, and the endpoint's own capability
				 * is stated there (AGENTS 3e's one owner, protocolAllowsMultiTrackAudio). The reference list
				 * is swept on load with the button (AGENTS 9.5). Recording cards keep theirs:
				 * PrepareExtraRecording really does create one audio encoder per def it names. */
				/* Parented at construction, and the reason is a window, not ownership: `setVisible` runs while this button
			 * has **no parent yet** - it is placed in the video row's layout 35 lines down - and showing a
			 * parentless widget shows *that widget's window*. Measured from outside the process on 2026-12-23
			 * (the census: a 129x60 top-level titled `obs64`, alive 100 ms) and named from inside by the
			 * probe's top-level witness: `SHOW class='QPushButton' obj='destTrackAddVideo_twitch' qparent='-'`,
			 * 656 ms before the dialog's own HWND existed - the small black window the user reported as soon as
			 * Settings is pressed. Parented, the same `setVisible` only sets a flag on a child of the dialog,
			 * and `insertWidget` below reparents it into the row exactly as before. AGENTS 9.19 says the visible
			 * state is written by hand because construction is not a transition; the hand must not be writing to
			 * a window while it does. */
				auto addVideo = new QPushButton(
					QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks.AddVideo"), this);
				addVideo->setObjectName(QStringLiteral("destTrackAddVideo_") + qid);
				addVideo->setEnabled(usable_pool);
				/* The route rule, the same one the row's Remove follows: under an armed ladder the session
				 * attaches one encoder per provider rendition (create_video_encoders, the rendition index is the wire
				 * index) and never reads this card's list, so an added video track would be a row the card
				 * shows and the stream does not upload - AGENTS 9.14's field whose value reaches no consumer.
				 * The tracks of a connection are authored on the route that reads them: give the card an RTMP
				 * server of its own, or switch its Go-Live API off, and the two buttons return with the list
				 * they edit. Built, hidden - never absent - so the ladder arriving or leaving restates the
				 * card without rebuilding the section (AGENTS 9.12), and the line under the rows says why. */
				addVideo->setVisible(!ladder_arms_video);
				connect(addVideo, &QPushButton::clicked, this, [this, id]() {
					EncoderRefs r = destinationEdits.encoderRefs(id);
					/* A new track takes an encoder of its own (the user's call of 2026-11-25: "I wanted to
					 * add a destination with a custom encoder and the UI is confusing for that"). The first
					 * version seeded the slot with the pool entry that aliases the profile's stream encoder,
					 * so the click added a row naming an encoder the card cannot edit and a shape it cannot
					 * set - "0x0@0", because the alias carries no claim and the profile's shared encoder runs
					 * at the canvas. The definition is made by the card and named for it, and the fields the
					 * row opens under the picker are the ones the user came to set: encoder, size, rate,
					 * filter. The way back out is the row's own button (2026-12-01), not a picker entry
					 * naming the profile's encoder.
					 *
					 * A track that cannot be made is **not made** (the user's call of 2026-12-01, decision
					 * A). The fallback that seeded the alias, and the one behind it that took any video def
					 * of the pool, are both gone: seeding the alias put the pickable ghost back on the card,
					 * and taking a def at random shares an encode nobody asked to share and moves a bitstream
					 * between connections (AGENTS 9.16). The refusal is spoken in the log, and AGENTS 9.13's
					 * "no hole" rule is kept by never adding the row. */
					const std::string take = CreateTrackEncoderDef(id);
					if (take.empty()) {
						blog(LOG_WARNING,
						     "streaming destination '%s': no video encoder can be created, so no video track was added",
						     id.c_str());
						return;
					}
					r.video.push_back(take);
					destinationEdits.setEncoderVideoRefs(id, r.video);
					RestateDestinationTracks(id);
				});
				/* Round 1 (the user's 2026-12-18 order): the Add Video Track button is NOT on
				 * this bar - it sits directly right of the video-tracks dropdown and left of
				 * that row's Remove, in the row's own layout (index 2: [label][dropdown]
				 * [Add Video Track][Remove Video Track]). */
				if (videoRowLayout)
					videoRowLayout->insertWidget(2, addVideo);
				else
					addH->addWidget(addVideo);
				addH->addStretch();
				body->addWidget(addBar);

				/* The second authoring route for what this connection uploads, and the only one
				 * a card with no provider to ask has: the person hands this card a
				 * GetClientConfiguration answer saved as JSON - or one they wrote by hand in that
				 * shape - and the document becomes the connection's video, one track per
				 * encoder_configurations entry. The first route is the Add button above, which
				 * makes a definition of the card's own; the two are alternatives because the
				 * session has two routes: create_video_encoders walks the document, the plain
				 * branch resolves the card's own list (AGENTS 9.13's one rule per wire).
				 *
				 * Built for EVERY card, shown by StreamingDestinations::isCustomEndpoint in
				 * RestateDestinationLadderImport (AGENTS 9.2): a destination acquires its endpoint
				 * after the page opened, so a row constructed only for a hand-typed endpoint at
				 * build time could never be shown for the one typed next - and the same row on a
				 * provider card is the state that outranked a live GetClientConfiguration request
				 * in the 2026-11-22 session. The key it writes is the one AGENTS 9.11 kept the
				 * reader of when the Stream tab's expert JSON box was retired: the value survived,
				 * the widget never arrived.
				 *
				 * The field is editable rather than a read-out beside a button, on purpose: the
				 * picker is an OS modal the harness cannot drive and a keyboard-only person should
				 * not have to fight, and AGENTS 9.14 asks that a typed field arm its effect at the
				 * commit - editingFinished, not per keystroke, so pasting a long path is one read
				 * of one file. */
				/* Created once per card and parented to the **section body**, not to `body`: `body`
				 * here is tracksTableLayout, the one layout the rebuild closure empties, and a control
				 * that lives in it is destroyed by every route change - which would take the path the
				 * person just typed with it, and re-run its connects on each pass (AGENTS 9.12: what a
				 * rebuild clears is the layout it owns, never a container it shares; the widgets that
				 * outlive a rebuild - the ladder's note, the overlay row - are the section body's). The
				 * registry is the guard: a rebuild finds the row it made before and reuses it, and a page
				 * rebuild that took the card away nulls the QPointers, so the next build makes a new
				 * one (AGENTS 8 rule 3). */
				QWidget *importRow = destinationLadderWidgets[id].import_row;
				QLineEdit *importPath = destinationLadderWidgets[id].import_path;
				QPushButton *importButton = destinationLadderWidgets[id].import_button;
				QPushButton *importClear = destinationLadderWidgets[id].import_clear;
				QLabel *importState = destinationLadderWidgets[id].import_state;

				if (!importRow) {
					importRow = new QWidget;
					importRow->setObjectName(QStringLiteral("destLadderImportRow_") + qid);
					auto importH = new QHBoxLayout(importRow);
					importH->setContentsMargins(0, 0, 0, 0);
					importH->setSpacing(6);

					importPath = new QLineEdit;
					importPath->setObjectName(QStringLiteral("destLadderImportPath_") + qid);
					importPath->setPlaceholderText(QTStr(
						"Basic.Settings.Stream.Destinations.Tracks.LadderImport.PathPlaceholder"));
					importPath->setToolTip(QTStr(
						"Basic.Settings.Stream.Destinations.Tracks.LadderImport.Path.ToolTip"));
					importH->addWidget(importPath, 1);

					importButton = new QPushButton(
						QTStr("Basic.Settings.Stream.Destinations.Tracks.LadderImport.Button"));
					importButton->setObjectName(QStringLiteral("destLadderImportButton_") + qid);
					importButton->setToolTip(QTStr(
						"Basic.Settings.Stream.Destinations.Tracks.LadderImport.Button.ToolTip"));
					importH->addWidget(importButton);

					importClear = new QPushButton(
						QTStr("Basic.Settings.Stream.Destinations.Tracks.LadderImport.Clear"));
					importClear->setObjectName(QStringLiteral("destLadderImportClearButton_") +
								   qid);
					importClear->setToolTip(QTStr(
						"Basic.Settings.Stream.Destinations.Tracks.LadderImport.Clear.ToolTip"));
					importH->addWidget(importClear);

					importState = SecondaryLabel(QString());
					importState->setObjectName(QStringLiteral("destLadderImportState_") + qid);
					importState->setWordWrap(true);

					destinationLadderWidgets[id].import_row = importRow;
					destinationLadderWidgets[id].import_path = importPath;
					destinationLadderWidgets[id].import_button = importButton;
					destinationLadderWidgets[id].import_clear = importClear;
					destinationLadderWidgets[id].import_state = importState;

					connect(importButton, &QPushButton::clicked, this, [this, id, importPath]() {
						/* A cancelled picker writes nothing - not the field, not the model,
						 * not the log (the gate asserts all three). */
						const QString picked = QFileDialog::getOpenFileName(
							this,
							QTStr("Basic.Settings.Stream.Destinations.Tracks.LadderImport.Pick"),
							importPath->text(),
							QTStr("Basic.Settings.Stream.Destinations.Tracks.LadderImport.Filter"));
						if (picked.isEmpty())
							return;
						importPath->setText(picked);
						ImportDestinationLadder(id, picked);
					});
					connect(importClear, &QPushButton::clicked, this, [this, id, importPath]() {
						importPath->clear();
						ClearDestinationLadderImport(id);
					});
					connect(importPath, &QLineEdit::editingFinished, this,
						[this, id, importPath]() {
							ImportDestinationLadder(id, importPath->text());
						});

					tracksSection->bodyLayout()->addWidget(importRow);
					tracksSection->bodyLayout()->addWidget(importState);
				}

				/* Construction is not a transition, and neither is a rebuild that reuses the row
				 * (AGENTS 9.19): the visibility and the verdict are written from the model on every pass,
				 * so a profile that already carries an imported ladder shows it on the first open, when no
				 * signal has fired and no button has been pressed. */
				RestateDestinationLadderImport(id);

				auto note = SecondaryLabel(QString());
				note->setObjectName(QStringLiteral("destTrackNote_") + qid);
				note->setWordWrap(true);
				QString note_text = QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks.PoolNote");
				if (!usable_pool)
					note_text =
						QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks.UnusablePool");
				note->setText(note_text);
				body->addWidget(note);

				/* The cost of the tracks, stated with them: B1's price is the question the click
				 * raises, and a definition no other card names is one encode pass this card pays
				 * for alone. The number rides on the section's line because that is the line a
				 * closed card shows; the bandwidth row says the same fact in words ("on an encoder
				 * of its own"), and the pool's summary of the whole session is the fan-out's
				 * before/after pair (AGENTS 9.16). A def named by two slots of this one card is
				 * counted once - one encode serves both. */
				/* The two numbers on this line are the two numbers of the connection, read from the one
				 * owner of each: videoTrackCount (the greatest of the card's tracks file, its slot list and
				 * its ladder's renditions - AGENTS 9.13) and streamingAudioTrackCount (the profile's selected
				 * mixes, the single-mix floor, plus the VOD copy - the same read as the cost line above and
				 * the probe's audio_tracks=). The section used to print refs.video and refs.audio here, and
				 * the second of those is a list this card may name nothing in: a connection always uploads at
				 * least one audio mix, so "0 audio" stated a wire fact that cannot exist, and a card whose
				 * provider answered with five renditions printed "1 video" under a picker head that listed all
				 * five. Two numbers for one list on one card is the drift 9.14 forbids. */
				const bool developer_mode = MultitrackVideoDeveloperModeEnabled();
				const size_t ladder_video = destinationEdits.ladderVideoTrackCount(id, developer_mode);
				QString summary = QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks.Summary")
							  .arg(static_cast<int>(
								  destinationEdits.videoTrackCount(id, developer_mode)))
							  .arg(destinationEdits.streamingAudioTrackCount(id));
				/* Say which list the number came from. The card's slots and the provider's renditions fill
				 * one wire, and the session obeys the ladder where both exist - so a 5 beside a picker head
				 * that names the provider is a different promise from a 5 the user typed (§9.14). */
				if (ladder_video > 1)
					summary += QStringLiteral(" \xE2\x80\xA2 ") +
						   QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks"
							 ".SummaryLadder");
				std::vector<std::string> counted;
				int own = 0;
				for (const std::string &defId : refs.video) {
					if (std::find(counted.begin(), counted.end(), defId) != counted.end())
						continue;
					counted.push_back(defId);
					if (destinationEdits.encoderUse(defId).cardCount == 1)
						own++;
				}
				if (own == 1)
					summary += QStringLiteral(" \xE2\x80\xA2 ") +
						   QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks"
							 ".SummaryOwnOne");
				else if (own > 1)
					summary += QStringLiteral(" \xE2\x80\xA2 ") +
						   QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks"
							 ".SummaryOwnMany")
							   .arg(own);
				tracksSection->setSummary(summary);
			};
			table.rebuild();
		}

		/* U4: a service that negotiates its own ladder is not hidden any more - the card says what it does
		 * today and names the step that changes it, never a greyed editor that would promise the track table
		 * before the engine can carry it. */
		/* U3: the service's bitrate ceiling is advice, not enforcement (invariant 14). The card prints it
		 * next to the field and the value is encoded as typed - no clamp, no auto-reduce. */
		{
			/* The ladder's rows are built for EVERY card, and their visibility is the restatement's
			 * (RefreshDestinationLadderState). Building them only for a card whose endpoint resolves
			 * today freezes the card at the endpoint it had the moment it was created: a destination the
			 * user has just added has no endpoint at all - createService answers "has no endpoint: no
			 * service of its own, and it follows no default", which is what the session log printed for
			 * the card this round is about - so the ladder note, the debug-overlay row, the session
			 * parameters box and the Maximum Video Resolution row were never created, and picking a
			 * provider afterwards restates widgets that do not exist: the tick, the provider section and
			 * its address line appear (they are built unconditionally) and the ladder group stays empty.
			 * A row that was never built cannot be shown (AGENTS 9.2), and a rebuild to build it is not
			 * an option mid-edit (AGENTS 9.12), so the build is unconditional and the visibility rule
			 * owns the showing. */
			{

				{
					auto multitrackNote = SecondaryLabel(
						QTStr("Basic.Settings.Stream.Destinations.Encoder.Multitrack.Pending"));
					multitrackNote->setObjectName("destMtvNote_" + QString::fromStdString(id));
					/* The completion of a fetch restates this label (RefreshDestinationLadderNote),
					 * so an open card's note is kept by id. QPointer, because a page rebuild takes
					 * the label away and a fetch that lands afterwards has to drop the answer. */
					destinationLadderNotes[id] = multitrackNote;
					tracksSection->bodyLayout()->addWidget(multitrackNote);

					/* The note IS the ladder line. With no document in hand it states that by name -
				 * the provider answers at stream start - and once a document exists (the answer a
				 * live session fetched, or a developer-mode ladder file) it names the renditions with
				 * their sums and the provider's config id, and carries the per-rendition provider
				 * settings (the bytes the encoder receives, in the provider's own names) as its
				 * tooltip. One label, not a row beside it: the page has a measured fold, and the two
				 * statements are the two states of the same question. */
					{
						QString ladderHeader, ladderRowText, ladderDetails;
						long long costVideo = 0, costAudio = 0;
						DestinationLadderState(id, ladderHeader, ladderRowText, ladderDetails,
								       costVideo, costAudio);
						multitrackNote->setText(ladderRowText);
						multitrackNote->setToolTip(ladderDetails);
					}

					/* U13: the debug overlay is per destination - one card's canvases carry it, the
					 * others' do not. The values stage into [Stream-<id>] and PrepareMultitrackSession
					 * reads them back; with no per-card value the profile-wide [Stream1] ones apply. */
					auto overlayRow = new QWidget;
					overlayRow->setObjectName("destMtvOverlayRow_" + QString::fromStdString(id));
					destinationLadderWidgets[id].overlay_row = overlayRow;
					auto overlayLayout = new QHBoxLayout(overlayRow);
					overlayLayout->setContentsMargins(0, 0, 0, 0);

					auto overlayCornerLabel =
						new QLabel(QTStr("Basic.Settings.Stream.Destinations.Overlay.Corner"));
					auto overlayCorner = new QComboBox;
					overlayCorner->addItem(QTStr("None"), 0);
					for (int corner = 1; corner <= 4; corner++)
						overlayCorner->addItem(
							QTStr(("Basic.Settings.Stream.Destinations.Overlay.Corner" +
							       std::to_string(corner))
								      .c_str()),
							corner);
					overlayCorner->setCurrentIndex((int)destinations.configInt(
						id, "MultitrackVideoDebugOverlay",
						config_get_int(main->Config(), "Stream1",
							       "MultitrackVideoDebugOverlay")));

					auto overlaySizeLabel =
						new QLabel(QTStr("Basic.Settings.Stream.Destinations.Overlay.Size"));
					auto overlaySize = new QComboBox;
					overlaySize->addItem(QTStr("Small"), 0);
					overlaySize->addItem(QTStr("Medium"), 1);
					overlaySize->addItem(QTStr("Large"), 2);
					overlaySize->setCurrentIndex((int)destinations.configInt(
						id, "MultitrackVideoOverlaySize",
						config_get_int(main->Config(), "Stream1",
							       "MultitrackVideoOverlaySize")));

					overlayLayout->addWidget(overlayCornerLabel);
					overlayLayout->addWidget(overlayCorner);
					overlayLayout->addWidget(overlaySizeLabel);
					overlayLayout->addWidget(overlaySize);
					overlayLayout->addStretch();
					/* U13: the debug overlay is per destination - one card's canvases carry it, the
					 * others' do not. The values stage into [Stream-<id>] and PrepareMultitrackSession
					 * reads them back; with no per-card value the profile-wide [Stream1] ones apply.
					 *
					 * The row is built here (its staging connects sit in this scope) and relocated into
					 * the GoLive submenu of the card's Service section, under the session-settings box
					 * - see the relocation in BuildDestinationServiceSection. Named for the probe, as
					 * every widget a case measures (AGENTS 8 rule 4). */

					/* The multitrack session of this destination: what its ladder request is
					 * asked for, and what the session writes beside the upload. These settings sat
					 * on the Stream tab as profile-wide values; the engine has read them per
					 * destination since E6 ([Stream-<id>] first, the [Stream1] value as the
					 * fallback), so the card is where they belong and where that group box
					 * moves to. Each row stages through setConfig*, so Apply is the only
					 * moment a session changes, and every tooltip prints the profile-wide value a
					 * destination without its own falls back to - an unset field is a visible
					 * state, not a blank. */
					auto mtvBox = new QWidget;
					mtvBox->setObjectName("destMtvBox_" + QString::fromStdString(id));
					destinationLadderWidgets[id].box = mtvBox;
					auto mtvLayout = new QVBoxLayout(mtvBox);
					mtvLayout->setContentsMargins(0, 0, 0, 0);
					mtvLayout->setSpacing(4);
					tracksSection->bodyLayout()->addWidget(mtvBox);

					auto mtvRow = [&](QBoxLayout *into, const QString &name) {
						auto row = new QWidget;
						row->setObjectName(name + "_" + QString::fromStdString(id));
						auto h = new QHBoxLayout(row);
						h->setContentsMargins(0, 0, 0, 0);
						h->setSpacing(6);
						into->addWidget(row);
						return h;
					};

					/* What a destination that has no value of its own gets: the profile-wide
					 * key's current value, printed so the card never shows a blank that means
					 * something. */
					const auto fallback_tip = [&](const QString &value) {
						return QTStr("Basic.Settings.Stream.Destinations.Mtv.Fallback.ToolTip")
							.arg(value);
					};

					config_t *profile = main->Config();

					/* The parameters only mean something to a session, and the session is what the
					 * ladder asks for: a destination whose ladder carries more than one video track
					 * uploads more than one, one that answers a single track uploads one. So there is
					 * no "enable multitrack" switch here - the ladder is the switch, and the box
					 * shows when a ladder resolves. */
					auto mtvParams = new QWidget;
					mtvParams->setObjectName("destMtvParams_" + QString::fromStdString(id));
					auto paramsLayout = new QVBoxLayout(mtvParams);
					paramsLayout->setContentsMargins(0, 0, 0, 0);
					paramsLayout->setSpacing(4);
					mtvLayout->addWidget(mtvParams);

					const auto requestMaxRow = mtvRow(paramsLayout, "destMtvRequestMaxTracksRow");
					auto requestMax = new QCheckBox(
						QTStr("Basic.Settings.Stream.MultitrackVideoRequestMaxTracks"));
					requestMax->setObjectName("destMtvRequestMaxTracks_" +
								  QString::fromStdString(id));
					requestMax->setToolTip(fallback_tip(
						config_get_bool(profile, "Stream1", "MultitrackVideoRequestMaxTracks")
							? QTStr("Basic.Settings.Enabled")
							: QTStr("Basic.Settings.Disabled")));
					requestMax->setChecked(destinations.configBool(
						id, "MultitrackVideoRequestMaxTracks",
						config_get_bool(profile, "Stream1",
								"MultitrackVideoRequestMaxTracks")));
					requestMaxRow->addWidget(requestMax);
					requestMaxRow->addStretch();
					/* The picture and the rate this destination reports in its Go-Live
					 * request, directly under the max-tracks row that shapes the same
					 * request.
					 *
					 * Auto is the state every destination was in before this row existed:
					 * the request carries the live canvas and the rate the session runs at,
					 * so the provider answers with the ladder of the picture that is really
					 * encoded (AGENTS 9.14) - and a provider asked about 4K60 answers with
					 * renditions a 720p30 session cannot upload.
					 *
					 * Unticked, the two fields are the claim: constructMultitrackClaim
					 * (GoLiveAPI_PostData.cpp) reads [Stream-<id>]
					 * MultitrackVideoRequestCanvasWidth/Height, ...OutputWidth/Height and
					 * ...Fps/...FpsDenominator behind ...RequestSizeAuto and
					 * ...RequestFpsAuto, and replaces the canvas entry of the request field
					 * by field - for this destination alone, so one card can ask for
					 * 1080p30 while the rest of the session reports reality. The one
					 * checkbox writes both flags: the user's "auto" is a single decision,
					 * the engine's two keys are its split.
					 *
					 * The two lists are the ladders the running session offers: the base
					 * canvas halved down (3840x2160, 1920x1080, 1280x720, ...) and the
					 * frame-rate decimator (60, 30, 15, 7, 3 - libobs divides the
					 * frame-rate numerator by powers of two, which is what an encoder with
					 * a frame-rate divisor delivers). Both fields are editable, because a
					 * size or a rate the provider does not ship has to stay reachable by
					 * typing it: that is what these numbers were before a ladder existed to
					 * fill them. */
					const auto maxResRow = mtvRow(paramsLayout, "destMtvMaxResRow");
					auto maxResLabel =
						new QLabel(QTStr("Basic.Settings.Stream.Destinations.Mtv.MaxRes"));
					auto maxResAuto = new QCheckBox(
						QTStr("Basic.Settings.Stream.Destinations.Mtv.MaxRes.Auto"));
					maxResAuto->setObjectName("destMtvMaxResAuto_" + QString::fromStdString(id));
					destinationLadderWidgets[id].maxres_auto = maxResAuto;

					/* Read from libobs and not from the Video page's widgets: those hold
					 * staged edits that are not the live session. Kept int - an int/unsigned
					 * comparison is the gcc-only error that kills the Linux leg (AGENTS 3a). */
					obs_video_info ovi;
					const bool haveSession = obs_get_video_info(&ovi);
					const int canvasW = haveSession ? int(ovi.base_width) : 0;
					const int canvasH = haveSession ? int(ovi.base_height) : 0;
					const int sessionFpsNum = haveSession ? int(ovi.fps_num) : 0;
					const int sessionFpsDen = (haveSession && ovi.fps_den) ? int(ovi.fps_den) : 1;

					/* A developer-mode [Stream1] claim whose Auto flag was left off stays in
					 * force, and the card shows it as it is: fields live, box unticked. With
					 * nothing written anywhere the box is ticked, which is the default the row
					 * promises. */
					const bool devSizeClaim =
						config_get_int(profile, "Stream1",
							       "MultitrackVideoRequestCanvasWidth") > 0 &&
						!config_get_bool(profile, "Stream1", "MultitrackVideoRequestSizeAuto");
					const bool devFpsClaim =
						config_get_int(profile, "Stream1", "MultitrackVideoRequestFps") > 0 &&
						!config_get_bool(profile, "Stream1", "MultitrackVideoRequestFpsAuto");
					const bool sizeAutoOn = destinations.configBool(
						id, "MultitrackVideoRequestSizeAuto", !devSizeClaim);
					const bool fpsAutoOn = destinations.configBool(
						id, "MultitrackVideoRequestFpsAuto", !devFpsClaim);
					const bool maxResAutoOn = sizeAutoOn && fpsAutoOn;

					const long long claimW = destinations.configInt(
						id, "MultitrackVideoRequestCanvasWidth",
						config_get_int(profile, "Stream1",
							       "MultitrackVideoRequestCanvasWidth"));
					const long long claimH = destinations.configInt(
						id, "MultitrackVideoRequestCanvasHeight",
						config_get_int(profile, "Stream1",
							       "MultitrackVideoRequestCanvasHeight"));
					const long long claimFpsNum = destinations.configInt(
						id, "MultitrackVideoRequestFps",
						config_get_int(profile, "Stream1", "MultitrackVideoRequestFps"));
					const long long claimFpsDen = destinations.configInt(
						id, "MultitrackVideoRequestFpsDenominator",
						config_get_int(profile, "Stream1",
							       "MultitrackVideoRequestFpsDenominator"));

					auto maxRes = new QComboBox;
					maxRes->setObjectName("destMtvMaxRes_" + QString::fromStdString(id));
					maxRes->setEditable(true);
					maxRes->setInsertPolicy(QComboBox::NoInsert);
					maxRes->setSizeAdjustPolicy(QComboBox::AdjustToContents);
					/* Padding only. This line also carried `combobox-editable: true`, which is
					 * no property of anything: QStyleSheetStyle looks the name up on the style
					 * option, finds nothing, discards the declaration and answers with
					 * "Unknown property combobox-editable" once per widget polished - 248 of those
					 * lines in the Settings session of 2026-12-06. The box's editable state is the
					 * widget's own, set by setEditable() above, and the theme colours the inline
					 * rule keeps are what the width rule below then had to make room for. */
					maxRes->setStyleSheet(QStringLiteral("QComboBox { padding: 0; }"));
					maxRes->lineEdit()->setValidator(new QRegularExpressionValidator(
						QRegularExpression(QStringLiteral("([0-9]{2,5})x([0-9]{2,5})")),
						maxRes));
					maxRes->setToolTip(
						QTStr("Basic.Settings.Stream.Destinations.Mtv.MaxRes.SizeToolTip"));
					/* The width has to be stated, not left to the style: an editable combo's
					 * sizeHint is the current text plus the drop-down button, and the inline
					 * style that gives the field the theme's colours removes the padding the
					 * platform style adds, so the last digits of "3840x2160" sat behind the
					 * arrow. The minimum is measured from the widest entry the list carries,
					 * in this theme's font, plus room for the arrow. */
					maxRes->setMinimumContentsLength(9); /* "3840x2160" */
					maxRes->setMinimumWidth(
						maxRes->fontMetrics().horizontalAdvance(QStringLiteral("3840x2160")) +
						44);
					destinationLadderWidgets[id].maxres = maxRes;

					/* The sizes this canvas offers. One builder with the card's restatement,
					 * so the ceiling follows an Apply instead of freezing at the canvas the
					 * dialog opened with (AGENTS 9.1). */
					FillMaxResSizeEntries(maxRes, canvasW, canvasH, QString());
					/* The field shows the card's claim when there is one and the session's
					 * picture when Auto is on: the row answers "what goes out" with the box
					 * ticked too. A hand-typed claim is not in the ladder, so it joins the
					 * list - the field's content is then the state, in the list and in the
					 * profile, so a re-open of the page shows the number back. */
					const QString shownSize =
						(claimW > 0 && claimH > 0)
							? SizeEntryText(claimW, claimH)
							: (canvasW > 0 ? SizeEntryText(canvasW, canvasH) : QString());
					if (!shownSize.isEmpty()) {
						if (maxRes->findText(shownSize) < 0)
							maxRes->addItem(shownSize);
						maxRes->setCurrentText(shownSize);
					}
					maxRes->setEnabled(!maxResAutoOn);
					auto maxResFps = new QComboBox;
					maxResFps->setObjectName("destMtvMaxResFps_" + QString::fromStdString(id));
					maxResFps->setEditable(true);
					maxResFps->setInsertPolicy(QComboBox::NoInsert);
					maxResFps->setSizeAdjustPolicy(QComboBox::AdjustToContents);
					/* The size field's rule, for the rate field too - and the same reason:
					 * no `combobox-editable` property exists to declare. */
					maxResFps->setStyleSheet(QStringLiteral("QComboBox { padding: 0; }"));
					maxResFps->lineEdit()->setValidator(new QRegularExpressionValidator(
						QRegularExpression(QStringLiteral("[0-9]{1,3}([.,][0-9]{1,3})?")),
						maxResFps));
					maxResFps->setToolTip(
						QTStr("Basic.Settings.Stream.Destinations.Mtv.MaxRes.FpsToolTip"));
					/* The width the size field's comment states, for this field too: the
					 * widest entry a 1001 denominator produces is "14.985". */
					maxResFps->setMinimumContentsLength(7);
					maxResFps->setMinimumWidth(
						maxResFps->fontMetrics().horizontalAdvance(QStringLiteral("14.985")) +
						44);
					destinationLadderWidgets[id].maxres_fps = maxResFps;

					/* The rates this session's frame rate offers - the same builder the
					 * restatement calls, for the same reason. */
					FillMaxResFpsEntries(maxResFps, sessionFpsNum, sessionFpsDen, QString());
					const QString shownFps =
						(claimFpsNum > 0 && claimFpsDen > 0)
							? FpsEntryText(int(claimFpsNum), int(claimFpsDen))
							: FpsEntryText(sessionFpsNum, sessionFpsDen);
					if (!shownFps.isEmpty()) {
						if (maxResFps->findText(shownFps) < 0)
							maxResFps->addItem(shownFps);
						maxResFps->setCurrentText(shownFps);
					}
					maxResFps->setEnabled(!maxResAutoOn);

					auto maxResInfo = SecondaryLabel(QString());
					maxResInfo->setObjectName("destMtvMaxResInfo_" + QString::fromStdString(id));
					destinationLadderWidgets[id].maxres_info = maxResInfo;

					maxResAuto->setChecked(maxResAutoOn);
					maxResAuto->setToolTip(
						QTStr("Basic.Settings.Stream.Destinations.Mtv.MaxRes.ToolTip"));
					maxResLabel->setBuddy(maxResAuto);
					maxResRow->addWidget(maxResLabel);
					maxResRow->addWidget(maxResAuto);
					maxResRow->addWidget(maxRes);
					maxResRow->addWidget(maxResFps);
					maxResRow->addStretch();
					paramsLayout->addWidget(maxResInfo);

					/* The row states its own effect, and the two numbers it names are
					 * libobs's, read when the sentence is written and not when the card was
					 * built: Auto prints the session's picture and rate, a claim prints the
					 * card's. Capturing the session here is what made a restatement that
					 * followed a Video-page Apply say the old canvas back (the report of
					 * 2026-12-07) - so the read lives in one function this closure and the
					 * card's restatement both call. */
					auto restateMaxRes = [maxResAuto, maxRes, maxResFps, maxResInfo]() {
						RestateMaxResRow(maxResAuto, maxRes, maxResFps, maxResInfo, QString(),
								 QString());
					};
					restateMaxRes();

					connect(maxResAuto, &QCheckBox::toggled, this,
						[this, id, restateMaxRes](bool on) {
							/* One decision, the engine's two flags: the request either reports this
						 * session, or it reports the card. */
							destinationEdits.setConfigBool(
								id, "MultitrackVideoRequestSizeAuto", on);
							destinationEdits.setConfigBool(
								id, "MultitrackVideoRequestFpsAuto", on);
							restateMaxRes();
							TouchDestinations();
							/* Auto is a claim as much as a number is: on, the request
						 * reports the live canvas and rate; off, the card's own two
						 * fields. The provider's answer moves with that choice. */
							RequestLadderFetchForDestination(id);
						});

					/* A pick from the list is a whole value; typed text becomes one only once it
					 * parses, and a refusal is spoken on the card (AGENTS 9.14) while the last
					 * claim the engine has stays staged - a field that silently kept an old number
					 * would leave the row as the only witness, and it would be the wrong one. */
					auto stageMaxRes = [this, id, maxRes, maxResInfo, restateMaxRes]() {
						const QRegularExpression re(
							QStringLiteral("^([0-9]{2,5})x([0-9]{2,5})$"));
						const QRegularExpressionMatch match =
							re.match(maxRes->currentText().trimmed());
						if (!match.hasMatch()) {
							maxResInfo->setText(QTStr(
								"Basic.Settings.Stream.Destinations.Mtv.MaxRes.BadSize"));
							return;
						}
						const long long width = match.captured(1).toLongLong();
						const long long height = match.captured(2).toLongLong();
						/* A size the provider's ladder can be built for: below 32 pixels the
						 * scalers and the renditions have nothing to work with, so the claim is
						 * refused out loud and the last claim the engine has stays the claim. */
						if (width < 32 || height < 32) {
							maxResInfo->setText(
								QTStr("Basic.Settings.Stream.Destinations.Mtv.MaxRes.TooSmall")
									.arg(32));
							return;
						}
						destinationEdits.setConfigInt(id, "MultitrackVideoRequestCanvasWidth",
									      width);
						destinationEdits.setConfigInt(id, "MultitrackVideoRequestCanvasHeight",
									      height);
						/* The picture follows the base: the engine defaults the picture claim to
						 * the base when it is left unset (GoLiveAPI_PostData.cpp), and writing
						 * both keeps the request readable in the profile. The two writes that follow are
					 * those picture keys; the stamp above them is the claim's own. */
						/* And the session this commit was made against. The stamp is what lets
					 * FollowStaleMaxResClaim tell a size a person chose from the canvas the
					 * field happened to be showing because Auto had just been un-ticked -
					 * without it the two are indistinguishable, and a copy outlives the
					 * session it copied (MaxResSessionStamp above). */
						destinationEdits.setConfigString(id,
										 "MultitrackVideoRequestClaimedFrom",
										 qPrintable(MaxResLiveSessionStamp()));
						destinationEdits.setConfigInt(id, "MultitrackVideoRequestOutputWidth",
									      width);
						destinationEdits.setConfigInt(id, "MultitrackVideoRequestOutputHeight",
									      height);
						restateMaxRes();
						TouchDestinations();
						/* The size is in the request body: the provider builds its ladder for
					 * the picture it is told to scale from, so a new claim is a new
					 * answer. */
						RequestLadderFetchForDestination(id);
					};
					connect(maxRes, &QComboBox::textActivated, this,
						[stageMaxRes](const QString &) { stageMaxRes(); });
					connect(maxRes->lineEdit(), &QLineEdit::editingFinished, this,
						[stageMaxRes]() { stageMaxRes(); });

					/* The rate is a numerator/denominator pair in the profile and a decimal in
					 * the field: "29.97" is 2997/100, "30" is 30/1. The decimator's entries are
					 * already exact (60000/1001 halves to 30000/1001), and a typed decimal is
					 * stored at the precision it was typed at. */
					auto stageMaxResFps = [this, id, maxResFps, maxResInfo, restateMaxRes]() {
						const QRegularExpression re(
							QStringLiteral("^([0-9]{1,3})([.,]([0-9]{1,3}))?$"));
						const QRegularExpressionMatch match =
							re.match(maxResFps->currentText().trimmed());
						if (!match.hasMatch()) {
							maxResInfo->setText(QTStr(
								"Basic.Settings.Stream.Destinations.Mtv.MaxRes.BadFps"));
							return;
						}
						const QString frac = match.captured(3);
						QString num = match.captured(1);
						QString den = QStringLiteral("1");
						if (!frac.isEmpty()) {
							num += frac;
							den = QStringLiteral("1") +
							      QString(frac.size(), QLatin1Char('0'));
						}
						const long long fps_num = num.toLongLong();
						const long long fps_den = den.toLongLong();
						if (fps_num <= 0 || fps_den <= 0)
							return;
						/* Below one frame a second there is no rendition to ask for, and a
						 * claim that the engine would drop is a number the user learns to
						 * disbelieve - so the refusal is spoken (AGENTS 9.14). */
						if (fps_num < fps_den) {
							maxResInfo->setText(QTStr(
								"Basic.Settings.Stream.Destinations.Mtv.MaxRes.TooSmallFps"));
							return;
						}
						destinationEdits.setConfigInt(id, "MultitrackVideoRequestFps", fps_num);
						destinationEdits.setConfigInt(
							id, "MultitrackVideoRequestFpsDenominator", fps_den);
						/* The rate belongs to the same stamp as the size: the pair is one
						 * claim, and a claim that follows a session moves both halves. */
						destinationEdits.setConfigString(id,
										 "MultitrackVideoRequestClaimedFrom",
										 qPrintable(MaxResLiveSessionStamp()));
						restateMaxRes();
						TouchDestinations();
						/* The rate is in the request body: the provider shapes its rows around
					 * the frame rate it is told, so a new rate is a new answer. */
						RequestLadderFetchForDestination(id);
					};
					connect(maxResFps, &QComboBox::textActivated, this,
						[stageMaxResFps](const QString &) { stageMaxResFps(); });
					connect(maxResFps->lineEdit(), &QLineEdit::editingFinished, this,
						[stageMaxResFps]() { stageMaxResFps(); });

					/* The two ceilings the ladder request carries. Auto is the state OBS
					 * sends no ceiling at all, which is what every destination did before this
					 * row existed; the spin is the number the request asks for. */
					const auto aggregateRow = mtvRow(paramsLayout, "destMtvAggregateRow");
					auto aggregateLabel = new QLabel(
						QTStr("Basic.Settings.Stream.MultitrackVideoMaximumAggregateBitrate"));
					auto aggregateAuto = new QCheckBox(QTStr(
						"Basic.Settings.Stream.MultitrackVideoMaximumAggregateBitrateAuto"));
					aggregateAuto->setObjectName("destMtvAggregateAuto_" +
								     QString::fromStdString(id));
					auto aggregateBitrate = new QSpinBox;
					aggregateBitrate->setObjectName("destMtvAggregateBitrate_" +
									QString::fromStdString(id));
					aggregateBitrate->setRange(0, 1000000);
					aggregateBitrate->setSingleStep(50);
					aggregateBitrate->setSuffix(QStringLiteral(" Kbps"));
					aggregateBitrate->setToolTip(fallback_tip(QString::number(config_get_int(
						profile, "Stream1", "MultitrackVideoMaximumAggregateBitrate"))));
					const bool aggregateAutoOn = destinations.configBool(
						id, "MultitrackVideoMaximumAggregateBitrateAuto",
						config_get_bool(profile, "Stream1",
								"MultitrackVideoMaximumAggregateBitrateAuto"));
					aggregateAuto->setChecked(aggregateAutoOn);
					aggregateBitrate->setValue((int)destinations.configInt(
						id, "MultitrackVideoMaximumAggregateBitrate",
						config_get_int(profile, "Stream1",
							       "MultitrackVideoMaximumAggregateBitrate")));
					aggregateBitrate->setEnabled(!aggregateAutoOn);
					aggregateLabel->setBuddy(aggregateAuto);
					aggregateRow->addWidget(aggregateLabel);
					aggregateRow->addWidget(aggregateAuto);
					aggregateRow->addWidget(aggregateBitrate);
					aggregateRow->addStretch();

					const auto maxTracksRow = mtvRow(paramsLayout, "destMtvMaxTracksRow");
					auto maxTracksLabel = new QLabel(
						QTStr("Basic.Settings.Stream.MultitrackVideoMaximumVideoTracks"));
					auto maxTracksAuto = new QCheckBox(
						QTStr("Basic.Settings.Stream.MultitrackVideoMaximumVideoTracksAuto"));
					maxTracksAuto->setObjectName("destMtvMaxTracksAuto_" +
								     QString::fromStdString(id));
					auto maxTracks = new QSpinBox;
					maxTracks->setObjectName("destMtvMaxTracks_" + QString::fromStdString(id));
					maxTracks->setRange(0, 100);
					maxTracks->setToolTip(fallback_tip(QString::number(config_get_int(
						profile, "Stream1", "MultitrackVideoMaximumVideoTracks"))));
					const bool maxTracksAutoOn = destinations.configBool(
						id, "MultitrackVideoMaximumVideoTracksAuto",
						config_get_bool(profile, "Stream1",
								"MultitrackVideoMaximumVideoTracksAuto"));
					maxTracksAuto->setChecked(maxTracksAutoOn);
					maxTracks->setValue((int)destinations.configInt(
						id, "MultitrackVideoMaximumVideoTracks",
						config_get_int(profile, "Stream1",
							       "MultitrackVideoMaximumVideoTracks")));
					maxTracks->setEnabled(!maxTracksAutoOn);
					maxTracksLabel->setBuddy(maxTracksAuto);
					maxTracksRow->addWidget(maxTracksLabel);
					maxTracksRow->addWidget(maxTracksAuto);
					maxTracksRow->addWidget(maxTracks);
					maxTracksRow->addStretch();

					/* A second canvas for this destination's session. The list is a live
					 * property of the running app - every canvas that is saved - which is the list
					 * the profile-wide picker used. The stored value is a canvas uuid, so a
					 * canvas the user deleted reads back as "None" and Apply writes the
					 * absence rather than a stale id. */
					const auto canvasRow = mtvRow(paramsLayout, "destMtvCanvasRow");
					auto canvasLabel =
						new QLabel(QTStr("Basic.Settings.Stream.MultitrackVideoExtraCanvas"));
					auto canvas = new QComboBox;
					canvas->setObjectName("destMtvExtraCanvas_" + QString::fromStdString(id));
					canvas->addItem(QTStr("None"));
					for (const auto &c : main->GetCanvases()) {
						if (obs_canvas_get_flags(c) & EPHEMERAL)
							continue;
						canvas->addItem(obs_canvas_get_name(c), obs_canvas_get_uuid(c));
					}
					const char *profileCanvas =
						config_get_string(profile, "Stream1", "MultitrackExtraCanvas");
					const int profilePick =
						profileCanvas ? canvas->findData(QString::fromUtf8(profileCanvas)) : -1;
					canvas->setToolTip(fallback_tip(profilePick >= 0 ? canvas->itemText(profilePick)
											 : QTStr("None")));
					const QString storedCanvas = QString::fromUtf8(
						destinations.configString(id, "MultitrackExtraCanvas", ""));
					const int storedPick = canvas->findData(storedCanvas);
					if (storedPick >= 0)
						canvas->setCurrentIndex(storedPick);
					canvasLabel->setBuddy(canvas);
					canvasRow->addWidget(canvasLabel);
					canvasRow->addWidget(canvas);
					canvasRow->addStretch();

					/* The dump is a copy of what this destination uploads, so it is this
					 * destination's switch and this destination's folder. An empty folder means the
					 * profile's recording path, which is where every dump went before; the file
					 * name gains the destination's name so two dumps in one folder do not collide. */
					const auto dumpRow = mtvRow(paramsLayout, "destMtvStreamDumpRow");
					auto streamDump =
						new QCheckBox(QTStr("Basic.Settings.Stream.MultitrackVideoStreamDump"));
					streamDump->setObjectName("destMtvStreamDump_" + QString::fromStdString(id));
					streamDump->setToolTip(
						QTStr("Basic.Settings.Stream.Destinations.Mtv.StreamDump.ToolTip"));
					const bool dumpOn = destinations.configBool(
						id, "MultitrackVideoStreamDumpEnabled",
						config_get_bool(profile, "Stream1",
								"MultitrackVideoStreamDumpEnabled"));
					streamDump->setChecked(dumpOn);
					dumpRow->addWidget(streamDump);
					dumpRow->addStretch();

					const auto dumpPathRow = mtvRow(paramsLayout, "destMtvStreamDumpPathRow");
					auto dumpPathLabel = new QLabel(
						QTStr("Basic.Settings.Stream.Destinations.Mtv.StreamDumpPath"));
					auto dumpPath = new QLineEdit;
					dumpPath->setObjectName("destMtvStreamDumpPath_" + QString::fromStdString(id));
					dumpPath->setClearButtonEnabled(true);
					dumpPath->setPlaceholderText(QDir::toNativeSeparators(
						QString::fromUtf8(main->GetCurrentOutputPath())));
					dumpPath->setToolTip(
						QTStr("Basic.Settings.Stream.Destinations.Mtv.StreamDumpPath.ToolTip"));
					dumpPath->setText(QDir::toNativeSeparators(QString::fromUtf8(
						destinations.configString(id, "MultitrackVideoStreamDumpPath", ""))));
					auto dumpBrowse = new QToolButton;
					dumpBrowse->setObjectName("destMtvStreamDumpBrowse_" +
								  QString::fromStdString(id));
					dumpBrowse->setText(
						QTStr("Basic.Settings.Stream.Destinations.Mtv.StreamDumpPath.Browse"));
					dumpBrowse->setToolTip(
						QTStr("Basic.Settings.Stream.Destinations.Mtv.StreamDumpPath.ToolTip"));
					dumpPathLabel->setBuddy(dumpPath);
					dumpPathRow->addWidget(dumpPathLabel);
					dumpPathRow->addWidget(dumpPath, 1);
					dumpPathRow->addWidget(dumpBrowse);
					/* The row is a widget wrapped in its layout, and the switch below hides the
					 * whole row - a line edit that sits in a layout has no visibility of its own
					 * that the layout respects. */
					QWidget *dumpPathRowWidget = dumpPathRow->parentWidget();
					dumpPathRowWidget->setVisible(dumpOn);

					connect(requestMax, &QCheckBox::toggled, this, [this, id](bool on) {
						destinationEdits.setConfigBool(id, "MultitrackVideoRequestMaxTracks",
									       on);
						TouchDestinations();
					});
					connect(aggregateAuto, &QCheckBox::toggled, this,
						[this, id, aggregateAuto, aggregateBitrate](bool on) {
							destinationEdits.setConfigBool(
								id, "MultitrackVideoMaximumAggregateBitrateAuto", on);
							aggregateBitrate->setEnabled(!on);
							TouchDestinations();
						});
					connect(aggregateBitrate, QOverload<int>::of(&QSpinBox::valueChanged), this,
						[this, id, aggregateBitrate](int kbps) {
							destinationEdits.setConfigInt(
								id, "MultitrackVideoMaximumAggregateBitrate",
								(long long)kbps);
							TouchDestinations();
						});
					connect(maxTracksAuto, &QCheckBox::toggled, this,
						[this, id, maxTracksAuto, maxTracks](bool on) {
							destinationEdits.setConfigBool(
								id, "MultitrackVideoMaximumVideoTracksAuto", on);
							maxTracks->setEnabled(!on);
							TouchDestinations();
						});
					connect(maxTracks, QOverload<int>::of(&QSpinBox::valueChanged), this,
						[this, id, maxTracks](int tracks) {
							destinationEdits.setConfigInt(
								id, "MultitrackVideoMaximumVideoTracks",
								(long long)tracks);
							TouchDestinations();
						});
					connect(canvas, &QComboBox::currentTextChanged, this,
						[this, id, canvas](const QString &) {
							const std::string uuid =
								canvas->currentData().toString().toStdString();
							destinationEdits.setConfigString(id, "MultitrackExtraCanvas",
											 uuid.c_str());
							TouchDestinations();
						});
					connect(streamDump, &QCheckBox::toggled, this,
						[this, id, streamDump, dumpPathRowWidget](bool on) {
							destinationEdits.setConfigBool(
								id, "MultitrackVideoStreamDumpEnabled", on);
							dumpPathRowWidget->setVisible(on);
							TouchDestinations();
						});

					/* The folder is staged when the field leaves focus, the way the ladder address
					 * is: typing a path one character at a time must not stage a dozen half paths.
					 * A folder that is not writable is stated in the session log by the dump
					 * itself, which names the folder it tried to write. */
					auto writeDumpPath = [this, id, dumpPath]() {
						const QString value =
							QDir::toNativeSeparators(dumpPath->text().trimmed());
						dumpPath->setText(value);
						const std::string path = value.toStdString();
						destinationEdits.setConfigString(id, "MultitrackVideoStreamDumpPath",
										 path.c_str());
						blog(LOG_INFO,
						     "streaming destination '%s': the stream dump folder is now '%s'",
						     id.c_str(), value.toUtf8().constData());
						TouchDestinations();
					};
					connect(dumpPath, &QLineEdit::editingFinished, this, writeDumpPath);
					connect(dumpBrowse, &QToolButton::clicked, this, [this, dumpPath, writeDumpPath]() {
						const QString start =
							dumpPath->text().isEmpty()
								? QString::fromUtf8(main->GetCurrentOutputPath())
								: dumpPath->text();
						const QString picked = QFileDialog::getExistingDirectory(
							this,
							QTStr("Basic.Settings.Stream.Destinations.Mtv.StreamDumpPath.Browse"),
							start);
						if (picked.isEmpty())
							return;
						dumpPath->setText(QDir::toNativeSeparators(picked));
						/* setText does not emit editingFinished, so stage the picked folder
							 * here - a Browse that needs an extra Enter to stick is a Browse that
							 * silently does nothing for the user who closes the dialog. */
						writeDumpPath();
					});

					connect(overlayCorner, &QComboBox::currentIndexChanged, this,
						[this, id, overlayCorner](int) {
							destinationEdits.setConfigInt(
								id, "MultitrackVideoDebugOverlay",
								(long long)overlayCorner->currentData().toInt());
							TouchDestinations();
						});
					connect(overlaySize, &QComboBox::currentIndexChanged, this,
						[this, id, overlaySize](int) {
							destinationEdits.setConfigInt(
								id, "MultitrackVideoOverlaySize",
								(long long)overlaySize->currentIndex());
							TouchDestinations();
						});

					/* The row's widgets are built here, because the staging connects that write
					 * its two values are below, in this scope - and a control that rebuilt the card
					 * mid-edit is the defect AGENTS 9.12 forbids. Its **place** is the GoLive
					 * submenu of the card's Service section: the corner and the size say what a
					 * running multitrack session draws on the picture, so they belong under the
					 * settings that produce that session, and BuildDestinationServiceSection
					 * relocates the row there next to the session-parameters box it moves (the
					 * registered widget is taken out and added, never rebuilt). Built here
					 * unconditionally - a row built only for a card whose endpoint resolves today
					 * cannot be shown tomorrow (AGENTS 9.2). */

					/* The note and the overlay selects talk about a ladder this
					 * destination asks for, so they show when an address resolves - the
					 * destination's own, or the one its service ships. Rebuilding the card
					 * to reveal them is not an option: the page is being edited, and a
					 * rebuild destroys this card's own fields mid-edit (the endpoint
					 * editor's rule), so visibility is what changes. The session's own
					 * parameters join them: a destination with multitrack on, or with a
					 * dev-mode ladder file of its own, has a session to describe even
					 * when no address is filled in - hiding those switches there would
					 * hide the only way to turn the session on. */
					/* The note, the overlay row and the parameter box are the ladder's own rows, and
					 * RefreshDestinationLadderState owns their visibility: the state is one read of
					 * the address this destination asks for, and the address moves with the endpoint
					 * fields. A rule computed here is the rule of the endpoint that was there when
					 * the page opened, and it keeps saying so after the user picks a provider - the
					 * state the review found. */
				}
			}
		}

		/* The cost sentence closes the Tracks section, below every row it adds up. The encodes are
		 * listed first and what they cost together is the summary of them - the user's call of
		 * 2026-12-15, which retired the section that used to carry this number in its header line
		 * while holding the encoder rows in its body. The card's own header still states the bare
		 * total; this row is the one that says **which encodes** the total is, and t77 scores it. */
		tracksSection->bodyLayout()->addLayout(costForm);

		/* What happens when the link drops. Its values are the card's least-read rows and the section
		 * answers "does it retry, how often" from its summary line, so it joins the card shut. */
		auto connectionSection =
			new DestinationSection(QTStr("Basic.Settings.Stream.Destinations.Section.Connection"),
					       QStringLiteral("destConnectionToggle_") + QString::fromStdString(id));
		/* Named like its siblings (`destServiceSection_`, `destTracks_`, `destGoLiveSection_`), for the
		 * same reason (AGENTS 8 rule 4): the frame this round puts around every section is only gateable on a
		 * widget the probe can address, and an unnamed one prints under its class name - which two sections
		 * of one card would then answer identically. */
		connectionSection->setObjectName("destConnectionSection_" + QString::fromStdString(id));
		detailsLayout->addWidget(connectionSection);
		registerCardSection(connectionSection, false);

		/* Q14: reconnect values per destination. Only the values can differ - the attempt counter, the
		 * backoff timer and the thread waiting on it already belong to one output each in libobs, so an
		 * override here can never spend another destination's retries. With the override off the
		 * destination follows the profile-wide values from the hidden Advanced settings, which is what
		 * every destination does today. */
		const auto profile_policy = destinations.profileReconnectPolicy();
		const auto policy = destinations.reconnectPolicy(dest.id);

		/* One sentence for the section header, built from whichever policy is actually in force: the point of
		 * a header line is that the answer is there without opening the section. */
		auto policyText = [](const StreamingDestinations::ReconnectPolicy &p) {
			if (!p.enabled)
				return p.overridden ? QTStr("Basic.Settings.Stream.Destinations.Reconnect.ValuesOff")
						    : QTStr("Basic.Settings.Stream.Destinations.Reconnect.DefaultOff");
			if (p.overridden)
				return QTStr("Basic.Settings.Stream.Destinations.Reconnect.Values")
					.arg(p.retryDelaySec)
					.arg(p.maxRetries);
			return QTStr("Basic.Settings.Stream.Destinations.Reconnect.Default")
				.arg(p.retryDelaySec)
				.arg(p.maxRetries);
		};

		auto reconnectOverride = new QCheckBox(QTStr("Basic.Settings.Stream.Destinations.Reconnect.Override"));
		reconnectOverride->setChecked(policy.overridden);
		reconnectOverride->setToolTip(QTStr("Basic.Settings.Stream.Destinations.Reconnect.ToolTip"));
		connectionSection->bodyLayout()->addWidget(reconnectOverride);

		auto reconnectDetail = new QWidget;
		auto detailLayout = new QHBoxLayout(reconnectDetail);
		detailLayout->setContentsMargins(0, 0, 0, 0);

		auto reconnectEnable = new QCheckBox(QTStr("Basic.Settings.Stream.Destinations.Reconnect.Enable"));
		reconnectEnable->setChecked(policy.enabled);

		auto retryDelayLabel = new QLabel(QTStr("Basic.Settings.Output.RetryDelay"));
		auto retryDelay = new QSpinBox;
		retryDelay->setRange(1, 30);
		retryDelay->setSuffix(" s");
		retryDelay->setValue(static_cast<int>(policy.retryDelaySec));

		auto maxRetriesLabel = new QLabel(QTStr("Basic.Settings.Output.MaxRetries"));
		auto maxRetries = new QSpinBox;
		maxRetries->setRange(1, 10000);
		maxRetries->setValue(static_cast<int>(policy.maxRetries));

		detailLayout->addWidget(reconnectEnable);
		detailLayout->addWidget(retryDelayLabel);
		detailLayout->addWidget(retryDelay);
		detailLayout->addWidget(maxRetriesLabel);
		detailLayout->addWidget(maxRetries);
		detailLayout->addStretch();
		connectionSection->bodyLayout()->addWidget(reconnectDetail);

		/* What the destination uses when it is not overriding anything; hidden the moment the values
		 * stop being the profile's. */
		auto reconnectSummary = SecondaryLabel(
			profile_policy.enabled ? QTStr("Basic.Settings.Stream.Destinations.Reconnect.Default")
							 .arg(profile_policy.retryDelaySec)
							 .arg(profile_policy.maxRetries)
					       : QTStr("Basic.Settings.Stream.Destinations.Reconnect.DefaultOff"));
		connectionSection->bodyLayout()->addWidget(reconnectSummary);
		connectionSection->setSummary(policyText(policy));

		auto pushReconnect = [this, id, reconnectOverride, reconnectEnable, retryDelay, maxRetries]() {
			StreamingDestinations::ReconnectPolicy updated;
			updated.overridden = reconnectOverride->isChecked();
			updated.enabled = reconnectEnable->isChecked();
			updated.retryDelaySec = retryDelay->value();
			updated.maxRetries = maxRetries->value();
			destinationEdits.setReconnectPolicy(id, updated);
			MarkDestinationsChanged();
		};

		connect(reconnectOverride, &QCheckBox::toggled, reconnectDetail, &QWidget::setVisible);
		connect(reconnectOverride, &QCheckBox::toggled, reconnectSummary,
			[reconnectSummary](bool overridden) { reconnectSummary->setVisible(!overridden); });
		connect(reconnectOverride, &QCheckBox::toggled, this, pushReconnect);
		/* Say in the section header what is in force. The blocks sit in a normal layout now, so showing or
		 * hiding a sub-widget resizes the block by itself - nothing has to restate a size hint. */
		connect(reconnectOverride, &QCheckBox::toggled, connectionSection,
			[connectionSection, policyText, reconnectEnable, retryDelay, maxRetries](bool overridden) {
				StreamingDestinations::ReconnectPolicy shown;
				shown.overridden = overridden;
				shown.enabled = reconnectEnable->isChecked();
				shown.retryDelaySec = retryDelay->value();
				shown.maxRetries = maxRetries->value();
				connectionSection->setSummary(policyText(shown));
			});
		connect(reconnectEnable, &QCheckBox::toggled, this, pushReconnect);
		connect(retryDelay, &QSpinBox::valueChanged, this, pushReconnect);
		connect(maxRetries, &QSpinBox::valueChanged, this, pushReconnect);

		reconnectDetail->setVisible(policy.overridden);
		reconnectSummary->setVisible(!policy.overridden);

		/* ---- the RTMP socket options, per destination ----------------------
		 *
		 * Settings > Advanced > Network stays what edits these five values for the whole profile, and every
		 * destination follows it - which is what a profile has always done, and why the page is not retired.
		 * The tick below is what lets one connection answer differently, on the same model the reconnect rows
		 * above use: one switch plus the values it replaces, read and written by
		 * StreamingDestinations::networkPolicy().
		 *
		 * An unoverridden card shows the profile's numbers greyed rather than hiding them: the fields are the
		 * display of the answer as much as its editor, and the grey line under them says in so many words where
		 * they come from and what to open to change them (AGENTS 9.20). The rows are built unconditionally and
		 * gated by RefreshDestinationNetworkState, never behind a read of the endpoint that happens to be there
		 * when the page opens - a destination can be pointed at an RTMP gateway or at an SRT listener with the
		 * dialog open, and rows built only for the first would never appear for it (AGENTS 9.2). */
		auto netOverride = new QCheckBox(QTStr("Basic.Settings.Stream.Destinations.Network.Override"));
		netOverride->setObjectName("destNetOverride_" + QString::fromStdString(id));
		netOverride->setToolTip(QTStr("Basic.Settings.Stream.Destinations.Network.Override.ToolTip"));
		connectionSection->bodyLayout()->addWidget(netOverride);

		/* One row of the body: an optional label and one control, the slack pushed to the right so a narrow
		 * card clips the stretch and not the field (AGENTS 9.18: a row that overflows lands on its
		 * neighbours). */
		auto netRow = [connectionSection, id](const char *rowTag, const QString &labelText, QWidget *field,
						      QWidget **rowOut) {
			auto row = new QWidget;
			row->setObjectName(QStringLiteral("destNet") + QString::fromLatin1(rowTag) +
					   QStringLiteral("Row_") + QString::fromStdString(id));
			auto line = new QHBoxLayout(row);
			line->setContentsMargins(0, 0, 0, 0);
			if (!labelText.isEmpty()) {
				auto label = new QLabel(labelText);
				label->setBuddy(field);
				line->addWidget(label);
			}
			line->addWidget(field);
			line->addStretch();
			connectionSection->bodyLayout()->addWidget(row);
			if (rowOut)
				*rowOut = row;
			return row;
		};

		auto netFamily = new QComboBox;
		netFamily->setObjectName("destNetFamily_" + QString::fromStdString(id));
		auto netBind = new QComboBox;
		netBind->setObjectName("destNetBind_" + QString::fromStdString(id));
		/* The plugin's own two lists - the same call the Advanced page makes, so a person cannot be shown one
		 * set of adapters here and another there. */
		FillRtmpNetworkChoiceLists(netFamily, netBind);

		auto netDyn = new QCheckBox(QTStr("Basic.Settings.Output.DynamicBitrate.Beta"));
		netDyn->setObjectName("destNetDyn_" + QString::fromStdString(id));
		netDyn->setToolTip(QTStr("Basic.Settings.Output.DynamicBitrate.TT"));
		auto netOptim = new QCheckBox(QTStr("Basic.Settings.Advanced.Network.EnableNewSocketLoop"));
		netOptim->setObjectName("destNetOptim_" + QString::fromStdString(id));
		auto netPacing = new QCheckBox(QTStr("Basic.Settings.Advanced.Network.EnableLowLatencyMode"));
		netPacing->setObjectName("destNetPacing_" + QString::fromStdString(id));
		netPacing->setToolTip(QTStr("Basic.Settings.Advanced.Network.TCPPacing.Tooltip"));

		QWidget *netFamilyRow = nullptr;
		QWidget *netBindRow = nullptr;
		QWidget *netDynRow = nullptr;
		QWidget *netOptimRow = nullptr;
		QWidget *netPacingRow = nullptr;
		netRow("Family", QTStr("Basic.Settings.Advanced.Network.IPFamily"), netFamily, &netFamilyRow);
		netRow("Bind", QTStr("Basic.Settings.Advanced.Network.BindToIP"), netBind, &netBindRow);
		netRow("Dyn", QString(), netDyn, &netDynRow);
		netRow("Optim", QString(), netOptim, &netOptimRow);
		netRow("Pacing", QString(), netPacing, &netPacingRow);

		auto netSummary = SecondaryLabel(QString());
		netSummary->setObjectName("destNetSummary_" + QString::fromStdString(id));
		connectionSection->bodyLayout()->addWidget(netSummary);

		/* The one line that states why a request on this card will not be honoured: the endpoint that reads
		 * none of these, the platform that has no such switch, the rtmps path the plugin sends down the
		 * blocking route, the delay that turns dynamic bitrate off (AGENTS 9.14). */
		auto netNote = SecondaryLabel(QString());
		netNote->setObjectName("destNetNote_" + QString::fromStdString(id));
		connectionSection->bodyLayout()->addWidget(netNote);

		auto &net = destinationNetworkWidgets[id];
		net.override = netOverride;
		net.family = netFamily;
		net.family_row = netFamilyRow;
		net.bind = netBind;
		net.bind_row = netBindRow;
		net.dynamic_bitrate = netDyn;
		net.dynamic_bitrate_row = netDynRow;
		net.optimizations = netOptim;
		net.optimizations_row = netOptimRow;
		net.pacing = netPacing;
		net.pacing_row = netPacingRow;
		net.summary = netSummary;
		net.note = netNote;

		/* One write per control, and every write runs the card's own restatement: stage into
		 * [Stream-<id>], restate the rows from the model, mark the page dirty. Not
		 * MarkDestinationsChanged() - its deferred page rebuild collapses this card under the person editing
		 * it and destroys the widgets the next probe step addresses (AGENTS 9.12). */
		auto pushNet = [this, id, netOverride, netFamily, netBind, netDyn, netOptim, netPacing]() {
			/* Start from the card's own answer, so a control this restatement hides (the two Windows-only
			 * switches on another platform) keeps the value the card already carried instead of being
			 * written back to a default by a widget nobody can see. */
			StreamingDestinations::NetworkPolicy updated = destinationEdits.networkPolicy(id);
			updated.overridden = netOverride->isChecked();
			if (netFamily->currentData().isValid())
				updated.ip_family = netFamily->currentData().toString().toStdString();
			if (netBind->currentData().isValid())
				updated.bind_ip = netBind->currentData().toString().toStdString();
			updated.dynamic_bitrate = netDyn->isChecked();
			updated.network_optimizations = netOptim->isChecked();
			updated.tcp_pacing = netPacing->isChecked();
			destinationEdits.setNetworkPolicy(id, updated);
			RefreshDestinationNetworkState(id);
			TouchDestinations();
		};

		connect(netOverride, &QCheckBox::toggled, this, pushNet);
		connect(netFamily, &QComboBox::currentIndexChanged, this, pushNet);
		connect(netBind, &QComboBox::currentIndexChanged, this, pushNet);
		connect(netDyn, &QCheckBox::toggled, this, pushNet);
		connect(netOptim, &QCheckBox::toggled, this, pushNet);
		connect(netPacing, &QCheckBox::toggled, this, pushNet);

		/* Construction is not a transition: the tick and the fields were seeded from the model and fired
		 * nothing, so the state their handlers would have installed - which rows show, which are enabled,
		 * what the two grey lines say - is written by hand once, here (AGENTS 9.19). The endpoint editor
		 * reaches the same function on every change of the fields that decide the endpoint. */
		RefreshDestinationNetworkState(id);

		/* The endpoint editor goes at the top of the details, above the cost and the connection: it is
		 * built last because it needs the header-line closure just above, and it re-states that line each
		 * time one of its fields changes. The function returns the DestinationSection it built (the
		 * declaration is QWidget* because the class is private to this file), which is what the cast is
		 * for - the same reading as RefreshDestinationLadderState's. */
		auto serviceSection =
			static_cast<DestinationSection *>(BuildDestinationServiceSection(id, restate_card));
		detailsLayout->insertWidget(0, serviceSection);
		registerCardSection(serviceSection, true);
		/* The provider submenu lives inside that section and registers itself by destination id, so the
		 * card build reaches it the same way the restatement does: it is a detail of the endpoint, not
		 * the endpoint, so an opened card leaves it shut with the address it asks on its summary line. */
		if (auto *ladderSection = destinationLadderWidgets[id].provider_section.data())
			registerCardSection(static_cast<DestinationSection *>(ladderSection), false);

		/* What opening this card reveals - Service and Tracks, and no other of its sections (the rule is
		 * written where the sections are registered). The capture is by value because the build is
		 * finished here: this vector is a local of the loop body, and the connection outlives the
		 * iteration. Closing the card is not the rule's business - the card hides the whole body, and
		 * the next open re-lays it out from the same two names. */
		const auto openCardSections = [cardSections](bool open) {
			if (!open)
				return;
			for (const CardSectionRule &rule : cardSections) {
				if (rule.section)
					rule.section->setOpen(rule.opensWithCard);
			}
		};
		connect(expander, &QToolButton::toggled, details, openCardSections);
		/* A card rebuilt into its remembered open state gets the same shape as a card the user just
		 * clicked open - the structural edits (§9.12) rebuild every block, and a rebuild that opened
		 * all five sections would undo the collapse under the fingers of the person who made the edit. */
		openCardSections(open);

		DimBlockIfNeeded(block, !dest.enabled);
		destinationsBlocksLayout->addWidget(block);
	}

	if (destinationsEmptyLabel)
		destinationsEmptyLabel->setVisible(list.empty());

	UpdateDestinationsTotal();
}

/* What the profile would upload altogether: the sum over the enabled cards, recomputed by every card that
 * restates its own cost - one checkbox on one card moves the number the whole page reports. */
void OBSBasicSettings::UpdateDestinationsTotal()
{
	if (!destinationsTotalBitrateLabel)
		return;

	/* Sum over the enabled destinations - a disabled destination uploads nothing - and read each card's
	 * cost the way the card reads it, its provider ladder included. The model cannot see a ladder this
	 * dialog fetched, so a total built from the model alone would print less than the cards above it say,
	 * and the page's one number would be the one number a user cannot check (AGENTS 9.14). */
	long long total = 0;
	for (const auto &dest : destinationEdits.destinations()) {
		if (!dest.enabled)
			continue;

		QString ladderHeader, ladderRow, ladderDetails;
		long long ladderVideo = 0, ladderAudio = 0;
		DestinationLadderState(dest.id, ladderHeader, ladderRow, ladderDetails, ladderVideo, ladderAudio);

		auto cost = destinationEdits.bitrateFor(dest.id);
		ApplyLadderCost(cost, ladderVideo, ladderAudio);
		total += cost.videoKbps + cost.audioKbps;
	}

	destinationsTotalBitrateLabel->setText(
		total > 0 ? QTStr("Basic.Settings.Stream.Destinations.TotalUpload").arg(total)
			  : QTStr("Basic.Settings.Stream.Destinations.TotalUpload.None"));
	destinationsTotalBitrateLabel->setToolTip(QTStr("Basic.Settings.Stream.Destinations.TotalUpload.ToolTip"));
}

/* The "where does this stream go" part of a destination card. Every card needs an answer, because each
 * destination is a connection of its own: two destinations pointed at one stream key do not stream twice,
 * they get refused by the ingest. So the section offers three answers - a provider OBS knows, a server of the
 * user's own, nothing yet - and writes a service_<id>.json as soon as one of the two first is filled in, which
 * is what detaches a destination from the profile's service. The destination imported from the single-service
 * layout is not offered a fourth answer: it follows the profile's service.json, and the card shows it as the
 * provider or the server that service names, with the same fields under it.
 *
 * The fields never rebuild the card, because a rebuild would destroy the line edit halfway through a typed
 * stream key: a choice change shows and hides whole groups instead. */
QWidget *OBSBasicSettings::BuildDestinationServiceSection(const std::string &id,
							  const std::function<void()> &restate_header)
{
	StreamingDestinations &destinations = destinationEdits;

	auto section = new DestinationSection(QTStr("Basic.Settings.Stream.Destinations.Section.Service"),
					      QStringLiteral("destServiceToggle_") + QString::fromStdString(id));
	/* Named for the probe (AGENTS 8 rule 4): a case that asks "which row sits between which" reads this
	 * section's item order, and only a named widget can be asked. */
	section->setObjectName("destServiceSection_" + QString::fromStdString(id));

	auto form = new QFormLayout;
	form->setContentsMargins(0, 0, 0, 0);
	form->setHorizontalSpacing(10);
	/* The section is the tallest on the card and its rows are one decision each: the style's default
	 * vertical spacing put a paragraph's worth of air between a choice and the line that explains it. */
	form->setVerticalSpacing(4);
	form->setLabelAlignment(Qt::AlignLeft | Qt::AlignTop);
	form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
	section->bodyLayout()->addLayout(form);
	/* Named on the widget that OWNS the layout, for the probe's layout verb: it prints every item under
	 * its parent widget's name, and a card section's body is a plain QWidget. Unnamed, every section of
	 * every card prints as 'QWidget', and the placement question this section is asked - "does the audio
	 * row sit between the server rows and the stream key" - cannot be answered, because two parents with
	 * empty names compare equal and their item indices are not neighbours of one layout (AGENTS 8 rule 4,
	 * AGENTS 9.18). */
	if (QWidget *body = form->parentWidget())
		body->setObjectName("destServiceBody_" + QString::fromStdString(id));

	/* The section's inline message: `problem` says why an edit was refused, and is a form row under the
	 * fields that made it. The endpoint choice's explanation has no row of its own - this is the tallest
	 * section on the card - so `describe()` writes it into the endpoint combo's tooltip, where the choice
	 * is made, the way the provider's ingest sentence already sits on the provider combo. */
	auto problem = SecondaryLabel(QString());
	SetInlineMessage(problem, QString()); /* empty at build, so hidden at build */

	const auto endpoint = destinations.serviceEndpoint(id);
	/* The two service kinds this page can write. A destination whose file says something else (a WHIP
	 * endpoint, or one typed into the profile by hand) is described rather than edited: offering fields
	 * for it would rewrite the file into something the user did not type. The choice below is resolved
	 * from `endpoint` - the endpoint as a connection would use it - so a card that follows the profile's
	 * service needs no flag of its own here: the type of what it resolves to is the answer. */
	const bool writable = endpoint.type.empty() || endpoint.type == "rtmp_custom" || endpoint.type == "rtmp_common";

	auto choice = new QComboBox;
	/* Object names on the endpoint fields, as on the block's other controls: a stylesheet, or anything
	 * outside the page that has to address one card's fields, can then find them by name rather than by
	 * position in the layout. */
	choice->setObjectName("destinationEndpointChoice");
	/* Three answers, in the order they are met: a provider OBS knows, a server of the user's own, and
	 * nothing yet - which sits last because it is not a choice, it is a destination that cannot stream.
	 * The first two each write a service_<id>.json of their own. The state of the destination imported
	 * from the single-service layout is not an entry: it follows the profile's service.json, and that is a
	 * fact about where the values come from, not something the user chooses - so the card shows that
	 * destination as the entry naming the same connection, the provider when the profile's service names
	 * one and the own server when the profile is on custom (see `current` below). The list is also the
	 * same for every card, which is what the up and down buttons need: a card can be moved anywhere in the
	 * list, so no entry may belong to a position. Selection is by item data (findData) everywhere, so the
	 * order changes nothing about what a stored card resolves to. */
	choice->addItem(QTStr("Basic.Settings.Stream.Destinations.Service.Endpoint.Provider"),
			(int)EndpointChoice::KnownProvider);
	choice->addItem(QTStr("Basic.Settings.Stream.Destinations.Service.Endpoint.Custom"),
			(int)EndpointChoice::CustomServer);
	choice->addItem(QTStr("Basic.Settings.Stream.Destinations.Service.Endpoint.None"),
			(int)EndpointChoice::NotConfigured);
	choice->setToolTip(QTStr("Basic.Settings.Stream.Destinations.Service.Endpoint.ToolTip"));

	/* The entry the card opens on is the kind of endpoint it resolves to, and `endpoint` is that resolved
	 * value: a card that owns a service file reads its own, a card that follows the profile reads the
	 * profile's. That is the reading that sorts the import into the provider or the own-server entry
	 * without advertising it on the card, and the fields under the choice are prefilled from the same
	 * resolved endpoint - which is how the profile's provider, server and key show on a card that claims
	 * none of them as its own. A destination with nothing configured, one whose profile service has gone,
	 * and one whose endpoint this page cannot write (a WHIP service, a hand-typed profile service) all
	 * land on "no endpoint": that is what they are, and picking one of the entries makes it a file of the
	 * card's own. */
	EndpointChoice current = EndpointChoice::NotConfigured;
	if (writable && endpoint.type == "rtmp_common")
		current = EndpointChoice::KnownProvider;
	else if (writable && endpoint.type == "rtmp_custom")
		current = EndpointChoice::CustomServer;

	int choice_index = choice->findData((int)current);
	if (choice_index == -1)
		choice_index = choice->findData((int)EndpointChoice::NotConfigured);
	choice->setCurrentIndex(choice_index);
	/* Endpoint and provider on one row. The endpoint box needs the width of its longest entry - a
	 * hand-full of words - and the provider box needs a name from a list of 76, and each of those two
	 * answers costs the tallest card on the page a row of its own. So one spanning row carries both, with
	 * its two labels inside it: the form's label column stays as narrow as the Server and Stream key rows
	 * need it, and the pair sits above the group of fields the choice selects.
	 *
	 * The endpoint box is fixed at its own measurement - QComboBox::sizeHint() with AdjustToContents is
	 * the widest item plus the style's arrow, computed here from the three entries as they are added - and
	 * the provider takes every pixel left, because its content is the field that can be long ("Vault - by
	 * CommanderRoot", "Dolby OptiView Real-time") while the endpoint's is bounded by these very strings.
	 * A trailing spacer with the labels pinned to a fixed horizontal policy is what keeps the pair at the
	 * left: when the choice hides the provider (the own-server and the no-endpoint answers), the spare
	 * width goes to the spacer instead of being shared out between the widgets that remain, so the
	 * endpoint box never drifts from the width it was measured at. */
	auto endpointRow = new QWidget;
	endpointRow->setObjectName("destinationEndpointRow");
	auto endpointLayout = new QHBoxLayout(endpointRow);
	endpointLayout->setContentsMargins(0, 0, 0, 0);
	endpointLayout->setSpacing(10);

	auto endpointLabel = new QLabel(QTStr("Basic.Settings.Stream.Destinations.Service.Endpoint"));
	endpointLabel->setObjectName("destinationEndpointChoiceLabel");
	endpointLabel->setBuddy(choice);
	endpointLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);

	choice->setSizeAdjustPolicy(QComboBox::AdjustToContents);
	const int endpoint_need = choice->sizeHint().width();
	choice->setMinimumWidth(endpoint_need);
	choice->setMaximumWidth(endpoint_need);

	/* The provider this destination uploads through. A provider the list does not carry - a service the
	 * Stream page wrote by hand, a name from an older services.json - is left blank, not answered with the
	 * list's first entry: the card would then show a provider it does not stream through, and a blank
	 * field is what the card knows. Picking one from the list is the switch that gives the destination a
	 * file of its own. */
	auto providerList = new QComboBox;
	providerList->setObjectName("destinationEndpointProvider");
	providerList->addItems(CommonServiceProviders());
	if (writable && endpoint.type == "rtmp_common") {
		const int idx = providerList->findText(QString::fromStdString(endpoint.provider), Qt::MatchFixedString);
		providerList->setCurrentIndex(idx);
	}
	auto providerLabel = new QLabel(QTStr("Basic.Settings.Stream.Destinations.Service.Provider"));
	providerLabel->setObjectName("destinationEndpointProviderLabel");
	providerLabel->setBuddy(providerList);
	providerLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);

	endpointLayout->addWidget(endpointLabel, 0, Qt::AlignVCenter);
	endpointLayout->addWidget(choice, 0);
	endpointLayout->addWidget(providerLabel, 0, Qt::AlignVCenter);
	endpointLayout->addWidget(providerList, 1);
	endpointLayout->addStretch();
	form->addRow(endpointRow);

	/* What the endpoint choice means, in the combo's tooltip: the standing words about per-destination
	 * connections, then the sentence that belongs to the choice showing. The row under the combo that
	 * carried that sentence is gone - this is the tallest section on the card, and the sentence describes
	 * the combo, so it sits on it. The provider's ingest sentence moved onto its combo the same way. */
	auto endpoint_tip = [this, choice](const QString &why) {
		const QString base = QTStr("Basic.Settings.Stream.Destinations.Service.Endpoint.ToolTip");
		choice->setToolTip(why.isEmpty() ? base : base + "\n\n" + why);
	};

	/* One container per kind, so switching the choice hides and shows a group instead of tearing down the
	 * widgets of the one that was in use. */
	auto customBody = new QWidget;
	customBody->setObjectName("destServiceServerBody_" + QString::fromStdString(id));
	auto customForm = new QFormLayout(customBody);
	customForm->setContentsMargins(0, 0, 0, 0);
	customForm->setHorizontalSpacing(10);
	customForm->setVerticalSpacing(4);
	customForm->setLabelAlignment(Qt::AlignLeft | Qt::AlignTop);
	customForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

	auto serverEdit = new QLineEdit;
	serverEdit->setObjectName("destinationEndpointServer");
	serverEdit->setPlaceholderText("rtmp://host/app   srt://host:port   rists://host:port/streamid=...");
	serverEdit->setClearButtonEnabled(true);
	if (writable && endpoint.type == "rtmp_custom")
		serverEdit->setText(QString::fromStdString(endpoint.server));
	customForm->addRow(QTStr("Basic.Settings.Stream.Destinations.Service.Server"), serverEdit);

	/* The provider is not in this section's form: it sits on the endpoint's row, beside the choice that
	 * decides whether it exists at all (see the row above), and the sentence naming the ingest it uploads
	 * to is the combo's tooltip - describe() writes it, because a choice's consequence belongs where the
	 * choice is made and a row of its own costs the widest section on the card. */

	/* The key belongs to both kinds - it is the same field of the same settings object - so it sits once,
	 * below whichever group is showing. */
	auto keyBody = new QWidget;
	keyBody->setObjectName("destServiceKeyBody_" + QString::fromStdString(id));
	auto keyForm = new QFormLayout(keyBody);
	keyForm->setContentsMargins(0, 0, 0, 0);
	keyForm->setHorizontalSpacing(10);
	keyForm->setVerticalSpacing(4);
	keyForm->setLabelAlignment(Qt::AlignLeft | Qt::AlignTop);
	keyForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

	/* A stream key is a secret, so the card shows it the way the service form upstream does
	 * (properties-view.cpp AddText, OBS_TEXT_PASSWORD): the field is in Password echo mode and a
	 * checkable button beside it flips it, worded by the same locale keys the original uses - "Show"
	 * while masked, "Hide" once revealed. Cleartext by default is readable over a shoulder, in a
	 * screenshot, and in a window shared on a call; the value the field edits is unchanged, the
	 * provider request sends the key in the body (logged censored), and the probe masks a
	 * password-echo field so a collected log cannot carry it either. */
	auto keyRow = new QWidget;
	keyRow->setObjectName("destinationEndpointKeyRow");
	auto keyLayout = new QHBoxLayout(keyRow);
	keyLayout->setContentsMargins(0, 0, 0, 0);
	keyLayout->setSpacing(6);

	auto keyEdit = new QLineEdit;
	keyEdit->setObjectName("destinationEndpointKey");
	keyEdit->setClearButtonEnabled(true);
	keyEdit->setEchoMode(QLineEdit::Password);
	/* The field's own declaration that it carries a secret, which the test surface reads so a probe run
	 * cannot print the key - not even after the user revealed it in the UI (echo mode says Normal then,
	 * and a mask keyed on it alone would write the secret into a collected log). */
	keyEdit->setProperty("pregateSecret", true);
	keyEdit->setToolTip(QTStr("Basic.Settings.Stream.Destinations.Service.Key.ToolTip"));
	if (!endpoint.key.empty())
		keyEdit->setText(QString::fromStdString(endpoint.key));

	auto showKey = new QPushButton(QTStr("Show"));
	showKey->setObjectName("destinationEndpointKeyShow");
	showKey->setCheckable(true);
	showKey->setToolTip(QTStr("Basic.Settings.Stream.Destinations.Service.Key.Show.ToolTip"));

	keyLayout->addWidget(keyEdit, 1);
	keyLayout->addWidget(showKey);
	keyForm->addRow(QTStr("Basic.Settings.Stream.Destinations.Service.Key"), keyRow);

	connect(showKey, &QPushButton::toggled, keyEdit,
		[keyEdit](bool revealed) { keyEdit->setEchoMode(revealed ? QLineEdit::Normal : QLineEdit::Password); });
	connect(showKey, &QPushButton::toggled, this,
		[showKey](bool revealed) { showKey->setText(revealed ? QTStr("Hide") : QTStr("Show")); });

	form->addRow(customBody);

	/* The audio this destination uploads, between the endpoint rows and the stream key: which of the six
	 * mixes go up, and - for the services that take one - the VOD copy of a mix. The advanced Output page
	 * has always carried this answer for the whole profile: the two pages of `advStreamTrackWidget`
	 * (radios `advOutTrack1..6` for one mix, checkboxes `advOutMultiTrack1..6` for several, the page chosen
	 * by `SwapMultiTrack`) and the Twitch VOD row `UpdateVodTrackSetting` builds. A session of several
	 * endpoints asks several questions at once, so the row moves to the card (AGENTS 9.1) and the engine
	 * reads it per connection (`AttachStreamEncoders`, `PrepareMultitrackSession`); the profile-wide rows
	 * stay as the answer of a card that never touched this one (AGENTS 9.11).
	 *
	 * Both shapes are BUILT for every card and the restatement owns which shows (AGENTS 9.2): a freshly
	 * added destination has no endpoint at all, so a row built behind an endpoint test would never exist
	 * for it, and picking a provider afterwards would have nothing to reveal.
	 *
	 * Nothing here is gated on the GoLive tick: how many audio tracks a connection carries is the
	 * endpoint's own support, not the provider API's (AGENTS 3e) - a plain RTMP endpoint can be given six. */
	auto audioBox = new QWidget;
	audioBox->setObjectName("destAudioRow_" + QString::fromStdString(id));
	auto audioBoxLayout = new QVBoxLayout(audioBox);
	audioBoxLayout->setContentsMargins(0, 0, 0, 0);
	audioBoxLayout->setSpacing(4);

	auto audioRadioRow = new QWidget;
	audioRadioRow->setObjectName("destAudioRadioRow_" + QString::fromStdString(id));
	auto audioRadioLayout = new QHBoxLayout(audioRadioRow);
	audioRadioLayout->setContentsMargins(0, 0, 0, 0);
	audioRadioLayout->setSpacing(8);

	auto audioCheckRow = new QWidget;
	audioCheckRow->setObjectName("destAudioCheckRow_" + QString::fromStdString(id));
	auto audioCheckLayout = new QHBoxLayout(audioCheckRow);
	audioCheckLayout->setContentsMargins(0, 0, 0, 0);
	audioCheckLayout->setSpacing(8);

	/* The VOD row: its own container for the six numbers, because QRadioButton's automatic exclusivity
	 * is scoped to siblings that share a parent - one parent for both rows would make the VOD number and
	 * the single-mix number exclude each other, which is not the state of a Twitch card. */
	auto audioVodRow = new QWidget;
	audioVodRow->setObjectName("destAudioVodRow_" + QString::fromStdString(id));
	auto audioVodLayout = new QHBoxLayout(audioVodRow);
	audioVodLayout->setContentsMargins(0, 0, 0, 0);
	audioVodLayout->setSpacing(8);

	auto audioVodEnable = new QCheckBox(QTStr("Basic.Settings.Output.Adv.TwitchVodTrack"));
	audioVodEnable->setObjectName("destAudioVodEnable_" + QString::fromStdString(id));
	audioVodLayout->addWidget(audioVodEnable);
	audioVodLayout->addSpacing(10);

	auto audioVodInner = new QWidget;
	audioVodInner->setObjectName("destAudioVodTracks_" + QString::fromStdString(id));
	auto audioVodInnerLayout = new QHBoxLayout(audioVodInner);
	audioVodInnerLayout->setContentsMargins(0, 0, 0, 0);
	audioVodInnerLayout->setSpacing(8);

	std::vector<QRadioButton *> audioRadios;
	std::vector<QCheckBox *> audioChecks;
	std::vector<QRadioButton *> audioVodRadios;
	for (int mix = 1; mix <= MAX_AUDIO_MIXES; mix++) {
		const QString n = QString::number(mix);
		const QString suffix = "_" + n;

		auto radio = new QRadioButton(n);
		radio->setObjectName("destAudioTrack_" + QString::fromStdString(id) + suffix);
		/* The same accessible names the advanced page gives its own track numbers, so a screen
		 * reader says which mix a digit stands for on this row as well. */
		radio->setAccessibleName(
			QTStr(("Basic.Settings.Output.Adv.Audio.Track" + std::to_string(mix)).c_str()));
		audioRadioLayout->addWidget(radio);
		audioRadios.push_back(radio);

		auto check = new QCheckBox(n);
		check->setObjectName("destAudioCheck_" + QString::fromStdString(id) + suffix);
		check->setAccessibleName(
			QTStr(("Basic.Settings.Output.Adv.Audio.Track" + std::to_string(mix)).c_str()));
		audioCheckLayout->addWidget(check);
		audioChecks.push_back(check);

		auto vod = new QRadioButton(n);
		vod->setObjectName("destAudioVod_" + QString::fromStdString(id) + suffix);
		vod->setAccessibleName(QTStr(("Basic.Settings.Output.Adv.Audio.Track" + std::to_string(mix)).c_str()));
		audioVodInnerLayout->addWidget(vod);
		audioVodRadios.push_back(vod);
	}

	audioRadioLayout->addStretch();
	audioCheckLayout->addStretch();
	audioVodInnerLayout->addStretch();
	audioVodLayout->addWidget(audioVodInner);

	/* Each shape says what it asks, because the two rows answer different questions and only one of them
	 * is showing: a number on the radio row is the mix this connection uploads; a tick on the checklist is
	 * one track of several. A row whose meaning the user has to guess is a number they learn not to trust
	 * (AGENTS 9.14). */
	audioRadioRow->setToolTip(QTStr("Basic.Settings.Stream.Destinations.Audio.Radio.ToolTip"));
	audioCheckRow->setToolTip(QTStr("Basic.Settings.Stream.Destinations.Audio.Check.ToolTip"));
	audioVodRow->setToolTip(QTStr("Basic.Settings.Stream.Destinations.Audio.Vod.ToolTip"));

	audioBoxLayout->addWidget(audioRadioRow);
	audioBoxLayout->addWidget(audioCheckRow);
	audioBoxLayout->addWidget(audioVodRow);

	auto audioLabel = new QLabel(QTStr("Basic.Settings.Stream.Destinations.Audio.Tracks"));
	audioLabel->setObjectName("destAudioLabel_" + QString::fromStdString(id));
	audioLabel->setBuddy(audioRadioRow);
	audioLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
	/* Registered by id, so the restatement reaches these widgets without rebuilding the card: the endpoint
	 * editor calls RefreshDestinationLadderState on every keystroke of the server and key lines and on
	 * every provider picked, and the shape of this row is derived from that endpoint (AGENTS 9.1). The
	 * pointers are QPointer because a page rebuild deletes the card and a state restated afterwards has to
	 * drop rather than touch freed memory (AGENTS 8 rule 3), and a rebuilt widget is hidden, not gone. */
	auto &audio = destinationLadderWidgets[id];
	audio.audio_row = audioBox;
	audio.audio_label = audioLabel;
	audio.audio_radio_row = audioRadioRow;
	audio.audio_check_row = audioCheckRow;
	audio.audio_vod_row = audioVodRow;
	audio.audio_vod_enable = audioVodEnable;
	audio.audio_radios.assign(audioRadios.begin(), audioRadios.end());
	audio.audio_checks.assign(audioChecks.begin(), audioChecks.end());
	audio.audio_vod_radios.assign(audioVodRadios.begin(), audioVodRadios.end());

	/* One write per control, and every write runs the card's own closures: stage into [Stream-<id>],
	 * restate the row from the model, restate the header line (the cost the card uploads), and
	 * mark the page dirty. Not MarkDestinationsChanged() - its deferred page rebuild collapses every card
	 * mid-edit and destroys the widgets the next probe step addresses (AGENTS 9.12). */
	auto current_mask = [audioChecks]() {
		unsigned mask = 0;
		for (size_t i = 0; i < audioChecks.size(); i++) {
			if (audioChecks[i]->isChecked())
				mask |= (1u << i);
		}
		return mask;
	};
	auto current_vod_index = [audioVodRadios]() {
		for (size_t i = 0; i < audioVodRadios.size(); i++) {
			if (audioVodRadios[i]->isChecked())
				return static_cast<int>(i) + 1;
		}
		return 0;
	};
	auto touch_audio = [this, id, restate_header]() {
		RefreshDestinationAudioState(id);
		restate_header();
		/* The tracks the pane lists follow the tracks the card uploads: ticking mix 2 here gains that
		 * track's definition in the Audio tracks list in the same click, rather than on the next time the
		 * dialog is opened (the request of 2026-12-09 - the pane is the track's surface, so a wire state
		 * with no row is a feature that stopped working in silence). Idempotent and quiet when the mix
		 * already has its definition, which is why a per-keystroke path may call it; `false` because this
		 * closure performs the restatement itself, once (§9.12). */
		SeedAudioTrackDefs(false);
		TouchDestinations();
	};

	for (size_t i = 0; i < audioRadios.size(); i++) {
		const int mix = static_cast<int>(i) + 1;
		connect(audioRadios[i], &QRadioButton::toggled, this, [this, id, mix, touch_audio](bool on) {
			if (!on)
				return; // a radio group answers its choice once, on the box that went on
			destinationEdits.setAudioTrackMixer(id, mix);
			touch_audio();
		});
	}
	for (size_t i = 0; i < audioChecks.size(); i++) {
		connect(audioChecks[i], &QCheckBox::toggled, this, [this, id, current_mask, touch_audio](bool) {
			/* The whole row is written from the six boxes, so the mask is the state the
				 * user sees - not the box they just clicked added to a value the widgets
				 * disagreed with. */
			destinationEdits.setAudioTrackMask(id, current_mask());
			touch_audio();
		});
	}
	connect(audioVodEnable, &QCheckBox::toggled, audioVodInner, &QWidget::setEnabled);
	connect(audioVodEnable, &QCheckBox::toggled, this, [this, id, current_vod_index, touch_audio](bool on) {
		destinationEdits.setVodTrackPolicy(id, on, current_vod_index());
		touch_audio();
	});
	for (size_t i = 0; i < audioVodRadios.size(); i++) {
		const int mix = static_cast<int>(i) + 1;
		connect(audioVodRadios[i], &QRadioButton::toggled, this,
			[this, id, mix, audioVodEnable, touch_audio](bool on) {
				if (!on || !audioVodEnable->isChecked())
					return; // the row's number answers only while the copy is on
				destinationEdits.setVodTrackPolicy(id, true, mix);
				touch_audio();
			});
	}

	/* The row shows in the shape the endpoint answers, from the model - built once at page open is the
	 * state the endpoint had when the page opened, and the review found that state standing after the user
	 * picked a provider. */
	RefreshDestinationAudioState(id);

	form->addRow(audioLabel, audioBox);
	form->addRow(keyBody);

	/* The provider submenu, directly under the stream-key row that ends with the Go-Live tick, and in
	 * the card's own collapsible shape (the same DestinationSection as the "Upload bandwidth" block:
	 * a chevron, a title, a one-liner that answers the section's question while it is shut).
	 *
	 * Everything the Go-Live request owns lives inside it - the fetch button, the box that overrides
	 * the provider address, the address field and the two lines that answer them, and the session
	 * parameters the fetched ladder feeds. They are the provider's fields, not the endpoint's and not
	 * the encoder's, and with the tick off none of them has a job: the whole submenu is gated on the
	 * tick (RefreshDestinationLadderState), which is what keeps the card short for a destination that
	 * streams on its own encoders.
	 *
	 * Named for the probe, as every widget a case measures (AGENTS 8 rule 4) - its toggle named with it,
	 * because this one starts **shut**: an opened card opens Service and Tracks only (the user's rule of
	 * 2026-12-01), so the fetch button, the override box and the session parameters are one deliberate
	 * click away, and the address they work on stays readable on the section's summary line until then.
	 * Once open, its collapse state is the user's - nothing restates it per field change. */
	auto goLiveSection = new DestinationSection(QTStr("Basic.Settings.Stream.Destinations.Section.GoLive"),
						    QStringLiteral("destGoLiveToggle_") + QString::fromStdString(id));
	goLiveSection->setObjectName("destGoLiveSection_" + QString::fromStdString(id));
	/* No line of its own: this section sits **inside** the Service section's form, so it would be the
	 * third outline in a row (card, Service, itself) - the user's call of 2026-12-14. Its rows keep the
	 * indent, so it still reads as belonging to Service; what it no longer claims is a border. */
	goLiveSection->setSectionLine(false);
	destinationLadderWidgets[id].provider_section = goLiveSection;
	/* The two body inspectors, at the right end of this section's **header line** (round 106, the user's
	 * placement of 2026-12-06; round 105 had them on the provider's own row).
	 *
	 * The Go-Live request and its answer used to be LOG_INFO lines, which made one Settings open with
	 * three ladder cards 741 of that session's 954 log lines (measured 2026-12-06) and then, once they
	 * moved to DEBUG, left the user with no way at all to ask "what are we sending that provider, and
	 * what did it say back". A log is where a machine reads a body; a person wants a window.
	 *
	 * The header is where that question is already standing answered: the line's summary **is** the
	 * address these two bodies are about, so the request and its answer sit beside the endpoint they
	 * belong to - and the header is the half of a section that stays visible while its body is shut, so
	 * nothing is hidden behind a click the way the fetch button is. On the provider row they were worse
	 * than merely further from what they describe: two dropdowns plus two buttons exceeded the dialog's
	 * minimum width and the row overflowed - `POST data` clipped at the right edge, `Show` with it (the
	 * user's screenshot of the same day). Here the line's label is an ElidedLabel (Ignored policy,
	 * minimum 0, the stretch), so an appended widget keeps its own width and the address loses only
	 * pixels, never information - AGENTS 9.18's "give the widget the width its content needs".
	 *
	 * Built for every card and gated by the tick in RestateGoLiveBodyButtons like every other provider
	 * control (AGENTS 9.2); being children of the section, they also leave the card with it when the
	 * tick is off. They open a **non-modal** window: a debug view that blocks the card it describes is
	 * not a debug view, and a visible modal here would also refuse the main window's close
	 * (AGENTS 9.10). */
	auto postButton = new QPushButton(QTStr("Basic.Settings.Stream.Destinations.GoLive.PostData"));
	postButton->setObjectName("destinationGoLivePost_" + QString::fromStdString(id));
	postButton->setToolTip(QTStr("Basic.Settings.Stream.Destinations.GoLive.PostData.ToolTip"));
	postButton->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
	auto responseButton = new QPushButton(QTStr("Basic.Settings.Stream.Destinations.GoLive.ResponseData"));
	responseButton->setObjectName("destinationGoLiveResponse_" + QString::fromStdString(id));
	responseButton->setToolTip(QTStr("Basic.Settings.Stream.Destinations.GoLive.ResponseData.ToolTip"));
	responseButton->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
	destinationLadderWidgets[id].post_button = postButton;
	destinationLadderWidgets[id].response_button = responseButton;
	connect(postButton, &QPushButton::clicked, this, [this, id]() { ShowGoLiveBodyWindow(id, false); });
	connect(responseButton, &QPushButton::clicked, this, [this, id]() { ShowGoLiveBodyWindow(id, true); });
	goLiveSection->headerLayout()->addWidget(postButton, 0, Qt::AlignVCenter);
	goLiveSection->headerLayout()->addWidget(responseButton, 0, Qt::AlignVCenter);
	form->addRow(goLiveSection);

	form->addRow(problem);

	/* The address this destination asks for its configuration, on the service section: under the button
	 * that dials it, behind the box that turns it on.
	 *
	 * A destination's own address is the exception, not the rule - a built-in provider ships one (the
	 * field in services.json that rtmp-common.c copies into the service's settings), and the stream asks
	 * there unless this field says otherwise. So the field sits behind a checkbox that names what it
	 * replaces: unticked, the card shows nothing to fill in and the fetch's tooltip and the ladder note
	 * carry the address that will be asked; ticked, the field is the destination's own and lands in that
	 * destination's service_<id>.json. It used to be a launch parameter - --config-url was read in front
	 * of the service's own setting, which was tolerable while a profile had one stream and cannot work per
	 * destination, and a flag that outranks the card leaves the card's value unreadable and untestable
	 * (AGENTS 9.1).
	 *
	 * The box is a view of the model, not a second switch: it starts ticked exactly when the destination
	 * carries an address of its own, and un-ticking clears that value - the same write as the field's clear
	 * button, the same fallback the address read implements (multitrackLadderAddressFrom). No new profile
	 * key, so nothing to sweep and no state a session can read that the card does not show (AGENTS 9.11).
	 * Un-ticking a card that carries nothing writes nothing: setServiceSetting stages the profile's service
	 * as the destination's own on a first write, and a checkbox must not do that to a card that follows the
	 * profile.
	 *
	 * "Carries an address of its own" is keyed on ownServiceSetting(), and that is a second rule, not a
	 * spelling of the first. Keying it on ownsService() plus serviceSetting() - as this did - reads the
	 * service the endpoint resolves to, which is the provider's own settings twice over: for a card that
	 * follows the profile, the profile's service; for a card that owns a built-in provider, the fields
	 * rtmp-common.c copies out of services.json into the service it creates. The first fall-through
	 * ticked the box on a card that owns nothing, filled its field with the service's URL, and armed the
	 * clear branch, whose guard read the same fall-through: un-ticking that card staged the whole profile
	 * service (stream key included) as the card's own file and dropped the address - the detach the
	 * paragraph above forbids. Measured on the review profile's built-in Twitch card, whose probe line
	 * printed own='<the address the service ships>' with no OwnService key behind it.
	 *
	 * The second is the same defect one level in, and it survived that fix: a built-in card DOES own a
	 * service_<id>.json, so ownsService() answers true for it, and the provider that file names ships an
	 * address. So the box came up ticked on every card of a built-in provider, its field was prefilled
	 * with the provider's URL, and a card un-ticked, Applied and reopened came back ticked - the clear
	 * removes the key, the read puts the shipped one back. The prefill is what made it permanent:
	 * applyFields() carries "the address the user typed" across an endpoint change, so the provider's URL
	 * was written into the file as though the user had typed it, and from then on the box was ticked by
	 * the code's own write. Measured on the review profile: service_rtmplivetwitchtv.json carries the
	 * shipped URL, service_twitch2.json (the card where un-ticking was Applied and nothing else was
	 * touched) does not - and both cards showed the box ticked. The address a session dials is still the
	 * effective one (multitrackLadderAddress: own first, shipped second, AGENTS 9.1); only this widget's
	 * question is the narrower one. */
	const QString ownUrl =
		QString::fromStdString(destinationEdits.ownServiceSetting(id, "multitrack_video_configuration_url"));
	/* The box is a view of that value and nothing else: ticked exactly when this card's own file - or a
	 * staged edit of it - carries an address, so the address a built-in provider ships never ticks it,
	 * and un-ticking clears a value the card wrote. The greyed placeholder keeps naming the shipped
	 * address, which is where the request goes while the box is off. */

	auto overrideBox = new QCheckBox(QTStr("Basic.Settings.Stream.Destinations.MtvConfigUrl.Override"));
	overrideBox->setObjectName("destMtvConfigUrlOverride_" + QString::fromStdString(id));
	overrideBox->setChecked(!ownUrl.isEmpty());

	/* The Go-Live switch, at the right end of the stream-key row - to the right of the button that reveals
	 * the key, because the request this tick reveals carries that key: the secret and the decision to send
	 * it belong on one row. It is a real switch, per destination: off, this destination sends no
	 * GetClientConfiguration request, uses no provider-supplied publish key and streams with the encoders
	 * on its card; the provider controls (the fetch button, the box that overrides its address, the address
	 * field, that field's refusal line and the fetch's status line) hide with it, because a card whose
	 * provider is switched off has nothing for them to do.
	 *
	 * The value is [Stream-<id>] EnableMultitrackVideo - the key the retired card checkbox wrote, read
	 * again by the rule that arms a session (StreamingDestinations::multitrackEnabled inside
	 * hasMultitrackLadder), and the loader's sweep of it is gone: a swept key cannot be re-armed by a
	 * widget, the sweep is the retirement (AGENTS 9.5/9.11). The value a profile that never carried the
	 * key shows is the endpoint's own answer - on where a ladder exists to ask for (the address the service
	 * ships, an address written on the card, a developer-mode ladder file or a usable profile ladder), off
	 * where there is nothing to ask. The arming read keeps "absent means on" (multitrackEnabled), and the
	 * two agree wherever a ladder exists, so the default moves the widget and not the stream
	 * (StreamingDestinations::multitrackTickState; t55 pins the pair).
	 *
	 * A profile key, not a service setting: setServiceSetting() on a card that follows the profile stages
	 * the profile's whole service - stream key included - as the card's own, so a tick that only switches a
	 * feature off would detach a card that never asked for its own endpoint. */
	auto goLive = new QCheckBox(QTStr("Basic.Settings.Stream.Destinations.GoLive.Enable"));
	goLive->setObjectName("destGoLiveEnable_" + QString::fromStdString(id));
	goLive->setToolTip(QTStr("Basic.Settings.Stream.Destinations.GoLive.Enable.ToolTip"));
	/* The state shown is the model's tick rule, not the stored key alone: a destination with no ladder to
	 * ask for starts switched off (StreamingDestinations::multitrackTickState). The restatement below is
	 * the owner of both the tick and its tooltip - the card's build ends with it - so this line only puts
	 * the widget in a legal state before the first restatement runs. */
	goLive->setChecked(destinationEdits.multitrackTickState(id, MultitrackVideoDeveloperModeEnabled()));
	keyLayout->addWidget(goLive);
	/* Not through the `ladder` reference below: that is taken after the address row exists, and the
	 * checkbox lives on the key row, which is built before it. Indexing the map here creates the entry
	 * the later reference then reads. */
	destinationLadderWidgets[id].enable = goLive;
	connect(goLive, &QCheckBox::toggled, this, [this, id](bool on) {
		destinationEdits.setConfigBool(id, "EnableMultitrackVideo", on);
		/* The session log names which of the two a run used (AGENTS 9.11); this is the moment the user
		 * chose it. Staged, like every other key of this page: the tick moves the card and arms the
		 * provider ask below, and it is Apply/OK that writes the profile a session reads - Cancel drops
		 * it (AGENTS 9.12, StreamingDestinations::setStagingProfileKeys). */
		blog(LOG_INFO, "streaming destination '%s': the GoLive API is %s on its card", id.c_str(),
		     on ? "enabled" : "disabled");
		TouchDestinations();
		/* Switching the provider on is a decision to ask it: the card dials the request the press
		 * would dial. Switching it off spends nothing - the guard in RunAutoLadderFetch reads the
		 * same tick and refuses. */
		RefreshDestinationLadderState(id, on);
		if (on) {
			/* Armed here, and not only by the generic re-arm above, for two reasons: the tick is the
			 * decision to ask at all, so the ask must not depend on the re-arm reading the tick as a moved
			 * value; and the request has to be named by what caused it. The person who switched the
			 * provider on has to see what came back - the renditions, their codecs, sizes, rates and
			 * bitrates - because that is the surface their encode changes are made on.
			 *
			 * Nothing is written by this. The answer stages into destinationEdits, the dialog's own
			 * model; Apply or OK is what puts it into the profile, and Cancel drops it without a trace
			 * (AGENTS 9.1: one read, one owner - the card, not a launch-time override).
			 *
			 * The delay is 0, because the tick is a PICK and not a keystroke: one signal is one whole value,
			 * and the person who switched the provider on is standing at the card waiting for its answer -
			 * the same rule the card's own claim rows follow (AGENTS 9.14). The provider's budget is still
			 * managed: the per-card floor in RunAutoLadderFetch holds an ask that lands beside one already on
			 * the wire and says so in the log, so immediacy here costs the provider nothing it was not
			 * already going to be asked for. */
			RequestLadderFetchForDestination(id, 0, "the GoLive API was enabled on its card");
		}
	});

	/* The address of the destination's own, on the row the fetch row above it gates. The label sits inside
	 * the row and not in the form's label column on purpose: naming this field
	 * ("GoLive API URL") is longer than every other label of the section, and a label in the
	 * column would push the Server, provider and stream key fields to the right for the sake of a field
	 * that is hidden most of the time. */
	auto urlRow = new QWidget;
	urlRow->setObjectName("destMtvConfigUrlRow_" + QString::fromStdString(id));
	auto urlLayout = new QHBoxLayout(urlRow);
	urlLayout->setContentsMargins(0, 0, 0, 0);
	urlLayout->setSpacing(10);
	auto urlLabel = new QLabel(QTStr("Basic.Settings.Stream.Destinations.MtvConfigUrl.Label"));
	/* Named, so the probe can read the wording of the field a card shows: the label carries the name of
	 * the API in the UI's own words, and a rename that reaches one widget and not the other is a
	 * vocabulary split the card cannot be judged from (§8 rule 4, §9.2). */
	urlLabel->setObjectName("destMtvConfigUrlLabel_" + QString::fromStdString(id));
	auto urlEdit = new QLineEdit(ownUrl);
	urlEdit->setObjectName("destMtvConfigUrl_" + QString::fromStdString(id));
	urlEdit->setClearButtonEnabled(true);
	urlEdit->setToolTip(QTStr("Basic.Settings.Stream.Destinations.MtvConfigUrl.ToolTip"));
	auto urlProblem = SecondaryLabel(QString());
	SetInlineMessage(urlProblem, QString()); /* empty at build, so hidden at build */
	urlLayout->addWidget(urlLabel);
	urlLayout->addWidget(urlEdit, 1);
	/* The rows are added once the fetch button exists, below: fetch row, then this one, then its refusal,
	 * then the fetch's status line. */

	auto &ladder = destinationLadderWidgets[id];
	ladder.address = urlEdit;
	ladder.address_label = urlLabel;
	ladder.override = overrideBox;

	connect(overrideBox, &QCheckBox::toggled, this, [this, id, urlEdit, urlProblem](bool on) {
		SetInlineMessage(urlProblem, QString());
		if (on) {
			/* Ticking asks for the address, and the value is typed after. Nothing is staged:
			 * a destination with nothing written asks where its service ships. */
			RefreshDestinationLadderState(id, true);
			urlEdit->setFocus();
			return;
		}
		/* Read own-only, with no fall-through: the answer is what this card's own file - or a staged
		 * edit of it) that carries the key - not what the service it resolves to carries, which for a
		 * built-in provider, what the provider ships. A card that wrote nothing has nothing to clear. */
		const std::string own = destinationEdits.ownServiceSetting(id, "multitrack_video_configuration_url");
		if (!own.empty()) {
			std::string conflicting;
			QString error;
			if (!destinationEdits.setServiceSetting(id, "multitrack_video_configuration_url", std::string(),
								&conflicting, &error)) {
				const QString why =
					!conflicting.empty()
						? QTStr("Basic.Settings.Stream.Destinations.Service.Error.DuplicateNamed")
							  .arg(QString::fromStdString(conflicting))
						: error;
				SetInlineMessage(urlProblem, why);
				blog(LOG_WARNING,
				     "streaming destination '%s': clearing the ladder address was refused: %s",
				     id.c_str(), why.toUtf8().constData());
			} else {
				urlEdit->clear();
				blog(LOG_INFO,
				     "streaming destination '%s': the ladder address is cleared, the service's own is asked",
				     id.c_str());
			}
			TouchDestinations();
		}
		RefreshDestinationLadderState(id, true);
	});

	connect(urlEdit, &QLineEdit::editingFinished, this, [this, id, urlEdit, urlProblem, overrideBox]() {
		const QString value = urlEdit->text().trimmed();
		/* The session log should be able to say what the page set, per destination: this address is
		 * where the ladder request goes, and the fetch's own line names the address a session
		 * actually asked. */
		blog(LOG_INFO, "streaming destination '%s': the ladder address is now '%s'", id.c_str(),
		     value.toUtf8().constData());

		std::string conflicting;
		QString error;
		if (!destinationEdits.setServiceSetting(id, "multitrack_video_configuration_url", value.toStdString(),
							&conflicting, &error)) {
			const QString why =
				!conflicting.empty()
					? QTStr("Basic.Settings.Stream.Destinations.Service.Error.DuplicateNamed")
						  .arg(QString::fromStdString(conflicting))
					: error;
			SetInlineMessage(urlProblem, why);
			blog(LOG_WARNING, "streaming destination '%s': the ladder address was refused: %s", id.c_str(),
			     why.toUtf8().constData());
			return;
		}

		SetInlineMessage(urlProblem, QString());
		/* Typing an address is taking one of the destination's own, so the box that says so follows
		 * the value; clearing the field gives it back to the service. */
		if (overrideBox)
			overrideBox->setChecked(!value.isEmpty());
		/* Typing the address is the strongest claim of intent to ask: the field exists to point the
		 * request somewhere the service does not ship. The edit is staged by the line above, so the
		 * ask that follows this restatement dials the address just typed, not the saved one. */
		RefreshDestinationLadderState(id, true);
		/* Staged: Apply writes service_<id>.json (invariant 8), and the destination took an endpoint of
		 * its own on the way there. */
		TouchDestinations();
	});

	/* Ask this destination's provider what it recommends, with the claim the stream will use
	 * (constructMultitrackClaim) - the preview on the card and the plan the session runs are then answers
	 * to the same request. Offered, never applied: nothing here creates an encoder definition, and the
	 * stream start fetches its own answer (invariant 13). Enabled only where the card carries an address to
	 * ask, because the ladder is the switch (AGENTS 9.1), and the key stays in the request body, never in
	 * the logged address (AGENTS 9.3). It sits by the endpoint fields because createService() honours a
	 * staged edit: the endpoint just typed is the endpoint asked about, before Apply has written it. */
	auto fetchButton = new QPushButton(QTStr("Basic.Settings.Stream.Destinations.Fetch"));
	fetchButton->setObjectName("destMtvFetch_" + QString::fromStdString(id));
	/* One read answers both questions the button poses: which address this card would ask, and whether it
	 * can ask it at all (multitrackLadderAddress - the destination's own value, else the address its
	 * service ships, which is what a built-in provider carries in services.json). The address is the switch
	 * (AGENTS 9.1), so the enablement and the fetch cannot drift apart, and the tooltip names the endpoint
	 * the click will contact: a button that says "fetch" without saying where is one the user cannot judge,
	 * and the probe scores the address off full='..' (§9.2). The key never enters the address (AGENTS 9.3) -
	 * it travels in the request body, and the tooltip is the address alone.
	 *
	 * The state is not computed where the button is built: the endpoint moves under the user, so the
	 * button is registered and RefreshDestinationLadderState owns its enablement and this tooltip - once
	 * at build, and again on every change of the fields the address is read from. */
	destinationLadderWidgets[id].fetch = fetchButton;
	auto fetchStatus = SecondaryLabel(QString());
	SetInlineMessage(fetchStatus, QString()); /* empty at build, so hidden at build */
	fetchStatus->setObjectName("destMtvFetchStatus_" + QString::fromStdString(id));
	connect(fetchButton, &QPushButton::clicked, this,
		[this, id, fetchButton, fetchStatus]() { FetchDestinationLadder(id, fetchButton, fetchStatus); });
	/* The row the box and the button share: the box decides whether the destination asks an address of its
	 * own, and the button dials exactly that address, so the switch and the action that obeys it sit on one
	 * row - and the field the box shows appears directly under them, gated by the box and never by a row
	 * that vanishes with its own control (RefreshDestinationLadderState hides field and label, and the box
	 * stays to put them back). */
	auto fetchRow = new QWidget;
	fetchRow->setObjectName("destMtvFetchRow_" + QString::fromStdString(id));
	auto fetchLayout = new QHBoxLayout(fetchRow);
	fetchLayout->setContentsMargins(0, 0, 0, 0);
	fetchLayout->setSpacing(10);
	fetchLayout->addWidget(fetchButton);
	fetchLayout->addWidget(overrideBox);
	fetchLayout->addStretch();

	goLiveSection->bodyLayout()->addWidget(fetchRow);
	goLiveSection->bodyLayout()->addWidget(urlRow);
	goLiveSection->bodyLayout()->addWidget(urlProblem);
	goLiveSection->bodyLayout()->addWidget(fetchStatus);

	/* The session parameters the ladder feeds - request max tracks, the bandwidth and track ceilings,
	 * the extra canvas, the copy of what this destination uploads - move in here as well. They sit in
	 * the card's Tracks section today, where the card builder puts them, and they are not
	 * the encoder's numbers: the provider's answer is what they bound, and the Go-Live tick is what
	 * makes them mean anything.
	 *
	 * The card builds that block before this function runs (the card calls it through
	 * detailsLayout->insertWidget(0, ...) after the ladder block) and registers the box by destination
	 * id, so the relocation is a take-out-and-add of that one widget: no widget is rebuilt, and every
	 * object name and every connection the probe and the cases address survives, which is the rule a
	 * relocation has to keep (AGENTS 8 rule 4). The box keeps its own gate - a destination with no
	 * address to ask and no developer-mode ladder has no session parameters to state - inside a submenu
	 * the tick already gates. */
	if (const auto params = destinationLadderWidgets[id].box) {
		if (auto host = params->parentWidget()) {
			if (auto hostLayout = host->layout())
				hostLayout->removeWidget(params);
		}
		goLiveSection->bodyLayout()->addWidget(params);
	}

	/* Round 99: the debug-overlay row follows the box it belongs to. The corner and the size say what a
	 * running multitrack session draws on the picture, so they sit under the provider's settings - in the
	 * submenu the Go-Live tick gates - and not at the top of the encoder section, where the row used to
	 * ride **above** the settings it explains. The same take-out-and-add as the box: the widgets, their
	 * object names, and the staging connects that write [Stream-<id>] MultitrackVideoDebugOverlay /
	 * MultitrackVideoOverlaySize all stay the card builder's, because the card is being edited and a
	 * rebuild mid-edit is the defect AGENTS 9.12 forbids. RefreshDestinationLadderState keeps owning the
	 * row's visibility (a card with no ladder to ask has no session to overlay), and the submenu's gate is
	 * the tick itself, so the row appears exactly with the settings it draws. */
	if (const auto overlay = destinationLadderWidgets[id].overlay_row) {
		if (auto host = overlay->parentWidget()) {
			if (auto hostLayout = host->layout())
				hostLayout->removeWidget(overlay);
		}
		goLiveSection->bodyLayout()->addWidget(overlay);
	}

	/* The group the Go-Live tick on the stream-key row gates: the button and the box on one row, the
	 * address they describe on the next, and the two lines that answer them. Registered here, at the end
	 * of the section's build, because a row cannot be gated before it exists; the card-complete call
	 * below puts the group in its starting state. */
	ladder.fetch_row = fetchRow;
	ladder.url_row = urlRow;
	ladder.url_problem = urlProblem;
	ladder.fetch_status = fetchStatus;

	/* Which group of fields the choice shows. The provider is not a group any more - it shares the
	 * endpoint's row - so its two widgets are gated here directly, and the row's trailing spacer is what
	 * absorbs the freed width (the endpoint box stays at its measured size either way). */
	auto showFor = [choice, customBody, providerLabel, providerList, keyBody]() {
		const int which = choice->currentData().toInt();
		const bool custom = (which == (int)EndpointChoice::CustomServer);
		const bool provider = (which == (int)EndpointChoice::KnownProvider);
		customBody->setVisible(custom);
		providerLabel->setVisible(provider);
		providerList->setVisible(provider);
		keyBody->setVisible(custom || provider);
	};

	/* What the choice means, in words that can be read before Apply: the ingest the chosen provider
	 * uploads to, the file the typed server goes into, and the plain truth for a destination that has
	 * nowhere to send anything - each in the combo's tooltip, where the choice is made, because the row
	 * under the combo is gone. Read-only - nothing here touches the model. */
	auto describe = [this, choice, providerList, endpoint_tip]() {
		const int which = choice->currentData().toInt();

		switch (which) {
		case (int)EndpointChoice::CustomServer:
			endpoint_tip(QTStr("Basic.Settings.Stream.Destinations.Service.Endpoint.Custom.Note"));
			break;
		case (int)EndpointChoice::KnownProvider: {
			const ProviderIngest ingest = ResolveProviderIngest(providerList->currentText());
			providerList->setToolTip(
				ingest.server.isEmpty()
					? QTStr("Basic.Settings.Stream.Destinations.Service.Ingest.Unknown")
					: QTStr("Basic.Settings.Stream.Destinations.Service.Ingest").arg(ingest.server));
			endpoint_tip(QTStr("Basic.Settings.Stream.Destinations.Service.Endpoint.Provider.Note"));
			break;
		}
		default:
			endpoint_tip(
				destinationEdits.profileServiceAvailable()
					? QTStr("Basic.Settings.Stream.Destinations.Service.Endpoint.None.Note")
					: QTStr("Basic.Settings.Stream.Destinations.Service.Endpoint.None.NoProfile"));
			break;
		}
	};

	showFor();
	describe();
	if (!writable) {
		endpoint_tip(QTStr("Basic.Settings.Stream.Destinations.Service.Endpoint.Foreign")
				     .arg(QString::fromStdString(destinationEdits.serviceDescription(id))));
	}

	/* A refused edit leaves the model holding the last endpoint that was usable, and the choice has to say
	 * that: a card left showing the entry of an endpoint the destination does not have would describe a
	 * connection that is not going to happen. Signals are blocked while the combo is put back, so this does
	 * not re-enter applyFields. */
	auto restate_choice = [this, id, choice]() {
		const auto ep = destinationEdits.serviceEndpoint(id);
		/* The same reading the card was built with: the kind of endpoint the destination resolves to is
		 * the entry the user sees, a card that follows the profile's service included. */
		EndpointChoice back = EndpointChoice::NotConfigured;
		if (ep.type == "rtmp_common")
			back = EndpointChoice::KnownProvider;
		else if (ep.type == "rtmp_custom")
			back = EndpointChoice::CustomServer;

		const int index = choice->findData((int)back);
		if (index != -1 && index != choice->currentIndex()) {
			const QSignalBlocker block(choice);
			choice->setCurrentIndex(index);
		}
	};

	/* One closure writes the endpoint from the fields as they stand, and nothing else stages the model. The
	 * block's header line, this section's summary, the inline message and the Apply gate all come out of the
	 * same call, so they cannot end up describing different states. `report` is non-null when Apply/OK
	 * asked: the same text then also stops the save.
	 *
	 * `typed` says the call came from a keystroke in one of the line edits, and its only effect is on the
	 * provider ask: a keystroke stages the model and restates the card - the endpoint the fields describe
	 * is what the ladder address resolves from (AGENTS 9.1) - and does not dial a request. The field's
	 * editingFinished does, which is the Enter press or the moment the keyboard leaves it. */
	auto applyFields = [this, id, choice, serverEdit, providerList, keyEdit, urlEdit, problem, section,
			    restate_header, restate_choice, showFor, describe](QString *report, bool typed) -> bool {
		showFor();
		describe();

		const int which = choice->currentData().toInt();
		QString error;
		std::string conflicting;
		bool ok = true;

		if (which == (int)EndpointChoice::CustomServer) {
			const QString server = serverEdit->text().trimmed();
			if (server.isEmpty()) {
				/* Half-typed. The destination goes to "no endpoint" rather than keeping a
				 * staged value the fields no longer show, and Apply says so below. */
				destinationEdits.clearService(id, false, nullptr, &error);
				ok = false;
				if (report)
					*report = QTStr("Basic.Settings.Stream.Destinations.Service.Error.NeedServer");
			} else {
				OBSDataAutoRelease settings = obs_data_create();
				obs_data_set_string(settings, "server", QT_TO_UTF8(server));
				obs_data_set_string(settings, "key", QT_TO_UTF8(keyEdit->text().trimmed()));
				/* The endpoint fields are rewritten whole, and the ladder address is not one of
				 * them: without this the card goes on showing an override its user typed while
				 * the model has dropped it, and Apply writes the file without it. Measured
				 * 2026-11-21: a typed address, then a provider picked, and the fetch dialed the
				 * provider's own address with the typed one still in the field. */
				const QString ladder_url = urlEdit->text().trimmed();
				if (!ladder_url.isEmpty())
					obs_data_set_string(settings, "multitrack_video_configuration_url",
							    QT_TO_UTF8(ladder_url));
				const char *json = obs_data_get_json(settings);
				ok = destinationEdits.setService(id, "rtmp_custom", json ? json : "", &conflicting,
								 &error);
			}
		} else if (which == (int)EndpointChoice::KnownProvider) {
			const QString provider = providerList->currentText();
			const ProviderIngest ingest = ResolveProviderIngest(provider);

			/* Written the way the Stream settings page writes its own service: the provider, its
			 * protocol and the ingest it names, so the file says where the stream goes on its own. */
			OBSDataAutoRelease settings = obs_data_create();
			obs_data_set_string(settings, "service", QT_TO_UTF8(provider));
			if (!ingest.protocol.isEmpty())
				obs_data_set_string(settings, "protocol", QT_TO_UTF8(ingest.protocol));
			obs_data_set_string(settings, "server", QT_TO_UTF8(ingest.server));
			obs_data_set_string(settings, "key", QT_TO_UTF8(keyEdit->text().trimmed()));
			/* The override the user typed belongs to the destination, not to the endpoint that was
			 * typed before it: carrying it across keeps the field, the model and the fetch's
			 * tooltip naming one address (AGENTS 9.1). */
			const QString ladder_url = urlEdit->text().trimmed();
			if (!ladder_url.isEmpty())
				obs_data_set_string(settings, "multitrack_video_configuration_url",
						    QT_TO_UTF8(ladder_url));
			const char *json = obs_data_get_json(settings);
			ok = destinationEdits.setService(id, "rtmp_common", json ? json : "", &conflicting, &error);
		} else {
			/* "No endpoint": take the card's own file away and leave it nothing to start. The mode of
			 * clearService that hands a destination back to the profile has no entry in the combo any
			 * more - that state is the import's, not a choice - so it is not asked for here. */
			ok = destinationEdits.clearService(id, false, &conflicting, &error);
		}

		if (ok) {
			SetInlineMessage(problem, QString());
		} else if (!conflicting.empty()) {
			const StreamingDestination *other = destinationEdits.find(conflicting);
			const QString who = other ? QString::fromStdString(other->name)
						  : QString::fromStdString(conflicting);
			SetInlineMessage(
				problem,
				QTStr("Basic.Settings.Stream.Destinations.Service.Error.DuplicateNamed").arg(who));
			if (report)
				*report = QTStr("Basic.Settings.Stream.Destinations.Service.Error.DuplicateNamed")
						  .arg(who);

			/* The card must not go on offering the state that was just refused. */
			restate_choice();
			showFor();
			describe();
		} else {
			SetInlineMessage(problem, error);
			if (report && !error.isEmpty())
				*report = error;
		}

		/* The model holds whatever is usable - the last good endpoint when a field went bad - and that is
		 * what a connection would use, so it is what the two summary lines say. */
		section->setSummary(DestinationEndpointSummary(id));
		restate_header();
		/* The endpoint the fields describe is what the ladder address resolves from, so the fetch and
		 * the ladder's rows are restated here - on every keystroke of the server and key lines, on every
		 * provider picked out of the choice, and on a refused edit that put the choice back. */
		RefreshDestinationLadderState(id, true, !typed);
		TouchDestinations();
		return ok;
	};

	/* A pick is a whole value, so it asks now. A keystroke does not: the two typed lines stage the model on
	 * every character - the card's rows, the endpoint summary and the ladder address are functions of what
	 * the fields say (AGENTS 9.1) - and arm the provider ask at the **commit**: the Enter press, or the
	 * moment the keyboard leaves the field, which is the click outside the person makes to say "there, that
	 * is the key". The user's report of 2026-11-30 is the measurement: "I tried to change the stream key
	 * for one destination and we fetched like 10 times a stream config while I typed. That is too much and
	 * may cause that we run in a rate limit or get temporarly banned." The re-arming debounce is shorter
	 * than the pauses inside typing, so every pause dialed a request.
	 *
	 * This is the rule the card's two claim fields already follow - stageMaxRes and stageMaxResFps run on
	 * textActivated for a pick and on editingFinished for typed text - so one convention now covers every
	 * field of a card: a pick asks, typing asks when it lands. */
	connect(choice, &QComboBox::currentIndexChanged, this, [applyFields](int) { applyFields(nullptr, false); });
	connect(serverEdit, &QLineEdit::textChanged, this,
		[applyFields](const QString &) { applyFields(nullptr, true); });
	connect(keyEdit, &QLineEdit::textChanged, this, [applyFields](const QString &) { applyFields(nullptr, true); });
	connect(providerList, &QComboBox::currentTextChanged, this,
		[applyFields](const QString &) { applyFields(nullptr, false); });
	connect(keyEdit, &QLineEdit::editingFinished, this, [this, id]() { RequestLadderFetchForDestination(id, 0); });
	connect(serverEdit, &QLineEdit::editingFinished, this,
		[this, id]() { RequestLadderFetchForDestination(id, 0); });

	/* The Apply/OK gate re-reads the fields, so a key that was typed but never left cannot be quietly
	 * dropped by the save. The entry goes away with the block it belongs to. */
	destinationServiceChecks[id] = [applyFields](QString *report) {
		return applyFields(report, false);
	};

	/* The card is complete: every widget whose state is the ladder address is registered, so one call
	 * puts them all in the state the endpoint the page loaded describes. Changes restate them from
	 * applyFields and from the address field's own handler. */
	RefreshDestinationLadderState(id);
	section->setSummary(DestinationEndpointSummary(id));
	return section;
}

void OBSBasicSettings::TouchDestinations()
{
	destinationsChanged = true;
	++destinationsTouchCalls;
	EnableApplyButton(true);
	/* The restatement, never the rebuild. Every card field's commit path ends here - the endpoint, the
	 * stream key, the ladder's two claim fields, every shape spin - and the encoder-definitions pane sits
	 * **below** the cards on the same page, so a rebuild from here destroys the property form the person
	 * is reading while they read it, and takes the focus out of the field that armed it, which fires that
	 * field's commit again. Measured 2026-12-11 as "after every keystroke into the maximum encode width
	 * field it resets/hides the encoder settings ... they disappear and appear again in a few
	 * milliseconds" (RestateEncoderPoolRows' comment carries the whole chain). */
	RestateEncoderPoolRows();
}

/* The staged pool changed and the user made no edit: the panes restage, the page stays clean. This is the
 * half of TouchDestinations an automatic ladder fetch spends - the provider's rows landed in the pool, and
 * enabling Apply for an answer nobody typed would ask the person at the window to confirm a change they
 * never made (AGENTS 9.12: the rebuild and the dirty flag are the answer to an edit, not to a read). */
void OBSBasicSettings::TouchEncoderPoolPanes()
{
	/* The pool panes and the recorder's reference section read the same staged pool a card edit just
	 * touched, so they restage on the next event-loop turn - the deferral MarkDestinationsChanged uses
	 * for the blocks. In place: an answered fetch that changed no definition's identity must cost the
	 * user no vanished form, and RestateEncoderPoolRows upgrades to the full rebuild by itself when a
	 * definition came or went. */
	QTimer::singleShot(0, this, [this]() { RestateEncoderPoolRows(); });
}

/* One line saying where a destination uploads, built from the model rather than from the fields: the model is
 * what a connection would use, a staged edit included, so the card's header line and the section's summary
 * cannot drift from the endpoint the engine will pick up on Apply. */
QString OBSBasicSettings::DestinationEndpointSummary(const std::string &id) const
{
	const auto text_of = [](const StreamingDestinations::ServiceEndpoint &ep) {
		QString where;
		if (!ep.provider.empty())
			where = QString::fromStdString(ep.provider);
		else if (!ep.server.empty())
			where = QString::fromStdString(ep.server);
		else
			where = QString::fromStdString(ep.type);
		if (!ep.key.empty())
			where += QTStr("Basic.Settings.Stream.Destinations.Service.KeySet");
		return where;
	};

	if (destinationEdits.ownsService(id)) {
		const auto ep = destinationEdits.serviceEndpoint(id);
		if (!ep.configured)
			return QTStr("Basic.Settings.Stream.Destinations.Service.Own.NotConfigured");
		return QTStr("Basic.Settings.Stream.Destinations.Service.Own").arg(text_of(ep));
	}

	/* A card that follows the profile's service says the endpoint, not the mechanism, and so does a card
	 * that owns a service file: both read "Twitch (*)" / "rtmp://my.server/live (*)", and the difference
	 * between the two is which file the values came from - the import's business, which the probe prints
	 * and the card has no reason to advertise (the user's call of 2026-12-01, which dropped "its own:"). */
	const auto resolved = destinationEdits.serviceEndpoint(id);
	if (resolved.configured)
		return text_of(resolved);

	return QTStr("Basic.Settings.Stream.Destinations.Service.NotConfigured");
}

/* The first endpoint a card leaves unusable, in a sentence that names the destination. Empty when every card
 * can be saved as it stands - Apply/OK refuses to write the profile otherwise, because the alternative is a
 * change that silently disappears. */
QString OBSBasicSettings::DestinationServiceProblems()
{
	for (const auto &entry : destinationServiceChecks) {
		QString problem;
		if (entry.second(&problem))
			continue;
		if (problem.isEmpty())
			problem = QTStr("Basic.Settings.Stream.Destinations.Service.Error.Incomplete");

		const StreamingDestination *dest = destinationEdits.find(entry.first);
		const QString who = dest ? QString::fromStdString(dest->name) : QString::fromStdString(entry.first);
		return QTStr("Basic.Settings.Stream.Destinations.Service.Error.Named").arg(who).arg(problem);
	}

	return QString();
}

/* The order of the blocks is not cosmetic: the first enabled destination is what the legacy streaming API
 * reports (Q42) and the primary connection of a session is the one whose id the handler records, so the up and
 * down buttons in the block headers have to write the new order back to the model. Drag-to-reorder used to do
 * the same job through the item view; the buttons cover it without the view's nested scroll area. */
void OBSBasicSettings::MoveDestination(const std::string &id, int delta)
{
	std::vector<std::string> order;
	for (const auto &dest : destinationEdits.destinations())
		order.push_back(dest.id);

	const auto it = std::find(order.begin(), order.end(), id);
	if (it == order.end())
		return;

	const auto from = static_cast<long>(it - order.begin());
	const auto to = from + delta;
	if (to < 0 || static_cast<size_t>(to) >= order.size())
		return;

	const std::string moved = order[static_cast<size_t>(from)];
	order.erase(order.begin() + from);
	order.insert(order.begin() + to, moved);

	if (destinationEdits.reorder(order))
		MarkDestinationsChanged();
}

/* Structural edits only touch the dialog's copy: Apply/OK commits it through SaveDestinationsSettings,
 * Cancel drops it - exactly like every other page of this dialog. */
void OBSBasicSettings::MarkDestinationsChanged()
{
	destinationsChanged = true;
	++destinationsTouchCalls;
	EnableApplyButton(true);

	/* The rebuild destroys the widgets that may have triggered this very call (the enable checkbox, a
	 * move button), so it runs on the next event-loop turn. */
	QTimer::singleShot(0, this, [this]() { RebuildDestinationBlocks(); });
}

void OBSBasicSettings::LoadDestinationsSettings()
{
	/* The same probe the running model is given (OBSBasic::InstallDestinationIdProbe): a destination whose
	 * connection is up still names its own id, so the page must neither suggest that name nor accept it typed
	 * for a new card - a second card under a live card's name would have the session's runtime entries answer
	 * for the wrong destination (Q22). It captures the dialog, which outlives the staged model it is hung on;
	 * the publish below re-hangs the runtime's own version on the model it copies in. Set before Load(), which
	 * prunes the retired list and asks it. */
	destinationEdits.setExternalIdHolderProbe([this](std::string_view id, std::vector<std::string> &out) {
		for (const StreamDestinationRuntime &runtime : main->Runtimes()) {
			if (runtime.id == id && runtime.isRunning())
				out.push_back("its connection, which this session still has up");
		}
	});

	destinationEdits.Load(main->Config(), main->GetCurrentProfile().path);
	/* The profile's config handle is shared with the running application (Load takes main->Config()), so
	 * from here on every [Stream-<id>] key this page edits is staged in the dialog instead of written
	 * through: a card's signal writes memory, Apply/OK writes the profile, and Cancel drops it (AGENTS
	 * 9.12). Before this line the tick and the claim fields mutated the live profile at the moment of the
	 * click - "enabling and disabling gets saved even though I pressed cancel" - and the next Apply/OK of
	 * any page saved that handle into basic.ini. */
	destinationEdits.setStagingProfileKeys(true);
	/* The staged model answers the audio rows too, so it needs the same developer switch the running
	 * model is given (OBSBasic::LoadStreamingDestinations) - otherwise the card of a hand-typed endpoint
	 * would offer the VOD row in one place and refuse it in the other. */
	destinationEdits.setVodTrackForCustomServer(StreamingDestinations::vodTrackSwitchEnabled(main->Config()),
						    main->Config());

	/* The Audio tracks half of the definitions pane is populated here, from the mixes the staged cards
	 * upload: the page opens with the tracks the session already encodes instead of an empty list, and a
	 * track two cards share is one definition (§9.16). Staged only - Apply is what writes encoders.json, and
	 * a dialog the user cancels leaves the profile untouched (§9.1). It cannot live in the profile loader,
	 * which runs before the encoder registry the codec is chosen from (§9.5). */
	SeedAudioTrackDefs();

	/* The page's one keyframe interval, read from the profile the page is editing. */
	if (streamKeyframeInterval)
		streamKeyframeInterval->setValue(StreamingKeyframeIntervalSec(main->Config()));
}

void OBSBasicSettings::SaveDestinationsSettings()
{
	/* Stage the def forms the user edited before writing anything: the panes' widgets are the surface the
	 * values live on, and the pool is what this function writes. A form whose values were never staged is
	 * otherwise discarded here in silence, so Apply runs each pane's own staging first - including its
	 * questions, which is what makes a refusal spoken (AGENTS 9.14). The live-shared-group refusal below
	 * then reads the values the user actually asked for. */
	StagePendingEncoderDefEdits();

	/* The central keyframe interval belongs to the page, is profile-scoped, and is what the engine reads
	 * for every streaming video encoder - so it is written here, on Apply, before anything starts a
	 * session (EncoderPool.hpp). 0 is a real value: "each encoder keeps its own". */
	if (streamKeyframeInterval)
		config_set_int(main->Config(), "Stream", "KeyframeIntervalSec", streamKeyframeInterval->value());

	/* E2's hard tier, at the only moment an edit can still be refused: a shared encoder group is live when
	 * its consumers are uploading, and the values it encodes - keyint (the grid every consumer depends on),
	 * codec, size, frame rate - cannot change underneath them. The refusal names the consumers and the value
	 * that would have moved; the staged edit stays in memory, so the user can give the destination its own
	 * copy instead of losing the work. */
	{
		const auto liveGroups = main->outputHandler ? main->outputHandler->SharedEncoderGroups()
							    : std::vector<BasicOutputHandler::SharedEncoderGroupInfo>();

		QString message;
		for (const StreamingDestination &dest : destinationEdits.destinations()) {
			const EncoderRefs refs = destinationEdits.encoderRefs(dest.id);
			if (!refs.present || refs.video.empty())
				continue;
			const EncoderPool &pool = destinationEdits.encoderPool();
			if (!pool.usable())
				continue;

			for (const std::string &defId : refs.video) {
				const EncoderDef *def = pool.find(defId);
				if (!def)
					continue;

				std::string consumers;
				int keyintSec = 0;
				std::string codecType;
				unsigned int scaledCx = 0, scaledCy = 0;
				bool live = false;
				for (const auto &group : liveGroups) {
					if (group.defId != defId)
						continue;
					live = true;
					keyintSec = group.keyintSec;
					codecType = group.codecType;
					scaledCx = group.scaledCx;
					scaledCy = group.scaledCy;
					for (const std::string &name : group.destinationNames) {
						if (!consumers.empty())
							consumers += ", ";
						consumers += name;
					}
				}
				if (!live)
					continue;

				OBSDataAutoRelease settings = EncoderPool::settingsData(*def);
				const int defKeyint = (int)obs_data_get_int(settings, "keyint_sec");
				const unsigned int defCx = (unsigned int)obs_data_get_int(settings, "scale_width");
				const unsigned int defCy = (unsigned int)obs_data_get_int(settings, "scale_height");

				QStringList reasons;
				if (defKeyint != keyintSec)
					reasons << QStringLiteral("keyint %1s (the group encodes %2s)")
							   .arg(defKeyint)
							   .arg(keyintSec);
				if (def->type != codecType)
					reasons << QStringLiteral("codec %1 (the group encodes %2)")
							   .arg(QString::fromStdString(def->type))
							   .arg(QString::fromStdString(codecType));
				if ((defCx != 0 && defCx != scaledCx) || (defCy != 0 && defCy != scaledCy))
					reasons << QStringLiteral("scale %1x%2 (the group encodes %3x%4)")
							   .arg(defCx ? int(defCx) : -1)
							   .arg(defCy ? int(defCy) : -1)
							   .arg(int(scaledCx))
							   .arg(int(scaledCy));

				if (reasons.isEmpty())
					continue;

				message = QTStr("Basic.Settings.Stream.Destinations.Encoder.Refused.Text")
						  .arg(QString::fromStdString(defId))
						  .arg(consumers)
						  .arg(reasons.join(QStringLiteral("; ")));
				break;
			}
			if (!message.isEmpty())
				break;
		}

		if (!message.isEmpty()) {
			blog(LOG_WARNING, "Refused to save the destination settings: %s", QT_TO_UTF8(message));
			QMessageBox::critical(this, QTStr("Basic.Settings.Stream.Destinations.Encoder.Refused.Title"),
					      message);
			return;
		}
	}

	if (!destinationEdits.Save()) {
		blog(LOG_WARNING, "Failed to write the streaming destination list of this profile");
		return;
	}

	/* The profile now holds what the panes' forms held, so the panes stop claiming uncommitted work. Not
	 * on the refusal path above: a refused Apply leaves the edit unwritten, and the pane has to keep
	 * saying so (AGENTS 9.14). */
	ClearEncoderDefFormEdits();

	/* Publish to OBSBasic only once the ini keys and the files are in place, so a failed write leaves
	 * the rest of the application looking at the previous list. The changed flag itself is cleared by
	 * ClearChanged() in the caller, like every other page. */
	main->Destinations() = destinationEdits;
	/* The copy this page stages into is published as the application's model, and a published model must
	 * not stage: a runtime writer that asked for a card key would otherwise have the edit held in an object
	 * nobody ever saves. The staged keys themselves are already in the profile - Save() wrote them. */
	main->Destinations().setStagingProfileKeys(false);
	/* The assignment above copied this dialog's id-holder probe into the application's model, and that
	 * lambda points at `this` - a widget that dies when the page closes. Re-hang the runtime's own answer
	 * so a later burn decision never calls into a destroyed dialog (the one owner is
	 * OBSBasic::InstallDestinationIdProbe). */
	main->InstallDestinationIdProbe();

	/* J1 (plan LATE-DESTINATION-JOIN): this page's edit re-states the card, so a connection that is **not**
	 * uploading must not keep the ladder document the previous card asked for - its next start asks its
	 * provider with what the page now holds, which is what keeps "restart applies" true for a Go-Live card
	 * (t24's promise). A live connection keeps its document: its renditions are what other consumers may be
	 * encoding on, and reshaping those underneath them is refused (AGENTS 9.16). Named on the record,
	 * because a session has to be readable from its log (AGENTS 9.11). */
	for (auto &runtime : main->Runtimes()) {
		if (runtime.multitrackActive || runtime.multitrackDocumentJson.empty())
			continue;
		runtime.multitrackDocumentJson.clear();
		blog(LOG_INFO,
		     "streaming destination '%s': its cached ladder document is dropped, so the next start of "
		     "this connection asks its provider with the card as it now stands",
		     runtime.name.c_str());
	}

	/* Keep the runtime mirror (slice 2a) in step with the list that was just committed. */
	main->RefreshStreamRuntimes();
}

/* Name plus id in one dialog. The id is editable when adding (it is what the user will see in file names
 * and in shared_from references, so it is worth letting them choose it) and read-only when renaming,
 * because an id that other destinations reference must never change underneath them (Q22). */
bool OBSBasicSettings::AskDestinationNameAndId(QString &name, QString &id, bool idEditable, const QString &title)
{
	QDialog dialog(this);
	dialog.setWindowTitle(title);

	auto form = new QFormLayout(&dialog);
	auto nameEdit = new QLineEdit(name, &dialog);
	auto idEdit = new QLineEdit(id, &dialog);

	idEdit->setMaxLength(32);
	idEdit->setReadOnly(!idEditable);
	idEdit->setValidator(new QRegularExpressionValidator(QRegularExpression("[a-z0-9_-]*"), &dialog));

	auto hint = new QLabel(QTStr(idEditable ? "Basic.Settings.Stream.Destinations.Id.Help"
						: "Basic.Settings.Stream.Destinations.Id.Fixed"),
			       &dialog);
	hint->setWordWrap(true);

	auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, Qt::Horizontal, &dialog);
	connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

	form->addRow(QTStr("Basic.Settings.Stream.Destinations.Add.Name"), nameEdit);
	form->addRow(QTStr("Basic.Settings.Stream.Destinations.Id.Label"), idEdit);
	form->addRow(hint);
	form->addRow(buttons);

	/* Suggest an id while the name is typed, and stop suggesting as soon as the user touches the id
	 * field themselves. */
	auto idTouched = QSharedPointer<bool>::create(!id.isEmpty());
	connect(idEdit, &QLineEdit::textEdited, this, [idTouched](const QString &) { *idTouched = true; });
	connect(nameEdit, &QLineEdit::textEdited, this, [this, nameEdit, idEdit, idTouched](const QString &) {
		if (*idTouched)
			return;
		const std::string suggestion = destinationEdits.makeId(nameEdit->text().trimmed().toStdString());
		idEdit->setText(QString::fromStdString(suggestion));
	});

	if (dialog.exec() != QDialog::Accepted)
		return false;

	name = nameEdit->text().trimmed();
	id = idEdit->text().trimmed();
	return true;
}

void OBSBasicSettings::AddDestination()
{
	QString name = QString();
	QString id = QString();
	if (!AskDestinationNameAndId(name, id, true, QTStr("Basic.Settings.Stream.Destinations.Add")))
		return;

	if (name.isEmpty() && id.isEmpty())
		return;
	if (name.isEmpty())
		name = id;

	QString error;
	StreamingDestination *dest = nullptr;
	if (id.isEmpty())
		dest = destinationEdits.create(name.toStdString(), name.toStdString(), &error);
	else
		dest = destinationEdits.createWithId(id.toStdString(), name.toStdString(), &error);

	if (!dest) {
		OBSMessageBox::warning(this, QTStr("Basic.Settings.Stream.Destinations.Add"), error);
		return;
	}

	blog(LOG_INFO, "Added streaming destination '%s' (id '%s')", dest->name.c_str(), dest->id.c_str());
	/* The card the user just created is the card they are working on, so it opens. Closed-by-default is the
	 * rule of a list of N existing cards - one opened card is 598 px against a shut one's 32, and a page
	 * whose task is to name one of N destinations has to show all N names - but a new destination has
	 * nothing to compare it against: its endpoint, its provider fields and its encoder choices are all
	 * inside the body the chevron hides, and the rebuild this call schedules lands every card shut. Measured
	 * 2026-11-23: a card added to a running session showed only its header line, and its Go-Live controls
	 * were reached by nothing on screen. What that open reveals is the card's two identity sections - the
	 * endpoint editor (with the provider submenu one click below its summary line) and the track table;
	 * the cost, the reconnect values and the encoder fields stay behind their own chevrons like on any
	 * other card. */
	destinationBlockOpen[dest->id] = true;
	/* The card the user just made has tracks before it has anything else: the profile's own mixes are what
	 * its connection uploads, and each of those needs a definition the pane can show and a card can name
	 * (the request of 2026-12-09 - a created destination left its audio track out of the list, so the audio
	 * half of the pane stayed empty and the track had no surface). Idempotent: the mixes the earlier cards
	 * already seeded are reused and nothing new is staged, which is why this is safe to run on every add. */
	SeedAudioTrackDefs();
	/* The video half of the same guarantee, and the reason the resolver may refuse a card that names no
	 * definition: a destination the user just created has to name one from its first moment, seeded from the
	 * profile's stream encoder (AGENTS 9.13). Without this the new card would only gain its definition at
	 * the next profile load, and an Apply-and-stream before that would refuse its connection. */
	if (destinationEdits.encoderPool().usable() && destinationEdits.encoderRefs(dest->id).video.empty()) {
		std::string seededVideoDef;
		if (createPrivateVideoDef(destinationEdits, dest->name, 0, &seededVideoDef))
			destinationEdits.setEncoderVideoRefs(dest->id, {seededVideoDef});
		else
			blog(LOG_WARNING,
			     "streaming destination '%s': created with no video definition - the profile names no"
			     " stream encoder ([AdvOut] Encoder) to seed one from, so its connection will be refused"
			     " at start rather than encoded on something nobody chose",
			     dest->id.c_str());
	}
	MarkDestinationsChanged();
}

void OBSBasicSettings::RenameDestination(const std::string &id)
{
	const StreamingDestination *dest = destinationEdits.find(id);
	if (!dest)
		return;

	QString name = QString::fromStdString(dest->name);
	QString fixedId = QString::fromStdString(dest->id);
	if (!AskDestinationNameAndId(name, fixedId, false, QTStr("Basic.Settings.Stream.Destinations.Rename")))
		return;

	const QString trimmed = name.trimmed();
	if (trimmed.isEmpty() || trimmed.toStdString() == dest->name)
		return;

	destinationEdits.setDisplayName(id, trimmed.toStdString());
	MarkDestinationsChanged();
}

void OBSBasicSettings::PruneDestinationDialogState(const std::string &id)
{
	/* One function owns the whole forgetting, so the next per-id container the page grows joins this list
	 * instead of becoming the next ghost a re-added card inherits (AGENTS 9.1's one owner, AGENTS 9.5's
	 * "a retired thing sweeps its keys" - which is a rule about state, not only about profile files). */
	size_t forgotten = 0;

	auto erase_from = [&](auto &container) {
		forgotten += container.erase(id);
	};

	/* What the provider answered for this card. Both are read BEFORE the durable reference file, so a
	 * leftover is what a re-added card shows. */
	erase_from(destinationLadderPreviews);
	erase_from(destinationLadderRenditions);
	erase_from(destinationLadderNotes);
	erase_from(destinationLadderWidgets);
	erase_from(destinationStateLabels);
	erase_from(destinationServiceChecks);
	erase_from(destinationBlockOpen);
	erase_from(destinationNetworkWidgets);
	erase_from(destinationTrackTables);
	erase_from(destinationMaxResClaimStates);

	/* The ask ledger. A card the user has just made has asked nothing and been refused nothing, and the
	 * budget that decides whether its first request leaves the app is the ghost's unless it goes here. */
	erase_from(destinationLadderAskSignatures);
	erase_from(destinationLadderAskAt);
	erase_from(destinationLadderAskCount);
	erase_from(destinationLadderAskHeld);
	erase_from(destinationLadderAskReasons);
	erase_from(destinationLadderAskRefusals);
	erase_from(destinationLadderRetriedAsk);
	erase_from(destinationLadderFailures);
	erase_from(destinationLadderCacheStates);
	erase_from(destinationLadderCacheAges);
	erase_from(destinationLadderFetchInFlight);

	/* A pending ask whose card is gone. It is stopped, not just un-recorded: the timer is parented to the
	 * dialog, so erasing the entry alone would leave it firing at RequestLadderFetchForDestination() for
	 * an id the page no longer has a card for - or, once the name is reused, for a card that never armed
	 * it, dialing a provider from behind a person who is typing into something else (AGENTS 9.14). */
	const auto timer = destinationLadderFetchTimers.find(id);
	if (timer != destinationLadderFetchTimers.end()) {
		if (timer->second)
			timer->second->stop();
		erase_from(destinationLadderFetchTimers);
	}

	/* The page-open pump walks this queue by id; an entry of a removed card costs the next card its slot
	 * and asks a provider nobody is looking at. */
	const auto queued = std::remove(destinationLadderAutoQueue.begin(), destinationLadderAutoQueue.end(), id);
	forgotten += size_t(std::distance(queued, destinationLadderAutoQueue.end()));
	destinationLadderAutoQueue.erase(queued, destinationLadderAutoQueue.end());
	if (destinationLadderAutoBusy == id) {
		destinationLadderAutoBusy.clear();
		++forgotten;
	}

	/* Spoken, because "the page forgot nothing" and "the page forgot everything" look identical at the
	 * window, and the second one is the state a case has to be able to demand (AGENTS 9.14). */
	if (forgotten)
		blog(LOG_INFO, "streaming destination '%s': the page forgot %zu staged state(s) keyed by its id",
		     id.c_str(), forgotten);
}

void OBSBasicSettings::RemoveDestination(const std::string &id)
{
	const StreamingDestination *dest = destinationEdits.find(id);
	if (!dest)
		return;

	const QString name = QString::fromStdString(dest->name);

	if (OBSMessageBox::question(this, QTStr("Basic.Settings.Stream.Destinations.Remove"),
				    QTStr("Basic.Settings.Stream.Destinations.Remove.Confirm").arg(name)) !=
	    QMessageBox::Yes)
		return;

	QString error;
	if (!destinationEdits.destroy(id, &error)) {
		if (!error.isEmpty())
			OBSMessageBox::warning(this, QTStr("Basic.Settings.Stream.Destinations.Remove"), error);
		return;
	}

	blog(LOG_INFO, "Removed streaming destination '%s'", QT_TO_UTF8(name));
	/* The model dropped the card and everything it keyed by id; the page has its own nineteen containers
	 * that key by the same string, and Round 11 made that name reachable again. Before the rebuild below,
	 * so the rebuilt page cannot read a ghost into a card that was created after this one died. */
	PruneDestinationDialogState(id);
	MarkDestinationsChanged();
}

/* The destination cards offer the sizes and rates the **running** session can deliver, so a video-mode change
 * is a change to every card's ceilings. This is the pass a Video-page Apply reaches (SaveSettings).
 *
 * It reaches the cards' restatement and not MarkDestinationsChanged(): the rebuild that call schedules
 * destroys the widgets the restatement exists to restate and collapses the sections the user is working in
 * (AGENTS 9.12). And it asks nobody anything: a canvas the user moved is not a reason to dial a provider from
 * under their tab, and a claim that really changed has its own arming path (AGENTS 9.14's budget for the
 * outbound asks this page makes). */
/* Judge one card's picture claim against the RUNNING session, and repair the case that is provably a copy.
 *
 * WHY. The claim keys of [Stream-<id>] are the request (constructMultitrackClaim reads them behind the two
 * Auto flags), and they have exactly two writers: the two staging closures below, i.e. a person committing a
 * value. That reads like proven consent - until you notice what the field was showing at the moment of the
 * commit. With Auto on it shows the SESSION; un-tick Auto and the next commit of that field turns the canvas
 * of the moment into the card's claim, forever. When the profile's [Video] section then moves by a route the
 * app never sees - the .ini edited by hand or by a script, a profile copied in, settings applied on another
 * machine - nothing recomputes those keys: the card still names 3840x2160, the request still asks for 4K, and
 * the provider answers with renditions a 720p session cannot upload (measured 2026-12-07 on the review profile:
 * [Stream-a] claimed 3840x2160 with Auto off while basic.ini ran BaseCX=1280 BaseCY=720 FPSCommon=60).
 *
 * HOW. `[Stream-<id>] MultitrackVideoRequestClaimedFrom` records the session as it stood when a claim was
 * committed, in the same text the row shows. A claim that equals its own stamp is therefore a **copy** of a
 * session, and if that session no longer runs it is not a decision - so it follows the session, once, out
 * loud (log + the sentence under the row + one re-ask, the claim being a whole value). A claim that differs
 * from its stamp is a person's number and is never rewritten: the row says it apart from the session instead,
 * which is the §9.14 rule for a request the engine will honour but the user should know is not reality.
 *
 * WHERE IT RUNS. From RefreshDestinationLadderState - the pass both the card build and a Video-page Apply
 * reach - because the change being detected has no signal to hook. Round 111 made the ceilings follow an
 * Apply; this makes a claim follow a file. */
OBSBasicSettings::MaxResClaimState OBSBasicSettings::FollowStaleMaxResClaim(const std::string &id)
{
	auto record = [this, &id](MaxResClaimState state, const char *name) {
		destinationMaxResClaimStates[id] = QString::fromLatin1(name);
		return state;
	};

	/* The tick is one decision split into the engine's two keys; on, the request reports the session and
	 * there is nothing stale to judge. */
	const bool size_auto = destinationEdits.configBool(id, "MultitrackVideoRequestSizeAuto", true);
	const bool fps_auto = destinationEdits.configBool(id, "MultitrackVideoRequestFpsAuto", true);
	if (size_auto && fps_auto)
		return record(MaxResClaimState::Auto, "auto");

	const long long claim_w = destinationEdits.configInt(id, "MultitrackVideoRequestCanvasWidth", 0);
	const long long claim_h = destinationEdits.configInt(id, "MultitrackVideoRequestCanvasHeight", 0);
	const long long claim_fn = destinationEdits.configInt(id, "MultitrackVideoRequestFps", 0);
	const long long claim_fd = destinationEdits.configInt(id, "MultitrackVideoRequestFpsDenominator", 1);
	/* The two halves of a claim are separate decisions. The row lets a card claim a size and let the rate
	 * report reality - and the review profile of 2026-12-07 does exactly that: [Stream-a] carries
	 * CanvasWidth/Height=3840x2160 with FpsAuto off and **no** Fps key at all. Judging only the shape where
	 * both halves are written would leave that card stale forever, so each claimed half is compared on its
	 * own, and a follow rewrites only the halves the card claimed: inventing a rate claim the row never
	 * offered would be the app deciding something nobody typed (AGENTS 9.2's rule that the widget is what
	 * the user can set). */
	const bool size_claimed = claim_w > 0 && claim_h > 0;
	const bool rate_claimed = claim_fn > 0 && claim_fd > 0;
	if (!size_claimed && !rate_claimed)
		return record(MaxResClaimState::None, "none");

	obs_video_info live = {};
	if (!obs_get_video_info(&live) || live.base_width == 0 || live.fps_num == 0)
		return record(MaxResClaimState::Chosen, "chosen");

	const QString live_size =
		SizeEntryText(static_cast<long long>(live.base_width), static_cast<long long>(live.base_height));
	const QString live_rate =
		FpsEntryText(static_cast<int>(live.fps_num), live.fps_den ? static_cast<int>(live.fps_den) : 1);
	const QString claim_size = size_claimed ? SizeEntryText(claim_w, claim_h) : QString();
	const QString claim_rate = rate_claimed ? FpsEntryText(static_cast<int>(claim_fn), static_cast<int>(claim_fd))
						: QString();

	/* Every claimed half names the picture and rate that run: true, whatever its origin. */
	if ((!size_claimed || claim_size == live_size) && (!rate_claimed || claim_rate == live_rate))
		return record(MaxResClaimState::Current, "current");

	const QString written_stamp =
		QString::fromUtf8(destinationEdits.configString(id, "MultitrackVideoRequestClaimedFrom"));
	const qsizetype at = written_stamp.indexOf(QLatin1Char('@'));
	/* Nothing to split, nothing to compare: a claim written before the stamp existed, or one the profile
	 * carried in from another build. Unknown provenance is the user's - a number nobody can prove was
	 * copied is not rewritten because a file moved, and the sentence under the row says it apart instead. */
	if (written_stamp.isEmpty() || at < 0)
		return record(MaxResClaimState::Chosen, "chosen");
	const QString stamp_size = written_stamp.left(at);
	const QString stamp_rate = written_stamp.mid(at + 1);

	/* A claimed half that says something other than the session it was taken from was typed or picked on
	 * purpose, and it stays whatever the file does afterwards. */
	if ((size_claimed && claim_size != stamp_size) || (rate_claimed && claim_rate != stamp_rate))
		return record(MaxResClaimState::Chosen, "chosen");

	/* Provably a copy of a session that no longer runs: every claimed half equals its own stamp, and at
	 * least one of them is not what runs. Follow the session, in the claimed halves alone. */
	if (size_claimed) {
		const long long live_w = static_cast<long long>(live.base_width);
		const long long live_h = static_cast<long long>(live.base_height);
		destinationEdits.setConfigInt(id, "MultitrackVideoRequestCanvasWidth", live_w);
		destinationEdits.setConfigInt(id, "MultitrackVideoRequestCanvasHeight", live_h);
		/* The picture follows the base, the way stageMaxRes writes it: the engine defaults an unset
		 * picture claim to the base, and writing both keeps the request readable in the profile. */
		destinationEdits.setConfigInt(id, "MultitrackVideoRequestOutputWidth", live_w);
		destinationEdits.setConfigInt(id, "MultitrackVideoRequestOutputHeight", live_h);
	}
	if (rate_claimed) {
		destinationEdits.setConfigInt(id, "MultitrackVideoRequestFps", static_cast<long long>(live.fps_num));
		destinationEdits.setConfigInt(id, "MultitrackVideoRequestFpsDenominator",
					      live.fps_den ? static_cast<long long>(live.fps_den) : 1);
	}
	const QString followed_stamp = MaxResStampText(live_size, live_rate);
	destinationEdits.setConfigString(id, "MultitrackVideoRequestClaimedFrom", qPrintable(followed_stamp));

	/* The stamp the log names is the one the card was carrying: the claimed halves as they stood, and the
	 * session's value where the card never claimed one. */
	const QString from_stamp =
		MaxResStampText(size_claimed ? claim_size : stamp_size, rate_claimed ? claim_rate : stamp_rate);
	blog(LOG_INFO,
	     "streaming destination '%s': its picture claim (%s) was a copy of a session that no longer "
	     "runs - the claim now names %s, and the provider is asked again",
	     id.c_str(), qPrintable(from_stamp), qPrintable(followed_stamp));

	/* The answer in hand is the provider's reply to the claim that just went away; the same rule an edit of
	 * the user's follows, so the ladder line and its count drop together rather than one of them (AGENTS 9.1). */
	destinationEdits.clearLadderPreview(id);
	destinationLadderPreviews.erase(id);

	/* The repair wrote the staged model, so the page now holds a value the profile does not. This is a
	 * value edit and must not take the card-rebuild path of MarkDestinationsChanged (AGENTS 9.12); Apply
	 * has to be able to commit the repaired claim and restamped provenance (AGENTS 9.14). The load pass
	 * disables Apply after it finishes, so arm the button on the next event-loop turn instead of letting
	 * construction erase a repair nobody has confirmed. */
	destinationsChanged = true;
	QTimer::singleShot(0, this, [this]() { EnableApplyButton(true); });

	/* A whole value, not a keystroke: the claim moved, so the ask moves with it (AGENTS 9.14). The card's
	 * own re-arm merges this with the page's open-time dialling, so a follow costs one request. */
	RequestLadderFetchForDestination(id);

	return record(MaxResClaimState::Followed, "followed");
}

void OBSBasicSettings::RestateDestinationCanvasCeilings()
{
	for (const auto &entry : destinationLadderWidgets)
		RefreshDestinationLadderState(entry.first, false, false);
}

/* What each destination is doing in the running session. The state is read from the runtime entries OBSBasic
 * keeps for the session, so the page cannot drift out of step with what is actually connected, and it changes
 * nothing here: editing settings and driving the session stay separate things. With no session running every
 * label goes blank, which keeps the page looking the way it always did. */
void OBSBasicSettings::RefreshDestinationStates()
{
	if (destinationStateLabels.empty())
		return;

	OBSBasic *main = OBSBasic::Get();
	const bool streaming = main && obs_frontend_streaming_active();

	std::vector<OBSBasic::StreamSessionEntry> snapshot;
	if (streaming)
		snapshot = main->StreamSessionSnapshot(true);

	for (auto &entry : destinationStateLabels) {
		QLabel *label = entry.second;
		if (!label)
			continue;

		if (!streaming) {
			label->setText(QString());
			setClasses(label, "");
			continue;
		}

		const auto it =
			std::find_if(snapshot.begin(), snapshot.end(),
				     [&](const OBSBasic::StreamSessionEntry &e) { return e.id == entry.first; });
		if (it == snapshot.end()) {
			/* Not a connection of the session that is running: the destination is switched off, or it
			 * never got one. */
			label->setText(QTStr("Basic.Settings.Stream.Destinations.State.NotInSession"));
			setClasses(label, "text-warning");
			continue;
		}

		QString text;
		QString styling;
		switch (it->state) {
		case StreamDestinationRuntime::State::Live:
			text = QTStr("Basic.Settings.Stream.Destinations.State.Live");
			styling = "text-success";
			break;
		case StreamDestinationRuntime::State::DelayStarting:
			text = QTStr("Basic.Settings.Stream.Destinations.State.DelayStarting");
			styling = "text-warning";
			break;
		case StreamDestinationRuntime::State::Preparing:
		case StreamDestinationRuntime::State::Connecting:
			text = QTStr("Basic.Settings.Stream.Destinations.State.Connecting");
			styling = "text-warning";
			break;
		case StreamDestinationRuntime::State::Reconnecting:
			text = QTStr("Basic.Settings.Stream.Destinations.State.Reconnecting");
			styling = "text-danger";
			break;
		case StreamDestinationRuntime::State::Stopping:
		case StreamDestinationRuntime::State::DelayStopping:
			text = QTStr("Basic.Settings.Stream.Destinations.State.Stopping");
			break;
		case StreamDestinationRuntime::State::Stopped:
		default:
			/* Part of a session that is still running, but this connection is down: it stays that way
			 * until the user restarts it from the stats window. */
			text = QTStr("Basic.Settings.Stream.Destinations.State.Down");
			styling = "text-warning";
			break;
		}

		if (it->reconnectAttempt > 0)
			text += QTStr("Basic.Settings.Stream.Destinations.State.Attempt")
					.arg(QString::number(it->reconnectAttempt));

		/* S0: the reason, on the card. A connection that is down inside a session that keeps running has
		 * always been visible in the log and invisible on the screen; "Down" alone answered nothing about
		 * an encoder that refused to start, which is the case that costs the user a destination. */
		if (it->state == StreamDestinationRuntime::State::Stopped && !it->failureReason.empty()) {
			text += QTStr("Basic.Settings.Stream.Destinations.State.DownReason")
					.arg(QT_UTF8(it->failureReason.c_str()));
			styling = "text-danger";
		}

		label->setText(text);
		setClasses(label, styling);
	}
}

/* The track table's audio staging path: read every AUDIO picker the card shows, in the order the rows were
 * built, and write the audio slot list. An audio picker set to nothing carries no def id and is simply absent
 * from the list, so the list can never carry a hole the engine would have to fill with a null encoder -
 * ResolveAudioEncoder refuses a slot it cannot resolve. The video list is NOT written here: since Option B
 * (the user's 2026-12-18) the video pickers are view-only selectors and the video slots are owned by the
 * Add/Remove buttons. */
void OBSBasicSettings::StageDestinationTrackRows(const std::string &id)
{
	const auto entry = destinationTrackTables.find(id);
	if (entry == destinationTrackTables.end() || !entry->second.section)
		return;

	const QString prefix = QStringLiteral("destTrackPick_") + QString::fromStdString(id) + QStringLiteral("_");
	std::vector<std::string> audio;
	for (QComboBox *pick : entry->second.section->findChildren<QComboBox *>()) {
		const QString name = pick->objectName();
		if (!name.startsWith(prefix))
			continue;
		/* The kind is the last element of the name (..._v0, ..._a1), after the full id - which is
		 * [a-z0-9_-] and may itself end in something that looks like a slot - so the prefix carries the
		 * id and only the tail is tested. */
		if (!name.mid(prefix.size()).startsWith(QLatin1Char('a')))
			continue;
		const QString def_id = pick->currentData().toString();
		if (def_id.isEmpty())
			continue;
		audio.push_back(def_id.toStdString());
	}
	/* Option B (the user's 2026-12-18): only the AUDIO list is staged here now. The video pickers are
	 * view-only selectors - moving one shows a track's settings and edits nothing (the row's connect
	 * above) - and the video slot list is written only by the Add/Remove buttons through
	 * setEncoderVideoRefs. Reading the video pickers here would leak a previewed rendition into a slot
	 * and light Apply on a view, which is exactly what the redesign removes; a row that names nothing is
	 * still simply absent (ResolveDestinationEncoder refuses a hole, AGENTS 9.13). */
	destinationEdits.setEncoderAudioRefs(id, audio);
	RestateDestinationTracks(id);
}

/* The one write path of the track table, and the reason it is one path: the rows, the card's cost and
 * counts, and the page's dirty flag all move together and all of them read the staged model. None of it
 * goes through the page rebuild, which would collapse the card under the person editing it - see the
 * DestinationTrackTable comment in OBSBasicSettings.hpp.
 *
 * markChanged=false restates the same rows and leaves the page clean: the ladder that arrived on its own
 * staged the provider's defs, and no edit of the user's is behind them. The pool's pane restates either
 * way, because the pool is the thing that changed. */
/* The one writer of "does this card author its own video tracks".
 *
 * The answer is the route the connection takes, and the route moves while the dialog is open: the Go-Live
 * tick, the endpoint fields, a provider address typed or cleared, and a ladder answer arriving all change
 * it. So the state is restated from the model on every one of those changes and never left to the moment the
 * widgets were created (AGENTS 9.1) - and the state has more than one visible half (the row's Remove, the
 * Add, and the sentence that explains their absence), which is why one function owns all of it (AGENTS 9.19).
 *
 * What it does is re-run the table's own rebuild when - and only when - the route moved, because rebuild()
 * is what reads ladderVideoTrackCount() and builds or omits the two buttons behind it; restating in place
 * would mean a second rule deciding the same thing in a second place, and the two would drift. The rebuild
 * is the section's own (the table's layout plus the section body it owns), not the page rebuild that
 * MarkDestinationsChanged() schedules and that collapses the card under the person editing it (AGENTS 9.12).
 * markChanged stays false: the route is the model's fact, not an edit of the user's, and a card that changed
 * because a provider answered must not light Apply. */
void OBSBasicSettings::RestateDestinationTrackAuthoring(const std::string &id)
{
	const auto entry = destinationTrackTables.find(id);
	if (entry == destinationTrackTables.end())
		return;
	if (!entry->second.section) {
		/* The card is gone: a page rebuild took its widgets away. Drop the entry (AGENTS 8 rule 3). */
		destinationTrackTables.erase(entry);
		return;
	}

	/* The card's route, from the DIALOG's view of the ladder - so a fetched answer the user has not
	 * Applied yet moves these controls, while the reference file stays whatever Apply will write
	 * (providerLadderArmsVideoInDialog's declaration owns why the two predicates differ). The load pass
	 * keeps reading the on-disk form: a recommendation must not delete a setting nobody confirmed.
	 *
	 * The ROUTE predicate, not the answer predicate: the pass that owns these controls has to follow the
	 * tick the moment the hand moves it, not the provider's reply that may never arrive (the two comments
	 * at the build site and at providerLadderOwnsVideoRoute's declaration carry the measurement). One read
	 * for both halves, or the build and the restatement would disagree about which section to tear down. */
	const bool ladder_route =
		destinationEdits.providerLadderOwnsVideoRoute(id, MultitrackVideoDeveloperModeEnabled());
	const int route = ladder_route ? 1 : 0;
	if (entry->second.authoring_route == route)
		return;

	if (entry->second.rebuild)
		entry->second.rebuild();
	if (entry->second.restate)
		entry->second.restate();
}

void OBSBasicSettings::RestateDestinationTracks(const std::string &id, bool markChanged, bool relayout)
{
	const auto entry = destinationTrackTables.find(id);
	if (entry == destinationTrackTables.end())
		return;
	if (!entry->second.section) {
		/* The card is gone: a page rebuild took its widgets away between the click that queued this
		 * and the call itself. Drop the entry and touch nothing (AGENTS 8 rule 3). */
		destinationTrackTables.erase(entry);
		return;
	}

	if (markChanged)
		TouchDestinations();
	else
		TouchEncoderPoolPanes();
	if (relayout) {
		if (entry->second.rebuild)
			entry->second.rebuild();
	} else {
		/* The in-place half, for a field edit of a definition (the header's rule): rewrite the
		 * picker lines that quote the def - its item text embeds the codec, the picture and the
		 * rate control's number, so a typed value has to reach the control that names it (AGENTS
		 * 9.14's one mechanism) - and let the card's restate closure redo the cost and the header
		 * line below. Nothing is destroyed here: this walk is the pair of rebuild()'s loop that
		 * the pool pane answered with RestateEncoderDefPane's set-the-text restatement, and the
		 * walk is signal-blocked inside RestateRenditionPicker, so a rewritten line stages
		 * nothing. */
		const QString prefix =
			QStringLiteral("destTrackPick_") + QString::fromStdString(id) + QStringLiteral("_");
		for (QComboBox *pick : entry->second.section->findChildren<QComboBox *>()) {
			if (pick->objectName().startsWith(prefix))
				RestateRenditionPicker(pick, id);
		}
		/* And the resize-headroom rows of this card's panels. The number a head entry carries is the larger
		 * of a definition's configured resolution and the size its resolution override names - a fact about
		 * the DEFINITION, not about this card - so the edit that arrives here from the encoder-definitions
		 * pane, or from another card sharing the same encode, has to move it as it moves the picker line
		 * above (AGENTS 9.1: one read, one owner, all the widgets that answer that one question; the
		 * card-side edits of the same two fields restate the row through their own closures). */
		PruneDeadHeadroomRows(entry->second.headroomRows);
		for (const std::shared_ptr<EncoderHeadroomRowHandle> &row : entry->second.headroomRows) {
			if (row)
				row->RestateFromModel();
		}
	}
	if (entry->second.restate)
		entry->second.restate();
}

/* One definition can be what two cards upload - the fetched ladder matches a rendition onto a definition that
 * already exists, and both cards' rendition lists then carry the same id - and a row's text quotes that
 * definition. The def form restates the card whose widgets are under the cursor and nothing else, so the
 * other card goes on printing the picture the definition used to make: measured 2026-12-19, the 1440p60
 * definition both `twitch` and `twitch_2` upload carries the live picture override to 2160p60, and only the
 * edited card showed the "(2160p60)" half while the second named the encode it really joins. In place for
 * the same reason the def form is: a rebuild would take the form out from under the fingers that moved it
 * (AGENTS 9.12). */
void OBSBasicSettings::RestateCardsNamingDef(const std::string &defId)
{
	if (defId.empty())
		return;

	for (const StreamingDestination &d : destinationEdits.destinations()) {
		bool names = false;
		for (const std::string &did : DestinationRenditionDefs(d.id)) {
			if (did == defId) {
				names = true;
				break;
			}
		}
		if (!names) {
			for (const std::string &did : destinationEdits.encoderRefs(d.id).video) {
				if (did == defId) {
					names = true;
					break;
				}
			}
		}
		if (names)
			RestateDestinationTracks(d.id, false, false);
	}
}
