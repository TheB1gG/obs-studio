/******************************************************************************
    Copyright (C) 2023 by Lain Bailey <lain@obsproject.com>
                          Zachary Lund <admin@computerquip.com>
                          Philippe Groarke <philippe.groarke@gmail.com>

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 2 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program.  If not, see <http://www.gnu.org/licenses/>.
******************************************************************************/

#include "OBSBasic.hpp"
#include "OBSProjector.hpp"

#include <dialogs/NameDialog.hpp>

#include <qt-wrappers.hpp>

#include <QActionGroup>
#include <QHash>
#include <QIcon> /* the icon the stylesheet resolved, which ThemeToolbarRow hands to the action */
#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QSet>
#include <QStyle> /* the style a toolbar button is re-polished through once its theme hook lands */
#include <QToolBar>
#include <QToolButton> /* the button a toolbar made for an action - the object the theme actually paints */
#include <QWidgetAction>

#include <vector>

/* Defined below, beside the other grid identity helper; declared here because AddSceneWithDialog() - which is
 * above it - hands the created scene's identity back to the Scene Grid dock. */
static QString SceneUuidOf(obs_scene_t *scene);

using namespace std;

namespace {

template<typename OBSRef> struct SignalContainer {
	OBSRef ref;
	vector<shared_ptr<OBSSignal>> handlers;
};

QDataStream &operator<<(QDataStream &out, const SignalContainer<OBSScene> &v)
{
	out << v.ref;
	return out;
}

QDataStream &operator>>(QDataStream &in, SignalContainer<OBSScene> &v)
{
	in >> v.ref;
	return in;
}

} // namespace

Q_DECLARE_METATYPE(obs_order_movement);
Q_DECLARE_METATYPE(SignalContainer<OBSScene>);

extern void undo_redo(const std::string &data);

obs_data_array_t *OBSBasic::SaveSceneListOrder()
{
	obs_data_array_t *sceneOrder = obs_data_array_create();

	ui->scenes->EnumerateScenes([&sceneOrder](const QString &name, obs_scene_t *) {
		OBSDataAutoRelease data = obs_data_create();
		obs_data_set_string(data, "name", QT_TO_UTF8(name));
		obs_data_array_push_back(sceneOrder, data);
	});

	return sceneOrder;
}

static void ReorderItemByName(QListWidget *lw, const char *name, int newIndex)
{
	for (int i = 0; i < lw->count(); i++) {
		QListWidgetItem *item = lw->item(i);

		if (strcmp(name, QT_TO_UTF8(item->text())) == 0) {
			if (newIndex != i) {
				item = lw->takeItem(i);
				lw->insertItem(newIndex, item);
			}
			break;
		}
	}
}

void OBSBasic::LoadSceneListOrder(obs_data_array_t *array)
{
	// Scene ordering is now handled by the folder layout JSON (scene_layout field).
	// This function is kept for backward compatibility but is a no-op.
	Q_UNUSED(array);
}

OBSScene OBSBasic::GetCurrentScene()
{
	return currentScene.load();
}

void OBSBasic::AddScene(OBSSource source)
{
	const char *name = obs_source_get_name(source);
	obs_scene_t *scene = obs_scene_from_source(source);

	/* The folder this creation was asked for, when a surface named one. Read here and nowhere else: this is
	 * the one place a scene's row is made, and the signal that brought us here (libobs's source_create) knows
	 * only the source - see OBSBasic::newSceneFolderPath. */
	ui->scenes->AddScene(QT_UTF8(name), scene, newSceneFolderPath);

	obs_hotkey_register_source(
		source, "OBSBasic.SelectScene", Str("Basic.Hotkeys.SelectScene"),
		[](void *data, obs_hotkey_id, obs_hotkey_t *, bool pressed) {
			OBSBasic *main = OBSBasic::Get();

			auto potential_source = static_cast<obs_source_t *>(data);
			OBSSourceAutoRelease source = obs_source_get_ref(potential_source);
			if (source && pressed)
				main->SetCurrentScene(source.Get());
		},
		static_cast<obs_source_t *>(source));

	signal_handler_t *handler = obs_source_get_signal_handler(source);

	SignalContainer<OBSScene> container;
	container.ref = scene;
	container.handlers.assign({
		std::make_shared<OBSSignal>(handler, "item_add", OBSBasic::SceneItemAdded, this),
		std::make_shared<OBSSignal>(handler, "reorder", OBSBasic::SceneReordered, this),
		std::make_shared<OBSSignal>(handler, "refresh", OBSBasic::SceneRefreshed, this),
	});

	if (auto *item = ui->scenes->FindSceneItem(QT_UTF8(name)))
		item->setData(QVariant::fromValue(container), static_cast<int>(QtDataRole::OBSSignals));

	/* if the scene already has items (a duplicated scene) add them */
	auto addSceneItem = [this](obs_sceneitem_t *item) {
		AddSceneItem(item);
	};

	using addSceneItem_t = decltype(addSceneItem);

	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
			addSceneItem_t *func;
			func = static_cast<addSceneItem_t *>(param);
			(*func)(item);
			return true;
		},
		&addSceneItem);

	SaveProject();

	if (!disableSaving) {
		obs_source_t *source = obs_scene_get_source(scene);
		blog(LOG_INFO, "User added scene '%s'", obs_source_get_name(source));

		OBSProjector::UpdateMultiviewProjectors();
	}

	OnEvent(OBS_FRONTEND_EVENT_SCENE_LIST_CHANGED);
}

void OBSBasic::RemoveScene(OBSSource source)
{
	obs_scene_t *scene = obs_scene_from_source(source);

	if (ui->scenes->GetCurrentScene() == scene)
		ui->sources->Clear();

	ui->scenes->RemoveScene(scene);

	SaveProject();

	if (!disableSaving) {
		blog(LOG_INFO, "User Removed scene '%s'", obs_source_get_name(source));

		OBSProjector::UpdateMultiviewProjectors();
	}

	OnEvent(OBS_FRONTEND_EVENT_SCENE_LIST_CHANGED);
}

static bool select_one(obs_scene_t * /* scene */, obs_sceneitem_t *item, void *param)
{
	obs_sceneitem_t *selectedItem = static_cast<obs_sceneitem_t *>(param);
	if (obs_sceneitem_is_group(item))
		obs_sceneitem_group_enum_items(item, select_one, param);

	obs_sceneitem_select(item, (selectedItem == item));

	return true;
}

void OBSBasic::AddSceneItem(OBSSceneItem item)
{
	obs_scene_t *scene = obs_sceneitem_get_scene(item);

	if (GetCurrentScene() == scene)
		ui->sources->Add(item);

	SaveProject();

	if (!disableSaving) {
		obs_source_t *sceneSource = obs_scene_get_source(scene);
		obs_source_t *itemSource = obs_sceneitem_get_source(item);
		blog(LOG_INFO, "User added source '%s' (%s) to scene '%s'", obs_source_get_name(itemSource),
		     obs_source_get_id(itemSource), obs_source_get_name(sceneSource));

		obs_scene_enum_items(scene, select_one, (obs_sceneitem_t *)item);
	}
}

void OBSBasic::DuplicateSelectedScene()
{
	OBSScene curScene = GetCurrentScene();

	if (!curScene)
		return;

	OBSSource curSceneSource = obs_scene_get_source(curScene);
	QString format{obs_source_get_name(curSceneSource)};
	format += " %1";

	int i = 2;
	QString placeHolderText = format.arg(i);
	OBSSourceAutoRelease source = nullptr;
	while ((source = obs_get_source_by_name(QT_TO_UTF8(placeHolderText)))) {
		placeHolderText = format.arg(++i);
	}

	for (;;) {
		string name;
		bool accepted = NameDialog::AskForName(this, QTStr("Basic.Main.AddSceneDlg.Title"),
						       QTStr("Basic.Main.AddSceneDlg.Text"), name, placeHolderText);
		if (!accepted)
			return;

		if (name.empty()) {
			OBSMessageBox::warning(this, QTStr("NoNameEntered.Title"), QTStr("NoNameEntered.Text"));
			continue;
		}

		obs_source_t *source = obs_get_source_by_name(name.c_str());
		if (source) {
			OBSMessageBox::warning(this, QTStr("NameExists.Title"), QTStr("NameExists.Text"));

			obs_source_release(source);
			continue;
		}

		OBSSceneAutoRelease scene = obs_scene_duplicate(curScene, name.c_str(), OBS_SCENE_DUP_REFS);
		source = obs_scene_get_source(scene);
		SetCurrentScene(source, true);

		auto undo = [](const std::string &data) {
			OBSSourceAutoRelease source = obs_get_source_by_name(data.c_str());
			obs_source_remove(source);
		};

		auto redo = [this, name](const std::string &data) {
			OBSSourceAutoRelease source = obs_get_source_by_name(data.c_str());
			obs_scene_t *scene = obs_scene_from_source(source);
			scene = obs_scene_duplicate(scene, name.c_str(), OBS_SCENE_DUP_REFS);
			source = obs_scene_get_source(scene);
			SetCurrentScene(source.Get(), true);
		};

		undo_s.add_action(QTStr("Undo.Scene.Duplicate").arg(obs_source_get_name(source)), undo, redo,
				  obs_source_get_name(source), obs_source_get_name(obs_scene_get_source(curScene)));

		break;
	}
}

static bool save_undo_source_enum(obs_scene_t * /* scene */, obs_sceneitem_t *item, void *p)
{
	obs_source_t *source = obs_sceneitem_get_source(item);
	if (obs_obj_is_private(source) && !obs_source_removed(source))
		return true;

	obs_data_array_t *array = (obs_data_array_t *)p;

	/* check if the source is already stored in the array */
	const char *name = obs_source_get_name(source);
	const size_t count = obs_data_array_count(array);
	for (size_t i = 0; i < count; i++) {
		OBSDataAutoRelease sourceData = obs_data_array_item(array, i);
		if (strcmp(name, obs_data_get_string(sourceData, "name")) == 0)
			return true;
	}

	if (obs_source_is_group(source))
		obs_scene_enum_items(obs_group_from_source(source), save_undo_source_enum, p);

	OBSDataAutoRelease source_data = obs_save_source(source);
	obs_data_array_push_back(array, source_data);
	return true;
}

static inline void RemoveSceneAndReleaseNested(obs_source_t *source)
{
	obs_source_remove(source);
	auto cb = [](void *, obs_source_t *source) {
		if (strcmp(obs_source_get_id(source), "scene") == 0)
			obs_scene_prune_sources(obs_scene_from_source(source));
		return true;
	};
	obs_enum_scenes(cb, NULL);
}

void OBSBasic::RemoveSelectedScene()
{
	OBSScene scene = GetCurrentScene();
	obs_source_t *source = obs_scene_get_source(scene);

	if (!source || !QueryRemoveSource(source)) {
		return;
	}

	/* ------------------------------ */
	/* save all sources in scene      */

	OBSDataArrayAutoRelease sources_in_deleted_scene = obs_data_array_create();

	obs_scene_enum_items(scene, save_undo_source_enum, sources_in_deleted_scene);

	OBSDataAutoRelease scene_data = obs_save_source(source);
	obs_data_array_push_back(sources_in_deleted_scene, scene_data);

	/* ----------------------------------------------- */
	/* save all scenes and groups the scene is used in */

	OBSDataArrayAutoRelease scene_used_in_other_scenes = obs_data_array_create();

	struct other_scenes_cb_data {
		obs_source_t *oldScene;
		obs_data_array_t *scene_used_in_other_scenes;
	} other_scenes_cb_data;
	other_scenes_cb_data.oldScene = source;
	other_scenes_cb_data.scene_used_in_other_scenes = scene_used_in_other_scenes;

	auto other_scenes_cb = [](void *data_ptr, obs_source_t *scene) {
		struct other_scenes_cb_data *data = (struct other_scenes_cb_data *)data_ptr;
		if (strcmp(obs_source_get_name(scene), obs_source_get_name(data->oldScene)) == 0)
			return true;
		obs_sceneitem_t *item = obs_scene_find_source(obs_group_or_scene_from_source(scene),
							      obs_source_get_name(data->oldScene));
		if (item) {
			OBSDataAutoRelease scene_data =
				obs_save_source(obs_scene_get_source(obs_sceneitem_get_scene(item)));
			obs_data_array_push_back(data->scene_used_in_other_scenes, scene_data);
		}
		return true;
	};
	obs_enum_scenes(other_scenes_cb, &other_scenes_cb_data);

	/* --------------------------- */
	/* undo/redo                   */

	auto undo = [this](const std::string &json) {
		OBSDataAutoRelease base = obs_data_create_from_json(json.c_str());
		OBSDataArrayAutoRelease sources_in_deleted_scene = obs_data_get_array(base, "sources_in_deleted_scene");
		OBSDataArrayAutoRelease scene_used_in_other_scenes =
			obs_data_get_array(base, "scene_used_in_other_scenes");
		std::vector<OBSSource> sources;

		/* create missing sources */
		size_t count = obs_data_array_count(sources_in_deleted_scene);
		sources.reserve(count);

		for (size_t i = 0; i < count; i++) {
			OBSDataAutoRelease data = obs_data_array_item(sources_in_deleted_scene, i);
			const char *name = obs_data_get_string(data, "name");

			OBSSourceAutoRelease source = obs_get_source_by_name(name);
			if (!source) {
				source = obs_load_source(data);
				sources.push_back(source.Get());
			}
		}

		/* actually load sources now */
		for (obs_source_t *source : sources)
			obs_source_load2(source);

		/* Add scene to scenes and groups it was nested in */
		for (size_t i = 0; i < obs_data_array_count(scene_used_in_other_scenes); i++) {
			OBSDataAutoRelease data = obs_data_array_item(scene_used_in_other_scenes, i);
			const char *name = obs_data_get_string(data, "name");
			OBSSourceAutoRelease source = obs_get_source_by_name(name);

			OBSDataAutoRelease settings = obs_data_get_obj(data, "settings");
			OBSDataArrayAutoRelease items = obs_data_get_array(settings, "items");

			/* Clear scene, but keep a reference to all sources in the scene to make sure they don't get destroyed */
			std::vector<OBSSource> existing_sources;
			auto cb = [](obs_scene_t *, obs_sceneitem_t *item, void *data) {
				std::vector<OBSSource> *existing = (std::vector<OBSSource> *)data;
				OBSSource source = obs_sceneitem_get_source(item);
				obs_sceneitem_remove(item);
				existing->push_back(source);
				return true;
			};
			obs_scene_enum_items(obs_group_or_scene_from_source(source), cb, (void *)&existing_sources);

			/* Re-add sources to the scene */
			obs_sceneitems_add(obs_group_or_scene_from_source(source), items);
		}

		obs_source_t *scene_source = sources.back();
		OBSScene scene = obs_scene_from_source(scene_source);
		SetCurrentScene(scene, true);

		currentScene = scene.Get();
	};

	auto redo = [](const std::string &name) {
		OBSSourceAutoRelease source = obs_get_source_by_name(name.c_str());
		RemoveSceneAndReleaseNested(source);
	};

	OBSDataAutoRelease data = obs_data_create();
	obs_data_set_array(data, "sources_in_deleted_scene", sources_in_deleted_scene);
	obs_data_set_array(data, "scene_used_in_other_scenes", scene_used_in_other_scenes);

	const char *scene_name = obs_source_get_name(source);
	undo_s.add_action(QTStr("Undo.Delete").arg(scene_name), undo, redo, obs_data_get_json(data), scene_name);

	/* --------------------------- */
	/* remove                      */

	RemoveSceneAndReleaseNested(source);

	OnEvent(OBS_FRONTEND_EVENT_SCENE_LIST_CHANGED);
}

void OBSBasic::SceneReordered(void *data, calldata_t *params)
{
	OBSBasic *window = static_cast<OBSBasic *>(data);

	obs_scene_t *scene = (obs_scene_t *)calldata_ptr(params, "scene");

	QMetaObject::invokeMethod(window, "ReorderSources", Q_ARG(OBSScene, OBSScene(scene)));
}

void OBSBasic::SceneRefreshed(void *data, calldata_t *params)
{
	OBSBasic *window = static_cast<OBSBasic *>(data);

	obs_scene_t *scene = (obs_scene_t *)calldata_ptr(params, "scene");

	QMetaObject::invokeMethod(window, "RefreshSources", Q_ARG(OBSScene, OBSScene(scene)));
}

void OBSBasic::SceneItemAdded(void *data, calldata_t *params)
{
	OBSBasic *window = static_cast<OBSBasic *>(data);

	obs_sceneitem_t *item = (obs_sceneitem_t *)calldata_ptr(params, "item");

	QMetaObject::invokeMethod(window, "AddSceneItem", Q_ARG(OBSSceneItem, OBSSceneItem(item)));
}

void OBSBasic::EditSceneName()
{
	ui->scenesDock->removeAction(renameScene);
	QTreeView *tv = ui->scenes->GetTreeView();
	QModelIndex index = tv->currentIndex();
	if (index.isValid())
		tv->edit(index);
}

void OBSBasic::on_scenes_customContextMenuRequested(const QPoint &pos)
{
	QString sceneName = ui->scenes->SceneNameAt(pos);
	QString folderPath = ui->scenes->FolderPathAt(pos);
	bool hasScene = !sceneName.isEmpty();
	bool hasFolder = !folderPath.isEmpty();

	QMenu popup(this);
	QMenu order(QTStr("Basic.MainMenu.Edit.Order"), this);

	/* The container the two commands below create INTO, read once, here - while the row the menu was asked
	 * for is still the row it was asked for.
	 *
	 * An "Add Folder" that re-derived its parent *after* its own name modal got whatever the view answered to
	 * a stale point once that dialog closed, and with no parent in hand the tree hands back the invisible root
	 * and appends - which is the report of 2026-12-11: "it adds the folder at the complete bottom of the
	 * list". And an "Add Scene" that carried no folder at all buried the new scene at the root although the
	 * person asked from inside a folder. The row under the cursor decides both, and a scene row counts too:
	 * its containing folder is the list that sibling lives in, so that is where its new neighbour belongs
	 * (AGENTS 9.1 - one read, one owner, every widget that answers the one question). */
	QString addIntoFolder = folderPath;
	if (addIntoFolder.isEmpty() && hasScene) {
		QStandardItem *sceneRow = ui->scenes->FindSceneItem(sceneName);
		if (sceneRow)
			addIntoFolder = ui->scenes->GetSceneFolderPath(sceneRow);
	}

	popup.addAction(QTStr("AddScene") + "...", this,
			[this, addIntoFolder]() { AddSceneWithDialog(addIntoFolder); });

	// Folder actions
	auto *addFolderAction = popup.addAction(QTStr("Add Folder"), this, [this, addIntoFolder]() {
		QString placeholder = ui->scenes->GetNextFolderName(addIntoFolder);
		std::string name;
		if (!NameDialog::AskForName(this, QTStr("Basic.Main.AddFolderDlg.Title"),
					    QTStr("Basic.Main.AddFolderDlg.Text"), name, placeholder))
			return;
		if (name.empty())
			return;
		if (!ui->scenes->AddFolder(QString::fromStdString(name), addIntoFolder)) {
			/* Spoken where the person is standing. The tree logs the duplicate, and a dialog that has
			 * already closed on a refusal nobody can read leaves the press looking decorative
			 * (AGENTS 9.14). */
			OBSMessageBox::warning(this, QTStr("NameExists.Title"), QTStr("NameExists.Text"));
			return;
		}
		SaveProject();
		OnEvent(OBS_FRONTEND_EVENT_SCENE_LIST_CHANGED);
	});
	addFolderAction->setEnabled(true);

	if (hasFolder) {
		popup.addAction(QTStr("RenameFolder"), this, [this, folderPath]() {
			bool ok = false;
			QString name = QInputDialog::getText(this, QTStr("RenameFolder"), QTStr("FolderName"),
							     QLineEdit::Normal, QString(), &ok);
			if (ok && !name.isEmpty()) {
				ui->scenes->RenameFolder(folderPath, name);
				SaveProject();
				OnEvent(OBS_FRONTEND_EVENT_SCENE_LIST_CHANGED);
			}
		});
		popup.addAction(QTStr("DeleteFolder"), this, [this, folderPath]() {
			blog(LOG_INFO, "[OBSBasic] DeleteFolder lambda entered, path=%s",
			     folderPath.toUtf8().constData());
			QMessageBox msgBox(this);
			msgBox.setWindowTitle(QTStr("DeleteFolder"));
			msgBox.setText(QTStr("Delete this folder?"));
			msgBox.setIcon(QMessageBox::Question);

			auto *keepBtn = msgBox.addButton(QTStr("Delete Folder Only"), QMessageBox::AcceptRole);
			auto *deleteBtn =
				msgBox.addButton(QTStr("Delete Folder and Scenes"), QMessageBox::DestructiveRole);
			msgBox.addButton(QMessageBox::Cancel);

			msgBox.exec();
			blog(LOG_INFO,
			     "[OBSBasic] DeleteFolder dialog closed, clickedButton=%p keepBtn=%p deleteBtn=%p",
			     (void *)msgBox.clickedButton(), (void *)keepBtn, (void *)deleteBtn);

			if (msgBox.clickedButton() == keepBtn) {
				ui->scenes->RemoveFolder(folderPath);
				SaveProject();
				OnEvent(OBS_FRONTEND_EVENT_SCENE_LIST_CHANGED);
			} else if (msgBox.clickedButton() == deleteBtn) {
				ui->scenes->RemoveFolderAndScenes(folderPath);
				SaveProject();
				OnEvent(OBS_FRONTEND_EVENT_SCENE_LIST_CHANGED);
			}
		});

		// Sort submenu (heap-allocated like perSceneTransitionMenu)
		SceneSortMode currentMode = ui->scenes->GetFolderSortModeByPath(folderPath);
		auto *sortMenu = new QMenu("Sort");

		auto addSortAction = [this, sortMenu, folderPath](const QString &text, SceneSortMode mode,
								  SceneSortMode current) {
			auto *action = sortMenu->addAction(text);
			action->setCheckable(true);
			action->setChecked(mode == current);
			connect(action, &QAction::triggered, this, [this, folderPath, mode]() {
				ui->scenes->SetFolderSortModeByPath(folderPath, mode);
				SaveProject();
				OnEvent(OBS_FRONTEND_EVENT_SCENE_LIST_CHANGED);
			});
		};

		addSortAction("No Order", SceneSortMode::SortNone, currentMode);
		addSortAction("A to Z", SceneSortMode::SortAZ, currentMode);
		addSortAction("Z to A", SceneSortMode::SortZA, currentMode);
		addSortAction("By Last Used", SceneSortMode::SortByLastUsed, currentMode);
		popup.addMenu(sortMenu);

		// Display mode submenu
		FolderDisplayMode currentDisplay = ui->scenes->GetFolderDisplayModeByPath(folderPath);
		auto *displayMenu = new QMenu("Display");

		auto addDisplayAction = [this, displayMenu, folderPath](const QString &text, FolderDisplayMode mode,
									FolderDisplayMode current) {
			auto *action = displayMenu->addAction(text);
			action->setCheckable(true);
			action->setChecked(mode == current);
			connect(action, &QAction::triggered, this, [this, folderPath, mode]() {
				ui->scenes->SetFolderDisplayModeByPath(folderPath, mode);
				SaveProject();
				OnEvent(OBS_FRONTEND_EVENT_SCENE_LIST_CHANGED);
			});
		};

		addDisplayAction("Expanded", FolderDisplayMode::Expanded, currentDisplay);
		addDisplayAction("Compact", FolderDisplayMode::Compact, currentDisplay);
		addDisplayAction("Collapsed", FolderDisplayMode::Collapsed, currentDisplay);

		// "Set Visible Count..." only shown when in Compact mode
		if (currentDisplay == FolderDisplayMode::Compact) {
			displayMenu->addSeparator();
			auto *limitAction = displayMenu->addAction("Set Visible Count...");
			connect(limitAction, &QAction::triggered, this, [this, folderPath]() {
				bool ok = false;
				int val = QInputDialog::getInt(this, "Compact View", "Number of scenes to show:", 3, 1,
							       99, 1, &ok);
				if (ok) {
					ui->scenes->SetCompactLimitByPath(folderPath, val);
					SaveProject();
				}
			});
		}

		popup.addMenu(displayMenu);
	}

	if (hasScene) {
		QAction *copyFilters = new QAction(QTStr("Copy.Filters"), this);
		copyFilters->setEnabled(false);
		connect(copyFilters, &QAction::triggered, this, &OBSBasic::SceneCopyFilters);
		QAction *pasteFilters = new QAction(QTStr("Paste.Filters"), this);
		pasteFilters->setEnabled(!obs_weak_source_expired(copyFiltersSource));
		connect(pasteFilters, &QAction::triggered, this, &OBSBasic::ScenePasteFilters);

		popup.addSeparator();
		popup.addAction(QTStr("Duplicate"), this, &OBSBasic::DuplicateSelectedScene);
		popup.addAction(copyFilters);
		popup.addAction(pasteFilters);
		popup.addSeparator();

		// Pin/Unpin action
		auto *pinAction = popup.addAction("Pin Scene");
		connect(pinAction, &QAction::triggered, this, [this, sceneName]() {
			ui->scenes->ToggleScenePinByName(sceneName);
			SaveProject();
			OnEvent(OBS_FRONTEND_EVENT_SCENE_LIST_CHANGED);
		});
		popup.addSeparator();

		popup.addAction(renameScene);
		popup.addAction(ui->actionRemoveScene);
		popup.addSeparator();

		order.addAction(QTStr("Basic.MainMenu.Edit.Order.MoveUp"), this, &OBSBasic::on_actionSceneUp_triggered);
		order.addAction(QTStr("Basic.MainMenu.Edit.Order.MoveDown"), this,
				&OBSBasic::on_actionSceneDown_triggered);
		order.addSeparator();
		order.addAction(QTStr("Basic.MainMenu.Edit.Order.MoveToTop"), this, &OBSBasic::MoveSceneToTop);
		order.addAction(QTStr("Basic.MainMenu.Edit.Order.MoveToBottom"), this, &OBSBasic::MoveSceneToBottom);
		popup.addMenu(&order);

		popup.addSeparator();

		delete sceneProjectorMenu;
		sceneProjectorMenu = new QMenu(QTStr("Projector.Open.Scene"));
		AddProjectorMenuMonitors(sceneProjectorMenu, this, &OBSBasic::OpenSceneProjector);
		sceneProjectorMenu->addSeparator();
		sceneProjectorMenu->addAction(QTStr("Projector.Window"), this, &OBSBasic::OpenSceneWindow);

		popup.addMenu(sceneProjectorMenu);
		popup.addSeparator();

		popup.addAction(QTStr("Screenshot.Scene"), this, &OBSBasic::ScreenshotScene);
		popup.addSeparator();
		popup.addAction(QTStr("Filters"), this, &OBSBasic::OpenSceneFilters);

		popup.addSeparator();

		delete perSceneTransitionMenu;
		perSceneTransitionMenu = CreatePerSceneTransitionMenu();
		popup.addMenu(perSceneTransitionMenu);

		/* ---------------------- */

		QAction *multiviewAction = popup.addAction(QTStr("ShowInMultiview"));

		OBSSource source = GetCurrentSceneSource();
		OBSDataAutoRelease data = obs_source_get_private_settings(source);

		obs_data_set_default_bool(data, "show_in_multiview", true);
		bool show = obs_data_get_bool(data, "show_in_multiview");

		multiviewAction->setCheckable(true);
		multiviewAction->setChecked(show);

		auto showInMultiview = [](OBSData data) {
			bool show = obs_data_get_bool(data, "show_in_multiview");
			obs_data_set_bool(data, "show_in_multiview", !show);
			OBSProjector::UpdateMultiviewProjectors();
		};

		connect(multiviewAction, &QAction::triggered, std::bind(showInMultiview, data.Get()));

		copyFilters->setEnabled(obs_source_filter_count(source) > 0);
	}

	popup.addSeparator();

	popup.addAction(QTStr("ExpandAll"), this, [this]() { ui->scenes->ExpandAll(); });
	popup.addAction(QTStr("CollapseAll"), this, [this]() { ui->scenes->CollapseAll(); });

	popup.exec(QCursor::pos());
}

void OBSBasic::on_actionSceneListMode_triggered()
{
	ui->sceneGridDock->setVisible(false);
}

void OBSBasic::on_actionSceneGridMode_triggered()
{
	ui->sceneGridDock->setVisible(true);
}

void OBSBasic::GridActionClicked()
{
	ui->sceneGridDock->setVisible(!ui->sceneGridDock->isVisible());
}

/* The Scenes dock's + (and the Edit menu's entry): add one scene. The button and the menu item are the tree's
 * surface, so they take no interest in what the new scene does anywhere else. */
void OBSBasic::on_actionAddScene_triggered()
{
	AddSceneWithDialog();
}

/* The one add-scene flow of this app: ask a name, refuse an empty or a taken one, create, make current, record
 * it on the undo stack. It returns the new scene's **UUID** (empty when nothing was created) so the surface that
 * asked can finish its own half: the Scene Grid dock's + has to leave the scene on the grid, and in the Manual
 * view the grid shows only what its list holds - a + there that produced a scene the dock cannot show would be
 * the press that does nothing the user can see (AGENTS 9.14). The identity is the UUID and not the name because
 * that is what the manual list is keyed by, for the reason SyncSceneGrid() records: a rename must not drop a cell.
 */
QString OBSBasic::AddSceneWithDialog(const QString &folderPath, const QString &givenName)
{
	string name;
	/* The probe's seam (AGENTS 8 rule 1): a step chain names the scene instead of answering a modal it
	 * would have to block on. Everything after the asking - the refusals, the undo entry, the placement -
	 * is the flow a person goes through, unchanged. */
	const bool askedByName = !givenName.isEmpty();
	if (askedByName) {
		/* Hand the name straight to the half that creates, so no modal is ever opened on this path
		 * (AGENTS 8 rule 1). The two refusals are the flow's own - made here rather than skipped, and
		 * spoken in the log rather than in a box a step chain would have to answer. */
		const string named = givenName.toStdString();
		if (named.empty()) {
			blog(LOG_WARNING, "AddSceneWithDialog: refused - an empty name was asked for");
			return QString();
		}
		OBSSourceAutoRelease taken = obs_get_source_by_name(named.c_str());
		if (taken) {
			blog(LOG_WARNING, "AddSceneWithDialog: refused '%s' - the name is already in use",
			     givenName.toUtf8().constData());
			return QString();
		}
		return AddSceneNamed(named, folderPath);
	}
	QString format{QTStr("Basic.Main.DefaultSceneName.Text")};

	int i = 2;
	QString placeHolderText = format.arg(i);
	OBSSourceAutoRelease source = nullptr;
	while ((source = obs_get_source_by_name(QT_TO_UTF8(placeHolderText)))) {
		placeHolderText = format.arg(++i);
	}

	bool accepted = NameDialog::AskForName(this, QTStr("Basic.Main.AddSceneDlg.Title"),
					       QTStr("Basic.Main.AddSceneDlg.Text"), name, placeHolderText);

	if (accepted) {
		/* The two refusals every add-scene path makes, spoken the way each surface can: a person gets the
		 * box they always got and is asked again, a step chain gets the log line - a modal with no later
		 * step to answer it would park the probe (AGENTS 8), and a refusal has to be readable either way
		 * (AGENTS 9.14). */
		if (name.empty()) {
			OBSMessageBox::warning(this, QTStr("NoNameEntered.Title"), QTStr("NoNameEntered.Text"));
			blog(LOG_WARNING, "AddSceneWithDialog: refused - no name was entered");
			return AddSceneWithDialog(folderPath);
		}

		OBSSourceAutoRelease source = obs_get_source_by_name(name.c_str());
		if (source) {
			OBSMessageBox::warning(this, QTStr("NameExists.Title"), QTStr("NameExists.Text"));
			blog(LOG_WARNING, "AddSceneWithDialog: refused '%s' - the name is already in use",
			     name.c_str());
			return AddSceneWithDialog(folderPath);
		}

		return AddSceneNamed(name, folderPath);
	}

	return QString();
}

/* The creation half of adding a scene, reached by every surface: the Scenes dock's +, the Edit menu, a
 * folder's context menu, the Scene Grid's + and the probe. The name has already been refused or accepted by
 * the caller - this makes the scene, records it on the undo stack, makes it current, and lets the tree place
 * its row.
 *
 * folderPath is the folder the asking surface stands in, and it travels in a member rather than as an
 * argument to the tree because the row is not made here: obs_scene_create fires libobs's source_create, whose
 * callback (OBSBasic::AddScene) is the one place a scene's row is built. The signal runs synchronously on
 * this thread, so the member is set, read and cleared inside the two statements below and cannot outlive them
 * - which is what keeps a scene created by anything else (a plugin, a script, a duplicate) from inheriting a
 * folder nobody asked it to join. */
QString OBSBasic::AddSceneNamed(const std::string &name, const QString &folderPath)
{
	auto undo_fn = [](const std::string &data) {
		obs_source_t *t = obs_get_source_by_name(data.c_str());
		if (t) {
			obs_source_remove(t);
			obs_source_release(t);
		}
	};

	/* Redo re-creates the scene, and a re-created scene has to come back **where it was made** - an
	 * undo/redo cycle that demoted a scene from its folder to the top level would be a silent edit of
	 * something the person never touched. */
	auto redo_fn = [this, folderPath](const std::string &data) {
		newSceneFolderPath = folderPath;
		OBSSceneAutoRelease scene = obs_scene_create(data.c_str());
		newSceneFolderPath.clear();
		obs_source_t *source = obs_scene_get_source(scene);
		SetCurrentScene(source, true);
	};
	undo_s.add_action(QTStr("Undo.Add").arg(QString(name.c_str())), undo_fn, redo_fn, name, name);

	newSceneFolderPath = folderPath;
	OBSSceneAutoRelease scene = obs_scene_create(name.c_str());
	newSceneFolderPath.clear();

	/* Named on the record, because "the card shows the scene, the session has no idea where it lives" is one
	 * sentence across five states (AGENTS 9.14). The placement itself is the tree's rule -
	 * SceneTree::PlaceCreatedChild: the front of a folder whose order is manual or by-last-used, the end of
	 * the top level, and wherever the name belongs in an alphabetical one. */
	if (folderPath.isEmpty())
		blog(LOG_INFO, "Scene '%s' created at the top level", name.c_str());
	else
		blog(LOG_INFO, "Scene '%s' created inside folder '%s'", name.c_str(), folderPath.toUtf8().constData());

	obs_source_t *scene_source = obs_scene_get_source(scene);
	SetCurrentScene(scene_source);
	if (ui->sceneGridDock->isVisible())
		SyncSceneGrid();

	return SceneUuidOf(scene);
}

void OBSBasic::on_actionRemoveScene_triggered()
{
	// Check if a folder is selected — if so, show folder delete dialog
	QString folderPath = ui->scenes->GetSelectedFolderPath();
	if (!folderPath.isEmpty()) {
		QMessageBox msgBox(this);
		msgBox.setWindowTitle(QTStr("DeleteFolder"));
		msgBox.setText(QTStr("Delete this folder?"));
		msgBox.setIcon(QMessageBox::Question);

		auto *keepBtn = msgBox.addButton(QTStr("Delete Folder Only"), QMessageBox::AcceptRole);
		auto *deleteBtn = msgBox.addButton(QTStr("Delete Folder and Scenes"), QMessageBox::DestructiveRole);
		msgBox.addButton(QMessageBox::Cancel);

		msgBox.exec();

		if (msgBox.clickedButton() == keepBtn) {
			ui->scenes->RemoveFolder(folderPath);
			SaveProject();
			OnEvent(OBS_FRONTEND_EVENT_SCENE_LIST_CHANGED);
		} else if (msgBox.clickedButton() == deleteBtn) {
			ui->scenes->RemoveFolderAndScenes(folderPath);
			SaveProject();
			OnEvent(OBS_FRONTEND_EVENT_SCENE_LIST_CHANGED);
		}
		return;
	}

	// Otherwise, remove the selected scene (existing behavior)
	RemoveSelectedScene();
}

void OBSBasic::ChangeSceneIndex(bool relative, int offset, int invalidIdx)
{
	Q_UNUSED(relative);
	Q_UNUSED(offset);
	Q_UNUSED(invalidIdx);
	// Handled by the new tree-based move functions below
}

void OBSBasic::on_actionSceneUp_triggered()
{
	obs_scene_t *scene = ui->scenes->GetCurrentScene();
	if (scene) {
		ui->scenes->MoveSceneUp(scene);
		SaveProject();
		OBSProjector::UpdateMultiviewProjectors();
	}
}

void OBSBasic::on_actionSceneDown_triggered()
{
	obs_scene_t *scene = ui->scenes->GetCurrentScene();
	if (scene) {
		ui->scenes->MoveSceneDown(scene);
		SaveProject();
		OBSProjector::UpdateMultiviewProjectors();
	}
}

void OBSBasic::MoveSceneToTop()
{
	obs_scene_t *scene = ui->scenes->GetCurrentScene();
	if (scene) {
		ui->scenes->MoveSceneToTop(scene);
		SaveProject();
		OBSProjector::UpdateMultiviewProjectors();
	}
}

void OBSBasic::MoveSceneToBottom()
{
	obs_scene_t *scene = ui->scenes->GetCurrentScene();
	if (scene) {
		ui->scenes->MoveSceneToBottom(scene);
		SaveProject();
		OBSProjector::UpdateMultiviewProjectors();
	}
}

void OBSBasic::EditSceneItemName()
{
	int idx = GetTopSelectedSourceItem();
	ui->sources->Edit(idx);
}

void OBSBasic::OnSceneDoubleClicked()
{
	if (IsPreviewProgramMode()) {
		bool doubleClickSwitch =
			config_get_bool(App()->GetUserConfig(), "BasicWindow", "TransitionOnDoubleClick");

		if (doubleClickSwitch)
			TransitionClicked();
	}
}

OBSData OBSBasic::BackupScene(obs_scene_t *scene, std::vector<obs_source_t *> *sources)
{
	OBSDataArrayAutoRelease undo_array = obs_data_array_create();

	if (!sources) {
		obs_scene_enum_items(scene, save_undo_source_enum, undo_array);
	} else {
		for (obs_source_t *source : *sources) {
			obs_data_t *source_data = obs_save_source(source);
			obs_data_array_push_back(undo_array, source_data);
			obs_data_release(source_data);
		}
	}

	OBSDataAutoRelease scene_data = obs_save_source(obs_scene_get_source(scene));
	obs_data_array_push_back(undo_array, scene_data);

	OBSDataAutoRelease data = obs_data_create();

	obs_data_set_array(data, "array", undo_array);
	obs_data_get_json(data);
	return data.Get();
}

static bool add_source_enum(obs_scene_t *, obs_sceneitem_t *item, void *p)
{
	auto sources = static_cast<std::vector<OBSSource> *>(p);
	sources->push_back(obs_sceneitem_get_source(item));
	return true;
}

void OBSBasic::CreateSceneUndoRedoAction(const QString &action_name, OBSData undo_data, OBSData redo_data)
{
	auto undo_redo = [this](const std::string &json) {
		OBSDataAutoRelease base = obs_data_create_from_json(json.c_str());
		OBSDataArrayAutoRelease array = obs_data_get_array(base, "array");
		std::vector<OBSSource> sources;
		std::vector<OBSSource> old_sources;

		/* create missing sources */
		const size_t count = obs_data_array_count(array);
		sources.reserve(count);

		for (size_t i = 0; i < count; i++) {
			OBSDataAutoRelease data = obs_data_array_item(array, i);
			const char *name = obs_data_get_string(data, "name");

			OBSSourceAutoRelease source = obs_get_source_by_name(name);
			if (!source)
				source = obs_load_source(data);

			sources.push_back(source.Get());

			/* update scene/group settings to restore their
			 * contents to their saved settings */
			obs_scene_t *scene = obs_group_or_scene_from_source(source);
			if (scene) {
				obs_scene_enum_items(scene, add_source_enum, &old_sources);
				OBSDataAutoRelease scene_settings = obs_data_get_obj(data, "settings");
				obs_source_update(source, scene_settings);
			}
		}

		/* actually load sources now */
		for (obs_source_t *source : sources)
			obs_source_load2(source);

		ui->sources->RefreshItems();
	};

	const char *undo_json = obs_data_get_last_json(undo_data);
	const char *redo_json = obs_data_get_last_json(redo_data);

	undo_s.add_action(action_name, undo_redo, undo_redo, undo_json, redo_json);
}

void OBSBasic::MoveSceneItem(enum obs_order_movement movement, const QString &action_name)
{
	OBSSceneItem item = GetCurrentSceneItem();
	obs_source_t *source = obs_sceneitem_get_source(item);

	if (!source)
		return;

	OBSScene scene = GetCurrentScene();
	std::vector<obs_source_t *> sources;
	if (scene != obs_sceneitem_get_scene(item))
		sources.push_back(obs_scene_get_source(obs_sceneitem_get_scene(item)));

	OBSData undo_data = BackupScene(scene, &sources);

	obs_sceneitem_set_order(item, movement);

	const char *source_name = obs_source_get_name(source);
	const char *scene_name = obs_source_get_name(obs_scene_get_source(scene));

	OBSData redo_data = BackupScene(scene, &sources);
	CreateSceneUndoRedoAction(action_name.arg(source_name, scene_name), undo_data, redo_data);
}

static void RenameListItem(OBSBasic *parent, SceneTree *sceneTree, obs_source_t *source, const string &name)
{
	const char *prevName = obs_source_get_name(source);
	if (name == prevName)
		return;

	OBSSourceAutoRelease foundSource = obs_get_source_by_name(name.c_str());
	QStandardItem *listItem = sceneTree->FindSceneItem(QT_UTF8(prevName));

	if (!listItem)
		return;

	if (foundSource || name.empty()) {
		listItem->setText(QT_UTF8(prevName));

		if (foundSource) {
			OBSMessageBox::warning(parent, QTStr("NameExists.Title"), QTStr("NameExists.Text"));
		} else if (name.empty()) {
			OBSMessageBox::warning(parent, QTStr("NoNameEntered.Title"), QTStr("NoNameEntered.Text"));
		}
	} else {
		auto undo = [prev = std::string(prevName)](const std::string &data) {
			OBSSourceAutoRelease source = obs_get_source_by_uuid(data.c_str());
			obs_source_set_name(source, prev.c_str());
		};

		auto redo = [name](const std::string &data) {
			OBSSourceAutoRelease source = obs_get_source_by_uuid(data.c_str());
			obs_source_set_name(source, name.c_str());
		};

		std::string source_uuid(obs_source_get_uuid(source));
		parent->undo_s.add_action(QTStr("Undo.Rename").arg(name.c_str()), undo, redo, source_uuid, source_uuid);

		listItem->setText(QT_UTF8(name.c_str()));
		obs_source_set_name(source, name.c_str());
	}
}

void OBSBasic::SceneNameEdited(QWidget *editor)
{
	OBSScene scene = GetCurrentScene();
	QLineEdit *edit = qobject_cast<QLineEdit *>(editor);
	string text = QT_TO_UTF8(edit->text().trimmed());

	if (!scene)
		return;

	obs_source_t *source = obs_scene_get_source(scene);
	RenameListItem(this, ui->scenes, source, text);

	/* A rename writes the tree item's text, which reaches the grid through the model's dataChanged; this is the
	 * same restatement called directly, because the rename is a user action whose effect must be on the screen
	 * before this call returns to the dialog that performed it. */
	ScheduleSceneGridSync();

	ui->scenesDock->addAction(renameScene);

	OnEvent(OBS_FRONTEND_EVENT_SCENE_LIST_CHANGED);
}

void OBSBasic::OpenSceneFilters()
{
	OBSScene scene = GetCurrentScene();
	OBSSource source = obs_scene_get_source(scene);

	CreateFiltersWindow(source);
}

static bool reset_tr(obs_scene_t * /* scene */, obs_sceneitem_t *item, void *)
{
	if (obs_sceneitem_is_group(item))
		obs_sceneitem_group_enum_items(item, reset_tr, nullptr);
	if (!obs_sceneitem_selected(item))
		return true;
	if (obs_sceneitem_locked(item))
		return true;

	obs_sceneitem_defer_update_begin(item);

	obs_transform_info info;
	vec2_set(&info.pos, 0.0f, 0.0f);
	vec2_set(&info.scale, 1.0f, 1.0f);
	info.rot = 0.0f;
	info.alignment = OBS_ALIGN_TOP | OBS_ALIGN_LEFT;
	info.bounds_type = OBS_BOUNDS_NONE;
	info.bounds_alignment = OBS_ALIGN_CENTER;
	info.crop_to_bounds = false;
	vec2_set(&info.bounds, 0.0f, 0.0f);
	obs_sceneitem_set_info2(item, &info);

	obs_sceneitem_crop crop = {};
	obs_sceneitem_set_crop(item, &crop);

	obs_sceneitem_defer_update_end(item);

	return true;
}

void OBSBasic::on_actionResetTransform_triggered()
{
	OBSScene scene = GetCurrentScene();

	OBSDataAutoRelease wrapper = obs_scene_save_transform_states(scene, false);
	obs_scene_enum_items(scene, reset_tr, nullptr);
	OBSDataAutoRelease rwrapper = obs_scene_save_transform_states(scene, false);

	std::string undo_data(obs_data_get_json(wrapper));
	std::string redo_data(obs_data_get_json(rwrapper));
	undo_s.add_action(QTStr("Undo.Transform.Reset").arg(obs_source_get_name(obs_scene_get_source(scene))),
			  undo_redo, undo_redo, undo_data, redo_data);

	obs_scene_enum_items(GetCurrentScene(), reset_tr, nullptr);
}

SourceTreeItem *OBSBasic::GetItemWidgetFromSceneItem(obs_sceneitem_t *sceneItem)
{
	int i = 0;
	SourceTreeItem *treeItem = ui->sources->GetItemWidget(i);
	OBSSceneItem item = ui->sources->Get(i);
	int64_t id = obs_sceneitem_get_id(sceneItem);
	while (treeItem && obs_sceneitem_get_id(item) != id) {
		i++;
		treeItem = ui->sources->GetItemWidget(i);
		item = ui->sources->Get(i);
	}
	if (treeItem)
		return treeItem;

	return nullptr;
}

void OBSBasic::on_actionSceneFilters_triggered()
{
	OBSSource sceneSource = GetCurrentSceneSource();

	if (sceneSource)
		OpenFilters(sceneSource);
}

/* The scene's UUID, or empty. One function on purpose: the cell's identity and the manual list's entries are read
 * by two different paths (a rebuild, and a drop that resolves a dragged name), and two ways to compute one
 * identity is two ways for them to disagree about what the same scene is (AGENTS 9.14's one-mechanism rule). */
static QString SceneUuidOf(obs_scene_t *scene)
{
	obs_source_t *source = scene ? obs_scene_get_source(scene) : nullptr;
	const char *uuid = source ? obs_source_get_uuid(source) : nullptr;
	return uuid ? QString::fromUtf8(uuid) : QString();
}

void OBSBasic::ActivateGridCell(QListWidgetItem *cell)
{
	if (!cell)
		return;

	obs_scene_t *scene = static_cast<obs_scene_t *>(cell->data(Qt::UserRole).value<void *>());
	if (!scene)
		return;

	/* The grid never touches libobs: it names a scene to the tree, and the tree's SetCurrentScene is the
	 * single road that publishes a choice of scene (it sets its own currentScene, moves the tree's highlight,
	 * and emits sceneSelectionChanged, which is where this app actually switches - OBSBasic.cpp). */
	ui->scenes->SetCurrentScene(scene);
}

void OBSBasic::SyncSceneGrid()
{
	/* The rebuild moves the highlight; sceneGridRebuilding tells the grid's currentItemChanged handler that
	 * this is the projection following the tree, not a user choosing a scene (which would otherwise publish a
	 * scene change through the tree - and through the graphics thread's read of currentScene - on every restatement). */
	sceneGridRebuilding = true;

	auto *grid = ui->sceneGrid;
	grid->clear();

	QList<QPair<QString, obs_scene_t *>> scenes;

	ui->scenes->EnumerateScenes([&scenes](const QString &name, obs_scene_t *scene) {
		scenes.append({name, scene});
		return true;
	});

	/* A cell carries two identities because they answer two different questions. Qt::UserRole is the
	 * obs_scene_t * the selection follows, which is the right thing to hold while the app runs. The UUID is what
	 * has to outlive a rename and a reload: the manual list is a list of UUIDs precisely so that renaming a
	 * scene keeps its cell (a name would drop it in silence), and so that the list read back from the collection
	 * file can be matched to the scenes this load just created. */
	auto AddCell = [grid](obs_scene_t *scene, const QString &name) {
		const QString uuid = SceneUuidOf(scene);

		auto *item = new QListWidgetItem(name, grid);
		item->setData(Qt::UserRole, QVariant::fromValue<void *>(scene));
		if (!uuid.isEmpty())
			item->setData(GridSceneUuidRole, uuid);
		/* The cell is one line wide, so a long name is elided by the view; the tooltip is the whole name,
		 * which is what the tree gives a collapsed folder row too. */
		item->setToolTip(name);
	};

	if (grid->GetMode() == SceneGridList::Mode::Manual) {
		/* Manual mode walks the person's list and not the tree, because the order is the order things were
		 * dropped and the set is the set they chose. A UUID that resolves to nothing draws nothing, and is
		 * NOT pruned here: a sync also runs while a collection is still being filled, and a pass that deleted
		 * what it happened not to see at that moment would eat a person's list for a timing artifact. The
		 * pruning is at the load, where the scene set is final (PruneSceneGridManualList). */
		QHash<QString, QPair<QString, obs_scene_t *>> byUuid;
		for (const auto &pair : scenes) {
			const QString uuid = SceneUuidOf(pair.second);
			if (!uuid.isEmpty() && !byUuid.contains(uuid))
				byUuid.insert(uuid, pair);
		}

		for (const QString &uuid : grid->ManualSceneUuids()) {
			const auto found = byUuid.constFind(uuid);
			if (found == byUuid.constEnd())
				continue;
			AddCell(found->second, found->first);
		}
	} else {
		for (const auto &pair : scenes)
			AddCell(pair.second, pair.first);
	}

	SyncSceneGridSelection();

	sceneGridRebuilding = false;
}

/* The one way the grid's rows are restated. The scene list changes from many places (a load, the toolbar's +,
 * a folder move, an undo, a rename, a drag in the tree) and every one of them mutates the tree's model, so the
 * model's signals are the caller and this is the single place that decides when and whether to rebuild. It
 * coalesces onto the next event-loop turn: a collection load inserts one row per scene, and rebuilding once per
 * row would rebuild the whole grid N times while the model is still being filled.
 *
 * It also does NOT ask whether the dock is visible. A QSignalBlocker over the dock (setupDockAction, on the menu
 * path that a person uses) does not stop the widget from becoming visible - it stops the *signal* that used to
 * be the only thing asking this question. The dock's own show event calls this, which is the version of the
 * question that cannot be answered wrong. */
void OBSBasic::ScheduleSceneGridSync()
{
	if (sceneGridSyncQueued)
		return;

	sceneGridSyncQueued = true;
	QTimer::singleShot(0, this, [this]() {
		sceneGridSyncQueued = false;
		SyncSceneGrid();
	});
}

/* Move the grid's highlight onto the scene the tree has selected, without touching the rows. Rebuilding the
 * rows to answer a selection would re-create every item on each scene switch - and the itemChanged it causes
 * would travel back through the grid's currentItemChanged into the tree. */
void OBSBasic::SyncSceneGridSelection()
{
	auto *grid = ui->sceneGrid;
	obs_scene_t *current = ui->scenes->GetCurrentScene();

	for (int i = 0; i < grid->count(); i++) {
		auto *item = grid->item(i);
		if (static_cast<obs_scene_t *>(item->data(Qt::UserRole).value<void *>()) == current) {
			if (grid->currentItem() != item)
				grid->setCurrentItem(item);
			break;
		}
	}

	/* "Remove From Grid" means *the selected cell*, so its enablement is a fact about the selection - and this is
	 * the one function that runs whenever the selection moves, from the tree and from a click on a cell alike.
	 * Restating it only on a list change shipped a grid where a person who had clicked a cell still found the
	 * entry greyed out, and it is what let a gate press a disabled action and call the result a pass (AGENTS 8
	 * rule 2, AGENTS 9.2: a control the user cannot meaningfully use is a control the user does not have). */
	RestateSceneGridMode();
}

/* ------------------------------------- the grid's two views -------------------------------------
 *
 * The mode and the manual list live in SceneGridList. What lives here is everything the widget cannot own by
 * itself: the menu that switches them (it needs the locale, the current scene, and the app's save), the hint line
 * that speaks for an empty list (a sibling of the grid in the dock, not part of the view), and the UUID lookup
 * that turns a dragged name into something a rename cannot move.
 */

void OBSBasic::SetupSceneGridContextMenu()
{
	auto *grid = ui->sceneGrid;

	/* Built once, parented to the grid, and each one named. Two reasons that are one reason: this menu is the only
	 * surface through which a person reaches either view, and a menu constructed inside the request handler shows
	 * the state of the instant it was built and can be addressed by nothing in between - neither by a person nor
	 * by the UI probe (AGENTS 8 rule 1). The actions are the state; the menu is where they appear. */
	sceneGridMenu = new QMenu(grid);
	sceneGridMenu->setObjectName("sceneGridMenu");

	sceneGridShowAllAction = new QAction(QTStr("Basic.Main.SceneGrid.ShowAll"), grid);
	sceneGridShowAllAction->setObjectName("sceneGridShowAllAction");
	sceneGridShowAllAction->setCheckable(true);
	connect(sceneGridShowAllAction, &QAction::triggered, this,
		[this]() { SetSceneGridMode(SceneGridList::Mode::All); });

	sceneGridShowManualAction = new QAction(QTStr("Basic.Main.SceneGrid.ShowManual"), grid);
	sceneGridShowManualAction->setObjectName("sceneGridShowManualAction");
	sceneGridShowManualAction->setCheckable(true);
	connect(sceneGridShowManualAction, &QAction::triggered, this,
		[this]() { SetSceneGridMode(SceneGridList::Mode::Manual); });

	/* Exclusive, because the pair of check marks is the only thing that tells a person which view they are
	 * looking at: two ticks, or none, is the same class of defect as a section that reports itself closed while
	 * its rows are laid out (AGENTS 9.19). */
	auto *modeGroup = new QActionGroup(sceneGridMenu);
	modeGroup->setExclusive(true);
	modeGroup->addAction(sceneGridShowAllAction);
	modeGroup->addAction(sceneGridShowManualAction);

	/* The three edits the manual list supports. "Add the scene you are looking at" exists because a drag is not
	 * the only way to put a scene into a list - and because it makes the drop's consumer reachable without a
	 * synthetic mouse, which is what lets a gate score the list rather than admire it. */
	sceneGridAddCurrentAction = new QAction(QTStr("Basic.Main.SceneGrid.AddCurrent"), grid);
	sceneGridAddCurrentAction->setObjectName("sceneGridAddCurrentAction");
	connect(sceneGridAddCurrentAction, &QAction::triggered, this, [this, grid]() {
		const QString uuid = SceneUuidOf(ui->scenes->GetCurrentScene());
		if (uuid.isEmpty()) {
			/* Spoken rather than inert (AGENTS 9.14): a press that does nothing and says nothing teaches a
			 * person that the entry is decorative. */
			blog(LOG_INFO, "Scene Grid: nothing to add - the Scenes list has no current scene");
			return;
		}
		grid->AddManualSceneUuid(uuid);
	});

	/* Remove works on the grid's **current** cell and not on the cell under the cursor: in the real flow they are
	 * the same cell, because Qt moves the selection to where a right-click lands, and in a programmatic flow
	 * there is no cursor. Two sources of truth for one entry that changes a person's list is how a Remove starts
	 * taking out the wrong scene. */
	sceneGridRemoveAction = new QAction(QTStr("Basic.Main.SceneGrid.Remove"), grid);
	sceneGridRemoveAction->setObjectName("sceneGridRemoveAction");
	connect(sceneGridRemoveAction, &QAction::triggered, this, [grid]() {
		QListWidgetItem *cell = grid->currentItem();
		if (!cell)
			return;
		const QString uuid = cell->data(GridSceneUuidRole).toString();
		if (uuid.isEmpty())
			return;
		grid->RemoveManualSceneUuid(uuid);
	});

	sceneGridClearAction = new QAction(QTStr("Basic.Main.SceneGrid.Clear"), grid);
	sceneGridClearAction->setObjectName("sceneGridClearAction");
	connect(sceneGridClearAction, &QAction::triggered, this, [grid]() { grid->ClearManualSceneUuids(); });

	sceneGridMenu->addAction(sceneGridShowAllAction);
	sceneGridMenu->addAction(sceneGridShowManualAction);
	sceneGridMenu->addSeparator();
	sceneGridMenu->addAction(sceneGridAddCurrentAction);
	sceneGridMenu->addAction(sceneGridRemoveAction);
	sceneGridMenu->addAction(sceneGridClearAction);

	grid->setContextMenuPolicy(Qt::CustomContextMenu);
	connect(grid, &QWidget::customContextMenuRequested, this, [this, grid](const QPoint &pos) {
		/* Restated at the moment the menu is about to be seen, and not only when something changed: this menu is
		 * the mode's only display, so it is the widget that must not be able to go stale - a load that fired no
		 * signal, or a list emptied by deleting the last scene it named, would otherwise be shown as it was
		 * before the change. */
		RestateSceneGridMode();
		sceneGridMenu->popup(grid->viewport()->mapToGlobal(pos));
	});

	/* Construction is not a transition (AGENTS 9.19): the actions were created unchecked and the hint label was
	 * created hidden, and the state the grid begins in - All mode, no manual list - fires no signal at all. So
	 * the beginning state is written here, by hand, and not waited for. */
	RestateSceneGridMode();
}

/* OBS recolours a toolbar glyph with a stylesheet rule that matches the **class** property - `.icon-trash`,
 * `.icon-filter`, `.icon-up`, `.icon-down`, `.icon-plus` in frontend/data/themes/Yami.obt, each one a
 * `qproperty-icon: url(theme:Dark/x.svg)`. A stylesheet reads the properties of the object it polishes, and for a
 * toolbar entry that object is the QToolButton Qt created for the action - **not** the QAction. OBSBasic.ui
 * declares the hook on the action (every one of the scene row's five entries carries it), so the declaration lands
 * where the style never looks and the button paints the monochrome SVG the form shipped: the report of 2026-12-10
 * was "the - of removeselecteditem and the open scene filters button have for the scene grid the wrong color, they
 * are black instead of white" - and the + of that same row was white all along, because it is not an action entry
 * but a created QToolButton that carries the property itself (OBSBasic::CreateSceneAddMenuButton).
 *
 * So the hook is **read off the action and put on the button**, which keeps OBSBasic.ui the one place that says
 * which themed glyph each command wants; nothing here invents a name. An entry whose action carries no hook is
 * left exactly as Qt made it, and an entry whose button already carries it (the created +) is skipped - a
 * re-polish that changes nothing is churn on every dock rebuild.
 *
 * Runs once per build of the two rows. A theme change re-polishes every widget through the app's style machinery
 * and the property survives that, so the icons come back themed without this being called again. */
static void ThemeToolbarRow(QToolBar *bar)
{
	if (!bar)
		return;

	for (QAction *act : bar->actions()) {
		if (!act || act->isSeparator())
			continue;

		const QString hook = act->property("class").toString();
		if (hook.isEmpty())
			continue;

		QWidget *btn = bar->widgetForAction(act);
		if (!btn || btn->property("class").toString() == hook)
			continue;

		btn->setProperty("class", hook);
		/* The button was polished when the toolbar created it, and a dynamic property schedules nothing on its
		 * own: unpolish/polish is how a style is told to re-read one. */
		btn->style()->unpolish(btn);
		btn->style()->polish(btn);
		btn->update();

		/* And the part that is not obvious: a QToolBar watches QAction::changed and re-copies the ACTION's icon
		 * onto its button (Qt's QToolBarPrivate::_q_actionChanged). A themed glyph that lives only on the button
		 * therefore survives until the command's enablement, text or tooltip moves - which is precisely what
		 * happens to this dock's two arrows, because RestateSceneGridMode() sets both on every mode change and
		 * every list edit. Measured the same day: 254 before a scene drag, 0 after one, with the class property
		 * still on the button - the gate caught what the eye saw as "still black".
		 *
		 * So the icon the stylesheet resolved is handed to the action, and the toolbar's own re-sync then copies
		 * the themed one. The theme keeps owning WHICH file a hook means (the sheet resolved it, nothing here
		 * names it); the action stops carrying the form's monochrome fallback. A cache-key comparison is the
		 * guard: when the sheet had nothing to give, the two icons are the same object and the action is left
		 * exactly as it was. */
		if (auto *tb = qobject_cast<QToolButton *>(btn)) {
			const QIcon themed = tb->icon();
			if (!themed.isNull() && themed.cacheKey() != act->icon().cacheKey())
				act->setIcon(themed);
		}
	}
}

/* The two arrows of this dock's toolbar.
 *
 * They used to be ui->actionSceneUp / ui->actionSceneDown - the **Scenes dock's** commands, put in this toolbar
 * when the dock was first cut out of the scene list (they sit there in OBSBasic.ui at the batch base, so this is
 * not a regression of the two-view feature; what that feature added is a second order, and nobody gave this dock
 * a command for the order it had just gained). Pressing them under a grid in Manual mode moved the *tree*, and
 * the report of 2026-12-10 says what that reads like: "it reorders them also in the scene tree dock even though
 * I never clicked anything there". Two docks sharing one QAction is one order with two faces.
 *
 * Restated in code and not in the .ui because these commands need the locale, the tree's icons and the app's save -
 * all of which are here, beside the five menu actions that share the mode with them.
 *
 * The + came by the same mistake from the other side: OBSBasic.cpp used to give **this** dock the Scenes dock's
 * folder-aware menu button, on the reasoning that two neighbouring docks must not offer two different + buttons.
 * But a folder is a row of the tree - this grid's cells are scenes, one per cell, with no nesting anywhere in it -
 * so the entry offered a command this surface cannot show the result of (AGENTS 9.2: a control the user cannot
 * meaningfully use is a control that surface does not have). The dock's + is now its own command: one press, one
 * new scene, on the grid. It carries the tree's icon and the tree's theme hook, and not the tree's QAction, which
 * is AGENTS 9.22 read the second way: the same glyph on two surfaces is fine, the same *state edit* is not. */
void OBSBasic::SetupSceneGridToolbar()
{
	auto *grid = ui->sceneGrid;
	auto *toolbar = ui->sceneGridToolbar;

	/* Out of **this** toolbar only; the Scenes dock's row and Edit > Order keep the tree's pair untouched. */
	toolbar->removeAction(ui->actionSceneUp);
	toolbar->removeAction(ui->actionSceneDown);

	sceneGridUpAction = new QAction(QTStr("Basic.Main.SceneGrid.MoveUp"), grid);
	sceneGridUpAction->setObjectName("sceneGridUpAction");
	sceneGridUpAction->setIcon(ui->actionSceneUp->icon());
	sceneGridUpAction->setProperty("class", "icon-up"); /* ThemeToolbarRow carries it to the button */
	connect(sceneGridUpAction, &QAction::triggered, this, [this]() { MoveGridScene(true); });

	sceneGridDownAction = new QAction(QTStr("Basic.Main.SceneGrid.MoveDown"), grid);
	sceneGridDownAction->setObjectName("sceneGridDownAction");
	sceneGridDownAction->setIcon(ui->actionSceneDown->icon());
	sceneGridDownAction->setProperty("class", "icon-down");
	connect(sceneGridDownAction, &QAction::triggered, this, [this]() { MoveGridScene(false); });

	/* The dock's +: the same glyph and tooltip family as the tree's add, and a different command - it adds the
	 * scene **to this grid** (AddSceneToGrid), which in the Manual view is the only way the new cell can appear.
	 * The tree's action leaves this toolbar entirely; the Scenes dock keeps its copy of it. */
	toolbar->removeAction(ui->actionAddScene);
	sceneGridAddAction = new QAction(QTStr("Basic.Main.SceneGrid.AddScene"), grid);
	sceneGridAddAction->setObjectName("sceneGridAddAction");
	sceneGridAddAction->setIcon(ui->actionAddScene->icon());
	sceneGridAddAction->setToolTip(QTStr("Basic.Main.SceneGrid.AddSceneTip"));
	sceneGridAddAction->setProperty("class", "icon-plus");
	connect(sceneGridAddAction, &QAction::triggered, this, &OBSBasic::AddSceneToGrid);
	toolbar->insertAction(ui->actionRemoveScene, sceneGridAddAction);

	toolbar->addAction(sceneGridUpAction);
	toolbar->addAction(sceneGridDownAction);

	/* Both rows, from one call: the two docks show the same five commands, and a glyph themed in one of them and
	 * not in the other is the drift the t89 comparison exists to catch. */
	ThemeToolbarRow(toolbar);
	ThemeToolbarRow(ui->scenesToolbar);

	/* And again whenever the theme changes: the hook is a stylesheet rule, and each sheet resolves it to its own
	 * file (Yami's Dark/trash.svg against the Light pack's, the System pack having rules for fewer hooks than
	 * either). The hand-back below puts the resolved icon on the action, so a row themed under one theme and left
	 * alone keeps that pixmap after a switch - and the toolbar's re-sync would then restore it on the arrow's next
	 * enablement change, which is the dark glyph returning by a route nobody walked. */
	connect(App(), &OBSApp::StyleChanged, this, [this]() {
		ThemeToolbarRow(ui->sceneGridToolbar);
		ThemeToolbarRow(ui->scenesToolbar);
	});

	/* Construction is not a transition (AGENTS 9.19): a QAction is born enabled, and the state that decides
	 * what these two can move - the view and the highlighted cell - fires no signal for what it already holds. */
	RestateSceneGridMode();
}

/* One arrow press, and the one place the answer to it is spoken. */
void OBSBasic::MoveGridScene(bool up)
{
	auto *grid = ui->sceneGrid;
	if (up ? grid->MoveCurrentSceneUp() : grid->MoveCurrentSceneDown())
		return;

	/* The press was real and the view could not honour it, so it gets a sentence rather than silence (AGENTS
	 * 9.14). Two causes, and the log names which: the All view has no order of its own to move - it is the
	 * tree's projection, and the Scenes dock is where that order is edited - or the highlighted cell has
	 * nowhere further to go. The button is greyed for the first of them, so the log line is what a programmatic
	 * press (a gate, a hotkey added later) leaves behind. */
	const bool manual = (grid->GetMode() == SceneGridList::Mode::Manual);
	blog(LOG_INFO, "Scene Grid: move %s did nothing - %s", up ? "up" : "down",
	     manual ? "the highlighted cell is already the first or the last one of the grid's list"
		    : "the grid is showing all scenes and has no list of its own to reorder (right-click the grid "
		      "and pick Added Scenes)");
}

/* The dock's +: one press, one new scene, on the grid.
 *
 * Two views, one button, and the difference between them is read before the dialog opens. The All view shows every
 * scene of the collection, so the scene the flow creates is on screen when it returns. The Manual view shows only
 * what this dock's own list holds (SyncSceneGrid walks manualUuids, not the tree), so the same press would produce
 * a scene the person who pressed for it cannot see - the press that does nothing the user can read, which is the
 * shape AGENTS 9.14 refuses. The list edit is therefore this function's and not the shared add flow's: the tree's +
 * creates a scene, the grid's + creates one *and* puts it on the grid.
 *
 * What follows the append is not done here: manualListChanged is wired in OBSBasic.cpp to the trio a mode change and
 * a drop already get (restate, rebuild, save), and a fourth surface copying that trio is a fourth place to forget
 * the save. */
void OBSBasic::AddSceneToGrid()
{
	auto *grid = ui->sceneGrid;
	/* Read the view **before** the name dialog: that dialog is modal, and whatever changes while it is open is
	 * not the state the press was made in. */
	const bool manual = (grid->GetMode() == SceneGridList::Mode::Manual);

	const QString uuid = AddSceneWithDialog();
	if (uuid.isEmpty())
		return; /* cancelled, or the name refused: nothing was created, so there is nothing to add */

	if (!manual)
		return;

	if (grid->AddManualSceneUuid(uuid))
		blog(LOG_INFO, "Scene Grid: the + created a scene and added it to the grid's list");
}

void OBSBasic::RestateSceneGridMode()
{
	auto *grid = ui->sceneGrid;
	const bool manual = (grid->GetMode() == SceneGridList::Mode::Manual);
	const bool empty = grid->ManualSceneUuids().isEmpty();
	const bool refused = sceneGridDropRefused;

	/* Both halves of every state this mode decides, from one function - which is what lets a gate assert the
	 * pair instead of one half at a time (AGENTS 9.19). */
	sceneGridShowAllAction->setChecked(!manual);
	sceneGridShowManualAction->setChecked(manual);

	/* The three edits have no meaning in the All view: there is no list to add to, to take out of, or to clear.
	 * Unavailable there rather than present and inert (AGENTS 9.2: a control the user cannot meaningfully use is
	 * a control the user does not have). */
	sceneGridAddCurrentAction->setEnabled(manual);
	sceneGridRemoveAction->setEnabled(manual && grid->currentItem() != nullptr);
	sceneGridClearAction->setEnabled(manual && !empty);

	/* The two arrows answer the same question as the three edits, because they move the same thing: this dock's
	 * list. Greyed in the All view rather than present and reaching into the other dock's order - which is what
	 * they did while they were the tree's actions (AGENTS 9.2: a control the user cannot meaningfully use is a
	 * control the user does not have). Guarded because this is the one writer called from three places (a build,
	 * a mode change, a collection load), and a build-order change must not become a null deref of a member the
	 * caller cannot see. */
	if (sceneGridUpAction && sceneGridDownAction) {
		const bool canMoveCell = manual && grid->currentItem() != nullptr;
		/* The tooltip is what makes the two docks' independence readable at the window instead of something a
		 * person learns by pressing a button and watching the wrong dock move: it names what the arrow moves,
		 * and in the All view why it cannot. */
		const QString moveTip = manual ? QTStr("Basic.Main.SceneGrid.MoveTip")
					       : QTStr("Basic.Main.SceneGrid.MoveTipAll");
		sceneGridUpAction->setEnabled(canMoveCell);
		sceneGridDownAction->setEnabled(canMoveCell);
		sceneGridUpAction->setToolTip(moveTip);
		sceneGridDownAction->setToolTip(moveTip);
	}

	/* The hint line is the only thing that separates an empty manual grid from a broken one - they are the same
	 * pixels otherwise, and this dock's whole history is a blank rectangle a person had to explain. One writer
	 * for the two sentences, so they cannot both be on screen: an empty list asks for the drag, a refused drag
	 * says what it could not find in this collection. */
	ui->sceneGridManualHint->setText(refused ? QTStr("Basic.Main.SceneGrid.DropFailed")
						 : QTStr("Basic.Main.SceneGrid.ManualHint"));
	ui->sceneGridManualHint->setVisible(refused || (manual && empty));
}

void OBSBasic::SetSceneGridMode(SceneGridList::Mode mode)
{
	/* Any deliberate mode change retires the refusal sentence: it described a drag that could not be honoured,
	 * and the person has since moved to another view or made another attempt. */
	sceneGridDropRefused = false;

	/* On a real change the widget emits modeChanged, and the app's answer to that signal is the restatement, the
	 * rebuild of the rows, and the write of the collection file (wired in OBSBasic.cpp). */
	ui->sceneGrid->SetMode(mode);

	/* ...and restated once more here, because setting the mode the grid already holds emits nothing at all, and
	 * the check marks and the hint line would go on describing the state from before this press (9.19). */
	RestateSceneGridMode();
}

void OBSBasic::HandleSceneGridDrop(int added, bool switchedFromAll)
{
	/* A drop that worked is the end of any earlier refusal, and it is the one grid event a person cannot
	 * reconstruct afterwards from the window alone: the cells show the result, not what was asked for. So the
	 * count and the view change are said out loud, once per drop (AGENTS 9.14). */
	sceneGridDropRefused = false;

	blog(LOG_INFO, "Scene Grid: %lld scene(s) added by drag%s", static_cast<long long>(added),
	     switchedFromAll ? " - the grid switched to Manual (Added Scenes) to show them" : "");

	RestateSceneGridMode();
}

void OBSBasic::HandleSceneGridDropRejected()
{
	if (!sceneGridDropRefused) {
		/* Spoken twice, because each record has to stand on its own (AGENTS 9.14): the hint line is what the
		 * person sees at the window, this line is what a log carries when the window is gone. Sticky rather than
		 * timed - a message that leaves after three seconds is one a person watching the thing they dragged can
		 * miss entirely.
		 *
		 * This is the only refusal the grid makes. The first version also refused a drop while the dock showed
		 * all scenes and told the person to switch modes first; Qt then showed its "no drop" cursor and said
		 * nothing, because a target that ignores the enter event is never sent the drop event that could have
		 * explained itself - and the feature was reported as broken. A request that CAN be honoured is honoured;
		 * this branch is for the one that cannot. */
		blog(LOG_INFO,
		     "Scene Grid: drop refused - the dragged data named no scene of this collection, so nothing was "
		     "added (a scene deleted mid-drag, or a drag that did not start in the Scenes list)");
		sceneGridDropRefused = true;
	}

	RestateSceneGridMode();
}

/* The grid's edits are cheap to make and expensive to write: one drop of five scenes fires a mode change and a
 * list change, and each used to rewrite the collection JSON on its own. Coalesced onto the next event-loop turn
 * the way the row rebuild is, so one decision costs one file. */
void OBSBasic::ScheduleSceneGridSave()
{
	if (sceneGridSaveQueued)
		return;

	sceneGridSaveQueued = true;
	QTimer::singleShot(0, this, [this]() {
		sceneGridSaveQueued = false;
		SaveProject();
	});
}

QString OBSBasic::ResolveSceneUuidByName(const QString &name) const
{
	if (name.isEmpty())
		return QString();

	/* The tree is the one scene list, so this is the same walk the cells are built from and a dragged name can
	 * not mean something else than a rendered cell does. Empty answers "not a scene" - a folder row's text, or a
	 * scene deleted between the drag starting and landing - which the grid treats as "not added" rather than
	 * storing a name in a field whose contract is that a rename does not touch it. */
	QString found;
	ui->scenes->EnumerateScenes([&found, &name](const QString &sceneName, obs_scene_t *scene) {
		if (!found.isEmpty() || sceneName != name)
			return;
		found = SceneUuidOf(scene);
	});
	return found;
}

void OBSBasic::PruneSceneGridManualList()
{
	/* An entry whose scene is gone draws nothing, so this is not a correctness fix - it is the file not growing
	 * on its own. It runs here, at the one point where the scene set is final, and never from SyncSceneGrid(),
	 * which also runs mid-load: a pass that deleted what it happened not to see yet would eat a person's list for
	 * a timing artifact. */
	QSet<QString> live;
	ui->scenes->EnumerateScenes([&live](const QString &, obs_scene_t *scene) {
		const QString uuid = SceneUuidOf(scene);
		if (!uuid.isEmpty())
			live.insert(uuid);
	});

	const QStringList listed = ui->sceneGrid->ManualSceneUuids();
	QStringList kept;
	for (const QString &uuid : listed) {
		if (live.contains(uuid))
			kept.append(uuid);
	}

	if (kept == listed)
		return;

	const qsizetype dropped = listed.size() - kept.size();
	blog(LOG_INFO, "Scene Grid: pruned %lld manual entr%s whose scene is not in this collection",
	     static_cast<long long>(dropped), dropped == 1 ? "y" : "ies");
	ui->sceneGrid->SetManualSceneUuids(kept);
}
