#pragma once

#include "usdcc/core/export.h"

#include <QPlainTextEdit>

namespace usdcc::ui {

// A monospace QPlainTextEdit for code (font family from theme/app.qss,
// #codeView, or a subclass's own object name), without wrapping, with
//   - a line-number gutter, painting only the lines on screen;
//   - the cursor's line highlighted;
//   - optionally, indenting as you type (setAutoIndent()): a new line keeps the
//     line's indentation, one more after an opening {, ( or [, and a closing
//     one typed first on a line takes one off.
// The Script Editor's CodeEditor is built on it. For very big read-only text
// see LineView, whose gutter and current line look the same.
class USDCC_UI_API TextView : public QPlainTextEdit {
    Q_OBJECT

public:
    explicit TextView(QWidget* parent = nullptr);

    // Off by default. One level is `indent` spaces.
    void setAutoIndent(bool on, int indent = 4);
    bool autoIndent() const { return m_autoIndent; }

protected:
    void resizeEvent(QResizeEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    friend class LineNumberArea;
    int lineNumberAreaWidth() const;
    void paintLineNumbers(QPaintEvent* event);
    void updateLineNumberMargin();
    void updateLineNumberArea(const QRect& rect, int dy);
    void highlightCurrentLine();

    QWidget* m_lineNumbers;
    bool m_autoIndent = false;
    int m_indent = 4;
};

}  // namespace usdcc::ui
