// A render delegate's own settings (docs/done/VIEWPORT_DISPLAY.md §7): what Embree lists, the
// Settings > Renderers defaults, a viewport's overrides of them (kept when a default
// changes, followed otherwise), carried by a duplicate and a session, the Viewport
// Renderer panel's rows, and the file the lists are kept in between runs. With hints
// (docs/done/RENDERER_HINTS.md): the list group by group, the panel's and the form's sections,
// and what the user folds. The viewports are never shown, so there's no engine: what
// reaches one is checked in the app. Runs in usdcc_ui_tests (offscreen).
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/core/settings.h"
#include "usdcc/tools/tool_set.h"
#include "usdcc/ui/category_section.h"
#include "usdcc/ui/scale_controller.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/render/hydra_final_renderer.h"
#include "usdcc/usd/render/render_settings_form.h"
#include "usdcc/usd/renderer_hints.h"
#include "usdcc/usd/renderer_settings.h"
#include "usdcc/usd/shading_preview_widget.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/viewport_renderer_view_panel.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <pxr/base/gf/vec3f.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/usd/sdf/assetPath.h>

#include <QAction>
#include <QApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QComboBox>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QToolButton>

#include <algorithm>
#include <memory>
#include <string>

PXR_NAMESPACE_USING_DIRECTIVE

using usdcc::core::Settings;
using usdcc::core::SettingType;
using usdcc::usd::RendererSettingInfo;
using usdcc::usd::ViewportRendererViewPanel;
using usdcc::usd::ViewportViewPanel;

namespace {
const TfToken kEmbree("HdEmbreeRendererPlugin");
const TfToken kStorm("HdStormRendererPlugin");
const TfToken kAoSamples("ambientOcclusionSamples");
const std::string kAoSamplesKey = "Renderers/HdEmbreeRendererPlugin/ambientOcclusionSamples";

// A Viewport Renderer panel on `viewport`, shown: it follows what changes only while it can be
// seen.
std::unique_ptr<ViewportRendererViewPanel> rowsFor(usdcc::usd::StageManager& stages, const ViewportViewPanel& viewport) {
    auto panel = std::make_unique<ViewportRendererViewPanel>(&stages, nullptr);
    panel->setTarget({viewport.id(), {}});
    panel->show();
    return panel;
}

const RendererSettingInfo* find(const std::vector<RendererSettingInfo>& settings, const TfToken& key) {
    const auto found = std::find_if(settings.begin(), settings.end(), [&key](const RendererSettingInfo& s) { return s.key == key; });
    return found == settings.end() ? nullptr : &*found;
}

bool overridden(const ViewportViewPanel& panel, const TfToken& pluginId, const TfToken& key) {
    const auto found = panel.rendererOverrides().find(pluginId);
    return found != panel.rendererOverrides().end() && found->second.contains(key);
}
// The file of setRendererSettingsFile(), read and written as a test changes it.
QJsonObject readKept(const QString& file) {
    QFile input(file);
    if (!input.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(input.readAll()).object();
}

void writeKept(const QString& file, const QJsonObject& root) {
    QFile output(file);
    if (output.open(QIODevice::WriteOnly | QIODevice::Truncate)) output.write(QJsonDocument(root).toJson());
}

// `root` with `change` made to what it keeps of Embree.
template <typename Change>
QJsonObject withEmbree(QJsonObject root, Change change) {
    QJsonObject renderers = root.value("renderers").toObject();
    QJsonObject embree = renderers.value(kEmbree.GetText()).toObject();
    change(embree);
    renderers.insert(kEmbree.GetText(), embree);
    root.insert("renderers", renderers);
    return root;
}

// What it keeps of Embree with Ambient Occlusion Samples called `label`: a list no delegate
// gives, which shows where one came from.
QJsonObject withAoSamplesLabel(const QJsonObject& root, const QString& label) {
    return withEmbree(root, [&label](QJsonObject& embree) {
        QJsonArray settings = embree.value("settings").toArray();
        for (int i = 0; i < settings.size(); ++i) {
            QJsonObject setting = settings.at(i).toObject();
            if (setting.value("key").toString() != QLatin1String(kAoSamples.GetText())) continue;
            setting.insert("label", label);
            setting.insert("default", 99);
            settings.replace(i, setting);
        }
        embree.insert("settings", settings);
    });
}

std::string aoSamplesLabel() {
    const RendererSettingInfo* aoSamples = find(usdcc::usd::rendererSettings(kEmbree), kAoSamples);
    return aoSamples ? aoSamples->label : std::string();
}
}  // namespace

USDCC_TEST(renderer_settings_of_a_delegate) {
    const std::vector<RendererSettingInfo>& embree = usdcc::usd::rendererSettings(kEmbree);
    CHECK(!embree.empty(), "Embree lists settings");
    const RendererSettingInfo* aoSamples = find(embree, kAoSamples);
    CHECK(aoSamples && aoSamples->type == SettingType::Int && aoSamples->defaultValue.IsHolding<int>() && aoSamples->label == "Ambient Occlusion Samples",
          "its Ambient Occlusion Samples, an int with its label");
    const RendererSettingInfo* cubemap = find(usdcc::usd::rendererSettings(kStorm), TfToken("domeLightCubemapTargetMemory"));
    CHECK(cubemap && cubemap->type == SettingType::Int && cubemap->defaultValue.IsHolding<unsigned int>(),
          "Storm's unsigned cubemap memory, as an int");
    for (const TfToken& plugin : {kEmbree, kStorm}) {
        CHECK(!find(usdcc::usd::rendererSettings(plugin), HdRenderSettingsTokens->domeLightCameraVisibility),
              "%s: not the dome light's visibility, which Display sets", plugin.GetText());
    }
    CHECK(usdcc::usd::rendererSettings(TfToken("HdNoSuchRendererPlugin")).empty(), "nothing for an unknown plugin");
    CHECK(usdcc::usd::isUnusedRendererSetting(TfToken("HdMoonrayRendererPlugin"), TfToken("remoteHosts")) &&
              !usdcc::usd::isUnusedRendererSetting(TfToken("HdMoonrayRendererPlugin"), TfToken("maxFps")) &&
              !usdcc::usd::isUnusedRendererSetting(kEmbree, TfToken("remoteHosts")),
          "MoonRay's remote hosts aren't listed, and nothing else is left out");

    // A delegate's value and a setting's, both ways.
    using usdcc::usd::toRendererValue;
    const auto is = [](const std::optional<VtValue>& value, const VtValue& expected) { return value && *value == expected; };
    CHECK(is(toRendererValue(3, VtValue(1.5f)), VtValue(3.0f)), "an int for a float");
    CHECK(is(toRendererValue(4.0, VtValue(1)), VtValue(4)), "a whole double for an int");
    CHECK(!toRendererValue(4.5, VtValue(1)), "not a fraction for an int");
    CHECK(!toRendererValue(-1, VtValue(1u)), "not a negative for an unsigned");
    CHECK(is(toRendererValue(std::string("a"), VtValue(TfToken("b"))), VtValue(TfToken("a"))), "a string for a token");
    CHECK(usdcc::usd::toSettingValue(VtValue(SdfAssetPath("x.exr"))) == usdcc::core::SettingValue(std::string("x.exr")),
          "an asset path as its path");
    CHECK(!usdcc::usd::toSettingValue(VtValue(GfVec3f(1.0f))), "not a vector");
}

USDCC_TEST(renderer_settings_defaults) {
    TestSettings testSettings;
    Settings& settings = Settings::instance();
    usdcc::usd::rendererSettingDefaults(kEmbree);  // what a viewport of it asks: defines them
    const usdcc::core::SettingDefinition* definition = settings.definition(kAoSamplesKey);
    CHECK(definition && definition->category == "Renderers" && !definition->group.empty() && definition->type == SettingType::Int,
          "Embree's Ambient Occlusion Samples on the Renderers page, in its renderer's group");
    usdcc::usd::defineRendererSettings();  // what the Settings dialog has done first
    CHECK(settings.contains("Renderers/HdStormRendererPlugin/maxLights"), "and every renderer's");
    CHECK(usdcc::usd::isRendererSettingKey(kAoSamplesKey) && !usdcc::usd::isRendererSettingKey("Viewport/showGrid"),
          "its key is a renderer's");
    const RendererSettingInfo* aoSamples = find(usdcc::usd::rendererSettings(kEmbree), kAoSamples);
    if (!aoSamples) return;  // said by renderer_settings_of_a_delegate
    const VtValue builtIn = aoSamples->defaultValue;
    CHECK(usdcc::usd::rendererSettingDefaults(kEmbree).at(kAoSamples) == builtIn, "the delegate's own default");
    CHECK(settings.setValue(kAoSamplesKey, 7), "a value");
    CHECK(usdcc::usd::rendererSettingDefaults(kEmbree).at(kAoSamples) == VtValue(7), "the default follows it");
    settings.reset(kAoSamplesKey);
}

USDCC_TEST(renderer_settings_kept_between_runs) {
    QTemporaryDir dir;
    const QString file = dir.filePath(QStringLiteral("cache/renderer-settings.json"));
    const std::string path = file.toStdString();
    // The tests after this one keep nothing, as those before it.
    struct KeepNothing {
        ~KeepNothing() { usdcc::usd::setRendererSettingsFile({}); }
    } keepNothing;

    // A first run: the delegates are asked, and what they list is written.
    usdcc::usd::setRendererSettingsFile(path);
    const std::vector<RendererSettingInfo> embree = usdcc::usd::rendererSettings(kEmbree);
    const std::vector<TfToken> embreeAovs = usdcc::usd::rendererAovs(kEmbree);
    const std::vector<RendererSettingInfo> storm = usdcc::usd::rendererSettings(kStorm);
    usdcc::usd::rendererSettings(TfToken("HdNoSuchRendererPlugin"));
    const QJsonObject written = readKept(file);
    const QJsonObject renderers = written.value("renderers").toObject();
    CHECK(renderers.contains(kEmbree.GetText()) && renderers.contains(kStorm.GetText()), "written, with its folder made");
    CHECK(!renderers.contains("HdNoSuchRendererPlugin"), "not what an unknown plugin leaves");
    CHECK(!QFile::exists(file + QStringLiteral(".part")), "nothing left beside it");

    // A later run, which setRendererSettingsFile() starts: the same lists, types and all.
    const auto same = [](const std::vector<RendererSettingInfo>& a, const std::vector<RendererSettingInfo>& b) {
        return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const RendererSettingInfo& x, const RendererSettingInfo& y) {
                   return x.key == y.key && x.label == y.label && x.type == y.type && x.defaultValue == y.defaultValue &&
                          x.defaultValue.GetTypeName() == y.defaultValue.GetTypeName();
               });
    };
    usdcc::usd::setRendererSettingsFile(path);
    CHECK(!embree.empty() && same(usdcc::usd::rendererSettings(kEmbree), embree), "Embree's settings again");
    CHECK(!embreeAovs.empty() && usdcc::usd::rendererAovs(kEmbree) == embreeAovs, "and its AOVs");
    CHECK(same(usdcc::usd::rendererSettings(kStorm), storm), "Storm's, with its unsigned");

    // The file's list is the one used, without a delegate.
    writeKept(file, withAoSamplesLabel(written, QStringLiteral("From the file")));
    usdcc::usd::setRendererSettingsFile(path);
    const RendererSettingInfo* aoSamples = find(usdcc::usd::rendererSettings(kEmbree), kAoSamples);
    CHECK(aoSamples && aoSamples->label == "From the file" && aoSamples->defaultValue == VtValue(99), "the list comes from the file");

    // Every type a default has.
    writeKept(file, withEmbree(written, [](QJsonObject& kept) {
                  const auto setting = [](const char* type, const QJsonValue& value) {
                      return QJsonObject{{"key", type}, {"label", type}, {"type", type}, {"default", value}};
                  };
                  QJsonObject resolved = setting("asset", "a.exr");
                  resolved.insert("key", "resolved");
                  resolved.insert("resolved", "/textures/a.exr");
                  kept.insert("settings", QJsonArray{setting("bool", true), setting("int", -3), setting("uint", 4000000000.0),
                                                     setting("float", 0.1), setting("double", 2), setting("string", "s"),
                                                     setting("token", "t"), setting("asset", "a.exr"), resolved});
                  kept.insert("aovs", QJsonArray{"color", "depth"});
              }));
    usdcc::usd::setRendererSettingsFile(path);
    const std::vector<RendererSettingInfo>& typed = usdcc::usd::rendererSettings(kEmbree);
    const auto holds = [&typed](const char* key, const VtValue& value, SettingType type) {
        const RendererSettingInfo* setting = find(typed, TfToken(key));
        return setting && setting->defaultValue == value && setting->defaultValue.GetTypeName() == value.GetTypeName() &&
               setting->type == type;
    };
    CHECK(typed.size() == 9, "nine settings from the file");
    CHECK(holds("bool", VtValue(true), SettingType::Bool) && holds("int", VtValue(-3), SettingType::Int) &&
              holds("uint", VtValue(4000000000u), SettingType::Int),
          "a bool, an int and an unsigned");
    CHECK(holds("float", VtValue(0.1f), SettingType::Float) && holds("double", VtValue(2.0), SettingType::Float),
          "a float, and a double written as a whole number");
    CHECK(holds("string", VtValue(std::string("s")), SettingType::String) && holds("token", VtValue(TfToken("t")), SettingType::String) &&
              holds("asset", VtValue(SdfAssetPath("a.exr")), SettingType::String) &&
              holds("resolved", VtValue(SdfAssetPath("a.exr", "/textures/a.exr")), SettingType::String),
          "a string, a token and asset paths");
    CHECK(usdcc::usd::rendererAovs(kEmbree) == std::vector<TfToken>({TfToken("color"), TfToken("depth")}), "and the AOVs");

    // Read under something else (another library, usdcc or renderer): the delegate is asked.
    const QJsonObject changed = withAoSamplesLabel(written, QStringLiteral("From the file"));
    writeKept(file, withEmbree(changed, [](QJsonObject& kept) { kept.insert("stamp", "another usdcc"); }));
    usdcc::usd::setRendererSettingsFile(path);
    CHECK(aoSamplesLabel() == "Ambient Occlusion Samples", "a list read under something else isn't used");
    CHECK(readKept(file) == written, "and is replaced");

    // What isn't a whole list isn't used either.
    writeKept(file, withEmbree(changed, [](QJsonObject& kept) {
                  QJsonArray settings = kept.value("settings").toArray();
                  settings.append(QJsonObject{{"key", "v"}, {"label", "V"}, {"type", "vector"}, {"default", 1}});
                  kept.insert("settings", settings);
              }));
    usdcc::usd::setRendererSettingsFile(path);
    CHECK(aoSamplesLabel() == "Ambient Occlusion Samples", "not a list with a setting it can't read");
    {
        QFile broken(file);
        if (broken.open(QIODevice::WriteOnly | QIODevice::Truncate)) broken.write("{ not JSON");
    }
    usdcc::usd::setRendererSettingsFile(path);
    CHECK(aoSamplesLabel() == "Ambient Occlusion Samples", "not a file that isn't one");
    CHECK(readKept(file).value("renderers").toObject().contains(kEmbree.GetText()), "which is written again");

    // A delegate an earlier run couldn't make: the pass before the Settings dialog doesn't
    // ask it again, and what uses the renderer does.
    const auto keptOfEmbree = [&file]() { return readKept(file).value("renderers").toObject().value(kEmbree.GetText()).toObject(); };
    {
        TestSettings testSettings;
        writeKept(file, withEmbree(written, [](QJsonObject& kept) { kept = QJsonObject{{"stamp", kept.value("stamp")}, {"failed", true}}; }));
        usdcc::usd::setRendererSettingsFile(path);
        usdcc::usd::defineRendererSettings();
        CHECK(keptOfEmbree().value("failed").toBool(), "a delegate that failed before isn't asked for the dialog");
        CHECK(!usdcc::usd::rendererSettingDefaults(kEmbree).empty(), "it is by what uses it");
        CHECK(!keptOfEmbree().contains("failed") && !keptOfEmbree().value("settings").toArray().isEmpty(), "and its list kept then");
        CHECK(Settings::instance().contains(kAoSamplesKey), "with its settings defined");
    }

    // A pack that finds another Arnold or RenderMan: every list is read again. Last, as the
    // note stays for the rest of the process.
    writeKept(file, changed);
    usdcc::usd::setRendererSettingsFile(path);
    CHECK(aoSamplesLabel() == "From the file", "used as it is");
    usdcc::usd::noteRendererRuntime("Arnold 0.0.0.0 from a test");
    usdcc::usd::setRendererSettingsFile(path);
    CHECK(aoSamplesLabel() == "Ambient Occlusion Samples", "not once a pack found another renderer");
    const QString stamp = readKept(file).value("renderers").toObject().value(kEmbree.GetText()).toObject().value("stamp").toString();
    CHECK(stamp.contains(QStringLiteral("Arnold 0.0.0.0 from a test")), "which the list written then says");
}

USDCC_TEST(renderer_settings_overrides) {
    TestSettings testSettings;
    QTemporaryDir dir;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()), dir.filePath(QStringLiteral("ui.ini")));
    usdcc::usd::defineRendererSettings();
    Settings& settings = Settings::instance();
    settings.setValue(kAoSamplesKey, 9);

    usdcc::usd::StageManager stages;
    auto toolSet = std::make_shared<usdcc::tools::ToolSet>();
    auto panel = std::make_unique<ViewportViewPanel>(&stages, nullptr, toolSet, nullptr);
    panel->hydraWindow()->setRendererPlugin(kEmbree);  // what it starts with; no engine here
    CHECK(panel->rendererOverrides().empty(), "a new viewport overrides nothing");
    CHECK(panel->rendererSettingValues(kEmbree).at(kAoSamples) == VtValue(9), "and uses Settings > Renderers");

    int changes = 0;
    QObject::connect(panel.get(), &ViewportViewPanel::rendererSettingsChanged, [&changes]() { ++changes; });
    panel->setRendererOverride(kEmbree, kAoSamples, VtValue(32));
    CHECK(changes == 1, "rendererSettingsChanged() fired: %d", changes);
    settings.setValue(kAoSamplesKey, 4);
    CHECK(panel->rendererSettingValues(kEmbree).at(kAoSamples) == VtValue(32), "an override stays when the setting changes");

    // Duplicated, and through a session, with a renderer this installation hasn't.
    std::unique_ptr<usdcc::ui::ViewPanel> copy(panel->duplicate());
    CHECK(static_cast<ViewportViewPanel*>(copy.get())->rendererOverrides() == panel->rendererOverrides(), "a duplicate has them");
    QJsonObject state = panel->saveSessionState();
    const QJsonObject saved = state.value(QStringLiteral("rendererSettings")).toObject();
    CHECK(saved.value(QString::fromStdString(kEmbree.GetString())).toObject().value(QStringLiteral("ambientOcclusionSamples")).toInt() == 32,
          "a session has the override");
    QJsonObject renderers = saved;
    renderers.insert(QStringLiteral("HdElsewhereRendererPlugin"), QJsonObject{{QStringLiteral("quality"), 3}});
    state.insert(QStringLiteral("rendererSettings"), renderers);
    auto restored = std::make_unique<ViewportViewPanel>(&stages, nullptr, toolSet, nullptr);
    restored->restoreSessionState(state);
    CHECK(restored->rendererOverrides().at(kEmbree).at(kAoSamples) == VtValue(32), "restored as the delegate's int");
    CHECK(restored->saveSessionState().value(QStringLiteral("rendererSettings")).toObject().contains(QStringLiteral("HdElsewhereRendererPlugin")),
          "an unknown renderer's are kept");

    // The panel's rows: the value shown, an edit overrides it, Default drops it.
    const auto rows = rowsFor(stages, *panel);
    auto* spin = rows->findChild<QSpinBox*>(QStringLiteral("rendererSetting_ambientOcclusionSamples"));
    auto* reset = rows->findChild<QToolButton*>(QStringLiteral("rendererSetting_ambientOcclusionSamples_default"));
    CHECK(spin && reset, "a row for Ambient Occlusion Samples");
    if (!spin || !reset) return;
    CHECK(spin->value() == 32 && reset->isEnabled(), "shows the override, with its Reset button enabled");
    reset->click();
    CHECK(!overridden(*panel, kEmbree, kAoSamples) && spin->value() == 4 && !reset->isEnabled(),
          "Default drops it and shows the setting's 4 (%d)", spin->value());
    spin->setValue(16);
    CHECK(panel->rendererSettingValues(kEmbree).at(kAoSamples) == VtValue(16) && reset->isEnabled(), "an edit overrides it");
    settings.reset(kAoSamplesKey);
}

namespace {
// Hints for Embree: its samples in two groups, one of them inside the other and folded.
bool writeEmbreeHints(const QString& file) {
    QFile output(file);
    if (!output.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    output.write(R"({"renderer": "HdEmbreeRendererPlugin", "groups": [
        {"name": "Quality", "keys": ["convergedSamplesPerPixel"]},
        {"name": "Quality:Ambient Occlusion", "keys": ["*mbientOcclusion*"], "expanded": false}],
        "settings": {"ambientOcclusionSamples": {"help": "Rays per sample.", "min": 0, "max": 4096}}})");
    return true;
}

usdcc::ui::CategorySection* sectionOf(const QWidget* in, const char* group) {
    return in->findChild<usdcc::ui::CategorySection*>(QStringLiteral("settingSection_%1").arg(QLatin1String(group)));
}

// Ends the hints a test added, however it leaves.
struct HintsCleared {
    ~HintsCleared() { usdcc::usd::clearRendererHints(); }
};
}  // namespace

// A delegate with hints: its list group by group, and the Viewport Renderer panel with a
// section for each group, folded as the hints say until the user says otherwise.
USDCC_TEST(renderer_settings_groups) {
    TestSettings testSettings;
    QTemporaryDir dir;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()), dir.filePath(QStringLiteral("ui.ini")));
    CHECK(usdcc::usd::rendererSettingGroups(kEmbree).empty() && find(usdcc::usd::rendererSettings(kEmbree), kAoSamples)->group.empty(),
          "without hints: no groups");
    const std::string firstListed = usdcc::usd::rendererSettings(kEmbree).front().key.GetString();

    const HintsCleared cleared;
    const QString hintsFile = dir.filePath(QStringLiteral("embree-hints.json"));
    CHECK(writeEmbreeHints(hintsFile) && usdcc::usd::addRendererHintsFile(hintsFile.toStdString()), "a hints file for Embree is added");
    CHECK(!usdcc::usd::addRendererHintsFile(hintsFile.toStdString()), "a second one for the same renderer isn't");
    CHECK(!usdcc::usd::addRendererHintsFile(dir.filePath(QStringLiteral("none.json")).toStdString()), "nor a file that isn't there");
    CHECK(usdcc::usd::rendererHints(kEmbree) && !usdcc::usd::rendererHints(kStorm), "the hints are Embree's alone");

    const std::vector<RendererSettingInfo>& embree = usdcc::usd::rendererSettings(kEmbree);
    const RendererSettingInfo* aoSamples = find(embree, kAoSamples);
    CHECK(!embree.empty() && embree.front().key == "convergedSamplesPerPixel" && embree.front().group == "Quality",
          "the first group's setting comes first (%s)", embree.empty() ? "" : embree.front().key.GetText());
    CHECK(aoSamples && aoSamples->group == "Quality:Ambient Occlusion" && aoSamples->help == "Rays per sample." && aoSamples->hasRange &&
              aoSamples->maximum == 4096.0,
          "a setting has its group, help and range");
    CHECK(embree.back().group == usdcc::usd::kOtherRendererSettings, "what no group names is last, in Other (%s)",
          embree.back().group.c_str());
    const std::vector<usdcc::usd::RendererSettingGroup>& groups = usdcc::usd::rendererSettingGroups(kEmbree);
    CHECK(groups.size() == 3 && groups[0].name == "Quality" && groups[1].name == "Quality:Ambient Occlusion" && !groups[1].expanded &&
              groups[2].name == usdcc::usd::kOtherRendererSettings,
          "its groups, in order (%zu)", groups.size());
    CHECK(usdcc::usd::rendererSettingsGroupTitle("Embree", "") == "Embree" &&
              usdcc::usd::rendererSettingsGroupTitle("Embree", "Quality:Ambient Occlusion") == "Embree / Quality / Ambient Occlusion",
          "the heading a group has in Settings > Renderers");

    usdcc::usd::StageManager stages;
    auto toolSet = std::make_shared<usdcc::tools::ToolSet>();
    auto panel = std::make_unique<ViewportViewPanel>(&stages, nullptr, toolSet, nullptr);
    panel->hydraWindow()->setRendererPlugin(kEmbree);
    auto rows = rowsFor(stages, *panel);
    usdcc::ui::CategorySection* quality = sectionOf(rows.get(), "Quality");
    usdcc::ui::CategorySection* occlusion = sectionOf(rows.get(), "Quality:Ambient Occlusion");
    usdcc::ui::CategorySection* other = sectionOf(rows.get(), "Other");
    CHECK(quality && occlusion && other, "the panel has a section for each group");
    if (!quality || !occlusion || !other) return;
    auto* spin = rows->findChild<QSpinBox*>(QStringLiteral("rendererSetting_ambientOcclusionSamples"));
    CHECK(spin && occlusion->isAncestorOf(spin) && quality->isAncestorOf(occlusion) && !other->isAncestorOf(spin),
          "a setting's row is in its group's section, and a group inside another in that one's");
    CHECK(spin && spin->toolTip().contains(QStringLiteral("Rays per sample.")) && spin->toolTip().contains(QStringLiteral("ambientOcclusionSamples")),
          "its tooltip has the key and the help");
    CHECK(!quality->isCollapsed() && occlusion->isCollapsed() && !other->isCollapsed(), "folded as the hints say");
    // The header is the section's first tool button.
    const auto header = [](usdcc::ui::CategorySection* section) {
        return section->findChild<QToolButton*>(QStringLiteral("sectionHeader"), Qt::FindChildrenRecursively);
    };
    header(occlusion)->click();
    header(other)->click();
    CHECK(!occlusion->isCollapsed() && other->isCollapsed(), "a click on a header folds and unfolds");
    spin->setValue(16);
    CHECK(panel->rendererSettingValues(kEmbree).at(kAoSamples) == VtValue(16), "a row in a section edits as any other");
    rows = rowsFor(stages, *panel);
    occlusion = sectionOf(rows.get(), "Quality:Ambient Occlusion");
    other = sectionOf(rows.get(), "Other");
    CHECK(occlusion && other && !occlusion->isCollapsed() && other->isCollapsed(), "what the user folded is remembered");

    // The switch: the delegate's own list in the panel, in what is listed and in
    // Settings > Renderers, and the groups again.
    Settings& settings = Settings::instance();
    const auto headingOf = [&settings](const TfToken& key) {
        const usdcc::core::SettingDefinition* definition = settings.definition(usdcc::usd::rendererSettingKey(kEmbree, key));
        return definition ? definition->group : std::string("not defined");
    };
    // The first of Embree's settings on the Renderers page.
    const auto firstDefined = [&settings]() {
        for (const usdcc::core::SettingDefinition* definition : settings.definitions("Renderers")) {
            if (definition->key.starts_with("Renderers/" + kEmbree.GetString() + "/")) return definition->key;
        }
        return std::string();
    };
    CHECK(headingOf(kAoSamples) == "Embree / Quality / Ambient Occlusion" &&
              firstDefined() == usdcc::usd::rendererSettingKey(kEmbree, TfToken("convergedSamplesPerPixel")),
          "Settings > Renderers has the groups, in their order (%s, %s)", headingOf(kAoSamples).c_str(), firstDefined().c_str());
    // Its entry in the panel's options menu, made afresh as each opening does.
    struct Opener : ViewportRendererViewPanel {
        static void populate(ViewportRendererViewPanel* p, QMenu* m) { (p->*(&Opener::populateOptionsMenu))(m); }
    };
    const auto withSwitch = [&rows](const auto& use) {
        QMenu menu;
        Opener::populate(rows.get(), &menu);
        auto* action = menu.findChild<QAction*>(QStringLiteral("rendererSettingsGrouped"));
        return action && use(*action);
    };
    const auto isOn = [](const QAction& action) { return action.isEnabled() && action.isChecked(); };
    const auto isOff = [](const QAction& action) { return action.isEnabled() && !action.isChecked(); };
    CHECK(withSwitch(isOn), "the panel has the switch, on");
    withSwitch([](QAction& action) { return action.trigger(), true; });
    CHECK(!usdcc::usd::rendererSettingsGrouped() && !settings.get<bool>(usdcc::usd::kRendererSettingsGroupedKey, true),
          "a click on it turns Group settings off");
    const std::vector<RendererSettingInfo>& listed = usdcc::usd::rendererSettings(kEmbree);
    aoSamples = find(listed, kAoSamples);
    CHECK(listed.front().key == firstListed && aoSamples && aoSamples->group.empty() && aoSamples->help.empty() && !aoSamples->hasRange &&
              usdcc::usd::rendererSettingGroups(kEmbree).empty() && usdcc::usd::hasRendererSettingGroups(kEmbree),
          "off: the settings as the delegate lists them, and no groups, though it has some");
    spin = rows->findChild<QSpinBox*>(QStringLiteral("rendererSetting_ambientOcclusionSamples"));
    CHECK(!rows->findChild<usdcc::ui::CategorySection*>() && spin && spin->value() == 16 && withSwitch(isOff),
          "the panel has the plain rows, with their values, and the switch");
    CHECK(headingOf(kAoSamples) == "Embree" && firstDefined() == usdcc::usd::rendererSettingKey(kEmbree, TfToken(firstListed)),
          "Settings > Renderers has them under the renderer, in its order (%s, %s)", headingOf(kAoSamples).c_str(),
          firstDefined().c_str());
    CHECK(panel->rendererSettingValues(kEmbree).at(kAoSamples) == VtValue(16), "the values are what they were");
    // As Settings > Renderers' own check box does it.
    settings.setValue(usdcc::usd::kRendererSettingsGroupedKey, true);
    CHECK(sectionOf(rows.get(), "Quality:Ambient Occlusion") && withSwitch(isOn) &&
              headingOf(kAoSamples) == "Embree / Quality / Ambient Occlusion" &&
              firstDefined() == usdcc::usd::rendererSettingKey(kEmbree, TfToken("convergedSamplesPerPixel")),
          "on again, from Settings: the sections and the headings are back");
    CHECK(!usdcc::usd::hasRendererSettingGroups(kStorm), "a renderer without hints has nothing to switch");
    // Another renderer: its rows in place of these.
    panel->setRenderer(kStorm);
    CHECK(!rows->findChild<QSpinBox*>(QStringLiteral("rendererSetting_ambientOcclusionSamples")) &&
              !rows->findChild<usdcc::ui::CategorySection*>() && withSwitch([](const QAction& action) { return !action.isEnabled(); }),
          "Storm's rows, without groups to switch");

    usdcc::usd::clearRendererHints();
    CHECK(usdcc::usd::rendererSettingGroups(kEmbree).empty() && usdcc::usd::rendererSettings(kEmbree).front().key == firstListed,
          "without the hints the list is the delegate's again");
    CHECK(headingOf(kAoSamples) == "Embree" && !usdcc::usd::hasRendererSettingGroups(kEmbree),
          "and Settings > Renderers has it under the renderer (%s)", headingOf(kAoSamples).c_str());
}

// The settings form (docs/done/RENDER_VIEW_PANEL.md §9): a heading for each group, or with
// setSections() a collapsible section, a group inside another in that one's section.
USDCC_TEST(render_settings_form_groups) {
    TestSettings testSettings;
    QTemporaryDir dir;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()), dir.filePath(QStringLiteral("ui.ini")));
    using Field = usdcc::render::RenderSettingField;
    const auto field = [](const char* attribute, const char* group) {
        Field made;
        made.attribute = attribute;
        made.rendererKey = TfToken(attribute);
        made.label = attribute;
        made.group = group;
        made.type = Field::Type::Int;
        made.defaultValue = VtValue(1);
        return made;
    };
    const std::vector<Field> fields = {field("t:plain", ""), field("t:samples", "Sampling"), field("t:bounces", "Light Paths:Max Bounces"),
                                       field("t:clamp", "Light Paths:Clamping")};
    const auto headings = [](const QWidget& form) {
        QStringList found;
        for (const QLabel* label : form.findChildren<QLabel*>()) {
            if (label->text().startsWith(QStringLiteral("<b>"))) found << label->text();
        }
        return found.join(QStringLiteral(", "));
    };

    usdcc::render::RenderSettingsForm plain;
    plain.setFields(fields);
    CHECK(headings(plain) == "<b>Sampling</b>, <b>Light Paths / Max Bounces</b>, <b>Light Paths / Clamping</b>",
          "a heading for each group: %s", qPrintable(headings(plain)));
    CHECK(!plain.findChild<usdcc::ui::CategorySection*>(), "and no sections");

    usdcc::render::RenderSettingsForm form;
    form.setSections(QStringLiteral("test"), {"Light Paths:Clamping"});
    form.setFields(fields);
    usdcc::ui::CategorySection* sampling = sectionOf(&form, "Sampling");
    usdcc::ui::CategorySection* paths = sectionOf(&form, "Light Paths");
    usdcc::ui::CategorySection* bounces = sectionOf(&form, "Light Paths:Max Bounces");
    usdcc::ui::CategorySection* clamping = sectionOf(&form, "Light Paths:Clamping");
    CHECK(sampling && paths && bounces && clamping && headings(form).isEmpty(), "with sections: one for each group, and no headings");
    if (!sampling || !paths || !bounces || !clamping) return;
    auto* plainRow = form.findChild<QWidget*>(QStringLiteral("renderSetting_t:plain"));
    auto* bouncesRow = form.findChild<QWidget*>(QStringLiteral("renderSetting_t:bounces"));
    CHECK(plainRow && !sampling->isAncestorOf(plainRow) && !paths->isAncestorOf(plainRow), "a field of no group is in no section");
    CHECK(bouncesRow && bounces->isAncestorOf(bouncesRow) && paths->isAncestorOf(bounces) && paths->isAncestorOf(clamping) &&
              !sampling->isAncestorOf(bouncesRow),
          "a field is in its group's section, inside the section of the group that one is in");
    CHECK(clamping->isCollapsed() && !bounces->isCollapsed() && !paths->isCollapsed(), "the groups named start folded");

    // Other fields: the sections of the last ones go.
    form.setFields({field("t:other", "Volumes")});
    CHECK(!sectionOf(&form, "Sampling") && !sectionOf(&form, "Light Paths:Max Bounces") && sectionOf(&form, "Volumes") &&
              !form.findChild<QWidget*>(QStringLiteral("renderSetting_t:bounces")),
          "new fields replace the sections");
    form.setMessage(QStringLiteral("No renderer."));
    CHECK(!form.findChild<usdcc::ui::CategorySection*>(), "a message takes their place");

    // The switch between groups and the plain list: shown when asked for, and a click only asks.
    auto* groupSwitch = form.findChild<QCheckBox*>(QStringLiteral("renderSettingsGrouped"));
    std::vector<bool> asked;
    form.setGroupedClicked([&asked](bool grouped) { asked.push_back(grouped); });
    CHECK(groupSwitch && groupSwitch->isHidden(), "no switch until one is asked for");
    if (!groupSwitch) return;
    form.setGroupSwitch(true, true);
    CHECK(!groupSwitch->isHidden() && groupSwitch->isChecked() && asked.empty(), "shown and on, which asks nothing");
    groupSwitch->click();
    CHECK(asked == std::vector<bool>{false}, "a click asks for the other state");
    form.setGroupSwitch(false, false);
    CHECK(groupSwitch->isHidden(), "and hidden again");
}

// Hints that name a schema: its attributes are settings of the delegate too, a token with
// allowed values a list to pick from, and none is handed to the delegate at its default.
USDCC_TEST(renderer_settings_schema_options) {
    TestSettings testSettings;
    QTemporaryDir dir;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()), dir.filePath(QStringLiteral("ui.ini")));
    const std::size_t listed = usdcc::usd::rendererSettings(kEmbree).size();
    const TfToken drawMode("model:drawMode");
    CHECK(!usdcc::usd::rendererOptionDefault(kEmbree, drawMode), "without hints: no options");

    const HintsCleared cleared;
    const QString hintsFile = dir.filePath(QStringLiteral("embree-options.json"));
    {
        QFile output(hintsFile);
        if (!output.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
        output.write(R"({"renderer": ["HdEmbreeRendererPlugin", "HdNoSuchRendererPlugin"],
            "schema": {"name": "GeomModelAPI", "except": ["model:card*"]},
            "groups": [{"name": "Quality", "keys": ["convergedSamplesPerPixel"]}, {"name": "Model", "keys": ["model:*"]}]})");
    }
    CHECK(usdcc::usd::addRendererHintsFile(hintsFile.toStdString()), "hints with a schema are added");
    CHECK(usdcc::usd::rendererHints(kEmbree) && usdcc::usd::rendererHints(TfToken("HdNoSuchRendererPlugin")) &&
              !usdcc::usd::addRendererHintsFile(hintsFile.toStdString()),
          "for each renderer the file names, once");

    const std::vector<RendererSettingInfo>& embree = usdcc::usd::rendererSettings(kEmbree);
    const RendererSettingInfo* mode = find(embree, drawMode);
    const RendererSettingInfo* apply = find(embree, TfToken("model:applyDrawMode"));
    CHECK(embree.size() == listed + 2 && mode && apply && !find(embree, TfToken("model:cardGeometry")),
          "the schema's options join the delegate's settings, without those left out (%zu, then %zu)", listed, embree.size());
    if (!mode || !apply) return;
    CHECK(mode->option && mode->type == SettingType::Choice && mode->group == "Model" && mode->choices.size() > 2 &&
              mode->defaultValue == VtValue(TfToken("inherited")) && apply->option && apply->type == SettingType::Bool,
          "as options, in the hints' group, a token with allowed values as a choice");
    CHECK(!find(embree, kAoSamples)->option, "what the delegate lists isn't an option");
    const std::optional<VtValue> known = usdcc::usd::rendererOptionDefault(kEmbree, drawMode);
    CHECK(known && *known == VtValue(TfToken("inherited")) && !usdcc::usd::rendererOptionDefault(kEmbree, kAoSamples) &&
              !usdcc::usd::rendererOptionDefault(kStorm, drawMode),
          "an option's default is known, and only an option's");
    const usdcc::usd::RendererSettingValues defaults = usdcc::usd::rendererSettingDefaults(kEmbree);
    CHECK(defaults.contains(drawMode) && defaults.at(drawMode) == VtValue(TfToken("inherited")), "a viewport starts from it");
    const usdcc::core::SettingDefinition* definition = Settings::instance().definition(usdcc::usd::rendererSettingKey(kEmbree, drawMode));
    CHECK(definition && definition->type == SettingType::Choice && definition->choices == mode->choices &&
              definition->group == "Embree / Model",
          "Settings > Renderers has it as a choice, under the group's heading");

    // The panel: a list to pick from, and a pick is the viewport's override, as a token.
    usdcc::usd::StageManager stages;
    auto toolSet = std::make_shared<usdcc::tools::ToolSet>();
    auto panel = std::make_unique<ViewportViewPanel>(&stages, nullptr, toolSet, nullptr);
    panel->hydraWindow()->setRendererPlugin(kEmbree);
    const auto rows = rowsFor(stages, *panel);
    auto* combo = rows->findChild<QComboBox*>(QStringLiteral("rendererSetting_model:drawMode"));
    CHECK(combo && combo->count() == static_cast<int>(mode->choices.size()) && combo->currentText() == QStringLiteral("inherited") &&
              sectionOf(rows.get(), "Model") && sectionOf(rows.get(), "Model")->isAncestorOf(combo),
          "the panel lists the choices in the option's section, at the default");
    if (!combo) return;
    combo->setCurrentText(QStringLiteral("cards"));
    CHECK(overridden(*panel, kEmbree, drawMode) && panel->rendererSettingValues(kEmbree).at(drawMode) == VtValue(TfToken("cards")),
          "a pick overrides it for the viewport");
    panel->setRendererOverride(kEmbree, drawMode, std::nullopt);
    CHECK(combo->currentText() == QStringLiteral("inherited"), "and a reset shows the default again");

    // Without the groups: the same settings, the options last and in no group.
    usdcc::usd::setRendererSettingsGrouped(false);
    const std::vector<RendererSettingInfo>& plain = usdcc::usd::rendererSettings(kEmbree);
    CHECK(plain.size() == listed + 2 && find(plain, drawMode) && find(plain, drawMode)->group.empty() && plain.back().option &&
              usdcc::usd::rendererOptionDefault(kEmbree, drawMode).has_value(),
          "the switch off: the options stay, in no group");
    usdcc::usd::setRendererSettingsGrouped(true);

    // A final render: the option is the stage's attribute of its own name.
    const usdcc::render::HydraFinalRenderer renderer(kEmbree);
    const std::vector<usdcc::render::RenderSettingField> fields = renderer.settingsSchema();
    const auto field = std::find_if(fields.begin(), fields.end(), [&](const auto& each) { return each.rendererKey == drawMode; });
    const auto samples = std::find_if(fields.begin(), fields.end(), [&](const auto& each) { return each.rendererKey == kAoSamples; });
    CHECK(field != fields.end() && field->attribute == "model:drawMode" && field->type == usdcc::render::RenderSettingField::Type::Choice &&
              field->choices == mode->choices && field->group == "Model",
          "a final render saves it as model:drawMode, a choice");
    CHECK(samples != fields.end() && samples->attribute == "embree:ambientOcclusionSamples", "and the delegate's own under its namespace");
}

// The Material Editor's preview draws with the renderer of the viewport showing its stage, with the
// settings that renderer has there (docs/done/MATERIAL_EDITOR.md §7.5).
USDCC_TEST(renderer_settings_in_the_material_preview) {
    TestSettings testSettings;
    QTemporaryDir dir;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()), dir.filePath(QStringLiteral("ui.ini")));
    usdcc::usd::defineRendererSettings();
    Settings& settings = Settings::instance();
    settings.setValue(kAoSamplesKey, 9);

    usdcc::usd::StageManager stages;
    const usdcc::usd::StageRefPtr stage = stages.createStage();
    auto panel = std::make_unique<ViewportViewPanel>(&stages, stage, std::make_shared<usdcc::tools::ToolSet>(), nullptr);
    panel->setRenderer(kEmbree);
    usdcc::usd::ShadingPreviewWidget preview;
    preview.setStage(stage);
    const auto given = [&preview](const TfToken& key) {
        const usdcc::usd::RendererSettingValues& values = preview.viewport()->rendererSettings();
        const auto found = values.find(key);
        return found == values.end() ? VtValue() : found->second;
    };
    CHECK(preview.viewport()->currentRendererPlugin() == kEmbree, "the viewport's renderer");
    CHECK(given(kAoSamples) == VtValue(9), "with Settings > Renderers' value");
    settings.setValue(kAoSamplesKey, 4);
    CHECK(given(kAoSamples) == VtValue(4), "which it follows");
    panel->setRendererOverride(kEmbree, kAoSamples, VtValue(32));
    CHECK(given(kAoSamples) == VtValue(32), "the viewport's override comes first");
    panel->setRendererOverride(kEmbree, kAoSamples, std::nullopt);
    CHECK(given(kAoSamples) == VtValue(4), "until it is dropped");

    // Without a viewport on the stage: Storm, with Settings' values.
    panel.reset();
    const TfToken culling("enableTinyPrimCulling");
    const std::string cullingKey = usdcc::usd::rendererSettingKey(kStorm, culling);
    CHECK(preview.viewport()->currentRendererPlugin() == kStorm && given(culling) == VtValue(false), "Storm's own");
    settings.setValue(cullingKey, true);
    CHECK(given(culling) == VtValue(true), "and it follows Settings by itself");
}
