#pragma once

#include <QMimeData>
#include <QString>
#include <QStringList>

/* The wire format of a drag that **references** scenes, as opposed to the scene tree's own move format.
 *
 * Why a second format exists at all: SceneTreeModel carries its drag as a blob of raw `QStandardItem *`
 * pointers (kMimeFormat in SceneTree.cpp). That is exactly enough for dropMimeData() to takeRow()/insertRow()
 * inside one model, and useless to any other widget: a pointer means nothing outside the tree that made it,
 * and a target that read one would be dereferencing memory the model may hand back mid-drag. The scene grid's
 * manual list wants the opposite of a move - it wants to *name* scenes and re-resolve them later - so it needs
 * a format that survives the widget boundary, the end of the drag, and the next session.
 *
 * Names and not UUIDs, because the producer is the tree, whose item text *is* the scene name (the tree keeps no
 * UUID of its own; the scene does). The consumer resolves name -> UUID against the live scene list, which is the
 * same resolution the grid's cells are built from, so a drop and a rebuild can never disagree about what a name
 * means.
 *
 * This is also the reason a drop must report CopyAction and not MoveAction: an item view whose drag was executed
 * with MoveAction deletes the rows it handed out (that is what makes the tree's own reorder work). See
 * SceneTreeView::startDrag, which offers Copy for this format.
 */
inline constexpr const char *kObsSceneDragMime = "application/x-obs-studio-scene-names";

/* Record the scene names a drag carries. A name that cannot survive the one-per-line form is skipped rather
 * than silently glued to its neighbour, and duplicates collapse so a multi-select of one scene cannot add the
 * same cell twice. */
inline void EncodeObsSceneDragNames(QMimeData *mimeData, const QStringList &names)
{
	if (!mimeData)
		return;

	QStringList usable;
	for (const QString &name : names) {
		if (name.isEmpty() || name.contains(QLatin1Char('\n')) || name.contains(QLatin1Char('\r')))
			continue;
		if (!usable.contains(name))
			usable.append(name);
	}

	if (usable.isEmpty())
		return;

	mimeData->setData(QLatin1String(kObsSceneDragMime), usable.join(QLatin1Char('\n')).toUtf8());

	/* The same list a second time, in the one form every drop site can read. Qt decides whether a drag may even
	 * reach a target **before it asks that target**: QDragManager's decode check consults the *model* of an item
	 * view, and a QListWidget's own model knows its private list format and nothing of this one - a data object
	 * carrying nothing but custom `application/x-*` formats is therefore refused with the "no drop" cursor
	 * without a single line of the target's code running. Whether that check is reached for a DropOnly view is
	 * not documented anywhere, which is exactly why this line makes the answer not matter: the text is the same
	 * list, one name per line, in a form the check accepts. The tree's own reorder still reads only kMimeFormat,
	 * so nothing on the move path changes. */
	mimeData->setText(usable.join(QLatin1Char('\n')));
}

/* Whether a drag is one this app's scene tree started. A target asks this before it touches the bytes, so a
 * file dragged from the desktop cannot be mistaken for a scene. */
inline bool MimeCarriesObsScenes(const QMimeData *mimeData)
{
	return mimeData && mimeData->hasFormat(QLatin1String(kObsSceneDragMime));
}

/* The scene names a drag carries, in the order the drag collected them; empty when this is not a scene drag. */
inline QStringList DecodeObsSceneDragNames(const QMimeData *mimeData)
{
	if (!MimeCarriesObsScenes(mimeData))
		return {};

	const QString text = QString::fromUtf8(mimeData->data(QLatin1String(kObsSceneDragMime)));
	const QStringList parts = text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);

	QStringList names;
	for (const QString &name : parts) {
		if (!names.contains(name))
			names.append(name);
	}
	return names;
}
