#pragma once

#include <QApplication>
#include <QPoint>

/* The one definition of the difference between a click and a rearrange, shared by the two surfaces
 * that show scenes: the Scenes dock's tree (SceneTreeView) and the Scene Grid dock (SceneGridList).
 *
 * Why it exists at all: a view that follows the selection switches the scene **on press**, because
 * QAbstractItemView sets the current index inside mousePressEvent - long before a drag could begin.
 * Both docks hang their activation off that selection, so the press that was meant to *move* a row
 * had already made it the live scene: measured 2026-12-10, dragging a scene to another place in the
 * Scenes list while a stream was up put that scene on air, and the session log said
 * "User switched to scene". A rearrangement is not a choice of scene, so the activation has to wait
 * until the gesture has revealed which of the two it was.
 *
 * Two rules, and the reasons they are the shape they are:
 *
 *  - Only a plain left press **on an item** arms a gesture. A press on blank space (which starts a
 *    rubber band), on a second button, or with Ctrl/Shift held (multi-select) stays entirely the
 *    view's own business, untouched - deferring those would break behaviours nobody asked about.
 *
 *  - It becomes a rearrange when the cursor leaves the press point by more than
 *    QApplication::startDragDistance(), compared exactly the way Qt compares it (qAbs per axis,
 *    strict >). That number is the one QAbstractItemView::mouseMoveEvent uses to decide whether to
 *    call startDrag(); borrowing it is what keeps "far enough to be a drag" and "far enough that Qt
 *    drags" from ever disagreeing - two thresholds would put a dead zone, or an overlap, between the
 *    highlight and the activation.
 *
 * What is deliberately NOT suppressed here is the **selection**. Qt's InternalMove drags the
 * selection, so a view whose press-time selection had been suppressed would have nothing to drag and
 * could not reorder at all. The highlight therefore stays Qt-native, and only what the application
 * *does* with a selection change is deferred to the release.
 *
 * This class carries the position and the verdict, and nothing else: what the owner remembers about
 * the press is its own business, and the two surfaces need different things - the tree keeps a
 * QPersistentModelIndex (rows move under a reorder, and a scene lives in a folder whose row number
 * means nothing elsewhere), the grid keeps a scene UUID (its cells are thrown away and rebuilt on the
 * next event-loop turn, so a row number read after a press can describe a different cell). Neither
 * can activate from the view's current index either: currentChanged does not fire for a press on the
 * item that is already current, and after a rearrange the highlight is left sitting on the dropped
 * row - which is precisely the row the person clicks next to make it live.
 */
class PressGesture {
public:
	/* The press, at the position the event reported (viewport coordinates, which is what NoteMove is
	 * compared against). */
	void Begin(const QPoint &at)
	{
		startPos = at;
		armed = true;
		dragged = false;
		lastDragged = false;
	}

	/* Every move while the button is down. Compare per axis, as Qt does. */
	void NoteMove(const QPoint &at)
	{
		if (!armed || dragged)
			return;
		const QPoint moved = at - startPos;
		if (qAbs(moved.x()) > QApplication::startDragDistance() ||
		    qAbs(moved.y()) > QApplication::startDragDistance())
			dragged = true;
	}

	/* The view's own drag start, which is authoritative: a drag is a drag whatever decided it, and a
	 * style is free to change the distance. */
	void NoteDrag() { dragged = true; }

	/* True from the press until the release: the window in which the application must keep the scene
	 * it has. */
	bool Armed() const { return armed; }

	/* Only meaningful while Armed(): has the gesture travelled far enough to be a rearrange. */
	bool WasDrag() const { return dragged; }

	/* The verdict on the gesture that just finished, kept until the next press makes the question stale.
	 *
	 * This exists because the release, not the move, is the event a view can always be counted on to see: a
	 * QAbstractScrollArea viewport is free to filter a pointer-move that carries no button, and the harness
	 * drives its gestures exactly that way (measured 2026-12-10 - the grid classified from the posted move, the
	 * tree classified nothing until its release did). A caller that asked only WasDrag() mid-gesture would read
	 * "click" about a rearrange the widget had not yet finished deciding, so the decision is kept past the
	 * release instead of being thrown away with it. */
	bool LastWasDrag() const { return lastDragged; }

	/* The release. The return says which of the two the gesture turned out to be - true means the
	 * owner should now do what a click does. Disarms either way, so a release that arrives without a
	 * press (a popup eaten by the window manager, a grab lost to a menu) answers false rather than
	 * activating something nobody pressed. */
	bool EndAsClick()
	{
		if (!armed)
			return false;
		const bool clicked = !dragged;
		Reset();
		return clicked;
	}

	void Reset()
	{
		lastDragged = dragged;
		armed = false;
		dragged = false;
	}

private:
	QPoint startPos;
	bool armed = false;
	bool dragged = false;
	bool lastDragged = false;
};
