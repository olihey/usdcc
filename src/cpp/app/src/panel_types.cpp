// The view panel types the app has (the Stages menu's, a session's, a workspace's), and the
// hooks that bring one up from elsewhere.

#include "app_context.h"
#include "app_setup.h"

#include "usdcc/scripting/validation_rule_files.h"
#include "usdcc/usd/attributes_view_panel.h"
#include "usdcc/usd/curve_editor_view_panel.h"
#include "usdcc/usd/dependencies_view_panel.h"
#include "usdcc/usd/dope_sheet_view_panel.h"
#include "usdcc/usd/layer_editor_view_panel.h"
#include "usdcc/usd/material_editor_view_panel.h"
#include "usdcc/usd/outliner_view_panel.h"
#include "usdcc/usd/prim_context_menu.h"
#include "usdcc/usd/primvars_view_panel.h"
#include "usdcc/usd/property_sheet.h"
#include "usdcc/usd/render/render_settings_view_panel.h"
#include "usdcc/usd/schema_explorer_view_panel.h"
#include "usdcc/usd/usda_view_panel.h"
#include "usdcc/usd/stage_diff_view_panel.h"
#include "usdcc/usd/validation_view_panel.h"
#include "usdcc/usd/variant_editor_view_panel.h"
#include "usdcc/usd/viewport_layers_view_panel.h"
#include "usdcc/usd/viewport_renderer_view_panel.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <QObject>

#include <filesystem>
#include <functional>
#include <memory>
#include <set>
#include <utility>
#include <vector>

namespace usdcc::app {

namespace {
// Opens a `Panel`, one of those a viewport's menu asks for. Also without a stage: a viewport has
// a renderer and layers then too.
template <class Panel>
std::function<Panel*(const usd::StageRefPtr&)> viewportPanelOpener(ui::MainWindow& window, const ui::ViewPanelRegistry& panelTypes) {
    return [&window, &panelTypes](const usd::StageRefPtr& stage) -> Panel* {
        ui::ViewPanel* panel = panelTypes.create(QString::fromLatin1(Panel::kPanelType), stage, window.dockManager(), &window);
        if (panel) ui::ViewPanelRegistry::dock(panel, window.dockManager());
        return qobject_cast<Panel*>(panel);
    };
}
}  // namespace

void registerPanelTypes(AppContext& ctx) {
    usd::StageManager& stageManager = *ctx.stageManager;
    ui::MainWindow& window = *ctx.window;
    ui::ViewPanelRegistry& panelTypes = ctx.panelTypes;
    const std::shared_ptr<tools::ToolSet> toolSet = ctx.toolSet;
    const std::shared_ptr<usd::UndoManager> undoManager = ctx.undoManager;

    // Panels created on demand get a "<type> - <stage>" title and a unique
    // objectName (see ViewPanelRegistry::open()); the three startup panels
    // (openInitialStage()) keep their plain names, which saved layouts refer to.
    // Viewports drop the stage from their title and are just "Viewport".
    panelTypes.add(QStringLiteral("viewport"), QObject::tr("Viewport"),
                   [&stageManager, toolSet, undoManager](const usd::StageRefPtr& stage, const QString& /*title*/,
                                                         QWidget* parent) -> ui::ViewPanel* {
                       return new usd::ViewportViewPanel(&stageManager, stage, toolSet, undoManager, QObject::tr("Viewport"),
                                                         parent);
                   });
    panelTypes.add(QStringLiteral("outliner"), QObject::tr("Outliner"),
                   [&stageManager, undoManager](const usd::StageRefPtr& stage, const QString& title,
                                                QWidget* parent) -> ui::ViewPanel* {
                       return new usd::OutlinerViewPanel(&stageManager, stage, undoManager, title, parent);
                   });
    panelTypes.add(QStringLiteral("attributes"), QObject::tr("Attributes"),
                   [&stageManager, undoManager](const usd::StageRefPtr& stage, const QString& title,
                                                QWidget* parent) -> ui::ViewPanel* {
                       return new usd::AttributesViewPanel(&stageManager, stage, undoManager, title, parent);
                   });
    panelTypes.add(QStringLiteral("layers"), QObject::tr("Layers"),
                   [&stageManager, undoManager](const usd::StageRefPtr& stage, const QString& title,
                                                QWidget* parent) -> ui::ViewPanel* {
                       return new usd::LayerEditorViewPanel(&stageManager, stage, undoManager, title, parent);
                   });
    panelTypes.add(QStringLiteral("usda"), QObject::tr("USDA"),
                   [&stageManager, undoManager](const usd::StageRefPtr& stage, const QString& title,
                                                QWidget* parent) -> ui::ViewPanel* {
                       auto* panel = new usd::UsdaViewPanel(&stageManager, stage, title, parent);
                       panel->setUndoManager(undoManager);  // Edit's Apply is one undo step
                       return panel;
                   });
    panelTypes.add(QStringLiteral("materialEditor"), QObject::tr("Material Editor"),
                   [&stageManager, undoManager](const usd::StageRefPtr& stage, const QString& title,
                                                QWidget* parent) -> ui::ViewPanel* {
                       return new usd::MaterialEditorViewPanel(&stageManager, stage, undoManager, title, parent);
                   });
    panelTypes.add(QStringLiteral("renderSettings"), QObject::tr("Render Settings"),
                   [&stageManager, undoManager](const usd::StageRefPtr& stage, const QString& title,
                                                QWidget* parent) -> ui::ViewPanel* {
                       return new render::RenderSettingsViewPanel(&stageManager, stage, undoManager, title, parent);
                   });
    // The settings of a viewport's render delegate and of its layers'
    // (docs/done/VIEWPORT_DISPLAY.md §7).
    panelTypes.add(QString::fromLatin1(usd::ViewportRendererViewPanel::kPanelType), QObject::tr("Viewport Renderer"),
                   [&stageManager](const usd::StageRefPtr& stage, const QString& title, QWidget* parent) -> ui::ViewPanel* {
                       return new usd::ViewportRendererViewPanel(&stageManager, stage, title, parent);
                   });
    ctx.hooks.install(&usd::ViewportRendererViewPanel::setOpenHook,
                      viewportPanelOpener<usd::ViewportRendererViewPanel>(window, panelTypes));
    // The layers over a viewport's renderer (docs/in-progress/VIEWPORT_LAYERS.md §6).
    panelTypes.add(QString::fromLatin1(usd::ViewportLayersViewPanel::kPanelType), QObject::tr("Viewport Layers"),
                   [&stageManager](const usd::StageRefPtr& stage, const QString& title, QWidget* parent) -> ui::ViewPanel* {
                       return new usd::ViewportLayersViewPanel(&stageManager, stage, title, parent);
                   });
    ctx.hooks.install(&usd::ViewportLayersViewPanel::setOpenHook,
                      viewportPanelOpener<usd::ViewportLayersViewPanel>(window, panelTypes));
    panelTypes.add(QStringLiteral("dependencies"), QObject::tr("Dependencies"),
                   [&stageManager, undoManager](const usd::StageRefPtr& stage, const QString& title,
                                                QWidget* parent) -> ui::ViewPanel* {
                       return new usd::DependenciesViewPanel(&stageManager, stage, undoManager, title, parent);
                   });
    // The keys of animated prims, to move, scale, copy and delete (docs/done/ANIMATION.md phase 3).
    panelTypes.add(QStringLiteral("dopeSheet"), QObject::tr("Dope Sheet"),
                   [&stageManager, undoManager](const usd::StageRefPtr& stage, const QString& title,
                                                QWidget* parent) -> ui::ViewPanel* {
                       return new usd::DopeSheetViewPanel(&stageManager, stage, undoManager, title, parent);
                   });
    // Animated values as curves, with splines to shape them (docs/done/ANIMATION.md phase 4).
    panelTypes.add(QStringLiteral("curveEditor"), QObject::tr("Curve Editor"),
                   [&stageManager, undoManager](const usd::StageRefPtr& stage, const QString& title,
                                                QWidget* parent) -> ui::ViewPanel* {
                       return new usd::CurveEditorViewPanel(&stageManager, stage, undoManager, title, parent);
                   });
    // Validation profiles (docs/done/VALIDATION.md §6), before a panel shows them.
    {
        std::vector<std::filesystem::path> folders = scripting::ValidationRuleFiles::defaultFolders();
        const std::filesystem::path user = folders.front();
        folders.erase(folders.begin());
        for (const scripting::PluginInfo& plugin : ctx.plugins->plugins()) {
            folders.push_back(plugin.manifest.folder / "validation");
        }
        usd::validation::ProfileLibrary::instance().setFolders(user, std::move(folders));
    }
    // What OpenUSD's validators say about the stage (docs/done/VALIDATION.md).
    panelTypes.add(QStringLiteral("validation"), QObject::tr("Validation"),
                   [&stageManager, undoManager](const usd::StageRefPtr& stage, const QString& title,
                                                QWidget* parent) -> ui::ViewPanel* {
                       return new usd::ValidationViewPanel(&stageManager, stage, undoManager, title, parent);
                   });
    usd::PrimMenuEntries::instance().add({"usdcc.validate", QObject::tr("Validate"),
                                          [&ctx](const usd::PrimMenuContext& context) {
                                              if (auto* panel = showPanel<usd::ValidationViewPanel>(
                                                      ctx, QStringLiteral("validation"), context.stage)) {
                                                  panel->run(context.paths);
                                              }
                                          },
                                          nullptr});
    ctx.hooks.onClear([]() { usd::PrimMenuEntries::instance().remove("usdcc.validate"); });
    // What is different between two stages (docs/in-progress/STAGE_DIFF.md §6).
    panelTypes.add(QStringLiteral("stageDiff"), QObject::tr("Stage Diff"),
                   [&stageManager](const usd::StageRefPtr& stage, const QString& title, QWidget* parent) -> ui::ViewPanel* {
                       return new usd::StageDiffViewPanel(&stageManager, stage, title, parent);
                   });
    usd::StageDiffViewPanel::setShowHook(
        [&ctx](const usd::StageRefPtr& stage) { return showPanel<usd::StageDiffViewPanel>(ctx, QStringLiteral("stageDiff"), stage); });
    // The clicked prim and what's below it, with the panel's B (none yet: it asks for one).
    usd::PrimMenuEntries::instance().add({"usdcc.compare", QObject::tr("Compare in Stage Diff"),
                                          [](const usd::PrimMenuContext& context) {
                                              const PXR_NS::SdfPath root =
                                                  context.clicked.IsEmpty() && !context.paths.empty() ? context.paths.front() : context.clicked;
                                              usd::StageDiffViewPanel::show(context.stage, nullptr, root);
                                          },
                                          nullptr});
    ctx.hooks.onClear([]() {
        usd::PrimMenuEntries::instance().remove("usdcc.compare");
        usd::StageDiffViewPanel::setShowHook(nullptr);
    });
    // A prim's primvars, and views of the one picked (docs/done/PRIMVAR_VIEWER.md §8).
    panelTypes.add(QStringLiteral("primvars"), QObject::tr("Primvars"),
                   [&stageManager, undoManager](const usd::StageRefPtr& stage, const QString& title,
                                                QWidget* parent) -> ui::ViewPanel* {
                       return new usd::PrimvarsViewPanel(&stageManager, stage, undoManager, title, parent);
                   });
    {
        // Each view as a panel of its own, the built-in ones and those plugins add, now or later.
        // Not in the View Panels menu: the Primvars panel has every view as a tab, and its
        // Open in Own Panel opens one of these.
        auto viewPanelTypes = std::make_shared<std::set<QString>>();
        const auto syncViewPanels = [&panelTypes, &stageManager, viewPanelTypes, undoManager]() {
            std::set<QString> now;
            for (const usd::PrimvarViewType& type : usd::PrimvarViews::instance().types()) {
                const QString id = usd::PrimvarViews::panelTypeId(type.id);
                now.insert(id);
                const QString viewId = type.id;
                panelTypes.add(id, QObject::tr("Primvar %1").arg(type.label), [&stageManager, viewId, undoManager](const usd::StageRefPtr& stage, const QString& title, QWidget* parent) -> ui::ViewPanel* { return new usd::PrimvarViewPanel(&stageManager, stage, viewId, title, parent, undoManager); },
                               /*listedInMenu=*/false);
            }
            for (const QString& id : *viewPanelTypes) {
                if (!now.count(id)) panelTypes.remove(id);
            }
            *viewPanelTypes = std::move(now);
        };
        syncViewPanels();
        QObject::connect(&usd::PrimvarViews::instance(), &usd::PrimvarViews::changed, &window, syncViewPanels);
        usd::PrimvarsViewPanel::Hooks primvarHooks;
        primvarHooks.openView = [&window, &panelTypes](const QString& viewId, const usd::StageRefPtr& stage) {
            panelTypes.open(usd::PrimvarViews::panelTypeId(viewId), stage, window.dockManager(), &window);
        };
        // Every viewport on the stage, each keeping its own colorizer and lighting for the same primvar.
        primvarHooks.colorViewports = [&window](const usd::StageRefPtr& stage, const std::string& primvar) {
            for (auto* viewport : window.findChildren<usd::ViewportViewPanel*>()) {
                if (viewport->currentStage() != stage || viewport->isClosed()) continue;
                usd::PrimvarColoring coloring = viewport->primvarColoring();
                if (coloring.primvar != primvar) coloring = usd::PrimvarColoring{{}, {}, {}, -1, coloring.lit};
                coloring.primvar = primvar;
                viewport->setPrimvarColoring(coloring);
            }
        };
        // Every viewport on the stage, each adding it with its own options.
        primvarHooks.visualizeInViewports = [&window](const usd::StageRefPtr& stage, const std::string& primvar,
                                                      const std::string& visualizer, bool on) {
            for (auto* viewport : window.findChildren<usd::ViewportViewPanel*>()) {
                if (viewport->currentStage() != stage || viewport->isClosed()) continue;
                viewport->toggleVisualization(primvar, visualizer, on);
            }
        };
        ctx.hooks.install(&usd::PrimvarsViewPanel::setHooks, std::move(primvarHooks));
        ctx.hooks.install(&usd::PropertySheet::setShowPrimvars,
                          [&ctx](const usd::StageRefPtr& stage, const std::string& primvar) {
                              if (!stage) return;
                              auto* panel = findOrOpenPanel<usd::PrimvarsViewPanel>(ctx, QStringLiteral("primvars"), stage);
                              if (!primvar.empty()) stage->setPrimvarFocus(primvar);
                              if (panel) bringForward(panel);
                          });
    }
    // A prim's variant sets, and what their variants change (docs/done/VARIANT_EDITOR.md §4).
    panelTypes.add(QString::fromLatin1(usd::VariantEditorViewPanel::kPanelType), QObject::tr("Variant Editor"),
                   [&stageManager, undoManager](const usd::StageRefPtr& stage, const QString& title,
                                                QWidget* parent) -> ui::ViewPanel* {
                       return new usd::VariantEditorViewPanel(&stageManager, stage, undoManager, title, parent);
                   });
    ctx.hooks.install(&usd::VariantEditorViewPanel::setOpenHook,
                      [&window, &panelTypes](const usd::StageRefPtr& stage) -> usd::VariantEditorViewPanel* {
                          return qobject_cast<usd::VariantEditorViewPanel*>(
                              panelTypes.open(QString::fromLatin1(usd::VariantEditorViewPanel::kPanelType), stage,
                                              window.dockManager(), &window));
                      });
    // The schemas USD has registered (docs/done/SCHEMAS.md §4).
    panelTypes.add(QStringLiteral("schemas"), QObject::tr("Schemas"),
                   [&stageManager, undoManager](const usd::StageRefPtr& stage, const QString& title,
                                                QWidget* parent) -> ui::ViewPanel* {
                       return new usd::SchemaExplorerViewPanel(&stageManager, stage, undoManager, title, parent);
                   });
}

}  // namespace usdcc::app
