#include "usdcc/usd/asset_servers_editor.h"
#include "usdcc/core/guarded.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/core/worker.h"
#include "usdcc/ui/theme.h"

#include "usdcc/assets/config_editor.h"
#include "usdcc/assets/context.h"
#include "usdcc/assets/credentials.h"
#include "usdcc/assets/logins.h"
#include "usdcc/assets/lookup.h"
#include "usdcc/assets/paths.h"
#include "usdcc/assets/sources.h"
#include "usdcc/assets/transport.h"
#include "usdcc/assets/uri.h"
#include "usdcc/usd/asset_path_menu.h"
#include "usdcc/usd/asset_servers.h"
#include "usdcc/usd/asset_settings.h"
#include "usdcc/usd/stage_manager.h"

#include <pxr/base/tf/getenv.h>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QMenu>
#include <QProgressBar>
#include <QUrl>
#include <QFileDialog>
#include <QGridLayout>
#include <QDir>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QStyledItemDelegate>
#include <QTabWidget>
#include <QTimer>
#include <QTableWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>
#include <set>
#include <utility>

namespace usdcc::usd {

namespace {

namespace assets = usdcc::assets;

enum ServerColumn {
    kId,
    kProtocol,
    kUrl,
    kCredential,
    kLogin,
    kReadOnly,
    kOptional,
    kServerColumns
};
enum WebHostColumn {
    kHost,
    kHostCredential,
    kInsecure,
    kWebHostColumns
};
enum LoginColumn {
    kLoginId,
    kLoginKind,
    kLoginUser,
    kLoginStatus,
    kLoginUses,
    kLoginColumns
};

// Sets a flag for its scope and puts back what it was: a refresh inside a refresh (a
// protocol box changing while its row is made) doesn't clear the outer one's.
struct RefreshGuard {
    explicit RefreshGuard(bool& target) : flag(target), was(target) { flag = true; }
    ~RefreshGuard() { flag = was; }
    bool& flag;
    bool was;
};

const StageManager*& stageManagerPointer() {
    static const StageManager* stages = nullptr;
    return stages;
}

using usdcc::core::qs;

std::vector<std::string> splitList(const QString& text) {
    std::vector<std::string> items;
    for (const QString& part : text.split(QRegularExpression(QStringLiteral("[;,\\s]+")), Qt::SkipEmptyParts)) {
        items.push_back(part.toStdString());
    }
    return items;
}

QString joinList(const std::vector<std::string>& items) {
    QStringList parts;
    for (const std::string& item : items) parts << qs(item);
    return parts.join(QStringLiteral("; "));
}

// The protocols a server can be: those with a named transport, never plain HTTP, which has
// hosts rather than servers (§5.1).
QStringList serverProtocols(const QString& current) {
    assets::loadProtocolPlugins();
    std::set<std::string> schemes{"webdav", "s3"};
    for (const std::string& scheme : assets::transportSchemes()) schemes.insert(scheme);
    schemes.erase("http");
    schemes.erase("https");
    schemes.erase("file");
    if (!current.isEmpty()) schemes.insert(current.toStdString());
    QStringList result;
    for (const std::string& scheme : schemes) result << qs(scheme);
    return result;
}

QTableWidgetItem* textItem(const QString& text) { return new QTableWidgetItem(text); }

// The protocols whose servers say what they hold (Transport::endpointsOf), sorted.
QStringList protocolsWithEndpoints() {
    assets::loadProtocolPlugins();
    QStringList schemes;
    for (const std::string& scheme : assets::transportSchemes()) {
        const std::shared_ptr<assets::Transport> transport = assets::transportFor(scheme);
        if (transport && transport->hasEndpoints()) schemes << qs(scheme);
    }
    return schemes;
}

// Add from Server's form: the protocol, the server's address and the credential its login
// is saved as, starting from what they hold. False when cancelled.
bool askForServerAddress(QWidget* parent, const assets::Config& all, QString* scheme, QString* url, QString* credential) {
    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("Add from Server"));
    dialog.setObjectName(QStringLiteral("assetServersAddFromServerDialog"));
    dialog.setMinimumWidth(480);
    auto* layout = new QVBoxLayout(&dialog);
    auto* intro = new QLabel(QObject::tr("Asks a server what it holds for your login, and adds each as a server of "
                                         "its own here, under the server's name for it: an asset server's "
                                         "libraries."),
                             &dialog);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto* form = new QFormLayout();
    auto* protocol = new QComboBox(&dialog);
    protocol->setObjectName(QStringLiteral("addFromServerProtocol"));
    protocol->addItems(protocolsWithEndpoints());
    if (protocol->findText(*scheme) >= 0) protocol->setCurrentText(*scheme);
    form->addRow(QObject::tr("Protocol:"), protocol);
    auto* address = new QLineEdit(*url, &dialog);
    address->setObjectName(QStringLiteral("addFromServerAddress"));
    form->addRow(QObject::tr("Address:"), address);
    auto* login = new QComboBox(&dialog);
    login->setObjectName(QStringLiteral("addFromServerCredential"));
    login->setEditable(true);
    login->setInsertPolicy(QComboBox::NoInsert);
    login->addItem(QString());
    for (const assets::KnownLogin& known : assets::knownLogins(all)) {
        if (!known.aws && !known.s3) login->addItem(qs(known.id));
    }
    login->setCurrentText(*credential);
    auto* loginButton = new QPushButton(QObject::tr("Login..."), &dialog);
    loginButton->setToolTip(QObject::tr("Saves the token, or the user and password, under this credential"));
    auto* loginRow = new QHBoxLayout();
    loginRow->addWidget(login, 1);
    loginRow->addWidget(loginButton);
    form->addRow(QObject::tr("Credential:"), loginRow);
    layout->addLayout(form);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(QObject::tr("Add"));
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    const auto showHint = [protocol, address]() {
        const std::shared_ptr<assets::Transport> transport = assets::transportFor(protocol->currentText().toStdString());
        address->setPlaceholderText(transport ? qs(transport->serverHint()) : QString());
    };
    QObject::connect(protocol, &QComboBox::currentTextChanged, &dialog, showHint);
    showHint();
    const auto enable = [buttons, protocol, address, login, loginButton]() {
        buttons->button(QDialogButtonBox::Ok)->setEnabled(protocol->count() > 0 && !address->text().trimmed().isEmpty());
        loginButton->setEnabled(assets::canStoreCredentials() && !login->currentText().trimmed().isEmpty());
    };
    QObject::connect(address, &QLineEdit::textChanged, &dialog, enable);
    QObject::connect(login, &QComboBox::currentTextChanged, &dialog, enable);
    enable();
    QObject::connect(loginButton, &QPushButton::clicked, &dialog, [&dialog, &all, protocol, login]() {
        showAssetLoginDialog(&dialog, login->currentText().trimmed(), protocol->currentText(), &all);
    });

    if (dialog.exec() != QDialog::Accepted) return false;
    *scheme = protocol->currentText();
    *url = address->text().trimmed();
    *credential = login->currentText().trimmed();
    return true;
}

QTableWidgetItem* fixedItem(const QString& text) {
    auto* item = new QTableWidgetItem(text);
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    return item;
}

// A credential cell: the known ids to pick from, or one typed.
class CredentialDelegate : public QStyledItemDelegate {
public:
    CredentialDelegate(std::function<QStringList()> ids, QObject* parent)
        : QStyledItemDelegate(parent), m_ids(std::move(ids)) {}

    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem&, const QModelIndex&) const override {
        auto* box = new QComboBox(parent);
        box->setEditable(true);
        box->setInsertPolicy(QComboBox::NoInsert);
        box->addItem(QString());
        box->addItems(m_ids());
        return box;
    }
    void setEditorData(QWidget* editor, const QModelIndex& index) const override {
        if (auto* box = qobject_cast<QComboBox*>(editor)) box->setCurrentText(index.data(Qt::EditRole).toString());
    }
    void setModelData(QWidget* editor, QAbstractItemModel* model, const QModelIndex& index) const override {
        if (auto* box = qobject_cast<QComboBox*>(editor)) model->setData(index, box->currentText().trimmed());
    }

private:
    std::function<QStringList()> m_ids;
};

QTableWidgetItem* flagItem(bool on) {
    auto* item = new QTableWidgetItem();
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
    item->setCheckState(on ? Qt::Checked : Qt::Unchecked);
    return item;
}

// Each environment as its stacks, servers included: what a save changed for its stages.
std::map<std::string, std::string> environmentFingerprints(const assets::Config& config) {
    std::map<std::string, std::string> result;
    for (const auto& [environment, schemes] : config.environments) {
        std::string text;
        for (const auto& [scheme, names] : schemes) {
            for (const auto& [name, servers] : names) {
                text += scheme + "://" + name + "=";
                for (const std::string& server : servers) {
                    const auto found = config.endpoints.find(server);
                    if (found == config.endpoints.end()) continue;
                    const assets::Endpoint& endpoint = found->second;
                    text += endpoint.id + "|" + endpoint.url + "|" + endpoint.credential + "|" +
                            (endpoint.readOnly ? "r" : "") + (endpoint.optional ? "o" : "") + ";";
                    for (const std::string& mirror : endpoint.mirrors) text += mirror + ",";
                    for (const auto& [key, value] : endpoint.options) text += key + "=" + value + ",";
                }
                text += "\n";
            }
        }
        result[environment] = text;
    }
    return result;
}

}  // namespace

namespace {

constexpr std::chrono::milliseconds kRefreshTimeout{30000};

// How long ago, in words.
QString agoText(double seconds) {
    if (seconds <= 0) return QObject::tr("never");
    const qint64 minutes = std::max<qint64>(0, (QDateTime::currentSecsSinceEpoch() - qint64(seconds)) / 60);
    if (minutes < 1) return QObject::tr("just now");
    if (minutes < 60) return QObject::tr("%1 min ago").arg(minutes);
    if (minutes < 48 * 60) return QObject::tr("%1 h ago").arg(minutes / 60);
    return QObject::tr("%1 days ago").arg(minutes / (24 * 60));
}

}  // namespace

void AssetServersDialog::setStageManager(const StageManager* stages) { stageManagerPointer() = stages; }

AssetServersDialog::AssetServersDialog(QWidget* parent, const std::filesystem::path& file) : QDialog(parent) {
    setWindowTitle(tr("Asset Servers"));
    setObjectName(QStringLiteral("assetServersDialog"));
    m_personal = std::make_unique<assets::ConfigEditor>(file.empty() ? assets::Config::defaultPath() : file);
    m_editor = m_personal.get();
    askLogin = [this](const QString& credential) {
        const assets::Config all = m_personal->merged();
        return showAssetLoginDialog(this, credential, QString(), &all);
    };
    confirm = [this](const QString& text) {
        return QMessageBox::question(this, windowTitle(), text) == QMessageBox::Yes;
    };
    askServerAddress = [this](QString* scheme, QString* url, QString* credential) {
        return askForServerAddress(this, m_personal->merged(), scheme, url, credential);
    };
    build();
    refreshAll();
    resize(820, 560);
}

AssetServersDialog::~AssetServersDialog() = default;

void AssetServersDialog::build() {
    auto* layout = new QVBoxLayout(this);
    m_fileLabel = new QLabel(this);
    m_fileLabel->setObjectName(QStringLiteral("assetServersFile"));
    m_fileLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_fileLabel);
    m_notice = new QLabel(this);
    m_notice->setObjectName(QStringLiteral("assetServersNotice"));
    m_notice->setWordWrap(true);
    layout->addWidget(m_notice);
    // A server being asked (adding or refreshing a source): said here, with a Cancel, while
    // the rest of the dialog stays usable.
    m_asking = new QWidget(this);
    m_asking->setObjectName(QStringLiteral("assetServersAsking"));
    auto* askingLayout = new QHBoxLayout(m_asking);
    askingLayout->setContentsMargins(0, 0, 0, 0);
    auto* askingBar = new QProgressBar(m_asking);
    askingBar->setRange(0, 0);
    askingBar->setTextVisible(false);
    askingBar->setMaximumWidth(120);
    m_askingText = new QLabel(m_asking);
    auto* cancelAsking = new QPushButton(tr("Cancel"), m_asking);
    cancelAsking->setObjectName(QStringLiteral("assetServersCancelAsking"));
    askingLayout->addWidget(askingBar);
    askingLayout->addWidget(m_askingText, 1);
    askingLayout->addWidget(cancelAsking);
    m_asking->setVisible(false);
    layout->addWidget(m_asking);
    connect(cancelAsking, &QPushButton::clicked, this, &AssetServersDialog::cancelAsking);

    // The configurations (docs/in-progress/ASSET_SOURCES.md §10): the personal file, then its
    // sources.
    auto* body = new QHBoxLayout();
    // One widget, to be turned off while a server is asked about one of them.
    m_sourcesPanel = new QWidget(this);
    auto* sourcesColumn = new QVBoxLayout(m_sourcesPanel);
    sourcesColumn->setContentsMargins(0, 0, 0, 0);
    sourcesColumn->addWidget(new QLabel(tr("Configurations:"), this));
    m_sources = new QListWidget(this);
    m_sources->setObjectName(QStringLiteral("assetServersSources"));
    m_sources->setMaximumWidth(190);
    sourcesColumn->addWidget(m_sources, 1);
    auto* sourceButtons = new QGridLayout();
    m_addSource = new QPushButton(tr("Add..."), this);
    m_addSource->setObjectName(QStringLiteral("assetServersAddSource"));
    m_addSource->setToolTip(tr("Another configuration, such as a studio's: read-only, its names with its alias in front"));
    m_removeSource = new QPushButton(tr("Remove"), this);
    m_refreshSources = new QPushButton(tr("Refresh"), this);
    m_refreshSources->setObjectName(QStringLiteral("assetServersRefreshSources"));
    m_refreshSources->setToolTip(tr("Reads the sources' files again, and asks the servers of those from a URL"));
    m_sourceLogin = new QPushButton(tr("Source Login..."), this);
    m_sourceLogin->setObjectName(QStringLiteral("assetServersSourceLogin"));
    m_sourceLogin->setToolTip(tr("The login the selected source itself is fetched with"));
    m_copyToPersonal = new QPushButton(tr("Copy to Mine"), this);
    m_copyToPersonal->setObjectName(QStringLiteral("assetServersCopyToPersonal"));
    m_copyToPersonal->setToolTip(tr("Copies the selected server, or environment, into your configuration"));
    sourceButtons->addWidget(m_addSource, 0, 0);
    sourceButtons->addWidget(m_removeSource, 0, 1);
    sourceButtons->addWidget(m_refreshSources, 1, 0);
    sourceButtons->addWidget(m_copyToPersonal, 1, 1);
    sourceButtons->addWidget(m_sourceLogin, 2, 0, 1, 2);
    sourcesColumn->addLayout(sourceButtons);
    body->addWidget(m_sourcesPanel);
    m_tabs = new QTabWidget(this);
    body->addWidget(m_tabs, 1);
    layout->addLayout(body, 1);
    connect(m_sources, &QListWidget::currentRowChanged, this, [this](int row) {
        if (m_refreshing || row < 0) return;
        viewSource(m_sources->item(row)->data(Qt::UserRole).toString());
    });
    auto* addMenu = new QMenu(m_addSource);
    m_addSource->setMenu(addMenu);
    addMenu->addAction(tr("From a URL..."), this, [this]() {
        bool ok = false;
        const QString url = QInputDialog::getText(this, tr("Add a Configuration"),
                                                  tr("Where it's served (https://...):"), QLineEdit::Normal,
                                                  QStringLiteral("https://"), &ok);
        if (ok && !url.trimmed().isEmpty()) addSourceUrl(url);
    });
    addMenu->addAction(tr("From a File..."), this, [this]() {
        const QString file = QFileDialog::getOpenFileName(this, tr("Add a Configuration"), QString(),
                                                          tr("Asset configurations (*.json)"));
        if (!file.isEmpty()) addSource(std::filesystem::path(file.toStdWString()));
    });
    connect(m_removeSource, &QPushButton::clicked, this, [this]() {
        QListWidgetItem* item = m_sources->currentItem();
        if (item && !item->data(Qt::UserRole).toString().isEmpty()) removeSource(item->data(Qt::UserRole).toString());
    });
    connect(m_refreshSources, &QPushButton::clicked, this, [this]() { refreshFetched(); });
    connect(m_sourceLogin, &QPushButton::clicked, this, [this]() {
        if (m_viewedAlias.isEmpty()) return;
        if (askLogin(qs(assets::sourceCredentialId(m_viewedAlias.toStdString())))) refreshFetched();
    });
    connect(m_copyToPersonal, &QPushButton::clicked, this, [this]() { copyToPersonal(); });

    // --- Servers --------------------------------------------------------------------------
    auto* serversPage = new QWidget(m_tabs);
    auto* serversLayout = new QVBoxLayout(serversPage);
    m_servers = new QTableWidget(0, kServerColumns, serversPage);
    m_servers->setObjectName(QStringLiteral("assetServersTable"));
    m_servers->setHorizontalHeaderLabels(
        {tr("Id"), tr("Protocol"), tr("URL"), tr("Credential"), tr("Login"), tr("Read-only"), tr("Optional")});
    m_servers->horizontalHeader()->setSectionResizeMode(kUrl, QHeaderView::Stretch);
    m_servers->verticalHeader()->hide();
    m_servers->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_servers->setSelectionMode(QAbstractItemView::SingleSelection);
    const auto credentialIds = [this]() {
        QStringList ids;
        for (const assets::KnownLogin& login : assets::knownLogins(m_personal->merged())) ids << qs(login.id);
        return ids;
    };
    m_servers->setItemDelegateForColumn(kCredential, new CredentialDelegate(credentialIds, m_servers));
    serversLayout->addWidget(m_servers, 1);
    m_ownNames = new QLabel(serversPage);
    m_ownNames->setObjectName(QStringLiteral("assetServersOwnNames"));
    m_ownNames->setWordWrap(true);
    m_ownNames->setTextInteractionFlags(Qt::TextSelectableByMouse);
    serversLayout->addWidget(m_ownNames);
    connect(m_servers, &QTableWidget::cellChanged, this, &AssetServersDialog::serverCellChanged);
    connect(m_servers, &QTableWidget::itemSelectionChanged, this, &AssetServersDialog::refreshServerDetails);
    m_servers->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_servers, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) {
        const QTableWidgetItem* item = m_servers->itemAt(at);
        if (!item) return;
        m_servers->selectRow(item->row());
        QMenu* menu = serverMenu(selectedServer());
        if (!menu) return;
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->popup(m_servers->viewport()->mapToGlobal(at));
    });

    auto* serverButtons = new QHBoxLayout();
    m_addServer = new QPushButton(tr("Add Server..."), serversPage);
    m_removeServer = new QPushButton(tr("Remove"), serversPage);
    m_addFromServer = new QPushButton(tr("Add from Server..."), serversPage);
    m_addFromServer->setObjectName(QStringLiteral("assetServersAddFromServer"));
    m_addFromServer->setToolTip(tr(
        "Asks a server what it holds for your login, and adds each as a server here: an "
        "asset server's libraries, from the server's address alone"));
    // Only with a protocol whose servers say.
    m_addFromServer->setVisible(!protocolsWithEndpoints().isEmpty());
    serverButtons->addWidget(m_addServer);
    serverButtons->addWidget(m_addFromServer);
    serverButtons->addWidget(m_removeServer);
    serverButtons->addStretch(1);
    m_test = new QPushButton(tr("Test"), serversPage);
    m_test->setObjectName(QStringLiteral("assetServersTest"));
    m_test->setToolTip(tr("Asks the server for its root folder, with the table's values as they are now"));
    m_login = new QPushButton(tr("Login..."), serversPage);
    serverButtons->addWidget(m_test);
    serverButtons->addWidget(m_login);
    serversLayout->addLayout(serverButtons);
    m_testResult = new QLabel(serversPage);
    m_testResult->setObjectName(QStringLiteral("assetServersTestResult"));
    m_testResult->setWordWrap(true);
    m_testResult->setTextInteractionFlags(Qt::TextSelectableByMouse);
    serversLayout->addWidget(m_testResult);

    auto* details = new QHBoxLayout();
    auto* mirrorsBox = new QVBoxLayout();
    mirrorsBox->addWidget(new QLabel(tr("Mirrors (other URLs with the same files, tried when it doesn't answer):"),
                                     serversPage));
    m_mirrors = new QListWidget(serversPage);
    m_mirrors->setObjectName(QStringLiteral("assetServersMirrors"));
    m_mirrors->setMaximumHeight(90);
    mirrorsBox->addWidget(m_mirrors);
    auto* mirrorButtons = new QHBoxLayout();
    m_addMirror = new QPushButton(tr("Add Mirror..."), serversPage);
    m_removeMirror = new QPushButton(tr("Remove Mirror"), serversPage);
    mirrorButtons->addWidget(m_addMirror);
    mirrorButtons->addWidget(m_removeMirror);
    mirrorButtons->addStretch(1);
    mirrorsBox->addLayout(mirrorButtons);
    details->addLayout(mirrorsBox, 2);

    // The server's options (docs/done/ASSET_PATH_ACTIONS.md §8): its protocol's fields, built for
    // the selected server, and a list of the keys no field names, kept as they are.
    m_optionFields = new QWidget(serversPage);
    m_optionFields->setObjectName(QStringLiteral("assetServersOptions"));
    auto* optionsBox = new QVBoxLayout(m_optionFields);
    optionsBox->setContentsMargins(0, 0, 0, 0);
    m_urlHint = new QLabel(m_optionFields);
    m_urlHint->setObjectName(QStringLiteral("assetServersUrlHint"));
    m_urlHint->setWordWrap(true);
    optionsBox->addWidget(m_urlHint);
    m_optionForm = new QWidget(m_optionFields);
    optionsBox->addWidget(m_optionForm);
    optionsBox->addWidget(new QLabel(tr("Other options:"), m_optionFields));
    m_otherOptions = new QTableWidget(0, 2, m_optionFields);
    m_otherOptions->setObjectName(QStringLiteral("assetServersOtherOptions"));
    m_otherOptions->setHorizontalHeaderLabels({tr("Key"), tr("Value")});
    m_otherOptions->horizontalHeader()->setStretchLastSection(true);
    m_otherOptions->verticalHeader()->setVisible(false);
    m_otherOptions->setMaximumHeight(90);
    optionsBox->addWidget(m_otherOptions);
    auto* optionButtons = new QHBoxLayout();
    m_addOption = new QPushButton(tr("Add Option..."), m_optionFields);
    m_removeOption = new QPushButton(tr("Remove Option"), m_optionFields);
    optionButtons->addWidget(m_addOption);
    optionButtons->addWidget(m_removeOption);
    optionButtons->addStretch(1);
    optionsBox->addLayout(optionButtons);
    details->addWidget(m_optionFields, 1);
    serversLayout->addLayout(details);
    m_tabs->addTab(serversPage, tr("Servers"));

    connect(m_addServer, &QPushButton::clicked, this, [this]() {
        bool ok = false;
        const QString id = QInputDialog::getText(this, tr("Add Server"),
                                                 tr("Id (as paths and stacks name it, such as nas or prod):"),
                                                 QLineEdit::Normal, QString(), &ok)
                               .trimmed();
        if (!ok || id.isEmpty()) return;
        assets::Endpoint endpoint;
        endpoint.id = id.toStdString();
        endpoint.scheme = "webdav";
        endpoint.url = "https://";
        const std::string why = m_editor->addServer(endpoint);
        if (!why.empty()) return report(qs(why));
        refreshServers();
        selectServer(id);
        refreshProblems();
    });
    connect(m_addFromServer, &QPushButton::clicked, this, [this]() {
        // From the selected server when it's one of such a protocol: the row someone gave the
        // server's address, or another library of the same server.
        const auto selected = m_editor->config().endpoints.find(selectedServer().toStdString());
        if (selected != m_editor->config().endpoints.end()) {
            const std::shared_ptr<assets::Transport> transport = assets::transportFor(selected->second.scheme);
            if (transport && transport->hasEndpoints()) {
                m_fromScheme = qs(selected->second.scheme);
                m_fromUrl = qs(selected->second.url);
                m_fromCredential = qs(selected->second.credential);
            }
        }
        if (!askServerAddress(&m_fromScheme, &m_fromUrl, &m_fromCredential)) return;
        addFromServer(m_fromScheme, m_fromUrl, m_fromCredential);
    });
    connect(m_removeServer, &QPushButton::clicked, this, [this]() {
        const QString id = selectedServer();
        if (id.isEmpty()) return;
        const std::string why = m_editor->removeServer(id.toStdString());
        if (!why.empty()) return report(qs(why));
        refreshAll();
    });
    connect(m_addMirror, &QPushButton::clicked, this, [this]() {
        const QString id = selectedServer();
        auto found = m_editor->config().endpoints.find(id.toStdString());
        if (found == m_editor->config().endpoints.end()) return;
        bool ok = false;
        const QString url =
            QInputDialog::getText(this, tr("Add Mirror"), tr("URL:"), QLineEdit::Normal, QString(), &ok).trimmed();
        if (!ok || url.isEmpty()) return;
        found->second.mirrors.push_back(url.toStdString());
        refreshServerDetails();
        refreshProblems();
    });
    connect(m_removeMirror, &QPushButton::clicked, this, [this]() {
        auto found = m_editor->config().endpoints.find(selectedServer().toStdString());
        const int row = m_mirrors->currentRow();
        if (found == m_editor->config().endpoints.end() || row < 0 ||
            row >= int(found->second.mirrors.size())) {
            return;
        }
        found->second.mirrors.erase(found->second.mirrors.begin() + row);
        refreshServerDetails();
        refreshProblems();
    });
    connect(m_otherOptions, &QTableWidget::cellChanged, this, &AssetServersDialog::otherOptionChanged);
    connect(m_addOption, &QPushButton::clicked, this, [this]() {
        auto found = m_editor->config().endpoints.find(selectedServer().toStdString());
        if (found == m_editor->config().endpoints.end()) return;
        bool ok = false;
        const QString key =
            QInputDialog::getText(this, tr("Add Option"), tr("Key:"), QLineEdit::Normal, QString(), &ok).trimmed();
        if (!ok || key.isEmpty()) return;
        // A key already set keeps its value; an empty one isn't kept, so it starts as "".
        found->second.options.emplace(key.toStdString(), std::string());
        refreshServerDetails();
        // A new key has no value yet: go straight to it.
        for (int row = 0; row < m_otherOptions->rowCount(); ++row) {
            if (m_otherOptions->item(row, 0)->text() == key) m_otherOptions->editItem(m_otherOptions->item(row, 1));
        }
        refreshProblems();
    });
    connect(m_removeOption, &QPushButton::clicked, this, [this]() {
        auto found = m_editor->config().endpoints.find(selectedServer().toStdString());
        const int row = m_otherOptions->currentRow();
        if (found == m_editor->config().endpoints.end() || row < 0) return;
        found->second.options.erase(m_otherOptions->item(row, 0)->text().toStdString());
        refreshServerDetails();
        refreshProblems();
    });
    connect(m_test, &QPushButton::clicked, this, [this]() { testServer(); });
    connect(m_login, &QPushButton::clicked, this, [this]() {
        const auto found = m_editor->config().endpoints.find(selectedServer().toStdString());
        if (found == m_editor->config().endpoints.end()) return;
        changeLogin(qs(storedCredentialId(found->second.credential)), qs(found->second.scheme));
    });

    // --- Environments ---------------------------------------------------------------------
    auto* environmentsPage = new QWidget(m_tabs);
    auto* environmentsLayout = new QHBoxLayout(environmentsPage);
    auto* left = new QVBoxLayout();
    left->addWidget(new QLabel(tr("Environments:"), environmentsPage));
    m_environments = new QListWidget(environmentsPage);
    m_environments->setObjectName(QStringLiteral("assetServersEnvironments"));
    left->addWidget(m_environments, 1);
    auto* environmentButtons = new QHBoxLayout();
    m_addEnvironment = new QPushButton(tr("Add..."), environmentsPage);
    m_duplicateEnvironment = new QPushButton(tr("Duplicate..."), environmentsPage);
    m_duplicateEnvironment->setToolTip(tr(
        "A copy of this one: how a test environment usually starts, with a test "
        "server then dragged on top"));
    m_renameEnvironment = new QPushButton(tr("Rename..."), environmentsPage);
    m_removeEnvironment = new QPushButton(tr("Remove"), environmentsPage);
    environmentButtons->addWidget(m_addEnvironment);
    environmentButtons->addWidget(m_duplicateEnvironment);
    environmentButtons->addWidget(m_renameEnvironment);
    environmentButtons->addWidget(m_removeEnvironment);
    left->addLayout(environmentButtons);
    // A mixed environment (docs/in-progress/ASSET_SOURCES.md §4): the names of sources'
    // environments too.
    left->addWidget(new QLabel(tr("Also has the names of:"), environmentsPage));
    m_extends = new QListWidget(environmentsPage);
    m_extends->setObjectName(QStringLiteral("assetServersExtends"));
    m_extends->setMaximumHeight(70);
    m_extends->setToolTip(tr("Other sources' environments whose names this one has too; its own names replace theirs"));
    left->addWidget(m_extends);
    auto* extendsButtons = new QHBoxLayout();
    m_addExtends = new QPushButton(tr("Add..."), environmentsPage);
    m_removeExtends = new QPushButton(tr("Remove"), environmentsPage);
    extendsButtons->addWidget(m_addExtends);
    extendsButtons->addWidget(m_removeExtends);
    extendsButtons->addStretch(1);
    left->addLayout(extendsButtons);
    environmentsLayout->addLayout(left, 1);
    connect(m_addExtends, &QPushButton::clicked, this, [this]() {
        const QString environment = selectedEnvironment();
        if (environment.isEmpty()) return;
        QStringList offered;
        const auto& current = m_personal->config().extends;
        const auto mine = current.find(environment.toStdString());
        for (const auto& [other, schemes] : m_personal->merged().environments) {
            if (assets::aliasOf(other).empty()) continue;
            if (mine != current.end() && std::count(mine->second.begin(), mine->second.end(), other)) continue;
            offered << qs(other);
        }
        if (offered.isEmpty()) return report(tr("Add a source first: only its environments can be extended."));
        bool ok = false;
        const QString picked = QInputDialog::getItem(this, tr("Also Has the Names of"), tr("Environment:"), offered, 0,
                                                     false, &ok);
        if (!ok) return;
        QStringList extended;
        for (int row = 0; row < m_extends->count(); ++row) extended << m_extends->item(row)->text();
        setExtends(environment, extended << picked);
    });
    connect(m_removeExtends, &QPushButton::clicked, this, [this]() {
        if (!m_extends->currentItem()) return;
        QStringList extended;
        for (int row = 0; row < m_extends->count(); ++row) {
            if (row != m_extends->currentRow()) extended << m_extends->item(row)->text();
        }
        setExtends(selectedEnvironment(), extended);
    });

    auto* middle = new QVBoxLayout();
    middle->addWidget(new QLabel(tr("Names in it:"), environmentsPage));
    m_names = new QTreeWidget(environmentsPage);
    m_names->setObjectName(QStringLiteral("assetServersNames"));
    m_names->setHeaderHidden(true);
    m_names->setRootIsDecorated(false);
    middle->addWidget(m_names, 1);
    auto* nameButtons = new QHBoxLayout();
    m_addName = new QPushButton(tr("Add Name..."), environmentsPage);
    m_removeName = new QPushButton(tr("Remove Name"), environmentsPage);
    nameButtons->addWidget(m_addName);
    nameButtons->addWidget(m_removeName);
    nameButtons->addStretch(1);
    middle->addLayout(nameButtons);
    environmentsLayout->addLayout(middle, 1);

    auto* right = new QVBoxLayout();
    right->addWidget(new QLabel(tr("Its stack, top first (drag to reorder):"), environmentsPage));
    m_stack = new QListWidget(environmentsPage);
    m_stack->setObjectName(QStringLiteral("assetServersStack"));
    m_stack->setDragDropMode(QAbstractItemView::InternalMove);
    m_stack->setDefaultDropAction(Qt::MoveAction);
    right->addWidget(m_stack, 1);
    auto* stackButtons = new QHBoxLayout();
    m_stackServer = new QComboBox(environmentsPage);
    m_stackServer->setObjectName(QStringLiteral("assetServersStackServer"));
    m_addToStack = new QPushButton(tr("Add"), environmentsPage);
    m_removeFromStack = new QPushButton(tr("Remove"), environmentsPage);
    stackButtons->addWidget(m_stackServer, 1);
    stackButtons->addWidget(m_addToStack);
    stackButtons->addWidget(m_removeFromStack);
    right->addLayout(stackButtons);
    environmentsLayout->addLayout(right, 1);
    m_tabs->addTab(environmentsPage, tr("Environments"));

    connect(m_environments, &QListWidget::currentRowChanged, this, [this]() { refreshNames(); });
    connect(m_names, &QTreeWidget::currentItemChanged, this, [this]() { refreshStack(); });
    // A drop reorders the list's rows; the model follows once the drop is done.
    connect(m_stack->model(), &QAbstractItemModel::rowsMoved, this, [this]() { applyStackOrder(); });
    const auto askName = [this](const QString& title, const QString& text, const QString& value = {}) {
        bool ok = false;
        const QString name =
            QInputDialog::getText(this, title, text, QLineEdit::Normal, value, &ok).trimmed();
        return ok ? name : QString();
    };
    connect(m_addEnvironment, &QPushButton::clicked, this, [this, askName]() {
        const QString name = askName(tr("Add Environment"), tr("Name (such as test):"));
        if (name.isEmpty()) return;
        const std::string why = m_editor->addEnvironment(name.toStdString());
        if (!why.empty()) return report(qs(why));
        refreshEnvironments();
        selectEnvironment(name);
        refreshDefaultEnvironment();
        refreshProblems();
    });
    connect(m_duplicateEnvironment, &QPushButton::clicked, this, [this, askName]() {
        const QString from = selectedEnvironment();
        if (from.isEmpty()) return;
        const QString name = askName(tr("Duplicate Environment"), tr("Name of the copy of %1:").arg(from));
        if (name.isEmpty()) return;
        const std::string why = m_editor->duplicateEnvironment(from.toStdString(), name.toStdString());
        if (!why.empty()) return report(qs(why));
        refreshEnvironments();
        selectEnvironment(name);
        refreshDefaultEnvironment();
        refreshProblems();
    });
    connect(m_renameEnvironment, &QPushButton::clicked, this, [this, askName]() {
        const QString from = selectedEnvironment();
        if (from.isEmpty()) return;
        const QString name = askName(tr("Rename Environment"), tr("New name:"), from);
        if (name.isEmpty()) return;
        const std::string why = m_editor->renameEnvironment(from.toStdString(), name.toStdString());
        if (!why.empty()) return report(qs(why));
        refreshEnvironments();
        selectEnvironment(name);
        refreshDefaultEnvironment();
        refreshProblems();
    });
    connect(m_removeEnvironment, &QPushButton::clicked, this, [this]() {
        const QString environment = selectedEnvironment();
        if (environment.isEmpty()) return;
        const std::string why = m_editor->removeEnvironment(environment.toStdString());
        if (!why.empty()) return report(qs(why));
        refreshEnvironments();
        refreshDefaultEnvironment();
        refreshProblems();
    });
    connect(m_addName, &QPushButton::clicked, this, [this]() {
        const QString environment = selectedEnvironment();
        if (environment.isEmpty()) return;
        QStringList servers;
        for (const auto& [id, endpoint] : viewedServers().endpoints) {
            servers << qs(id) + QStringLiteral("  (") + qs(endpoint.scheme) + QStringLiteral(")");
        }
        if (servers.isEmpty()) return report(tr("Add a server first: a name's stack is made of servers."));
        QDialog ask(this);
        ask.setWindowTitle(tr("Add Name"));
        auto* form = new QFormLayout(&ask);
        auto* name = new QLineEdit(&ask);
        name->setObjectName(QStringLiteral("assetServersNewName"));
        name->setValidator(new QRegularExpressionValidator(QRegularExpression(QStringLiteral("[a-z0-9._-]*")), name));
        name->setPlaceholderText(tr("lowercase letters, digits, '-', '_' and '.'"));
        auto* first = new QComboBox(&ask);
        first->addItems(servers);
        form->addRow(tr("Name (webdav://<name>/...):"), name);
        form->addRow(tr("First server:"), first);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &ask);
        form->addRow(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &ask, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &ask, &QDialog::reject);
        if (ask.exec() != QDialog::Accepted) return;
        const QString server = first->currentText().section(QStringLiteral("  ("), 0, 0);
        const std::string why =
            m_editor->addName(environment.toStdString(), name->text().toStdString(), server.toStdString());
        if (!why.empty()) return report(qs(why));
        refreshNames();
        selectName(qs(viewedServers().endpoints.at(server.toStdString()).scheme), name->text());
        refreshProblems();
    });
    connect(m_removeName, &QPushButton::clicked, this, [this]() {
        std::string scheme, name;
        if (!selectedName(&scheme, &name)) return;
        const std::string why = m_editor->removeName(selectedEnvironment().toStdString(), scheme, name);
        if (!why.empty()) return report(qs(why));
        refreshNames();
        refreshProblems();
    });
    connect(m_addToStack, &QPushButton::clicked, this, [this]() {
        std::string scheme, name;
        if (!selectedName(&scheme, &name) || m_stackServer->currentText().isEmpty()) return;
        const std::string environment = selectedEnvironment().toStdString();
        std::vector<std::string> servers = m_editor->config().environments[environment][scheme][name];
        servers.push_back(m_stackServer->currentText().toStdString());
        const std::string why = m_editor->setStack(environment, scheme, name, servers);
        if (!why.empty()) return report(qs(why));
        refreshStack();
        refreshProblems();
    });
    connect(m_removeFromStack, &QPushButton::clicked, this, [this]() {
        std::string scheme, name;
        const int row = m_stack->currentRow();
        if (!selectedName(&scheme, &name) || row < 0) return;
        const std::string environment = selectedEnvironment().toStdString();
        std::vector<std::string> servers = m_editor->config().environments[environment][scheme][name];
        if (row >= int(servers.size())) return;
        servers.erase(servers.begin() + row);
        const std::string why = m_editor->setStack(environment, scheme, name, servers);
        if (!why.empty()) return report(qs(why));
        refreshStack();
        refreshProblems();
    });

    // --- Web hosts ------------------------------------------------------------------------
    auto* webPage = new QWidget(m_tabs);
    auto* webLayout = new QVBoxLayout(webPage);
    auto* webIntro = new QLabel(tr("Hosts of plain http:// and https:// with a login, and which hosts and S3 buckets a "
                                   "stage may name by themselves. This is the configuration's list, which tools "
                                   "outside usdcc read too; your own additions stay in Settings > Assets."),
                                webPage);
    webIntro->setWordWrap(true);
    webLayout->addWidget(webIntro);
    m_webHosts = new QTableWidget(0, kWebHostColumns, webPage);
    m_webHosts->setObjectName(QStringLiteral("assetServersWebHosts"));
    m_webHosts->setHorizontalHeaderLabels({tr("Host"), tr("Credential"), tr("Insecure (login over http://)")});
    m_webHosts->horizontalHeader()->setSectionResizeMode(kHost, QHeaderView::Stretch);
    m_webHosts->verticalHeader()->hide();
    m_webHosts->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_webHosts->setItemDelegateForColumn(kHostCredential, new CredentialDelegate(credentialIds, m_webHosts));
    webLayout->addWidget(m_webHosts, 1);
    connect(m_webHosts, &QTableWidget::cellChanged, this, &AssetServersDialog::webHostCellChanged);
    auto* webButtons = new QHBoxLayout();
    m_addWebHost = new QPushButton(tr("Add Host..."), webPage);
    m_removeWebHost = new QPushButton(tr("Remove"), webPage);
    webButtons->addWidget(m_addWebHost);
    webButtons->addWidget(m_removeWebHost);
    webButtons->addStretch(1);
    webLayout->addLayout(webButtons);
    auto* allowForm = new QFormLayout();
    m_httpAllow = new QLineEdit(webPage);
    m_httpAllow->setObjectName(QStringLiteral("assetServersHttpAllow"));
    m_httpAllow->setPlaceholderText(tr("*.studio.local; assets.example.com"));
    m_s3Allow = new QLineEdit(webPage);
    m_s3Allow->setObjectName(QStringLiteral("assetServersS3Allow"));
    m_s3Allow->setPlaceholderText(tr("studio-*"));
    allowForm->addRow(tr("Allowed hosts:"), m_httpAllow);
    allowForm->addRow(tr("Allowed S3 buckets:"), m_s3Allow);
    webLayout->addLayout(allowForm);
    m_tabs->addTab(webPage, tr("Web Hosts"));

    connect(m_addWebHost, &QPushButton::clicked, this, [this]() {
        bool ok = false;
        const QString host = QInputDialog::getText(this, tr("Add Host"), tr("Host (such as assets.example.com):"),
                                                   QLineEdit::Normal, QString(), &ok)
                                 .trimmed();
        if (!ok || host.isEmpty()) return;
        m_editor->config().httpHosts[host.toStdString()];
        refreshWebHosts();
        refreshProblems();
    });
    connect(m_removeWebHost, &QPushButton::clicked, this, [this]() {
        const int row = m_webHosts->currentRow();
        if (row < 0) return;
        m_editor->config().httpHosts.erase(m_webHosts->item(row, kHost)->data(Qt::UserRole).toString().toStdString());
        refreshWebHosts();
        refreshProblems();
    });
    connect(m_httpAllow, &QLineEdit::textEdited, this, [this](const QString& text) {
        m_editor->config().httpAllow = splitList(text);
        refreshProblems();
    });
    connect(m_s3Allow, &QLineEdit::textEdited, this, [this](const QString& text) {
        m_editor->config().s3Allow = splitList(text);
        refreshProblems();
    });

    // --- Logins ---------------------------------------------------------------------------
    m_loginsPage = new QWidget(m_tabs);
    auto* loginsLayout = new QVBoxLayout(m_loginsPage);
    auto* loginsIntro = new QLabel(
        assets::canStoreCredentials()
            ? tr("Your logins, saved on this computer and never in the configuration. A server or a web host uses the "
                 "one its Credential names; a server opened by its address uses the one named like the address. "
                 "Changes here apply at once, without Save.")
            : tr("There's no place to save logins here: no keyring was found. They come from the environment variables "
                 "USDCC_ASSETS_<ID>_USER, _PASSWORD and _TOKEN."),
        m_loginsPage);
    loginsIntro->setWordWrap(true);
    loginsLayout->addWidget(loginsIntro);
    m_logins = new QTableWidget(0, kLoginColumns, m_loginsPage);
    m_logins->setObjectName(QStringLiteral("assetServersLogins"));
    m_logins->setHorizontalHeaderLabels({tr("Credential"), tr("Kind"), tr("User"), tr("Status"), tr("Used by")});
    m_logins->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_logins->horizontalHeader()->setSectionResizeMode(kLoginUses, QHeaderView::Stretch);
    m_logins->verticalHeader()->hide();
    m_logins->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_logins->setSelectionMode(QAbstractItemView::SingleSelection);
    m_logins->setEditTriggers(QAbstractItemView::NoEditTriggers);
    loginsLayout->addWidget(m_logins, 1);
    auto* loginButtons = new QHBoxLayout();
    m_addLogin = new QPushButton(tr("Add Login..."), m_loginsPage);
    m_addLogin->setObjectName(QStringLiteral("assetServersAddLogin"));
    m_addLogin->setEnabled(assets::canStoreCredentials());
    m_changeLogin = new QPushButton(tr("Change..."), m_loginsPage);
    m_changeLogin->setObjectName(QStringLiteral("assetServersChangeLogin"));
    m_forgetLogin = new QPushButton(tr("Forget..."), m_loginsPage);
    m_forgetLogin->setObjectName(QStringLiteral("assetServersForgetLogin"));
    loginButtons->addWidget(m_addLogin);
    loginButtons->addWidget(m_changeLogin);
    loginButtons->addWidget(m_forgetLogin);
    loginButtons->addStretch(1);
    loginsLayout->addLayout(loginButtons);
    m_tabs->addTab(m_loginsPage, tr("Logins"));

    connect(m_addLogin, &QPushButton::clicked, this, [this]() { changeLogin(QString()); });
    connect(m_changeLogin, &QPushButton::clicked, this, [this]() { changeLogin(selectedLogin()); });
    connect(m_logins, &QTableWidget::cellDoubleClicked, this, [this]() {
        if (m_changeLogin->isEnabled()) changeLogin(selectedLogin());
    });
    connect(m_forgetLogin, &QPushButton::clicked, this, [this]() {
        const assets::Config all = m_personal->merged();
        if (forgetAssetLogin(this, selectedLogin(), &all)) refreshLogins();
    });
    connect(m_logins, &QTableWidget::itemSelectionChanged, this, [this]() {
        const int row = m_logins->currentRow();
        QTableWidgetItem* item = row < 0 ? nullptr : m_logins->item(row, kLoginId);
        const bool can = item && assets::canStoreCredentials() && !assets::isAwsCredential(item->text().toStdString());
        const bool saved = can && item->data(Qt::UserRole).toBool();
        m_changeLogin->setEnabled(can);
        m_changeLogin->setText(can && !saved ? tr("Log In...") : tr("Change..."));
        m_forgetLogin->setEnabled(saved);
    });

    // --- Bottom ---------------------------------------------------------------------------
    m_problems = new QLabel(this);
    m_problems->setObjectName(QStringLiteral("assetServersProblems"));
    m_problems->setWordWrap(true);
    m_problems->setStyleSheet(QStringLiteral("color: %1;").arg(usdcc::ui::theme::color(usdcc::ui::theme::Token::Error).name()));
    layout->addWidget(m_problems);

    auto* bottom = new QHBoxLayout();
    bottom->addWidget(new QLabel(tr("Default environment:"), this));
    m_defaultEnvironment = new QComboBox(this);
    m_defaultEnvironment->setObjectName(QStringLiteral("assetServersDefaultEnvironment"));
    m_defaultEnvironment->setToolTip(tr(
        "The configuration's choice. Settings > Assets > Environment can still choose "
        "another for you."));
    bottom->addWidget(m_defaultEnvironment);
    bottom->addStretch(1);
    m_saveCopy = new QPushButton(tr("Save a Copy as Mine"), this);
    m_saveCopy->setObjectName(QStringLiteral("assetServersSaveCopy"));
    m_reload = new QPushButton(tr("Reload"), this);
    m_save = new QPushButton(tr("Save"), this);
    m_save->setObjectName(QStringLiteral("assetServersSave"));
    m_save->setDefault(true);
    auto* close = new QPushButton(tr("Close"), this);
    bottom->addWidget(m_saveCopy);
    bottom->addWidget(m_reload);
    bottom->addWidget(m_save);
    bottom->addWidget(close);
    layout->addLayout(bottom);

    connect(m_defaultEnvironment, &QComboBox::currentIndexChanged, this, [this]() {
        if (m_refreshing) return;
        m_personal->config().environment = m_defaultEnvironment->currentData().toString().toStdString();
        refreshProblems();
    });
    connect(m_save, &QPushButton::clicked, this, [this]() { save(); });
    connect(m_saveCopy, &QPushButton::clicked, this, [this]() { saveCopyAsMine(); });
    connect(m_reload, &QPushButton::clicked, this, [this]() {
        if (m_personal->modified() &&
            QMessageBox::question(this, windowTitle(), tr("Drop the changes made here and read the file again?")) !=
                QMessageBox::Yes) {
            return;
        }
        m_personal->reload();
        viewSource(QString());
    });
    connect(close, &QPushButton::clicked, this, [this]() {
        if (m_personal->modified() && m_personal->writable()) {
            const auto answer = QMessageBox::question(this, windowTitle(), tr("Save the changes made here?"),
                                                      QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
            if (answer == QMessageBox::Cancel) return;
            if (answer == QMessageBox::Save && !save()) return;
        }
        accept();
    });
}

void AssetServersDialog::report(const QString& error) { QMessageBox::warning(this, windowTitle(), error); }

void AssetServersDialog::refreshAll() {
    const bool personal = m_editor == m_personal.get();
    m_fileLabel->setText(personal ? QDir::toNativeSeparators(qs(assets::toUtf8(m_editor->file()))) : m_viewedWhere);
    // A studio's file (USDCC_ASSETS_CONFIG) or one this user can't write: shown, Test and
    // Login working, and a copy of it can become this user's own.
    const bool personalReadOnly = !m_personal->writable();
    m_readOnly = !personal || personalReadOnly;
    const bool fromStudio = !PXR_NS::TfGetenv("USDCC_ASSETS_CONFIG").empty();
    QStringList notes;
    if (!personal) {
        notes << tr("The source %1, read-only: its servers, environments and logins are named %1/... where you use "
                    "them. Copy to Mine makes one of yours from what's selected.")
                     .arg(m_viewedAlias);
    }
    bool fetched = false;
    for (const assets::LoadedSource& source : m_personal->sources()) {
        if (personal || qs(source.entry.alias) != m_viewedAlias) continue;
        fetched = !source.entry.url.empty();
        if (!source.problem.empty()) {
            notes << tr("It isn't used: %1.").arg(qs(source.problem));
        } else if (fetched) {
            notes << tr("Checked %1, changed %2.").arg(agoText(source.checked), agoText(source.changed));
            if (!source.fetchProblem.empty()) {
                notes << tr("The last check failed, so this copy is used: %1.").arg(qs(source.fetchProblem));
            }
        }
    }
    m_sourceLogin->setVisible(fetched);
    m_sourceLogin->setEnabled(assets::canStoreCredentials());
    if (!m_editor->loadProblem().empty()) {
        notes << tr("The file can't be read as it is, so it can't be edited here until it's fixed in a text "
                    "editor:\n%1")
                     .arg(qs(m_editor->loadProblem()));
    }
    if (personal && personalReadOnly) {
        notes << tr("This file can't be written here%1. Test and Login work; Save a Copy as Mine writes it as your "
                    "own assets.json.")
                     .arg(fromStudio ? tr(" (it comes from USDCC_ASSETS_CONFIG)") : QString());
        if (fromStudio) notes << tr("While USDCC_ASSETS_CONFIG is set, it still wins over your own copy.");
    } else if (fromStudio && personal) {
        notes << tr("This file comes from USDCC_ASSETS_CONFIG.");
    }
    m_notice->setText(notes.join(QStringLiteral("\n")));
    m_notice->setVisible(!notes.isEmpty());
    m_saveCopy->setVisible(personalReadOnly);
    m_copyToPersonal->setEnabled(!personal && !personalReadOnly);
    refreshSources();
    refreshServers();
    refreshEnvironments();
    refreshWebHosts();
    refreshDefaultEnvironment();
    setEditable(!m_readOnly && m_editor->loadProblem().empty());
    refreshProblems();
}

void AssetServersDialog::setEditable(bool editable) {
    const QAbstractItemView::EditTriggers triggers =
        editable ? QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed |
                       QAbstractItemView::SelectedClicked
                 : QAbstractItemView::NoEditTriggers;
    m_servers->setEditTriggers(triggers);
    m_webHosts->setEditTriggers(triggers);
    for (QWidget* widget : std::initializer_list<QWidget*>{
             m_addServer, m_addFromServer, m_removeServer, m_addMirror, m_removeMirror, m_optionForm, m_addOption, m_removeOption,
             m_addEnvironment, m_duplicateEnvironment, m_renameEnvironment, m_removeEnvironment, m_addName,
             m_removeName, m_stackServer, m_addToStack, m_removeFromStack, m_addWebHost, m_removeWebHost, m_httpAllow,
             m_s3Allow, m_defaultEnvironment, m_extends, m_addExtends, m_removeExtends}) {
        widget->setEnabled(editable);
    }
    m_stack->setDragDropMode(editable ? QAbstractItemView::InternalMove : QAbstractItemView::NoDragDrop);
    for (int row = 0; row < m_servers->rowCount(); ++row) {
        if (QWidget* protocol = m_servers->cellWidget(row, kProtocol)) protocol->setEnabled(editable);
    }
    m_otherOptions->setEditTriggers(triggers);
    m_editable = editable;
    m_servers->setProperty("usdccEditable", editable);
}

void AssetServersDialog::refreshServers() {
    const QString selected = selectedServer();
    const RefreshGuard guard(m_refreshing);
    m_servers->setRowCount(0);
    const bool editable = m_servers->property("usdccEditable").isValid() ? m_servers->property("usdccEditable").toBool()
                                                                         : true;
    for (const auto& [id, endpoint] : m_editor->config().endpoints) {
        const int row = m_servers->rowCount();
        m_servers->insertRow(row);
        QTableWidgetItem* idItem = textItem(qs(id));
        idItem->setData(Qt::UserRole, qs(id));
        m_servers->setItem(row, kId, idItem);
        auto* protocol = new QComboBox(m_servers);
        protocol->addItems(serverProtocols(qs(endpoint.scheme)));
        protocol->setCurrentText(qs(endpoint.scheme));
        protocol->setEnabled(editable);
        const QString rowId = qs(id);
        connect(protocol, &QComboBox::currentTextChanged, this, [this, rowId](const QString& scheme) {
            if (m_refreshing) return;
            auto found = m_editor->config().endpoints.find(rowId.toStdString());
            if (found == m_editor->config().endpoints.end()) return;
            found->second.scheme = scheme.toStdString();
            refreshServerDetails();
            refreshProblems();
        });
        m_servers->setCellWidget(row, kProtocol, protocol);
        m_servers->setItem(row, kUrl, textItem(qs(endpoint.url)));
        m_servers->setItem(row, kCredential, textItem(qs(endpoint.credential)));
        m_servers->setItem(row, kLogin, fixedItem(QString()));
        m_servers->setItem(row, kReadOnly, flagItem(endpoint.readOnly));
        m_servers->setItem(row, kOptional, flagItem(endpoint.optional));
    }
    if (!selected.isEmpty()) selectServer(selected);
    if (m_servers->currentRow() < 0 && m_servers->rowCount() > 0) m_servers->selectRow(0);
    refreshServerDetails();
}

void AssetServersDialog::serverCellChanged(int row, int column) {
    if (m_refreshing) return;
    QTableWidgetItem* idItem = m_servers->item(row, kId);
    if (!idItem) return;
    const std::string id = idItem->data(Qt::UserRole).toString().toStdString();
    if (column == kId) {
        const std::string newId = idItem->text().trimmed().toStdString();
        const std::string why = m_editor->renameServer(id, newId);
        if (!why.empty()) {
            const RefreshGuard guard(m_refreshing);
            idItem->setText(qs(id));
            return report(qs(why));
        }
        const RefreshGuard guard(m_refreshing);
        idItem->setData(Qt::UserRole, qs(newId));
        // The protocol box's connection names the old id: rows are made again, once the
        // table is done with the item that changed.
        const QString renamed = qs(newId);
        QMetaObject::invokeMethod(
            this,
            [this, renamed]() {
                refreshServers();
                selectServer(renamed);
                refreshEnvironments();
                refreshProblems();
            },
            Qt::QueuedConnection);
        return;
    }
    auto found = m_editor->config().endpoints.find(id);
    if (found == m_editor->config().endpoints.end()) return;
    assets::Endpoint& endpoint = found->second;
    QTableWidgetItem* item = m_servers->item(row, column);
    switch (column) {
        case kUrl: {
            std::string url = item->text().trimmed().toStdString();
            while (url.size() > 1 && url.back() == '/') url.pop_back();
            endpoint.url = url;
            break;
        }
        case kCredential:
            endpoint.credential = item->text().trimmed().toStdString();
            refreshServerDetails();
            break;
        case kReadOnly: endpoint.readOnly = item->checkState() == Qt::Checked; break;
        case kOptional: endpoint.optional = item->checkState() == Qt::Checked; break;
        default: break;
    }
    refreshProblems();
}

void AssetServersDialog::refreshServerDetails() {
    const RefreshGuard guard(m_refreshing);
    const auto found = m_editor->config().endpoints.find(selectedServer().toStdString());
    const bool any = found != m_editor->config().endpoints.end();
    m_mirrors->clear();
    if (any) {
        for (const std::string& mirror : found->second.mirrors) m_mirrors->addItem(qs(mirror));
    }
    refreshOptions(any ? &found->second : nullptr);
    m_test->setEnabled(any);
    m_login->setEnabled(any && assets::canStoreCredentials() && !found->second.credential.empty() &&
                        !assets::isAwsCredential(found->second.credential));
}

void AssetServersDialog::setOption(const std::string& key, const std::string& value) {
    if (m_refreshing) return;
    auto found = m_editor->config().endpoints.find(selectedServer().toStdString());
    if (found == m_editor->config().endpoints.end()) return;
    if (value.empty()) {
        found->second.options.erase(key);
    } else {
        found->second.options[key] = value;
    }
    refreshProblems();
}

void AssetServersDialog::refreshOptions(const assets::Endpoint* endpoint) {
    // Rebuilt rather than updated: the fields are the selected server's protocol's.
    // Taken out at once, so a search for a field finds the new one; deleted later, as this may run
    // from one of its own fields' signals.
    m_optionForm->hide();
    m_optionForm->setParent(nullptr);
    m_optionForm->deleteLater();
    m_optionForm = new QWidget(m_optionFields);
    m_optionForm->setObjectName(QStringLiteral("assetServersOptionFields"));
    m_optionForm->setEnabled(m_editable);
    static_cast<QVBoxLayout*>(m_optionFields->layout())->insertWidget(1, m_optionForm);
    auto* form = new QFormLayout(m_optionForm);
    form->setContentsMargins(0, 0, 0, 0);
    m_otherOptions->setRowCount(0);
    m_optionFields->setVisible(endpoint != nullptr);
    if (!endpoint) return;

    const std::shared_ptr<assets::Transport> transport = assets::transportFor(endpoint->scheme);
    const std::vector<assets::OptionField> fields = transport ? transport->optionFields() : std::vector<assets::OptionField>{};
    const QString hint = transport ? qs(transport->urlHint()) : QString();
    m_urlHint->setText(hint);
    m_urlHint->setVisible(!hint.isEmpty());

    const auto valueOf = [endpoint](const std::string& key) {
        const auto found = endpoint->options.find(key);
        return found == endpoint->options.end() ? std::string() : found->second;
    };
    std::set<std::string> named;
    for (const assets::OptionField& field : fields) {
        named.insert(field.key);
        const QString name = QStringLiteral("assetServersOption.") + qs(field.key);
        const QString tip = qs(field.tip);
        const std::string key = field.key;
        const std::string value = valueOf(key);
        switch (field.type) {
            case assets::OptionField::Type::Flag: {
                auto* box = new QCheckBox(qs(field.label), m_optionForm);
                box->setObjectName(name);
                box->setToolTip(tip);
                const bool byDefault = field.defaultValue == "true";
                box->setChecked(value.empty() ? byDefault : value == "true");
                // Written only when it differs from what the protocol does without it.
                connect(box, &QCheckBox::toggled, this, [this, key, byDefault](bool on) {
                    setOption(key, on == byDefault ? std::string() : (on ? "true" : "false"));
                });
                form->addRow(box);
                break;
            }
            case assets::OptionField::Type::Choice: {
                auto* combo = new QComboBox(m_optionForm);
                combo->setObjectName(name);
                combo->setToolTip(tip);
                combo->addItem(field.defaultValue.empty() ? tr("(default)")
                                                          : tr("(default: %1)").arg(qs(field.defaultValue)),
                               QString());
                for (const std::string& choice : field.choices) combo->addItem(qs(choice), qs(choice));
                // A value the protocol no longer offers stays, as it is.
                if (!value.empty() && combo->findData(qs(value)) < 0) combo->addItem(qs(value), qs(value));
                combo->setCurrentIndex(std::max(0, combo->findData(qs(value))));
                connect(combo, &QComboBox::currentIndexChanged, this, [this, key, combo](int index) {
                    setOption(key, combo->itemData(index).toString().toStdString());
                });
                form->addRow(qs(field.label) + QStringLiteral(":"), combo);
                break;
            }
            case assets::OptionField::Type::Text:
            case assets::OptionField::Type::Number: {
                auto* line = new QLineEdit(qs(value), m_optionForm);
                line->setObjectName(name);
                line->setToolTip(tip);
                line->setPlaceholderText(qs(field.defaultValue));
                if (field.type == assets::OptionField::Type::Number) {
                    line->setValidator(new QRegularExpressionValidator(
                        QRegularExpression(QStringLiteral("-?[0-9]*\\.?[0-9]*")), line));
                }
                connect(line, &QLineEdit::textEdited, this,
                        [this, key](const QString& text) { setOption(key, text.trimmed().toStdString()); });
                form->addRow(qs(field.label) + QStringLiteral(":"), line);
                break;
            }
        }
    }
    for (const auto& [key, value] : endpoint->options) {
        if (named.count(key) != 0) continue;
        const int row = m_otherOptions->rowCount();
        m_otherOptions->insertRow(row);
        auto* keyItem = textItem(qs(key));
        keyItem->setData(Qt::UserRole, qs(key));  // the key as stored, for a rename
        m_otherOptions->setItem(row, 0, keyItem);
        m_otherOptions->setItem(row, 1, textItem(qs(value)));
    }
}

void AssetServersDialog::otherOptionChanged(int row, int column) {
    if (m_refreshing) return;
    auto found = m_editor->config().endpoints.find(selectedServer().toStdString());
    if (found == m_editor->config().endpoints.end()) return;
    auto& options = found->second.options;
    const QString was = m_otherOptions->item(row, 0)->data(Qt::UserRole).toString();
    const std::string key = m_otherOptions->item(row, 0)->text().trimmed().toStdString();
    const std::string value = m_otherOptions->item(row, 1) ? m_otherOptions->item(row, 1)->text().toStdString() : "";
    if (column == 0 && key != was.toStdString()) {
        // A rename onto a key already set, or to nothing, is undone.
        if (key.empty() || options.count(key) != 0) {
            const RefreshGuard guard(m_refreshing);
            m_otherOptions->item(row, 0)->setText(was);
            return;
        }
        options.erase(was.toStdString());
        m_otherOptions->item(row, 0)->setData(Qt::UserRole, qs(key));
    }
    options[key] = value;
    // A key a field names moves to its field.
    QTimer::singleShot(0, this, [this]() { refreshServerDetails(); });
    refreshProblems();
}

void AssetServersDialog::refreshEnvironments() {
    const QString selected = selectedEnvironment();
    const RefreshGuard guard(m_refreshing);
    m_environments->clear();
    for (const auto& [environment, schemes] : m_editor->config().environments) {
        auto* item = new QListWidgetItem(qs(environment), m_environments);
        if (m_editor->config().isMixed(environment)) item->setToolTip(tr("Mixed: it has other sources' names"));
    }
    if (!selected.isEmpty()) selectEnvironment(selected);
    if (m_environments->currentRow() < 0 && m_environments->count() > 0) m_environments->setCurrentRow(0);
    refreshNames();
    refreshExtends();
}

void AssetServersDialog::refreshNames() {
    std::string scheme, name;
    const bool had = selectedName(&scheme, &name);
    const RefreshGuard guard(m_refreshing);
    m_names->clear();
    refreshExtends();
    const auto found = m_editor->config().environments.find(selectedEnvironment().toStdString());
    if (found != m_editor->config().environments.end()) {
        for (const auto& [ofScheme, names] : found->second) {
            for (const auto& [ofName, servers] : names) {
                auto* item = new QTreeWidgetItem(m_names, {qs(ofScheme) + QStringLiteral("://") + qs(ofName)});
                item->setData(0, Qt::UserRole, qs(ofScheme));
                item->setData(0, Qt::UserRole + 1, qs(ofName));
            }
        }
    }
    if (had) selectName(qs(scheme), qs(name));
    if (!m_names->currentItem() && m_names->topLevelItemCount() > 0) m_names->setCurrentItem(m_names->topLevelItem(0));
    refreshStack();
}

void AssetServersDialog::refreshStack() {
    const RefreshGuard guard(m_refreshing);
    m_stack->clear();
    m_stackServer->clear();
    std::string scheme, name;
    if (selectedName(&scheme, &name)) {
        const auto& names = m_editor->config().environments[selectedEnvironment().toStdString()][scheme];
        const auto found = names.find(name);
        if (found != names.end()) {
            for (const std::string& server : found->second) {
                auto* item = new QListWidgetItem(qs(server), m_stack);
                const assets::Config servers = viewedServers();
                const auto endpoint = servers.endpoints.find(server);
                if (endpoint != servers.endpoints.end()) {
                    item->setToolTip(qs(endpoint->second.url) +
                                     (endpoint->second.readOnly ? tr(" (read-only)") : QString()));
                }
            }
            // Only servers of the name's protocol, and not those in it already (§4).
            for (const auto& [id, endpoint] : viewedServers().endpoints) {
                if (endpoint.scheme != scheme) continue;
                if (std::find(found->second.begin(), found->second.end(), id) != found->second.end()) continue;
                m_stackServer->addItem(qs(id));
            }
        }
    }
}

void AssetServersDialog::applyStackOrder() {
    if (m_refreshing) return;
    std::string scheme, name;
    if (!selectedName(&scheme, &name)) return;
    std::vector<std::string> servers;
    for (int row = 0; row < m_stack->count(); ++row) servers.push_back(m_stack->item(row)->text().toStdString());
    const std::string why = m_editor->setStack(selectedEnvironment().toStdString(), scheme, name, servers);
    if (!why.empty()) report(qs(why));
    refreshStack();
    refreshProblems();
}

void AssetServersDialog::refreshWebHosts() {
    const RefreshGuard guard(m_refreshing);
    m_webHosts->setRowCount(0);
    for (const auto& [host, entry] : m_editor->config().httpHosts) {
        const int row = m_webHosts->rowCount();
        m_webHosts->insertRow(row);
        QTableWidgetItem* hostItem = textItem(qs(host));
        hostItem->setData(Qt::UserRole, qs(host));
        m_webHosts->setItem(row, kHost, hostItem);
        m_webHosts->setItem(row, kHostCredential, textItem(qs(entry.credential)));
        m_webHosts->setItem(row, kInsecure, flagItem(entry.insecure));
    }
    m_httpAllow->setText(joinList(m_editor->config().httpAllow));
    m_s3Allow->setText(joinList(m_editor->config().s3Allow));
}

void AssetServersDialog::webHostCellChanged(int row, int column) {
    if (m_refreshing) return;
    QTableWidgetItem* hostItem = m_webHosts->item(row, kHost);
    if (!hostItem) return;
    auto& hosts = m_editor->config().httpHosts;
    const std::string host = hostItem->data(Qt::UserRole).toString().toStdString();
    if (column == kHost) {
        const std::string renamed = hostItem->text().trimmed().toStdString();
        if (renamed.empty() || (renamed != host && hosts.count(renamed))) {
            refreshWebHosts();
            return;
        }
        assets::HttpHost entry = hosts[host];
        hosts.erase(host);
        hosts[renamed] = entry;
        refreshWebHosts();
    } else if (column == kHostCredential) {
        hosts[host].credential = m_webHosts->item(row, column)->text().trimmed().toStdString();
    } else if (column == kInsecure) {
        hosts[host].insecure = m_webHosts->item(row, column)->checkState() == Qt::Checked;
    }
    refreshProblems();
}

QString AssetServersDialog::selectedLogin() const {
    const int row = m_logins->currentRow();
    return row < 0 || !m_logins->item(row, kLoginId) ? QString() : m_logins->item(row, kLoginId)->text();
}

void AssetServersDialog::changeLogin(const QString& credential, const QString& scheme) {
    const assets::Config all = m_personal->merged();
    if (!showAssetLoginDialog(this, credential, scheme, &all)) {
        // The form can forget one too.
        refreshLogins();
        return;
    }
    // Whatever was refused was refused with the login before.
    m_refused.clear();
    refreshLogins();
}

void AssetServersDialog::showLogins(const QString& credential) {
    m_tabs->setCurrentWidget(m_loginsPage);
    for (int row = 0; row < m_logins->rowCount(); ++row) {
        if (m_logins->item(row, kLoginId)->text() == credential) m_logins->selectRow(row);
    }
}

void AssetServersDialog::refreshLogins() {
    const std::vector<assets::KnownLogin> logins = assets::knownLogins(m_personal->merged());
    const QString selected = selectedLogin();
    {
        const RefreshGuard guard(m_refreshing);
        m_logins->clearSelection();
        m_logins->setRowCount(0);
        for (const assets::KnownLogin& login : logins) {
            const int row = m_logins->rowCount();
            m_logins->insertRow(row);
            QTableWidgetItem* idItem = fixedItem(qs(login.id));
            idItem->setData(Qt::UserRole, login.saved);
            m_logins->setItem(row, kLoginId, idItem);
            m_logins->setItem(row, kLoginKind,
                              fixedItem(login.aws            ? tr("AWS")
                                        : login.s3           ? tr("S3 key")
                                        : !login.saved       ? QString()
                                        : login.user.empty() ? tr("Token")
                                                             : tr("Password")));
            m_logins->setItem(row, kLoginUser, fixedItem(qs(login.user)));
            QTableWidgetItem* status = fixedItem(login.aws         ? tr("From AWS's own files")
                                                 : login.saved     ? tr("Saved")
                                                 : login.variables ? tr("From environment variables")
                                                                   : tr("No login"));
            if (login.variables && !login.aws) {
                status->setToolTip(tr("Environment variables: %1_USER, _PASSWORD or _TOKEN. A saved login wins over them.")
                                       .arg(qs(assets::credentialVariablePrefix(login.id))));
            }
            m_logins->setItem(row, kLoginStatus, status);
            QStringList uses;
            for (const std::string& use : login.uses) uses << qs(use);
            QTableWidgetItem* usesItem =
                fixedItem(uses.isEmpty() ? tr("Nothing configured") : uses.join(QStringLiteral(", ")));
            usesItem->setToolTip(uses.isEmpty() ? tr("Only a server opened by the address '%1' would use it.").arg(qs(login.id))
                                                : uses.join(QStringLiteral("\n")));
            m_logins->setItem(row, kLoginUses, usesItem);
            if (idItem->text() == selected) m_logins->selectRow(row);
        }
        if (m_logins->currentRow() < 0 && m_logins->rowCount() > 0) m_logins->selectRow(0);
    }
    if (m_logins->rowCount() == 0) {
        m_changeLogin->setEnabled(false);
        m_forgetLogin->setEnabled(false);
    }

    // The servers' own column.
    const RefreshGuard guard(m_refreshing);
    for (int row = 0; row < m_servers->rowCount(); ++row) {
        QTableWidgetItem* item = m_servers->item(row, kLogin);
        if (!item) continue;
        const std::string id = m_servers->item(row, kId)->data(Qt::UserRole).toString().toStdString();
        const auto endpoint = m_editor->config().endpoints.find(id);
        if (endpoint == m_editor->config().endpoints.end()) continue;
        const std::string credential = storedCredentialId(endpoint->second.credential);
        const auto login = std::find_if(logins.begin(), logins.end(),
                                        [&credential](const assets::KnownLogin& each) { return each.id == credential; });
        const auto refused = m_refused.find(id);
        QString text;
        if (refused != m_refused.end() && refused->second == credential) {
            text = tr("Refused");
        } else if (credential.empty() || login == logins.end()) {
            text = QString();
        } else {
            text = login->aws ? tr("AWS") : login->saved   ? tr("Saved")
                                        : login->variables ? tr("Variables")
                                                           : tr("No login");
        }
        item->setText(text);
    }
}

void AssetServersDialog::refreshDefaultEnvironment() {
    const RefreshGuard guard(m_refreshing);
    m_defaultEnvironment->clear();
    m_defaultEnvironment->addItem(tr("(none)"), QString());
    // The personal file's: its own environments and its sources'.
    for (const auto& [environment, schemes] : m_personal->merged().environments) {
        m_defaultEnvironment->addItem(qs(environment), qs(environment));
    }
    const std::string chosen = m_personal->config().environment;
    const int index = m_defaultEnvironment->findData(qs(chosen));
    // One the configuration names but doesn't have stays chosen, as a problem to fix.
    if (index < 0 && !chosen.empty()) {
        m_defaultEnvironment->addItem(qs(chosen), qs(chosen));
        m_defaultEnvironment->setCurrentIndex(m_defaultEnvironment->count() - 1);
    } else {
        m_defaultEnvironment->setCurrentIndex(std::max(0, index));
    }
}

void AssetServersDialog::refreshOwnNames() {
    // A source's servers are names in its own environments, not in yours.
    const bool personal = m_editor == m_personal.get();
    m_ownNames->setVisible(personal);
    if (!personal) return;
    const assets::Config& config = m_personal->config();
    // The names the default environment gives a stack of its own: there, the id means that.
    const auto chosen = config.environments.find(config.environment);
    const auto stacked = [&](const std::string& scheme, const std::string& id) {
        if (chosen == config.environments.end()) return false;
        const auto ofScheme = chosen->second.find(scheme);
        return ofScheme != chosen->second.end() && ofScheme->second.count(id) > 0;
    };
    const auto listed = [](const QStringList& all) {
        constexpr int kShown = 4;
        const int more = static_cast<int>(all.size()) - kShown;
        return all.mid(0, kShown).join(QStringLiteral(", ")) + (more > 0 ? tr(" and %1 more").arg(more) : QString());
    };
    QStringList paths;
    QStringList stacks;
    QStringList unnamed;
    for (const auto& [id, endpoint] : config.endpoints) {
        if (!assets::isValidName(id)) {
            unnamed << qs(id);
        } else if (stacked(endpoint.scheme, id)) {
            stacks << qs(endpoint.scheme + "://" + id + "/");
        } else {
            paths << qs(endpoint.scheme + "://" + id + "/");
        }
    }
    QStringList lines;
    if (paths.isEmpty() && stacks.isEmpty()) {
        lines << tr("A server is opened by its id, as webdav://nas/: it needs no environment.");
    } else if (!paths.isEmpty()) {
        lines << tr("Each server is opened by its id, in any environment of yours or none: %1.").arg(listed(paths));
    }
    if (!stacks.isEmpty()) {
        lines << tr("In the default environment, %1, %2 is the stack that environment gives the name (Environments).")
                     .arg(qs(config.environment), listed(stacks));
    }
    if (!unnamed.isEmpty()) {
        lines << tr("Not %1: an id in a path is lowercase letters, digits, '-', '_' and '.'.")
                     .arg(unnamed.join(QStringLiteral(", ")));
    }
    m_ownNames->setText(lines.join(QLatin1Char('\n')));
}

void AssetServersDialog::refreshProblems() {
    // Any change may be to a server's id or protocol, or to the default environment.
    refreshOwnNames();
    // Any change may be to a credential, or to what uses one.
    refreshLogins();
    // The personal file's, which keep it from being saved; a source's are at its row.
    const std::vector<std::string> problems = m_personal->problems();
    QStringList lines;
    for (const std::string& problem : problems) lines << qs(problem);
    m_problems->setText(lines.join(QStringLiteral("\n")));
    m_problems->setVisible(!lines.isEmpty());
    // Each problem at its row: a server whose id it names.
    for (int row = 0; row < m_servers->rowCount(); ++row) {
        QTableWidgetItem* idItem = m_servers->item(row, kId);
        if (!idItem) continue;
        const std::string quoted = "'" + idItem->data(Qt::UserRole).toString().toStdString() + "'";
        QStringList mine;
        for (const std::string& problem : problems) {
            if (problem.find("endpoint " + quoted) != std::string::npos) mine << qs(problem);
        }
        const RefreshGuard guard(m_refreshing);
        for (int column = 0; column < kServerColumns; ++column) {
            QTableWidgetItem* item = m_servers->item(row, column);
            if (!item) continue;
            item->setBackground(mine.isEmpty() ? QBrush() : QBrush(usdcc::ui::theme::color(usdcc::ui::theme::Token::Error, 70)));
            item->setToolTip(mine.join(QStringLiteral("\n")));
        }
    }
    for (int row = 0; row < m_environments->count(); ++row) {
        QListWidgetItem* item = m_environments->item(row);
        const std::string quoted = "environment '" + item->text().toStdString() + "'";
        QStringList mine;
        for (const std::string& problem : problems) {
            if (problem.find(quoted) != std::string::npos) mine << qs(problem);
        }
        item->setBackground(mine.isEmpty() ? QBrush() : QBrush(usdcc::ui::theme::color(usdcc::ui::theme::Token::Error, 70)));
        item->setToolTip(mine.join(QStringLiteral("\n")));
    }
    const bool canSave = m_personal->writable() && m_personal->loadProblem().empty();
    m_save->setEnabled(canSave && problems.empty() && m_personal->modified());
    m_saveCopy->setEnabled(problems.empty() && m_personal->loadProblem().empty());
}

QStringList AssetServersDialog::problems() const {
    return m_problems->text().isEmpty() ? QStringList() : m_problems->text().split(QLatin1Char('\n'));
}

QString AssetServersDialog::testResult() const { return m_testResult->text(); }

QString AssetServersDialog::selectedServer() const {
    const int row = m_servers->currentRow();
    if (row < 0 || !m_servers->item(row, kId)) return QString();
    return m_servers->item(row, kId)->data(Qt::UserRole).toString();
}

QString AssetServersDialog::selectedEnvironment() const {
    QListWidgetItem* item = m_environments->currentItem();
    return item ? item->text() : QString();
}

bool AssetServersDialog::selectedName(std::string* scheme, std::string* name) const {
    QTreeWidgetItem* item = m_names->currentItem();
    if (!item) return false;
    *scheme = item->data(0, Qt::UserRole).toString().toStdString();
    *name = item->data(0, Qt::UserRole + 1).toString().toStdString();
    return true;
}

void AssetServersDialog::selectServer(const QString& id) {
    for (int row = 0; row < m_servers->rowCount(); ++row) {
        QTableWidgetItem* item = m_servers->item(row, kId);
        if (item && item->data(Qt::UserRole).toString() == id) {
            m_servers->setCurrentCell(row, kId);
            m_servers->selectRow(row);
            return;
        }
    }
}

void AssetServersDialog::selectEnvironment(const QString& environment) {
    const QList<QListWidgetItem*> found = m_environments->findItems(environment, Qt::MatchExactly);
    if (!found.isEmpty()) m_environments->setCurrentItem(found.front());
}

void AssetServersDialog::selectName(const QString& scheme, const QString& name) {
    for (int i = 0; i < m_names->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = m_names->topLevelItem(i);
        if (item->data(0, Qt::UserRole).toString() == scheme && item->data(0, Qt::UserRole + 1).toString() == name) {
            m_names->setCurrentItem(item);
            return;
        }
    }
}

QMenu* AssetServersDialog::serverMenu(const QString& id) {
    const auto found = m_editor->config().endpoints.find(id.toStdString());
    if (found == m_editor->config().endpoints.end()) return nullptr;
    auto* menu = new QMenu(this);
    menu->setObjectName(QStringLiteral("assetServersRowMenu"));
    menu->addAction(tr("Test"), this, [this, id]() { testServer(id); });
    // As it is here, edited but maybe not saved.
    addServerActions(menu, serverRowContext(found->second));
    return menu;
}

void AssetServersDialog::testServer(const QString& id) {
    if (!id.isEmpty()) selectServer(id);
    const auto found = m_editor->config().endpoints.find(selectedServer().toStdString());
    if (found == m_editor->config().endpoints.end()) return;
    // What the table says now, unsaved; a source's with its login's name in the store.
    assets::Endpoint endpoint = found->second;
    endpoint.credential = storedCredentialId(endpoint.credential);
    m_testResult->setText(tr("%1: asking %2...").arg(qs(endpoint.id), qs(endpoint.url)));
    usdcc::core::runOnWorker(
        this, {.category = "usdcc.assets", .what = "Testing the server", .ticket = m_tests.next()},
        [endpoint]() {
            assets::Cancel cancel;
            return assets::testEndpoint(endpoint, cancel);
        },
        [this, endpoint](const std::optional<assets::EndpointTest>& test) {
            if (!test) {
                m_testResult->setText(qs(endpoint.id + ": the test failed (the log says why)"));
                return;
            }
            m_testResult->setText(qs(test->summary));
            if (test->status == assets::Status::NotAllowed) m_refused[endpoint.id] = endpoint.credential;
            if (test->status == assets::Status::Ok || test->status == assets::Status::NotModified) m_refused.erase(endpoint.id);
            refreshLogins();
        });
}

void AssetServersDialog::addFromServer(const QString& scheme, const QString& url, const QString& credential,
                                       std::function<void(int added)> finished) {
    using Found = assets::Result<std::vector<assets::Endpoint>>;
    assets::Endpoint server;
    server.scheme = scheme.toStdString();
    server.url = url.trimmed().toStdString();
    server.credential = credential.trimmed().toStdString();
    m_testResult->setText(tr("Asking %1 what it holds...").arg(qs(server.url)));
    usdcc::core::runOnWorker(
        this, {.category = "usdcc.assets", .what = "Asking the server what it holds"},
        [server]() {
            const std::shared_ptr<assets::Transport> transport = assets::transportFor(server.scheme);
            if (!transport) return Found::failure(assets::Status::Error, "no protocol plugin is loaded for " + server.scheme + "://");
            assets::Cancel cancel;
            return transport->endpointsOf(server, cancel);
        },
        [this, server, finished = std::move(finished)](const std::optional<Found>& found) {
            const QString where = qs(server.url);
            if (!found || !found->ok()) {
                const std::string why = !found                   ? std::string("asking failed (the log says why)")
                                        : found->message.empty() ? assets::statusName(found->status)
                                                                 : found->message;
                m_testResult->setText(tr("%1: %2").arg(where, qs(why)));
                if (finished) finished(0);
                return;
            }
            // Into the personal file, whichever is shown. What's here already stays as it is:
            // a server of the same URL under any id, and an id that names another.
            std::map<std::string, assets::Endpoint>& servers = m_personal->config().endpoints;
            QStringList added, here, taken;
            for (const assets::Endpoint& endpoint : found->value) {
                const auto same = std::find_if(servers.begin(), servers.end(), [&endpoint](const auto& each) {
                    return each.second.scheme == endpoint.scheme && each.second.url == endpoint.url;
                });
                if (same != servers.end()) {
                    here << (same->first == endpoint.id ? qs(endpoint.id) : tr("%1 (as %2)").arg(qs(endpoint.id), qs(same->first)));
                } else if (servers.count(endpoint.id)) {
                    taken << qs(endpoint.id);
                } else if (const std::string why = m_personal->addServer(endpoint); !why.empty()) {
                    taken << tr("%1 (%2)").arg(qs(endpoint.id), qs(why));
                } else {
                    added << qs(endpoint.id);
                }
            }
            const QString comma = QStringLiteral(", ");
            QStringList said;
            if (found->value.empty()) said << tr("%1 holds nothing this login may read.").arg(where);
            if (!added.isEmpty()) said << tr("Added from %1: %2.").arg(where, added.join(comma));
            if (!here.isEmpty()) said << tr("Here already: %1.").arg(here.join(comma));
            if (!taken.isEmpty()) {
                said << tr("Not added, a server of that id is here with another URL: %1.").arg(taken.join(comma));
            }
            if (!added.isEmpty()) {
                refreshServers();
                if (m_editor == m_personal.get()) selectServer(added.front());
                refreshLogins();
                refreshProblems();
            }
            m_testResult->setText(said.join(QLatin1Char(' ')));
            if (finished) finished(int(added.size()));
        });
}

bool AssetServersDialog::save(bool overwriteChanged) {
    // The personal file, whichever is shown.
    if (!m_personal->writable() || !m_personal->loadProblem().empty()) return false;
    if (!overwriteChanged && m_personal->changedOnDisk()) {
        QMessageBox ask(QMessageBox::Question, windowTitle(),
                        tr("%1 changed on disk since it was read here: someone else, or a text editor.")
                            .arg(QDir::toNativeSeparators(qs(assets::toUtf8(m_personal->file())))),
                        QMessageBox::NoButton, this);
        QPushButton* overwrite = ask.addButton(tr("Overwrite It"), QMessageBox::DestructiveRole);
        QPushButton* reload = ask.addButton(tr("Reload It"), QMessageBox::AcceptRole);
        ask.addButton(QMessageBox::Cancel);
        ask.exec();
        if (ask.clickedButton() == reload) {
            m_personal->reload();
            viewSource(QString());
            return false;
        }
        if (ask.clickedButton() != overwrite) return false;
    }
    const assets::Config before = *assets::defaultConfig();
    const assets::Result<bool> written = m_personal->save(true);
    if (!written.ok()) {
        report(tr("It couldn't be saved: %1").arg(qs(written.message)));
        return false;
    }
    // The copies of what was removed, unless it was added again.
    for (const assets::SourceEntry& gone : m_removed) {
        const auto& kept = m_personal->config().sources;
        if (std::none_of(kept.begin(), kept.end(), [&](const assets::SourceEntry& entry) {
                return entry.alias == gone.alias && entry.url == gone.url;
            })) {
            assets::forgetSourceCopy(gone);
        }
    }
    m_removed.clear();
    // Applies at once, as RefreshContext does: read again, and what servers answered forgotten.
    assets::reloadDefaultConfig();
    // Open stages keep the servers they were opened with: their contexts hold the stacks.
    const std::map<std::string, std::string> was = environmentFingerprints(before);
    const std::map<std::string, std::string> now = environmentFingerprints(m_personal->merged());
    m_keptStages = 0;
    if (const StageManager* stages = stageManagerPointer()) {
        for (const StageRefPtr& stage : stages->stages()) {
            if (!stage) continue;
            const std::string environment = stageAssetEnvironment(stage->usdStage());
            if (environment.empty()) continue;
            const auto a = was.find(environment), b = now.find(environment);
            const std::string oldText = a == was.end() ? std::string() : a->second;
            const std::string newText = b == now.end() ? std::string() : b->second;
            if (oldText != newText) ++m_keptStages;
        }
    }
    QString message = tr("Saved.");
    if (m_keptStages > 0) {
        message += QStringLiteral(" ") + tr("%n open stage(s) in a changed environment keep the servers they were "
                                            "opened with; reopening them uses the new ones.",
                                            nullptr, m_keptStages);
    }
    m_problems->setVisible(false);
    m_testResult->setText(message);
    refreshProblems();
    assetConfigChanged()();
    Q_EMIT saved();
    return true;
}

bool AssetServersDialog::saveCopyAsMine(const std::filesystem::path& file) {
    const std::filesystem::path target = file.empty() ? assets::userDataFolder() / "assets.json" : file;
    if (std::filesystem::exists(target) &&
        QMessageBox::question(this, windowTitle(),
                              tr("%1 exists. Replace it with this configuration?")
                                  .arg(QDir::toNativeSeparators(qs(assets::toUtf8(target))))) != QMessageBox::Yes) {
        return false;
    }
    const assets::Result<bool> written = m_personal->saveAs(target);
    if (!written.ok()) {
        report(tr("It couldn't be saved: %1").arg(qs(written.message)));
        return false;
    }
    assets::reloadDefaultConfig();
    refreshAll();
    assetConfigChanged()();
    Q_EMIT saved();
    return true;
}

assets::Config AssetServersDialog::viewedServers() const {
    return m_editor == m_personal.get() ? m_personal->merged() : m_editor->config();
}

std::string AssetServersDialog::storedCredentialId(const std::string& credential) const {
    return assets::qualifiedCredential(m_viewedAlias.toStdString(), credential);
}

void AssetServersDialog::refreshSources() {
    const RefreshGuard guard(m_refreshing);
    m_sources->clear();
    auto* mine = new QListWidgetItem(tr("Mine"), m_sources);
    mine->setData(Qt::UserRole, QString());
    mine->setToolTip(QDir::toNativeSeparators(qs(assets::toUtf8(m_personal->file()))));
    for (const assets::LoadedSource& source : m_personal->sources()) {
        const QString alias = qs(source.entry.alias);
        auto* item = new QListWidgetItem(source.problem.empty() ? alias : alias + QStringLiteral("  !"), m_sources);
        item->setData(Qt::UserRole, alias);
        const QString where = source.entry.url.empty() ? QDir::toNativeSeparators(qs(assets::toUtf8(source.file)))
                                                       : qs(source.entry.url);
        item->setData(Qt::UserRole + 1, source.entry.studio);
        item->setToolTip(source.problem.empty() ? (source.entry.studio ? tr("%1, read-only, from a studio config").arg(where)
                                                                       : tr("%1, read-only").arg(where))
                                                : tr("%1 isn't used: %2").arg(where, qs(source.problem)));
        if (source.problem.empty() && !source.fetchProblem.empty()) {
            item->setToolTip(tr("%1, read-only. The last check failed, so its copy from %2 is used: %3")
                                 .arg(where, agoText(source.checked), qs(source.fetchProblem)));
        }
        if (!source.problem.empty()) item->setForeground(usdcc::ui::theme::color(usdcc::ui::theme::Token::Error));
    }
    for (int row = 0; row < m_sources->count(); ++row) {
        if (m_sources->item(row)->data(Qt::UserRole).toString() == m_viewedAlias) m_sources->setCurrentRow(row);
    }
    // A studio config's source isn't the user's to remove (docs/done/STUDIO_CONFIG.md §7).
    const QListWidgetItem* viewed = m_sources->currentItem();
    const bool fromStudioConfig = viewed && viewed->data(Qt::UserRole + 1).toBool();
    m_removeSource->setEnabled(!m_viewedAlias.isEmpty() && m_personal->writable() && !fromStudioConfig);
    m_addSource->setEnabled(m_personal->writable() && m_personal->loadProblem().empty());
}

void AssetServersDialog::refreshExtends() {
    const RefreshGuard guard(m_refreshing);
    m_extends->clear();
    const auto& extends = m_editor->config().extends;
    const auto found = extends.find(selectedEnvironment().toStdString());
    if (found != extends.end()) {
        for (const std::string& other : found->second) m_extends->addItem(qs(other));
    }
}

void AssetServersDialog::viewSource(const QString& alias) {
    m_viewedAlias.clear();
    m_viewed.reset();
    m_viewedWhere.clear();
    m_editor = m_personal.get();
    for (const assets::LoadedSource& source : m_personal->sources()) {
        if (qs(source.entry.alias) != alias || alias.isEmpty()) continue;
        m_viewed = std::make_unique<assets::ConfigEditor>(source.config);
        m_editor = m_viewed.get();
        m_viewedAlias = alias;
        m_viewedWhere = source.entry.url.empty() ? QDir::toNativeSeparators(qs(assets::toUtf8(source.file)))
                                                 : qs(source.entry.url);
    }
    m_refused.clear();
    refreshAll();
}

QString AssetServersDialog::freeAlias(const QString& wanted) {
    std::set<std::string> taken;
    for (const assets::SourceEntry& entry : m_personal->config().sources) taken.insert(entry.alias);
    QString alias = wanted;
    while (taken.count(alias.toStdString()) || !assets::isValidName(alias.toStdString())) {
        bool ok = false;
        alias = QInputDialog::getText(this, tr("Add a Configuration"),
                                      tr("The alias %1 is taken. Another (lowercase letters, digits, '-', '_' and '.'):")
                                          .arg(alias),
                                      QLineEdit::Normal, alias + QStringLiteral("-2"), &ok)
                    .trimmed();
        if (!ok) return QString();
    }
    return alias;
}

bool AssetServersDialog::confirmSource(const assets::Config& theirs, const QString& alias, const QString& where) {
    // What it brings, before it's trusted with its logins (docs/in-progress/ASSET_SOURCES.md §5).
    QStringList said;
    said << tr("Add %1 as the source %2? Its %n server(s) and environments are named %2/... where you use them, "
               "and it's read-only here.",
               nullptr, int(theirs.endpoints.size()))
                .arg(where, alias);
    QStringList hosts;
    for (const std::string& pattern : theirs.httpAllow) {
        if (pattern != "*") hosts << qs(pattern);
    }
    for (const std::string& pattern : theirs.s3Allow) {
        if (pattern != "*") hosts << tr("S3 %1").arg(qs(pattern));
    }
    if (!hosts.isEmpty()) said << tr("Stages may contact these too: %1.").arg(hosts.join(QStringLiteral(", ")));
    bool aws = false;
    for (const auto& [id, endpoint] : theirs.endpoints) aws = aws || assets::isAwsCredential(endpoint.credential);
    if (aws) said << tr("Some of its servers use your own AWS login.");
    QStringList kept;
    for (const assets::StoredCredential& stored : assets::storedCredentials()) {
        if (assets::aliasOf(stored.id) == alias.toStdString()) kept << qs(stored.id);
    }
    if (!kept.isEmpty()) {
        said << tr("Logins are saved for %1 already (%2), maybe for another configuration of that name: this one "
                   "gets them.")
                    .arg(alias, kept.join(QStringLiteral(", ")));
    }
    return confirm(said.join(QStringLiteral("\n\n")));
}

template <class T>
void AssetServersDialog::askServer(const QString& text, std::function<T()> work,
                                   std::function<void(std::optional<T> answer, bool cancelled)> done) {
    const auto cancelled = std::make_shared<bool>(false);
    m_askCancelled = cancelled;
    m_askingText->setText(text);
    m_asking->setVisible(true);
    m_sourcesPanel->setEnabled(false);
    usdcc::core::runOnWorker(this, {.category = "usdcc.assets", .what = "Asking the server"}, std::move(work),
                             [this, cancelled, done = std::move(done)](std::optional<T> answer) {
                                 if (!*cancelled) endAsking();
                                 done(std::move(answer), *cancelled);
                             });
}

void AssetServersDialog::endAsking() {
    m_askCancelled.reset();
    m_asking->setVisible(false);
    m_sourcesPanel->setEnabled(true);
}

void AssetServersDialog::cancelAsking() {
    if (m_askCancelled) *m_askCancelled = true;
    endAsking();
}

// A source added from a URL, between its steps: each fetch is on a worker, and the dialog
// is the user's meanwhile.
struct AssetServersDialog::AddFromUrl {
    assets::SourceEntry entry;    // as first fetched, under the provisional alias
    assets::SourceEntry renamed;  // under the alias its file suggests, when that's another
    QString host;
    QString provisional;
    QString loginId;
    bool loggedIn = false;
    bool hadLogin = false;
    std::function<void(bool added)> finished;
};

void AssetServersDialog::addSourceUrl(const QString& text, std::function<void(bool added)> finished) {
    auto add = std::make_shared<AddFromUrl>();
    add->finished = finished ? std::move(finished) : [](bool) {};
    add->entry.url = text.trimmed().toStdString();
    if (const std::string why = assets::badSourceUrl(add->entry.url); !why.empty()) {
        report(tr("%1 can't be added: %2.").arg(text.trimmed(), qs(why)));
        return add->finished(false);
    }
    // Until its file says what it suggests: made from the server's name.
    add->host = QUrl(text.trimmed()).host();
    assets::Config nameless;
    add->provisional = freeAlias(qs(assets::suggestedAlias(nameless, add->host.toStdString() + ".json")));
    if (add->provisional.isEmpty()) return add->finished(false);
    add->entry.alias = add->provisional.toStdString();
    add->loginId = qs(assets::sourceCredentialId(add->entry.alias));
    add->hadLogin = assets::storedCredential(add->loginId.toStdString()).has_value();
    // Without a login first: one saved under that alias may be another server's.
    fetchForAdd(add, add->entry, true);
}

void AssetServersDialog::fetchForAdd(const std::shared_ptr<AddFromUrl>& add, const assets::SourceEntry& from, bool anonymous) {
    const bool first = &from == &add->entry;
    askServer<assets::SourceRefresh>(
        tr("Asking %1...").arg(add->host),
        [from, anonymous]() { return assets::refreshSource(from, kRefreshTimeout, anonymous); },
        [this, add, first](std::optional<assets::SourceRefresh> answer, bool cancelled) {
            if (cancelled) {
                dropAdded(*add);  // what the fetch left
                return add->finished(false);
            }
            assets::SourceRefresh result = answer.value_or(assets::SourceRefresh());
            if (!answer) {
                result.what = assets::Refreshed::Failed;
                result.problem = "the request failed (the log says why)";
            }
            if (first) {
                fetchedForAdd(add, std::move(result));
            } else {
                fetchedRenamed(add, std::move(result));
            }
        });
}

void AssetServersDialog::dropAdded(const AddFromUrl& add) {
    assets::forgetSourceCopy(add.entry);
    if (add.loggedIn && !add.hadLogin) assets::forgetStoredCredential(assets::sourceCredentialId(add.entry.alias));
}

void AssetServersDialog::fetchedForAdd(const std::shared_ptr<AddFromUrl>& add, assets::SourceRefresh result) {
    if (result.what == assets::Refreshed::Failed && result.wantsLogin && askLogin(add->loginId)) {
        add->loggedIn = true;
        return fetchForAdd(add, add->entry, false);
    }
    const auto fail = [add]() {
        dropAdded(*add);
        add->finished(false);
    };
    if (result.what == assets::Refreshed::Failed) {
        report(tr("%1 can't be added: %2.").arg(qs(add->entry.url), qs(result.problem)));
        return fail();
    }
    assets::LoadedSource loaded = assets::loadSource(add->entry, m_personal->file());
    if (!loaded.problem.empty()) {
        report(qs(loaded.problem));
        return fail();
    }
    // The alias it suggests, with the login and the copy.
    if (!loaded.config.name.empty() && loaded.config.name != add->entry.alias) {
        const QString alias = freeAlias(qs(loaded.config.name));
        if (alias.isEmpty()) return fail();
        add->renamed = add->entry;
        add->renamed.alias = alias.toStdString();
        const std::string newId = assets::sourceCredentialId(add->renamed.alias);
        if (add->loggedIn && assets::storedCredential(newId)) {
            // Another configuration's, maybe: not replaced without a word.
            if (!confirm(tr("A login is saved as %1 already. Replace it with the one you entered?").arg(qs(newId)))) {
                return fail();
            }
        }
        if (!confirmSource(loaded.config, alias, qs(add->entry.url))) return fail();
        if (add->loggedIn) {
            if (const auto login = assets::storedCredential(add->loginId.toStdString())) {
                std::string error;
                if (!assets::storeCredential(newId, *login, &error)) {
                    report(tr("The login couldn't be saved: %1").arg(qs(error)));
                    return fail();
                }
            }
        }
        return fetchForAdd(add, add->renamed, !add->loggedIn);
    }
    if (!confirmSource(loaded.config, add->provisional, qs(add->entry.url))) return fail();
    finishAdd(add, add->entry);
}

void AssetServersDialog::fetchedRenamed(const std::shared_ptr<AddFromUrl>& add, const assets::SourceRefresh& again) {
    dropAdded(*add);  // the provisional alias's copy and login
    if (again.what == assets::Refreshed::Failed) {
        report(tr("%1 can't be added: %2.").arg(qs(add->entry.url), qs(again.problem)));
        return add->finished(false);
    }
    finishAdd(add, add->renamed);
}

void AssetServersDialog::finishAdd(const std::shared_ptr<AddFromUrl>& add, const assets::SourceEntry& entry) {
    const std::string why = m_personal->addSource(entry);
    if (!why.empty()) {
        report(qs(why));
        return add->finished(false);
    }
    viewSource(qs(entry.alias));
    add->finished(true);
}

void AssetServersDialog::refreshFetched() {
    std::vector<assets::SourceEntry> fetched;
    for (const assets::SourceEntry& entry : m_personal->config().sources) {
        if (!entry.url.empty()) fetched.push_back(entry);
    }
    const auto show = [this](bool changed) {
        if (changed) {
            assets::reloadDefaultConfig();
            assetConfigChanged()();
        }
        m_personal->reloadSources();
        viewSource(m_viewedAlias);
    };
    if (fetched.empty()) return show(false);
    // Cancel gives the dialog back; what the servers sent is still taken when it arrives,
    // as their copies are on disk by then.
    askServer<bool>(
        tr("Asking the sources' servers..."),
        [fetched]() {
            bool any = false;
            for (const assets::SourceEntry& entry : fetched) {
                any = assets::refreshSource(entry, kRefreshTimeout).what == assets::Refreshed::Changed || any;
            }
            return any;
        },
        [show](std::optional<bool> changed, bool) { show(changed.value_or(false)); });
}

bool AssetServersDialog::addSource(const std::filesystem::path& file) {
    const assets::Result<assets::Config> loaded = assets::Config::load(file);
    if (!loaded.ok()) {
        report(tr("%1 isn't an asset configuration: %2")
                   .arg(QDir::toNativeSeparators(qs(assets::toUtf8(file))), qs(loaded.message)));
        return false;
    }
    const QString alias = freeAlias(qs(assets::suggestedAlias(loaded.value, file)));
    if (alias.isEmpty() ||
        !confirmSource(loaded.value, alias, QDir::toNativeSeparators(qs(assets::toUtf8(file))))) {
        return false;
    }
    assets::SourceEntry entry;
    entry.alias = alias.toStdString();
    entry.path = assets::toUtf8(file);
    const std::string why = m_personal->addSource(entry);
    if (!why.empty()) {
        report(qs(why));
        return false;
    }
    viewSource(alias);
    return true;
}

bool AssetServersDialog::removeSource(const QString& alias) {
    QStringList saved;
    for (const assets::StoredCredential& stored : assets::storedCredentials()) {
        if (assets::aliasOf(stored.id) == alias.toStdString()) saved << qs(stored.id);
    }
    assets::SourceEntry removed;
    for (const assets::SourceEntry& entry : m_personal->config().sources) {
        if (entry.alias == alias.toStdString()) removed = entry;
    }
    const std::string why = m_personal->removeSource(alias.toStdString());
    if (!why.empty()) {
        report(qs(why));
        return false;
    }
    m_removed.push_back(removed);
    if (!saved.isEmpty() &&
        confirm(tr("Forget the logins saved for %1 too? %2. This can't be undone.").arg(alias, saved.join(QStringLiteral(", "))))) {
        for (const QString& id : saved) assets::forgetStoredCredential(id.toStdString());
        assets::forgetLookups();
    }
    viewSource(QString());
    return true;
}

void AssetServersDialog::copyToPersonal() {
    if (m_viewedAlias.isEmpty()) return;
    const std::string alias = m_viewedAlias.toStdString();
    const auto unique = [](const auto& existing, const std::string& wanted) {
        std::string name = wanted;
        for (int n = 2; existing.count(name); ++n) name = wanted + "-" + std::to_string(n);
        return name;
    };
    QString select;
    bool environment = false;
    if (m_tabs->currentIndex() == 1) {
        const std::string from = selectedEnvironment().toStdString();
        const auto found = m_editor->config().environments.find(from);
        if (found == m_editor->config().environments.end()) return;
        // Mixed: its stacks name the source's servers, which stay the source's.
        const std::string name = unique(m_personal->config().environments, from);
        auto& made = m_personal->config().environments[name];
        for (const auto& [scheme, names] : found->second) {
            for (const auto& [ofName, ids] : names) {
                std::vector<std::string> stack;
                for (const std::string& id : ids) stack.push_back(assets::qualifiedId(alias, id));
                made[scheme][ofName] = stack;
            }
        }
        select = qs(name);
        environment = true;
    } else {
        const auto found = m_editor->config().endpoints.find(selectedServer().toStdString());
        if (found == m_editor->config().endpoints.end()) return;
        assets::Endpoint copy = found->second;
        copy.id = unique(m_personal->config().endpoints, copy.id);
        // Its login is the source's; yours is picked here.
        copy.credential.clear();
        m_personal->addServer(copy);
        select = qs(copy.id);
    }
    viewSource(QString());
    if (environment) {
        selectEnvironment(select);
    } else {
        selectServer(select);
    }
}

void AssetServersDialog::setExtends(const QString& environment, const QStringList& extended) {
    std::vector<std::string> list;
    for (const QString& other : extended) list.push_back(other.toStdString());
    const std::string why = m_personal->setExtends(environment.toStdString(), list);
    if (!why.empty()) return report(qs(why));
    refreshEnvironments();
    selectEnvironment(environment);
    refreshProblems();
}

bool showAssetServersEditor(QWidget* parent) {
    AssetServersDialog dialog(parent);
    bool saved = false;
    QObject::connect(&dialog, &AssetServersDialog::saved, &dialog, [&saved]() { saved = true; });
    dialog.exec();
    return saved;
}

}  // namespace usdcc::usd
