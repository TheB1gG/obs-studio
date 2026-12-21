#include "SceneGridList.hpp"

#include "SceneDragMime.hpp"

/* Named, not trusted through QListWidget's header: the drag events arrive here by forward declaration only, and
 * the drop path dereferences all three (MSVC says "use of undefined type", the point of writing them down). */
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QScrollBar>

/* The drag of a cell, and the pixmap that follows the cursor while it travels. */
#include <QApplication>
#include <QDrag>
#include <QPixmap>

#include <cmath>
#include <utility>

/* The format of a cell drag, private to this class on purpose: a drag whose only format nobody else has ever
 * heard of is refused by every other target, so a cell can be moved within this dock and nowhere else. That is
 * the promise DropOnly made while this widget *was* the scene list (a cell dragged out could cost a person their
 * scenes); the format keeps it now that a cell belongs to the list this widget owns. The payload adds this
 * widget's identity, because QDropEvent::source() is filled by Qt's drag manager alone and an event posted at the
 * viewport - the only way the drags on this dock have ever been driven or measured - carries no source at all. */
static constexpr const char *kCellDragMimeType = "application/x-obs-studio-scene-grid-cell";

SceneGridList::SceneGridList(QWidget *parent_) : QListWidget(parent_)
{
	/* The view settings the old SceneTree::SetGridMode(true) applied, kept as they were: IconMode is the
	 * grid, Adjust re-flows the columns when the dock is resized or the scrollbar appears, uniform sizes are
	 * what let one cell size be stamped onto every row, and the zero padding is what makes the theme's
	 * rounded rectangle sit flush inside the cell instead of inside Qt's own item padding. */
	setFrameShape(QFrame::NoFrame);
	setViewMode(QListView::IconMode);
	setResizeMode(QListView::Adjust);
	setUniformItemSizes(true);
	setMovement(QListView::Static);
	/* The grid takes drops in one direction only: a scene dragged from the Scenes list joins the manual list,
	 * and nothing leaves the grid by dragging. DropOnly is that decision in Qt's own terms: it opens the drop
	 * path and closes the view's own drag-start.
	 *
	 * It stays DropOnly even though this widget now *does* start a drag - of its own cell, to a new place in
	 * its own list - because that drag is started by hand in mouseMoveEvent and carries a private format
	 * (kCellDragMimeType). Handing it to Qt instead (DragOnly / InternalMove) would put it on the model, and a
	 * drop that finishes with MoveAction tells the source view to delete the rows it handed out: here the
	 * source model *is* the manual list, so Qt's own move would eat an entry instead of moving it. */
	setAcceptDrops(true);
	/* The **viewport** has to accept drops too, and Qt does not do it for you: neither QAbstractScrollArea nor
	 * QAbstractItemView overrides setAcceptDrops to carry the attribute to the viewport (read the deployed Qt 6
	 * headers - the only setAcceptDrops there is QWidget's), and setDragDropMode propagates it for InternalMove
	 * alone. The widget under the mouse IS the viewport, so Qt's Windows drag backend answered every scene drag
	 * with the "no drop" cursor before a single line of the handlers below ran - the report of 2026-12-10, and
	 * invisible to a gate that called the handler instead of delivering an event to it (the probe's
	 * viewport_drops= field is what caught it; AGENTS 9.14). ApplyGridStyle restates it on every show. */
	viewport()->setAcceptDrops(true);
	setDragDropMode(QAbstractItemView::DropOnly);
	setDefaultDropAction(Qt::CopyAction);
	setSelectionMode(QAbstractItemView::SingleSelection);

	ApplyGridStyle();
}

void SceneGridList::SetGridItemWidth(int width)
{
	maxWidth = width;
	ApplyGridMetrics();
}

void SceneGridList::SetGridItemHeight(int height)
{
	itemHeight = height;
	ApplyGridMetrics();
}

int SceneGridList::GetGridItemWidth() const
{
	return maxWidth;
}

int SceneGridList::GetGridItemHeight() const
{
	return itemHeight;
}

void SceneGridList::ApplyGridStyle()
{
	/* The theme's rules are ".list-grid SceneGridList::item { ... }": the class property is the hook they
	 * hang off, and it belongs on the widget that *holds* the grid, not on the view - which is where the old
	 * SetGridMode put it (parent()), so the dock's frame is styled exactly as the old dock's container was. */
	if (QWidget *host = parentWidget()) {
		if (host->property("class").toString() != QLatin1String("list-grid"))
			host->setProperty("class", QStringLiteral("list-grid"));
	}

	/* Qt caches which rules matched a widget, so restating the stylesheet is what re-polishes the subtree
	 * against the ancestor property. This is the line the old SetGridMode used for the same purpose, and it
	 * is also the grid's own flat look: the theme paints the cell, not Qt's item padding. */
	setStyleSheet(QStringLiteral("*{padding: 0; margin: 0;}"));

	/* Restated on every path that restates the look (a show, a float-and-re-dock, a theme change), for the
	 * reason the constructor spells out: the widget under the mouse is the viewport, and nothing in Qt carries
	 * the accept-drops attribute to it. Cheap and idempotent - and a dock that loses it is a dock that refuses
	 * every drag with a cursor and no word. */
	viewport()->setAcceptDrops(true);
}

void SceneGridList::ApplyGridMetrics()
{
	/* The metrics are theme values (the qproperties), and a theme that says nothing leaves the defaults; a
	 * zero would divide by itself, so they are floored rather than trusted. Only the height is taken here: the
	 * width is read by ColumnCount() (below), which is the one place the cell width becomes a column count -
	 * a local copy of it sat unused here until gcc's -Werror=unused-variable named it on 2026-12-21 (the
	 * Ubuntu leg sees what MSVC never reports, AGENTS 3a). */
	const int cellTall = CellHeight();

	const int viewportWide = contentsRect().width();
	const int scrollFull = verticalScrollBar()->sizeHint().width();
	const qsizetype total = count();

	/* Whether the scrollbar is needed depends on how many rows the cells fall into, and how many columns there
	 * are depends on the width left *after* the scrollbar. The old class read visualItemRect() of the last row
	 * to decide, which was sound only because a model change was always followed by a resize; here the rows, the
	 * policy and the width can all change inside one pass, and a single pass then divides the columns by a width
	 * that is no longer the viewport's (measured: a 321 px grid that asks for two 154 px columns came back with
	 * three of 106, because the pass that ran had not yet taken the scrollbar's 12 px away). Deciding both from
	 * the row count instead is deterministic and needs no layout to have happened. */
	int scrollWid = 0;
	int columns = 1;
	for (int pass = 0; pass < 2; pass++) {
		const int avail = viewportWide - scrollWid - 1;
		if (avail <= 0)
			return;
		columns = ColumnCount(avail);
		const qsizetype rows = (total + columns - 1) / columns;
		scrollWid = (rows * cellTall >= height()) ? scrollFull : 0;
	}

	if (scrollWid)
		setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
	else
		setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

	const int wid = viewportWide - scrollWid - 1;
	if (wid <= 0)
		return;

	/* The column count comes from the width, then the width is divided back evenly between the columns: that is
	 * what makes every cell the same width and fills the dock, instead of the icon view's own flow, which packs
	 * items at their size hint and leaves the ragged right edge a grid never had. */
	columns = ColumnCount(wid);
	const int itemWidth = wid / columns;

	setGridSize(QSize(itemWidth, cellTall));

	for (int i = 0; i < count(); i++) {
		if (QListWidgetItem *row = item(i))
			row->setSizeHint(QSize(itemWidth, cellTall));
	}
}

void SceneGridList::RefreshGrid()
{
	ApplyGridStyle();
	ApplyGridMetrics();

	/* The grid size is an input to the flow layout, and setting it under an already-laid-out view does not
	 * move the rows on its own - the old class forced the same thing with resize(size()). */
	if (viewport()->isVisible())
		doItemsLayout();
}

void SceneGridList::resizeEvent(QResizeEvent *event)
{
	ApplyGridMetrics();

	QListWidget::resizeEvent(event);
}

void SceneGridList::showEvent(QShowEvent *event)
{
	/* Restate the look on every show: the class property lives on the parent, and a dock that has been
	 * floated and re-docked (or shown straight out of a saved layout) is the path where it can go stale. */
	ApplyGridStyle();
	ApplyGridMetrics();

	QListWidget::showEvent(event);

	/* Last, not first: whoever fills the rows in should see a view that already has its grid metrics, and a
	 * show is precisely the moment the rows may have gone stale (the tree changed while the dock was closed).
	 * This is an event, so setupDockAction's QSignalBlocker cannot eat it the way it eats the dock's
	 * visibilityChanged - see the signal's comment in the header. */
	emit gridShown();
}

void SceneGridList::rowsInserted(const QModelIndex &parent, int start, int end)
{
	/* Rows arrive after the columns were computed for a view without them, and the base class lays them out
	 * with whatever size hint they carry - so stamp the cell size first. The old class did the same here and
	 * in dropEvent, with the comment "We must call resizeEvent to correctly place all grid items". */
	ApplyGridMetrics();

	QListWidget::rowsInserted(parent, start, end);
}

int SceneGridList::CellWidth() const
{
	return maxWidth > 0 ? maxWidth : 150;
}

int SceneGridList::CellHeight() const
{
	return itemHeight > 0 ? itemHeight : 24;
}

/* How many of the theme's cells fit across `availableWidth`: the NEARER count, not the ceiling. A dock is never
 * a whole number of cells wide, and with ceil() a 1 px overshoot past two columns is the difference between the
 * reference's two 154 px cells and three of 103 - the picture lost again, one pixel at a time. Rounding holds a
 * cell within a third of the theme's width at any dock width, and lets a thin dock be one honest column of
 * full-width cells instead of two elided ones. */
int SceneGridList::ColumnCount(int availableWidth) const
{
	if (availableWidth <= 0)
		return 1;
	const int cellWide = CellWidth();
	return qMax(1, (availableWidth + cellWide / 2) / cellWide);
}

/* `columns` cells of the theme's width, and not one pixel more: the width the view's own division asks for is
 * the cell width times the column count, and anything above that is a partial column the layout has to stretch
 * or squeeze somewhere. */
int SceneGridList::ColumnsWidth(int columns) const
{
	return columns * CellWidth() + 2 * frameWidth();
}

/* One full cell is the floor: below it the names elide and the grid stops being readable. The scrollbar is not
 * added to the figure - it only takes width away, and a thinner dock answers with one full-width column (see
 * ColumnCount), which is the honest form of a dock a user has dragged narrow. */
QSize SceneGridList::minimumSizeHint() const
{
	const QSize base = QListWidget::minimumSizeHint();
	return QSize(qMax(base.width(), ColumnsWidth(1)), base.height());
}

/* Two columns is the width the design was drawn at: the reference is a ~310 px list, whose math gives two
 * columns of 154 px. This is the preferred size, so a fresh layout opens like the picture, and widening the
 * dock adds columns exactly as the old grid did. */
QSize SceneGridList::sizeHint() const
{
	const QSize base = QListWidget::sizeHint();
	return QSize(qMax(base.width(), ColumnsWidth(2)), base.height());
}

/* ---------------------------------------------- the two views ---------------------------------------------- */

SceneGridList::Mode SceneGridList::GetMode() const
{
	return mode;
}

void SceneGridList::SetMode(Mode newMode)
{
	/* An emit that fires when nothing changed is worse than no emit at all: the app's answer to this signal
	 * rebuilds the rows and writes the collection file, and a caller that *restored* the state the grid already
	 * held would pay for both and see nothing. The corollary belongs to the caller and is spelled out on the
	 * setter in the header: a restored state is restated by hand, never by the signal that does not fire
	 * (AGENTS 9.19). */
	if (mode == newMode)
		return;

	mode = newMode;
	emit modeChanged(mode);
}

const QStringList &SceneGridList::ManualSceneUuids() const
{
	return manualUuids;
}

void SceneGridList::SetManualSceneUuids(const QStringList &uuids)
{
	/* The load path, so it is the place a hand-edited or aged file gets read honestly: no blanks, no repeats,
	 * and the file's order kept because the order *is* the feature (the grid shows the list in drop order). */
	QStringList kept;
	for (const QString &uuid : uuids) {
		if (uuid.isEmpty() || kept.contains(uuid))
			continue;
		kept.append(uuid);
	}

	if (kept == manualUuids)
		return;

	manualUuids = kept;
	emit manualListChanged();
}

/* The only place the list grows. Split out so one drop of eight scenes is one restatement of the rows and one
 * write of the collection file, instead of eight of each. */
bool SceneGridList::AppendManualUuid(const QString &uuid)
{
	if (uuid.isEmpty() || manualUuids.contains(uuid))
		return false;

	manualUuids.append(uuid);
	return true;
}

bool SceneGridList::AddManualSceneUuid(const QString &uuid)
{
	if (!AppendManualUuid(uuid))
		return false;

	emit manualListChanged();
	return true;
}

bool SceneGridList::RemoveManualSceneUuid(const QString &uuid)
{
	const qsizetype at = manualUuids.indexOf(uuid);
	if (at < 0)
		return false;

	manualUuids.removeAt(at);
	emit manualListChanged();
	return true;
}

void SceneGridList::ClearManualSceneUuids()
{
	if (manualUuids.isEmpty())
		return;

	manualUuids.clear();
	emit manualListChanged();
}

/* The one place a cell changes place. It is one function and not two because the two directions differ only in
 * the sign, and a bug that survives in one of two near-identical bodies is the shape this file has already paid
 * for once (the four SceneTree reorder functions each re-derived the same parent and all four got it wrong -
 * crash 2026-12-10 17-42-10).
 *
 * What it does NOT do is reach outside the widget: no scene is selected, no tree row moves, no selection is
 * published. The grid's order and the Scenes list's order are different facts, and the arrows of this dock
 * belong to this dock. */
bool SceneGridList::ReorderCurrentScene(qsizetype delta)
{
	/* Only the view that owns an order can reorder it. In the All view the cells are the tree's projection and
	 * the one order there is the tree's, edited from the Scenes dock - which is why the caller keeps these
	 * arrows greyed in that mode instead of letting them move the other dock. */
	if (mode != Mode::Manual)
		return false;

	QListWidgetItem *cell = currentItem();
	if (!cell)
		return false;

	const QString uuid = cell->data(GridSceneUuidRole).toString();
	if (uuid.isEmpty())
		return false;

	const qsizetype at = manualUuids.indexOf(uuid);
	if (at < 0)
		return false;

	/* The rows are the drawn set, and the list may still hold an entry whose scene was deleted this session
	 * (pruning waits for the load, where the scene set is final - OBSBasic::PruneSceneGridManualList). A move
	 * that swapped with an invisible neighbour would report a change the eye cannot see, so the search walks
	 * past the entries that draw nothing and stops at the first one that does - through IsDrawnEntry, the same
	 * walk a drop counts by, so an arrow and a drag can never number one list two ways. */
	qsizetype to = at + delta;
	while (to >= 0 && to < manualUuids.size() && !IsDrawnEntry(manualUuids.at(to)))
		to += delta;
	if (to < 0 || to >= manualUuids.size())
		return false; /* already the first / last cell on screen: nowhere to go */

	manualUuids.swapItemsAt(at, to);
	emit manualListChanged();
	return true;
}

bool SceneGridList::MoveCurrentSceneUp()
{
	return ReorderCurrentScene(-1);
}

bool SceneGridList::MoveCurrentSceneDown()
{
	return ReorderCurrentScene(1);
}

/* ------------------------------------------ click versus drag ------------------------------------------- */

bool SceneGridList::CanReorderCells() const
{
	/* Only the Manual view owns an order. In All the cells are the tree's projection, and a drag there would
	 * edit the other dock's list from this dock's surface - AGENTS 9.22, the same rule the toolbar's two arrows
	 * follow, and the reason both halves answer through this one question. */
	return mode == Mode::Manual;
}

bool SceneGridList::IsDrawnEntry(const QString &uuid) const
{
	if (uuid.isEmpty())
		return false;
	for (int i = 0; i < count(); i++) {
		const QListWidgetItem *row = item(i);
		if (row && row->data(GridSceneUuidRole).toString() == uuid)
			return true;
	}
	return false;
}

qsizetype SceneGridList::ManualIndexForCellRow(qsizetype row) const
{
	if (row < 0)
		return -1;
	qsizetype seen = 0;
	for (qsizetype i = 0; i < manualUuids.size(); i++) {
		if (!IsDrawnEntry(manualUuids.at(i)))
			continue;
		if (seen == row)
			return i;
		seen++;
	}
	return -1;
}

bool SceneGridList::IsCellDragMime(const QMimeData *mimeData)
{
	return mimeData && mimeData->hasFormat(QLatin1String(kCellDragMimeType));
}

QMimeData *SceneGridList::BuildCellMime(const QString &uuid) const
{
	QMimeData *mime = new QMimeData();
	/* The payload is this widget's address beside the UUID: the format alone says "a grid cell somewhere in
	 * this app", the address says whose. Nothing parses it but CellDragUuid below, and a drag that reaches any
	 * other widget is unreadable to it, which is the point. */
	mime->setData(QLatin1String(kCellDragMimeType),
		      QStringLiteral("%1:%2").arg(QString::number(quintptr(this), 16), uuid).toUtf8());
	return mime;
}

QString SceneGridList::CellDragUuid(const QMimeData *mimeData) const
{
	if (!IsCellDragMime(mimeData))
		return {};

	const QString payload = QString::fromUtf8(mimeData->data(QLatin1String(kCellDragMimeType)));
	const qsizetype at = payload.indexOf(QLatin1Char(':'));
	if (at < 0)
		return {};

	/* The owner check is the belt that matters under a posted event: the address is what a drag this widget
	 * started carries, and a grid that ever shares the app with a second one must not be able to move the
	 * other's cells with bytes it can read. */
	const QString owner = payload.left(at);
	if (owner != QString::number(quintptr(this), 16))
		return {};

	const QString uuid = payload.mid(at + 1);
	return manualUuids.contains(uuid) ? uuid : QString();
}

void SceneGridList::StartCellDrag()
{
	const QString uuid = gestureUuid;
	if (uuid.isEmpty() || !CanReorderCells())
		return;

	QDrag drag(this);
	drag.setMimeData(BuildCellMime(uuid));
	/* Move and nothing else: a place change inside one list, not a copy of a scene and not a link. Offering
	 * only Move is also what keeps a mishandled drop from deleting anything - the answer to that Move is this
	 * widget's own dropEvent, which moves manualUuids by hand and never asks the model. */
	drag.exec(Qt::MoveAction, Qt::IgnoreAction);

	/* The drag is over, so the gesture is decided - and it is dropped here rather than left for a release,
	 * because during a real drag Qt's drag manager holds the pointer and the view is not guaranteed to see the
	 * release that ends it; a flag left armed would keep this dock from ever activating a cell again. The
	 * release that does arrive finds nothing outstanding and emits nothing, which is the correct verdict for a
	 * rearrange: it activates nobody. Whether a row moved is known by the drop, which emitted
	 * manualListChanged() for the app to rebuild the rows and write the collection. */
	gesture.Reset();
	gestureUuid.clear();
}

void SceneGridList::mousePressEvent(QMouseEvent *event)
{
	/* Start from nothing on every path: a press that arms no gesture (a second button, blank space) must not
	 * leave an armed one standing from before. This is also the belt for the right button's flag - if a context
	 * menu ever swallows the release, the next press of any kind clears it on its way in. */
	gesture.Reset();
	gestureUuid.clear();
	rightPressed = false;

	if (event->button() == Qt::RightButton) {
		/* The menu takes its subject from the position under the cursor, exactly as the scene menu does
		 * (gridmenu: drives those same QActions), so nothing downstream needs this press to have switched the
		 * scene - and switching it meant that opening the menu on a cell cut the live program to that cell. */
		rightPressed = true;
	} else if (event->button() == Qt::LeftButton) {
		const QListWidgetItem *cell = itemAt(event->pos());
		if (cell && event->modifiers() == Qt::NoModifier) {
			/* A plain left press on a cell. The selection stays entirely Qt's (suppressing it would leave
			 * a drag with nothing to drag - PressGesture.hpp); what the press gives up is the activation, which
			 * the release hands over once the gesture has said what it was. */
			gesture.Begin(event->pos());
			gestureUuid = cell->data(GridSceneUuidRole).toString();
		}
	}

	QListWidget::mousePressEvent(event);
}

void SceneGridList::mouseMoveEvent(QMouseEvent *event)
{
	if (gesture.Armed() && !gesture.WasDrag()) {
		gesture.NoteMove(event->pos());
		/* Past Qt's own drag distance the press is a rearrange, and this widget is the only place that can
		 * know it: the view is DropOnly, so the base class lets the move pass with nothing happening - which is
		 * how a drag to reorder the grid stayed impossible while a click to choose the same scene was live.
		 *
		 * The refusal to start (the All view) is not silence: cellDragRefused goes out once per gesture, and
		 * the app owns the sentence (AGENTS 9.14). */
		if (gesture.WasDrag()) {
			/* The button test is not a formality: a drag is a finger that is still on the button, and
			 * without it a *posted* move (the probe's, the only way any drag on this dock has ever been
			 * driven - see gridgesture:) would run QDrag::exec() into a modal loop with nothing left to
			 * answer it. The classification above stays unconditional, which is what lets a step measure
			 * the verdict without living inside the drag. */
			if (CanReorderCells() && (event->buttons() & Qt::LeftButton))
				StartCellDrag();
			else if (!gestureUuid.isEmpty() && (event->buttons() & Qt::LeftButton))
				emit cellDragRefused(gestureUuid);
		}
	}

	QListWidget::mouseMoveEvent(event);
}

void SceneGridList::mouseReleaseEvent(QMouseEvent *event)
{
	/* The release position decides too, exactly as it does in the tree's handler: a drag's release lands where
	 * the finger stopped and a click's lands where it started, and unlike a move a release is never filtered
	 * away. startDrag() remains the authoritative mark for a drag Qt itself ran. */
	gesture.NoteMove(event->pos());

	const QString subject = gestureUuid;
	const bool clicked = gesture.EndAsClick();
	const bool announced = !subject.isEmpty();
	gestureUuid.clear();

	if (event->button() == Qt::RightButton)
		rightPressed = false;

	/* The base first, so the highlight, clicked() and the menu stay Qt's - and only then the verdict, which is
	 * the moment a press is allowed to become an activation, and the moment a rearrange is announced as one
	 * that must not activate anything. The subject is the cell the **press** landed on and not the current
	 * item: the rows are rebuilt on the next event-loop turn, and after a drag the highlight is precisely the
	 * cell whose scene must stay unselected. */
	QListWidget::mouseReleaseEvent(event);

	if (event->button() == Qt::LeftButton && announced)
		emit pressGestureFinished(subject, !clicked);
}

/* The drop's own move, and the only writer of an order by drag. It takes a row of the **drawn** cells (that is
 * what the cursor was over) and translates it into the list's own numbering, which differs by the entries that
 * draw nothing - the same walk ReorderCurrentScene makes, so an arrow and a drop can never count a list two
 * different ways. */
bool SceneGridList::MoveCellToRow(const QString &uuid, qsizetype targetRow)
{
	const qsizetype at = manualUuids.indexOf(uuid);
	if (at < 0)
		return false;

	qsizetype to = ManualIndexForCellRow(targetRow);
	if (to < 0) {
		/* At or past the last drawn cell: the end of the list is the honest answer, and it is where a drop
		 * below the last row visually lands. */
		to = manualUuids.size() - 1;
	}

	if (to == at)
		return false;

	manualUuids.move(at, to);
	emit manualListChanged();
	return true;
}

void SceneGridList::SetSceneUuidResolver(SceneUuidResolver resolver)
{
	uuidResolver = std::move(resolver);
}

bool SceneGridList::CanTakeSceneDrops() const
{
	/* Only the resolver. The mode is **not** part of this answer, and the reason is measured rather than
	 * theoretical: the first version required Manual mode, and a person dragging a scene onto a grid that was
	 * showing everything got Qt's "no drop" cursor and nothing else - a target that ignores the enter event is
	 * never sent a drop event, so the hint line that was supposed to explain the refusal could not run. The
	 * cursor was the whole answer, and the feature read as broken. A drag is a request to see the scenes it
	 * carries, so it is honoured here; the view change it implies is announced (HandleSceneDrop). */
	return bool(uuidResolver);
}

bool SceneGridList::HandleSceneDrop(const QMimeData *mimeData)
{
	if (!MimeCarriesObsScenes(mimeData))
		return false;

	if (!CanTakeSceneDrops()) {
		emit sceneDropRejected();
		return false;
	}

	const QStringList names = DecodeObsSceneDragNames(mimeData);
	int joined = 0;
	for (const QString &name : names) {
		const QString uuid = uuidResolver(name);
		if (AppendManualUuid(uuid))
			joined++;
	}

	/* Nothing joined. That is the one refusal this widget still makes, and it is the kind AGENTS 9.14 is about:
	 * the drag was real, the request was honourable, and the collection simply has no scene with those names
	 * (deleted between the drag starting and landing, or a drag from a window that is not this app's tree). Say
	 * it - do not return false into a silent widget. */
	if (joined == 0) {
		emit sceneDropRejected();
		return false;
	}

	/* The view follows the list and not the other way round: a drop asks to see these scenes, so a grid that was
	 * showing everything moves to the one view that can show only them. The order of the emits is the order the
	 * app reads them in - the list is already the truth when modeChanged runs, so the rebuild that follows sees
	 * the cells it is being asked to draw, and the save writes a mode and a list that agree. */
	const bool switched = (mode != Mode::Manual);
	if (switched) {
		mode = Mode::Manual;
		emit modeChanged(mode);
	}

	emit manualListChanged();
	emit sceneDroppedToManual(joined, switched);
	return true;
}

void SceneGridList::dragEnterEvent(QDragEnterEvent *event)
{
	/* The same question as dragMoveEvent and dropEvent - one gate, so the cursor, the highlight and the drop
	 * cannot disagree - and it asks only whether this is a scene drag this widget can honour. It does **not**
	 * ask the mode: an ignore here is the mute "no drop" cursor, because Qt stops delivering events to a target
	 * that refused the enter, and the hint line that would have explained the refusal never runs.
	 *
	 * Copy, never Move. A drop that finishes with MoveAction tells the view the drag came *from* to delete the
	 * rows it handed out - which is how the tree's own reorder works, and would quietly cost a person their
	 * scene list for referencing one. See SceneTreeView::startDrag and SceneTreeModel::supportedDragActions,
	 * which are what put Copy on the table: setDropAction() is only honoured for an action the drag offered. */
	if (CanTakeSceneDrops() && MimeCarriesObsScenes(event->mimeData())) {
		event->setDropAction(Qt::CopyAction);
		event->accept();
		return;
	}

	/* A cell of this grid travelling inside this grid, answered before the scene question and accepted as Move.
	 * Answered **here** as much as in the two handlers below: a target that ignores the enter event is never
	 * sent a move or a drop at all, which is the trap this widget's own comment on CanTakeSceneDrops records -
	 * a cell that could not be entered could not be reordered, and would fail without a cursor change or a
	 * word. */
	if (!CellDragUuid(event->mimeData()).isEmpty()) {
		event->setDropAction(Qt::MoveAction);
		event->accept();
		return;
	}

	event->ignore();
}

void SceneGridList::dragMoveEvent(QDragMoveEvent *event)
{
	/* The same answer as on enter, so the cursor cannot say "no" over one cell and "yes" over the next. Not
	 * delegating to the base class is the point: QListView's own path asks its **model**, which knows nothing
	 * about scenes and would reject the drag mid-flight. */
	if (CanTakeSceneDrops() && MimeCarriesObsScenes(event->mimeData())) {
		event->setDropAction(Qt::CopyAction);
		event->accept();
		return;
	}

	/* And the same answer for a cell of this grid moving within it, so the drag that entered can still be
	 * over the next cell when the cursor arrives there. */
	if (!CellDragUuid(event->mimeData()).isEmpty()) {
		event->setDropAction(Qt::MoveAction);
		event->accept();
		return;
	}

	event->ignore();
}

void SceneGridList::dropEvent(QDropEvent *event)
{
	/* A cell of this grid, dropped on this grid: the reorder, answered before the scene question and settled
	 * without the model ever being asked. That is the whole reason the move is done by hand here -
	 * manualUuids is the list this widget owns, and a drop that finishes with MoveAction on a Qt model move
	 * would delete the entry instead of moving it. The rows that draw and the list that orders are numbered
	 * differently (MoveCellToRow's comment), so the row under the cursor is translated, not trusted. */
	const QString dragged = CellDragUuid(event->mimeData());
	if (!dragged.isEmpty()) {
		if (!CanReorderCells()) {
			/* The view changed under the drag (the All view has no order of its own to move). Say it -
			 * the cursor already promised a Move, so a silent refusal here is AGENTS 9.14's defect. */
			emit cellDragRefused(dragged);
			event->setDropAction(Qt::IgnoreAction);
			event->ignore();
			return;
		}

		const QModelIndex hit = indexAt(event->position().toPoint());
		const qsizetype target = hit.isValid() ? hit.row() : count();
		if (MoveCellToRow(dragged, target)) {
			event->setDropAction(Qt::MoveAction);
			event->accept();
			return;
		}

		/* Dropped back where it started (or onto its own place): nothing moved, nothing was refused - the
		 * drag simply ends. */
		event->setDropAction(Qt::IgnoreAction);
		event->accept();
		return;
	}

	if (HandleSceneDrop(event->mimeData())) {
		event->setDropAction(Qt::CopyAction);
		event->accept();
		return;
	}

	/* Refused: the drag was not a scene drag, or it named no scene this collection has. Finishing as
	 * IgnoreAction is what keeps the tree's rows where they are, and HandleSceneDrop has already asked the app
	 * to say why (sceneDropRejected) rather than let a drop vanish without a word. */
	event->setDropAction(Qt::IgnoreAction);
	event->ignore();
}
