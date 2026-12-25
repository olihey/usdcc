#include "usdcc/usd/package_stage_dialog.h"

#include "usdcc/ui/settings.h"
#include "usdcc/usd/asset_picker.h"

#include <pxr/usd/sdf/layer.h>

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QStorageInfo>
#include <QTimer>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace usdcc::usd {

namespace {

const QString kContainerKey = QStringLiteral("PackageStage/container");
const QString kUsdzSuffix = QStringLiteral(".usdz");
const QString kZipSuffix = QStringLiteral(".zip");
const QString kLayoutKey = QStringLiteral("PackageStage/layout");
const QString kNameItStageKey = QStringLiteral("PackageStage/nameItStage");
const QString kHidePathsKey = QStringLiteral("PackageStage/hideOriginalPaths");

enum Column {
    DestColumn,
    SourceColumn,
    SizeColumn,
    StateColumn,
    ColumnCount
};

QString bytesText(qint64 bytes) { return QLocale().formattedDataSize(bytes, 1, QLocale::DataSizeTraditionalFormat); }

QString stateText(const PackageFile& file) {
    QStringList states;
    if (file.kind == PackageFile::Kind::Missing) states << QObject::tr("missing");
    if (file.remote) states << QObject::tr("on a server");
    if (file.outside) states << QObject::tr("outside the package root");
    if (!file.renamed.isEmpty()) states << QObject::tr("renamed: %1").arg(file.renamed);
    if (file.notForUsdz) states << QObject::tr("not a type for a .usdz");
    if (!file.foundIn.isEmpty()) states << QObject::tr("named by %1").arg(file.foundIn);
    if (file.kind == PackageFile::Kind::Layer) states << QObject::tr("layer");
    return states.isEmpty() ? QStringLiteral("\u2713") : states.join(QStringLiteral(", "));
}

// A URL ("webdav://nas/deliveries/sh010"), not a folder on disk.
bool isServerPath(const QString& path) {
    const qsizetype colon = path.indexOf(QLatin1String("://"));
    return colon >= 2;
}

// The folder that exists at or above `path`, for its free space.
QString existingFolder(QString path) {
    while (!path.isEmpty() && !QFileInfo(path).isDir()) {
        const QString up = QFileInfo(path).path();
        if (up == path) return {};
        path = up;
    }
    return path;
}

}  // namespace

PackageStageDialog::PackageStageDialog(const PXR_NS::UsdStageRefPtr& stage, std::function<void(const QString&)> openStage,
                                       QWidget* parent)
    : QDialog(parent), m_stage(stage), m_openStage(std::move(openStage)) {
    setObjectName(QStringLiteral("packageStageDialog"));
    setWindowTitle(tr("Package Stage"));
    setModal(true);
    resize(900, 600);
    const QSettings settings = usdcc::ui::appSettings();

    auto* layout = new QVBoxLayout(this);
    auto* form = new QFormLayout;
    layout->addLayout(form);

    auto* destinationRow = new QHBoxLayout;
    m_destination = new QLineEdit(this);
    m_destination->setObjectName(QStringLiteral("packageDestination"));
    auto* browse = new QPushButton(tr("Browse..."), this);
    destinationRow->addWidget(m_destination, 1);
    destinationRow->addWidget(browse);
    form->addRow(tr("Package:"), destinationRow);
    connect(browse, &QPushButton::clicked, this, &PackageStageDialog::browseDestination);
    connect(m_destination, &QLineEdit::textEdited, this, [this]() {
        m_destinationEdited = true;
        showPlan();
    });

    m_container = new QComboBox(this);
    m_container->setObjectName(QStringLiteral("packageContainer"));
    m_container->addItem(tr("Folder"), int(PackageOptions::Container::Folder));
    m_container->addItem(tr("USDZ file"), int(PackageOptions::Container::Usdz));
    m_container->addItem(tr("ZIP file"), int(PackageOptions::Container::Zip));
    m_container->setItemData(0, tr("A folder that opens as it is, with a package.json that lists its files"), Qt::ToolTipRole);
    m_container->setItemData(1, tr("One .usdz file, 4 GB at most, for USD layers, png, jpg, exr, avif and audio"), Qt::ToolTipRole);
    m_container->setItemData(2, tr("The folder in one .zip file, for handing over: it is unpacked before it opens"), Qt::ToolTipRole);
    m_container->setCurrentIndex(std::clamp(settings.value(kContainerKey, 0).toInt(), 0, 2));
    form->addRow(tr("Written as:"), m_container);

    m_content = new QComboBox(this);
    m_content->setObjectName(QStringLiteral("packageContent"));
    m_content->addItem(tr("As authored"), int(PackageOptions::Content::AsAuthored));
    m_content->addItem(tr("Flattened"), int(PackageOptions::Content::Flattened));
    m_content->setItemData(0, tr("The layers as they are: every sublayer, reference, payload and variant kept, still editable"),
                           Qt::ToolTipRole);
    m_content->setItemData(1, tr("The stage as it is composed now, in one .usdc: smaller, the variants that aren't "
                                 "chosen and the payloads that aren't loaded gone"),
                           Qt::ToolTipRole);
    form->addRow(tr("Content:"), m_content);

    m_layout = new QComboBox(this);
    m_layout->setObjectName(QStringLiteral("packageLayout"));
    m_layout->addItem(tr("Stage on top"), int(PackageOptions::Layout::StageOnTop));
    m_layout->addItem(tr("Keep project structure"), int(PackageOptions::Layout::KeepProject));
    m_layout->setItemData(0, tr("The stage at the top of the package, everything it uses under resources/"), Qt::ToolTipRole);
    m_layout->setItemData(1, tr("Every file where it is below the package root, for pipelines that find files by "
                                "their place in the project"),
                          Qt::ToolTipRole);
    m_folderLayout = settings.value(kLayoutKey, 0).toInt() == 1 ? 1 : 0;
    m_layout->setCurrentIndex(stageOnTopOnly() ? 0 : m_folderLayout);
    form->addRow(tr("Layout:"), m_layout);
    m_nameItStage = new QCheckBox(tr("Name it stage.usd"), this);
    m_nameItStage->setChecked(settings.value(kNameItStageKey, false).toBool());
    m_nameItStage->setToolTip(tr("For pipelines that look for a fixed name"));
    form->addRow(QString(), m_nameItStage);

    auto* rootRow = new QHBoxLayout;
    m_packageRoot = new QLineEdit(this);
    m_packageRoot->setObjectName(QStringLiteral("packageRoot"));
    m_packageRoot->setToolTip(tr("The folder whose structure the package keeps. Files outside it go into _external/"));
    auto* browseRoot = new QPushButton(tr("Browse..."), this);
    rootRow->addWidget(m_packageRoot, 1);
    rootRow->addWidget(browseRoot);
    form->addRow(tr("Package root:"), rootRow);
    connect(browseRoot, &QPushButton::clicked, this, &PackageStageDialog::browsePackageRoot);
    connect(m_packageRoot, &QLineEdit::editingFinished, this, &PackageStageDialog::scan);

    m_hidePaths = new QCheckBox(tr("Hide original paths"), this);
    m_hidePaths->setChecked(settings.value(kHidePathsKey, false).toBool());
    m_hidePaths->setToolTip(tr(
        "Files from outside the package root go into _external/0/, _external/1/... instead of "
        "folders named after where they were, which may show user and project names"));
    form->addRow(QString(), m_hidePaths);
    m_stopOnMissing = new QCheckBox(tr("Stop if a file is missing"), this);
    m_stopOnMissing->setToolTip(tr("Off: a missing file is listed and left out"));
    form->addRow(QString(), m_stopOnMissing);

    m_files = new QTreeWidget(this);
    m_files->setObjectName(QStringLiteral("packageFiles"));
    m_files->setColumnCount(ColumnCount);
    m_files->setHeaderLabels({tr("In the package"), tr("From"), tr("Size"), tr("State")});
    m_files->setRootIsDecorated(false);
    m_files->setUniformRowHeights(true);
    m_files->header()->setSectionResizeMode(DestColumn, QHeaderView::Interactive);
    m_files->setColumnWidth(DestColumn, 320);
    m_files->setColumnWidth(SourceColumn, 320);
    layout->addWidget(m_files, 1);

    m_summary = new QLabel(this);
    m_summary->setObjectName(QStringLiteral("packageSummary"));
    m_summary->setWordWrap(true);
    layout->addWidget(m_summary);
    m_warnings = new QLabel(this);
    m_warnings->setWordWrap(true);
    m_warnings->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_warnings->hide();
    layout->addWidget(m_warnings);
    m_progressBar = new QProgressBar(this);
    m_progressBar->hide();
    layout->addWidget(m_progressBar);
    m_progressTimer = new QTimer(this);
    m_progressTimer->setInterval(100);
    connect(m_progressTimer, &QTimer::timeout, this, [this]() {
        if (!m_progress) return;
        const qint64 total = std::max<qint64>(m_progress->total.load(), 1);
        m_progressBar->setValue(int(1000 * std::min(m_progress->done.load(), total) / total));
    });

    m_buttons = new QDialogButtonBox(this);
    m_package = m_buttons->addButton(tr("Package"), QDialogButtonBox::AcceptRole);
    m_package->setObjectName(QStringLiteral("packageButton"));
    m_reveal = m_buttons->addButton(tr("Reveal"), QDialogButtonBox::ActionRole);
    m_open = m_buttons->addButton(tr("Open Package"), QDialogButtonBox::ActionRole);
    m_reveal->hide();
    m_open->hide();
    m_buttons->addButton(QDialogButtonBox::Cancel);
    layout->addWidget(m_buttons);
    // Accepted is the Package button, not closing: writing ends the dialog itself.
    connect(m_package, &QPushButton::clicked, this, &PackageStageDialog::startWriting);
    connect(m_buttons, &QDialogButtonBox::rejected, this, [this]() {
        if (m_writing && m_progress) {
            m_progress->cancel = true;
            return;
        }
        reject();
    });
    // A folder is opened; of a .usdz, the folder it is in, since opening the file would show it.
    connect(m_reveal, &QPushButton::clicked, this, [this]() {
        const QFileInfo package(m_result.folder);
        QDesktopServices::openUrl(QUrl::fromLocalFile(package.isDir() ? package.filePath() : package.path()));
    });
    connect(m_open, &QPushButton::clicked, this, [this]() {
        if (m_openStage) m_openStage(m_result.stage);
        accept();
    });

    const auto optionChanged = [this]() {
        QSettings changed = usdcc::ui::appSettings();
        if (!stageOnTopOnly()) m_folderLayout = m_layout->currentIndex();
        changed.setValue(kLayoutKey, m_folderLayout);
        changed.setValue(kNameItStageKey, m_nameItStage->isChecked());
        changed.setValue(kHidePathsKey, m_hidePaths->isChecked());
        scan();
    };
    connect(m_layout, &QComboBox::currentIndexChanged, this, optionChanged);
    connect(m_nameItStage, &QCheckBox::toggled, this, optionChanged);
    connect(m_hidePaths, &QCheckBox::toggled, this, optionChanged);
    connect(m_stopOnMissing, &QCheckBox::toggled, this, &PackageStageDialog::scan);
    connect(m_container, &QComboBox::currentIndexChanged, this, &PackageStageDialog::containerChanged);
    connect(m_content, &QComboBox::currentIndexChanged, this, &PackageStageDialog::containerChanged);
    scan();
}

PackageStageDialog::~PackageStageDialog() {
    // A write still running is told to stop; it cleans up after itself.
    if (m_progress) m_progress->cancel = true;
}

QString PackageStageDialog::destination() const { return m_destination->text().trimmed(); }

void PackageStageDialog::setDestination(const QString& package) {
    m_destination->setText(isServerPath(package) ? package : QDir::toNativeSeparators(package));
    m_destinationEdited = true;
    showPlan();
}

bool PackageStageDialog::isUsdz() const {
    return m_container->currentData().toInt() == int(PackageOptions::Container::Usdz);
}

bool PackageStageDialog::stageOnTopOnly() const {
    return isUsdz() || m_content->currentData().toInt() == int(PackageOptions::Content::Flattened);
}

QString PackageStageDialog::archiveSuffix() const {
    if (isUsdz()) return kUsdzSuffix;
    return m_container->currentData().toInt() == int(PackageOptions::Container::Zip) ? kZipSuffix : QString();
}

QString PackageStageDialog::defaultDestination() const {
    if (m_plan.stage.isEmpty()) return {};
    // Beside the package root, which can't hold the package itself.
    const QString parent = m_plan.packageRoot.isEmpty() ? QDir::homePath() : QFileInfo(m_plan.packageRoot).path();
    const QString name = QFileInfo(QString::fromStdString(m_stage->GetRootLayer()->GetRealPath())).completeBaseName();
    const QString suffix = archiveSuffix();
    return QDir::toNativeSeparators(parent + QLatin1Char('/') + name + (suffix.isEmpty() ? QStringLiteral("_package") : suffix));
}

void PackageStageDialog::containerChanged() {
    QSettings changed = usdcc::ui::appSettings();
    changed.setValue(kContainerKey, m_container->currentIndex());
    {
        // A .usdz and a flattened stage show the layout they have; any other, the one chosen.
        const QSignalBlocker blocker(m_layout);
        m_layout->setCurrentIndex(stageOnTopOnly() ? 0 : m_folderLayout);
    }
    // The destination follows: the default one, or the one typed with its ending changed.
    QString text = destination();
    const QString suffix = archiveSuffix();
    if (!m_destinationEdited) {
        text = defaultDestination();
    } else if (!text.isEmpty() && !text.endsWith(suffix, Qt::CaseInsensitive)) {
        while (text.endsWith(QLatin1Char('/')) || text.endsWith(QLatin1Char('\\'))) text.chop(1);
        for (const QString& other : {kUsdzSuffix, kZipSuffix}) {
            if (text.endsWith(other, Qt::CaseInsensitive)) text.chop(other.size());
        }
        text += suffix;
    } else if (suffix.isEmpty()) {
        for (const QString& other : {kUsdzSuffix, kZipSuffix}) {
            if (text.endsWith(other, Qt::CaseInsensitive)) text.chop(other.size());
        }
    }
    m_destination->setText(text);
    scan();
}

PackageOptions PackageStageDialog::options() const {
    PackageOptions options;
    options.container = PackageOptions::Container(m_container->currentData().toInt());
    options.content = PackageOptions::Content(m_content->currentData().toInt());
    options.layout = PackageOptions::Layout(m_layout->currentData().toInt());
    options.nameItStage = options.layout == PackageOptions::Layout::StageOnTop && m_nameItStage->isChecked();
    options.hideOriginalPaths = m_hidePaths->isChecked();
    options.stopOnMissing = m_stopOnMissing->isChecked();
    options.packageRoot = QDir::fromNativeSeparators(m_packageRoot->text().trimmed());
    if (options.packageRoot == m_plan.packageRoot) options.packageRoot.clear();
    return options;
}

void PackageStageDialog::scan() {
    m_scanning = true;
    m_summary->setText(tr("Finding the files the stage uses..."));
    updateButtons();
    const PackageOptions options = this->options();
    const PXR_NS::UsdStageRefPtr stage = m_stage;
    usdcc::core::runOnWorker(
        this, {.category = "usdcc.package", .what = "Finding the stage's files", .ticket = m_scans.next(), .ownThread = true},
        [stage, options]() { return scanPackage(stage, options); },
        [this](std::optional<PackagePlan> plan) {
            m_scanning = false;
            if (plan) {
                m_plan = std::move(*plan);
            } else {
                m_plan = PackagePlan();
                m_plan.error = tr("Finding the stage's files failed: the Log panel says why");
            }
            showPlan();
        });
}

void PackageStageDialog::showPlan() {
    if (!m_scanning) {
        if (m_packageRoot->text().isEmpty() || !m_packageRoot->isModified()) {
            m_packageRoot->setText(QDir::toNativeSeparators(m_plan.packageRoot));
        }
        if (!m_destinationEdited && m_destination->text().isEmpty()) m_destination->setText(defaultDestination());
        m_files->clear();
        QList<QTreeWidgetItem*> items;
        for (const PackageFile& file : m_plan.files) {
            auto* item = new QTreeWidgetItem;
            item->setText(DestColumn, file.dest);
            item->setText(SourceColumn, file.source);
            item->setToolTip(SourceColumn, file.source);
            item->setText(SizeColumn, file.size >= 0 ? bytesText(file.size) : QString());
            item->setText(StateColumn, stateText(file));
            item->setToolTip(StateColumn, item->text(StateColumn));
            if (file.kind == PackageFile::Kind::Missing) item->setForeground(DestColumn, palette().color(QPalette::PlaceholderText));
            items << item;
        }
        m_files->addTopLevelItems(items);

        QString summary;
        if (!m_plan.ok()) {
            summary = m_plan.error;
        } else {
            summary = tr("%n file(s), %1", nullptr, m_plan.fileCount()).arg(bytesText(m_plan.bytes()));
            if (const qsizetype missing = m_plan.missing().size()) summary += tr("; %n missing, left out", nullptr, int(missing));
            const QString folder =
                isServerPath(destination()) ? QString() : existingFolder(QDir::fromNativeSeparators(destination()));
            if (!folder.isEmpty()) {
                const qint64 free = QStorageInfo(folder).bytesAvailable();
                if (free >= 0) summary += tr("; %1 free there").arg(bytesText(free));
            }
            if (m_stage->GetRootLayer()->IsDirty() || [this]() {
                    for (const auto& [dest, layer] : m_plan.layers) {
                        if (layer && layer->IsDirty()) return true;
                    }
                    return false;
                }()) {
                summary += tr(". Unsaved edits are packaged as they are now.");
            }
        }
        m_summary->setText(summary);
        m_warnings->setText(m_plan.warnings.join(QLatin1Char('\n')));
        m_warnings->setVisible(!m_plan.warnings.isEmpty());
    }
    updateButtons();
}

void PackageStageDialog::updateButtons() {
    const bool done = !m_result.folder.isEmpty();
    m_package->setVisible(!done);
    m_package->setEnabled(!m_scanning && !m_writing && m_plan.ok() && !destination().isEmpty());
    m_reveal->setVisible(done && !isServerPath(m_result.folder));
    // A .zip opens once it is unpacked, which is for whoever gets it.
    m_open->setVisible(done && m_openStage && !m_result.stage.endsWith(kZipSuffix, Qt::CaseInsensitive));
    m_buttons->button(QDialogButtonBox::Cancel)->setText(done ? tr("Close") : tr("Cancel"));
    for (QWidget* option : {static_cast<QWidget*>(m_container), static_cast<QWidget*>(m_content), static_cast<QWidget*>(m_hidePaths),
                            static_cast<QWidget*>(m_stopOnMissing), static_cast<QWidget*>(m_packageRoot),
                            static_cast<QWidget*>(m_destination)}) {
        option->setEnabled(!m_writing && !done);
    }
    m_layout->setEnabled(!m_writing && !done && !stageOnTopOnly());
    m_layout->setToolTip(isUsdz()           ? tr("A .usdz always has the stage on top: it opens as one file, its root layer first")
                         : stageOnTopOnly() ? tr("A flattened stage is one layer, on top of the files it uses")
                                            : QString());
    m_nameItStage->setEnabled(!m_writing && !done && m_layout->currentIndex() == 0);
}

void PackageStageDialog::browseDestination() {
    const QString current = QDir::fromNativeSeparators(destination());
    // The asset picker where a server can be browsed: the name typed is the package's folder.
    if (assetPickerAvailable()) {
        AssetPickerOptions options;
        options.title = tr("Where the Package Goes");
        options.save = true;
        options.start = current;
        options.acceptLabel = tr("Choose");
        const QString suffix = archiveSuffix();
        const QString filter = isUsdz() ? tr("USDZ Files (*.usdz)") : tr("ZIP Files (*.zip)");
        if (!suffix.isEmpty()) options.filters = {filter};
        const QString chosen = pickSaveAsset(this, options);
        if (chosen.isEmpty()) return;
        setDestination(chosen.endsWith(suffix, Qt::CaseInsensitive) ? chosen : chosen + suffix);
        return;
    }
    if (const QString suffix = archiveSuffix(); !suffix.isEmpty()) {
        const QString filter = isUsdz() ? tr("USDZ Files (*.usdz)") : tr("ZIP Files (*.zip)");
        const QString file = QFileDialog::getSaveFileName(this, tr("Where the Package Goes"), current, filter);
        if (!file.isEmpty()) setDestination(file.endsWith(suffix, Qt::CaseInsensitive) ? file : file + suffix);
        return;
    }
    const QString parent = QFileDialog::getExistingDirectory(this, tr("Where the Package Goes"), QFileInfo(current).path());
    if (parent.isEmpty()) return;
    const QString name = current.isEmpty() ? tr("package") : QFileInfo(current).fileName();
    setDestination(parent + QLatin1Char('/') + name);
}

void PackageStageDialog::browsePackageRoot() {
    const QString folder = QFileDialog::getExistingDirectory(this, tr("Package Root"), QDir::fromNativeSeparators(m_packageRoot->text()));
    if (folder.isEmpty()) return;
    m_packageRoot->setText(QDir::toNativeSeparators(folder));
    m_packageRoot->setModified(true);
    scan();
}

void PackageStageDialog::startWriting() {
    if (m_scanning || m_writing || !m_plan.ok()) return;
    const QString folder = isServerPath(destination()) ? destination() : QDir::fromNativeSeparators(destination());
    if (folder.isEmpty()) return;
    bool overwrite = false;
    if (!isServerPath(folder) && QFileInfo::exists(folder)) {
        const auto answer = QMessageBox::question(this, tr("Package Stage"),
                                                  tr("%1 exists. Replace it with the package?").arg(QDir::toNativeSeparators(folder)),
                                                  QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (answer != QMessageBox::Yes) return;
        overwrite = true;
    }
    m_writing = true;
    m_progress = std::make_shared<Progress>();
    m_progress->total = std::max<qint64>(m_plan.bytes(), 1);
    m_progressBar->setRange(0, 1000);
    m_progressBar->setValue(0);
    m_progressBar->show();
    m_progressTimer->start();
    m_summary->setText(tr("Writing the package..."));
    updateButtons();
    const PackagePlan plan = m_plan;
    const std::shared_ptr<Progress> progress = m_progress;
    usdcc::core::runOnWorker(
        this, {.category = "usdcc.package", .what = "Writing the package", .ownThread = true},
        [plan, folder, overwrite, progress]() {
            return writePackage(plan, folder, overwrite, [progress](qint64 done, qint64 total, const QString&) {
                progress->done = done;
                progress->total = std::max<qint64>(total, 1);
                return !progress->cancel.load();
            });
        },
        [this](std::optional<PackageResult> result) {
            PackageResult written;
            if (result) {
                written = std::move(*result);
            } else {
                written.error = tr("Writing the package failed: the Log panel says why");
            }
            finishWriting(written);
        });
}

void PackageStageDialog::finishWriting(const PackageResult& result) {
    m_writing = false;
    m_progressTimer->stop();
    m_progressBar->hide();
    if (!result.ok) {
        m_summary->setText(result.cancelled ? tr("Cancelled: nothing was written.") : result.error);
        updateButtons();
        return;
    }
    m_result = result;
    QString summary = tr("Packaged %n file(s), %1, into %2.", nullptr, result.files)
                          .arg(bytesText(result.bytes), QDir::toNativeSeparators(result.folder));
    if (const qsizetype missing = m_plan.missing().size()) summary += tr(" %n missing.", nullptr, int(missing));
    const QStringList problems = checkPackage(result.folder, m_plan.missingDests());
    summary += problems.isEmpty() ? tr(" Everything resolves inside it.")
                                  : tr(" Opened from inside itself, %n thing(s) don't resolve:", nullptr, int(problems.size()));
    m_summary->setText(summary);
    QStringList notes = problems;
    notes << result.warnings;
    m_warnings->setText(notes.join(QLatin1Char('\n')));
    m_warnings->setVisible(!notes.isEmpty());
    updateButtons();
}

void packageStageInteractively(const PXR_NS::UsdStageRefPtr& stage, std::function<void(const QString&)> openStage,
                               QWidget* parent) {
    if (!stage) return;
    if (stage->GetRootLayer()->IsAnonymous()) {
        QMessageBox::information(parent, QObject::tr("Package Stage"),
                                 QObject::tr("Save the stage first: a stage in memory has no files to package."));
        return;
    }
    auto* dialog = new PackageStageDialog(stage, std::move(openStage), parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open();
}

}  // namespace usdcc::usd
