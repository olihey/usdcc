#pragma once

#include "usdcc/core/export.h"

#include <QList>
#include <QObject>
#include <QString>

#include <functional>

class QListView;
class QPlainTextEdit;
class QStandardItemModel;

namespace usdcc::ui {

// One thing a completion can put in.
struct Completion {
    QString text;    // what goes in
    QString kind;    // a short tag shown dim on the right: "type", "api", "property", ...
    QString detail;  // more, as the item's tooltip (an attribute's type and documentation)
};

// What a provider offers at the cursor: the items, and where the text they replace starts
// (a position in the document; it ends at the cursor). Empty items: nothing to offer.
struct Completions {
    int start = 0;
    QList<Completion> items;
};

// A completion popup for a code editor (docs/in-progress/USDA_VIEW.md §11.4), kept generic: what to
// offer comes from a provider. It opens as you type when the provider offers something
// unasked (`explicitly` false: the provider decides, after two characters or a trigger
// character), and on Ctrl+Space. It filters by what's typed since `start`, prefix matches
// first, then the rest that contain it, ignoring case; Up/Down choose, Tab or Enter put the
// choice in, Esc closes. The editor keeps the keyboard throughout: the popup never takes
// focus.
class USDCC_UI_API TextCompleter : public QObject {
    Q_OBJECT

public:
    using Provider = std::function<Completions(QPlainTextEdit* editor, int position, bool explicitly)>;

    TextCompleter(QPlainTextEdit* editor, Provider provider);
    ~TextCompleter() override;

    // Opens the popup at the cursor as Ctrl+Space does (`explicitly`), or as typing does.
    // False when there's nothing to offer.
    bool complete(bool explicitly = true);
    void hide();
    bool isVisible() const;
    // The texts shown, in order, and the one chosen.
    QStringList shownTexts() const;
    QString currentText() const;
    void setCurrentRow(int row);
    // Puts the chosen item in, as Tab or Enter does.
    bool accept();
    QListView* popup() const { return m_popup; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    // Asks the provider again and shows what matches; hides when nothing does.
    bool update(bool explicitly);
    void place();
    void onContentsChange(int position, int removed, int added);

    QPlainTextEdit* m_editor;
    Provider m_provider;
    QListView* m_popup;
    QStandardItemModel* m_model;
    int m_start = 0;
    bool m_explicit = false;  // opened by Ctrl+Space: stays while what's typed matches
    bool m_inserting = false;
};

}  // namespace usdcc::ui
