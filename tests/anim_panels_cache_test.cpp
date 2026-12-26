// The Dope Sheet and the Curve Editor paint from the keys they read (docs/done/ANIMATION.md
// phase 3), and read them again only when a change reaches what they show: a change USD
// doesn't announce leaves the picture as it was, one elsewhere on the stage reads nothing,
// one to a shown attribute reads its keys, and one that animates another prim adds it.
// Runs in usdcc_ui_tests (Qt's offscreen platform).
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/ui/scale_controller.h"
#include "usdcc/usd/anim_edit.h"
#include "usdcc/usd/curve_editor_view_panel.h"
#include "usdcc/usd/dope_sheet_view_panel.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/base/tf/notice.h>
#include <pxr/usd/sdf/attributeSpec.h>
#include <pxr/usd/sdf/changeBlock.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/cube.h>

#include <QApplication>
#include <QImage>
#include <QTemporaryDir>
#include <QTest>
#include <QTreeWidget>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

using namespace usdcc::usd;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {
void settle() {
    for (int i = 0; i < 8; ++i) QApplication::processEvents();
}

// Long enough for the panels' 100 ms refresh timer.
void waitForRefresh() {
    QTest::qWait(200);
    settle();
}

struct Scale {
    QTemporaryDir folder;
    usdcc::ui::UiScaleController controller{*static_cast<QApplication*>(QCoreApplication::instance()),
                                            folder.filePath(QStringLiteral("ui.ini"))};
};

// /Box, its size keyed at 0, 10 and 20, and /Other, a cube not animated.
struct Scene {
    StageManager stages;
    std::shared_ptr<UndoManager> undo = std::make_shared<UndoManager>();
    StageRefPtr stage = stages.createStage();
    UsdGeomCube box = UsdGeomCube::Define(stage->usdStage(), SdfPath("/Box"));
    UsdGeomCube other = UsdGeomCube::Define(stage->usdStage(), SdfPath("/Other"));
    UsdAttribute size = box.GetSizeAttr();

    Scene() {
        size.Set(1.0, 0.0);
        size.Set(3.0, 10.0);
        size.Set(2.0, 20.0);
        stages.setSelectedPaths(stage, {SdfPath("/Box")});
    }
};

QImage picture(QWidget* widget) { return widget->grab().toImage(); }
}  // namespace

USDCC_TEST(dope_sheet_paints_from_the_keys_it_read) {
    TestSettings settings;
    Scale scale;
    Scene scene;
    DopeSheetViewPanel panel(&scene.stages, scene.stage, scene.undo);
    panel.resize(900, 400);
    panel.show();
    waitForRefresh();
    CHECK(panel.rows().size() == 2 && panel.rows()[1].keys == std::vector<double>({0.0, 10.0, 20.0}), "a prim row and size's");
    panel.pickKey(1, 10.0, false);
    CHECK(panel.isPicked(1, 10.0) && panel.isPicked(0, 10.0), "the key at 10 picked, the prim row's too");
    const QImage before = picture(panel.view());

    // USD changes without telling anyone: whatever the panel paints, it read before.
    {
        const TfNotice::Block quiet;
        scene.size.Clear();
        scene.size.Set(5.0, 40.0);
    }
    CHECK(picture(panel.view()) == before, "painted as before: nothing read from the stage");
    CHECK(panel.isPicked(1, 10.0) && panel.rows()[1].keys.size() == 3, "picked and keys as they were read");

    // A change elsewhere reads nothing.
    scene.other.GetSizeAttr().Set(4.0);
    waitForRefresh();
    CHECK(panel.rows()[1].keys.size() == 3 && picture(panel.view()) == before, "a cube not shown changed: nothing read");

    // A change to the shown attribute reads its keys again, and forgets the picked key that's gone.
    scene.size.Set(6.0, 50.0);
    waitForRefresh();
    CHECK(panel.rows().size() == 2 && panel.rows()[1].keys == std::vector<double>({40.0, 50.0}), "its keys now: %d",
          int(panel.rows()[1].keys.size()));
    CHECK(panel.pickedKeys().empty(), "the key at 10 isn't one any more");

    // Another attribute of a shown prim keyed: a row for it.
    scene.box.GetPrim().CreateAttribute(TfToken("weight"), SdfValueTypeNames->Double).Set(1.0, 5.0);
    waitForRefresh();
    CHECK(panel.rows().size() == 3, "a row for the new animation: %d", int(panel.rows().size()));
}

USDCC_TEST(dope_sheet_show_all_reads_only_what_animates) {
    TestSettings settings;
    Scale scale;
    Scene scene;
    DopeSheetViewPanel panel(&scene.stages, scene.stage, scene.undo);
    panel.resize(900, 400);
    panel.show();
    panel.setShowAll(true);
    waitForRefresh();
    CHECK(panel.rows().size() == 2, "the one animated prim");
    {
        const TfNotice::Block quiet;
        scene.size.Set(9.0, 30.0);
    }
    // A value of a prim that isn't animated, as a gizmo drag sets: nothing read.
    scene.other.GetSizeAttr().Set(4.0);
    waitForRefresh();
    CHECK(panel.rows().size() == 2 && panel.rows()[1].keys.size() == 3, "nothing read: %d keys", int(panel.rows()[1].keys.size()));
    // A key on it: it's animated now, and shown.
    scene.other.GetSizeAttr().Set(5.0, 1.0);
    waitForRefresh();
    CHECK(panel.rows().size() == 4 && panel.rows()[1].keys.size() == 4, "the newly animated cube, and the keys read again: %d rows",
          int(panel.rows().size()));
    // Its animation removed: its rows go.
    scene.other.GetSizeAttr().Clear();
    waitForRefresh();
    CHECK(panel.rows().size() == 2, "no longer animated, no longer shown: %d rows", int(panel.rows().size()));
}

USDCC_TEST(curve_editor_paints_from_the_keys_it_read) {
    TestSettings settings;
    Scale scale;
    Scene scene;
    CurveEditorViewPanel panel(&scene.stages, scene.stage, scene.undo);
    panel.resize(900, 500);
    panel.show();
    waitForRefresh();
    CHECK(panel.curves().size() == 1 && panel.curves()[0].values == std::vector<double>({1.0, 3.0, 2.0}), "size, its values read");
    panel.pickKey(0, 10.0, false);
    const QImage before = picture(panel.view());
    {
        const TfNotice::Block quiet;
        scene.size.Set(8.0, 10.0);
    }
    CHECK(picture(panel.view()) == before, "painted as before: nothing read from the stage");
    scene.other.GetSizeAttr().Set(4.0);
    waitForRefresh();
    CHECK(panel.curves()[0].values[1] == 3.0, "a cube not shown changed: nothing read");
    scene.size.Set(7.0, 20.0);
    waitForRefresh();
    CHECK(panel.curves()[0].values == std::vector<double>({1.0, 8.0, 7.0}), "the shown curve changed: read again");
    CHECK(panel.isPicked(0, 10.0), "its picked key still a key, still picked");
    CHECK(picture(panel.view()) != before, "and painted so");

    // Convert to a spline: its knots painted from the spline read with them.
    CHECK(panel.convertToCurve(scene.size.GetPath().GetString()) && panel.curves()[0].spline, "a spline");
    const QImage spline = picture(panel.view());
    {
        const TfNotice::Block quiet;
        TsSpline changed = scene.size.GetSpline();
        changed.ClearKnots();
        scene.size.SetSpline(changed);
    }
    CHECK(picture(panel.view()) == spline, "a spline painted as read");
}

// Timings for the pull request; runs only with USDCC_BENCHMARK set. 40 prims with 10
// animated attributes of 100 keys each, all picked; a paint of each panel, and what a
// value set on an unanimated prim of a 10,000-prim stage costs the Dope Sheet showing all.
USDCC_TEST(anim_panels_benchmark) {
    if (!std::getenv("USDCC_BENCHMARK")) return;
    TestSettings settings;
    Scale scale;
    StageManager stages;
    auto undo = std::make_shared<UndoManager>();
    const StageRefPtr stage = stages.createStage();
    const UsdStageRefPtr& usd = stage->usdStage();
    std::vector<SdfPath> animated;
    {
        const SdfChangeBlock block;  // specs, made at the Sdf level: no prims to compose meanwhile
        const SdfLayerHandle layer = usd->GetRootLayer();
        // Every prim a def, the parents SdfCreatePrimInLayer() makes too.
        const auto define = [&layer](const SdfPath& path, const char* type) {
            const SdfPrimSpecHandle spec = SdfCreatePrimInLayer(layer, path);
            for (SdfPrimSpecHandle each = spec; each && each->GetPath() != SdfPath::AbsoluteRootPath(); each = each->GetRealNameParent()) {
                each->SetSpecifier(SdfSpecifierDef);
            }
            spec->SetTypeName(type);
            return spec;
        };
        for (int p = 0; p < 40; ++p) {
            const SdfPath path("/Anim/P" + std::to_string(p));
            const SdfPrimSpecHandle prim = define(path, "Xform");
            animated.push_back(path);
            for (int a = 0; a < 10; ++a) {
                const SdfAttributeSpecHandle attribute =
                    SdfAttributeSpec::New(prim, "a" + std::to_string(a), SdfValueTypeNames->Double);
                for (int k = 0; k < 100; ++k) layer->SetTimeSample(attribute->GetPath(), double(k), std::sin(k * 0.05 + a));
            }
        }
        for (int g = 0; g < 100; ++g) {
            for (int c = 0; c < 100; ++c) {
                define(SdfPath("/Still/G" + std::to_string(g) + "/C" + std::to_string(c)), "Cube");
            }
        }
    }
    stages.setSelectedPaths(stage, animated);
    const auto ms = [](std::chrono::steady_clock::time_point start) {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    };
    {
        CurveEditorViewPanel panel(&stages, stage, undo);
        panel.resize(1200, 800);
        panel.show();
        waitForRefresh();
        panel.pickKeysIn(-1.0, 101.0, -2.0, 2.0, false);
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < 3; ++i) picture(panel.view());
        std::printf("    curve editor paint, %d curves, %d keys picked: %.1f ms\n", int(panel.curves().size()),
                    int(panel.pickedKeys().size()), ms(start) / 3);
    }
    {
        DopeSheetViewPanel panel(&stages, stage, undo);
        panel.resize(1200, 3000);
        panel.show();
        waitForRefresh();
        for (int i = 0; i < int(panel.rows().size()); ++i) panel.pickKeysIn({i}, -1.0, 101.0, true);
        auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < 3; ++i) picture(panel.view());
        std::printf("    dope sheet paint, %d rows, %d keys picked: %.1f ms\n", int(panel.rows().size()), int(panel.pickedKeys().size()),
                    ms(start) / 3);
        panel.setShowAll(true);
        waitForRefresh();
        start = std::chrono::steady_clock::now();
        panel.refresh();
        std::printf("    dope sheet rows from the whole 10,000-prim stage (Show All): %.1f ms\n", ms(start));
        // As a gizmo drag on a cube that isn't animated: the sets, then the refresh timer's run.
        const UsdAttribute still = usd->GetPrimAtPath(SdfPath("/Still/G0/C0")).GetAttribute(TfToken("size"));
        start = std::chrono::steady_clock::now();
        for (int i = 0; i < 20; ++i) {
            still.Set(double(i));
            settle();
        }
        waitForRefresh();
        std::printf("    20 sets on an unanimated cube, Show All: %.1f ms besides the 200 ms waited\n", ms(start) - 200.0);
    }
}
