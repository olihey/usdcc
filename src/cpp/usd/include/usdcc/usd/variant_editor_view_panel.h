#pragma once

#include "usdcc/core/export.h"

#include "usdcc/core/signal.h"
#include "usdcc/ui/view_panel.h"
#include "usdcc/usd/stage.h"
#include "usdcc/usd/variant_actions.h"

#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/prim.h>

#include <QFrame>
#include <QString>

#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QBoxLayout;
class QComboBox;
class QLabel;
class QListWidget;
class QPushButton;
class QSplitter;
class QStackedWidget;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace usdcc::usd {

class StageManager;
class UndoManager;

// The amber line that says edits are going into a variant, with a way out
// (docs/done/VARIANT_EDITOR.md §5). Hidden the rest of the time. It follows its stage.
class USDCC_USD_UI_API VariantEditBanner : public QFrame {
    Q_OBJECT

public:
    explicit VariantEditBanner(QWidget* parent = nullptr);
    void setStage(const StageRefPtr& stage);
    // A second sentence, such as why the shown prim can't be edited.
    void setDetail(const QString& detail);
    QLabel* label() const { return m_label; }
    QPushButton* exitButton() const { return m_exit; }

private:
    void update();

    StageRefPtr m_stage;
    QLabel* m_label;
    QPushButton* m_exit;
    QString m_detail;
    usdcc::core::Signal<>::Connection m_changed;
};

// "Editing look=red on /Chair", for the banner and the status bar. Empty out of the mode.
QString variantEditText(const Stage& stage);

// The Variant Editor (docs/done/VARIANT_EDITOR.md §4): one set's variants on one prim, and
// what the selected one changes. It shows the nearest variant set at or above the selected
// prim, or the one picked in its Set list, and a pin keeps it there. It also stays on a set
// while a variant of it is being edited.
//
// Variant edit mode ends with the last Variant Editor showing the stage: closed, or switched
// to another stage.
class USDCC_USD_UI_API VariantEditorViewPanel : public usdcc::ui::ViewPanel {
    Q_OBJECT

public:
    // Its id in the ViewPanelRegistry.
    static constexpr const char* kPanelType = "variantEditor";

    VariantEditorViewPanel(StageManager* stageManager, StageRefPtr stage, std::shared_ptr<UndoManager> undo,
                           const QString& title = QStringLiteral("Variant Editor"), QWidget* parent = nullptr);
    ~VariantEditorViewPanel() override;

    ViewPanel* duplicate(QWidget* parent = nullptr) const override;
    // The set it shows, and whether it's pinned to it.
    QJsonObject saveSessionState() const override;
    void restoreSessionState(const QJsonObject& state) override;

    // Shows a set of a prim of its stage, pinned or not. False, and nothing done, if there is
    // no such set.
    bool showSet(const PXR_NS::SdfPath& prim, const std::string& set);
    // Both empty when it shows none.
    const PXR_NS::SdfPath& prim() const { return m_prim; }
    const std::string& set() const { return m_set; }

    void setPinned(bool pinned);
    bool isPinned() const;

    // The app sets it: opens a panel on the stage.
    static void setOpenHook(std::function<VariantEditorViewPanel*(const StageRefPtr&)> open);
    // Brings forward a panel that shows this set, else one that isn't held on another, else
    // opens one. Null when there is no such set, or no panel to show and no hook.
    static VariantEditorViewPanel* showFor(const StageRefPtr& stage, const PXR_NS::SdfPath& prim, const std::string& set);

    QComboBox* setCombo() const { return m_setCombo; }
    QListWidget* variantList() const { return m_list; }
    QTreeWidget* opinionTree() const { return m_tree; }
    QPushButton* addButton() const { return m_add; }
    QPushButton* renameButton() const { return m_rename; }
    QPushButton* duplicateButton() const { return m_duplicate; }
    QPushButton* removeButton() const { return m_remove; }
    QPushButton* editButton() const { return m_edit; }
    VariantEditBanner* banner() const { return m_banner; }
    // Whether it's saying there's nothing to show.
    bool isEmpty() const;
    // Selects a variant in the list.
    void selectVariant(const std::string& name);
    // At once, instead of after the short wait a stage change gets.
    void refresh();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void populateOptionsMenu(QMenu* menu) override;
    void onStageChanged(const StageRefPtr& stage) override;
    void refreshContent() override { refresh(); }

private:
    enum Column {
        Name,
        Value,
        Remove
    };

    // Lays the panel out in portrait (Qt::Vertical: what the selected variant changes below the
    // list) or, in a panel wider than it is high, with the two side by side.
    void arrange(Qt::Orientation orientation);
    // The least width of the body at which the two are put side by side.
    int besideWidth() const;
    // Gives the list and what a variant changes their shares of the room.
    void shareOut();
    // The shown prim, while it has the shown set.
    PXR_NS::UsdPrim shownPrim() const;
    // Whether a variant of the shown set is being edited.
    bool isEditingHere() const;
    // Makes `set` of `prim` the shown one, for the next refresh().
    void setShown(const PXR_NS::UsdPrim& prim, const std::string& set);
    // Moves to the set the selection leads to; false if that changes nothing.
    bool followSelection(const std::vector<PXR_NS::SdfPath>& paths);
    void onVariantEditChanged();
    // Leaves variant edit mode once the variant being edited is gone (an undo, say).
    void checkEditedVariant();
    // Leaves it on `stage`, unless another open Variant Editor shows that stage.
    void leaveVariantEdit(const StageRefPtr& stage);
    std::string currentVariant() const;
    const variant_actions::VariantEntry* currentEntry() const;
    void fillSetCombo(const PXR_NS::UsdPrim& prim);
    void fillVariantList(const PXR_NS::UsdPrim& prim);
    void showOpinions();
    void addOpinions(QTreeWidgetItem* parent, const std::vector<variant_actions::Opinion>& opinions,
                     const PXR_NS::SdfLayerHandle& layer, bool removable);
    void updateButtons();
    void onOpinionClicked(QTreeWidgetItem* item, int column);
    void toggleEdit();
    void askAdd();
    void askRename();
    void askDuplicate();
    void askRemove();

    std::shared_ptr<UndoManager> m_undo;
    std::weak_ptr<Stage> m_attached;  // the stage onStageChanged() was last given
    PXR_NS::SdfPath m_prim;
    std::string m_set;
    std::optional<std::string> m_variantToSelect;  // by the next refresh()
    std::vector<variant_actions::VariantEntry> m_entries;
    struct Row {
        variant_actions::Opinion opinion;
        PXR_NS::SdfLayerHandle layer;
        bool removable = false;
    };
    std::deque<Row> m_rows;

    QToolButton* m_pin;
    QStackedWidget* m_stack;
    QLabel* m_empty;
    QWidget* m_body;
    QBoxLayout* m_header;
    QLabel* m_primLabel;
    QComboBox* m_setCombo;
    QSplitter* m_splitter;
    bool m_splitByHand = false;  // the user moved the handle: their sizes stay
    QLabel* m_note;
    QListWidget* m_list;
    QTreeWidget* m_tree;
    QPushButton* m_add;
    QPushButton* m_rename;
    QPushButton* m_duplicate;
    QPushButton* m_remove;
    QPushButton* m_edit;
    VariantEditBanner* m_banner;
    usdcc::core::Signal<const StageChanges&>::Connection m_stageChanged;
    usdcc::core::Signal<>::Connection m_variantEditChanged;
    usdcc::core::Signal<>::Connection m_editTargetChanged;
    usdcc::core::Signal<const PrimMoves&>::Connection m_primsMoved;
    usdcc::core::Signal<StageRefPtr, std::vector<PXR_NS::SdfPath>>::Connection m_selectionChanged;
};

// The Attribute Editor's set actions. Each asks what it needs, then does it as one
// undo step. Removing asks only when the set holds opinions here.
bool addVariantSetInteractively(const StageRefPtr& stage, UndoManager& undo, const PXR_NS::SdfPath& prim, QWidget* parent);
bool renameVariantSetInteractively(const StageRefPtr& stage, UndoManager& undo, const PXR_NS::SdfPath& prim,
                                   const std::string& set, QWidget* parent);
bool removeVariantSetInteractively(const StageRefPtr& stage, UndoManager& undo, const PXR_NS::SdfPath& prim,
                                   const std::string& set, QWidget* parent);

}  // namespace usdcc::usd
