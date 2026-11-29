#include "usdcc/ui/text_view.h"
#include "usdcc/ui/theme.h"

#include <QKeyEvent>
#include <QPainter>
#include <QTextBlock>

#include <algorithm>

namespace usdcc::ui {

namespace {
// Between the gutter and column 0, as LineView has it (line_view.cpp), so the two line up.
constexpr int kTextMargin = 6;
}  // namespace

// The gutter left of the text; paints through the view.
class LineNumberArea : public QWidget {
public:
    explicit LineNumberArea(TextView* view) : QWidget(view), m_view(view) {}
    QSize sizeHint() const override { return {m_view->lineNumberAreaWidth(), 0}; }

protected:
    void paintEvent(QPaintEvent* event) override { m_view->paintLineNumbers(event); }

private:
    TextView* m_view;
};

TextView::TextView(QWidget* parent) : QPlainTextEdit(parent), m_lineNumbers(new LineNumberArea(this)) {
    setObjectName(QStringLiteral("codeView"));  // monospace, from theme/app.qss
    setLineWrapMode(QPlainTextEdit::NoWrap);
    // The text from the top edge and kTextMargin right of the gutter, as in LineView: the
    // document's own margin would push it 4 px down and in. The gap is the gutter's to paint.
    document()->setDocumentMargin(0);
    connect(this, &QPlainTextEdit::blockCountChanged, this, &TextView::updateLineNumberMargin);
    connect(this, &QPlainTextEdit::updateRequest, this, &TextView::updateLineNumberArea);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, &TextView::highlightCurrentLine);
    updateLineNumberMargin();
    highlightCurrentLine();
    theme::onChanged(this, [this]() { highlightCurrentLine(); });
}

int TextView::lineNumberAreaWidth() const {
    const int digits = std::max(3, static_cast<int>(QString::number(std::max(1, blockCount())).size()));
    return fontMetrics().horizontalAdvance(u'9') * digits + fontMetrics().horizontalAdvance(u' ') * 2;
}

void TextView::updateLineNumberMargin() { setViewportMargins(lineNumberAreaWidth() + kTextMargin, 0, 0, 0); }

void TextView::updateLineNumberArea(const QRect& rect, int dy) {
    if (dy) {
        m_lineNumbers->scroll(0, dy);
    } else {
        m_lineNumbers->update(0, rect.y(), m_lineNumbers->width(), rect.height());
    }
    if (rect.contains(viewport()->rect())) updateLineNumberMargin();
}

void TextView::resizeEvent(QResizeEvent* event) {
    QPlainTextEdit::resizeEvent(event);
    const QRect area = contentsRect();
    m_lineNumbers->setGeometry(QRect(area.left(), area.top(), lineNumberAreaWidth() + kTextMargin, area.height()));
}

void TextView::paintLineNumbers(QPaintEvent* event) {
    // The theme's header surface and muted text (resources/theme/app.qss).
    QPainter painter(m_lineNumbers);
    // The view's font: the area is a widget of its own, which the stylesheet would give the UI font.
    painter.setFont(font());
    const int gutter = lineNumberAreaWidth();
    painter.fillRect(event->rect(), theme::color(theme::Token::SurfaceBar));
    // The gap before the text is the text's background, with the current line's highlight.
    painter.fillRect(QRect(gutter, event->rect().top(), kTextMargin, event->rect().height()),
                     theme::color(theme::Token::SurfacePanel));
    {
        const QTextBlock current = textCursor().block();
        const QRectF line = blockBoundingGeometry(current).translated(contentOffset());
        if (current.isVisible()) {
            painter.fillRect(QRectF(gutter, line.top(), kTextMargin, line.height()), theme::color(theme::Token::Overlay, 10));
        }
    }
    QTextBlock block = firstVisibleBlock();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    int bottom = top + qRound(blockBoundingRect(block).height());
    const int current = textCursor().blockNumber();
    const int right = gutter - fontMetrics().horizontalAdvance(u' ');
    while (block.isValid() && top <= event->rect().bottom()) {
        if (block.isVisible() && bottom >= event->rect().top()) {
            painter.setPen(block.blockNumber() == current ? theme::color(theme::Token::Ink, 191) : theme::color(theme::Token::Ink, 89));
            painter.drawText(0, top, right, bottom - top, Qt::AlignRight | Qt::AlignVCenter,
                             QString::number(block.blockNumber() + 1));
        }
        block = block.next();
        top = bottom;
        bottom = top + qRound(blockBoundingRect(block).height());
    }
}

void TextView::setAutoIndent(bool on, int indent) {
    m_autoIndent = on;
    m_indent = std::max(1, indent);
}

void TextView::keyPressEvent(QKeyEvent* event) {
    const Qt::KeyboardModifiers mods = event->modifiers() & ~Qt::KeypadModifier;
    if (!m_autoIndent || isReadOnly() || (mods & ~Qt::ShiftModifier)) {
        QPlainTextEdit::keyPressEvent(event);
        return;
    }
    QTextCursor cursor = textCursor();
    const QString line = cursor.block().text();
    const int column = cursor.positionInBlock();
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        // The line's indentation, one more after an opener, and none of the spaces after the cursor.
        int spaces = 0;
        while (spaces < line.size() && line[spaces] == u' ') ++spaces;
        spaces = std::min(spaces, column);
        const QString before = line.left(column).trimmed();
        if (!before.isEmpty() && QStringLiteral("{([").contains(before.back())) spaces += m_indent;
        cursor.beginEditBlock();
        cursor.removeSelectedText();
        while (!cursor.atBlockEnd() && cursor.block().text().at(cursor.positionInBlock()) == u' ') cursor.deleteChar();
        cursor.insertText(u'\n' + QString(spaces, u' '));
        cursor.endEditBlock();
        setTextCursor(cursor);
        ensureCursorVisible();
        return;
    }
    const QString typed = event->text();
    if (typed.size() == 1 && QStringLiteral("})]").contains(typed[0]) && !cursor.hasSelection() &&
        line.left(column).trimmed().isEmpty() && column > 0) {
        // A closer first on its line: one level less.
        cursor.beginEditBlock();
        const int remove = std::min(m_indent, column);
        cursor.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor, remove);
        cursor.removeSelectedText();
        cursor.insertText(typed);
        cursor.endEditBlock();
        setTextCursor(cursor);
        return;
    }
    QPlainTextEdit::keyPressEvent(event);
}

void TextView::highlightCurrentLine() {
    QTextEdit::ExtraSelection line;
    line.format.setBackground(theme::color(theme::Token::Overlay, 10));
    line.format.setProperty(QTextFormat::FullWidthSelection, true);
    line.cursor = textCursor();
    line.cursor.clearSelection();
    setExtraSelections({line});
    m_lineNumbers->update();
}

}  // namespace usdcc::ui
