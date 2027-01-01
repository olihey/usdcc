#include "usdcc/usd/variant_editor_view_panel.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/ui/theme.h"

#include "usdcc/ui/scaled_metrics.h"
#include "usdcc/usd/prim_actions.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usd/variantSets.h>

#include <QBoxLayout>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEvent>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace usdcc::usd {

using namespace PXR_NS;

namespace {

// The least width for showing what a variant changes beside the list instead of below it.
constexpr int kBesideWidth = 480;

USDCC_DECLARE_TR_FUNCTION("usdcc::usd::VariantEditorViewPanel")
using usdcc::core::qs;

// Asks for one or more names, with OK only while they're all usable, and saying why not.
class NameDialog : public QDialog {
public:
    struct Field {
        QString label;
        QString text;
        // Empty when `name` will do, else why it won't.
        std::function<QString(const std::string& name)> problem;
    };

    NameDialog(const QString& title, std::vector<Field> fields, QWidget* parent) : QDialog(parent), m_fields(std::move(fields)) {
        setObjectName(QStringLiteral("variantNameDialog"));
        setWindowTitle(title);
        auto* layout = new QVBoxLayout(this);
        auto* form = new QFormLayout;
        for (const Field& field : m_fields) {
            auto* edit = new QLineEdit(field.text, this);
            connect(edit, &QLineEdit::textChanged, this, [this]() { validate(); });
            form->addRow(field.label, edit);
            m_edits.push_back(edit);
        }
        layout->addLayout(form);
        m_problem = new QLabel(this);
        m_problem->setObjectName(QStringLiteral("propertyNote"));
        m_problem->setWordWrap(true);
        layout->addWidget(m_problem);
        m_buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
        connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        layout->addWidget(m_buttons);
        resize(usdcc::ui::scaled::size(340, 0));
        m_edits.front()->selectAll();
        validate();
    }

    std::string name(std::size_t index) const { return m_edits[index]->text().trimmed().toStdString(); }

private:
    void validate() {
        QString problem;
        for (std::size_t i = 0; i < m_fields.size() && problem.isEmpty(); ++i) problem = m_fields[i].problem(name(i));
        m_problem->setText(problem);
        m_buttons->button(QDialogButtonBox::Ok)->setEnabled(problem.isEmpty());
    }

    std::vector<Field> m_fields;
    std::vector<QLineEdit*> m_edits;
    QLabel* m_problem;
    QDialogButtonBox* m_buttons;
};

QString setNameProblem(const UsdPrim& prim, const std::string& name, const std::string& current = std::string()) {
    if (name.empty()) return tr("Give it a name.");
    if (!variant_actions::isValidSetName(name)) return tr("Letters, digits and _ only, not starting with a digit.");
    if (name != current && prim.GetVariantSets().HasVariantSet(name)) return tr("This prim already has that set.");
    return {};
}

QString variantNameProblem(const std::vector<variant_actions::VariantEntry>& entries, const std::string& name) {
    if (name.empty()) return tr("Give it a name.");
    if (!variant_actions::isValidVariantName(name)) return tr("Letters, digits, _, | and - only.");
    const bool taken = std::any_of(entries.begin(), entries.end(),
                                   [&](const variant_actions::VariantEntry& e) { return e.name == name; });
    return taken ? tr("This set already has that variant.") : QString();
}

// How many opinions the set's variants hold here.
int setOpinionsHere(const StageRefPtr& stage, const UsdPrim& prim, const std::string& set) {
    int count = 0;
    for (const variant_actions::VariantEntry& entry : variant_actions::variantsOf(stage, prim, set)) {
        count += variant_actions::opinionsHere(entry);
    }
    return count;
}

// A second variant's starting name: "red_copy", "red_copy2", ...
std::string unusedCopyName(const std::vector<variant_actions::VariantEntry>& entries, const std::string& name) {
    const auto taken = [&](const std::string& candidate) {
        return std::any_of(entries.begin(), entries.end(),
                           [&](const variant_actions::VariantEntry& e) { return e.name == candidate; });
    };
    std::string candidate = name + "_copy";
    for (int i = 2; taken(candidate); ++i) candidate = name + "_copy" + std::to_string(i);
    return candidate;
}

QString opinionsText(int count) { return count == 1 ? tr("1 opinion") : tr("%1 opinions").arg(count); }

// Every Variant Editor there is, closed ones included.
std::vector<VariantEditorViewPanel*>& panelList() {
    static std::vector<VariantEditorViewPanel*> panels;
    return panels;
}

std::function<VariantEditorViewPanel*(const StageRefPtr&)>& openHook() {
    static std::function<VariantEditorViewPanel*(const StageRefPtr&)> hook;
    return hook;
}

UsdPrim primWithSet(const StageRefPtr& stage, const SdfPath& path, const std::string& set) {
    if (!stage || path.IsEmpty() || set.empty()) return {};
    const UsdPrim prim = stage->usdStage()->GetPrimAtPath(path);
    return prim && prim.GetVariantSets().HasVariantSet(set) ? prim : UsdPrim();
}

// `prim`, or the nearest one above it, that has a variant set.
UsdPrim nearestWithSets(UsdPrim prim) {
    for (; prim && !prim.IsPseudoRoot(); prim = prim.GetParent()) {
        if (!prim.GetVariantSets().GetNames().empty()) return prim;
    }
    return {};
}

bool editedVariantExists(const Stage& stage) {
    const std::optional<VariantEdit>& edit = stage.variantEdit();
    if (!edit) return true;
    const UsdPrim prim = stage.usdStage()->GetPrimAtPath(edit->prim);
    return prim && prim.GetVariantSets().HasVariantSet(edit->set) &&
           prim.GetVariantSet(edit->set).HasAuthoredVariant(edit->variant);
}

// A prim's path, with its middle left out when there isn't room for it.
class PathLabel : public QLabel {
public:
    explicit PathLabel(QWidget* parent) : QLabel(parent) {
        setTextFormat(Qt::PlainText);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    }

protected:
    // The whole path is its tooltip.
    bool event(QEvent* event) override {
        const bool handled = QLabel::event(event);
        if (event->type() == QEvent::Resize || event->type() == QEvent::ToolTipChange || event->type() == QEvent::FontChange) {
            setText(fontMetrics().elidedText(toolTip(), Qt::ElideMiddle, contentsRect().width()));
        }
        return handled;
    }
};

}  // namespace

QString variantEditText(const Stage& stage) {
    const std::optional<VariantEdit>& edit = stage.variantEdit();
    if (!edit) return {};
    return tr("Editing %1=%2 on %3").arg(qs(edit->set), qs(edit->variant), qs(edit->prim.GetString()));
}

VariantEditBanner::VariantEditBanner(QWidget* parent) : QFrame(parent) {
    setObjectName(QStringLiteral("variantEditBanner"));
    setAttribute(Qt::WA_StyledBackground);
    auto* layout = new QHBoxLayout(this);
    usdcc::ui::scaled::margins(layout, 8, 4, 4, 4);
    usdcc::ui::scaled::spacing(layout, 8);
    m_label = new QLabel(this);
    m_label->setWordWrap(true);
    layout->addWidget(m_label, 1);
    m_exit = new QPushButton(QCoreApplication::translate("usdcc::usd::VariantEditorViewPanel", "Exit"), this);
    m_exit->setAutoDefault(false);
    m_exit->setToolTip(QCoreApplication::translate("usdcc::usd::VariantEditorViewPanel", "Stop editing the variant: edits go to the layer again"));
    connect(m_exit, &QPushButton::clicked, this, [this]() {
        // Queued: leaving rebuilds what this banner may be in.
        const StageRefPtr stage = m_stage;
        QMetaObject::invokeMethod(this, [stage]() { if (stage) stage->exitVariantEdit(); }, Qt::QueuedConnection);
    });
    layout->addWidget(m_exit);
    hide();
}

void VariantEditBanner::setStage(const StageRefPtr& stage) {
    m_stage = stage;
    m_changed = stage ? stage->variantEditChanged.connect([this]() { update(); }) : usdcc::core::Signal<>::Connection();
    update();
}

void VariantEditBanner::setDetail(const QString& detail) {
    m_detail = detail;
    update();
}

void VariantEditBanner::update() {
    const QString text = m_stage ? variantEditText(*m_stage) : QString();
    setVisible(!text.isEmpty());
    m_label->setText(m_detail.isEmpty() ? text : text + QStringLiteral(". ") + m_detail);
}

VariantEditorViewPanel::VariantEditorViewPanel(StageManager* stageManager, StageRefPtr stage, std::shared_ptr<UndoManager> undo,
                                               const QString& title, QWidget* parent)
    : usdcc::ui::ViewPanel(stageManager, std::move(stage), title, parent), m_undo(std::move(undo)) {
    auto* container = new QWidget(this);
    auto* layout = new QVBoxLayout(container);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* toolbar = new QWidget(container);
    toolbar->setObjectName(QStringLiteral("panelToolbar"));
    toolbar->setAttribute(Qt::WA_StyledBackground);
    auto* toolbarLayout = new QHBoxLayout(toolbar);
    addPanelControls(toolbarLayout);
    m_pin = new QToolButton(toolbar);
    m_pin->setObjectName(QStringLiteral("variantEditorPin"));
    m_pin->setText(tr("Pin"));
    m_pin->setCheckable(true);
    m_pin->setToolTip(tr("Stay on this variant set when the selection changes"));
    toolbarLayout->addWidget(m_pin);
    layout->addWidget(toolbar);

    m_stack = new QStackedWidget(container);
    m_empty = new QLabel(m_stack);
    m_empty->setAlignment(Qt::AlignCenter);
    m_empty->setWordWrap(true);
    m_body = new QWidget(m_stack);
    m_stack->addWidget(m_empty);
    m_stack->addWidget(m_body);
    layout->addWidget(m_stack, 1);
    auto* body = new QVBoxLayout(m_body);
    usdcc::ui::scaled::margins(body, 8, 6, 8, 8);
    usdcc::ui::scaled::spacing(body, 6);

    m_header = new QBoxLayout(QBoxLayout::TopToBottom);
    usdcc::ui::scaled::spacing(m_header, 6);
    m_primLabel = new PathLabel(m_body);
    m_primLabel->setObjectName(QStringLiteral("variantEditorPrim"));
    m_header->addWidget(m_primLabel, 1);
    auto* setRow = new QHBoxLayout;
    usdcc::ui::scaled::spacing(setRow, 6);
    setRow->addWidget(new QLabel(tr("Set:"), m_body));
    m_setCombo = new QComboBox(m_body);
    m_setCombo->setObjectName(QStringLiteral("variantEditorSet"));
    m_setCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    setRow->addWidget(m_setCombo, 1);
    m_header->addLayout(setRow);
    body->addLayout(m_header);

    m_banner = new VariantEditBanner(m_body);
    body->addWidget(m_banner);

    m_splitter = new QSplitter(Qt::Vertical, m_body);
    m_splitter->setChildrenCollapsible(false);
    auto* left = new QWidget(m_splitter);
    auto* leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    usdcc::ui::scaled::spacing(leftLayout, 4);
    m_list = new QListWidget(left);
    leftLayout->addWidget(m_list, 1);
    auto* listButtons = new QHBoxLayout;
    usdcc::ui::scaled::spacing(listButtons, 4);
    auto button = [&](const QString& text, const QString& tip, void (VariantEditorViewPanel::*action)()) {
        auto* b = new QPushButton(text, left);
        b->setAutoDefault(false);
        b->setToolTip(tip);
        connect(b, &QPushButton::clicked, this, [this, action]() {
            // Queued: each opens a dialog, or rebuilds the list.
            QMetaObject::invokeMethod(this, [this, action]() { (this->*action)(); }, Qt::QueuedConnection);
        });
        listButtons->addWidget(b);
        return b;
    };
    m_add = button(tr("Add"), tr("Add an empty variant"), &VariantEditorViewPanel::askAdd);
    m_rename = button(tr("Rename"), QString(), &VariantEditorViewPanel::askRename);
    m_duplicate = button(tr("Duplicate"), tr("A new variant with the same opinions"), &VariantEditorViewPanel::askDuplicate);
    m_remove = button(tr("Remove"), QString(), &VariantEditorViewPanel::askRemove);
    leftLayout->addLayout(listButtons);
    m_edit = new QPushButton(tr("Edit Variant"), left);
    m_edit->setAutoDefault(false);
    connect(m_edit, &QPushButton::clicked, this, [this]() {
        QMetaObject::invokeMethod(this, [this]() { toggleEdit(); }, Qt::QueuedConnection);
    });
    leftLayout->addWidget(m_edit);

    auto* right = new QWidget(m_splitter);
    auto* rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    usdcc::ui::scaled::spacing(rightLayout, 4);
    m_tree = new QTreeWidget(right);
    m_tree->setColumnCount(3);
    m_tree->setHeaderLabels({tr("What it changes"), tr("Value"), QString()});
    m_tree->setSelectionMode(QAbstractItemView::NoSelection);
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(Name, QHeaderView::Interactive);
    m_tree->header()->setSectionResizeMode(Value, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(Remove, QHeaderView::Fixed);
    m_tree->setColumnWidth(Remove, usdcc::ui::scaled::pixels(26));
    rightLayout->addWidget(m_tree, 1);
    m_note = new QLabel(right);
    m_note->setObjectName(QStringLiteral("propertyNote"));
    m_note->setWordWrap(true);
    rightLayout->addWidget(m_note);

    m_splitter->addWidget(left);
    m_splitter->addWidget(right);
    body->addWidget(m_splitter, 1);
    arrange(Qt::Vertical);
    m_body->installEventFilter(this);
    m_splitter->installEventFilter(this);
    connect(m_splitter, &QSplitter::splitterMoved, this, [this]() { m_splitByHand = true; });
    setContentWidget(container);

    // Unpinned, it goes back to what the selection leads to.
    connect(m_pin, &QToolButton::toggled, this, [this](bool pinned) {
        if (pinned || isEditingHere() || !currentStage()) return;
        followSelection(this->stageManager()->selectedPaths(currentStage()));
        refreshNowOrWhenShown();
    });
    connect(m_setCombo, &QComboBox::activated, this, [this](int index) { showSet(m_prim, m_setCombo->itemText(index).toStdString()); });
    // On the selection, not the current item: a click makes a row current before
    // it selects it.
    connect(m_list, &QListWidget::itemSelectionChanged, this, [this]() {
        showOpinions();
        updateButtons();
    });
    connect(m_list, &QListWidget::itemDoubleClicked, this, [this]() {
        QMetaObject::invokeMethod(this, [this]() { if (!isEditingHere()) toggleEdit(); }, Qt::QueuedConnection);
    });
    connect(m_tree, &QTreeWidget::itemClicked, this, &VariantEditorViewPanel::onOpinionClicked);
    // Closing the tab only hides the panel.
    connect(this, &ads::CDockWidget::closed, this, [this]() { leaveVariantEdit(currentStage()); });
    usdcc::ui::theme::onChanged(this, [this]() { scheduleRefresh(); });
    m_selectionChanged = this->stageManager()->selectionChanged.connect([this](const StageRefPtr& changed, const std::vector<SdfPath>& paths) {
        if (changed != currentStage() || isPinned() || isEditingHere()) return;
        if (followSelection(paths)) refreshNowOrWhenShown();
    });

    panelList().push_back(this);
    refreshStageCombo();
    // See ViewportViewPanel's constructor for why this is explicit.
    onStageChanged(currentStage());
}

VariantEditorViewPanel::~VariantEditorViewPanel() {
    std::erase(panelList(), this);
    m_stageChanged = {};
    m_variantEditChanged = {};
    m_editTargetChanged = {};
    // A closed one left the mode as it closed: it may have been entered again elsewhere.
    if (!isClosed()) leaveVariantEdit(currentStage());
}

usdcc::ui::ViewPanel* VariantEditorViewPanel::duplicate(QWidget* parent) const {
    auto* copy = new VariantEditorViewPanel(stageManager(), currentStage(), m_undo, windowTitle(), parent);
    if (copy->showSet(m_prim, m_set)) copy->m_variantToSelect = currentVariant();
    copy->setPinned(isPinned());
    return copy;
}

QJsonObject VariantEditorViewPanel::saveSessionState() const {
    if (m_prim.IsEmpty()) return {};
    return {{QStringLiteral("prim"), qs(m_prim.GetString())},
            {QStringLiteral("set"), qs(m_set)},
            {QStringLiteral("pinned"), isPinned()}};
}

void VariantEditorViewPanel::restoreSessionState(const QJsonObject& state) {
    const std::string prim = state.value(QStringLiteral("prim")).toString().toStdString();
    if (!SdfPath::IsValidPathString(prim)) return;
    if (showSet(SdfPath(prim), state.value(QStringLiteral("set")).toString().toStdString())) {
        setPinned(state.value(QStringLiteral("pinned")).toBool());
    }
}

void VariantEditorViewPanel::setPinned(bool pinned) { m_pin->setChecked(pinned); }
bool VariantEditorViewPanel::isPinned() const { return m_pin->isChecked(); }
bool VariantEditorViewPanel::isEmpty() const { return m_stack->currentWidget() == m_empty; }

void VariantEditorViewPanel::setOpenHook(std::function<VariantEditorViewPanel*(const StageRefPtr&)> open) { openHook() = std::move(open); }

VariantEditorViewPanel* VariantEditorViewPanel::showFor(const StageRefPtr& stage, const SdfPath& prim, const std::string& set) {
    if (!primWithSet(stage, prim, set)) return nullptr;
    VariantEditorViewPanel* panel = nullptr;
    for (VariantEditorViewPanel* each : panelList()) {
        if (each->isClosed() || each->currentStage() != stage) continue;
        if (each->prim() == prim && each->set() == set) {
            panel = each;
            break;
        }
        if (!panel && !each->isPinned() && !each->isEditingHere()) panel = each;
    }
    if (!panel && openHook()) panel = openHook()(stage);
    if (!panel) return nullptr;
    panel->showSet(prim, set);
    panel->setAsCurrentTab();
    panel->raise();
    return panel;
}

bool VariantEditorViewPanel::eventFilter(QObject* watched, QEvent* event) {
    // A layout request: a larger font or scale can need more width than there is.
    if (watched == m_body && (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest)) {
        const QSize size = m_body->size();
        const bool beside = size.width() > size.height() && size.width() >= besideWidth();
        const Qt::Orientation wanted = beside ? Qt::Horizontal : Qt::Vertical;
        if (m_splitter->orientation() != wanted) arrange(wanted);
    }
    // By itself the splitter keeps the ratio it has, which the list's least height skews in a
    // small panel.
    if (watched == m_splitter && event->type() == QEvent::Resize && !m_splitByHand) shareOut();
    return ViewPanel::eventFilter(watched, event);
}

int VariantEditorViewPanel::besideWidth() const {
    // The same whichever way they are arranged, or the two would alternate.
    const QMargins margins = m_body->layout()->contentsMargins();
    const int both = m_splitter->widget(0)->minimumSizeHint().width() + m_tree->minimumSizeHint().width();
    const int around = margins.left() + margins.right() + m_splitter->handleWidth() + usdcc::ui::scaled::pixels(6);
    return std::max(usdcc::ui::scaled::pixels(kBesideWidth), both + around);
}

void VariantEditorViewPanel::arrange(Qt::Orientation orientation) {
    const bool beside = orientation == Qt::Horizontal;
    // Side by side needs more width than a column. Held to that, the body could never become
    // narrow enough to be one again.
    m_body->setMinimumWidth(beside ? 1 : 0);
    m_header->setDirection(beside ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    m_splitter->setOrientation(orientation);
    usdcc::ui::scaled::margins(m_splitter->widget(1)->layout(), beside ? 6 : 0, beside ? 0 : 6, 0, 0);
    m_tree->setColumnWidth(Name, usdcc::ui::scaled::pixels(beside ? 170 : 140));
    m_splitByHand = false;
    shareOut();
}

void VariantEditorViewPanel::shareOut() {
    // What a variant changes is the longer list: below, it gets two thirds of the height.
    const bool beside = m_splitter->orientation() == Qt::Horizontal;
    const int length = beside ? m_splitter->width() : m_splitter->height();
    const int list = beside ? length * 2 / 5 : length / 3;
    m_splitter->setSizes({list, length - list});
}

void VariantEditorViewPanel::populateOptionsMenu(QMenu* menu) {
    menu->addAction(tr("Refresh"), this, &VariantEditorViewPanel::refresh);
}

void VariantEditorViewPanel::onStageChanged(const StageRefPtr& stage) {
    m_stageChanged = {};
    m_variantEditChanged = {};
    m_editTargetChanged = {};
    m_primsMoved = {};
    const StageRefPtr before = m_attached.lock();
    m_attached = stage;
    if (before && before != stage) leaveVariantEdit(before);
    // What it was pinned to is in the other stage.
    m_prim = SdfPath();
    m_set.clear();
    m_variantToSelect.reset();
    setPinned(false);
    m_banner->setStage(stage);
    if (stage) {
        m_stageChanged = stage->changed.connect([this](const StageChanges&) {
            checkEditedVariant();
            scheduleRefresh();
        });
        m_editTargetChanged = stage->editTargetChanged.connect([this]() { scheduleRefresh(); });
        m_variantEditChanged = stage->variantEditChanged.connect([this]() { onVariantEditChanged(); });
        m_primsMoved = stage->primsMoved.connect([this](const PrimMoves& moves) {
            m_prim = pathAfterMoves(m_prim, moves);
            scheduleRefresh();
        });
        followSelection(stageManager()->selectedPaths(stage));
    }
    refreshNowOrWhenShown();
}

UsdPrim VariantEditorViewPanel::shownPrim() const { return primWithSet(currentStage(), m_prim, m_set); }

bool VariantEditorViewPanel::isEditingHere() const { return currentStage() && currentStage()->isEditingVariantSet(m_prim, m_set); }

void VariantEditorViewPanel::setShown(const UsdPrim& prim, const std::string& set) {
    m_prim = prim.GetPath();
    m_set = set;
    // Starts on what's selected, so the tree shows what's in the scene.
    m_variantToSelect = prim.GetVariantSet(set).GetVariantSelection();
}

bool VariantEditorViewPanel::showSet(const SdfPath& prim, const std::string& set) {
    const UsdPrim wanted = primWithSet(currentStage(), prim, set);
    if (!wanted) return false;
    if (prim != m_prim || set != m_set) {
        setShown(wanted, set);
        refreshNowOrWhenShown();
    }
    return true;
}

bool VariantEditorViewPanel::followSelection(const std::vector<SdfPath>& paths) {
    for (const SdfPath& path : paths) {
        const UsdPrim prim = nearestWithSets(currentStage()->usdStage()->GetPrimAtPath(path));
        if (!prim) continue;
        // The set of the same name, for going from one prim to the next like it.
        const std::vector<std::string> names = prim.GetVariantSets().GetNames();
        const bool same = std::find(names.begin(), names.end(), m_set) != names.end();
        if (same && prim.GetPath() == m_prim) return false;
        setShown(prim, same ? m_set : names.front());
        return true;
    }
    return false;
}

void VariantEditorViewPanel::onVariantEditChanged() {
    if (!isEditingHere()) {
        scheduleRefresh();
        return;
    }
    // Follows the mode, wherever it was moved from (the Attribute Editor's combo).
    const std::optional<VariantEdit>& edit = currentStage()->variantEdit();
    if (edit) m_variantToSelect = edit->variant;
    QTimer::singleShot(0, this, [this]() { refreshNowOrWhenShown(); });
}

void VariantEditorViewPanel::checkEditedVariant() {
    if (editedVariantExists(*currentStage())) return;
    // Not from inside a change notice: leaving edits the session layer.
    QTimer::singleShot(0, this, [this]() {
        const StageRefPtr stage = currentStage();
        if (stage && !editedVariantExists(*stage)) stage->exitVariantEdit();
    });
}

void VariantEditorViewPanel::leaveVariantEdit(const StageRefPtr& stage) {
    if (!stage || !stage->variantEdit()) return;
    for (const VariantEditorViewPanel* each : panelList()) {
        if (each != this && !each->isClosed() && each->currentStage() == stage) return;
    }
    stage->exitVariantEdit();
}

std::string VariantEditorViewPanel::currentVariant() const {
    const QList<QListWidgetItem*> selected = m_list->selectedItems();
    return selected.isEmpty() ? std::string() : selected.front()->data(Qt::UserRole).toString().toStdString();
}

const variant_actions::VariantEntry* VariantEditorViewPanel::currentEntry() const {
    const std::string name = currentVariant();
    for (const variant_actions::VariantEntry& entry : m_entries) {
        if (entry.name == name) return &entry;
    }
    return nullptr;
}

void VariantEditorViewPanel::selectVariant(const std::string& name) {
    for (int row = 0; row < m_list->count(); ++row) {
        QListWidgetItem* item = m_list->item(row);
        if (item->data(Qt::UserRole).toString().toStdString() == name) {
            m_list->setCurrentItem(item);
            item->setSelected(true);
            return;
        }
    }
}

void VariantEditorViewPanel::refresh() {
    cancelScheduledRefresh();
    const StageRefPtr& stage = currentStage();
    UsdPrim prim = shownPrim();
    if (!prim && stage && !isPinned()) {
        // Gone from under it: renamed away, removed, or undone. Another set of the prim will do.
        if (const UsdPrim had = m_prim.IsEmpty() ? UsdPrim() : stage->usdStage()->GetPrimAtPath(m_prim)) {
            const std::vector<std::string> names = had.GetVariantSets().GetNames();
            if (!names.empty()) setShown(had, names.front());
        }
        prim = shownPrim();
        if (!prim) {
            m_prim = SdfPath();
            m_set.clear();
            followSelection(stageManager()->selectedPaths(stage));
            prim = shownPrim();
        }
    }
    m_pin->setEnabled(prim || isPinned());
    if (!prim) {
        // A pinned one waits for its set to come back.
        m_empty->setText(stage && isPinned() ? tr("%1 has no variant set %2.").arg(qs(m_prim.GetString()), qs(m_set))
                                             : tr("Select a prim with a variant set."));
        m_entries.clear();
        m_list->clear();
        m_stack->setCurrentWidget(m_empty);
        return;
    }
    m_primLabel->setToolTip(qs(m_prim.GetString()));
    fillSetCombo(prim);
    m_entries = variant_actions::variantsOf(stage, prim, m_set);
    fillVariantList(prim);
    showOpinions();
    updateButtons();
    m_stack->setCurrentWidget(m_body);
}

void VariantEditorViewPanel::fillSetCombo(const UsdPrim& prim) {
    const QSignalBlocker blocker(m_setCombo);
    m_setCombo->clear();
    for (const std::string& name : prim.GetVariantSets().GetNames()) m_setCombo->addItem(qs(name));
    m_setCombo->setCurrentIndex(m_setCombo->findText(qs(m_set), Qt::MatchExactly | Qt::MatchCaseSensitive));
}

void VariantEditorViewPanel::fillVariantList(const UsdPrim& prim) {
    const std::string keep = m_variantToSelect.value_or(currentVariant());
    m_variantToSelect.reset();
    const QSignalBlocker blocker(m_list);
    m_list->clear();
    const std::string selection = prim.GetVariantSet(m_set).GetVariantSelection();
    const std::optional<VariantEdit>& edit = currentStage()->variantEdit();
    const bool editingHere = isEditingHere();
    for (const variant_actions::VariantEntry& entry : m_entries) {
        QString text = qs(entry.name);
        if (editingHere && edit && edit->variant == entry.name) {
            text += tr("  (editing)");
        } else if (entry.name == selection) {
            text += tr("  (selected)");
        }
        if (!entry.isHere() && !entry.places.empty()) text += tr("  from %1").arg(qs(entry.places.front().layer->GetDisplayName()));
        auto* item = new QListWidgetItem(text, m_list);
        item->setData(Qt::UserRole, qs(entry.name));
        if (entry.name == selection) {
            QFont font = item->font();
            font.setBold(true);
            item->setFont(font);
        }
        if (entry.name == keep) {
            m_list->setCurrentItem(item);
            item->setSelected(true);
        }
    }
    if (m_list->selectedItems().isEmpty() && m_list->count() > 0) {
        m_list->setCurrentRow(0);
        m_list->item(0)->setSelected(true);
    }
}

void VariantEditorViewPanel::addOpinions(QTreeWidgetItem* parent, const std::vector<variant_actions::Opinion>& opinions,
                                         const SdfLayerHandle& layer, bool removable) {
    for (const variant_actions::Opinion& opinion : opinions) {
        auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_tree);
        QString name = qs(opinion.label);
        switch (opinion.kind) {
            case variant_actions::Opinion::Kind::VariantSet: name = tr("Variant set %1").arg(name); break;
            case variant_actions::Opinion::Kind::Metadata: name = tr("%1 (metadata)").arg(name); break;
            default: break;
        }
        item->setText(Name, name);
        item->setToolTip(Name, qs(opinion.specPath.GetString()));
        item->setText(Value, qs(opinion.value));
        item->setToolTip(Value, qs(opinion.value));
        m_rows.push_back({opinion, layer, removable});
        item->setData(Name, Qt::UserRole, int(m_rows.size()) - 1);
        if (removable) {
            item->setIcon(Remove, usdcc::ui::theme::icon(QStringLiteral(":/usdcc/theme/close.png")));
            item->setToolTip(Remove, tr("Remove this from the variant"));
        }
        addOpinions(item, opinion.children, layer, removable);
    }
}

void VariantEditorViewPanel::showOpinions() {
    m_tree->clear();
    m_rows.clear();
    const StageRefPtr& stage = currentStage();
    const variant_actions::VariantEntry* entry = currentEntry();
    if (!stage || !entry) {
        m_note->clear();
        return;
    }
    // Only opinions in the edit target's layer can go, and only from where edits go.
    const UsdEditTarget target = stage->usdStage()->GetEditTarget();
    int opinions = 0;
    for (const variant_actions::VariantPlace& place : entry->places) {
        const std::vector<variant_actions::Opinion> tree = variant_actions::variantOpinions(place.layer, place.specPath);
        opinions += variant_actions::opinionCount(tree);
        if (place.here) {
            addOpinions(nullptr, tree, place.layer, place.layer == target.GetLayer());
        } else if (!tree.empty()) {
            auto* group = new QTreeWidgetItem(m_tree);
            group->setText(Name, tr("In %1").arg(qs(place.layer->GetDisplayName())));
            group->setToolTip(Name, qs(place.layer->GetIdentifier()));
            addOpinions(group, tree, place.layer, false);
        }
    }
    m_tree->expandAll();
    m_note->setText(opinions == 0 ? tr("It changes nothing yet. Edit Variant, then use the Attribute Editor, gizmos or Outliner.")
                                  : opinionsText(opinions));
}

void VariantEditorViewPanel::updateButtons() {
    const StageRefPtr& stage = currentStage();
    if (!stage) return;
    const UsdPrim prim = stage->usdStage()->GetPrimAtPath(m_prim);
    const bool editable = prim_actions::isEditable(prim);
    const variant_actions::VariantEntry* entry = currentEntry();
    QString why;
    m_add->setEnabled(editable);
    m_duplicate->setEnabled(editable && entry);
    const bool renamable = entry && editable && variant_actions::canRenameVariant(stage, m_prim, m_set, *entry, &why);
    m_rename->setEnabled(renamable);
    m_rename->setToolTip(renamable ? tr("Rename this variant, keeping what it changes") : why);
    why.clear();
    const bool removable = entry && editable && variant_actions::canRemoveVariant(stage, m_prim, m_set, *entry, &why);
    m_remove->setEnabled(removable);
    m_remove->setToolTip(removable ? tr("Remove this variant and what it changes") : why);

    const std::optional<VariantEdit>& edit = stage->variantEdit();
    const bool mine = stage->isEditingVariantSet(m_prim, m_set);
    const bool exits = mine && entry && edit && edit->variant == entry->name;
    m_edit->setText(exits ? tr("Exit Variant") : tr("Edit Variant"));
    m_edit->setEnabled(entry && (mine || !edit) && (mine || editable));
    if (edit && !mine) {
        m_edit->setToolTip(tr("Another variant is being edited: %1").arg(variantEditText(*stage)));
    } else {
        m_edit->setToolTip(exits ? tr("Stop editing it: edits go to the layer again")
                                 : tr("Send edits into this variant, shown selected in the scene"));
    }
}

void VariantEditorViewPanel::onOpinionClicked(QTreeWidgetItem* item, int column) {
    const StageRefPtr stage = currentStage();
    const QVariant itemData = item->data(Name, Qt::UserRole);
    if (!stage || !itemData.isValid() || itemData.toInt() >= int(m_rows.size())) return;
    const Row row = m_rows[std::size_t(itemData.toInt())];
    if (column == Remove && row.removable) {
        // Queued: removing rebuilds this tree, the clicked item included.
        QMetaObject::invokeMethod(
            this, [this, stage, row]() { variant_actions::removeOpinion(*m_undo, stage, row.layer, row.opinion); }, Qt::QueuedConnection);
    } else if (column == Name && row.opinion.kind == variant_actions::Opinion::Kind::Prim) {
        const SdfPath path = row.opinion.specPath.StripAllVariantSelections();
        if (stage->usdStage()->GetPrimAtPath(path)) stageManager()->setSelectedPaths(stage, {path});
    }
}

void VariantEditorViewPanel::toggleEdit() {
    const StageRefPtr stage = currentStage();
    if (!stage || !shownPrim()) return;
    const variant_actions::VariantEntry* entry = currentEntry();
    if (!entry) return;
    const std::optional<VariantEdit>& edit = stage->variantEdit();
    if (stage->isEditingVariantSet(m_prim, m_set) && edit && edit->variant == entry->name) {
        stage->exitVariantEdit();
    } else {
        stage->enterVariantEdit(m_prim, m_set, entry->name);
    }
    refresh();
}

void VariantEditorViewPanel::askAdd() {
    const StageRefPtr stage = currentStage();
    if (!stage || !shownPrim()) return;
    // As they are before the question: the panel may move on while it's open.
    const SdfPath prim = m_prim;
    const std::string set = m_set;
    const std::vector<variant_actions::VariantEntry> entries = m_entries;
    NameDialog dialog(tr("Add a Variant to %1").arg(qs(set)),
                      {{tr("Name:"), QString(), [entries](const std::string& name) { return variantNameProblem(entries, name); }}}, this);
    if (dialog.exec() != QDialog::Accepted) return;
    const std::string name = dialog.name(0);
    if (variant_actions::addVariant(*m_undo, stage, prim, set, name)) {
        refresh();
        selectVariant(name);
    }
}

void VariantEditorViewPanel::askRename() {
    const StageRefPtr stage = currentStage();
    if (!stage || !shownPrim()) return;
    // As they are before the question: the panel may move on while it's open.
    const SdfPath prim = m_prim;
    const std::string set = m_set;
    const std::string variant = currentVariant();
    if (variant.empty()) return;
    const std::vector<variant_actions::VariantEntry> entries = m_entries;
    NameDialog dialog(tr("Rename Variant %1").arg(qs(variant)),
                      {{tr("Name:"), qs(variant), [entries](const std::string& name) { return variantNameProblem(entries, name); }}}, this);
    if (dialog.exec() != QDialog::Accepted) return;
    const std::string name = dialog.name(0);
    if (variant_actions::renameVariant(*m_undo, stage, prim, set, variant, name)) {
        refresh();
        selectVariant(name);
    }
}

void VariantEditorViewPanel::askDuplicate() {
    const StageRefPtr stage = currentStage();
    if (!stage || !shownPrim()) return;
    // As they are before the question: the panel may move on while it's open.
    const SdfPath prim = m_prim;
    const std::string set = m_set;
    const std::string variant = currentVariant();
    if (variant.empty()) return;
    const std::vector<variant_actions::VariantEntry> entries = m_entries;
    NameDialog dialog(tr("Duplicate Variant %1").arg(qs(variant)),
                      {{tr("Name:"), qs(unusedCopyName(entries, variant)),
                        [entries](const std::string& name) { return variantNameProblem(entries, name); }}},
                      this);
    if (dialog.exec() != QDialog::Accepted) return;
    const std::string name = dialog.name(0);
    if (variant_actions::duplicateVariant(*m_undo, stage, prim, set, variant, name)) {
        refresh();
        selectVariant(name);
    }
}

void VariantEditorViewPanel::askRemove() {
    const StageRefPtr stage = currentStage();
    if (!stage || !shownPrim()) return;
    // As they are before the question: the panel may move on while it's open.
    const SdfPath prim = m_prim;
    const std::string set = m_set;
    const variant_actions::VariantEntry* entry = currentEntry();
    if (!entry) return;
    const std::string variant = entry->name;
    const int opinions = variant_actions::opinionsHere(*entry);
    if (opinions > 0) {
        const auto answer = QMessageBox::question(this, tr("Remove Variant %1").arg(qs(variant)),
                                                  tr("Remove %1 and the %2 it holds?").arg(qs(variant), opinionsText(opinions)),
                                                  QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (answer != QMessageBox::Yes) return;
    }
    variant_actions::removeVariant(*m_undo, stage, prim, set, variant);
    refresh();
}

bool addVariantSetInteractively(const StageRefPtr& stage, UndoManager& undo, const SdfPath& prim, QWidget* parent) {
    const UsdPrim usdPrim = stage->usdStage()->GetPrimAtPath(prim);
    if (!usdPrim) return false;
    NameDialog dialog(tr("Add a Variant Set to %1").arg(qs(prim.GetName())),
                      {{tr("Set name:"), QString(), [usdPrim](const std::string& name) { return setNameProblem(usdPrim, name); }},
                       {tr("First variant:"), QStringLiteral("default"),
                        [](const std::string& name) { return variantNameProblem({}, name); }}},
                      parent);
    if (dialog.exec() != QDialog::Accepted) return false;
    return variant_actions::addSet(undo, stage, prim, dialog.name(0), dialog.name(1));
}

bool renameVariantSetInteractively(const StageRefPtr& stage, UndoManager& undo, const SdfPath& prim, const std::string& set,
                                   QWidget* parent) {
    const UsdPrim usdPrim = stage->usdStage()->GetPrimAtPath(prim);
    if (!usdPrim) return false;
    NameDialog dialog(tr("Rename Variant Set %1").arg(qs(set)),
                      {{tr("Set name:"), qs(set), [usdPrim, set](const std::string& name) { return setNameProblem(usdPrim, name, set); }}},
                      parent);
    if (dialog.exec() != QDialog::Accepted) return false;
    return variant_actions::renameSet(undo, stage, prim, set, dialog.name(0));
}

bool removeVariantSetInteractively(const StageRefPtr& stage, UndoManager& undo, const SdfPath& prim, const std::string& set,
                                   QWidget* parent) {
    const UsdPrim usdPrim = stage->usdStage()->GetPrimAtPath(prim);
    if (!usdPrim) return false;
    const int opinions = setOpinionsHere(stage, usdPrim, set);
    if (opinions > 0) {
        const auto answer = QMessageBox::question(parent, tr("Remove Variant Set %1").arg(qs(set)),
                                                  tr("Remove %1, its variants and the %2 they hold?").arg(qs(set), opinionsText(opinions)),
                                                  QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (answer != QMessageBox::Yes) return false;
    }
    return variant_actions::removeSet(undo, stage, prim, set);
}

}  // namespace usdcc::usd
