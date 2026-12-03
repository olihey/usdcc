#include "usdcc/scripting/session_controller.h"

#include "usdcc/core/log.h"
#include "usdcc/core/settings.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/core/version.h"
#include "usdcc/scripting/plugin_manager.h"
#include "usdcc/scripting/python_runtime.h"
#include "usdcc/scripting/script_editor_side_panel.h"
#include "usdcc/ui/main_window.h"
#include "usdcc/ui/view_panel.h"
#include "usdcc/ui/view_panel_registry.h"
#include "usdcc/usd/close_stage_dialog.h"
#include "usdcc/usd/layer_actions.h"
#include "usdcc/usd/session_stages.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/stage_names.h"
#include "usdcc/usd/window_preview.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>

#include <DockManager.h>

#include <QApplication>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonDocument>
#include <QMessageBox>
#include <QPointer>
#include <QProgressDialog>
#include <QPushButton>
#include <QSet>

#include <memory>

namespace usdcc::scripting {

namespace {
constexpr const char* kOnStartEmpty = "Empty";
constexpr const char* kOnStartLast = "Last session";

QString fileName(const QString& path) { return QFileInfo(path).fileName(); }

QString listed(const QStringList& items) {
    if (items.size() <= 1) return items.join(QString());
    return QObject::tr("%1 and %2").arg(items.mid(0, items.size() - 1).join(QStringLiteral(", ")), items.last());
}

// A stage of the session, opened on the worker.
struct Opened {
    PXR_NS::UsdStageRefPtr stage;
    std::vector<std::string> errors;
};

Opened openStage(const QJsonObject& state) {
    Opened opened;
    // What opening throws (a file format's or a resolver's code) is a stage that couldn't
    // be opened, as in StageOpener.
    try {
        opened.stage = usdcc::usd::session_stages::open(state, &opened.errors);
    } catch (const std::exception& e) {
        USDCC_LOG_ERROR("usdcc.session", "Opening {} threw an exception: {}",
                        state.value(QStringLiteral("file")).toString().toStdString(), e.what());
        opened.errors.push_back(e.what());
        opened.stage.Reset();
    }
    return opened;
}

QString stageLabel(const QJsonObject& state) {
    const QString file = state.value(QStringLiteral("file")).toString();
    return file.isEmpty() ? QObject::tr("a stage in memory") : fileName(file);
}
}  // namespace

void SessionController::defineSettings() {
    usdcc::core::Settings::instance().define({.key = kOnStartKey,
                                              .category = "Files",
                                              .group = "Sessions",
                                              .label = "On start",
                                              .description = "What the app opens with: nothing, or the session it had "
                                                             "when it was last closed (docs/SESSIONS.md).",
                                              .type = usdcc::core::SettingType::Choice,
                                              .defaultValue = std::string(kOnStartEmpty),
                                              .choices = {kOnStartEmpty, kOnStartLast}});
}

bool SessionController::loadsLastSessionAtStart() {
    auto& settings = usdcc::core::Settings::instance();
    return settings.contains(kOnStartKey) && settings.get<std::string>(kOnStartKey) == kOnStartLast;
}

SessionController::SessionController(const Context& context, const QString& folder, QObject* parent)
    : QObject(parent), m_context(context), m_store(folder) {
    QWidget* window = m_context.window;
    if (window) window->installEventFilter(this);
    m_prompts.saveDespite = [window](const QString& message) {
        QMessageBox box(QMessageBox::Warning, tr("Save Session"), message, QMessageBox::Cancel, window);
        QPushButton* save = box.addButton(tr("Save Session Anyway"), QMessageBox::AcceptRole);
        box.setDefaultButton(save);
        box.exec();
        return box.clickedButton() == save;
    };
    m_prompts.plugins = [window](const QString& message) {
        QMessageBox box(QMessageBox::Question, tr("Load Session"), message, QMessageBox::Cancel, window);
        QPushButton* restart = box.addButton(tr("Restart and Load"), QMessageBox::AcceptRole);
        QPushButton* without = box.addButton(tr("Load Without"), QMessageBox::ActionRole);
        box.setDefaultButton(restart);
        box.exec();
        if (box.clickedButton() == restart) return Prompts::PluginAnswer::RestartAndLoad;
        if (box.clickedButton() == without) return Prompts::PluginAnswer::LoadWithout;
        return Prompts::PluginAnswer::Cancel;
    };
    m_prompts.replaceScripts = [window](const QString& message) {
        return QMessageBox::question(window, tr("Load Session"), message, QMessageBox::Ok | QMessageBox::Cancel,
                                     QMessageBox::Ok) == QMessageBox::Ok;
    };
    m_prompts.locate = [window](const QString& missing) {
        QMessageBox box(QMessageBox::Question, tr("Load Session"),
                        tr("The session's file %1 isn't where it was:\n%2\n\nLocate it, and the files beside it are "
                           "found too.")
                            .arg(fileName(missing), QDir::toNativeSeparators(missing)),
                        QMessageBox::NoButton, window);
        QPushButton* locate = box.addButton(tr("Locate..."), QMessageBox::AcceptRole);
        box.addButton(tr("Skip"), QMessageBox::RejectRole);
        box.setDefaultButton(locate);
        box.exec();
        if (box.clickedButton() != locate) return QString();
        const QString suffix = QFileInfo(missing).suffix();
        return QFileDialog::getOpenFileName(window, tr("Where is %1?").arg(fileName(missing)), QString(),
                                            suffix.isEmpty() ? QString() : tr("%1 (*.%2)").arg(fileName(missing), suffix));
    };
}

// --- Capturing -------------------------------------------------------------------

QJsonArray SessionController::captureStages(std::vector<usdcc::usd::StageRefPtr>* order) const {
    QJsonArray stages;
    const usdcc::usd::StageRefPtr current = m_context.stageManager->currentStage();
    for (const usdcc::usd::StageRefPtr& stage : m_context.stageManager->stages()) {
        QJsonObject state = usdcc::usd::session_stages::capture(*m_context.stageManager, stage);
        if (stage == current) state.insert(QStringLiteral("current"), true);
        stages << state;
        order->push_back(stage);
    }
    return stages;
}

QJsonObject SessionController::capture(const QString& name, const QImage& preview) const {
    QJsonObject json = usdcc::ui::session::create(name);
    json.insert(QStringLiteral("app"), QString::fromLatin1(usdcc::core::version()));

    std::vector<usdcc::usd::StageRefPtr> order;
    json.insert(QStringLiteral("stages"), captureStages(&order));

    if (m_context.plugins) {
        QJsonArray plugins;
        for (const PluginInfo& plugin : m_context.plugins->plugins()) {
            if (plugin.state != PluginState::Active) continue;
            QJsonObject entry;
            entry.insert(QStringLiteral("id"), QString::fromStdString(plugin.manifest.id));
            entry.insert(QStringLiteral("name"), QString::fromStdString(plugin.manifest.name));
            entry.insert(QStringLiteral("version"), QString::fromStdString(plugin.manifest.version));
            // A pack's plugin, by the pack's name (its folder's): one the user removes
            // is then left out of the session quietly.
            if (plugin.pack) entry.insert(QStringLiteral("pack"), usdcc::core::toQString(plugin.manifest.folder.filename()));
            plugins << entry;
        }
        json.insert(QStringLiteral("plugins"), plugins);
    }

    if (m_context.window) {
        QJsonObject layout = m_context.window->layoutState();
        if (m_context.workspace) {
            const QString workspace = m_context.workspace();
            if (!workspace.isEmpty()) layout.insert(QStringLiteral("workspace"), workspace);
        }
        json.insert(QStringLiteral("layout"), layout);
        QJsonArray panels;
        for (ads::CDockWidget* dock : m_context.window->dockManager()->dockWidgetsMap()) {
            auto* panel = qobject_cast<usdcc::ui::ViewPanel*>(dock);
            if (!panel) continue;
            const QString type = panel->property(usdcc::ui::ViewPanelRegistry::kTypeProperty).toString();
            if (type.isEmpty()) continue;
            // A closed one would come back hidden every time; the app's own are kept.
            if (panel->isClosed() && !m_context.fixedPanels.contains(panel->objectName())) continue;
            QJsonObject entry;
            entry.insert(QStringLiteral("type"), type);
            entry.insert(QStringLiteral("name"), panel->objectName());
            const auto shown = std::find(order.begin(), order.end(), panel->currentStage());
            entry.insert(QStringLiteral("stage"), shown == order.end() ? -1 : int(shown - order.begin()));
            entry.insert(QStringLiteral("optionsPinned"), panel->isOptionsPinned());
            // Following the current stage (docs/WORKSPACES.md §3.5.4).
            if (panel->followsCurrentStage()) entry.insert(QStringLiteral("follows"), true);
            const QJsonObject state = panel->saveSessionState();
            if (!state.isEmpty()) entry.insert(QStringLiteral("state"), state);
            panels << entry;
        }
        json.insert(QStringLiteral("panels"), panels);
    }

    if (m_context.scriptEditor) json.insert(QStringLiteral("scriptEditor"), m_context.scriptEditor->sessionTabs());

    if (m_context.python && m_context.python->isAvailable()) {
        const auto data = m_context.python->evaluate("__import__('usdcc.app', fromlist=['app'])._session_save_data()");
        const QJsonDocument document = data ? QJsonDocument::fromJson(QByteArray::fromStdString(*data)) : QJsonDocument();
        if (document.isObject() && !document.object().isEmpty()) json.insert(QStringLiteral("pluginData"), document.object());
    }

    usdcc::ui::session::setPreview(json, usdcc::ui::session::scaledPreview(preview));
    return json;
}

QImage SessionController::takePreview() const {
    return m_context.window ? usdcc::usd::captureWindowPreview(m_context.window) : QImage();
}

QString SessionController::saveWarning() const {
    // A stage in memory is kept whole, as its text; a file's edits aren't.
    QStringList unsaved;
    const std::vector<std::string> names = usdcc::usd::shortStageNames(m_context.stageManager->stages());
    for (std::size_t i = 0; i < m_context.stageManager->stages().size(); ++i) {
        const usdcc::usd::StageRefPtr& stage = m_context.stageManager->stages()[i];
        if (usdcc::usd::session_stages::hasFile(stage) && !usdcc::usd::layer_actions::unsavedLayers(stage).empty()) {
            unsaved << QString::fromStdString(names[i]);
        }
    }
    if (unsaved.isEmpty()) return {};
    return tr("%1 %2 unsaved edits. The session only remembers the files, so these edits won't be in it.")
        .arg(listed(unsaved), unsaved.size() == 1 ? tr("has") : tr("have"));
}

bool SessionController::save(const QString& name, const QImage& preview, bool ask, QString* error) {
    if (m_loading) {
        // What the app has is about to be replaced.
        if (error) *error = tr("A session is loading.");
        return false;
    }
    m_warnings.clear();
    if (name.trimmed().isEmpty()) {
        if (error) *error = tr("A session needs a name.");
        return false;
    }
    if (ask) {
        const QString warning = saveWarning();
        if (!warning.isEmpty() && m_prompts.saveDespite && !m_prompts.saveDespite(warning)) return false;
    }
    if (!m_store.write(capture(name.trimmed(), preview), error)) return false;
    m_current = name.trimmed();
    USDCC_LOG_INFO("usdcc.session", "Saved the session \"{}\"", m_current.toStdString());
    Q_EMIT sessionsChanged();
    return true;
}

// --- Loading ---------------------------------------------------------------------

QString SessionController::pluginName(const QString& id) const {
    if (m_context.plugins) {
        if (const PluginInfo* plugin = m_context.plugins->find(id.toStdString())) {
            return QString::fromStdString(plugin->manifest.name);
        }
    }
    return id;
}

SessionController::PluginDifference SessionController::pluginDifference(const QJsonObject& session) const {
    PluginDifference difference;
    if (!m_context.plugins || !session.contains(QStringLiteral("plugins"))) return difference;
    QSet<QString> wanted;
    QHash<QString, QString> names;
    QSet<QString> removed;  // ids of the plugins of packs the user removed
    for (const QJsonValue& value : session.value(QStringLiteral("plugins")).toArray()) {
        const QJsonObject plugin = value.toObject();
        const QString id = plugin.value(QStringLiteral("id")).toString();
        wanted.insert(id);
        names.insert(id, plugin.value(QStringLiteral("name")).toString(id));
        const QString pack = plugin.value(QStringLiteral("pack")).toString();
        if (!pack.isEmpty() && m_context.packRemoved && m_context.packRemoved(pack)) removed.insert(id);
    }
    for (const PluginInfo& plugin : m_context.plugins->plugins()) {
        const QString id = QString::fromStdString(plugin.manifest.id);
        const bool active = plugin.state == PluginState::Active;
        if (wanted.contains(id) && !active) {
            if (!m_context.plugins->isEnabled(plugin.manifest.id)) {
                difference.enable << id;
            } else if (!removed.contains(id)) {
                // On, but not running here (refused, failed): a restart won't change that.
                difference.missing << QString::fromStdString(plugin.manifest.name);
            }
        } else if (!wanted.contains(id) && active) {
            difference.disable << id;
        }
    }
    for (const QString& id : std::as_const(wanted)) {
        if (!m_context.plugins->find(id.toStdString()) && !removed.contains(id)) difference.missing << names.value(id);
    }
    return difference;
}

bool SessionController::locateMissing(QJsonObject& session, const LoadOptions& options) {
    QStringList missing = usdcc::ui::session::missingFiles(session);
    if (missing.isEmpty() || !options.interactive || options.atStart || !m_prompts.locate) return false;
    bool changed = false;
    QSet<QString> skipped;
    while (true) {
        missing = usdcc::ui::session::missingFiles(session);
        QString next;
        for (const QString& file : std::as_const(missing)) {
            if (!skipped.contains(file)) {
                next = file;
                break;
            }
        }
        if (next.isEmpty()) break;
        const QString found = m_prompts.locate(next);
        if (found.isEmpty()) break;  // Skip: the rest are most likely in the same place
        const auto [from, to] = usdcc::ui::session::folderMapping(next, found);
        const int count = from.isEmpty() ? usdcc::ui::session::remapPaths(session, next, found)
                                         : usdcc::ui::session::remapPaths(session, from, to);
        if (count == 0) {
            skipped.insert(next);
            continue;
        }
        changed = true;
        USDCC_LOG_INFO("usdcc.session", "Found the session's files under {} ({} paths)",
                       QDir::toNativeSeparators(from.isEmpty() ? found : to).toStdString(), count);
    }
    // Asked only once: the stored session keeps the new paths.
    if (changed && !options.source.isEmpty() && !options.source.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive) &&
        m_store.contains(options.source)) {
        QString error;
        if (!m_store.write(session, &error)) USDCC_LOG_WARNING("usdcc.session", "{}", error.toStdString());
    }
    return changed;
}

bool SessionController::askAboutUnsaved(const LoadOptions& options, QString* error) {
    usdcc::usd::StageManager& stages = *m_context.stageManager;
    std::vector<std::pair<usdcc::usd::StageRefPtr, PXR_NS::SdfLayerHandle>> unsaved;
    for (const usdcc::usd::StageRefPtr& stage : stages.stages()) {
        for (const PXR_NS::SdfLayerHandle& layer : usdcc::usd::layer_actions::unsavedLayers(stage)) {
            unsaved.emplace_back(stage, layer);
        }
    }
    if (options.interactive) {
        if (!usdcc::usd::confirmUnsavedLayers(&stages, stages.stages(), m_context.window)) return false;
        if (m_context.scriptEditor) {
            if (!m_context.scriptEditor->canClose()) return false;
            const QStringList scratch = m_context.scriptEditor->untitledWithText();
            if (!scratch.isEmpty() && m_prompts.replaceScripts &&
                !m_prompts.replaceScripts(tr("The Script Editor's %1 %2 replaced by the session's tabs.")
                                              .arg(listed(scratch), scratch.size() == 1 ? tr("is") : tr("are")))) {
                return false;
            }
        }
    } else if (!unsaved.empty() && !options.discardUnsaved) {
        QStringList names;
        for (const auto& [stage, layer] : unsaved) names << QString::fromStdString(layer->GetDisplayName());
        if (error) *error = tr("%1 %2 unsaved edits.").arg(listed(names), names.size() == 1 ? tr("has") : tr("have"));
        return false;
    }
    // What's still unsaved now was discarded: back to the files, so that opening them
    // again doesn't find the edited layers still in memory.
    for (const auto& [stage, layer] : unsaved) {
        if (layer && layer->IsDirty()) layer->Reload(true);
    }
    return true;
}

void SessionController::applyPluginData(const QJsonObject& data) {
    if (!m_context.python || !m_context.python->isAvailable()) return;
    const QByteArray encoded = QJsonDocument(data).toJson(QJsonDocument::Compact).toBase64();
    m_context.python->evaluate("__import__('usdcc.app', fromlist=['app'])._session_load_data('" + encoded.toStdString() +
                               "')");
}

// A load from its first question to its end. In the background, the stages open on a
// worker while the window takes no input; nothing in the app changes until they're all
// open, so that Cancel leaves it as it was.
struct SessionController::Loading {
    QJsonObject session;
    LoadOptions options;
    LoadDone done;
    bool background = false;
    QJsonArray stageStates;
    std::vector<PXR_NS::UsdStageRefPtr> opened;  // by the session's order; null: couldn't be opened
    qsizetype next = 0;                          // the stage opening, or to open next
    bool cancelled = false;
    bool closeWindow = false;  // closed meanwhile: closed again once the load has stopped
    usdcc::core::Latest::Ticket ticket;
    QPointer<QWidget> blocked;  // the window, off meanwhile
    QPointer<QProgressDialog> progress;

    ~Loading() {
        if (progress) progress->deleteLater();
        if (blocked) blocked->setEnabled(true);
    }
};

SessionController::~SessionController() = default;

bool SessionController::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::Close && watched == m_context.window && m_loading && m_loading->background) {
        // Quitting waits for the stage being opened; the window closes once the load has
        // stopped, asking then what closing asks.
        event->ignore();
        m_loading->closeWindow = true;
        cancelLoad();
        return true;
    }
    return QObject::eventFilter(watched, event);
}

SessionController::LoadResult SessionController::load(const QString& nameOrPath, const LoadOptions& options,
                                                      QString* error) {
    std::optional<QJsonObject> session = m_store.read(nameOrPath, error);
    if (!session) return LoadResult::Failed;
    LoadOptions withSource = options;
    if (withSource.source.isEmpty()) withSource.source = nameOrPath;
    return load(*session, withSource, error);
}

SessionController::LoadResult SessionController::load(QJsonObject session, const LoadOptions& options, QString* error) {
    LoadResult result = LoadResult::Failed;
    run(std::move(session), options, false, [&result, error](LoadResult ended, const QString& why) {
        result = ended;
        if (error) *error = why;
    });
    return result;
}

void SessionController::startLoad(const QString& nameOrPath, const LoadOptions& options, LoadDone done) {
    QString error;
    std::optional<QJsonObject> session = m_store.read(nameOrPath, &error);
    if (!session) {
        if (done) done(LoadResult::Failed, error);
        return;
    }
    LoadOptions withSource = options;
    if (withSource.source.isEmpty()) withSource.source = nameOrPath;
    startLoad(*session, withSource, std::move(done));
}

void SessionController::startLoad(QJsonObject session, const LoadOptions& options, LoadDone done) {
    run(std::move(session), options, true, std::move(done));
}

void SessionController::cancelLoad() {
    if (!m_loading || m_loading->cancelled) return;
    m_loading->cancelled = true;
    USDCC_LOG_INFO("usdcc.session", "Cancelling the load of the session \"{}\"",
                   usdcc::ui::session::name(m_loading->session).toStdString());
    if (QProgressDialog* progress = m_loading->progress) {
        const qsizetype i = m_loading->next;
        if (i < m_loading->stageStates.size()) {
            progress->setLabelText(tr("Cancelling, once %1 is open...").arg(stageLabel(m_loading->stageStates.at(i).toObject())));
        }
        if (auto* button = progress->findChild<QPushButton*>()) button->setEnabled(false);
    }
}

void SessionController::run(QJsonObject session, const LoadOptions& options, bool background, LoadDone done) {
    if (!done) done = [](LoadResult, const QString&) {};
    const auto fail = [&done](const QString& why) { done(LoadResult::Failed, why); };
    if (m_loading) return fail(tr("A session is loading already."));
    m_warnings.clear();
    if (const QString why = usdcc::ui::session::problem(session); !why.isEmpty()) return fail(why);
    const QString name = usdcc::ui::session::name(session);
    QString error;

    // 1. Plugins (§4.3).
    const PluginDifference plugins = pluginDifference(session);
    if (!options.atStart && plugins.needsRestart()) {
        QStringList lines;
        for (const QString& id : plugins.enable) lines << tr("%1 will be turned on.").arg(pluginName(id));
        for (const QString& id : plugins.disable) lines << tr("%1 will be turned off.").arg(pluginName(id));
        for (const QString& missing : plugins.missing) lines << tr("%1 isn't installed here.").arg(missing);
        const QString message = tr("\"%1\" was saved with other plugins, which takes a restart:\n\n%2")
                                    .arg(name, lines.join(QLatin1Char('\n')));
        if (!options.interactive) return fail(message);
        const auto answer = m_prompts.plugins ? m_prompts.plugins(message) : Prompts::PluginAnswer::Cancel;
        if (answer == Prompts::PluginAnswer::Cancel) return done(LoadResult::Cancelled, {});
        if (answer == Prompts::PluginAnswer::RestartAndLoad) {
            if (!m_context.restart || !m_context.plugins) return fail(tr("The app can't restart itself here."));
            QString source = options.source;
            if (source.isEmpty()) {
                if (!m_store.write(session, &error)) return fail(error);
                source = name;
            }
            for (const QString& id : plugins.enable) m_context.plugins->setEnabled(id.toStdString(), true);
            for (const QString& id : plugins.disable) m_context.plugins->setEnabled(id.toStdString(), false);
            if (m_context.restart({QStringLiteral("--open-session"), source})) return done(LoadResult::Restarting, {});
            // The window stayed: the user cancelled a question. Nothing changes.
            for (const QString& id : plugins.enable) m_context.plugins->setEnabled(id.toStdString(), false);
            for (const QString& id : plugins.disable) m_context.plugins->setEnabled(id.toStdString(), true);
            return done(LoadResult::Cancelled, {});
        }
    }
    for (const QString& missing : plugins.missing) {
        m_warnings << tr("The plugin %1 isn't here; the session loads without it.").arg(missing);
    }

    // 2. Files that aren't where they were (§5.1), and what's unsaved now.
    locateMissing(session, options);
    if (!options.atStart && !askAboutUnsaved(options, &error)) {
        return done(error.isEmpty() ? LoadResult::Cancelled : LoadResult::Failed, error);
    }
    // A question's own event loop may have let another load start meanwhile.
    if (m_loading) return fail(tr("A session is loading already."));

    m_loading = std::make_unique<Loading>();
    Loading& loading = *m_loading;
    loading.stageStates = session.value(QStringLiteral("stages")).toArray();
    loading.session = std::move(session);
    loading.options = options;
    loading.done = std::move(done);
    loading.background = background;
    loading.opened.resize(std::size_t(loading.stageStates.size()));
    loading.ticket = m_loads.next();
    if (background && m_context.window && !loading.stageStates.isEmpty()) {
        // Off while the stages open: nearly every input acts on a stage or a panel, which
        // the load is about to replace, and an edit to a layer a stage being opened shares
        // would race with it. The window still draws; the progress window, made after,
        // isn't off with it.
        if (m_context.window->isEnabled()) {
            loading.blocked = m_context.window;
            m_context.window->setEnabled(false);
        }
        if (m_context.window->isVisible()) {
            auto* progress = new QProgressDialog(QString(), tr("Cancel"), 0, int(loading.stageStates.size()), m_context.window);
            progress->setObjectName(QStringLiteral("sessionLoadProgress"));
            progress->setWindowTitle(tr("Load Session"));
            progress->setWindowModality(Qt::NonModal);
            progress->setAutoClose(false);
            progress->setAutoReset(false);
            progress->setMinimumDuration(300);
            connect(progress, &QProgressDialog::canceled, this, &SessionController::cancelLoad);
            loading.progress = progress;
        }
    }
    openNext();
}

// 3. The stages, one after another: on a worker in the background, here otherwise.
void SessionController::openNext() {
    while (true) {
        Loading& loading = *m_loading;
        if (loading.cancelled) return endLoad(LoadResult::Cancelled, {});
        if (loading.next >= loading.stageStates.size()) return finishLoad();
        const qsizetype i = loading.next;
        const QJsonObject state = loading.stageStates.at(i).toObject();
        const auto opened = [this, i, state](std::optional<Opened> result) {
            Loading& loading = *m_loading;
            if (result && result->stage) {
                loading.opened[std::size_t(i)] = result->stage;
            } else {
                const std::vector<std::string> none;
                const std::vector<std::string>& errors = result ? result->errors : none;
                m_warnings << tr("Couldn't open %1%2")
                                  .arg(QDir::toNativeSeparators(state.value(QStringLiteral("file")).toString()),
                                       errors.empty() ? QStringLiteral(".") : QStringLiteral(": ") + QString::fromStdString(errors.front()));
            }
            ++loading.next;
        };
        if (!loading.background) {
            opened(openStage(state));
            continue;
        }
        if (loading.progress) {
            loading.progress->setLabelText(
                tr("Opening %1 of %2: %3").arg(i + 1).arg(loading.stageStates.size()).arg(stageLabel(state)));
            loading.progress->setValue(int(i));
        }
        usdcc::core::runOnWorker(this, {.category = "usdcc.session", .what = "Opening a session's stage", .ticket = loading.ticket},
                                 [state]() { return openStage(state); },
                                 [this, opened](std::optional<Opened> result) {
                                     opened(std::move(result));
                                     openNext();
                                 });
        return;
    }
}

// 4. to 10.: everything is open, so the app changes to the session's.
void SessionController::finishLoad() {
    Loading& loading = *m_loading;
    const QJsonObject& session = loading.session;
    const LoadOptions& options = loading.options;
    usdcc::usd::StageManager& stageManager = *m_context.stageManager;

    if (m_context.setLoading) m_context.setLoading(true);
    ads::CDockManager* docks = m_context.window ? m_context.window->dockManager() : nullptr;
    const QJsonArray panels = session.value(QStringLiteral("panels")).toArray();

    // 4. Close everything: the panels the session doesn't have, then every stage.
    if (docks) {
        QSet<QString> keep(m_context.fixedPanels.begin(), m_context.fixedPanels.end());
        for (const QJsonValue& value : panels) keep.insert(value.toObject().value(QStringLiteral("name")).toString());
        const auto all = docks->dockWidgetsMap().values();
        for (ads::CDockWidget* dock : all) {
            auto* panel = qobject_cast<usdcc::ui::ViewPanel*>(dock);
            if (!panel || panel->property(usdcc::ui::ViewPanelRegistry::kTypeProperty).toString().isEmpty()) continue;
            if (keep.contains(panel->objectName())) {
                panel->setStage(nullptr);
            } else {
                panel->deleteDockWidget();
            }
        }
    }
    const std::vector<usdcc::usd::StageRefPtr> open = stageManager.stages();
    for (const usdcc::usd::StageRefPtr& stage : open) stageManager.closeStage(stage);

    // 4. and 5. The stages opened join the app, with what each had.
    std::vector<usdcc::usd::StageRefPtr> stages(loading.opened.size());
    usdcc::usd::StageRefPtr current;
    for (std::size_t i = 0; i < loading.opened.size(); ++i) {
        if (!loading.opened[i]) continue;
        const QJsonObject state = loading.stageStates.at(qsizetype(i)).toObject();
        stages[i] = stageManager.adoptStage(loading.opened[i]);
        usdcc::usd::session_stages::apply(stageManager, stages[i], state, &m_warnings);
        if (state.value(QStringLiteral("current")).toBool()) current = stages[i];
    }
    loading.opened.clear();

    // 6. The panels: those kept get their stage, the others are made.
    std::vector<std::pair<usdcc::ui::ViewPanel*, QJsonObject>> made;
    if (docks) {
        for (const QJsonValue& value : panels) {
            const QJsonObject entry = value.toObject();
            const QString panelName = entry.value(QStringLiteral("name")).toString();
            const QString type = entry.value(QStringLiteral("type")).toString();
            const int index = entry.value(QStringLiteral("stage")).toInt(-1);
            const usdcc::usd::StageRefPtr stage = index >= 0 && index < int(stages.size()) ? stages[index] : nullptr;
            auto* panel = qobject_cast<usdcc::ui::ViewPanel*>(docks->findDockWidget(panelName));
            if (panel) {
                panel->setStage(stage);
            } else {
                const usdcc::ui::ViewPanelRegistry::Entry* kind = m_context.panelTypes ? m_context.panelTypes->find(type) : nullptr;
                if (!kind || !kind->create || panelName.isEmpty()) {
                    m_warnings << tr("There's no %1 panel here (from a plugin that isn't on?); it's left out.").arg(type);
                    continue;
                }
                panel = kind->create(stage, kind->displayName, m_context.window);
                if (!panel) continue;
                panel->setProperty(usdcc::ui::ViewPanelRegistry::kTypeProperty, type);
                panel->setObjectName(panelName);
                docks->addDockWidget(ads::CenterDockWidgetArea, panel);
            }
            made.emplace_back(panel, entry);
        }
    }

    // 7. The layout, now that every panel it places exists.
    if (m_context.window && session.contains(QStringLiteral("layout"))) {
        const QJsonObject layout = session.value(QStringLiteral("layout")).toObject();
        m_context.window->restoreLayoutState(layout, options.atStart);
        const QString workspace = layout.value(QStringLiteral("workspace")).toString();
        if (!workspace.isEmpty() && m_context.setWorkspace) m_context.setWorkspace(workspace);
    }

    // 8. What each panel had.
    for (auto& [panel, entry] : made) {
        const bool pinned = entry.value(QStringLiteral("optionsPinned")).toBool();
        if (panel->isOptionsPinned() != pinned) panel->setOptionsPinned(pinned);
        // Appearance > Follow Current Stage, on for its type, wins over a session saved without it.
        panel->setFollowsCurrentStage(entry.value(QStringLiteral("follows")).toBool() ||
                                      usdcc::ui::ViewPanelRegistry::followsCurrentStageByDefault(
                                          panel->property(usdcc::ui::ViewPanelRegistry::kTypeProperty).toString()));
        if (entry.contains(QStringLiteral("state"))) panel->restoreSessionState(entry.value(QStringLiteral("state")).toObject());
    }
    if (m_context.scriptEditor && session.contains(QStringLiteral("scriptEditor"))) {
        m_context.scriptEditor->restoreSessionTabs(session.value(QStringLiteral("scriptEditor")).toObject(), &m_warnings);
    }

    // 9. The current stage, with a panel showing it focused, so it stays current.
    if (!current) {
        for (const usdcc::usd::StageRefPtr& stage : stages) {
            if (stage) {
                current = stage;
                break;
            }
        }
    }
    if (current) {
        stageManager.setCurrentStage(current);
        if (docks) {
            usdcc::ui::ViewPanel* focus = nullptr;
            for (auto& [panel, entry] : made) {
                if (panel->currentStage() != current || panel->isClosed()) continue;
                if (!focus || panel->property(usdcc::ui::ViewPanelRegistry::kTypeProperty).toString() == QLatin1String("viewport")) {
                    focus = panel;
                }
            }
            if (focus) docks->setDockWidgetFocused(focus);
        }
    }

    // 10. The plugins' own data.
    applyPluginData(session.value(QStringLiteral("pluginData")).toObject());

    if (m_context.setLoading) m_context.setLoading(false);
    const QString name = usdcc::ui::session::name(session);
    m_current = name;
    for (const QString& warning : std::as_const(m_warnings)) {
        USDCC_LOG_WARNING("usdcc.session", "{}", warning.toStdString());
    }
    USDCC_LOG_INFO("usdcc.session", "Loaded the session \"{}\"", name.toStdString());
    Q_EMIT sessionsChanged();
    endLoad(LoadResult::Loaded, {});
}

void SessionController::endLoad(LoadResult result, const QString& error) {
    // Gone before `done`, which may start another load or close the window: the window
    // takes input again, the progress window goes, and stages opened for nothing close.
    std::unique_ptr<Loading> loading = std::move(m_loading);
    m_loads.drop();
    const bool closeWindow = loading->closeWindow;
    const LoadDone done = std::move(loading->done);
    if (result == LoadResult::Cancelled) {
        USDCC_LOG_INFO("usdcc.session", "Cancelled loading the session \"{}\"",
                       usdcc::ui::session::name(loading->session).toStdString());
    }
    loading.reset();
    done(result, error);
    if (closeWindow && m_context.window) m_context.window->close();
}

// --- SessionHost -------------------------------------------------------------------

std::vector<std::string> SessionController::sessionNames() const {
    std::vector<std::string> names;
    for (const usdcc::ui::SessionInfo& info : m_store.list()) names.push_back(info.name.toStdString());
    return names;
}

std::string SessionController::saveSession(const std::string& name) {
    QString error;
    if (!save(QString::fromStdString(name), takePreview(), false, &error)) return error.toStdString();
    return {};
}

std::string SessionController::loadSession(const std::string& nameOrPath, bool discardUnsaved) {
    QString error;
    LoadOptions options;
    options.interactive = false;
    options.discardUnsaved = discardUnsaved;
    const LoadResult result = load(QString::fromStdString(nameOrPath), options, &error);
    if (result == LoadResult::Loaded) return {};
    return (error.isEmpty() ? tr("The session wasn't loaded.") : error).toStdString();
}

std::string SessionController::deleteSession(const std::string& name) {
    QString error;
    if (!m_store.remove(QString::fromStdString(name), &error)) return error.toStdString();
    if (m_current == QString::fromStdString(name)) m_current.clear();
    Q_EMIT sessionsChanged();
    return {};
}

std::string SessionController::importSession(const std::string& path, bool replace, std::string* name) {
    QString error;
    const QString imported = m_store.importFile(QString::fromStdString(path), replace, &error);
    if (imported.isEmpty()) return error.toStdString();
    if (name) *name = imported.toStdString();
    Q_EMIT sessionsChanged();
    return {};
}

std::string SessionController::exportSession(const std::string& name, const std::string& path) {
    QString error;
    if (!m_store.exportTo(QString::fromStdString(name), QString::fromStdString(path), &error)) return error.toStdString();
    return {};
}

}  // namespace usdcc::scripting
