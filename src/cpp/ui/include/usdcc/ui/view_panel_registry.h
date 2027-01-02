#pragma once

#include "usdcc/usd/stage.h"

#include <QString>

#include <functional>
#include <string>
#include <vector>

class QWidget;

namespace ads {
class CDockManager;
}

namespace usdcc::ui {

class ViewPanel;

// The ViewPanel types the app can create on demand — what the Stages menu
// offers for each open stage. The app registers its types at startup (their
// constructors need app-level objects such as the tool set or undo manager,
// which the factories capture); anything listing panel types reads them from
// here, so a type registered later shows up without further changes.
class ViewPanelRegistry {
public:
    // Creates a panel showing `stage`, titled `title`, parented to `parent`;
    // the caller docks it.
    using Factory = std::function<ViewPanel*(const usdcc::usd::StageRefPtr& stage, const QString& title,
                                             QWidget* parent)>;

    struct Entry {
        QString id;           // stable, e.g. "viewport"; also the base of objectNames
        QString displayName;  // shown to the user, e.g. "Viewport"
        Factory create;
        // In the View Panels menu. False for a type opened only from elsewhere, such as a
        // primvar view's own panel, which the Primvars panel's Open in Own Panel opens.
        bool listedInMenu = true;
    };

    // A panel's type id, set by open() (and on the startup panels by the
    // app); copied by Duplicate.
    static constexpr const char* kTypeProperty = "usdccPanelType";

    // Registers a type; registering an id again replaces it in place. Defines the
    // type's settings, labelled `displayName`, on the Appearance page of the Settings
    // dialog: a check box under Follow Current Stage (followSettingKey()) and a list under
    // New Panels Open At (dockingAreaSettingKey()).
    // `listedInMenu`: see Entry.
    void add(const QString& id, const QString& displayName, Factory create, bool listedInMenu = true);
    // False if it isn't registered. Panels of it that are open aren't touched, and
    // its settings stay defined (a plugin turned on again finds them as they were).
    bool remove(const QString& id);

    // "Appearance/followCurrentStage.<id>": on, every panel of type `id` follows the
    // current stage (ViewPanel::setFollowsCurrentStage()), new ones as they get their
    // type; turning it on or off starts or stops it in all open ones.
    static std::string followSettingKey(const QString& id);
    // That setting's value: false for a type never registered.
    static bool followsCurrentStageByDefault(const QString& id);

    // Where a new panel opens: beside the others of its class, with the viewports, or at an
    // edge of the window.
    enum class DockingArea {
        Automatic,
        Center,
        Left,
        Right,
        Top,
        Bottom
    };
    // "Appearance/dockingArea.<id>": where a new panel of type `id` opens, by the names above.
    static std::string dockingAreaSettingKey(const QString& id);
    // That setting's value: Automatic for a type never registered.
    static DockingArea dockingArea(const QString& id);

    // In registration order.
    const std::vector<Entry>& entries() const { return m_entries; }
    const Entry* find(const QString& id) const;

    // Creates a panel of type `id` showing `stage` (null: none), with its type
    // property and a unique objectName, without docking it. Null for an unknown id.
    ViewPanel* create(const QString& id, const usdcc::usd::StageRefPtr& stage, ads::CDockManager* dockManager,
                      QWidget* parent) const;

    // Creates a panel of type `id` for `stage`, docks it in `dockManager` (dock()) and
    // brings it to the front. Null for an unknown id, or without a stage.
    ViewPanel* open(const QString& id, const usdcc::usd::StageRefPtr& stage, ads::CDockManager* dockManager,
                    QWidget* parent) const;
    // Docks a panel create() made where its type's setting says (dockingArea()). At an edge,
    // as a tab of what is there or along the whole edge. In the centre, as a tab of the
    // viewports' area. With Automatic, as a tab next to a panel of the same class that is on
    // screen, otherwise in the centre area. With `toFront` off, the tab in front of the area
    // it joins stays there.
    static void dock(ViewPanel* panel, ads::CDockManager* dockManager, bool toFront = true);

    // Across a restart. The dock layout (MainWindow::restoreLayout()) can
    // only place panels that exist, and the app makes only its startup ones,
    // so savePanels() lists the other open ones with a type (each one's
    // type, name, title and stage file) in the settings, and restorePanels()
    // makes them again, before the layout is restored. Their stages aren't reopened: a
    // panel gets its stage back if `findStage` finds it open (by the root
    // layer's identifier), and is empty otherwise. Panels whose names exist
    // already (the startup ones) are left alone.
    using StageLookup = std::function<usdcc::usd::StageRefPtr(const QString& identifier)>;
    void savePanels(ads::CDockManager* dockManager) const;
    void restorePanels(ads::CDockManager* dockManager, QWidget* parent, const StageLookup& findStage) const;

private:
    std::vector<Entry> m_entries;
};

// `base` if `taken(base)` is false, else the first free "base (2)",
// "base (3)", ...
QString uniqueName(const QString& base, const std::function<bool(const QString&)>& taken);

}  // namespace usdcc::ui
