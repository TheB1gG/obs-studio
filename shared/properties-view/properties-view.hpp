#pragma once

#include <vertical-scroll-area.hpp>
#include <obs-data.h>
#include <obs.hpp>
#include <qtimer.h>
#include <QPointer>
#include <vector>
#include <memory>
#include <string>
#include <functional>

class QFormLayout;
class OBSPropertiesView;
class QLabel;

typedef obs_properties_t *(*PropertiesReloadCallback)(void *obj);
typedef void (*PropertiesUpdateCallback)(void *obj, obs_data_t *old_settings, obs_data_t *new_settings);
typedef void (*PropertiesVisualUpdateCb)(void *obj, obs_data_t *settings);

/* ------------------------------------------------------------------------- */

class WidgetInfo : public QObject {
	Q_OBJECT

	friend class OBSPropertiesView;

private:
	OBSPropertiesView *view;
	obs_property_t *property;
	QWidget *widget;
	QPointer<QTimer> update_timer;
	bool recently_updated = false;
	OBSData old_settings_cache;

	void BoolChanged(const char *setting);
	void IntChanged(const char *setting);
	void FloatChanged(const char *setting);
	void TextChanged(const char *setting);
	bool PathChanged(const char *setting);
	void ListChanged(const char *setting);
	bool ColorChangedInternal(const char *setting, bool supportAlpha);
	bool ColorChanged(const char *setting);
	bool ColorAlphaChanged(const char *setting);
	bool FontChanged(const char *setting);
	void GroupChanged(const char *setting);
	void EditableListChanged();
	void ButtonClicked();

	void TogglePasswordText(bool checked);

public:
	inline WidgetInfo(OBSPropertiesView *view_, obs_property_t *prop, QWidget *widget_)
		: view(view_),
		  property(prop),
		  widget(widget_)
	{
	}

	~WidgetInfo()
	{
		if (update_timer) {
			update_timer->stop();
			QMetaObject::invokeMethod(update_timer, "timeout");
			update_timer->deleteLater();
		}
	}

public slots:

	void ControlChanged();

	/* editable list */
	void EditListAdd();
	void EditListAddText();
	void EditListAddFiles();
	void EditListAddDir();
	void EditListRemove();
	void EditListEdit();
	void EditListUp();
	void EditListDown();
};

/* ------------------------------------------------------------------------- */

class OBSPropertiesView : public VScrollArea {
	Q_OBJECT

	friend class WidgetInfo;

	using properties_delete_t = decltype(&obs_properties_destroy);
	using properties_t = std::unique_ptr<obs_properties_t, properties_delete_t>;

public:
	/* One entry of a grouped row: the name of the list property to place, and the short text to sit **beside**
	 * its box. The label is the consumer's, because the words that fit next to a box are the page's business
	 * ("Format", "Space", "Range") while the property's own description ("Color Format") is the field's
	 * business and stays as the label's tooltip. An empty label takes the description. */
	struct PropertyRowEntry {
		std::string name;
		std::string label;
	};

	/* A row the **consumer** builds and asks the form to place. The builder runs on every layout pass, so the
	 * widget it returns is always a child of the container this view owns and is always rebuilt with it - which
	 * is why the placement cannot be done by inserting into the form from outside: RefreshProperties() destroys
	 * that container and builds a new one, and a widget parked in it by a consumer would vanish at the first
	 * refresh, under the user's fingers. */
	using ConsumerRowBuilder = std::function<QWidget *(void)>;

private:
	QWidget *widget = nullptr;
	properties_t properties;
	OBSData settings;
	OBSWeakObjectAutoRelease weakObj;
	void *rawObj = nullptr;
	std::string type;
	PropertiesReloadCallback reloadCallback;
	PropertiesUpdateCallback callback = nullptr;
	PropertiesVisualUpdateCb visUpdateCb = nullptr;
	int minSize;
	/* The list properties this view lays out as **one** row at the top of the form, in the order the
	 * consumer named them, and the object name of that row. Both empty by default: a view that never calls
	 * SetRowGroupNames is built exactly as it was. */
	std::vector<PropertyRowEntry> rowGroup;
	std::string rowGroupName;
	/* The consumer's own row, the property whose row it asked to sit above, and whether the layout pass now
	 * running has placed it yet. All three inert by default: a view that never calls SetConsumerRowAbove is
	 * built exactly as it was - the same contract rowGroup keeps. */
	std::string consumerRowName;
	ConsumerRowBuilder consumerRowBuilder;
	bool consumerRowPlaced = false;
	std::vector<std::unique_ptr<WidgetInfo>> children;
	std::string lastFocused;
	QWidget *lastWidget = nullptr;
	bool deferUpdate;
	bool enableDefer = true;
	bool disableScrolling = false;

	template<typename Sender, typename SenderParent, typename... Args>
	QWidget *NewWidget(obs_property_t *prop, Sender *widget, void (SenderParent::*signal)(Args...));

	QWidget *AddCheckbox(obs_property_t *prop);
	QWidget *AddText(obs_property_t *prop, QFormLayout *layout, QLabel *&label);
	void AddPath(obs_property_t *prop, QFormLayout *layout, QLabel **label);
	QWidget *AddInt(obs_property_t *prop, QFormLayout *layout, QLabel **label);
	void AddFloat(obs_property_t *prop, QFormLayout *layout, QLabel **label);
	QWidget *AddList(obs_property_t *prop, bool &warning);
	bool IsRowGrouped(const char *name) const;
	QWidget *AddRowGroup(QFormLayout *layout);
	void AddConsumerRow(QFormLayout *layout, obs_property_t *property);
	void AddEditableList(obs_property_t *prop, QFormLayout *layout, QLabel *&label);
	QWidget *AddButton(obs_property_t *prop);
	void AddColorInternal(obs_property_t *prop, QFormLayout *layout, QLabel *&label, bool supportAlpha);
	void AddColor(obs_property_t *prop, QFormLayout *layout, QLabel *&label);
	void AddColorAlpha(obs_property_t *prop, QFormLayout *layout, QLabel *&label);
	void AddFont(obs_property_t *prop, QFormLayout *layout, QLabel *&label);
	void AddFrameRate(obs_property_t *prop, bool &warning, QFormLayout *layout, QLabel *&label);

	void AddGroup(obs_property_t *prop, QFormLayout *layout);

	void AddProperty(obs_property_t *property, QFormLayout *layout);

	void resizeEvent(QResizeEvent *event) override;

	void GetScrollPos(int &h, int &v, int &hend, int &vend);
	void SetScrollPos(int h, int v, int old_hend, int old_vend);

private slots:
	void RefreshProperties();

public slots:
	void ReloadProperties();
	void SignalChanged();

signals:
	void PropertiesResized();
	void Changed();
	void PropertiesRefreshed();

public:
	OBSPropertiesView(OBSData settings, obs_object_t *obj, PropertiesReloadCallback reloadCallback,
			  PropertiesUpdateCallback callback, PropertiesVisualUpdateCb cb = nullptr, int minSize = 0);
	OBSPropertiesView(OBSData settings, void *obj, PropertiesReloadCallback reloadCallback,
			  PropertiesUpdateCallback callback, PropertiesVisualUpdateCb cb = nullptr, int minSize = 0);
	OBSPropertiesView(OBSData settings, const char *type, PropertiesReloadCallback reloadCallback, int minSize = 0);

#define obj_constructor(type)                                                                                     \
	inline OBSPropertiesView(OBSData settings, obs_##type##_t *type, PropertiesReloadCallback reloadCallback, \
				 PropertiesUpdateCallback callback, PropertiesVisualUpdateCb cb = nullptr,        \
				 int minSize = 0)                                                                 \
		: OBSPropertiesView(settings, (obs_object_t *)type, reloadCallback, callback, cb, minSize)        \
	{                                                                                                         \
	}

	obj_constructor(source);
	obj_constructor(output);
	obj_constructor(encoder);
	obj_constructor(service);
#undef obj_constructor

	inline obs_data_t *GetSettings() const { return settings; }

	inline void UpdateSettings()
	{
		if (callback)
			callback(OBSGetStrongRef(weakObj), nullptr, settings);
		else if (visUpdateCb)
			visUpdateCb(OBSGetStrongRef(weakObj), settings);
	}
	inline bool DeferUpdate() const { return deferUpdate; }
	inline void SetDeferrable(bool deferrable) { enableDefer = deferrable; }

	inline OBSObject GetObject() const { return OBSGetStrongRef(weakObj); }

	void setScrolling(bool enabled)
	{
		disableScrolling = !enabled;
		RefreshProperties();
	}

	/* Lay the named list properties out as ONE row at the top of this form - the text beside the box, in the
	 * order given - and skip them in the plugin's own row order, so three of the form's rows become one and
	 * sit above the plugin's fields. A name that is absent from this object, hidden, not a list, or a radio
	 * list is skipped; when nothing of the request applies, no row is built at all. The default is empty,
	 * which is every view this class built before the option existed.
	 *
	 * The constructors queue the first build, so a consumer that calls this right after construction gets
	 * the row on the first layout pass, with no second refresh and no extra Changed. */
	void SetRowGroupNames(std::vector<PropertyRowEntry> entries, const char *rowObjectName = "propRowGroup");

	/* Set a row the consumer builds directly **above** the row of the named property - the position the
	 * plugin's own order cannot give a field the plugin does not know about, which is what a control that
	 * retires two of the plugin's numbers needs in order to read as the field it replaces rather than as a
	 * note under the form.
	 *
	 * The builder is called on every layout pass and its widget is placed as one spanning row, so the row
	 * survives the container rebuild that RefreshProperties() performs (a consumer that inserted into the
	 * form itself would lose the widget at the first refresh). When this object carries no property of that
	 * name, the row is placed at the **end** of the form instead of being dropped: a control the user cannot
	 * reach is a control that does not exist. Nothing is asked, built or moved until this is called. */
	void SetConsumerRowAbove(const char *propertyName, ConsumerRowBuilder builder);

	void SetDisabled(bool disabled);

#define Def_IsObject(type)                                \
	inline bool IsObject(obs_##type##_t *type) const  \
	{                                                 \
		OBSObject obj = OBSGetStrongRef(weakObj); \
		return obj.Get() == (obs_object_t *)type; \
	}

	/* clang-format off */
	Def_IsObject(source)
	Def_IsObject(output)
	Def_IsObject(encoder)
	Def_IsObject(service)
	/* clang-format on */

#undef Def_IsObject
};
