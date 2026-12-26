#include "usdcc/usd/outliner_view_panel.h"
#include "usdcc/usd/share/presence.h"

#include "usdcc/core/log.h"
#include "usdcc/ui/scaled_metrics.h"
#include "usdcc/ui/settings.h"
#include "usdcc/usd/file_drop.h"
#include "usdcc/usd/prim_drop.h"
#include "usdcc/usd/outliner_item_delegate.h"
#include "usdcc/usd/prim_tree_filter.h"
#include "usdcc/usd/prim_actions.h"
#include "usdcc/usd/prim_clipboard.h"
#include "usdcc/usd/prim_context_menu.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/usd_prim_tree_model.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/usd/editTarget.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/primFlags.h>
#include <pxr/usd/usd/stage.h>

#include <QJsonArray>
#include <QAction>
#include <QApplication>
#include <QCursor>
#include <QCheckBox>
#include <QDropEvent>
#include <QEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QScrollBar>
#include <QSet>
#include <QSettings>
#include <QShortcut>
#include <QTimer>
#include <QTreeView>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <functional>
#include <utility>

namespace usdcc::usd {

namespace {
constexpr auto kExpandToSelectionKey = "Outliner/expandToSelection";
constexpr auto kAskBeforeMovingKey = "Outliner/askBeforeMovingAcrossLayers";

// A QTreeView that opens many rows at once. expand() on a shown row looks for it among the
// shown rows and lays out again those below it, so opening the 21k ancestors of 100k selected
// prims one at a time was quadratic (#214). With a layout pending, expand() only notes the
// row, and that one layout opens them all.
//
// It also scrolls sideways once a deep row's name no longer fits: the name column is as wide
// as the widest row Qt measures (those shown and up to a thousand around them, see
// QHeaderView::resizeContentsPrecision), and never narrower than the view. The eye stays at
// the view's right edge (OutlinerItemDelegate::checkRect).
class OutlinerTree : public QTreeView {
public:
    explicit OutlinerTree(QWidget* parent) : QTreeView(parent) {
        setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
        header()->setStretchLastSection(false);
        header()->setSectionResizeMode(QHeaderView::Fixed);  // fitted here
        // Scrolling down shows other rows, perhaps deeper ones.
        connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this]() { scheduleFit(); });
    }

    void expandRows(const std::vector<QModelIndex>& indexes) {
        if (indexes.size() > 1) scheduleDelayedItemsLayout();
        for (const QModelIndex& index : indexes) expand(index);
    }

    // Qt's puts a column wider than the view at its left edge, so a click on a deep row
    // would throw the view back to the roots. This keeps the sideways position while the
    // row's start (its arrow) and name show, and otherwise brings the row's start to the
    // left edge.
    void scrollTo(const QModelIndex& index, ScrollHint hint = EnsureVisible) override {
        QScrollBar* bar = horizontalScrollBar();
        const int x = bar->value();
        QTreeView::scrollTo(index, hint);
        if (!index.isValid()) return;
        // Expand to Selection asks right after opening the rows, before the column has grown.
        fit();
        if (header()->sectionSize(0) <= viewport()->width()) return;
        bar->setValue(x);
        const QRect rect = visualRect(index);  // after the indentation
        const int start = rect.left() - indentation();
        const int width = sizeHintForIndex(index).width();
        if (start < 0 || rect.left() + width > viewport()->width()) bar->setValue(x + start);
    }

    // Told the keys held with each drag event, for the model to give its drops.
    void setDropModifiers(std::function<void(Qt::KeyboardModifiers)> set) { m_setDropModifiers = std::move(set); }

protected:
    void updateGeometries() override {
        QTreeView::updateGeometries();  // rows shown, opened, closed, the view resized...
        scheduleFit();
    }

    // A drag of files is taken as a copy whatever its source offers (docs/done/FILE_DROP.md
    // §6): Explorer offers a move with Shift held, and would delete the file it dragged. The
    // view accepts the action proposed, so it's put right after each event.
    void dragEnterEvent(QDragEnterEvent* event) override {
        noteModifiers(event);
        QTreeView::dragEnterEvent(event);
        acceptAsCopy(event);
    }
    void dragMoveEvent(QDragMoveEvent* event) override {
        noteModifiers(event);
        QTreeView::dragMoveEvent(event);
        acceptAsCopy(event);
    }
    void dropEvent(QDropEvent* event) override {
        noteModifiers(event);
        QTreeView::dropEvent(event);
        acceptAsCopy(event);
    }

    void dataChanged(const QModelIndex& topLeft, const QModelIndex& bottomRight, const QList<int>& roles) override {
        QTreeView::dataChanged(topLeft, bottomRight, roles);
        if (roles.isEmpty() || roles.contains(Qt::DisplayRole)) scheduleFit();  // a rename
    }

    void scrollContentsBy(int dx, int dy) override {
        QTreeView::scrollContentsBy(dx, dy);
        // Qt moves what's drawn and paints the strip uncovered, but the eyes stay put.
        if (dx != 0) viewport()->update();
    }

private:
    void noteModifiers(const QDropEvent* event) {
        if (m_setDropModifiers) m_setDropModifiers(event->modifiers());
    }
    static void acceptAsCopy(QDropEvent* event) {
        if (!event->isAccepted() || !event->mimeData()->hasUrls()) return;
        if (event->mimeData()->hasFormat(QString::fromLatin1(kPrimPathsMimeType))) return;  // its own rows
        event->setDropAction(Qt::CopyAction);
        event->accept();
    }

    std::function<void(Qt::KeyboardModifiers)> m_setDropModifiers;

    void scheduleFit() {
        if (m_fitPending) return;
        m_fitPending = true;
        QTimer::singleShot(0, this, [this]() {
            if (m_fitPending) fit();
        });
    }

    void fit() {
        m_fitPending = false;
        const int width = std::max(viewport()->width(), sizeHintForColumn(0));
        if (header()->sectionSize(0) == width) return;
        header()->resizeSection(0, width);
        QTreeView::updateGeometries();  // the scroll bar's new range, now
    }

    bool m_fitPending = false;
};
}  // namespace

OutlinerViewPanel::OutlinerViewPanel(StageManager* stageManager, StageRefPtr stage,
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

    m_expandToSelection = new QAction(tr("Expand to Selection"), this);
    m_expandToSelection->setToolTip(
        tr("Expand the tree down to the selected prims whenever the selection changes, wherever it was made"));
    m_expandToSelection->setCheckable(true);
    m_expandToSelection->setChecked(usdcc::ui::appSettings().value(kExpandToSelectionKey, true).toBool());

    m_model = new UsdPrimTreeModel(this);
    m_proxy = new PrimTreeFilterProxy(this);
    m_proxy->setPrimModel(m_model);
    auto* tree = new OutlinerTree(container);
    tree->setDropModifiers([this](Qt::KeyboardModifiers modifiers) { m_model->setDropModifiers(modifiers); });
    m_treeView = tree;
    m_treeView->setModel(m_proxy);
    // Prim icons, and the active checkbox at the row's right edge.
    auto* delegate = new OutlinerItemDelegate(m_treeView);
    m_treeView->setItemDelegate(delegate);
    // Every row is one line with a 16 px icon (the delegate doesn't size rows), so the
    // view needn't ask each of 100k+ rows for its height.
    m_treeView->setUniformRowHeights(true);
    // Who else has a prim selected, on a shared stage (docs/done/SHARED_STAGE.md §8).
    delegate->setPeerMarks([this](const QModelIndex& index) {
        const StageRefPtr& current = currentStage();
        if (!current) return std::vector<QColor>();
        const PXR_NS::UsdStage* usdStage = get_pointer(current->usdStage());
        auto& presence = usdcc::usd::share::PresenceHub::instance();
        if (presence.peers(usdStage).empty()) return std::vector<QColor>();
        return presence.colorsSelecting(usdStage, m_model->pathForIndex(m_proxy->mapToSource(index)));
    });
    connect(&usdcc::usd::share::PresenceHub::instance(), &usdcc::usd::share::PresenceHub::peersChanged, this,
            [this](const PXR_NS::UsdStage* presenceStage) {
                if (currentStage() && get_pointer(currentStage()->usdStage()) == presenceStage) m_treeView->viewport()->update();
            });
    usdcc::ui::scaled::iconSize(m_treeView, 16, 16);
    m_treeView->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_treeView->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    // DragDrop: its own rows, which move, and files from outside (docs/done/FILE_DROP.md
    // §6). The drop only asks (dropRequested, and the model's foreign drop).
    m_treeView->setDragEnabled(true);
    m_treeView->setAcceptDrops(true);
    m_treeView->setDropIndicatorShown(true);
    m_treeView->setDragDropMode(QAbstractItemView::DragDrop);
    m_treeView->setDefaultDropAction(Qt::MoveAction);
    m_treeView->setAutoExpandDelay(600);
    m_treeView->viewport()->installEventFilter(this);

    m_dropNote = new QLabel(container);
    m_dropNote->setObjectName(QStringLiteral("propertyNote"));
    m_dropNote->setWordWrap(true);
    usdcc::ui::scaled::margins(m_dropNote, 8, 4, 8, 4);
    m_dropNote->hide();

    // A search and the types to show, on a row of their own below the toolbar.
    auto* filterRow = new QWidget(container);
    filterRow->setObjectName(QStringLiteral("panelToolbar"));
    filterRow->setAttribute(Qt::WA_StyledBackground);
    auto* filterLayout = new QHBoxLayout(filterRow);
    usdcc::ui::scaled::margins(filterLayout, 4, 0, 4, 4);
    m_filterBar = new PrimTreeFilterBar(m_treeView, m_proxy, filterRow);
    filterLayout->addWidget(m_filterBar);

    layout->addWidget(toolbar);
    layout->addWidget(filterRow);
    layout->addWidget(m_treeView, 1);
    layout->addWidget(m_dropNote);

    setContentWidget(container);

    connect(m_treeView->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            &OutlinerViewPanel::onTreeSelectionChanged);
    // A prim the filter hides stays selected; the tree shows it selected again once the filter
    // lets it through. Passing the tree's loss on would also change the model's rows (the
    // ancestors' tint) while the proxy is still rearranging them, which crashes.
    connect(m_filterBar, &PrimTreeFilterBar::filterAboutToChange, this, [this]() { m_filterChanging = true; });
    connect(m_filterBar, &PrimTreeFilterBar::filterApplied, this, [this]() {
        m_filterChanging = false;
        // this->: the constructor parameter `stageManager` shadows the accessor here.
        if (currentStage()) onStageSelectionChanged(currentStage(), this->stageManager()->selectedPaths(currentStage()));
    });
    // The checkbox and the name editor ask; the edits are undo steps here.
    connect(m_model, &UsdPrimTreeModel::activeChangeRequested, this, [this](const PXR_NS::SdfPath& path, bool active) {
        if (currentStage()) prim_actions::setActive(*m_undoManager, currentStage(), {path}, active);
    });
    connect(m_model, &UsdPrimTreeModel::renameRequested, this, [this](const PXR_NS::SdfPath& path, const std::string& name) {
        if (currentStage()) prim_actions::rename(*m_undoManager, currentStage(), path, name, this->stageManager()->stages());
    });
    connect(m_model, &UsdPrimTreeModel::dropHint, this, [this](const QString& note) {
        m_dropNote->setText(note);
        m_dropNote->setVisible(!note.isEmpty());
    });
    // Files from the file manager: a reference under the row, or at the position between
    // two rows, and an import for another format (docs/done/FILE_DROP.md §2).
    m_model->setForeignDrop({QStringLiteral("text/uri-list")}, [this](const UsdPrimTreeModel::ForeignDrop& drop, QString* note) {
        const StageRefPtr current = currentStage();
        if (!current || !m_undoManager) return false;
        file_drop::Target target;
        target.parent = drop.parent;
        target.row = drop.row;
        // Rows of another stage's Outliner (docs/in-progress/CROSS_STAGE.md §6.2): a copy, a
        // reference with Ctrl+Shift, the menu with Alt. this->: the constructor parameter
        // `stageManager` shadows the accessor here.
        if (const prim_drop::Source source = prim_drop::sourceOf(drop.data, this->stageManager()); !source.paths.empty()) {
            const PXR_NS::SdfPath dropOnto = drop.row < 0 && !drop.parent.IsAbsoluteRootPath() ? drop.parent : PXR_NS::SdfPath();
            const prim_drop::Plan primPlan = prim_drop::planFor(source, current, target, drop.modifiers, dropOnto);
            *note = primPlan.ok() ? primPlan.note : primPlan.refusal;
            if (!primPlan.ok() || !drop.perform) return primPlan.ok();
            const Qt::KeyboardModifiers held = drop.modifiers;
            // Queued: it rebuilds the tree, from inside the view's drop.
            QMetaObject::invokeMethod(
                this,
                [this, source, current, target, held, dropOnto]() {
                    prim_drop::dropWithKeys(*this->stageManager(), *m_undoManager, source, current, target, held, dropOnto, QCursor::pos(),
                                            this);
                },
                Qt::QueuedConnection);
            return true;
        }
        const std::vector<std::string> files = file_drop::droppedFiles(drop.data);
        if (files.empty()) return false;
        const file_drop::Plan plan = file_drop::plan(current, files, target, drop.modifiers);
        *note = plan.ok() ? plan.note : plan.refusal;
        if (!plan.ok() || !drop.perform) return plan.ok();
        // Queued: it rebuilds the tree, from inside the view's drop.
        const Qt::KeyboardModifiers modifiers = drop.modifiers;
        // A drop on a row is on that prim, for the menu's "to Chair" entries.
        const PXR_NS::SdfPath onto = drop.row < 0 && !drop.parent.IsAbsoluteRootPath() ? drop.parent : PXR_NS::SdfPath();
        QMetaObject::invokeMethod(
            this,
            [this, current, files, target, modifiers, onto]() {
                // this->: the constructor parameter `stageManager` shadows the accessor here.
                if (modifiers.testFlag(Qt::AltModifier)) {
                    // The drop menu (docs/done/FILE_DROP.md §5), where the files were let go.
                    file_drop::showMenu(*this->stageManager(), *m_undoManager, current, files, target, onto, QCursor::pos(), this);
                    return;
                }
                file_drop::dropInteractively(*this->stageManager(), *m_undoManager, current, files, target, modifiers, this);
            },
            Qt::QueuedConnection);
        return true;
    });
    connect(m_model, &UsdPrimTreeModel::dropRequested, this,
            [this](const std::vector<PXR_NS::SdfPath>& paths, const PXR_NS::SdfPath& newParent, int row) {
                const bool keepWorld = !(QApplication::keyboardModifiers() & Qt::AltModifier);
                // Queued: it may ask a question, and it rebuilds the tree, from inside the view's drop.
                QMetaObject::invokeMethod(
                    this, [this, paths, newParent, row, keepWorld]() { performDrop(paths, newParent, row, keepWorld); }, Qt::QueuedConnection);
            });
    m_treeView->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_treeView, &QTreeView::customContextMenuRequested, this, &OutlinerViewPanel::showPrimMenu);
    // Delete, on the selection (docs/done/PRIM_DELETE.md). Not while renaming: the editor has the
    // focus then.
    auto* deleteShortcut = new QShortcut(QKeySequence::Delete, m_treeView, nullptr, nullptr, Qt::WidgetShortcut);
    connect(deleteShortcut, &QShortcut::activated, this, &OutlinerViewPanel::deleteSelected);
    // Cut, Copy, Paste and Duplicate, on the selection (docs/in-progress/COPY_AND_FLATTEN.md §4):
    // the tree's keys, as Delete is.
    for (const prim_clipboard::Command command : {prim_clipboard::Command::Cut, prim_clipboard::Command::Copy,
                                                  prim_clipboard::Command::Paste, prim_clipboard::Command::Duplicate}) {
        auto* key = new QShortcut(prim_clipboard::shortcut(command), m_treeView, nullptr, nullptr, Qt::WidgetShortcut);
        connect(key, &QShortcut::activated, this, [this, command]() {
            const StageRefPtr current = currentStage();
            // this->: the constructor parameter `stageManager` shadows the accessor here.
            if (current && m_undoManager) prim_clipboard::run(command, *m_undoManager, this->stageManager(), current, this);
        });
    }
    connect(m_model, &QAbstractItemModel::modelAboutToBeReset, this, &OutlinerViewPanel::saveViewState);
    connect(m_model, &QAbstractItemModel::modelReset, this, &OutlinerViewPanel::restoreViewState);
    connect(m_expandToSelection, &QAction::toggled, this, [this](bool on) {
        QSettings settings = usdcc::ui::appSettings();
        settings.setValue(kExpandToSelectionKey, on);
        if (on) {
            // this->: the constructor parameter `stageManager` shadows the accessor here.
            expandToSelection(this->stageManager()->selectedPaths(currentStage()));
        }
    });

    m_selectionChangedConnection = stageManager->selectionChanged.connect(
        [this](StageRefPtr changedStage, std::vector<PXR_NS::SdfPath> paths) {
            onStageSelectionChanged(changedStage, std::move(paths));
        });

    refreshStageCombo();
    // See ViewportViewPanel's constructor for why this is explicit.
    onStageChanged(currentStage());
}

usdcc::ui::ViewPanel* OutlinerViewPanel::duplicate(QWidget* parent) const {
    return new OutlinerViewPanel(stageManager(), currentStage(), m_undoManager, windowTitle(), parent);
}

bool OutlinerViewPanel::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_treeView->viewport()) {
        switch (event->type()) {
            case QEvent::DragLeave:
            case QEvent::Drop:
                m_dropNote->hide();
                break;
            case QEvent::MouseButtonPress:
            case QEvent::MouseButtonDblClick:
                if (handleSubtreeClick(static_cast<QMouseEvent*>(event))) {
                    m_eatRelease = true;
                    return true;
                }
                break;
            case QEvent::MouseButtonRelease:
                if (std::exchange(m_eatRelease, false)) return true;
                break;
            default:
                break;
        }
    }
    return usdcc::ui::ViewPanel::eventFilter(watched, event);
}

bool OutlinerViewPanel::handleSubtreeClick(const QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return false;
    const Qt::KeyboardModifiers modifiers = event->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier);
    if (modifiers != Qt::ShiftModifier && modifiers != Qt::ControlModifier) return false;
    const QPoint pos = event->position().toPoint();
    const QModelIndex index = m_treeView->indexAt(pos).siblingAtColumn(0);
    if (!index.isValid() || !m_proxy->hasChildren(index)) return false;
    // The expand arrow sits in the indentation just left of the row's first column.
    const QRect rect = m_treeView->visualRect(index);
    if (pos.x() >= rect.left() || pos.x() < rect.left() - m_treeView->indentation()) return false;
    setSubtreeExpanded(index, modifiers == Qt::ShiftModifier);
    return true;
}

void OutlinerViewPanel::setSubtreeExpanded(const QModelIndex& index, bool expanded) {
    if (!index.isValid()) return;
    if (expanded) {
        // Children load on first expand; expandRecursively doesn't fetch them, so load the subtree first.
        std::vector<QModelIndex> pending{index};
        while (!pending.empty()) {
            const QModelIndex parent = pending.back();
            pending.pop_back();
            while (m_proxy->canFetchMore(parent)) m_proxy->fetchMore(parent);
            for (int row = 0; row < m_proxy->rowCount(parent); ++row) {
                const QModelIndex child = m_proxy->index(row, 0, parent);
                if (m_proxy->hasChildren(child)) pending.push_back(child);
            }
        }
        m_treeView->expandRecursively(index);
        return;
    }
    // Collapse the loaded descendants too, so expanding the row again shows only its children.
    std::vector<QModelIndex> pending{index};
    std::vector<QModelIndex> toCollapse;
    while (!pending.empty()) {
        const QModelIndex parent = pending.back();
        pending.pop_back();
        if (!m_treeView->isExpanded(parent) && parent != index) continue;
        toCollapse.push_back(parent);
        for (int row = 0; row < m_proxy->rowCount(parent); ++row) pending.push_back(m_proxy->index(row, 0, parent));
    }
    // Deepest first, so no row is laid out again after its parent closed.
    for (auto it = toCollapse.rbegin(); it != toCollapse.rend(); ++it) m_treeView->collapse(*it);
}

void OutlinerViewPanel::performDrop(const std::vector<PXR_NS::SdfPath>& paths, const PXR_NS::SdfPath& parent, int row, bool keepWorldPosition) {
    const StageRefPtr stage = currentStage();
    if (!stage) return;
    QSettings settings = usdcc::ui::appSettings();
    if (settings.value(kAskBeforeMovingKey, true).toBool()) {
        const prim_actions::MoveNotes notes = prim_actions::moveNotes(stage->usdStage(), paths, parent);
        if (!notes.isEmpty()) {
            QStringList lines;
            if (!notes.otherLayers.empty()) {
                QStringList names;
                for (const std::string& name : notes.otherLayers) names << QString::fromStdString(name);
                lines << tr("This also changes other layers, which will need saving: %1.").arg(names.join(QStringLiteral(", ")));
            }
            for (const PXR_NS::SdfPath& path : notes.relocated) {
                lines << tr("%1 comes from a reference or similar, so its file can't change: this adds a relocates entry to %2 instead.")
                             .arg(QString::fromStdString(path.GetString()), QString::fromStdString(stage->editTargetLayer()->GetDisplayName()));
            }
            QMessageBox box(QMessageBox::Question, tr("Move Prim"), lines.join(QStringLiteral("\n\n")), QMessageBox::Yes | QMessageBox::Cancel, this);
            box.setDefaultButton(QMessageBox::Yes);
            auto* dontAsk = new QCheckBox(tr("Don't ask again"), &box);
            box.setCheckBox(dontAsk);
            if (box.exec() != QMessageBox::Yes) return;
            if (dontAsk->isChecked()) settings.setValue(kAskBeforeMovingKey, false);
        }
    }
    prim_actions::MoveOptions options;
    options.row = row;
    options.keepWorldPosition = keepWorldPosition;
    options.openStages = stageManager()->stages();
    const QString why = prim_actions::movePrims(*m_undoManager, stage, paths, parent, options);
    if (!why.isEmpty()) USDCC_LOG_WARNING("usdcc.stage", "{}", why.toStdString());
}

void OutlinerViewPanel::showPrimMenu(const QPoint& pos) {
    const QModelIndex index = m_treeView->indexAt(pos);
    if (!index.isValid()) {
        // Empty space: creating at the root. The selection stays as it is.
        QMenu menu(window());
        populateEmptySpaceMenu(&menu, stageManager(), currentStage(), m_undoManager.get());
        menu.exec(m_treeView->viewport()->mapToGlobal(pos));
        return;
    }
    if (!currentStage()) {
        return;
    }
    if (!m_treeView->selectionModel()->isSelected(index)) {
        m_treeView->selectionModel()->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect);
    }
    PrimMenuContext context;
    context.undo = m_undoManager.get();
    context.stageManager = stageManager();
    context.stage = currentStage();
    context.paths = stageManager()->selectedPaths(currentStage());
    context.clicked = m_model->pathForIndex(m_proxy->mapToSource(index));
    context.dialogParent = this;
    context.move = [this](int direction) { moveSelectedPrim(direction); };
    context.loadChanged = [this]() { dropMissingSelection(); };
    QMenu menu(window());
    populatePrimMenu(&menu, context);
    menu.exec(m_treeView->viewport()->mapToGlobal(pos));
}

void OutlinerViewPanel::deleteSelected() {
    const StageRefPtr stage = currentStage();
    if (!stage) return;
    deletePrimsAsking(*m_undoManager, stageManager(), stage, stageManager()->selectedPaths(stage), this);
}

void OutlinerViewPanel::dropMissingSelection() {
    std::vector<PXR_NS::SdfPath> paths = stageManager()->selectedPaths(currentStage());
    const auto gone = std::remove_if(paths.begin(), paths.end(), [this](const PXR_NS::SdfPath& path) {
        return !currentStage()->usdStage()->GetPrimAtPath(path);
    });
    if (gone == paths.end()) {
        return;
    }
    paths.erase(gone, paths.end());
    stageManager()->setSelectedPaths(currentStage(), paths);
}

void OutlinerViewPanel::populateOptionsMenu(QMenu* menu) {
    menu->setToolTipsVisible(true);
    menu->addAction(m_expandToSelection);
}

void OutlinerViewPanel::onStageChanged(const StageRefPtr& stage) {
    m_keepViewState = false;  // the expanded paths belong to the previous stage
    m_model->setStage(stage ? stage->usdStage() : PXR_NS::UsdStageRefPtr());
    m_keepViewState = true;
    // Edits, and undo/redo of them, arrive as change notices; only the ones
    // that touch the hierarchy rebuild the tree.
    m_stageChangedConnection = {};
    m_primCreatedConnection = {};
    m_primsMovedConnection = {};
    m_revealAfterRefresh = PXR_NS::SdfPath();
    m_movesToRestore.clear();
    if (stage) {
        m_stageChangedConnection =
            stage->changed.connect([this](const StageChanges& changes) { onStageObjectsChanged(changes); });
        m_primCreatedConnection = stage->primCreated.connect([this](const PXR_NS::SdfPath& path) { m_revealAfterRefresh = path; });
        // Before the tree rebuilds, which is queued by the edit's change notice.
        m_primsMovedConnection = stage->primsMoved.connect([this](const PrimMoves& moves) {
            m_movesToRestore.insert(m_movesToRestore.end(), moves.begin(), moves.end());
            if (!moves.empty()) m_revealAfterRefresh = moves.front().second;
        });
    }
    onStageSelectionChanged(stage, stageManager()->selectedPaths(stage));
}

void OutlinerViewPanel::onStageObjectsChanged(const StageChanges& changes) {
    for (const PXR_NS::SdfPath& path : changes.resyncedPaths) {
        if (path.IsPrimPath() || path.IsAbsoluteRootPath()) m_pendingResyncs.push_back(path);  // not a property's resync
    }
    if (m_pendingResyncs.empty() || m_refreshQueued) {
        return;
    }
    m_refreshQueued = true;
    QTimer::singleShot(0, this, [this]() {
        m_refreshQueued = false;
        applyResyncs();
        if (m_revealAfterRefresh.IsEmpty()) return;
        // After the scroll position the refresh restores, also on the next pass.
        QTimer::singleShot(0, this, [this, path = m_revealAfterRefresh]() { expandToSelection({path}); });
        m_revealAfterRefresh = PXR_NS::SdfPath();
    });
}

void OutlinerViewPanel::applyResyncs() {
    const std::vector<PXR_NS::SdfPath> paths = std::exchange(m_pendingResyncs, {});
    if (!currentStage()) return;
    const std::set<PXR_NS::SdfPath> resynced(paths.begin(), paths.end());
    const bool everything = resynced.count(PXR_NS::SdfPath::AbsoluteRootPath()) > 0;
    const auto underResync = [&](const PXR_NS::SdfPath& path) {
        if (everything) return true;
        for (PXR_NS::SdfPath up = path; !up.IsEmpty(); up = up.GetParentPath()) {
            if (resynced.count(up)) return true;
        }
        return false;
    };
    // Rows elsewhere keep their state. Those at and below the resynced prims may be
    // made again (a moved prim's old path is one of them): what's open there, by path.
    const PXR_NS::SdfPath singleRootBefore = singleRootPath();
    std::set<PXR_NS::SdfPath> expanded;
    std::vector<QModelIndex> pending;
    if (everything) {
        pending.push_back(QModelIndex());
    } else {
        for (const PXR_NS::SdfPath& path : resynced) {
            const QModelIndex index = m_proxy->mapFromSource(m_model->indexForPath(path));
            if (!index.isValid() || !m_treeView->isExpanded(index)) continue;
            expanded.insert(path);
            pending.push_back(index);
        }
    }
    while (!pending.empty()) {
        const QModelIndex parent = pending.back();
        pending.pop_back();
        for (int row = 0; row < m_proxy->rowCount(parent); ++row) {
            const QModelIndex index = m_proxy->index(row, 0, parent);
            if (!m_treeView->isExpanded(index)) continue;  // what's under it is hidden anyway
            expanded.insert(m_model->pathForIndex(m_proxy->mapToSource(index)));
            pending.push_back(index);
        }
    }

    // Rows going away drop out of the tree's selection: that isn't someone deselecting them.
    {
        const bool updating = std::exchange(m_updatingSelection, true);
        m_model->resync(paths);
        m_updatingSelection = updating;
    }

    // A lone root prim opens when an edit leaves one (see restoreViewState()).
    const PXR_NS::SdfPath singleRoot = singleRootPath();
    if (!singleRoot.IsEmpty() && pathAfterMoves(singleRootBefore, m_movesToRestore) != singleRoot) {
        const QModelIndex index = m_proxy->mapFromSource(m_model->fetchPath(singleRoot));
        if (index.isValid()) m_treeView->setExpanded(index, true);
    }
    for (const PXR_NS::SdfPath& saved : expanded) {
        const QModelIndex index = m_proxy->mapFromSource(m_model->fetchPath(pathAfterMoves(saved, m_movesToRestore)));
        if (index.isValid() && !m_treeView->isExpanded(index)) m_treeView->setExpanded(index, true);
    }
    m_movesToRestore.clear();
    m_filterBar->reapply();  // while filtering, everything that shows is open
    // The selected prims whose rows may be new: selected in the tree again.
    std::vector<PXR_NS::SdfPath> reselect;
    for (const PXR_NS::SdfPath& path : stageManager()->selectedPaths(currentStage())) {
        if (underResync(path)) reselect.push_back(path);
    }
    if (reselect.empty()) return;
    {
        const bool updating = std::exchange(m_updatingSelection, true);
        m_treeView->selectionModel()->select(selectionFor(reselect), QItemSelectionModel::Select);
        m_updatingSelection = updating;
    }
    if (m_expandToSelection->isChecked()) expandAncestors(reselect);
}

QItemSelection OutlinerViewPanel::selectionFor(const std::vector<PXR_NS::SdfPath>& paths) {
    // Rows by parent, in order, so that neighbours make one range: selecting 100k
    // prims is then a range per parent, not 100k of them, which the selection model
    // compares pairwise.
    std::vector<std::pair<QModelIndex, int>> rows;
    rows.reserve(paths.size());
    for (const PXR_NS::SdfPath& path : paths) {
        // A prim inside an instance (picked in a viewport) is an instance
        // proxy, which the tree loads on demand.
        const QModelIndex index = m_proxy->mapFromSource(m_model->fetchPath(path));  // invalid when filtered out
        if (index.isValid()) rows.emplace_back(index.parent(), index.row());
    }
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    QItemSelection selection;
    for (size_t first = 0; first < rows.size();) {
        size_t last = first;
        while (last + 1 < rows.size() && rows[last + 1].first == rows[first].first && rows[last + 1].second == rows[last].second + 1) ++last;
        const QModelIndex& parent = rows[first].first;
        selection.append(QItemSelectionRange(m_proxy->index(rows[first].second, 0, parent), m_proxy->index(rows[last].second, 0, parent)));
        first = last + 1;
    }
    return selection;
}

PXR_NS::SdfPath OutlinerViewPanel::singleRootPath() const {
    if (m_model->rowCount(QModelIndex()) != 1) return {};
    return m_model->pathForIndex(m_model->index(0, 0, QModelIndex()));
}

void OutlinerViewPanel::saveViewState() {
    m_expandedPaths.clear();
    m_scrollPosition = m_treeView->verticalScrollBar()->value();
    m_singleRootBefore = PXR_NS::SdfPath();
    if (!m_keepViewState) {
        return;
    }
    m_singleRootBefore = singleRootPath();
    std::vector<QModelIndex> pending{QModelIndex()};
    while (!pending.empty()) {
        const QModelIndex parent = pending.back();
        pending.pop_back();
        for (int row = 0; row < m_proxy->rowCount(parent); ++row) {
            const QModelIndex index = m_proxy->index(row, 0, parent);
            if (m_treeView->isExpanded(index)) {
                m_expandedPaths.insert(m_model->pathForIndex(m_proxy->mapToSource(index)));
                pending.push_back(index);  // collapsed subtrees keep their children's state hidden anyway
            }
        }
    }
}

void OutlinerViewPanel::restoreViewState() {
    // A lone root prim opens on its own: on a new stage, and when an edit leaves one
    // (another way round, it's the same root as before, which keeps how it was left).
    const PXR_NS::SdfPath singleRoot = singleRootPath();
    const bool expandSingleRoot = !singleRoot.IsEmpty() &&
                                  (!m_keepViewState || pathAfterMoves(m_singleRootBefore, m_movesToRestore) != singleRoot);
    if (expandSingleRoot) {
        const QModelIndex index = m_proxy->mapFromSource(m_model->fetchPath(singleRoot));
        if (index.isValid()) m_treeView->setExpanded(index, true);  // unless the filter hides it
    }
    if (!m_keepViewState) {
        return;
    }
    for (const PXR_NS::SdfPath& saved : m_expandedPaths) {
        const PXR_NS::SdfPath path = pathAfterMoves(saved, m_movesToRestore);
        const QModelIndex index = m_proxy->mapFromSource(m_model->fetchPath(path));  // loads instance proxies as needed
        if (index.isValid()) {
            m_treeView->setExpanded(index, true);
        }
    }
    m_movesToRestore.clear();
    m_filterBar->reapply();  // while filtering, everything that shows is open
    onStageSelectionChanged(currentStage(), stageManager()->selectedPaths(currentStage()));
    // After the view has laid out the restored rows.
    const int scrollPosition = m_scrollPosition;
    QTimer::singleShot(0, this, [this, scrollPosition]() { m_treeView->verticalScrollBar()->setValue(scrollPosition); });
}

QJsonObject OutlinerViewPanel::saveSessionState() const {
    QJsonObject state;
    QJsonArray expanded;
    std::vector<QModelIndex> pending{QModelIndex()};
    while (!pending.empty()) {
        const QModelIndex parent = pending.back();
        pending.pop_back();
        for (int row = 0; row < m_proxy->rowCount(parent); ++row) {
            const QModelIndex index = m_proxy->index(row, 0, parent);
            if (!m_treeView->isExpanded(index)) continue;
            expanded << QString::fromStdString(m_model->pathForIndex(m_proxy->mapToSource(index)).GetString());
            pending.push_back(index);
        }
    }
    state.insert(QStringLiteral("expanded"), expanded);
    if (!m_proxy->nameFilter().isEmpty()) state.insert(QStringLiteral("search"), m_proxy->nameFilter());
    if (const auto& types = m_proxy->typeFilter()) {
        QJsonArray list;
        for (const std::string& type : *types) list << QString::fromStdString(type);
        state.insert(QStringLiteral("types"), list);
    }
    state.insert(QStringLiteral("scroll"), m_treeView->verticalScrollBar()->value());
    return state;
}

void OutlinerViewPanel::restoreSessionState(const QJsonObject& state) {
    if (!currentStage()) return;
    // Expanded first, unfiltered: the filter remembers them to go back to.
    m_filterBar->clear();
    // Exactly what was open: a lone root the user had closed stays closed.
    if (state.contains(QStringLiteral("expanded"))) m_treeView->collapseAll();
    for (const QJsonValue& value : state.value(QStringLiteral("expanded")).toArray()) {
        const std::string text = value.toString().toStdString();
        if (!PXR_NS::SdfPath::IsValidPathString(text)) continue;
        const QModelIndex index = m_proxy->mapFromSource(m_model->fetchPath(PXR_NS::SdfPath(text)));
        if (index.isValid()) m_treeView->setExpanded(index, true);  // a prim that's gone is skipped
    }
    if (state.contains(QStringLiteral("types"))) {
        std::set<std::string> types;
        for (const QJsonValue& value : state.value(QStringLiteral("types")).toArray()) types.insert(value.toString().toStdString());
        m_filterBar->setTypeFilter(types);
    }
    if (state.contains(QStringLiteral("search"))) m_filterBar->setNameFilter(state.value(QStringLiteral("search")).toString());
    // After the view has laid out the rows.
    const int scroll = state.value(QStringLiteral("scroll")).toInt();
    QTimer::singleShot(0, this, [this, scroll]() { m_treeView->verticalScrollBar()->setValue(scroll); });
}

void OutlinerViewPanel::onTreeSelectionChanged() {
    if (m_updatingSelection || m_filterChanging || !currentStage()) {
        return;
    }
    std::vector<PXR_NS::SdfPath> paths;
    const QModelIndexList selected = m_treeView->selectionModel()->selectedIndexes();
    paths.reserve(selected.size());
    for (const QModelIndex& index : selected) {
        paths.push_back(m_model->pathForIndex(m_proxy->mapToSource(index)));
    }
    // The stage tells every panel, this one too: the tree has that selection already.
    m_selectionFromTree = &paths;
    stageManager()->setSelectedPaths(currentStage(), paths);
    m_selectionFromTree = nullptr;
}

void OutlinerViewPanel::onStageSelectionChanged(StageRefPtr stage, std::vector<PXR_NS::SdfPath> paths) {
    if (stage != currentStage()) {
        return;
    }
    if (!m_selectionFromTree || *m_selectionFromTree != paths) {
        m_updatingSelection = true;
        m_treeView->selectionModel()->select(selectionFor(paths), QItemSelectionModel::ClearAndSelect);
        m_updatingSelection = false;
    }
    m_model->setSelectedPaths(paths);
    if (m_expandToSelection->isChecked()) {
        expandToSelection(paths);
    }
}

void OutlinerViewPanel::expandToSelection(const std::vector<PXR_NS::SdfPath>& paths) {
    const QModelIndex first = expandAncestors(paths);
    if (first.isValid()) {
        m_treeView->scrollTo(first);  // EnsureVisible: no jump if it already shows
    }
}

QModelIndex OutlinerViewPanel::expandAncestors(const std::vector<PXR_NS::SdfPath>& paths) {
    QModelIndex first;
    QSet<QModelIndex> done;  // many prims share a parent
    std::vector<QModelIndex> closed;
    for (const PXR_NS::SdfPath& path : paths) {
        const QModelIndex index = m_proxy->mapFromSource(m_model->fetchPath(path));
        if (!index.isValid()) {
            continue;
        }
        for (QModelIndex parent = index.parent(); parent.isValid() && !done.contains(parent); parent = parent.parent()) {
            done.insert(parent);
            if (!m_treeView->isExpanded(parent)) closed.push_back(parent);
        }
        if (!first.isValid()) {
            first = index;
        }
    }
    static_cast<OutlinerTree*>(m_treeView)->expandRows(closed);
    return first;
}

void OutlinerViewPanel::moveSelectedPrim(int direction) {
    const QModelIndexList selected = m_treeView->selectionModel()->selectedIndexes();
    if (selected.size() != 1 || !currentStage()) {
        return;
    }

    // In the model, not as filtered: a move is among all its siblings.
    const QModelIndex source = m_proxy->mapToSource(selected.first());
    const PXR_NS::SdfPath path = m_model->pathForIndex(source);
    const PXR_NS::UsdPrim prim = currentStage()->usdStage()->GetPrimAtPath(path);
    const PXR_NS::UsdPrim parent = prim ? prim.GetParent() : PXR_NS::UsdPrim();
    if (!prim || !parent) {
        return;
    }
    const int row = source.row();  // the filter's row isn't the model's
    const int siblings = m_model->rowCount(source.parent());
    if ((direction < 0 && row == 0) || (direction > 0 && row + 1 >= siblings)) {
        return;  // already first/last
    }
    // No refresh here: the edit's change notice rebuilds the tree, keeping
    // its expansion and the selection (see onStageObjectsChanged()).
    prim_actions::MoveOptions options;
    options.row = direction < 0 ? row - 1 : row + 2;  // before that row, as a drop says it
    const QString why = prim_actions::movePrims(*m_undoManager, currentStage(), {path}, parent.GetPath(), options);
    if (!why.isEmpty()) USDCC_LOG_WARNING("usdcc.stage", "{}", why.toStdString());
}

}  // namespace usdcc::usd
