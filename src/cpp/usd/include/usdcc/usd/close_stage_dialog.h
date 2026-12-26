#pragma once

#include "usdcc/core/export.h"

#include "usdcc/usd/stage.h"

#include <QDialog>
#include <QStringList>

#include <vector>

class QComboBox;
class QRadioButton;
class QWidget;

namespace usdcc::usd {

class StageManager;

// File > Close Stage: closes `stage`. If panels are still showing it, first
// asks whether to close those panels or switch them all to another open stage
// (or to none, or to following the current stage). Panels that follow the current
// stage aren't asked about: they stay, and go on to the stage that's current next.
// Returns false if the user cancelled, true once the stage is closed.
// It asks about unsaved layers first (confirmUnsavedLayers()).
bool closeStageInteractively(StageManager* stageManager, const StageRefPtr& stage, QWidget* dialogParent);

// The same for several stages at once, File > Close Stage > Close All with
// every open stage: one question about unsaved layers, then one about the
// panels still showing any of them, whose switch list holds only the stages
// staying open (none when all close). False if the user cancelled.
bool closeStagesInteractively(StageManager* stageManager, const std::vector<StageRefPtr>& stages, QWidget* dialogParent);

// Before `closing` stages close (docs/done/LAYER_EDITOR.md §5): if they use file
// layers with unsaved changes that no other open stage of `stageManager`
// still uses, lists them and asks Save All, Discard or Cancel. True to go
// on closing (nothing unsaved, everything saved, or Discard); false for
// Cancel, or when a save failed (which it says).
// `replacement` is a stage about to be opened in their place: its layers stay too.
bool confirmUnsavedLayers(StageManager* stageManager, const std::vector<StageRefPtr>& closing, QWidget* dialogParent,
                          const PXR_NS::UsdStageRefPtr& replacement = {});

// The question closeStageInteractively() asks: "Close these panels" or
// "Switch them to: [stage]". The switch list holds Follow Current Stage, as the
// panels' own Stage dropdowns do, every open stage that isn't closing, then
// "No stage", which leaves the panels empty.
class USDCC_USD_UI_API CloseStageDialog : public QDialog {
    Q_OBJECT

public:
    CloseStageDialog(StageManager* stageManager, const StageRefPtr& stage, const QStringList& panelTitles,
                     QWidget* parent = nullptr);
    // For several stages closing together (Close All).
    CloseStageDialog(StageManager* stageManager, const std::vector<StageRefPtr>& closing, const QStringList& panelTitles,
                     QWidget* parent = nullptr);

    bool closePanels() const;
    // Whether the panels are to follow the current stage from then on.
    bool followCurrentStage() const;
    // The stage to switch the panels to; null for "No stage" and Follow Current Stage.
    StageRefPtr replacement() const;

private:
    StageManager* m_stageManager;
    QRadioButton* m_closeButton;
    QRadioButton* m_switchButton;
    QComboBox* m_replacementCombo;
};

}  // namespace usdcc::usd
