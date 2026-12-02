#include "usdcc/usd/preview_stage.h"

#include "usdcc/core/log.h"
#include "usdcc/core/worker.h"
#include "usdcc/usd/stage_manager.h"

#include <pxr/usd/sdf/fileFormat.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>

#include <QCoreApplication>
#include <QFileInfo>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace usdcc::usd {

namespace {
constexpr auto kPreviewProperty = "usdccPreviewWindow";
}  // namespace

bool canPreviewUsda(const QString& path) {
    const std::string file = path.toStdString();
    return PXR_NS::SdfLayer::Find(file) || PXR_NS::SdfFileFormat::FindByExtension(file);
}

void loadPreviewStage(const QString& path, QObject* context, PreviewStageLoaded done) {
    // As in StageOpener. Should `context` go first, what was opened is dropped.
    struct Result {
        PXR_NS::UsdStageRefPtr stage;
        std::vector<std::string> errors;
    };
    const std::string identifier = path.toStdString();
    usdcc::core::runOnWorker(
        context, {.category = "usdcc.usd", .what = "Opening a stage to preview"},
        [identifier]() {
            Result result;
            result.stage = StageManager::loadUsdStage(identifier, &result.errors, PXR_NS::UsdStage::LoadNone);
            return result;
        },
        [done = std::move(done)](const std::optional<Result>& result) {
            // Not registered anywhere: it's its owner's alone.
            if (!result) return done(nullptr, QObject::tr("It couldn't be opened (the log says why)."));
            done(result->stage ? std::make_shared<Stage>(result->stage) : nullptr,
                 result->errors.empty() ? QString() : QString::fromStdString(result->errors.front()));
        });
}

void setUpPreviewWindow(QDialog* dialog) {
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowFlags(dialog->windowFlags() | Qt::WindowMinMaxButtonsHint | Qt::WindowCloseButtonHint);
    dialog->setProperty(kPreviewProperty, true);
}

QWidget* previewOwner(QWidget* parent) {
    QWidget* owner = parent ? parent->window() : nullptr;
    while (owner && owner->property(kPreviewProperty).toBool()) {
        owner = owner->parentWidget() ? owner->parentWidget()->window() : nullptr;
    }
    return owner;
}

QString previewFileKey(const QString& path) {
    const QFileInfo info(path);
    const QString canonical = info.exists() ? info.canonicalFilePath() : path;
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)  // case-insensitive file systems, by default
    return canonical.toLower();
#else
    return canonical;
#endif
}

}  // namespace usdcc::usd
