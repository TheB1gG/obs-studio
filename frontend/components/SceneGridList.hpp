#pragma once

#include <QListWidget>
#include <QStringList>

#include <functional>

#include "PressGesture.hpp" /* the click-vs-rearrange gesture, shared with the Scenes dock's tree */

class QMimeData;
class QMouseEvent;

/* The cell's second identity. Qt::UserRole carries the obs_scene_t * the selection follows (a pointer is right
 * there: it is read while the app runs), and the UUID is what has to outlive a rename and a reload - the manual
 * list is compared against it in OBSBasic::SyncSceneGrid(). */
enum { GridSceneUuidRole = Qt::UserRole + 1 };

/* The scene grid: the icon-mode presentation the Scenes dock carried while the scene list could also be shown
 * as a grid, and which is a dock of its own now (View > Docks > Scene Grid).
 *
 * Why this class exists at all: the folder feature replaced the scene list with a tree (f73861b34) and moved
 * the grid into a plain QListWidget inside a new sceneGridDock. A bare QListWidget flows icons; everything that
 * made the grid look like a grid lived in the old SceneTree and left with it:
 *   - the "list-grid" dynamic property on the parent widget, which is what the theme's item rules hang off
 *     (frontend/data/themes/Yami.obt - and the rules themselves died in 67ecd4fb5, which is why the dock
 *     looked like plain text rows even where its rows existed),
 *   - the cell metrics the theme supplies through the two qproperties below (Yami sets 154 x
 *     --input_height_base), so the cell geometry is a theme value and not a hard-coded size,
 *   - the resize math that divides the viewport into equal columns, hides the scrollbar when the rows fit, and
 *     stamps one cell size onto every row - the only reason the rows line up in columns of equal width.
 * This class is that code, on a widget that is a grid and nothing else: there is no gridMode flag to toggle and
 * no list mode to return to, because the tree owns the list and this dock owns the grid.
 *
 * What it owns is the grid's **own order**, and that ownership is what two pieces of its behaviour rest on:
 *
 *   - the toolbar's Up/Down move a cell inside `manualUuids` and nothing else (AGENTS 9.22: the Scenes dock's
 *     `actionSceneUp` / `actionSceneDown` used to sit in this dock's toolbar, so those arrows reordered the
 *     **tree** - the report of 2026-12-10);
 *   - a cell can be dragged to a new place with the mouse, and the drag is this widget's own: it carries a
 *     private MIME format and this widget's identity inside it, so no other target in the app - not the tree,
 *     not another window - can accept it. That is the same promise DropOnly made when the grid *was* the scene
 *     list and a dragged cell could cost a person their scenes; the format is how it is kept now that a cell
 *     belongs to this widget's list and Qt's model-move semantics must never see it (a drop finishing as
 *     MoveAction tells the source view to delete the rows it handed out, and here the source model *is* the
 *     manual list - the move is done by hand on `manualUuids`, which is also what keeps the row rebuild and the
 *     collection write on the one path every other list edit uses).
 *
 * And a press in this widget selects without activating: what makes a cell's scene the program scene is the
 * release of a **click**, so that dragging a cell to reorder it cannot cut the live scene the way a press used
 * to (components/PressGesture.hpp; the right button never activates either).
 *
 * What it has that the old grid never had is the two views the dock's right-click menu offers:
 *
 *   - All: a projection of the tree - every scene, in the tree's order (the behaviour described above, and the
 *     default, which is what a collection that never touched this feature keeps showing);
 *   - Manual: only the scenes the person dropped here from the Scenes list, in the order they were dropped.
 *     Dropping a scene while the dock shows All joins the list **and** moves the dock to Manual: the drag is the
 *     request, and the view that can show only what was dragged is the answer (CanTakeSceneDrops carries the
 *     measured cost of the alternative, which was a refusal nobody could see).
 *
 * The manual list stores scene **UUIDs** and not names: a rename keeps a UUID, a name does not, and the list has
 * to survive both a rename and the next load of the collection (the cells themselves are thrown away and rebuilt
 * on every sync, so a pointer would not survive either). A drop arrives as names - components/SceneDragMime.hpp
 * explains why the tree can only name them - and the widget asks its owner to resolve a name into a UUID rather
 * than reaching into libobs: this class is a view, and the app owns what a scene is.
 */
class SceneGridList : public QListWidget {
	Q_OBJECT

	Q_PROPERTY(int gridItemWidth READ GetGridItemWidth WRITE SetGridItemWidth DESIGNABLE true)
	Q_PROPERTY(int gridItemHeight READ GetGridItemHeight WRITE SetGridItemHeight DESIGNABLE true)

	int maxWidth = 150;
	int itemHeight = 24;

public:
	explicit SceneGridList(QWidget *parent = nullptr);

	void SetGridItemWidth(int width);
	void SetGridItemHeight(int height);
	int GetGridItemWidth() const;
	int GetGridItemHeight() const;

	/* ------------------------------------------ the two views ------------------------------------------ */

	/* What the grid shows. All is the tree's projection - the only thing this dock did before the mode
	 * existed; Manual is the list the person built themselves, one entry per scene dropped onto the grid. */
	enum class Mode {
		All,
		Manual,
	};
	Q_ENUM(Mode)

	Mode GetMode() const;
	/* Emits modeChanged() on a change and nothing otherwise - which is the fact a caller has to know: a
	 * state that is *restored* (a collection load, a revert to a saved file) sets what it already holds, fires
	 * no signal, and would leave the menu's check marks and the dock's hint line describing the previous
	 * collection. Every restatement is therefore a function the owner calls itself (AGENTS 9.19), not a
	 * consequence of a signal. */
	void SetMode(Mode mode);

	const QStringList &ManualSceneUuids() const;
	/* Replace the whole list - the load path. The caller's order is kept; blanks and repeats are not. */
	void SetManualSceneUuids(const QStringList &uuids);
	/* The three edits each emit manualListChanged() when the list actually moved, and answer whether it did.
	 * The answer lets a batched caller (a multi-scene drop) count what joined without re-asking. */
	bool AddManualSceneUuid(const QString &uuid);
	bool RemoveManualSceneUuid(const QString &uuid);
	void ClearManualSceneUuids();

	/* Move the grid's **current** cell one place inside the grid's own list, answering whether the list moved.
	 * These are the counterpart of the Scenes dock's reorder for the Manual view - and the reason they are not
	 * the *same* command is the bug they fix: the grid dock's toolbar carried the tree's `actionSceneUp` /
	 * `actionSceneDown`, so the two arrows sitting under a grid that has an order of its own were moving the
	 * **tree's** order, and a person pressing them watched the other dock change (reported 2026-12-10). The two
	 * orders are independent, and this function is where that becomes true: it reads and writes `manualUuids`
	 * alone, emits `manualListChanged()` like the other three edits, and touches no scene, no tree row and no
	 * selection. It answers false in the All view, where there is no list of its own to move - the caller owns
	 * what the person is then told (AGENTS 9.14). */
	bool MoveCurrentSceneUp();
	bool MoveCurrentSceneDown();

	/* ------------------------------------------ click versus drag -----------------------------------------
	 *
	 * A cell answers two different questions with one gesture, and the gestures have to be told apart before
	 * either is answered: a short click chooses the scene the program shows, a press that travels is the
	 * person rearranging this dock. QAbstractItemView sets the current item inside mousePressEvent, and this
	 * widget's selection is what the app follows - so before this split existed, the press that began a
	 * rearrange had already switched the scene. See components/PressGesture.hpp for the whole reasoning. */

	/* True from the moment a plain left press lands on a cell until that press has revealed itself as a click
	 * or as a cell drag - and for the whole time the right button is down, which must never activate anything
	 * (the menu takes its subject from the position under the cursor, the way the scene menu does). The
	 * application keeps the scene it has during this window; OBSBasic gates the grid's currentItemChanged on
	 * this answer, and pressGestureFinished below carries the verdict. */
	bool ActivationPending() const { return gesture.Armed() || rightPressed; }

	/* The verdict taken so far, readable while the gesture is still in flight: a step that posted a move
	 * asks this to be sure the move was classified, instead of inferring it from the absence of a switch. */
	bool ActivationWasDrag() const { return gesture.WasDrag(); }

	/* The verdict on the gesture that has just ended, kept one step past the release: a view decides from the
	 * last event it is guaranteed to see, and a step that asked only the mid-gesture question could read "click"
	 * about a rearrange the widget decided a moment later. */
	bool ActivationLastWasDrag() const { return gesture.LastWasDrag(); }

	/* The scene the pending press landed on, as the UUID that survives a row rebuild - the subject a click will
	 * activate, and what the probe prints to say which cell a step armed. Empty when nothing is outstanding. */
	QString ActivationTarget() const { return gestureUuid; }

	/* Whether a cell drag may start at all: the Manual view, because that is the one view where this widget
	 * owns an order to move. In the All view the cells are the tree's projection, and dragging one would be
	 * editing the other dock's list from this dock's surface - what AGENTS 9.22 forbids. The refusal is
	 * spoken, by the app, through cellDragRefused(). */
	bool CanReorderCells() const;

	/* A cell drag's bytes, produced and consumed here so the wire can be measured end to end: the format is
	 * private to this class, and the payload carries this widget's identity beside the UUID, so a drop is
	 * accepted by exactly the grid that started the drag and by nothing else in the app or on the desktop.
	 *
	 * The identity travels in the payload and not in QDropEvent::source(): that is filled by Qt's own drag
	 * manager, so an event posted at the viewport - the only way any drag on this dock has ever been driven,
	 * see griddrag: - carries none. BuildCellMime returns a heap QMimeData the caller owns, exactly like the
	 * bytes SceneTreeModel::mimeData() hands out (and like those, it is passed to QDrag::set_mime_data, which
	 * takes the reference, or deleted by a probe step that only inspects it). */
	static bool IsCellDragMime(const QMimeData *mimeData);
	QMimeData *BuildCellMime(const QString &uuid) const;
	/* The UUID the drag carries when this widget produced it, and an empty string for any other bytes - the
	 * one question dropEvent asks before it will move anything. */
	QString CellDragUuid(const QMimeData *mimeData) const;

	/* How a dragged name becomes the UUID the list stores. Whoever owns the scene list sets this; without it
	 * the grid refuses drops rather than storing a name in a field whose whole contract is that a rename does
	 * not touch it. */
	using SceneUuidResolver = std::function<QString(const QString &name)>;
	void SetSceneUuidResolver(SceneUuidResolver resolver);

	/* Whether this widget can take a scene drag at all: the resolver, because a name that cannot become a UUID
	 * would be stored in the field whose entire contract is that a rename does not touch it.
	 *
	 * The **mode is deliberately not part of this answer.** Requiring Manual mode before a drop was worth
	 * accepting produced a drop cursor that said "no" with nothing to say why - Qt delivers no drop event to a
	 * target that ignored the enter event, so the dock's hint line, which is the thing that explains itself,
	 * could never be reached. A person at the window could not tell that design from a broken feature (and did
	 * not). What the mode decides is whether honouring the drag also changes the view; that is HandleSceneDrop's
	 * business, and it is announced. */
	bool CanTakeSceneDrops() const;

	/* The drop path as a callable, so the widget's own dropEvent and the UI probe (AGENTS 8 rule 1) drive the
	 * same code and cannot drift apart. Answers whether anything joined the list, and takes the whole decision:
	 * a drop in All mode joins the manual list **and switches the view to Manual**, announcing both through
	 * sceneDroppedToManual(), because a person who releases a scene over this dock asked to see that scene; a
	 * drop whose names resolve to nothing this collection has is refused and announced through
	 * sceneDropRejected(). */
	bool HandleSceneDrop(const QMimeData *mimeData);

	/* The two hints that keep the design's proportions. The grid **prefers two columns** of the theme's cell
	 * width - the reference is a ~310 px list of two 154 px cells - and its floor is one full cell, below which
	 * the names elide and the grid stops being readable. ColumnCount rounds the column count to the nearer
	 * number rather than always up, so a dock that is one pixel past a multiple of the cell width still gets the
	 * columns it asked for instead of an extra narrow one. The old grid needed no hints because it shared the
	 * Scenes dock's column, which carries a 150 px fixed spacer for the same reason. */
	QSize minimumSizeHint() const override;
	QSize sizeHint() const override;

	/* Restate both halves of the grid's look. Called when the dock is shown and on a theme change: a style
	 * re-polish re-applies the qproperties above but does not resize the cells, and the "list-grid" property
	 * lives on the parent, which a re-parent (floating the dock) can change. */
	void RefreshGrid();

protected:
	void resizeEvent(QResizeEvent *event) override;
	void showEvent(QShowEvent *event) override;
	void rowsInserted(const QModelIndex &parent, int start, int end) override;

	/* The three mouse handlers are the click-versus-drag split: the press arms the gesture and lets the base
	 * class select as it always has (suppressing the selection would leave a drag with nothing to drag), the
	 * move classifies it against Qt's own drag distance, and the release announces the verdict - which is the
	 * moment a click becomes an activation and a drag becomes a reorder that activates nothing.
	 *
	 * The move handler has a second job: it is where a cell drag is *started*, because QListView will not do
	 * it - the view is DropOnly by the same deliberate decision the header spells out, and a DragOnly or
	 * InternalMove mode would hand every cell drag to Qt's model, which is the manual list. */
	void mousePressEvent(QMouseEvent *event) override;
	void mouseMoveEvent(QMouseEvent *event) override;
	void mouseReleaseEvent(QMouseEvent *event) override;

	/* The three drag events are overridden rather than delegated to the base class on purpose: QListView's own
	 * drop path asks its **model**, and this widget's model has no idea what a scene is. Each one answers with
	 * the same question - is this a scene drag, and is there a manual list to add it to - so the cursor, the
	 * highlight and the drop cannot disagree with each other. */
	void dragEnterEvent(QDragEnterEvent *event) override;
	void dragMoveEvent(QDragMoveEvent *event) override;
	void dropEvent(QDropEvent *event) override;

signals:
	/* The dock being shown, as an **event** rather than as QDockWidget::visibilityChanged. The distinction is
	 * the whole reason this exists: the Docks menu does not call setVisible on the dock, it triggers the
	 * toggleViewAction, and setupDockAction (frontend/widgets/OBSBasic_Docks.cpp) runs that through a
	 * QSignalBlocker - so visibilityChanged is never emitted on the one path a person actually uses. A dock
	 * whose rows are populated by that signal comes up empty from the menu and full from a direct setVisible,
	 * which is how the grid shipped broken while its gate was green (the gate drove setVisible). An event
	 * cannot be blocked this way: a widget that becomes visible is shown, and this fires. */
	void gridShown();

	/* The two facts the app has to hear, and the app alone answers them: restate the widgets that show the mode,
	 * rebuild the rows, and write the collection file. The grid does not save, does not rebuild itself, and does
	 * not know what a scene collection is - it is the view of one. */
	void modeChanged(SceneGridList::Mode mode);
	void manualListChanged();

	/* A scene drag arrived that this widget could not honour: every name it carried resolved to nothing in the
	 * collection, or the owner never set the resolver. The grid then stays exactly where it was and says nothing
	 * else - what the person is told is the dock's hint line, which the app owns (AGENTS 9.14: a request that
	 * cannot be honoured is spoken). */
	void sceneDropRejected();

	/* A scene drag joined the manual list. `added` counts the scenes that were not already in it, and
	 * `switchedFromAll` says the grid also moved its view to Manual to show them. These are the two numbers the
	 * app puts in the session log, so a drop is readable afterwards from the log and not only from the window -
	 * which is what the alternative (a silent view change) would have cost this dock. */
	void sceneDroppedToManual(int added, bool switchedFromAll);

	/* The press on a cell has said which of the two it was (the partner of ActivationPending above): a click
	 * makes the cell's scene the program scene, a drag has reordered the list and must activate nothing. The
	 * UUID names the cell the **press landed on**, not whatever is current when the signal is read - the rows
	 * are rebuilt on the next event-loop turn, so a current item read afterwards can be a different cell. */
	void pressGestureFinished(const QString &uuid, bool wasDrag);

	/* A cell drag was asked for and moved nothing, for one of the two reasons a person cannot see for
	 * themselves: the dock is showing All, where there is no order of its own to edit, or the cell it was told
	 * to move is no longer in the list. The app owns what is said (AGENTS 9.14) - the same division
	 * sceneDropRejected() draws for a drop. */
	void cellDragRefused(const QString &uuid);

private:
	void ApplyGridStyle();
	void ApplyGridMetrics();
	int CellWidth() const;
	int CellHeight() const;
	int ColumnsWidth(int columns) const;
	int ColumnCount(int availableWidth) const;
	/* The one place the list grows, so a single drop of eight scenes emits manualListChanged() once. */
	bool AppendManualUuid(const QString &uuid);
	/* The one place a cell changes place, so a move emits manualListChanged() once and the two directions
	 * cannot drift apart. `delta` is -1 or +1. */
	bool ReorderCurrentScene(qsizetype delta);
	/* The other half of that pair: a **drop** moves a named cell to a row of the drawn cells. Private on
	 * purpose - the wire to it is a QDropEvent this widget answers, and calling this instead of delivering
	 * the event is how a drag shipped green while it could not land at all (AGENTS 9.14, and the lesson
	 * griddrag: was written for). */
	bool MoveCellToRow(const QString &uuid, qsizetype targetRow);
	/* Whether the UUID still draws a cell: the list can hold an entry whose scene was deleted this session
	 * (pruning waits for the load, where the scene set is final), and a drop counted against those rows would
	 * land the cell somewhere the eye cannot follow. ReorderCurrentScene walks past the same entries. */
	bool IsDrawnEntry(const QString &uuid) const;
	/* The index inside manualUuids of the `row`-th **drawn** cell, or -1 when the list holds fewer than that.
	 * The two numbering schemes differ by exactly the entries above, and the drop speaks the drawn one because
	 * that is what the cursor was over. */
	qsizetype ManualIndexForCellRow(qsizetype row) const;
	/* The modal drag for the cell the armed press landed on. Split out of the move handler so the bytes a cell
	 * drag carries (BuildCellMime) can be measured without entering QDrag::exec(), which runs a nested event
	 * loop and would park a timer-driven probe step with no later step left to answer it. */
	void StartCellDrag();

	Mode mode = Mode::All;
	QStringList manualUuids;
	SceneUuidResolver uuidResolver;

	/* The press being waited out, the cell it landed on, and whether the right button is down (which selects
	 * and must never activate). See ActivationPending() and components/PressGesture.hpp. */
	PressGesture gesture;
	QString gestureUuid;
	bool rightPressed = false;
};
