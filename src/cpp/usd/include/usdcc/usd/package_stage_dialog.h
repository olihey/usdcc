#pragma once

// File > Package Stage... (docs/in-progress/STAGE_PACKAGE.md §6): the scan, shown before anything
// is written; the options, each of which scans again; then the writing, with progress and
// Cancel; and at the end what was written, with Reveal and Open Package. The package is a
// folder or a .usdz, which has the stage on top whatever the layout chosen for folders.
//
// The dialog is modal: the scan and the writing read the stage's layers on a worker, and
// nothing in the app edits them meanwhile.

#include "usdcc/core/export.h"
#include "usdcc/core/worker.h"
#include "usdcc/usd/stage_package.h"

#include <QDialog>

#include <atomic>
#include <functional>
#include <memory>

class QCheckBox;
class QComboBox;
class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QTimer;
class QTreeWidget;

namespace usdcc::usd {

class USDCC_USD_UI_API PackageStageDialog : public QDialog {
    Q_OBJECT

public:
    // `openStage` opens a package's stage in the app, for Open Package.
    PackageStageDialog(const PXR_NS::UsdStageRefPtr& stage, std::function<void(const QString&)> openStage,
                       QWidget* parent = nullptr);
    ~PackageStageDialog() override;

    // For tests: the last scan's plan, and whether a scan or the writing is running.
    const PackagePlan& plan() const { return m_plan; }
    bool isWorking() const { return m_scanning || m_writing; }
    QString destination() const;
    // A folder, or a file for a .usdz: its name isn't changed to fit the container.
    void setDestination(const QString& package);
    PackageOptions options() const;
    // The result once written; its `folder` is empty before.
    const PackageResult& result() const { return m_result; }

    // Starts writing the package, as the Package button does.
    void startWriting();

private:
    void scan();
    void showPlan();
    void finishWriting(const PackageResult& result);
    void updateButtons();
    void browseDestination();
    void browsePackageRoot();
    void containerChanged();
    bool isUsdz() const;
    // A .usdz, and a flattened stage: the layout isn't a choice (docs/in-progress/STAGE_PACKAGE.md
    // §4).
    bool stageOnTopOnly() const;
    // What the package's name ends in when it is one file; empty for a folder.
    QString archiveSuffix() const;
    // Where the package goes when nothing was typed: beside the package root.
    QString defaultDestination() const;

    PXR_NS::UsdStageRefPtr m_stage;
    std::function<void(const QString&)> m_openStage;
    PackagePlan m_plan;
    PackageResult m_result;
    bool m_scanning = false;
    bool m_writing = false;
    bool m_destinationEdited = false;
    usdcc::core::Latest m_scans;
    // Shared with the worker that writes: progress it reports, and a cancel it reads.
    struct Progress {
        std::atomic<qint64> done{0};
        std::atomic<qint64> total{0};
        std::atomic<bool> cancel{false};
    };
    std::shared_ptr<Progress> m_progress;

    QLineEdit* m_destination = nullptr;
    QComboBox* m_container = nullptr;
    QComboBox* m_content = nullptr;
    QComboBox* m_layout = nullptr;
    int m_folderLayout = 0;  // the layout chosen for a folder, shown again when a .usdz isn't
    QCheckBox* m_nameItStage = nullptr;
    QCheckBox* m_hidePaths = nullptr;
    QCheckBox* m_stopOnMissing = nullptr;
    QLineEdit* m_packageRoot = nullptr;
    QTreeWidget* m_files = nullptr;
    QLabel* m_summary = nullptr;
    QLabel* m_warnings = nullptr;
    QProgressBar* m_progressBar = nullptr;
    QTimer* m_progressTimer = nullptr;
    QDialogButtonBox* m_buttons = nullptr;
    QPushButton* m_package = nullptr;
    QPushButton* m_reveal = nullptr;
    QPushButton* m_open = nullptr;
};

// Opens the dialog for `stage`, or says why it can't be packaged (one in memory).
USDCC_USD_UI_API void packageStageInteractively(const PXR_NS::UsdStageRefPtr& stage,
                                                std::function<void(const QString&)> openStage, QWidget* parent);

}  // namespace usdcc::usd
