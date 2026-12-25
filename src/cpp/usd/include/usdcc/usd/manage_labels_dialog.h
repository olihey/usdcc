#pragma once

// Manage Labels... (docs/done/REVISION_LABELS.md §4.5): the labels a library has for its revisions,
// in a dialog: add one, retire one, put them in order, and say what each is. The app's own
// command among a server's (addServerActions() in asset_path_menu.h), for a protocol whose
// servers keep such a list: "labels" and "set_labels" among its operations. Anyone who reads the
// library sees the list; changing it needs the right "admin" there, which the server checks.

#include "usdcc/core/export.h"

#include "usdcc/assets/config.h"
#include "usdcc/assets/versioning.h"
#include "usdcc/usd/server_actions.h"

#include <QColor>
#include <QDialog>
#include <QIcon>
#include <QString>

#include <string>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace usdcc::usd {

// The color a label's color name stands for ("green", "amber", "red", "blue", "grey"); invalid
// for none, and for a name this usdcc doesn't know.
USDCC_USD_UI_API QColor labelColor(const std::string& name);
// A dot of that color, for a menu entry or a row; null for none.
USDCC_USD_UI_API QIcon labelIcon(const std::string& name);

class USDCC_USD_UI_API ManageLabelsDialog : public QDialog {
    Q_OBJECT
public:
    // For the libraries `endpoints`: one is shown, the first at first, and chosen at the top
    // when there are several. Its list is read from the server once the dialog is made.
    explicit ManageLabelsDialog(const std::vector<usdcc::assets::Endpoint>& endpoints, QWidget* parent = nullptr);

    // While the server is asked for the list, or sent it.
    bool busy() const { return m_busy; }
    // The list as the dialog has it now.
    const std::vector<usdcc::assets::LabelKind>& kinds() const { return m_kinds; }

    // Adds a label named `name` after the others, and selects it. False, with why in the
    // status, for a name that can't be a label or that the list has.
    bool addLabel(const QString& name);
    // Sends the list to the server, and closes once it took it. A refusal is shown in the status.
    void accept() override;

    // For tests.
    QComboBox* libraryBox() const { return m_library; }
    QTreeWidget* listView() const { return m_list; }
    QLineEdit* descriptionEdit() const { return m_description; }
    QCheckBox* uniqueBox() const { return m_unique; }
    QComboBox* needsBox() const { return m_needs; }
    QComboBox* colorBox() const { return m_color; }
    QCheckBox* retiredBox() const { return m_retired; }
    QPushButton* removeButton() const { return m_remove; }
    QPushButton* upButton() const { return m_up; }
    QPushButton* downButton() const { return m_down; }
    QPushButton* saveButton() const { return m_save; }
    QLabel* statusLabel() const { return m_status; }

private:
    // Reads the list of the library chosen, and whether the user may change it.
    void load();
    // The rows from m_kinds, the one at `select` selected.
    void showKinds(int select);
    // Fills one row of `m_list` from `kind`.
    void fillRow(QTreeWidgetItem* row, const usdcc::assets::LabelKind& kind) const;
    // The fields under the list from the row selected, and what can be done with it.
    void showSelected();
    // The fields written to the row selected.
    void takeFields();
    void move(int delta);
    void setStatus(const QString& text);
    int selected() const;

    std::vector<usdcc::assets::Endpoint> m_endpoints;
    std::vector<usdcc::assets::LabelKind> m_kinds;
    std::vector<std::string> m_listed;  // the names the server's list had when it was read
    std::string m_etag;                 // of the list as read: what a save is based on
    bool m_mayChange = false;
    bool m_busy = false;
    bool m_filling = false;  // the fields are being set from a row, not edited

    QComboBox* m_library = nullptr;
    QTreeWidget* m_list = nullptr;
    QLineEdit* m_description = nullptr;
    QCheckBox* m_unique = nullptr;
    QComboBox* m_needs = nullptr;
    QComboBox* m_color = nullptr;
    QCheckBox* m_retired = nullptr;
    QPushButton* m_add = nullptr;
    QPushButton* m_remove = nullptr;
    QPushButton* m_up = nullptr;
    QPushButton* m_down = nullptr;
    QPushButton* m_save = nullptr;
    QLabel* m_status = nullptr;
};

// Whether Manage Labels... is for `context`: the protocol of one of its servers keeps a list of
// labels. No server is asked.
USDCC_USD_UI_API bool offersManageLabels(const ServerActionContext& context);
// The dialog for those servers of `context`, shown; it goes when it's closed. Null when
// `context` has none.
USDCC_USD_UI_API ManageLabelsDialog* showManageLabels(const ServerActionContext& context, QWidget* parent = nullptr);

}  // namespace usdcc::usd
