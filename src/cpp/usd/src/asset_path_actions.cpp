#include "usdcc/usd/asset_path_actions.h"

#include "usdcc/core/log.h"
#include "usdcc/usd/asset_servers.h"
#include "usdcc/usd/share/live_layers.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/base/tf/pathUtils.h>
#include <pxr/usd/sdf/layerUtils.h>
#include <pxr/usd/sdf/payload.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/reference.h>
#include <pxr/usd/usdUtils/dependencies.h>

#include <QAction>
#include <QCoreApplication>
#include <QMenu>
#include <QMessageBox>
#include <QMetaObject>
#include <QPointer>

#include <algorithm>
#include <cctype>
#include <exception>
#include <map>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::usd {

namespace {

QString tr(const char* text) { return QCoreApplication::translate("usdcc::usd::AssetPathActions", text); }

// A label's last part without "...": what a step and a toast are named.
QString stepName(const QString& label) {
    return label.section(QLatin1Char('/'), -1).remove(QStringLiteral("...")).trimmed();
}

bool hasScheme(const AssetPathAction& action, const std::string& scheme) {
    return action.schemes.empty() || std::find(action.schemes.begin(), action.schemes.end(), scheme) != action.schemes.end();
}

void post(core::LogLevel level, const std::string& owner, const std::string& message, std::optional<core::ToastRequest> toast) {
    core::LogRecord record;
    record.level = level;
    record.source = owner.empty() ? "usdcc" : "plugin:" + owner;
    record.category = "usdcc.assets.actions";
    record.message = message;
    record.toast = std::move(toast);
    core::LogHub::instance().post(std::move(record));
}

// Asks `applies` and `disabled`, which are a plugin's: one that throws is logged and leaves
// the command out.
bool applies(const AssetPathAction& action, const AssetPathContext& context) {
    if (!action.run || !hasScheme(action, context.scheme)) return false;
    if (!action.applies) return true;
    try {
        return action.applies(context);
    } catch (const std::exception& error) {
        post(core::LogLevel::Error, action.owner, action.id + ": applies failed: " + error.what(), std::nullopt);
    } catch (...) {
        post(core::LogLevel::Error, action.owner, action.id + ": applies failed", std::nullopt);
    }
    return false;
}

std::optional<QString> disabledReason(const AssetPathAction& action, const AssetPathContext& context) {
    if (!action.disabled) return std::nullopt;
    try {
        return action.disabled(context);
    } catch (const std::exception& error) {
        return QString::fromStdString(error.what());
    } catch (...) {
        return tr("It can't tell whether it can run here");
    }
}

QString filled(QString text, const AssetPathContext& context) {
    const auto q = [](const std::string& s) { return QString::fromStdString(s); };
    text.replace(QStringLiteral("{name}"), q(context.name()));
    text.replace(QStringLiteral("{path}"), q(context.assetPath));
    text.replace(QStringLiteral("{resolved}"), q(context.resolvedPath.empty() ? context.assetPath : context.resolvedPath));
    text.replace(QStringLiteral("{scheme}"), q(context.scheme));
    text.replace(QStringLiteral("{environment}"), q(context.environment));
    return text;
}

// While one is alive, replace() on the context joins the command's step.
struct Running {
    std::shared_ptr<int> count;
    explicit Running(const AssetPathContext& context) : count(context.running) {
        if (count) ++*count;
    }
    ~Running() {
        if (count) --*count;
    }
    Running(const Running&) = delete;
    Running& operator=(const Running&) = delete;
};

// The same file, as anchored in `layer` and as the Dependencies panel resolved it.
bool sameFile(const SdfLayerHandle& layer, const std::string& written, const std::string& from, const std::string& resolvedFrom) {
    if (written.empty()) return false;
    if (written == from && !TfIsRelativePath(from)) return true;
    const std::string anchored = SdfComputeAssetPathRelativeToLayer(layer, written);
    if (anchored.empty()) return false;
    if (!resolvedFrom.empty()) {
        if (anchored == resolvedFrom || displayAssetPath(anchored) == displayAssetPath(resolvedFrom)) return true;
        if (isLocalAssetPath(anchored) && isLocalAssetPath(resolvedFrom)) {
            std::string a = TfNormPath(TfAbsPath(anchored)), b = TfNormPath(resolvedFrom);
#ifdef _WIN32
            std::transform(a.begin(), a.end(), a.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            std::transform(b.begin(), b.end(), b.begin(), [](unsigned char c) { return char(std::tolower(c)); });
#endif
            if (a == b) return true;
        }
    }
    // Written the same way in the same layer: the same file.
    return written == from && anchored == SdfComputeAssetPathRelativeToLayer(layer, from);
}

}  // namespace

const char* assetPathSiteName(AssetPathSite::Kind kind) {
    switch (kind) {
        case AssetPathSite::Kind::None: return "none";
        case AssetPathSite::Kind::Attribute: return "attribute";
        case AssetPathSite::Kind::Sublayer: return "sublayer";
        case AssetPathSite::Kind::Reference: return "reference";
        case AssetPathSite::Kind::Payload: return "payload";
        case AssetPathSite::Kind::Dependency: return "dependency";
        case AssetPathSite::Kind::Item: return "item";
    }
    return "none";
}

std::string assetPathScheme(const std::string& assetPath) {
    const std::size_t end = assetPath.find("://");
    // A letter, then letters, digits, '+', '-' or '.' (RFC 3986); one letter alone is a drive.
    if (end == std::string::npos || end < 2 || !std::isalpha(static_cast<unsigned char>(assetPath[0]))) return "file";
    std::string scheme;
    scheme.reserve(end);
    for (std::size_t i = 0; i < end; ++i) {
        const unsigned char c = static_cast<unsigned char>(assetPath[i]);
        if (!std::isalnum(c) && c != '+' && c != '-' && c != '.') return "file";
        scheme += char(std::tolower(c));
    }
    return scheme;
}

bool AssetPathContext::replace(const std::string& path) const {
    if (!canReplace()) return false;
    if (running && *running > 0) return replacePath(path);
    return asOneStep(tr("Replace %1").arg(QString::fromStdString(name())), [&]() { return replacePath(path); });
}

std::string AssetPathContext::name() const {
    std::string path = resolvedPath.empty() ? assetPath : resolvedPath;
    // A file inside a package: "bike.usdz[tex.png]" is tex.png.
    if (!path.empty() && path.back() == ']') {
        const std::size_t open = path.rfind('[');
        if (open != std::string::npos) path = path.substr(open + 1, path.size() - open - 2);
    }
    const std::size_t query = path.find_first_of("?#");
    if (query != std::string::npos && path.find("://") != std::string::npos) path.resize(query);
    while (path.size() > 1 && (path.back() == '/' || path.back() == '\\')) path.pop_back();
    const std::size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

AssetPathActions& AssetPathActions::instance() {
    static AssetPathActions actions;
    return actions;
}

void AssetPathActions::add(AssetPathAction action) {
    for (std::string& scheme : action.schemes) {
        std::transform(scheme.begin(), scheme.end(), scheme.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    }
    for (AssetPathAction& each : m_actions) {
        if (each.id == action.id) {
            each = std::move(action);
            return;
        }
    }
    m_actions.push_back(std::move(action));
}

bool AssetPathActions::remove(const std::string& id) {
    const auto it = std::find_if(m_actions.begin(), m_actions.end(), [&id](const AssetPathAction& each) { return each.id == id; });
    if (it == m_actions.end()) return false;
    m_actions.erase(it);
    return true;
}

const AssetPathAction* AssetPathActions::find(const std::string& id) const {
    for (const AssetPathAction& each : m_actions) {
        if (each.id == id) return &each;
    }
    return nullptr;
}

std::vector<const AssetPathAction*> AssetPathActions::applicable(const AssetPathContext& context) const {
    std::vector<const AssetPathAction*> found;
    for (const AssetPathAction& each : m_actions) {
        if (applies(each, context)) found.push_back(&each);
    }
    return found;
}

int addAssetPathActions(QMenu* menu, const AssetPathContext& context) {
    return addAssetPathActions(menu, std::vector<AssetPathContext>{context});
}

int addAssetPathActions(QMenu* menu, const std::vector<AssetPathContext>& contexts) {
    if (!menu || contexts.empty()) return 0;
    // The commands every path has.
    std::vector<const AssetPathAction*> common;
    for (const AssetPathAction& each : AssetPathActions::instance().actions()) {
        const bool everyOne =
            std::all_of(contexts.begin(), contexts.end(), [&each](const AssetPathContext& context) { return applies(each, context); });
        if (everyOne) common.push_back(&each);
    }
    if (common.empty()) return 0;
    const QList<QAction*> before = menu->actions();
    if (!before.isEmpty() && !before.back()->isSeparator()) menu->addSeparator();

    // A plugin with more than three here gets a submenu of its own.
    std::map<std::string, int> perOwner;
    for (const AssetPathAction* each : common) {
        if (!each->owner.empty()) ++perOwner[each->owner];
    }
    std::map<std::string, QMenu*> ownerMenus;
    const QPointer<QWidget> parentWidget = contexts.front().dialogParent;
    for (const AssetPathAction* each : common) {
        QMenu* parent = menu;
        if (!each->owner.empty() && perOwner[each->owner] > 3) {
            QMenu*& own = ownerMenus[each->owner];
            if (!own) own = menu->addMenu(each->ownerName.isEmpty() ? QString::fromStdString(each->owner) : each->ownerName);
            parent = own;
        }
        const QStringList parts = each->label.split(QLatin1Char('/'));
        for (int i = 0; i + 1 < parts.size(); ++i) {
            QMenu* found = nullptr;
            for (QAction* action : parent->actions()) {
                if (action->menu() && action->text() == parts[i]) found = action->menu();
            }
            parent = found ? found : parent->addMenu(parts[i]);
        }
        QAction* action = parent->addAction(parts.back());
        action->setObjectName(QString::fromStdString(each->id));
        for (const AssetPathContext& context : contexts) {
            if (const std::optional<QString> why = disabledReason(*each, context)) {
                action->setEnabled(false);
                action->setToolTip(contexts.size() == 1 ? *why : QStringLiteral("%1: %2").arg(QString::fromStdString(context.name()), *why));
                break;
            }
        }
        const std::string id = each->id;
        QObject::connect(action, &QAction::triggered, menu, [id, contexts, parentWidget]() {
            // Later: what it changes may rebuild the panel the menu belongs to.
            QMetaObject::invokeMethod(
                QCoreApplication::instance(),
                [id, contexts, parentWidget]() mutable {
                    // Found again: the plugin may have reloaded meanwhile.
                    const AssetPathAction* found = AssetPathActions::instance().find(id);
                    if (!found) return;
                    for (AssetPathContext& context : contexts) context.dialogParent = parentWidget.data();
                    runAssetPathAction(*found, contexts);
                },
                Qt::QueuedConnection);
        });
    }
    menu->setToolTipsVisible(true);
    return int(common.size());
}

bool runAssetPathAction(const AssetPathAction& action, const std::vector<AssetPathContext>& contexts) {
    if (contexts.empty() || !action.run) return false;
    const AssetPathContext& first = contexts.front();
    const QString step = stepName(action.label);
    if (!action.confirm.isEmpty()) {
        QString question = filled(action.confirm, first);
        if (contexts.size() > 1) question += QStringLiteral("\n\n") + tr("For %1 files.").arg(contexts.size());
        const bool yes = first.askConfirm ? first.askConfirm(step, question)
                                          : QMessageBox::question(first.dialogParent, step, question,
                                                                  QMessageBox::Yes | QMessageBox::Cancel) == QMessageBox::Yes;
        if (!yes) return false;
    }
    bool failed = false;
    QString failure;
    const auto fail = [&](const char* what) {
        failed = true;
        failure = what && *what ? QString::fromUtf8(what) : tr("It failed");
    };
    const auto body = [&]() {
        for (const AssetPathContext& context : contexts) {
            const Running running(context);
            try {
                action.run(context);
            } catch (const std::exception& error) {
                fail(error.what());
            } catch (...) {
                fail(nullptr);
            }
            if (failed) return false;
        }
        return true;
    };
    bool ok = false;
    try {
        ok = first.asOneStep ? first.asOneStep(step, body) : body();
    } catch (const std::exception& error) {
        if (!failed) fail(error.what());
    }
    if (!failed) return ok;
    if (first.report) {
        first.report(step, failure, true);
    } else {
        core::ToastRequest toast;
        toast.kind = core::ToastKind::Error;
        toast.title = step.toStdString();
        toast.body = failure.toStdString();
        post(core::LogLevel::Error, action.owner, step.toStdString() + " failed: " + failure.toStdString(), toast);
    }
    return false;
}

int rewriteAssetPaths(const std::vector<SdfLayerHandle>& layers, const std::string& from, const std::string& resolvedFrom,
                      const std::string& to) {
    int count = 0;
    for (const SdfLayerHandle& layer : layers) {
        if (!layer) continue;
        UsdUtilsModifyAssetPaths(layer, [&](const std::string& written) {
            if (written == to || !sameFile(layer, written, from, resolvedFrom)) return written;
            ++count;
            return to;
        });
    }
    return count;
}

bool replaceSublayerPath(const SdfLayerHandle& parent, const std::string& from, const std::string& to) {
    if (!parent || from == to) return false;
    std::vector<std::string> paths = parent->GetSubLayerPaths();
    const auto it = std::find(paths.begin(), paths.end(), from);
    if (it == paths.end()) return false;
    // The offsets are a list of their own, by position: they stay.
    *it = to;
    parent->SetSubLayerPaths(paths);
    return true;
}

namespace {
// The first item of `items` naming `from` and `target` at `offset`, set to `to`. Only that one:
// two entries naming the same file are told apart by prim and offset, and a delete is another.
template <class Items>
bool rewriteFirst(Items items, const std::string& from, const SdfPath& target, const SdfLayerOffset& offset, const std::string& to) {
    for (std::size_t i = 0; i < items.size(); ++i) {
        auto item = typename Items::value_type(items[i]);
        if (item.GetAssetPath() != from || item.GetPrimPath() != target || item.GetLayerOffset() != offset) continue;
        item.SetAssetPath(to);
        items[i] = item;
        return true;
    }
    return false;
}

template <class List>
bool rewriteIn(List list, const std::string& part, const std::string& from, const SdfPath& target, const SdfLayerOffset& offset,
               const std::string& to) {
    if (part == "explicit") return rewriteFirst(list.GetExplicitItems(), from, target, offset, to);
    if (part == "prepended") return rewriteFirst(list.GetPrependedItems(), from, target, offset, to);
    if (part == "appended") return rewriteFirst(list.GetAppendedItems(), from, target, offset, to);
    if (part == "added") return rewriteFirst(list.GetAddedItems(), from, target, offset, to);
    return false;
}
}  // namespace

bool replaceArcAssetPath(const SdfLayerHandle& layer, const SdfPath& spec, AssetPathSite::Kind kind, const std::string& part,
                         const std::string& from, const SdfPath& target, const SdfLayerOffset& offset, const std::string& to) {
    if (!layer || from == to || from.empty()) return false;
    const SdfPrimSpecHandle prim = layer->GetPrimAtPath(spec);
    if (!prim) return false;
    if (kind == AssetPathSite::Kind::Reference) return rewriteIn(prim->GetReferenceList(), part, from, target, offset, to);
    if (kind == AssetPathSite::Kind::Payload) return rewriteIn(prim->GetPayloadList(), part, from, target, offset, to);
    return false;
}

bool canRewriteIn(const StageRefPtr& stage, const std::vector<SdfLayerHandle>& layers) {
    if (!stage || layers.empty()) return false;
    const UsdStageRefPtr& usdStage = stage->usdStage();
    const SdfLayerHandleVector stack = usdStage->GetLayerStack(/*includeSessionLayers=*/true);
    const SdfLayerHandle live = share::liveLayerOf(usdStage);
    for (const SdfLayerHandle& layer : layers) {
        if (!layer || !layer->PermissionToEdit()) return false;
        // Inside a referenced file: that would edit the library's file.
        if (std::find(stack.begin(), stack.end(), layer) == stack.end()) return false;
        // While the stage is shared, only its live layer reaches the others.
        if (live && layer != live) return false;
    }
    return true;
}

AssetPathContext stageAssetPathContext(const StageRefPtr& stage, const std::string& assetPath, const std::string& resolvedPath,
                                       const std::string& origin) {
    AssetPathContext context;
    context.assetPath = assetPath;
    context.resolvedPath = displayAssetPath(resolvedPath);
    context.scheme = assetPathScheme(context.resolvedPath.empty() ? assetPath : context.resolvedPath);
    context.origin = origin;
    if (stage) {
        context.stage = stage->usdStage();
        context.environment = stageAssetEnvironment(context.stage);
    }
    return context;
}

std::function<bool(const QString&, const std::function<bool()>&)> stageAssetPathStep(UndoManager* undo, const StageRefPtr& stage,
                                                                                     std::vector<SdfLayerHandle> layers) {
    if (!undo || !stage) return {};
    return [undo = QPointer<UndoManager>(undo), weak = std::weak_ptr<Stage>(stage), layers = std::move(layers)](
               const QString& description, const std::function<bool()>& edit) {
        const StageRefPtr held = weak.lock();
        if (!undo || !held) return false;
        std::vector<SdfLayerHandle> recorded;
        for (const SdfLayerHandle& layer : layers) {
            if (layer && std::find(recorded.begin(), recorded.end(), layer) == recorded.end()) recorded.push_back(layer);
        }
        // And whatever a command writes the usual way.
        const SdfLayerHandle target = held->usdStage()->GetEditTarget().GetLayer();
        if (target && std::find(recorded.begin(), recorded.end(), target) == recorded.end()) recorded.push_back(target);
        return undo->applyAcrossLayers(held, recorded, description, edit);
    };
}

}  // namespace usdcc::usd
