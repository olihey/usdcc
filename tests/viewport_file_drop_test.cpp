// Files dropped onto a viewport (docs/done/FILE_DROP.md §3): the native window answers the
// drag events itself, as a copy, says beside the cursor what the drop will do, and the drop
// makes a prim under the default prim at the point under the cursor. Runs in
// usdcc_ui_tests (offscreen), where there's no Hydra to pick with: every drop here misses
// the scene and lands on the ground. That the system's drag reaches the window at all
// isn't something a test can show.
#include "test_harness.h"

#include "usdcc/tools/tool_set.h"
#include "usdcc/ui/scale_controller.h"
#include "usdcc/usd/file_drop.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/viewport_hud.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <pxr/base/gf/frustum.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/xformable.h>
#include <pxr/usd/usdMedia/spatialAudio.h>
#include <pxr/usd/usdMedia/tokens.h>

#include <QApplication>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFont>
#include <QMimeData>
#include <QTemporaryDir>
#include <QUndoStack>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <memory>

using usdcc::usd::buildViewportHud;
using usdcc::usd::HudInput;
using usdcc::usd::HudLayout;
using usdcc::usd::HudText;
using usdcc::usd::HydraViewportWindow;
using usdcc::usd::StageManager;
using usdcc::usd::StageRefPtr;
using usdcc::usd::UndoManager;
using usdcc::usd::ViewportViewPanel;
namespace file_drop = usdcc::usd::file_drop;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {
void settle() {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 60) QApplication::processEvents();
}

const HudText* badgeWith(const HudLayout& layout, const QString& part) {
    for (const HudText& text : layout.texts) {
        if (text.badge && text.text.contains(part)) return &text;
    }
    return nullptr;
}
}  // namespace

USDCC_TEST(viewport_takes_dropped_files) {
    QTemporaryDir files;
    const QString chair = files.filePath(QStringLiteral("chair.usda"));
    {
        std::ofstream out(chair.toStdString());
        out << "#usda 1.0\n(\n    defaultPrim = \"Chair\"\n)\n\ndef Xform \"Chair\"\n{\n    def Cube \"Seat\"\n    {\n    }\n}\n";
    }
    // A controller of its own: without one the panel makes one that outlives this test,
    // and every later test in the process reads its scale.
    QTemporaryDir settings;
    const usdcc::ui::UiScaleController scale{*static_cast<QApplication*>(QCoreApplication::instance()),
                                             settings.filePath(QStringLiteral("ui.ini"))};
    StageManager stages;
    auto toolSet = std::make_shared<usdcc::tools::ToolSet>();
    auto undo = std::make_shared<UndoManager>();
    const StageRefPtr stage = stages.createStage();
    const StageRefPtr other = stages.createStage();
    stages.setCurrentStage(other);
    const UsdStageRefPtr& usd = stage->usdStage();
    usd->DefinePrim(SdfPath("/World"), TfToken("Xform"));
    usd->SetDefaultPrim(usd->GetPrimAtPath(SdfPath("/World")));
    auto panel = std::make_unique<ViewportViewPanel>(&stages, stage, toolSet, undo);
    HydraViewportWindow* window = panel->hydraWindow();
    window->setGeometry(0, 0, 400, 300);
    settle();  // whatever size the panel gives its window, it has it now
    const double width = std::max(1, window->width());
    const double height = std::max(1, window->height());

    QMimeData data;
    data.setUrls({QUrl::fromLocalFile(chair)});
    // Below the middle: the default camera looks down at the ground there.
    const QPoint at(int(width / 2.0), int(height * 0.75));
    const Qt::DropActions offered = Qt::CopyAction | Qt::MoveAction;

    // Where that is: no Hydra here, so the ground under the cursor.
    const GfRay ray = window->frustum().ComputePickRay(GfVec2d(2.0 * at.x() / width - 1.0, 1.0 - 2.0 * at.y() / height));
    const GfVec3d ground = file_drop::dropPoint(std::nullopt, ray, UsdGeomGetStageUpAxis(usd));
    CHECK(ground != GfVec3d(0.0), "the camera sees the ground there");

    QDragEnterEvent enter(at, offered, &data, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(window, &enter);
    CHECK(enter.isAccepted() && enter.dropAction() == Qt::CopyAction, "the window takes files, as a copy");
    HudInput input = window->hudInput();
    CHECK(input.dropNote.startsWith(QStringLiteral("Reference \"chair.usda\" → /World  at (")) && !input.dropRefused, "%s",
          qPrintable(input.dropNote));
    CHECK(input.dropMarker && QRectF(0, 0, width, height).contains(*input.dropMarker), "and marks where it lands");
    if (input.dropMarker) {
        CHECK(std::abs(input.dropMarker->x() - at.x()) < 1.0 && std::abs(input.dropMarker->y() - at.y()) < 1.0,
              "under the cursor: %g, %g", input.dropMarker->x(), input.dropMarker->y());
    }

    QDragMoveEvent shifted(at, offered, &data, Qt::LeftButton, Qt::ShiftModifier);
    QCoreApplication::sendEvent(window, &shifted);
    CHECK(shifted.isAccepted() && window->hudInput().dropNote.startsWith(QStringLiteral("Payload \"chair.usda\"")),
          "Shift held says payload: %s", qPrintable(window->hudInput().dropNote));

    QDragLeaveEvent leave;
    QCoreApplication::sendEvent(window, &leave);
    CHECK(window->hudInput().dropNote.isEmpty() && !window->hudInput().dropMarker, "leaving clears the note");

    // What it doesn't take, and what it refuses.
    QMimeData text;
    text.setText(QStringLiteral("not a file"));
    QDragEnterEvent enterText(at, offered, &text, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(window, &enterText);
    CHECK(!enterText.isAccepted() && window->hudInput().dropNote.isEmpty(), "text isn't a file");
    QMimeData image;
    image.setUrls({QUrl::fromLocalFile(files.filePath(QStringLiteral("wood.png")))});
    QDragEnterEvent enterImage(at, offered, &image, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(window, &enterImage);
    input = window->hudInput();
    CHECK(!enterImage.isAccepted() && input.dropRefused && input.dropNote.contains(QStringLiteral("wood.png")),
          "an image is refused, with why: %s", qPrintable(input.dropNote));
    QDropEvent dropImage(at, offered, &image, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(window, &dropImage);
    settle();
    CHECK(!dropImage.isAccepted() && undo->stack(stage)->count() == 0, "and its drop does nothing");

    // The drop: a payload with Shift, under the default prim, on the ground under the cursor.
    QDropEvent drop(at, offered, &data, Qt::LeftButton, Qt::ShiftModifier);
    QCoreApplication::sendEvent(window, &drop);
    CHECK(drop.isAccepted() && drop.dropAction() == Qt::CopyAction, "the drop is a copy");
    CHECK(window->hudInput().dropNote.isEmpty(), "the note is gone");
    CHECK(!usd->GetPrimAtPath(SdfPath("/World/chair")), "nothing's changed inside the window's drop");
    settle();
    const UsdPrim prim = usd->GetPrimAtPath(SdfPath("/World/chair"));
    CHECK(prim && prim.HasAuthoredPayloads() && usd->GetPrimAtPath(SdfPath("/World/chair/Seat")), "then the file comes in");
    if (!prim) return;
    const GfVec3d where = UsdGeomXformable(prim).ComputeLocalToWorldTransform(UsdTimeCode::Default()).ExtractTranslation();
    CHECK((where - ground).GetLength() < 1e-6, "at the point under the cursor: %g %g %g, not %g %g %g", where[0], where[1], where[2],
          ground[0], ground[1], ground[2]);
    CHECK(stages.selectedPaths(stage) == std::vector<SdfPath>{SdfPath("/World/chair")}, "selected");
    CHECK(stages.currentStage() == stage, "and the viewport's stage is the current one");
    CHECK(undo->stack(stage)->count() == 1 && undo->stack(stage)->undoText() == QStringLiteral("Payload chair"), "one step: %s",
          qPrintable(undo->stack(stage)->undoText()));
    undo->stack(stage)->undo();
    CHECK(!usd->GetPrimAtPath(SdfPath("/World/chair")), "undone");

    // A sound: heard from that point.
    QMimeData song;
    song.setUrls({QUrl::fromLocalFile(files.filePath(QStringLiteral("song.wav")))});
    QDropEvent dropSong(at, offered, &song, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(window, &dropSong);
    settle();
    const UsdMediaSpatialAudio sound(usd->GetPrimAtPath(SdfPath("/World/song")));
    TfToken mode;
    CHECK(sound && sound.GetAuralModeAttr().Get(&mode) && mode == UsdMediaTokens->spatial, "a sound comes in too");
    if (!sound) return;
    const GfVec3d from = sound.ComputeLocalToWorldTransform(UsdTimeCode::Default()).ExtractTranslation();
    CHECK((from - ground).GetLength() < 1e-6, "at the point: %g %g %g", from[0], from[1], from[2]);
}

// The HUD's part: the note beside the cursor in place of a rollover, with the HUD's text
// off too, and the marker.
USDCC_TEST(viewport_hud_drop_note) {
    const QFont font = QApplication::font();
    HudInput input;
    // Wide enough for the note beside the cursor in any font: one that doesn't fit there
    // is moved back inside.
    input.size = QSizeF(4000, 3000);
    input.hasStage = true;
    input.cursor = QPointF(300, 200);
    input.rollover = QStringLiteral("/World/Box · Mesh");
    input.dropNote = QStringLiteral("Reference \"chair.usd\" → /World  at (1.2, 0, 3.4)");
    input.dropMarker = QPointF(310, 240);

    HudLayout layout = buildViewportHud(input, font);
    const HudText* note = badgeWith(layout, QStringLiteral("chair.usd"));
    CHECK(note != nullptr, "the note is a badge");
    CHECK(note && note->rect.left() > input.cursor.x() && note->rect.top() > input.cursor.y(), "beside the cursor: %g, %g, %g wide",
          note ? note->rect.left() : 0.0, note ? note->rect.top() : 0.0, note ? note->rect.width() : 0.0);
    CHECK(!badgeWith(layout, QStringLiteral("/World/Box")), "in place of the rollover");
    CHECK(layout.dropMarker && *layout.dropMarker == QPointF(310, 240) && !layout.isEmpty(), "with the marker");

    input.dropRefused = true;
    input.dropNote = QStringLiteral("Can't create in /World: it's part of an instance");
    const HudLayout refused = buildViewportHud(input, font);
    const HudText* why = badgeWith(refused, QStringLiteral("instance"));
    CHECK(why && note && why->color != note->color, "a refusal is in another color");

    // With the HUD's text switched off, and in an empty viewport: still said.
    input.hudOn = false;
    layout = buildViewportHud(input, font);
    CHECK(layout.texts.size() == 1 && badgeWith(layout, QStringLiteral("instance")), "the note alone with the HUD off: %d texts",
          static_cast<int>(layout.texts.size()));
    input.hudOn = true;
    input.hasStage = false;
    layout = buildViewportHud(input, font);
    CHECK(badgeWith(layout, QStringLiteral("instance")), "and over an empty viewport");

    // Without a drag there's neither.
    input.dropNote.clear();
    input.dropMarker.reset();
    input.hasStage = true;
    layout = buildViewportHud(input, font);
    CHECK(!layout.dropMarker && badgeWith(layout, QStringLiteral("/World/Box")), "the rollover is back");
}
