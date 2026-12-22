#include "OBSBasicSettings.hpp"

#include <properties-view.hpp>
#include <widgets/OBSBasic.hpp>

#include <utility/audio-encoders.hpp> /* ProfileTrackAudioBitrate: the number a mirrored track encodes at */

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QSpinBox>
#include <QSplitter>
#include <QStringList>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

/* Which codec this build can actually encode with - the same test the engine makes before it names an
 * encoder id to a create call (declared per translation unit across the frontend, AdvancedOutput.cpp:14 is
 * its home). */
extern bool EncoderAvailable(const char *encoder);

/* The encoder definition pool pane (U11, D18) and the recorder's own reference to a def (B12).
 *
 * A def is one encode, defined exactly once: the pool (encoders.json) carries the encoder plugin id
 * and the settings object verbatim, and every consumer - a destination's slot list, the recorder -
 * names it by id only. This file is the editing surface for both: the pane stages changes into the
 * same StreamingDestinations copy every other page of this dialog edits (destinationEdits), and
 * Apply/OK is what writes encoders.json and recording_encoder.json through it. Nothing here touches a
 * live encoder, and nothing here reads the profile files directly - the model owns those. The list is
 * deliberately short and capped - the defs are few by design, and an unbounded list would grow the tab
 * past the fields it exists to explain. */

namespace {

const char *recordingRefsFile = "recording_encoder.json";

/* The name a def goes by on screen is the dialog's (`OBSBasicSettings::defDisplayName`): its label, then the
 * encode's words derived from its fields. It lives with the destination model that names the cards, so the
 * list, a card's picker and a card's state line compose the same sentence (see OBSBasicSettings.hpp). */

/* What a destination is called, for the "in use by" lines: the display name, the id when it is gone. */
QString destinationName(const StreamingDestinations &dests, const std::string &id)
{
	const StreamingDestination *dest = dests.find(id);
	return dest ? QString::fromStdString(dest->name) : QString::fromStdString(id);
}

/* The slots the recorder's staged references name: printed next to the destination slots and counted
 * by the delete refusal, so a def the recording points at is never "unused". */
int recordingRefCount(const EncoderRefs &refs, const std::string &id)
{
	int count = 0;
	for (const auto &video : refs.video)
		if (video == id)
			count++;
	for (const auto &audio : refs.audio)
		if (audio == id)
			count++;
	return count;
}

} /* namespace */

/* The staged recording tracks that name one definition, summed over every card - see the header for why this
 * exists next to `recordingEncoderRefs` rather than on top of it. */
int OBSBasicSettings::recordingTrackRefCount(const std::string &defId) const
{
	int count = 0;
	for (const auto &card : recordingEdits) {
		EncoderRefs refs;
		refs.video = card.videoDefs;
		refs.audio = card.audioDefs;
		count += recordingRefCount(refs, defId);
	}
	return count;
}

int OBSBasicSettings::SetupEncoderPoolPane(QVBoxLayout *tabLayout, int insertIndex, bool collapsible)
{
	EncoderPoolPane pane;
	pane.collapsible = collapsible;
	/* On the destinations page the pane is flat and untitled: the row under this comment is its header and
	 * says the same words, and every line of that page is measured against a viewport (four destinations
	 * and the pane open measured 928 px in a 678 px one - the fold is that page's defect). The Recording
	 * tab keeps its titled group: it is not a scroll page, its height is not a budget, and the title is the
	 * only label that pane has on that tab. */
	pane.group = new QGroupBox(collapsible ? QString() : QTStr("Basic.Settings.Output.EncoderDefs.Title"), this);
	pane.group->setObjectName("encoderDefsGroup");
	pane.group->setFlat(collapsible);

	auto *outer = new QVBoxLayout(pane.group);
	if (collapsible) {
		/* The row is the whole cost of this pane on a page that has a measured viewport, so the frame
		 * carries no padding of its own: 9 px of group margin put the row under the fold (measured: the
		 * collapsed page ends 4 px past it even now). The editor's rows have their own spacing. */
		outer->setContentsMargins(4, 2, 4, 0);
		outer->setSpacing(0);
	}

	/* The pane's header row - the only part of it the destinations page pays while it is shut: a toggle
	 * that opens the editor in place, and the summary label that answers "which encoders exist, how many"
	 * from the collapsed row. Measured on this page: the editor is 320 px of a 678 px scroll viewport
	 * (47 %) while the page's task is to give ONE destination an encoder; the row is 37 px.
	 *
	 * It stays on the page: it is where the definitions a card names are read and edited, and a window of
	 * its own (an earlier shape of this slice) takes the editing away from the thing it describes. */
	pane.summary = new QLabel;
	pane.summary->setObjectName("encoderDefsSummary");

	if (!collapsible) {
		/* The Recording tab: no toggle, no collapse - the tab is not a page with a fold, and the pane is
		 * the only thing on it below the recorder's own fields. */
		outer->addWidget(pane.summary);
	} else {
		auto *defsToggle = new QToolButton;
		defsToggle->setObjectName("encoderDefsToggle");
		defsToggle->setCheckable(true);
		defsToggle->setAutoRaise(true);
		defsToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
		defsToggle->setArrowType(Qt::RightArrow);
		/* The button carries the pane's name (the group is untitled here), its arrow carries the state,
		 * and Show/Hide are the accessible name - a screen reader hears a verb, the eye reads the title
		 * once. The pane struct keeps plain QWidget pointers: the panes live in a std::vector that
		 * grows, so the QPointer is what a rebuild reads; the button's class is only needed here and in
		 * ToggleEncoderDefsPane, which casts. */
		defsToggle->setText(QTStr("Basic.Settings.Output.EncoderDefs.Title"));
		defsToggle->setAccessibleName(QTStr("Basic.Settings.Output.EncoderDefs.Show"));
		defsToggle->setToolTip(QTStr("Basic.Settings.Output.EncoderDefs.Show.ToolTip"));
		pane.toggle = defsToggle;

		auto *header = new QHBoxLayout;
		header->setContentsMargins(0, 0, 0, 0);
		header->addWidget(defsToggle);
		header->addWidget(pane.summary, 1);
		outer->addLayout(header);
	}

	pane.body = new QWidget(pane.group);
	pane.body->setObjectName("encoderDefsBody");
	auto *bodyLayout = new QVBoxLayout(pane.body);
	bodyLayout->setContentsMargins(0, 0, 0, 0);
	bodyLayout->setSpacing(4);

	/* No button bar above the lists any more. After the split below, "Add video encoder" sits with the
	 * video section and "Add audio encoder" with the audio one - the button that adds a row belongs to the
	 * list it fills - while Rename / Make a copy / Delete / Clean up stay a shared row, because they act on
	 * the pane's single selection whichever of the two lists holds it. */

	auto *bar2 = new QHBoxLayout;
	auto *rename = new QPushButton(QTStr("Basic.Settings.Output.EncoderDefs.Rename"));
	auto *duplicate = new QPushButton(QTStr("Basic.Settings.Output.EncoderDefs.Duplicate"));
	auto *deleteButton = new QPushButton(QTStr("Basic.Settings.Output.EncoderDefs.Delete"));
	auto *cleanUp = new QPushButton(QTStr("Basic.Settings.Output.EncoderDefs.CleanUp"));
	rename->setObjectName("encoderDefsRename");
	duplicate->setObjectName("encoderDefsDuplicate");
	deleteButton->setObjectName("encoderDefsDelete");
	cleanUp->setObjectName("encoderDefsCleanUp");
	bar2->addWidget(rename);
	bar2->addWidget(duplicate);
	bar2->addWidget(deleteButton);
	bar2->addWidget(cleanUp);
	bar2->addStretch(1);
	bodyLayout->addLayout(bar2);

	/* The defs list **above** the def's fields, not beside them. The history is the reason for the shape, so
	 * it stays here: side by side (rounds 55-62) kept the pane inside the dialog's width, and it cost the
	 * property form everything it needs - a 430 px column for a field set that wants 476 px (the NVENC
	 * rendition) and 768 px (a 4K AV1 one), in a column 379 px tall whose header, meta, attribution, action
	 * row and delete-reason sentence each took a share of the 360 px the NVENC form is. Three rounds fought
	 * that hole: the buttons painting over the colour range box (round 62, AGENTS 9.18), then "the area with
	 * the settings where you added the scrolling is too tiny" (round 63, answered with a 240 px floor), then
	 * "the scrolling now clips again. Can't you just remove the scrolling completely and move the encoder
	 * settings under the encoder definition box?" - and all three report the same fact: the plugin's property
	 * form is the tallest and widest widget on this page, so it is the one that must not live in a
	 * fixed-height column next to something else.
	 *
	 * Stacked, the form gets the pane's full width (740 px) and its own height with no viewport at all, and
	 * the surface that scrolls is the page's own scroll area (`scrollArea_3` -> `scrollAreaWidgetContents_5`
	 * in `OBSBasicSettings.ui`) - a page scroll reads as a document, a viewport inside a column reads as a
	 * box inside a box. The divider is the user's: the list keeps a few rows visible at the smallest size and
	 * drags wider. The old objection to the stack - "the form of the row you just selected sits ~250 px below
	 * it, past the page fold" - is answered by the pane being collapsed by default on the destinations page,
	 * and by the fact that scrolling a page to reach a field is cheaper than reading a field through a
	 * viewport that hides two thirds of them. */
	auto *cols = new QSplitter(Qt::Vertical);
	cols->setObjectName("encoderDefsColumns");
	cols->setChildrenCollapsible(false);
	cols->setHandleWidth(6);

	/* The two kinds of track, in two sections. A definition is one kind or the other and never both
	 * (EncoderDef::kind), and the wire has two positional slot lists (AGENTS 9.13), so the pane now answers
	 * its two questions - which video tracks, which audio tracks - with two lists, each with a named header
	 * the probe can address and geometry-score (AGENTS 8 rule 4: a widget the probe can measure is a named
	 * widget) and its own Add button. Both lists live in one container so the splitter keeps its two-pane
	 * contract: the rows above, the form below, the divider the user's. */
	auto *tracks = new QWidget;
	tracks->setObjectName("encoderDefsTracks");
	auto *tracksLayout = new QVBoxLayout(tracks);
	tracksLayout->setContentsMargins(0, 0, 0, 0);
	tracksLayout->setSpacing(4);

	pane.videoHeader = new QLabel(QTStr("Basic.Settings.Output.EncoderDefs.VideoTracks"));
	pane.videoHeader->setObjectName("encoderDefsVideoHeader");
	auto *addVideo = new QPushButton(QTStr("Basic.Settings.Output.EncoderDefs.AddVideo"));
	addVideo->setObjectName("encoderDefsAddVideo");
	auto *videoRow = new QHBoxLayout;
	videoRow->setContentsMargins(0, 0, 0, 0);
	videoRow->addWidget(pane.videoHeader, 1);
	videoRow->addWidget(addVideo);
	tracksLayout->addLayout(videoRow);

	pane.list = new QListWidget;
	pane.list->setObjectName("encoderDefsList");
	pane.list->setSelectionMode(QAbstractItemView::SingleSelection);
	/* The list's minimum width defaults to its widest row and the detail's to its form, so a wide
	 * property form would push the tab past the dialog edge: both columns compress. The row text is a
	 * compact line (the whole sentence is the tooltip) and it ellides in the middle, which keeps both
	 * ends - the size that identifies the rendition, and the count that says whether the def is shared.
	 * Measured on a real five-rendition ladder: 256 px of column, three lines per row, twelve defs =
	 * 36 lines and 1.3 screens; one line per def is 12 lines. */
	pane.list->setMinimumWidth(0);
	/* Stacked, the list's height is the splitter's share, so it gets an explicit floor. The user's call of
	 * 2026-11-24, answering the "the list shows ~2.5 rows at the 72 px floor" note: **"please make the encoder
	 * definitions box bigger, 3 times the size would be good"** - three times 72, so 216 px of one-line rows
	 * (measured 28 px each). That is the whole definition list of a real ladder profile visible at once:
	 * `twitch_test_provider` carries 7 defs (the profile's shared stream encoder, four video renditions and
	 * two audio tracks), and 7 x 28 = 196 px of text fits with air. The detail column's floor is its own sum
	 * of minimums - the property form's content height, 434 px on the NVENC rendition - so the two floors
	 * together are the pane's real demand and the page's scroll area is the surface that absorbs it. The
	 * divider is draggable from here, and `t69` asserts the floor so a future layout change cannot shrink the
	 * list back under a ladder's row count. */
	pane.list->setMinimumHeight(216);
	pane.list->setWordWrap(false);
	pane.list->setTextElideMode(Qt::ElideMiddle);
	pane.list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	tracksLayout->addWidget(pane.list);

	pane.audioHeader = new QLabel(QTStr("Basic.Settings.Output.EncoderDefs.AudioTracks"));
	pane.audioHeader->setObjectName("encoderDefsAudioHeader");
	auto *addAudio = new QPushButton(QTStr("Basic.Settings.Output.EncoderDefs.AddAudio"));
	addAudio->setObjectName("encoderDefsAddAudio");
	auto *audioRow = new QHBoxLayout;
	audioRow->setContentsMargins(0, 0, 0, 0);
	audioRow->addWidget(pane.audioHeader, 1);
	audioRow->addWidget(addAudio);
	tracksLayout->addLayout(audioRow);

	pane.audioList = new QListWidget;
	pane.audioList->setObjectName("encoderDefsAudioList");
	pane.audioList->setSelectionMode(QAbstractItemView::SingleSelection);
	pane.audioList->setMinimumWidth(0);
	/* The audio list keeps its own floor, and it is not the video list's 216 px. MAX_AUDIO_MIXES is six, so
	 * three visible rows answer "which codecs go out on which track" for the whole profile; the video list's
	 * floor is a ladder's rendition count (t69 asserts it), this one is a track count. The two floors plus the
	 * property form's own minimum are the pane's demand, and the page's scroll area is the surface that
	 * absorbs it (AGENTS 9.18: the container gets the height its content needs, the page scrolls). */
	pane.audioList->setMinimumHeight(84);
	pane.audioList->setWordWrap(false);
	pane.audioList->setTextElideMode(Qt::ElideMiddle);
	pane.audioList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	tracksLayout->addWidget(pane.audioList);

	auto *detail = new QWidget;
	detail->setObjectName("encoderDefsDetail");
	pane.detailLayout = new QVBoxLayout(detail);
	pane.detailLayout->setContentsMargins(6, 0, 0, 0);

	cols->addWidget(tracks);
	cols->addWidget(detail);
	cols->setStretchFactor(0, 1);
	cols->setStretchFactor(1, 4);
	/* 300 px is the tracks container's honest share: two headers (~52 px) and the two floors the lists
	 * insist on (216 + 84) ask for 352, and the splitter settles the surplus between the lists. The form
	 * below keeps its own demand - it is the tallest widget on the page (AGENTS 9.18). */
	cols->setSizes(QList<int>{300, 470});
	bodyLayout->addWidget(cols, 1);

	outer->addWidget(pane.body, 1);

	/* Shut by default on the destinations page: the cards above are what the page is for, and a pane that
	 * opens its list and its def form on every page visit pushes them under the fold (measured: 320 px of
	 * a 645 px content area). The summary in the header row is the answer to "what exists"; the body is the
	 * answer to "let me change one". The Recording tab has no fold to protect, so its body stays open. */
	pane.body->setVisible(!collapsible);

	encoderPoolPanes_.push_back(pane);

	/* The buttons address the pane by its index in encoderPoolPanes_: a captured copy would be const, and
	 * a reference to the local would dangle once this function returns. */
	const int paneIdx = int(encoderPoolPanes_.size()) - 1;
	if (collapsible && pane.toggle) {
		connect(static_cast<QToolButton *>(pane.toggle.data()), &QToolButton::toggled, this,
			[this, paneIdx](bool open) { ToggleEncoderDefsPane(paneIdx, open); });
	}
	connect(addVideo, &QPushButton::clicked, this, [this] { CreateNewEncoderDef("video"); });
	connect(addAudio, &QPushButton::clicked, this, [this] { CreateNewEncoderDef("audio"); });
	connect(rename, &QPushButton::clicked, this,
		[this, paneIdx] { RenameSelectedEncoderDef(encoderPoolPanes_[paneIdx]); });
	connect(duplicate, &QPushButton::clicked, this,
		[this, paneIdx] { DuplicateSelectedEncoderDef(encoderPoolPanes_[paneIdx]); });
	connect(deleteButton, &QPushButton::clicked, this,
		[this, paneIdx] { DeleteSelectedEncoderDef(encoderPoolPanes_[paneIdx]); });
	connect(cleanUp, &QPushButton::clicked, this,
		[this, paneIdx] { CleanUpUnusedEncoderDefs(encoderPoolPanes_[paneIdx]); });
	/* Selecting a row in either list is the pane's **one** selection: the detail column edits a single
	 * definition, so the other list is cleared with its signals blocked - the clear must not re-enter this
	 * handler, whose nested pass is exactly what RebuildEncoderPoolPanes exists to keep out (AGENTS 9.12:
	 * 139 property-form constructions in 200 ms was that loop's fingerprint). */
	auto clearTheOtherList = [](const QListWidget *self, QListWidget *other) {
		if (!self || !other || !self->currentItem() || !other->currentItem())
			return;
		const QSignalBlocker silenced(other);
		other->clearSelection();
		other->setCurrentRow(-1);
	};
	connect(pane.list, &QListWidget::currentItemChanged, this,
		[this, paneIdx, clearTheOtherList](QListWidgetItem *, QListWidgetItem *) {
			EncoderPoolPane &p = encoderPoolPanes_[paneIdx];
			clearTheOtherList(p.list, p.audioList);
			RebuildEncoderDefDetail(p);
		});
	connect(pane.audioList, &QListWidget::currentItemChanged, this,
		[this, paneIdx, clearTheOtherList](QListWidgetItem *, QListWidgetItem *) {
			EncoderPoolPane &p = encoderPoolPanes_[paneIdx];
			clearTheOtherList(p.audioList, p.list);
			RebuildEncoderDefDetail(p);
		});

	tabLayout->insertWidget(insertIndex, pane.group);
	RebuildEncoderPoolPanes();

	/* The index is the position in encoderPoolPanes_, which the tabs' build order assigns - so the tab
	 * that addresses its pane later stores what this call returned rather than hard-coding a number. */
	return paneIdx;
}

/* The pane's single state change, and the only way in: the header row stays, the editor under it comes
 * and goes. A step that opens it from code (the probe, a card that wants a definition named in front of
 * the user) goes through here too, so the button's label and arrow can never fall out of step with what
 * is on screen - the button IS the state.
 *
 * Opening re-reads the pool: a card can add a private definition, or clone one, while this pane is shut,
 * and a list that was filled at setup time would show a pool that no longer exists. */
void OBSBasicSettings::ToggleEncoderDefsPane(int paneIdx, bool open)
{
	if (paneIdx < 0 || size_t(paneIdx) >= encoderPoolPanes_.size())
		return;

	EncoderPoolPane &pane = encoderPoolPanes_[size_t(paneIdx)];
	if (pane.body)
		pane.body->setVisible(open);
	if (auto *button = static_cast<QToolButton *>(pane.toggle.data())) {
		button->setAccessibleName(QTStr(open ? "Basic.Settings.Output.EncoderDefs.Hide"
						     : "Basic.Settings.Output.EncoderDefs.Show"));
		button->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
	}

	if (open)
		RebuildEncoderPoolPanes();
}

/* The pane's header count, in the one place it is spelled. The rebuild and the in-place restatement print
 * the same sentence, and a count with two writers is a count that eventually disagrees with itself: this
 * reads the pool it describes rather than taking numbers from the caller that walked it (AGENTS 9.14). */
void OBSBasicSettings::SetEncoderPoolSummary(EncoderPoolPane &pane)
{
	if (!pane.summary)
		return;

	const EncoderPool &pool = destinationEdits.encoderPool();
	if (!pool.usable()) {
		pane.summary->setText(QString::fromStdString(pool.loadError()));
		return;
	}

	long long videos = 0;
	long long audios = 0;
	const auto &defs = pool.defs();
	for (const auto &def : defs) {
		if (def.kind == "video")
			videos++;
		else
			audios++;
	}

	/* The count is known, so the word's number is known: "(s)" reads like a placeholder. */
	if (defs.size() == 1)
		pane.summary->setText(
			QTStr("Basic.Settings.Output.EncoderDefs.Summary.One").arg(int(videos)).arg(int(audios)));
	else
		pane.summary->setText(QTStr("Basic.Settings.Output.EncoderDefs.Summary")
					      .arg(int(defs.size()))
					      .arg(int(videos))
					      .arg(int(audios)));
}

void OBSBasicSettings::RebuildEncoderPoolPanes()
{
	/* One pass at a time, for two reasons that are the same reason. Mutating a pane's list - clear(),
	 * addItem(), setCurrentRow() - moves its current item, and the list's currentItemChanged handler
	 * rebuilds that pane's detail column: a second pass nested inside the first, whose list mutation nests a
	 * third. Measured 2026-11-24 in the log of one def-pane edit: **139 property-form constructions in
	 * 200 ms** (the repeated "Unknown property combobox-editable"), each pass tearing down the column the
	 * previous one built and handing its widgets to deleteLater - which is how a form on a live call stack
	 * ends up freed. The list's signals are blocked across the mutation below; this flag is the belt that
	 * keeps every other re-entry out. */
	if (encoderPoolRebuildActive_)
		return;
	encoderPoolRebuildActive_ = true;
	struct Guard {
		bool &flag;
		~Guard() { flag = false; }
	} guard{encoderPoolRebuildActive_};

	const EncoderPool &pool = destinationEdits.encoderPool();
	const auto &defs = pool.defs();

	for (auto &pane : encoderPoolPanes_) {
		if (!pane.list || !pane.audioList)
			continue;

		QString keepId;
		/* A definition the page just created outranks the row that was highlighted: that is the
		 * definition whose editor the user asked for. The flag is consumed once, below, after every pane
		 * has restored its selection from it (the panes all list every definition). */
		if (!encoderDefSelectAfterRebuild_.empty())
			keepId = QString::fromStdString(encoderDefSelectAfterRebuild_);
		else
			keepId = QString::fromStdString(SelectedEncoderDefId(pane));

		/* Silence the list across the mutation: clear() and addItem() move the current item, and its
		 * currentItemChanged handler is RebuildEncoderDefDetail - the nested pass this function exists to
		 * run once. The blocker dies with the iteration, so a row the user selects afterwards rebuilds the
		 * column as it always has, and the detail column is rebuilt below by this function. */
		/* Both lists are silenced across the mutation for the reason above - each one's currentItemChanged
		 * handler is the detail rebuild, and the cross-list clear those handlers run would otherwise land
		 * inside this pass. */
		const QSignalBlocker silenced(pane.list);
		const QSignalBlocker silencedAudio(pane.audioList);
		pane.list->clear();
		pane.audioList->clear();
		for (const auto &def : defs) {
			const bool video = (def.kind == "video");
			/* Compact on the row, whole in the tooltip: the row answers "which rendition", the sentence
			 * answers "which definition, used by what". The kind decides **which list** the row lands in, so
			 * the split is a fact of the layout rather than a word the user has to read off each line. */
			auto *item = new QListWidgetItem(EncoderDefCompactLine(def));
			item->setToolTip(EncoderDefSummaryLine(def, true));
			item->setData(Qt::UserRole, QString::fromStdString(def.id));
			(video ? pane.list : pane.audioList)->addItem(item);
		}

		SetEncoderPoolSummary(pane);
		if (!keepId.isEmpty()) {
			/* The id lives in exactly one of the two lists (a def is one kind), so the walk that finds it
			 * also decides which list carries the selection - and the other is left with nothing current,
			 * which is the pane's single-selection contract that the two handlers keep. */
			QListWidget *const video = pane.list;
			QListWidget *const audio = pane.audioList;
			QListWidget *chosen = nullptr;
			for (QListWidget *l : {video, audio}) {
				if (!l)
					continue;
				for (qsizetype i = 0; i < l->count(); i++) {
					if (l->item(i)->data(Qt::UserRole).toString() == keepId) {
						chosen = l;
						l->setCurrentRow(int(i));
						break;
					}
				}
				if (chosen)
					break;
			}
			QListWidget *other = (chosen == video) ? audio : video;
			if (chosen && other && other->currentItem()) {
				const QSignalBlocker silencedOther(other);
				other->clearSelection();
				other->setCurrentRow(-1);
			}
		}

		RebuildEncoderDefDetail(pane);
	}

	/* The selection request is spent: every pane has restored from it. */
	encoderDefSelectAfterRebuild_.clear();

	/* The recording cards' track pickers list the pool's definitions, so a pool edit restages them - row by
	 * row and in place, which is what the retired pickers did with their two combos. A page rebuild here
	 * would collapse every card the user is standing in (§9.12). */
	for (const auto &entry : recordingCardWidgets)
		RestateRecordingTracks(entry.first);
}

/* Every row of every pane, restated from the staged pool **without** destroying a widget the person at the
 * window is using.
 *
 * WHY THIS EXISTS. TouchDestinations() - the call AGENTS 9.12 gives every card field for a value edit - ended
 * in TouchEncoderPoolPanes(), which queued a full RebuildEncoderPoolPanes(). That pass clears both lists and
 * runs RebuildEncoderDefDetail(), which deletes the property form and builds a new one: an edit of any card
 * field therefore made the encoder settings vanish and reappear on the next event-loop turn. The report of
 * 2026-12-11 named the field, not the widget: "after every keystroke into the maximum encode width field it
 * resets/hides the encoder settings ... they disappear and appear again in a few milliseconds". The pane sits
 * **outside** the card, so the field the user is typing into survives the rebuild that the field's own commit
 * armed - and the rebuild takes the focus out of the line edit, which fires the editingFinished that stages
 * the value, which touches the page, which rebuilds again. A value edit looped with itself.
 *
 * A row is two pure functions of its definition (EncoderDefCompactLine, EncoderDefSummaryLine), so a value
 * edit restates them in place - the same answer RebuildEncoderPoolPanes itself already gives the recording
 * cards' pickers for the same reason (§9.12). What still needs the rebuild is a changed **set** of
 * definitions: a def a fetch created, a def the user deleted, a pool that failed to load. That is detected
 * here and handed back to the rebuild, so a caller never has to know which of the two its edit was - and
 * neither the card page nor the detail column is ever torn down by a keystroke. */
void OBSBasicSettings::RestateEncoderPoolRows()
{
	/* The rebuild's own re-entry guard: a restatement runs inside a rebuild's pass never, and the
	 * rebuild is the heavier answer, so the guard defers rather than nesting the two. */
	if (encoderPoolRebuildActive_)
		return;

	const EncoderPool &pool = destinationEdits.encoderPool();
	if (!pool.usable()) {
		RebuildEncoderPoolPanes(); /* the load error is the rebuild's to print, empty lists and all */
		return;
	}

	QStringList wantVideo;
	QStringList wantAudio;
	for (const auto &def : pool.defs()) {
		if (def.kind == "video")
			wantVideo << QString::fromStdString(def.id);
		else
			wantAudio << QString::fromStdString(def.id);
	}

	const auto listed = [](QListWidget *list) {
		QStringList ids;
		if (list) {
			for (qsizetype i = 0; i < list->count(); i++)
				ids << list->item(i)->data(Qt::UserRole).toString();
		}
		return ids;
	};

	for (auto &pane : encoderPoolPanes_) {
		if (!pane.list || !pane.audioList)
			continue;
		if (listed(pane.list) != wantVideo || listed(pane.audioList) != wantAudio) {
			/* A definition came or went - structure, which the rebuild owns (and which is what its
			 * selection-restore and its detail column are for). */
			RebuildEncoderPoolPanes();
			return;
		}
	}

	for (auto &pane : encoderPoolPanes_) {
		if (!pane.list || !pane.audioList)
			continue;
		for (QListWidget *l : {pane.list.data(), pane.audioList.data()}) {
			/* The blocker sits on the **list**: QSignalBlocker takes a QObject, and the signal a
			 * setText could raise (QListWidget::itemChanged) is the list's own. Nothing in this
			 * dialog connects itemChanged today, and the belt is for whoever connects it tomorrow -
			 * a restatement must never look like the user edited a row. */
			const QSignalBlocker silence(l);
			for (qsizetype i = 0; i < l->count(); i++) {
				QListWidgetItem *item = l->item(i);
				const EncoderDef *def = pool.find(item->data(Qt::UserRole).toString().toStdString());
				if (!def)
					continue; /* the walk above proved the sets agree; belt for a mutation in between */
				const QString line = EncoderDefCompactLine(*def);
				const QString tip = EncoderDefSummaryLine(*def, true);
				if (item->text() != line)
					item->setText(line);
				if (item->toolTip() != tip)
					item->setToolTip(tip);
			}
		}
		SetEncoderPoolSummary(pane);
	}

	/* The recording cards' track pickers list the pool's definitions, so a pool edit restages them - in
	 * place, as the pass above does (§9.12). */
	for (const auto &entry : recordingCardWidgets)
		RestateRecordingTracks(entry.first);
}

/* A recording card's track row names the encode; the definitions pane under the tab is the only thing
 * that edits it, so the pane's selection follows the row's choice. Until 2026-12-16 the picker staged the
 * reference and the pane stayed on the row the list last clicked, which put x264's fields - its Color
 * Format dropdown above all, the one list that differs per codec - under a track the user had just moved
 * to libvpx ("the settings that were displayed were from x264 instead of libvpx", round 199): every
 * codec-derived field on screen described the encoder the person had just left (AGENTS 9.14: what is
 * displayed must be the chosen object's). The move is the pane's own click path - setCurrentRow fires the
 * currentItemChanged that clears the sibling list and rebuilds the detail column, and only the detail
 * column: the picker lives on the card, outside the region the rebuild tears down (AGENTS 9.12). A def the
 * list has not seen (made since its last rebuild) rides the rebuild's restore flag, the same answer
 * CreateNewEncoderDef gives a definition it just minted. */
void OBSBasicSettings::SelectEncoderDefInPane(int paneIdx, const std::string &defId)
{
	if (defId.empty() || paneIdx < 0 || size_t(paneIdx) >= encoderPoolPanes_.size())
		return;
	EncoderPoolPane &pane = encoderPoolPanes_[size_t(paneIdx)];
	const QString wanted = QString::fromStdString(defId);
	for (QListWidget *l : {pane.list.data(), pane.audioList.data()}) {
		if (!l)
			continue;
		for (qsizetype i = 0; i < l->count(); i++) {
			if (l->item(i)->data(Qt::UserRole).toString() == wanted) {
				if (l->currentRow() != int(i))
					l->setCurrentRow(int(i));
				return;
			}
		}
	}
	encoderDefSelectAfterRebuild_ = defId;
	RebuildEncoderPoolPanes();
}

QString OBSBasicSettings::EncoderDefSummaryLine(const EncoderDef &def, bool includeRecorder) const
{
	/* Every reason the def exists, composed - see EncoderDefReasonsFor. This is the tooltip the list row
	 * carries, and the whole sentence the (deliberately short) row cannot fit. */
	EncoderDefReasons reasons = EncoderDefReasonsFor(def);
	if (!includeRecorder)
		reasons.recorder_slots = 0;

	QString text = defDisplayName(def);
	/* The plugin id is not printed in this line: the derived words already name the codec in the plugin's
	 * own word ("NVENC HEVC"), and a row that carries the id as well reads as two names for one encode.
	 * The id is where it always was - the detail header's tooltip, and the log. (The old test for "the
	 * display name IS the type" existed because a fresh def's name was its codec id; the composer's
	 * per-part guard now keeps the codec word from appearing twice.) */
	text += " (" + QString::fromStdString(def.kind) + ")";

	const QStringList lines = EncoderDefAttributionLines(reasons);
	if (!lines.isEmpty())
		text += " - " + lines.join(QStringLiteral(" "));
	return text;
}

/* The pair every count in the UI prints, chosen in the one place: both numbers are known, so the nouns agree
 * with them - "1 slot(s) on 1 card(s)" is what a template that ignores its numbers produces, and before this
 * the card printed that while the list printed "1 slot on 1 card" for the same definition. */
QString OBSBasicSettings::EncoderUsePhrase(long long slotCount, long long cardCount) const
{
	if (slotCount == 1 && cardCount == 1)
		return QTStr("Basic.Settings.Output.EncoderDefs.InUseBy.1.1");
	if (slotCount == 1)
		return QTStr("Basic.Settings.Output.EncoderDefs.InUseBy.1.N").arg(int(cardCount));
	if (cardCount == 1)
		return QTStr("Basic.Settings.Output.EncoderDefs.InUseBy.N.1").arg(int(slotCount));
	return QTStr("Basic.Settings.Output.EncoderDefs.InUseBy").arg(int(slotCount)).arg(int(cardCount));
}

/* Every reason a definition exists, read out of the model the cards write - never inferred from a row label,
 * a shape, a hash or an owner string alone (AGENTS 9.16). The reasons are independent and additive: one def
 * can be named by slots on two cards, be a provider's ladder row, and be the recorder's, at the same
 * time. This is the function that replaced the "unused" badge: a def read `unused` for a reason the
 * badge did not state - a live provider ladder's rows, or a card's fallback encode, are used without
 * being named by a slot, so `Clean up unused` once offered a
 * streaming ladder's rows for deletion. */
OBSBasicSettings::EncoderDefReasons OBSBasicSettings::EncoderDefReasonsFor(const EncoderDef &def) const
{
	EncoderDefReasons r;
	r.is_video = (def.kind == "video");

	/* A ladder mirror is owned by the card that CLAIMS it, and a claim is read from the rendition lists,
	 * not from the origin tag - DestinationClaimingRendition carries the two measurements that settled it.
	 * The tag still answers "which fetch made this definition", and the provider's own row label still
	 * comes from providerRow; what the tag cannot answer is "does any card still upload it", and
	 * `deletable` below is the one cleanup predicate. Ownership read off the tag alone therefore made an
	 * orphaned mirror - a card whose endpoint moved away, its claim cleared and its defs left in the pool
	 * (AGENTS 9.16) - undeletable litter the pane described as five rows of a live ladder. */
	const std::string ladder_claimer = DestinationClaimingRendition(def.id);
	r.ladder_owned = !ladder_claimer.empty();
	if (r.ladder_owned) {
		r.ladder_owner = destinationName(destinationEdits, ladder_claimer);
		r.ladder_row = QString::fromStdString(def.providerRow);
	}

	/* The ladder override, read out of the def: the mode it runs in and the cards it applies to. The
	 * cards are resolved to names **here**, so the sentence composer has one source for a card's name
	 * and a disabled card is spoken exactly as a slot card is (AGENTS 9.1: one read, one owner). */
	r.ladder_override = def.overrides();
	r.ladder_override_dedicated = def.overridesDedicated();
	if (r.ladder_override) {
		for (const auto &dest : destinationEdits.destinations()) {
			if (!def.overridesCard(dest.id))
				continue;
			QString name = destinationName(destinationEdits, dest.id);
			if (!dest.enabled)
				name += QStringLiteral(" ") +
					QTStr("Basic.Settings.Output.EncoderDefs.Attr.CardDisabled");
			r.override_cards << name;
		}
		/* An empty list is not "nobody": it is the card whose ladder produced the def. A list that
		 * resolves to nothing names the dead ids instead, because a tick nobody can see is a feature
		 * that stopped working in silence (AGENTS 9.11). */
		if (r.override_cards.isEmpty())
			r.override_cards << QTStr(def.overrideDestinations.empty()
							  ? "Basic.Settings.Output.EncoderDefs.Attr.OverrideOwnCard"
							  : "Basic.Settings.Output.EncoderDefs.Attr.OverrideNoCards");
	}

	/* The pane's row for one profile audio track. No slot names it: a connection that uploads the mix is fed
	 * by the profile's shared per-mix encoder, so the usage cannot be read from a reference file - it has to
	 * be read from the mix itself, which is what the cards answer with (audioTrackMixes). Without this the
	 * row read "safe to delete" under a track the session encodes every second, and the cleanup sheet
	 * offered the profile's own audio away: the same class of lie the single "unused" badge once told, for
	 * the same reason - a def can be used without being named by a slot (§9.16, §9.11). */
	static constexpr std::string_view profile_track_origin = "profile-track";
	if (def.kind == "audio" && def.origin == profile_track_origin) {
		r.profile_track = true;
		r.track_mix = def.trackId;
		r.track_vod = def.vod;
		for (const StreamingDestination &dest : destinationEdits.destinations()) {
			bool uploads = false;
			if (def.vod) {
				uploads = (destinationEdits.vodTrackMixerIdx(dest.id) == def.trackId);
			} else {
				const std::vector<int> mixes = destinationEdits.audioTrackMixes(dest.id);
				uploads = std::find(mixes.begin(), mixes.end(), def.trackId) != mixes.end();
			}
			if (!uploads)
				continue;
			QString name = destinationName(destinationEdits, dest.id);
			/* A disabled card still names the mix in its reference file and will upload it the moment
			 * it is switched on, so it is spoken as what it is rather than left out (§9.2). */
			if (!dest.enabled)
				name += QStringLiteral(" ") +
					QTStr("Basic.Settings.Output.EncoderDefs.Attr.CardDisabled");
			r.track_cards << name;
		}
		r.track_cards.removeDuplicates();
	}

	const auto use = destinationEdits.encoderUse(def.id);
	r.slot_count = use.slotCount;
	r.card_count = use.cardCount;

	/* One sentence per card that names it, with the slots numbered the way the wire numbers them (the list
	 * is positional, AGENTS 9.13) and a disabled card spoken as disabled - a def named only by a card that
	 * is switched off is still named, and its reference file is on disk and says so. */
	const auto usages = destinationEdits.defUsage(def.id);
	QStringList seen;
	for (const auto &u : usages) {
		const QString dest_id = QString::fromStdString(u.destId);
		if (seen.contains(dest_id))
			continue;
		seen << dest_id;

		QStringList video, audio;
		for (const auto &s : usages) {
			if (QString::fromStdString(s.destId) != dest_id)
				continue;
			(s.video ? video : audio) << QString::number(s.slot + 1);
		}
		QStringList parts;
		if (!video.isEmpty())
			parts << QTStr("Basic.Settings.Output.EncoderDefs.Attr.SlotsVideo")
					 .arg(video.join(QStringLiteral(", ")));
		if (!audio.isEmpty())
			parts << QTStr("Basic.Settings.Output.EncoderDefs.Attr.SlotsAudio")
					 .arg(audio.join(QStringLiteral(", ")));

		QString name = destinationName(destinationEdits, u.destId);
		const StreamingDestination *dest = destinationEdits.find(u.destId);
		if (dest && !dest->enabled)
			name += QStringLiteral(" ") + QTStr("Basic.Settings.Output.EncoderDefs.Attr.CardDisabled");

		r.slot_cards << QTStr("Basic.Settings.Output.EncoderDefs.Attr.NamedBy")
					.arg(name)
					.arg(parts.join(QStringLiteral(", ")));
	}

	r.recorder_slots = recordingTrackRefCount(def.id);

	/* The one eligibility answer - the badge, the Delete button and the cleanup sheet all read it. Anything
	 * the model says depends on this def keeps it, and a def the pane cannot account for is kept too. The
	 * profile's stream encoder used to be a third reason here (a synthesised def that no card could delete);
	 * it is not a definition any more (2026-12-04), so nothing is kept for being it. */
	r.deletable = !r.ladder_owned && r.slot_count == 0 && r.recorder_slots == 0 && !r.profile_track;
	return r;
}

/* The sentences, in the order a reader checks them: what the def is, who uses it, then the only line that
 * invites a deletion. Every applicable reason prints - a single badge that hides the second reason of a def
 * that has two is the shape this replaces. */
QStringList OBSBasicSettings::EncoderDefAttributionLines(const EncoderDefReasons &reasons) const
{
	QStringList lines;

	if (reasons.ladder_owned) {
		lines << (reasons.ladder_row.isEmpty()
				  ? QTStr("Basic.Settings.Output.EncoderDefs.Attr.Mirror").arg(reasons.ladder_owner)
				  : QTStr("Basic.Settings.Output.EncoderDefs.Attr.MirrorRow")
					    .arg(reasons.ladder_owner)
					    .arg(reasons.ladder_row));
		lines << QTStr("Basic.Settings.Output.EncoderDefs.Attr.MirrorNote");
		/* "Mirrors the ladder" is not yet an answer to "so can I change the bitrate here?". It used to be
		 * a refusal: the encode read the provider's row and the next fetch replaced an un-named row's
		 * definition, which the pane said out loud ("Editing these numbers changes no stream"). That is
		 * not the shape any more - this definition is the only surface where a ladder row's rate control,
		 * bitrate and ceiling can be typed, so the numbers reach the encoder (EncoderPool::ladderOverrides
		 * hands the def to the session as a mirror rule) and the cost line prices the row with them
		 * (AGENTS 9.14: a field that exists reaches a consumer, and what it does is said here). */
		if (reasons.slot_count == 0 && !reasons.ladder_override) {
			lines << QTStr("Basic.Settings.Output.EncoderDefs.Attr.MirrorEncodes");
			lines << QTStr("Basic.Settings.Output.EncoderDefs.Attr.MirrorRoute");
		}
	}

	/* The override, printed on the same row the provider sentence is on: "the provider's numbers
	   encode" and "your settings encode on these cards" are one answer read together, and a def that
	   became an override must stop reading as refused. The mode's words carry the cost, because the
	   cost is the user's choice and the number of encode sessions is what it buys (AGENTS 9.16). */
	if (reasons.ladder_override) {
		lines << QTStr("Basic.Settings.Output.EncoderDefs.Attr.Override")
				 .arg(QTStr(reasons.ladder_override_dedicated
						    ? "Basic.Settings.Output.EncoderDefs.Attr.Override.Dedicated"
						    : "Basic.Settings.Output.EncoderDefs.Attr.Override.Shared"))
				 .arg(reasons.override_cards.join(QStringLiteral(", ")));
		/* The mode is a choice with a price: a dedicated row owns an encoder session, while a
		 * shared row only supplies its settings where this card is the first consumer. Putting
		 * that on its own sentence keeps the first line identifying and hides the cost behind the
		 * named disclosure, as AGENTS 9.18 budgets this block (and as the fan-out log states it). */
		lines << QTStr(reasons.ladder_override_dedicated
				       ? "Basic.Settings.Output.EncoderDefs.Attr.OverrideMode.Dedicated"
				       : "Basic.Settings.Output.EncoderDefs.Attr.OverrideMode.Shared");
	}

	lines << reasons.slot_cards;

	/* The mirrored profile track: what it is, then who uploads it, then the sentence that has to be said
	 * today. The definition is the pane's **view** of a value the Output Audio tab still writes, and a row
	 * that looks like an encoder the user edits here while the number that encodes is edited on another page
	 * is the §9.14 lie this replaces with a sentence instead of a silence. The line goes away with the tab
	 * (round 131), and the row's number is the profile's own, clamped the way the encoder clamps it, so what
	 * is shown is at least what runs. */
	if (reasons.profile_track) {
		lines << QTStr(reasons.track_vod ? "Basic.Settings.Output.EncoderDefs.Attr.TrackVod"
						 : "Basic.Settings.Output.EncoderDefs.Attr.Track")
				 .arg(reasons.track_mix);
		lines << (reasons.track_cards.isEmpty()
				  ? QTStr("Basic.Settings.Output.EncoderDefs.Attr.TrackNoUsers").arg(reasons.track_mix)
				  : QTStr("Basic.Settings.Output.EncoderDefs.Attr.TrackUsers")
					    .arg(reasons.track_cards.join(QStringLiteral(", "))));
		lines << QTStr("Basic.Settings.Output.EncoderDefs.Attr.TrackOwner");
	}

	/* The next question after "can I change this" is "what is reused", and the pane said nothing about it:
	   the arithmetic lives in the fan-out's log line ("encodes C video encoder(s) for its M rendition(s) and
	   uploads J", the session's "N before sharing, M distinct sets") and nowhere on the page - so an edit of
	   a preset on a rendition another destination already created reads as "my settings were overridden". The
	   identity is the pool's rendition key (MultitrackEncoderPool: codec, size, frame rate, keyframe interval,
	   canvas and colour format) and the quality knobs are deliberately **out** of it (the user's call of
	   2026-11-24: 15 encodes over 11 identities down to 7 sets on an adapter that grants 8 sessions). The
	   short sentence is the visible one; the full rule sits in the tooltip and the disclosure. */
	if (reasons.is_video && (reasons.ladder_owned || reasons.slot_count > 0))
		lines << QTStr("Basic.Settings.Output.EncoderDefs.Attr.SharedRendition");

	if (reasons.recorder_slots > 0)
		lines << QTStr("Basic.Settings.Output.EncoderDefs.Attr.Recorder");

	if (lines.isEmpty())
		lines << QTStr("Basic.Settings.Output.EncoderDefs.Attr.Free");

	return lines;
}

/* Why the cleanup sheet keeps a definition, in the pane's own words: the sheet lists what it will NOT delete
 * and why, so "zero deletions offered" reads as an answer and not as a dead button. */
QString OBSBasicSettings::EncoderDefKeepReason(const EncoderDefReasons &reasons) const
{
	if (reasons.ladder_owned)
		return reasons.ladder_row.isEmpty()
			       ? QTStr("Basic.Settings.Output.EncoderDefs.Keep.Mirror").arg(reasons.ladder_owner)
			       : QTStr("Basic.Settings.Output.EncoderDefs.Keep.MirrorRow")
					 .arg(reasons.ladder_owner)
					 .arg(reasons.ladder_row);
	if (reasons.slot_count > 0)
		return QTStr("Basic.Settings.Output.EncoderDefs.Keep.Slots");
	if (reasons.recorder_slots > 0)
		return QTStr("Basic.Settings.Output.EncoderDefs.Keep.Recorder");
	/* Last of the reasons: a mirrored track that a card also names in a slot is kept for the slot, which is
	 * the reason the user can still act on (the track list is the state that changes what uploads). */
	if (reasons.profile_track)
		return QTStr(reasons.track_vod ? "Basic.Settings.Output.EncoderDefs.Keep.TrackVod"
					       : "Basic.Settings.Output.EncoderDefs.Keep.Track")
			.arg(reasons.track_mix);
	return QString();
}

/* The tail the list row and a card's def line append, in the fewest words that answer "who uses this": a
 * a provider row belongs to its card's ladder, a def only the recorder names is the recording's, and one
 * row says "safe to delete" - the row that is truly free. The word "unused" covered all of those, a live
 * ladder's rows among them, which is why "Clean up unused" once offered a streaming ladder for deletion. */
QString OBSBasicSettings::EncoderDefUseTail(const EncoderDefReasons &reasons) const
{
	const long long total_slots = reasons.slot_count + reasons.recorder_slots;

	if (reasons.ladder_owned)
		return QTStr("Basic.Settings.Output.EncoderDefs.Row.Mirror").arg(reasons.ladder_owner);
	if (total_slots > 0) {
		return reasons.card_count <= 1
			       ? QTStr("Basic.Settings.Output.EncoderDefs.Row.Card")
			       : QTStr("Basic.Settings.Output.EncoderDefs.Row.Cards").arg(reasons.card_count);
	}
	if (reasons.recorder_slots > 0)
		return QTStr("Basic.Settings.Output.EncoderDefs.Row.Recorder");
	/* After the slot and recorder tails, which name a consumer the user can still point at; before the free
	 * row, which this definition may never claim - it is the profile's own audio, encoded whether or not a
	 * slot names it, and "safe to delete" beside it is the badge that once offered a live ladder away. */
	if (reasons.profile_track)
		return reasons.track_cards.isEmpty()
			       ? QTStr("Basic.Settings.Output.EncoderDefs.Row.TrackFree").arg(reasons.track_mix)
			       : QTStr("Basic.Settings.Output.EncoderDefs.Row.Track")
					 .arg(reasons.track_mix)
					 .arg(reasons.track_cards.join(QStringLiteral(", ")));
	return QTStr("Basic.Settings.Output.EncoderDefs.Row.Free");
}

/* One line saying what a definition encodes: its name, then the encode's words - the row's own key for
 * its picture, the codec's own name, its rate control and the number that control reads - and how
 * widely it is used. The use counts are this pane's subject, so they are the tail; a provider response
 * names the picture while a hand-made definition may not, and when the def carries no picture its name
 * says what it has. No word here is invented: the codec name is the plugin's own, and its absence is
 * also the test the detail column uses for a codec this build does not have. */
QString OBSBasicSettings::EncoderDefCompactLine(const EncoderDef &def) const
{
	QStringList parts;
	const EncoderDefReasons reasons = EncoderDefReasonsFor(def);
	/* The one composer the cards use: the label, then the parts the label does not already say.
	 * The number is the rate control's own - a constant-QP def is named by its QP, not by a bitrate
	 * it ignores - and a data rate prints in the streaming tab's unit, "9 Mb/s".
	 *
	 * A definition the recorder names drops the picture from the row: its claim falls back to the **canvas**,
	 * which is not what the recording carries (the report of 2026-12-05 - the row read "2160p60 (the session's)"
	 * for a def that records 1920x1080, in the same column as a sentence that said "made at the session's canvas
	 * and rate (3840x2160, 60 fps)"). The detail column under the list states the resolved encode with the
	 * source of each half, so the row keeps the codec, the rate control and the counts and loses the half that
	 * cannot be true for its consumer (§9.14: one surface per value). */
	parts << defDisplayName(def, reasons.recorder_slots == 0);
	if (def.kind == "audio" && def.channels != 0)
		parts << QStringLiteral("%1 ch").arg(int(def.channels));
	/* Which mix a track taps is identity for audio, not display (the pool shares an encode on it, §9.16,
	 * and the wire attaches the encoder at that index, §9.13) - and it is the one number an audio row cannot
	 * derive from its codec, which is what four AAC rows need to be told apart by. The live track and its VOD
	 * copy of the same mix are two rows, and a row that does not say which half it is invites someone to
	 * delete the wrong one. */
	if (def.kind == "audio" && def.trackId >= 1)
		parts << (def.vod ? QTStr("Basic.Settings.Output.EncoderDefs.AudioMixVod").arg(def.trackId)
				  : QTStr("Basic.Settings.Output.EncoderDefs.AudioMix").arg(def.trackId));
	parts << EncoderDefUseTail(reasons);
	return parts.join(QStringLiteral(" · "));
}
/* The four controls that decide a rendition's picture - the encoder, the size, the rate and the filter - in
 * one home, declared in OBSBasicSettings.hpp above them all.
 *
 * Two surfaces ask a definition exactly these questions: the pane below (RebuildEncoderDefDetail) and one
 * track row of a destination card (BuildDestinationTrackSettings in OBSBasicSettings_Destinations.cpp). Both
 * edit the same object - the def in encoders.json - so both are built from these functions: the same four
 * widgets, filled from the same lists, labelled with the same words, guarded by the same tooltips, described
 * by the same sentence, staged with the same keys. A change to the options the pane offers **is** a change to
 * the options the card offers, and a new shape field reaches both surfaces with it. That is the whole point of
 * this block: the report of 2026-11-25 was *"Having a complete different formatting for the exact same options
 * is confusing"*, and the card had a size and a rate as spin boxes while the pane had them as the advanced
 * output's Rescale Output dropdowns - one number, two spellings, on one page.
 *
 * What stays per call site is what genuinely differs: *which* fields the surface shows (the pane adds the
 * ladder-override row, a card adds its track's identity), the column widths (AGENTS 9.18), and the
 * sentences a surface owns (the pane's "N cards name this definition" and the recorder's line, the card's
 * offer line). *When* an edit lands no longer differs: both write the staged pool from the field's own
 * signal, and the dialog's Apply is the one commit (AGENTS 9.12 - the pane's second Apply button went on
 * 2026-12-09 for being a second name for one hop).
 */

QString EncoderShapeCodecWord(const std::string &type)
{
	QString word = QString::fromUtf8(obs_encoder_get_display_name(type.c_str()));
	if (word.isEmpty())
		return QString::fromStdString(type);
	/* The vendor's prefix and the plugin's "(new)" marker are the two parts of a display name that carry
	 * no information in a name the page derived: the surface that shows the name already says which
	 * encoder family this is, and "(new)" distinguishes two plugins in a list, not two definitions. */
	const QString vendor = QStringLiteral("NVIDIA ");
	if (word.startsWith(vendor))
		word = word.mid(vendor.length());
	const QString newMark = QStringLiteral(" (new)");
	if (word.endsWith(newMark))
		word = word.left(word.length() - newMark.length());
	return word.trimmed();
}

/* The codec list: every encoder of the kind installed in this build, by the display name the streaming tab
 * shows (ResetEncoderCombos), with the codec id as the entry's data - what encoders.json stores and what
 * obs_video_encoder_create takes - and on the entry's tooltip, so a name never hides which codec is being
 * asked for. The order is the streaming tab's: by the name the user reads.
 *
 * Three marks, each saying why an entry sits in a list a person should not choose from, because the list has
 * to be able to say what the definition says (AGENTS 9.14: a refusal is spoken, and a combo that silently
 * selected entry 0 would stage a codec the definition never named):
 *   the plugin is missing - a provider JSON naming "aac", an encoder pack switched off;
 *   the encoder is deprecated, which the streaming tab filters out (ENCODER_HIDE_FLAGS) while a definition
 *   that already names one keeps it, marked;
 *   the endpoint's service does not name the codec - only where the caller has a service's list, which a
 *   definition in the pool has not: the pane edits a def, a card's row edits a def **for a connection**.
 *   Nothing is hidden: a codec the endpoint does not list stays pickable (D3b). */
void EncoderShapeCodecEntries(QComboBox *combo, bool video, const QString &stored, const QStringList &serviceCodecs)
{
	const obs_encoder_type wanted = video ? OBS_ENCODER_VIDEO : OBS_ENCODER_AUDIO;
	QStringList ids;
	size_t idx = 0;
	const char *typeId = nullptr;
	while (obs_enum_encoder_types(idx++, &typeId)) {
		if (obs_get_encoder_type(typeId) != wanted)
			continue;
		const QString id = QString::fromUtf8(typeId);
		if (video && (obs_get_encoder_caps(typeId) & ENCODER_HIDE_FLAGS) != 0)
			continue;
		if (!ids.contains(id))
			ids << id;
	}
	/* The codec the definition carries is an entry even when this build has no plugin for it. */
	if (!stored.isEmpty() && !ids.contains(stored))
		ids << stored;
	std::sort(ids.begin(), ids.end(), [](const QString &a, const QString &b) {
		const QString da = QString::fromUtf8(obs_encoder_get_display_name(a.toUtf8().constData()));
		const QString db = QString::fromUtf8(obs_encoder_get_display_name(b.toUtf8().constData()));
		if (da.isEmpty() != db.isEmpty())
			return da.isEmpty();
		return da == db ? a < b : da < db;
	});
	for (int i = 0; i < ids.size(); i++) {
		const QString &id = ids.at(i);
		const uint32_t caps = obs_get_encoder_caps(id.toUtf8().constData());
		const QString display = QString::fromUtf8(obs_encoder_get_display_name(id.toUtf8().constData()));
		QString text;
		if (display.isEmpty()) {
			text = id + QTStr("Basic.Settings.Output.EncoderDefs.Shape.CodecMissing");
		} else if (caps & ENCODER_HIDE_FLAGS) {
			text = display + ((caps & OBS_ENCODER_CAP_DEPRECATED)
						  ? QTStr("Basic.Settings.Output.EncoderDefs.Shape.CodecDeprecated")
						  : QString());
		} else {
			text = display;
		}
		if (!serviceCodecs.isEmpty() && !serviceCodecs.contains(id))
			text += QTStr("Basic.Settings.Stream.Destinations.Encoder.Codec.NotInService");
		combo->addItem(text, id);
		combo->setItemData(i, id, Qt::ToolTipRole);
	}
	combo->setToolTip(QTStr("Basic.Settings.Output.EncoderDefs.Shape.CodecToolTip"));
	combo->model()->sort(0);
	const int at = combo->findData(stored);
	if (at >= 0) {
		/* The initial selection is not an edit: the blocker keeps a page's opening from staging a
		 * change nobody made - the pane's "not applied yet" line, a card's fan-out offer. */
		const QSignalBlocker blocker(combo);
		combo->setCurrentIndex(at);
	}
}

/* The downscale filter: the same seven the Video tab lists (LoadDownscaleFilters), in its order, with the data
 * in the spelling the model stores - gpu_scale_type is OBS_SCALE_* for a definition, for the scale_types table
 * that resolves it, and in a provider's ladder row.
 *
 * The head entry names nothing: an empty gpu_scale_type is what the loader gives a definition that carries no
 * gpu_scale_type key (EncoderShapeRequest::fromDef, then ApplyEncoderShapeSize's fallback), so the choice is
 * said as an entry rather than left as a silent blank.
 */

/* The filter a definition shows when it names none. ApplyEncoderShapeSize sets a scaler only when the
 * definition names one, so what runs in its place is libobs' own default - which is Bicubic: obs-encoder.c
 * forces "encoder->gpu_scale_type = OBS_SCALE_BICUBIC" when a scaled size differs from the source and nothing
 * was chosen. The combo therefore shows the filter that will really run. It used to show the profile's retired
 * RescaleFilter, the hidden combo's value, which is a number nobody could see or set (AGENTS 9.14); a
 * ladder-override definition still names none so the provider's row keeps its own scale type, which is a
 * different rendition identity and a different encoder count (§9.16). The entry states the definition's own state; the
 * effective scaler is printed where it is earned - by encoderDefShapeNote, from the request the encoder is
 * actually handed. */
static QString ScaleFallbackName()
{
	return QStringLiteral("OBS_SCALE_BICUBIC");
}

void EncoderShapeScaleEntries(QComboBox *combo, const QString &stored)
{
	combo->setToolTip(QTStr("Basic.Settings.Output.EncoderDefs.Shape.ScaleToolTip"));
	static const struct {
		const char *type;
		const char *key;
	} filters[] = {
		{"OBS_SCALE_BILINEAR", "Basic.Settings.Video.DownscaleFilter.Bilinear"},
		{"OBS_SCALE_AREA", "Basic.Settings.Video.DownscaleFilter.Area"},
		{"OBS_SCALE_BICUBIC", "Basic.Settings.Video.DownscaleFilter.Bicubic"},
		{"OBS_SCALE_LANCZOS", "Basic.Settings.Video.DownscaleFilter.Lanczos"},
		{"OBS_SCALE_BLERP", "Basic.Settings.Video.DownscaleFilter.Blerp"},
		{"OBS_SCALE_BILINEAR_LOWRES", "Basic.Settings.Video.DownscaleFilter.BilinearLowQuality"},
		{"OBS_SCALE_INTEGER_AREA", "Basic.Settings.Video.DownscaleFilter.IntegerArea"},
	};
	/* The head entry is the **state**, not a filter: an empty gpu_scale_type is what the loader gives a
	 * definition that carries no gpu_scale_type key, and this is the only way back to it from the page. Every
	 * other entry writes a name, and the display rule below means the box can be sitting on a filter the
	 * definition never named - so without this entry, "names nothing" could be read but never chosen (and a
	 * ladder definition that silently gains a scaler changes its rendition identity and the encoder count:
	 * AGENTS 9.16). The locale string is the one the loader's state already had. */
	combo->addItem(QTStr("Basic.Settings.Output.EncoderDefs.Shape.ScaleUnset"), QString());
	for (const auto &filter : filters)
		combo->addItem(QTStr(filter.key), QString::fromLatin1(filter.type));
	const QSignalBlocker blocker(combo);
	/* A definition that names none displays the filter it falls back to and keeps naming none: the blocker is
	 * what makes that a display rule and not a write. Persisting the resolved value would turn inherit into
	 * override, which for a ladder-override definition changes the rendition identity and the encoder count. The
	 * way back to "names none" is the definition's codec, whose pick already clears the stored shape. */
	const int at = combo->findData(stored.isEmpty() ? ScaleFallbackName() : stored);
	combo->setCurrentIndex(at >= 0 ? at : 0);
}

bool EncoderShapeNeedsNoDownscale(int canvasW, int canvasH, const EncoderShapeRequest &shape)
{
	/* No size named is the request "keep the canvas", and filtering the canvas onto the canvas is not a
	 * downscale: the filter has nothing to act on, exactly as when the two numbers agree. */
	if (!shape.namesSize())
		return true;
	if (canvasW <= 0 || canvasH <= 0)
		return false; /* no canvas to compare against proves nothing */
	return shape.width == static_cast<uint32_t>(canvasW) && shape.height == static_cast<uint32_t>(canvasH);
}

bool ShapeSizeTextsMatchNoDownscale(const QString &baseText, const QString &outText)
{
	const auto parse = [](const QString &text) {
		const auto parts = text.toLower().split(QStringLiteral("x"));
		if (parts.size() != 2)
			return qMakePair(0u, 0u);
		bool okW = false;
		bool okH = false;
		const uint32_t w = parts.at(0).trimmed().toUInt(&okW);
		const uint32_t h = parts.at(1).trimmed().toUInt(&okH);
		if (!okW || !okH)
			return qMakePair(0u, 0u);
		return qMakePair(w, h);
	};

	const auto base = parse(baseText);
	const auto out = parse(outText);
	if (base.first == 0 || base.second == 0 || out.first == 0 || out.second == 0)
		return false;
	return base.first == out.first && base.second == out.second;
}

void EncoderShapeApplyScaleAvailability(QComboBox *scale, int canvasW, int canvasH, const EncoderShapeRequest &shape,
					const QString &stored)
{
	if (!scale)
		return;

	/* The box's own current answer is what the unavailable item has to hide, so that a later
	 * EncoderShapeRead returns exactly what it returned before the state was applied - never the fallback
	 * the display uses for a definition that names no scaler. */
	const QString keep = scale->currentData().toString().isEmpty() ? stored : scale->currentData().toString();

	if (!EncoderShapeNeedsNoDownscale(canvasW, canvasH, shape)) {
		/* Rebuild only on the way back. The list is the shared builder's, and re-running it while the
		 * box is already the normal list would move the selection under a finger that is opening it. */
		if (scale->isEnabled() && scale->count() > 1)
			return;
		const QSignalBlocker blocker(scale);
		scale->setEnabled(true);
		scale->clear();
		EncoderShapeScaleEntries(scale, keep);
		return;
	}

	if (scale->count() == 1 && !scale->isEnabled() && scale->currentData().toString() == keep)
		return; /* the state it is already in: construction and restatement must be idempotent */

	const QSignalBlocker blocker(scale);
	scale->clear();
	scale->addItem(QTStr("Basic.Settings.Video.DownscaleFilter.Unavailable"), keep);
	scale->setEnabled(false);
}

/* The size list, in the shape the advanced output's Rescale Output combo has: the session's canvas first, then
 * the canvas divided by the factors `ResetDownscales` builds that list from (AppendShapeResolutionEntries, the
 * same even/4 masks, so an entry is a size libobs accepts). A dropdown answers the question a spin box leaves
 * open - what can this rendition run? - by listing it.
 *
 * The box is editable, as `advOutRescale` is, with that combo's own validator: a fetched ladder names
 * 2048x1152, which no factor of a 4K canvas produces, so typed text has to be a size and not prose. A size the
 * definition already carries and no entry lists arrives as a **marked** entry, so the list can say what the
 * definition says instead of silently moving off it. */
void EncoderShapeResolutionEntries(QComboBox *combo, int canvasW, int canvasH, const EncoderShapeRequest &stored)
{
	combo->setEditable(true);
	combo->setInsertPolicy(QComboBox::NoInsert);
	combo->lineEdit()->setValidator(
		new QRegularExpressionValidator(QRegularExpression(QStringLiteral("\\d{1,5}x\\d{1,5}")), combo));
	/* The entry names the state, not the number: this box is six chars wide, and a label that carried the canvas
	 * read as "Same as the sessio…". The size the encoder is actually handed is spoken by the note line under the
	 * row, which is the sentence this file's rules already point a shaped value at. Data "0x0" is what the
	 * consumer reads as "the definition names no size".
	 *
	 * The .arg() is kept although en-US no longer holds a %1: no locale carries this key yet (measured 2026-12-02:
	 * zero files match), so a future translation is free to place the value in its own word order, and a
	 * translator who does would otherwise see a literal "%1". Insurance, not a live need - and it now runs
	 * through fillPlaceMarkers(), which fills a marker only where the text carries one, because a plain .arg()
	 * answered itself with "QString::arg: Argument missing" once per combo built (AGENTS 9.14's one-sentence
	 * rule is what moved the number out of this entry, not a forgetting). */
	const QString sessionRes = canvasW > 0 ? SizeEntryText(canvasW, canvasH) : QStringLiteral("?");
	combo->addItem(fillPlaceMarkers(QTStr("Basic.Settings.Output.EncoderDefs.Shape.SessionRes"), sessionRes),
		       QStringLiteral("0x0"));
	if (canvasW > 0)
		AppendShapeResolutionEntries(combo, static_cast<uint32_t>(canvasW), static_cast<uint32_t>(canvasH));
	const QString storedSize = SizeEntryText(stored.width, stored.height);
	if (stored.width > 0 && stored.height > 0 && combo->findData(storedSize) < 0)
		combo->addItem(storedSize + QTStr("Basic.Settings.Output.EncoderDefs.Shape.SizeOwn"), storedSize);
	const QSignalBlocker blocker(combo);
	const int at = (stored.width > 0 && stored.height > 0) ? combo->findData(storedSize) : 0;
	if (at >= 0)
		combo->setCurrentIndex(at);
	else
		combo->setCurrentText(storedSize);
}

/* The rate list: the session's rate first, then the session's rate divided by an integer - the only way a
 * slower rate is delivered (`obs_encoder_set_frame_rate_divisor`, EncoderShapeFrameRateDivisor), so the pane's
 * list, a card's list and the app's arithmetic are the same list.
 *
 * The pair, not a decimal: the model stores the GoLive row's numerator/denominator, 60000/1001 is 59.94, and a
 * single "fps" box would round that to 60 and hand the encoder a rate the provider's row does not name.
 *
 * The box is not editable: a typed 24 in a 59.94 session is a number the app cannot honour, so the
 * definition's own pair arrives as a marked entry instead, and the sentence under the row says what OBS will
 * run. The stored pair is matched **as a rate**, not as two numbers: a provider's 30000/1001 is the entry named
 * "29.97", and 30/4 is the entry named "7.5". */
void EncoderShapeFrameRateEntries(QComboBox *combo, int sessionFpsNum, int sessionFpsDen,
				  const EncoderShapeRequest &stored)
{
	combo->setToolTip(QTStr("Basic.Settings.Output.EncoderDefs.Shape.FrameRate"));
	/* Same rule as the size list: the entry names the state and the note line under the row says the rate, which
	 * is the only place long enough to carry 59.94 honestly. The value is kept for the same reason the size list
	 * keeps its own (see above), filled through fillPlaceMarkers() so an entry with no marker stays silent. */
	const QString sessionFps = sessionFpsNum > 0 ? FpsEntryText(sessionFpsNum, sessionFpsDen) : QStringLiteral("?");
	combo->addItem(fillPlaceMarkers(QTStr("Basic.Settings.Output.EncoderDefs.Shape.SessionFps"), sessionFps), 0);
	if (sessionFpsNum > 0)
		AppendShapeFrameRateEntries(combo, double(sessionFpsNum) / double(sessionFpsDen));
	if (stored.fpsNum > 0 && stored.fpsDen > 0) {
		int at = -1;
		for (int i = 0; i < combo->count(); i++) {
			/* The entry's rate is the session's divided by its divisor, and the pair the row
			 * writes is (session num, session den * divisor) - the exact form of that rate. */
			const int d = combo->itemData(i).toInt();
			if (d >= 1 && qAbs(double(sessionFpsNum) / (double(sessionFpsDen) * d) -
					   double(stored.fpsNum) / double(stored.fpsDen)) < 0.0005) {
				at = i;
				break;
			}
		}
		if (at < 0) {
			/* A rate this session's rate divided by an integer cannot produce. The entry is marked
			 * as the definition's own, the sentence under the row says what OBS will run, and the
			 * consumer leaves the pair where it is: the combo opens on what the definition says,
			 * which is the rule the codec list already follows. */
			combo->addItem(FpsEntryText(stored.fpsNum, stored.fpsDen) +
					       QTStr("Basic.Settings.Output.EncoderDefs.Shape.FpsOwn"),
				       -1);
			at = static_cast<int>(combo->count()) - 1;
		}
		const QSignalBlocker blocker(combo);
		combo->setCurrentIndex(at);
	}
}

/* The three boxes' widths. A QComboBox left at its size hint takes the whole row, and a box that clips its own
 * current entry hides the choice the user made, so the widths are set from the text each box carries (AGENTS
 * 9.18: the sum of the items' minimums is what overflows a box layout). The filter's entry text is the longest
 * by far - "Bicubic (Sharpened scaling, 16 samples)" is 38 characters, "Bicubic with interpolation (5 texture
 * reads)" 44 - so it gets the room the Video tab's own box has, the size box, whose text is nine characters,
 * takes the slack, and the rate box is six. Those are the pane's numbers, measured on its column; a card's
 * column is narrower, so the widths are the consumer's to pass - the **lists** are not. */
void EncoderShapeBoxWidths(QComboBox *scale, QComboBox *res, QComboBox *fps, int scaleWidth, int resWidth, int fpsWidth)
{
	scale->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	scale->setMinimumContentsLength(scaleWidth);
	res->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	res->setMinimumContentsLength(resWidth);
	fps->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	fps->setMinimumContentsLength(fpsWidth);
}

/* The row as it stands, as the request the plugin's own application sees.
 *
 * An **editable** box's value is what it shows: the entry's data is only the shortcut for a **selected**
 * entry. Typing does not move `currentIndex` - Qt parks the new editor text wherever the index already sits,
 * and `setCurrentText` inserts its dataless item there rather than moving to -1 (measured 2026-12-17 on
 * `t69`: editor text '1920x1080' with the choices readout still at '7 of 12') - so the index cannot tell a
 * typed box from a picked one. The test is the editor text against the selected entry's display text: read
 * the text when they differ and the data when they agree, and the sentence under the row and the staged key
 * describe the number in the box, not the entry behind it.
 *
 * The scaler, format, colour space and range are the definition's own - a provider's row carries them and the
 * colour fields are edited in the plugin's form below - so they ride along, and the row's sentence then
 * describes the whole request the encoder will be handed, not a part of it. */
EncoderShapeRequest EncoderShapeRead(const QComboBox *scale, const QComboBox *res, const QComboBox *fps,
				     int sessionFpsNum, int sessionFpsDen, const EncoderShapeRequest &stored)
{
	EncoderShapeRequest s;
	/* While the editor still shows the selected entry, the entry's own value answers, never its display
	 * text. A size the canvas list does not hold arrives as a **marked** entry - "640x360 (the definition's
	 * own size)" - and that entry's text IS the whole sentence, which QString::toUInt() refuses outright:
	 * it answers 0 on trailing garbage rather than parsing the leading digits. The row then read as "names
	 * no size", the sentence under it stated the canvas, and the write-back erased the definition's
	 * width/height - measured 2026-12-14 on a provider's 360p30 rendition over a 4K canvas, where those two keys
	 * are the ladder's match guard (EncoderPool.hpp). Item data carries that size. A **typed** size
	 * outranks it, marked entry or not: after an earlier pick the stale index still names the old entry, so
	 * only the editor text against the entry's text separates the two - a typed 1920x1080 over a picked
	 * 640x360 went on staging 640x360 while the row's sentence and tooltip kept describing the entry the
	 * box no longer showed (t69, 2026-12-17; AGENTS 9.14: a number in the box that nothing reads is a
	 * number the user learns to disbelieve). */
	QString sizeText;
	if (res) {
		sizeText = res->currentData().toString();
		if (res->isEditable()) {
			const QString selected = res->currentIndex() >= 0 ? res->itemText(res->currentIndex())
									  : QString();
			if (res->currentText() != selected)
				sizeText = res->currentText();
		}
	}
	const QStringList parts = sizeText.split(QLatin1Char('x'));
	bool namedSize = false;
	if (parts.size() == 2) {
		bool okW = false;
		bool okH = false;
		const uint32_t w = parts.at(0).toUInt(&okW);
		const uint32_t h = parts.at(1).toUInt(&okH);
		if (okW && okH) {
			s.width = w;
			s.height = h;
			namedSize = true;
		}
	}
	/* A text that is not a size is not an edit. The head entry answers "0x0" and means "the session's size",
	 * so the no-size state is still reachable by picking it; what must not happen is a value that merely
	 * failed to parse (a half-typed "1280x") staging a 0, which the writer reads as that same request and
	 * erases the key behind it. */
	if (!namedSize) {
		s.width = stored.width;
		s.height = stored.height;
	}
	/* The rate: the entry's data is the divisor, and the pair the model stores is the session's rate
	 * divided by it - the same arithmetic EncoderShapeFrameRateDivisor applies, so the number in
	 * encoders.json is the number the encoder runs at (AGENTS 9.14). A data of -1 is the definition's own
	 * pair, which no divisor of this session produces; 0 is the head entry, which names no rate at all. */
	const int divisor = fps ? fps->currentData().toInt() : 0;
	if (divisor > 0 && sessionFpsNum > 0) {
		s.fpsNum = sessionFpsNum;
		s.fpsDen = sessionFpsDen * divisor;
	} else if (divisor < 0) {
		s.fpsNum = stored.fpsNum;
		s.fpsDen = stored.fpsDen > 0 ? stored.fpsDen : 1;
	}
	s.scaleType = scale ? scale->currentData().toString().toStdString() : stored.scaleType;
	s.format = stored.format;
	s.colorspace = stored.colorspace;
	s.range = stored.range;
	return s;
}

/* Each box carries its own limit: the field the user is looking at says what it cannot do. The initial state is
 * measured too - a fetched 2560x1440 definition over a 1080p canvas arrives over the limit, before anyone
 * touches anything (AGENTS 9.14: a request that cannot be honoured is spoken, never a silent clamp). */
void EncoderShapeLimitTooltips(QComboBox *res, QComboBox *fps, const EncoderShapeRequest &shape, int canvasW,
			       int canvasH, int sessionFpsNum, int sessionFpsDen)
{
	if (res) {
		const bool over = canvasW > 0 && ((shape.width > 0 && int(shape.width) > canvasW) ||
						  (shape.height > 0 && int(shape.height) > canvasH));
		res->setToolTip(QTStr(over ? "Basic.Settings.Output.EncoderDefs.Shape.ResolutionOver"
					   : "Basic.Settings.Output.EncoderDefs.Shape.Resolution"));
	}
	if (fps) {
		const double wanted = shape.namesFps() ? double(shape.fpsNum) / double(shape.fpsDen) : 0.0;
		const double session = sessionFpsDen > 0 ? double(sessionFpsNum) / double(sessionFpsDen) : 0.0;
		fps->setToolTip(QTStr(wanted > 0.0 && session > 0.0 && wanted > session + 0.001
					      ? "Basic.Settings.Output.EncoderDefs.Shape.FrameRateOver"
					      : "Basic.Settings.Output.EncoderDefs.Shape.FrameRate"));
	}
}

/* The resolved picture in the four words a sentence needs: the size, the rate, and who decided each. There are
 * two answerers now - the definition named the number, or the session did - and the sentence says which,
 * because a number the user cannot trace to a field is decorative (AGENTS 9.14). The retired [AdvOut] rescale
 * family used to be a third, and named a value no page showed. The canvas arguments are the last resort of a
 * session with no video mode to ask. */
namespace {

struct ShapeWords {
	QString size;
	QString fps;
	QString sizeSource;
	QString rateSource;
};

ShapeWords encoderShapeWords(const EncoderShapeResolved &resolved, int canvasW, int canvasH, int sessionFpsNum,
			     int sessionFpsDen)
{
	ShapeWords w;

	if (resolved.cx && resolved.cy)
		w.size = SizeEntryText(static_cast<long long>(resolved.cx), static_cast<long long>(resolved.cy));
	else if (canvasW > 0 && canvasH > 0)
		w.size = SizeEntryText(canvasW, canvasH);
	else
		w.size = QStringLiteral("?");

	if (resolved.fpsNum && resolved.fpsDen)
		w.fps = FpsEntryText(static_cast<int>(resolved.fpsNum), static_cast<int>(resolved.fpsDen));
	else if (sessionFpsNum > 0 && sessionFpsDen > 0)
		w.fps = FpsEntryText(sessionFpsNum, sessionFpsDen);
	else
		w.fps = QStringLiteral("?");

	switch (resolved.sizeSource) {
	case EncoderShapeSource::Def:
		w.sizeSource = QTStr("Basic.Settings.Output.EncoderDefs.Shape.Source.Def");
		break;
	default:
		w.sizeSource = QTStr("Basic.Settings.Output.EncoderDefs.Shape.Source.Canvas");
		break;
	}

	switch (resolved.rateSource) {
	case EncoderShapeSource::Def:
		w.rateSource = QTStr("Basic.Settings.Output.EncoderDefs.Shape.Source.Def");
		break;

	default:
		w.rateSource = QTStr("Basic.Settings.Output.EncoderDefs.Shape.Source.SessionRate");
		break;
	}

	return w;
}

} // namespace

/* The row's own sentence, rewritten from the row's state. A pair of fields with no sentence under them leaves
 * the user to guess which numbers the encoder sees, and a request the app cannot honour has to be said
 * (AGENTS 9.14) - so these are the words the log uses for the same facts: ApplyEncoderShapeSize logs "names
 * WxH, above the canvas CxDy - OBS encodes from the canvas and keeps the size as named", and the page says it
 * the same way. Two consumers, one sentence: the pane's column and a card's track row answer "what will this
 * encode at" in identical words.
 *
 * The last three lines are the caller's: `cardCount` and `recorderUsed` are the definitions pane's facts (a
 * track row passes 0/false and adds its own sentences - the offer tier, the counts - to the list this returns). */
QStringList EncoderShapeNoteLines(const EncoderShapeRequest &shape, const QString &storedCodec,
				  const QString &wantedCodec, bool videoDef, bool settingsPresent, int canvasW,
				  int canvasH, int sessionFpsNum, int sessionFpsDen, int cardCount, bool recorderUsed,
				  const EncoderShapeResolved &consumerShape, EncoderShapeFamily family)
{
	const QString sessionSize = canvasW > 0 ? SizeEntryText(canvasW, canvasH) : QStringLiteral("?");
	const QString sessionFps = sessionFpsNum > 0 ? FpsEntryText(sessionFpsNum, sessionFpsDen) : QStringLiteral("?");
	const bool namesSize = shape.namesSize();
	const bool namesFps = shape.namesFps();
	const QString sizeText = namesSize ? SizeEntryText(shape.width, shape.height) : QString();
	const QString fpsText = namesFps ? FpsEntryText(shape.fpsNum, shape.fpsDen) : QString();

	QStringList lines;
	if (!videoDef) {
		lines << QTStr("Basic.Settings.Output.EncoderDefs.Shape.AudioSession");
	} else if (!namesSize && !namesFps) {
		/* The definition asks for nothing, so the consumer's own fallbacks decide - and the sentence says
		 * which of them answered. Stating the canvas here is the report of 2026-12-05: the definitions pane
		 * on the Recording tab read "the encoder is made at the session's canvas and rate (3840x2160, 60
		 * fps)" for a recording the profile rescales to 1920x1080, beside the card's own row that printed
		 * the true numbers. A page that contradicts itself teaches the user to disbelieve both. */
		const ShapeWords w = encoderShapeWords(consumerShape, canvasW, canvasH, sessionFpsNum, sessionFpsDen);
		lines << QTStr("Basic.Settings.Output.EncoderDefs.Shape.SessionResolved")
				 .arg(QTStr(family == EncoderShapeFamily::Recording
						    ? "Basic.Settings.Output.EncoderDefs.Shape.Family.Recording"
						    : "Basic.Settings.Output.EncoderDefs.Shape.Family.Stream"),
				      w.size, w.fps, w.sizeSource, w.rateSource);
	} else {
		lines << QTStr("Basic.Settings.Output.EncoderDefs.Shape.Asked")
				 .arg(namesSize ? sizeText : sessionSize)
				 .arg(namesFps ? fpsText : sessionFps)
				 .arg(sessionSize)
				 .arg(sessionFps);
		if (namesSize && canvasW > 0 && (int(shape.width) > canvasW || int(shape.height) > canvasH))
			lines << QTStr("Basic.Settings.Output.EncoderDefs.Shape.AboveCanvas")
					 .arg(sizeText)
					 .arg(sessionSize);
		/* The filter scales nothing only when nothing resizes: with the profile's rescale in force the same
		 * filter is doing the work, and saying otherwise would send the user to a field that is in use. */
		if (!shape.scaleType.empty() && !namesSize && !consumerShape.scaled())
			lines << QTStr("Basic.Settings.Output.EncoderDefs.Shape.ScaleUnused");
		const double wanted = namesFps ? double(shape.fpsNum) / double(shape.fpsDen) : 0.0;
		const double session = sessionFpsDen > 0 ? double(sessionFpsNum) / double(sessionFpsDen) : 0.0;
		if (wanted > 0.0 && session > 0.0 && wanted > session + 0.001)
			lines << QTStr("Basic.Settings.Output.EncoderDefs.Shape.AboveFps").arg(fpsText).arg(sessionFps);
	}

	if (!wantedCodec.isEmpty() && wantedCodec != storedCodec)
		lines << QTStr(settingsPresent ? "Basic.Settings.Output.EncoderDefs.Shape.CodecChange"
					       : "Basic.Settings.Output.EncoderDefs.Shape.CodecChangeBare")
				 .arg(storedCodec)
				 .arg(wantedCodec);
	if (cardCount > 1)
		lines << QTStr("Basic.Settings.Output.EncoderDefs.Shape.Shared").arg(cardCount);
	/* The stale half of the old recorder sentence ("the recorder encodes at the canvas: it does not read a
	 * definition's size") is gone: the recorder reads the definition first and the profile's recording trio
	 * second, which is what the shape branch above states with the family word. What is worth saying here is
	 * only that a def the user is looking at is also load-bearing for the recording. */
	if (recorderUsed && (namesSize || namesFps))
		lines << QTStr("Basic.Settings.Output.EncoderDefs.Shape.RecorderNames");
	return lines;
}

/* The def's keys for the row, written the one way. The codec id, the size and the frame rate are **siblings**
 * of "settings" in encoders.json - the GoLive ladder row's own shape, and the keys EncoderPool's parser reads
 * into def->type / width / height / framerateNum / framerateDen, while gpu_scale_type is the encoder's own key
 * for the downscale filter. Each of the head entries - 0x0, divisor 0, an empty filter, a rate of 0 - writes no
 * key, which is what keeps "the session's" meaning the loader gives a def with no shape.
 *
 * The return says whether the codec changed, and that is the caller's cue for "settings": they are the previous
 * codec's field set, and the pool forwards them verbatim to whatever is created from the def, so keeping them
 * would hand x264's keys to NVENC. The pane erases them on Apply; a card's row erases them on the pick. */
bool EncoderShapeWriteKeys(nlohmann::ordered_json &raw, const EncoderShapeRequest &shape, const QString &wantedCodec,
			   const std::string &storedType)
{
	const bool codecChanged = !wantedCodec.isEmpty() && wantedCodec.toStdString() != storedType;
	if (codecChanged)
		raw["type"] = wantedCodec.toStdString();
	if (shape.width > 0)
		raw["width"] = int(shape.width);
	else
		raw.erase("width");
	if (shape.height > 0)
		raw["height"] = int(shape.height);
	else
		raw.erase("height");
	if (shape.fpsNum > 0)
		raw["framerate"] = nlohmann::ordered_json{{"numerator", shape.fpsNum},
							  {"denominator", shape.fpsDen > 0 ? shape.fpsDen : 1}};
	else
		raw.erase("framerate");
	if (!shape.scaleType.empty())
		raw["gpu_scale_type"] = shape.scaleType;
	else
		raw.erase("gpu_scale_type");
	return codecChanged;
}

/* The override family, written the one way - see the header for what separates it from the normal family above.
 *
 * The filter box is seeded from the definition's own filter when the override names none (fromLiveDef), so the row
 * shows what the encode actually scales with, and the first edit materialises that value into a key of its own. That
 * is intended, for two reasons: the value written is the value that was already in force, so no bitstream changes
 * under anyone; and a definition that **states** its scaler is what keeps two cards' identical renditions on one rendition
 * (AGENTS 9.16, measured 2026-11-29 - a shared def that inherited its filter from a provider row encoded twice).
 * The one consequence to know: once armed, the override's filter outranks a later change of the row's own filter,
 * and the box above says so in black and white. */
void EncoderShapeWriteLiveKeys(nlohmann::ordered_json &raw, const EncoderShapeRequest &shape, bool armed)
{
	if (!raw.is_object())
		return;
	if (!armed) {
		raw.erase("live_shape_override");
		raw.erase("live_shape_width");
		raw.erase("live_shape_height");
		raw.erase("live_shape_framerate");
		raw.erase("live_shape_gpu_scale_type");
		return;
	}
	raw["live_shape_override"] = true;
	/* The size is one control holding both halves, so it claims a picture or it claims none: 1280x0 is not a
	 * size an encoder can be handed, and liveShapeClaim() drops a half-named pair anyway. Erasing both keeps
	 * the file, the claim and the row telling one story. */
	if (shape.namesSize()) {
		raw["live_shape_width"] = int(shape.width);
		raw["live_shape_height"] = int(shape.height);
	} else {
		raw.erase("live_shape_width");
		raw.erase("live_shape_height");
	}
	if (shape.fpsNum > 0)
		raw["live_shape_framerate"] =
			nlohmann::ordered_json{{"numerator", shape.fpsNum},
					       {"denominator", shape.fpsDen > 0 ? shape.fpsDen : 1}};
	else
		raw.erase("live_shape_framerate");
	if (!shape.scaleType.empty())
		raw["live_shape_gpu_scale_type"] = shape.scaleType;
	else
		raw.erase("live_shape_gpu_scale_type");
}

/* The picture a shape row really encodes at, once the live override row beside it is folded in.
 *
 * WHY A FUNCTION AND NOT A FEW LINES AT EACH CALL SITE. The sentence under a shape row states the encode (the
 * "the encoder is made at" line of EncoderShapeNoteLines), and the encode is the plain request with each
 * claimed field of an armed override replaced - the same per-field rules the engine applies in
 * EncoderDef::liveShapeClaim (utility/EncoderPool.cpp): a size is claimed only as a pair, a rate only as a
 * pair, and a filter rides along with a size instead of claiming a picture of its own. A surface that folded
 * them its own way would tell the user about a picture no encoder is made at (AGENTS 9.14) - and there are two
 * surfaces, the encoder-definitions pane and a Go-Live card's track row, which is why this sits in the shared
 * block rather than in either of them.
 *
 * A tick that names nothing folds back to the plain request: LiveShapeArmedForDef refuses an empty claim, so
 * the state is the tick *with a value* behind it, not the tick. */
EncoderShapeRequest EncoderShapeEffectiveRequest(const EncoderShapeRequest &plain, const QComboBox *scale,
						 const QComboBox *res, const QComboBox *fps, int sessionFpsNum,
						 int sessionFpsDen, const EncoderShapeRequest &storedLive, bool tickOn)
{
	if (!tickOn)
		return plain;
	/* The shared reader, so a marked entry - "640x360 (the definition's own size)" - folds the number it
	 * names, the way every other read of these boxes does. */
	EncoderShapeRequest effective = EncoderShapeRead(scale, res, fps, sessionFpsNum, sessionFpsDen, storedLive);
	if (!effective.namesSize()) {
		effective.width = plain.width;
		effective.height = plain.height;
	}
	if (!effective.namesFps()) {
		effective.fpsNum = plain.fpsNum;
		effective.fpsDen = plain.fpsDen;
	}
	if (effective.scaleType.empty())
		effective.scaleType = plain.scaleType;
	return effective;
}
/* The live picture override: the plain rescale row a second time, behind a tick, editing the live_shape_*
 * family instead of the ladder match guard (EncoderDef::liveShapeOverride).
 *
 * WHY A BUILDER AND NOT TWO COPIES OF THE LINES. This row *is* the row above it duplicated - the same lists,
 * the same marked entries for a size or a rate no list holds, the same editable size box, the same widths,
 * policies and per-box limit tooltips - so it is built by the same shared functions, and what the user learns
 * about one row stays true of the other (AGENTS 9.14) while the two rows stay pixel-aligned in the column that
 * shows them (9.18). Two surfaces call it: a Go-Live card's track row (prefix `destTrackDetail_<id>_r<n>`) and
 * the encoder-definitions pane (prefix `encoderDef`), because the picture claim belongs to the definition - and
 * a definition has two doors. The pane gained this row in round 188 for the reason the card has it: it is the
 * only control that resizes a rendition, so it has to be reachable where the person edits the encoder (the
 * report of 2026-12-14: "under encoder definitions we need also the override checkbox").
 *
 * WHY THE TICK WRITES ITS OWN VISIBLE HALVES HERE (AGENTS 9.19): setChecked() fires no toggled signal when the
 * stored state is already off, so a row that leaned on the connection would open showing boxes it does not run.
 * applyState() is called by the build as well as by the toggle, and the boxes are built unconditionally and
 * hidden here - never built on demand behind a rule (9.2).
 *
 * `parent` owns the widgets and is the context of every connection. The caller places them, because the caller
 * knows the layout they belong to; `stageLive` is what an edit means, and it is the caller's: stage it into the
 * model, then restate whatever that surface shows. */
EncoderShapeLiveRow EncoderShapeBuildLiveRow(const QString &prefix, const EncoderShapeRequest &storedLive,
					     bool storedArmed, int canvasW, int canvasH, int sessionFpsNum,
					     int sessionFpsDen, QWidget *parent, int scaleWidth, int resWidth,
					     int fpsWidth,
					     const std::function<void(const EncoderShapeRequest &, bool)> &stageLive)
{
	EncoderShapeLiveRow row;

	/* Every widget this builder makes is made **with `parent` as its parent**, which is what the comment above
	 * promises ("`parent` owns the widgets") and what this row's own writer requires. `applyState()` runs during
	 * the build - construction is not a transition, AGENTS 9.19 - and calls `row.box->setVisible(true)` for an
	 * armed override; and showing a child of a **parentless** widget shows that widget's *window*. A parentless
	 * `row.box` therefore became a real top-level window, and stayed one until the caller placed it in a layout
	 * and reparented it: measured from outside the process on 2026-12-23, a 496x60 window of the generic Qt
	 * window class, with no caption and no title of its own, which is what the desktop paints as a black box
	 * named after the executable ("a small window that pops up for a split second ... completely black", the
	 * user's report). Parented, the very same `setVisible` only sets a flag on a child of a dialog that is still
	 * hidden, and no window is ever created. The probe's top-level witness (`pregate-ui toplevel:`) is what saw
	 * it, and t105 is what keeps it dead. */
	row.scale = new QComboBox(parent);
	row.scale->setObjectName(prefix + QStringLiteral("LiveScale"));
	EncoderShapeScaleEntries(row.scale, QString::fromStdString(storedLive.scaleType));

	row.res = new QComboBox(parent);
	row.res->setObjectName(prefix + QStringLiteral("LiveRes"));
	EncoderShapeResolutionEntries(row.res, canvasW, canvasH, storedLive);

	row.fps = new QComboBox(parent);
	row.fps->setObjectName(prefix + QStringLiteral("LiveFps"));
	EncoderShapeFrameRateEntries(row.fps, sessionFpsNum, sessionFpsDen, storedLive);

	EncoderShapeBoxWidths(row.scale, row.res, row.fps, scaleWidth, resWidth, fpsWidth);

	row.box = new QWidget(parent);
	row.box->setObjectName(prefix + QStringLiteral("LiveBox"));
	auto *live_h = new QHBoxLayout(row.box);
	live_h->setContentsMargins(0, 0, 0, 0);
	live_h->setSpacing(6);
	live_h->addWidget(row.scale, 1);
	live_h->addWidget(row.res, 1);
	live_h->addWidget(row.fps, 1);
	row.scale->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	row.res->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	row.fps->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

	row.tick = new QCheckBox(QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks.Shape.LiveOverride"), parent);
	row.tick->setObjectName(prefix + QStringLiteral("LiveTick"));
	row.tick->setToolTip(QTStr("Basic.Settings.Stream.Destinations.Encoder.Tracks.Shape.LiveOverrideInfo"));
	row.tick->setChecked(storedArmed);

	auto readLive = [row, storedLive, sessionFpsNum, sessionFpsDen]() {
		return EncoderShapeRead(row.scale, row.res, row.fps, sessionFpsNum, sessionFpsDen, storedLive);
	};

	/* One writer for the state's two visible halves, and the limit tooltips ride with it: an above-canvas
	 * claim is spoken by the box that makes it (AGENTS 9.14), and only while the row can be read. */
	auto applyState = [row, readLive, canvasW, canvasH, sessionFpsNum, sessionFpsDen, storedLive]() {
		const bool on = row.tick->isChecked();
		row.box->setVisible(on);
		/* The filter box of this row speaks the Video page's sentence when its size scales nothing: the
		 * override that restates the canvas filters no pixel, and a box offering seven filters above it
		 * promises a step the encoder never runs (AGENTS 9.14). It is written by this row's own writer,
		 * the one that already hides the boxes, so the build pass carries the state and not only the
		 * next edit - construction is not a transition (9.19) - and the two doors of one definition
		 * (this row and the definitions pane) cannot disagree, because both call the same function. */
		EncoderShapeApplyScaleAvailability(row.scale, canvasW, canvasH, readLive(),
						   QString::fromStdString(storedLive.scaleType));
		if (on)
			EncoderShapeLimitTooltips(row.res, row.fps, readLive(), canvasW, canvasH, sessionFpsNum,
						  sessionFpsDen);
	};
	applyState();

	auto push = [row, readLive, applyState, stageLive]() {
		const EncoderShapeRequest live = readLive();
		const bool armed = row.tick->isChecked();
		applyState();
		if (stageLive)
			stageLive(live, armed);
	};

	/* Connected after the initial state is written, the row's own rule: setting the tick during the build
	 * is not an edit. Typed text moves no index, so the size box carries the line edit's signal too, as the
	 * row above it does. */
	QObject::connect(row.scale, QOverload<int>::of(&QComboBox::currentIndexChanged), parent, push);
	QObject::connect(row.res, QOverload<int>::of(&QComboBox::currentIndexChanged), parent, push);
	QObject::connect(row.res, &QComboBox::editTextChanged, parent, [push](const QString &) { push(); });
	QObject::connect(row.fps, QOverload<int>::of(&QComboBox::currentIndexChanged), parent, push);
	QObject::connect(row.tick, &QCheckBox::toggled, parent, [push](bool) { push(); });

	return row;
}

/* The definition's **name** follows the codec, when the page derived that name from the codec.
 *
 * The card's track picker and the definitions pane's list show `label`, and a card names the def it creates
 * "<codec> (<destination>)" (CreateTrackEncoderDef). So a codec pick that wrote only "type" left the row
 * reading "x264 (youtube)" under an encoder that is NVENC - the report of 2026-11-25, one round after the two
 * shape rows became one block. The rule is deliberately narrow: the codec word **the page put there** is the
 * page's to update, and the label after the change is the label the creation click would have produced for
 * the new codec, numbering included. A name a person typed ("youtube main") or a provider's row name
 * ("2160p60 hevc") does not start with the old codec's word, so it is left exactly as it is. */
void EncoderShapeSyncCodecLabel(nlohmann::ordered_json &raw, const std::string &old_type, const std::string &new_type,
				const EncoderPool &pool)
{
	if (new_type.empty() || old_type == new_type || !raw.is_object())
		return;

	const std::string stored = raw.contains("label") && raw["label"].is_string() ? raw["label"].get<std::string>()
										     : std::string();
	/* No label of its own: the surfaces show the type, which the caller has just moved. */
	if (stored.empty())
		return;

	/* The words a codec can appear under inside a name: the short word the page writes today, the full
	 * display name the page wrote before it was shortened, and the codec id. A label made from any of them
	 * follows the codec, so a def named by an older build is not stranded with the old word. */
	auto codecWords = [](const std::string &type) {
		QStringList words;
		const QString shortWord = EncoderShapeCodecWord(type);
		const QString full = QString::fromUtf8(obs_encoder_get_display_name(type.c_str()));
		const QString id = QString::fromStdString(type);
		for (const QString &w : {shortWord, full, id}) {
			if (!w.isEmpty() && !words.contains(w))
				words << w;
		}
		return words;
	};

	const QString label = QString::fromStdString(stored);
	const QStringList oldWords = codecWords(old_type);

	/* The numbering the creation appends when the name is taken: "x264 (youtube) 2". */
	QString stem = label, number;
	const qsizetype sp = label.lastIndexOf(QLatin1Char(' '));
	if (sp > 0) {
		const QString last = label.mid(sp + 1);
		bool digits = !last.isEmpty();
		for (const QChar &c : last) {
			if (!c.isDigit()) {
				digits = false;
				break;
			}
		}
		if (digits) {
			stem = label.left(sp);
			number = label.mid(sp);
		}
	}

	/* Only a name built from the codec word - alone, or with the card's " (destination)" tail - follows
	 * it. Anything else is a name somebody chose. */
	bool derived = false;
	QString tail;
	for (const QString &word : oldWords) {
		if (stem == word) {
			derived = true;
			tail.clear();
			break;
		}
		if (stem.startsWith(word + QLatin1String(" (")) && stem.endsWith(QLatin1Char(')'))) {
			derived = true;
			tail = stem.mid(word.length());
			break;
		}
	}
	if (!derived)
		return;

	/* The pool keys a def by the id its raw carries, and that is the entry this write is about - its own
	 * name is not taken. */
	const std::string self = raw.contains("id") && raw["id"].is_string() ? raw["id"].get<std::string>()
									     : std::string();
	auto taken = [&pool, &self](const QString &name) {
		for (const EncoderDef &def : pool.defs()) {
			if (def.id == self)
				continue;
			if (QString::fromStdString(def.label) == name)
				return true;
		}
		return false;
	};

	const QString base = codecWords(new_type).first() + tail;
	QString candidate = base + number;
	for (int n = 2; taken(candidate); n++)
		candidate = base + QStringLiteral(" %1").arg(n);
	if (candidate.toStdString() == stored)
		return;
	raw["label"] = candidate.toStdString();
}

/* Color Format, Color Space and Color Range in **one** row, hoisted to the top of the plugin's form - which
 * puts them directly under the Rescale Output row, where the rendition's shape is decided, instead of at the
 * bottom of the codec's field list (the request of 2026-11-25: "put Color format, color space and color range
 * in the same row and then move that under rescale output", and one line later: the text has to be short
 * enough to sit beside its box, because the row's own height is what the page pays for). Three of the form's
 * rows become one, and the height that frees is the height AGENTS 9.18 spends on the fields that must stay
 * painted.
 *
 * The names are the ones libobs adds for every video encoder (`add_encoder_color_properties`), and an encoder
 * that ships its own control under the same name keeps it: the row builder takes the property that exists, so
 * x264's format list and NVENC's stay the encoder's own. The short words beside the boxes are this page's (the
 * locale's Format / Space / Range); the field's own description is the label's tooltip. The row's object name
 * is the consumer's because the probe measures it (AGENTS 8 rule 4): the pane's is `encoderDefColorRow`, a
 * track row's is built from its own prefix. */
void GroupEncoderColorProperties(OBSPropertiesView *view, const QString &objectName)
{
	if (!view)
		return;
	const QByteArray name = objectName.toUtf8();
	view->SetRowGroupNames(
		{{"color_format", QTStr("Basic.Settings.Output.EncoderDefs.Shape.ColorFormat").toStdString()},
		 {"color_space", QTStr("Basic.Settings.Output.EncoderDefs.Shape.ColorSpace").toStdString()},
		 {"color_range", QTStr("Basic.Settings.Output.EncoderDefs.Shape.ColorRange").toStdString()}},
		name.constData());
}

/* The pane has two lists and **one** selection: their handlers clear the other list, and the rebuild above
 * restores into the one that holds the id. So "which definition is this pane editing" is answered here and
 * nowhere else - three header buttons, the detail column and the rebuild each used to reach for pane.list,
 * which after the split would have quietly meant "the video row", whatever the user had just clicked. */
std::string OBSBasicSettings::SelectedEncoderDefId(EncoderPoolPane &pane) const
{
	if (QListWidget *video = pane.list) {
		if (QListWidgetItem *item = video->currentItem())
			return item->data(Qt::UserRole).toString().toStdString();
	}
	if (QListWidget *audio = pane.audioList) {
		if (QListWidgetItem *item = audio->currentItem())
			return item->data(Qt::UserRole).toString().toStdString();
	}
	return {};
}

void OBSBasicSettings::RebuildEncoderDefDetail(EncoderPoolPane &pane)
{
	/* This pane's index in the dialog's vector. A field's signal reaches its staging **through this
	 * number**, not through a reference: RebuildEncoderPoolPanes() clears and re-fills that vector, so a
	 * closure parked on a stored element reads its captures out of freed memory (crash 2026-11-26
	 * 06-55-44, and the reason every handler below copies what it calls before calling it). */
	const int paneIdx = int(&pane - encoderPoolPanes_.data());

	while (QLayoutItem *item = pane.detailLayout->takeAt(0)) {
		/* RemoveLayoutItemsForDeletion, not item->widget(): the button row of this column is added with
		 * addLayout(), so its item has no widget and the previous run's three buttons stayed on screen
		 * under the new ones (the doubled row in the 2026-11-24 screenshot). */
		RemoveLayoutItemsForDeletion(item);
		delete item;
	}

	const EncoderDef *def = nullptr;
	if (const std::string selected = SelectedEncoderDefId(pane); !selected.empty())
		def = destinationEdits.encoderPool().find(selected);

	if (!def) {
		/* No definition to edit: nothing to stage, and a stale closure would write the previous row. The
		 * two companions go with it - a restatement that outlived its column would write into deleted
		 * widgets, and a pane with no form holds no uncommitted work. */
		pane.stageEdits = nullptr;
		pane.restateForm = nullptr;
		pane.formEdited = false;
		auto *hint = new QLabel(QTStr("Basic.Settings.Output.EncoderDefs.Empty"));
		hint->setObjectName("encoderDefEmptyHint");
		hint->setWordWrap(true);
		pane.detailLayout->addWidget(hint);
		pane.detailLayout->addStretch(1);
		return;
	}

	/* The name is what identifies the def to the user; the id - a 32-char hash for a def created by "Add
	 * video encoder" - is what the JSON files carry, so it goes in the tooltip, not across the header. */
	auto *header = new QLabel(defDisplayName(*def));
	header->setToolTip(QString::fromStdString(def->id) + " - " + QString::fromStdString(def->type));
	header->setObjectName("encoderDefHeader");
	header->setWordWrap(true);
	pane.detailLayout->addWidget(header);

	QString meta = QTStr("Basic.Settings.Output.EncoderDefs.Meta")
			       .arg(QString::fromStdString(def->kind))
			       .arg(QString::fromStdString(def->origin));
	if (!def->providerRow.empty())
		meta += " - " + QString::fromStdString(def->providerRow);
	auto *metaLabel = new QLabel(meta);
	metaLabel->setObjectName("encoderDefMeta");
	metaLabel->setWordWrap(true);
	pane.detailLayout->addWidget(metaLabel);
	/* Who uses this definition, in every applicable sentence - the same words the row's tooltip carries, now
	 * on the surface the user is standing in (the row is one capped line by measurement, not taste).
	 *
	 * **One** sentence is visible, the rest sit behind a toggle. This block is a height cost, not a wording
	 * choice: on the `twitch_test_provider` ladder row its four sentences wrapped to 90 px of the 538 px
	 * column, and the property form below - the thing the column exists to show - was left with 123 px for
	 * 360 px of fields (the report of 2026-11-24, right after the overlap was fixed: "the area with the
	 * settings where you added the scrolling is too tiny"). AGENTS 9.18: the block above the scroll area
	 * *is* its height budget, so the budget is spent here, not reclaimed with layout tricks.
	 *
	 * The first line is the sentence that identifies the definition - which ladder row it mirrors, which card
	 * names it, or that nothing does - so the collapsed block answers the pane's question and the toggle is
	 * the depth. The whole text stays reachable twice over: the toggle opens every sentence in place, and the
	 * tooltip carries the full answer (with the two long route sentences) without a click. */
	/* The disclosure is created on demand. A value edit such as the override mode can move the answer
	 * from one sentence to two, and the block then has to grow in place instead of being frozen at the
	 * moment this column was built (AGENTS 9.12). One writer owns the label, tooltip and button. */
	const auto reasons = EncoderDefReasonsFor(*def);
	const QStringList lines = EncoderDefAttributionLines(reasons);
	auto *attribution = new QLabel(lines.first());
	attribution->setObjectName("encoderDefAttribution");
	attribution->setWordWrap(true);
	QStringList whole = lines;
	if (reasons.ladder_owned && reasons.slot_count == 0 && !reasons.ladder_override) {
		whole << QTStr("Basic.Settings.Output.EncoderDefs.Attr.MirrorEncodes.More");
		whole << QTStr("Basic.Settings.Output.EncoderDefs.Attr.MirrorRoute.More");
	}
	if (reasons.is_video && (reasons.ladder_owned || reasons.slot_count > 0))
		whole << QTStr("Basic.Settings.Output.EncoderDefs.Attr.SharedRendition.More");
	attribution->setToolTip(whole.join(QStringLiteral("\n")));
	attribution->setAccessibleDescription(whole.join(QStringLiteral("  ")));
	pane.detailLayout->addWidget(attribution);
	QPointer<QToolButton> initialMore;
	if (lines.size() > 1) {
		/* The disclosure, as a flat text button: a fourth icon-style action in the column would read as
		 * an action on the definition, and Apply / Make a copy / Delete are those. Swapping the label's
		 * text re-runs its word-wrap and the layout follows the new sizeHint - nothing is rebuilt, so the
		 * form keeps the values the user is typing (AGENTS 9.12: a value edit restates, it does not
		 * rebuild). Named, because a control the probe cannot address is a control the gate cannot
		 * assert (AGENTS 8 rule 4). */
		auto *more = new QToolButton;
		more->setObjectName("encoderDefAttributionMore");
		more->setCheckable(true);
		more->setAutoRaise(true);
		more->setToolButtonStyle(Qt::ToolButtonTextOnly);
		const qsizetype sentences = lines.size();
		const QString firstLine = lines.first();
		const QString allLines = lines.join(QStringLiteral("\n"));
		more->setText(QTStr("Basic.Settings.Output.EncoderDefs.Attr.More").arg(sentences));
		more->setToolTip(attribution->toolTip());
		connect(more, &QToolButton::toggled, attribution,
			[attribution, more, firstLine, allLines, sentences](bool open) {
				attribution->setText(open ? allLines : firstLine);
				more->setText(QTStr(open ? "Basic.Settings.Output.EncoderDefs.Attr.Less"
							 : "Basic.Settings.Output.EncoderDefs.Attr.More")
						      .arg(sentences));
			});
		initialMore = more;
		pane.detailLayout->addWidget(more);
	}
	/* The initial build above writes the state this pane was created for. The override row below can
	 * move the answer from one sentence to two without rebuilding the column, so the same writer has
	 * to be callable after the staging has updated the pool (AGENTS 9.12). */
	QPointer<QLabel> attributionGuard = attribution;
	QPointer<QVBoxLayout> detailLayoutGuard = pane.detailLayout;
	auto moreHolder = std::make_shared<QPointer<QToolButton>>(initialMore);
	auto restateAttribution = std::make_shared<std::function<void()>>();
	const std::string attributionDefId = def->id;
	*restateAttribution = [this, paneIdx, attributionDefId, attributionGuard, detailLayoutGuard, moreHolder]() {
		const EncoderDef *current = destinationEdits.encoderPool().find(attributionDefId);
		if (!current || !attributionGuard || !detailLayoutGuard)
			return;

		const auto live_reasons = EncoderDefReasonsFor(*current);
		const QStringList live_lines = EncoderDefAttributionLines(live_reasons);
		if (live_lines.isEmpty())
			return;

		QStringList live_whole = live_lines;
		if (live_reasons.ladder_owned && live_reasons.slot_count == 0 && !live_reasons.ladder_override) {
			live_whole << QTStr("Basic.Settings.Output.EncoderDefs.Attr.MirrorEncodes.More");
			live_whole << QTStr("Basic.Settings.Output.EncoderDefs.Attr.MirrorRoute.More");
		}
		if (live_reasons.is_video && (live_reasons.ladder_owned || live_reasons.slot_count > 0))
			live_whole << QTStr("Basic.Settings.Output.EncoderDefs.Attr.SharedRendition.More");

		attributionGuard->setToolTip(live_whole.join(QStringLiteral("\n")));
		attributionGuard->setAccessibleDescription(live_whole.join(QStringLiteral("  ")));

		QToolButton *live_more = moreHolder->data();
		const bool open = live_more && live_more->isChecked();
		attributionGuard->setText(open ? live_lines.join(QStringLiteral("\n")) : live_lines.first());

		if (live_lines.size() > 1) {
			if (!live_more) {
				live_more = new QToolButton;
				live_more->setObjectName("encoderDefAttributionMore");
				live_more->setCheckable(true);
				live_more->setAutoRaise(true);
				live_more->setToolButtonStyle(Qt::ToolButtonTextOnly);
				const int insertion = detailLayoutGuard->indexOf(attributionGuard.data());
				detailLayoutGuard->insertWidget(
					insertion < 0 ? detailLayoutGuard->count() : insertion + 1, live_more);
				*moreHolder = live_more;
				connect(live_more, &QToolButton::toggled, this, [this, paneIdx](bool) {
					if (paneIdx >= 0 && size_t(paneIdx) < encoderPoolPanes_.size() &&
					    encoderPoolPanes_[size_t(paneIdx)].restateForm)
						encoderPoolPanes_[size_t(paneIdx)].restateForm();
				});
			}
			live_more->setVisible(true);
			live_more->setText(QTStr(open ? "Basic.Settings.Output.EncoderDefs.Attr.Less"
						      : "Basic.Settings.Output.EncoderDefs.Attr.More")
						   .arg(live_lines.size()));
			live_more->setToolTip(attributionGuard->toolTip());
		} else if (live_more) {
			live_more->setChecked(false);
			live_more->setVisible(false);
		}
	};
	(*restateAttribution)();

	/* The definition's own shape, above the plugin's fields: **which encoder** produces it, at **what
	 * size**, at **what rate**. The user's call of 2026-11-24: "I need Encoder over the Rate Control config
	 * Box, so I can change between nvenc, x264, qsv and so on. Then I need over color format a resolution
	 * and FPS box, so I can change that for the rendition." Both requests land on this one row: the
	 * property form is built by the shared builder from the codec's own obs_properties_t and carries no gap
	 * a consumer can insert a field into (AGENTS 9.18), and a def-level field is not a plugin setting - the
	 * pool carries the codec id and the shape as the **siblings** of "settings" in encoders.json, exactly as
	 * a GoLive ladder row does. Sitting above the form puts the row above Rate Control and above the codec's
	 * colour-format field, which is where the user asked for it.
	 *
	 * The consumers exist, and that is what makes the widgets legal (AGENTS 9.14: name the consumer before
	 * the widget is built):
	 *   codec - AdvancedOutput::CreateDestinationVideoEncoder and AcquireSharedEncoder call
	 *           obs_video_encoder_create(resolution.encoderId), and the resolver fills that from def->type;
	 *   size  - ApplyEncoderShapeSize (obs_encoder_set_scaled_size), the same call a
	 *           provider's ladder row goes through;
	 *   filter - the same call's scaler choice: gpu_scale_type resolves through the scale_types table to the
	 *           obs_scale_type the picture is scaled with, and a provider's ladder row carries the same
	 *           string into the rendition identity the pool shares by (AGENTS 9.16);
	 *   rate  - EncoderShapeFrameRateDivisor, the multitrack path's divisor arithmetic kept in one function.
	 * t53-def-shape-on-the-wire scores all three on the wire (ffprobe of the live path beside the log's
	 * applied-shape line), so these numbers are measured where they land and not where they are written.
	 *
	 * The three boxes are dropdowns, not spin boxes, and every list is one OBS already builds: the encoder
	 * entries are the plugins' display names in the streaming tab's order (ResetEncoderCombos) with the
	 * codec id as the entry's data; the sizes are the canvas divided by ResetDownscales' factors, the rates
	 * are the session's rate divided by an integer, the filters are LoadDownscaleFilters' seven.
	 * The pane therefore offers the renditions the advanced output's Rescale Output row offers, because one
	 * mechanism computes both lists (AGENTS 9.14). The recorder is the one consumer that does not read a
	 * size, and the line under the row says so.
	 *
	 * Editing any of it is a value edit, so the field's own signal stages the definition and this restates
	 * in place (AGENTS 9.12): the two tooltips and the sentence under them are rewritten from the staged
	 * pool, nothing is rebuilt, and there is no second press that stages them - the only rebuild a row of
	 * this block can cause is the codec pick's, because that is the one that changes which fields the form
	 * has at all. */
	const bool videoDef = (def->kind == "video");
	obs_video_info shovi;
	const bool haveSession = obs_get_video_info(&shovi);
	/* int, not uint32_t: the canvas numbers are compared against the fields' int values, and a
	 * signed/unsigned comparison is the gcc-only error that kills the Linux leg (AGENTS 3a). */
	const int canvasW = haveSession ? int(shovi.base_width) : 0;
	const int canvasH = haveSession ? int(shovi.base_height) : 0;
	const int sessionFpsNum = haveSession ? int(shovi.fps_num) : 0;
	const int sessionFpsDen = (haveSession && shovi.fps_den) ? int(shovi.fps_den) : 1;

	auto *shape = new QWidget;
	shape->setObjectName("encoderDefShape");
	auto *shapeGrid = new QGridLayout(shape);
	shapeGrid->setContentsMargins(0, 0, 0, 0);
	shapeGrid->setHorizontalSpacing(8);
	shapeGrid->setVerticalSpacing(4);
	shapeGrid->setColumnStretch(1, 1);

	/* Every control in this row, every list in it, the labels, the tooltips, the sentence under it and the
	 * keys it stages are built by the shared shape block above this function: the pane and a destination
	 * card's track row ask a definition the same four questions, so a change to the options offered here
	 * **is** a change to the options offered there (and the reverse). What stays here is the pane's own: the
	 * Apply button that stages the edit (AGENTS 9.12), the column's widths, and the sentences of the note
	 * that name the cards and the recorder. */
	auto *typeCombo = new QComboBox;
	typeCombo->setObjectName("encoderDefType");
	const EncoderShapeRequest storedShape = EncoderShapeRequest::fromDef(*def);
	EncoderShapeCodecEntries(typeCombo, videoDef, QString::fromStdString(def->type), QStringList());

	shapeGrid->addWidget(new QLabel(QTStr("Basic.Settings.Output.EncoderDefs.Shape.Encoder")), 0, 0);
	shapeGrid->addWidget(typeCombo, 0, 1);

	QComboBox *scaleCombo = nullptr;
	QComboBox *resCombo = nullptr;
	QComboBox *fpsCombo = nullptr;
	/* The definition in front of the user may be a rendition of a fetched ladder, and then the three boxes below
	 * are that rendition's **match guard**: `LadderOverrideRule` carries them and `ladder_override_for` skips a
	 * rule whose claim the row contradicts (EncoderPool.hpp states it first). Moving them does not resize
	 * the encode - the rendition's picture comes from the provider's document, which is what
	 * `adjust_video_encoder_scaling` hands to `obs_encoder_set_scaled_size` - it detaches the definition
	 * from its row, so the rendition stops being overridden and the next fetch mints a twin that only a fresh id
	 * distinguishes (measured 2026-12-14: a 360p30 rendition whose stored size had been read as 0 came back as
	 * `3 new, 0 reused`, two encoder objects for one bitstream).
	 *
	 * The boxes stay **editable** - the user's word of 2026-12-14, one round after they were locked: "please
	 * revert the res combo read only thing. It should be changable". A locked field is a refused setting
	 * nobody can ask about twice, and the guard is a legitimate thing to move when the person means it (a
	 * rendition re-pointed at another rendition, a def kept after its ladder changed). What replaces the lock is
	 * the sentence the note below carries for a mirror - what these three keys are, and that the live
	 * override row is the control that claims a picture (AGENTS 9.14: a request the engine will not honour
	 * is spoken, never silently substituted). */
	const bool ladder_mirror = def->isProviderMirror();
	if (videoDef) {
		/* One row, three boxes, in the order the advanced output's Rescale Output row puts them - the
		 * filter, the size, the rate - under that row's own label, so the pane reads as the row the user
		 * already knows. The lists, the marked entries, the tooltips and the widths come from the shared
		 * builders above this function, which a destination card's track row calls the same way: one
		 * mechanism, two surfaces (AGENTS 9.14, 9.18). */
		scaleCombo = new QComboBox;
		scaleCombo->setObjectName("encoderDefScale");
		EncoderShapeScaleEntries(scaleCombo, QString::fromLatin1(def->gpuScaleType.c_str()));

		resCombo = new QComboBox;
		resCombo->setObjectName("encoderDefRes");
		EncoderShapeResolutionEntries(resCombo, canvasW, canvasH, storedShape);

		fpsCombo = new QComboBox;
		fpsCombo->setObjectName("encoderDefFps");
		EncoderShapeFrameRateEntries(fpsCombo, sessionFpsNum, sessionFpsDen, storedShape);

		auto *resBox = new QWidget;
		resBox->setObjectName("encoderDefResBox");
		auto *resH = new QHBoxLayout(resBox);
		resH->setContentsMargins(0, 0, 0, 0);
		resH->setSpacing(6);
		EncoderShapeBoxWidths(scaleCombo, resCombo, fpsCombo, 32, 9, 6);
		resH->addWidget(scaleCombo);
		resH->addWidget(resCombo, 1);
		resH->addWidget(fpsCombo);
		auto *resLabel = new QLabel(QTStr("Basic.Settings.Output.Adv.Rescale"));
		resLabel->setObjectName("encoderDefResLabel");
		shapeGrid->addWidget(resLabel, 1, 0);
		shapeGrid->addWidget(resBox, 1, 1);
	}

	auto *shapeNote = new QLabel;
	shapeNote->setObjectName("encoderDefShapeNote");
	shapeNote->setWordWrap(true);
	/* The sentence belongs inside the row's grid, spanning it, with the override's tick and boxes under it
	 * at rows 3 and 4 - the geometry a card's track row uses, so the two surfaces are one control the user
	 * already knows rather than two that happen to say the same words (AGENTS 9.18). */
	shapeGrid->addWidget(shapeNote, 2, 0, 1, 2);
	/* The row's request, read by the shared reader above. The scaler, format, colour space and range are
	 * the definition's own (a provider's row carries them) and are not edited here, so they ride along: the
	 * note below the row then describes the whole request the encoder will be handed, not a part of it. */
	const QString storedCodec = QString::fromStdString(def->type);
	const bool settingsPresent = def->settings.is_object() && !def->settings.empty();
	/* The pick that rebuilt this column: build the note from the codec this definition came **from**, so
	 * EncoderShapeNoteLines emits Shape.CodecChange - both ids and the settings that went with the old one
	 * - on the pass the user is reading. The pick already erased the stored settings, so the "settings
	 * present" half of the sentence is asserted from the drop, not from the def as it now stands. Consumed
	 * once, like encoderDefSelectAfterRebuild_; a later rebuild (or a profile reload) describes the state
	 * as it is. */
	QString noteCodec = storedCodec;
	bool noteSettings = settingsPresent;
	if (auto dropped = encoderDefCodecDropped_.find(def->id); dropped != encoderDefCodecDropped_.end()) {
		noteCodec = QString::fromStdString(dropped->second);
		noteSettings = true;
		encoderDefCodecDropped_.erase(dropped);
	}
	auto readShape = [scaleCombo, resCombo, fpsCombo, sessionFpsNum, sessionFpsDen, storedShape]() {
		return EncoderShapeRead(scaleCombo, resCombo, fpsCombo, sessionFpsNum, sessionFpsDen, storedShape);
	};

	/* The live picture override - the row a card's track row carries, built by the same shared builder so
	 * the two doors of one definition cannot drift (AGENTS 9.14). This is the control that resizes a
	 * rendition: the three boxes above are the ladder's match guard, so a person who opens this pane to
	 * make a rendition 720p has to find the tick **here**, not only on the card that fetched it (the report of
	 * 2026-12-14: "under encoder definitions we need also the override checkbox we had under tracks on this
	 * connection"). An edit of it stages through the pane's own path - the field's signal, never a rebuild
	 * (AGENTS 9.12) - and the pane's staging reads these boxes the way it reads the plain three, which is
	 * what makes the two surfaces write one document. Audio defs get no row: the live family is a picture
	 * claim (`EncoderDef::liveShapeArmed()` requires kind video), and a control that encodes nothing is not
	 * a choice (9.2). */
	const EncoderShapeRequest storedLive = EncoderShapeRequest::fromLiveDef(*def);
	/* The handle of the buffers row installed further down this column. It is declared here, before the two
	 * rows that can move the definition's picture, because the figure that row shows is read from the
	 * definition those two rows write: the largest of the def's own resolution and the size its override
	 * names (EncoderShapeResizeHeadroomFloor). Every edit below therefore restates it - after staging, since
	 * the row re-reads the staged pool (AGENTS 9.1, and the report of 2026-12-19 in OBSBasicSettings.hpp,
	 * where the same number on a card's track row went on printing 2560x1440 under a 3840x2160 override). */
	auto headroom = std::make_shared<EncoderHeadroomRowHandle>();
	EncoderShapeLiveRow liveRow;
	if (videoDef) {
		liveRow = EncoderShapeBuildLiveRow(QStringLiteral("encoderDef"), storedLive, def->liveShapeOverride,
						   canvasW, canvasH, sessionFpsNum, sessionFpsDen, this, 32, 9, 6,
						   [this, paneIdx, headroom](const EncoderShapeRequest &, bool) {
							   StageEncoderDefForm(paneIdx);
							   headroom->RestateFromModel();
						   });
		/* Under the note, in the same grid the rescale row uses, so the live boxes line up with the
		 * plain ones above them (AGENTS 9.18) exactly as they do on a card. */
		shapeGrid->addWidget(liveRow.tick, 3, 0, 1, 2);
		shapeGrid->addWidget(liveRow.box, 4, 1);
	}

	/* The row's own sentence, rewritten from the row's state, and the two tooltips that state each box's
	 * limit: both come from the shared block above this function, so a destination card's track row says the
	 * same facts in the same words (AGENTS 9.14). The above-canvas sentence is the log's own words -
	 * ApplyEncoderShapeSize logs "names WxH, above the canvas CxDy - OBS encodes from the canvas and keeps
	 * the size as named" - so the page and the run's log describe one fact the same way. The pane's two
	 * sentences of its own (which cards name this definition, and that the recorder names it) ride on the
	 * last arguments, beside the encode the consumer produces. */
	auto restateShape = [this, typeCombo, scaleCombo, resCombo, fpsCombo, shapeNote, readShape, storedShape,
			     noteCodec, videoDef, ladder_mirror, liveRow, storedLive, noteSettings,
			     cardCount = reasons.card_count, recorderUsed = (reasons.recorder_slots > 0), canvasW,
			     canvasH, sessionFpsNum, sessionFpsDen]() {
		const EncoderShapeRequest shape = readShape();
		/* The row's own picture decides its filter box, not the override's: when the tick below is
		 * armed the encoder scales to the override and that row's box answers for it (its own writer
		 * sits in EncoderShapeBuildLiveRow), while these three boxes stay the ladder row's match
		 * guard - so each box states the size the encoder is actually made at on its own side of the
		 * fold (AGENTS 9.13, 9.14). */
		EncoderShapeApplyScaleAvailability(scaleCombo, canvasW, canvasH, shape,
						   QString::fromStdString(storedShape.scaleType));
		const QString wantedCodec = typeCombo->currentData().toString();
		/* The picture this column describes is the plain request with an armed override folded in,
		 * field by field - the same fold the ladder applies to the rendition before it keys it
		 * (`apply_ladder_override`, MultitrackVideoOutput.cpp) and the same fold a card's track row
		 * uses, so the sentence under a pane's row and the sentence under a card's row are one
		 * mechanism reading one definition (AGENTS 9.14). */
		const bool liveOn = liveRow.tick && liveRow.tick->isChecked();
		const EncoderShapeRequest effective = EncoderShapeEffectiveRequest(shape, liveRow.scale, liveRow.res,
										   liveRow.fps, sessionFpsNum,
										   sessionFpsDen, storedLive, liveOn);
		/* Which encode this column describes - the noun of the sentence the note prints. The recorder
		 * wins when it names the definition, because the recorder is the consumer this page has got
		 * wrong twice. It selects no profile keys any more: a definition that names no shape resolves
		 * from the session for either consumer (AGENTS 9.14). */
		const EncoderShapeFamily family = recorderUsed ? EncoderShapeFamily::Recording
							       : EncoderShapeFamily::Streaming;
		struct obs_video_info ovi = {0};
		obs_get_video_info(&ovi); /* false with no mix at all: the fields stay 0 and the words fall back */
		const EncoderShapeResolved consumer = resolveEncoderShape(effective, ovi);
		QStringList lines = EncoderShapeNoteLines(effective, noteCodec, wantedCodec, videoDef, noteSettings,
							  canvasW, canvasH, sessionFpsNum, sessionFpsDen,
							  static_cast<int>(cardCount), recorderUsed, consumer, family);
		/* A rendition of a fetched ladder states who decides its picture, and the sentence differs by the
		 * state of the tick below: un-armed, the provider's row is what the encoder is made at and the
		 * three boxes are only a guard; armed, the number the note just printed came from the override
		 * and the guard is what the boxes above still name. Saying one sentence for both states is how
		 * a page starts contradicting its own stream (AGENTS 9.14), and the row the encoder really ran
		 * at is the thing the user is reading this line to learn. */
		if (videoDef && ladder_mirror)
			lines << QTStr(liveOn ? "Basic.Settings.Output.EncoderDefs.Shape.LiveClaim"
					      : "Basic.Settings.Output.EncoderDefs.Shape.ProviderOwned");
		shapeNote->setText(lines.join(QStringLiteral(" ")));
		/* The two limit sentences describe what a pick WOULD do, and they state it on the box that
		 * makes the claim - the plain three here, the override's three in the builder that owns them. */
		EncoderShapeLimitTooltips(resCombo, fpsCombo, shape, canvasW, canvasH, sessionFpsNum, sessionFpsDen);
	};

	/* A value edit stages and restates; it never rebuilds (AGENTS 9.12). The size, the rate and the filter
	 * reach the staged pool from the field's own signal, and the list row and the sentence under this row
	 * restate in place - the staging closure runs the pane's own restatement for exactly that. The only edit
	 * that still queues a rebuild is the codec pick below, because that is the one that changes which fields
	 * the form has at all. */
	auto onShapeEdit = [this, paneIdx, headroom](int) {
		StageEncoderDefForm(paneIdx);
		/* After the stage: the buffers row reads the def out of the staged pool, so a restate taken before
		 * the write would name the size this box has just left (AGENTS 9.1). */
		headroom->RestateFromModel();
	};

	/* The codec is not a value of the definition the way a size is: it is the decision that selects **which
	 * field set is below**. A card's track row stages a codec pick on the pick and rebuilds the row; this
	 * pane left the pick Apply-gated, so the form under the combo kept showing NVENC's fields after the user
	 * chose x264 - "the settings displayed that I would change are still nvenc settings" (the report of
	 * 2026-11-25, one round after the two rows became one block). The pick therefore stages here, and the
	 * rebuild that swaps the field set rides the deferred pass: the combo is a widget **of the column the
	 * rebuild tears down**, so the pass is queued and the emit unwinds over a widget that is merely hidden.
	 *
	 * A codec pick discards two things, and both are said before they go: the definition's stored settings
	 * (they are the previous codec's field set, and the pool forwards them verbatim to whatever is created
	 * from the def), and the edits in the form that were never Applied - the second is asked about, and a
	 * "no" puts the combo back where it was. */
	connect(typeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
		[this, typeCombo, id = def->id, restateShape, paneIdx](int) {
			const EncoderDef *current = destinationEdits.encoderPool().find(id);
			if (!current)
				return;
			const std::string storedType = current->type;
			const std::string wantedType = typeCombo->currentData().toString().toStdString();
			const QString name = defDisplayName(*current);
			nlohmann::ordered_json raw = current->raw.is_object() ? current->raw
									      : nlohmann::ordered_json::object();

			auto restore = [typeCombo, storedType, restateShape]() {
				const QSignalBlocker block(typeCombo);
				typeCombo->setCurrentIndex(typeCombo->findData(QString::fromStdString(storedType)));
				restateShape();
			};

			if (wantedType.empty() || wantedType == storedType) {
				restateShape();
				return;
			}
			/* The fields of the codec being left die with it - they are staged into the pool but not yet
			 * in the profile, and a codec has no use for another codec's field set. Asked only when THIS
			 * pane really holds such a field: a definition nobody has touched since the column was built
			 * has nothing to lose, and asking for nothing is the popup the user had removed on 2026-11-26. */
			const EncoderPoolPane &p = encoderPoolPanes_[paneIdx];
			if (p.formEdited &&
			    QMessageBox::question(
				    this, QTStr("Basic.Settings.Output.EncoderDefs.Title"),
				    QTStr("Basic.Settings.Output.EncoderDefs.CodecChange.Pending.Text").arg(name),
				    QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) {
				restore();
				return;
			}
			/* A def more than one slot names is shared: the change lands on every consumer. */
			if (!AskEncoderDefFanOut(*current)) {
				restore();
				return;
			}
			raw["type"] = wantedType;
			raw.erase("settings");
			/* The name the page derived from the codec follows it (the shared block's rule). */
			EncoderShapeSyncCodecLabel(raw, storedType, wantedType, destinationEdits.encoderPool());
			destinationEdits.encoderPool().replaceDefRaw(id, std::move(raw));
			/* Name the move in the session log, the way every other edit on this pane does (the staging
			 * closure's own sentence): this is the one change that discards the definition's whole
			 * settings object, so a run has to be readable from its log without opening encoders.json
			 * (AGENTS 9.11, 9.14). Both ids go in, because the codec the definition left is the half
			 * the rebuilt pane can no longer show - which is why the pane prints it too, from
			 * encoderDefCodecDropped_ below. */
			blog(LOG_INFO,
			     "encoder defs: staged the form of definition '%s' (the encoder box, from %s to %s)",
			     id.c_str(), storedType.c_str(), wantedType.c_str());
			/* Carry the codec that was left into the rebuild this pick queues: the rebuilt pane's note
			 * is built from the def, which now is the new codec, and the sentence that names both and says
			 * the old codec's settings went with it (Shape.CodecChange) would never be read. The pane
			 * build consumes this once. AGENTS 9.14; t69 asserts the two sentences. */
			encoderDefCodecDropped_[id] = storedType;
			/* Mark the page (the dialog's Apply has to write the swapped codec), and ask for
			 * the one rebuild this pick genuinely needs. The comment here used to claim
			 * TouchDestinations() queued that pass; it does not, not since the 2026-12-11
			 * round moved that call's tail to RestateEncoderPoolRows(), which hands the
			 * rebuild back only when the definition SET changed. A codec pick changes no set,
			 * so the pass never ran, and two promises died with it: the property form below
			 * kept showing the field set of the codec the definition had left (the report of
			 * 2026-11-25 this handler exists to answer - "the settings displayed that I would
			 * change are still nvenc settings"), and the two Shape.CodecChange sentences went
			 * unspoken, because the note reads encoderDefCodecDropped_ on the build pass that
			 * never came. §9.12 gives the rebuild to exactly this edit, the only one on the
			 * pane that changes WHICH fields exist - deferred, because the combo is a widget
			 * of the column that pass tears down while its clicked() emission is still on the
			 * stack, which is the same reason the Copy and Delete buttons take `deferred`. */
			TouchDestinations();
			QTimer::singleShot(0, this, [this] { RebuildEncoderPoolPanes(); });
		});
	if (scaleCombo)
		connect(scaleCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, onShapeEdit);
	if (resCombo) {
		connect(resCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, onShapeEdit);
		/* Typed text has no entry behind it, so no index moves: the line edit's own signal is the
		 * channel a typed size arrives on, and the sentence under the row has to follow it. */
		connect(resCombo, &QComboBox::editTextChanged, this, [this, paneIdx, headroom](const QString &) {
			StageEncoderDefForm(paneIdx);
			/* The buffers row's figure is the def's own resolution or its override, whichever is
				 * bigger - so the size typed here moves it (AGENTS 9.1). */
			headroom->RestateFromModel();
		});
	}
	if (fpsCombo)
		connect(fpsCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, onShapeEdit);

	/* A widget item, added above the form: the column's box places a widget on every layout pass (the
	 * button row of this column is the lesson - a nested layout item kept the previous pass's rect and
	 * painted over the colour range box), and naming every field is what lets t69 write the numbers and
	 * read them back (AGENTS 8 rule 4). */
	pane.detailLayout->addWidget(shape);
	restateShape();

	/* The plugin's own field set for the def's codec: its defaults with the def's verbatim settings on
	 * top, the same view the card and the profile page use - not a second form written for it. */
	OBSDataAutoRelease base = EncoderPool::settingsData(*def);
	if (!base)
		base = obs_data_create();
	auto *view = CreateEncoderPropertyView(def->type.c_str(), base.Get());
	view->setObjectName("encoderDefView");
	/* Color Format, Color Space and Color Range in **one** row, hoisted to the top of the form - which puts
	 * them directly under the Rescale Output row, where the rendition's shape is decided, instead of at the
	 * bottom of the codec's field list (the request of 2026-11-25: "put Color format, color space and color
	 * range in the same row and then move that under rescale output", and one line later: the text has to be
	 * short enough to sit beside its box, because the row's own height is what the page pays for). Three of
	 * the form's rows become one, and the height that frees is the height AGENTS 9.18 spends on the fields
	 * that must stay painted. The names are the ones libobs adds for every video encoder
	 * (`add_encoder_color_properties`), and an encoder that ships its own control under the same name keeps
	 * it: the row builder takes the property that exists, so x264's format list and NVENC's stay the encoder's
	 * own. The short words beside the boxes are this page's (the locale's Format / Space / Range); the field's
	 * own description is the label's tooltip, and the row's object name is the consumer's because the probe
	 * measures it. */
	GroupEncoderColorProperties(view, "encoderDefColorRow");

	/* VScrollArea disables the horizontal scrollbar, so the view's minimum width equals its content's
	 * full width. A wide encoder property form (x264, NVENC, ...) would push the entire tab past the
	 * dialog edge. Let it compress and clip instead. */
	view->setMinimumWidth(0);
	/* **No scroll area**, and that is the point of the stack the pane was rebuilt into: the form is painted at
	 * its content height, every field is on the page, and the surface that scrolls is the page's own scroll
	 * area. Two rounds of this file's history are why the line is not here:
	 *
	 * `CreateEncoderPropertyView` calls `setScrolling(false)`, and `OBSPropertiesView::RefreshProperties`
	 * turns that into an **explicit** `setMinimumHeight(widget->minimumSizeHint().height())` on every refresh -
	 * the whole form, 360 px for the NVENC set, 434 px for a 4K AV1 rendition. `qSmartMinSize()` obeys an
	 * explicit minimum before any size policy, which is why round 60's four consumer-side attempts
	 * (`setStretchFactor`, `setSizePolicy(Expanding)`, `invalidate()+activate()`, a queued re-activation) moved
	 * no number. In the 379 px side column the layout honoured that minimum by pushing the rows placed after
	 * the view up into its rect: measured 9 px on the `t69` fixture and ~54 px on `twitch_test_provider`, which
	 * is "Make a copy" and "Delete" sitting on the NVENC **colour range** box (the report of 2026-11-24).
	 * Round 62 answered by putting a scroll area back (`setScrolling(true)`) and clearing the minimum,
	 * re-asserted on `PropertiesRefreshed` - a trigger-bound field runs the refresh, and the colour range combo
	 * has a trigger binding, so a one-shot rule let the form re-pin itself under the buttons the moment the user
	 * edited it. Round 63 added a 240 px floor when the viewport was judged too small (123 px of 360 px).
	 *
	 * Both were the column talking. Stacked, the minimum the builder sets is exactly the height the layout has
	 * room for, so the constraint needs no consumer-side override at all - and the same is true of the
	 * advanced-output splitter panes this builder was written for, which is the point of AGENTS 9.18's
	 * "a shared builder's intent is not the consumer's": the intent was right, the column was the problem.
	 *
	 * Kept from those rounds because they hold in any layout: the width stays compressed (the line above - a
	 * 768 px AV1 form must not push the tab past the dialog edge), and `t69`'s asserted pair - form against its
	 * button row, button row against the delete-reason line, both at 0 overlap - is the contract that stops a
	 * future change putting a row back inside the form's rect. */
	/* A definition whose codec this build has no encoder for - a provider JSON naming "aac", a plugin
	 * that did not load - has nothing to edit, and the view says only "No properties available". Name
	 * the type and say what happens to its values: the settings object is stored verbatim, so the
	 * moment the encoder exists the def encodes with them (the pool never normalises a def). */
	if (QString::fromUtf8(obs_encoder_get_display_name(def->type.c_str())).isEmpty()) {
		auto *why = new QLabel(
			QTStr("Basic.Settings.Output.EncoderDefs.NoProps").arg(QString::fromStdString(def->type)));
		why->setObjectName("encoderDefNoProps");
		why->setWordWrap(true);
		pane.detailLayout->addWidget(why);
	}
	/* The form takes the slack the pane has left, so the labels under it keep their own hints and the form
	 * itself is never squeezed below the explicit minimum the builder's setScrolling(false) established. */
	pane.detailLayout->addWidget(view, 1);

	/* The codec's two typed resize-headroom numbers, replaced by one resolution box, picked or typed, that the form
	 * itself places above its Rate Control row - where the retired pair was read from (the boxes are removed
	 * on the shared property fetch, so the row and their absence are one decision - AGENTS 9.11). The pick
	 * lands in the same settings object the plugin's own widgets wrote, and rides the form's Changed path
	 * into the pane's staging, so the dialog's Apply is still the only thing that writes the pool. */
	InstallEncoderHeadroomRow(
		def->type.c_str(), view, QStringLiteral("encoderDefHeadroom"),
		[this, defId = def->id] {
			/* The STAGED definition, looked up by id at the moment the row asks: the
					   * number has to follow the resolution fields while the person edits them
					   * (AGENTS 9.1), and an id rather than a pointer because the pane's Delete
					   * button can retire this definition under an open form - a null then falls
					   * back to the frame the pipeline produces, never to freed memory. */
			return EncoderShapeResizeHeadroomFloor(destinationEdits.encoderPool().find(defId));
		},
		/* ... and the handle is what makes it follow them: the shape row and the override row above this
		 * form call RestateFromModel() after they stage, which is the only thing that re-derives the digits
		 * a row built once would otherwise keep printing (AGENTS 9.1, 9.14). */
		headroom);

	/* An edit of a def is an edit of the pool, and the field's own signal is what carries it there.
	 *
	 * A second Apply button used to stand here: the pane held the typed values in its widgets, a "these
	 * fields are not in the definition yet" label said so, and only a press - this pane's button or the
	 * dialog's Apply - moved them into the staged pool. Two surfaces that could stage one form is what read
	 * as "which Apply do I need?" (the report of 2026-12-09), while the commit that matters had stayed, the
	 * whole time, the dialog's Apply: the button was a mechanism with no meaning of its own.
	 *
	 * What must never come back is the rebuild on this signal. It used to call TouchDestinations(), whose
	 * last act is a queued RebuildEncoderPoolPanes(), and the rebuild recreates the form from the **stored**
	 * definition - so every field snapped back to the stored value the moment it was touched (the report of
	 * 2026-11-24: "as soon as I try to change anything it snaps back to what it was before"). And it
	 * re-armed itself: a freshly built OBSPropertiesView emits Changed on its own construction pass (the
	 * trigger bindings of a multi-combo property fire through WidgetInfo::ControlChanged, and that session's
	 * log ends with `OBSBasicSettings ... does not have a property named "streamIcon"` beside the storm), so
	 * the column was rebuilt once per event-loop turn until the process died of it.
	 *
	 * `settling` swallows that construction-time emission: it clears on the next event-loop turn, which is
	 * the earliest an edit of the user's can arrive - the settle window AGENTS 8 rule 5 measures. */
	auto settling = std::make_shared<bool>(true);
	QTimer::singleShot(0, view, [settling] { *settling = false; });
	connect(view, &OBSPropertiesView::Changed, this, [this, settling, paneIdx] {
		if (*settling)
			return;
		StageEncoderDefForm(paneIdx);
	});

	/* The detail column's two actions, as a **widget** and not a bare addLayout(). A nested layout item
	 * gets its rect from the parent box only on a pass that assigns it one, and this column's measured
	 * behaviour is that the items after a grown one keep the previous pass's rect: the row sat at y=789
	 * inside a property view that had moved to 409..843, with the delete-reason label at 819 (probe dump
	 * 2026-11-24) - the form's last fields painted over the buttons, and the previous run's leaked row
	 * painted over that, which is the doubled-and-overlapping strip in the screenshot. A widget item is
	 * placed on every pass, and naming it gives the probe something to address (AGENTS 8 rule 4). */
	auto *row = new QWidget;
	row->setObjectName("encoderDefButtons");
	auto *rowLayout = new QHBoxLayout(row);
	rowLayout->setContentsMargins(0, 0, 0, 0);
	auto *copy = new QPushButton(QTStr("Basic.Settings.Output.EncoderDefs.Copy"));
	auto *deleteButton = new QPushButton(QTStr("Basic.Settings.Output.EncoderDefs.Delete"));
	copy->setObjectName("encoderDefCopy");
	deleteButton->setObjectName("encoderDefDelete");
	/* Two presses, both **structural**: they change the list, not a field of the definition on screen. The
	 * button that used to sit at their left - "Apply to definition" - staged what a field's own signal
	 * stages now (round 133, 2026-12-09), and a second surface for one form's staging is the question
	 * "which Apply do I press?" the pane was reported for: the only commit this page has ever had is the
	 * Settings dialog's Apply, which writes the profile. */
	rowLayout->addStretch(1);
	rowLayout->addWidget(copy);
	rowLayout->addWidget(deleteButton);
	pane.detailLayout->addWidget(row);
	/* Why a definition can or cannot be deleted, printed beside the button: a greyed control with no
	 * sentence is the shape this page's own rules forbid (AGENTS 9.14 - a refusal of a user-visible setting
	 * is spoken). Two object names, so the probe can tell the two states apart. The reasons were read once
	 * above for the attribution block; the same answer feeds both surfaces, so they cannot disagree. */
	QString why;
	if (reasons.ladder_owned)
		why = QTStr("Basic.Settings.Output.EncoderDefs.Delete.LadderOwned").arg(reasons.ladder_owner);
	else if (reasons.slot_count > 0)
		why = QTStr("Basic.Settings.Output.EncoderDefs.Delete.InUse");
	else if (reasons.recorder_slots > 0)
		why = QTStr("Basic.Settings.Output.EncoderDefs.Delete.RecorderUsed");
	else
		why = QTStr("Basic.Settings.Output.EncoderDefs.Delete.FreeHint");

	auto *deleteWhy = new QLabel(why);
	deleteWhy->setObjectName(reasons.deletable ? "encoderDefDeleteHint" : "encoderDefDeleteReason");
	deleteWhy->setWordWrap(true);
	pane.detailLayout->addWidget(deleteWhy);

	/* No refusal line here, and no box to feed it: the Apply path runs no modal (the note inside the
	 * staging closure says why), so nothing is left to explain on the pane after a press. Which settings
	 * encode is said **before** the press - Attr.Override with its mode and cards, Attr.MirrorEncodes,
	 * Attr.SharedRendition - and the override's own row below edits that state. AGENTS 9.11: a retired control
	 * sweeps the keys nothing reads, so the label, its QPointer, its clearing loop and its locale key all
	 * go in this round, and t71 re-homes onto the widgets. */

	/* The ladder override's own row: the mode and the cards it applies to. Placed **under** the
	 * buttons, because the block above a property form is its height budget (AGENTS 9.18) and this row
	 * is a list of cards, not a field of the encoder. Built unconditionally and shown by the rule
	 * (AGENTS 9.2): a ladder row's definition exists only after a ladder arrived, so a widget built
	 * behind that arrival would be unreachable for every def made by hand - the card-freeze class this
	 * page has been burned by twice.
	 *
	 * The card list is read from the **staged** model (AGENTS 9.1): the user picks destinations that
	 * may not be applied to the profile yet, and a definition is shared across cards, so "which cards"
	 * is the question the def answers. A change here marks the page and stages through the pane's own
	 * closure with the form's fields; it rebuilds nothing (AGENTS 9.12 - the column holds the widgets
	 * being edited). */
	auto *overrideBox = new QWidget;
	overrideBox->setObjectName("encoderDefOverrideBox");
	auto *overrideLayout = new QVBoxLayout(overrideBox);
	overrideLayout->setContentsMargins(0, 0, 0, 0);
	overrideLayout->setSpacing(2);

	auto *overrideHead = new QHBoxLayout;
	overrideHead->setContentsMargins(0, 0, 0, 0);
	auto *overrideTitle = new QLabel(QTStr("Basic.Settings.Output.EncoderDefs.Override.Title"));
	overrideTitle->setObjectName("encoderDefOverrideTitle");
	auto *modeCombo = new QComboBox;
	modeCombo->setObjectName("encoderDefOverrideMode");
	modeCombo->addItem(QTStr("Basic.Settings.Output.EncoderDefs.Override.None"), QStringLiteral("none"));
	modeCombo->addItem(QTStr("Basic.Settings.Output.EncoderDefs.Override.Dedicated"), QStringLiteral("dedicated"));
	modeCombo->addItem(QTStr("Basic.Settings.Output.EncoderDefs.Override.Shared"), QStringLiteral("shared"));
	modeCombo->setToolTip(QTStr("Basic.Settings.Output.EncoderDefs.Override.Mode.ToolTip"));
	const QString storedMode = def->ladderOverride.empty() ? QStringLiteral("none")
							       : QString::fromStdString(def->ladderOverride);
	for (int i = 0; i < modeCombo->count(); i++) {
		if (modeCombo->itemData(i).toString() == storedMode)
			modeCombo->setCurrentIndex(i);
	}
	overrideHead->addWidget(overrideTitle);
	overrideHead->addWidget(modeCombo, 1);
	overrideLayout->addLayout(overrideHead);

	overrideLayout->addWidget(new QLabel(QTStr("Basic.Settings.Output.EncoderDefs.Override.Cards")));
	auto *cardsList = new QListWidget;
	cardsList->setObjectName("encoderDefOverrideCards");
	cardsList->setMaximumHeight(88);
	cardsList->setToolTip(QTStr("Basic.Settings.Output.EncoderDefs.Override.Cards.ToolTip"));
	for (const auto &dest : destinationEdits.destinations()) {
		auto *item = new QListWidgetItem(destinationName(destinationEdits, dest.id));
		item->setData(Qt::UserRole, QString::fromStdString(dest.id));
		item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
		item->setCheckState(def->overridesCard(dest.id) ? Qt::Checked : Qt::Unchecked);
		cardsList->addItem(item);
	}
	if (cardsList->count() == 0) {
		/* A profile with no destinations still gets the row when the def is an override: the list
		 * says why it cannot apply, an empty box reads as a broken widget. */
		auto *none = new QListWidgetItem(QTStr("Basic.Settings.Output.EncoderDefs.Override.NoCards"));
		none->setFlags(Qt::NoItemFlags);
		cardsList->addItem(none);
	}
	overrideLayout->addWidget(cardsList);

	connect(modeCombo, qOverload<int>(&QComboBox::activated), this, [this, settling, paneIdx] {
		if (*settling)
			return;
		StageEncoderDefForm(paneIdx);
	});
	connect(cardsList, &QListWidget::itemChanged, this, [this, settling, paneIdx](QListWidgetItem *) {
		if (*settling)
			return;
		StageEncoderDefForm(paneIdx);
	});

	pane.overrideBox = overrideBox;
	pane.overrideMode = modeCombo;
	pane.overrideCards = cardsList;
	overrideBox->setVisible(def->kind == "video" && (reasons.ladder_owned || def->overrides()));
	pane.detailLayout->addWidget(overrideBox);

	/* One layout pass, now, and not on the next paint. The view's own RefreshProperties ends in adjustSize(),
	 * which sizes it to its content, and the rows added after it are placed by whichever pass follows - so
	 * the state the user sees depends on whether a pass has run since. Activating here makes "the button row
	 * and the reason line sit below the form" true on the pass the column is built. */
	pane.detailLayout->activate();

	const std::string id = def->id;
	/* The staging of this form, as the **pane's** closure and not only as the button's slot: the dialog's
	 * Apply runs it too (StagePendingEncoderDefEdits), because a form whose values were never staged is
	 * otherwise discarded by Apply in silence - measured 2026-11-25: edit the preset, press the Apply at
	 * the bottom of the dialog, no box, and the next rebuild showed the old value. The pane outlives every
	 * detail rebuild, so the closure guards the widgets it reads instead of trusting them. */
	QPointer<OBSPropertiesView> formGuard = view;
	QPointer<QComboBox> codecGuard = typeCombo;
	QPointer<QComboBox> modeGuard = modeCombo;
	QPointer<QListWidget> cardsGuard = cardsList;
	/* The override row is guarded like every other widget this closure reads after an event loop: the
	 * column is torn down with a deferred deleteLater, and a write parked behind one must not reach into
	 * boxes that are gone (the crash of 2026-11-26 is the precedent). No tick means no row - an audio
	 * definition - and the staging then writes none of the family, rather than erasing keys it never owned. */
	QPointer<QCheckBox> liveTickGuard = liveRow.tick;
	QPointer<QComboBox> liveScaleGuard = liveRow.scale;
	QPointer<QComboBox> liveResGuard = liveRow.res;
	QPointer<QComboBox> liveFpsGuard = liveRow.fps;
	auto stage = [this, formGuard, codecGuard, modeGuard, cardsGuard, id, readShape, liveTickGuard, liveScaleGuard,
		      liveResGuard, liveFpsGuard, storedLive, sessionFpsNum, sessionFpsDen,
		      paneIdx](bool fromApply) -> bool {
		if (!formGuard || !codecGuard)
			return false;

		const EncoderDef *current = destinationEdits.encoderPool().find(id);
		if (!current)
			return false;

		/* Read the widgets **before** the pool is touched. A rebuild of this column is a deferred
		 * `deleteLater`, and the dialog's Apply runs a nested event loop of its own (the confirm-changes
		 * box, a card's ladder fetch landing on the GUI thread): the form, the codec combo and the shape
		 * row can be gone the moment the write runs, and reading them there is a use-after-free -
		 * measured 2026-11-26, the dialog's Apply staging a provider ladder row ended in c0000005 inside
		 * this closure, one frame under `StagePendingEncoderDefEdits` (crash report 06-50-40). The values
		 * the staging writes are these snapshots. The Apply path runs no modal box of its own any more,
		 * which is the point: the box was the surest way to reach this state, and it reset the form. */
		const QString wantedCodec = codecGuard->currentData().toString();
		const EncoderShapeRequest shape = readShape();
		/* The override's three boxes, read beside the plain three and for the same reason: these are
		 * the values the write below stores, and a rebuild in between takes the widgets with it. An
		 * un-armed row writes no key of the family at all (EncoderShapeWriteLiveKeys), which is the
		 * file shape the loader reads as "the provider row decides". */
		const bool liveArmed = liveTickGuard && liveTickGuard->isChecked();
		const EncoderShapeRequest liveShape = liveTickGuard ? EncoderShapeRead(liveScaleGuard, liveResGuard,
										       liveFpsGuard, sessionFpsNum,
										       sessionFpsDen, storedLive)
								    : EncoderShapeRequest();
		const char *jsonStr = obs_data_get_json(formGuard->GetSettings());
		std::string jsonCopy = jsonStr ? jsonStr : "{}";

		/* The override row belongs to the form's state and is snapshotted with it, for the same reason:
		 * the write happens after the pool is re-found, and a rebuild can replace this column in
		 * between. The filler item of a profile with no destinations carries no ItemIsUserCheckable role,
		 * which is what keeps it out of the card list. */
		QString stagedMode = modeGuard ? modeGuard->currentData().toString() : QStringLiteral("none");
		QStringList stagedCards;
		if (cardsGuard) {
			for (int i = 0; i < cardsGuard->count(); i++) {
				const QListWidgetItem *item = cardsGuard->item(i);
				if (item && item->flags().testFlag(Qt::ItemIsUserCheckable) &&
				    item->checkState() == Qt::Checked)
					stagedCards << item->data(Qt::UserRole).toString();
			}
		}

		/* No modal box on this path, by the user's word of 2026-11-26: "remove the popups, they are
		 * redundant... and the worst thing is that this popup resets every change I did before".
		 *
		 * The redundancy is structural. The fan-out - this definition is named by N slots on M cards, so
		 * the change lands on every consumer - is printed on the pane **above** the buttons before the
		 * press (Attr.NamedBy, Attr.SharedRendition, Attr.Override, Attr.MirrorEncodes), and the ladder
		 * override is a **stored choice**: the mode's dropdown and the destination list. A box on Apply
		 * asks a question the page has already answered, and asks it again after it was answered once.
		 *
		 * The reset is the worse half, and it is a mechanism, not a wording: QMessageBox::exec runs a
		 * nested event loop, the deferred deleteLater of the column being rebuilt is processed inside it,
		 * and a closure that then returns false stages nothing - the edits die with the widgets they were
		 * typed into. Measured the same shape twice in this closure: the crash of 2026-11-26 (a widget
		 * read after the box) and the loss of 2026-11-25 (Apply that staged nothing).
		 *
		 * So Apply writes, and every state that made the write worth questioning is spoken by a widget, in
		 * words, with the mode and the cards named. The codec dropdown keeps its two asks for now: that
		 * path **destroys** the settings of the codec being left, nothing on the pane states it
		 * afterwards, and its answer is "keep typing, or switch the codec back" - a question with no
		 * widget to carry it. */

		/* Which settings encode is a **stored state**, not a question: the mode's dropdown and the
		 * destination list above the buttons carry it, the attribution sentences name the provider row
		 * and the cards it applies to, and the fetch spares a def that overrides the card
		 * (StageLadderRenditions). The box that stood here asked that on every Apply, and the nested
		 * event loop it ran is what reset the form under the user's fingers - the note above. */

		/* The pool is not a widget, and a definition can be replaced between the form's build and this
		 * press - a card's ladder fetch, a cleanup sheet, another pane's Apply. Re-find it before
		 * writing, and write into what exists now. */
		current = destinationEdits.encoderPool().find(id);
		if (!current)
			return false;

		/* Nothing is released here, and that is the rule. obs_data_get_json_internal in libobs/obs-data.c
		 * frees its own cache, stores the new text in data->json = json_dumps(...) and returns data->json -
		 * so the caller holds a **borrowed** pointer to a buffer the obs_data owns (its next get_json call
		 * or obs_data_destroy releases it). Copy it out and free nothing.
		 *
		 * Both releases are wrong, and the fork shipped the second one at three sites: bfree() on that
		 * pointer is a cross-allocator free (jansson's malloc against bmalloc's header - the libobs comment
		 * "NOTE: don't use libobs bfree for json text" is a warning about exactly this), which died as
		 * STATUS_HEAP_CORRUPTION 0xc0000374 with no OBS crash report (the failfast never reaches the crash
		 * handler, AGENTS 4). free() on it is no better: the obs_data keeps the dangling pointer and
		 * obs_data_destroy releases it a second time - and the AV surfaces far away, in ~EncoderDef inside
		 * the pool's vector at the settings dialog's destruction (crash reports 2026-11-24 13-33-07 and
		 * 13-36-06). The borrowed-pointer rule of AGENTS 3b is about references; the text is the same shape
		 * one level down. */
		nlohmann::ordered_json edited;
		try {
			auto parsed = nlohmann::ordered_json::parse(jsonCopy);
			if (parsed.is_object())
				edited = std::move(parsed);
		} catch (const std::exception &) {
			return false;
		}

		auto raw = current->raw.is_object() ? current->raw : nlohmann::ordered_json::object();

		/* The shape row above the form is staged with the settings, because the codec id, the size and
		 * the frame rate are **siblings** of "settings" in encoders.json - the GoLive ladder row's own
		 * shape, and the keys EncoderPool's parser reads into def->type / width / height /
		 * framerateNum, and gpu_scale_type is the encoder's own key for the downscale filter. A field that
		 * names nothing - a dropdown's head entry: 0x0, divisor 0, an empty filter - writes no key, so the
		 * definition keeps "the session's" meaning the loader gives a def with no shape. The card's
		 * rescale fields write the same shape (pushRescale), which is the point: one def, one file
		 * shape, two surfaces that can produce it.
		 *
		 * A codec change drops the stored settings: they are the previous codec's field set, and the
		 * pool forwards them verbatim to whatever is created from the def, so keeping them would hand
		 * x264's keys to NVENC. The line above the form says this before Apply is pressed, and the
		 * fan-out question has already been answered at this point (AGENTS 9.14). The codec and the shape
		 * row were read above, before the boxes ran, and the row's keys go in through the shared writer -
		 * so a card's track row and this pane stage one document. */

		const bool codecChanged = EncoderShapeWriteKeys(raw, shape, wantedCodec, current->type);

		/* The override family travels with the rest of the definition, written by the shared writer so
		 * a card's track row and this pane produce one document. The plain keys above are the ladder's
		 * match guard and are never the picture claim - that separation is what stopped a rendition
		 * from being detached from its rendition (AGENTS 9.13, measured 2026-12-14). */
		if (liveTickGuard)
			EncoderShapeWriteLiveKeys(raw, liveShape, liveArmed);

		if (codecChanged) {
			raw.erase("settings");
			/* The name the page derived from the codec follows it, so this pane's list and a
			 * card's track row stop reading "x264 (youtube)" over an encoder that is NVENC. */
			EncoderShapeSyncCodecLabel(raw, current->type, wantedCodec.toStdString(),
						   destinationEdits.encoderPool());
		} else if (!edited.empty())
			raw["settings"] = std::move(edited);
		else
			raw.erase("settings");

		/* The override, staged with the rest of the definition. The card list is written only when the
		 * user picked cards: an absent key is the rule "the card whose ladder produced this def", and
		 * writing an empty array would state "nobody" in a file whose loader reads absence as that same
		 * default - one meaning, one spelling (AGENTS 9.5's shape rule for stored keys). */
		if (stagedMode != QLatin1String("none") && !stagedMode.isEmpty()) {
			raw["ladder_override"] = stagedMode.toStdString();
			raw.erase("override_destinations");
			if (!stagedCards.isEmpty()) {
				nlohmann::ordered_json cards = nlohmann::ordered_json::array();
				for (const QString &card : stagedCards)
					cards.push_back(card.toStdString());
				raw["override_destinations"] = std::move(cards);
			}
		} else {
			raw.erase("ladder_override");
			raw.erase("override_destinations");
		}

		destinationEdits.encoderPool().replaceDefRaw(id, std::move(raw));
		/* The session has to be readable from its log (AGENTS 9.11): name the def that moved and the surface
		 * moved it, so a run's file says why encoders.json changed under it - and name the override it
		 * became, because the override is what decides which settings reach the wire. */
		std::string staged_as;
		if (stagedMode != QLatin1String("none") && !stagedMode.isEmpty())
			staged_as = " as a " + stagedMode.toStdString() + " ladder override on " +
				    (stagedCards.isEmpty() ? std::string("its own card")
							   : std::to_string(stagedCards.size()) + " card(s)");
		blog(LOG_INFO, "encoder defs: staged the form of definition '%s' (%s%s)", id.c_str(),
		     fromApply ? "the dialog's Apply" : "a field of the form", staged_as.c_str());
		/* Neither surface rebuilds the column, and that is this function's whole rule (AGENTS 9.12): a
		 * rebuild recreates the form from the **stored** definition, which erases the value that arrived
		 * on the signal one step earlier, and a freshly built form emits Changed again - the loop of
		 * 2026-11-24. The list row and the pane's own sentences restate from the pool instead, through the
		 * closures this build registers. The only edit that still queues a rebuild is the codec pick
		 * above, because that is the one that changes which fields exist at all.
		 *
		 * And nothing here opens a modal: the box that used to stand on the Apply path ran a nested event
		 * loop in which a rebuild's deferred deleteLater was processed, and a closure parked on the stored
		 * pane then read freed captures - the crash of 2026-11-26 06-55-44, and the reason the copy-first
		 * call in StageEncoderDefForm exists. */
		RestateEncoderDefPane(paneIdx, id);
		return true;
	};
	pane.stageEdits = stage;
	/* The pane's own restatement, registered with the staging that calls it. Guarded by a label of the
	 * column: between two rebuilds this closure outlives the widgets it paints into, and the guard is the
	 * difference between repainting a sentence and writing through a deleted pointer. */
	QPointer<QLabel> noteGuard = shapeNote;
	pane.restateForm = [restateShape, noteGuard, restateAttribution]() {
		if (noteGuard)
			restateShape();
		if (restateAttribution)
			(*restateAttribution)();
	};
	/* Fresh widgets, read from the definition: this pane holds nothing the profile lacks. */
	pane.formEdited = false;

	/* No staging button stands here any more: a field's own signal stages (see the form's Changed
	 * connection above). The copy-before-call rule that the button followed still governs every caller of
	 * `stageEdits` - `StageEncoderDefForm` copies the closure out of `encoderPoolPanes_` before running it,
	 * because a rebuild clears and re-fills that vector and a call parked on a stored element reads its
	 * captures out of freed memory (crash 2026-11-26 06-55-44: c0000005 in EncoderPool::find, the pool's
	 * `this` an address inside obs64.exe). */
	connect(copy, &QPushButton::clicked, this, [this, paneIdx = int(&pane - encoderPoolPanes_.data())] {
		DuplicateSelectedEncoderDef(encoderPoolPanes_[paneIdx], true);
	});
	connect(deleteButton, &QPushButton::clicked, this, [this, paneIdx = int(&pane - encoderPoolPanes_.data())] {
		DeleteSelectedEncoderDef(encoderPoolPanes_[paneIdx], true);
	});

	/* The form owns the slack; the rows under it keep their height. This is the fix for a column whose
	 * content grew: with only the trailing stretch, the box left the property view at its sizeHint
	 * (434 px for the NVENC form) and slid the button row and the reason label UP into the view's rect -
	 * measured 2026-11-24 on a 593 px column, the view ended at y=843 while the row it must sit above was
	 * at y=789 and the label at y=819, so the form's last two fields painted over the buttons. Give the
	 * view the stretch and a deficit comes off the scrollable form (its minimum is 0), never off the rows
	 * that carry the buttons and the sentences. */
	pane.detailLayout->setStretchFactor(view, 1);

	pane.detailLayout->addStretch(1);

	/* Lay the column out, twice. The attribution block is a word-wrapped label - a height-for-width
	 * widget - and the box caches the height it reserved for it. A rebuild that changes the number of
	 * sentences (this pane's attribution grows by a line per applicable reason) leaves the cache and the
	 * assigned geometry disagreeing: the labels above and the rows under the form move to the new numbers
	 * while the form keeps the span computed from the old ones, so the form's last 60 px paint over the
	 * button row and the delete-reason sentence (measured 2026-11-24, stable across three probe passes:
	 * the view at 409..843, its row at 789, the label at 819). The synchronous pass hands the wrapped
	 * label its measured height; the queued one re-runs the box's arithmetic with that height in the
	 * cache, which is the pass that lands the form under the header block and above its own buttons. */
	pane.detailLayout->invalidate();
	pane.detailLayout->activate();

	QPointer<QVBoxLayout> column = pane.detailLayout;
	QWidget *columnWidget = pane.detailLayout ? pane.detailLayout->parentWidget() : nullptr;
	QTimer::singleShot(0, this, [column, columnWidget] {
		if (column) {
			column->invalidate();
			column->activate();
			/* The container, not the form, pays for the wrapped label (AGENTS 9.18). The two
			 * passes above land the items at their measured heights; what they cannot do is make
			 * the splitter HAND the column that much room. A QBoxLayout never overlaps its
			 * siblings - it overflows when the sum of their minimums exceeds the space it was
			 * given, and the items placed after the grown one land inside its rect. That is how
			 * the def form's last 9 px came to sit under its own button row (t69's overlap
			 * pair, the same defect this block was written for at 60 px), with the form's rect
			 * equal to its content hint and nothing else to blame. The floor is the content's
			 * own total, raised and never lowered, so the page's scroll area becomes the surface
			 * that absorbs the demand instead of a field going unreadable and a button
			 * unclickable. */
			if (columnWidget) {
				const int need = column->minimumSize().height();
				if (need > columnWidget->minimumHeight())
					columnWidget->setMinimumHeight(need);
			}
		}
	});
}

void OBSBasicSettings::StageEncoderDefForm(int paneIdx)
{
	/* A field's signal, so this runs on the stack of the widget the user just moved. The pane is addressed
	 * by index and its closure is **copied before it is called**: RebuildEncoderPoolPanes clears and
	 * re-fills `encoderPoolPanes_`, and a call parked on a stored element reads its captures out of freed
	 * memory (crash 2026-11-26 06-55-44). */
	if (paneIdx < 0 || size_t(paneIdx) >= encoderPoolPanes_.size())
		return;
	const auto stage = encoderPoolPanes_[size_t(paneIdx)].stageEdits;
	if (!stage)
		return;

	/* The staging writes the **staged** pool, and nothing else: the profile file and the running
	 * application gain a definition when the dialog's Apply commits it. The row and the pane's sentences
	 * restate inside the staging itself (it calls RestateEncoderDefPane), and no surface here rebuilds the
	 * column - that is the rule AGENTS 9.12 exists for. */
	if (!stage(false))
		return;

	encoderPoolPanes_[size_t(paneIdx)].formEdited = true;
	/* The flag that makes Apply write encoders.json, and the button that asks for it. */
	destinationsChanged = true;
	EnableApplyButton(true);

	/* And the cards, which quote this definition in their rendition rows. A rendition the fetch matched onto an
	 * existing definition is named by more than one card, and only the card whose form is under the cursor
	 * restates itself - so the second card goes on printing the picture the definition used to make, which
	 * is the missing "(2160p60)" of 2026-12-19. In place: the deferred pool restatement TouchEncoderPoolPanes
	 * queues is what upgrades to a rebuild when a definition came or went, and nothing here rebuilds the
	 * column whose signal is on the stack (AGENTS 9.12). */
	EncoderPoolPane &staged = encoderPoolPanes_[size_t(paneIdx)];
	const auto selectedDef = [](QListWidget *list) -> std::string {
		if (!list)
			return {};
		if (const QListWidgetItem *item = list->currentItem())
			return item->data(Qt::UserRole).toString().toStdString();
		return {};
	};
	std::string defId = selectedDef(staged.list.data());
	if (defId.empty())
		defId = selectedDef(staged.audioList.data());
	RestateCardsNamingDef(defId);
}

void OBSBasicSettings::RestateEncoderDefPane(int paneIdx, const std::string &id)
{
	if (paneIdx < 0 || size_t(paneIdx) >= encoderPoolPanes_.size())
		return;
	EncoderPoolPane &pane = encoderPoolPanes_[size_t(paneIdx)];

	/* The list row carries the codec, the picture and the rate control's number, so a staged value has to
	 * reach its text or the list contradicts the field beside it - both are EncoderDefCompactLine's output,
	 * the rebuild's and this one's (AGENTS 9.14's one mechanism per computation). The row's **text** is
	 * set, never its widgets: a rebuild here would destroy the form whose signal is on the stack, which is
	 * the defect of 2026-11-24 in a new costume. */
	const EncoderDef *def = destinationEdits.encoderPool().find(id);
	if (def) {
		QListWidget *list = (def->kind == "audio") ? pane.audioList : pane.list;
		if (QListWidgetItem *item = list ? list->currentItem() : nullptr)
			item->setText(EncoderDefCompactLine(*def));
	}

	if (pane.restateForm)
		pane.restateForm();
}

void OBSBasicSettings::ClearEncoderDefFormEdits()
{
	/* Called only after the profile was written. SaveDestinationsSettings returns **before** this when it
	 * refuses (the live shared-group tier), and the panes keep their state on purpose: the edit is still
	 * not in the file, and saying so is the page's job, not the log's (AGENTS 9.14). */
	for (auto &pane : encoderPoolPanes_)
		pane.formEdited = false;
}

void OBSBasicSettings::StagePendingEncoderDefEdits()
{
	/* The dialog's Apply writes the pool from `destinationEdits`, and a def form's widgets are **not** the
	 * pool: their values reach it through the pane's staging. A field's own signal normally got there first
	 * (`StageEncoderDefForm`); this is the net under it, for a value that landed between the last signal
	 * and the press. Before the staging had two callers such an edit was thrown away with no box, no log
	 * line and no refusal - the pane kept showing the new value until the next rebuild, which is what read
	 * as "it snaps back to what it was before" (measured 2026-11-25 on the 1080p60 ladder row: the form's
	 * buffer carried `{"preset":"p7"}`, the dialog's Apply ran, and `encoders.json` stayed
	 * `settings=null`).
	 *
	 * The flag is per pane, and that is the second half of this round's fix: the old `pending` QLabel was
	 * lit on **every** pane by a single edit, so Apply staged a pane nobody had touched and wrote that
	 * form's numbers as a "settings" object onto a definition that had none - freezing values that belong
	 * to the plugin, which `CreateNewEncoderDef` takes care not to do (measured 2026-12-09). */
	/* Collect the closures first, then run them: a staging can replace `encoderPoolPanes_` behind it, and
	 * neither an iteration across that nor a call parked on the stored object survives it - the crash of
	 * 2026-11-26 06-55-44 is exactly that shape. A copy owns its captures, and the loop is over first. */
	std::vector<std::function<bool(bool)>> stages;
	for (auto &pane : encoderPoolPanes_) {
		if (pane.stageEdits && pane.formEdited)
			stages.push_back(pane.stageEdits);
	}

	for (auto &stage : stages)
		stage(true);
}

void OBSBasicSettings::CreateNewEncoderDef(const QString &kind)
{
	EncoderPool &pool = destinationEdits.encoderPool();
	if (!pool.usable()) {
		QMessageBox::critical(this, QTStr("Basic.Settings.Output.EncoderDefs.Title"),
				      QString::fromStdString(pool.loadError()));
		return;
	}

	const bool video = (kind == "video");
	const obs_encoder_type wanted = video ? OBS_ENCODER_VIDEO : OBS_ENCODER_AUDIO;
	/* The software encoder every build has, and the codec the profile's shared stream encoder becomes when
	 * a profile names none (StreamingDestinations::profileStreamEncoder). */
	constexpr const char *x264Id = "obs_x264";

	QStringList codecs;
	size_t idx = 0;
	const char *typeId = nullptr;
	while (obs_enum_encoder_types(idx++, &typeId)) {
		if (obs_get_encoder_type(typeId) != wanted)
			continue;
		codecs << QString::fromUtf8(typeId);
	}

	if (codecs.isEmpty()) {
		QMessageBox::information(this, QTStr("Basic.Settings.Output.EncoderDefs.Title"),
					 QTStr("Basic.Settings.Output.EncoderDefs.NoEncoders"));
		return;
	}

	bool ok = false;
	/* "Add video encoder…" asks for a **name** only: x264 is the answer the page can give itself, so the
	 * codec is not asked for. The chooser stays where it means something - audio has no default codec, and
	 * a video build can be configured without x264 - and the definition the two prompts used to make is
	 * built the same way, so nothing about a hand-picked codec changed. */
	QString codec;
	if (video && codecs.contains(QLatin1String(x264Id))) {
		codec = QLatin1String(x264Id);
	} else {
		codec = QInputDialog::getItem(this, QTStr("Basic.Settings.Output.EncoderDefs.ChooseCodec.Title"),
					      QTStr("Basic.Settings.Output.EncoderDefs.ChooseCodec.Text"), codecs, 0,
					      false, &ok);
		if (!ok || codec.isEmpty())
			return;
	}

	/* The name prompt is prefilled with the codec's word ("x264"), which is the name a definition that
	 * carries the codec's own defaults deserves - and the name the user is free to overwrite. The short word
	 * is this page's naming rule (EncoderShapeCodecWord), the one a card's track row uses for the name it
	 * derives and the one a codec pick keeps it following. */
	QString suggestion = EncoderShapeCodecWord(codec.toStdString());
	QString label = QInputDialog::getText(this, QTStr("Basic.Settings.Output.EncoderDefs.Name.Title"),
					      QTStr("Basic.Settings.Output.EncoderDefs.Name.Text"), QLineEdit::Normal,
					      suggestion, &ok);
	if (!ok)
		return;
	label = label.trimmed();
	if (label.isEmpty())
		label = suggestion;

	/* The def starts with no settings of its own: the plugin's defaults are what it encodes until a
	 * field is edited - pinning today's defaults verbatim would freeze values that belong to the
	 * plugin, and the editor below shows them either way. */
	EncoderDef def;
	def.id = EncoderPool::newId();
	def.label = label.toStdString();
	def.kind = video ? "video" : "audio";
	def.type = codec.toStdString();
	def.origin = "user";
	const std::string created = def.id;

	pool.addDef(std::move(def));
	/* Open the editor at the bottom **on the definition just made**: the pane rebuild restores a selection,
	 * so naming the new def is what puts its form - with the codec's defaults in it - in front of the user
	 * instead of leaving the page on the row that happened to be highlighted before. */
	encoderDefSelectAfterRebuild_ = created;
	RebuildEncoderPoolPanes();
	TouchDestinations();
}

/* The pool's naming rule in one place: the codec's word plus the card it belongs to, numbered when that name
 * is taken. Both card-side creators derive a name the same way and the pane's prompt prefills the same word, so
 * a second copy of this loop is a naming rule free to drift from the first (AGENTS 9.1's one home). */
static QString UniqueDefLabel(EncoderPool &pool, const QString &base)
{
	auto taken = [&pool](const QString &name) {
		for (const EncoderDef &def : pool.defs()) {
			if (QString::fromStdString(def.label) == name)
				return true;
		}
		return false;
	};

	QString label = base;
	for (int n = 2; taken(label); n++)
		label = QStringLiteral("%1 %2").arg(base).arg(n);
	return label;
}

/* A definition the destination card makes for one of its own tracks (the user's call of 2026-11-25). The
 * pane's CreateNewEncoderDef asks a person for a name, because there the list is the definition's home; the
 * card's row is the home here, so the name is derived - the codec's word plus the card's name, numbered when
 * that is taken - and the click goes straight to the fields the user came to set. x264 is the codec the page
 * can answer for itself (the pane's rule: every build has it), and a build configured without it takes the
 * first video encoder installed. The definition starts with no settings of its own, so the plugin's defaults
 * are what it encodes until a field is edited. */
std::string OBSBasicSettings::CreateTrackEncoderDef(const std::string &id)
{
	EncoderPool &pool = destinationEdits.encoderPool();
	if (!pool.usable())
		return std::string();

	const QByteArray x264Id = "obs_x264";
	QString codec;
	if (obs_get_encoder_type(x264Id.constData()) == OBS_ENCODER_VIDEO) {
		codec = QString::fromLatin1(x264Id);
	} else {
		size_t idx = 0;
		const char *typeId = nullptr;
		while (obs_enum_encoder_types(idx++, &typeId)) {
			if (obs_get_encoder_type(typeId) != OBS_ENCODER_VIDEO)
				continue;
			codec = QString::fromUtf8(typeId);
			break;
		}
	}
	if (codec.isEmpty())
		return std::string();

	/* The name the card derives starts from the codec's short word (EncoderShapeCodecWord) - the same word
	 * a codec pick puts there afterwards (EncoderShapeSyncCodecLabel), so the name after a change is the
	 * name the click would have produced. */
	const QString suggestion = EncoderShapeCodecWord(codec.toStdString());

	/* Named for the card it belongs to: the pool's list is shared by every card and by the ladder, and
	 * four entries called "x264" say nothing about which card encodes with which. */
	const StreamingDestination *dest = destinationEdits.find(id);
	const QString base = dest ? QStringLiteral("%1 (%2)").arg(suggestion).arg(QString::fromStdString(dest->name))
				  : suggestion;

	QString label = UniqueDefLabel(pool, base);

	EncoderDef def;
	def.id = EncoderPool::newId();
	def.label = label.toStdString();
	def.kind = "video";
	def.type = codec.toStdString();
	def.origin = "user";
	/* The rule the model states for the encoder this def is seeded from: "a card that takes an
	 * encoder of its own seeds the private def from the profile's stream encoder, so 'own encoder' starts from
	 * what the profile streams with today". The slot this def is made for is that slot, and the cost
	 * line, the encoder object and the pool's rendition key all read this one object - a def seeded with
	 * nothing shows "0 kb/s" on the card and encodes at a default nobody chose (AGENTS 9.14). An alias
	 * of a different codec is not copied: its keys are that codec's vocabulary, and the plugin's own
	 * defaults are the honest start then. */
	if (const auto profile = destinationEdits.profileStreamEncoder();
	    profile && profile->settings.is_object() && profile->type == def.type)
		def.settings = profile->settings;
	const std::string created = def.id;

	pool.addDef(std::move(def));
	/* The pool gained an object, so the page is dirty and the definitions pane restages to show it - the
	 * same pair the card's clone path performs (CloneDefForSlot), because a staged def that no widget
	 * knows about is invisible everywhere else on the page. */
	TouchDestinations();
	return created;
}

/* The codec a card's audio track starts with - the profile's own recording audio encoder, read the way the
 * recorder reads it. [AdvOut]/RecAudioEncoder is what creates the per-mix record encoders
 * (AdvancedOutput.cpp:124 and :850), and the literal "none" stored there means "record with the streaming one":
 * useStreamAudioEncoder is set from exactly that comparison (AdvancedOutput.cpp:134). Taking the two steps in
 * the same order is the engine's rule borrowed rather than a codec this page prefers - a card seeded with
 * another family would name a codec the session never encodes (AGENTS 9.14). With neither key installed, a
 * profile that never opened advanced output, the first audio encoder this build registers keeps the click
 * working. None at all is answered empty and refused by the caller: the pane's rule that audio has no default
 * codec (CreateNewEncoderDef) is a rule about a person choosing a codec, not about a card following a profile. */
static QString card_audio_codec_seed(config_t *config, bool for_recording)
{
	const auto installed_audio = [](const char *id) {
		if (!id || !*id)
			return QString();
		if (obs_get_encoder_type(id) != OBS_ENCODER_AUDIO)
			return QString();
		return QString::fromUtf8(id);
	};

	/* "none" answers empty here, because it is not an encoder id: the next step is the streaming key,
	 * which is what the recorder itself would have used.
	 *
	 * Which of the two keys is asked first is the **consumer's** answer and not a preference: a recording
	 * track asks RecAudioEncoder (AdvancedOutput.cpp:134 is the comparison the recorder itself makes),
	 * while a definition that mirrors a streaming track asks AudioEncoder first, because that is the codec
	 * the session encodes the mix with - a row naming another family would describe an encode that never
	 * runs (AGENTS 9.14). The other key stays the fallback for a profile that wrote only one of them. */
	const char *first = for_recording ? "RecAudioEncoder" : "AudioEncoder";
	const char *second = for_recording ? "AudioEncoder" : "RecAudioEncoder";
	if (QString seed = installed_audio(config_get_string(config, "AdvOut", first)); !seed.isEmpty())
		return seed;
	if (QString seed = installed_audio(config_get_string(config, "AdvOut", second)); !seed.isEmpty())
		return seed;

	size_t idx = 0;
	const char *typeId = nullptr;
	while (obs_enum_encoder_types(idx++, &typeId)) {
		if (obs_get_encoder_type(typeId) == OBS_ENCODER_AUDIO)
			return QString::fromUtf8(typeId);
	}
	return QString();
}

/* The VBR half of a profile audio track, decided exactly where the engine decides it:
 * AdvancedOutput.cpp's AdvTrackVBRActive - the mode key, and the one codec that has the two properties the
 * mode means. Repeated rather than exported because the consumer here is a **display** value: a definition
 * seeded with `vbr` on a build without CoreAudio_AAC would offer a control its plugin never reads, and the
 * pane would state a rate control the encoder ignores (AGENTS 9.20). */
static bool profileTrackVbrActive(config_t *config, int mix)
{
	if (!config || mix < 1 || mix > 6)
		return false;

	const std::string key = "Track" + std::to_string(mix) + "BitrateMode";
	/* NULL is the answer for a profile that never opened advanced output (config_get_value hands out its
	 * empty item, whose str is null) - the engine's own AdvTrackVBRActive reads it unguarded because it runs
	 * behind a handler that has already written the section, and this function runs the moment the dialog
	 * opens, which is a state no profile file need ever have reached. */
	const char *mode = config_get_string(config, "AdvOut", key.c_str());
	if (!mode || strcmp(mode, "VBR") != 0)
		return false;

	return EncoderAvailable("CoreAudio_AAC");
}

/* The number a mirrored track is encoded at, written into the definition's settings the way the session
 * writes it onto the encoder that carries the mix (AdvancedOutput.cpp's UpdateAudioSettings): the VBR pair for
 * a CoreAudio track the profile set to VBR, the codec-clamped bitrate for everything else. Without it a
 * seeded row shows no rate at all and, once a card names it, encodes at a plugin default nobody chose
 * (AGENTS 9.14: a number the page states is a number the encoder was given). */
static void seedProfileTrackAudioSettings(EncoderDef &def, config_t *config, int mix)
{
	if (!config)
		return;

	if (profileTrackVbrActive(config, mix) && def.type == "CoreAudio_AAC") {
		const std::string key = "Track" + std::to_string(mix) + "QualityTarget";
		int quality = (int)config_get_int(config, "AdvOut", key.c_str());
		if (quality < 0)
			quality = 0;
		if (quality > 127)
			quality = 127;
		def.settings["vbr"] = true;
		def.settings["quality_target"] = quality;
		return;
	}

	/* A lossless codec has no bitrate to be given: its create path hands the context bit_rate = 0 and
	 * FFmpeg derives the rate from the samples, so the profile's Track<N>Bitrate would put a rate on a
	 * row whose form shows no bitrate row and whose encoder discards the number (AGENTS 9.14: a number
	 * the page states is a number the encoder was given; 9.2: a field nothing consumes is a field that
	 * must not be built). The one answer comes from the codec, through the same read the form obeys. */
	if (!EncoderPool::audioEncoderHasBitrate(def.type.c_str())) {
		if (def.settings.is_object())
			def.settings.erase("bitrate");
		return;
	}

	def.settings["bitrate"] = ProfileTrackAudioBitrate(config, size_t(mix - 1), def.type.c_str());
}

std::string OBSBasicSettings::CreateTrackAudioDef(int mix, uint32_t channels, const QString &nameBase, bool vod,
						  bool profileTrack, bool touch)
{
	EncoderPool &pool = destinationEdits.encoderPool();
	if (!pool.usable())
		return std::string();
	if (mix < 1) {
		blog(LOG_WARNING,
		     "audio track: a definition was asked for with no mix named (mix %d) - nothing was created", mix);
		return std::string();
	}

	/* The codec the **consumer** encodes with: the recorder's own key for a recording track, the streaming
	 * key for a definition that mirrors a streaming track (card_audio_codec_seed states why the order is
	 * the consumer's and not a preference). */
	const QString codec = card_audio_codec_seed(main->Config(), !profileTrack);
	if (codec.isEmpty()) {
		blog(LOG_WARNING, "audio track: this build registers no audio encoder, so no definition could be made");
		return std::string();
	}

	const std::string codec_id = codec.toStdString();

	/* Reuse what already **is** this track - same codec, same channel count, same mix, and the same side of
	 * the live/VOD pair. The mix is content and not a label: a definition of another mix records a different
	 * sound and may never be folded onto this one (AGENTS 9.16), which is the exact opposite of the bug this
	 * function replaces, where the card borrowed "the first audio def" whatever mix that def named. The same
	 * test is what makes the second identical card free: two tracks both wanting "AAC, unset channels, mix 1"
	 * take one object and cost one encoder, while two tracks on mix 1 and mix 2 take two - and a card's live
	 * track and its VOD copy, which are two tracks of one connection, never collapse onto one (§9.13). */
	for (const EncoderDef &def : pool.defs()) {
		if (def.kind == "audio" && def.type == codec_id && def.channels == channels && def.trackId == mix &&
		    def.vod == vod) {
			/* Spoken at debug, because this is the answer of every dialog open after the first: the
			 * auto-population asks for a mix that is already in the list, and a list of info lines
			 * saying "nothing changed" is the noise the log's rules reject (§9.16). */
			blog(LOG_DEBUG, "audio track: definition '%s' already covers mix %d (%s%s) - reused",
			     def.label.c_str(), mix, codec_id.c_str(), vod ? ", VOD copy" : "");
			return def.id;
		}
	}

	const QString word = EncoderShapeCodecWord(codec_id);
	/* A mirrored track is named by the profile: [AdvOut] Track<N>Name is also the name the engine gives the
	 * encoder object that carries the mix (AdvancedOutput.cpp's UpdateAudioSettings), so the row and the
	 * stats table say one thing about one encode. A hand-made track keeps the codec's word and the card it
	 * belongs to, which is what separates four rows called AAC. */
	const QString base = profileTrack
				     ? (nameBase.isEmpty() ? QStringLiteral("Track %1").arg(mix) : nameBase)
				     : (nameBase.isEmpty() ? word : QStringLiteral("%1 (%2)").arg(word).arg(nameBase));

	EncoderDef def;
	def.id = EncoderPool::newId();
	def.label = UniqueDefLabel(pool, base).toStdString();
	def.kind = "audio";
	def.type = codec_id;
	/* "profile-track" is the pane's own tag and the reason the row is not deletable: a definition that
	 * mirrors a track the session encodes is not an entry the cleanup sheet may offer away, whatever its
	 * slot list says (EncoderDefReasonsFor, and the same class of lie the "unused" badge once told). */
	def.origin = profileTrack ? "profile-track" : "user";
	def.trackId = mix;
	def.channels = channels;
	def.vod = vod;
	if (profileTrack)
		seedProfileTrackAudioSettings(def, main->Config(), mix);
	/* No settings of its own otherwise: the plugin's defaults are what it encodes until a field is edited -
	 * the pane's rule (CreateNewEncoderDef), and the reason a CoreAudio form opens on the codec's real
	 * defaults instead of a frozen copy of today's. Unlike the video creator there is nothing to seed from
	 * for a hand-made track: the profile's per-mix numbers belong to a track the user did not ask to mirror,
	 * and copying them would freeze today's value behind a field the user has not touched (§9.20: a
	 * registered default is also a display). */
	const std::string created = def.id;
	const std::string label = def.label;

	pool.addDef(std::move(def));
	/* The row's number is spoken for on the way in: a track that silently recorded the wrong mix is the
	 * failure this function exists to prevent, and the log is where a session is read afterwards. */
	blog(LOG_INFO, "audio track: created definition '%s' (%s) for mix %d%s", label.c_str(), codec_id.c_str(), mix,
	     vod ? " as its VOD copy" : "");
	/* The pool gained an object, so the panes restage and the page is dirty: Apply writes encoders.json,
	 * and nothing here touches a recording that is already running (AGENTS 9.1 - staged until Apply). A
	 * caller that fills the list in one pass takes the restatement itself (§9.12), so a row per mix is not a
	 * rebuild per mix. */
	if (touch)
		TouchDestinations();
	return created;
}

/* The name a mirrored track carries: the profile's own [AdvOut] Track<N>Name, which is also the name the
 * engine gives the encoder object that carries the mix (AdvancedOutput.cpp's UpdateAudioSettings) - so the
 * pane's row, the stats table and the log name one encode with one word. A track the profile never named keeps
 * the page's word for it, and a copy says it is a copy, because the two rows of one mix must not read alike
 * (§9.13: a live track and its VOD copy are two tracks on the wire). */
static QString profileTrackAudioLabel(config_t *config, int mix, bool vod)
{
	const std::string key = "Track" + std::to_string(mix) + "Name";
	QString name = QString::fromUtf8(config_get_string(config, "AdvOut", key.c_str())).trimmed();
	if (name.isEmpty())
		name = QTStr(("Basic.Settings.Output.Adv.Audio.Track" + std::to_string(mix)).c_str());
	if (name.isEmpty())
		name = QStringLiteral("Track %1").arg(mix);
	return vod ? QStringLiteral("%1 (VOD)").arg(name) : name;
}

/* Put the Audio tracks list on the map: the pane split into two lists on 2026-12-09 and the audio half stayed
 * empty, because nothing ever created an audio definition for the tracks a session already encodes - a person
 * opening it saw "0 audio" under a connection carrying two. The rule the user asked for is the pool's own:
 * every track that runs has a definition, and a track two destinations upload is one definition, not two
 * encoders (§9.16).
 *
 * What is seeded is therefore decided by the **wire**: the mixes the enabled destinations' audio lists answer
 * with (StreamingDestinations::audioTrackMixes - the same read the cost line and the track count use), plus the
 * VOD copies those cards ask for. A mix nobody uploads gets no row: a definition the session never encodes is
 * the "unused" badge wearing a new name.
 *
 * It stages and never writes, so a dialog that is cancelled costs the profile nothing (§9.1), and it is
 * idempotent through the creator's own reuse test, which is what lets it run on every page load and on every
 * destination created. */
void OBSBasicSettings::SeedAudioTrackDefs(bool touch)
{
	EncoderPool &pool = destinationEdits.encoderPool();
	if (!pool.usable()) {
		/* A pool that failed to parse is already reported by its load error under the summary line, and
		 * editing into it would have Apply write a file over the state the user was just told not to
		 * trust (§9.1). Nothing is seeded and nothing is saved. */
		return;
	}

	std::vector<int> live, copies;
	const auto add_once = [](std::vector<int> &list, int mix) {
		if (mix >= 1 && mix <= 6 && std::find(list.begin(), list.end(), mix) == list.end())
			list.push_back(mix);
	};

	for (const StreamingDestination &dest : destinationEdits.destinations()) {
		if (!dest.enabled)
			continue;
		for (int mix : destinationEdits.audioTrackMixes(dest.id))
			add_once(live, mix);
		add_once(copies, destinationEdits.vodTrackMixerIdx(dest.id));
	}

	if (live.empty() && copies.empty()) {
		blog(LOG_DEBUG, "audio tracks: no enabled destination uploads a mix - the list was left as it is");
		return;
	}
	std::sort(live.begin(), live.end());
	std::sort(copies.begin(), copies.end());

	const size_t before = pool.defs().size();
	for (int mix : live)
		CreateTrackAudioDef(mix, 0, profileTrackAudioLabel(main->Config(), mix, false), false, true, false);
	for (int mix : copies)
		CreateTrackAudioDef(mix, 0, profileTrackAudioLabel(main->Config(), mix, true), true, true, false);
	const size_t added = pool.defs().size() - before;

	if (added == 0)
		return; // every mix already had its definition - the state of every dialog open after the first

	const auto join = [](const std::vector<int> &list) {
		std::string text;
		for (int mix : list) {
			if (!text.empty())
				text += ", ";
			text += std::to_string(mix);
		}
		return text;
	};
	std::string detail = "live " + (live.empty() ? std::string("none") : join(live));
	if (!copies.empty())
		detail += ", VOD copy " + join(copies);

	/* One line, and only when the list actually grew: the pane is opened many times a session, and a
	 * paragraph each time is the noise the log's rules reject (§9.16). The per-definition creation lines
	 * are the detail, and they are already in the log at info. */
	blog(LOG_INFO,
	     "audio tracks: %zu definition(s) added for the mixes the session uploads (%s) - staged, Apply commits",
	     added, detail.c_str());

	if (touch)
		TouchDestinations();
}

/* The codec a recording card's new video track starts with - the codec the recorder itself will encode with, asked
 * of the one resolver that answers that question (OBSBasicSettings::primaryRecorderCodecId), with the ini keys behind
 * it for a profile the migration has not run on. The literal "none" means "record with the streaming
 * one": useStreamEncoder is set from exactly that comparison (AdvancedOutput.cpp:133), so the second step is
 * [AdvOut]/Encoder and not a guess. Walking the engine's own two steps is the rule card_audio_codec_seed follows
 * for sound; a track seeded with another family would name a codec the session never encodes (§9.14). A profile
 * that never opened advanced output has neither key usable, and the first video encoder this build registers
 * keeps the click working. */
static QString card_video_codec_seed(config_t *config, const QString &recorderCodec)
{
	const auto installed_video = [](const char *id) {
		if (!id || !*id)
			return QString();
		if (obs_get_encoder_type(id) != OBS_ENCODER_VIDEO)
			return QString();
		return QString::fromUtf8(id);
	};

	/* The recorder's own codec first, asked of the staged model: the profile's recording encoder now lives in a
	 * definition rather than in [AdvOut] RecEncoder, so the key read below answers OBS's "none" default for the
	 * profiles round 150 migrated, and a track seeded from it would have started on the stream's codec - a
	 * different bitstream than the one that gets recorded. installed_video() still judges the answer, because a
	 * definition can name a codec this build does not register (§9.14: one precedence for the seed and for the
	 * card's sentence - OBSBasicSettings::primaryRecorderCodecId). */
	if (QString seed = installed_video(recorderCodec.toUtf8().constData()); !seed.isEmpty())
		return seed;

	/* "none" answers empty here, because it is not an encoder id: the next step is the streaming encoder,
	 * which is what the recorder itself would have used. */
	if (QString seed = installed_video(config_get_string(config, "AdvOut", "RecEncoder")); !seed.isEmpty())
		return seed;
	if (QString seed = installed_video(config_get_string(config, "AdvOut", "Encoder")); !seed.isEmpty())
		return seed;

	size_t idx = 0;
	const char *typeId = nullptr;
	while (obs_enum_encoder_types(idx++, &typeId)) {
		if (obs_get_encoder_type(typeId) == OBS_ENCODER_VIDEO)
			return QString::fromUtf8(typeId);
	}
	return QString();
}

std::string OBSBasicSettings::CreateTrackRecordingVideoDef(const QString &nameBase)
{
	EncoderPool &pool = destinationEdits.encoderPool();
	if (!pool.usable())
		return std::string();

	const QString codec = card_video_codec_seed(main->Config(), QString::fromStdString(primaryRecorderCodecId()));
	if (codec.isEmpty()) {
		blog(LOG_WARNING,
		     "recording video track: this build registers no video encoder, so no definition could be made");
		return std::string();
	}
	const std::string codec_id = codec.toStdString();

	/* Named for the card it belongs to, for the reason the streaming creator states: the pool's list is
	 * shared by every card, and four entries called "x264" say nothing about which recording encodes with
	 * which. */
	const QString word = EncoderShapeCodecWord(codec_id);
	const QString base = nameBase.isEmpty() ? word : QStringLiteral("%1 (%2)").arg(word).arg(nameBase);

	EncoderDef def;
	def.id = EncoderPool::newId();
	def.label = UniqueDefLabel(pool, base).toStdString();
	def.kind = "video";
	def.type = codec_id;
	def.origin = "user";
	/* Seed from the profile's shared encode only when this track IS that encode's codec: the keys of another
	 * codec are not this plugin's vocabulary, and a frozen copy of them shows a bitrate the encoder never
	 * reads. That is also the case that matters - [AdvOut]/RecEncoder "none" means the recorder shares the
	 * streaming encoder, so that encoder is what this recording really encodes with. Nothing to seed from means
	 * the plugin's defaults, which the definitions pane edits like any other field (§9.14: the honest start,
	 * not a number this page invented). */
	if (const auto profile = destinationEdits.profileStreamEncoder();
	    profile && profile->settings.is_object() && profile->type == def.type)
		def.settings = profile->settings;
	const std::string created = def.id;
	const std::string label = def.label;

	pool.addDef(std::move(def));
	blog(LOG_INFO, "recording video track: created definition '%s' (%s) for this card", label.c_str(),
	     codec_id.c_str());
	/* The pool gained an object, so the panes restage and the page is dirty: Apply writes encoders.json
	 * (AGENTS 9.1 - staged until Apply), and the card's own restatement is the caller's. */
	TouchDestinations();
	return created;
}

void OBSBasicSettings::RenameSelectedEncoderDef(EncoderPoolPane &pane)
{
	const std::string id = SelectedEncoderDefId(pane);
	if (id.empty())
		return;
	const EncoderDef *def = destinationEdits.encoderPool().find(id);
	if (!def)
		return;

	bool ok = false;
	QString label = QInputDialog::getText(this, QTStr("Basic.Settings.Output.EncoderDefs.Name.Title"),
					      QTStr("Basic.Settings.Output.EncoderDefs.Name.Text"), QLineEdit::Normal,
					      QString::fromStdString(def->label), &ok);
	if (!ok)
		return;
	label = label.trimmed();
	if (label.isEmpty())
		return;

	nlohmann::ordered_json raw = def->raw.is_object() ? def->raw : nlohmann::ordered_json::object();
	raw["label"] = label.toStdString();
	destinationEdits.encoderPool().replaceDefRaw(id, std::move(raw));
	RebuildEncoderPoolPanes();
	TouchDestinations();
}

void OBSBasicSettings::DuplicateSelectedEncoderDef(EncoderPoolPane &pane, bool deferred)
{
	const std::string id = SelectedEncoderDefId(pane);
	if (id.empty())
		return;
	std::string newId;
	if (!destinationEdits.encoderPool().cloneDef(id, &newId))
		return;

	/* `deferred` is set when the caller is the detail column's own "Make a copy" button: that button is a
	 * widget of the column the rebuild tears down, so the pass rides the next event-loop turn
	 * (TouchDestinations) instead of running over the sender's own clicked() emission. The header row's
	 * "Make a copy" is built once, outside the column, and restages immediately. */
	if (deferred) {
		TouchDestinations();
	} else {
		RebuildEncoderPoolPanes();
		TouchDestinations();
	}
}

void OBSBasicSettings::DeleteSelectedEncoderDef(EncoderPoolPane &pane, bool deferred)
{
	const std::string id = SelectedEncoderDefId(pane);
	if (id.empty())
		return;
	const EncoderDef *def = destinationEdits.encoderPool().find(id);
	if (!def)
		return;

	const int recorderSlots = recordingTrackRefCount(id);
	if (!destinationEdits.defUsage(id).empty() || recorderSlots > 0) {
		QStringList lines;
		for (const auto &use : destinationEdits.defUsage(id))
			lines << QTStr("Basic.Settings.Stream.Destinations.Encoder.Def.Usage.Line")
					 .arg(destinationName(destinationEdits, use.destId))
					 .arg(use.video
						      ? QTStr("Basic.Settings.Stream.Destinations.Encoder.Def.Usage.Video")
						      : QTStr("Basic.Settings.Stream.Destinations.Encoder.Def.Usage.Audio"))
					 .arg(use.slot + 1);
		if (recorderSlots > 0)
			lines << QTStr("Basic.Settings.Output.EncoderDefs.Recorder");

		QMessageBox box(this);
		box.setIcon(QMessageBox::Warning);
		box.setWindowTitle(QTStr("Basic.Settings.Stream.Destinations.Encoder.Def.Usage.Title"));
		box.setText(QTStr("Basic.Settings.Stream.Destinations.Encoder.Def.Usage.Text")
				    .arg(defDisplayName(*def))
				    .arg(QString::fromStdString(def->type)));
		box.setInformativeText(lines.join(QStringLiteral("\n")));
		box.exec();
		return;
	}

	if (QMessageBox::question(this, QTStr("Basic.Settings.Output.EncoderDefs.Title"),
				  QTStr("Basic.Settings.Output.EncoderDefs.Delete.Confirm").arg(defDisplayName(*def)),
				  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
		return;

	destinationEdits.encoderPool().removeDef(id);
	/* The definition is out of the pool, so it has to be out of every card's video list as well: a
	 * ladder-backed card's entry is not a track (AGENTS 9.13), and leaving it behind would dangle an id at
	 * a definition that no longer exists - a slot that opens nothing, and one the plain branch refuses. */
	destinationEdits.purgeDefFromVideoRefs(id);
	/* See DuplicateSelectedEncoderDef: the detail column's "Delete" is a widget of the column this rebuilds. */
	if (deferred) {
		TouchDestinations();
	} else {
		RebuildEncoderPoolPanes();
		TouchDestinations();
	}
}

/* The "Clean up unused" sheet, inline in this pane's detail column: the candidates, and every definition it
 * will NOT delete with the reason for each. The old shape was a modal that listed only the names it was about
 * to remove - on a profile with a live provider ladder that list was the ladder's own rows, because a ladder
 * mirror names no slot. Nothing here writes a file: the deletions are staged into destinationEdits, and Apply
 * is what writes encoders.json (so Cancel in the dialog leaves the pool on disk untouched). */
void OBSBasicSettings::CleanUpUnusedEncoderDefs(EncoderPoolPane &pane)
{
	const EncoderPool &pool = destinationEdits.encoderPool();
	if (!pool.usable()) {
		QMessageBox::critical(this, QTStr("Basic.Settings.Output.EncoderDefs.Title"),
				      QString::fromStdString(pool.loadError()));
		return;
	}

	/* One eligibility answer for the sheet, the row and the Delete button: EncoderDefReasonsFor. A provider
	 * row belongs to its card's ladder, a named slot is a wire position, the recorder's pick is a reference
	 * file - all three are kept, and the sheet says so. */
	std::vector<std::string> unused;
	QStringList keeps;
	for (const auto &def : pool.defs()) {
		const auto reasons = EncoderDefReasonsFor(def);
		if (reasons.deletable) {
			unused.push_back(def.id);
			continue;
		}
		const QString why = EncoderDefKeepReason(reasons);
		if (!why.isEmpty())
			keeps << QStringLiteral("· ") + defDisplayName(def) + QStringLiteral(" - ") + why;
	}

	auto *sheet = new QWidget;
	sheet->setObjectName("encoderDefsCleanup");
	auto *sheetLayout = new QVBoxLayout(sheet);
	sheetLayout->setContentsMargins(6, 6, 6, 6);
	sheetLayout->setSpacing(4);

	auto *title = new QLabel(
		unused.empty() ? QTStr("Basic.Settings.Output.EncoderDefs.CleanUp.None")
			       : (unused.size() == 1 ? QTStr("Basic.Settings.Output.EncoderDefs.CleanUp.Title.One")
						     : QTStr("Basic.Settings.Output.EncoderDefs.CleanUp.Title")
							       .arg(static_cast<long long>(unused.size()))));
	title->setObjectName("encoderDefsCleanupTitle");
	title->setWordWrap(true);
	sheetLayout->addWidget(title);

	QStringList candidates;
	for (const std::string &id : unused) {
		const EncoderDef *def = pool.find(id);
		candidates << QStringLiteral("· ") + (def ? defDisplayName(*def) : QString::fromStdString(id));
	}
	auto *cand = new QLabel(candidates.join(QStringLiteral("\n")));
	cand->setObjectName("encoderDefsCleanupCandidates");
	cand->setWordWrap(true);
	sheetLayout->addWidget(cand);

	/* The keep list is the half that makes "zero deletions offered" an answer: a ladder mirror, the profile
	 * alias, the recorder's def and a disabled card's slots are each named with their own reason. */
	if (!keeps.isEmpty()) {
		auto *keepHead = new QLabel(QTStr("Basic.Settings.Output.EncoderDefs.CleanUp.KeepTitle"));
		keepHead->setObjectName("encoderDefsCleanupKeepTitle");
		keepHead->setWordWrap(true);
		sheetLayout->addWidget(keepHead);

		auto *keep = new QLabel(keeps.join(QStringLiteral("\n")));
		keep->setObjectName("encoderDefsCleanupKeep");
		keep->setWordWrap(true);
		sheetLayout->addWidget(keep);
	}

	auto *note = new QLabel(QTStr("Basic.Settings.Output.EncoderDefs.CleanUp.Note"));
	note->setObjectName("encoderDefsCleanupNote");
	note->setWordWrap(true);
	sheetLayout->addWidget(note);

	if (!unused.empty()) {
		auto *buttons = new QHBoxLayout;
		auto *stage = new QPushButton(QTStr("Basic.Settings.Output.EncoderDefs.CleanUp.Stage"));
		stage->setObjectName("encoderDefsCleanupStage");
		auto *cancel = new QPushButton(QTStr("Basic.Settings.Output.EncoderDefs.CleanUp.Cancel"));
		cancel->setObjectName("encoderDefsCleanupCancel");
		buttons->addWidget(stage);
		buttons->addWidget(cancel);
		buttons->addStretch(1);
		sheetLayout->addLayout(buttons);

		const std::vector<std::string> doomed = unused;
		connect(stage, &QPushButton::clicked, this, [this, doomed] {
			EncoderPool &poolEdits = destinationEdits.encoderPool();
			bool recorderTouched = false;
			for (const std::string &id : doomed) {
				poolEdits.removeDef(id);
				/* The same rule as the pane's Delete: a card that named this definition in its video list
				 * must stop naming it, or its reference file dangles (AGENTS 9.13). */
				destinationEdits.purgeDefFromVideoRefs(id);
				/* A def the recorder named loses that reference too, or recording_encoder.json
				 * points at a definition that no longer exists. */
				auto strip = [&recorderTouched, id](std::vector<std::string> &list) {
					for (size_t i = 0; i < list.size(); i++) {
						if (list[i] != id)
							continue;
						list.erase(list.begin() + static_cast<long>(i));
						recorderTouched = true;
						break;
					}
				};
				strip(recordingEncoderRefs.video);
				strip(recordingEncoderRefs.audio);
			}

			/* The sheet and its two buttons are widgets of the detail column, so nothing here may rebuild
			 * that column synchronously: TouchDestinations schedules the pass on the next event-loop turn,
			 * after this clicked() emission has unwound. */
			if (recorderTouched)
				OutputsChanged();
			TouchDestinations();
		});

		QPointer<QWidget> shown = sheet;
		connect(cancel, &QPushButton::clicked, this, [shown] {
			if (shown)
				RemoveWidgetForDeletion(shown);
		});
	}

	/* The sheet lands above the detail column's stretch, so the list and the fields of the row the user
	 * selected stay exactly where they were. */
	if (pane.detailLayout)
		pane.detailLayout->insertWidget(pane.detailLayout->count() - 1, sheet);
}

bool OBSBasicSettings::AskEncoderDefFanOut(const EncoderDef &def)
{
	const auto use = destinationEdits.encoderUse(def.id);
	const int recorderSlots = recordingTrackRefCount(def.id);
	if (use.slotCount == 0 && recorderSlots == 0)
		return true;

	QStringList consumers;
	for (const auto &u : destinationEdits.defUsage(def.id))
		consumers << destinationName(destinationEdits, u.destId);
	if (recorderSlots > 0)
		consumers << QTStr("Basic.Settings.Output.EncoderDefs.Recorder");

	QMessageBox box(this);
	box.setIcon(QMessageBox::Question);
	box.setWindowTitle(QTStr("Basic.Settings.Stream.Destinations.Encoder.Offer.Title"));
	box.setText(QTStr("Basic.Settings.Stream.Destinations.Encoder.Offer.Text")
			    .arg(defDisplayName(def))
			    .arg(QString::fromStdString(def.type))
			    .arg(consumers.join(QStringLiteral(", "))));
	QPushButton *changeAll = box.addButton(QTStr("Basic.Settings.Stream.Destinations.Encoder.Offer.ChangeAll"),
					       QMessageBox::AcceptRole);
	box.addButton(QMessageBox::Cancel);
	box.exec();
	return box.clickedButton() == changeAll;
}

/* B12's SetupRecordingEncoderSection and RebuildRecordingEncoderSection retired here with round 123: the pair of
 * single-slot pickers they built could stage at most one def per kind, so the page could not express a second
 * track for any recording, and the Recordings page (OBSBasicSettings_Recordings.cpp) is their replacement. The
 * writer below stays - recording 1's reference file has one home, and the card fills it with a list. */
void OBSBasicSettings::SaveRecordingEncoderRefs()
{
	const std::filesystem::path profileDir = main->GetCurrentProfile().path;

	if (recordingEncoderRefs.video.empty() && recordingEncoderRefs.audio.empty()) {
		/* No reference: the recorder follows the legacy recordEncoder.json shape again, and the file
		 * goes away with it - a leftover empty file would be a claim the UI does not make. */
		EncoderPool::removeRefsFile(profileDir, recordingRefsFile);
		return;
	}

	if (!EncoderPool::saveRefs(profileDir, recordingRefsFile, recordingEncoderRefs))
		blog(LOG_WARNING, "Failed to write %s", recordingRefsFile);
}
