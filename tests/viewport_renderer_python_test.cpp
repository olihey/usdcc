// What a script sees of the viewports' renderers and their own settings
// (docs/done/VIEWPORT_DISPLAY.md §7): usdcc.app.viewports(), active_viewport(), renderers(),
// renderer_settings_info(), and a Viewport's renderer, settings, overrides and commands.
// The viewports are never shown, so there's no engine: Embree is set as the renderer a
// viewport starts with.
#include "python_test_app.h"
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/scripting/app_module.h"
#include "usdcc/scripting/python_runtime.h"
#include "usdcc/tools/tool_set.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/render/hydra_final_renderer.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>

#include <QDir>

#include <memory>
#include <string>

using usdcc::scripting::AppContextScope;
using usdcc::test::pythonTestApp;
using usdcc::usd::ViewportViewPanel;

namespace {
const PXR_NS::TfToken kEmbree("HdEmbreeRendererPlugin");
const PXR_NS::TfToken kStorm("HdStormRendererPlugin");

bool run(const std::string& code) { return pythonTestApp().python.runString(code); }

std::string evaluated(const std::string& expression) {
    const auto value = pythonTestApp().python.evaluate(expression);
    return value ? *value : "?";
}

// Whether `statement` raises `error` (and nothing else).
bool raises(const std::string& statement, const std::string& error) {
    return run("try:\n    " + statement + "\nexcept " + error + ":\n    pass\nelse:\n    raise AssertionError('no " + error + "')\n");
}

std::unique_ptr<ViewportViewPanel> makeViewport() {
    return std::make_unique<ViewportViewPanel>(&pythonTestApp().stages, nullptr, std::make_shared<usdcc::tools::ToolSet>(),
                                               nullptr);
}
}  // namespace

USDCC_TEST(python_viewport_renderer_settings) {
    TestSettings testSettings;
    auto& app = pythonTestApp();
    const AppContextScope scope({&app.stages, &app.undo, &app.tools});
    // run() and evaluated() don't share a namespace: what both use goes in builtins.
    CHECK(run("import builtins, usdcc.app, usdcc.settings\nbuiltins.app = usdcc.app\nbuiltins.usdcc = usdcc\n"), "importing");
    CHECK(evaluated("app.viewports()") == "[]" && evaluated("app.active_viewport()") == "None", "no viewport yet");

    auto first = makeViewport();
    auto second = makeViewport();
    CHECK(evaluated("[v.id for v in app.viewports()]") ==
              "[" + std::to_string(first->id()) + ", " + std::to_string(second->id()) + "]",
          "both, oldest first: %s", evaluated("[v.id for v in app.viewports()]").c_str());
    CHECK(run("import builtins\nbuiltins.v = app.active_viewport()\n"), "the active one");
    CHECK(evaluated("v.id") == std::to_string(first->id()) && evaluated("v.title()") == "Viewport", "is the first");
    CHECK(evaluated("v == app.viewports()[0] and v != app.viewports()[1]") == "True", "viewports compare by id");

    // Renderers.
    CHECK(evaluated("'HdEmbreeRendererPlugin' in app.renderers() and 'HdStormRendererPlugin' in app.renderers()") == "True",
          "Hydra's renderers: %s", evaluated("app.renderers()").c_str());
    CHECK(evaluated("v.renderer()") == "", "none before it has drawn");
    CHECK(evaluated("v.grab(r'" + QDir::temp().filePath(QStringLiteral("usdcc_never_drawn.png")).toStdString() + "')") == "False" &&
              evaluated("v.is_converged()") == "False",
          "nothing to grab before it has drawn");
    CHECK(raises("v.renderer_settings()", "ValueError"), "so its settings need a renderer named");
    CHECK(raises("v.set_renderer('HdNoSuchRendererPlugin')", "ValueError"), "an unknown renderer");
    CHECK(evaluated("v.set_renderer('HdEmbreeRendererPlugin')") == "True" && evaluated("v.renderer()") == "HdEmbreeRendererPlugin",
          "set: the one it starts with");
    CHECK(first->hydraWindow()->currentRendererPlugin() == kEmbree, "in the viewport");

    // What Embree offers, and its app-wide defaults through usdcc.settings.
    CHECK(run("import builtins\nbuiltins.info = {s.key: s for s in app.renderer_settings_info('HdEmbreeRendererPlugin')}\n"),
          "Embree's settings");
    CHECK(evaluated("(info['ambientOcclusionSamples'].type, info['ambientOcclusionSamples'].label, info['ambientOcclusionSamples'].settings_key)") ==
              "('int', 'Ambient Occlusion Samples', 'Renderers/HdEmbreeRendererPlugin/ambientOcclusionSamples')",
          "Ambient Occlusion Samples: %s", evaluated("info['ambientOcclusionSamples']").c_str());
    CHECK(evaluated("usdcc.settings.get(info['ambientOcclusionSamples'].settings_key) == info['ambientOcclusionSamples'].default") == "True",
          "its default is in usdcc.settings");
    CHECK(run("usdcc.settings.set('Renderers/HdEmbreeRendererPlugin/ambientOcclusionSamples', 9)\n"), "a new default");
    CHECK(evaluated("v.renderer_setting('ambientOcclusionSamples')") == "9", "which the viewport uses");

    // Overrides.
    CHECK(run("v.set_renderer_setting('ambientOcclusionSamples', 3)\nv.set_renderer_setting('enableLighting', True)\n"),
          "two overrides");
    CHECK(first->rendererSettingValues(kEmbree).at(PXR_NS::TfToken("ambientOcclusionSamples")) == PXR_NS::VtValue(3),
          "reach the viewport");
    CHECK(evaluated("sorted(v.renderer_setting_overrides().items())") ==
              "[('ambientOcclusionSamples', 3), ('enableLighting', True)]",
          "listed: %s", evaluated("sorted(v.renderer_setting_overrides().items())").c_str());
    CHECK(run("v.set_renderer_setting('volumeRaymarchingStepSize', 1, renderer='HdStormRendererPlugin')\n") &&
              first->rendererOverrides().at(kStorm).at(PXR_NS::TfToken("volumeRaymarchingStepSize")) == PXR_NS::VtValue(1.0f),
          "an int for a float, as the delegate's float");
    CHECK(run("usdcc.settings.set('Renderers/HdEmbreeRendererPlugin/ambientOcclusionSamples', 12)\n") &&
              evaluated("v.renderer_setting('ambientOcclusionSamples')") == "3",
          "an override stays when the default changes");
    CHECK(raises("v.set_renderer_setting('ambientOcclusionSamples', 'many')", "TypeError"), "a str for an int");
    CHECK(raises("v.set_renderer_setting('ambientOcclusionSamples', 2.5)", "TypeError"), "a fraction for an int");
    CHECK(raises("v.set_renderer_setting('noSuchSetting', 1)", "KeyError"), "a setting Embree hasn't");
    CHECK(raises("v.renderer_setting('noSuchSetting')", "KeyError"), "nor can be read");

    // Another renderer's, while this one is in use.
    CHECK(run("v.set_renderer_setting('maxLights', 4, renderer='HdStormRendererPlugin')\n"), "one of Storm's");
    CHECK(first->rendererOverrides().at(kStorm).at(PXR_NS::TfToken("maxLights")) == PXR_NS::VtValue(4), "kept for Storm");
    CHECK(evaluated("v.renderer_settings(renderer='HdStormRendererPlugin')['maxLights']") == "4", "and read back");
    CHECK(evaluated("'maxLights' in v.renderer_settings()") == "False", "not in Embree's");

    CHECK(run("v.reset_renderer_setting('ambientOcclusionSamples')\n") && evaluated("v.renderer_setting('ambientOcclusionSamples')") == "12",
          "a reset follows the default again");
    CHECK(run("v.reset_renderer_setting()\n") && evaluated("v.renderer_setting_overrides()") == "{}" &&
              first->rendererOverrides().contains(kStorm),
          "all of Embree's, leaving Storm's");
    CHECK(evaluated("v.renderer_commands()") == "{}", "no commands before it has drawn");
    CHECK(evaluated("v.run_renderer_command('writeSvg', file='a.svg')") == "False" && raises("v.renderer_command_args('writeSvg')", "KeyError"),
          "so none to run, or with arguments");
    CHECK(evaluated("app.viewports()[1].renderer_setting_overrides(renderer='HdStormRendererPlugin')") == "{}",
          "the other viewport has none of them");

    // Closed.
    CHECK(run("import builtins\nbuiltins.usdcc_test_viewport = v\n"), "keeping the handle");
    first.reset();
    CHECK(evaluated("usdcc_test_viewport.is_open()") == "False", "it says it's closed");
    CHECK(raises("usdcc_test_viewport.renderer()", "ValueError"), "and its calls raise");
    CHECK(evaluated("app.active_viewport().id") == std::to_string(second->id()), "the other is the active one now");
    usdcc::core::Settings::instance().reset("Renderers/HdEmbreeRendererPlugin/ambientOcclusionSamples");
}

USDCC_TEST(python_viewport_layers) {
    TestSettings testSettings;
    auto& app = pythonTestApp();
    const AppContextScope scope({&app.stages, &app.undo, &app.tools});
    auto viewport = makeViewport();
    const usdcc::usd::HydraViewportWindow* window = viewport->hydraWindow();
    CHECK(run("import builtins, usdcc.app\nbuiltins.v = usdcc.app.active_viewport()\n") && evaluated("v.layers()") == "[]", "none at first");
    CHECK(evaluated("v.base_shown") == "True" && raises("v.base_shown = False", "ValueError"), "without layers the viewport shows its renderer");

    CHECK(run("import builtins\n"
              "builtins.lines = v.add_layer('HdStormRendererPlugin', name='Lines')\n"
              "builtins.look = v.add_layer('HdEmbreeRendererPlugin', blend='depthTested')\n"),
          "two");
    CHECK(evaluated("v.layers() == [lines, look]") == "True" && window->layers().size() == 2, "the one at the bottom first");
    CHECK(evaluated("(lines.name, lines.renderer, lines.shading, lines.enabled, lines.render_pass, lines.blend, lines.opacity, lines.render_scale)") ==
              "('Lines', 'HdStormRendererPlugin', 'hiddenLine', True, None, 'over', 1.0, None)",
          "as it starts: %s", evaluated("(lines.name, lines.renderer, lines.shading, lines.enabled, lines.render_pass, lines.blend, lines.opacity, lines.render_scale)").c_str());
    CHECK(evaluated("(look.name, look.shading, look.blend, look.index)") == "('', 'smooth', 'depthTested', 1)", "and the other");
    CHECK(raises("v.add_layer('HdNoSuchRendererPlugin')", "ValueError"), "an unknown renderer");
    CHECK(raises("v.add_layer('HdStormRendererPlugin', blend='sideways')", "ValueError") && window->layers().size() == 2, "or blend");

    CHECK(run("from pxr import Sdf\n"
              "lines.name = 'Edges'\nlines.enabled = False\nlines.shading = 'wireframe'\n"
              "lines.render_pass = Sdf.Path('/Render/Characters')\nlines.blend = 'depthTested'\nlines.opacity = 0.25\nlines.render_scale = 50\n"),
          "every property");
    const usdcc::usd::ViewportLayer& edited = window->layers()[0];
    CHECK(edited.name == "Edges" && !edited.enabled && edited.shading == usdcc::usd::ShadingMode::Wireframe &&
              edited.renderPass == PXR_NS::SdfPath("/Render/Characters") && edited.blend == usdcc::usd::LayerBlend::DepthTested &&
              edited.opacity == 0.25 && edited.renderScale == 50,
          "reaches the viewport");
    CHECK(evaluated("lines.render_pass") == "/Render/Characters" && run("lines.render_pass = None\n") && edited.renderPass.IsEmpty(),
          "a pass, and none");
    CHECK(raises("lines.render_scale = 60", "ValueError") && evaluated("lines.render_scale") == "50" &&
              run("lines.render_scale = None\n") && !edited.renderScale,
          "one of the viewport's scales, or its own");
    CHECK(evaluated("lines.wait_for_picture") == "False" && run("lines.wait_for_picture = True\n") && edited.waitForPicture &&
              evaluated("(lines.wait_for_picture, look.wait_for_picture)") == "(True, False)",
          "waited for");
    CHECK(raises("lines.opacity = 2", "ValueError") && raises("lines.shading = 'sparkly'", "ValueError") &&
              raises("lines.blend = 'sideways'", "ValueError") && raises("lines.render_pass = 'not a path'", "ValueError") &&
              raises("lines.renderer = 'HdNoSuchRendererPlugin'", "ValueError") && edited.opacity == 0.25,
          "what doesn't fit changes nothing");
    CHECK(run("look.index = 0\n") && evaluated("[l.id for l in v.layers()]") == "['2', '1']", "to the bottom");

    // Its settings.
    CHECK(run("look.set_renderer_setting('ambientOcclusionSamples', 3)\n") && evaluated("look.renderer_setting_overrides()") == "{'ambientOcclusionSamples': 3}" &&
              evaluated("look.renderer_setting('ambientOcclusionSamples')") == "3",
          "an override of the layer's");
    CHECK(evaluated("v.renderer_setting_overrides('HdEmbreeRendererPlugin')") == "{}", "not of the viewport's");
    CHECK(raises("look.set_renderer_setting('ambientOcclusionSamples', 'many')", "TypeError") &&
              raises("look.set_renderer_setting('noSuchSetting', 1)", "KeyError") && raises("look.renderer_setting('noSuchSetting')", "KeyError"),
          "refused as the viewport's are");
    CHECK(run("look.reset_renderer_setting('ambientOcclusionSamples')\n") && evaluated("look.renderer_setting_overrides()") == "{}", "reset");
    CHECK(run("look.set_renderer_setting('ambientOcclusionSamples', 3)\nlook.renderer = 'HdStormRendererPlugin'\n") &&
              evaluated("(look.renderer, look.renderer_setting_overrides())") == "('HdStormRendererPlugin', {})",
          "another renderer has none of them");

    CHECK(evaluated("v.base_shown") == "True" && run("v.base_shown = False\n") && !window->isBaseShown() && evaluated("v.base_shown") == "False",
          "the viewport's own renderer hidden");
    CHECK(run("v.remove_layer(lines)\n") && evaluated("lines.exists()") == "False" && evaluated("look.exists()") == "True", "removed");
    CHECK(raises("lines.name", "ValueError") && raises("lines.index", "ValueError") && raises("v.remove_layer('1')", "ValueError"), "and gone");
    viewport.reset();
    CHECK(evaluated("look.exists()") == "False" && raises("look.opacity", "ValueError"), "with the viewport too");
}

USDCC_TEST(python_viewport_renderer_settings_event) {
    TestSettings testSettings;
    auto& app = pythonTestApp();
    const AppContextScope scope({&app.stages, &app.undo, &app.tools});
    auto first = makeViewport();
    auto second = makeViewport();
    const std::string a = std::to_string(first->id());
    const std::string b = std::to_string(second->id());
    CHECK(run(R"(
import builtins, usdcc.app, usdcc.settings
builtins.usdcc = usdcc
builtins.usdcc_test_events = []
builtins.usdcc_test_events_connection = usdcc.app.connect(
    "viewport_renderer_settings_changed", lambda viewport: builtins.usdcc_test_events.append(viewport.id))
builtins.v, builtins.w = usdcc.app.viewports()
)"),
          "connecting");
    const auto events = []() { return evaluated("usdcc_test_events"); };

    CHECK(run("v.set_renderer('HdEmbreeRendererPlugin')\n") && events() == "[" + a + "]", "a renderer set tells: %s",
          events().c_str());
    CHECK(run("v.set_renderer_setting('ambientOcclusionSamples', 3)\n") && events() == "[" + a + ", " + a + "]", "an override tells");
    CHECK(run("v.set_renderer_setting('ambientOcclusionSamples', 3)\n") && events() == "[" + a + ", " + a + "]",
          "the same value again doesn't");
    CHECK(run("usdcc.settings.set('Renderers/HdEmbreeRendererPlugin/ambientOcclusionSamples', 9)\n") &&
              events() == "[" + a + ", " + a + "]",
          "nor does a default it overrides");
    CHECK(run("k = 'Renderers/HdEmbreeRendererPlugin/randomNumberSeed'\nusdcc.settings.set(k, usdcc.settings.get(k) + 1)\n") &&
              events() == "[" + a + ", " + a + ", " + a + "]",
          "a default it follows does, for that viewport only (the other has no renderer): %s", events().c_str());
    CHECK(run("w.set_renderer_setting('maxLights', 2, renderer='HdStormRendererPlugin')\n") &&
              events() == "[" + a + ", " + a + ", " + a + ", " + b + "]",
          "another renderer's override tells too");
    CHECK(run("v.reset_renderer_setting()\n") && evaluated("usdcc_test_events[-1]") == a && evaluated("len(usdcc_test_events)") == "5",
          "and a reset");

    CHECK(run("usdcc_test_events_connection.disconnect()\nv.set_renderer_setting('ambientOcclusionSamples', 5)\n") &&
              evaluated("len(usdcc_test_events)") == "5",
          "disconnecting ends the calls");
    usdcc::core::Settings& settings = usdcc::core::Settings::instance();
    settings.reset("Renderers/HdEmbreeRendererPlugin/ambientOcclusionSamples");
    settings.reset("Renderers/HdEmbreeRendererPlugin/randomNumberSeed");
}

USDCC_TEST(python_viewport_display_overrides) {
    TestSettings testSettings;
    auto& app = pythonTestApp();
    const AppContextScope scope({&app.stages, &app.undo, &app.tools});
    CHECK(run("import builtins, usdcc.app\nbuiltins.app = usdcc.app\n"), "importing");
    auto viewport = makeViewport();
    CHECK(run("v = app.viewports()[0]\nassert v.display_overrides() == {}, v.display_overrides()\n"
              "v.set_display_overrides({'domeLightTextures': False, 'complexity': 'high', 'sceneLights': 'no'})\n"
              "o = v.display_overrides()\nassert o == {'domeLightTextures': False, 'complexity': 'high'}, o\n"),
          "Viewport.set_display_overrides(), what doesn't fit ignored");
    CHECK(viewport->displayOverrides().domeLightTextures == std::optional<bool>(false) &&
              !viewport->displayOptions().domeLightTextures,
          "the viewport's own, and what it shows");
    CHECK(run("app.viewports()[0].set_display_overrides({})\nassert app.viewports()[0].display_overrides() == {}\n"),
          "back to Settings");
    CHECK(viewport->displayOptions().domeLightTextures, "dome light textures follow Settings again");
    CHECK(raises("app._app().set_viewport_display_overrides(app.viewports()[0].id, '[1]')", "ValueError"),
          "not a JSON object");
}

USDCC_TEST(python_viewport_primvar_coloring) {
    TestSettings testSettings;
    auto& app = pythonTestApp();
    const AppContextScope scope({&app.stages, &app.undo, &app.tools});
    CHECK(run("import builtins, usdcc.app\nbuiltins.app = usdcc.app\n"), "importing");
    auto viewport = makeViewport();
    CHECK(run("v = app.viewports()[0]\nassert v.primvar_coloring()['primvar'] == ''\n"
              "v.set_primvar_coloring('primvars:dirt', 'ramp', (0, 5), 1, True)\n"
              "c = v.primvar_coloring()\n"
              "assert (c['primvar'], c['colorizer'], c['range'], c['component'], c['lit']) == ('dirt', 'ramp', (0.0, 5.0), 1, True), c\n"
              "v.set_primvar_coloring(None)\nassert v.primvar_coloring()['primvar'] == ''\n"
              "assert ('uv', 'UV') in app.primvar_colorizers().items()\n"),
          "Viewport.set_primvar_coloring()");
    CHECK(viewport->primvarColoring().primvar.empty(), "the viewport's own");
    CHECK(raises("app.viewports()[0].set_primvar_coloring('dirt', 'nothing')", "ValueError") &&
              raises("app.viewports()[0].set_primvar_coloring('dirt', component=7)", "ValueError"),
          "an unknown colorizer, a component out of range");
}

// Its setup in the stage (docs/done/VIEWPORT_IN_STAGE.md §8).
USDCC_TEST(python_viewport_stage_setup) {
    TestSettings testSettings;
    auto& app = pythonTestApp();
    const AppContextScope scope({&app.stages, &app.undo, &app.tools});
    CHECK(run("import builtins, usdcc.app\nbuiltins.app = usdcc.app\n"), "importing");
    const usdcc::usd::StageRefPtr stage = app.stages.createStage();
    auto viewport = std::make_unique<ViewportViewPanel>(&app.stages, stage, std::make_shared<usdcc::tools::ToolSet>(),
                                                        std::shared_ptr<usdcc::usd::UndoManager>(&app.undo, [](auto*) {}));
    CHECK(run("import builtins\nbuiltins.v = app.active_viewport()\n"), "the viewport");
    CHECK(evaluated("v.stage_setups()") == "[]" && raises("v.load_from_stage()", "ValueError"), "none at first");
    CHECK(evaluated("v.save_to_stage()") == "/Render/Viewports/Main", "saved");
    CHECK(evaluated("v.save_to_stage('Lighting', open_with=True)") == "/Render/Viewports/Lighting", "another");
    CHECK(evaluated("v.stage_setups()") == "['/Render/Viewports/Main', '/Render/Viewports/Lighting']", "both: %s",
          evaluated("v.stage_setups()").c_str());
    CHECK(evaluated("v.stage().GetRootLayer().customLayerData['usdcc']['viewportPrimPath']") == "/Render/Viewports/Lighting",
          "the one the stage opens with");
    CHECK(evaluated("v.load_from_stage('Main')") == "[]" && evaluated("v.load_from_stage('/Render/Viewports/Lighting', free_text=True)") == "[]",
          "loaded by name and path, nothing left out");
    CHECK(raises("v.load_from_stage('Nope')", "ValueError"), "one there isn't");
    // Its renderer and the final render's.
    CHECK(raises("v.take_from_final_render()", "ValueError") && raises("v.use_for_final_render()", "RuntimeError"), "no final render, no renderer");
    const PXR_NS::TfToken storm("HdStormRendererPlugin");
    auto& renderers = usdcc::render::FinalRenderers::instance();
    const bool had = renderers.find(storm.GetString()) != nullptr;
    if (!had) renderers.add(std::make_shared<usdcc::render::HydraFinalRenderer>(storm));
    viewport->setRenderer(storm);
    CHECK(evaluated("v.use_for_final_render()") == "/Render/Settings" && evaluated("v.take_from_final_render()") == "[]", "there and back");
    if (!had) renderers.remove(storm.GetString());
    stage->usdStage()->GetRootLayer()->SetPermissionToEdit(false);
    CHECK(raises("v.save_to_stage()", "RuntimeError"), "a layer that can't be edited");
    stage->usdStage()->GetRootLayer()->SetPermissionToEdit(true);
    viewport.reset();
    app.stages.closeStage(stage);
}
