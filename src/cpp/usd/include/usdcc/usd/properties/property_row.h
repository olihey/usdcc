#pragma once

#include "usdcc/core/export.h"

#include <QString>
#include <QWidget>

class QToolButton;

#include <functional>

class QHBoxLayout;
class QLabel;
class QMenu;

namespace usdcc::usd::properties {

class PropertyEditor;
struct CopiedProperty;

// One line of the attribute editor (docs/done/ATTRIBUTE_EDITOR.md §4.1): the label
// on the left, the value editor on the right, plus state badges and a context
// menu. The row owns the editor.
//
// States, each shown and each making the editor read-only where an edit
// would be wrong or pointless:
//   unauthored — the value is a schema fallback, nothing authored (dimmed label)
//   animated   — the attribute has time samples or a spline; an edit sets a key at
//                the frame shown (docs/done/ANIMATION.md §4.5), and the key button says so
//   connected  — the value comes from a connection; shows the source as a link
// A square, icon-only button the height of a value field (Edit, Remove, Add),
// with a theme icon (e.g. ":/usdcc/theme/pencil.png") and a tooltip saying
// what it does. Styled as #propertyIconButton in theme/app.qss.
QToolButton* iconButton(const QString& iconPath, const QString& toolTip, QWidget* parent = nullptr);

class USDCC_USD_UI_API PropertyRow : public QWidget {
    Q_OBJECT

public:
    PropertyRow(const QString& label, PropertyEditor* editor, QWidget* parent = nullptr);

    PropertyEditor* editor() const { return m_editor; }

    void setLabelWidth(int width);
    void setLabelToolTip(const QString& toolTip);
    // Muted text after the editor (the data-type gallery shows the C++ type
    // there). A fixed width keeps the editors of neighbouring rows aligned.
    // The tooltip defaults to the note itself.
    void setNote(const QString& note, int fixedWidth = 0, const QString& toolTip = QString());
    // The note's color (theme/app.qss): "error", "warning", "info", or empty for the usual one.
    void setNoteSeverity(const QString& severity);
    QString note() const;
    // Full property path, for the context menu's "Copy Property Path".
    void setPropertyPath(const QString& path) { m_propertyPath = path; }
    QString propertyPath() const { return m_propertyPath; }
    // An extra control after the editor (e.g. a relationship's "Select" button).
    void addTrailingWidget(QWidget* widget);
    // A control at the row's right edge, after everything else (e.g. a
    // composition arc's Open as Stage).
    void addLastWidget(QWidget* widget);
    // An extra control before the label (e.g. a transform op's drag handle).
    void addLeadingWidget(QWidget* widget);
    QString labelText() const;

    // Marks the row as the tool target (the transform stack's selected op).
    void setTargeted(bool targeted);
    // Adds entries to the row's context menu (after the standard ones).
    void setExtraMenu(std::function<void(QMenu*)> populate) { m_extraMenu = std::move(populate); }

    // The row's menu, as a right click shows it: Copy Value and Paste Value
    // (docs/done/VALUE_CLIPBOARD.md §5), the clipboard menu's entries, Copy Property Path, Reset
    // to Default, the keys, then the extra ones.
    void populateMenu(QMenu* menu);
    // Which of Copy Value and Paste Value the menu has. A row of pills has no value to copy,
    // and a shader output's is copied for its path alone.
    enum class ValueEntries {
        CopyAndPaste,
        CopyOnly,
        None
    };
    void setValueEntries(ValueEntries entries) { m_valueEntries = entries; }
    // What Copy Value records besides the editor's value: the stage, a connection's source.
    void setCopyDetails(std::function<void(CopiedProperty&)> details) { m_copyDetails = std::move(details); }
    // Adds the entries for what the row has besides a value, after Paste Value: its
    // animation, its connection, a relationship's targets (docs/done/VALUE_CLIPBOARD.md §7).
    void setClipboardMenu(std::function<void(QMenu*)> populate) { m_clipboardMenu = std::move(populate); }

    // Dims the whole row: the property exists but has no effect (e.g. an
    // xformOp:* attribute that xformOpOrder doesn't list). It stays editable.
    void setUnused(bool unused);

    void setUnauthored(bool unauthored);
    void setAnimated(bool animated);
    // The source of a connected attribute, shown as a link under the value
    // (`text`, e.g. "Tex.outputs:rgb"), with `fullPath` as its tooltip. Clicking it
    // emits connectedSourceClicked(). Empty `text` = not connected.
    void setConnectedSource(const QString& text, const QString& fullPath = QString());
    QToolButton* connectedSourceLink() const { return m_sourceLink; }
    // A second line under the row (e.g. a read-only arc's resolved path),
    // in the accent color, red for an Error (an unresolved path), amber for a
    // Caution (something to look at, not broken); empty hides it.
    enum class SubLineTone {
        Normal,
        Error,
        Caution
    };
    void setSubLine(const QString& text, const QString& toolTip = QString(), SubLineTone tone = SubLineTone::Normal);
    void setReadOnly(bool readOnly);                  // forced, independent of the states above
    void setResettable(bool resettable) { m_resettable = resettable; }

    // The key button and the menu's Set Key, Remove Key and Remove Animation
    // (docs/done/ANIMATION.md phase 2). None: no button, for what can't be keyed.
    enum class KeyState {
        None,
        Static,
        Animated,
        KeyedHere
    };
    void setKeyState(KeyState state);
    KeyState keyState() const { return m_keyState; }
    QToolButton* keyButton() const { return m_keyButton; }

Q_SIGNALS:
    void setKeyRequested();
    void removeKeyRequested();
    void removeAnimationRequested();
    // "Reset to Default" from the context menu: clear the authored value.
    void resetRequested();
    // The label was clicked.
    void labelClicked();
    // The connected source's link was clicked.
    void connectedSourceClicked();

protected:
    void contextMenuEvent(QContextMenuEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void updateReadOnly();
    void updateBadge();

    PropertyEditor* m_editor;
    QLabel* m_label;
    QLabel* m_note;
    QLabel* m_badge;
    QLabel* m_subLine;
    QToolButton* m_sourceLink;
    QToolButton* m_keyButton;
    KeyState m_keyState = KeyState::None;
    int m_labelWidth = 110;  // as given, before the key button takes its share
    QWidget* m_valueColumn;
    // The row's controls, and under them the second lines (connected
    // source, the editor's subLineWidget()), indented to the value column.
    QHBoxLayout* m_rowLayout;
    QHBoxLayout* m_subLayout;
    QString m_propertyPath;
    QString m_connectedSource;
    bool m_animated = false;
    bool m_readOnly = false;
    bool m_resettable = false;
    QString m_labelText;
    std::function<void(QMenu*)> m_extraMenu;
    ValueEntries m_valueEntries = ValueEntries::CopyAndPaste;
    std::function<void(CopiedProperty&)> m_copyDetails;
    std::function<void(QMenu*)> m_clipboardMenu;
};

}  // namespace usdcc::usd::properties
