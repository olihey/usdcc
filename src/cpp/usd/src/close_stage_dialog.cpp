#include "usdcc/usd/close_stage_dialog.h"
#include "usdcc/usd/asset_settings.h"

#include "usdcc/ui/scaled_metrics.h"
#include "usdcc/ui/view_panel.h"
#include "usdcc/usd/layer_actions.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/stage_names.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>
#include <vector>

namespace usdcc::usd {

namespace {
// The stage's short name among all open stages (see shortStageNames()).
QString displayName(StageManager* stageManager, const StageRefPtr& stage) {
    const auto& stages = stageManager->stages();
    const std::vector<std::string> names = shortStageNames(stages);
    for (std::size_t i = 0; i < stages.size(); ++i) {
        if (stages[i] == stage) return QString::fromStdString(names[i]);
    }
    return QString::fromStdString(stage->usdStage()->GetRootLayer()->GetDisplayName());
}

// The switch list's first entry; the stages follow a separator.
constexpr int kFollowIndex = 0;

// Every panel set to `stage`, including ones closed (hidden) in the dock
// manager: they still hold the stage. Not one that follows the current stage: it
// switches by itself once `stage` is closed.
std::vector<usdcc::ui::ViewPanel*> panelsSetTo(const StageRefPtr& stage) {
    std::vector<usdcc::ui::ViewPanel*> panels;
    for (QWidget* widget : QApplication::allWidgets()) {
        auto* panel = qobject_cast<usdcc::ui::ViewPanel*>(widget);
        if (panel && panel->currentStage() == stage && !panel->followsCurrentStage()) {
            panels.push_back(panel);
        }
    }
    return panels;
}
}  // namespace

bool closeStageInteractively(StageManager* stageManager, const StageRefPtr& stage, QWidget* dialogParent) {
    if (!stage) {
        return false;
    }
    return closeStagesInteractively(stageManager, {stage}, dialogParent);
}

bool closeStagesInteractively(StageManager* stageManager, const std::vector<StageRefPtr>& stages, QWidget* dialogParent) {
    std::vector<StageRefPtr> closing;
    for (const StageRefPtr& stage : stages) {
        if (stage && std::find(closing.begin(), closing.end(), stage) == closing.end()) closing.push_back(stage);
    }
    if (closing.empty()) {
        return false;
    }
    if (!confirmUnsavedLayers(stageManager, closing, dialogParent)) {
        return false;
    }
    std::vector<usdcc::ui::ViewPanel*> panels;
    for (const StageRefPtr& stage : closing) {
        for (usdcc::ui::ViewPanel* panel : panelsSetTo(stage)) panels.push_back(panel);
    }
    // Only panels the user can see are worth asking about; hidden ones just
    // follow the answer (or, with no question asked, are left empty).
    QStringList visibleTitles;
    for (usdcc::ui::ViewPanel* panel : panels) {
        if (!panel->isClosed()) {
            visibleTitles << panel->windowTitle();
        }
    }

    if (!visibleTitles.isEmpty()) {
        CloseStageDialog dialog(stageManager, closing, visibleTitles, dialogParent);
        if (dialog.exec() != QDialog::Accepted) {
            return false;
        }
        const StageRefPtr replacement = dialog.replacement();
        for (usdcc::ui::ViewPanel* panel : panels) {
            if (dialog.closePanels()) {
                panel->deleteDockWidget();  // removes it from the dock manager, then deleteLater()
                continue;
            }
            // A viewport's settings go with its stage, also when it is given another: as for one
            // that follows the current stage.
            if (qobject_cast<ViewportViewPanel*>(panel)) panel->setStage(nullptr);
            if (dialog.followCurrentStage()) {
                panel->setFollowsCurrentStage(true);
            } else {
                panel->setStage(replacement);
            }
        }
    }

    // Panels not handled above (hidden ones, when nothing was asked) are left
    // with no stage by ViewPanel's own stageClosed handler.
    for (const StageRefPtr& stage : closing) stageManager->closeStage(stage);
    return true;
}

bool confirmUnsavedLayers(StageManager* stageManager, const std::vector<StageRefPtr>& closing, QWidget* dialogParent,
                          const PXR_NS::UsdStageRefPtr& replacement) {
    // Which unsaved layers would be lost, and through which closing stage to save each.
    const auto lost = [&]() {
        std::vector<std::pair<StageRefPtr, PXR_NS::SdfLayerHandle>> layers;
        for (const StageRefPtr& stage : closing) {
            for (const PXR_NS::SdfLayerHandle& layer : layer_actions::unsavedLayers(stage)) {
                const bool listed = std::any_of(layers.begin(), layers.end(), [&](const auto& u) { return u.second == layer; });
                bool kept = false;  // another stage staying open still has it
                for (const StageRefPtr& other : stageManager->stages()) {
                    if (std::find(closing.begin(), closing.end(), other) != closing.end()) continue;
                    const PXR_NS::SdfLayerHandleVector used = other->usdStage()->GetUsedLayers();
                    if (std::find(used.begin(), used.end(), layer) != used.end()) kept = true;
                }
                if (replacement) {
                    const PXR_NS::SdfLayerHandleVector used = replacement->GetUsedLayers();
                    if (std::find(used.begin(), used.end(), layer) != used.end()) kept = true;
                }
                if (!listed && !kept) layers.emplace_back(stage, layer);
            }
        }
        return layers;
    };
    std::vector<std::pair<StageRefPtr, PXR_NS::SdfLayerHandle>> unsaved = lost();
    if (unsaved.empty()) return true;

    QStringList names;
    for (const auto& [stage, layer] : unsaved) names << QStringLiteral("    ") + QString::fromStdString(layer->GetDisplayName());
    QMessageBox box(QMessageBox::Warning, QObject::tr("Unsaved Layers"),
                    unsaved.size() == 1 ? QObject::tr("This layer has unsaved changes:")
                                        : QObject::tr("These layers have unsaved changes:"),
                    QMessageBox::Cancel, dialogParent);
    box.setInformativeText(names.join(QLatin1Char('\n')));
    QStringList paths;
    for (const auto& [stage, layer] : unsaved) {
        paths << usdcc::usd::displayPath(QString::fromStdString(layer->GetRealPath()));
    }
    box.setDetailedText(paths.join(QLatin1Char('\n')));
    QPushButton* save = box.addButton(QObject::tr("Save All"), QMessageBox::AcceptRole);
    QPushButton* discard = box.addButton(QObject::tr("Discard"), QMessageBox::DestructiveRole);
    box.setDefaultButton(save);
    box.exec();
    if (box.clickedButton() == discard) return true;
    if (box.clickedButton() != save) return false;
    // Saved with the stage, a viewport's setup can change a layer that had nothing to save.
    std::vector<StageRefPtr> stages;
    for (const auto& [stage, layer] : unsaved) {
        if (std::find(stages.begin(), stages.end(), stage) == stages.end()) stages.push_back(stage);
    }
    for (const StageRefPtr& stage : stages) {
        if (!ViewportViewPanel::saveSetupsWithStage(stage, dialogParent)) return false;
    }
    unsaved = lost();
    for (const auto& [stage, layer] : unsaved) {
        QString error;
        if (!layer_actions::saveLayer(stage, layer, &error)) {
            QMessageBox::warning(dialogParent, QObject::tr("Unsaved Layers"), error);
            return false;
        }
    }
    return true;
}

CloseStageDialog::CloseStageDialog(StageManager* stageManager, const StageRefPtr& stage,
                                   const QStringList& panelTitles, QWidget* parent)
    : CloseStageDialog(stageManager, std::vector<StageRefPtr>{stage}, panelTitles, parent) {}

CloseStageDialog::CloseStageDialog(StageManager* stageManager, const std::vector<StageRefPtr>& closing,
                                   const QStringList& panelTitles, QWidget* parent)
    : QDialog(parent), m_stageManager(stageManager) {
    const bool several = closing.size() > 1;
    setWindowTitle(several ? tr("Close Stages") : tr("Close Stage"));
    usdcc::ui::scaled::minimumWidth(this, 420);  // room for the panel list before it wraps

    auto* layout = new QVBoxLayout(this);
    QStringList names;
    for (const StageRefPtr& stage : closing) {
        names << QStringLiteral("<b>%1</b>").arg(displayName(stageManager, stage).toHtmlEscaped());
    }
    const QString shown = panelTitles.join(QStringLiteral(", ")).toHtmlEscaped();
    auto* message = new QLabel(
        (several ? tr("%1 are still shown in: %2.<br>What should happen to these panels?")
                 : tr("%1 is still shown in: %2.<br>What should happen to these panels?"))
            .arg(names.join(QStringLiteral(", ")), shown),
        this);
    message->setWordWrap(true);
    layout->addWidget(message);

    auto* choices = new QGridLayout;
    m_closeButton = new QRadioButton(tr("&Close the panels"), this);
    m_switchButton = new QRadioButton(tr("&Switch them to:"), this);
    m_replacementCombo = new QComboBox(this);
    m_replacementCombo->setObjectName(QStringLiteral("closeStageReplacement"));
    m_replacementCombo->addItem(tr("Follow Current Stage"));
    m_replacementCombo->setItemData(kFollowIndex, tr("Show whichever stage is current, and switch with it"), Qt::ToolTipRole);
    m_replacementCombo->insertSeparator(m_replacementCombo->count());
    const int first = m_replacementCombo->count();
    // Only stages staying open: with every stage closing, just "No stage".
    for (const StageRefPtr& other : stageManager->stages()) {
        if (std::find(closing.begin(), closing.end(), other) == closing.end()) {
            m_replacementCombo->addItem(displayName(stageManager, other), static_cast<qlonglong>(other->cacheId()));
            m_replacementCombo->setItemData(m_replacementCombo->count() - 1,
                                            QString::fromStdString(other->usdStage()->GetRootLayer()->GetIdentifier()),
                                            Qt::ToolTipRole);
        }
    }
    m_replacementCombo->addItem(tr("No stage"));  // no data: leaves the panels empty
    m_replacementCombo->setCurrentIndex(first);
    choices->addWidget(m_closeButton, 0, 0, 1, 2);
    choices->addWidget(m_switchButton, 1, 0);
    choices->addWidget(m_replacementCombo, 1, 1);
    choices->setColumnStretch(1, 1);
    layout->addLayout(choices);

    // Switching keeps the layout, so it is the default.
    m_switchButton->setChecked(true);
    connect(m_switchButton, &QRadioButton::toggled, m_replacementCombo, &QWidget::setEnabled);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    buttons->addButton(several ? tr("Close Stages") : tr("Close Stage"), QDialogButtonBox::AcceptRole)->setDefault(true);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

bool CloseStageDialog::closePanels() const { return m_closeButton->isChecked(); }

bool CloseStageDialog::followCurrentStage() const {
    return !closePanels() && m_replacementCombo->currentIndex() == kFollowIndex;
}

StageRefPtr CloseStageDialog::replacement() const {
    const QVariant cacheId = m_replacementCombo->currentData();
    return cacheId.isValid() ? m_stageManager->findByCacheId(static_cast<long>(cacheId.toLongLong())) : StageRefPtr();
}

}  // namespace usdcc::usd
