#include "usdcc/usd/import_options_panel.h"

#include "usdcc/core/log.h"
#include "usdcc/core/qt_text.h"

#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/metrics.h>

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QRadioButton>
#include <QToolButton>

#include <algorithm>
#include <exception>
#include <filesystem>

namespace usdcc::usd::mesh_import {

using usdcc::core::qs;

ImportOptionsPanel::ImportOptionsPanel(const StageRefPtr& stage, const Options& defaults, QWidget* parent)
    : AssetPickerOptionsPanel(parent), m_defaults(defaults), m_wanted(defaults.mode) {
    setObjectName(QStringLiteral("importOptions"));
    const PXR_NS::UsdStageRefPtr usdStage = stage ? stage->usdStage() : PXR_NS::UsdStageRefPtr();
    if (usdStage) m_layer = usdStage->GetEditTarget().GetLayer();

    m_form = new QFormLayout(this);
    m_form->setContentsMargins(0, 0, 0, 0);

    auto* modes = new QWidget(this);
    auto* modeRow = new QHBoxLayout(modes);
    modeRow->setContentsMargins(0, 0, 0, 0);
    m_convert = new QRadioButton(tr("Import (convert)"), modes);
    m_convert->setObjectName(QStringLiteral("importConvert"));
    m_reference = new QRadioButton(tr("Reference the file"), modes);
    m_reference->setObjectName(QStringLiteral("importReference"));
    m_convert->setToolTip(tr(
        "Writes .usdc and its textures beside the stage, and references that. USD files are "
        "referenced either way"));
    m_reference->setToolTip(tr("References the file itself, through its plugin"));
    m_copy = new QRadioButton(tr("Copy into the stage"), modes);
    m_copy->setObjectName(QStringLiteral("importCopy"));
    m_copy->setToolTip(tr(
        "Builds its meshes and materials in the layer being edited, with no .usdc: only its "
        "textures are written, to the folder below. It can't be imported again"));
    auto* group = new QButtonGroup(modes);
    group->addButton(m_convert);
    group->addButton(m_reference);
    group->addButton(m_copy);
    modeRow->addWidget(m_convert);
    modeRow->addWidget(m_reference);
    modeRow->addWidget(m_copy);
    modeRow->addStretch();
    buttonFor(defaults.mode)->setChecked(true);
    m_form->addRow(tr("Mode"), modes);

    // One file: the folder it goes to. Several: the folder each gets a folder of its own in.
    m_folderRow = new QWidget(this);
    auto* folderLayout = new QHBoxLayout(m_folderRow);
    folderLayout->setContentsMargins(0, 0, 0, 0);
    m_folder = new QLineEdit(m_folderRow);
    m_folder->setObjectName(QStringLiteral("importFolder"));
    m_folder->setPlaceholderText(tr("Save the stage first, or choose a folder"));
    auto* browse = new QToolButton(m_folderRow);
    browse->setText(QStringLiteral("…"));
    browse->setToolTip(tr("Choose the folder: each import gets a folder of its own in it"));
    folderLayout->addWidget(m_folder, 1);
    folderLayout->addWidget(browse);
    m_folderLabel = new QLabel(tr("Save in"), this);
    m_form->addRow(m_folderLabel, m_folderRow);
    connect(browse, &QToolButton::clicked, this, [this]() {
        const QString shown = QDir::fromNativeSeparators(m_folder->text().trimmed());
        const QString start = shown.isEmpty() ? QString() : m_files.size() == 1 ? QFileInfo(shown).absolutePath()
                                                                                : shown;
        const QString chosen = QFileDialog::getExistingDirectory(this, tr("Save the Import To"), start);
        if (!chosen.isEmpty()) setBaseFolder(chosen);
    });

    m_materials = new QComboBox(this);
    m_materials->setObjectName(QStringLiteral("importMaterials"));
    m_materials->addItem(tr("Both"), int(Materials::Both));
    m_materials->addItem(tr("Preview surface"), int(Materials::PreviewSurface));
    m_materials->addItem(tr("MaterialX"), int(Materials::MaterialX));
    m_materials->setCurrentIndex(m_materials->findData(int(defaults.materials)));
    m_materials->setToolTip(tr("Which of the plugin's two material networks to keep"));
    // As wide as its choices, not as the picker.
    auto* materialsRow = new QWidget(this);
    auto* materialsLayout = new QHBoxLayout(materialsRow);
    materialsLayout->setContentsMargins(0, 0, 0, 0);
    materialsLayout->addWidget(m_materials);
    materialsLayout->addStretch();
    m_form->addRow(tr("Materials"), materialsRow);

    // Only where the reader writes Adobe's fixed 1000 nits (§6); a file of another format
    // keeps its own values.
    m_emissionRow = new QWidget(this);
    auto* emissionRow = new QHBoxLayout(m_emissionRow);
    emissionRow->setContentsMargins(0, 0, 0, 0);
    m_emissionFile = new QRadioButton(tr("As the file shows it"), m_emissionRow);
    m_emissionPhysical = new QRadioButton(tr("Physical (1000 nits)"), m_emissionRow);
    m_emissionPhysical->setObjectName(QStringLiteral("importEmissionPhysical"));
    m_emissionFile->setToolTip(tr(
        "As glTF viewers and the preview surface show it: right in Storm and renderers "
        "without exposure"));
    m_emissionPhysical->setToolTip(tr("The reader's 1000 nits, for physically lit scenes with a camera exposure"));
    auto* emissionGroup = new QButtonGroup(m_emissionRow);
    emissionGroup->addButton(m_emissionFile);
    emissionGroup->addButton(m_emissionPhysical);
    emissionRow->addWidget(m_emissionFile);
    emissionRow->addWidget(m_emissionPhysical);
    emissionRow->addStretch();
    (defaults.emission == Emission::Physical ? m_emissionPhysical : m_emissionFile)->setChecked(true);
    m_form->addRow(tr("Emission"), m_emissionRow);

    const QString stageUnits =
        usdStage ? unitsText(PXR_NS::UsdGeomGetStageUpAxis(usdStage), PXR_NS::UsdGeomGetStageMetersPerUnit(usdStage))
                 : QString();
    m_fixUnits = new QCheckBox(tr("Fix units and axis, to the stage's %1").arg(stageUnits), this);
    m_fixUnits->setObjectName(QStringLiteral("importFixUnits"));
    m_fixUnits->setChecked(defaults.fixUnits);
    m_form->addRow(QString(), m_fixUnits);
    m_payload = new QCheckBox(tr("As a payload, which can be unloaded"), this);
    m_payload->setObjectName(QStringLiteral("importPayload"));
    m_payload->setChecked(defaults.payload);
    m_form->addRow(QString(), m_payload);

    // clicked: by the user, rather than by setFiles() following the files.
    const auto picked = [this]() {
        m_modePicked = true;
        m_wanted = checkedMode();
        update();
    };
    connect(m_convert, &QRadioButton::clicked, this, picked);
    connect(m_reference, &QRadioButton::clicked, this, picked);
    connect(m_copy, &QRadioButton::clicked, this, picked);
    connect(m_folder, &QLineEdit::textChanged, this, &ImportOptionsPanel::changed);
    connect(m_materials, &QComboBox::currentIndexChanged, this, &ImportOptionsPanel::changed);
    connect(m_emissionPhysical, &QRadioButton::toggled, this, &ImportOptionsPanel::changed);
    connect(m_fixUnits, &QCheckBox::toggled, this, &ImportOptionsPanel::changed);
    connect(m_payload, &QCheckBox::toggled, this, &ImportOptionsPanel::changed);

    setFiles({});
}

Mode ImportOptionsPanel::checkedMode() const {
    return m_reference->isChecked() ? Mode::Reference : m_copy->isChecked() ? Mode::Copy
                                                                            : Mode::Convert;
}

QRadioButton* ImportOptionsPanel::buttonFor(Mode mode) const {
    return mode == Mode::Reference ? m_reference : mode == Mode::Copy ? m_copy
                                                                      : m_convert;
}

bool ImportOptionsPanel::converting() const {
    // With no file yet, as the mode says.
    return !m_reference->isChecked() &&
           (m_files.empty() ||
            !std::all_of(m_files.begin(), m_files.end(), [](const std::string& file) { return isUsdFile(file); }));
}

QString ImportOptionsPanel::folderForFiles() const {
    const bool one = m_files.size() == 1;
    if (!m_baseFolder.isEmpty()) {
        return one ? QDir(m_baseFolder).filePath(qs(folderNameFor(m_files.front()))) : m_baseFolder;
    }
    // Beside the layer edited: <its folder>/imported/<name>, or for none or several the folder above that.
    std::string folder = defaultFolder(m_layer, one ? m_files.front() : std::string("file.glb"));
    if (!one && !folder.empty()) folder = std::filesystem::path(folder).parent_path().generic_string();
    return qs(folder);
}

void ImportOptionsPanel::setBaseFolder(const QString& folder) {
    m_baseFolder = QDir::cleanPath(folder);
    m_folder->setText(QDir::toNativeSeparators(folderForFiles()));
}

void ImportOptionsPanel::setFiles(const QStringList& files) {
    m_files.clear();
    for (const QString& file : files) m_files.push_back(file.toStdString());

    // The folder follows the files, so one typed for a file doesn't take another's import;
    // the same files again (told once more as they're taken) keep what was typed.
    const QString key = m_files.empty() ? QString() : m_files.size() == 1 ? qs(folderNameFor(m_files.front()))
                                                                          : QStringLiteral("*");
    if (!m_folderShown || key != m_folderKey) {
        m_folderShown = true;
        m_folderKey = key;
        m_folder->setText(QDir::toNativeSeparators(folderForFiles()));
    }
    m_folderLabel->setText(m_files.empty() ? tr("Save in") : m_files.size() == 1 ? tr("Save to")
                                                                                 : tr("Save each in"));

    // The mode: the user's once picked; else Reference where every file starts on it (Alembic).
    const bool allUsd = !m_files.empty() &&
                        std::all_of(m_files.begin(), m_files.end(), [](const std::string& file) { return isUsdFile(file); });
    const bool referenced = !m_files.empty() && std::all_of(m_files.begin(), m_files.end(), [this](const std::string& file) {
        return isUsdFile(file) || suggestedMode(file, m_defaults.mode) == Mode::Reference;
    });
    const Mode mode = allUsd ? Mode::Reference : m_modePicked ? m_wanted
                                             : referenced     ? Mode::Reference
                                                              : m_defaults.mode;
    m_convert->setEnabled(!allUsd);
    m_copy->setEnabled(!allUsd);
    buttonFor(mode)->setChecked(true);

    m_emissionShown = m_files.empty() ||
                      std::any_of(m_files.begin(), m_files.end(), [](const std::string& file) { return hasAdobeEmission(file); });
    m_form->setRowVisible(m_emissionRow, m_emissionShown);
    update();
}

void ImportOptionsPanel::update() {
    // What only a conversion or a copy uses, and what only an arc has.
    const bool convert = converting();
    m_folderRow->setEnabled(convert);
    m_materials->setEnabled(convert);
    m_emissionRow->setEnabled(convert);
    m_payload->setEnabled(!m_copy->isChecked());
    Q_EMIT changed();
}

bool ImportOptionsPanel::hasTextures(const std::string& file) const {
    if (const auto known = m_hasTextures.find(file); known != m_hasTextures.end()) return known->second;
    // The file is read to find out, here on the UI thread: the picker is waiting for the answer.
    QGuiApplication::setOverrideCursor(Qt::WaitCursor);
    bool has = false;
    try {
        has = hasTexturesToWrite(file);
    } catch (const std::exception& error) {
        // A file its plugin can't read: no textures to ask about, and the conversion says why.
        USDCC_LOG_WARNING("usdcc.import", "Couldn't read {} to see whether it has textures: {}", file, error.what());
    } catch (...) {
        USDCC_LOG_WARNING("usdcc.import", "Couldn't read {} to see whether it has textures", file);
    }
    QGuiApplication::restoreOverrideCursor();
    m_hasTextures[file] = has;
    return has;
}

QString ImportOptionsPanel::problem() const {
    if (m_copy->isChecked() && converting() && m_folder->text().trimmed().isEmpty()) {
        // A copy needs a folder only for the textures, if the files have any: read them to see.
        for (const std::string& file : m_files) {
            if (!isUsdFile(file)) hasTextures(file);
        }
    }
    return blocker();
}

QString ImportOptionsPanel::blocker() const {
    if (!converting() || m_files.empty() || !m_folder->text().trimmed().isEmpty()) return {};
    if (m_convert->isChecked()) {
        return tr("The stage isn't saved yet, so there's no folder beside it: choose one under Options, or reference the file");
    }
    QStringList textured;
    for (const std::string& file : m_files) {
        const auto known = m_hasTextures.find(file);
        if (known != m_hasTextures.end() && known->second) textured << QFileInfo(qs(file)).fileName();
    }
    if (textured.isEmpty()) return {};
    return tr("The stage isn't saved yet, so there's no folder for the textures of %1: choose one under Options")
        .arg(textured.join(QStringLiteral(", ")));
}

QString ImportOptionsPanel::summary() const {
    QStringList parts;
    const bool copy = m_copy->isChecked();
    if (converting()) {
        if (copy) parts << tr("copied into the stage");
        // Where it goes, from the stage's folder when it's inside it ("imported/Helmet").
        const QString folder = QDir::fromNativeSeparators(m_folder->text().trimmed());
        if (!folder.isEmpty()) {
            const QString beside = m_layer && !m_layer->IsAnonymous() ? QFileInfo(qs(m_layer->GetRealPath())).absolutePath() : QString();
            const QString relative = beside.isEmpty() ? QString() : QDir(beside).relativeFilePath(folder);
            parts << (copy ? tr("textures saved to %1") : tr("saved to %1"))
                         .arg(relative.isEmpty() || relative.startsWith(QStringLiteral("..")) ? QDir::toNativeSeparators(folder)
                                                                                              : relative);
        }
        if (m_materials->currentData().toInt() != int(Materials::Both)) parts << m_materials->currentText();
        if (m_emissionShown && m_emissionPhysical->isChecked()) parts << tr("physical emission");
    } else {
        parts << tr("referenced as it is");
    }
    if (!m_fixUnits->isChecked()) parts << tr("units and axis as they are");
    if (m_payload->isChecked() && m_payload->isEnabled()) parts << tr("as a payload");
    return parts.join(QStringLiteral(", "));
}

Options ImportOptionsPanel::options() const {
    Options options;
    options.mode = checkedMode();
    options.folder = QDir::fromNativeSeparators(m_folder->text().trimmed()).toStdString();
    options.materials = Materials(m_materials->currentData().toInt());
    options.emission = m_emissionShown && m_emissionPhysical->isChecked() ? Emission::Physical : Emission::AsFile;
    options.fixUnits = m_fixUnits->isChecked();
    options.payload = m_payload->isChecked() && m_payload->isEnabled();
    return options;
}

}  // namespace usdcc::usd::mesh_import
