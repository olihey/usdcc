#include "usdcc/usd/open_stage_options_panel.h"

#include "usdcc/usd/asset_servers.h"

#include "usdcc/ui/workspace_library.h"

#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QLabel>
#include <QStandardItemModel>

#include <algorithm>

namespace usdcc::usd {

OpenStageOptionsPanel::OpenStageOptionsPanel(const usdcc::ui::WorkspaceLibrary* workspaces, QWidget* parent)
    : AssetPickerOptionsPanel(parent) {
    setObjectName(QStringLiteral("openStageOptions"));
    // Two columns of options, so the section stays low under the picker's list: what each
    // does is in its tooltip.
    auto* grid = new QGridLayout(this);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setColumnStretch(4, 1);

    m_makeCurrent = new QCheckBox(tr("Make current"), this);
    m_makeCurrent->setObjectName(QStringLiteral("makeCurrent"));
    m_makeCurrent->setChecked(true);
    m_makeCurrent->setToolTip(tr("Its viewport comes to the front and it becomes the current stage. Off: it opens in a "
                                 "viewport behind the others, and the current stage stays."));
    grid->addWidget(m_makeCurrent, 0, 0, 1, 2);

    m_everyPanel = new QCheckBox(tr("In every panel"), this);
    m_everyPanel->setObjectName(QStringLiteral("everyPanel"));
    m_everyPanel->setToolTip(tr("Every panel on screen shows it, those showing another stage too, as Stages > Make "
                                "Current does."));
    grid->addWidget(m_everyPanel, 0, 2, 1, 2);

    m_loadPayloads = new QCheckBox(tr("Load payloads"), this);
    m_loadPayloads->setObjectName(QStringLiteral("loadPayloads"));
    m_loadPayloads->setChecked(true);
    m_loadPayloads->setToolTip(tr("Off: payloads stay unloaded, which opens a heavy stage quickly. Load them later from "
                                  "the Outliner (Load Payload)."));
    grid->addWidget(m_loadPayloads, 1, 0, 1, 2);

    m_workspace = new QComboBox(this);
    m_workspace->setObjectName(QStringLiteral("workspace"));
    m_workspace->setToolTip(tr("A workspace to switch to once it's open. Use existing keeps the layout; the stage gets a "
                               "viewport beside the others."));
    m_workspace->addItem(tr("Use existing"));
    if (workspaces) {
        auto* model = qobject_cast<QStandardItemModel*>(m_workspace->model());
        const auto groups = workspaces->groups();
        const bool headings = groups.size() > 1 || (groups.size() == 1 && !groups.front().name.isEmpty());
        for (const usdcc::ui::WorkspaceLibrary::Group& group : groups) {
            if (headings) {
                m_workspace->insertSeparator(m_workspace->count());
                if (!group.name.isEmpty()) {
                    // A heading, as in the workspace menu: not a choice.
                    m_workspace->addItem(group.name);
                    if (model) model->item(m_workspace->count() - 1)->setEnabled(false);
                }
            }
            for (const usdcc::ui::workspace::Definition* definition : group.workspaces) {
                m_workspace->addItem(QStringLiteral("    ") + definition->name, definition->id);
                m_workspace->setItemData(m_workspace->count() - 1, definition->description, Qt::ToolTipRole);
            }
        }
    }
    grid->addWidget(new QLabel(tr("Workspace:"), this), 2, 0);
    grid->addWidget(m_workspace, 2, 1);

    // Which servers a webdav:// path means (docs/REMOTE_ASSETS.md §4); only asked when
    // there is a choice.
    const std::vector<std::string> environments = assetEnvironments();
    if (environments.size() > 1) {
        m_assetEnvironment = new QComboBox(this);
        m_assetEnvironment->setObjectName(QStringLiteral("assetEnvironment"));
        m_assetEnvironment->setToolTip(tr("The environment its server paths are looked up in: which servers, in which "
                                          "order. Its default is in Settings > Assets, or remembered for the folder."));
        for (const std::string& environment : environments) {
            m_assetEnvironment->addItem(QString::fromStdString(environment), QString::fromStdString(environment));
        }
        m_assetEnvironment->setCurrentIndex(std::max(0, m_assetEnvironment->findData(environmentOfFile())));
        grid->addWidget(new QLabel(tr("Asset servers:"), this), 2, 2);
        grid->addWidget(m_assetEnvironment, 2, 3);
        // activated: by the user, not by setFiles() following the file.
        connect(m_assetEnvironment, &QComboBox::activated, this, [this]() {
            m_environmentPicked = true;
            Q_EMIT changed();
        });
    }

    const auto update = [this]() {
        // Every panel shows it only when it's made current.
        m_everyPanel->setEnabled(m_makeCurrent->isChecked());
        Q_EMIT changed();
    };
    connect(m_makeCurrent, &QCheckBox::toggled, this, update);
    connect(m_everyPanel, &QCheckBox::toggled, this, update);
    connect(m_loadPayloads, &QCheckBox::toggled, this, update);
    connect(m_workspace, &QComboBox::currentIndexChanged, this, update);
}

QString OpenStageOptionsPanel::environmentOfFile() const {
    // As Open Stage would: the one remembered for its folder, else the default.
    const std::string remembered = m_file.isEmpty() ? std::string() : rememberedEnvironment(m_file.toStdString());
    return QString::fromStdString(remembered.empty() ? defaultAssetEnvironment() : remembered);
}

void OpenStageOptionsPanel::setFiles(const QStringList& files) {
    m_file = files.value(0);
    if (!m_assetEnvironment || m_environmentPicked) return;
    const int index = m_assetEnvironment->findData(environmentOfFile());
    if (index >= 0 && index != m_assetEnvironment->currentIndex()) m_assetEnvironment->setCurrentIndex(index);
}

QString OpenStageOptionsPanel::summary() const {
    QStringList parts;
    if (!m_makeCurrent->isChecked()) {
        parts << tr("not made current");
    } else if (m_everyPanel->isChecked()) {
        parts << tr("in every panel");
    }
    if (!m_loadPayloads->isChecked()) parts << tr("payloads off");
    if (!m_workspace->currentData().toString().isEmpty()) {
        parts << tr("workspace %1").arg(m_workspace->currentText().trimmed());
    }
    if (m_assetEnvironment && m_environmentPicked && m_assetEnvironment->currentData().toString() != environmentOfFile()) {
        parts << tr("servers of %1").arg(m_assetEnvironment->currentText());
    }
    return parts.join(QStringLiteral(", "));
}

StageOpener::Options OpenStageOptionsPanel::options() const {
    StageOpener::Options options;
    options.loadPayloads = m_loadPayloads->isChecked();
    options.makeCurrent = !m_makeCurrent->isChecked()   ? StageOpener::Options::MakeCurrent::No
                          : m_everyPanel->isChecked() ? StageOpener::Options::MakeCurrent::Everywhere
                                                      : StageOpener::Options::MakeCurrent::Default;
    options.workspace = m_workspace->currentData().toString();
    // Not picked, it's left to the opener, which looks it up the same way for the file.
    if (m_assetEnvironment && m_environmentPicked) {
        options.assetEnvironment = m_assetEnvironment->currentData().toString().toStdString();
    }
    return options;
}

}  // namespace usdcc::usd
