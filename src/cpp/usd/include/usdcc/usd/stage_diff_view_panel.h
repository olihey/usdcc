#pragma once

#include "usdcc/core/export.h"

#include "usdcc/core/signal.h"
#include "usdcc/ui/view_panel.h"
#include "usdcc/usd/stage.h"
#include "usdcc/usd/stage_diff.h"

#include <QElapsedTimer>
#include <QString>

#include <functional>
#include <memory>
#include <string>
#include <vector>

class QAction;
class QComboBox;
class QLabel;
class QLineEdit;
class QTimer;
class QToolButton;
class QTreeView;
class QTreeWidget;

namespace usdcc::usd {

class StageManager;
class StageDiffModel;

// What is different between the panel's stage (A) and another (B): an open stage, a file
// opened just for the comparison, or A's root layer as it is saved
// (docs/in-progress/STAGE_DIFF.md §6, §9.1). Composed stages, or the root layers' specs (Compare
// Layers, §7). The left shows the prims that changed, or have a change below them, marked added,
// removed or changed; the right the changes of the selected prim, A beside B. Compare runs
// StageDiff in steps on the UI thread, behind the busy card, which can cancel it; an edit to either
// stage meanwhile ends it, and one afterwards leaves the result dimmed until the next Compare.
// Selecting a prim selects it in A (in B when it's only there and B is an open stage).
class USDCC_USD_UI_API StageDiffViewPanel : public usdcc::ui::ViewPanel {
    Q_OBJECT

public:
    explicit StageDiffViewPanel(StageManager* stageManager, StageRefPtr stage, const QString& title = QStringLiteral("Stage Diff"),
                                QWidget* parent = nullptr);
    ~StageDiffViewPanel() override;

    ViewPanel* duplicate(QWidget* parent = nullptr) const override;

    // B: an open stage, or none.
    void compareWith(const StageRefPtr& other);
    // B: a file, opened for the panel only. False, with the reason in `error`, when it
    // doesn't open.
    bool compareWithFile(const QString& path, QString* error = nullptr);
    // B: A's root layer as its file has it, read again; compares layers (§9.1). False, with the
    // reason in `error`, for a root layer with no file or one that doesn't read.
    bool compareWithSaved(QString* error = nullptr);
    bool comparesWithSaved() const { return m_savedLayer != nullptr; }
    // Compare the root layers' specs, not the composed stages.
    void setLayers(bool layers);
    bool layers() const { return m_layers || m_savedLayer; }
    // Compare only this prim and what's under it; empty for the whole stage.
    void setRoot(const PXR_NS::SdfPath& root);
    const PXR_NS::SdfPath& root() const { return m_root; }
    void setInstances(bool instances);

    // Starts a comparison, ending one that's running. Nothing without both stages.
    void compare();
    bool isRunning() const { return m_diff != nullptr; }
    // The last comparison's, or what it had when it was cancelled.
    const std::vector<diff::Change>& changes() const { return m_changes; }
    const diff::Summary& summary() const { return m_summary; }
    // Either stage changed since the changes were found.
    bool isStale() const { return m_stale; }

    // The whole result as usdcc_node diff writes it (§5): text lines or JSON Lines.
    QString reportText() const;
    QString reportJson() const;

    // The app sets it: opens a panel on the stage, or brings one forward.
    static void setShowHook(std::function<StageDiffViewPanel*(const StageRefPtr&)> show);
    static bool canShow();
    // A's panel, comparing it with `other` (none: B stays what it was), from `root`.
    static StageDiffViewPanel* show(const StageRefPtr& stage, const StageRefPtr& other = nullptr,
                                    const PXR_NS::SdfPath& root = {});
    // A's panel, asking for B's file.
    static void showWithFile(const StageRefPtr& stage, QWidget* parent);
    // A's panel, comparing its root layer with its file.
    static void showWithSaved(const StageRefPtr& stage, QWidget* parent);

Q_SIGNALS:
    // A comparison ended, whichever way.
    void finished();

protected:
    void populateOptionsMenu(QMenu* menu) override;
    void onStageChanged(const StageRefPtr& stage) override;

private:
    enum class End {
        Finished,
        Cancelled,
        StageChanged
    };
    PXR_NS::UsdStageRefPtr otherUsdStage() const;
    QString nameA() const;
    QString nameB() const;
    void refreshOtherCombo();
    void onOtherComboChanged(int index);
    void chooseFile();
    void clearResult();
    // Forgets B, whichever it was.
    void resetOther();
    void setStale();
    void step();
    void endRun(End end);
    void abandonRun();
    void updateState();
    void applyFilter();
    void showDetails();
    void onSelectionChanged();
    void showMenu(const QPoint& pos);
    void saveReport();
    void watchOther();

    StageDiffModel* m_model;
    QTreeView* m_tree;
    QTreeWidget* m_details;
    QComboBox* m_other;
    QAction* m_compareAction;
    QAction* m_instancesAction;
    QAction* m_layersAction;
    QToolButton* m_kinds[3]{};  // added, removed, changed
    QLineEdit* m_filter;
    QLabel* m_rootLabel;
    QLabel* m_status;
    QTimer* m_stepTimer;

    // B: one of the three.
    StageRefPtr m_otherStage;
    PXR_NS::UsdStageRefPtr m_otherFile;
    QString m_otherFilePath;
    PXR_NS::SdfLayerRefPtr m_savedLayer;

    PXR_NS::SdfPath m_root;
    bool m_instances = false;
    bool m_layers = false;
    std::unique_ptr<diff::StageDiff> m_diff;
    std::shared_ptr<usdcc::ui::Busy> m_busy;
    bool m_cancelled = false;
    bool m_changedInRun = false;
    QElapsedTimer m_elapsed;
    std::vector<diff::Change> m_changes;
    diff::Summary m_summary;
    bool m_hasResult = false;
    bool m_stale = false;
    QString m_staleWhy;
    QString m_ended;  // why the last comparison ended early
    // The stages the result is of, for the report.
    QString m_resultA;
    QString m_resultB;

    usdcc::core::Signal<const StageChanges&>::Connection m_changedA;
    usdcc::core::Signal<const StageChanges&>::Connection m_changedB;
    usdcc::core::Signal<StageRefPtr>::Connection m_opened;
    usdcc::core::Signal<StageRefPtr>::Connection m_closed;
};

}  // namespace usdcc::usd
