#include "usdcc/usd/viewport_target_view_panel.h"

#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QMetaObject>
#include <QSignalBlocker>
#include <QTimer>

#include <algorithm>
#include <utility>

namespace usdcc::usd {

namespace {
// Every one there is, closed ones too, oldest first.
std::vector<ViewportTargetViewPanel*>& panelList() {
    static std::vector<ViewportTargetViewPanel*> panels;
    return panels;
}

QString rendererName(const ViewportViewPanel& viewport, const PXR_NS::TfToken& renderer) {
    const QString name = viewport.hydraWindow()->rendererDisplayName(renderer);  // empty for one that isn't installed
    return name.isEmpty() ? QString::fromStdString(renderer.GetString()) : name;
}
}  // namespace

ViewportTargetViewPanel::ViewportTargetViewPanel(StageManager* stageManager, StageRefPtr stage, const QString& title, Offers offers,
                                                 QWidget* parent)
    : usdcc::ui::ViewPanel(stageManager, std::move(stage), title, parent), m_offers(offers) {
    panelList().push_back(this);
}

ViewportTargetViewPanel::~ViewportTargetViewPanel() { std::erase(panelList(), this); }

void ViewportTargetViewPanel::addShowing(QHBoxLayout* toolbarLayout, const QString& objectName, const QString& toolTip) {
    m_showing = new QComboBox(this);
    m_showing->setObjectName(objectName);
    m_showing->setToolTip(toolTip);
    // As wide as the layout makes it, whatever the names are, as the Stage dropdown.
    m_showing->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    toolbarLayout->addWidget(m_showing, 1);
    connect(m_showing, &QComboBox::activated, this, [this](int index) {
        if (index >= 0 && index < static_cast<int>(m_choices.size())) setTarget(Target(m_choices[index].target));
    });
}

void ViewportTargetViewPanel::start() {
    // Follow Current Stage, picked while the panel stays on a viewport: that one goes.
    connect(this, &ViewPanel::stagePicked, this, [this]() {
        if (!followsCurrentStage() || m_choice.viewport == 0) return;
        m_choice = {};
        onViewportsChanged();
    });
    m_viewportsConnection = ViewportViewPanel::viewportsChanged().connect([this]() { onViewportsChanged(); });
    // Also each time a camera moves, when there is nothing to do.
    m_activeViewportConnection = ViewportViewPanel::activeViewportChanged().connect([this]() {
        if (target() != m_shown) refreshNowOrWhenShown();
    });
    watchViewports();
    if (!currentStage() || currentStage() == stageManager()->currentStage()) setFollowsCurrentStage(true);
    refreshStageCombo();
    refreshNowOrWhenShown();
}

void ViewportTargetViewPanel::takeTargetOf(const ViewportTargetViewPanel& other) {
    setFollowsCurrentStage(other.followsCurrentStage());
    m_choice = other.m_choice;
    m_followed = other.m_followed;
    onViewportsChanged();
}

QJsonObject ViewportTargetViewPanel::saveSessionState() const {
    const ViewportViewPanel* viewport = chosenViewport();
    if (!viewport || viewport->objectName().isEmpty()) return {};
    QJsonObject state{{QStringLiteral("viewport"), viewport->objectName()}};
    if (!m_choice.layer.empty()) state.insert(QStringLiteral("layer"), QString::fromStdString(m_choice.layer));
    return state;
}

void ViewportTargetViewPanel::restoreSessionState(const QJsonObject& state) {
    const QString name = state.value(QStringLiteral("viewport")).toString();
    if (name.isEmpty()) return;
    const std::string layer = state.value(QStringLiteral("layer")).toString().toStdString();
    const auto restore = [this, name, layer]() {
        for (const ViewportViewPanel* viewport : ViewportViewPanel::openViewports()) {
            if (viewport->objectName() != name) continue;
            const bool there = layer.empty() || viewport->hydraWindow()->layer(layer);
            setTarget({viewport->id(), there ? layer : std::string()});
            return there;
        }
        return false;
    };
    // The viewport may get its layers after this panel gets its state.
    if (!restore()) QTimer::singleShot(0, this, restore);
}

ViewportViewPanel* ViewportTargetViewPanel::chosenViewport() const {
    ViewportViewPanel* viewport = m_choice.viewport ? ViewportViewPanel::withId(m_choice.viewport) : nullptr;
    return viewport && !viewport->isClosed() ? viewport : nullptr;
}

bool ViewportTargetViewPanel::isPinned() const { return chosenViewport() != nullptr; }

ViewportTargetViewPanel::Target ViewportTargetViewPanel::target() const {
    if (chosenViewport()) return m_choice;
    const ViewportViewPanel* last = ViewportViewPanel::lastUsedOn(currentStage());
    return {last ? last->id() : 0, {}};
}

void ViewportTargetViewPanel::setTarget(const Target& target) {
    if (target.viewport) {
        const ViewportViewPanel* viewport = ViewportViewPanel::withId(target.viewport);
        if (!viewport || (!target.layer.empty() && !viewport->hydraWindow()->layer(target.layer))) return;
        if (m_choice.viewport == 0) m_followed = followsCurrentStage();
        m_choice = target;
        setFollowsCurrentStage(false);
        setStage(viewport->currentStage());
    } else {
        unpin();
    }
    onViewportsChanged();
}

void ViewportTargetViewPanel::unpin() {
    if (m_choice.viewport == 0) return;
    m_choice = {};
    if (m_followed) setFollowsCurrentStage(true);
}

void ViewportTargetViewPanel::onStageChanged(const StageRefPtr& stage) {
    // Another stage than the picked viewport's: that one goes.
    if (m_choice.viewport) {
        const ViewportViewPanel* viewport = ViewportViewPanel::withId(m_choice.viewport);
        if (!viewport || viewport->currentStage() != stage) m_choice = {};
    }
    refreshNowOrWhenShown();
}

void ViewportTargetViewPanel::watchViewports() {
    for (ViewportViewPanel* viewport : ViewportViewPanel::openViewports()) {
        if (!m_watched.insert(viewport->id()).second) continue;
        connect(viewport->hydraWindow(), &HydraViewportWindow::layersChanged, this, &ViewportTargetViewPanel::onViewportsChanged);
        connect(viewport, &ads::CDockWidget::viewToggled, this, [this]() { onViewportsChanged(); });
        watchViewport(viewport);
    }
}

void ViewportTargetViewPanel::onViewportsChanged() {
    watchViewports();
    if (m_choice.viewport) {
        const ViewportViewPanel* viewport = ViewportViewPanel::withId(m_choice.viewport);
        if (!viewport) {
            unpin();
        } else {
            // For good: a layer added later may get the id of one that was removed.
            if (!m_choice.layer.empty() && !viewport->hydraWindow()->layer(m_choice.layer)) m_choice.layer.clear();
            // It goes along to the stage the picked viewport is switched to.
            if (!viewport->isClosed()) setStage(viewport->currentStage());
        }
    }
    refreshNowOrWhenShown();
}

void ViewportTargetViewPanel::refreshChoices() {
    std::vector<ViewportViewPanel*> viewports;
    for (ViewportViewPanel* viewport : ViewportViewPanel::openViewports()) {
        if (!viewport->isClosed() && viewport->currentStage() == currentStage()) viewports.push_back(viewport);
    }
    std::vector<Choice> choices;
    const ViewportViewPanel* last = ViewportViewPanel::lastUsedOn(currentStage());
    const PXR_NS::TfToken lastRenderer = last ? last->hydraWindow()->currentRendererPlugin() : PXR_NS::TfToken();
    choices.push_back({{}, lastRenderer.IsEmpty() ? tr("Last Used Viewport") : tr("Last Used Viewport (%1)").arg(rendererName(*last, lastRenderer))});
    for (const ViewportViewPanel* viewport : viewports) {
        // Viewports all have the same title until they are given others: numbered, then.
        QString title = viewport->windowTitle();
        int same = 0;
        int number = 0;
        for (const ViewportViewPanel* other : viewports) {
            if (other->windowTitle() != viewport->windowTitle()) continue;
            ++same;
            if (other == viewport) number = same;
        }
        if (same > 1) title = tr("%1 %2").arg(title).arg(number);
        const HydraViewportWindow* window = viewport->hydraWindow();
        const PXR_NS::TfToken renderer = window->currentRendererPlugin();
        choices.push_back({{viewport->id(), {}}, renderer.IsEmpty() ? title : tr("%1: %2").arg(title, rendererName(*viewport, renderer))});
        if (m_offers == Offers::Viewports) continue;
        // Top to bottom, as the Layers menu has them.
        const std::vector<ViewportLayer>& layers = window->layers();
        for (auto layer = layers.rbegin(); layer != layers.rend(); ++layer) {
            choices.push_back({{viewport->id(), layer->id}, tr("%1: %2 (layer)").arg(title, window->layerTitle(*layer))});
        }
    }
    const QSignalBlocker block(m_showing);
    if (choices != m_choices || m_showing->count() == 0) {
        m_choices = std::move(choices);
        m_showing->clear();
        for (const Choice& choice : m_choices) m_showing->addItem(choice.text);
    }
    const Target picked = isPinned() ? m_choice : Target{};
    const auto found = std::find_if(m_choices.begin(), m_choices.end(), [&](const Choice& choice) { return choice.target == picked; });
    m_showing->setCurrentIndex(found == m_choices.end() ? 0 : static_cast<int>(found - m_choices.begin()));
}

void ViewportTargetViewPanel::refresh() {
    refreshChoices();
    m_shown = target();
    showTarget(m_shown);
}

ViewportTargetViewPanel* ViewportTargetViewPanel::bringForward(const QMetaObject& type, const Target& wanted, const OpenHook& open) {
    ViewportTargetViewPanel* panel = nullptr;
    for (ViewportTargetViewPanel* each : panelList()) {
        if (each->isClosed() || !each->metaObject()->inherits(&type)) continue;
        if (each->target() == wanted) {
            panel = each;
            break;
        }
        if (!panel && !each->isPinned()) panel = each;
    }
    if (!panel && open) {
        const ViewportViewPanel* viewport = ViewportViewPanel::withId(wanted.viewport);
        panel = open(viewport ? viewport->currentStage() : nullptr);
    }
    if (!panel) return nullptr;
    if (panel->target() != wanted) panel->setTarget(wanted);
    panel->setAsCurrentTab();
    panel->raise();
    return panel;
}

}  // namespace usdcc::usd
