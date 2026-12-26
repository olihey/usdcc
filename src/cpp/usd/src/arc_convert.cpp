#include "usdcc/usd/arc_convert.h"

#include "usdcc/core/log.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/usd/undo_manager.h"

#include <QAction>
#include <QCoreApplication>
#include <QMenu>
#include <QMessageBox>
#include <QStringList>

#include <algorithm>
#include <utility>

namespace usdcc::usd::arc_convert {

namespace {
using usdcc::core::qs;

QString tr(const char* text) { return QCoreApplication::translate("usdcc::usd::arc_convert", text); }

bool convertible(const StageRefPtr& stage, const std::vector<prim_actions::PrimArc>& arcs) {
    return std::any_of(arcs.begin(), arcs.end(), [&stage](const prim_actions::PrimArc& each) {
        return prim_actions::whyNotConvertArc(stage, each.prim, each.arc).isEmpty();
    });
}
}  // namespace

bool convertAsking(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path, const ArcInfo& arc,
                   QWidget* dialogParent) {
    if (!prim_actions::whyNotConvertArc(stage, path, arc).isEmpty()) return false;
    const std::vector<std::string> keys = prim_actions::arcCustomDataKeys(stage, path, arc);
    if (!keys.empty()) {
        QStringList names;
        for (const std::string& key : keys) names << qs(key);
        const QString text = tr("A payload can't carry custom data. Changing this reference to a payload loses: %1.")
                                 .arg(names.join(QStringLiteral(", ")));
        QMessageBox box(QMessageBox::Question, tr("Change to Payload"), text, QMessageBox::Yes | QMessageBox::Cancel, dialogParent);
        box.button(QMessageBox::Yes)->setText(tr("Change"));
        box.setDefaultButton(QMessageBox::Cancel);
        if (box.exec() != QMessageBox::Yes) return false;
    }
    return prim_actions::convertArc(undo, stage, path, arc);
}

prim_actions::ArcConversion convertReporting(UndoManager& undo, const StageRefPtr& stage,
                                             const std::vector<prim_actions::PrimArc>& arcs) {
    if (arcs.empty()) return {};
    const ArcInfo::Type from = arcs.front().arc.type;
    const prim_actions::ArcConversion result = prim_actions::convertArcs(undo, stage, arcs);
    const bool warned = result.converted == 0 || result.customData > 0 || result.otherLayers > 0;
    const QString title = from == ArcInfo::Type::Reference ? tr("Converted to payloads") : tr("Converted to references");
    const core::ToastRequest toast{.kind = warned ? core::ToastKind::Warning : core::ToastKind::Success,
                                   .title = title.toStdString()};
    USDCC_LOG_TOAST_AS(warned ? core::LogLevel::Warning : core::LogLevel::Info, "usdcc.stage", toast, "{}",
                       result.summary(from).toStdString());
    return result;
}

QAction* addEntry(QMenu* menu, QObject* context, UndoManager* undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path,
                  const ArcInfo& arc, QWidget* dialogParent) {
    if (arc.type != ArcInfo::Type::Reference && arc.type != ArcInfo::Type::Payload) return nullptr;
    const QString label = arc.type == ArcInfo::Type::Reference ? tr("Change to Payload") : tr("Change to Reference");
    QAction* action = menu->addAction(label, context, [context, undo, stage, path, arc, dialogParent]() {
        // Queued: the conversion rebuilds what shows the arc, this menu's button included.
        QMetaObject::invokeMethod(
            context,
            [undo, stage, path, arc, dialogParent]() {
                if (undo) convertAsking(*undo, stage, path, arc, dialogParent);
            },
            Qt::QueuedConnection);
    });
    const QString why = undo ? prim_actions::whyNotConvertArc(stage, path, arc) : tr("There's no undo here");
    action->setEnabled(why.isEmpty());
    if (!why.isEmpty()) {
        action->setToolTip(why);
        menu->setToolTipsVisible(true);
    }
    return action;
}

void addBulkEntries(QMenu* menu, QObject* context, UndoManager* undo, const StageRefPtr& stage,
                    std::function<std::vector<prim_actions::PrimArc>(ArcInfo::Type)> arcs) {
    if (!arcs) return;
    for (const ArcInfo::Type from : {ArcInfo::Type::Reference, ArcInfo::Type::Payload}) {
        const QString label =
            from == ArcInfo::Type::Reference ? tr("Convert References to Payloads") : tr("Convert Payloads to References");
        QAction* action = menu->addAction(label, context, [undo, stage, arcs, from]() {
            if (undo) convertReporting(*undo, stage, arcs(from));
        });
        const std::vector<prim_actions::PrimArc> found = arcs(from);
        const bool any = undo && convertible(stage, found);
        action->setEnabled(any);
        if (!any) {
            action->setToolTip(found.empty() ? (from == ArcInfo::Type::Reference ? tr("There's no reference to convert")
                                                                                 : tr("There's no payload to convert"))
                                             : tr("They're written in another layer, or inside another arc"));
            menu->setToolTipsVisible(true);
        }
    }
}

}  // namespace usdcc::usd::arc_convert
