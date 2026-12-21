#include "SceneTree.hpp"

#include "SceneDragMime.hpp"

#include <obs.h>
#include <obs-frontend-api.h>

#include <QHeaderView>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonDocument>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QTimer>
#include <QDropEvent>
#include <QMimeData>
#include <QStyle>
#include <QPainter>
#include <QPixmap>
#include <QApplication>
#include <QPushButton>
#include <functional>
#include <algorithm>

// Custom data roles for scene items
enum SceneItemRole {
	SceneNameRole = Qt::UserRole + 10,
	SceneObsRefRole = Qt::UserRole + 11,
	ItemTypeRole = Qt::UserRole + 12, // "scene" or "folder"
	SceneColorRole = Qt::UserRole + 13,
	FolderSortModeRole = Qt::UserRole + 14,     // SceneSortMode stored as int
	SceneLastUsedRole = Qt::UserRole + 15,      // int counter for last-used ordering
	FolderDisplayModeRole = Qt::UserRole + 16,  // FolderDisplayMode stored as int
	FolderCompactLimitRole = Qt::UserRole + 17, // int: how many non-pinned to show in Compact mode
	ScenePinnedRole = Qt::UserRole + 18,        // bool: whether scene is pinned
};

static constexpr const char *kItemTypeScene = "scene";
static constexpr const char *kItemTypeFolder = "folder";
static constexpr const char *kMimeFormat = "application/x-obs-scenetree";

// Helper: create a small filled-circle icon for pin/compact indicators
static QIcon MakeDotIcon(const QColor &color, int size = 10)
{
	QPixmap pm(size, size);
	pm.fill(Qt::transparent);
	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing);
	p.setPen(Qt::NoPen);
	p.setBrush(color);
	p.drawEllipse(1, 1, size - 2, size - 2);
	return QIcon(pm);
}

// Helper: composite a small dot onto an existing icon (for compact folder indicator)
static QIcon MakeCompactFolderIcon(const QIcon &baseIcon, const QColor &dotColor)
{
	QPixmap base = baseIcon.pixmap(16, 16);
	QPixmap pm(base.size());
	pm.fill(Qt::transparent);
	QPainter p(&pm);
	p.drawPixmap(0, 0, base);
	// Draw a small dot in the bottom-right corner
	int dotSize = 6;
	int x = base.width() - dotSize;
	int y = base.height() - dotSize;
	p.setPen(Qt::NoPen);
	p.setBrush(dotColor);
	p.drawEllipse(x, y, dotSize, dotSize);
	return QIcon(pm);
}

// ============================================================================
// SceneTreeModel — handles drag-and-drop moves via dropMimeData()
// ============================================================================

SceneTreeModel::SceneTreeModel(QObject *parent) : QStandardItemModel(parent)
{
	setHorizontalHeaderLabels({QString()});
}

Qt::DropActions SceneTreeModel::supportedDropActions() const
{
	return Qt::MoveAction;
}

Qt::DropActions SceneTreeModel::supportedDragActions() const
{
	/* Move for the tree's own reorder, and Copy for the target that only wants to *name* the scenes it is handed
	 * - the scene grid's manual list. Qt honours a target's setDropAction() only for an action that was offered,
	 * and the action a drag finishes with decides whether this view deletes the rows it gave away, so an answer
	 * of MoveAction alone would have made "reference a scene" mean "lose a scene". */
	return Qt::MoveAction | Qt::CopyAction;
}

Qt::ItemFlags SceneTreeModel::flags(const QModelIndex &index) const
{
	if (!index.isValid())
		return Qt::ItemIsDropEnabled;

	return Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled;
}

QStringList SceneTreeModel::mimeTypes() const
{
	/* Two formats on purpose. The pointer blob is what dropMimeData() needs to move rows inside this model;
	 * the names are for a target that wants to *reference* scenes without moving them - the scene grid's
	 * manual list - and cannot use a pointer it has no business dereferencing. See components/SceneDragMime.hpp. */
	return QStringList() << kMimeFormat << QLatin1String(kObsSceneDragMime);
}

QMimeData *SceneTreeModel::mimeData(const QModelIndexList &indexes) const
{
	if (indexes.isEmpty())
		return nullptr;

	QMimeData *mimeData = new QMimeData();

	// Collect unique items, discarding children of folders also being dragged
	QList<QStandardItem *> items;
	for (const QModelIndex &index : indexes) {
		if (index.column() != 0 || !index.isValid())
			continue;
		if (QStandardItem *item = itemFromIndex(index)) {
			if (!items.contains(item))
				items.append(item);
		}
	}

	QList<QStandardItem *> topLevel;
	for (QStandardItem *item : items) {
		bool insideDraggedFolder = false;
		for (QStandardItem *ancestor = item->parent(); ancestor; ancestor = ancestor->parent()) {
			if (items.contains(ancestor)) {
				insideDraggedFolder = true;
				break;
			}
		}
		if (!insideDraggedFolder)
			topLevel.append(item);
	}

	if (topLevel.isEmpty()) {
		delete mimeData;
		return nullptr;
	}

	QByteArray bytes;
	const int count = topLevel.size();
	bytes.append(reinterpret_cast<const char *>(&count), sizeof(int));
	for (QStandardItem *item : topLevel) {
		bytes.append(reinterpret_cast<const char *>(&item), sizeof(QStandardItem *));
	}

	mimeData->setData(kMimeFormat, bytes);

	/* Name the dragged scenes as well, for the referencing targets. A dragged folder contributes the scenes
	 * inside it, which is what a person expects when they grab a folder: the tree takes the folder, the grid
	 * takes its contents. */
	QStringList names;
	std::function<void(const QStandardItem *)> collectNames = [&](const QStandardItem *item) {
		if (!item)
			return;
		if (item->data(ItemTypeRole).toString() == kItemTypeScene) {
			names.append(item->text());
			return;
		}
		for (int i = 0; i < item->rowCount(); ++i)
			collectNames(item->child(i));
	};
	for (QStandardItem *item : topLevel)
		collectNames(item);
	EncodeObsSceneDragNames(mimeData, names);

	return mimeData;
}

bool SceneTreeModel::dropMimeData(const QMimeData *data, Qt::DropAction action, int row, int column,
				  const QModelIndex &parent)
{
	Q_UNUSED(action)
	Q_UNUSED(column)

	if (!data->hasFormat(kMimeFormat))
		return false;

	// Resolve the target parent item
	QStandardItem *parentItem = itemFromIndex(parent);
	if (!parentItem)
		parentItem = invisibleRootItem();

	// If dropping on a scene (not a folder), place beside it in its parent
	if (parentItem->data(ItemTypeRole).toString() == kItemTypeScene) {
		QStandardItem *sceneParent = parentItem->parent();
		if (!sceneParent)
			sceneParent = invisibleRootItem();
		row = parentItem->row() + 1;
		parentItem = sceneParent;
	}

	// Ensure valid row
	if (row < 0)
		row = parentItem->rowCount();

	QByteArray bytes = data->data(kMimeFormat);
	if (bytes.size() < static_cast<int>(sizeof(int)))
		return false;

	const char *ptr = bytes.constData();
	const int count = *reinterpret_cast<const int *>(ptr);
	ptr += sizeof(int);

	for (int i = 0; i < count && (ptr + sizeof(QStandardItem *)) <= (bytes.constData() + bytes.size()); ++i) {
		QStandardItem *originalItem = *reinterpret_cast<QStandardItem *const *>(ptr);
		ptr += sizeof(QStandardItem *);

		if (!originalItem)
			continue;

		// Prevent dropping a folder into its own subtree
		bool intoItself = false;
		for (QStandardItem *walk = parentItem; walk; walk = walk->parent()) {
			if (walk == originalItem) {
				intoItself = true;
				break;
			}
		}
		if (intoItself)
			continue;

		QStandardItem *oldParent = originalItem->parent();
		if (!oldParent)
			oldParent = invisibleRootItem();
		const int oldRow = originalItem->row();

		// Use takeRow for atomic removal + retrieval
		QList<QStandardItem *> taken = oldParent->takeRow(oldRow);
		if (taken.isEmpty())
			continue;

		// Adjust row if we removed from the same parent above the target
		if (oldParent == parentItem && oldRow < row)
			--row;

		row = std::clamp(row, 0, parentItem->rowCount());
		parentItem->insertRow(row, taken);
		++row;
	}

	emit modelChanged();
	return true;
}

// ============================================================================
// SceneTreeView — lets Qt's normal InternalMove flow work
// ============================================================================

/* The one sentence that says a rearrange was refused an activation, printed by whichever half of the gesture
 * discovers it: startDrag() for a drag Qt itself ran, and the release handler for a press that travelled without
 * one (the harness's shape, and the shape a slow finger on a lagging tree can produce). Two witnesses, one
 * wording, so a session reads the same from either. */
static void LogRearrangeUnselected(const QString &rowName)
{
	blog(LOG_INFO, "Scene Tree: a press on '%s' became a drag - the scene it crossed stays unselected",
	     qUtf8Printable(rowName));
}

SceneTreeView::SceneTreeView(QWidget *parent) : QTreeView(parent) {}

void SceneTreeView::startDrag(Qt::DropActions supportedActions)
{
	/* Authoritative: whatever Qt decided to drag, this press is a rearrange and not a choice of scene.
	 * The flag has to be up before the call below, because the rows move inside it and the selection
	 * and current-index changes that move fires are the ones the activation is watching for. */
	gesture.NoteDrag();

	/* The name for the log line below, taken while the target is still standing. QPersistentModelIndex is not
	 * a model and has no data() (read qabstractitemmodel.h): ask a QModelIndex for it, which the implicit
	 * conversion hands over - and take it explicitly, since MSVC rejects a conversion run inside an auto
	 * declarator (C3536, AGENTS 3a). */
	const QModelIndex draggedRow = gestureTarget.isValid() ? QModelIndex(gestureTarget) : QModelIndex();
	const QString rowName = draggedRow.isValid() ? draggedRow.data(Qt::DisplayRole).toString()
						     : QStringLiteral("(none)");

	// Prune selection: if a folder and its children are both selected,
	// deselect the children (they travel with the folder).
	if (QItemSelectionModel *selection = selectionModel()) {
		const QModelIndexList selected = selection->selectedRows();
		for (const QModelIndex &index : selected) {
			for (QModelIndex walk = index.parent(); walk.isValid(); walk = walk.parent()) {
				if (selected.contains(walk)) {
					selection->select(index,
							  QItemSelectionModel::Deselect | QItemSelectionModel::Rows);
					break;
				}
			}
		}
	}

	/* Offer Copy as well as the model's Move. This is not cosmetic: QDropEvent::setDropAction() is only
	 * honoured for an action the drag offered, and an item view whose drag finished with MoveAction **deletes
	 * the rows it handed out** - which is how a reorder inside this tree works, and would be the destruction of
	 * a person's scene list when they merely referenced a scene by dropping it on the grid. The tree's own
	 * reorder still resolves to Move (its model is asked first and takes the row itself), and this view's
	 * dropEvent already rewrites the finished action to Copy for exactly the same reason. */
	QTreeView::startDrag(supportedActions | Qt::CopyAction);

	/* The drag is over, so the gesture is decided - and it must be dropped here and not left for a release.
	 * During a real drag Qt's drag manager holds the pointer, and the view is not guaranteed to see the
	 * MouseButtonRelease that ends it; a flag left armed would then keep this tree from ever activating a
	 * scene again, which is a worse defect than the one the guard fixes. The release that does arrive finds
	 * nothing outstanding and emits nothing - the correct verdict for a rearrange, which activates nobody. */
	LogRearrangeUnselected(rowName);
	gesture.Reset();
	gestureTarget = QPersistentModelIndex();
}

void SceneTreeView::dragEnterEvent(QDragEnterEvent *event)
{
	if (event->mimeData()->hasFormat(kMimeFormat))
		event->acceptProposedAction();
	QTreeView::dragEnterEvent(event);
}

void SceneTreeView::dragMoveEvent(QDragMoveEvent *event)
{
	if (event->mimeData()->hasFormat(kMimeFormat))
		event->acceptProposedAction();
	else
		event->ignore();
	QTreeView::dragMoveEvent(event);
}

void SceneTreeView::dropEvent(QDropEvent *event)
{
	// Let the base class handle the drop — this calls model->dropMimeData()
	// which performs the actual move.
	QTreeView::dropEvent(event);

	// The model has already moved the rows. Tell the view to treat this as a
	// copy so it doesn't try to delete the "originals" (which are already gone).
	if (event->isAccepted())
		event->setDropAction(Qt::CopyAction);
}

void SceneTreeView::mousePressEvent(QMouseEvent *event)
{
	/* Every path out of here starts from a clean gesture: a press that arms nothing (a second button,
	 * a modifier, the branch arrow, blank space) must not leave an armed one standing from an earlier
	 * press, or the release that follows it would activate something nobody clicked. This is also the
	 * belt for the right button: if a context menu ever swallows the release, the next press - of any
	 * kind, and the left one that matters - clears the flag on its way in. */
	gesture.Reset();
	gestureTarget = QPersistentModelIndex();
	rightPressed = false;

	if (event->button() == Qt::RightButton) {
		/* The right button may select, and it must never activate. Nothing downstream needs it to: the
		 * scene menu takes its subject from the cursor position (OBSBasic::on_scenes_customContextMenuRequested
		 * asks SceneTree::SceneNameAt / FolderPathAt for the pos it was handed), and a person opening
		 * the menu on a scene to rename or delete it had their own preview cut to that scene by the
		 * press - the report of 2026-12-10, which is the same defect the rearrange half of this class
		 * fixes, wearing a menu's clothes. */
		rightPressed = true;
	} else if (event->button() == Qt::LeftButton) {
		QModelIndex index = indexAt(event->pos());
		if (index.isValid()) {
			// Check if click is in the branch/arrow area
			int depth = 0;
			QModelIndex parent = index.parent();
			while (parent.isValid()) {
				depth++;
				parent = parent.parent();
			}
			int branchWidth = (depth + 1) * indentation();
			if (event->pos().x() < branchWidth) {
				emit branchClicked(index);
				event->accept();
				return;
			}

			/* A plain left press on a row arms the gesture, and the activation waits for the release:
			 * the press cannot answer the question the release answers, which is whether this finger is
			 * choosing a scene or carrying one somewhere else (PressGesture.hpp). With Ctrl/Shift held it
			 * arms nothing - that press is a multi-select, whose selection semantics belong to the view
			 * exactly as they are, and a deferred one would move the rubber band's behaviour too. */
			if (event->modifiers() == Qt::NoModifier) {
				gesture.Begin(event->pos());
				gestureTarget = index;
			}
		}
	}
	QTreeView::mousePressEvent(event);
}

void SceneTreeView::mouseMoveEvent(QMouseEvent *event)
{
	/* Classified before the base class sees the move, so the verdict is up when Qt decides to call
	 * startDrag() - and the rows move inside that call, with their selection and current-index changes
	 * arriving while the flag already says "this is a rearrange". */
	gesture.NoteMove(event->pos());

	QTreeView::mouseMoveEvent(event);
}

void SceneTreeView::mouseReleaseEvent(QMouseEvent *event)
{
	/* The base first: Qt finishes the selection, emits clicked() for the button, and the context menu
	 * for a right release is raised from inside it. The verdict is taken from the same press the
	 * gesture was armed by, and both halves of it are dropped here - so a release with no press behind
	 * it, or a second release of one press, says nothing at all.
	 *
	 * The release position is read as a move would be, and it is not a formality: a drag's release lands where
	 * the finger stopped, far from the press, and a click's lands on it - which makes the release the one event
	 * that can always be trusted to answer the question (a QAbstractScrollArea viewport is free to filter a
	 * pointer-move that carries no button, and the harness drives gestures exactly that way - measured
	 * 2026-12-10: the tree classified nothing from its posted move while the grid did). The authoritative
	 * half stays startDrag(), which marks any drag Qt itself began, including one carried back to its own
	 * starting point. */
	gesture.NoteMove(event->pos());

	const bool announced = gestureTarget.isValid();
	const bool clicked = gesture.EndAsClick();
	const QModelIndex target = announced ? QModelIndex(gestureTarget) : QModelIndex();
	gestureTarget = QPersistentModelIndex();

	if (event->button() == Qt::RightButton)
		rightPressed = false;

	QTreeView::mouseReleaseEvent(event);

	if (event->button() == Qt::LeftButton && announced)
		emit pressGestureFinished(target, !clicked);
}

void SceneTreeView::mouseDoubleClickEvent(QMouseEvent *event)
{
	QTreeView::mouseDoubleClickEvent(event);

	if (event->button() == Qt::LeftButton) {
		QModelIndex index = indexAt(event->pos());
		if (index.isValid())
			emit doubleClicked(index);
	}
}

// ============================================================================
// CustomColorDelegate — paints coloured row backgrounds for items with a
// colour set in SceneColorRole. Rows without a colour use the default style.
// ============================================================================

CustomColorDelegate::CustomColorDelegate(SceneTreeModel *model, QSortFilterProxyModel *proxy, QObject *parent)
	: QStyledItemDelegate(parent),
	  model(model),
	  proxy(proxy)
{
}

void CustomColorDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
	if (!index.isValid() || !model) {
		QStyledItemDelegate::paint(painter, option, index);
		return;
	}

	// Map from proxy index to source index
	QModelIndex sourceIndex = index;
	if (proxy)
		sourceIndex = proxy->mapToSource(index);

	QStandardItem *item = model->itemFromIndex(sourceIndex);
	if (!item) {
		QStyledItemDelegate::paint(painter, option, index);
		return;
	}

	QColor customColor = item->data(SceneColorRole).value<QColor>();

	if (!customColor.isValid()) {
		// No colour set — let the theme paint this row normally.
		QStyledItemDelegate::paint(painter, option, index);
	} else {
		const bool isSelected = option.state & QStyle::State_Selected;
		const bool isHovered = option.state & QStyle::State_MouseOver;

		QColor bgColor = customColor;
		if (isSelected) {
			bgColor = customColor.lighter(120);
		} else if (isHovered) {
			bgColor = customColor.lighter(110);
		}

		// Ensure text contrast
		QColor textColor = (bgColor.lightness() > 160) ? QColor(30, 30, 30) : QColor(240, 240, 240);

		painter->save();
		painter->setRenderHint(QPainter::Antialiasing, true);

		QRect rect = option.rect;
		rect.adjust(2, 1, -2, -1);
		painter->setPen(Qt::NoPen);
		painter->setBrush(bgColor);
		painter->drawRoundedRect(rect, 4, 4);
		painter->restore();

		// Let the base class paint icon + text with our contrast colour
		QStyleOptionViewItem modifiedOption = option;
		modifiedOption.palette.setColor(QPalette::Text, textColor);
		modifiedOption.palette.setColor(QPalette::HighlightedText, textColor);
		modifiedOption.backgroundBrush = QBrush(Qt::NoBrush);
		modifiedOption.state &= ~QStyle::State_HasFocus;
		modifiedOption.state &= ~QStyle::State_Selected;
		modifiedOption.state &= ~QStyle::State_MouseOver;

		QStyledItemDelegate::paint(painter, modifiedOption, index);
	}

	// Paint a dot indicator for folders in Compact mode (replaces the expand arrow)
	if (item->data(ItemTypeRole).toString() == kItemTypeFolder &&
	    item->data(FolderDisplayModeRole).toInt() == static_cast<int>(FolderDisplayMode::Compact)) {
		// Calculate depth from the proxy index
		int depth = 0;
		QModelIndex parent = index.parent();
		while (parent.isValid()) {
			depth++;
			parent = parent.parent();
		}

		const int indent = 16; // matches treeView->setIndentation(16)
		const int arrowX = depth * indent + indent / 2;
		const int centerY = option.rect.top() + option.rect.height() / 2;

		painter->save();
		painter->setRenderHint(QPainter::Antialiasing, true);

		// Erase the existing arrow by painting a small rect with background color
		QColor bgColor = option.palette.color(QPalette::Base);
		painter->setPen(Qt::NoPen);
		painter->setBrush(bgColor);
		painter->drawRect(arrowX - 6, centerY - 6, 12, 12);

		// Paint the dot
		QColor dotColor = option.palette.color(QPalette::Text);
		painter->setBrush(dotColor);
		painter->drawEllipse(QPoint(arrowX, centerY), 3, 3);
		painter->restore();
	}

	// Paint a pin indicator for pinned scenes (small golden dot before text)
	if (item->data(ItemTypeRole).toString() == kItemTypeScene && item->data(ScenePinnedRole).toBool()) {
		int depth = 0;
		QModelIndex parent = index.parent();
		while (parent.isValid()) {
			depth++;
			parent = parent.parent();
		}

		const int indent = 16;
		const int textX = option.rect.left() + (depth + 1) * indent + 4;
		const int centerY = option.rect.top() + option.rect.height() / 2;

		painter->save();
		painter->setRenderHint(QPainter::Antialiasing, true);
		painter->setPen(Qt::NoPen);
		painter->setBrush(QColor(255, 193, 7)); // Golden/amber pin color
		painter->drawEllipse(QPoint(textX - 2, centerY), 3, 3);
		painter->restore();
	}
}

// ============================================================================
// SceneTreeProxyModel — adds Compact-mode filtering on top of text search
// ============================================================================

SceneTreeProxyModel::SceneTreeProxyModel(QObject *parent) : QSortFilterProxyModel(parent) {}

QModelIndex SceneTreeProxyModel::mapToSource(const QModelIndex &proxyIndex) const
{
	if (!proxyIndex.isValid())
		return {};
	// Silently return invalid if the index doesn't belong to this proxy
	// (prevents Qt's "index from wrong model passed to mapToSource" warning)
	if (proxyIndex.model() != static_cast<const QAbstractItemModel *>(this))
		return {};
	return QSortFilterProxyModel::mapToSource(proxyIndex);
}

bool SceneTreeProxyModel::filterAcceptsRow(int row, const QModelIndex &parent) const
{
	// First apply the standard text filter (search)
	if (!QSortFilterProxyModel::filterAcceptsRow(row, parent))
		return false;

	// Get the source model
	auto *srcModel =
		static_cast<SceneTreeModel *>(const_cast<QAbstractItemModel *>(QSortFilterProxyModel::sourceModel()));
	if (!srcModel)
		return true;

	// 'parent' is a SOURCE model index (Qt passes source indices to filterAcceptsRow)
	QStandardItem *parentItem = srcModel->itemFromIndex(parent);
	if (!parentItem)
		parentItem = srcModel->invisibleRootItem();

	// Only apply Compact filtering to folder items
	if (parentItem->data(Qt::UserRole + 12).toString() != "folder")
		return true;

	int displayMode = parentItem->data(Qt::UserRole + 16).toInt();
	if (displayMode != 1) // Not Compact mode
		return true;

	// Get the child item at this row
	QStandardItem *child = parentItem->child(row, 0);
	if (!child)
		return false;

	// Pinned items are always visible
	bool isPinned = child->data(Qt::UserRole + 18).toBool();
	if (isPinned)
		return true;

	// Non-pinned: count how many non-pinned siblings before this row are visible
	int limit = parentItem->data(Qt::UserRole + 17).toInt();
	if (limit <= 0)
		limit = 3;

	int nonPinnedVisible = 0;
	for (int i = 0; i < row; i++) {
		QStandardItem *sibling = parentItem->child(i, 0);
		if (!sibling)
			continue;
		if (!sibling->data(Qt::UserRole + 18).toBool()) {
			// This sibling is non-pinned — check if it would be accepted by text filter
			if (QSortFilterProxyModel::filterAcceptsRow(i, parent)) {
				nonPinnedVisible++;
				if (nonPinnedVisible >= limit)
					return false; // Over the limit
			}
		}
	}

	return true;
}

// ============================================================================
// SceneTree — main component
// ============================================================================

SceneTree::SceneTree(QWidget *parent_) : QWidget(parent_)
{
	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);

	// Create model and proxy
	model = new SceneTreeModel(this);
	proxyModel = new SceneTreeProxyModel(this);
	proxyModel->setSourceModel(model);
	proxyModel->setFilterCaseSensitivity(Qt::CaseInsensitive);
	proxyModel->setRecursiveFilteringEnabled(true);

	// Create tree view
	treeView = new SceneTreeView(this);
	treeView->setModel(proxyModel);
	treeView->setFrameShape(QFrame::NoFrame);
	treeView->setDragDropMode(QAbstractItemView::InternalMove);
	treeView->setDefaultDropAction(Qt::MoveAction);
	treeView->setSelectionMode(QAbstractItemView::ExtendedSelection);
	treeView->setContextMenuPolicy(Qt::CustomContextMenu);
	treeView->setEditTriggers(QAbstractItemView::NoEditTriggers);
	treeView->setDropIndicatorShown(true);
	treeView->setExpandsOnDoubleClick(false);
	treeView->header()->hide();
	treeView->setIndentation(16);
	treeView->setRootIsDecorated(true);

	// Install colour delegate
	auto *colorDelegate = new CustomColorDelegate(model, proxyModel, this);
	treeView->setItemDelegate(colorDelegate);

	layout->addWidget(treeView);

	// Search bar at the bottom
	auto *searchEdit = new QLineEdit(this);
	searchEdit->setPlaceholderText("Search scenes...");
	searchEdit->setClearButtonEnabled(true);
	searchEdit->setFrame(false);
	auto *searchLayout = new QHBoxLayout();
	searchLayout->setContentsMargins(4, 2, 4, 2);
	searchLayout->addWidget(searchEdit);
	layout->addLayout(searchLayout);

	connect(treeView->selectionModel(), &QItemSelectionModel::currentChanged, this,
		&SceneTree::onItemSelectionChanged);
	/* The other half of the click-vs-rearrange decision, and the only way a scene becomes current by
	 * mouse: the press armed the gesture (see SceneTreeView::mousePressEvent) and the release says what
	 * it turned out to be.
	 *
	 * A drag activates nothing - the scene that was showing keeps showing, which is the fix for a
	 * rearrangement cutting a live stream mid-drag. A click activates the row the press landed on,
	 * deliberately not by waiting for currentChanged: a press on the row that is already the current one
	 * fires no such signal, and after a rearrange the highlight is left sitting on the dropped row, so
	 * a click there is the person finally choosing that scene and must work.
	 *
	 * A click on the row that is already live is skipped for the same reason it is skipped today: the
	 * app's SetCurrentScene would otherwise re-run for a scene it is already showing (and, outside
	 * studio mode, re-trigger a transition nobody asked for). */
	connect(treeView, &SceneTreeView::pressGestureFinished, this, [this](const QModelIndex &index, bool wasDrag) {
		const QString rowName = index.isValid() ? index.data(Qt::DisplayRole).toString()
							: QStringLiteral("(none)");
		if (wasDrag) {
			LogRearrangeUnselected(rowName);
			return;
		}
		if (isSorting || isFiltering)
			return;

		const QModelIndex sourceIndex = proxyModel->mapToSource(index);
		QStandardItem *item = model->itemFromIndex(sourceIndex);
		if (item && IsSceneItem(item)) {
			obs_scene_t *scene = static_cast<obs_scene_t *>(item->data(SceneObsRefRole).value<void *>());
			if (scene && scene == currentScene)
				return;
		}
		ActivateIndex(index);
	});
	connect(treeView, &QTreeView::clicked, this, [this](const QModelIndex &index) {
		// Only mark scene active on left-click (not right-click for context menu)
		QModelIndex sourceIndex = proxyModel->mapToSource(index);
		if (QStandardItem *item = model->itemFromIndex(sourceIndex)) {
			if (IsSceneItem(item)) {
				obs_scene_t *scene =
					static_cast<obs_scene_t *>(item->data(SceneObsRefRole).value<void *>());
				MarkSceneActive(scene);
			}
		}
	});

	// Double-click on a scene item (e.g. "transition on double-click" setting)
	connect(treeView, &SceneTreeView::doubleClicked, this, [this](const QModelIndex &index) {
		QModelIndex sourceIndex = proxyModel->mapToSource(index);
		if (!sourceIndex.isValid())
			return;
		if (QStandardItem *item = model->itemFromIndex(sourceIndex)) {
			if (IsSceneItem(item))
				emit sceneDoubleClicked();
		}
	});

	// Arrow click cycles display mode: Collapsed → Expanded → Compact → Collapsed → ...
	connect(treeView, &SceneTreeView::branchClicked, this, [this](const QModelIndex &index) {
		QModelIndex sourceIndex = proxyModel->mapToSource(index);
		if (!sourceIndex.isValid())
			return;
		QStandardItem *item = model->itemFromIndex(sourceIndex);
		if (!item || !IsFolderItem(item))
			return;

		// Cycle: Collapsed → Expanded → Compact → Collapsed
		bool isExpanded = treeView->isExpanded(index);
		int currentMode = item->data(FolderDisplayModeRole).toInt();

		if (!isExpanded) {
			// Currently collapsed → go to Expanded
			SetFolderDisplayMode(item, FolderDisplayMode::Expanded);
		} else if (currentMode == static_cast<int>(FolderDisplayMode::Expanded)) {
			// Currently Expanded → go to Compact
			SetFolderDisplayMode(item, FolderDisplayMode::Compact);
		} else {
			// Currently Compact → go to Collapsed
			SetFolderDisplayMode(item, FolderDisplayMode::Collapsed);
		}
	});
	connect(treeView, &QWidget::customContextMenuRequested, this, &SceneTree::customContextMenuRequested);
	connect(model, &SceneTreeModel::modelChanged, this, [this]() {
		ApplyAllSorts();
		emit scenesReordered();
	});
	connect(searchEdit, &QLineEdit::textChanged, this, &SceneTree::onSearchTextChanged);
}

SceneTree::~SceneTree() = default;

// --- Item creation helpers ---------------------------------------------------

QStandardItem *SceneTree::CreateFolderItem(const QString &name)
{
	auto *item = new QStandardItem(name);
	item->setData(QString(kItemTypeFolder), ItemTypeRole);
	item->setEditable(false);
	item->setDragEnabled(true);
	item->setDropEnabled(true);
	// Default to closed folder icon; updated on expand/collapse
	updateFolderIcon(item);
	return item;
}

QStandardItem *SceneTree::CreateSceneItem(const QString &name, obs_scene_t *scene)
{
	auto *item = new QStandardItem(name);
	item->setData(QString(kItemTypeScene), ItemTypeRole);
	item->setData(QVariant::fromValue<void *>(static_cast<void *>(scene)), SceneObsRefRole);
	item->setData(name, SceneNameRole);
	item->setEditable(true);
	item->setDragEnabled(true);
	item->setDropEnabled(true);
	return item;
}

/* Where a row the person has just created belongs inside a container.
 *
 * The answer the tree had before this was the same in every case - appendRow, the end - and that is the
 * report of 2026-12-11: right-clicking a folder and adding something put it "at the complete bottom of the
 * list", where the person who just asked for it cannot see it. A creation is the newest thing the container
 * holds, so under the two orders that are the person's own it belongs at the front:
 *
 *   - **No Order** (manual): the newest is what they are looking for, and nothing else owns the position;
 *   - **By Last Used**: the folder is ordered by recency of use, and a thing made this second is the most
 *     recent thing it has - which is why the stamp below is written *here* and not left to MarkSceneActive.
 *     That function is what normally advances the counter, and it runs only for the scene being switched to:
 *     a folder never becomes current, and a new scene keeps no value at all until a switch happens. A row
 *     with no value answers toInt() == 0, and the comparator's descending compare then puts the newest row
 *     **last** - so trusting the switch alone made a last-used folder sort its newest creation to the bottom
 *     at the next re-sort. One counter, one meaning: larger is more recent, whether it got there by being
 *     made or by being shown.
 *
 * Pinned rows keep the front: ApplyFolderSort gives them the first positions under **every** mode, so a
 * manual folder must not let a fresh row cut in front of one, or the folder would look different before and
 * after its next sort.
 *
 * Two containers this deliberately leaves alone. An **alphabetical** folder owns its own positions, so the
 * row is appended and that folder's own sort places it (one mechanism per computation, AGENTS 9.14). And the
 * **top level** keeps appending at the end, which is where OBS has always put a new scene and what the user
 * asked to keep: the ask was about the folder they right-clicked, not about the tree's own list. */
void SceneTree::PlaceCreatedChild(QStandardItem *parent, QStandardItem *item)
{
	if (!parent || !item)
		return;

	const bool inFolder = IsFolderItem(parent);
	const SceneSortMode mode = inFolder ? GetFolderSortMode(parent) : SceneSortMode::SortNone;

	if (!inFolder) {
		parent->appendRow(item);
		return;
	}

	if (mode == SceneSortMode::SortAZ || mode == SceneSortMode::SortZA) {
		parent->appendRow(item);
		ApplyFolderSort(parent);
		return;
	}

	if (mode == SceneSortMode::SortByLastUsed)
		item->setData(++lastUsedCounter, SceneLastUsedRole);

	int row = 0;
	while (row < parent->rowCount()) {
		const QStandardItem *sibling = parent->child(row, 0);
		if (!sibling || !sibling->data(ScenePinnedRole).toBool())
			break;
		++row;
	}
	parent->insertRow(row, item);
}

/* Open a folder in the view for the row that has just been placed inside it.
 *
 * A new row in a collapsed folder is a press that produced nothing the person can see (AGENTS 9.14), and
 * AddFolder has always opened what it made; this is the same promise for the folder the thing went **into**.
 * isSyncingExpand guards the expand/collapse handler, so this opens the row without rewriting the folder's
 * stored display mode - the person's Compact/Collapsed setting is theirs to change, not a side effect of
 * adding a scene. */
void SceneTree::ExpandFolderForRow(QStandardItem *folder)
{
	if (!folder || !IsFolderItem(folder))
		return;

	QModelIndex sourceIndex = model->indexFromItem(folder);
	if (!sourceIndex.isValid())
		return;

	isSyncingExpand = true;
	treeView->expand(proxyModel->mapFromSource(sourceIndex));
	isSyncingExpand = false;
}

// --- Path helpers -------------------------------------------------------------

QStandardItem *SceneTree::FindFolderByPath(const QString &path) const
{
	if (path.isEmpty())
		return model->invisibleRootItem();

	auto parts = path.split('/');
	const QStandardItem *current = model->invisibleRootItem();

	for (const auto &part : parts) {
		bool found = false;
		for (int i = 0; i < current->rowCount(); i++) {
			auto *child = current->child(i, 0);
			if (child && IsFolderItem(child) && child->text() == part) {
				current = child;
				found = true;
				break;
			}
		}
		if (!found)
			return nullptr;
	}

	return const_cast<QStandardItem *>(current);
}

QStandardItem *SceneTree::FindOrCreateFolderPath(const QString &path)
{
	if (path.isEmpty())
		return model->invisibleRootItem();

	auto parts = path.split('/');
	QStandardItem *current = model->invisibleRootItem();

	for (const auto &part : parts) {
		QStandardItem *found = nullptr;
		for (int i = 0; i < current->rowCount(); i++) {
			auto *child = current->child(i, 0);
			if (child && IsFolderItem(child) && child->text() == part) {
				found = child;
				break;
			}
		}
		if (!found) {
			found = CreateFolderItem(part);
			current->appendRow(found);
		}
		current = found;
	}

	return current;
}

QString SceneTree::GetSceneFolderPath(const QStandardItem *sceneItem) const
{
	QString path;
	const QStandardItem *parent = sceneItem->parent();
	while (parent && parent != model->invisibleRootItem()) {
		path.prepend(parent->text() + "/");
		parent = parent->parent();
	}
	return path;
}

// --- Type checks ---------------------------------------------------------------

bool SceneTree::IsFolderItem(const QStandardItem *item)
{
	if (!item)
		return false;
	return item->data(ItemTypeRole).toString() == kItemTypeFolder;
}

bool SceneTree::IsSceneItem(const QStandardItem *item)
{
	if (!item)
		return false;
	return item->data(ItemTypeRole).toString() == kItemTypeScene;
}

// --- Enumeration ---------------------------------------------------------------

void SceneTree::EnumerateScenes(const std::function<void(const QString &, obs_scene_t *)> &callback) const
{
	EnumerateScenesImpl(model->invisibleRootItem(), callback);
}

void SceneTree::EnumerateScenesImpl(const QStandardItem *parent,
				    const std::function<void(const QString &, obs_scene_t *)> &callback) const
{
	for (int i = 0; i < parent->rowCount(); i++) {
		auto *child = parent->child(i, 0);
		if (!child)
			continue;
		if (IsSceneItem(child)) {
			obs_scene_t *scene = static_cast<obs_scene_t *>(child->data(SceneObsRefRole).value<void *>());
			if (scene)
				callback(child->text(), scene);
		} else if (IsFolderItem(child)) {
			EnumerateScenesImpl(child, callback);
		}
	}
}

// --- Scene management ----------------------------------------------------------

void SceneTree::AddScene(const QString &name, obs_scene_t *scene, const QString &folderPath)
{
	if (!scene)
		return;

	if (FindSceneItem(name))
		return;

	QStandardItem *parent = FindOrCreateFolderPath(folderPath);
	auto *item = CreateSceneItem(name, scene);
	/* The creation owns the position: at the front of a folder whose order is manual or by-last-used, at
	 * the end of the top level and of an alphabetical folder (see PlaceCreatedChild). Before this the row was
	 * appended in every case, so a scene added from a folder's own menu landed below everything the person
	 * had, or - with no folder handed down from that menu at all - outside the folder entirely. */
	PlaceCreatedChild(parent, item);
	ExpandFolderForRow(parent);
	emit layoutChanged();

	QModelIndex sourceIndex = model->indexFromItem(item);
	QModelIndex proxyIndex = proxyModel->mapFromSource(sourceIndex);
	treeView->scrollTo(proxyIndex, QAbstractItemView::EnsureVisible);
}

void SceneTree::RemoveScene(obs_scene_t *scene)
{
	if (!scene)
		return;

	const char *name = obs_source_get_name(obs_scene_get_source(scene));
	if (!name)
		return;

	auto *item = FindSceneItem(QString::fromUtf8(name));
	if (!item)
		return;

	if (currentScene == scene)
		currentScene = nullptr;

	auto *parent = item->parent();
	if (parent) {
		parent->removeRow(item->row());
	} else {
		// Top-level item: parent() is null for children of the invisible root.
		model->removeRow(item->row(), QModelIndex());
	}
}

void SceneTree::SetCurrentScene(obs_scene_t *scene)
{
	currentScene = scene;

	if (!scene) {
		treeView->clearSelection();
		return;
	}

	const char *name = obs_source_get_name(obs_scene_get_source(scene));
	auto *item = FindSceneItem(QString::fromUtf8(name));
	if (item) {
		QModelIndex sourceIndex = model->indexFromItem(item);
		QModelIndex proxyIndex = proxyModel->mapFromSource(sourceIndex);
		treeView->setCurrentIndex(proxyIndex);
		treeView->scrollTo(proxyIndex, QAbstractItemView::EnsureVisible);
	}

	// Track last-used for sorting
	MarkSceneActive(scene);
}

obs_scene_t *SceneTree::GetCurrentScene() const
{
	return currentScene;
}

int SceneTree::SceneCount() const
{
	int count = 0;
	EnumerateScenes([&count](const QString &, obs_scene_t *) { count++; });
	return count;
}

QStandardItem *SceneTree::FindSceneItem(const QString &name) const
{
	QStandardItem *result = nullptr;
	std::function<void(const QStandardItem *)> search = [&](const QStandardItem *parent) {
		for (int i = 0; i < parent->rowCount() && !result; i++) {
			auto *child = parent->child(i, 0);
			if (!child)
				continue;
			if (IsSceneItem(child) && child->text() == name) {
				result = child;
				return;
			}
			if (IsFolderItem(child))
				search(child);
		}
	};
	search(model->invisibleRootItem());
	return result;
}

// --- Reordering ----------------------------------------------------------------

QStandardItem *SceneTree::ReorderParentOf(const QStandardItem *item) const
{
	/* QStandardItem::parent() answers **null** for a child of the invisible root - and every scene that is not
	 * inside a folder is exactly that. These four reorder functions asked for the parent and then dereferenced
	 * it, so Edit > Order > Move Down on a plain scene took a null this pointer and died inside QtGui:
	 * c0000005 at qt6gui.dll with obs64.exe!SceneTree::MoveSceneDown+0xaa as the caller's return address
	 * (crash report 2026-12-10 17-42-10 - the first such stack in this box's whole crash census, which is how
	 * it stayed hidden: the reorder path had never been walked on a top-level scene since the scene list
	 * became a tree). The file knew the rule - RemoveScene carries the comment "Top-level item: parent() is
	 * null for children of the invisible root" and handles it, and MoveSceneToFolder has resolved it by hand
	 * since it was written. This is that answer in the one place the four have to read, so they cannot drift
	 * from it again. */
	auto *parent = item->parent();
	return parent ? parent : model->invisibleRootItem();
}

void SceneTree::MoveSceneUp(obs_scene_t *scene)
{
	if (!scene)
		return;
	const char *name = obs_source_get_name(obs_scene_get_source(scene));
	auto *item = FindSceneItem(QString::fromUtf8(name));
	if (!item || item->row() == 0)
		return;

	auto *parent = ReorderParentOf(item);
	int row = item->row();
	auto taken = parent->takeRow(row);
	parent->insertRow(row - 1, taken);
	emit scenesReordered();
}

void SceneTree::MoveSceneDown(obs_scene_t *scene)
{
	if (!scene)
		return;
	const char *name = obs_source_get_name(obs_scene_get_source(scene));
	auto *item = FindSceneItem(QString::fromUtf8(name));
	if (!item)
		return;

	auto *parent = ReorderParentOf(item);
	int row = item->row();
	if (row >= parent->rowCount() - 1)
		return;

	auto taken = parent->takeRow(row);
	parent->insertRow(row + 1, taken);
	emit scenesReordered();
}

void SceneTree::MoveSceneToTop(obs_scene_t *scene)
{
	if (!scene)
		return;
	const char *name = obs_source_get_name(obs_scene_get_source(scene));
	auto *item = FindSceneItem(QString::fromUtf8(name));
	if (!item || item->row() == 0)
		return;

	auto *parent = ReorderParentOf(item);
	auto taken = parent->takeRow(item->row());
	parent->insertRow(0, taken);
	emit scenesReordered();
}

void SceneTree::MoveSceneToBottom(obs_scene_t *scene)
{
	if (!scene)
		return;
	const char *name = obs_source_get_name(obs_scene_get_source(scene));
	auto *item = FindSceneItem(QString::fromUtf8(name));
	if (!item)
		return;

	auto *parent = ReorderParentOf(item);
	int row = item->row();
	int lastRow = parent->rowCount() - 1;
	if (row == lastRow)
		return;

	auto taken = parent->takeRow(row);
	parent->appendRow(taken);
	emit scenesReordered();
}

// --- Folder management ---------------------------------------------------------

bool SceneTree::AddFolder(const QString &name, const QString &parentPath)
{
	if (name.isEmpty())
		return false;

	QStandardItem *parent = FindOrCreateFolderPath(parentPath);
	for (int i = 0; i < parent->rowCount(); i++) {
		auto *child = parent->child(i, 0);
		if (child && child->text() == name) {
			/* Spoken, because the person typed a name and got nothing: the dialog that asked for it has
			 * already closed, so a silent false here is a press with no answer anywhere (AGENTS 9.14). */
			blog(LOG_WARNING,
			     "[SceneTree] AddFolder: '%s' already exists in '%s' - the folder was not created",
			     name.toUtf8().constData(),
			     parentPath.isEmpty() ? "<top level>" : parentPath.toUtf8().constData());
			return false;
		}
	}

	auto *folder = CreateFolderItem(name);
	PlaceCreatedChild(parent, folder);
	ExpandFolderForRow(parent);
	ExpandFolderForRow(folder);
	emit layoutChanged();
	return true;
}

void SceneTree::RemoveFolder(const QString &path)
{
	blog(LOG_INFO, "[RemoveFolder] enter path=%s", path.toUtf8().constData());

	if (path.isEmpty())
		return;

	auto *folder = FindFolderByPath(path);
	blog(LOG_INFO, "[RemoveFolder] found folder=%p text=%s", (void *)folder,
	     folder ? folder->text().toUtf8().constData() : "null");
	if (!folder || folder == model->invisibleRootItem())
		return;

	auto *parent = folder->parent();
	blog(LOG_INFO, "[RemoveFolder] folder->parent()=%p invisibleRoot=%p", (void *)parent,
	     (void *)model->invisibleRootItem());
	if (!parent)
		parent = model->invisibleRootItem();

	int folderRow = -1;
	for (int i = 0; i < parent->rowCount(); i++) {
		if (parent->child(i, 0) == folder) {
			folderRow = i;
			break;
		}
	}
	blog(LOG_INFO, "[RemoveFolder] folderRow=%d parentRowCount=%d", folderRow, parent->rowCount());
	if (folderRow == -1)
		return;

	// Collect child info before removal (we'll recreate fresh items after)
	struct ChildInfo {
		QString name;
		bool isFolder;
	};
	QList<ChildInfo> children;
	for (int i = 0; i < folder->rowCount(); i++) {
		auto *child = folder->child(i, 0);
		if (!child)
			continue;
		children.append({child->text(), IsFolderItem(child)});
	}
	blog(LOG_INFO, "[RemoveFolder] collected %d children", (int)children.size());

	// Remove the folder row from the model
	parent->removeRow(folderRow);
	blog(LOG_INFO, "[RemoveFolder] removeRow done");

	// Recreate fresh items and add them to parent
	for (const auto &info : children) {
		if (info.isFolder) {
			parent->appendRow(CreateFolderItem(info.name));
		} else {
			obs_source_t *source = obs_get_source_by_name(info.name.toUtf8().constData());
			if (source) {
				auto *item = CreateSceneItem(info.name, reinterpret_cast<obs_scene_t *>(source));
				parent->appendRow(item);
				obs_source_release(source);
			}
		}
	}
	blog(LOG_INFO, "[RemoveFolder] re-created %d items", (int)children.size());

	emit layoutChanged();
}

void SceneTree::RemoveFolderAndScenes(const QString &path)
{
	blog(LOG_INFO, "[RemoveFolderAndScenes] enter path=%s", path.toUtf8().constData());

	if (path.isEmpty())
		return;

	auto *folder = FindFolderByPath(path);
	blog(LOG_INFO, "[RemoveFolderAndScenes] found folder=%p text=%s", (void *)folder,
	     folder ? folder->text().toUtf8().constData() : "null");
	if (!folder || folder == model->invisibleRootItem())
		return;

	// Collect scene sources to remove
	QVector<obs_source_t *> sourcesToRemove;
	std::function<void(QStandardItem *)> collect = [&](QStandardItem *node) {
		for (int i = 0; i < node->rowCount(); i++) {
			auto *child = node->child(i, 0);
			if (!child)
				continue;
			if (IsSceneItem(child)) {
				const char *name = child->text().toUtf8().constData();
				obs_source_t *source = obs_get_source_by_name(name);
				blog(LOG_INFO, "[RemoveFolderAndScenes] scene=%s source=%p", name, (void *)source);
				if (source)
					sourcesToRemove.append(source);
			} else if (IsFolderItem(child)) {
				collect(child);
			}
		}
	};
	collect(folder);
	blog(LOG_INFO, "[RemoveFolderAndScenes] collected %d sources", (int)sourcesToRemove.size());

	auto *parent = folder->parent();
	if (!parent)
		parent = model->invisibleRootItem();

	int folderRow = -1;
	for (int i = 0; i < parent->rowCount(); i++) {
		if (parent->child(i, 0) == folder) {
			folderRow = i;
			break;
		}
	}
	blog(LOG_INFO, "[RemoveFolderAndScenes] folderRow=%d", folderRow);
	if (folderRow == -1)
		return;

	blog(LOG_INFO, "[RemoveFolderAndScenes] calling parent->removeRow(%d)", folderRow);
	parent->removeRow(folderRow);
	blog(LOG_INFO, "[RemoveFolderAndScenes] removeRow done");

	emit layoutChanged();

	// Queue source removals
	QVector<obs_source_t *> *sourcesCopy = new QVector<obs_source_t *>(sourcesToRemove);
	QMetaObject::invokeMethod(
		this,
		[sourcesCopy]() {
			for (auto *source : *sourcesCopy) {
				blog(LOG_INFO, "[RemoveFolderAndScenes] obs_source_remove %s",
				     obs_source_get_name(source));
				obs_source_remove(source);
				obs_source_release(source);
			}
			delete sourcesCopy;
		},
		Qt::QueuedConnection);
}

QString SceneTree::GetNextFolderName(const QString &parentPath) const
{
	/* The suggestion is scoped to the container the new folder will be created in, because AddFolder
	 * refuses a name a sibling already carries. Reading only the top level offered "Folder" for a sub-folder
	 * of a folder that already held one - and the press then did nothing but log (the silent refusal this
	 * file now names). Every child counts, scene or folder: the two share one namespace inside a container,
	 * which is what that refusal enforces. */
	const QStandardItem *parent = model->invisibleRootItem();
	if (!parentPath.isEmpty()) {
		const QStandardItem *found = FindFolderByPath(parentPath);
		if (found)
			parent = found;
	}

	QSet<QString> existing;
	for (int i = 0; i < parent->rowCount(); i++) {
		const auto *child = parent->child(i, 0);
		if (child)
			existing.insert(child->text());
	}

	if (!existing.contains("Folder"))
		return "Folder";

	int i = 2;
	while (existing.contains(QString("Folder %1").arg(i)))
		i++;
	return QString("Folder %1").arg(i);
}

bool SceneTree::RenameFolder(const QString &path, const QString &newName)
{
	if (newName.isEmpty())
		return false;

	auto *folder = FindFolderByPath(path);
	if (!folder || folder == model->invisibleRootItem())
		return false;

	folder->setText(newName);
	emit layoutChanged();
	return true;
}

void SceneTree::MoveSceneToFolder(obs_scene_t *scene, const QString &folderPath)
{
	if (!scene)
		return;

	const char *name = obs_source_get_name(obs_scene_get_source(scene));
	auto *item = FindSceneItem(QString::fromUtf8(name));
	if (!item)
		return;

	auto *oldParent = item->parent();
	if (!oldParent)
		oldParent = model->invisibleRootItem();

	QList<QStandardItem *> taken = oldParent->takeRow(item->row());
	if (taken.isEmpty())
		return;

	QStandardItem *newParent = FindOrCreateFolderPath(folderPath);
	newParent->appendRow(taken);
	emit layoutChanged();
}

// --- Layout persistence --------------------------------------------------------

QString SceneTree::SaveLayout() const
{
	QJsonArray array;

	std::function<void(const QStandardItem *, QJsonArray &)> save = [&](const QStandardItem *parent,
									    QJsonArray &arr) {
		for (int i = 0; i < parent->rowCount(); i++) {
			auto *child = parent->child(i, 0);
			if (!child)
				continue;
			if (IsSceneItem(child)) {
				QJsonObject obj;
				obj["type"] = kItemTypeScene;
				obj["name"] = child->text();
				QColor color = child->data(SceneColorRole).value<QColor>();
				if (color.isValid())
					obj["color"] = color.name(QColor::HexArgb);
				if (child->data(ScenePinnedRole).toBool())
					obj["pinned"] = true;
				arr.append(obj);
			} else if (IsFolderItem(child)) {
				QJsonObject obj;
				obj["type"] = kItemTypeFolder;
				obj["name"] = child->text();
				int sortMode = child->data(FolderSortModeRole).toInt();
				if (sortMode != 0)
					obj["sortMode"] = sortMode;
				int displayMode = child->data(FolderDisplayModeRole).toInt();
				if (displayMode != 0)
					obj["displayMode"] = displayMode;
				int compactLimit = child->data(FolderCompactLimitRole).toInt();
				if (compactLimit > 0)
					obj["compactLimit"] = compactLimit;
				QJsonArray children;
				save(child, children);
				obj["children"] = children;
				arr.append(obj);
			}
		}
	};

	save(model->invisibleRootItem(), array);
	return QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact));
}

void SceneTree::LoadLayout(const QString &json)
{
	if (json.isEmpty())
		return;

	QJsonParseError parseError;
	QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8(), &parseError);
	if (parseError.error != QJsonParseError::NoError || !doc.isArray())
		return;

	auto *root = model->invisibleRootItem();

	// Step 1: Collect scene data (name + obs_scene_t*) and signal handler data
	// from items already in the tree. These were added by SourceCreated during
	// obs_load_sources. We must preserve the signal handlers (item_add, reorder,
	// refresh) because they are stored in the QStandardItem's data and would be
	// lost when we clear and rebuild the tree below.
	QMap<QString, obs_scene_t *> sceneData;
	QMap<QString, QVariant> signalData;
	std::function<void(const QStandardItem *)> collect = [&](const QStandardItem *parent) {
		for (int i = 0; i < parent->rowCount(); i++) {
			auto *child = parent->child(i, 0);
			if (!child)
				continue;
			if (IsSceneItem(child)) {
				obs_scene_t *scene =
					static_cast<obs_scene_t *>(child->data(SceneObsRefRole).value<void *>());
				sceneData[child->text()] = scene;
				QVariant sigVar =
					child->data(static_cast<int>(Qt::UserRole + 1)); // QtDataRole::OBSSignals
				if (sigVar.isValid())
					signalData[child->text()] = sigVar;
			} else if (IsFolderItem(child)) {
				collect(child);
			}
		}
	};
	collect(root);

	// Step 2: Clear the tree.
	root->removeRows(0, root->rowCount());

	// Step 3: Rebuild from JSON using collected scene data (no re-parenting).
	std::function<void(const QJsonArray &, QStandardItem *)> load = [&](const QJsonArray &arr,
									    QStandardItem *parent) {
		for (const auto val : arr) {
			QJsonObject obj = val.toObject();
			QString type = obj["type"].toString();
			QString name = obj["name"].toString();

			if (type == kItemTypeScene) {
				auto it = sceneData.find(name);
				if (it != sceneData.end() && it.value()) {
					auto *item = CreateSceneItem(name, it.value());
					if (obj["pinned"].toBool()) {
						item->setData(true, ScenePinnedRole);
						item->setIcon(MakeDotIcon(QColor(255, 193, 7)));
					}
					parent->appendRow(item);
					sceneData.erase(it);
				}
			} else if (type == kItemTypeFolder) {
				auto *folder = CreateFolderItem(name);
				int sortMode = obj["sortMode"].toInt(0);
				if (sortMode != 0)
					folder->setData(sortMode, FolderSortModeRole);
				int displayMode = obj["displayMode"].toInt(0);
				if (displayMode != 0)
					folder->setData(displayMode, FolderDisplayModeRole);
				int compactLimit = obj["compactLimit"].toInt(0);
				if (compactLimit > 0)
					folder->setData(compactLimit, FolderCompactLimitRole);
				parent->appendRow(folder);
				QJsonArray children = obj["children"].toArray();
				if (!children.isEmpty())
					load(children, folder);
			}
		}
	};

	load(doc.array(), root);

	// Step 4: Any scenes not placed by the JSON go to root level.
	for (auto it = sceneData.cbegin(); it != sceneData.cend(); ++it) {
		if (it.value()) {
			auto *item = CreateSceneItem(it.key(), it.value());
			root->appendRow(item);
		}
	}

	// Step 5: Re-apply preserved signal handler data to the new scene items.
	// Without this, the "item_add"/"reorder"/"refresh" handlers would be lost
	// and the sources dock would not update when sources are added/removed.
	if (!signalData.isEmpty()) {
		std::function<void(QStandardItem *)> restore = [&](QStandardItem *parent) {
			for (int i = 0; i < parent->rowCount(); i++) {
				auto *child = parent->child(i, 0);
				if (!child)
					continue;
				if (IsSceneItem(child)) {
					auto sigIt = signalData.find(child->text());
					if (sigIt != signalData.end())
						child->setData(sigIt.value(), static_cast<int>(Qt::UserRole + 1));
				} else if (IsFolderItem(child)) {
					restore(child);
				}
			}
		};
		restore(root);
	}

	isSyncingExpand = true;
	treeView->expandAll();
	isSyncingExpand = false;
	emit layoutChanged();
}

// --- UI helpers -----------------------------------------------------------------

void SceneTree::Clear()
{
	model->clear();
	currentScene = nullptr;
	/* The selection died with the model, and OBSBasic publishes its own copy
	 * of the current scene as a raw pointer the graphics thread reads
	 * lock-free. That copy is retired by this signal - upstream's
	 * QListWidget::clear() fired currentItemChanged and therefore emitted it
	 * for free; the tree has to say it by hand, or the published pointer
	 * survives the scene-collection switch that frees the scene under it. */
	emit sceneSelectionChanged();
}

void SceneTree::ExpandAll()
{
	isSyncingExpand = true;
	treeView->expandAll();
	isSyncingExpand = false;
}

void SceneTree::CollapseAll()
{
	isSyncingExpand = true;
	treeView->collapseAll();
	isSyncingExpand = false;
}

QString SceneTree::SceneNameAt(const QPoint &pos) const
{
	QModelIndex proxyIndex = treeView->indexAt(pos);
	if (!proxyIndex.isValid())
		return {};

	QModelIndex sourceIndex = proxyModel->mapToSource(proxyIndex);
	auto *item = model->itemFromIndex(sourceIndex);
	if (item && IsSceneItem(item))
		return item->text();
	return {};
}

QString SceneTree::FolderPathAt(const QPoint &pos) const
{
	QModelIndex proxyIndex = treeView->indexAt(pos);

	if (!proxyIndex.isValid()) {
		proxyIndex = treeView->currentIndex();
		if (!proxyIndex.isValid())
			return {};
	}

	QModelIndex sourceIndex = proxyModel->mapToSource(proxyIndex);
	auto *item = model->itemFromIndex(sourceIndex);

	if (item && IsFolderItem(item)) {
		QString path = item->text();
		const QStandardItem *parent = item->parent();
		while (parent && parent != model->invisibleRootItem()) {
			path.prepend(parent->text() + "/");
			parent = parent->parent();
		}
		qWarning() << "[SceneTree] FolderPathAt returning path:" << path.toUtf8().constData();
		return path;
	}
	return {};
}

void SceneTree::SetFilterText(const QString &text)
{
	proxyModel->setFilterFixedString(text);
}

// --- Signal handlers -------------------------------------------------------------

void SceneTree::onItemSelectionChanged()
{
	// Ignore selection changes caused by search filtering or sorting — the
	// active scene must only change when the user explicitly selects a scene.
	if (isSorting || isFiltering)
		return;

	/* The press no longer decides. While a left press has not yet revealed itself as a click, and for
	 * the whole time the right button is down, the application keeps the scene it already has: what the
	 * highlight moved to may be a row that is only being carried somewhere, and switching to it there
	 * put a scene on air when a person dragged it to another place in the list (measured 2026-12-10 -
	 * "User switched to scene" printed by a rearrange, in a live session). The release answers, and
	 * answers through pressGestureFinished below, naming the row the press landed on. */
	if (treeView->ActivationPending())
		return;

	ActivateIndex(treeView->currentIndex());
}

/* The one place this class decides which scene the application shows, and the one place it says so. The
 * write and the emit belong together: currentScene is what OBSBasic reads back from the signal, so a
 * write without the emit would leave the tree naming a scene the program never switched to, and an emit
 * without the write would have the app read the old one. */
void SceneTree::ActivateIndex(const QModelIndex &proxyIndex)
{
	if (!proxyIndex.isValid()) {
		currentScene = nullptr;
		emit sceneSelectionChanged();
		return;
	}

	QModelIndex sourceIndex = proxyModel->mapToSource(proxyIndex);
	QStandardItem *item = model->itemFromIndex(sourceIndex);
	if (item && IsSceneItem(item)) {
		currentScene = static_cast<obs_scene_t *>(item->data(SceneObsRefRole).value<void *>());
		emit sceneSelectionChanged();
	}
}

QString SceneTree::GetSelectedFolderPath() const
{
	QModelIndex proxyIndex = treeView->currentIndex();
	if (!proxyIndex.isValid())
		return {};

	QModelIndex sourceIndex = proxyModel->mapToSource(proxyIndex);
	const auto *item = model->itemFromIndex(sourceIndex);
	if (!item || !IsFolderItem(item))
		return {};

	// Build the path from root to this folder
	QStringList parts;
	const QStandardItem *cur = item;
	while (cur && cur != model->invisibleRootItem()) {
		parts.prepend(cur->text());
		cur = cur->parent();
	}
	return parts.join('/');
}

// --- Colour management ---------------------------------------------------------

void SceneTree::SetItemColor(QStandardItem *item, const QColor &color)
{
	if (!item)
		return;
	item->setData(color.isValid() ? QVariant::fromValue<QColor>(color) : QVariant(), SceneColorRole);
	treeView->viewport()->update();
}

QColor SceneTree::GetItemColor(const QStandardItem *item) const
{
	if (!item)
		return {};
	return item->data(SceneColorRole).value<QColor>();
}

void SceneTree::ClearItemColor(QStandardItem *item)
{
	if (!item)
		return;
	item->setData(QVariant(), SceneColorRole);
	treeView->viewport()->update();
}

// --- Per-folder sorting ----------------------------------------------------------

SceneSortMode SceneTree::GetFolderSortMode(const QStandardItem *folder) const
{
	if (!folder || !IsFolderItem(folder))
		return SceneSortMode::SortNone;
	return static_cast<SceneSortMode>(folder->data(FolderSortModeRole).toInt());
}

void SceneTree::SetFolderSortMode(QStandardItem *folder, SceneSortMode mode)
{
	if (!folder || !IsFolderItem(folder))
		return;
	folder->setData(static_cast<int>(mode), FolderSortModeRole);
	ApplyFolderSort(folder);
	emit layoutChanged();
}

void SceneTree::ApplyFolderSort(QStandardItem *folder)
{
	if (!folder || !IsFolderItem(folder))
		return;

	SceneSortMode mode = GetFolderSortMode(folder);
	if (mode == SceneSortMode::SortNone)
		return; // Manual ordering — do nothing

	int rowCount = folder->rowCount();
	if (rowCount <= 1)
		return;

	isSorting = true;

	// Take all rows out using takeRow (does NOT delete items)
	QVector<QStandardItem *> items;
	for (int i = 0; i < rowCount; i++) {
		auto taken = folder->takeRow(0);
		if (!taken.isEmpty())
			items.append(taken.first());
	}

	// Sort the detached items (stable sort preserves order of equal elements)
	// Pinned items always come first, then non-pinned sorted by mode
	std::stable_sort(items.begin(), items.end(), [mode](QStandardItem *a, QStandardItem *b) {
		bool aPinned = a->data(ScenePinnedRole).toBool();
		bool bPinned = b->data(ScenePinnedRole).toBool();

		// Pinned items always before non-pinned
		if (aPinned && !bPinned)
			return true;
		if (!aPinned && bPinned)
			return false;

		// Both pinned or both non-pinned: sort by mode
		if (mode == SceneSortMode::SortAZ)
			return a->text().toLower() < b->text().toLower();
		if (mode == SceneSortMode::SortZA)
			return a->text().toLower() > b->text().toLower();
		/* One clock answers this: SceneTree::lastUsedCounter, advanced by MarkSceneActive when a scene
		 * becomes current and by PlaceCreatedChild when a row is made (larger is more recent either way).
		 * The creation half is what keeps a new row at the front of a by-last-used folder: without it the
		 * row carries no value, toInt() answers 0, and the descending compare puts the newest thing the
		 * folder holds at its bottom - which is the report of 2026-12-11 in its less visible form. */
		if (mode == SceneSortMode::SortByLastUsed)
			return a->data(SceneLastUsedRole).toInt() > b->data(SceneLastUsedRole).toInt();
		return false;
	});

	// Re-insert in sorted order
	for (auto *item : items)
		folder->appendRow(item);

	isSorting = false;
}

void SceneTree::ApplyAllSorts()
{
	std::function<void(QStandardItem *)> walk = [&](QStandardItem *parent) {
		for (int i = 0; i < parent->rowCount(); i++) {
			auto *child = parent->child(i, 0);
			if (!child)
				continue;
			if (IsFolderItem(child)) {
				if (GetFolderSortMode(child) != SceneSortMode::SortNone)
					ApplyFolderSort(child);
				walk(child);
			}
		}
	};
	walk(model->invisibleRootItem());
}

void SceneTree::MarkSceneActive(obs_scene_t *scene)
{
	if (!scene)
		return;
	const char *name = obs_source_get_name(obs_scene_get_source(scene));
	auto *item = FindSceneItem(QString::fromUtf8(name));
	if (item) {
		lastUsedCounter++;
		item->setData(lastUsedCounter, SceneLastUsedRole);

		// If the parent folder uses SortByLastUsed, defer re-sort to avoid
		// reentrancy (model changes during currentChanged would trigger
		// another currentChanged).
		QStandardItem *parent = item->parent();
		if (parent && IsFolderItem(parent)) {
			if (GetFolderSortMode(parent) == SceneSortMode::SortByLastUsed) {
				QTimer::singleShot(0, this, [this, parent]() {
					// Verify the folder is still in the model (has a parent or is root child)
					if (parent->parent() || parent->row() != -1)
						ApplyFolderSort(parent);
				});
			}
		}
	}
}

void SceneTree::SetFolderSortModeByPath(const QString &path, SceneSortMode mode)
{
	auto *folder = FindFolderByPath(path);
	if (folder)
		SetFolderSortMode(folder, mode);
}

SceneSortMode SceneTree::GetFolderSortModeByPath(const QString &path) const
{
	const auto *folder = FindFolderByPath(path);
	return GetFolderSortMode(folder);
}

// --- Folder display mode ---------------------------------------------------------

FolderDisplayMode SceneTree::GetFolderDisplayMode(const QStandardItem *folder) const
{
	if (!folder || !IsFolderItem(folder))
		return FolderDisplayMode::Expanded;
	return static_cast<FolderDisplayMode>(folder->data(FolderDisplayModeRole).toInt());
}

void SceneTree::SetFolderDisplayMode(QStandardItem *folder, FolderDisplayMode mode)
{
	if (!folder || !IsFolderItem(folder))
		return;
	folder->setData(static_cast<int>(mode), FolderDisplayModeRole);

	// Apply the visual state to the tree view
	QModelIndex sourceIndex = model->indexFromItem(folder);
	QModelIndex proxyIndex = proxyModel->mapFromSource(sourceIndex);
	if (proxyIndex.isValid()) {
		isSyncingExpand = true;
		switch (mode) {
		case FolderDisplayMode::Expanded:
			treeView->expand(proxyIndex);
			break;
		case FolderDisplayMode::Compact:
			treeView->expand(proxyIndex); // Must be expanded for children to be visible
			break;
		case FolderDisplayMode::Collapsed:
			treeView->collapse(proxyIndex);
			break;
		}
		isSyncingExpand = false;
	}

	updateFolderIcon(folder);
	proxyModel->invalidate();
	emit layoutChanged();
}

int SceneTree::GetCompactLimit(const QStandardItem *folder) const
{
	if (!folder || !IsFolderItem(folder))
		return 3; // Default: show 3 non-pinned scenes
	int limit = folder->data(FolderCompactLimitRole).toInt();
	return (limit > 0) ? limit : 3;
}

void SceneTree::SetCompactLimit(QStandardItem *folder, int limit)
{
	if (!folder || !IsFolderItem(folder))
		return;
	folder->setData(std::max(1, limit), FolderCompactLimitRole);
	proxyModel->invalidate();
	emit layoutChanged();
}

FolderDisplayMode SceneTree::GetFolderDisplayModeByPath(const QString &path) const
{
	const auto *folder = FindFolderByPath(path);
	return GetFolderDisplayMode(folder);
}

void SceneTree::SetFolderDisplayModeByPath(const QString &path, FolderDisplayMode mode)
{
	auto *folder = FindFolderByPath(path);
	if (folder)
		SetFolderDisplayMode(folder, mode);
}

void SceneTree::SetCompactLimitByPath(const QString &path, int limit)
{
	auto *folder = FindFolderByPath(path);
	if (folder)
		SetCompactLimit(folder, limit);
}

// --- Scene pinning -----------------------------------------------------------------

bool SceneTree::IsScenePinned(const QStandardItem *item) const
{
	if (!item || !IsSceneItem(item))
		return false;
	return item->data(ScenePinnedRole).toBool();
}

void SceneTree::ToggleScenePin(QStandardItem *item)
{
	if (!item || !IsSceneItem(item))
		return;
	bool newPinState = !item->data(ScenePinnedRole).toBool();
	item->setData(newPinState, ScenePinnedRole);

	// Set or clear the pin indicator icon
	if (newPinState)
		item->setIcon(MakeDotIcon(QColor(255, 193, 7))); // Golden dot
	else
		item->setIcon(QIcon()); // Clear icon

	// Re-sort the parent folder so pinned items move to top
	QStandardItem *parent = item->parent();
	if (parent) {
		isSorting = true;
		ApplyFolderSort(parent);
		isSorting = false;
	}
	emit layoutChanged();
}

void SceneTree::ToggleScenePinByName(const QString &name)
{
	auto *item = FindSceneItem(name);
	if (item)
		ToggleScenePin(item);
}

// --- Search --------------------------------------------------------------------

void SceneTree::onSearchTextChanged(const QString &text)
{
	// Guard so the incidental current-index changes that happen while rows are
	// hidden/shown by the filter do not switch the active scene.
	isFiltering = true;
	proxyModel->setFilterFixedString(text);
	isSyncingExpand = true;
	treeView->expandAll();
	isSyncingExpand = false;
	isFiltering = false;
}

// --- Folder icons ----------------------------------------------------------------

void SceneTree::updateFolderIcon(QStandardItem *folderItem)
{
	if (!folderItem || !IsFolderItem(folderItem))
		return;

	QStyle *style = treeView->style();
	if (!style)
		style = QApplication::style();

	bool expanded = false;
	QModelIndex idx = model->indexFromItem(folderItem);
	if (idx.isValid())
		expanded = treeView->isExpanded(proxyModel->mapFromSource(idx));

	QIcon baseIcon = style->standardIcon(expanded ? QStyle::SP_DirOpenIcon : QStyle::SP_DirClosedIcon);

	// If folder is in Compact mode, add a small indicator dot
	int displayMode = folderItem->data(FolderDisplayModeRole).toInt();
	if (displayMode == static_cast<int>(FolderDisplayMode::Compact))
		folderItem->setIcon(MakeCompactFolderIcon(baseIcon, QColor(100, 180, 255)));
	else
		folderItem->setIcon(baseIcon);
}
