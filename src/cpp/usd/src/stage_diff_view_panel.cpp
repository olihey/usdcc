#include "usdcc/usd/stage_diff_view_panel.h"

#include "usdcc/core/qt_text.h"
#include "usdcc/ui/busy.h"
#include "usdcc/usd/asset_servers.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/stage_names.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>

#include <QAbstractItemModel>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <map>
#include <set>
#include <utility>

namespace usdcc::usd {

using diff::Change;
using diff::ChangeKind;
using usdcc::core::qs;

namespace {

// Added, removed, changed: as the validation panel's severities, green for added. Every row
// also has its +, - or ~, so color isn't the only cue.
const QColor kKindColors[] = {QColor(0x5f, 0xd0, 0x68), QColor(0xff, 0x5f, 0x56), QColor(0xff, 0xbd, 0x2e)};
const char kMarks[] = {'+', '-', '~'};

// The panel stops listing after this many changes (§3); usdcc_node has no limit.
constexpr size_t kMaxChanges = 10000;

int kindIndex(ChangeKind kind) { return kind == ChangeKind::Added ? 0 : kind == ChangeKind::Removed ? 1
                                                                                                    : 2; }

const QIcon& kindIcon(int kind) {
    static const std::vector<QIcon> icons = [] {
        std::vector<QIcon> made;
        for (const QColor& color : kKindColors) {
            QPixmap pixmap(20, 20);
            pixmap.fill(Qt::transparent);
            QPainter painter(&pixmap);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(color);
            painter.drawEllipse(4, 4, 12, 12);
            painter.end();
            made.emplace_back(pixmap);
        }
        return made;
    }();
    return icons[size_t(kind)];
}

std::function<StageDiffViewPanel*(const StageRefPtr&)>& showHook() {
    static std::function<StageDiffViewPanel*(const StageRefPtr&)> hook;
    return hook;
}

QString layerDisplayName(const PXR_NS::UsdStageRefPtr& stage) {
    return stage ? qs(stage->GetRootLayer()->GetDisplayName()) : QString();
}

}  // namespace

// The prims with changes, and their parents, as a tree; filtered by kind and text. A node per
// prim with a change or a change below it, so a big diff costs its changes, not the stage.
class StageDiffModel : public QAbstractItemModel {
public:
    enum Column {
        PrimColumn,
        ChangesColumn,
        ColumnCount
    };
    static constexpr int kNoMark = -1;

    using QAbstractItemModel::QAbstractItemModel;

    void setChanges(const std::vector<Change>* changes) {
        beginResetModel();
        m_changes = changes;
        m_stale = false;
        build();
        filter();
        endResetModel();
    }
    void setFilter(const QString& text, const std::set<int>& kinds) {
        beginResetModel();
        m_text = text;
        m_kinds = kinds;
        filter();
        endResetModel();
    }
    void setStale() {
        if (m_stale) return;
        m_stale = true;
        Q_EMIT layoutAboutToBeChanged();
        Q_EMIT layoutChanged();
    }
    // Visible nodes, besides the invisible root.
    size_t shown() const { return m_shown; }

    // The node's prim path; the absolute root for the stage's own settings; empty for none.
    PXR_NS::SdfPath path(const QModelIndex& index) const {
        if (!index.isValid()) return {};
        return m_nodes[size_t(index.internalId())].path;
    }
    // The changes of the node itself (its prim's and its properties').
    std::vector<const Change*> changesOf(const QModelIndex& index) const {
        std::vector<const Change*> out;
        if (!index.isValid() || !m_changes) return out;
        for (const size_t i : m_nodes[size_t(index.internalId())].changes) out.push_back(&(*m_changes)[i]);
        return out;
    }
    // How the node's prim changed: 0 added, 1 removed, 2 changed, kNoMark for a change below
    // it only.
    int mark(const QModelIndex& index) const { return index.isValid() ? m_nodes[size_t(index.internalId())].mark : kNoMark; }

    QModelIndex index(int row, int column, const QModelIndex& parent = {}) const override {
        if (!hasIndex(row, column, parent)) return {};
        const size_t node = parent.isValid() ? size_t(parent.internalId()) : 0;
        return createIndex(row, column, quintptr(m_nodes[node].visible[size_t(row)]));
    }
    QModelIndex parent(const QModelIndex& index) const override {
        if (!index.isValid()) return {};
        const int parent = m_nodes[size_t(index.internalId())].parent;
        if (parent <= 0) return {};
        const std::vector<int>& siblings = m_nodes[size_t(m_nodes[size_t(parent)].parent)].visible;
        const auto it = std::find(siblings.begin(), siblings.end(), parent);
        return createIndex(int(it - siblings.begin()), 0, quintptr(parent));
    }
    int rowCount(const QModelIndex& parent = {}) const override {
        if (m_nodes.empty()) return 0;
        if (parent.isValid() && parent.column() != 0) return 0;
        return int(m_nodes[parent.isValid() ? size_t(parent.internalId()) : 0].visible.size());
    }
    int columnCount(const QModelIndex& = {}) const override { return ColumnCount; }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override {
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
        return section == PrimColumn ? StageDiffViewPanel::tr("Prim") : StageDiffViewPanel::tr("Change");
    }

    QVariant data(const QModelIndex& index, int role) const override {
        if (!index.isValid()) return {};
        const Node& node = m_nodes[size_t(index.internalId())];
        if (role == Qt::ForegroundRole) {
            if (m_stale) return QApplication::palette().brush(QPalette::Disabled, QPalette::Text);
            if (node.mark != kNoMark && index.column() == PrimColumn) return QBrush(kKindColors[node.mark]);
            return {};
        }
        if (role == Qt::ToolTipRole) return node.path.IsAbsoluteRootPath() ? StageDiffViewPanel::tr("The stage's own settings") : qs(node.path.GetString());
        if (role == Qt::DecorationRole && index.column() == PrimColumn && node.mark != kNoMark) return kindIcon(node.mark);
        if (role != Qt::DisplayRole) return {};
        if (index.column() == PrimColumn) {
            const QString name = node.path.IsAbsoluteRootPath() ? StageDiffViewPanel::tr("(stage settings)") : qs(node.path.GetElementString());
            return node.mark == kNoMark ? name : QStringLiteral("%1 %2").arg(QString(QLatin1Char(kMarks[node.mark])), name);
        }
        switch (node.mark) {
            case 0: return node.type.isEmpty() ? StageDiffViewPanel::tr("added") : StageDiffViewPanel::tr("added, %1").arg(node.type);
            case 1: return node.type.isEmpty() ? StageDiffViewPanel::tr("removed") : StageDiffViewPanel::tr("removed, %1").arg(node.type);
            case 2:
                return node.changes.size() == 1 ? StageDiffViewPanel::tr("1 change")
                                                : StageDiffViewPanel::tr("%1 changes").arg(QLocale().toString(qulonglong(node.changes.size())));
            default: return {};
        }
    }

private:
    struct Node {
        PXR_NS::SdfPath path;
        int parent = -1;
        std::vector<int> children;
        std::vector<int> visible;
        std::vector<size_t> changes;
        int mark = kNoMark;
        QString type;  // an added or removed prim's
    };

    int ensure(const PXR_NS::SdfPath& path) {
        if (const auto it = m_byPath.find(path); it != m_byPath.end()) return it->second;
        const int parent = ensure(path.GetParentPath());
        const int node = int(m_nodes.size());
        m_nodes.push_back({path, parent});
        m_nodes[size_t(parent)].children.push_back(node);
        m_byPath[path] = node;
        return node;
    }

    void build() {
        m_nodes.clear();
        m_byPath.clear();
        m_nodes.push_back({PXR_NS::SdfPath::AbsoluteRootPath(), -1});
        m_byPath[PXR_NS::SdfPath::AbsoluteRootPath()] = 0;
        if (!m_changes) return;
        int stageNode = -1;
        for (size_t i = 0; i < m_changes->size(); ++i) {
            const Change& change = (*m_changes)[i];
            int node;
            if (change.path.IsAbsoluteRootPath()) {
                if (stageNode < 0) {
                    stageNode = int(m_nodes.size());
                    m_nodes.push_back({PXR_NS::SdfPath::AbsoluteRootPath(), 0});
                    // First, as the changes are.
                    m_nodes[0].children.insert(m_nodes[0].children.begin(), stageNode);
                }
                node = stageNode;
            } else {
                node = ensure(change.path.GetPrimOrPrimVariantSelectionPath());
            }
            Node& n = m_nodes[size_t(node)];
            n.changes.push_back(i);
            if (change.field == "prim") {
                n.mark = kindIndex(change.kind);
                n.type = qs(change.type);
            } else if (n.mark == kNoMark) {
                n.mark = 2;
            }
        }
    }

    bool passes(const Node& node) const {
        if (node.mark == kNoMark || !m_kinds.count(node.mark)) return false;
        return m_text.isEmpty() || qs(node.path.GetString()).contains(m_text, Qt::CaseInsensitive);
    }

    bool filterNode(size_t i) {
        Node& node = m_nodes[i];
        node.visible.clear();
        for (const int child : node.children) {
            if (filterNode(size_t(child))) node.visible.push_back(child);
        }
        const bool shown = i != 0 && (passes(node) || !node.visible.empty());
        if (shown) ++m_shown;
        return shown;
    }

    void filter() {
        m_shown = 0;
        if (!m_nodes.empty()) filterNode(0);
    }

    const std::vector<Change>* m_changes = nullptr;
    std::vector<Node> m_nodes;
    std::map<PXR_NS::SdfPath, int> m_byPath;
    QString m_text;
    std::set<int> m_kinds = {0, 1, 2};
    size_t m_shown = 0;
    bool m_stale = false;
};

// -------------------------------------------------------------------------------------------------

StageDiffViewPanel::StageDiffViewPanel(StageManager* stageManager, StageRefPtr stage, const QString& title, QWidget* parent)
    : usdcc::ui::ViewPanel(stageManager, std::move(stage), title, parent) {
    auto* container = new QWidget(this);
    auto* layout = new QVBoxLayout(container);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* toolbar = new QWidget(container);
    toolbar->setObjectName(QStringLiteral("panelToolbar"));  // styled by theme/dark.qss
    toolbar->setAttribute(Qt::WA_StyledBackground);
    auto* toolbarLayout = new QHBoxLayout(toolbar);
    addPanelControls(toolbarLayout);

    auto* with = new QLabel(tr("with"), toolbar);
    toolbarLayout->addWidget(with);
    m_other = new QComboBox(toolbar);
    m_other->setObjectName(QStringLiteral("stageDiffOther"));
    m_other->setMinimumContentsLength(14);
    m_other->setToolTip(tr("The stage to compare with (B)"));
    connect(m_other, &QComboBox::activated, this, &StageDiffViewPanel::onOtherComboChanged);
    toolbarLayout->addWidget(m_other);

    m_compareAction = new QAction(tr("Compare"), this);
    m_compareAction->setObjectName(QStringLiteral("stageDiffCompare"));
    m_compareAction->setToolTip(tr("Compare the two stages again"));
    connect(m_compareAction, &QAction::triggered, this, &StageDiffViewPanel::compare);
    auto* compareButton = new QToolButton(toolbar);
    compareButton->setDefaultAction(m_compareAction);
    compareButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
    toolbarLayout->addWidget(compareButton);

    toolbarLayout->addStretch(1);
    const char* const names[] = {"stageDiffAdded", "stageDiffRemoved", "stageDiffChanged"};
    const QString tips[] = {tr("Show prims added in B"), tr("Show prims removed in B"), tr("Show prims that changed")};
    for (int i = 0; i < 3; ++i) {
        m_kinds[i] = new QToolButton(toolbar);
        m_kinds[i]->setObjectName(QLatin1String(names[i]));
        m_kinds[i]->setCheckable(true);
        m_kinds[i]->setChecked(true);
        m_kinds[i]->setIcon(kindIcon(i));
        m_kinds[i]->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        m_kinds[i]->setToolTip(tips[i]);
        connect(m_kinds[i], &QToolButton::toggled, this, &StageDiffViewPanel::applyFilter);
        toolbarLayout->addWidget(m_kinds[i]);
    }
    m_filter = new QLineEdit(toolbar);
    m_filter->setObjectName(QStringLiteral("stageDiffFilter"));
    m_filter->setPlaceholderText(tr("Filter"));
    m_filter->setClearButtonEnabled(true);
    m_filter->setMaximumWidth(220);
    connect(m_filter, &QLineEdit::textChanged, this, &StageDiffViewPanel::applyFilter);
    toolbarLayout->addWidget(m_filter);

    m_instancesAction = new QAction(tr("Compare Inside Instances"), this);
    m_instancesAction->setObjectName(QStringLiteral("stageDiffInstances"));
    m_instancesAction->setToolTip(tr("Also compare what's inside each instance. Slow on stages with many instances"));
    m_instancesAction->setCheckable(true);
    connect(m_instancesAction, &QAction::toggled, this, [this](bool on) { setInstances(on); });
    m_layersAction = new QAction(tr("Compare Layers"), this);
    m_layersAction->setObjectName(QStringLiteral("stageDiffLayers"));
    m_layersAction->setToolTip(tr("Compare what the two root layers say, not the composed stages"));
    m_layersAction->setCheckable(true);
    connect(m_layersAction, &QAction::toggled, this, [this](bool on) {
        setLayers(on);
        compare();
    });

    m_rootLabel = new QLabel(container);
    m_rootLabel->setObjectName(QStringLiteral("stageDiffRoot"));
    m_rootLabel->setContentsMargins(8, 4, 8, 4);
    m_rootLabel->setTextFormat(Qt::RichText);
    connect(m_rootLabel, &QLabel::linkActivated, this, [this]() {
        setRoot({});
        compare();
    });
    m_rootLabel->hide();

    m_model = new StageDiffModel(this);
    m_tree = new QTreeView(container);
    m_tree->setObjectName(QStringLiteral("stageDiffTree"));
    m_tree->setModel(m_model);
    m_tree->setUniformRowHeights(true);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tree->header()->setStretchLastSection(true);
    m_tree->header()->resizeSection(StageDiffModel::PrimColumn, 260);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tree, &QWidget::customContextMenuRequested, this, &StageDiffViewPanel::showMenu);
    connect(m_tree->selectionModel(), &QItemSelectionModel::selectionChanged, this, &StageDiffViewPanel::onSelectionChanged);
    connect(m_tree->selectionModel(), &QItemSelectionModel::currentChanged, this, &StageDiffViewPanel::showDetails);

    m_details = new QTreeWidget(container);
    m_details->setObjectName(QStringLiteral("stageDiffDetails"));
    m_details->setRootIsDecorated(false);
    m_details->setUniformRowHeights(true);
    m_details->setColumnCount(3);
    m_details->setHeaderLabels({tr("Change"), tr("A"), tr("B")});
    m_details->header()->resizeSection(0, 220);
    m_details->header()->resizeSection(1, 200);
    m_details->setSelectionMode(QAbstractItemView::ExtendedSelection);

    auto* split = new QSplitter(Qt::Horizontal, container);
    split->addWidget(m_tree);
    split->addWidget(m_details);
    split->setStretchFactor(0, 2);
    split->setStretchFactor(1, 3);

    m_status = new QLabel(container);
    m_status->setObjectName(QStringLiteral("stageDiffStatus"));
    m_status->setContentsMargins(8, 4, 8, 4);
    m_status->setWordWrap(true);

    layout->addWidget(toolbar);
    layout->addWidget(m_rootLabel);
    layout->addWidget(split, 1);
    layout->addWidget(m_status);
    setContentWidget(container);

    // Once per turn of the event loop, so that the panel paints and takes Cancel between steps.
    m_stepTimer = new QTimer(this);
    m_stepTimer->setInterval(0);
    connect(m_stepTimer, &QTimer::timeout, this, &StageDiffViewPanel::step);

    m_opened = stageManager->stageOpened.connect([this](StageRefPtr) { refreshOtherCombo(); });
    m_closed = stageManager->stageClosed.connect([this](StageRefPtr closed) {
        if (closed && closed == m_otherStage) {
            const QString name = nameB();
            compareWith(nullptr);
            m_ended = tr("%1 was closed.").arg(name);
            updateState();
        }
        // After the stage manager has let it go.
        QMetaObject::invokeMethod(this, &StageDiffViewPanel::refreshOtherCombo, Qt::QueuedConnection);
    });

    refreshStageCombo();
    // See ViewportViewPanel's constructor for why this is explicit.
    onStageChanged(currentStage());
}

StageDiffViewPanel::~StageDiffViewPanel() {
    // ~ViewPanel cancels what's busy, which would call back into this.
    abandonRun();
}

usdcc::ui::ViewPanel* StageDiffViewPanel::duplicate(QWidget* parent) const {
    auto* copy = new StageDiffViewPanel(stageManager(), currentStage(), windowTitle(), parent);
    copy->setInstances(m_instances);
    copy->setLayers(m_layers);
    copy->setRoot(m_root);
    if (m_savedLayer) {
        copy->compareWithSaved();
    } else if (m_otherStage) {
        copy->compareWith(m_otherStage);
    } else if (m_otherFile) {
        copy->compareWithFile(m_otherFilePath);
    }
    return copy;
}

void StageDiffViewPanel::setShowHook(std::function<StageDiffViewPanel*(const StageRefPtr&)> show) { showHook() = std::move(show); }

bool StageDiffViewPanel::canShow() { return bool(showHook()); }

StageDiffViewPanel* StageDiffViewPanel::show(const StageRefPtr& stage, const StageRefPtr& other, const PXR_NS::SdfPath& root) {
    StageDiffViewPanel* panel = showHook() ? showHook()(stage) : nullptr;
    if (!panel) return nullptr;
    if (other && other != stage) panel->compareWith(other);
    panel->setRoot(root);
    panel->compare();
    return panel;
}

void StageDiffViewPanel::showWithFile(const StageRefPtr& stage, QWidget* parent) {
    if (!stage || !showHook()) return;
    const std::string& real = stage->usdStage()->GetRootLayer()->GetRealPath();
    const QString path = QFileDialog::getOpenFileName(parent, tr("Compare With File"), real.empty() ? QString() : QFileInfo(qs(real)).absolutePath(),
                                                      tr("USD files (*.usd *.usda *.usdc *.usdz);;All files (*)"));
    if (path.isEmpty()) return;
    StageDiffViewPanel* panel = showHook()(stage);
    if (!panel) return;
    QString error;
    if (!panel->compareWithFile(path, &error)) {
        QMessageBox::warning(parent, tr("Compare With File"), error);
        return;
    }
    panel->compare();
}

void StageDiffViewPanel::showWithSaved(const StageRefPtr& stage, QWidget* parent) {
    StageDiffViewPanel* panel = stage && showHook() ? showHook()(stage) : nullptr;
    if (!panel) return;
    QString error;
    if (!panel->compareWithSaved(&error)) {
        QMessageBox::warning(parent, tr("Compare With Saved File"), error);
        return;
    }
    panel->compare();
}

// -------------------------------------------------------------------------------------------------

PXR_NS::UsdStageRefPtr StageDiffViewPanel::otherUsdStage() const {
    if (m_otherStage) return m_otherStage->usdStage();
    return m_otherFile;
}

QString StageDiffViewPanel::nameA() const { return currentStage() ? layerDisplayName(currentStage()->usdStage()) : QString(); }

QString StageDiffViewPanel::nameB() const {
    // The saved copy is anonymous: its name is A's file's.
    if (m_savedLayer) return tr("%1 (saved)").arg(nameA());
    return layerDisplayName(otherUsdStage());
}

void StageDiffViewPanel::resetOther() {
    m_otherStage = nullptr;
    m_otherFile = nullptr;
    m_otherFilePath.clear();
    m_savedLayer = nullptr;
    m_changedB = {};
}

void StageDiffViewPanel::compareWith(const StageRefPtr& other) {
    abandonRun();
    resetOther();
    m_otherStage = other == currentStage() ? nullptr : other;
    m_ended.clear();
    clearResult();
    watchOther();
    refreshOtherCombo();
    updateState();
}

bool StageDiffViewPanel::compareWithFile(const QString& path, QString* error) {
    const std::string identifier = QFileInfo::exists(path) ? QFileInfo(path).absoluteFilePath().toStdString() : path.toStdString();
    const PXR_NS::UsdStageRefPtr opened = PXR_NS::UsdStage::Open(identifier, stageResolverContext(identifier));
    if (!opened) {
        if (error) *error = tr("%1 couldn't be opened as a stage.").arg(path);
        return false;
    }
    abandonRun();
    resetOther();
    m_otherFile = opened;
    m_otherFilePath = path;
    m_ended.clear();
    clearResult();
    watchOther();
    refreshOtherCombo();
    updateState();
    return true;
}

bool StageDiffViewPanel::compareWithSaved(QString* error) {
    const std::string real = currentStage() ? currentStage()->usdStage()->GetRootLayer()->GetRealPath() : std::string();
    if (real.empty()) {
        if (error) *error = tr("The stage's root layer has no file to compare with.");
        return false;
    }
    // Read again, as an anonymous layer: opening the file would give back the layer that's open,
    // unsaved edits and all.
    const PXR_NS::SdfLayerRefPtr saved = PXR_NS::SdfLayer::OpenAsAnonymous(real);
    if (!saved) {
        if (error) *error = tr("%1 couldn't be read.").arg(qs(real));
        return false;
    }
    abandonRun();
    resetOther();
    m_savedLayer = saved;
    m_savedLayer->SetPermissionToEdit(false);
    m_ended.clear();
    clearResult();
    refreshOtherCombo();
    updateState();
    return true;
}

void StageDiffViewPanel::setLayers(bool layers) {
    m_layers = layers;
    const QSignalBlocker blocker(m_layersAction);
    m_layersAction->setChecked(layers);
}

void StageDiffViewPanel::setRoot(const PXR_NS::SdfPath& root) {
    m_root = root.IsAbsoluteRootPath() ? PXR_NS::SdfPath() : root;
    if (m_root.IsEmpty()) {
        m_rootLabel->hide();
    } else {
        m_rootLabel->setText(tr("Only %1 and what's below it. <a href=\"all\">Compare the whole stage</a>")
                                 .arg(qs(m_root.GetString()).toHtmlEscaped()));
        m_rootLabel->show();
    }
}

void StageDiffViewPanel::setInstances(bool instances) {
    m_instances = instances;
    const QSignalBlocker blocker(m_instancesAction);
    m_instancesAction->setChecked(instances);
}

void StageDiffViewPanel::watchOther() {
    m_changedB = {};
    if (!m_otherStage) return;
    m_changedB = m_otherStage->changed.connect([this](const StageChanges&) {
        if (m_diff) {
            m_changedInRun = true;
            QMetaObject::invokeMethod(this, [this]() { if (m_diff) endRun(End::StageChanged); }, Qt::QueuedConnection);
        } else {
            m_staleWhy = tr("%1 changed since.").arg(nameB());
            setStale();
        }
    });
}

void StageDiffViewPanel::onStageChanged(const StageRefPtr& stage) {
    abandonRun();
    m_changedA = {};
    m_ended.clear();
    clearResult();
    // B was A's own file, or is the stage A now is.
    if (m_savedLayer || (stage && stage == m_otherStage)) resetOther();
    if (stage) {
        m_changedA = stage->changed.connect([this](const StageChanges&) {
            if (m_diff) {
                m_changedInRun = true;
                QMetaObject::invokeMethod(this, [this]() { if (m_diff) endRun(End::StageChanged); }, Qt::QueuedConnection);
            } else {
                m_staleWhy = tr("%1 changed since.").arg(nameA());
                setStale();
            }
        });
    }
    refreshOtherCombo();
    updateState();
}

void StageDiffViewPanel::refreshOtherCombo() {
    const QSignalBlocker blocker(m_other);
    m_other->clear();
    const std::vector<StageRefPtr>& stages = stageManager()->stages();
    const std::vector<std::string> names = shortStageNames(stages);
    int selected = -1;
    for (size_t i = 0; i < stages.size(); ++i) {
        if (stages[i] == currentStage()) continue;
        m_other->addItem(qs(names[i]), QVariant::fromValue(quintptr(stages[i].get())));
        m_other->setItemData(m_other->count() - 1, qs(stages[i]->usdStage()->GetRootLayer()->GetIdentifier()), Qt::ToolTipRole);
        if (stages[i] == m_otherStage) selected = m_other->count() - 1;
    }
    if (m_otherFile) {
        m_other->addItem(QFileInfo(m_otherFilePath).fileName(), QStringLiteral("file"));
        m_other->setItemData(m_other->count() - 1, m_otherFilePath, Qt::ToolTipRole);
        selected = m_other->count() - 1;
    }
    if (m_other->count() > 0) m_other->insertSeparator(m_other->count());
    // A's root layer as it is saved; not for one that was never saved.
    if (currentStage() && !currentStage()->usdStage()->GetRootLayer()->GetRealPath().empty()) {
        m_other->addItem(tr("Saved File"), QStringLiteral("saved"));
        m_other->setItemData(m_other->count() - 1, tr("The root layer as its file has it: what changed since it was saved"),
                             Qt::ToolTipRole);
        if (m_savedLayer) selected = m_other->count() - 1;
    }
    m_other->addItem(tr("File..."), QStringLiteral("choose"));
    m_other->setCurrentIndex(selected);
    if (selected < 0) m_other->setPlaceholderText(tr("Choose a stage"));
}

void StageDiffViewPanel::onOtherComboChanged(int index) {
    const QVariant item = m_other->itemData(index);
    if (item.toString() == QLatin1String("choose")) {
        // Not from inside the combo's own event handling.
        QMetaObject::invokeMethod(this, &StageDiffViewPanel::chooseFile, Qt::QueuedConnection);
        refreshOtherCombo();
        return;
    }
    if (item.toString() == QLatin1String("file")) return;
    if (item.toString() == QLatin1String("saved")) {
        if (m_savedLayer) return;
        QString error;
        if (compareWithSaved(&error)) {
            compare();
        } else {
            QMessageBox::warning(this, tr("Compare With Saved File"), error);
            refreshOtherCombo();
        }
        return;
    }
    const quintptr wanted = item.value<quintptr>();
    for (const StageRefPtr& stage : stageManager()->stages()) {
        if (quintptr(stage.get()) != wanted) continue;
        if (stage != m_otherStage) {
            compareWith(stage);
            compare();
        }
        return;
    }
}

void StageDiffViewPanel::chooseFile() {
    const PXR_NS::UsdStageRefPtr a = currentStage() ? currentStage()->usdStage() : nullptr;
    const std::string real = a ? a->GetRootLayer()->GetRealPath() : std::string();
    const QString path = QFileDialog::getOpenFileName(this, tr("Compare With File"), real.empty() ? QString() : QFileInfo(qs(real)).absolutePath(),
                                                      tr("USD files (*.usd *.usda *.usdc *.usdz);;All files (*)"));
    if (path.isEmpty()) return;
    QString error;
    if (!compareWithFile(path, &error)) {
        QMessageBox::warning(this, tr("Compare With File"), error);
        return;
    }
    compare();
}

// -------------------------------------------------------------------------------------------------

void StageDiffViewPanel::clearResult() {
    m_model->setChanges(nullptr);
    m_changes.clear();
    m_summary = {};
    m_hasResult = false;
    m_stale = false;
    m_staleWhy.clear();
    m_details->clear();
}

void StageDiffViewPanel::setStale() {
    if (!m_hasResult || m_stale) return;
    m_stale = true;
    m_model->setStale();
    updateState();
}

void StageDiffViewPanel::compare() {
    const PXR_NS::UsdStageRefPtr a = currentStage() ? currentStage()->usdStage() : nullptr;
    const PXR_NS::UsdStageRefPtr b = otherUsdStage();
    if (!a || (!b && !m_savedLayer)) {
        updateState();
        return;
    }
    abandonRun();
    m_ended.clear();
    clearResult();
    m_cancelled = false;
    m_changedInRun = false;
    usdcc::ui::BusyOptions options;
    options.onCancel = [this]() { m_cancelled = true; };
    // The work is on this thread: the card has to be painted before the first step.
    options.paintNow = true;
    m_busy = beginBusy(tr("Comparing"), options);
    m_elapsed.start();
    m_resultA = nameA();
    m_resultB = nameB();
    diff::Options diffOptions;
    diffOptions.instances = m_instances;
    diffOptions.maxChanges = kMaxChanges;
    diffOptions.layers = m_layers;
    const PXR_NS::SdfPath root = m_root.IsEmpty() ? PXR_NS::SdfPath::AbsoluteRootPath() : m_root;
    if (m_savedLayer) {
        // What changed since it was saved: the saved file first, so an edit is an addition.
        m_resultA = nameB();
        m_resultB = nameA();
        m_diff = std::make_unique<diff::StageDiff>(PXR_NS::SdfLayerHandle(m_savedLayer), PXR_NS::SdfLayerHandle(a->GetRootLayer()),
                                                   diffOptions, root);
    } else {
        m_diff = std::make_unique<diff::StageDiff>(a, b, diffOptions, root);
    }
    m_stepTimer->start();
    updateState();
}

void StageDiffViewPanel::step() {
    if (!m_diff) return;
    if (m_cancelled) {
        endRun(End::Cancelled);
        return;
    }
    if (m_changedInRun) {
        endRun(End::StageChanged);
        return;
    }
    if (!m_diff->step()) {
        endRun(End::Finished);
        return;
    }
    const size_t total = std::max(m_diff->estimatedPrims(), m_diff->comparedPrims());
    if (total > 0) m_busy->setProgress(double(m_diff->comparedPrims()) / double(total));
    m_busy->setDetail(tr("%1 of about %2 prims").arg(QLocale().toString(qulonglong(m_diff->comparedPrims())), QLocale().toString(qulonglong(total))));
}

void StageDiffViewPanel::abandonRun() {
    m_stepTimer->stop();
    m_diff.reset();
    m_busy.reset();
}

void StageDiffViewPanel::endRun(End end) {
    if (!m_diff) return;
    if (!m_diff->isDone()) m_diff->cancel();
    m_changes = m_diff->changes();
    m_summary = m_diff->summary();
    const double seconds = double(m_elapsed.elapsed()) / 1000.0;
    abandonRun();
    m_hasResult = true;
    switch (end) {
        case End::Finished:
            m_ended = tr("%1 s.").arg(QLocale().toString(seconds, 'f', seconds < 10 ? 2 : 0));
            break;
        case End::Cancelled: m_ended = tr("Cancelled: there may be more."); break;
        case End::StageChanged: m_ended = tr("A stage changed, which ended the comparison: there may be more."); break;
    }
    m_model->setChanges(&m_changes);
    m_details->setHeaderLabels({tr("Change"), m_resultA, m_resultB});
    applyFilter();
    if (end == End::StageChanged) {
        m_stale = true;
        m_model->setStale();
    }
    updateState();
    Q_EMIT finished();
}

void StageDiffViewPanel::applyFilter() {
    std::set<int> kinds;
    for (int i = 0; i < 3; ++i) {
        if (m_kinds[i]->isChecked()) kinds.insert(i);
    }
    m_model->setFilter(m_filter->text().trimmed(), kinds);
    if (m_model->shown() <= 1000) m_tree->expandAll();
    m_details->clear();
    updateState();
}

void StageDiffViewPanel::updateState() {
    const bool ready = currentStage() && (otherUsdStage() || m_savedLayer);
    m_compareAction->setEnabled(ready && !m_diff);
    const size_t counts[3] = {m_summary.primsAdded, m_summary.primsRemoved, m_summary.primsChanged + (m_summary.stageChanged ? 1 : 0)};
    for (int i = 0; i < 3; ++i) m_kinds[i]->setText(QLocale().toString(qulonglong(counts[i])));

    QString status;
    if (!currentStage()) {
        status = tr("No stage.");
    } else if (!otherUsdStage() && !m_savedLayer) {
        status = tr("Choose a stage or a file to compare %1 with.").arg(nameA());
    } else if (m_diff) {
        status = tr("Comparing...");
    } else if (!m_hasResult) {
        status = tr("Not compared yet.");
    } else {
        status = qs(diff::summaryLine(m_summary, m_resultA.toStdString(), m_resultB.toStdString())) + QLatin1Char('.');
        if (m_summary.truncated) status += QLatin1Char(' ') + tr("The panel lists the first %1 changes; usdcc_node diff lists them all.")
                                                                  .arg(QLocale().toString(qulonglong(kMaxChanges)));
        if (!m_ended.isEmpty()) status += QLatin1Char(' ') + m_ended;
        if (m_stale && !m_staleWhy.isEmpty()) status += QLatin1Char(' ') + m_staleWhy + QLatin1Char(' ') + tr("Compare again to update.");
    }
    if (m_hasResult == false && !m_ended.isEmpty() && !m_diff) status += QLatin1Char(' ') + m_ended;
    m_status->setText(status);
}

// -------------------------------------------------------------------------------------------------

void StageDiffViewPanel::showDetails() {
    m_details->clear();
    const QModelIndex current = m_tree->currentIndex();
    for (const Change* change : m_model->changesOf(current.siblingAtColumn(0))) {
        QString what;
        if (change->field == "prim") {
            what = tr("prim");
        } else if (change->path.IsPropertyPath()) {
            what = qs(change->path.GetName());
            if (const std::string field = diff::fieldText(*change); !field.empty()) what += QStringLiteral(": ") + qs(field);
        } else {
            what = qs(diff::fieldText(*change));
        }
        const int kind = kindIndex(change->kind);
        const bool plain = !change->array && !change->samples && !change->list && change->field != "prim" && change->field != "property";
        QString a, b;
        if (plain) {
            a = change->oldValue.empty() ? tr("(none)") : qs(change->oldValue);
            b = change->newValue.empty() ? tr("(none)") : qs(change->newValue);
        } else if (change->kind == ChangeKind::Added) {
            a = tr("(none)");
            b = qs(diff::valuesText(*change));
        } else if (change->kind == ChangeKind::Removed) {
            a = qs(diff::valuesText(*change));
            b = tr("(none)");
        } else {
            b = qs(diff::valuesText(*change));
        }
        auto* item = new QTreeWidgetItem(m_details, {QStringLiteral("%1 %2").arg(QString(QLatin1Char(kMarks[kind])), what), a, b});
        item->setIcon(0, kindIcon(kind));
        item->setToolTip(0, qs(change->path.GetString()) + (change->type.empty() ? QString() : QStringLiteral(" (%1)").arg(qs(change->type))));
        item->setToolTip(1, a);
        item->setToolTip(2, b);
        if (m_stale) {
            for (int column = 0; column < 3; ++column) item->setForeground(column, QApplication::palette().brush(QPalette::Disabled, QPalette::Text));
        }
    }
}

void StageDiffViewPanel::onSelectionChanged() {
    const StageRefPtr stage = currentStage();
    if (!stage || m_stale) return;
    std::vector<PXR_NS::SdfPath> inA, inB;
    for (const QModelIndex& index : m_tree->selectionModel()->selectedRows()) {
        const PXR_NS::SdfPath path = m_model->path(index);
        if (path.IsEmpty() || path.IsAbsoluteRootPath()) continue;
        if (stage->usdStage()->GetPrimAtPath(path)) {
            inA.push_back(path);
        } else if (m_otherStage && m_otherStage->usdStage()->GetPrimAtPath(path)) {
            inB.push_back(path);
        }
    }
    if (!inA.empty()) stageManager()->setSelectedPaths(stage, inA);
    if (!inB.empty()) stageManager()->setSelectedPaths(m_otherStage, inB);
}

void StageDiffViewPanel::showMenu(const QPoint& pos) {
    QStringList lines;
    std::vector<PXR_NS::SdfPath> paths;
    for (const QModelIndex& row : m_tree->selectionModel()->selectedRows()) {
        for (const Change* change : m_model->changesOf(row)) lines << qs(diff::textLine(*change));
        const PXR_NS::SdfPath path = m_model->path(row);
        if (!path.IsEmpty() && !path.IsAbsoluteRootPath()) paths.push_back(path);
    }
    QMenu menu(window());
    QAction* copy = menu.addAction(tr("Copy"), this, [lines]() { QApplication::clipboard()->setText(lines.join(QLatin1Char('\n'))); });
    copy->setEnabled(!lines.isEmpty());
    menu.addAction(tr("Copy All Changes"), this, [this]() { QApplication::clipboard()->setText(reportText()); })
        ->setEnabled(m_hasResult);
    menu.addSeparator();
    const PXR_NS::SdfPath clicked = m_model->path(m_tree->indexAt(pos));
    const bool prim = !clicked.IsEmpty() && !clicked.IsAbsoluteRootPath();
    QAction* inB = menu.addAction(tr("Select in %1").arg(nameB()), this, [this, paths]() {
        std::vector<PXR_NS::SdfPath> there;
        for (const PXR_NS::SdfPath& path : paths) {
            if (m_otherStage->usdStage()->GetPrimAtPath(path)) there.push_back(path);
        }
        if (!there.empty()) stageManager()->setSelectedPaths(m_otherStage, there);
    });
    inB->setEnabled(m_otherStage && !paths.empty() && !m_stale);
    inB->setToolTip(tr("Only when B is an open stage"));
    menu.addAction(tr("Compare Only This Prim"), this, [this, clicked]() {
            setRoot(clicked);
            compare();
        })
        ->setEnabled(prim && !m_diff);
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

void StageDiffViewPanel::populateOptionsMenu(QMenu* menu) {
    menu->addAction(m_compareAction);
    menu->addAction(m_instancesAction);
    m_instancesAction->setEnabled(!layers());
    menu->addAction(m_layersAction);
    // With the saved file, it's always the layers.
    m_layersAction->setEnabled(!m_savedLayer);
    QAction* whole = menu->addAction(tr("Compare Whole Stage"), this, [this]() {
        setRoot({});
        compare();
    });
    whole->setEnabled(!m_root.IsEmpty() && !m_diff);
    menu->addSeparator();
    menu->addAction(tr("Copy All Changes"), this, [this]() { QApplication::clipboard()->setText(reportText()); })->setEnabled(m_hasResult);
    menu->addAction(tr("Save Report..."), this, &StageDiffViewPanel::saveReport)->setEnabled(m_hasResult);
}

QString StageDiffViewPanel::reportText() const {
    QStringList lines;
    for (const Change& change : m_changes) lines << qs(diff::textLine(change));
    lines << qs(diff::summaryLine(m_summary, m_resultA.toStdString(), m_resultB.toStdString()));
    return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

QString StageDiffViewPanel::reportJson() const {
    QStringList lines;
    lines << qs(diff::jsonStart(layers() ? "layers" : "stage", m_resultA.toStdString(), m_resultB.toStdString()));
    for (const Change& change : m_changes) lines << qs(diff::jsonLine(change));
    lines << qs(diff::jsonDone(m_summary));
    return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

void StageDiffViewPanel::saveReport() {
    const QString textFilter = tr("Text (*.txt)");
    const QString jsonFilter = tr("JSON Lines (*.jsonl)");
    QString chosen;
    QString path = QFileDialog::getSaveFileName(this, tr("Save Report"), QStringLiteral("stage_diff.txt"),
                                                textFilter + QStringLiteral(";;") + jsonFilter, &chosen);
    if (path.isEmpty()) return;
    const bool json = chosen == jsonFilter || path.endsWith(QLatin1String(".jsonl")) || path.endsWith(QLatin1String(".json"));
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, tr("Save Report"), tr("%1 couldn't be written: %2").arg(path, file.errorString()));
        return;
    }
    file.write((json ? reportJson() : reportText()).toUtf8());
}

}  // namespace usdcc::usd
