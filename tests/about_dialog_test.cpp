// Help > About usdcc (docs/RELEASE.md §3): what it shows for a release and a
// development build, and what Copy puts on the clipboard. Runs in
// usdcc_ui_tests (offscreen).
#include "test_harness.h"

#include "usdcc/core/build_features.h"
#include "usdcc/core/version.h"
#include "usdcc/ui/about_dialog.h"
#include "usdcc/ui/scale_controller.h"

#include <QApplication>
#include <QClipboard>
#include <QLabel>
#include <QPushButton>
#include <QTemporaryDir>

using usdcc::ui::AboutDialog;

namespace {
QStringList labels(const QWidget& widget) {
    QStringList texts;
    for (const QLabel* label : widget.findChildren<QLabel*>()) texts << label->text();
    return texts;
}
}  // namespace

USDCC_TEST(about_dialog) {
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       settings.filePath(QStringLiteral("ui.ini")));

    const AboutDialog::Info current = AboutDialog::currentBuild();
    CHECK(current.version == QString::fromUtf8(usdcc::core::version()), "the build's version: %s",
          qPrintable(current.version));
    CHECK(current.release == usdcc::core::isReleaseBuild() && current.commit == usdcc::core::commit(),
          "and whether it's a release, and its commit");
    CHECK(!current.components.isEmpty() && current.components.front().name == "Qt" &&
              current.components.front().version == qVersion(),
          "and the Qt it runs with");

    AboutDialog::Info info;
    info.version = QStringLiteral("0.2.0+5.3b70ef2");
    info.commit = QStringLiteral("3b70ef2");
    info.buildDate = QStringLiteral("2026-11-06");
    info.components = {{QStringLiteral("OpenUSD"), QStringLiteral("0.26.8")}, {QStringLiteral("Qt"), QStringLiteral("6.11.1")}};
    {
        AboutDialog dialog(info);
        const QStringList shown = labels(dialog);
        CHECK(shown.contains("0.2.0+5.3b70ef2") && shown.contains("Development build"),
              "a development build says so: %s", qPrintable(shown.join(" | ")));
        CHECK(shown.filter("/commit/3b70ef2").size() == 1, "the commit links to GitHub");
        CHECK(shown.contains("0.26.8") && shown.contains("2026-11-06"), "the components and the date");
        CHECK(dialog.text() ==
                  "usdcc 0.2.0+5.3b70ef2 (development build)\nCommit: 3b70ef2\nBuilt: 2026-11-06\n"
                  "OpenUSD: 0.26.8\nQt: 6.11.1",
              "its text: %s", qPrintable(dialog.text()));
        dialog.copy();
        CHECK(QGuiApplication::clipboard()->text() == dialog.text(), "Copy puts it on the clipboard");
        QPushButton* copy = nullptr;
        for (QPushButton* button : dialog.findChildren<QPushButton*>()) {
            if (button->text() == "Copied") copy = button;
        }
        CHECK(copy, "and says so");
    }

    // The studio configs (docs/done/STUDIO_CONFIG.md §10): each with where it's from and its state.
    {
        AboutDialog::Info withStudio = info;
        withStudio.studioConfigs = {
            {QStringLiteral("Studio A"), QStringLiteral("//nas/usdcc/studio.json"), QStringLiteral("In use (USDCC_STUDIO_CONFIG)"),
             QStringLiteral("Ask <pipeline>."), QStringLiteral("https://wiki.studio-a.example/usdcc")},
            {QStringLiteral("show"), QStringLiteral("https://studio-a.example/show.json"),
             QStringLiteral("Not used: it can't be reached (included by Studio A)"), QString(), QString()}};
        AboutDialog dialog(withStudio);
        const QStringList shown = labels(dialog);
        CHECK(shown.contains("Studio configs") && shown.contains("Studio A") && shown.contains("show"), "the studio configs are listed");
        CHECK(shown.filter("Ask &lt;pipeline&gt;.").size() == 1 && shown.filter("href=\"https://wiki.studio-a.example/usdcc\"").size() == 1,
              "a config's own line as plain text, and its link: %s", qPrintable(shown.join(" | ")));
        CHECK(dialog.text().endsWith("Studio configs:\n  Studio A: //nas/usdcc/studio.json, In use (USDCC_STUDIO_CONFIG)\n"
                                     "  show: https://studio-a.example/show.json, Not used: it can't be reached (included by Studio A)"),
              "and in the text: %s", qPrintable(dialog.text()));
        CHECK(!labels(AboutDialog(info)).contains("Studio configs"), "with none, nothing is said of them");
    }

    info.version = QStringLiteral("0.2.0");
    info.release = true;
    info.commit.clear();
    AboutDialog release(info);
    CHECK(!labels(release).contains("Development build"), "a release doesn't say it's a development build");
    CHECK(release.text().startsWith("usdcc 0.2.0\nBuilt: "), "nor does its text, and no commit without one: %s",
          qPrintable(release.text()));

    // The features the build has (docs/in-progress/BUILD_OPTIONS.md §5): rows under the components,
    // and in the text.
    CHECK(current.features.size() == int(usdcc::core::buildFeatures().size()) && !current.features.isEmpty(),
          "the build's features: %d", int(current.features.size()));
    info.features = {{QStringLiteral("Viewport Broadcast"), true}, {QStringLiteral("Remote support"), false}};
    AboutDialog withFeatures(info);
    const QStringList shown = labels(withFeatures);
    CHECK(shown.contains("Features") && shown.contains("Included") && shown.contains("Left out of this build"),
          "each feature says whether it's there: %s", qPrintable(shown.join(" | ")));
    CHECK(withFeatures.text().endsWith("Features:\n  Viewport Broadcast: Included\n  Remote support: Left out of this build"),
          "and the text says the same: %s", qPrintable(withFeatures.text()));
}
