#include "usdcc/ui/peer_relays_dialog.h"

#include "usdcc/core/settings.h"
#include "usdcc/ui/peer_relays.h"
#include "usdcc/ui/peers_controller.h"
#include "usdcc/ui/settings_dialog.h"
#include "usdcc/ui/theme.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace usdcc::ui {

namespace {

enum Column {
    NameColumn,
    UrlColumn,
    TokenColumn,
    StatusColumn,
    ColumnCount
};

// A token is read by whoever looks at the screen: dots, until its cell is edited.
class TokenDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QString displayText(const QVariant& value, const QLocale&) const override {
        return QString(std::min<qsizetype>(value.toString().size(), 12), QChar(0x2022));
    }
};

class PeerRelaysDialog : public QDialog {
public:
    PeerRelaysDialog(PeersController* controller, QWidget* parent) : QDialog(parent), m_controller(controller) {
        setObjectName(QStringLiteral("peerRelaysDialog"));
        setWindowTitle(tr("Relays"));
        auto* layout = new QVBoxLayout(this);
        auto* intro = new QLabel(tr("For rooms with people on other networks: Host Room can host through any of these. "
                                    "A relay passes on what is said without being able to read it. The token is "
                                    "what a relay asks of a host, if it asks anything."),
                                 this);
        intro->setWordWrap(true);
        intro->setObjectName(QStringLiteral("propertyNote"));
        layout->addWidget(intro);

        m_table = new QTableWidget(0, ColumnCount, this);
        m_table->setObjectName(QStringLiteral("peerRelaysTable"));
        m_table->setHorizontalHeaderLabels({tr("Name"), tr("URL"), tr("Token"), tr("Status")});
        m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
        m_table->setSelectionMode(QAbstractItemView::SingleSelection);
        m_table->verticalHeader()->hide();
        m_table->horizontalHeader()->setSectionResizeMode(NameColumn, QHeaderView::ResizeToContents);
        m_table->horizontalHeader()->setSectionResizeMode(UrlColumn, QHeaderView::Stretch);
        m_table->horizontalHeader()->setSectionResizeMode(TokenColumn, QHeaderView::ResizeToContents);
        m_table->horizontalHeader()->setSectionResizeMode(StatusColumn, QHeaderView::Stretch);
        m_table->setItemDelegateForColumn(TokenColumn, new TokenDelegate(m_table));
        layout->addWidget(m_table, 1);

        m_problem = new QLabel(this);
        m_problem->setObjectName(QStringLiteral("peerRelaysProblem"));
        m_problem->setWordWrap(true);
        m_problem->hide();
        layout->addWidget(m_problem);
        m_note = new QLabel(this);
        m_note->setObjectName(QStringLiteral("peerRelaysNote"));
        m_note->setWordWrap(true);
        m_note->setTextFormat(Qt::RichText);
        m_note->setOpenExternalLinks(true);
        m_note->hide();
        layout->addWidget(m_note);

        auto* buttons = new QHBoxLayout;
        m_add = new QPushButton(tr("Add"), this);
        m_add->setObjectName(QStringLiteral("peerRelaysAdd"));
        m_remove = new QPushButton(tr("Remove"), this);
        m_remove->setObjectName(QStringLiteral("peerRelaysRemove"));
        m_test = new QPushButton(tr("Test"), this);
        m_test->setObjectName(QStringLiteral("peerRelaysTest"));
        m_test->setToolTip(tr(
            "Asks the selected relay whether rooms can be hosted through it, or every relay when "
            "none is selected"));
        auto* close = new QDialogButtonBox(QDialogButtonBox::Close, this);
        for (QPushButton* button : {m_add, m_remove, m_test}) {
            button->setAutoDefault(false);  // Enter ends a cell's edit, and nothing else
            buttons->addWidget(button);
        }
        close->button(QDialogButtonBox::Close)->setAutoDefault(false);
        buttons->addStretch(1);
        buttons->addWidget(close);
        layout->addLayout(buttons);

        connect(close, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(m_add, &QPushButton::clicked, this, [this] { add(); });
        connect(m_remove, &QPushButton::clicked, this, [this] { remove(); });
        connect(m_test, &QPushButton::clicked, this, [this] { test(); });
        connect(m_table, &QTableWidget::cellChanged, this, [this](int row, int column) { edited(row, column); });
        connect(m_table, &QTableWidget::itemSelectionChanged, this, [this] { updateButtons(); });
        connect(m_controller, &PeersController::relayStatusChanged, this, [this] { showStatus(); });

        m_rows = peerRelays();
        for (const PeerRelay& relay : m_rows) {
            m_stored.append(relay.name);
        }
        fill();
        resize(fontMetrics().averageCharWidth() * 120, fontMetrics().height() * 20);
    }

private:
    bool editable(const PeerRelay& relay, int column) const {
        if (column == StatusColumn) {
            return false;
        }
        if (!relay.legacy) {
            return !peerRelaysLocked();
        }
        return column == NameColumn ? !relay.nameLocked : column == UrlColumn ? !relay.urlLocked
                                                                              : !relay.tokenLocked;
    }

    void fill() {
        const QSignalBlocker block(m_table);
        m_table->setRowCount(int(m_rows.size()));
        for (int row = 0; row < m_rows.size(); ++row) {
            const PeerRelay& relay = m_rows[row];
            const QString texts[] = {relay.name, relay.url, relay.token, QString()};
            for (int column = 0; column < ColumnCount; ++column) {
                auto* item = new QTableWidgetItem(texts[column]);
                Qt::ItemFlags flags = Qt::ItemIsSelectable | Qt::ItemIsEnabled;
                if (editable(relay, column)) {
                    flags |= Qt::ItemIsEditable;
                }
                item->setFlags(flags);
                m_table->setItem(row, column, item);
            }
        }
        showStatus();
        showNote();
        updateButtons();
    }

    // What each relay answered, for the ones that are stored.
    void showStatus() {
        const QSignalBlocker block(m_table);
        for (int row = 0; row < m_rows.size() && row < m_table->rowCount(); ++row) {
            QTableWidgetItem* item = m_table->item(row, StatusColumn);
            if (!item) {
                continue;
            }
            const bool stored = m_stored.contains(m_rows[row].name, Qt::CaseInsensitive);
            const auto state = stored ? m_controller->relayState(m_rows[row].name) : PeersController::RelayState::Unknown;
            const QString text = stored ? m_controller->relayStatus(m_rows[row].name) : QString();
            item->setText(text);
            item->setToolTip(text);
            item->setData(Qt::ForegroundRole,
                          state == PeersController::RelayState::Connected ? QVariant(theme::color(theme::Token::Success))
                          : state == PeersController::RelayState::Failed  ? QVariant(theme::color(theme::Token::Error))
                                                                          : QVariant());
        }
    }

    // Whose the locked ones are (docs/done/STUDIO_CONFIG.md §5), as the Settings dialog says it.
    void showNote() {
        const auto& settings = core::Settings::instance();
        QStringList lines;
        for (const PeerRelay& relay : m_rows) {
            if (!relay.legacy || !(relay.urlLocked || relay.tokenLocked)) {
                continue;
            }
            const char* key = relay.urlLocked ? PeersController::relayUrlKey : PeersController::relayTokenKey;
            lines.append(QStringLiteral("%1: %2")
                             .arg(relay.name.toHtmlEscaped(),
                                  SettingsDialog::lockedText(QString::fromStdString(settings.lockedBy(key)))));
        }
        if (peerRelaysLocked()) {
            lines.append(tr("The other relays: %1")
                             .arg(SettingsDialog::lockedText(
                                 QString::fromStdString(settings.lockedBy(PeersController::relaysKey)))));
        }
        m_note->setText(lines.join(QStringLiteral("<br>")));
        m_note->setVisible(!lines.isEmpty());
    }

    void updateButtons() {
        const int row = m_table->currentRow();
        const bool picked = row >= 0 && row < m_rows.size() && !m_table->selectedItems().isEmpty();
        m_add->setEnabled(!peerRelaysLocked());
        m_remove->setEnabled(picked && (m_rows[row].legacy ? !m_rows[row].urlLocked : !peerRelaysLocked()));
        m_test->setEnabled(!m_stored.isEmpty() && (!picked || m_stored.contains(m_rows[row].name, Qt::CaseInsensitive)));
    }

    // Stores the rows that have a name and a URL; one still being typed waits.
    void store() {
        QList<PeerRelay> complete;
        QString waiting;
        for (const PeerRelay& relay : m_rows) {
            if (!relay.name.trimmed().isEmpty() && !relay.url.trimmed().isEmpty()) {
                complete.append(relay);
            } else if (waiting.isEmpty()) {
                waiting = relay.name.trimmed().isEmpty() ? tr("A relay needs a name")
                                                         : tr("%1 needs a URL (wss://relay.example)").arg(relay.name);
            }
        }
        const QString refused = setPeerRelays(complete);
        if (refused.isEmpty()) {
            m_stored.clear();
            for (const PeerRelay& relay : complete) {
                m_stored.append(relay.name.trimmed());
            }
        }
        const QString problem = refused.isEmpty() ? waiting : refused;
        m_problem->setText(problem);
        m_problem->setVisible(!problem.isEmpty());
        showStatus();
        updateButtons();
    }

    void edited(int row, int column) {
        if (row < 0 || row >= m_rows.size()) {
            return;
        }
        const QString text = m_table->item(row, column)->text();
        if (column == NameColumn) {
            m_rows[row].name = text.trimmed();
        } else if (column == UrlColumn) {
            m_rows[row].url = text.trimmed();
        } else if (column == TokenColumn) {
            m_rows[row].token = text;
        }
        store();
    }

    void add() {
        PeerRelay relay;
        const auto taken = [this](const QString& name) {
            return std::any_of(m_rows.begin(), m_rows.end(), [&name](const PeerRelay& other) {
                return other.name.compare(name, Qt::CaseInsensitive) == 0;
            });
        };
        relay.name = tr("Relay");
        for (int n = 2; taken(relay.name); ++n) {
            relay.name = tr("Relay %1").arg(n);
        }
        m_rows.append(relay);
        fill();
        store();  // Says what the new row still needs
        const int row = int(m_rows.size()) - 1;
        m_table->setCurrentCell(row, UrlColumn);
        m_table->editItem(m_table->item(row, UrlColumn));
    }

    void remove() {
        const int row = m_table->currentRow();
        if (row < 0 || row >= m_rows.size()) {
            return;
        }
        m_rows.removeAt(row);
        fill();
        store();
    }

    void test() {
        const int row = m_table->currentRow();
        if (row >= 0 && row < m_rows.size() && !m_table->selectedItems().isEmpty()) {
            m_controller->checkRelay(m_rows[row].name);
        } else {
            m_controller->checkRelays();
        }
    }

    PeersController* m_controller;
    QTableWidget* m_table = nullptr;
    QLabel* m_problem = nullptr;
    QLabel* m_note = nullptr;
    QPushButton* m_add = nullptr;
    QPushButton* m_remove = nullptr;
    QPushButton* m_test = nullptr;
    QList<PeerRelay> m_rows;  // As shown: with the ones that aren't stored yet
    QStringList m_stored;     // The names of those that are
};

}  // namespace

void showPeerRelaysDialog(PeersController* controller, QWidget* parent) {
    PeerRelaysDialog dialog(controller, parent);
    dialog.exec();
}

}  // namespace usdcc::ui
