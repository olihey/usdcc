#include "usdcc/usd/manage_labels_dialog.h"

#include "usdcc/assets/lookup.h"
#include "usdcc/assets/server_calls.h"
#include "usdcc/assets/transport.h"
#include "usdcc/core/log.h"
#include "usdcc/core/worker.h"
#include "usdcc/usd/asset_answers.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>
#include <optional>
#include <set>

namespace usdcc::usd {

namespace {

// Whether `endpoint`'s protocol keeps a list of labels that can be written.
bool keepsLabels(const usdcc::assets::Endpoint& endpoint) {
    const std::shared_ptr<usdcc::assets::Transport> transport = usdcc::assets::transportFor(endpoint.scheme);
    if (!transport) return false;
    const std::vector<std::string> operations = transport->operations();
    return std::find(operations.begin(), operations.end(), "set_labels") != operations.end() &&
           std::find(operations.begin(), operations.end(), "labels") != operations.end();
}

// What the server answered a call with, or why it didn't.
struct Answer {
    bool ok = false;
    QString text;  // its JSON, or its refusal
};

Answer callServer(const usdcc::assets::Endpoint& endpoint, const std::string& operation, const std::string& json) {
    const std::shared_ptr<usdcc::assets::Transport> transport = usdcc::assets::transportFor(endpoint.scheme);
    if (!transport) return {false, QObject::tr("No protocol plugin is loaded for %1://").arg(QString::fromStdString(endpoint.scheme))};
    const usdcc::assets::Result<std::string> answer = usdcc::assets::withMirrors(endpoint, [&](const usdcc::assets::Endpoint& at) {
        usdcc::assets::Cancel cancel;
        return transport->call(at, "/", operation, json, cancel);
    });
    if (answer.ok()) return {true, QString::fromStdString(answer.value)};
    return {false, QString::fromStdString(answer.message.empty() ? std::string(usdcc::assets::statusName(answer.status)) : answer.message)};
}

// The server's list, as its answer to "labels" and "set_labels" has it.
struct Listed {
    std::vector<usdcc::assets::LabelKind> kinds;
    std::string etag;
};

Listed listedOf(const QString& json) {
    Listed listed;
    const QJsonObject root = QJsonDocument::fromJson(json.toUtf8()).object();
    listed.etag = root.value(QStringLiteral("etag")).toString().toStdString();
    for (const QJsonValue& value : root.value(QStringLiteral("labels")).toArray()) {
        const QJsonObject one = value.toObject();
        usdcc::assets::LabelKind kind;
        kind.name = one.value(QStringLiteral("name")).toString().toStdString();
        if (kind.name.empty()) continue;
        kind.description = one.value(QStringLiteral("description")).toString().toStdString();
        kind.unique = one.value(QStringLiteral("unique")).toBool();
        kind.needs = one.value(QStringLiteral("needs")).toString(QStringLiteral("labels")).toStdString();
        kind.color = one.value(QStringLiteral("color")).toString().toStdString();
        kind.retired = one.value(QStringLiteral("retired")).toBool();
        listed.kinds.push_back(std::move(kind));
    }
    return listed;
}

// A name a server takes for a label: as a pin that isn't a number, and not a word for the newest.
bool canBeLabel(const QString& name) {
    static const QRegularExpression pattern(QStringLiteral("^[a-z][a-z0-9_-]{0,63}$"));
    return pattern.match(name).hasMatch() && name != QStringLiteral("newest") && name != QStringLiteral("latest");
}

}  // namespace

QColor labelColor(const std::string& name) {
    if (name == "green") return QColor(0x4c, 0xaf, 0x50);
    if (name == "amber") return QColor(0xff, 0xb3, 0x00);
    if (name == "red") return QColor(0xe5, 0x39, 0x35);
    if (name == "blue") return QColor(0x1e, 0x88, 0xe5);
    if (name == "grey") return QColor(0x9e, 0x9e, 0x9e);
    return {};
}

QIcon labelIcon(const std::string& name) {
    const QColor color = labelColor(name);
    if (!color.isValid()) return {};
    QPixmap dot(32, 32);
    dot.fill(Qt::transparent);
    QPainter painter(&dot);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawEllipse(8, 8, 16, 16);
    return QIcon(dot);
}

ManageLabelsDialog::ManageLabelsDialog(const std::vector<usdcc::assets::Endpoint>& endpoints, QWidget* parent)
    : QDialog(parent), m_endpoints(endpoints) {
    setObjectName(QStringLiteral("usdcc.labels.dialog"));
    setWindowTitle(tr("Manage Labels"));
    auto* layout = new QVBoxLayout(this);

    m_library = new QComboBox(this);
    m_library->setObjectName(QStringLiteral("labelsLibrary"));
    for (const usdcc::assets::Endpoint& endpoint : m_endpoints) m_library->addItem(QString::fromStdString(endpoint.id));
    auto* libraryRow = new QHBoxLayout();
    auto* libraryLabel = new QLabel(tr("Library:"), this);
    libraryRow->addWidget(libraryLabel);
    libraryRow->addWidget(m_library, 1);
    layout->addLayout(libraryRow);
    // One library: said in the title, nothing to choose.
    if (m_endpoints.size() < 2) {
        libraryLabel->setVisible(false);
        m_library->setVisible(false);
        if (!m_endpoints.empty()) setWindowTitle(tr("Labels of %1").arg(QString::fromStdString(m_endpoints.front().id)));
    }

    auto* listRow = new QHBoxLayout();
    m_list = new QTreeWidget(this);
    m_list->setObjectName(QStringLiteral("labelsList"));
    m_list->setRootIsDecorated(false);
    m_list->setHeaderLabels({tr("Label"), tr("On"), tr("Needs"), tr("Description")});
    m_list->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    listRow->addWidget(m_list, 1);
    auto* side = new QVBoxLayout();
    m_add = new QPushButton(tr("Add..."), this);
    m_remove = new QPushButton(tr("Remove"), this);
    m_remove->setToolTip(tr("Takes it out of the list. One that's on a revision can't go: retire it instead."));
    m_up = new QPushButton(tr("Move Up"), this);
    m_down = new QPushButton(tr("Move Down"), this);
    for (QPushButton* button : {m_add, m_remove, m_up, m_down}) {
        button->setAutoDefault(false);
        side->addWidget(button);
    }
    side->addStretch(1);
    listRow->addLayout(side);
    layout->addLayout(listRow, 1);

    auto* form = new QFormLayout();
    m_description = new QLineEdit(this);
    m_description->setObjectName(QStringLiteral("labelDescription"));
    m_description->setMaxLength(200);
    m_description->setPlaceholderText(tr("What it means, for its tooltip"));
    m_unique = new QCheckBox(tr("On one revision of a file at a time: put on another, it moves"), this);
    m_unique->setObjectName(QStringLiteral("labelUnique"));
    m_needs = new QComboBox(this);
    m_needs->setObjectName(QStringLiteral("labelNeeds"));
    m_needs->addItem(tr("Anyone who may write"), QStringLiteral("write"));
    m_needs->addItem(tr("The right 'labels'"), QStringLiteral("labels"));
    m_needs->addItem(tr("Admins only"), QStringLiteral("admin"));
    m_needs->setToolTip(tr("Who may put it on a revision and take it off"));
    m_color = new QComboBox(this);
    m_color->setObjectName(QStringLiteral("labelColor"));
    m_color->addItem(tr("None"), QString());
    for (const char* name : {"green", "amber", "red", "blue", "grey"}) {
        m_color->addItem(labelIcon(name), QString::fromLatin1(name), QString::fromLatin1(name));
    }
    m_retired = new QCheckBox(tr("Retired: read where it is and taken off, but not put on any more"), this);
    m_retired->setObjectName(QStringLiteral("labelRetired"));
    form->addRow(tr("Description:"), m_description);
    form->addRow(QString(), m_unique);
    form->addRow(tr("Put on by:"), m_needs);
    form->addRow(tr("Color:"), m_color);
    form->addRow(QString(), m_retired);
    layout->addLayout(form);

    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("labelsStatus"));
    m_status->setWordWrap(true);
    layout->addWidget(m_status);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    m_save = buttons->button(QDialogButtonBox::Save);
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::accepted, this, &ManageLabelsDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_library, &QComboBox::currentIndexChanged, this, &ManageLabelsDialog::load);
    connect(m_list, &QTreeWidget::currentItemChanged, this, &ManageLabelsDialog::showSelected);
    connect(m_add, &QPushButton::clicked, this, [this]() {
        bool ok = false;
        const QString name = QInputDialog::getText(this, tr("Add Label"), tr("Name (lowercase letters, digits, - and _):"),
                                                   QLineEdit::Normal, QString(), &ok)
                                 .trimmed();
        if (ok) addLabel(name);
    });
    connect(m_remove, &QPushButton::clicked, this, [this]() {
        const int at = selected();
        if (at < 0) return;
        m_kinds.erase(m_kinds.begin() + at);
        showKinds(std::min(at, int(m_kinds.size()) - 1));
    });
    connect(m_up, &QPushButton::clicked, this, [this]() { move(-1); });
    connect(m_down, &QPushButton::clicked, this, [this]() { move(1); });
    connect(m_description, &QLineEdit::textEdited, this, &ManageLabelsDialog::takeFields);
    connect(m_unique, &QCheckBox::toggled, this, &ManageLabelsDialog::takeFields);
    connect(m_needs, &QComboBox::currentIndexChanged, this, &ManageLabelsDialog::takeFields);
    connect(m_color, &QComboBox::currentIndexChanged, this, &ManageLabelsDialog::takeFields);
    connect(m_retired, &QCheckBox::toggled, this, &ManageLabelsDialog::takeFields);

    resize(620, 460);
    showSelected();
    load();
}

int ManageLabelsDialog::selected() const {
    return m_list->currentItem() ? m_list->indexOfTopLevelItem(m_list->currentItem()) : -1;
}

void ManageLabelsDialog::setStatus(const QString& text) { m_status->setText(text); }

void ManageLabelsDialog::load() {
    const int at = m_library->currentIndex();
    if (at < 0 || at >= int(m_endpoints.size())) return;
    const usdcc::assets::Endpoint endpoint = m_endpoints[size_t(at)];
    m_busy = true;
    m_mayChange = false;
    m_kinds.clear();
    m_listed.clear();
    m_etag.clear();
    showKinds(-1);
    setStatus(tr("Asking the server..."));
    struct Read {
        Answer list;
        bool admin = false;
    };
    usdcc::core::runOnWorker(
        this, {.category = "usdcc.assets", .what = "Reading the labels"},
        [endpoint]() {
            Read read;
            read.list = callServer(endpoint, "labels", std::string());
            usdcc::assets::Cancel cancel;
            const usdcc::assets::Result<std::set<std::string>> rights = usdcc::assets::askRights(endpoint, cancel);
            read.admin = rights.ok() && rights.value.count("admin") > 0;
            return read;
        },
        [this, endpoint](std::optional<Read> read) {
            // Another library was chosen meanwhile: its answer is on its way.
            const int now = m_library->currentIndex();
            if (now < 0 || m_endpoints[size_t(now)].id != endpoint.id) return;
            m_busy = false;
            if (!read || !read->list.ok) {
                setStatus(tr("The labels couldn't be read: %1").arg(read ? read->list.text : tr("the log says why")));
                showKinds(-1);
                return;
            }
            Listed listed = listedOf(read->list.text);
            m_kinds = std::move(listed.kinds);
            m_etag = std::move(listed.etag);
            for (const usdcc::assets::LabelKind& kind : m_kinds) m_listed.push_back(kind.name);
            m_mayChange = read->admin;
            setStatus(m_mayChange ? QString() : tr("You need the right 'admin' in this library to change its labels."));
            showKinds(m_kinds.empty() ? -1 : 0);
        });
}

void ManageLabelsDialog::fillRow(QTreeWidgetItem* row, const usdcc::assets::LabelKind& kind) const {
    row->setText(0, QString::fromStdString(kind.name));
    row->setIcon(0, labelIcon(kind.color));
    row->setText(1, kind.retired ? tr("retired") : kind.unique ? tr("one revision")
                                                               : tr("any revisions"));
    row->setText(2, QString::fromStdString(kind.needs));
    row->setText(3, QString::fromStdString(kind.description));
    // Clear the foreground role when unretired so the default palette applies again.
    const QVariant foreground = kind.retired ? QVariant(palette().color(QPalette::Disabled, QPalette::Text)) : QVariant();
    for (int column = 0; column < 4; ++column) row->setData(column, Qt::ForegroundRole, foreground);
}

void ManageLabelsDialog::showKinds(int select) {
    {
        const QSignalBlocker blocker(m_list);
        m_list->clear();
        for (const usdcc::assets::LabelKind& kind : m_kinds) {
            fillRow(new QTreeWidgetItem(m_list), kind);
        }
        if (select >= 0 && select < m_list->topLevelItemCount()) m_list->setCurrentItem(m_list->topLevelItem(select));
    }
    showSelected();
}

void ManageLabelsDialog::showSelected() {
    const int at = selected();
    const bool one = at >= 0 && at < int(m_kinds.size());
    const bool editable = m_mayChange && !m_busy;
    m_filling = true;
    const usdcc::assets::LabelKind kind = one ? m_kinds[size_t(at)] : usdcc::assets::LabelKind();
    m_description->setText(QString::fromStdString(kind.description));
    m_unique->setChecked(kind.unique);
    m_needs->setCurrentIndex(std::max(0, m_needs->findData(QString::fromStdString(one ? kind.needs : std::string("labels")))));
    m_color->setCurrentIndex(std::max(0, m_color->findData(QString::fromStdString(kind.color))));
    m_retired->setChecked(kind.retired);
    m_filling = false;
    for (QWidget* field : std::initializer_list<QWidget*>{m_description, m_unique, m_needs, m_color, m_retired, m_remove}) {
        field->setEnabled(editable && one);
    }
    m_add->setEnabled(editable);
    m_up->setEnabled(editable && one && at > 0);
    m_down->setEnabled(editable && one && at + 1 < int(m_kinds.size()));
    m_save->setEnabled(editable);
}

void ManageLabelsDialog::takeFields() {
    const int at = selected();
    if (m_filling || at < 0 || at >= int(m_kinds.size())) return;
    usdcc::assets::LabelKind& kind = m_kinds[size_t(at)];
    kind.description = m_description->text().toStdString();
    kind.unique = m_unique->isChecked();
    kind.needs = m_needs->currentData().toString().toStdString();
    kind.color = m_color->currentData().toString().toStdString();
    kind.retired = m_retired->isChecked();
    // Update the row in place so typing in the description keeps the cursor and undo stack.
    if (QTreeWidgetItem* row = m_list->currentItem()) fillRow(row, kind);
}

void ManageLabelsDialog::move(int delta) {
    const int at = selected();
    const int to = at + delta;
    if (at < 0 || to < 0 || to >= int(m_kinds.size())) return;
    std::swap(m_kinds[size_t(at)], m_kinds[size_t(to)]);
    showKinds(to);
}

bool ManageLabelsDialog::addLabel(const QString& name) {
    if (!m_mayChange || m_busy) return false;
    if (!canBeLabel(name)) {
        setStatus(tr("'%1' can't be a label: a lowercase letter, then lowercase letters, digits, - and _; not 'newest' or 'latest'.").arg(name));
        return false;
    }
    const bool has = std::any_of(m_kinds.begin(), m_kinds.end(),
                                 [&name](const usdcc::assets::LabelKind& kind) { return kind.name == name.toStdString(); });
    if (has) {
        setStatus(tr("The list has '%1' already.").arg(name));
        return false;
    }
    usdcc::assets::LabelKind kind;
    kind.name = name.toStdString();
    kind.needs = "labels";
    m_kinds.push_back(std::move(kind));
    setStatus(QString());
    showKinds(int(m_kinds.size()) - 1);
    return true;
}

void ManageLabelsDialog::accept() {
    const int at = m_library->currentIndex();
    if (!m_mayChange || m_busy || at < 0 || at >= int(m_endpoints.size())) return;
    const usdcc::assets::Endpoint endpoint = m_endpoints[size_t(at)];
    QJsonArray labels;
    for (const usdcc::assets::LabelKind& kind : m_kinds) {
        QJsonObject one{{QStringLiteral("name"), QString::fromStdString(kind.name)},
                        {QStringLiteral("description"), QString::fromStdString(kind.description)},
                        {QStringLiteral("unique"), kind.unique},
                        {QStringLiteral("needs"), QString::fromStdString(kind.needs)},
                        {QStringLiteral("retired"), kind.retired}};
        if (!kind.color.empty()) one.insert(QStringLiteral("color"), QString::fromStdString(kind.color));
        labels.append(one);
    }
    const QJsonObject with{{QStringLiteral("labels"), labels}, {QStringLiteral("etag"), QString::fromStdString(m_etag)}};
    const std::string json = QJsonDocument(with).toJson(QJsonDocument::Compact).toStdString();
    m_busy = true;
    showSelected();
    setStatus(tr("Saving..."));
    usdcc::core::runOnWorker(
        this, {.category = "usdcc.assets", .what = "Saving the labels"},
        [endpoint, json]() { return callServer(endpoint, "set_labels", json); },
        [this, endpoint](std::optional<Answer> answer) {
            m_busy = false;
            showSelected();
            if (!answer || !answer->ok) {
                // In the server's words: one that's still on a revision, one on several that was
                // made unique, a list someone else changed meanwhile.
                setStatus(tr("The labels weren't saved: %1").arg(answer ? answer->text : tr("the log says why")));
                return;
            }
            // Menus and the Open dialog ask again.
            usdcc::assets::forgetLabels();
            Q_EMIT AssetAnswers::instance().changed();
            USDCC_LOG_TOAST(usdcc::core::LogLevel::Info, "usdcc.assets", "The labels of {} are saved", endpoint.id);
            QDialog::accept();
        });
}

bool offersManageLabels(const ServerActionContext& context) {
    return std::any_of(context.endpoints.begin(), context.endpoints.end(), keepsLabels);
}

ManageLabelsDialog* showManageLabels(const ServerActionContext& context, QWidget* parent) {
    std::vector<usdcc::assets::Endpoint> libraries;
    for (const usdcc::assets::Endpoint& endpoint : context.endpoints) {
        if (keepsLabels(endpoint)) libraries.push_back(endpoint);
    }
    if (libraries.empty()) return nullptr;
    auto* dialog = new ManageLabelsDialog(libraries, parent ? parent : QApplication::activeWindow());
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
    return dialog;
}

}  // namespace usdcc::usd
