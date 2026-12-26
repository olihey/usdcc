#include "usdcc/usd/dependencies_view_panel.h"

#include "usdcc/core/qt_text.h"
#include "usdcc/usd/arc_convert.h"
#include "usdcc/usd/mesh_import.h"
#include "usdcc/usd/mesh_import_actions.h"
#include "usdcc/ui/theme.h"
#include "usdcc/assets/no_wait.h"
#include "usdcc/usd/asset_answers.h"
#include "usdcc/usd/asset_path_menu.h"
#include "usdcc/usd/asset_servers.h"
#include "usdcc/usd/asset_settings.h"

#include "usdcc/ui/file_manager.h"
#include "usdcc/ui/settings.h"
#include "usdcc/usd/prim_actions.h"
#include "usdcc/usd/prim_context_menu.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/prim_tree_dialog.h"
#include "usdcc/usd/usda_preview_dialog.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QSet>
#include <QSettings>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace usdcc::usd {

namespace {
constexpr auto kShowAssetAttributesKey = "Dependencies/showAssetAttributes";
QColor missingColor() { return usdcc::ui::theme::color(usdcc::ui::theme::Token::Error); }  // as the log's errors
// Top-level rows: the file's index into dependencies(). Their children: the prim path.
constexpr int kIndexRole = Qt::UserRole;
constexpr int kPrimRole = Qt::UserRole + 1;

enum Column {
    File,
    Type,
    UsedBy,
    State,
    Revision,
    Path,
    ColumnCount
};

using usdcc::core::qs;

// "1 prim", "3 prims" (tr()'s %n plurals need a translation loaded).
QString count(int n, const QString& one, const QString& many) { return (n == 1 ? one : many).arg(n); }

QString layerName(const std::string& identifier) {
    const usdcc::assets::NoWait noWait;
    if (const PXR_NS::SdfLayerHandle layer = PXR_NS::SdfLayer::Find(identifier)) return qs(layer->GetDisplayName());
    return QFileInfo(qs(identifier)).fileName();
}
}  // namespace

DependenciesViewPanel::DependenciesViewPanel(StageManager* stageManager, StageRefPtr stage,
                                             std::shared_ptr<UndoManager> undoManager, const QString& title,
                                             QWidget* parent)
    : usdcc::ui::ViewPanel(stageManager, std::move(stage), title, parent), m_undoManager(std::move(undoManager)) {
    auto* container = new QWidget(this);
    auto* layout = new QVBoxLayout(container);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* toolbar = new QWidget(container);
    toolbar->setObjectName(QStringLiteral("panelToolbar"));  // styled by theme/app.qss
    toolbar->setAttribute(Qt::WA_StyledBackground);
    auto* toolbarLayout = new QHBoxLayout(toolbar);
    addPanelControls(toolbarLayout);
    m_summary = new QLabel(toolbar);
    toolbarLayout->addWidget(m_summary);
    toolbarLayout->addStretch(1);

    m_showAssetAttributes = new QAction(tr("Show Asset Attributes"), this);
    m_showAssetAttributes->setToolTip(tr("Also list the files asset attributes name, such as textures"));
    m_showAssetAttributes->setCheckable(true);
    m_showAssetAttributes->setChecked(usdcc::ui::appSettings().value(kShowAssetAttributesKey, true).toBool());
    connect(m_showAssetAttributes, &QAction::toggled, this, [this](bool on) {
        QSettings settings = usdcc::ui::appSettings();
        settings.setValue(kShowAssetAttributesKey, on);
        refresh();
    });

    m_tree = new QTreeWidget(container);
    m_tree->setColumnCount(ColumnCount);
    m_tree->setHeaderLabels({tr("File"), tr("Type"), tr("Used by"), tr("State"), tr("Revision"), tr("Path")});
    m_tree->setRootIsDecorated(true);
    m_tree->setUniformRowHeights(true);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tree->header()->setStretchLastSection(true);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, &DependenciesViewPanel::showMenu);
    connect(m_tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item) { onActivated(item); });

    layout->addWidget(toolbar);
    layout->addWidget(m_tree, 1);
    setContentWidget(container);

    usdcc::ui::theme::onChanged(this, [this]() { scheduleRefresh(); });
    connect(&AssetAnswers::instance(), &AssetAnswers::changed, this, [this]() { scheduleRefresh(); });

    refreshStageCombo();
    // See ViewportViewPanel's constructor for why this is explicit.
    onStageChanged(currentStage());
}

usdcc::ui::ViewPanel* DependenciesViewPanel::duplicate(QWidget* parent) const {
    return new DependenciesViewPanel(stageManager(), currentStage(), m_undoManager, windowTitle(), parent);
}

void DependenciesViewPanel::setShowAssetAttributes(bool on) { m_showAssetAttributes->setChecked(on); }

void DependenciesViewPanel::populateOptionsMenu(QMenu* menu) {
    menu->setToolTipsVisible(true);
    menu->addAction(m_showAssetAttributes);
    menu->addAction(tr("Refresh"), this, &DependenciesViewPanel::refresh);
}

void DependenciesViewPanel::onStageChanged(const StageRefPtr& stage) {
    m_stageChangedConnection = {};
    if (stage) {
        m_stageChangedConnection =
            stage->changed.connect([this](const StageChanges& changes) { onStageObjectsChanged(changes); });
    }
    // Not walked while hidden behind another tab: when it's shown.
    refreshNowOrWhenShown();
}

void DependenciesViewPanel::onStageObjectsChanged(const StageChanges& changes) {
    // Arcs and sublayers change by resync; an asset attribute's value doesn't.
    if (!changes.resyncedPaths.empty() || (m_showAssetAttributes->isChecked() && !changes.changedInfoOnlyPaths.empty())) {
        scheduleRefresh();
    }
}

void DependenciesViewPanel::refresh() {
    cancelScheduledRefresh();
    // Keep which files were expanded, by where they are.
    QSet<QString> expanded;
    for (int row = 0; row < m_tree->topLevelItemCount(); ++row) {
        if (QTreeWidgetItem* item = m_tree->topLevelItem(row); item->isExpanded()) expanded.insert(item->text(Path));
    }
    m_tree->clear();
    m_dependencies = currentStage() ? stageDependencies(currentStage()->usdStage(), m_showAssetAttributes->isChecked())
                                    : std::vector<Dependency>();

    int missing = 0;
    bool revisions = false;
    const std::string environment = currentStage() ? stageAssetEnvironment(currentStage()->usdStage()) : std::string();
    for (int index = 0; index < int(m_dependencies.size()); ++index) {
        const Dependency& file = m_dependencies[index];
        const QString path = usdcc::usd::displayPath(qs(file.resolvedPath));
        auto* item = new QTreeWidgetItem(m_tree);
        item->setData(File, kIndexRole, index);
        item->setText(File, QFileInfo(qs(file.resolvedPath)).fileName());
        item->setText(Type, qs(dependencyKindNames(file.kinds)));
        const bool sublayerOnly = file.kinds == Dependency::Sublayer;
        const int users = int(sublayerOnly ? file.layers.size() : file.prims.size());
        item->setText(UsedBy, sublayerOnly ? count(users, tr("%1 layer"), tr("%1 layers"))
                                           : count(users, tr("%1 prim"), tr("%1 prims")));
        QStringList state;
        if (file.missing) state << tr("missing");
        if (file.resolving) state << tr("resolving...");
        // With an overlay, which server's file it is (docs/in-progress/REMOTE_ASSETS.md §5).
        if (!file.origin.empty()) state << tr("from %1").arg(qs(file.origin));
        if (!file.unloaded.empty()) state << tr("%1 unloaded").arg(file.unloaded.size());
        // A conversion whose source has changed since (docs/in-progress/MESH_IMPORT.md §7).
        if (!file.missing && !file.resolving && (file.kinds & (Dependency::Reference | Dependency::Payload))) {
            const mesh_import::Provenance from = mesh_import::provenanceOf(file.resolvedPath);
            if (from.imported && mesh_import::sourceState(from) == mesh_import::SourceState::Changed) {
                state << tr("source changed");
            }
        }
        item->setText(State, state.join(QStringLiteral(", ")));
        // Which revision, for a server's file that has them (docs/done/ASSET_PATH_ACTIONS.md §4.2).
        // From the path as written: no sites needed.
        AssetPathContext pinned = pickedPathContext(file.assetPath);
        pinned.resolvedPath = file.resolvedPath;
        pinned.origin = file.origin;
        pinned.environment = environment;
        if (const QString revision = revisionSummary(pinned); !revision.isEmpty()) {
            item->setText(Revision, revision);
            revisions = true;
        }
        item->setText(Path, path);

        QStringList authoredIn;
        for (const std::string& layer : file.layers) authoredIn << layerName(layer);
        item->setToolTip(File, tr("%1\nAs authored: %2\nIn: %3")
                                   .arg(file.missing     ? tr("Not found: %1").arg(path)
                                        : file.resolving ? tr("Resolving: %1").arg(path)
                                                         : path,
                                        qs(file.assetPath),
                                        authoredIn.join(QStringLiteral(", "))));
        if (file.missing) {
            ++missing;
            for (int column = 0; column < ColumnCount; ++column) item->setForeground(column, missingColor());
        }

        if (sublayerOnly) {
            for (const std::string& layer : file.layers) {
                auto* child = new QTreeWidgetItem(item, {layerName(layer)});
                child->setToolTip(File, qs(layer));
            }
        } else {
            for (const PXR_NS::SdfPath& prim : file.prims) {
                auto* child = new QTreeWidgetItem(item, {qs(prim.GetString())});
                child->setData(File, kPrimRole, qs(prim.GetString()));
                if (std::binary_search(file.unloaded.begin(), file.unloaded.end(), prim)) child->setText(State, tr("unloaded"));
            }
        }
        item->setExpanded(expanded.contains(path));
    }
    // Only for a stage with a file that has revisions.
    m_tree->setColumnHidden(Revision, !revisions);
    for (int column = 0; column < Path; ++column) m_tree->resizeColumnToContents(column);

    const int files = int(m_dependencies.size());
    const QString summary = count(files, tr("%1 file"), tr("%1 files"));
    m_summary->setText(missing ? tr("%1, %2 missing").arg(summary).arg(missing) : summary);
}

void DependenciesViewPanel::selectPrimsUsing(int index) {
    if (!currentStage() || index < 0 || index >= int(m_dependencies.size())) return;
    if (!m_dependencies[index].prims.empty()) stageManager()->setSelectedPaths(currentStage(), m_dependencies[index].prims);
}

void DependenciesViewPanel::onActivated(QTreeWidgetItem* item) {
    if (!item || !currentStage()) return;
    if (!item->parent()) {
        selectPrimsUsing(item->data(File, kIndexRole).toInt());
    } else if (const QString prim = item->data(File, kPrimRole).toString(); !prim.isEmpty()) {
        stageManager()->setSelectedPaths(currentStage(), {PXR_NS::SdfPath(prim.toStdString())});
    }
}

void DependenciesViewPanel::showMenu(const QPoint& pos) {
    QTreeWidgetItem* item = m_tree->itemAt(pos);
    if (!item) return;
    QMenu menu(window());
    if (item->parent() && !item->data(File, kPrimRole).toString().isEmpty()) {
        menu.addAction(tr("Select Prim"), this, [this, item]() { onActivated(item); });
        menu.addSeparator();
        item = item->parent();
    } else if (item->parent()) {
        item = item->parent();
    }
    // The clicked file, or every selected file when it's one of them.
    const int clicked = item->data(File, kIndexRole).toInt();
    std::vector<int> files;
    if (item->isSelected()) {
        for (QTreeWidgetItem* selected : m_tree->selectedItems()) {
            if (!selected->parent()) files.push_back(selected->data(File, kIndexRole).toInt());
        }
    }
    if (files.size() > 1) {
        std::sort(files.begin(), files.end());
        populateFilesMenu(&menu, files);
    } else {
        populateFileMenu(&menu, clicked);
    }
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

void DependenciesViewPanel::populateFileMenu(QMenu* menu, int index) {
    if (index < 0 || index >= int(m_dependencies.size())) return;
    const Dependency& file = m_dependencies[index];
    const StageRefPtr stage = currentStage();

    QAction* select = menu->addAction(tr("Select Prims Using It"), this, [this, index]() { selectPrimsUsing(index); });
    select->setEnabled(!file.prims.empty());

    if (!file.missing && !file.resolving) {
        const mesh_import::Provenance from = mesh_import::provenanceOf(file.resolvedPath);
        if (from.imported) {
            const std::string layerPath = file.resolvedPath;
            QAction* again = menu->addAction(tr("Re-import"), this,
                                             [this, layerPath]() { mesh_import::reimportInteractively(layerPath, this); });
            again->setToolTip(mesh_import::reimportTip(from));
            again->setEnabled(mesh_import::sourceState(from) != mesh_import::SourceState::Missing);
            menu->setToolTipsVisible(true);
        }
    }

    if (!stage) return;
    if (file.kinds & Dependency::Payload) {
        std::vector<PXR_NS::SdfPath> loaded;
        for (const PXR_NS::SdfPath& prim : file.prims) {
            if (prim_actions::canUnload(stage, prim)) loaded.push_back(prim);
        }
        menu->addSeparator();
        const std::vector<PXR_NS::SdfPath> unloaded = file.unloaded;
        QAction* load = menu->addAction(tr("Load Everywhere"), this, [this, stage, unloaded]() {
            prim_actions::load(*m_undoManager, stage, unloaded);
        });
        load->setEnabled(!unloaded.empty());
        QAction* unload = menu->addAction(tr("Unload Everywhere"), this, [this, stage, loaded]() {
            prim_actions::unload(*m_undoManager, stage, loaded);
        });
        unload->setEnabled(!loaded.empty());
    }
    // Every arc to the file made the other kind, as one undo step
    // (docs/done/COMPOSITION_ARCS.md §9).
    if (m_undoManager && (file.kinds & (Dependency::Reference | Dependency::Payload))) {
        menu->addSeparator();
        const Dependency row = file;
        arc_convert::addBulkEntries(menu, this, m_undoManager.get(), stage, [stage, row](ArcInfo::Type from) {
            std::vector<prim_actions::PrimArc> arcs;
            for (auto& [prim, arc] : dependencyArcs(stage->usdStage(), row, from)) arcs.push_back({prim, std::move(arc)});
            return arcs;
        });
    }

    // The file's block and commands (docs/done/ASSET_PATH_ACTIONS.md §5.4): a rewrite changes every
    // place in the stage's layers that writes it, each in its own spelling, as one undo step.
    AssetPathContext context = dependencyPathContext(stage->usdStage(), file);
    context.environment = stageAssetEnvironment(stage->usdStage());
    if (m_undoManager) bindAssetPathUndo(context, *m_undoManager, stage);
    addAssetPathActions(menu, context, this);
}

void DependenciesViewPanel::populateFilesMenu(QMenu* menu, const std::vector<int>& indices) {
    std::vector<int> files;
    for (int index : indices) {
        if (index >= 0 && index < int(m_dependencies.size())) files.push_back(index);
    }
    if (files.size() == 1) populateFileMenu(menu, files.front());
    if (files.size() < 2) return;
    const StageRefPtr stage = currentStage();

    std::vector<PXR_NS::SdfPath> prims;
    for (int index : files) {
        for (const PXR_NS::SdfPath& prim : m_dependencies[index].prims) {
            if (std::find(prims.begin(), prims.end(), prim) == prims.end()) prims.push_back(prim);
        }
    }
    QAction* select = menu->addAction(tr("Select Prims Using Them"), this, [this, prims]() {
        if (currentStage()) stageManager()->setSelectedPaths(currentStage(), prims);
    });
    select->setEnabled(!prims.empty() && stage);

    // The commands every file has, run on them all, their rewrites one undo step
    // (docs/done/ASSET_PATH_ACTIONS.md §5.2).
    if (!stage) return;
    std::vector<AssetPathContext> contexts;
    for (int index : files) {
        contexts.push_back(dependencyPathContext(stage->usdStage(), m_dependencies[index]));
        contexts.back().environment = stageAssetEnvironment(stage->usdStage());
    }
    addAssetPathActions(menu, contexts, m_undoManager.get(), stage, this);
}

}  // namespace usdcc::usd
