#include "usdcc/usd/layer_editor_view_panel.h"
#include "usdcc/core/log.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/usd/asset_answers.h"
#include "usdcc/usd/asset_path_menu.h"
#include "usdcc/usd/asset_settings.h"
#include "usdcc/usd/file_drop.h"

#include "usdcc/ui/app_settings.h"
#include "usdcc/ui/file_manager.h"
#include "usdcc/ui/panel_icon_button.h"
#include "usdcc/ui/scaled_metrics.h"
#include "usdcc/ui/settings.h"
#include "usdcc/ui/theme.h"
#include "usdcc/usd/layer_actions.h"
#include "usdcc/usd/layer_properties_dialog.h"
#include "usdcc/usd/prim_context_menu.h"
#include "usdcc/usd/prim_icons.h"
#include "usdcc/usd/properties/property_editor.h"
#include "usdcc/usd/asset_picker.h"
#include "usdcc/usd/asset_servers.h"
#include "usdcc/usd/properties/property_row.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/prim_tree_dialog.h"
#include "usdcc/usd/usda_preview_dialog.h"
#include "usdcc/usd/variant_editor_view_panel.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <pxr/usd/sdf/fileFormat.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/tokens.h>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonObject>
#include <QLocale>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QSettings>
#include <QShortcut>
#include <QSplitter>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QTreeWidget>
#include <QUndoStack>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <utility>

namespace usdcc::usd {

namespace {
QColor missingColor() { return usdcc::ui::theme::color(usdcc::ui::theme::Token::Error); }  // as the log's errors
QColor mutedColor() { return usdcc::ui::theme::color(usdcc::ui::theme::Token::Ink, 89); }  // 35%, as a note
constexpr int kIdentifierRole = Qt::UserRole;
constexpr int kMutedRole = Qt::UserRole + 1;  // on the Mute column of a layer that can be muted

using usdcc::core::qs;

const LayerEntry* findEntry(const std::vector<LayerEntry>& entries, const std::string& identifier) {
    for (const LayerEntry& entry : entries) {
        if (entry.identifier == identifier) return &entry;
        if (const LayerEntry* found = findEntry(entry.children, identifier)) return found;
    }
    return nullptr;
}

// The entry whose sublayer list names `identifier`; null for the root and session layers.
const LayerEntry* findParent(const std::vector<LayerEntry>& entries, const std::string& identifier) {
    for (const LayerEntry& entry : entries) {
        for (const LayerEntry& child : entry.children) {
            if (child.identifier == identifier) return &entry;
        }
        if (const LayerEntry* found = findParent(entry.children, identifier)) return found;
    }
    return nullptr;
}

const LayerEntry* findTarget(const std::vector<LayerEntry>& entries) {
    for (const LayerEntry& entry : entries) {
        if (entry.editTarget) return &entry;
        if (const LayerEntry* found = findTarget(entry.children)) return found;
    }
    return nullptr;
}

QString realPath(const LayerEntry& entry) {
    return entry.layer && !entry.layer->GetRealPath().empty() ? qs(entry.layer->GetRealPath()) : QString();
}

constexpr auto kEditNewLayerKey = "Layers/editNewLayer";

// "0.01 (centimeters)", or the number alone for a unit without a name: as the
// Edit dialog's Meters per Unit shows it.
QString unitsText(double metersPerUnit) {
    using Units = PXR_NS::UsdGeomLinearUnits;
    const QString number = QLocale::c().toString(metersPerUnit, 'g', 12);
    for (const auto& [units, name] : {std::pair{Units::millimeters, QObject::tr("millimeters")},
                                      std::pair{Units::centimeters, QObject::tr("centimeters")},
                                      std::pair{Units::decimeters, QObject::tr("decimeters")},
                                      std::pair{Units::meters, QObject::tr("meters")},
                                      std::pair{Units::kilometers, QObject::tr("kilometers")},
                                      std::pair{Units::inches, QObject::tr("inches")},
                                      std::pair{Units::feet, QObject::tr("feet")},
                                      std::pair{Units::yards, QObject::tr("yards")}}) {
        if (PXR_NS::UsdGeomLinearUnitsAre(metersPerUnit, units)) return QStringLiteral("%1 (%2)").arg(number, name);
    }
    return number;
}

// The Mute column's speaker, as big as the Outliner's eye (the prim icons'
// size, docs/done/PRIM_ICONS.md §4) where the tree's other icons are smaller.
class MuteColumnDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    // Every row tall enough for it: the rows are uniform, sized by the first
    // (the session layer's, which has no speaker).
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        QSize size = QStyledItemDelegate::sizeHint(option, index);
        size.setHeight(std::max(size.height(), side() + usdcc::ui::scaled::pixels(4)));
        size.setWidth(std::max(size.width(), side() + usdcc::ui::scaled::pixels(8)));
        return size;
    }

protected:
    void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override {
        QStyledItemDelegate::initStyleOption(option, index);
        option->decorationSize = QSize(side(), side());
    }

private:
    static int side() { return usdcc::ui::scaled::pixels(16); }
};

// A drop above or below a sibling reorders the sublayers (through
// `onMove`), and dropped files become sublayers where the indicator is
// (through `onFiles`, docs/done/FILE_DROP.md §2); every other drop is refused.
// The tree itself never moves an item: the edit's change notice rebuilds it.
class LayerTree : public QTreeWidget {
public:
    using QTreeWidget::QTreeWidget;
    std::function<void(QTreeWidgetItem* dragged, int index)> onMove;
    // `parent` is the layer's item the files go under, null for the root layer; `index`
    // their place among its sublayers, -1 for after them.
    std::function<void(const std::vector<std::string>& files, QTreeWidgetItem* parent, int index)> onFiles;

protected:
    // Files beside its own rows, which the view asks the model about before it shows an
    // indicator.
    QStringList mimeTypes() const override { return QTreeWidget::mimeTypes() << QStringLiteral("text/uri-list"); }
    Qt::DropActions supportedDropActions() const override { return Qt::MoveAction | Qt::CopyAction; }

    void dragEnterEvent(QDragEnterEvent* event) override {
        QTreeWidget::dragEnterEvent(event);
        acceptFiles(event);
    }
    void dragMoveEvent(QDragMoveEvent* event) override {
        QTreeWidget::dragMoveEvent(event);
        acceptFiles(event);
        // Where the files can't be sublayers the cursor says so.
        if (event->source() == this || file_drop::droppedFiles(event->mimeData()).empty()) return;
        QTreeWidgetItem* under = nullptr;
        int index = -1;
        if (!placeFor(itemAt(event->position().toPoint()), dropIndicatorPosition(), &under, &index)) event->ignore();
    }

    void dropEvent(QDropEvent* event) override {
        QTreeWidgetItem* dragged = currentItem();
        QTreeWidgetItem* target = itemAt(event->position().toPoint());
        const DropIndicatorPosition position = dropIndicatorPosition();
        const std::vector<std::string> files = file_drop::droppedFiles(event->mimeData());
        const bool own = event->source() == this;
        event->ignore();
        setState(NoState);  // ends the drag without QTreeWidget's own move
        viewport()->update();
        if (!files.empty() && !own) {
            QTreeWidgetItem* under = nullptr;
            int index = -1;
            if (!placeFor(target, position, &under, &index)) return;
            event->setDropAction(Qt::CopyAction);
            event->accept();
            if (onFiles) onFiles(files, under, index);
            return;
        }
        // Rows of another tree aren't this stage's layers.
        if (!own) return;
        if (!dragged || !target || target == dragged || !dragged->parent() || target->parent() != dragged->parent() ||
            (position != AboveItem && position != BelowItem)) {
            return;
        }
        QTreeWidgetItem* parent = dragged->parent();
        int to = parent->indexOfChild(target) + (position == BelowItem ? 1 : 0);
        if (to > parent->indexOfChild(dragged)) --to;
        if (onMove) onMove(dragged, to);
    }

private:
    // Where dropped files go. On a layer: its strongest sublayer, as + adds one. Between
    // two sublayers: there. Below everything: the root layer's weakest, `under` null.
    // False beside the root or the session layer, which have no place among sublayers.
    static bool placeFor(QTreeWidgetItem* target, DropIndicatorPosition position, QTreeWidgetItem** under, int* index) {
        if (!target) return true;
        if (position == OnItem) {
            *under = target;
            *index = 0;
            return true;
        }
        if (!target->parent() || (position != AboveItem && position != BelowItem)) return false;
        *under = target->parent();
        *index = (*under)->indexOfChild(target) + (position == BelowItem ? 1 : 0);
        return true;
    }

    // A drag of files is a copy, whatever it offers: a move would delete the file dragged.
    static void acceptFiles(QDragMoveEvent* event) {
        if (file_drop::droppedFiles(event->mimeData()).empty()) return;
        event->setDropAction(Qt::CopyAction);
        event->accept();
    }
};
}  // namespace

LayerEditorViewPanel::LayerEditorViewPanel(StageManager* stageManager, StageRefPtr stage,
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
    toolbarLayout->addStretch(1);

    // + : a new or existing layer, under the selected one (§4).
    m_editNewLayer = new QAction(tr("Edit the New Layer"), this);
    m_editNewLayer->setToolTip(tr("Make a new layer the edit target when it's added"));
    m_editNewLayer->setCheckable(true);
    m_editNewLayer->setChecked(usdcc::ui::appSettings().value(kEditNewLayerKey, true).toBool());
    connect(m_editNewLayer, &QAction::toggled, this, [](bool on) {
        QSettings settings = usdcc::ui::appSettings();
        settings.setValue(kEditNewLayerKey, on);
    });
    auto* add = new usdcc::ui::PanelIconButton(QStringLiteral(":/usdcc/theme/plus.png"),
                                               tr("Add a layer under the selected one"), toolbar);
    add->setPopupMode(QToolButton::InstantPopup);
    auto* addMenu = new QMenu(add);
    connect(addMenu, &QMenu::aboutToShow, this, [this, addMenu]() {
        addMenu->clear();
        populateAddMenu(addMenu, parentForAdd());
    });
    add->setMenu(addMenu);
    toolbarLayout->addWidget(add);
    // Save: the selected layer, else the edit target (§5).
    auto* save = new usdcc::ui::PanelIconButton(QStringLiteral(":/usdcc/theme/save.png"),
                                                tr("Save the selected layer (Ctrl+S)"), toolbar);
    connect(save, &QToolButton::clicked, this, [this]() { saveLayer(layerToSave()); });
    toolbarLayout->addWidget(save);
    // Save All: every unsaved file layer of the stage; greyed while there's none.
    m_saveAll = new usdcc::ui::PanelIconButton(QStringLiteral(":/usdcc/theme/save-all.png"),
                                               tr("Save all unsaved layers"), toolbar);
    connect(m_saveAll, &QToolButton::clicked, this, &LayerEditorViewPanel::saveAll);
    toolbarLayout->addWidget(m_saveAll);

    auto* tree = new LayerTree(container);
    tree->onMove = [this](QTreeWidgetItem* dragged, int index) {
        const std::string identifier = dragged->data(Name, kIdentifierRole).toString().toStdString();
        QMetaObject::invokeMethod(
            this, [this, identifier, index]() { layer_actions::moveLayer(*m_undoManager, currentStage(), identifier, index); },
            Qt::QueuedConnection);
    };
    // Not named `parent`, as the constructor's parameter is.
    tree->onFiles = [this](const std::vector<std::string>& files, QTreeWidgetItem* under, int index) {
        const std::string parentId = under ? under->data(Name, kIdentifierRole).toString().toStdString() : std::string();
        // Queued: the change notice rebuilds this tree, from inside its drop.
        QMetaObject::invokeMethod(
            this, [this, files, parentId, index]() { addLayerFiles(files, parentId, index); }, Qt::QueuedConnection);
    };
    m_tree = tree;
    // DragDrop and not InternalMove, which refuses a drag from outside: the tree's own rows
    // still only move.
    m_tree->setDragDropMode(QAbstractItemView::DragDrop);
    m_tree->setDefaultDropAction(Qt::MoveAction);
    m_tree->setDragEnabled(true);
    m_tree->setColumnCount(ColumnCount);
    m_tree->setHeaderLabels({tr("Layer"), tr("Target"), tr("Mute")});
    m_tree->setUniformRowHeights(true);
    m_tree->setSelectionMode(QAbstractItemView::SingleSelection);
    // Double-click sets the edit target; it must not also fold the layer away.
    m_tree->setExpandsOnDoubleClick(false);
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(Name, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(Target, QHeaderView::ResizeToContents);
    m_tree->header()->setSectionResizeMode(Mute, QHeaderView::ResizeToContents);
    m_tree->header()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    usdcc::ui::scaled::iconSize(m_tree, 12, 12);
    m_tree->setItemDelegateForColumn(Mute, new MuteColumnDelegate(m_tree));
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, &LayerEditorViewPanel::showMenu);
    connect(m_tree, &QTreeWidget::itemClicked, this, &LayerEditorViewPanel::onItemClicked);
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item, int column) {
        if (column == Name) setEditTarget(item->data(Name, kIdentifierRole).toString().toStdString());
    });

    // Delete removes the selected layer, Ctrl+Up/Down moves it.
    auto shortcut = [this](const QKeySequence& keys, std::function<void(const std::string&)> action) {
        auto* sc = new QShortcut(keys, m_tree, nullptr, nullptr, Qt::WidgetShortcut);
        connect(sc, &QShortcut::activated, this, [this, action]() {
            const std::string identifier = selectedIdentifier();
            if (!identifier.empty()) action(identifier);
        });
    };
    shortcut(QKeySequence::Delete, [this](const std::string& id) { removeLayer(id); });
    shortcut(QKeySequence(Qt::CTRL | Qt::Key_Up), [this](const std::string& id) { moveBy(id, -1); });
    shortcut(QKeySequence(Qt::CTRL | Qt::Key_Down), [this](const std::string& id) { moveBy(id, 1); });
    auto* saveShortcut = new QShortcut(QKeySequence::Save, container, nullptr, nullptr, Qt::WidgetWithChildrenShortcut);
    connect(saveShortcut, &QShortcut::activated, this, [this]() { saveLayer(layerToSave()); });

    // The selected layer's properties, under the tree (§6), under a header
    // that folds them away.
    m_propertiesPane = new QWidget(container);
    auto* paneLayout = new QVBoxLayout(m_propertiesPane);
    paneLayout->setContentsMargins(0, 0, 0, 0);
    paneLayout->setSpacing(0);
    auto* headerRow = new QWidget(m_propertiesPane);
    auto* headerLayout = new QHBoxLayout(headerRow);
    usdcc::ui::scaled::margins(headerLayout, 4, 4, 0, 4);
    m_propertiesHeader = new QToolButton(headerRow);
    m_propertiesHeader->setObjectName(QStringLiteral("sectionHeader"));  // as CategorySection's
    m_propertiesHeader->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_propertiesHeader->setArrowType(Qt::DownArrow);
    m_propertiesHeader->setText(tr("Layer Properties"));
    m_propertiesHeader->setCursor(Qt::PointingHandCursor);
    connect(m_propertiesHeader, &QToolButton::clicked, this,
            [this]() { setPropertiesCollapsed(!m_propertiesCollapsed); });
    headerLayout->addWidget(m_propertiesHeader);
    headerLayout->addStretch(1);
    // Edit: every property of the selected layer that can change, in a dialog.
    m_editProperties = properties::iconButton(QStringLiteral(":/usdcc/theme/pencil.png"),
                                              tr("Edit the layer's properties..."), headerRow);
    connect(m_editProperties, &QToolButton::clicked, this, [this]() { editLayerProperties(selectedIdentifier()); });
    headerLayout->addWidget(m_editProperties);
    paneLayout->addWidget(headerRow);
    m_propertiesScroll = new QScrollArea(m_propertiesPane);
    m_propertiesScroll->setWidgetResizable(true);
    m_propertiesScroll->setFrameShape(QFrame::NoFrame);
    m_properties = new QWidget(m_propertiesScroll);
    m_propertiesLayout = new QVBoxLayout(m_properties);
    usdcc::ui::scaled::margins(m_propertiesLayout, 10, 4, 10, 8);
    usdcc::ui::scaled::spacing(m_propertiesLayout, 6);
    m_propertiesScroll->setWidget(m_properties);
    paneLayout->addWidget(m_propertiesScroll, 1);
    // On the selection, not the current item: a click makes a row current
    // before it selects it, so the current row isn't selected yet then.
    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, [this]() {
        if (!m_filling) updateProperties();
    });

    m_splitter = new QSplitter(Qt::Vertical, container);
    m_splitter->addWidget(m_tree);
    m_splitter->addWidget(m_propertiesPane);
    m_splitter->setStretchFactor(0, 3);
    m_splitter->setStretchFactor(1, 2);
    m_splitter->setChildrenCollapsible(false);

    layout->addWidget(toolbar);
    layout->addWidget(m_splitter, 1);
    setContentWidget(container);

    // The edit target's name is drawn in the accent color.
    usdcc::ui::theme::onChanged(this, [this]() { scheduleRefresh(); });
    connect(&AssetAnswers::instance(), &AssetAnswers::changed, this, [this]() { scheduleRefresh(); });

    refreshStageCombo();
    // See ViewportViewPanel's constructor for why this is explicit.
    onStageChanged(currentStage());
}

usdcc::ui::ViewPanel* LayerEditorViewPanel::duplicate(QWidget* parent) const {
    auto* copy = new LayerEditorViewPanel(stageManager(), currentStage(), m_undoManager, windowTitle(), parent);
    copy->restoreSessionState(saveSessionState());
    return copy;
}

void LayerEditorViewPanel::setPropertiesCollapsed(bool collapsed) {
    if (collapsed == m_propertiesCollapsed) return;
    m_propertiesCollapsed = collapsed;
    m_propertiesHeader->setArrowType(collapsed ? Qt::RightArrow : Qt::DownArrow);
    if (collapsed) {
        m_expandedSizes = m_splitter->sizes();
        m_propertiesScroll->hide();
        // Just the header: the tree takes the rest.
        m_propertiesPane->setMaximumHeight(m_propertiesHeader->parentWidget()->sizeHint().height());
    } else {
        m_propertiesPane->setMaximumHeight(QWIDGETSIZE_MAX);
        m_propertiesScroll->show();
        if (m_expandedSizes.size() == 2 && m_expandedSizes[1] > 0) m_splitter->setSizes(m_expandedSizes);
    }
}

QJsonObject LayerEditorViewPanel::saveSessionState() const {
    // While folded, the sizes to unfold to.
    const QList<int> sizes = m_propertiesCollapsed ? m_expandedSizes : m_splitter->sizes();
    QJsonArray sizesJson;
    for (int size : sizes) sizesJson.append(size);
    return {{QStringLiteral("propertiesCollapsed"), m_propertiesCollapsed}, {QStringLiteral("splitterSizes"), sizesJson}};
}

void LayerEditorViewPanel::restoreSessionState(const QJsonObject& state) {
    const QJsonArray sizesJson = state.value(QStringLiteral("splitterSizes")).toArray();
    QList<int> sizes;
    for (const QJsonValue& size : sizesJson) sizes.append(size.toInt());
    const bool collapsed = state.value(QStringLiteral("propertiesCollapsed")).toBool(m_propertiesCollapsed);
    setPropertiesCollapsed(false);
    if (sizes.size() == 2 && sizes[0] > 0 && sizes[1] > 0) m_splitter->setSizes(sizes);
    setPropertiesCollapsed(collapsed);
}

void LayerEditorViewPanel::populateOptionsMenu(QMenu* menu) {
    QAction* saveAllAction = menu->addAction(tr("Save All"), this, &LayerEditorViewPanel::saveAll);
    saveAllAction->setEnabled(!layer_actions::unsavedLayers(currentStage()).empty());
    menu->addSeparator();
    menu->addAction(tr("Refresh"), this, &LayerEditorViewPanel::refresh);
}

void LayerEditorViewPanel::onStageChanged(const StageRefPtr& stage) {
    m_stageChangedConnection = {};
    m_editTargetConnection = {};
    if (stage) {
        // Any edit can make a layer dirty; muting and sublayer changes resync.
        m_stageChangedConnection = stage->changed.connect([this](const StageChanges&) { scheduleRefresh(); });
        m_editTargetConnection = stage->editTargetChanged.connect([this]() { scheduleRefresh(); });
        m_layersSavedConnection = stage->layersSaved.connect([this]() { scheduleRefresh(); });
    } else {
        m_layersSavedConnection = {};
    }
    refresh();
}

const LayerEntry* LayerEditorViewPanel::entryFor(const std::string& identifier) const {
    return findEntry(m_layers, identifier);
}

QTreeWidgetItem* LayerEditorViewPanel::itemFor(const std::string& identifier) const {
    const QString id = qs(identifier);
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
        if ((*it)->data(Name, kIdentifierRole).toString() == id) return *it;
    }
    return nullptr;
}

void LayerEditorViewPanel::refresh() {
    cancelScheduledRefresh();
    // Keep what was collapsed and selected, by layer.
    QSet<QString> collapsed;
    QString selected;
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
        if ((*it)->childCount() && !(*it)->isExpanded()) collapsed.insert((*it)->data(Name, kIdentifierRole).toString());
        if ((*it)->isSelected()) selected = (*it)->data(Name, kIdentifierRole).toString();
    }
    const bool first = m_tree->topLevelItemCount() == 0;

    m_filling = true;
    m_tree->clear();
    m_layers = currentStage() ? layerTree(currentStage()->usdStage()) : std::vector<LayerEntry>();
    for (const LayerEntry& entry : m_layers) addItems(entry, nullptr);
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
        const QString id = (*it)->data(Name, kIdentifierRole).toString();
        const LayerEntry* entry = entryFor(id.toStdString());
        // The session layer starts collapsed; the rest open.
        const bool closed = first ? (entry && entry->session) : collapsed.contains(id);
        (*it)->setExpanded(!closed);
    }
    // The layer just added, else the one selected before.
    if (!m_selectAfterRefresh.empty()) {
        selected = qs(m_selectAfterRefresh);
        m_selectAfterRefresh.clear();
    }
    if (QTreeWidgetItem* item = selected.isEmpty() ? nullptr : itemFor(selected.toStdString())) {
        m_tree->setCurrentItem(item);
    }
    m_filling = false;

    updateProperties();
    m_saveAll->setEnabled(!layer_actions::unsavedLayers(currentStage()).empty());
    notifyOptionsChanged();  // Save All is there when something's unsaved
}

bool LayerEditorViewPanel::saveAll() {
    if (!ViewportViewPanel::saveSetupsWithStage(currentStage(), this)) return false;
    QString error;
    if (!layer_actions::saveAll(currentStage(), &error)) {
        QMessageBox::warning(this, tr("Save All"), error);
        return false;
    }
    return true;
}

void LayerEditorViewPanel::addItems(const LayerEntry& entry, QTreeWidgetItem* parent) {
    auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_tree);
    item->setData(Name, kIdentifierRole, qs(entry.identifier));

    QString name = entry.session           ? tr("Session Layer")
                   : entry.simulationCache ? tr("Simulation cache")
                                           : qs(entry.displayName);
    if (entry.dirty && !entry.simulationCache) name += QStringLiteral(" *");
    if (entry.anonymous && !entry.session && !entry.simulationCache) name += QStringLiteral("  ") + tr("(in memory)");
    if (entry.missing) name += QStringLiteral("  ") + tr("(not found)");
    if (entry.resolving && !entry.muted) name += QStringLiteral("  ") + tr("(resolving...)");
    if (entry.muted) name += QStringLiteral("  ") + tr("(muted)");
    item->setText(Name, name);

    QStringList tip{qs(entry.identifier)};
    if (const QString path = realPath(entry); !path.isEmpty() && path != tip.front()) tip << usdcc::usd::displayPath(path);
    if (!entry.origin.empty()) tip << tr("From the server '%1'").arg(qs(entry.origin));
    if (!entry.authoredPath.empty()) {
        tip << tr("As authored: %1").arg(qs(entry.authoredPath));
        // Which revision, for a server's layer that has them
        // (docs/done/ASSET_PATH_ACTIONS.md §4.2).
        AssetPathContext pinned = pickedPathContext(entry.authoredPath);
        pinned.resolvedPath = entry.identifier;
        pinned.origin = entry.origin;
        if (currentStage()) pinned.environment = stageAssetEnvironment(currentStage()->usdStage());
        if (const QString revision = revisionSummary(pinned); !revision.isEmpty()) tip << tr("Revision: %1").arg(revision);
    }
    if (entry.layer) tip << tr("Format: %1").arg(qs(entry.layer->GetFileFormat()->GetFormatId().GetString()));
    if (!entry.offset.IsIdentity()) {
        tip << tr("Time offset %1, scale %2").arg(entry.offset.GetOffset()).arg(entry.offset.GetScale());
    }
    if (entry.simulationCache) {
        tip << tr(
            "The simulation's frames (Timeline > Simulate): mute it to see the stage as authored. "
            "It is never saved; Reset Simulation clears it.");
    } else if (entry.dirty) {
        tip << tr("Has unsaved changes");
    }
    item->setToolTip(Name, tip.join(QLatin1Char('\n')));

    QFont font = item->font(Name);
    font.setItalic(entry.anonymous);
    font.setBold(entry.editTarget);
    item->setFont(Name, font);
    if (entry.missing) {
        item->setForeground(Name, missingColor());
    } else if (entry.muted) {
        item->setForeground(Name, mutedColor());
    } else if (entry.editTarget) {
        item->setForeground(Name, usdcc::ui::theme::accent());
    }

    if (entry.editTarget) {
        item->setIcon(Target, usdcc::ui::theme::icon(QStringLiteral(":/usdcc/theme/pencil.png")));
        const QString variant = currentStage() ? variantEditText(*currentStage()) : QString();
        item->setToolTip(Target, variant.isEmpty() ? tr("Edits go to this layer")
                                                   : tr("%1, in this layer. Click to edit the layer itself.").arg(variant));
    } else if (layer_actions::canTarget(entry)) {
        item->setToolTip(Target, tr("Click to edit this layer"));
    }

    // Only a sublayer can be dragged, to reorder it among its siblings.
    item->setFlags(layer_actions::canRemove(entry) ? item->flags() | Qt::ItemIsDragEnabled
                                                   : item->flags() & ~Qt::ItemIsDragEnabled);
    // A speaker, struck through while muted, as the Outliner's eye. A click toggles it.
    if (layer_actions::canMute(entry)) {
        item->setData(Mute, kMutedRole, entry.muted);
        item->setIcon(Mute, prim_icons::icon(entry.muted ? QStringLiteral("volume-off") : QStringLiteral("volume")));
        item->setToolTip(Mute, entry.muted ? tr("Muted. Click to compose this layer again")
                                           : tr("Click to mute: leave this layer (and its sublayers) out of the stage"));
    }

    for (const LayerEntry& child : entry.children) addItems(child, item);
}

void LayerEditorViewPanel::onItemClicked(QTreeWidgetItem* item, int column) {
    const std::string identifier = item->data(Name, kIdentifierRole).toString().toStdString();
    if (column == Target) setEditTarget(identifier);
    const QVariant muted = item->data(Mute, kMutedRole);
    if (column == Mute && muted.isValid() && currentStage() && m_undoManager) {
        const bool mute = !muted.toBool();
        // Queued: the change notice rebuilds this tree, item included.
        QMetaObject::invokeMethod(
            this, [this, identifier, mute]() { layer_actions::setMuted(*m_undoManager, currentStage(), identifier, mute); },
            Qt::QueuedConnection);
    }
}

void LayerEditorViewPanel::setEditTarget(const std::string& identifier) {
    const LayerEntry* entry = entryFor(identifier);
    // The current layer too during variant edit mode: that leaves the variant.
    if (entry && (!entry->editTarget || currentStage()->variantEdit())) layer_actions::setEditTarget(currentStage(), *entry);
}

void LayerEditorViewPanel::showMenu(const QPoint& pos) {
    QTreeWidgetItem* item = m_tree->itemAt(pos);
    if (!item) return;
    QMenu menu(window());
    populateLayerMenu(&menu, item->data(Name, kIdentifierRole).toString().toStdString());
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

void LayerEditorViewPanel::populateLayerMenu(QMenu* menu, const std::string& identifier) {
    const LayerEntry* entry = entryFor(identifier);
    if (!entry) return;
    menu->setToolTipsVisible(true);

    QAction* target = menu->addAction(tr("Set as Edit Target"), this, [this, identifier]() { setEditTarget(identifier); });
    target->setEnabled(layer_actions::canTarget(*entry) && (!entry->editTarget || currentStage()->variantEdit()));
    if (layer_actions::canMute(*entry)) {
        const bool muted = entry->muted;
        menu->addAction(muted ? tr("Unmute") : tr("Mute"), this, [this, identifier, muted]() {
            QMetaObject::invokeMethod(
                this,
                [this, identifier, muted]() { layer_actions::setMuted(*m_undoManager, currentStage(), identifier, !muted); },
                Qt::QueuedConnection);
        });
        QAction* others = menu->addAction(tr("Mute Others"), this, [this, identifier]() {
            QMetaObject::invokeMethod(
                this, [this, identifier]() { layer_actions::muteOthers(*m_undoManager, currentStage(), identifier); },
                Qt::QueuedConnection);
        });
        others->setToolTip(tr("Mute every other layer but the ones it's under and its own sublayers"));
        others->setEnabled(layer_actions::canMuteOthers(currentStage(), identifier));
    }

    menu->addSeparator();
    if (layer_actions::canAddTo(*entry)) {
        QMenu* add = menu->addMenu(tr("Add Sublayer"));
        populateAddMenu(add, identifier);
    }
    if (layer_actions::canRemove(*entry)) {
        int index = 0;
        int count = 0;
        layer_actions::sublayerPosition(currentStage(), identifier, &index, &count);
        QAction* up = menu->addAction(tr("Move Up"), this, [this, identifier]() { moveBy(identifier, -1); });
        up->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Up));
        up->setEnabled(index > 0);
        QAction* down = menu->addAction(tr("Move Down"), this, [this, identifier]() { moveBy(identifier, 1); });
        down->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Down));
        down->setEnabled(index + 1 < count);
        QAction* remove = menu->addAction(tr("Remove"), this, [this, identifier]() { removeLayer(identifier); });
        remove->setShortcut(QKeySequence::Delete);
        remove->setToolTip(tr("Take it out of the layer stack; the file stays"));
    }
    QAction* saveAction = menu->addAction(tr("Save"), this, [this, identifier]() { saveLayer(identifier); });
    saveAction->setShortcut(QKeySequence::Save);
    saveAction->setEnabled(entry->layer && entry->dirty && !entry->anonymous);
    if (entry->layer) {
        menu->addAction(tr("Save As..."), this, [this, identifier]() { saveLayerAs(identifier); });
    }
    if (layer_actions::canReload(*entry)) {
        QAction* reload = menu->addAction(tr("Reload"), this, [this, identifier]() { reloadLayer(identifier); });
        reload->setToolTip(tr("Discard its unsaved changes and load it fresh from its file"));
    }
    QAction* flatten =
        menu->addAction(tr("Flatten Sublayers"), this, [this, identifier]() { flattenSublayers(identifier); });
    flatten->setEnabled(layer_actions::canFlatten(*entry));
    flatten->setToolTip(tr("Merge its sublayers into it and take them out of its sublayer list"));
    QAction* flattenFile =
        menu->addAction(tr("Flatten to File..."), this, [this, identifier]() { flattenToFile(identifier); });
    flattenFile->setEnabled(layer_actions::canFlattenToFile(*entry));
    flattenFile->setToolTip(tr("Write it, its sublayers merged in, to a new file; the stage stays as it is"));

    menu->addSeparator();
    const QString id = qs(entry->identifier);
    menu->addAction(tr("Copy Identifier"), this, [id]() { QApplication::clipboard()->setText(id); });

    // The path's block and commands (docs/done/ASSET_PATH_ACTIONS.md §5.4), as written in its
    // parent's sublayer list; the root and session layers are written nowhere. An in-memory
    // layer gets the block too, by its identifier: Show USDA and Show Prims find it.
    if (!currentStage()) return;
    const LayerEntry* parent = findParent(m_layers, identifier);
    AssetPathContext context = layerPathContext(currentStage()->usdStage(), entry->identifier,
                                                parent ? parent->identifier : std::string(), entry->authoredPath);
    context.origin = entry->origin;
    context.state = entry->missing     ? AssetPathContext::State::Missing
                    : entry->resolving ? AssetPathContext::State::Resolving
                                       : AssetPathContext::State::Found;
    context.environment = stageAssetEnvironment(currentStage()->usdStage());
    if (m_undoManager) bindAssetPathUndo(context, *m_undoManager, currentStage());
    addAssetPathActions(menu, context, this);
}

std::string LayerEditorViewPanel::selectedIdentifier() const {
    const QList<QTreeWidgetItem*> selected = m_tree->selectedItems();
    return selected.isEmpty() ? std::string() : selected.front()->data(Name, kIdentifierRole).toString().toStdString();
}

std::string LayerEditorViewPanel::parentForAdd() const {
    const std::string selected = selectedIdentifier();
    if (!selected.empty()) return selected;
    return currentStage() ? currentStage()->usdStage()->GetRootLayer()->GetIdentifier() : std::string();
}

void LayerEditorViewPanel::populateAddMenu(QMenu* menu, const std::string& parent) {
    menu->setToolTipsVisible(true);
    const LayerEntry* entry = entryFor(parent);
    const bool can = entry && layer_actions::canAddTo(*entry);
    const QString under = entry ? (entry->session ? tr("the session layer") : qs(entry->displayName)) : QString();
    for (const auto& [kind, text] : {std::pair{AddKind::InMemory, tr("New In-Memory Layer")},
                                     std::pair{AddKind::NewFile, tr("New Layer File...")},
                                     std::pair{AddKind::Existing, tr("Add Existing Layer...")}}) {
        const AddKind which = kind;
        QAction* action = menu->addAction(text, this, [this, which, parent]() { addLayer(which, parent); });
        action->setEnabled(can);
        if (can) action->setToolTip(tr("As the strongest sublayer of %1").arg(under));
    }
    menu->addSeparator();
    menu->addAction(m_editNewLayer);
}

std::string LayerEditorViewPanel::addLayer(AddKind kind, const std::string& parent, const QString& file) {
    if (!currentStage() || !m_undoManager) return {};
    const LayerEntry* entry = entryFor(parent);
    QString path = file;
    if (kind != AddKind::InMemory && path.isEmpty()) {
        // Start in the parent's folder, where a relative path is shortest.
        const QString dir = entry ? QFileInfo(realPath(*entry)).absolutePath() : QString();
        const QString filter = tr("USD Layers (*.usda *.usd *.usdc);;All Files (*)");
        if (kind == AddKind::NewFile) {
            // On disk or on a server (docs/in-progress/ASSET_PICKER.md §5), in the parent's folder.
            AssetPickerOptions options;
            options.title = tr("New Layer File");
            options.filters = {tr("USD Layers (*.usda *.usd *.usdc)")};
            const std::string parentPath = entry && entry->layer ? entry->layer->GetIdentifier() : std::string();
            options.start = isLocalAssetPath(parentPath) ? dir : QString::fromStdString(parentPath);
            options.context = currentStage()->usdStage()->GetPathResolverContext();
            path = pickSaveAsset(this, options);
        } else {
            // The asset picker (docs/in-progress/ASSET_PICKER.md): a layer on disk or on a server,
            // in the parent's folder, where a relative path is shortest.
            AssetPickerOptions options;
            options.title = tr("Add Existing Layer");
            options.filters = {tr("USD Layers (*.usda *.usd *.usdc)")};
            const QString parentPath = entry ? QString::fromStdString(entry->layer ? entry->layer->GetIdentifier() : std::string())
                                             : QString();
            options.start = isLocalAssetPath(parentPath.toStdString()) ? dir : parentPath;
            options.context = currentStage()->usdStage()->GetPathResolverContext();
            path = pickAsset(this, options);
        }
        if (path.isEmpty()) return {};
        if (kind == AddKind::NewFile && QFileInfo(path).suffix().isEmpty()) path += QStringLiteral(".usda");
    }
    QString error;
    std::string added;
    switch (kind) {
        case AddKind::InMemory:
            added = layer_actions::addInMemoryLayer(*m_undoManager, currentStage(), parent, &error);
            break;
        case AddKind::NewFile:
            added = layer_actions::addNewLayerFile(*m_undoManager, currentStage(), parent, path.toStdString(), &error);
            break;
        case AddKind::Existing:
            added = layer_actions::addExistingLayer(*m_undoManager, currentStage(), parent, path.toStdString(), &error);
            break;
    }
    if (added.empty()) {
        if (file.isEmpty()) QMessageBox::warning(this, tr("Add Layer"), error);  // not from a test or script
        return {};
    }
    // An existing layer is often added to look at; a new one to edit in.
    if (kind != AddKind::Existing && m_editNewLayer->isChecked()) {
        currentStage()->setEditTargetLayer(PXR_NS::SdfLayer::Find(added));
    }
    m_selectAfterRefresh = added;
    return added;
}

int LayerEditorViewPanel::addLayerFiles(const std::vector<std::string>& files, const std::string& parent, int index) {
    const StageRefPtr stage = currentStage();
    if (!stage || !m_undoManager) return 0;
    const std::string parentId = parent.empty() ? stage->usdStage()->GetRootLayer()->GetIdentifier() : parent;
    const PXR_NS::SdfLayerHandle parentLayer = PXR_NS::SdfLayer::Find(parentId);
    int at = index < 0 && parentLayer ? static_cast<int>(parentLayer->GetNumSubLayerPaths()) : std::max(index, 0);
    QStringList errors;
    int added = 0;
    for (const std::string& file : files) {
        QString error;
        const std::string layer = layer_actions::addExistingLayer(*m_undoManager, stage, parentId, file, &error, at);
        if (layer.empty()) {
            errors << error;
            continue;
        }
        ++added;
        ++at;  // the next one after it: the files keep their order
        m_selectAfterRefresh = layer;
    }
    if (!errors.isEmpty()) {
        const core::ToastRequest toast{.kind = core::ToastKind::Warning,
                                       .title = (added > 0 ? tr("Some files weren't added") : tr("No sublayer was added")).toStdString()};
        USDCC_LOG_TOAST_AS(core::LogLevel::Warning, "usdcc.stage", toast, "{}", errors.join(QLatin1Char('\n')).toStdString());
    }
    return added;
}

void LayerEditorViewPanel::removeLayer(const std::string& identifier) {
    if (!currentStage() || !m_undoManager) return;
    // Queued: the change notice rebuilds this tree, from inside a menu or a shortcut.
    QMetaObject::invokeMethod(
        this, [this, identifier]() { layer_actions::removeLayer(*m_undoManager, currentStage(), identifier); },
        Qt::QueuedConnection);
}

void LayerEditorViewPanel::reloadLayer(const std::string& identifier) {
    const LayerEntry* entry = entryFor(identifier);
    if (!entry || !currentStage() || !m_undoManager) return;
    const QString name = qs(entry->displayName);
    const bool undoable = layer_actions::reloadIsUndoable(*entry);
    QUndoStack* stack = m_undoManager->stack(currentStage());
    const bool losesHistory = !undoable && stack && stack->count() > 0;
    // Asked only when something would be lost: unsaved changes, or undo history.
    if (entry->dirty || losesHistory) {
        QString text = entry->dirty ? tr("%1 has unsaved changes. Reloading discards them and loads the layer as "
                                         "it is in its file.")
                                          .arg(name)
                                    : tr("Reloading %1 loads it as it is in its file.").arg(name);
        text += QStringLiteral("\n\n");
        text += undoable ? tr("You can undo it to get the changes back.")
                         : tr("This layer can't be reloaded as an undo step, so it can't be undone, and the "
                              "stage's undo history is cleared.");
        QMessageBox box(QMessageBox::Warning, tr("Reload Layer"), text, QMessageBox::Cancel, this);
        QPushButton* reload = box.addButton(tr("Reload"), QMessageBox::DestructiveRole);
        box.setDefaultButton(QMessageBox::Cancel);
        box.exec();
        if (box.clickedButton() != reload) return;
    }
    QString error;
    if (!layer_actions::reloadLayer(*m_undoManager, currentStage(), identifier, &error)) {
        QMessageBox::warning(this, tr("Reload Layer"), error);
    }
}

bool LayerEditorViewPanel::flattenSublayers(const std::string& identifier) {
    const LayerEntry* entry = entryFor(identifier);
    if (!entry || !currentStage() || !m_undoManager || !layer_actions::canFlatten(*entry)) return false;
    const QString name = entry->session ? tr("the session layer") : qs(entry->displayName);
    // Asked only when something would be lost: unsaved files leaving, or undo history.
    QStringList unsaved;
    std::function<void(const std::vector<LayerEntry>&)> collect = [&](const std::vector<LayerEntry>& entries) {
        for (const LayerEntry& child : entries) {
            if (child.dirty && !child.anonymous) unsaved << qs(child.displayName);
            collect(child.children);
        }
    };
    collect(entry->children);
    QUndoStack* stack = m_undoManager->stack(currentStage());
    const bool undoable = layer_actions::reloadIsUndoable(*entry);
    const bool losesHistory = !undoable && stack && stack->count() > 0;
    if (!unsaved.isEmpty() || losesHistory) {
        QStringList text;
        if (!unsaved.isEmpty()) {
            text << (unsaved.size() == 1
                         ? tr("%1 has unsaved changes. They're merged into %2, but its file stays as it is and "
                              "won't be asked about when the stage closes.")
                         : tr("%1 have unsaved changes. They're merged into %2, but their files stay as they are "
                              "and won't be asked about when the stage closes."))
                        .arg(unsaved.join(QStringLiteral(", ")), name);
        }
        if (losesHistory) {
            text << tr("%1 can't be flattened as an undo step, so it can't be undone, and the stage's undo history "
                       "is cleared.")
                        .arg(name);
        }
        QMessageBox box(QMessageBox::Warning, tr("Flatten Sublayers"), text.join(QStringLiteral("\n\n")),
                        QMessageBox::Cancel, this);
        QPushButton* flatten = box.addButton(tr("Flatten"), QMessageBox::DestructiveRole);
        box.setDefaultButton(QMessageBox::Cancel);
        box.exec();
        if (box.clickedButton() != flatten) return false;
    }
    QString error;
    if (!layer_actions::flattenSublayers(*m_undoManager, currentStage(), identifier, &error)) {
        QMessageBox::warning(this, tr("Flatten Sublayers"), error);
        return false;
    }
    m_selectAfterRefresh = identifier;
    return true;
}

bool LayerEditorViewPanel::flattenToFile(const std::string& identifier, const QString& file) {
    const LayerEntry* entry = entryFor(identifier);
    if (!entry || !currentStage() || !layer_actions::canFlattenToFile(*entry)) return false;
    QString path = file;
    if (path.isEmpty()) {
        const QString name = entry->session ? QStringLiteral("session") : QFileInfo(qs(entry->displayName)).completeBaseName();
        const QString real = realPath(*entry);
        const QString dir = real.isEmpty() ? QString() : QFileInfo(real).absolutePath();
        AssetPickerOptions options;
        options.title = tr("Flatten %1 to File").arg(qs(entry->displayName));
        options.filters = {tr("USD Layers (*.usda *.usd *.usdc)")};
        const std::string layerIdentifier = entry->layer ? entry->layer->GetIdentifier() : std::string();
        options.start = !layerIdentifier.empty() && !isLocalAssetPath(layerIdentifier)
                            ? QString::fromStdString(layerIdentifier).section(QLatin1Char('/'), 0, -2) + QLatin1Char('/') +
                                  name + QStringLiteral("_flat.usda")
                            : QDir(dir).filePath(name + QStringLiteral("_flat.usda"));
        options.context = currentStage()->usdStage()->GetPathResolverContext();
        path = pickSaveAsset(this, options);
        if (path.isEmpty()) return false;
        if (QFileInfo(path).suffix().isEmpty()) path += QStringLiteral(".usda");
    }
    QString error;
    if (!layer_actions::flattenToFile(currentStage(), identifier, path.toStdString(), &error)) {
        if (file.isEmpty()) QMessageBox::warning(this, tr("Flatten to File"), error);  // not from a test or script
        return false;
    }
    return true;
}

std::string LayerEditorViewPanel::layerToSave() const {
    const std::string selected = selectedIdentifier();
    if (!selected.empty()) return selected;
    const LayerEntry* target = findTarget(m_layers);
    return target ? target->identifier : std::string();
}

// By the layer itself rather than this panel's last refresh, which may not
// have seen it yet (a layer added a moment ago).
bool LayerEditorViewPanel::saveLayer(const std::string& identifier) {
    const PXR_NS::SdfLayerHandle layer = PXR_NS::SdfLayer::Find(identifier);
    if (!layer || !currentStage()) return false;
    if (layer->IsAnonymous()) return !saveLayerAs(identifier).empty();  // nowhere to save it yet
    QString error;
    if (!layer_actions::saveLayer(currentStage(), layer, &error)) {
        QMessageBox::warning(this, tr("Save Layer"), error);
        return false;
    }
    return true;
}

std::string LayerEditorViewPanel::saveLayerAs(const std::string& identifier, const QString& file) {
    const PXR_NS::SdfLayerHandle layer = PXR_NS::SdfLayer::Find(identifier);
    if (!layer || !currentStage() || !m_undoManager) return {};
    const QString name = qs(layer->GetDisplayName());
    QString path = file;
    if (path.isEmpty()) {
        const QString current = qs(layer->GetRealPath());
        AssetPickerOptions options;
        options.title = tr("Save %1 As").arg(name);
        options.filters = {tr("USD Layers (*.usda *.usd *.usdc)")};
        // An in-memory layer: its name, in the folder files were last picked from.
        const QString recent = recentAssetFolders().value(0, QDir::homePath());
        const QString fileName = name + QStringLiteral(".usda");
        options.start = !current.isEmpty()                       ? qs(displayAssetPath(current.toStdString()))
                        : isLocalAssetPath(recent.toStdString()) ? QDir(recent).filePath(fileName)
                                                                 : recent + fileName;  // a server's ends with '/'
        options.context = currentStage()->usdStage()->GetPathResolverContext();
        path = pickSaveAsset(this, options);
        if (path.isEmpty()) return {};
        if (QFileInfo(path).suffix().isEmpty()) path += QStringLiteral(".usda");
    }
    const bool inMemory = layer->IsAnonymous();
    QString error;
    const std::string saved =
        layer_actions::saveLayerAs(*m_undoManager, currentStage(), identifier, path.toStdString(), &error);
    if (saved.empty()) {
        if (file.isEmpty()) QMessageBox::warning(this, tr("Save Layer As"), error);
        return {};
    }
    if (inMemory) m_selectAfterRefresh = saved;  // the file took its place
    return saved;
}

void LayerEditorViewPanel::updateProperties() {
    const std::string identifier = selectedIdentifier();
    const LayerEntry* entry = identifier.empty() ? nullptr : entryFor(identifier);
    const bool sublayer = entry && !entry->root && !entry->session;
    // Rebuilt for another layer; for the same one only its values change, so
    // a field being typed in keeps its text.
    const std::string key = entry ? identifier + (sublayer ? "|sublayer" : "") + (entry->layer ? "" : "|missing")
                                  : std::string();
    m_editProperties->setEnabled(entry && entry->layer && currentStage() && m_undoManager);
    if (key != m_propertiesFor || m_properties->findChildren<QWidget*>().isEmpty()) {
        m_propertiesFor = key;
        rebuildProperties(entry, sublayer);
    }
    if (!entry) return;
    for (const PropertyField& field : m_fields) {
        if (field.update) field.update(*entry);
        if (field.editor->isAncestorOf(QApplication::focusWidget())) continue;
        field.editor->setValue(field.value(*entry));
        if (field.authored) field.row->setUnauthored(!field.authored(*entry));
    }
}

void LayerEditorViewPanel::rebuildProperties(const LayerEntry* entry, bool sublayer) {
    m_fields.clear();
    while (QLayoutItem* item = m_propertiesLayout->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    auto note = [this](const QString& text) {
        auto* label = new QLabel(text, m_properties);
        label->setObjectName(QStringLiteral("propertyNote"));
        label->setWordWrap(true);
        m_propertiesLayout->addWidget(label);
    };
    if (!entry) {
        note(tr("Select a layer to see its properties."));
        m_propertiesLayout->addStretch(1);
        return;
    }
    if (!entry->layer) {
        note(entry->muted ? tr("Muted, and not open: unmute it to see its properties.")
                          : tr("Not found: %1").arg(usdcc::usd::displayPath(qs(entry->identifier))));
        m_propertiesLayout->addStretch(1);
        return;
    }

    using namespace usdcc::usd::properties;
    // Every row read-only: the header's pencil edits them, in a dialog.
    auto addField = [this](const QString& label, PropertyEditor* editor, std::function<PXR_NS::VtValue(const LayerEntry&)> value,
                           std::function<bool(const LayerEntry&)> authored = {}) {
        editor->setReadOnly(true);
        auto* row = new PropertyRow(label, editor, m_properties);
        row->setLabelWidth(130);
        m_propertiesLayout->addWidget(row);
        m_fields.push_back({row, editor, std::move(value), std::move(authored)});
        return editor;
    };
    auto readOnly = [&](const QString& label, std::function<PXR_NS::VtValue(const LayerEntry&)> value) {
        addField(label, createPropertyEditor(PXR_NS::SdfValueTypeNames->String), std::move(value));
    };
    auto text = [](const std::string& s) { return PXR_NS::VtValue(s); };

    readOnly(tr("Identifier"), [text](const LayerEntry& e) { return text(e.identifier); });
    readOnly(tr("File"), [text](const LayerEntry& e) {
        const QString path = realPath(e);
        return text(path.isEmpty() ? tr("(in memory)").toStdString() : usdcc::usd::displayPath(path).toStdString());
    });
    readOnly(tr("Format"), [text](const LayerEntry& e) { return text(e.layer->GetFileFormat()->GetFormatId().GetString()); });

    if (sublayer) {
        // Its offset and scale in the parent's subLayerOffsets.
        auto offsetField = [&](const QString& label, bool scale) {
            addField(
                label, createPropertyEditor(PXR_NS::SdfValueTypeNames->Double),
                [scale](const LayerEntry& e) { return PXR_NS::VtValue(scale ? e.offset.GetScale() : e.offset.GetOffset()); },
                [](const LayerEntry& e) { return !e.offset.IsIdentity(); });
        };
        offsetField(tr("Time Offset"), false);
        offsetField(tr("Time Scale"), true);
    }

    // The default prim, as authored (a root prim's name, or a path).
    {
        addField(
            tr("Default Prim"), createPropertyEditor(PXR_NS::SdfValueTypeNames->String), [text](const LayerEntry& e) { return text(e.layer->GetDefaultPrim().GetString()); },
            [](const LayerEntry& e) { return e.layer->HasDefaultPrim(); });
    }

    // Up axis and meters per unit, as this layer says (UsdGeom's fallback
    // when it doesn't). A sublayer saying otherwise than the stage gets a
    // warning: its content is likely to come in rotated or scaled.
    const bool checkStage = !entry->root && !entry->session;
    auto info = [](const LayerEntry& e, const PXR_NS::TfToken& key) { return e.layer->GetPseudoRoot()->GetInfo(key); };
    auto hasInfo = [](const LayerEntry& e, const PXR_NS::TfToken& key) { return e.layer->GetPseudoRoot()->HasInfo(key); };
    {
        PropertyEditor* editor = createPropertyEditor(PXR_NS::SdfValueTypeNames->String);
        auto axisOf = [info, hasInfo](const LayerEntry& e) {
            const PXR_NS::VtValue value = info(e, PXR_NS::UsdGeomTokens->upAxis);
            return hasInfo(e, PXR_NS::UsdGeomTokens->upAxis) && value.IsHolding<PXR_NS::TfToken>()
                       ? value.UncheckedGet<PXR_NS::TfToken>()
                       : PXR_NS::UsdGeomGetFallbackUpAxis();
        };
        addField(
            tr("Up Axis"), editor, [text, axisOf](const LayerEntry& e) { return text(axisOf(e).GetString()); },
            [hasInfo](const LayerEntry& e) { return hasInfo(e, PXR_NS::UsdGeomTokens->upAxis); });
        properties::PropertyRow* row = m_fields.back().row;
        m_fields.back().update = [this, row, axisOf, hasInfo, checkStage](const LayerEntry& e) {
            QString warning;
            QString tip;
            if (checkStage && currentStage() && hasInfo(e, PXR_NS::UsdGeomTokens->upAxis)) {
                const PXR_NS::TfToken stageAxis = PXR_NS::UsdGeomGetStageUpAxis(currentStage()->usdStage());
                const PXR_NS::TfToken axis = axisOf(e);
                if (axis != stageAxis) {
                    warning = tr("The stage is %1 up").arg(qs(stageAxis.GetString()));
                    tip = tr("This layer is %1 up, the stage it's in %2 up: its content may come in rotated.")
                              .arg(qs(axis.GetString()), qs(stageAxis.GetString()));
                }
            }
            row->setSubLine(warning, tip, properties::PropertyRow::SubLineTone::Caution);
        };
    }
    {
        PropertyEditor* editor = createPropertyEditor(PXR_NS::SdfValueTypeNames->String);
        auto unitsOf = [info, hasInfo](const LayerEntry& e) {
            const PXR_NS::VtValue value = info(e, PXR_NS::UsdGeomTokens->metersPerUnit);
            return hasInfo(e, PXR_NS::UsdGeomTokens->metersPerUnit) && value.IsHolding<double>()
                       ? value.UncheckedGet<double>()
                       : PXR_NS::UsdGeomLinearUnits::centimeters;
        };
        addField(
            tr("Meters per Unit"), editor,
            [unitsOf](const LayerEntry& e) { return PXR_NS::VtValue(unitsText(unitsOf(e)).toStdString()); },
            [hasInfo](const LayerEntry& e) { return hasInfo(e, PXR_NS::UsdGeomTokens->metersPerUnit); });
        properties::PropertyRow* row = m_fields.back().row;
        m_fields.back().update = [this, row, unitsOf, hasInfo, checkStage](const LayerEntry& e) {
            QString warning;
            QString tip;
            if (checkStage && currentStage() && hasInfo(e, PXR_NS::UsdGeomTokens->metersPerUnit)) {
                const double stageUnits = PXR_NS::UsdGeomGetStageMetersPerUnit(currentStage()->usdStage());
                const double units = unitsOf(e);
                if (!PXR_NS::UsdGeomLinearUnitsAre(units, stageUnits)) {
                    warning = tr("The stage uses %1").arg(unitsText(stageUnits));
                    tip = tr("This layer uses %1, the stage it's in %2: its content may come in %3 times too %4.")
                              .arg(unitsText(units), unitsText(stageUnits))
                              .arg(units > stageUnits ? units / stageUnits : stageUnits / units, 0, 'g', 4)
                              .arg(units > stageUnits ? tr("small") : tr("large"));
                }
            }
            row->setSubLine(warning, tip, properties::PropertyRow::SubLineTone::Caution);
        };
    }

    // The layer's time metadata: shown unauthored (with USD's fallback) until set.
    struct TimeField {
        QString label;
        double (PXR_NS::SdfLayer::*get)() const;
        bool (PXR_NS::SdfLayer::*has)() const;
    };
    for (const TimeField& field : {TimeField{tr("Start Time Code"), &PXR_NS::SdfLayer::GetStartTimeCode,
                                             &PXR_NS::SdfLayer::HasStartTimeCode},
                                   TimeField{tr("End Time Code"), &PXR_NS::SdfLayer::GetEndTimeCode,
                                             &PXR_NS::SdfLayer::HasEndTimeCode},
                                   TimeField{tr("Time Codes per Second"), &PXR_NS::SdfLayer::GetTimeCodesPerSecond,
                                             &PXR_NS::SdfLayer::HasTimeCodesPerSecond},
                                   TimeField{tr("Frames per Second"), &PXR_NS::SdfLayer::GetFramesPerSecond,
                                             &PXR_NS::SdfLayer::HasFramesPerSecond}}) {
        const TimeField f = field;
        addField(
            f.label, createPropertyEditor(PXR_NS::SdfValueTypeNames->Double),
            [f](const LayerEntry& e) { return PXR_NS::VtValue(((*e.layer).*f.get)()); },
            [f](const LayerEntry& e) { return ((*e.layer).*f.has)(); });
    }

    struct TextField {
        QString label;
        std::string (PXR_NS::SdfLayer::*get)() const;
    };
    for (const TextField& field : {TextField{tr("Comment"), &PXR_NS::SdfLayer::GetComment},
                                   TextField{tr("Documentation"), &PXR_NS::SdfLayer::GetDocumentation}}) {
        const TextField f = field;
        addField(f.label, createPropertyEditor(PXR_NS::SdfValueTypeNames->String), [f, text](const LayerEntry& e) { return text(((*e.layer).*f.get)()); }, [f](const LayerEntry& e) { return !((*e.layer).*f.get)().empty(); });
    }
    m_propertiesLayout->addStretch(1);
}

bool LayerEditorViewPanel::editLayerProperties(const std::string& identifier) {
    layer_actions::LayerProperties current;
    bool sublayer = false;
    if (!currentStage() || !m_undoManager ||
        !layer_actions::layerProperties(currentStage(), identifier, &current, &sublayer)) {
        return false;
    }
    LayerPropertiesDialog dialog(PXR_NS::SdfLayer::Find(identifier), current, sublayer, this);
    if (dialog.exec() != QDialog::Accepted) return false;
    const bool changed = layer_actions::setLayerProperties(*m_undoManager, currentStage(), identifier, dialog.values());
    scheduleRefresh();  // a muted layer's edits send no change notice
    return changed;
}

void LayerEditorViewPanel::moveBy(const std::string& identifier, int delta) {
    int index = 0;
    if (!m_undoManager || !layer_actions::sublayerPosition(currentStage(), identifier, &index, nullptr)) return;
    m_selectAfterRefresh = identifier;
    QMetaObject::invokeMethod(
        this,
        [this, identifier, index, delta]() {
            layer_actions::moveLayer(*m_undoManager, currentStage(), identifier, index + delta);
        },
        Qt::QueuedConnection);
}

}  // namespace usdcc::usd
