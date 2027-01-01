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
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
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
    : ViewportTargetViewPanel(stageManager, std::move(stage), title, Offers::ViewportsAndLayers, parent) {
    auto* container = new QWidget(this);
    auto* layout = new QVBoxLayout(container);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* toolbar = new QWidget(container);
    toolbar->setObjectName(QStringLiteral("panelToolbar"));  // styled by theme/app.qss
    toolbar->setAttribute(Qt::WA_StyledBackground);
    auto* toolbarLayout = new QHBoxLayout(toolbar);
    addPanelControls(toolbarLayout);
    addShowing(toolbarLayout, QStringLiteral("viewportRendererShowing"),
               tr("Whose settings are shown: the viewport used last, or one that is picked here,\nor one of its layers"));
    layout->addWidget(toolbar);

    m_scroll = new QScrollArea(container);
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    layout->addWidget(m_scroll, 1);
    setContentWidget(container);

    // Whoever switches: this panel, another one, a Render Settings panel or Settings.
    usdcc::ui::onSettingChanged(this, kRendererSettingsGroupedKey, [this]() {
        m_rebuild = true;
        refreshNowOrWhenShown();
    });
    start();
}

usdcc::ui::ViewPanel* ViewportRendererViewPanel::duplicate(QWidget* parent) const {
    auto* copy = new ViewportRendererViewPanel(stageManager(), currentStage(), windowTitle(), parent);
    copy->takeTargetOf(*this);
    return copy;
}

void ViewportRendererViewPanel::watchViewport(ViewportViewPanel* viewport) {
    connect(viewport, &ViewportViewPanel::rendererSettingsChanged, this, [this, id = viewport->id()]() {
        if (target().viewport == id) refreshNowOrWhenShown();
    });
}

void ViewportRendererViewPanel::showTarget(const Target& shown) {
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
    return qobject_cast<ViewportRendererViewPanel*>(bringForward(staticMetaObject, {viewport->id(), layer}, openHook()));
}

}  // namespace usdcc::usd
