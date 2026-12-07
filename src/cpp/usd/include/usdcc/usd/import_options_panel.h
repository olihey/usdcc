#pragma once

#include "usdcc/core/export.h"
#include "usdcc/usd/asset_picker.h"
#include "usdcc/usd/mesh_import.h"
#include "usdcc/usd/stage.h"

#include <pxr/usd/sdf/layer.h>

#include <QString>
#include <QStringList>

#include <string>
#include <vector>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QRadioButton;

namespace usdcc::usd::mesh_import {

// File > Import's options (docs/MESH_IMPORT.md §9), in the asset picker's Options section
// (docs/ASSET_PICKER.md §3.3). They follow the files chosen: Emission shows for glTF, GLB and
// OBJ, a USD file has only Reference, an Alembic file starts on it, and Save to names the
// folder the file chosen is converted into.
class USDCC_USD_UI_API ImportOptionsPanel : public AssetPickerOptionsPanel {
    Q_OBJECT

public:
    // `stage` is the one imported into: Save to is beside the layer it edits, and Fix units
    // names its axis and units. `defaults` are Settings > Import's.
    ImportOptionsPanel(const StageRefPtr& stage, const Options& defaults, QWidget* parent = nullptr);

    // For the files last given to setFiles().
    Options options() const;

    QString key() const override { return QStringLiteral("import"); }
    // Open: where an import is saved to is worth seeing before it's written.
    bool openAtFirst() const override { return true; }
    void setFiles(const QStringList& files) override;
    QString summary() const override;
    // A conversion with nowhere to go: the stage was never saved, and no folder is chosen.
    QString problem() const override;

    // For tests.
    QRadioButton* convertButton() const { return m_convert; }
    QRadioButton* referenceButton() const { return m_reference; }
    QLineEdit* folderEdit() const { return m_folder; }
    QLabel* folderLabel() const { return m_folderLabel; }
    QComboBox* materialsBox() const { return m_materials; }
    QRadioButton* emissionPhysicalButton() const { return m_emissionPhysical; }
    bool emissionShown() const { return m_emissionShown; }
    QCheckBox* fixUnitsBox() const { return m_fixUnits; }
    QCheckBox* payloadBox() const { return m_payload; }
    // The folder the … button chose: each import gets a folder of its own in it.
    void setBaseFolder(const QString& folder);

private:
    bool converting() const;
    // The folder for the files chosen, when the user hasn't typed one for them.
    QString folderForFiles() const;
    void update();

    PXR_NS::SdfLayerHandle m_layer;
    Options m_defaults;
    std::vector<std::string> m_files;
    QString m_folderKey;   // which files the folder shown is for: a file's folder name, "*" for several
    bool m_folderShown = false;
    QString m_baseFolder;  // chosen with …; empty for the one beside the stage
    bool m_modePicked = false;
    Mode m_wanted = Mode::Convert;
    bool m_emissionShown = true;

    QFormLayout* m_form = nullptr;
    QRadioButton* m_convert = nullptr;
    QRadioButton* m_reference = nullptr;
    QWidget* m_folderRow = nullptr;
    QLabel* m_folderLabel = nullptr;
    QLineEdit* m_folder = nullptr;
    QComboBox* m_materials = nullptr;
    QWidget* m_emissionRow = nullptr;
    QRadioButton* m_emissionFile = nullptr;
    QRadioButton* m_emissionPhysical = nullptr;
    QCheckBox* m_fixUnits = nullptr;
    QCheckBox* m_payload = nullptr;
};

}  // namespace usdcc::usd::mesh_import
