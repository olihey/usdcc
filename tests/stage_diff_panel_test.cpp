// The Stage Diff panel (docs/in-progress/STAGE_DIFF.md §6): comparing with an open stage and with a
// file, the tree and its filter, a row's details, selecting prims from rows, going stale after an
// edit, only part of the stage, and B closing. Runs in usdcc_ui_tests (offscreen).
#include "test_harness.h"

#include "usdcc/ui/scale_controller.h"
#include "usdcc/usd/stage_diff_view_panel.h"
#include "usdcc/usd/stage_manager.h"

#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>

#include <QAbstractItemModel>
#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QLabel>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeView>
#include <QTreeWidget>

using usdcc::usd::StageDiffViewPanel;
using usdcc::usd::StageManager;
using usdcc::usd::StageRefPtr;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {
bool waitForCompare(StageDiffViewPanel& panel) {
    QElapsedTimer timer;
    timer.start();
    while (panel.isRunning()) {
        if (timer.elapsed() > 20000) return false;
        QApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    return true;
}

QString writeFile(QTemporaryDir& dir, const QString& name, const QByteArray& usda) {
    const QString path = dir.filePath(name);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return {};
    file.write("#usda 1.0\n" + usda);
    return path;
}

// The rows under `parent`, depth first, by their first column's text.
QStringList rows(const QAbstractItemModel* model, const QModelIndex& parent = {}) {
    QStringList out;
    for (int row = 0; row < model->rowCount(parent); ++row) {
        const QModelIndex index = model->index(row, 0, parent);
        out << index.data().toString();
        out << rows(model, index);
    }
    return out;
}

std::string diffText(const usdcc::usd::diff::Change& change) { return usdcc::usd::diff::textLine(change); }

QModelIndex findRow(const QAbstractItemModel* model, const QString& text, const QModelIndex& parent = {}) {
    for (int row = 0; row < model->rowCount(parent); ++row) {
        const QModelIndex index = model->index(row, 0, parent);
        if (index.data().toString() == text) return index;
        if (const QModelIndex below = findRow(model, text, index); below.isValid()) return below;
    }
    return {};
}
}  // namespace

USDCC_TEST(stage_diff_panel) {
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       settings.filePath(QStringLiteral("ui.ini")));
    QTemporaryDir dir;
    const QString pathA = writeFile(dir, QStringLiteral("a.usda"), R"(
def Xform "World" {
    def Cube "Same" {
    }
    def Cube "Edited" {
        double size = 1
    }
    def Cube "Gone" {
        def Sphere "Inside" {
        }
    }
}
)");
    const QString pathB = writeFile(dir, QStringLiteral("b.usda"), R"(
def Xform "World" {
    def Cube "Same" {
    }
    def Cube "Edited" {
        double size = 2
    }
    def Sphere "New" {
    }
}
)");
    // A's file under another name: opening A's own file again would give back A's layer, edits and
    // all (§9.1).
    const QString pathCopy = dir.filePath(QStringLiteral("a_copy.usda"));
    CHECK(QFile::copy(pathA, pathCopy), "copied a.usda");
    StageManager stages;
    const StageRefPtr a = stages.openStage(pathA.toStdString());
    const StageRefPtr b = stages.openStage(pathB.toStdString());
    CHECK(a && b, "both stages open");
    if (!a || !b) return;

    StageDiffViewPanel panel(&stages, a);
    panel.resize(900, 500);
    auto* status = panel.findChild<QLabel*>(QStringLiteral("stageDiffStatus"));
    auto* tree = panel.findChild<QTreeView*>(QStringLiteral("stageDiffTree"));
    auto* details = panel.findChild<QTreeWidget*>(QStringLiteral("stageDiffDetails"));
    auto* added = panel.findChild<QToolButton*>(QStringLiteral("stageDiffAdded"));
    CHECK(status && tree && details && added, "the panel's parts are there");
    if (!status || !tree || !details || !added) return;
    CHECK(status->text().contains("Choose a stage"), "without B it asks for one [%s]", qPrintable(status->text()));

    panel.compareWith(b);
    panel.compare();
    CHECK(waitForCompare(panel), "the comparison ends");
    const auto& summary = panel.summary();
    CHECK(summary.primsAdded == 1 && summary.primsRemoved == 1 && summary.primsChanged == 1 && summary.propertiesChanged == 1,
          "1 added, 1 removed, 1 changed: %zu %zu %zu %zu", summary.primsAdded, summary.primsRemoved, summary.primsChanged,
          summary.propertiesChanged);
    CHECK(status->text().contains("1 prim added, 1 removed, 1 changed"), "the status has the summary [%s]", qPrintable(status->text()));
    const QStringList shown = rows(tree->model());
    CHECK(shown == QStringList({"World", "~ Edited", "- Gone", "+ New"}), "the tree [%s]", qPrintable(shown.join(", ")));

    // A row's changes, and its prim selected in A.
    const QModelIndex edited = findRow(tree->model(), QStringLiteral("~ Edited"));
    tree->setCurrentIndex(edited);
    QApplication::processEvents();
    CHECK(details->topLevelItemCount() == 1 && details->topLevelItem(0)->text(1) == "1" && details->topLevelItem(0)->text(2) == "2",
          "the details: size 1 -> 2 (%d rows)", details->topLevelItemCount());
    const auto selected = stages.selectedPaths(a);
    CHECK(selected.size() == 1 && selected.front() == SdfPath("/World/Edited"), "the prim is selected in A");

    // The filter: without the added prims.
    added->setChecked(false);
    CHECK(rows(tree->model()) == QStringList({"World", "~ Edited", "- Gone"}), "no added [%s]", qPrintable(rows(tree->model()).join(", ")));
    added->setChecked(true);

    // Reports.
    CHECK(panel.reportText().contains("~ /World/Edited.size (double): 1 -> 2"), "the text report [%s]", qPrintable(panel.reportText()));
    const QString startLine = QStringLiteral(R"({"event":"start","format":1,"mode":"stage","a":"a.usda","b":"b.usda"})");
    CHECK(panel.reportJson().startsWith(startLine), "the JSON report [%s]",
          qPrintable(panel.reportJson().left(120)));

    // An edit to A leaves the result stale.
    a->usdStage()->GetPrimAtPath(SdfPath("/World/Same")).CreateAttribute(TfToken("note"), SdfValueTypeNames->String).Set(std::string("x"));
    QApplication::processEvents();
    CHECK(panel.isStale() && status->text().contains("changed since"), "stale after an edit [%s]", qPrintable(status->text()));
    panel.compare();
    CHECK(waitForCompare(panel) && !panel.isStale() && panel.summary().primsChanged == 2, "compared again: %zu changed",
          panel.summary().primsChanged);

    // What changed since A was saved: the edit, as an addition.
    CHECK(panel.compareWithSaved(), "compare with the saved file");
    panel.compare();
    CHECK(waitForCompare(panel) && panel.layers() && panel.changes().size() == 1 &&
              diffText(panel.changes().front()) == "+ /World/Same.note (string)",
          "the unsaved edit [%s]", panel.changes().empty() ? "none" : diffText(panel.changes().front()).c_str());
    CHECK(details->headerItem()->text(1) == "a.usda (saved)" && details->headerItem()->text(2) == "a.usda", "the columns: %s, %s",
          qPrintable(details->headerItem()->text(1)), qPrintable(details->headerItem()->text(2)));
    panel.compareWith(b);
    panel.compare();
    CHECK(waitForCompare(panel) && !panel.layers(), "back to the composed stages");

    // The root layers only: the same, as nothing here is composed from elsewhere.
    panel.setLayers(true);
    panel.compare();
    CHECK(waitForCompare(panel) && panel.summary().primsAdded == 1 && panel.summary().primsRemoved == 1, "layers: %zu added, %zu removed",
          panel.summary().primsAdded, panel.summary().primsRemoved);
    const QString layersMode = QStringLiteral(R"("mode":"layers")");
    CHECK(panel.reportJson().contains(layersMode), "the report says layers");
    panel.setLayers(false);

    // Only a part of the stage.
    panel.setRoot(SdfPath("/World/Edited"));
    panel.compare();
    CHECK(waitForCompare(panel) && panel.changes().size() == 1 && panel.changes().front().path == SdfPath("/World/Edited.size"),
          "only /World/Edited: %zu changes", panel.changes().size());
    panel.setRoot({});

    // A file as B.
    QString error;
    CHECK(!panel.compareWithFile(dir.filePath(QStringLiteral("missing.usda")), &error) && !error.isEmpty(), "a file that isn't there [%s]",
          qPrintable(error));
    CHECK(panel.compareWithFile(pathCopy, &error), "a file: %s", qPrintable(error));
    panel.compare();
    CHECK(waitForCompare(panel), "compared with the file");
    // A in memory has the note; its file doesn't.
    CHECK(panel.summary().propertiesChanged == 1 && panel.changes().front().path == SdfPath("/World/Same.note"),
          "only the unsaved edit differs: %zu", panel.summary().propertiesChanged);

    // B closing.
    panel.compareWith(b);
    panel.compare();
    CHECK(waitForCompare(panel), "compared with B again");
    stages.closeStage(b);
    QApplication::processEvents();
    CHECK(panel.changes().empty() && status->text().contains("b.usda was closed"), "B closed [%s]", qPrintable(status->text()));
}
