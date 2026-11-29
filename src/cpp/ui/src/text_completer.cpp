#include "usdcc/ui/text_completer.h"

#include <QApplication>
#include <QKeyEvent>
#include <QListView>
#include <QPainter>
#include <QPlainTextEdit>
#include <QScreen>
#include <QScrollBar>
#include <QStandardItemModel>
#include <QStyledItemDelegate>
#include <QTextBlock>
#include <QTextCursor>
#include <QTimer>

#include <algorithm>

namespace usdcc::ui {

namespace {
constexpr int kKindRole = Qt::UserRole + 1;
constexpr int kMaxRows = 10;

// An item's text on the left and its kind, dim, on the right.
class CompletionDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        QStyledItemDelegate::paint(painter, option, index);
        const QString kind = index.data(kKindRole).toString();
        if (kind.isEmpty()) return;
        painter->save();
        QColor ink = option.palette.color(option.state & QStyle::State_Selected ? QPalette::HighlightedText : QPalette::Text);
        ink.setAlpha(120);
        painter->setPen(ink);
        const QRect area = option.rect.adjusted(0, 0, -6, 0);
        painter->drawText(area, Qt::AlignRight | Qt::AlignVCenter, kind);
        painter->restore();
    }

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        QSize size = QStyledItemDelegate::sizeHint(option, index);
        const QString kind = index.data(kKindRole).toString();
        if (!kind.isEmpty()) size.rwidth() += option.fontMetrics.horizontalAdvance(kind) + 24;
        return size;
    }
};
}  // namespace

TextCompleter::TextCompleter(QPlainTextEdit* editor, Provider provider)
    : QObject(editor), m_editor(editor), m_provider(std::move(provider)) {
    // A window of its own, so it isn't clipped by the editor, that never takes the focus:
    // the editor keeps the keyboard and this filter steers the list.
    m_popup = new QListView;
    m_popup->setObjectName(QStringLiteral("completionPopup"));
    m_popup->setWindowFlags(Qt::ToolTip | Qt::FramelessWindowHint);
    m_popup->setAttribute(Qt::WA_ShowWithoutActivating);
    m_popup->setFocusPolicy(Qt::NoFocus);
    m_popup->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_popup->setSelectionMode(QAbstractItemView::SingleSelection);
    m_popup->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_popup->setUniformItemSizes(true);
    m_popup->setItemDelegate(new CompletionDelegate(m_popup));
    m_popup->setFont(editor->font());
    m_model = new QStandardItemModel(m_popup);
    m_popup->setModel(m_model);
    connect(m_popup, &QListView::clicked, this, [this](const QModelIndex& index) {
        m_popup->setCurrentIndex(index);
        accept();
    });

    editor->installEventFilter(this);
    connect(editor->document(), &QTextDocument::contentsChange, this, &TextCompleter::onContentsChange);
    connect(editor, &QPlainTextEdit::cursorPositionChanged, this, [this]() {
        if (!isVisible() || m_inserting) return;
        // Moved off what's being completed: closed.
        const int position = m_editor->textCursor().position();
        if (position < m_start || m_editor->document()->findBlock(position) != m_editor->document()->findBlock(m_start)) hide();
    });
    connect(editor->verticalScrollBar(), &QScrollBar::valueChanged, this, [this]() { hide(); });
    connect(editor->horizontalScrollBar(), &QScrollBar::valueChanged, this, [this]() { hide(); });
}

TextCompleter::~TextCompleter() { delete m_popup; }

bool TextCompleter::isVisible() const { return m_popup->isVisible(); }

void TextCompleter::hide() {
    m_popup->hide();
    m_explicit = false;
}

bool TextCompleter::complete(bool explicitly) {
    m_explicit = explicitly;
    return update(explicitly);
}

void TextCompleter::onContentsChange(int position, int removed, int added) {
    Q_UNUSED(position);
    if (m_inserting) return;
    // Once the edit is done and the cursor where it ends.
    const bool typed = added == 1 && removed == 0;
    if (!isVisible() && !typed) return;
    // While open it follows what's typed; asked for (Ctrl+Space), it stays open with less.
    QTimer::singleShot(0, this, [this]() {
        if (m_inserting) return;
        update(m_explicit);
    });
}

bool TextCompleter::update(bool explicitly) {
    const QTextCursor cursor = m_editor->textCursor();
    if (cursor.hasSelection() || !m_provider) {
        hide();
        return false;
    }
    const int position = cursor.position();
    const Completions offered = m_provider(m_editor, position, explicitly);
    if (offered.items.isEmpty() || offered.start > position) {
        hide();
        return false;
    }
    QTextCursor typedCursor(m_editor->document());
    typedCursor.setPosition(offered.start);
    typedCursor.setPosition(position, QTextCursor::KeepAnchor);
    const QString typed = typedCursor.selectedText();

    // Prefix matches first, in the provider's order; then the rest that contain what's typed.
    QList<const Completion*> first;
    QList<const Completion*> then;
    for (const Completion& item : offered.items) {
        if (item.text.startsWith(typed, Qt::CaseInsensitive)) {
            first.append(&item);
        } else if (!typed.isEmpty() && item.text.contains(typed, Qt::CaseInsensitive)) {
            then.append(&item);
        }
    }
    first.append(then);
    // Nothing more to put in: the only match is what's typed already.
    if (first.isEmpty() || (first.size() == 1 && first.front()->text == typed)) {
        hide();
        return false;
    }
    m_start = offered.start;
    const QString keep = currentText();
    m_model->clear();
    int row = 0;
    for (int i = 0; i < first.size(); ++i) {
        auto* item = new QStandardItem(first[i]->text);
        item->setData(first[i]->kind, kKindRole);
        if (!first[i]->detail.isEmpty()) item->setToolTip(first[i]->detail);
        m_model->appendRow(item);
        if (first[i]->text == keep) row = i;
    }
    m_popup->setCurrentIndex(m_model->index(row, 0));
    place();
    return true;
}

void TextCompleter::place() {
    QTextCursor at(m_editor->document());
    at.setPosition(m_start);
    const QRect caret = m_editor->cursorRect(at);
    const int rows = std::min(kMaxRows, m_model->rowCount());
    const int rowHeight = std::max(m_popup->sizeHintForRow(0), m_popup->fontMetrics().height() + 2);
    int width = 0;
    for (int i = 0; i < m_model->rowCount() && i < 200; ++i) width = std::max(width, m_popup->sizeHintForIndex(m_model->index(i, 0)).width());
    const int frame = 2 * m_popup->frameWidth();
    const int scroll = m_model->rowCount() > kMaxRows ? m_popup->verticalScrollBar()->sizeHint().width() : 0;
    const QSize size(std::clamp(width + frame + scroll + 8, 160, 560), rows * rowHeight + frame);
    QPoint below = m_editor->viewport()->mapToGlobal(caret.bottomLeft());
    // Above the line when there's no room under it.
    if (const QScreen* screen = m_editor->screen()) {
        const QRect available = screen->availableGeometry();
        if (below.y() + size.height() > available.bottom()) {
            below.setY(m_editor->viewport()->mapToGlobal(caret.topLeft()).y() - size.height());
        }
        below.setX(std::min(below.x(), available.right() - size.width()));
    }
    m_popup->setGeometry(QRect(below, size));
    if (!m_popup->isVisible()) m_popup->show();
    m_popup->scrollTo(m_popup->currentIndex());
}

QStringList TextCompleter::shownTexts() const {
    QStringList texts;
    if (!isVisible()) return texts;
    for (int i = 0; i < m_model->rowCount(); ++i) texts.append(m_model->item(i)->text());
    return texts;
}

QString TextCompleter::currentText() const {
    if (!isVisible()) return QString();
    const QModelIndex index = m_popup->currentIndex();
    return index.isValid() ? index.data().toString() : QString();
}

void TextCompleter::setCurrentRow(int row) {
    if (row >= 0 && row < m_model->rowCount()) m_popup->setCurrentIndex(m_model->index(row, 0));
}

bool TextCompleter::accept() {
    const QString text = currentText();
    if (text.isEmpty()) {
        hide();
        return false;
    }
    QTextCursor cursor = m_editor->textCursor();
    const int position = cursor.position();
    m_inserting = true;
    cursor.setPosition(std::min(m_start, position));
    cursor.setPosition(position, QTextCursor::KeepAnchor);
    cursor.insertText(text);
    m_editor->setTextCursor(cursor);
    m_inserting = false;
    hide();
    return true;
}

bool TextCompleter::eventFilter(QObject* watched, QEvent* event) {
    if (watched != m_editor) return QObject::eventFilter(watched, event);
    switch (event->type()) {
        case QEvent::KeyPress: {
            auto* key = static_cast<QKeyEvent*>(event);
            // Ctrl+Space; on macOS the Control key (Cmd+Space is the system's).
            const Qt::KeyboardModifiers mods = key->modifiers();
            if (key->key() == Qt::Key_Space && (mods & (Qt::ControlModifier | Qt::MetaModifier))) {
                complete(true);
                return true;
            }
            if (!isVisible()) break;
            const int rows = m_model->rowCount();
            const int row = m_popup->currentIndex().row();
            switch (key->key()) {
                case Qt::Key_Up: setCurrentRow(row <= 0 ? rows - 1 : row - 1); return true;
                case Qt::Key_Down: setCurrentRow(row + 1 >= rows ? 0 : row + 1); return true;
                case Qt::Key_PageUp: setCurrentRow(std::max(0, row - kMaxRows)); return true;
                case Qt::Key_PageDown: setCurrentRow(std::min(rows - 1, row + kMaxRows)); return true;
                case Qt::Key_Tab:
                case Qt::Key_Return:
                case Qt::Key_Enter:
                    if (!(mods & (Qt::ControlModifier | Qt::ShiftModifier))) {
                        accept();
                        return true;
                    }
                    hide();
                    break;
                case Qt::Key_Escape: hide(); return true;
                default: break;
            }
            break;
        }
        // Ctrl+Return and Esc are the view's shortcuts otherwise: while the list is open,
        // they're the list's.
        case QEvent::ShortcutOverride: {
            if (!isVisible()) break;
            auto* key = static_cast<QKeyEvent*>(event);
            if (key->key() == Qt::Key_Escape ||
                ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter || key->key() == Qt::Key_Tab) &&
                 !(key->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)))) {
                event->accept();
                return true;
            }
            break;
        }
        case QEvent::FocusOut:
        case QEvent::Hide: hide(); break;
        default: break;
    }
    return QObject::eventFilter(watched, event);
}

}  // namespace usdcc::ui
