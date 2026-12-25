// File > Package Stage... (docs/in-progress/STAGE_PACKAGE.md §6): the scan shown before anything is
// written, a layout that changes where the files go, and the Package button writing a
// package that resolves inside itself; and the same as a .usdz, which fixes the layout
// and names a file. Runs in usdcc_ui_tests.
#include "test_harness.h"

#include "usdcc/ui/settings.h"
#include "usdcc/usd/package_stage_dialog.h"

#include <pxr/usd/usd/stage.h>

#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>

PXR_NAMESPACE_USING_DIRECTIVE
using usdcc::usd::PackageStageDialog;

namespace {
void write(const QString& path, const QByteArray& text) {
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    if (file.open(QIODevice::WriteOnly)) file.write(text);
}

bool hasDest(const usdcc::usd::PackagePlan& plan, const QString& dest) {
    for (const usdcc::usd::PackageFile& file : plan.files) {
        if (file.dest == dest) return true;
    }
    return false;
}
}  // namespace

USDCC_TEST(package_stage_dialog) {
    QTemporaryDir dir;
    const QString project = dir.filePath("project");
    write(project + "/assets/box.usda", "#usda 1.0\n(\n    defaultPrim = \"Box\"\n)\ndef Cube \"Box\"\n{\n}\n");
    write(project + "/shots/shot.usda", "#usda 1.0\ndef Xform \"World\" (\n    references = @../assets/box.usda@\n)\n{\n}\n");
    const UsdStageRefPtr stage = UsdStage::Open((project + "/shots/shot.usda").toStdString());
    if (!stage) return;

    QString opened;
    PackageStageDialog dialog(stage, [&opened](const QString& path) { opened = path; });
    CHECK(QTest::qWaitFor([&]() { return !dialog.isWorking(); }, 10000), "the scan finishes");
    CHECK(dialog.plan().ok() && dialog.plan().stage == "shot.usda", "the stage on top: %s", qPrintable(dialog.plan().stage));
    CHECK(hasDest(dialog.plan(), "resources/assets/box.usda"), "its reference under resources/");
    CHECK(QFileInfo(dialog.destination()).fileName() == "shot_package" &&
              QFileInfo(QDir::fromNativeSeparators(dialog.destination())).path() == QFileInfo(dialog.plan().packageRoot).path(),
          "the package beside the package root by default: %s", qPrintable(dialog.destination()));

    auto* layout = dialog.findChild<QComboBox*>(QStringLiteral("packageLayout"));
    CHECK(layout, "a layout to choose");
    if (!layout) return;
    layout->setCurrentIndex(1);
    CHECK(QTest::qWaitFor([&]() { return !dialog.isWorking(); }, 10000), "it scans again");
    CHECK(dialog.plan().stage == "shots/shot.usda" && hasDest(dialog.plan(), "assets/box.usda"),
          "keep project structure: the files where they are: %s", qPrintable(dialog.plan().stage));
    CHECK(!QFileInfo::exists(QDir::fromNativeSeparators(dialog.destination())), "nothing written yet");

    const QString folder = dir.filePath("delivered");
    dialog.setDestination(folder);
    dialog.startWriting();
    CHECK(QTest::qWaitFor([&]() { return !dialog.isWorking(); }, 10000), "the writing finishes");
    CHECK(dialog.result().ok && QFileInfo::exists(folder + "/shots/shot.usda"), "written: %s", qPrintable(dialog.result().error));
    CHECK(usdcc::usd::checkPackage(folder).isEmpty(), "and it resolves inside itself");
    CHECK(!layout->isEnabled(), "the options are fixed once written");
}

USDCC_TEST(package_stage_dialog_usdz) {
    QTemporaryDir dir;
    const QString project = dir.filePath("project");
    write(project + "/assets/box.usda", "#usda 1.0\n(\n    defaultPrim = \"Box\"\n)\ndef Cube \"Box\"\n{\n}\n");
    write(project + "/shots/shot.usda", "#usda 1.0\ndef Xform \"World\" (\n    references = @../assets/box.usda@\n)\n{\n}\n");
    const UsdStageRefPtr stage = UsdStage::Open((project + "/shots/shot.usda").toStdString());
    if (!stage) return;
    // The choices are remembered: this case starts from a folder that keeps the project's
    // structure, and leaves none behind.
    const auto forget = []() {
        QSettings settings = usdcc::ui::appSettings();
        settings.remove(QStringLiteral("PackageStage/container"));
        settings.remove(QStringLiteral("PackageStage/layout"));
    };
    forget();
    usdcc::ui::appSettings().setValue(QStringLiteral("PackageStage/layout"), 1);

    QString opened;
    PackageStageDialog dialog(stage, [&opened](const QString& path) { opened = path; });
    CHECK(QTest::qWaitFor([&]() { return !dialog.isWorking(); }, 10000), "the scan finishes");
    auto* container = dialog.findChild<QComboBox*>(QStringLiteral("packageContainer"));
    auto* layout = dialog.findChild<QComboBox*>(QStringLiteral("packageLayout"));
    CHECK(container && layout, "a container and a layout to choose");
    if (!container || !layout) return;
    CHECK(container->currentIndex() == 0 && dialog.plan().stage == "shots/shot.usda", "a folder first, the project's structure kept");

    container->setCurrentIndex(1);
    CHECK(QTest::qWaitFor([&]() { return !dialog.isWorking(); }, 10000), "it scans again");
    CHECK(dialog.options().container == usdcc::usd::PackageOptions::Container::Usdz && dialog.plan().stage == "shot.usda",
          "a .usdz has the stage on top: %s", qPrintable(dialog.plan().stage));
    CHECK(!layout->isEnabled() && layout->currentIndex() == 0, "and the layout says so, and can't be changed");
    CHECK(QFileInfo(dialog.destination()).fileName() == "shot.usdz", "the package is a file named after the stage: %s",
          qPrintable(dialog.destination()));

    container->setCurrentIndex(0);
    CHECK(QTest::qWaitFor([&]() { return !dialog.isWorking(); }, 10000), "back to a folder");
    CHECK(layout->isEnabled() && layout->currentIndex() == 1 && QFileInfo(dialog.destination()).fileName() == "shot_package",
          "the folder's layout and name are back: %s", qPrintable(dialog.destination()));

    // A destination that was typed keeps its place, and gets the ending.
    dialog.setDestination(dir.filePath("delivered"));
    container->setCurrentIndex(1);
    CHECK(QTest::qWaitFor([&]() { return !dialog.isWorking(); }, 10000), "a .usdz again");
    const QString usdz = dir.filePath("delivered.usdz");
    CHECK(QDir::fromNativeSeparators(dialog.destination()) == usdz, "the typed name with .usdz: %s", qPrintable(dialog.destination()));
    dialog.startWriting();
    CHECK(QTest::qWaitFor([&]() { return !dialog.isWorking(); }, 10000), "the writing finishes");
    CHECK(dialog.result().ok && QFileInfo(usdz).isFile() && dialog.result().stage == usdz, "written: %s",
          qPrintable(dialog.result().error));
    CHECK(usdcc::usd::checkPackage(usdz).isEmpty(), "and it resolves inside itself");
    CHECK(!container->isEnabled(), "the options are fixed once written");
    forget();
}
