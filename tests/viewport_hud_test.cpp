// The viewport's heads-up display (docs/done/VIEWPORT_HUD.md): what goes where, what can be
// clicked, the settings and per-viewport switches, the menus its labels open, and the
// counts the panel feeds it. The viewports are never shown, so nothing here needs GL.
// Runs in usdcc_ui_tests (offscreen).
//
// With USDCC_HUD_SNAPSHOT set to a folder, viewport_hud_layout also paints a few HUDs
// there as PNGs, to look at.
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/core/settings.h"
#include "usdcc/tools/tool_set.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/stage.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/viewport_display.h"
#include "usdcc/usd/viewport_hud.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <pxr/base/gf/frustum.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/tokens.h>

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFontMetricsF>
#include <QImage>
#include <QJsonObject>
#include <QMenu>
#include <QPainter>

#include <memory>
#include <string>

using namespace usdcc::usd;
using usdcc::core::Settings;

namespace {
const HudText* findText(const HudLayout& layout, const QString& start) {
    for (const HudText& text : layout.texts) {
        if (text.text.startsWith(start)) return &text;
    }
    return nullptr;
}

QAction* menuAction(const QMenu& menu, const QString& name) {
    for (QAction* action : menu.findChildren<QAction*>()) {
        if (action->objectName() == name) return action;
    }
    return nullptr;
}

QAction* actionByText(const QMenu& menu, const QString& text) {
    for (QAction* action : menu.actions()) {
        if (action->text().trimmed() == text) return action;
    }
    return nullptr;
}

HudInput baseInput() {
    HudInput input;
    input.size = QSizeF(800, 500);
    input.hasStage = true;
    input.camera = QStringLiteral("Persp");
    input.renderer = QStringLiteral("GL");
    input.shading = QStringLiteral("Smooth Shaded");
    input.upAxis = QStringLiteral("Y");
    input.metersPerUnit = 0.01;
    // The default camera: looking down at the origin from the front right.
    const PXR_NS::GfVec3d eye = orbitCameraAxes(PXR_NS::GfVec3d(0.0), 10.0, kDefaultOrbitYaw, kDefaultOrbitPitch).eye;
    PXR_NS::GfMatrix4d view;
    view.SetLookAt(eye, PXR_NS::GfVec3d(0.0), PXR_NS::GfVec3d(0, 1, 0));
    input.viewMatrix = view;
    return input;
}

void snapshot(const HudLayout& layout, const QString& name) {
    const QByteArray folder = qgetenv("USDCC_HUD_SNAPSHOT");
    if (folder.isEmpty()) return;
    QImage image(layout.size.toSize(), QImage::Format_ARGB32_Premultiplied);
    image.fill(QColor(0x1c, 0x1c, 0x1e));
    QPainter painter(&image);
    paintViewportHud(painter, layout, QApplication::font());
    painter.end();
    image.save(QDir(QString::fromLocal8Bit(folder)).filePath(name + QStringLiteral(".png")));
}
}  // namespace

USDCC_TEST(viewport_hud_formats) {
    CHECK(formatHudCount(0) == "0" && formatHudCount(1204) == "1,204" && formatHudCount(99999) == "99,999", "grouped below 100K");
    CHECK(formatHudCount(312456) == "312K", "thousands: %s", qPrintable(formatHudCount(312456)));
    CHECK(formatHudCount(2149000) == "2.1M" && formatHudCount(12300000) == "12M", "millions: %s %s",
          qPrintable(formatHudCount(2149000)), qPrintable(formatHudCount(12300000)));
    CHECK(formatHudCount(1300000000ull) == "1.3B", "billions");
    CHECK(formatMetersPerUnit(0.01) == "1 cm" && formatMetersPerUnit(1.0) == "1 m" && formatMetersPerUnit(0.0254) == "1 in",
          "known units");
    CHECK(formatMetersPerUnit(0.5) == "0.5 m", "others in meters: %s", qPrintable(formatMetersPerUnit(0.5)));
    CHECK(hudAxisViewName(HudItem::AxisPosY, false) == "Top" && hudAxisViewName(HudItem::AxisPosZ, true) == "Top" &&
              hudAxisViewName(HudItem::AxisPosZ, false) == "Front" && hudAxisViewName(HudItem::AxisNegY, true) == "Front",
          "views named by the stage's up axis");
    CHECK(hudAxisDirection(HudItem::AxisNegX) == PXR_NS::GfVec3d(-1, 0, 0) && !hudAxisDirection(HudItem::Camera),
          "an axis end's direction");
}

USDCC_TEST(viewport_hud_axis_view) {
    // Looking down an axis, its two ends would sit on the triad's centre: they're left out,
    // so the centre, the default view, is what's there to click.
    const QFont font = QApplication::font();
    HudInput input = baseInput();
    struct View {
        PXR_NS::GfVec3d eye, up;
        HudItem positive, negative;
        const char* name;
    };
    for (const View& v : {View{{0, 0, 10}, {0, 1, 0}, HudItem::AxisPosZ, HudItem::AxisNegZ, "front"},
                          View{{0, 10, 0}, {0, 0, -1}, HudItem::AxisPosY, HudItem::AxisNegY, "top"},
                          View{{-10, 0, 0}, {0, 1, 0}, HudItem::AxisPosX, HudItem::AxisNegX, "left"}}) {
        PXR_NS::GfMatrix4d view;
        view.SetLookAt(v.eye, PXR_NS::GfVec3d(0.0), v.up);
        input.viewMatrix = view;
        input.hover = HudItem::None;
        HudLayout layout = buildViewportHud(input, font);
        bool aligned = false;
        for (const HudAxisEnd& end : layout.axes) {
            if (end.item == v.positive || end.item == v.negative) aligned = true;
        }
        CHECK(layout.axes.size() == 4 && !aligned, "the %s view: four ends, not the ones on the centre", v.name);
        CHECK(hudItemAt(layout, layout.axesCenter) == HudItem::AxisCenter, "the %s view: the centre gets the click", v.name);
        input.hover = HudItem::AxisCenter;
        layout = buildViewportHud(input, font);
        CHECK(layout.centerHovered && findText(layout, "Default View"), "the %s view: hovering the centre names it", v.name);
        if (v.positive == HudItem::AxisPosZ) snapshot(layout, QStringLiteral("hud_front_view"));
    }

    // Off the axis, if only a little, all six are back.
    PXR_NS::GfMatrix4d view;
    view.SetLookAt(PXR_NS::GfVec3d(1, 1, 10), PXR_NS::GfVec3d(0.0), PXR_NS::GfVec3d(0, 1, 0));
    input.viewMatrix = view;
    CHECK(buildViewportHud(input, font).axes.size() == 6, "a little off the axis: all six ends");
}

USDCC_TEST(viewport_hud_ui_scale) {
    // The HUD follows the app's UI scale: at 200% its margins, triad and hit areas are
    // twice the size, and its font (hudFont()) twice the height.
    const QFont font = QApplication::font();
    HudInput input = baseInput();
    input.size = QSizeF(1600, 1000);
    const HudLayout normal = buildViewportHud(input, font);
    input.scale = 2.0;
    const QFont bigFont = hudFont(font, 2.0);
    const HudLayout big = buildViewportHud(input, bigFont);

    CHECK(hudFont(font, 1.0) == font, "100%%: the font as it is");
    CHECK(QFontMetricsF(bigFont).height() > 1.8 * QFontMetricsF(font).height(), "200%%: a font twice as tall (%.1f, %.1f)",
          QFontMetricsF(bigFont).height(), QFontMetricsF(font).height());
    QFont pixelFont = font;
    pixelFont.setPixelSize(11);
    CHECK(hudFont(pixelFont, 1.5).pixelSize() == 17, "a pixel-sized font in pixels: %d", hudFont(pixelFont, 1.5).pixelSize());

    CHECK(big.scale == 2.0 && normal.scale == 1.0, "the scale, kept for hit testing and painting");
    CHECK(big.axesRadius == 2 * normal.axesRadius, "the triad twice as big");
    CHECK(input.size.width() - big.axesCenter.x() == 2 * (input.size.width() - normal.axesCenter.x()) &&
              big.axesCenter.y() == 2 * normal.axesCenter.y(),
          "and twice as far from the corner");
    const HudText* camera = findText(normal, "Persp");
    const HudText* bigCamera = findText(big, "Persp");
    CHECK(camera && bigCamera && bigCamera->rect.left() == 2 * camera->rect.left() && bigCamera->rect.top() == 2 * camera->rect.top(),
          "the labels' margins and padding");
    if (bigCamera) CHECK(hudItemAt(big, bigCamera->rect.center()) == HudItem::Camera, "a click on the bigger label");
    CHECK(normal.plates.size() == big.plates.size() && big.plates.front().height() > 1.8 * normal.plates.front().height(),
          "the plates around the bigger text");

    // An end's hit area grows with it: a point just outside it at 100% is on it at 200%.
    const HudAxisEnd& end = big.axes.back();
    const QPointF beside = end.end + QPointF(kHudAxisEndRadius + 6.0, 0.0);
    CHECK(hudItemAt(big, beside) == end.item, "an axis end's hit area, scaled");
    const HudAxisEnd& normalEnd = normal.axes.back();
    CHECK(hudItemAt(normal, normalEnd.end + QPointF(kHudAxisEndRadius + 6.0, 0.0)) != normalEnd.item, "but not at 100%%");
    snapshot(big, QStringLiteral("hud_200"));
}

USDCC_TEST(viewport_hud_layout) {
    const QFont font = QApplication::font();
    HudInput input = baseInput();
    HudLayout layout = buildViewportHud(input, font);

    // Top left: the three labels, in a row, each clickable.
    const HudText* camera = findText(layout, "Persp");
    const HudText* renderer = findText(layout, "GL");
    const HudText* shading = findText(layout, "Smooth Shaded");
    CHECK(camera && renderer && shading, "camera, renderer and shading labels");
    if (!camera || !renderer || !shading) return;
    CHECK(camera->item == HudItem::Camera && renderer->item == HudItem::Renderer && shading->item == HudItem::Shading,
          "each its item");
    CHECK(camera->rect.top() == renderer->rect.top() && camera->rect.right() < renderer->rect.left() &&
              renderer->rect.right() < shading->rect.left() && camera->rect.left() < 20,
          "in a row at the top left");
    CHECK(hudItemAt(layout, renderer->rect.center()) == HudItem::Renderer, "a click on the renderer label");
    CHECK(hudItemAt(layout, QPointF(400, 250)) == HudItem::None, "the middle of the view is the viewport's");
    CHECK(hudItemRect(layout, HudItem::Shading) == shading->rect, "a label's rect, for its menu");

    // Top right: the triad, six ends, with the one nearest the viewer drawn last.
    CHECK(layout.axes.size() == 6 && layout.axesCenter.x() > 700 && layout.axesCenter.y() < 80, "the triad, top right");
    for (size_t i = 1; i < layout.axes.size(); ++i) {
        CHECK(layout.axes[i - 1].depth <= layout.axes[i].depth, "back to front");
    }
    for (const HudAxisEnd& end : layout.axes) {
        CHECK(hudItemAt(layout, end.end) != HudItem::None, "each end can be clicked");
    }
    const HudAxisEnd* up = nullptr;
    for (const HudAxisEnd& end : layout.axes) {
        if (end.item == HudItem::AxisPosY) up = &end;
    }
    CHECK(up && up->end.y() < layout.axesCenter.y() - 20 && up->label == "Y", "+Y points up the screen, labelled");
    CHECK(hudItemAt(layout, layout.axesCenter) == HudItem::AxisCenter || isHudAxis(hudItemAt(layout, layout.axesCenter)),
          "the centre is the triad's");

    // Bottom left: the units; no edit target while it's the root layer, no counts while off.
    const HudText* units = findText(layout, "Y up");
    CHECK(units && units->text.contains("1 unit = 1 cm") && units->rect.bottom() > 470, "up axis and units, at the bottom");
    CHECK(!findText(layout, "Edit target") && !findText(layout, "Stage:"), "nothing else by default");
    snapshot(layout, QStringLiteral("hud_default"));

    // Hovering a label lights it; hovering an axis names the view.
    input.hover = HudItem::Renderer;
    CHECK(findText(buildViewportHud(input, font), "GL")->hovered, "a hovered label");
    input.hover = HudItem::AxisPosY;
    layout = buildViewportHud(input, font);
    CHECK(findText(layout, "Top") != nullptr, "the view an axis end gives, while hovered");
    input.hover = HudItem::None;

    // A render pass, named after the others while one is shown
    // (docs/in-progress/RENDER_PASSES.md §6).
    input.renderPass = QStringLiteral("Pass: characters");
    layout = buildViewportHud(input, font);
    const HudText* pass = findText(layout, "Pass: characters");
    CHECK(pass && pass->item == HudItem::RenderPass && pass->rect.left() > findText(layout, "Smooth Shaded")->rect.right(),
          "the pass's label, last in the row");
    input.renderPass.clear();

    // Everything on, wide: the offscreen platform's font has no glyphs, only wide boxes.
    input.size = QSizeF(1600, 500);
    input.editTarget = QStringLiteral("anim.usda");
    input.showStats = true;
    input.stageCounts = SceneCounts{1204, 312, 2149000, 1300000};
    input.selectedPrims = 1;
    input.selectionType = QStringLiteral("Mesh");
    input.selectionCounts = SceneCounts{1, 1, 4812, 2410};
    input.showPerformance = true;
    input.frameMs = 6.24;
    input.gpuWaitMs = 271.36;
    input.fps = 3.6;
    input.converging = true;
    input.percentDone = 43.0;
    input.paused = true;
    input.toolReadout = QStringLiteral("Move  ΔX 1.25  ΔY 0  ΔZ 0");
    input.cursor = QPointF(300, 200);
    layout = buildViewportHud(input, font);
    snapshot(layout, QStringLiteral("hud_everything"));
    const HudText* target = findText(layout, "Edit target: anim.usda");
    CHECK(target && target->item == HudItem::EditTarget && units && target->rect.bottom() <= findText(layout, "Y up")->rect.top() + 1,
          "the edit target, clickable, above the units");
    CHECK(hudItemAt(layout, target->rect.center()) == HudItem::EditTarget, "a click on it");
    const HudText* stage = findText(layout, "Stage:");
    CHECK(stage && stage->text == QStringLiteral("Stage: 1,204 prims · 312 meshes · 2.1M faces · 1.3M points"),
          "the stage's counts: %s", stage ? qPrintable(stage->text) : "none");
    const HudText* selection = findText(layout, "Selection:");
    CHECK(selection && selection->text == QStringLiteral("Selection: Mesh · 4,812 faces · 2,410 points") &&
              selection->rect.bottom() <= stage->rect.top() + 1,
          "one mesh selected: its type, faces and points, above the stage's: %s", selection ? qPrintable(selection->text) : "none");
    const HudText* perf = findText(layout, "CPU ");
    CHECK(perf && perf->text == QStringLiteral("CPU 6.2 ms · GPU wait 271.4 ms · 4 fps") && perf->rect.right() > 1580,
          "the CPU's time, the wait for the GPU and fps, bottom right: %s", perf ? qPrintable(perf->text) : "none");
    {
        HudInput first = input;
        first.gpuWaitMs.reset();
        first.fps.reset();
        const HudLayout alone = buildViewportHud(first, font);
        const HudText* cpu = findText(alone, "CPU ");
        CHECK(cpu && cpu->text == QStringLiteral("CPU 6.2 ms"), "the first frame after a rest: the CPU's time alone: %s",
              cpu ? qPrintable(cpu->text) : "none");
    }
    CHECK(findText(layout, "Converging 43%") != nullptr, "convergence");
    {
        HudInput layered = input;
        layered.layers = {"Lines", "Embree"};
        layered.layerProgress = {{"Lines", std::nullopt, {}}, {"Embree", 12.0, {}}, {"Cycles", 12.0, "3/8"}};
        const HudLayout layers = buildViewportHud(layered, font);
        const HudText* label = findText(layers, "+ Lines, Embree");
        CHECK(label && label->item == HudItem::Layers, "the layers beside the renderer, a menu too");
        CHECK(findText(layers, "Converging 43%") && findText(layers, "Lines: converging…") && findText(layers, "Embree: converging 12%") &&
                  findText(layers, "Cycles: converging 3/8"),
              "a line for the viewport's own renderer and for each layer");
        layered.converging = false;
        CHECK(!findText(buildViewportHud(layered, font), "Converging 43%"), "none for the viewport's own once it is done");
    }
    {
        HudInput withText = input;
        withText.progressText = QStringLiteral("95/256");
        const HudLayout textLayout = buildViewportHud(withText, font);
        CHECK(findText(textLayout, "Converging 95/256") != nullptr && findText(textLayout, "Converging 43%") == nullptr,
              "the renderer's progress text in place of the percentage");
    }
    const HudText* paused = findText(layout, "Paused");
    CHECK(paused && paused->badge && std::abs(paused->rect.center().x() - 800) < 1, "Paused, centred, on a plate");
    const HudText* readout = findText(layout, "Move");
    CHECK(readout && readout->badge && readout->rect.left() > 300 && readout->rect.top() > 200, "the readout beside the cursor");

    // A semi-transparent black plate behind each corner: top left, bottom left, bottom right,
    // each covering its text.
    CHECK(layout.plates.size() == 3, "three plates (%d)", static_cast<int>(layout.plates.size()));
    for (const HudText& text : layout.texts) {
        if (text.badge) continue;
        bool covered = false;
        for (const QRectF& plate : layout.plates) covered = covered || plate.contains(text.rect.adjusted(6, 3, -6, -3));
        CHECK(text.plated && covered, "'%s' on a plate", qPrintable(text.text));
    }
    for (const QRectF& plate : layout.plates) {
        CHECK(QRectF(QPointF(0, 0), input.size).contains(plate), "a plate inside the viewport");
    }
    const QRectF topLeftPlate = layout.plates.front();
    const QRectF bottomLeftPlate = layout.plates.back();
    CHECK(topLeftPlate.left() == bottomLeftPlate.left() && topLeftPlate.top() == 6 &&
              bottomLeftPlate.bottom() == 500 - 6,
          "the left plates line up, 4 px from the left edge and 6 from the top and bottom: %g %g %g", topLeftPlate.left(), topLeftPlate.top(), bottomLeftPlate.bottom());

    // More selected, or still counting.
    input.selectedPrims = 3;
    input.selectionType.clear();
    input.selectionCounts = SceneCounts{3, 2, 12, 24};
    CHECK(findText(buildViewportHud(input, font), "Selection: 3 prims · 2 meshes · 12 faces · 24 points"),
          "several prims: all four");
    input.selectionCounts.reset();
    input.stageCounts.reset();
    layout = buildViewportHud(input, font);
    CHECK(findText(layout, "Selection: counting") && findText(layout, "Stage: counting"), "still counting");

    // A rollover, with no drag.
    input.toolReadout.clear();
    input.rollover = QStringLiteral("/World/Box · Mesh");
    CHECK(findText(buildViewportHud(input, font), "/World/Box")->badge, "the prim under the cursor");

    // Narrow: labels shortened, the triad gone when there's no room.
    HudInput narrow = baseInput();
    narrow.size = QSizeF(150, 100);
    layout = buildViewportHud(narrow, font);
    CHECK(layout.axes.empty(), "no triad in a tiny viewport");
    for (const HudText& text : layout.texts) {
        CHECK(text.rect.right() <= 150 + 0.5, "inside the viewport: '%s' ends at %g", qPrintable(text.text), text.rect.right());
    }

    // Parts switched off; an empty viewport says so.
    HudInput off = baseInput();
    off.showCamera = false;
    off.showAxes = false;
    layout = buildViewportHud(off, font);
    CHECK(!findText(layout, "Persp") && layout.axes.empty(), "no labels, no triad");
    // No stage: the hint only, whatever is switched on.
    HudInput empty = baseInput();
    empty.hasStage = false;
    empty.paused = true;
    empty.showStats = true;
    empty.showPerformance = true;
    empty.frameMs = 16.0;
    empty.hover = HudItem::AxisPosX;
    empty.rollover = QStringLiteral("/World/Box");
    layout = buildViewportHud(empty, font);
    CHECK(layout.texts.size() == 1 && findText(layout, "No stage"), "an empty viewport: the hint only (%d texts)",
          static_cast<int>(layout.texts.size()));
    CHECK(layout.axes.empty() && layout.plates.empty(), "no triad and no plates without a stage");
    CHECK(hudItemAt(layout, QPointF(empty.size.width() - 40, 40)) == HudItem::None &&
              hudItemAt(layout, QPointF(20, 16)) == HudItem::None,
          "nothing to click where the triad and the labels were");

    // Light background: dark ink.
    HudInput light = baseInput();
    light.background = QColor(230, 230, 230);
    layout = buildViewportHud(light, font);
    CHECK(layout.ink.lightnessF() < 0.5, "dark ink for the empty viewport's hint on a light background");
    CHECK(findText(layout, "Persp")->color.lightnessF() > 0.5, "but light text on the corners' black plates");
    CHECK(layout.plates.size() == 2, "the top left's and bottom left's plates (%d)", static_cast<int>(layout.plates.size()));
}

USDCC_TEST(viewport_hud_changed_setup) {
    // The setup the viewport has changed from (docs/done/VIEWPORT_IN_STAGE.md §4.1).
    const QFont font = QApplication::font();
    HudInput input = baseInput();
    CHECK(hudItemRect(buildViewportHud(input, font), HudItem::StageSetup).isEmpty(), "not without one");
    input.changedSetup = QStringLiteral("Main");
    HudLayout layout = buildViewportHud(input, font);
    const QRectF label = hudItemRect(layout, HudItem::StageSetup);
    CHECK(findText(layout, "Main*") && label.left() > hudItemRect(layout, HudItem::Shading).right(), "after the other labels");
    CHECK(hudItemRect(layout, HudItem::StageSetupSave).isEmpty() && hudItemRect(layout, HudItem::StageSetupRevert).isEmpty(), "alone");
    snapshot(layout, QStringLiteral("hud_changed_setup"));

    // What can be done shows while the cursor is on it, and stays as it goes there.
    for (const HudItem hover : {HudItem::StageSetup, HudItem::StageSetupSave, HudItem::StageSetupRevert}) {
        input.hover = hover;
        layout = buildViewportHud(input, font);
        const QRectF save = hudItemRect(layout, HudItem::StageSetupSave), revert = hudItemRect(layout, HudItem::StageSetupRevert);
        CHECK(hudItemRect(layout, HudItem::StageSetup) == label, "the label stays where it is");
        CHECK(save.left() == label.right() && revert.left() == save.right() && save.top() == label.top(), "no gap on the way");
        CHECK(hudItemAt(layout, save.center()) == HudItem::StageSetupSave && hudItemAt(layout, revert.center()) == HudItem::StageSetupRevert, "clickable");
        if (hover == HudItem::StageSetupSave) snapshot(layout, QStringLiteral("hud_changed_setup_hover"));
    }
    input.hover = HudItem::Camera;
    CHECK(hudItemRect(buildViewportHud(input, font), HudItem::StageSetupSave).isEmpty(), "not for another label");

    // A narrow viewport has it under the labels, and one without them at their place.
    input.hover = HudItem::StageSetup;
    for (double width = 170.0; width < 800.0; width += 10.0) {
        input.size.setWidth(width);
        layout = buildViewportHud(input, font);
        for (const HudItem item : {HudItem::StageSetup, HudItem::StageSetupSave, HudItem::StageSetupRevert}) {
            const QRectF rect = hudItemRect(layout, item);
            CHECK(!rect.isEmpty() && rect.left() >= 0.0 && rect.right() <= width && hudItemAt(layout, rect.center()) == item, "%g wide: item %d is there",
                  width, static_cast<int>(item));
        }
        if (width == 320.0) snapshot(layout, QStringLiteral("hud_changed_setup_narrow"));
    }
    input.showCamera = false;
    layout = buildViewportHud(input, font);
    CHECK(hudItemRect(layout, HudItem::StageSetup).left() < 10.0 && !findText(layout, "Persp"), "without the labels");
}

USDCC_TEST(viewport_hud_settings_and_panel) {
    TestSettings testSettings;
    defineViewportDisplaySettings();
    Settings& settings = Settings::instance();
    for (const char* key : {kViewportHudKey, kViewportHudCameraKey, kViewportHudAxesKey, kViewportHudStatsKey,
                            kViewportHudPerformanceKey, kViewportHudToolReadoutKey, kViewportHudRolloverKey}) {
        CHECK(settings.contains(key) && settings.definition(key)->group == "HUD", "%s, in the HUD group", key);
    }
    const auto defaults = defaultViewportDisplay();
    CHECK(defaults.hud && defaults.hudCamera && defaults.hudAxes && defaults.hudToolReadout && defaults.hudPerformance &&
              !defaults.hudStats && !defaults.hudRollover,
          "on, without the counts and the prim under the cursor");

    ViewportDisplayOverrides overrides;
    overrides.hud = false;
    overrides.hudStats = true;
    const QJsonObject json = overrides.toJson();
    CHECK(json.value("hud") == false && json.value("hudStats") == true && json.size() == 2, "in a session");
    CHECK(ViewportDisplayOverrides::fromJson(json) == overrides, "and back");

    StageManager stages;
    auto toolSet = std::make_shared<usdcc::tools::ToolSet>();
    const StageRefPtr stage = stages.createStage();
    const PXR_NS::UsdStageRefPtr usdStage = stage->usdStage();
    usdStage->DefinePrim(PXR_NS::SdfPath("/World"), PXR_NS::TfToken("Xform"));
    usdStage->DefinePrim(PXR_NS::SdfPath("/World/Box"), PXR_NS::TfToken("Mesh"))
        .CreateAttribute(PXR_NS::TfToken("faceVertexCounts"), PXR_NS::SdfValueTypeNames->IntArray)
        .Set(PXR_NS::VtIntArray{4, 4, 4, 4, 4, 4});
    PXR_NS::UsdGeomSetStageUpAxis(usdStage, PXR_NS::UsdGeomTokens->z);
    auto panel = std::make_unique<ViewportViewPanel>(&stages, stage, toolSet, nullptr);
    HydraViewportWindow* window = panel->hydraWindow();

    HudInput input = window->hudInput();
    CHECK(input.hasStage && input.upAxis == "Z" && input.zUp && input.camera == "Persp", "the stage's up axis, the camera");
    CHECK(input.editTarget.isEmpty(), "the root layer is the edit target: not named");
    CHECK(!input.showStats && !input.stageCounts, "no counts while they're off");

    // The camera orbits about the stage's up axis: Z up the screen, the eye above the XY ground.
    PXR_NS::GfFrustum frustum = window->frustum();
    CHECK(frustum.ComputeUpVector()[2] > 0.5 && frustum.GetPosition()[2] > 0.0, "a Z-up stage stands upright: up z %f, eye z %f",
          frustum.ComputeUpVector()[2], frustum.GetPosition()[2]);
    {
        int moved = 0;
        const QMetaObject::Connection counting =
            QObject::connect(window, &HydraViewportWindow::cameraChanged, window, [&moved]() { ++moved; });
        PXR_NS::UsdGeomSetStageUpAxis(usdStage, PXR_NS::UsdGeomTokens->y);
        frustum = window->frustum();
        CHECK(moved == 1 && frustum.ComputeUpVector()[1] > 0.5 && frustum.GetPosition()[1] > 0.0,
              "turned Y up, the camera follows and says so: %d", moved);
        usdStage->GetPrimAtPath(PXR_NS::SdfPath("/World")).SetDocumentation("the world");
        CHECK(moved == 1, "another edit doesn't move it");
        PXR_NS::UsdGeomSetStageUpAxis(usdStage, PXR_NS::UsdGeomTokens->z);
        CHECK(moved == 2 && window->frustum().ComputeUpVector()[2] > 0.5, "and back");
        QObject::disconnect(counting);
    }

    // The options menu's HUD submenu.
    struct Opener : ViewportViewPanel {
        static void populate(ViewportViewPanel* p, QMenu* m) { (p->*(&Opener::populateOptionsMenu))(m); }
    };
    {
        QMenu menu;
        Opener::populate(panel.get(), &menu);
        QAction* hud = menuAction(menu, "hudAction");
        QAction* stats = menuAction(menu, "hudStatsAction");
        CHECK(hud && hud->isChecked() && stats && !stats->isChecked() && stats->isEnabled(), "Show HUD on, Scene Counts off");
        if (stats) stats->trigger();
    }
    CHECK(panel->displayOverrides().hudStats == true && window->displayOptions().hudStats, "Scene Counts on, for this viewport");

    // The counts come a slice at a time, a moment later.
    const auto waitForCounts = [&]() {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 5000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            const HudInput now = window->hudInput();
            if (now.stageCounts && (now.selectedPrims == 0 || now.selectionCounts)) return now;
        }
        return window->hudInput();
    };
    input = waitForCounts();
    CHECK(input.stageCounts && *input.stageCounts == SceneCounts({2, 1, 6, 0}), "the stage's counts: %llu prims",
          input.stageCounts ? static_cast<unsigned long long>(input.stageCounts->prims) : 0ull);

    stages.setSelectedPaths(stage, {PXR_NS::SdfPath("/World/Box")});
    input = waitForCounts();
    CHECK(input.selectedPrims == 1 && input.selectionType == "Mesh" && input.selectionCounts &&
              *input.selectionCounts == SceneCounts({1, 1, 6, 0}),
          "the selection's");

    // A new prim counts again.
    usdStage->DefinePrim(PXR_NS::SdfPath("/World/Other"), PXR_NS::TfToken("Xform"));
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 5000 && !(window->hudInput().stageCounts && window->hudInput().stageCounts->prims == 3)) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    CHECK(window->hudInput().stageCounts && window->hudInput().stageCounts->prims == 3, "recounted after a prim was added");

    // The labels' menus.
    {
        QMenu menu;
        panel->populateHudMenu(&menu, HudItem::Camera);
        CHECK(menuAction(menu, "hudCameraPersp") && actionByText(menu, "Reset Camera"), "Camera: Persp, Reset Camera");
    }
    {
        QMenu menu;
        panel->populateHudMenu(&menu, HudItem::Shading);
        QAction* flat = menuAction(menu, "shading_flat");
        CHECK(flat != nullptr, "Shading: the modes");
        if (flat && flat->isEnabled()) {
            flat->trigger();
            CHECK(panel->displayOptions().shading == ShadingMode::FlatShaded, "picking one sets it");
        }
    }

    // The edit target: named when it isn't the root layer; its menu lists the layers.
    PXR_NS::SdfLayerRefPtr sub = PXR_NS::SdfLayer::CreateAnonymous("anim");
    usdStage->GetRootLayer()->InsertSubLayerPath(sub->GetIdentifier());
    {
        QMenu menu;
        panel->populateHudMenu(&menu, HudItem::EditTarget);
        CHECK(menu.actions().size() >= 3, "the session layer, the root and its sublayer (%lld)",
              static_cast<long long>(menu.actions().size()));
        QAction* subAction = nullptr;
        for (QAction* action : menu.actions()) {
            if (action->text().contains(QString::fromStdString(sub->GetDisplayName()))) subAction = action;
        }
        CHECK(subAction && !subAction->isChecked(), "the sublayer, not the edit target");
        if (subAction) subAction->trigger();
    }
    // Handle to handle: a handle == RefPtr comparison recurses for ever under GCC's C++20 rules (docs/LINUX_WSL.md).
    CHECK(stage->editTargetLayer() == PXR_NS::SdfLayerHandle(sub), "picking it makes it the edit target");
    CHECK(window->hudInput().editTarget == QString::fromStdString(sub->GetDisplayName()), "and the HUD names it");

    // The Toggle HUD action works on the active viewport.
    QWidget host;
    QAction* toggle = ViewportViewPanel::addToggleHudAction(&host);
    CHECK(settings.contains(kToggleHudShortcutKey), "its shortcut setting");
    if (ViewportViewPanel::activeViewport() == panel.get()) {
        toggle->trigger();
        CHECK(!panel->displayOptions().hud, "toggled off");
        toggle->trigger();
        CHECK(panel->displayOptions().hud, "and on");
    }

    // Snapping the camera from the triad. The stage is Z-up: the angles are about Z, so +Y is the back
    // and +Z is above.
    window->snapToAxis(HudItem::AxisPosX);
    CHECK(std::abs(window->cameraState().yaw - 90.0) < 1e-9 && std::abs(window->cameraState().pitch) < 1e-9, "looking along -X");
    CHECK(window->frustum().GetPosition()[0] > 0.0 && window->frustum().ComputeUpVector()[2] > 0.999, "from +X, Z up the screen");
    window->snapToAxis(HudItem::AxisPosY);
    CHECK(std::abs(std::abs(window->cameraState().yaw) - 180.0) < 1e-9 && std::abs(window->cameraState().pitch) < 1e-9 &&
              window->view() == CameraView::Back,
          "from the back, +Y");
    CHECK(window->frustum().GetPosition()[1] > 0.0 && window->frustum().ComputeUpVector()[2] > 0.999, "Z up the screen there too");
    window->snapToAxis(HudItem::AxisPosZ);
    CHECK(window->cameraState().yaw == 0.0 && std::abs(window->cameraState().pitch - 90.0) < 1e-9 && window->view() == CameraView::Top,
          "from above, X to the right");
    CHECK(window->frustum().GetPosition()[2] > 0.0 && std::abs(window->frustum().ComputeViewDirection()[2] + 1.0) < 1e-9,
          "looking down Z at the ground");
    window->snapToAxis(HudItem::AxisCenter);
    CHECK(window->cameraState().yaw == kDefaultOrbitYaw && window->cameraState().pitch == kDefaultOrbitPitch, "the default view");
}
