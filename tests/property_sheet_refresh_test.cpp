// What the Attribute Editor reads again after a change (docs/done/ATTRIBUTE_EDITOR.md §2.3): a
// value change refreshes that property's row, not every row; a change that can alter the
// rows (an op order, a new property) makes them again; a primvar note keeps what a scan
// found until that primvar changes; an animated array between two samples shows its
// summary without the whole array interpolated. Runs in usdcc_ui_tests.
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/ui/scale_controller.h"

#include "usdcc/usd/attributes_view_panel.h"
#include "usdcc/usd/properties/attribute_binding.h"
#include "usdcc/usd/properties/property_editor.h"
#include "usdcc/usd/properties/property_row.h"
#include "usdcc/usd/property_sheet.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/value_type_info.h"

#include <pxr/base/gf/vec3f.h>
#include <pxr/usd/sdf/changeBlock.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/mesh.h>
#include <pxr/usd/usdGeom/primvarsAPI.h>
#include <pxr/usd/usdGeom/xformable.h>

#include <QApplication>
#include <QTemporaryDir>
#include <QThread>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <memory>
#include <string>

using usdcc::usd::AttributesViewPanel;
using usdcc::usd::PropertySheet;
using usdcc::usd::StageManager;
using usdcc::usd::StageRefPtr;
using usdcc::usd::UndoManager;
using usdcc::usd::properties::AttributeBinding;
using usdcc::usd::properties::PropertyEditor;
using usdcc::usd::properties::PropertyRow;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {
void settle() {
    for (int i = 0; i < 8; ++i) QApplication::processEvents();
}

// /Thing, a Mesh of 1,000 points with a few attributes and primvars, in an Attribute Editor,
// away from the user's settings and at the usual scale.
struct Shown {
    TestSettings settings;
    QTemporaryDir folder;
    usdcc::ui::UiScaleController scale{*static_cast<QApplication*>(QCoreApplication::instance()),
                                       folder.filePath(QStringLiteral("ui.ini"))};
    StageManager stages;
    std::shared_ptr<UndoManager> undo = std::make_shared<UndoManager>();
    StageRefPtr stage = stages.createStage();
    UsdPrim prim;
    std::unique_ptr<AttributesViewPanel> panel;
    int refreshes = 0;
    int lastRefreshed = -1;
    int rebuilds = 0;

    Shown() {
        const UsdStageRefPtr& s = stage->usdStage();
        prim = s->DefinePrim(SdfPath("/Thing"), TfToken("Mesh"));
        const UsdGeomMesh mesh(prim);
        VtVec3fArray points(1000);
        for (std::size_t i = 0; i < points.size(); ++i) points[i] = GfVec3f(float(i), 0, 0);
        mesh.CreatePointsAttr().Set(points);
        for (const char* name : {"a", "b", "c", "d", "e"}) {
            prim.CreateAttribute(TfToken(name), SdfValueTypeNames->Float, /*custom=*/true).Set(1.0f);
        }
        const UsdGeomPrimvarsAPI primvars(prim);
        primvars.CreatePrimvar(TfToken("good"), SdfValueTypeNames->FloatArray, UsdGeomTokens->constant)
            .Set(VtFloatArray{1.0f, 2.0f});
        primvars.CreatePrimvar(TfToken("bad"), SdfValueTypeNames->FloatArray, UsdGeomTokens->constant)
            .Set(VtFloatArray{1.0f, std::numeric_limits<float>::quiet_NaN()});
        UsdGeomXformable(prim).AddTranslateOp().Set(GfVec3d(1, 2, 3));
        UsdGeomXformable(prim).AddRotateXYZOp().Set(GfVec3f(0, 0, 0));

        panel = std::make_unique<AttributesViewPanel>(&stages, stage, undo, QStringLiteral("Attributes"));
        panel->resize(500, 900);
        panel->show();
        stages.setSelectedPaths(stage, {SdfPath("/Thing")});
        settle();
        QObject::connect(panel->sheet(), &PropertySheet::valuesRefreshed, [this](int rows) {
            ++refreshes;
            lastRefreshed = rows;
        });
        QObject::connect(panel->sheet(), &PropertySheet::rebuilt, [this]() { ++rebuilds; });
    }
    void reset() { refreshes = rebuilds = 0, lastRefreshed = -1; }
    PropertyRow* row(const std::string& name) const {
        for (PropertyRow* each : panel->findChildren<PropertyRow*>()) {
            if (each->propertyPath().endsWith(QString::fromStdString("." + name))) return each;
        }
        return nullptr;
    }
    VtValue shown(const std::string& name) const {
        PropertyRow* each = row(name);
        return each && each->editor() ? each->editor()->value() : VtValue();
    }
    int rowCount() const { return int(panel->findChildren<PropertyRow*>().size()); }
};
}  // namespace

USDCC_TEST(property_sheet_one_value_refreshes_one_row) {
    Shown s;
    CHECK(s.row("c") && s.rowCount() > 10, "the rows are there: %d", s.rowCount());
    s.prim.GetAttribute(TfToken("c")).Set(7.0f);
    settle();
    CHECK(s.refreshes == 1 && s.lastRefreshed == 1 && s.rebuilds == 0, "one row read again of %d: %d refreshes, %d rows, %d rebuilds",
          s.rowCount(), s.refreshes, s.lastRefreshed, s.rebuilds);
    CHECK(s.shown("c") == VtValue(7.0f), "with its new value");

    // A gizmo drag: many notices for one op, coalesced into one refresh of its row.
    s.reset();
    const UsdAttribute translate = s.prim.GetAttribute(TfToken("xformOp:translate"));
    for (int i = 0; i < 20; ++i) translate.Set(GfVec3d(i, 0, 0));
    settle();
    CHECK(s.refreshes == 1 && s.lastRefreshed <= 1 && s.rebuilds == 0, "a drag: %d refreshes, %d rows, %d rebuilds", s.refreshes,
          s.lastRefreshed, s.rebuilds);

    // Two values in one change block: their two rows.
    s.reset();
    {
        const SdfChangeBlock block;
        s.prim.GetAttribute(TfToken("a")).Set(3.0f);
        s.prim.GetAttribute(TfToken("e")).Set(4.0f);
    }
    settle();
    CHECK(s.refreshes == 1 && s.lastRefreshed == 2, "two rows: %d", s.lastRefreshed);
    CHECK(s.shown("a") == VtValue(3.0f) && s.shown("e") == VtValue(4.0f), "both new");
}

USDCC_TEST(property_sheet_layout_changes_still_rebuild) {
    Shown s;
    // The op order is a value, but it orders the Transform section's rows.
    UsdGeomXformable xformable(s.prim);
    bool resets = false;
    std::vector<UsdGeomXformOp> ops = xformable.GetOrderedXformOps(&resets);
    std::reverse(ops.begin(), ops.end());
    xformable.SetXformOpOrder(ops);
    settle();
    CHECK(s.rebuilds == 1, "a new op order rebuilds: %d", s.rebuilds);

    s.reset();
    s.prim.CreateAttribute(TfToken("f"), SdfValueTypeNames->Float, true).Set(1.0f);
    settle();
    CHECK(s.rebuilds == 1 && s.row("f"), "a new property rebuilds, with its row");

    s.reset();
    s.prim.GetAttribute(TfToken("a")).SetMetadata(SdfFieldKeys->DisplayGroup, std::string("Moved"));
    settle();
    CHECK(s.rebuilds == 1, "metadata that can move a row rebuilds: %d", s.rebuilds);
}

USDCC_TEST(property_sheet_primvar_notes_keep_what_a_scan_found) {
    Shown s;
    CHECK(s.row("primvars:bad") && s.row("primvars:bad")->note().contains(QStringLiteral("⚠")), "NaN noted: [%s]",
          s.row("primvars:bad") ? qPrintable(s.row("primvars:bad")->note()) : "");
    // Another primvar changes: bad isn't scanned again, and keeps its note.
    s.prim.GetAttribute(TfToken("primvars:good")).Set(VtFloatArray{5.0f});
    settle();
    CHECK(s.row("primvars:bad")->note().contains(QStringLiteral("⚠")), "still noted");
    // It changes itself: scanned again.
    s.prim.GetAttribute(TfToken("primvars:bad")).Set(VtFloatArray{1.0f, 2.0f});
    settle();
    CHECK(!s.row("primvars:bad")->note().contains(QStringLiteral("⚠")), "fixed, no note: [%s]",
          qPrintable(s.row("primvars:bad")->note()));
    s.prim.GetAttribute(TfToken("primvars:bad")).Set(VtFloatArray{std::numeric_limits<float>::infinity()});
    settle();
    CHECK(s.row("primvars:bad")->note().contains(QStringLiteral("⚠")), "broken again, noted again");
}

USDCC_TEST(property_sheet_animated_array_between_samples) {
    Shown s;
    const UsdAttribute points = s.prim.GetAttribute(TfToken("points"));
    VtVec3fArray at0(1000), at10(1000);
    for (std::size_t i = 0; i < at0.size(); ++i) {
        at0[i] = GfVec3f(float(i), 0, 0);
        at10[i] = GfVec3f(float(i), 10, 0);
    }
    points.Set(at0, UsdTimeCode(0));
    points.Set(at10, UsdTimeCode(10));
    s.stage->setTime(2.5);
    settle();
    QThread::msleep(80);  // the time refresh waits 50 ms
    settle();
    VtValue expected;
    points.Get(&expected, UsdTimeCode(2.5));
    const auto summary = AttributeBinding::arraySummary(points, UsdTimeCode(2.5), 3);
    CHECK(summary && summary->size == 1000 && summary->head.GetArraySize() == 3, "a summary, of three");
    CHECK(summary && usdcc::usd::formatArraySummary(summary->size, summary->head, 2) == usdcc::usd::formatValue(expected, 2),
          "as the whole value would show: %s", usdcc::usd::formatValue(expected, 2).c_str());
    CHECK(s.shown("points") == expected, "the row's whole value, read when asked, is USD's");
    CHECK(!AttributeBinding::arraySummary(points, UsdTimeCode(10), 3), "on a sample: read whole, nothing to interpolate");
    CHECK(!AttributeBinding::arraySummary(points, UsdTimeCode::Default(), 3), "at the default: read whole");

    // Held: indices aren't interpolated, so the lower sample is the value.
    const UsdAttribute counts = s.prim.GetAttribute(TfToken("faceVertexCounts"));
    UsdGeomMesh(s.prim).CreateFaceVertexCountsAttr();
    counts.Set(VtIntArray{3, 3}, UsdTimeCode(0));
    counts.Set(VtIntArray{4, 4}, UsdTimeCode(10));
    const auto held = AttributeBinding::arraySummary(counts, UsdTimeCode(2.5), 3);
    CHECK(held && held->head == VtValue(VtIntArray{3, 3}), "held at the lower sample");
}

// Timings for the pull request; runs only with USDCC_BENCHMARK set. A mesh of 200,000
// points with 20 primvars, edited one value at a time as a gizmo drag does.
USDCC_TEST(property_sheet_benchmark) {
    if (!std::getenv("USDCC_BENCHMARK")) return;
    Shown s;
    const UsdGeomMesh mesh(s.prim);
    const std::size_t n = 200000;
    VtVec3fArray points(n);
    VtIntArray counts(n / 4, 4), indices(n);
    for (std::size_t i = 0; i < n; ++i) {
        points[i] = GfVec3f(float(i), 1, 2);
        indices[i] = int(i);
    }
    mesh.GetPointsAttr().Set(points);
    mesh.CreateFaceVertexCountsAttr().Set(counts);
    mesh.CreateFaceVertexIndicesAttr().Set(indices);
    const UsdGeomPrimvarsAPI primvars(s.prim);
    for (int i = 0; i < 20; ++i) {
        VtVec3fArray values(n, GfVec3f(0.5f));
        primvars.CreatePrimvar(TfToken("p" + std::to_string(i)), SdfValueTypeNames->Float3Array, UsdGeomTokens->vertex).Set(values);
    }
    settle();
    const UsdAttribute translate = s.prim.GetAttribute(TfToken("xformOp:translate"));
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 50; ++i) {
        translate.Set(GfVec3d(i, 0, 0));
        settle();
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::printf("    gizmo drag, 50 moves, 200k-point mesh with 20 primvars: %.1f ms each\n", ms / 50);

    // Playback: the points animated, read at times between samples.
    VtVec3fArray moved = points;
    for (GfVec3f& p : moved) p[1] += 1;
    mesh.GetPointsAttr().Set(points, UsdTimeCode(0));
    mesh.GetPointsAttr().Set(moved, UsdTimeCode(100));
    settle();
    const auto play = std::chrono::steady_clock::now();
    for (int i = 1; i < 50; ++i) {
        s.stage->setTime(i + 0.5);
        QThread::msleep(55);
        settle();
    }
    const double total = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - play).count();
    std::printf("    playback, 49 frames between samples: %.1f ms each over the 55 ms wait\n", total / 49 - 55);

    // The read itself: what the row did (the whole array, interpolated), and what it does.
    const UsdAttribute animated = mesh.GetPointsAttr();
    const auto read = std::chrono::steady_clock::now();
    for (int i = 0; i < 100; ++i) {
        VtValue value;
        animated.Get(&value, UsdTimeCode(i + 0.5));
    }
    const double whole = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - read).count() / 100;
    const auto summarise = std::chrono::steady_clock::now();
    for (int i = 0; i < 100; ++i) AttributeBinding::arraySummary(animated, UsdTimeCode(i + 0.5), 3);
    const double summary = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - summarise).count() / 100;
    std::printf("    animated 200k points between samples: %.3f ms read whole, %.3f ms as a summary\n", whole, summary);
}
