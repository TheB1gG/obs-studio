#pragma once

/* The shared building blocks of the settings dialog's card pages.
 *
 * These moved out of OBSBasicSettings_Destinations.cpp when the Recording tab gained its multi-recording cards.
 * The mock for that page (scratch/ui-mock/multi-recording-cards-notes.md §2) asks for **one section class**, and a
 * second copy of this one would have been a second implementation of the rule AGENTS 9.19 pins: an initial widget
 * state is not a transition, so `applyOpen` writes the arrow *and* the body, from the constructor and from every
 * setter. Two copies of that class is two chances for one of them to forget the body - which is the bug 9.19 was
 * written from, measured on the Streaming tab on 2026-12-01.
 *
 * None of them declares a signal or a slot, so none needs Q_OBJECT or moc, and every member is defined in-class
 * (implicitly inline) - the header can be included by more than one translation unit. */

#include <QFrame>
#include <QLabel>
#include <QHBoxLayout>
#include <QResizeEvent>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

/* A one-line label that survives a narrow dialog. The summary lines carry everything a closed block knows,
 * and they are longer than the settings dialog can be made: left alone, the label's size hint becomes the
 * minimum width of the row, which pushes the whole Output tab past its own viewport - the tab grows a
 * horizontal scrollbar and the text is cut mid-glyph anyway. This one takes the width it is handed and
 * elides the tail, and keeps the whole line in its tooltip so nothing is lost.
 *
 * The size policy is the part that is easy to get wrong: a QLabel in a box layout keeps its size hint as a
 * minimum unless the policy tells the layout otherwise, and setTextInteractionFlags() replaces the policy -
 * so both are set here, and callers that set interaction flags afterwards must set the policy again. */
class ElidedLabel : public QLabel {
public:
	explicit ElidedLabel(const QString &text = QString(), QWidget *parent = nullptr) : QLabel(parent)
	{
		/* Ignored: the layout decides the width, the label's own hint does not get a vote. Paired with a
		 * stretch factor at the call site, that is the "take what is left" line the mock draws. */
		setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
		setMinimumWidth(0);
		setFullText(text);
	}

	void setFullText(const QString &text)
	{
		full_ = text;
		/* The tooltip is the un-elided line by the definition of this class, so it has to follow the text
		 * every time: a section header line is re-stated whenever the user changes what it describes, and a
		 * tooltip that was only set once would then go on describing the old value. */
		setToolTip(full_);
		/* Start from the whole line; resizeEvent elides it once the layout has handed over a width. */
		QLabel::setText(full_);
	}

	/* Where the dots go when the line does not fit. The destination line ends with the bitrate, which is the
	 * one number worth comparing between destinations, so that line elides in the middle instead. */
	void setElideMode(Qt::TextElideMode mode)
	{
		elide_ = mode;
		relabel();
	}

protected:
	void resizeEvent(QResizeEvent *event) override
	{
		QLabel::resizeEvent(event);
		relabel();
	}

private:
	void relabel()
	{
		/* setText() invalidates the layout, which can come straight back around to resizeEvent. */
		if (relabelling_)
			return;
		relabelling_ = true;
		const int available = qMax(0, width());
		const QString shown = fontMetrics().horizontalAdvance(full_) <= available
					      ? full_
					      : fontMetrics().elidedText(full_, elide_, available);
		if (shown != QLabel::text())
			QLabel::setText(shown);
		relabelling_ = false;
	}

	QString full_;
	Qt::TextElideMode elide_ = Qt::ElideRight;
	bool relabelling_ = false;
};

/* A titled, collapsible part of a card - the shape the mocks use for their sections. The header line
 * carries a one-liner summarising what is inside, so a collapsed block still answers the question the section
 * is about, which is what makes the whole list scannable.
 *
 * A section starts **shut** (round 119): the card's own chevron is what decides how much the card shows, and it
 * opens only the sections a card is about. That is only honest because every section keeps its answer in the
 * summary line outside the body, and it is only reachable because a section's toggle is named per card
 * (`destUploadToggle_a`, `recVideoToggle_2` and friends): a shut section nobody can address is a section with no
 * way in - the probe cannot open it and a case cannot address it (AGENTS 8 rule 4), which is the failure this class
 * exists not to allow. The name is therefore part of the contract, so the compiler asks for it; the body's and the
 * title label's names are derived from it (`destUploadToggle_a` -> `destUploadBody_a`, `destUploadTitle_a`) - the
 * body because a section's state is only honest when the arrow and the rows agree (AGENTS 9.19), the title because
 * the header's wording is the one thing a folded section still says out loud. */
class CardSection : public QFrame {
public:
	explicit CardSection(const QString &title, const QString &toggleName, QWidget *parent = nullptr)
		: QFrame(parent)
	{
		/* The line the card that owns this section wears, one level deeper. The destination blocks are
		 * `QFrame::StyledPanel` + `QFrame::Plain` (`destinationBlock`,
		 * OBSBasicSettings_Destinations.cpp), and this takes **the same pair** rather than inventing a
		 * second weight, so one theme restyle moves the card and its sections together (AGENTS 9.14's one
		 * mechanism). Without it a section is divided from the one above by 6 px and a bold word only, and
		 * an opened card reads as one long form - the same complaint the card's own frame answers one
		 * level up. */
		setFrameShape(QFrame::StyledPanel);
		setFrameShadow(QFrame::Plain);

		auto layout = new QVBoxLayout(this);
		layout_ = layout;
		/* 4 px inside the line, so the chevron and the title do not sit on the border. The frame's own
		 * width is already out of `contentsRect()` (QFrame adjusts it), which is what lets the layout stay
		 * responsible for the gap and nothing else. */
		layout->setContentsMargins(4, 3, 4, 3);
		layout->setSpacing(3);

		auto header = new QHBoxLayout;
		header->setContentsMargins(0, 0, 0, 0);
		headerLayout_ = header;

		toggle_ = new QToolButton(this);
		toggle_->setObjectName(toggleName);
		toggle_->setCheckable(true);
		/* Shut is the default: an opened card shows the sections it is about and nothing else, so a
		 * section that wants to be seen says so by being one of those, not by being built open. The
		 * chevron's own arrow carries the state, and the summary line keeps answering the section's
		 * question from here. */
		toggle_->setChecked(false);
		toggle_->setAutoRaise(true);
		toggle_->setArrowType(Qt::RightArrow);

		auto label = new QLabel(title, this);
		/* Named from the chevron it sits beside (`destGoLiveToggle_a` -> `destGoLiveTitle_a`), for the one
		 * reason the body is named too: the header's wording is what the user reads the block by, and it
		 * lives HERE, not on the toggle - which is arrow-only, so `label:` on the chevron answers
		 * "(no text: a QToolButton shows no text of its own)" and scores nothing (AGENTS 8 rule 2). An
		 * unnamed label is an ungateable promise: the rename of 2026-12-07 ("GoLive API" -> "GoLive API
		 * settings") had no channel to be asserted on until this line existed (AGENTS 8 rule 4). */
		QString titleName = toggleName;
		titleName.replace("Toggle", "Title");
		label->setObjectName(titleName);
		QFont bold = label->font();
		bold.setBold(true);
		label->setFont(bold);

		summary_ = new ElidedLabel(QString(), this);
		summary_->setTextInteractionFlags(Qt::TextSelectableByMouse);
		summary_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

		header->addWidget(toggle_);
		header->addWidget(label);
		header->addWidget(summary_, 1);
		layout->addLayout(header);

		body_ = new QWidget(this);
		/* Named from the chevron it answers for (`destUploadToggle_a` -> `destUploadBody_a`), so a case can
		 * ask the section the one question AGENTS 9.19 pins: does the state the arrow shows agree with the
		 * body that carries the rows? `checked=` on the toggle and the body's own visibility are the two
		 * halves, and either one alone was green over the round-120 bug. */
		QString bodyName = toggleName;
		bodyName.replace("Toggle", "Body");
		body_->setObjectName(bodyName);
		bodyLayout_ = new QVBoxLayout(body_);
		bodyLayout_->setContentsMargins(SECTION_INDENT, 0, 0, 0);
		bodyLayout_->setSpacing(4);
		layout->addWidget(body_);

		connect(toggle_, &QToolButton::toggled, this, &CardSection::applyOpen);
		/* Construction is **not** a transition, and `toggled` only fires on a change: the button was
		 * already unchecked, so `setChecked(false)` above emitted nothing, and the body kept the
		 * visibility it is built with — the arrow read right (shut) while every row of the section
		 * stayed laid out under it. Measured 2026-12-01 as "the text of the Go-Live API, Upload
		 * bandwidth and Connection cards is shown even though they are collapsed according to the
		 * arrow". The state therefore has to be written by hand once, here. */
		applyOpen(toggle_->isChecked());
	}

	QVBoxLayout *bodyLayout() const { return bodyLayout_; }
	void setSummary(const QString &text) { summary_->setFullText(text); }

	/* Whether this section wears the card's line. On for a section that sits in a card's body - the line
	 * is what separates it from the section above. A section that lives **inside another section's
	 * body** passes false: it is already within a line, and the third one reads as clutter instead of
	 * structure (the user's call of 2026-12-14 on the Go-Live submenu, which sits in the Service
	 * section's own form). The inside margin stays, so the content of a framed and an unframed sibling
	 * still begins at the same x - only the line goes.
	 *
	 * The state is the frame's, never a stylesheet border: `NoFrame` also drops the frame's width
	 * (`QFrame` reports a zero `frameWidth`), so nothing is left inset where the line used to be, and a
	 * theme restyle cannot repaint it - which is the same reason the line itself is a frame shape and
	 * not QSS. */
	void setSectionLine(bool on)
	{
		setFrameShape(on ? QFrame::StyledPanel : QFrame::NoFrame);
		setFrameShadow(QFrame::Plain);
	}

	/* The header line's own layout, for a control that belongs to the section's **question** rather than
	 * to the fields inside it: this line is the half of a section that stays visible while the body is
	 * shut, so a button added here is reachable without opening the section - which is what a viewer of
	 * the request a section makes wants (the destination cards' Go-Live body inspectors sit here).
	 *
	 * Append, never insert: the summary label holds the slack (an Ignored policy, a minimum of 0, and the
	 * stretch factor it is added with), so a widget added after it keeps its own width at the right end of
	 * the line instead of being squeezed by a long address - and the address it hides is still in its
	 * tooltip. */
	QHBoxLayout *headerLayout() const { return headerLayout_; }

	/* The open/closed state in one place, and the toggle is the state: a section built shut calls this
	 * rather than hiding the body behind the chevron's back, which is what makes a closed card read as
	 * closed to the user, to the layout (the body's height leaves the column), and to the probe.
	 *
	 * The applier runs **here as well as** from the `toggled` connection: asking the button for the
	 * state it already holds fires no signal, so a "stay shut" call would otherwise leave whatever the
	 * body was showing before on screen. Idempotent, so firing twice on a real change costs nothing. */
	void setOpen(bool open)
	{
		toggle_->setChecked(open);
		applyOpen(open);
	}
	bool isOpen() const { return toggle_->isChecked(); }

	/* A line that states what is inside, between the header and the body. The section that starts shut has
	 * to keep answering its question - that is the reason a card can be closed at all - so its summary
	 * lives outside the body the toggle hides. */
	void setHeaderWidget(QWidget *widget) { layout_->insertWidget(1, widget); }

private:
	/* The one writer of the **visible** half of the open/closed state: the body's visibility is what takes
	 * its rows — and its height — out of the column (for the eye, for the layout, and for the probe's
	 * geometry dump), the arrow is what the user reads the state from. Written together so the two can
	 * never disagree, which is the invariant the constructor and setOpen both rely on. */
	void applyOpen(bool open)
	{
		body_->setVisible(open);
		toggle_->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
	}

	/* Lines the body up under the section title instead of under the chevron. */
	static constexpr int SECTION_INDENT = 24;

	QVBoxLayout *layout_ = nullptr;
	QHBoxLayout *headerLayout_ = nullptr;
	QToolButton *toggle_ = nullptr;
	ElidedLabel *summary_ = nullptr;
	QWidget *body_ = nullptr;
	QVBoxLayout *bodyLayout_ = nullptr;
};

/* What the destination cards' code calls this class; kept so the streaming page reads unchanged. New code (the
 * Recording tab's cards) uses `CardSection`, which is what this is: it belongs to no page. */
using DestinationSection = CardSection;

/* A label that reads as secondary text: smaller rather than coloured, because the themes own the palette and a
 * hard-coded grey looks wrong in the light ones. Word wrap so a long sentence (the bandwidth breakdown, the
 * reconnect values) wraps inside the block instead of asking the whole tab for more width than it has. */
inline QLabel *SecondaryLabel(const QString &text, QWidget *parent = nullptr)
{
	auto label = new QLabel(text, parent);
	QFont font = label->font();
	font.setPointSizeF(font.pointSizeF() * 0.9);
	label->setFont(font);
	label->setWordWrap(true);
	label->setTextInteractionFlags(Qt::TextSelectableByMouse);
	label->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
	return label;
}
