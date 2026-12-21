#pragma once

#include <QWidget>
#include <QTreeView>
#include <QStandardItemModel>
#include <QPersistentModelIndex>
#include <QSortFilterProxyModel>
#include <QPointer>
#include <QString>
#include <QVector>
#include <functional>
#include <QListWidget>
#include <QMimeData>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QStyledItemDelegate>
#include <QColor>

#include "PressGesture.hpp" /* the click-vs-rearrange gesture both scene surfaces share */

// Per-folder sort mode
enum class SceneSortMode : int {
	SortNone = 0,      // Manual ordering (no auto-sort)
	SortAZ = 1,        // Alphabetical A→Z
	SortZA = 2,        // Alphabetical Z→A
	SortByLastUsed = 3 // Most recently active scene first
};

// Per-folder display mode
enum class FolderDisplayMode : int {
	Expanded = 0, // Arrow down, shows all children
	Compact = 1,  // Dot indicator, shows pinned + limited children
	Collapsed = 2 // Arrow right, hides all children
};

#include <obs.h>

// A tree-based scene organiser that supports nested folders and drag-and-drop
// reordering. Replaces the old flat QListWidget-based SceneTree.
//
// Architecture (following StreamUP's proven approach):
//   - Custom QStandardItemModel handles dropMimeData() for cross-parent moves
//   - Custom QTreeView lets Qt's normal InternalMove flow work
//   - QSortFilterProxyModel enables search/filtering
//   - Custom MIME format stores raw QStandardItem* pointers
//
// The model hierarchy is:
//   root (hidden)
//     ├── "Folder A" (folder item)
//     │     ├── "Scene 1" (scene item)
//     │     └── "Sub Folder" (folder item)
//     │           └── "Scene 2" (scene item)
//     └── "Scene 3" (scene item, at root level)
//
// Scenes are identified by their OBS source name. Folders are purely
// organisational — they do not map to any OBS concept.

// Custom model that handles drag-and-drop moves via dropMimeData().
// Uses takeRow() + insertRow() for safe cross-parent moves.
class SceneTreeModel : public QStandardItemModel {
	Q_OBJECT

public:
	explicit SceneTreeModel(QObject *parent = nullptr);

	Qt::DropActions supportedDropActions() const override;
	/* Copy as well as Move. QAbstractItemView asks the **model** what a drag may do, and an action the model
	 * never offered cannot be the action a drop finishes with - which matters here because a target that wants
	 * to *reference* scenes (the scene grid's manual list) must refuse Move: a drag that finishes as MoveAction
	 * makes this view delete the rows it handed out. SceneTreeView::startDrag carries the same widening for the
	 * InternalMove path, which bypasses this question; the model is the one place a gate can read it. */
	Qt::DropActions supportedDragActions() const override;
	Qt::ItemFlags flags(const QModelIndex &index) const override;
	QStringList mimeTypes() const override;
	QMimeData *mimeData(const QModelIndexList &indexes) const override;
	bool dropMimeData(const QMimeData *data, Qt::DropAction action, int row, int column,
			  const QModelIndex &parent) override;

signals:
	void modelChanged();
};

// Custom view that lets Qt's normal InternalMove flow work.
// The only intervention: after the base dropEvent (which triggers the model's
// dropMimeData), set the action to Copy so the view doesn't try to delete
// originals that are already moved.
class SceneTreeView : public QTreeView {
	Q_OBJECT

public:
	explicit SceneTreeView(QWidget *parent = nullptr);

	/* True from the moment a plain left press lands on a row until that press has revealed itself as a
	 * click or as a rearrange - and for the whole time the right button is down, which is a press that
	 * must never activate anything. The application keeps the scene it already has during this window:
	 * the row the highlight moved to may be a row that is only being carried somewhere. Why the answer
	 * cannot be given at the press is in components/PressGesture.hpp. */
	bool ActivationPending() const { return gesture.Armed() || rightPressed; }

	/* The verdict taken so far, readable while the gesture is still in flight: a step that posted a move
	 * asks this to be sure the move was classified, instead of inferring it from the absence of a switch. */
	bool ActivationWasDrag() const { return gesture.WasDrag(); }

	/* The verdict on the gesture that has just ended, kept one step past the release: the tree decides at the
	 * release (a posted move need not reach a scroll area's viewport), so a step that asked only the mid-gesture
	 * question would read "click" about a rearrange the widget had decided a moment later. */
	bool ActivationLastWasDrag() const { return gesture.LastWasDrag(); }

	/* The item the pending press landed on - the widget's OWN read of what it armed, which is what
	 * scenegesture:/gridgesture: print beside the name the step asked for: if the press landed somewhere else
	 * than the row the step meant, the whole gesture measured the wrong thing, and only the widget knows.
	 *
	 * A QPersistentModelIndex and not a row: the press may be sitting on a scene inside a folder (a row number
	 * means nothing without its parent), and the rows move under the very gesture being waited out. */
	const QPersistentModelIndex &ActivationTarget() const { return gestureTarget; }

signals:
	void branchClicked(const QModelIndex &index);
	void doubleClicked(const QModelIndex &index);
	/* The press has said which of the two it was. wasDrag false means: activate the row the press
	 * landed on - through this signal, and NOT by waiting for currentChanged, because a press on the
	 * row that is already current changes nothing and emits nothing, and after a rearrange the
	 * highlight sits on the dropped row, which is exactly the row the person clicks next to make it
	 * live. */
	void pressGestureFinished(const QModelIndex &index, bool wasDrag);

protected:
	void startDrag(Qt::DropActions supportedActions) override;
	void dragEnterEvent(QDragEnterEvent *event) override;
	void dragMoveEvent(QDragMoveEvent *event) override;
	void dropEvent(QDropEvent *event) override;
	void mousePressEvent(QMouseEvent *event) override;
	void mouseMoveEvent(QMouseEvent *event) override;
	void mouseReleaseEvent(QMouseEvent *event) override;
	void mouseDoubleClickEvent(QMouseEvent *event) override;

private:
	PressGesture gesture;
	QPersistentModelIndex gestureTarget;
	bool rightPressed = false;
};

// Item delegate that paints a coloured rounded-rectangle background behind
// rows whose item carries a QColor in the SceneColorRole data slot.
// Rows without a colour are painted by the default style (theme).
class CustomColorDelegate : public QStyledItemDelegate {
	Q_OBJECT

public:
	CustomColorDelegate(SceneTreeModel *model, QSortFilterProxyModel *proxy, QObject *parent = nullptr);
	void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;

private:
	SceneTreeModel *model;
	QSortFilterProxyModel *proxy;
};

// Custom proxy model that adds Compact-mode filtering on top of text search.
// In Compact mode, only pinned children + first N non-pinned children are visible.
class SceneTreeProxyModel : public QSortFilterProxyModel {
	Q_OBJECT

public:
	explicit SceneTreeProxyModel(QObject *parent = nullptr);

	QModelIndex mapToSource(const QModelIndex &proxyIndex) const override;

protected:
	bool filterAcceptsRow(int row, const QModelIndex &parent) const override;

private:
	SceneTreeModel *sourceModel;
};

class SceneTree : public QWidget {
	Q_OBJECT

public:
	explicit SceneTree(QWidget *parent = nullptr);
	~SceneTree() override;

	// --- Scene management ---------------------------------------------------

	void AddScene(const QString &name, obs_scene_t *scene, const QString &folderPath = {});
	void RemoveScene(obs_scene_t *scene);
	void SetCurrentScene(obs_scene_t *scene);
	obs_scene_t *GetCurrentScene() const;
	int SceneCount() const;
	void EnumerateScenes(const std::function<void(const QString &, obs_scene_t *)> &callback) const;
	QStandardItem *FindSceneItem(const QString &name) const;
	QString GetSceneFolderPath(const QStandardItem *sceneItem) const;

	// --- Scene / folder colour ----------------------------------------------

	void SetItemColor(QStandardItem *item, const QColor &color);
	QColor GetItemColor(const QStandardItem *item) const;
	void ClearItemColor(QStandardItem *item);

	// --- Reordering ---------------------------------------------------------

	void MoveSceneUp(obs_scene_t *scene);
	void MoveSceneDown(obs_scene_t *scene);
	void MoveSceneToTop(obs_scene_t *scene);
	void MoveSceneToBottom(obs_scene_t *scene);

	// --- Folder management --------------------------------------------------

	bool AddFolder(const QString &name, const QString &parentPath = {});
	void RemoveFolder(const QString &path);
	void RemoveFolderAndScenes(const QString &path);
	bool RenameFolder(const QString &path, const QString &newName);
	void MoveSceneToFolder(obs_scene_t *scene, const QString &folderPath);
	QString GetNextFolderName(const QString &parentPath = {}) const;

	// --- Per-folder sorting -------------------------------------------------

	SceneSortMode GetFolderSortMode(const QStandardItem *folder) const;
	void SetFolderSortMode(QStandardItem *folder, SceneSortMode mode);
	void ApplyFolderSort(QStandardItem *folder);
	void ApplyAllSorts();
	void MarkSceneActive(obs_scene_t *scene);
	void SetFolderSortModeByPath(const QString &path, SceneSortMode mode);
	SceneSortMode GetFolderSortModeByPath(const QString &path) const;

	// --- Folder display mode ------------------------------------------------

	FolderDisplayMode GetFolderDisplayMode(const QStandardItem *folder) const;
	void SetFolderDisplayMode(QStandardItem *folder, FolderDisplayMode mode);
	int GetCompactLimit(const QStandardItem *folder) const;
	void SetCompactLimit(QStandardItem *folder, int limit);
	FolderDisplayMode GetFolderDisplayModeByPath(const QString &path) const;
	void SetFolderDisplayModeByPath(const QString &path, FolderDisplayMode mode);
	void SetCompactLimitByPath(const QString &path, int limit);

	// --- Scene pinning ------------------------------------------------------

	bool IsScenePinned(const QStandardItem *item) const;
	void ToggleScenePin(QStandardItem *item);
	void ToggleScenePinByName(const QString &name);

	// --- Layout persistence (per-profile via scene collection) --------------

	QString SaveLayout() const;
	void LoadLayout(const QString &json);

	// --- UI helpers ---------------------------------------------------------

	void Clear();
	void ExpandAll();
	void CollapseAll();

	QTreeView *GetTreeView() const { return treeView; }
	QString SceneNameAt(const QPoint &pos) const;
	QString FolderPathAt(const QPoint &pos) const;
	QString GetSelectedFolderPath() const;

	// Search: filter the tree by text. Empty string shows all.
	void SetFilterText(const QString &text);

signals:
	void customContextMenuRequested(const QPoint &pos);
	void sceneSelectionChanged();
	void sceneDoubleClicked();
	void scenesReordered();
	void layoutChanged();
	void addSceneRequested();
	void addFolderRequested();

private:
	SceneTreeView *treeView;
	SceneTreeModel *model;
	SceneTreeProxyModel *proxyModel;
	obs_scene_t *currentScene = nullptr;
	int lastUsedCounter = 0;
	bool isSorting = false;
	bool isSyncingExpand = false;
	// Set while the search filter is being applied so that the incidental
	// current-index changes (rows hidden/shown) do not switch the active scene.
	bool isFiltering = false;

	// Internal helpers
	/* The item a reorder happens inside, never null. QStandardItem::parent() answers null for a child of the
	 * invisible root - every scene that is not in a folder - and the four SceneTree::MoveScene* functions used
	 * to dereference that pointer straight (crash 2026-12-10 17-42-10: c0000005 in qt6gui.dll behind
	 * SceneTree::MoveSceneDown). The body carries the whole read; the four read this one answer so they cannot
	 * drift from it again. */
	QStandardItem *ReorderParentOf(const QStandardItem *item) const;
	QStandardItem *CreateFolderItem(const QString &name);
	QStandardItem *CreateSceneItem(const QString &name, obs_scene_t *scene);
	/* The one placement rule for a row the person has just **created** - AddScene and AddFolder both route
	 * through it, so "add a scene into the folder I right-clicked" and "add a folder inside it" answer the
	 * same question the same way. The body carries the whole read. */
	void PlaceCreatedChild(QStandardItem *parent, QStandardItem *item);
	void ExpandFolderForRow(QStandardItem *folder);
	QStandardItem *FindOrCreateFolderPath(const QString &path);
	QStandardItem *FindFolderByPath(const QString &path) const;
	static bool IsFolderItem(const QStandardItem *item);
	static bool IsSceneItem(const QStandardItem *item);

	void EnumerateScenesImpl(const QStandardItem *parent,
				 const std::function<void(const QString &, obs_scene_t *)> &callback) const;

	void onItemSelectionChanged();
	/* The single decision of "which scene is the app showing", shared by the immediate path (the
	 * keyboard, a programmatic SetCurrentScene, a release that was not armed by a press) and by the
	 * release of a click. It writes currentScene and emits sceneSelectionChanged, together or not at
	 * all - the two must never be seen apart. */
	void ActivateIndex(const QModelIndex &proxyIndex);
	void onSearchTextChanged(const QString &text);
	void updateFolderIcon(QStandardItem *folderItem);
};
