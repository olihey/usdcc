#pragma once

#include "usdcc/core/export.h"
#include "usdcc/usd/asset_picker.h"
#include "usdcc/usd/stage_opener.h"

#include <QString>
#include <QStringList>

class QCheckBox;
class QComboBox;

namespace usdcc::ui {
class WorkspaceLibrary;
}

namespace usdcc::usd {

// File > Open Stage's options (docs/done/WORKSPACES.md §8.2), in the asset picker's Options
// section (docs/in-progress/ASSET_PICKER.md §3.3): Make current (on), In every panel (off), a
// workspace to switch to ("Use existing", the default, keeps the layout), Load payloads (on) and
// the asset environment. Left as they are, the stage opens as Open Stage always did. The
// defaults are the same each time.
class USDCC_USD_UI_API OpenStageOptionsPanel : public AssetPickerOptionsPanel {
    Q_OBJECT

public:
    // `workspaces` may be null: only "Use existing" is offered.
    explicit OpenStageOptionsPanel(const usdcc::ui::WorkspaceLibrary* workspaces, QWidget* parent = nullptr);

    StageOpener::Options options() const;

    QString key() const override { return QStringLiteral("openStage"); }
    // The asset environment follows the file: the one remembered for its folder, else the
    // default, until the user picks one.
    void setFiles(const QStringList& files) override;
    QString summary() const override;

    QCheckBox* makeCurrentBox() const { return m_makeCurrent; }
    QCheckBox* everyPanelBox() const { return m_everyPanel; }
    QComboBox* workspaceBox() const { return m_workspace; }
    QCheckBox* loadPayloadsBox() const { return m_loadPayloads; }
    // The asset environment (docs/in-progress/REMOTE_ASSETS.md §4): only there when the asset
    // configuration has more than one. Null otherwise.
    QComboBox* assetEnvironmentBox() const { return m_assetEnvironment; }

private:
    // The environment the file chosen opens in when none is picked.
    QString environmentOfFile() const;

    QCheckBox* m_makeCurrent = nullptr;
    QCheckBox* m_everyPanel = nullptr;
    QComboBox* m_workspace = nullptr;
    QCheckBox* m_loadPayloads = nullptr;
    QComboBox* m_assetEnvironment = nullptr;
    QString m_file;
    bool m_environmentPicked = false;
};

}  // namespace usdcc::usd
