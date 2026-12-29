#include "usdcc/usd/viewport_renderer_view_panel.h"

#include "render/setting_sections.h"
#include "usdcc/core/settings.h"
#include "usdcc/ui/app_settings.h"
#include "usdcc/ui/category_section.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/renderer_settings.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <limits>
#include <map>
#include <optional>
#include <utility>
#include <variant>

namespace usdcc::usd {

namespace {
// Every one there is, closed ones too, oldest first.
std::vector<ViewportRendererViewPanel*>& panelList() {
    static std::vector<ViewportRendererViewPanel*> panels;
    return panels;
}

std::function<ViewportRendererViewPanel*(const StageRefPtr&)>& openHook() {
    static std::function<ViewportRendererViewPanel*(const StageRefPtr&)> hook;
    return hook;
}

// Whose settings the rows edit: a viewport's, or one of its layers'. A row may outlive them
// for a moment, so each call looks them up.
struct SettingsSource {
    QPointer<ViewportViewPanel> viewport;
    std::string layerId;  // empty: the viewport's own renderer

    const ViewportLayer* layer() const { return viewport ? viewport->hydraWindow()->layer(layerId) : nullptr; }
    PXR_NS::TfToken renderer() const {
        if (!viewport) return {};
        if (layerId.empty()) return viewport->hydraWindow()->currentRendererPlugin();
        return layer() ? layer()->renderer : PXR_NS::TfToken();
    }
    // Those of its renderer.
    RendererSettingValues overrides() const {
        if (!layerId.empty()) return layer() ? layer()->settings : RendererSettingValues{};
        if (!viewport) return {};
        const auto found = viewport->rendererOverrides().find(renderer());
        return found == viewport->rendererOverrides().end() ? RendererSettingValues{} : found->second;
    }
    // The defaults with the overrides.
    RendererSettingValues values() const { return rendererSettingValuesWith(renderer(), overrides()); }
    // Overrides one, or drops the override.
    void set(const PXR_NS::TfToken& key, const std::optional<PXR_NS::VtValue>& value) const {
        if (!viewport) return;
        if (layerId.empty()) {
            viewport->setRendererOverride(renderer(), key, value);
        } else {
            viewport->setLayerSetting(layerId, key, value);
        }
    }
};

SettingsSource sourceOf(const ViewportRendererViewPanel::Target& target) {
    return {target.viewport ? ViewportViewPanel::withId(target.viewport) : nullptr, target.layer};
}

QString rendererName(const ViewportViewPanel& viewport, const PXR_NS::TfToken& renderer) {
    const QString name = viewport.hydraWindow()->rendererDisplayName(renderer);  // empty for one that isn't installed
    return name.isEmpty() ? QString::fromStdString(renderer.GetString()) : name;
}
}  // namespace

ViewportRendererViewPanel::ViewportRendererViewPanel(StageManager* stageManager, StageRefPtr stage, const QString& title,
                                                     QWidget* parent)
    : usdcc::ui::ViewPanel(stageManager, std::move(stage), title, parent) {
    auto* container = new QWidget(this);
    auto* layout = new QVBoxLayout(container);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* toolbar = new QWidget(container);
    toolbar->setObjectName(QStringLiteral("panelToolbar"));  // styled by theme/app.qss
    toolbar->setAttribute(Qt::WA_StyledBackground);
    auto* toolbarLayout = new QHBoxLayout(toolbar);
    addPanelControls(toolbarLayout);
    m_showing = new QComboBox(toolbar);
    m_showing->setObjectName(QStringLiteral("viewportRendererShowing"));
    m_showing->setToolTip(tr("Whose settings are shown: the viewport used last, or one that is picked here,\nor one of its layers"));
    // As wide as the layout makes it, whatever the names are, as the Stage dropdown.
    m_showing->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    toolbarLayout->addWidget(m_showing, 1);
    layout->addWidget(toolbar);

    m_scroll = new QScrollArea(container);
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    layout->addWidget(m_scroll, 1);
    setContentWidget(container);

    connect(m_showing, &QComboBox::activated, this, [this](int index) {
        if (index >= 0 && index < static_cast<int>(m_choices.size())) setTarget(Target(m_choices[index].target));
    });
    // Follow Current Stage, picked while the panel stays on a viewport: that one goes.
    connect(this, &ViewPanel::stagePicked, this, [this]() {
        if (!followsCurrentStage() || m_choice.viewport == 0) return;
        m_choice = {};
        onViewportsChanged();
    });
    // Whoever switches: this panel, another one, a Render Settings panel or Settings.
    usdcc::ui::onSettingChanged(this, kRendererSettingsGroupedKey, [this]() {
        m_rebuild = true;
        refreshNowOrWhenShown();
    });
    m_viewportsConnection = ViewportViewPanel::viewportsChanged().connect([this]() { onViewportsChanged(); });
    // Also each time a camera moves, when there is nothing to do.
    m_activeViewportConnection = ViewportViewPanel::activeViewportChanged().connect([this]() {
        if (target() != m_built) refreshNowOrWhenShown();
    });

    panelList().push_back(this);
    watchViewports();
    if (!currentStage() || currentStage() == this->stageManager()->currentStage()) setFollowsCurrentStage(true);
    refreshStageCombo();
    refreshNowOrWhenShown();
}

ViewportRendererViewPanel::~ViewportRendererViewPanel() { std::erase(panelList(), this); }

usdcc::ui::ViewPanel* ViewportRendererViewPanel::duplicate(QWidget* parent) const {
    auto* copy = new ViewportRendererViewPanel(stageManager(), currentStage(), windowTitle(), parent);
    copy->setFollowsCurrentStage(followsCurrentStage());
    copy->m_choice = m_choice;
    copy->m_followed = m_followed;
    copy->onViewportsChanged();
    return copy;
}

QJsonObject ViewportRendererViewPanel::saveSessionState() const {
    const ViewportViewPanel* viewport = chosenViewport();
    if (!viewport || viewport->objectName().isEmpty()) return {};
    QJsonObject state{{QStringLiteral("viewport"), viewport->objectName()}};
    if (!m_choice.layer.empty()) state.insert(QStringLiteral("layer"), QString::fromStdString(m_choice.layer));
    return state;
}

void ViewportRendererViewPanel::restoreSessionState(const QJsonObject& state) {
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

ViewportViewPanel* ViewportRendererViewPanel::chosenViewport() const {
    ViewportViewPanel* viewport = m_choice.viewport ? ViewportViewPanel::withId(m_choice.viewport) : nullptr;
    return viewport && !viewport->isClosed() ? viewport : nullptr;
}

bool ViewportRendererViewPanel::isPinned() const { return chosenViewport() != nullptr; }

ViewportRendererViewPanel::Target ViewportRendererViewPanel::target() const {
    if (chosenViewport()) return m_choice;
    const ViewportViewPanel* last = ViewportViewPanel::lastUsedOn(currentStage());
    return {last ? last->id() : 0, {}};
}

void ViewportRendererViewPanel::setTarget(const Target& target) {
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

void ViewportRendererViewPanel::unpin() {
    if (m_choice.viewport == 0) return;
    m_choice = {};
    if (m_followed) setFollowsCurrentStage(true);
}

void ViewportRendererViewPanel::onStageChanged(const StageRefPtr& stage) {
    // Another stage than the picked viewport's: that one goes.
    if (m_choice.viewport) {
        const ViewportViewPanel* viewport = ViewportViewPanel::withId(m_choice.viewport);
        if (!viewport || viewport->currentStage() != stage) m_choice = {};
    }
    refreshNowOrWhenShown();
}

void ViewportRendererViewPanel::watchViewports() {
    for (ViewportViewPanel* viewport : ViewportViewPanel::openViewports()) {
        if (!m_watched.insert(viewport->id()).second) continue;
        connect(viewport->hydraWindow(), &HydraViewportWindow::layersChanged, this, &ViewportRendererViewPanel::onViewportsChanged);
        connect(viewport, &ads::CDockWidget::viewToggled, this, [this]() { onViewportsChanged(); });
        connect(viewport, &ViewportViewPanel::rendererSettingsChanged, this, [this, id = viewport->id()]() {
            if (target().viewport == id) refreshNowOrWhenShown();
        });
    }
}

void ViewportRendererViewPanel::onViewportsChanged() {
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

void ViewportRendererViewPanel::refreshChoices() {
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

void ViewportRendererViewPanel::refresh() {
    refreshChoices();
    const Target shown = target();
    if (m_rebuild || shown != m_built || sourceOf(shown).renderer() != m_builtRenderer) {
        build(shown);
        return;
    }
    for (const auto& update : m_updates) update();
}

void ViewportRendererViewPanel::build(const Target& shown) {
    const SettingsSource source = sourceOf(shown);
    const PXR_NS::TfToken pluginId = source.renderer();
    m_built = shown;
    m_builtRenderer = pluginId;
    m_rebuild = false;
    m_updates.clear();
    auto* page = new QWidget;
    auto* column = new QVBoxLayout(page);
    column->setSpacing(0);
    // The rows of no group, and what is said in place of rows.
    auto* plain = new QWidget(page);
    column->addWidget(plain);
    // A grid and the row its next setting goes to.
    struct Rows {
        QGridLayout* grid;
        int next = 0;
    };
    Rows plainRows{new QGridLayout(plain)};
    plainRows.grid->setContentsMargins(0, 0, 0, 0);
    plainRows.grid->setColumnStretch(1, 1);
    const auto say = [&plainRows, plain](const QString& text) {
        auto* label = new QLabel(text, plain);
        label->setObjectName(QStringLiteral("viewportRendererNote"));
        label->setWordWrap(true);
        plainRows.grid->addWidget(label, plainRows.next++, 0, 1, 3);
    };
    const std::vector<RendererSettingInfo> settings = pluginId.IsEmpty() ? std::vector<RendererSettingInfo>{}
                                                                         : rendererSettings(pluginId);
    if (!source.viewport) {
        say(currentStage() ? tr("No open viewport shows this stage.") : tr("No open viewport to show. Pick a stage above."));
    } else if (pluginId.IsEmpty()) {
        say(tr("The viewport has no renderer until it has drawn."));
    } else if (settings.empty()) {
        say(tr("%1 has no settings of its own.").arg(rendererName(*source.viewport, pluginId)));
    }
    usdcc::render::SettingSections sections(column, page, QString::fromStdString(pluginId.GetString()));
    std::set<std::string> folded;
    for (const RendererSettingGroup& group : pluginId.IsEmpty() ? std::vector<RendererSettingGroup>{}
                                                                : rendererSettingGroups(pluginId)) {
        if (!group.expanded) folded.insert(group.name);
    }
    sections.setFoldedByDefault(std::move(folded));
    std::map<std::string, Rows> groupRows;
    std::vector<QLabel*> labels;
    const auto rowsOf = [&](const std::string& group) -> Rows& {
        if (group.empty()) return plainRows;
        if (const auto found = groupRows.find(group); found != groupRows.end()) return found->second;
        usdcc::ui::CategorySection* section = sections.section(group);
        auto* holder = new QWidget(section);
        auto* grid = new QGridLayout(holder);
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setColumnStretch(1, 1);
        section->addRow(holder);
        return groupRows.emplace(group, Rows{grid}).first->second;
    };
    for (const RendererSettingInfo& setting : settings) {
        if (setting.hidden) continue;
        Rows& rows = rowsOf(setting.group);
        QGridLayout* grid = rows.grid;
        QWidget* content = grid->parentWidget();
        int& row = rows.next;
        const PXR_NS::TfToken key = setting.key;
        const PXR_NS::VtValue like = setting.defaultValue;
        const auto set = [source, key, like](const usdcc::core::SettingValue& value) {
            if (const std::optional<PXR_NS::VtValue> converted = toRendererValue(value, like)) source.set(key, converted);
        };
        const QString objectName = QStringLiteral("rendererSetting_%1").arg(QString::fromStdString(key.GetString()));
        QWidget* editor = nullptr;
        std::function<void(const usdcc::core::SettingValue&)> show;
        switch (setting.type) {
            case usdcc::core::SettingType::Bool: {
                auto* box = new QCheckBox(QString::fromStdString(setting.label), content);
                connect(box, &QCheckBox::toggled, box, [set](bool on) { set(on); });
                show = [box](const usdcc::core::SettingValue& v) {
                    const QSignalBlocker block(box);
                    if (const bool* on = std::get_if<bool>(&v)) box->setChecked(*on);
                };
                editor = box;
                break;
            }
            case usdcc::core::SettingType::Int: {
                auto* spin = new QSpinBox(content);
                spin->setRange(std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
                spin->setKeyboardTracking(false);  // a value per edit, not per key
                connect(spin, &QSpinBox::valueChanged, spin, [set](int v) { set(v); });
                show = [spin](const usdcc::core::SettingValue& v) {
                    const QSignalBlocker block(spin);
                    if (const int* number = std::get_if<int>(&v)) spin->setValue(*number);
                };
                editor = spin;
                break;
            }
            case usdcc::core::SettingType::Float: {
                auto* spin = new QDoubleSpinBox(content);
                spin->setRange(-1e9, 1e9);
                spin->setDecimals(4);
                spin->setKeyboardTracking(false);
                connect(spin, &QDoubleSpinBox::valueChanged, spin, [set](double v) { set(v); });
                show = [spin](const usdcc::core::SettingValue& v) {
                    const QSignalBlocker block(spin);
                    if (const double* number = std::get_if<double>(&v)) spin->setValue(*number);
                };
                editor = spin;
                break;
            }
            case usdcc::core::SettingType::Choice: {
                auto* combo = new QComboBox(content);
                for (const std::string& choice : setting.choices) combo->addItem(QString::fromStdString(choice));
                connect(combo, &QComboBox::currentTextChanged, combo,
                        [set](const QString& text) { set(text.toStdString()); });
                show = [combo](const usdcc::core::SettingValue& v) {
                    const QSignalBlocker block(combo);
                    if (const std::string* text = std::get_if<std::string>(&v)) {
                        combo->setCurrentIndex(combo->findText(QString::fromStdString(*text)));
                    }
                };
                editor = combo;
                break;
            }
            default: {
                auto* edit = new QLineEdit(content);
                connect(edit, &QLineEdit::editingFinished, edit, [set, edit]() { set(edit->text().toStdString()); });
                show = [edit](const usdcc::core::SettingValue& v) {
                    const QSignalBlocker block(edit);
                    if (const std::string* text = std::get_if<std::string>(&v)) edit->setText(QString::fromStdString(*text));
                };
                editor = edit;
                break;
            }
        }
        editor->setObjectName(objectName);
        editor->setToolTip(QString::fromStdString(setting.help.empty() ? key.GetString() : key.GetString() + "\n" + setting.help));
        if (setting.type != usdcc::core::SettingType::Bool) {
            labels.push_back(new QLabel(QString::fromStdString(setting.label), content));
            grid->addWidget(labels.back(), row, 0);
        }
        grid->addWidget(editor, row, setting.type == usdcc::core::SettingType::Bool ? 0 : 1, 1,
                        setting.type == usdcc::core::SettingType::Bool ? 2 : 1);
        QToolButton* reset = usdcc::render::makeSettingResetButton(content, objectName + QStringLiteral("_default"),
                                                                   tr("Reset to the Settings > Renderers value"));
        connect(reset, &QToolButton::clicked, reset, [source, key]() { source.set(key, std::nullopt); });
        grid->addWidget(reset, row++, 2);
        m_updates.push_back([source, key, show, reset]() {
            const RendererSettingValues values = source.values();
            if (auto found = values.find(key); found != values.end()) {
                if (const std::optional<usdcc::core::SettingValue> value = toSettingValue(found->second)) show(*value);
            }
            reset->setEnabled(source.overrides().contains(key));
        });
    }
    // One width for every label, so that the editors of one section start where the next
    // one's do.
    int labelWidth = 0;
    for (const QLabel* label : labels) labelWidth = std::max(labelWidth, label->sizeHint().width());
    for (QLabel* label : labels) label->setMinimumWidth(labelWidth);
    // Without a row of no group, its margins would be a gap above the first section.
    plain->setVisible(plainRows.next > 0);
    column->addStretch(1);
    m_scroll->setWidget(page);  // deletes the last one's rows
    for (const auto& update : m_updates) update();
    notifyOptionsChanged();
}

void ViewportRendererViewPanel::populateOptionsMenu(QMenu* menu) {
    // For a renderer with hints: its groups, or the list as the delegate gives it.
    QAction* grouped = menu->addAction(tr("Show in Groups"));
    grouped->setObjectName(QStringLiteral("rendererSettingsGrouped"));
    grouped->setToolTip(tr("Off: the settings as the renderer lists them. The same switch as Settings > Renderers > Group settings."));
    grouped->setCheckable(true);
    grouped->setChecked(rendererSettingsGrouped());
    const PXR_NS::TfToken renderer = sourceOf(target()).renderer();
    grouped->setEnabled(!renderer.IsEmpty() && hasRendererSettingGroups(renderer));
    connect(grouped, &QAction::triggered, this, [](bool on) { setRendererSettingsGrouped(on); });
}

void ViewportRendererViewPanel::setOpenHook(std::function<ViewportRendererViewPanel*(const StageRefPtr&)> open) {
    openHook() = std::move(open);
}

ViewportRendererViewPanel* ViewportRendererViewPanel::showFor(ViewportViewPanel* viewport, const std::string& layer) {
    if (!viewport || (!layer.empty() && !viewport->hydraWindow()->layer(layer))) return nullptr;
    const Target wanted{viewport->id(), layer};
    ViewportRendererViewPanel* panel = nullptr;
    for (ViewportRendererViewPanel* each : panelList()) {
        if (each->isClosed()) continue;
        if (each->target() == wanted) {
            panel = each;
            break;
        }
        if (!panel && !each->isPinned()) panel = each;
    }
    if (!panel && openHook()) panel = openHook()(viewport->currentStage());
    if (!panel) return nullptr;
    if (panel->target() != wanted) panel->setTarget(wanted);
    panel->setAsCurrentTab();
    panel->raise();
    return panel;
}

}  // namespace usdcc::usd
