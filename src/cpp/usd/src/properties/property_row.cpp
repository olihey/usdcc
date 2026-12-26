#include "usdcc/usd/properties/property_row.h"
#include "usdcc/ui/theme.h"

#include "usdcc/ui/scaled_metrics.h"
#include "usdcc/usd/properties/property_editor.h"
#include "usdcc/usd/properties/property_style.h"
#include "usdcc/usd/properties/value_menu.h"

#include <QApplication>

#include <algorithm>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QStyle>
#include <QToolButton>
#include <QVBoxLayout>

namespace usdcc::usd::properties {

namespace {
void repolish(QWidget* widget) {
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
}
}  // namespace

QToolButton* iconButton(const QString& iconPath, const QString& toolTip, QWidget* parent) {
    auto* button = new QToolButton(parent);
    button->setObjectName(QStringLiteral("propertyIconButton"));  // styled by theme/app.qss
    if (!iconPath.isEmpty()) button->setIcon(usdcc::ui::theme::icon(iconPath, iconPath));
    button->setToolTip(toolTip);
    usdcc::ui::scaled::fixedSize(button, style::kFieldHeight, style::kFieldHeight);
    usdcc::ui::scaled::iconSize(button, 12, 12);
    return button;
}

PropertyRow::PropertyRow(const QString& label, PropertyEditor* editor, QWidget* parent)
    : QWidget(parent), m_editor(editor) {
    auto* rows = new QVBoxLayout(this);
    rows->setContentsMargins(0, 0, 0, 0);
    usdcc::ui::scaled::spacing(rows, 2);
    auto* layout = new QHBoxLayout();
    m_rowLayout = layout;
    usdcc::ui::scaled::spacing(layout, 8);
    rows->addLayout(layout);
    // Empty (all hidden) unless there's a second line, so it adds no height.
    m_subLayout = new QHBoxLayout();
    m_subLayout->setSpacing(0);
    rows->addLayout(m_subLayout);

    m_labelText = label;
    m_label = new QLabel(label, this);
    m_label->setObjectName(QStringLiteral("propertyLabel"));
    usdcc::ui::scaled::fixedHeight(m_label, style::kFieldHeight);
    m_label->setToolTip(label);
    m_label->installEventFilter(this);
    layout->addWidget(m_label, 0, Qt::AlignTop);

    auto* valueColumn = new QWidget(this);
    m_valueColumn = valueColumn;
    auto* valueLayout = new QVBoxLayout(valueColumn);
    valueLayout->setContentsMargins(0, 0, 0, 0);
    editor->setParent(valueColumn);
    valueLayout->addWidget(editor);
    layout->addWidget(valueColumn, 1);
    // Follows the value column's left edge (see eventFilter()).
    valueColumn->installEventFilter(this);

    m_sourceLink = new QToolButton(this);
    m_sourceLink->setObjectName(QStringLiteral("subLineLink"));  // styled by theme/app.qss
    m_sourceLink->setCursor(Qt::PointingHandCursor);
    m_sourceLink->setMinimumWidth(1);  // a long path is cut short rather than widening the row
    m_sourceLink->setVisible(false);
    connect(m_sourceLink, &QToolButton::clicked, this, &PropertyRow::connectedSourceClicked);
    m_subLayout->addWidget(m_sourceLink, 0, Qt::AlignLeft);

    m_subLine = new QLabel(this);
    m_subLine->setObjectName(QStringLiteral("propertySubLine"));
    m_subLine->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);  // never widens the row
    m_subLine->setVisible(false);
    m_subLayout->addWidget(m_subLine, 1);
    if (QWidget* subLine = editor->subLineWidget()) {
        if (QLayout* editorLayout = subLine->parentWidget() ? subLine->parentWidget()->layout() : nullptr) {
            editorLayout->removeWidget(subLine);
        }
        subLine->setParent(this);
        m_subLayout->addWidget(subLine, 1);
    }

    m_note = new QLabel(this);
    m_note->setObjectName(QStringLiteral("propertyNote"));
    usdcc::ui::scaled::fixedHeight(m_note, style::kFieldHeight);
    m_note->setVisible(false);
    layout->addWidget(m_note, 0, Qt::AlignTop);

    m_badge = new QLabel(this);
    m_badge->setObjectName(QStringLiteral("propertyBadge"));
    usdcc::ui::scaled::fixedHeight(m_badge, style::kFieldHeight);
    m_badge->setVisible(false);
    layout->addWidget(m_badge, 0, Qt::AlignTop);

    // Keys (docs/done/ANIMATION.md phase 2): hollow grey, not animated; hollow in the accent,
    // animated; filled, a key at the frame shown. A click sets a key, or removes the one here.
    m_keyButton = new QToolButton(this);
    m_keyButton->setObjectName(QStringLiteral("propertyKeyButton"));
    m_keyButton->setAutoRaise(true);
    usdcc::ui::scaled::fixedSize(m_keyButton, style::kFieldHeight, style::kFieldHeight);
    m_keyButton->setVisible(false);
    connect(m_keyButton, &QToolButton::clicked, this, [this]() {
        if (m_keyState == KeyState::KeyedHere) {
            Q_EMIT removeKeyRequested();
        } else {
            Q_EMIT setKeyRequested();
        }
    });
    // In front of the label, its width taken from the label's (setLabelWidth()), so a row
    // with a key button is no wider than one without.
    layout->insertWidget(0, m_keyButton, 0, Qt::AlignTop);

    // Last of all: addTrailingWidget() goes before the note, so this stays
    // the rightmost control.
    if (QWidget* button = editor->rowButton()) {
        if (QLayout* editorLayout = button->parentWidget() ? button->parentWidget()->layout() : nullptr) {
            editorLayout->removeWidget(button);
        }
        layout->addWidget(button, 0, Qt::AlignTop);
    }

    setLabelWidth(110);
}

void PropertyRow::setLabelWidth(int width) {
    m_labelWidth = width;
    // The key button and its gap come out of the label's width.
    const int key = m_keyButton && !m_keyButton->isHidden() ? style::kFieldHeight + 8 : 0;
    usdcc::ui::scaled::fixedWidth(m_label, std::max(width - key, 24));
}

void PropertyRow::addTrailingWidget(QWidget* widget) {
    QHBoxLayout* rowLayout = m_rowLayout;
    // Right after the value column, before the note and badge.
    rowLayout->insertWidget(rowLayout->indexOf(m_valueColumn) + 1, widget, 0, Qt::AlignTop);
}

void PropertyRow::addLastWidget(QWidget* widget) {
    m_rowLayout->addWidget(widget, 0, Qt::AlignTop);
}

void PropertyRow::addLeadingWidget(QWidget* widget) {
    m_rowLayout->insertWidget(0, widget, 0, Qt::AlignTop);
}

QString PropertyRow::labelText() const { return m_labelText; }

void PropertyRow::setTargeted(bool targeted) {
    // "◎" marks the op the transform tools act on: what they aim at. Not "◆", which
    // is a key (setKeyState(), docs/done/ANIMATION.md phase 2).
    m_label->setText(targeted ? m_labelText + QStringLiteral("  ") + QChar(0x25CE) : m_labelText);
    m_label->setProperty("target", targeted);
    repolish(m_label);
}

bool PropertyRow::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_label && event->type() == QEvent::MouseButtonRelease &&
        static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton) {
        Q_EMIT labelClicked();
    }
    if (watched == m_valueColumn && (event->type() == QEvent::Move || event->type() == QEvent::Resize)) {
        // The second lines start where the value does.
        const int left = m_valueColumn->x();
        if (m_subLayout->contentsMargins().left() != left) m_subLayout->setContentsMargins(left, 0, 0, 0);
    }
    return QWidget::eventFilter(watched, event);
}

void PropertyRow::setLabelToolTip(const QString& toolTip) { m_label->setToolTip(toolTip); }

void PropertyRow::setNote(const QString& note, int fixedWidth, const QString& toolTip) {
    m_note->setText(note);
    m_note->setToolTip(toolTip.isEmpty() ? note : toolTip);
    m_note->setVisible(!note.isEmpty());
    if (fixedWidth > 0) {
        usdcc::ui::scaled::fixedWidth(m_note, fixedWidth);
    }
}

void PropertyRow::setNoteSeverity(const QString& severity) {
    if (m_note->property("severity").toString() == severity) return;
    m_note->setProperty("severity", severity);
    repolish(m_note);
}

QString PropertyRow::note() const { return m_note->text(); }

void PropertyRow::setSubLine(const QString& text, const QString& toolTip, SubLineTone tone) {
    m_subLine->setText(text);
    m_subLine->setToolTip(toolTip.isEmpty() ? text : toolTip);
    // The asset field's red, or the app's amber (theme/app.qss).
    m_subLine->setProperty("unresolved", tone == SubLineTone::Error);
    m_subLine->setProperty("caution", tone == SubLineTone::Caution);
    repolish(m_subLine);
    m_subLine->setVisible(!text.isEmpty());
}

void PropertyRow::setUnused(bool unused) {
    if (!unused) {
        setGraphicsEffect(nullptr);  // deletes the effect
        return;
    }
    // An opacity effect rather than per-widget styling: it dims the label,
    // every kind of editor (several paint themselves) and the note alike.
    auto* effect = new QGraphicsOpacityEffect(this);
    effect->setOpacity(0.5);
    setGraphicsEffect(effect);
}

void PropertyRow::setUnauthored(bool unauthored) {
    m_label->setProperty("unauthored", unauthored);
    repolish(m_label);
}

void PropertyRow::setAnimated(bool animated) {
    m_animated = animated;
    updateBadge();
    updateReadOnly();
}

void PropertyRow::setConnectedSource(const QString& text, const QString& fullPath) {
    m_connectedSource = text;
    m_sourceLink->setText(text);
    m_sourceLink->setToolTip(text.isEmpty() ? QString()
                                            : tr("The value comes from %1. Click to select it.")
                                                  .arg(fullPath.isEmpty() ? text : fullPath));
    m_sourceLink->setVisible(!text.isEmpty());
    updateReadOnly();
}

void PropertyRow::setReadOnly(bool readOnly) {
    m_readOnly = readOnly;
    updateReadOnly();
}

void PropertyRow::updateReadOnly() {
    // Animated is editable: an edit sets a key at the frame shown (docs/done/ANIMATION.md §4.5).
    m_editor->setReadOnly(m_readOnly || !m_connectedSource.isEmpty());
    m_keyButton->setEnabled(!m_readOnly && m_connectedSource.isEmpty());
}

void PropertyRow::setKeyState(KeyState state) {
    m_keyState = state;
    const bool shown = state != KeyState::None;
    if (shown == m_keyButton->isHidden()) {
        m_keyButton->setVisible(shown);
        setLabelWidth(m_labelWidth);
    }
    switch (state) {
        case KeyState::None:
            break;
        case KeyState::Static:
            m_keyButton->setText(QString(QChar(0x25C7)));  // ◇
            m_keyButton->setToolTip(tr("Set a key at this frame"));
            break;
        case KeyState::Animated:
            m_keyButton->setText(QString(QChar(0x25C7)));
            m_keyButton->setToolTip(tr("Animated. Set a key at this frame; an edit here sets one too"));
            break;
        case KeyState::KeyedHere:
            m_keyButton->setText(QString(QChar(0x25C6)));  // ◆
            m_keyButton->setToolTip(tr("A key at this frame. Click to remove it"));
            break;
    }
    m_keyButton->setProperty("keyState", state == KeyState::Static     ? QStringLiteral("static")
                                         : state == KeyState::Animated ? QStringLiteral("animated")
                                                                       : QStringLiteral("keyed"));
    repolish(m_keyButton);
    updateBadge();
}

void PropertyRow::updateBadge() {
    QString text;
    QString tip;
    // A connection shows its source as a link under the value instead; with a key button,
    // that says it.
    if (m_animated && m_keyState == KeyState::None) {
        text = tr("animated");
        tip = tr("This attribute is animated: an edit sets a key at the frame shown.");
    }
    m_badge->setText(text);
    m_badge->setToolTip(tip);
    m_badge->setVisible(!text.isEmpty());
}

void PropertyRow::contextMenuEvent(QContextMenuEvent* event) {
    QMenu menu(window());
    populateMenu(&menu);
    menu.exec(event->globalPos());
}

void PropertyRow::populateMenu(QMenu* menuToFill) {
    QMenu& menu = *menuToFill;
    if (m_valueEntries != ValueEntries::None) {
        ValueMenuOptions options;
        options.from = m_propertyPath;
        options.details = m_copyDetails;
        options.paste = m_valueEntries == ValueEntries::CopyAndPaste;
        // Its value has no effect while it is connected.
        if (!m_connectedSource.isEmpty()) options.whyNotPaste = tr("The value comes from %1").arg(m_connectedSource);
        addValueActions(&menu, m_editor, options);
    }
    if (m_clipboardMenu) m_clipboardMenu(&menu);
    QAction* copyPath = menu.addAction(tr("Copy Property Path"), this,
                                       [this]() { QApplication::clipboard()->setText(m_propertyPath); });
    copyPath->setEnabled(!m_propertyPath.isEmpty());
    menu.addSeparator();
    QAction* reset = menu.addAction(tr("Reset to Default"), this, [this]() { Q_EMIT resetRequested(); });
    reset->setEnabled(m_resettable && !m_editor->isReadOnly());
    if (m_keyState != KeyState::None) {
        const bool editable = m_keyButton->isEnabled();
        menu.addSeparator();
        QAction* setKey = menu.addAction(tr("Set Key"), this, [this]() { Q_EMIT setKeyRequested(); });
        setKey->setEnabled(editable && m_keyState != KeyState::KeyedHere);
        QAction* removeKey = menu.addAction(tr("Remove Key"), this, [this]() { Q_EMIT removeKeyRequested(); });
        removeKey->setEnabled(editable && m_keyState == KeyState::KeyedHere);
        QAction* removeAnimation =
            menu.addAction(tr("Remove Animation"), this, [this]() { Q_EMIT removeAnimationRequested(); });
        removeAnimation->setEnabled(editable && m_keyState != KeyState::Static);
    }
    if (m_extraMenu) {
        menu.addSeparator();
        m_extraMenu(&menu);
    }
}

}  // namespace usdcc::usd::properties
