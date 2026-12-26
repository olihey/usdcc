#pragma once

#include "usdcc/core/export.h"

#include "usdcc/core/signal.h"
#include "usdcc/ui/dock_panel.h"
#include "usdcc/usd/stage.h"

#include <QJsonObject>

#include <functional>
#include <memory>

class QBoxLayout;
class QComboBox;
class QMenu;

namespace usdcc::usd {
class StageManager;
}

namespace usdcc::ui {

class DeferredRefresh;

// Base class for dock panels that show a stage (ViewportViewPanel, OutlinerViewPanel, AttributesViewPanel —
// see docs/PLAN.md section 4). Every ViewPanel has an associated
// usdcc::usd::Stage and a "Stage:" dropdown to switch which one it shows,
// both owned here rather than duplicated per-subclass — see docs/PLAN.md §6
// "ViewPanel: Stage association" for the full design and its acknowledged
// consequences (usdcc_ui no longer builds without USD_INSTALL; ViewPanel is
// no longer exposed to Python).
//
// The stage may be null: the app starts with no stage open, and a panel can
// be left without one when its stage is closed. A panel with no stage shows
// empty content and adopts the next stage that is opened; with no stage open at
// all its dropdown offers only Follow Current Stage.
//
// Left of the dropdown sits an options button (three horizontal lines) whose
// menu each panel type fills with its own view options — populateOptionsMenu(),
// which every subclass implements; ViewPanel itself is therefore abstract.
class USDCC_UI_API ViewPanel : public DockPanel {
    Q_OBJECT

public:
    // `stageManager` must be non-null; `stage` may be null (no stage yet). If
    // the panel's stage is later closed via StageManager::closeStage(), the
    // panel is left with no stage (see the .cpp) — File > Close Stage first
    // asks whether to close such panels or switch them to another stage.
    explicit ViewPanel(usdcc::usd::StageManager* stageManager, usdcc::usd::StageRefPtr stage, const QString& title,
                       QWidget* parent = nullptr);
    usdcc::usd::StageManager* stageManager() const { return m_stageManager; }
    const usdcc::usd::StageRefPtr& currentStage() const { return m_stage; }

    // Switches which stage this panel shows; null leaves it with none. No-op
    // if `stage` is already the current one. Calls onStageChanged() so
    // subclasses can refresh their displayed content.
    void setStage(usdcc::usd::StageRefPtr stage);

    // Creates a copy of this panel, showing the same stage. Subclasses
    // construct their own type (passing currentStage(), not
    // stageManager()->currentStage() — a sibling panel may be showing a
    // different stage than whatever is globally current), then copy whatever
    // values make the duplicate meaningfully match the original (e.g. the
    // camera position, selection).
    virtual ViewPanel* duplicate(QWidget* parent = nullptr) const = 0;
    // Tab > Duplicate: a copy in a tab beside it, with the same title and a name of its own.
    ViewPanel* duplicateBeside();

    // Following the current stage (docs/done/WORKSPACES.md §3.5.4): the panel shows
    // whatever stage is current, and switches when it changes. The Stage dropdown's
    // first entry, Follow Current Stage, starts it; picking a stage there stops it.
    // Turning it on switches to the current stage now. Appearance > Follow Current
    // Stage in the settings turns it on for every panel of a type
    // (ViewPanelRegistry::followSettingKey()): when the panel gets its type, and for
    // all of them whenever that setting changes (off stops them all).
    bool followsCurrentStage() const { return m_followsCurrentStage; }
    void setFollowsCurrentStage(bool follows);

    // The stage that was current before this panel, by being worked in, made its own the
    // current one; null for none (CurrentStageTracker, docs/done/CURRENT_STAGE.md §2). Follow
    // Current Stage, picked in the panel, makes it current again and shows it: the current
    // stage is the panel's own then, and following that would change nothing.
    usdcc::usd::StageRefPtr displacedStage() const;
    void setDisplacedStage(const usdcc::usd::StageRefPtr& stage);

    // True while Qt reports the keyboard focus moving into the Stage dropdown or its open
    // list (QApplication::focusChanged(), and ADS's focusedDockWidgetChanged() with it), and
    // not after. Opening the list moves the focus there, which says nothing yet about the
    // panel being worked in (CurrentStageTracker).
    bool stageDropdownTakingFocus() const { return m_stageDropdownTakingFocus; }

    // A workspace's "camera" for the panel (§3.5.1); only viewports have one.
    virtual void applyWorkspaceCamera(const QJsonObject& camera) { Q_UNUSED(camera); }
    // What the panel looks at, to match it to a workspace entry's camera ("persp",
    // "top/orthographic", ...); empty for a panel without a camera.
    virtual QString workspaceView() const { return {}; }
    // As a workspace entry's camera describes it (§3.5.1): {"view", "projection"}.
    virtual QJsonObject workspaceCamera() const { return {}; }
    // Fit to View: "selection" (else the whole stage) or "stage". False if the panel
    // can't, or has nothing to fit.
    virtual bool fitView(const QString& what) {
        Q_UNUSED(what);
        return false;
    }

Q_SIGNALS:
    // After the panel switched to another stage (or to none): setStage() or
    // the stage dropdown. CurrentStageTracker follows it for the focused panel.
    void stageChanged(const usdcc::usd::StageRefPtr& stage);
    // After the user picked an entry of the Stage dropdown, the one it already showed
    // included; the panel has switched by then. Not emitted for a change made in code.
    void stagePicked();

protected:
    // Extends the context menu shown when right-clicking this panel's tab —
    // ADS shows panels as tabs in the dock area's title bar rather than a
    // traditional per-window titlebar, and that tab is what "the titlebar"
    // means here. The base implementation adds "Maximize" / "Restore Layout"
    // (see PanelMaximizer; double-clicking the tab does the same) and a
    // "Duplicate" action.
    // Subclasses that want their own entries should override this, call
    // ViewPanel::populateContextMenu(menu) first to keep the base entries,
    // then add their own — see ViewportViewPanel::populateContextMenu() for
    // an example.
    void populateContextMenu(QMenu* menu) override;

public:
    // What the app adds to every panel's tab menu, after the panel's own entries:
    // main.cpp's Save Stage, which needs more than this library has. One at a time; an
    // empty one adds nothing.
    using TabMenuExtension = std::function<void(ViewPanel* panel, QMenu* menu)>;
    static void setTabMenuExtension(TabMenuExtension extension);

protected:
    // Fills the options button's menu, built afresh each time it opens so it
    // reflects the current state (e.g. the available renderers).
    void populateOptionsMenu(QMenu* menu) override = 0;
    // Its type set (ViewPanelRegistry::kTypeProperty): it follows the current stage
    // if that type's setting says so.
    bool event(QEvent* event) override;

    void extendTabMenu(QMenu* menu) override;

    // Called whenever the stage this panel shows changes, including to null
    // (via setStage(), or the user picking a different entry in
    // stageCombo()) — never at construction time (a virtual call from ViewPanel's own constructor
    // would dispatch to this no-op base version, not a subclass override,
    // since the derived part of the object doesn't exist yet). Subclasses
    // instead perform their initial setup directly from currentStage() at
    // the end of their own constructor (see e.g. ViewportViewPanel), then
    // rely on this override for every later change.
    virtual void onStageChanged(const usdcc::usd::StageRefPtr& /*stage*/) {}

    // Whether this panel, while it has no stage, switches to the next stage
    // opened. True by default; a panel type whose owner picks which panel gets
    // a new stage (viewports, see main.cpp) returns false.
    virtual bool adoptsOpenedStage() const { return true; }

    // Adds the options button and the stage dropdown, in that order, to a
    // subclass's toolbar layout, and sets the layout's margins (the same for
    // every panel); call it first so they lead the toolbar.
    // (addWidget() reparents both, so being parent-less until then is fine.)
    void addPanelControls(QBoxLayout* toolbarLayout);

    QComboBox* stageCombo() const { return m_stageCombo; }

    // Refreshing after a change (Stage::changed, the theme, ...): refreshContent() once
    // the changes pause (DeferredRefresh::kDelayMs), and not while the panel is hidden
    // behind another tab: then as soon as it's shown. What a hidden panel shows can wait.
    void scheduleRefresh();
    // refreshContent() now if the panel can be seen, else as soon as it's shown: for a
    // new stage, which shouldn't wait for the delay.
    void refreshNowOrWhenShown();
    // Forgets a scheduled refreshContent(). A refresh that runs some other way (the
    // Refresh action) calls it, so the same work isn't done twice.
    void cancelScheduledRefresh();
    // What the three above are about; the panel's own refresh. The base has none.
    virtual void refreshContent() {}

    // Repopulates stageCombo(): Follow Current Stage, then stageManager()->stages(),
    // and restores its selection to match (Follow Current Stage while following, else
    // currentStage(), none when that is null). Subclasses call this once, as
    // the last line of their own constructor, to apply their initial stage
    // (see onStageChanged()'s comment for why the base constructor can't do
    // this itself).
    void refreshStageCombo();

private Q_SLOTS:
    void onStageComboChanged(int index);

private:
    // The dropdown's selection, and its Follow Current Stage entry naming the stage it shows
    // or, picked, would show.
    void syncStageCombo();
    // The setting for this panel's type, if it has one: on starts following, off stops it.
    void applyFollowSetting(bool stopIfOff);

    usdcc::usd::StageManager* m_stageManager;
    usdcc::usd::StageRefPtr m_stage;
    std::weak_ptr<usdcc::usd::Stage> m_displacedStage;
    bool m_followsCurrentStage = false;
    bool m_stageDropdownTakingFocus = false;
    QComboBox* m_stageCombo;
    DeferredRefresh* deferredRefresh();
    DeferredRefresh* m_deferredRefresh = nullptr;  // made on first use

    // Kept alive for as long as this panel should keep receiving
    // StageManager's (Qt-free) notifications — see usdcc::core::Signal.
    usdcc::core::Signal<usdcc::usd::StageRefPtr>::Connection m_stageOpenedConnection;
    usdcc::core::Signal<usdcc::usd::StageRefPtr>::Connection m_stageClosedConnection;
    usdcc::core::Signal<usdcc::usd::StageRefPtr>::Connection m_currentStageConnection;
};

}  // namespace usdcc::ui
