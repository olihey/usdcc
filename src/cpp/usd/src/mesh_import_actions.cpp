#include "usdcc/usd/mesh_import_actions.h"

#include "usdcc/core/log.h"
#include "usdcc/core/worker.h"
#include "usdcc/usd/asset_picker.h"
#include "usdcc/usd/asset_servers.h"
#include "usdcc/usd/prim_actions.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/metrics.h>

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPointer>
#include <QProgressDialog>
#include <QPushButton>
#include <QRadioButton>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <filesystem>
#include <memory>

namespace usdcc::usd::mesh_import {

namespace {
QString tr(const char* text) { return QCoreApplication::translate("usdcc::usd::mesh_import", text); }
QString qs(const std::string& text) { return QString::fromStdString(text); }

constexpr const char* kCategory = "Import";
constexpr const char* kModeKey = "Import/mode";
constexpr const char* kMaterialsKey = "Import/materials";
constexpr const char* kFixUnitsKey = "Import/fixUnits";
constexpr const char* kEmissionKey = "Import/emission";
constexpr const char* kFolderNameKey = "Import/folderName";

// The settings' choices, as the dialog shows them.
constexpr const char* kModeConvert = "Import (convert)";
constexpr const char* kModeReference = "Reference the file";
constexpr const char* kMaterialsBoth = "Both";
constexpr const char* kMaterialsPreview = "Preview surface";
constexpr const char* kMaterialsMaterialX = "MaterialX";
constexpr const char* kEmissionFile = "As the file shows it";
constexpr const char* kEmissionPhysical = "Physical (1000 nits)";

std::string fileName(const std::string& path) { return std::filesystem::path(path).filename().string(); }

// One import at a time, as Open Stage does.
bool s_busy = false;

// A conversion on a worker thread, where an exception ends the app: one a file-format plugin
// or a converter throws fails the import instead.
template <typename Convert>
Conversion caught(Convert&& run) {
    try {
        return run();
    } catch (const std::exception& error) {
        Conversion failed;
        failed.error = tr("The conversion failed: %1").arg(QString::fromUtf8(error.what()));
        return failed;
    } catch (...) {
        Conversion failed;
        failed.error = tr("The conversion failed");
        return failed;
    }
}
}  // namespace

void defineImportSettings(core::Settings& settings) {
    using core::SettingType;
    settings.define({.key = kModeKey,
                     .category = kCategory,
                     .group = "Files",
                     .label = "Mode",
                     .description = "Import (convert) writes the file as .usdc beside the stage, with its textures as "
                                    "files, and references that: every reader can open it. Reference the file "
                                    "references the source itself, which needs its plugin wherever the stage is "
                                    "opened. A USD file is always just referenced.",
                     .type = SettingType::Choice,
                     .defaultValue = std::string(kModeConvert),
                     .choices = {kModeConvert, kModeReference}});
    settings.define({.key = kFolderNameKey,
                     .category = kCategory,
                     .group = "Files",
                     .label = "Folder",
                     .description = "Where a conversion goes, beside the layer being edited: <folder>/<file's name>/.",
                     .type = SettingType::String,
                     .defaultValue = std::string("imported"),
                     .refuses = [](const core::SettingValue& value) -> std::string {
                         const std::string* text = std::get_if<std::string>(&value);
                         if (!text || text->empty()) return "A folder name is needed";
                         if (text->find_first_of("/\\:") != std::string::npos) return "Just a name, without / or \\";
                         return {};
                     }});
    settings.define({.key = kMaterialsKey,
                     .category = kCategory,
                     .group = "Materials",
                     .label = "Keep",
                     .description = "The plugins write each material twice: as a UsdPreviewSurface, which Storm, usdz "
                                    "and most applications read, and as OpenPBR MaterialX, for renderers with "
                                    "MaterialX. A conversion can keep one of them.",
                     .type = SettingType::Choice,
                     .defaultValue = std::string(kMaterialsBoth),
                     .choices = {kMaterialsBoth, kMaterialsPreview, kMaterialsMaterialX}});
    settings.define({.key = kEmissionKey,
                     .category = kCategory,
                     .group = "Materials",
                     .label = "Emission",
                     .description = "glTF and OBJ have no physical unit for emission, and their readers write "
                                    "OpenPBR's emission_luminance as 1000 nits, for a physical camera: Storm and "
                                    "renderers without exposure show an emissive texture white. As the file shows it "
                                    "divides that by 1000, as glTF viewers and the preview surface show it. Physical "
                                    "keeps 1000, for physically lit scenes.",
                     .type = SettingType::Choice,
                     .defaultValue = std::string(kEmissionFile),
                     .choices = {kEmissionFile, kEmissionPhysical}});
    settings.define({.key = kFixUnitsKey,
                     .category = kCategory,
                     .group = "Placing",
                     .label = "Fix units and axis",
                     .description = "When a file's up axis or units differ from the stage's (glTF is Y-up, in metres), "
                                    "the new prim gets xformOp:transform:importCorrection, so it stands up and is "
                                    "the right size.",
                     .type = SettingType::Bool,
                     .defaultValue = true});
}

Options optionsFromSettings() {
    const core::Settings& settings = core::Settings::instance();
    Options options;
    options.mode = settings.get<std::string>(kModeKey, kModeConvert) == kModeReference ? Mode::Reference : Mode::Convert;
    const std::string materials = settings.get<std::string>(kMaterialsKey, kMaterialsBoth);
    options.materials = materials == kMaterialsPreview     ? Materials::PreviewSurface
                        : materials == kMaterialsMaterialX ? Materials::MaterialX
                                                           : Materials::Both;
    options.fixUnits = settings.get<bool>(kFixUnitsKey, true);
    options.emission =
        settings.get<std::string>(kEmissionKey, kEmissionFile) == kEmissionPhysical ? Emission::Physical : Emission::AsFile;
    return options;
}

Target importTarget(const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& selection) {
    if (!stage) return {{}, tr("There's no stage to import into")};
    const PXR_NS::UsdStageRefPtr& usdStage = stage->usdStage();
    if (selection.size() != 1 && !stage->variantEdit()) {
        const PXR_NS::UsdPrim defaultPrim = usdStage->GetDefaultPrim();
        if (defaultPrim && prim_actions::whyNotCreateUnder(defaultPrim).isEmpty()) return {defaultPrim.GetPath(), {}};
    }
    const prim_actions::CreateTarget target = prim_actions::createTarget(stage, selection);
    return {target.parent, target.problem};
}

Imported place(UndoManager& undo, const StageRefPtr& stage, const std::string& source, const PXR_NS::SdfPath& parent,
               const Options& options, const Conversion* conversion) {
    Imported result;
    const PXR_NS::UsdStageRefPtr& usdStage = stage->usdStage();
    if (const QString why = prim_actions::whyNotCreateUnder(usdStage->GetPrimAtPath(parent)); !why.isEmpty()) {
        result.error = why;
        return result;
    }
    const PXR_NS::SdfLayerHandle editLayer = usdStage->GetEditTarget().GetLayer();

    PXR_NS::TfToken upAxis;
    double metersPerUnit = 1.0;
    if (conversion) {
        result.conversion = *conversion;
        upAxis = conversion->upAxis;
        metersPerUnit = conversion->metersPerUnit;
        result.assetPath = assetPathFor(editLayer, conversion->layerPath);
    } else {
        // Referenced as it is: its units are what its plugin reads, which the stage reads too.
        const PXR_NS::SdfLayerRefPtr layer = PXR_NS::SdfLayer::FindOrOpen(source);
        if (!layer) {
            result.error = tr("Couldn't read %1: see the log").arg(qs(source));
            return result;
        }
        sourceUnits(layer, source, &upAxis, &metersPerUnit);
        result.assetPath = assetPathFor(editLayer, source);
    }
    const PXR_NS::TfToken stageUp = PXR_NS::UsdGeomGetStageUpAxis(usdStage);
    const double stageUnits = PXR_NS::UsdGeomGetStageMetersPerUnit(usdStage);
    PXR_NS::GfMatrix4d matrix(1.0);
    if (options.fixUnits) {
        matrix = correction(upAxis, metersPerUnit, stageUp, stageUnits);
        result.correction = correctionText(upAxis, metersPerUnit, stageUp, stageUnits);
    }

    const PXR_NS::TfToken name = primName(usdStage, parent, source);
    PXR_NS::SdfPath made;
    if (!undo.apply(stage, tr("Import %1").arg(qs(name.GetString())), [&]() {
            made = author(usdStage, parent, name, result.assetPath, options.payload, matrix);
            return !made.IsEmpty();
        })) {
        result.error = tr("Couldn't make %1 under %2").arg(qs(name.GetString()), qs(parent.GetString()));
        return result;
    }
    result.prim = made;
    stage->primCreated(made);
    return result;
}

Imported importAsset(UndoManager& undo, const StageRefPtr& stage, const std::string& source,
                     const PXR_NS::SdfPath& parent, const Options& options) {
    Imported result;
    if (!stage) {
        result.error = tr("There's no stage to import into");
        return result;
    }
    if (options.mode == Mode::Reference || isUsdFile(source)) return place(undo, stage, source, parent, options, nullptr);
    if (!canImport(source)) {
        result.error = tr("No plugin reads %1").arg(qs(fileName(source)));
        return result;
    }
    const std::string folder =
        options.folder.empty() ? defaultFolder(stage->usdStage()->GetEditTarget().GetLayer(), source) : options.folder;
    const Conversion conversion = convert(source, folder, options);
    if (!conversion.ok()) {
        result.error = conversion.error;
        result.conversion = conversion;
        return result;
    }
    return place(undo, stage, source, parent, options, &conversion);
}

QString summary(const std::string& source, const Imported& imported) {
    QStringList parts;
    const size_t textures = imported.conversion.textures.size();
    if (!imported.conversion.layerPath.empty()) {
        parts << (textures == 1 ? tr("1 texture") : tr("%1 textures").arg(textures));
    } else {
        parts << tr("referenced as it is");
    }
    if (!imported.correction.isEmpty()) parts << imported.correction;
    if (const int scaled = imported.conversion.emissionScaled; scaled > 0) {
        parts << (scaled == 1 ? tr("1 emission shown as in the file") : tr("%1 emissions shown as in the file").arg(scaled));
    }
    QString text = tr("%1 → %2: %3").arg(qs(fileName(source)), qs(imported.prim.GetString()), parts.join(QStringLiteral(", ")));
    for (const QString& warning : imported.conversion.warnings) text += QLatin1Char('\n') + warning;
    return text;
}

// ---- File > Import... -------------------------------------------------------------------------

namespace {

// The options dialog (§9), for one file or several.
class ImportDialog : public QDialog {
public:
    ImportDialog(const std::vector<std::string>& sources, const PXR_NS::SdfPath& parent, const StageRefPtr& stage,
                 const Options& options, QWidget* owner)
        : QDialog(owner), m_sources(sources) {
        setWindowTitle(tr("Import"));
        auto* layout = new QVBoxLayout(this);
        const bool one = sources.size() == 1;
        auto* title = new QLabel(
            tr("Import <b>%1</b> into %2")
                .arg((one ? qs(fileName(sources.front())) : tr("%1 files").arg(sources.size())).toHtmlEscaped(),
                     qs(parent.GetString()).toHtmlEscaped()),
            this);
        if (!one) {
            QStringList names;
            for (const std::string& source : sources) names << qs(fileName(source));
            title->setToolTip(names.join(QLatin1Char('\n')));
        }
        layout->addWidget(title);

        auto* form = new QFormLayout();
        layout->addLayout(form);
        const bool allUsd = std::all_of(sources.begin(), sources.end(), [](const std::string& s) { return isUsdFile(s); });
        const bool anyEmission =
            std::any_of(sources.begin(), sources.end(), [](const std::string& s) { return hasAdobeEmission(s); });
        const bool referenced = std::all_of(sources.begin(), sources.end(), [&](const std::string& s) {
            return isUsdFile(s) || suggestedMode(s, options.mode) == Mode::Reference;
        });

        auto* modes = new QWidget(this);
        auto* modeRow = new QHBoxLayout(modes);
        modeRow->setContentsMargins(0, 0, 0, 0);
        m_convert = new QRadioButton(tr("Import (convert)"), modes);
        m_reference = new QRadioButton(tr("Reference the file"), modes);
        m_convert->setToolTip(tr("Writes .usdc and its textures beside the stage, and references that. USD files are "
                                 "referenced either way"));
        m_reference->setToolTip(tr("References the file itself, through its plugin"));
        auto* group = new QButtonGroup(modes);
        group->addButton(m_convert);
        group->addButton(m_reference);
        modeRow->addWidget(m_convert);
        modeRow->addWidget(m_reference);
        modeRow->addStretch();
        (referenced ? m_reference : m_convert)->setChecked(true);
        m_convert->setEnabled(!allUsd);
        form->addRow(tr("Mode"), modes);

        // One file: the folder it goes to. Several: the folder each gets a folder of its own in.
        auto* folderRow = new QWidget(this);
        auto* folderLayout = new QHBoxLayout(folderRow);
        folderLayout->setContentsMargins(0, 0, 0, 0);
        std::string folder = options.folder;
        if (folder.empty()) {
            folder = defaultFolder(stage->usdStage()->GetEditTarget().GetLayer(), sources.front());
            if (!one && !folder.empty()) folder = std::filesystem::path(folder).parent_path().generic_string();
        }
        m_folder = new QLineEdit(QDir::toNativeSeparators(qs(folder)), folderRow);
        m_folder->setPlaceholderText(tr("Save the stage first, or choose a folder"));
        m_folder->setMinimumWidth(380);
        auto* browse = new QToolButton(folderRow);
        browse->setText(QStringLiteral("…"));
        browse->setToolTip(tr("Choose the folder"));
        folderLayout->addWidget(m_folder, 1);
        folderLayout->addWidget(browse);
        form->addRow(one ? tr("Save to") : tr("Save each in"), folderRow);
        connect(browse, &QToolButton::clicked, this, [this, one]() {
            const QString start = QFileInfo(m_folder->text()).absolutePath();
            const QString chosen = QFileDialog::getExistingDirectory(this, tr("Save the Import To"), start);
            if (chosen.isEmpty()) return;
            // One file: a folder of its own inside the one chosen, as the default is.
            m_folder->setText(QDir::toNativeSeparators(
                one ? QDir(chosen).filePath(qs(folderNameFor(m_sources.front()))) : chosen));
        });

        m_materials = new QComboBox(this);
        m_materials->addItem(tr("Both"), int(Materials::Both));
        m_materials->addItem(tr("Preview surface"), int(Materials::PreviewSurface));
        m_materials->addItem(tr("MaterialX"), int(Materials::MaterialX));
        m_materials->setCurrentIndex(m_materials->findData(int(options.materials)));
        m_materials->setToolTip(tr("Which of the plugin's two material networks to keep"));
        form->addRow(tr("Materials"), m_materials);

        // Only where the reader writes Adobe's fixed 1000 nits (§6); a file of another format
        // keeps its own values.
        if (anyEmission) {
            auto* emissions = new QWidget(this);
            auto* emissionRow = new QHBoxLayout(emissions);
            emissionRow->setContentsMargins(0, 0, 0, 0);
            m_emissionFile = new QRadioButton(tr("As the file shows it"), emissions);
            m_emissionPhysical = new QRadioButton(tr("Physical (1000 nits)"), emissions);
            m_emissionFile->setToolTip(tr("As glTF viewers and the preview surface show it: right in Storm and "
                                          "renderers without exposure"));
            m_emissionPhysical->setToolTip(tr("The reader's 1000 nits, for physically lit scenes with a camera exposure"));
            auto* emissionGroup = new QButtonGroup(emissions);
            emissionGroup->addButton(m_emissionFile);
            emissionGroup->addButton(m_emissionPhysical);
            emissionRow->addWidget(m_emissionFile);
            emissionRow->addWidget(m_emissionPhysical);
            emissionRow->addStretch();
            (options.emission == Emission::Physical ? m_emissionPhysical : m_emissionFile)->setChecked(true);
            form->addRow(tr("Emission"), emissions);
            m_emissionRow = emissions;
        }

        const PXR_NS::UsdStageRefPtr& usdStage = stage->usdStage();
        const QString stageUnits =
            unitsText(PXR_NS::UsdGeomGetStageUpAxis(usdStage), PXR_NS::UsdGeomGetStageMetersPerUnit(usdStage));
        m_fixUnits = new QCheckBox(tr("Fix units and axis, to the stage's %1").arg(stageUnits), this);
        m_fixUnits->setChecked(options.fixUnits);
        form->addRow(QString(), m_fixUnits);
        m_payload = new QCheckBox(tr("As a payload, which can be unloaded"), this);
        m_payload->setChecked(options.payload);
        form->addRow(QString(), m_payload);

        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
        QPushButton* ok = buttons->addButton(tr("Import"), QDialogButtonBox::AcceptRole);
        ok->setDefault(true);
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

        const auto update = [this, ok]() {
            const bool converting = m_convert->isChecked();
            m_folder->setEnabled(converting);
            m_materials->setEnabled(converting);
            if (m_emissionRow) m_emissionRow->setEnabled(converting);
            ok->setEnabled(!converting || !m_folder->text().trimmed().isEmpty());
        };
        connect(m_convert, &QRadioButton::toggled, this, update);
        connect(m_folder, &QLineEdit::textChanged, this, update);
        update();
    }

    Options options() const {
        Options options;
        options.mode = m_convert->isChecked() ? Mode::Convert : Mode::Reference;
        options.folder = QDir::fromNativeSeparators(m_folder->text().trimmed()).toStdString();
        options.materials = Materials(m_materials->currentData().toInt());
        options.emission = m_emissionPhysical && m_emissionPhysical->isChecked() ? Emission::Physical : Emission::AsFile;
        options.fixUnits = m_fixUnits->isChecked();
        options.payload = m_payload->isChecked();
        return options;
    }

private:
    std::vector<std::string> m_sources;
    QRadioButton* m_convert = nullptr;
    QRadioButton* m_reference = nullptr;
    QLineEdit* m_folder = nullptr;
    QComboBox* m_materials = nullptr;
    QWidget* m_emissionRow = nullptr;
    QRadioButton* m_emissionFile = nullptr;
    QRadioButton* m_emissionPhysical = nullptr;
    QCheckBox* m_fixUnits = nullptr;
    QCheckBox* m_payload = nullptr;
};

// One notification for the whole import, and the new prims selected.
void report(StageManager& stageManager, const StageRefPtr& stage, const std::vector<std::string>& sources,
            const std::vector<Imported>& results) {
    std::vector<PXR_NS::SdfPath> made;
    QStringList lines;
    QStringList failures;
    bool warned = false;
    for (size_t i = 0; i < results.size(); ++i) {
        if (results[i].ok()) {
            made.push_back(results[i].prim);
            lines << summary(sources[i], results[i]);
            warned |= !results[i].conversion.warnings.empty();
        } else {
            failures << tr("%1: %2").arg(qs(fileName(sources[i])), results[i].error);
        }
    }
    if (!made.empty()) stageManager.setSelectedPaths(stage, made);
    if (!failures.isEmpty()) {
        core::ToastRequest failed = core::ToastRequest::sticky();
        failed.kind = core::ToastKind::Error;
        failed.title = made.empty() ? "Import failed" : "Some files weren't imported";
        USDCC_LOG_TOAST_AS(core::LogLevel::Error, "usdcc.import", failed, "{}",
                           (failures + lines).join(QLatin1Char('\n')).toStdString());
        return;
    }
    core::ToastRequest done{.kind = warned ? core::ToastKind::Warning : core::ToastKind::Success, .title = "Imported"};
    USDCC_LOG_TOAST_AS(warned ? core::LogLevel::Warning : core::LogLevel::Info, "usdcc.import", done, "{}",
                       lines.join(QLatin1Char('\n')).toStdString());
}

bool stillOpen(const StageManager& stageManager, const StageRefPtr& stage) {
    const std::vector<StageRefPtr>& stages = stageManager.stages();
    return std::find(stages.begin(), stages.end(), stage) != stages.end();
}

// What each file is converted to, or null to reference it as it is.
struct Planned {
    std::string source;
    std::string folder;  // empty: referenced
};

}  // namespace

std::vector<Imported> placeAll(UndoManager& undo, const StageRefPtr& stage, const std::vector<std::string>& sources,
                               const PXR_NS::SdfPath& parent, const Options& options,
                               const std::vector<const Conversion*>& conversions) {
    std::vector<Imported> results;
    // One undo step for all of them: sessions nest, and place()'s apply() joins this one.
    const QString name = sources.size() == 1 ? tr("Import %1").arg(qs(folderNameFor(sources.front())))
                                             : tr("Import %1 Files").arg(sources.size());
    undo.beginEdit(stage, name);
    for (size_t i = 0; i < sources.size(); ++i) {
        const Conversion* conversion = i < conversions.size() ? conversions[i] : nullptr;
        if (conversion && !conversion->ok()) {
            Imported failed;
            failed.error = conversion->error;
            failed.conversion = *conversion;
            results.push_back(failed);
            continue;
        }
        results.push_back(place(undo, stage, sources[i], parent, options, conversion));
    }
    undo.endEdit(stage);
    return results;
}

void importInteractively(StageManager& stageManager, UndoManager& undo, QWidget* parent) {
    if (s_busy) return;
    const StageRefPtr stage = stageManager.currentStage();
    if (!stage) {
        QMessageBox::information(parent, tr("Import"), tr("Open or create a stage to import into first."));
        return;
    }
    const Target target = importTarget(stage, stageManager.selectedPaths(stage));
    if (!target.problem.isEmpty()) {
        QMessageBox::warning(parent, tr("Import"), target.problem);
        return;
    }

    AssetPickerOptions pick;
    pick.title = tr("Import");
    pick.filters = fileFilters();
    pick.context = stage->usdStage()->GetPathResolverContext();
    std::vector<std::string> sources;
    QStringList unreadable;
    for (const QString& picked : pickAssets(parent, pick)) {
        const std::string source = picked.toStdString();
        if (isUsdFile(source) || canImport(source)) sources.push_back(source);
        else unreadable << QFileInfo(picked).fileName();
    }
    if (!unreadable.isEmpty()) {
        QMessageBox::warning(parent, tr("Import"), tr("No plugin reads %1.").arg(unreadable.join(QStringLiteral(", "))));
    }
    if (sources.empty()) return;

    ImportDialog dialog(sources, target.parent, stage, optionsFromSettings(), parent);
    if (dialog.exec() != QDialog::Accepted) return;
    Options options = dialog.options();

    // Which are converted, and where to.
    std::vector<Planned> plan;
    bool existing = false;
    std::error_code error;
    for (const std::string& source : sources) {
        Planned planned{source, {}};
        if (options.mode == Mode::Convert && !isUsdFile(source)) {
            planned.folder = sources.size() == 1
                                 ? options.folder
                                 : (std::filesystem::path(options.folder) / folderNameFor(source)).generic_string();
            existing |= std::filesystem::exists(planned.folder, error) && !std::filesystem::is_empty(planned.folder, error);
        }
        plan.push_back(planned);
    }
    if (existing) {
        QMessageBox ask(QMessageBox::Question, tr("Import"),
                        sources.size() == 1 ? tr("%1 is there already.").arg(QDir::toNativeSeparators(qs(plan.front().folder)))
                                            : tr("Some of the folders are there already."),
                        QMessageBox::NoButton, parent);
        QPushButton* keep = ask.addButton(tr("Keep Both"), QMessageBox::AcceptRole);
        QPushButton* replace = ask.addButton(tr("Replace"), QMessageBox::DestructiveRole);
        ask.addButton(QMessageBox::Cancel);
        ask.setDefaultButton(keep);
        ask.exec();
        if (ask.clickedButton() == keep) options.existing = Existing::KeepBoth;
        else if (ask.clickedButton() == replace) options.existing = Existing::Replace;
        else return;
    }

    // Off the UI thread: reading a big file takes a while. The dialog shows only if it does.
    s_busy = true;
    auto* progress = new QProgressDialog(
        sources.size() == 1 ? tr("Importing %1...").arg(qs(fileName(sources.front())))
                            : tr("Importing %1 files...").arg(sources.size()),
        QString(), 0, 0, parent);
    progress->setWindowTitle(tr("Import"));
    progress->setWindowModality(Qt::WindowModal);
    progress->setMinimumDuration(400);
    progress->setAttribute(Qt::WA_DeleteOnClose);
    QPointer<QProgressDialog> shown(progress);
    const PXR_NS::SdfPath into = target.parent;
    using Conversions = std::vector<std::shared_ptr<Conversion>>;
    core::runOnWorker(
        QCoreApplication::instance(), {.category = "usdcc.import", .what = "Importing", .ownThread = true},
        [plan, options]() {
            Conversions conversions;
            for (const Planned& planned : plan) {
                conversions.push_back(planned.folder.empty()
                                          ? nullptr
                                          : std::make_shared<Conversion>(caught([&] {
                                                return convert(planned.source, planned.folder, options);
                                            })));
            }
            return conversions;
        },
        [&stageManager, &undo, stage, sources, into, options, shown](const std::optional<Conversions>& conversions) {
            s_busy = false;
            if (shown) shown->close();
            if (!conversions || !stillOpen(stageManager, stage)) {
                std::vector<Imported> failed(sources.size());
                for (Imported& each : failed) {
                    each.error = conversions ? tr("The stage was closed while it converted") : tr("The import failed (the log says why)");
                }
                report(stageManager, stage, sources, failed);
                return;
            }
            std::vector<const Conversion*> raw;
            for (const auto& conversion : *conversions) raw.push_back(conversion.get());
            report(stageManager, stage, sources, placeAll(undo, stage, sources, into, options, raw));
        });
}

QString reimportTip(const Provenance& provenance) {
    if (!provenance.imported) return {};
    switch (sourceState(provenance)) {
        case SourceState::Missing: return tr("The source isn't there any more: %1").arg(qs(provenance.source));
        case SourceState::Changed: return tr("%1 has changed since it was imported").arg(qs(fileName(provenance.source)));
        case SourceState::Unchanged: break;
    }
    return tr("Convert %1 again, over the files it was imported to").arg(qs(fileName(provenance.source)));
}

void reimportInteractively(const std::string& layerPath, QWidget* parent) {
    if (s_busy) return;
    s_busy = true;
    auto* progress = new QProgressDialog(tr("Importing %1 again...").arg(qs(fileName(layerPath))), QString(), 0, 0, parent);
    progress->setWindowTitle(tr("Re-import"));
    progress->setWindowModality(Qt::WindowModal);
    progress->setMinimumDuration(400);
    progress->setAttribute(Qt::WA_DeleteOnClose);
    QPointer<QProgressDialog> shown(progress);
    core::runOnWorker(
        QCoreApplication::instance(), {.category = "usdcc.import", .what = "Importing again", .ownThread = true},
        [layerPath]() { return std::make_shared<Conversion>(caught([&] { return reimport(layerPath); })); },
        [layerPath, shown](const std::optional<std::shared_ptr<Conversion>>& result) {
            s_busy = false;
            std::shared_ptr<Conversion> conversion = result ? *result : nullptr;
            if (!conversion) {
                conversion = std::make_shared<Conversion>();
                conversion->error = tr("the import failed (the log says why)");
            }
            if (shown) shown->close();
            if (!conversion->ok()) {
                core::ToastRequest failed = core::ToastRequest::sticky();
                failed.kind = core::ToastKind::Error;
                failed.title = "Re-import failed";
                USDCC_LOG_TOAST_AS(core::LogLevel::Error, "usdcc.import", failed, "Couldn't import {} again: {}",
                                   fileName(layerPath), conversion->error.toStdString());
                return;
            }
            reloadConverted(layerPath);
            QString text = tr("%1: %2").arg(qs(fileName(layerPath)),
                                            conversion->textures.size() == 1
                                                ? tr("1 texture")
                                                : tr("%1 textures").arg(conversion->textures.size()));
            for (const QString& warning : conversion->warnings) text += QLatin1Char('\n') + warning;
            const bool warned = !conversion->warnings.empty();
            core::ToastRequest done{.kind = warned ? core::ToastKind::Warning : core::ToastKind::Success,
                                    .title = "Imported again"};
            USDCC_LOG_TOAST_AS(warned ? core::LogLevel::Warning : core::LogLevel::Info, "usdcc.import", done, "{}",
                               text.toStdString());
        });
}

}  // namespace usdcc::usd::mesh_import
