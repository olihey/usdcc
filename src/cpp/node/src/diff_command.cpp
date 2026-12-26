// usdcc_node diff (docs/in-progress/STAGE_DIFF.md §5): what is different between two stages, then
// exits: 0 the same, 1 different, 2 it couldn't run.

#include "usdcc/node/node.h"

#include "usdcc/core/qt_text.h"
#include "usdcc/usd/asset_servers.h"
#include "usdcc/usd/stage_diff.h"

#include <pxr/usd/usd/stage.h>

#include <QFileInfo>

#include <string>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::node {

namespace {
using namespace usdcc::usd::diff;
using usdcc::core::qs;

int usage(const QString& why) {
    printError(QStringLiteral("diff: ") + why);
    return kExitUsage;
}
}  // namespace

int runDiff(const QCommandLineParser& parser) {
    const QStringList positional = parser.positionalArguments();
    if (positional.size() < 3) return usage(QStringLiteral("which stages? usdcc_node diff <a> <b> (--help)."));
    if (positional.size() > 3) return usage(QStringLiteral("two stages, no more."));
    usdcc::usd::diff::Options options;
    options.layers = parser.isSet(QStringLiteral("layers"));
    options.instances = parser.isSet(QStringLiteral("instances"));
    if (parser.isSet(QStringLiteral("tolerance"))) {
        bool ok = false;
        options.tolerance = parser.value(QStringLiteral("tolerance")).toDouble(&ok);
        if (!ok || options.tolerance < 0.0) return usage(QStringLiteral("--tolerance is a number, 0 or more (1e-6)."));
    }

    const std::string assetEnvironment = parser.value(QStringLiteral("asset-env")).toStdString();
    if (parser.isSet(QStringLiteral("asset-env")) && !usdcc::usd::hasAssetEnvironment(assetEnvironment)) {
        return usage(QStringLiteral("the configuration has no asset environment '%1'.").arg(qs(assetEnvironment)));
    }
    // Comparing layers needs no payloads.
    const UsdStage::InitialLoadSet load =
        options.layers || parser.isSet(QStringLiteral("no-payloads")) ? UsdStage::LoadNone : UsdStage::LoadAll;
    auto open = [&](const QString& given) -> UsdStageRefPtr {
        const std::string identifier =
            QFileInfo::exists(given) ? QFileInfo(given).absoluteFilePath().toStdString() : given.toStdString();
        return UsdStage::Open(identifier, usdcc::usd::stageResolverContext(identifier, assetEnvironment), load);
    };
    const QString nameA = positional.at(1);
    const QString nameB = positional.at(2);
    const UsdStageRefPtr a = open(nameA);
    if (!a) return usage(QStringLiteral("couldn't open the stage %1.").arg(nameA));
    const UsdStageRefPtr b = open(nameB);
    if (!b) return usage(QStringLiteral("couldn't open the stage %1.").arg(nameB));

    const bool asJson = parser.isSet(QStringLiteral("json"));
    const bool brief = parser.isSet(QStringLiteral("brief"));
    if (asJson) printLine(qs(jsonStart(options.layers ? "layers" : "stage", nameA.toStdString(), nameB.toStdString())));

    // Brief: only whether they differ, so the first change is enough.
    if (brief) options.maxChanges = 1;
    StageDiff diff(a, b, options);
    while (diff.step(200.0)) {
    }
    if (!brief) {
        for (const Change& change : diff.changes()) printLine(qs(asJson ? jsonLine(change) : textLine(change)));
    }

    Summary summary = diff.summary();
    if (brief) summary.truncated = false;  // stopping early is what was asked
    if (asJson) {
        if (brief) {
            printLine(qs(std::string("{\"event\":\"done\",\"different\":") + (summary.different() ? "true" : "false") + "}"));
        } else {
            printLine(qs(jsonDone(summary)));
        }
    } else if (brief) {
        printLine(summary.different() ? QStringLiteral("%1 and %2 differ").arg(nameA, nameB)
                                      : QStringLiteral("no differences (%1, %2)").arg(nameA, nameB));
    } else {
        printLine(qs(summaryLine(summary, nameA.toStdString(), nameB.toStdString())));
    }
    return summary.different() ? kExitFailed : kExitDone;
}

}  // namespace usdcc::node
