// Autodesk's Hydra Viewport Toolbox is in the build, and its run-time files are found
// (docs/in-progress/HYDRA_VIEWPORT_TOOLBOX.md §6 "How it is built").
#include "test_harness.h"

#include "usdcc/usd/hvt_resources.h"

#include <QDir>
#include <QFileInfo>

USDCC_TEST(hvt_resources_found) {
    const QString folder = usdcc::usd::hvtResourceFolder();
    CHECK(!folder.isEmpty(), "HVT's resource folder is found");
    // The outline, SSAO and FXAA shaders: what the viewport would use first.
    for (const char* shader : {"outlinePrimIds.glslfx", "ssao.glslfx", "fxaa.glslfx"}) {
        const QString path = QDir(folder).filePath(QStringLiteral("shaders/") + QString::fromLatin1(shader));
        CHECK(QFileInfo(path).isFile(), "%s is in it", qPrintable(path));
    }
    // Calls into the library: it is linked, and takes the folder.
    CHECK(usdcc::usd::useHvtResources(), "HVT is pointed at it");
}
