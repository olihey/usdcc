// A render delegate's own settings (docs/VIEWPORT_DISPLAY.md §7): what Embree lists, the
// Settings > Renderers defaults, a viewport's overrides of them (kept when a default
// changes, followed otherwise), carried by a duplicate and a session, the Renderer
// Settings dialog, and the file the lists are kept in between runs. The viewports are
// never shown, so there's no engine: what reaches one is checked in the app. Runs in
// usdcc_ui_tests (offscreen).
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/core/settings.h"
#include "usdcc/tools/tool_set.h"
#include "usdcc/ui/scale_controller.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/renderer_settings.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <pxr/base/gf/vec3f.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/usd/sdf/assetPath.h>

#include <QApplication>
#include <QDialog>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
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
using usdcc::usd::ViewportViewPanel;

namespace {
const TfToken kEmbree("HdEmbreeRendererPlugin");
const TfToken kStorm("HdStormRendererPlugin");
const TfToken kAoSamples("ambientOcclusionSamples");
const std::string kAoSamplesKey = "Renderers/HdEmbreeRendererPlugin/ambientOcclusionSamples";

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

    // The dialog: the value shown, an edit overrides it, Default drops it.
    auto* dialog = panel->showRendererSettingsDialog();
    auto* spin = dialog->findChild<QSpinBox*>(QStringLiteral("rendererSetting_ambientOcclusionSamples"));
    auto* reset = dialog->findChild<QToolButton*>(QStringLiteral("rendererSetting_ambientOcclusionSamples_default"));
    CHECK(spin && reset, "a row for Ambient Occlusion Samples");
    if (!spin || !reset) return;
    CHECK(spin->value() == 32 && reset->isEnabled(), "shows the override, with its Reset button enabled");
    reset->click();
    CHECK(!overridden(*panel, kEmbree, kAoSamples) && spin->value() == 4 && !reset->isEnabled(),
          "Default drops it and shows the setting's 4 (%d)", spin->value());
    spin->setValue(16);
    CHECK(panel->rendererSettingValues(kEmbree).at(kAoSamples) == VtValue(16) && reset->isEnabled(), "an edit overrides it");
    CHECK(panel->showRendererSettingsDialog() == dialog, "one dialog at a time");
    dialog->close();
    settings.reset(kAoSamplesKey);
}
