#include "usdcc/usd/usda_view.h"
#include "usdcc/ui/theme.h"
#include "usdcc/usd/asset_settings.h"

#include "usdcc/usd/asset_servers.h"

#include "usdcc/assets/caching_resolver.h"
#include "usdcc/assets/no_wait.h"
#include "usdcc/core/worker.h"
#include "usdcc/usd/asset_answers.h"

#include <pxr/usd/ar/resolverContextBinder.h>

#include "usdcc/ui/file_manager.h"
#include "usdcc/ui/find_line_edit.h"
#include "usdcc/ui/line_view.h"
#include "usdcc/ui/text_completer.h"
#include "usdcc/ui/text_view.h"
#include "usdcc/ui/toolbar_height.h"
#include "usdcc/ui/panel_icon_button.h"
#include "usdcc/ui/scaled_metrics.h"
#include "usdcc/usd/layer_stack.h"
#include "usdcc/usd/prim_context_menu.h"
#include "usdcc/usd/prim_tree_dialog.h"
#include "usdcc/usd/properties/property_row.h"
#include "usdcc/usd/usda_completion.h"
#include "usdcc/usd/usda_preview_dialog.h"
#include "usdcc/usd/usda_syntax.h"

#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/sdf/fileFormat.h>
#include <pxr/base/tf/errorMark.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/layerUtils.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdUtils/flattenLayerStack.h>

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QLockFile>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QTextDocument>
#include <QTextCursor>
#include <QTextBlock>
#include <QSyntaxHighlighter>
#include <QSignalBlocker>
#include <QRegularExpression>
#include <QMessageBox>
#include <QScrollBar>
#include <QShortcut>
#include <QStyle>
#include <QStandardItemModel>
#include <QTemporaryFile>
#include <QTextCharFormat>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string_view>
#include <utility>

namespace usdcc::usd {

namespace {
constexpr int kKindRole = Qt::UserRole;
constexpr int kIdentifierRole = Qt::UserRole + 1;

// An asset link's path without its @ (or @@@) quotes; a prim link's without < >.
QString linkTarget(const usdcc::ui::LineView::Link& link) {
    QString text = link.text;
    if (link.kind == UsdaView::AssetLink) {
        const int quotes = text.startsWith(QLatin1String("@@@")) ? 3 : 1;
        return text.mid(quotes, std::max(0, int(text.size()) - 2 * quotes));
    }
    if (text.startsWith(u'<')) text.remove(0, 1);
    if (text.endsWith(u'>')) text.chop(1);
    return text;
}

// A prim path as written in the text as the prim it names: without a variant
// selection or a property. Empty if it isn't an absolute path.
PXR_NS::SdfPath primPathOf(const QString& text) {
    const std::string string = text.toStdString();
    if (!PXR_NS::SdfPath::IsValidPathString(string)) return {};
    const PXR_NS::SdfPath path = PXR_NS::SdfPath(string).StripAllVariantSelections().GetPrimPath();
    return path.IsAbsolutePath() ? path : PXR_NS::SdfPath();
}

QString qs(const std::string& text) { return QString::fromStdString(text); }

// The editor's highlighting (§7): each block from the state the one before left, as
// usda::tokenize() goes on from line to line.
class UsdaHighlighter final : public QSyntaxHighlighter {
public:
    explicit UsdaHighlighter(QTextDocument* document) : QSyntaxHighlighter(document) {}

protected:
    void highlightBlock(const QString& text) override;
};

QTextCharFormat formatFor(usda::Token kind) {
    // The Script Editor's palette (python_highlighter.cpp), so both read alike.
    QTextCharFormat format;
    switch (kind) {
        case usda::Token::Keyword: format.setForeground(usdcc::ui::theme::color(usdcc::ui::theme::Token::SyntaxKeyword)); break;
        case usda::Token::Type: format.setForeground(usdcc::ui::theme::color(usdcc::ui::theme::Token::SyntaxBuiltin)); break;
        case usda::Token::String: format.setForeground(usdcc::ui::theme::color(usdcc::ui::theme::Token::SyntaxString)); break;
        case usda::Token::AssetPath:
            format.setForeground(usdcc::ui::theme::color(usdcc::ui::theme::Token::SyntaxString));
            format.setFontUnderline(true);
            break;
        case usda::Token::Path: format.setForeground(usdcc::ui::theme::color(usdcc::ui::theme::Token::SyntaxPath)); break;
        case usda::Token::Number: format.setForeground(usdcc::ui::theme::color(usdcc::ui::theme::Token::SyntaxNumber)); break;
        case usda::Token::Key: format.setForeground(usdcc::ui::theme::color(usdcc::ui::theme::Token::SyntaxKey)); break;
        case usda::Token::Comment:
            format.setForeground(usdcc::ui::theme::color(usdcc::ui::theme::Token::Ink, 102));
            format.setFontItalic(true);
            break;
    }
    return format;
}

void UsdaHighlighter::highlightBlock(const QString& text) {
    const int previous = previousBlockState();
    usda::State state = previous < 0 ? usda::Outside : usda::State(previous);
    for (const usda::Span& span : usda::tokenize(text, &state)) setFormat(span.start, span.length, formatFor(span.kind));
    setCurrentBlockState(int(state));
}

// The line a USDA parse error names, 1-based; 0 when it names none. Sdf's parser says
// "<file>:<line>:<column>: <what>" (no file for a string), others "... line 12 ...".
// The "<file>:<line>:<column>:" is taken off `message`.
int parseErrorLine(QString* message) {
    static const QRegularExpression located(QStringLiteral("^[^\\n]*?:(\\d+):\\d+:\\s*"));
    QRegularExpressionMatch match = located.match(*message);
    if (match.hasMatch()) {
        message->remove(0, match.capturedLength(0));
        return match.captured(1).toInt();
    }
    static const QRegularExpression line(QStringLiteral("\\bline (\\d+)"));
    match = line.match(*message);
    return match.hasMatch() ? match.captured(1).toInt() : 0;
}

// A text file's content (whatever its extension: .usd can be either), false
// if it isn't one. Reading it takes a fraction of ExportToString() (§9.2).
bool readTextFile(const QString& path, std::string* text) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.peek(5) != "#usda") return false;
    const qint64 size = file.size();
    text->resize(std::size_t(size));
    if (file.read(text->data(), size) != size) {
        text->clear();
        return false;
    }
    return true;
}

// Whether `path` is a text USDA file (whatever its extension), without reading it.
bool isTextFile(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) && file.peek(5) == "#usda";
}

// The size of a layer's file; 0 for an anonymous layer or one with no file.
std::size_t layerFileBytes(const PXR_NS::SdfLayerHandle& layer) {
    if (!layer || layer->IsAnonymous() || layer->GetRealPath().empty()) return 0;
    const QFileInfo info(QString::fromStdString(layer->GetRealPath()));
    return info.exists() ? std::size_t(info.size()) : 0;
}

// A layer's text as it is in its file, when that's the same as the layer: a
// text file with no unsaved changes. False when it has to be exported.
bool readLayerFile(const PXR_NS::SdfLayerHandle& layer, std::string* text) {
    if (!layer || layer->IsAnonymous() || layer->IsDirty() || layer->GetRealPath().empty()) return false;
    return readTextFile(QString::fromStdString(layer->GetRealPath()), text);
}

// A bar under the text: a message and buttons. Styled as the panel toolbar, or by
// theme/app.qss as `objectName`.
QWidget* makeBar(QWidget* parent, QLabel** label, const QString& objectName = QStringLiteral("panelToolbar")) {
    auto* bar = new QWidget(parent);
    bar->setObjectName(objectName);
    bar->setAttribute(Qt::WA_StyledBackground);
    auto* layout = new QHBoxLayout(bar);
    usdcc::ui::scaled::margins(layout, 8, 3, 8, 3);
    *label = new QLabel(bar);
    layout->addWidget(*label, 1);
    bar->setVisible(false);
    return bar;
}

// A button that doesn't take Enter when it's in a dialog.
QPushButton* barButton(const QString& text, QWidget* parent) {
    auto* button = new QPushButton(text, parent);
    button->setAutoDefault(false);
    return button;
}
}  // namespace

namespace {
// The views alive, for releaseFiles().
std::vector<UsdaView*>& liveViews() {
    static std::vector<UsdaView*> views;
    return views;
}
}  // namespace

UsdaView::UsdaView(Host host, QWidget* parent) : QWidget(parent), m_host(std::move(host)) {
    liveViews().push_back(this);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* toolbar = new QWidget(this);
    toolbar->setObjectName(QStringLiteral("panelToolbar"));  // styled by theme/app.qss
    toolbar->setAttribute(Qt::WA_StyledBackground);
    auto* toolbarLayout = new QHBoxLayout(toolbar);
    if (m_host.addControls) m_host.addControls(toolbarLayout);
    toolbarLayout->addWidget(new QLabel(tr("Show:"), toolbar));
    m_show = new QComboBox(toolbar);
    m_show->setToolTip(tr("A layer of the stage's layer stack, or the stage flattened"));
    m_show->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    toolbarLayout->addWidget(m_show);
    m_backButton = new usdcc::ui::PanelIconButton(QString(), tr("Back (Alt+Left)"), toolbar);
    m_backButton->setText(QString::fromUtf8("\xE2\x97\x80"));  // ◀
    m_forwardButton = new usdcc::ui::PanelIconButton(QString(), tr("Forward (Alt+Right)"), toolbar);
    m_forwardButton->setText(QString::fromUtf8("\xE2\x96\xB6"));  // ▶
    connect(m_backButton, &QToolButton::clicked, this, &UsdaView::back);
    connect(m_forwardButton, &QToolButton::clicked, this, &UsdaView::forward);
    toolbarLayout->addWidget(m_backButton);
    toolbarLayout->addWidget(m_forwardButton);
    toolbarLayout->addStretch(1);
    // Editing (§7): offered by the panel, not the Show USDA dialog.
    // Edit Text, while read-only; gone while editing, when the bar under the editor has Save
    // (or Apply), Revert and Cancel (§11.7).
    m_editButton = new QToolButton(toolbar);
    m_editButton->setObjectName(QStringLiteral("usdaEditButton"));
    m_editButton->setText(tr("Edit Text"));
    m_editButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    m_editButton->setVisible(m_host.editable);
    connect(m_editButton, &QToolButton::clicked, this, [this]() { startEditing(); });
    toolbarLayout->addWidget(m_editButton);
    auto* refreshButton = new usdcc::ui::PanelIconButton(QStringLiteral(":/usdcc/theme/reload.png"), tr("Refresh (F5)"), toolbar);
    connect(refreshButton, &QToolButton::clicked, this, &UsdaView::refresh);
    toolbarLayout->addWidget(refreshButton);

    m_text = new usdcc::ui::LineView(this);
    // Each line coloured on its own when it comes on screen, from the state
    // the scan found for it.
    m_text->setLineFormatter([this](int line, const QString& text) {
        usda::State state = line < int(m_lineStates.size()) ? usda::State(m_lineStates[line]) : usda::Outside;
        QList<QTextLayout::FormatRange> ranges;
        for (const usda::Span& span : usda::tokenize(text, &state)) {
            ranges.append({span.start, span.length, formatFor(span.kind)});
        }
        return ranges;
    });
    // Asset paths and prim paths are links (§6).
    m_text->setLinkFinder(
        [this](int line, const QString& text) {
            usda::State state = line < int(m_lineStates.size()) ? usda::State(m_lineStates[line]) : usda::Outside;
            QList<usdcc::ui::LineView::Link> links;
            for (const usda::Span& span : usda::tokenize(text, &state)) {
                if (span.kind != usda::Token::AssetPath && span.kind != usda::Token::Path) continue;
                usdcc::ui::LineView::Link link;
                link.start = span.start;
                link.length = span.length;
                link.kind = span.kind == usda::Token::AssetPath ? AssetLink : PrimLink;
                links.append(link);
            }
            return links;
        },
        [this](const usdcc::ui::LineView::Link& link) { return linkToolTip(link); });
    connect(&usdcc::usd::AssetAnswers::instance(), &usdcc::usd::AssetAnswers::changed, this, [this]() {
        if (m_pendingLink.isEmpty()) return;
        const QString link = std::exchange(m_pendingLink, QString());
        if (m_pendingLinkSource.kind == m_source.kind && m_pendingLinkSource.identifier == m_source.identifier) openLink(link, m_pendingLinkInNew);
    });
    connect(m_text, &usdcc::ui::LineView::linkActivated, this, &UsdaView::onLinkActivated);
    connect(m_text, &usdcc::ui::LineView::linkMenuRequested, this, &UsdaView::populateLinkMenu);

    // Find: under the toolbar, shown by Ctrl+F.
    m_findBar = new QWidget(this);
    m_findBar->setObjectName(QStringLiteral("panelToolbar"));
    m_findBar->setAttribute(Qt::WA_StyledBackground);
    auto* findLayout = new QHBoxLayout(m_findBar);
    usdcc::ui::scaled::margins(findLayout, 8, 3, 8, 3);
    auto* findText = new usdcc::ui::FindLineEdit(m_findBar);
    m_findText = findText;
    m_findText->setPlaceholderText(tr("Find"));
    m_findText->setClearButtonEnabled(true);
    findText->onEnter = [this](bool backward) { findNext(backward); };
    findText->onEscape = [this]() { closeFind(); };
    m_findCount = new QLabel(m_findBar);
    m_findCount->setObjectName(QStringLiteral("propertyNote"));
    auto* previous = barButton(tr("Previous"), m_findBar);
    auto* next = barButton(tr("Next"), m_findBar);
    findLayout->addWidget(m_findText, 1);
    findLayout->addWidget(m_findCount);
    findLayout->addWidget(previous);
    findLayout->addWidget(next);
    QToolButton* close = properties::iconButton(QStringLiteral(":/usdcc/theme/close.png"), tr("Close (Esc)"), m_findBar);
    findLayout->addWidget(close);
    connect(close, &QToolButton::clicked, this, [this]() { closeFind(); });
    connect(previous, &QPushButton::clicked, this, [this]() { findNext(true); });
    connect(next, &QPushButton::clicked, this, [this]() { findNext(false); });
    m_findBar->setVisible(false);
    // After typing pauses: the first match from the cursor, and the count.
    m_findTimer = new QTimer(this);
    m_findTimer->setSingleShot(true);
    m_findTimer->setInterval(200);
    connect(m_findText, &QLineEdit::textChanged, m_findTimer, qOverload<>(&QTimer::start));
    connect(m_findTimer, &QTimer::timeout, this, [this]() {
        if (m_findText->text().isEmpty()) {
            m_findCount->clear();
            return;
        }
        // From the start of the current match, so the match being typed grows in place.
        m_text->setCursorPosition(std::min(m_text->cursorPosition(), m_text->anchorPosition()));
        findNext(false);
        startCounting();
    });

    QLabel* staleLabel = nullptr;
    // Amber, as a warning: the text no longer says what the stage does.
    m_staleBar = makeBar(this, &staleLabel, QStringLiteral("usdaStaleBar"));
    staleLabel->setText(QString::fromUtf8("\xE2\x9A\xA0  ") + tr("Out of date: the stage changed since this was shown."));  // ⚠
    auto* refreshNow = barButton(tr("Refresh"), m_staleBar);
    m_staleBar->layout()->addWidget(refreshNow);
    connect(refreshNow, &QPushButton::clicked, this, &UsdaView::refresh);
    m_limitBar = makeBar(this, &m_limitLabel);
    auto* showAllButton = barButton(tr("Show All"), m_limitBar);
    m_limitBar->layout()->addWidget(showAllButton);
    connect(showAllButton, &QPushButton::clicked, this, &UsdaView::showAll);
    // Before converting a big file (§5.1): the size, and Convert to go ahead.
    m_askBar = makeBar(this, &m_askLabel);
    m_askLabel->setWordWrap(true);
    auto* convertButton = barButton(tr("Convert"), m_askBar);
    convertButton->setObjectName(QStringLiteral("usdaConvertButton"));
    m_askBar->layout()->addWidget(convertButton);
    connect(convertButton, &QPushButton::clicked, this, &UsdaView::convert);
    m_askBar->setVisible(false);

    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("propertyNote"));
    m_status->setContentsMargins(8, 2, 8, 2);

    // The editor and its bar (§7), made now and hidden until Edit.
    m_editor = new usdcc::ui::TextView(this);
    m_editor->setObjectName(QStringLiteral("usdaEditor"));
    m_editor->setVisible(false);
    m_editor->setAutoIndent(true);
    new UsdaHighlighter(m_editor->document());
    // Completion as you type, and on Ctrl+Space (§11.4).
    m_completer = new usdcc::ui::TextCompleter(m_editor, [this](QPlainTextEdit*, int position, bool explicitly) {
        return completionsAt(position, explicitly);
    });
    m_editBar = makeBar(this, &m_editLabel, QStringLiteral("usdaEditBar"));
    m_editLabel->setWordWrap(true);
    auto* applyButton = barButton(tr("Apply"), m_editBar);
    m_applyButton = applyButton;
    applyButton->setObjectName(QStringLiteral("usdaApplyButton"));
    applyButton->setToolTip(tr("Write the text to the layer (Ctrl+Return): one undo step"));
    auto* revertButton = barButton(tr("Revert"), m_editBar);
    revertButton->setToolTip(tr("The layer's text again, dropping the edits"));
    auto* doneButton = barButton(tr("Cancel"), m_editBar);
    m_cancelButton = doneButton;
    doneButton->setObjectName(QStringLiteral("usdaCancelEditButton"));
    m_editBar->layout()->addWidget(applyButton);
    m_editBar->layout()->addWidget(revertButton);
    m_editBar->layout()->addWidget(doneButton);
    m_editBar->setVisible(false);
    connect(applyButton, &QPushButton::clicked, this, [this]() { apply(); });
    connect(revertButton, &QPushButton::clicked, this, [this]() { revert(); });
    connect(doneButton, &QPushButton::clicked, this, [this]() { cancelEditing(); });
    connect(m_editor->document(), &QTextDocument::modificationChanged, this, [this]() { updateEditUi(); });

    layout->addWidget(toolbar);
    layout->addWidget(m_findBar);
    layout->addWidget(m_askBar);
    layout->addWidget(m_text, 1);
    layout->addWidget(m_editor, 1);
    layout->addWidget(m_editBar);
    layout->addWidget(m_limitBar);
    layout->addWidget(m_staleBar);
    layout->addWidget(m_status);

    auto shortcut = [this](const QKeySequence& keys, std::function<void()> action) {
        auto* sc = new QShortcut(keys, this, nullptr, nullptr, Qt::WidgetWithChildrenShortcut);
        connect(sc, &QShortcut::activated, this, std::move(action));
    };
    shortcut(QKeySequence::Find, [this]() { showFind(); });
    shortcut(QKeySequence(Qt::CTRL | Qt::Key_G), [this]() { goToLine(); });
    shortcut(QKeySequence::Refresh, [this]() { refresh(); });
    shortcut(QKeySequence::FindNext, [this]() { findNext(false); });
    shortcut(QKeySequence::FindPrevious, [this]() { findNext(true); });
    shortcut(QKeySequence(Qt::CTRL | Qt::Key_Return), [this]() {
        if (m_editing) apply();
    });
    // Save, in the editor only: elsewhere Ctrl+S is the app's Save Stage, which steps aside
    // for a shortcut of a panel's own (docs/LAYER_EDITOR.md §5).
    auto* save = new QShortcut(QKeySequence::Save, m_editor, nullptr, nullptr, Qt::WidgetShortcut);
    connect(save, &QShortcut::activated, this, [this]() {
        if (m_editing) apply();
    });
    shortcut(QKeySequence::Back, [this]() { back(); });
    shortcut(QKeySequence::Forward, [this]() { forward(); });
    updateHistoryButtons();

    connect(m_show, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (m_fillingShow || index < 0) return;
        Source source;
        source.kind = Source::Kind(m_show->itemData(index, kKindRole).toInt());
        source.identifier = m_show->itemData(index, kIdentifierRole).toString().toStdString();
        setSource(source);
    });

    // Debounced: a drag sends many notices.
    m_autoRefresh = new QTimer(this);
    m_autoRefresh->setSingleShot(true);
    m_autoRefresh->setInterval(500);
    connect(m_autoRefresh, &QTimer::timeout, this, [this]() {
        if (autoRefreshes() && isVisible()) refresh();
    });
}

void UsdaView::populateOptionsMenu(QMenu* menu) {
    menu->addAction(tr("Refresh"), QKeySequence::Refresh, this, &UsdaView::refresh);
    QAction* all = menu->addAction(tr("Show All"), this, &UsdaView::showAll);
    all->setEnabled(m_truncated);
    menu->addSeparator();
    menu->addAction(tr("Find..."), QKeySequence::Find, this, &UsdaView::showFind);
    menu->addAction(tr("Go to Line..."), QKeySequence(Qt::CTRL | Qt::Key_G), this, &UsdaView::goToLine);
}

void UsdaView::watchStage() {
    m_stageChangedConnection = {};
    if (m_stage) {
        m_stageChangedConnection = m_stage->changed.connect([this](const StageChanges&) { onStageObjectsChanged(); });
    }
}

void UsdaView::setStage(const StageRefPtr& stage) {
    // A file being edited isn't the stage's: it stays, with its edits (§11.2).
    const bool keepFile = m_editing && m_editingFile;
    if (!keepFile) stopEditing();  // another stage: its edits went with the old one
    m_stage = stage;
    watchStage();
    m_back.clear();  // another stage's places
    m_forward.clear();
    if (keepFile) {
        updateHistoryButtons();
        refreshShowMenu();
        updateEditUi();
        return;
    }
    m_source = Source();  // the new stage's root layer
    m_showAll = false;
    m_convertApproved = false;
    updateHistoryButtons();
    refreshShowMenu();
    requestRefresh();
}

void UsdaView::adoptStage(const StageRefPtr& stage) {
    m_stage = stage;
    m_stageLoading = false;
    watchStage();
    if (stage && m_source.kind == Source::Kind::File &&
        PXR_NS::SdfLayer::Find(m_source.identifier) == stage->usdStage()->GetRootLayer()) {
        // The same text: now as the stage's root layer, with its Show entries.
        m_source = Source();
        m_source.identifier = stage->usdStage()->GetRootLayer()->GetIdentifier();
        m_fileLayer.Reset();
        m_anchor = stage->usdStage()->GetRootLayer();
    }
    refreshShowMenu();
}

void UsdaView::setStageLoading(bool loading) {
    m_stageLoading = loading;
    refreshShowMenu();
}

void UsdaView::setStatusNote(const QString& note) {
    m_statusNote = note;
    updateStatus();
}

void UsdaView::setSource(const Source& source) {
    stopEditing();
    m_source = source;
    m_showAll = false;
    m_convertApproved = false;
    refreshShowMenu();
    requestRefresh();
}

void UsdaView::requestRefresh() {
    watchFile();
    if (isVisible()) {
        refresh();
        return;
    }
    // Hidden (§5.1): nothing is made until it's shown, and what was there is another
    // source's, so it goes.
    m_autoRefresh->stop();
    m_refreshPending = true;
    m_text->setText(std::string());
    m_lineStates.clear();
    m_primLinesValid = false;
    m_name.clear();
    m_textBytes = 0;
    m_truncated = false;
    m_outOfDate = false;
    m_awaitingConvert = false;
    m_askBar->setVisible(false);
    m_limitBar->setVisible(false);
    m_staleBar->setVisible(false);
    updateStatus();
}

std::size_t UsdaView::exportSourceBytes() const {
    switch (m_source.kind) {
        case Source::Kind::File: {
            const PXR_NS::SdfLayerHandle open = PXR_NS::SdfLayer::Find(m_source.identifier);
            if (open && open->IsDirty()) return layerFileBytes(open);
            const QString path = qs(m_source.identifier);
            if (isTextFile(path)) return 0;  // read as it is
            const QFileInfo info(path);
            return info.exists() ? std::size_t(info.size()) : 0;
        }
        case Source::Kind::Layer: {
            if (!m_stage) return 0;
            const PXR_NS::SdfLayerHandle layer = m_source.identifier.empty() ? m_stage->usdStage()->GetRootLayer()
                                                                             : PXR_NS::SdfLayer::Find(m_source.identifier);
            if (!layer) return 0;
            if (!layer->IsDirty() && !layer->IsAnonymous() && isTextFile(qs(layer->GetRealPath()))) return 0;
            return layerFileBytes(layer);
        }
        case Source::Kind::FlattenedLayerStack:
        case Source::Kind::FlattenedStage: {
            // Its layer stack at least; a flattened stage composes in more.
            if (!m_stage) return 0;
            std::size_t bytes = 0;
            for (const PXR_NS::SdfLayerHandle& layer : m_stage->usdStage()->GetLayerStack(/*includeSessionLayers=*/false)) {
                bytes += layerFileBytes(layer);
            }
            return bytes;
        }
    }
    return 0;
}

void UsdaView::convert() {
    m_convertApproved = true;
    refresh();
}

// --- Converting in the background (docs/PANEL_BUSY.md §5) ------------------------------

namespace {
// Conversions still running in the process, for quitting (§5.3).
std::mutex g_runningMutex;
std::condition_variable g_runningChanged;
int g_running = 0;

QString conversionPattern() { return QStringLiteral("usdcc-usda-*.usda"); }
}  // namespace

// What the view and its worker share. The temporary file and its lock go with the last of
// them, the worker's copy when the view gave up first.
struct UsdaView::Conversion {
    QString file;
    std::unique_ptr<QLockFile> lock;  // held while the file is in use: another instance leaves it be
    std::shared_ptr<usdcc::ui::Busy> busy;
    std::atomic<bool> done{false};
    std::atomic<bool> dropped{false};
    std::string error;
    std::size_t estimate = 0;  // bytes of text expected
    bool changedMeanwhile = false;
    QElapsedTimer timer;

    ~Conversion() {
        lock.reset();
        if (!file.isEmpty()) QFile::remove(file);
    }
};

int UsdaView::runningConversions() {
    std::lock_guard lock(g_runningMutex);
    return g_running;
}

bool UsdaView::waitForConversions(int ms) {
    std::unique_lock lock(g_runningMutex);
    return g_runningChanged.wait_for(lock, std::chrono::milliseconds(ms), [] { return g_running == 0; });
}

void UsdaView::removeLeftoverConversions() {
    const QDir temp(QDir::tempPath());
    for (const QString& name : temp.entryList({conversionPattern()}, QDir::Files)) {
        // Free to lock: its instance has gone (QLockFile tells a dead owner by its process id).
        QLockFile lock(temp.filePath(name + QStringLiteral(".lock")));
        lock.setStaleLockTime(0);
        if (!lock.tryLock(0)) continue;
        QFile::remove(temp.filePath(name));
        lock.unlock();
    }
}

UsdaView::~UsdaView() {
    std::erase(liveViews(), this);
    dropConversion();
}

void UsdaView::releaseFiles(const QStringList& paths) {
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)  // case-insensitive file systems, by default
    constexpr Qt::CaseSensitivity kCase = Qt::CaseInsensitive;
#else
    constexpr Qt::CaseSensitivity kCase = Qt::CaseSensitive;
#endif
    QStringList gone;
    for (const QString& path : paths) {
        const QString canonical = QFileInfo(path).canonicalFilePath();
        if (!canonical.isEmpty()) gone << canonical;
    }
    const auto inside = [&gone](const QString& file) {
        const QString canonical = QFileInfo(file).canonicalFilePath();
        if (canonical.isEmpty()) return false;
        for (const QString& path : gone) {
            if (canonical.compare(path, kCase) == 0 || canonical.startsWith(path + u'/', kCase)) return true;
        }
        return false;
    };
    // A copy: a view's changes mustn't disturb the walk.
    const std::vector<UsdaView*> views = liveViews();
    for (UsdaView* view : views) {
        if (view->m_source.kind != Source::Kind::File || !inside(qs(view->m_source.identifier))) continue;
        view->m_completer->hide();
        view->m_editing = false;  // the edits go with the file: nothing to ask, nothing to refresh
        view->m_editingFile = false;
        view->m_editError.clear();
        view->m_editor->setVisible(false);
        view->m_editBar->setVisible(false);
        view->m_text->setVisible(true);
        view->m_fileLayer.Reset();
        view->setSource(Source());  // the stage's root layer, or nothing without a stage
        view->m_fileLayer.Reset();
    }
}

QStringList UsdaView::watchedFiles() const { return m_fileWatcher ? m_fileWatcher->files() : QStringList(); }

void UsdaView::dropConversion() {
    if (!m_conversion) return;
    m_conversion->dropped = true;
    if (m_conversion->busy) m_conversion->busy->finish();
    m_conversion.reset();
    if (m_conversionTimer) m_conversionTimer->stop();
}

void UsdaView::cancelConversion() {
    if (!m_conversion) return;
    dropConversion();
    // Back to the Convert bar.
    m_convertApproved = false;
    refresh();
}

void UsdaView::startConversion(std::size_t sourceBytes) {
    auto conversion = std::make_shared<Conversion>();
    conversion->timer.start();
    // About 1.1 times the binary file (the lion: 1.95 GB of usdc, 2.15 GB of text).
    conversion->estimate = std::max<std::size_t>(sourceBytes + sourceBytes / 10, 1);
    {
        QTemporaryFile reserve(QDir::temp().filePath(QStringLiteral("usdcc-usda-XXXXXX.usda")));
        reserve.setAutoRemove(false);
        if (reserve.open()) conversion->file = reserve.fileName();
    }
    if (conversion->file.isEmpty()) {
        m_name = tr("Can't make a temporary file in %1").arg(QDir::toNativeSeparators(QDir::tempPath()));
        updateStatus();
        return;
    }
    conversion->lock = std::make_unique<QLockFile>(conversion->file + QStringLiteral(".lock"));
    conversion->lock->setStaleLockTime(0);
    conversion->lock->tryLock(0);

    m_text->setText(std::string());
    m_lineStates.clear();
    m_primLinesValid = false;
    m_textBytes = 0;
    m_truncated = false;
    m_outOfDate = false;
    m_fromFile = false;
    m_payloadNote.clear();
    m_limitBar->setVisible(false);
    m_staleBar->setVisible(false);
    m_anchor = PXR_NS::SdfLayerHandle();
    if (m_source.kind != Source::Kind::File) m_fileLayer.Reset();

    // What the worker exports: its own copy (§5.1). A layer as it is on disk it opens itself;
    // one with changes, and the flattened views, are made here, on this thread, where USD
    // allows it, under an overlay painted at once.
    std::string path;                    // a file the worker opens
    PXR_NS::ArResolverContext context;   // to resolve it with
    PXR_NS::SdfLayerRefPtr copy;         // or a copy it exports
    std::shared_ptr<usdcc::ui::Busy> prepare;
    const auto prepareBusy = [this, &prepare](const QString& text) {
        if (m_host.beginBusy) {
            usdcc::ui::BusyOptions options;
            options.paintNow = true;
            prepare = m_host.beginBusy(text, options);
        }
        QApplication::setOverrideCursor(Qt::WaitCursor);
    };
    const auto copyOf = [&](const PXR_NS::SdfLayerHandle& layer) {
        prepareBusy(tr("Copying %1").arg(qs(layer->GetDisplayName())));
        PXR_NS::SdfLayerRefPtr made = PXR_NS::SdfLayer::CreateAnonymous("usda_conversion.usda");
        made->TransferContent(layer);
        return made;
    };
    if (m_stage) {
        context = m_stage->usdStage()->GetPathResolverContext();
        m_anchor = m_stage->usdStage()->GetRootLayer();
    }
    switch (m_source.kind) {
        case Source::Kind::File: {
            const PXR_NS::SdfLayerHandle open = PXR_NS::SdfLayer::Find(m_source.identifier);
            m_name = open ? qs(open->GetDisplayName()) : QFileInfo(qs(m_source.identifier)).fileName();
            m_anchor = open;
            if (open && open->IsDirty()) {
                copy = copyOf(open);
            } else {
                path = m_source.identifier;
            }
            break;
        }
        case Source::Kind::Layer: {
            const PXR_NS::SdfLayerHandle layer = m_source.identifier.empty() && m_stage
                                                     ? m_stage->usdStage()->GetRootLayer()
                                                     : PXR_NS::SdfLayer::Find(m_source.identifier);
            if (!layer) break;
            m_name = qs(layer->GetDisplayName());
            m_anchor = layer;
            if (!layer->IsDirty() && !layer->IsAnonymous() && !layer->GetRealPath().empty()) {
                path = layer->GetRealPath();
            } else {
                copy = copyOf(layer);
            }
            break;
        }
        case Source::Kind::FlattenedLayerStack:
            m_name = tr("Flattened Layer Stack");
            if (m_stage) {
                prepareBusy(tr("Flattening the layer stack"));
                copy = PXR_NS::UsdUtilsFlattenLayerStack(m_stage->usdStage());
            }
            break;
        case Source::Kind::FlattenedStage:
            m_name = tr("Flattened Stage");
            if (m_stage) {
                // On this thread: USD can't flatten a stage that may be edited meanwhile.
                prepareBusy(tr("Flattening the stage"));
                const PXR_NS::UsdStageRefPtr& usdStage = m_stage->usdStage();
                copy = usdStage->Flatten(/*addSourceFileComment=*/false);
                if (usdStage->GetLoadSet().size() < usdStage->FindLoadable().size()) {
                    m_payloadNote = tr("payloads not loaded");
                }
            }
            break;
    }
    if (prepare) prepare->finish();
    if (QApplication::overrideCursor()) QApplication::restoreOverrideCursor();
    if (path.empty() && !copy) {
        if (m_name.isEmpty()) m_name = tr("Nothing to convert");
        updateStatus();
        return;
    }

    m_conversion = conversion;
    if (m_host.beginBusy) {
        usdcc::ui::BusyOptions options;
        // Weak: the handle is the conversion's, and a strong pointer back would keep both.
        options.onCancel = [view = QPointer<UsdaView>(this), weak = std::weak_ptr<Conversion>(conversion)]() {
            const std::shared_ptr<Conversion> running = weak.lock();
            if (view && running && view->m_conversion == running) view->cancelConversion();
        };
        conversion->busy = m_host.beginBusy(tr("Converting %1 to text").arg(m_name), options);
    }
    if (!m_conversionTimer) {
        m_conversionTimer = new QTimer(this);
        m_conversionTimer->setInterval(250);
        connect(m_conversionTimer, &QTimer::timeout, this, [this]() {
            if (!m_conversion) return;
            // How far: the text written so far against what's expected, held under the end
            // until it is the end (§5.2).
            const qint64 written = QFileInfo(m_conversion->file).size();
            const QLocale locale;
            const QString detail = tr("%1 of text").arg(locale.formattedDataSize(written));
            if (m_conversion->busy) {
                m_conversion->busy->setProgress(std::min(0.95, double(written) / double(m_conversion->estimate)));
                m_conversion->busy->setDetail(detail);
            }
            m_status->setText(tr("Converting %1 to text: %2").arg(m_name, detail));
        });
    }
    m_conversionTimer->start();
    m_status->setText(tr("Converting %1 to text").arg(m_name));

    {
        std::lock_guard lock(g_runningMutex);
        ++g_running;
    }
    // The worker keeps `conversion`, and with it the file it writes, until it's done.
    usdcc::core::runOnWorker(
        this, {.category = "usdcc.usd", .what = "Converting to text"},
        [conversion, path, context, copy]() mutable {
            // Counted until the export ends, however it ends.
            struct Running {
                Running() = default;
                Running(const Running&) = delete;
                Running& operator=(const Running&) = delete;
                ~Running() {
                    {
                        std::lock_guard lock(g_runningMutex);
                        --g_running;
                    }
                    g_runningChanged.notify_all();
                }
            } running;
            try {
                PXR_NS::SdfLayerRefPtr layer = copy;
                if (!layer) {
                    const PXR_NS::ArResolverContextBinder binder(context);
                    layer = PXR_NS::SdfLayer::OpenAsAnonymous(path);
                }
                if (!layer) {
                    conversion->error = "can't open " + path;
                } else if (!layer->Export(conversion->file.toStdString())) {
                    conversion->error = "the export failed";
                }
            } catch (const std::exception& error) {
                conversion->error = std::string("the export failed: ") + error.what();
            }
            copy.Reset();
            conversion->done = true;
        },
        // Shown, unless it was dropped meanwhile.
        [this, conversion](bool) {
            if (m_conversion == conversion) finishConversion();
        });
}

void UsdaView::finishConversion() {
    std::shared_ptr<Conversion> conversion = std::move(m_conversion);
    m_conversionTimer->stop();
    if (conversion->busy) conversion->busy->finish();
    if (!conversion->error.empty()) {
        m_name = tr("Couldn't convert %1: %2").arg(m_name, qs(conversion->error));
        updateStatus();
        return;
    }
    // What's shown is read from the file; Show All reads the rest of it (§5.2).
    QFile file(conversion->file);
    std::string text;
    std::size_t whole = 0;
    if (file.open(QIODevice::ReadOnly)) {
        whole = std::size_t(file.size());
        const std::size_t read = m_showAll ? whole : std::min(whole, kShowLimitBytes + 1);
        text.resize(read);
        text.resize(std::size_t(std::max<qint64>(file.read(text.data(), qint64(read)), 0)));
    }
    m_converted = conversion;
    showText(std::move(text), conversion->timer.elapsed(), whole);
    // Edits while it ran: it shows the stage as it was then.
    if (conversion->changedMeanwhile) {
        m_outOfDate = true;
        m_staleBar->setVisible(true);
        updateStatus();
    }
}

void UsdaView::scrollToLine(int line) {
    if (m_refreshPending || m_awaitingConvert) {
        m_pendingScrollLine = line;
        return;
    }
    m_text->verticalScrollBar()->setValue(line);
}

void UsdaView::refreshShowMenu() {
    m_fillingShow = true;
    m_show->clear();
    auto addEntry = [this](const QString& text, Source::Kind kind, const QString& identifier = QString()) {
        m_show->addItem(text);
        const int index = m_show->count() - 1;
        m_show->setItemData(index, int(kind), kKindRole);
        if (!identifier.isEmpty()) m_show->setItemData(index, identifier, kIdentifierRole);
    };
    if (m_stage) {
        // The layer stack, indented as in the Layers panel.
        std::function<void(const LayerEntry&, int)> add = [&](const LayerEntry& entry, int depth) {
            if (entry.layer) {
                const QString name = entry.session ? tr("Session Layer") : qs(entry.displayName);
                addEntry(QString(depth * 3, u' ') + name + (entry.root ? QStringLiteral("  ") + tr("(root)") : QString()),
                         Source::Kind::Layer, qs(entry.identifier));
                m_show->setItemData(m_show->count() - 1, qs(entry.identifier), Qt::ToolTipRole);
            }
            for (const LayerEntry& child : entry.children) add(child, depth + 1);
        };
        for (const LayerEntry& entry : layerTree(m_stage->usdStage())) add(entry, 0);
        m_show->insertSeparator(m_show->count());
        addEntry(tr("Flattened Layer Stack"), Source::Kind::FlattenedLayerStack);
        addEntry(tr("Flattened Stage"), Source::Kind::FlattenedStage);
    }
    if (m_source.kind == Source::Kind::File) {
        if (m_stage) m_show->insertSeparator(m_show->count());
        const QString file = QFileInfo(qs(m_source.identifier)).fileName();
        addEntry(m_stage ? tr("%1  (linked)").arg(file) : file, Source::Kind::File, qs(m_source.identifier));
        m_show->setItemData(m_show->count() - 1, usdcc::usd::displayPath(qs(m_source.identifier)), Qt::ToolTipRole);
    }
    if (m_stageLoading) {
        // Says what's coming; not a pick.
        m_show->addItem(tr("Loading stage..."));
        if (auto* model = qobject_cast<QStandardItemModel*>(m_show->model())) {
            model->item(m_show->count() - 1)->setEnabled(false);
        }
    }
    // The pick, by kind and layer; a layer that's gone falls back to the root.
    const std::string wanted = m_source.kind == Source::Kind::Layer && m_source.identifier.empty() && m_stage
                                   ? m_stage->usdStage()->GetRootLayer()->GetIdentifier()
                                   : m_source.identifier;
    int pick = -1;
    for (int i = 0; i < m_show->count(); ++i) {
        if (m_show->itemData(i, kKindRole).isNull()) continue;
        const auto kind = Source::Kind(m_show->itemData(i, kKindRole).toInt());
        const bool byIdentifier = kind == Source::Kind::Layer || kind == Source::Kind::File;
        if (kind == m_source.kind &&
            (!byIdentifier || m_show->itemData(i, kIdentifierRole).toString().toStdString() == wanted)) {
            pick = i;
        }
    }
    if (pick < 0 && m_stage) {
        m_source = Source();
        for (int i = 0; i < m_show->count() && pick < 0; ++i) {
            if (m_show->itemData(i, kIdentifierRole).toString().toStdString() ==
                m_stage->usdStage()->GetRootLayer()->GetIdentifier()) {
                pick = i;
            }
        }
    }
    m_show->setCurrentIndex(pick);
    m_show->setEnabled(m_show->count() > 0);
    m_fillingShow = false;
}

void UsdaView::refresh() {
    watchFile();
    m_autoRefresh->stop();
    m_refreshPending = false;
    m_awaitingConvert = false;
    m_askBar->setVisible(false);
    // What was converting or converted is another refresh's: its result is dropped, and its
    // worker, which USD can't stop, finishes on its own (docs/PANEL_BUSY.md §5.3).
    dropConversion();
    m_converted.reset();

    // A big file isn't converted until Convert says so (§5.1, docs/PANEL_BUSY.md §5.4): not
    // for the time any more, the app stays usable, but for the disk, memory and CPU it costs.
    const std::size_t bytes = exportSourceBytes();
    if (!m_convertApproved) {
        if (bytes > 0 && bytes >= m_askBytes) {
            m_awaitingConvert = true;
            m_text->setText(std::string());
            m_lineStates.clear();
            m_primLinesValid = false;
            m_textBytes = 0;
            m_truncated = false;
            m_outOfDate = false;
            m_fromFile = false;
            m_payloadNote.clear();
            const QLocale locale;
            const QString size = locale.formattedDataSize(qint64(bytes));
            if (m_source.kind == Source::Kind::FlattenedLayerStack || m_source.kind == Source::Kind::FlattenedStage) {
                m_name = m_source.kind == Source::Kind::FlattenedStage ? tr("Flattened Stage") : tr("Flattened Layer Stack");
                m_askLabel->setText(tr("The stage's layers are %1 on disk. Flattening them to text can take minutes "
                                       "and about as much disk again; the app stays usable meanwhile.")
                                        .arg(size));
            } else {
                PXR_NS::SdfLayerHandle layer = PXR_NS::SdfLayer::Find(m_source.identifier);
                if (m_source.kind == Source::Kind::Layer && m_source.identifier.empty() && m_stage) {
                    layer = m_stage->usdStage()->GetRootLayer();
                }
                m_name = layer ? qs(layer->GetDisplayName()) : QFileInfo(qs(m_source.identifier)).fileName();
                m_askLabel->setText(tr("%1 is a %2 binary file. Converting it to text can take minutes and about "
                                       "as much disk again; the app stays usable meanwhile.")
                                        .arg(m_name, size));
            }
            m_askBar->setVisible(true);
            m_limitBar->setVisible(false);
            m_staleBar->setVisible(false);
            updateStatus();
            return;
        }
    }
    // Convert was clicked for a big source: in the background (docs/PANEL_BUSY.md §5).
    if (bytes > 0 && bytes >= m_askBytes) {
        startConversion(bytes);
        return;
    }

    // All of it on this thread (§5): a big layer takes seconds, so at least say so.
    QApplication::setOverrideCursor(Qt::WaitCursor);
    std::string text;
    m_name.clear();
    m_payloadNote.clear();
    QElapsedTimer timer;
    timer.start();
    m_fromFile = false;
    m_primLinesValid = false;
    m_anchor = PXR_NS::SdfLayerHandle();
    if (m_source.kind != Source::Kind::File) m_fileLayer.Reset();
    if (m_stage) m_anchor = m_stage->usdStage()->GetRootLayer();  // for the flattened views
    if (m_source.kind == Source::Kind::File) {
        const std::string& identifier = m_source.identifier;
        // A file on a server is the one the stage's environment means.
        const PXR_NS::ArResolverContextBinder binder(m_stage && m_stage->usdStage()
                                                         ? m_stage->usdStage()->GetPathResolverContext()
                                                         : PXR_NS::ArResolverContext());
        // Held while it's shown; a text file no layer has open needn't be parsed.
        if (m_fileLayer && m_fileLayer->GetIdentifier() != identifier) m_fileLayer.Reset();
        if (!m_fileLayer) m_fileLayer = PXR_NS::SdfLayer::Find(identifier);
        m_anchor = PXR_NS::SdfLayerHandle();
        if (!m_fileLayer && readTextFile(qs(identifier), &text)) {
            m_fromFile = true;
            m_name = QFileInfo(qs(identifier)).fileName();
        } else {
            if (!m_fileLayer) m_fileLayer = PXR_NS::SdfLayer::FindOrOpen(identifier);
            if (m_fileLayer) {
                m_fromFile = readLayerFile(m_fileLayer, &text);
                if (!m_fromFile) m_fileLayer->ExportToString(&text);
                m_name = qs(m_fileLayer->GetDisplayName());
                m_anchor = m_fileLayer;
            } else {
                m_name = tr("Can't open %1").arg(usdcc::usd::displayPath(qs(identifier)));
            }
        }
    } else if (m_stage) {
        const PXR_NS::UsdStageRefPtr& usdStage = m_stage->usdStage();
        switch (m_source.kind) {
            case Source::Kind::Layer: {
                const PXR_NS::SdfLayerHandle layer = m_source.identifier.empty()
                                                         ? usdStage->GetRootLayer()
                                                         : PXR_NS::SdfLayer::Find(m_source.identifier);
                if (layer) {
                    m_fromFile = readLayerFile(layer, &text);
                    if (!m_fromFile) layer->ExportToString(&text);
                    m_name = qs(layer->GetDisplayName());
                    m_anchor = layer;
                }
                break;
            }
            case Source::Kind::FlattenedLayerStack:
                if (const PXR_NS::SdfLayerRefPtr flat = PXR_NS::UsdUtilsFlattenLayerStack(usdStage)) {
                    flat->ExportToString(&text);
                }
                m_name = tr("Flattened Layer Stack");
                break;
            case Source::Kind::FlattenedStage: {
                // On this thread: USD can't flatten a stage that may be edited
                // meanwhile, nor stop a flatten once started (docs/USDA_VIEW.md §5).
                m_status->setText(tr("Flattening..."));
                m_status->repaint();
                usdStage->ExportToString(&text, /*addSourceFileComment=*/false);
                m_name = tr("Flattened Stage");
                // It holds only what's loaded, which a preview's stage starts without.
                if (usdStage->GetLoadSet().size() < usdStage->FindLoadable().size()) {
                    m_payloadNote = tr("payloads not loaded");
                }
                break;
            }
            case Source::Kind::File:
                break;
        }
    }
    showText(std::move(text), timer.elapsed());
    QApplication::restoreOverrideCursor();
}

void UsdaView::showText(std::string text, qint64 exportMs, std::size_t wholeBytes) {
    QElapsedTimer timer;
    timer.start();
    m_timings.exportMs = exportMs;
    // The whole text's size: a conversion's file may hold more than was read of it.
    m_textBytes = std::max(wholeBytes, text.size());
    if (!m_showAll && text.size() > kShowLimitBytes) {
        std::size_t cut = text.rfind('\n', kShowLimitBytes);
        if (cut == std::string::npos) cut = kShowLimitBytes;
        text.resize(cut);
    }
    const std::size_t shown = text.size();
    m_truncated = shown < m_textBytes;
    m_lineStates = usda::lineStates(text);
    m_timings.scanMs = timer.restart();

    // Where it was, by line.
    const int line = m_text->verticalScrollBar()->value();
    const int column = m_text->horizontalScrollBar()->value();
    m_text->setText(std::move(text));
    // A place asked for before the text was there (a session's scroll), else where it was.
    m_text->verticalScrollBar()->setValue(m_pendingScrollLine >= 0 ? m_pendingScrollLine : line);
    m_text->horizontalScrollBar()->setValue(m_pendingScrollLine >= 0 ? 0 : column);
    m_pendingScrollLine = -1;
    m_text->viewport()->repaint();  // the first paint, timed with the rest
    m_timings.documentMs = timer.elapsed();

    m_outOfDate = false;
    m_staleBar->setVisible(false);
    const QLocale locale;
    m_limitLabel->setText(tr("Showing the first %1 of %2.")
                              .arg(locale.formattedDataSize(qint64(shown)), locale.formattedDataSize(qint64(m_textBytes))));
    m_limitBar->setVisible(m_truncated);
    updateStatus();
    if (!m_findText->text().isEmpty() && m_findBar->isVisible()) startCounting();
}

void UsdaView::updateStatus() {
    updateEditUi();
    if (m_name.isEmpty()) {
        m_status->setText(m_stage ? QString() : tr("No stage"));
        return;
    }
    const QLocale locale;
    const QString dot = QString::fromUtf8("  \xC2\xB7  ");
    if (m_awaitingConvert) {
        m_status->setText(m_name + dot + tr("not converted"));
        m_status->setToolTip(QString());
        return;
    }
    QString status = tr("%1%4%2 lines%4%3")
                         .arg(m_name, locale.toString(m_text->lineCount()),
                              locale.formattedDataSize(qint64(m_textBytes)), dot);
    if (m_fromFile) status += dot + tr("as saved");
    if (!m_payloadNote.isEmpty()) status += dot + m_payloadNote;
    if (!m_statusNote.isEmpty()) status += dot + m_statusNote;
    m_status->setText(status);
    m_status->setToolTip(m_fromFile ? tr("The file as it is on disk") : tr("As USD writes the layer"));
}

void UsdaView::showAll() {
    m_showAll = true;
    // A conversion's text is all in its file: the rest is read from there, not made again.
    if (m_converted && !m_conversion) {
        std::shared_ptr<Conversion> converted = m_converted;
        const bool outOfDate = m_outOfDate;
        QApplication::setOverrideCursor(Qt::WaitCursor);
        QFile file(converted->file);
        std::string text;
        if (file.open(QIODevice::ReadOnly)) {
            text.resize(std::size_t(file.size()));
            text.resize(std::size_t(std::max<qint64>(file.read(text.data(), file.size()), 0)));
        }
        showText(std::move(text), 0);
        QApplication::restoreOverrideCursor();
        m_outOfDate = outOfDate;
        m_staleBar->setVisible(outOfDate);
        updateStatus();
        return;
    }
    refresh();
}

void UsdaView::onStageObjectsChanged() {
    // The layer stack may have changed (a sublayer added or muted).
    QTimer::singleShot(0, this, [this]() { refreshShowMenu(); });
    // While editing, the text in the editor stays; a change from elsewhere is said (§7).
    if (m_editing) {
        // A file's changes come from its watcher; the stage's aren't the file's.
        if (!m_applying && !m_editingFile) {
            m_layerChangedWhileEditing = true;
            updateEditUi();
        }
        return;
    }
    // A conversion running goes on: what it shows will be out of date (docs/PANEL_BUSY.md §5.1).
    if (m_conversion) {
        m_conversion->changedMeanwhile = true;
        return;
    }
    m_outOfDate = true;
    if (autoRefreshes()) {
        m_autoRefresh->start();
    } else {
        m_staleBar->setVisible(true);
    }
}

bool UsdaView::autoRefreshes() const {
    return m_source.kind != Source::Kind::FlattenedStage && m_textBytes <= kAutoRefreshBytes;
}

void UsdaView::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    // A new stage or source while hidden: its text now. A big file only shows the bar.
    if (m_refreshPending) {
        refresh();
        return;
    }
    // Changed while hidden: catch up now.
    if (m_outOfDate && autoRefreshes()) m_autoRefresh->start();
}

void UsdaView::showFind() {
    m_findBar->setVisible(true);
    const QString selected = m_text->selectedText();
    if (!selected.isEmpty() && !selected.contains(u'\n')) m_findText->setText(selected);
    m_findText->setFocus();
    m_findText->selectAll();
}

bool UsdaView::closeFind() {
    if (!m_findBar->isVisible()) return false;
    m_findBar->setVisible(false);
    m_text->setFocus();
    return true;
}

void UsdaView::findNext(bool backward) {
    if (!m_findText->text().isEmpty()) m_text->find(m_findText->text(), backward);
}

void UsdaView::startCounting() {
    // A pass over the UTF-8 text: tens of milliseconds even for 80 MB (§9.2).
    const int count = m_text->countMatches(m_findText->text());
    m_findCount->setText(count == 1 ? tr("1 match") : tr("%1 matches").arg(QLocale().toString(count)));
}

void UsdaView::goToLine() {
    bool ok = false;
    const int line = QInputDialog::getInt(this, tr("Go to Line"), tr("Line:"), m_text->cursorPosition().line + 1, 1,
                                          std::max(1, m_text->lineCount()), 1, &ok);
    if (!ok) return;
    m_text->setCursorPosition({line - 1, 0});
    m_text->scrollToLine(line - 1, /*center=*/true);
    m_text->setFocus();
}

QString UsdaView::resolveAsset(const QString& assetPath, bool* found, bool* resolving) const {
    const usdcc::assets::NoWait noWait;
    // As the stage resolves it: a path on a server means its environment's servers.
    const PXR_NS::ArResolverContextBinder binder(m_stage && m_stage->usdStage() ? m_stage->usdStage()->GetPathResolverContext()
                                                                              : PXR_NS::ArResolverContext());
    const std::string path = assetPath.toStdString();
    std::string anchored = path;
    if (m_anchor && !m_anchor->IsAnonymous()) {
        // Relative to the layer shown.
        anchored = PXR_NS::SdfComputeAssetPathRelativeToLayer(m_anchor, path);
    } else if (!m_anchor && m_source.kind == Source::Kind::File) {
        // A file read without parsing it, so no layer: relative to the file.
        anchored = PXR_NS::ArGetResolver().CreateIdentifier(path, PXR_NS::ArResolvedPath(m_source.identifier));
    } else if (m_stage) {
        // An in-memory layer has no folder, so the root layer's.
        anchored = PXR_NS::SdfComputeAssetPathRelativeToLayer(m_stage->usdStage()->GetRootLayer(), path);
    }
    // Opened with the context bound, a server's path is found again without the stack id.
    const usdcc::usd::LocatedAsset located = usdcc::usd::locateAsset(anchored);
    if (found) *found = !located.path.empty();
    if (resolving) *resolving = located.resolving;
    return qs(located.path.empty() ? anchored : located.path);
}

bool UsdaView::openLink(const QString& assetPath, bool newPanel) {
    bool found = false;
    bool resolving = false;
    const QString resolved = resolveAsset(assetPath, &found, &resolving);
    m_pendingLink.clear();
    if (resolving) {
        // Opened when the server has answered, unless something else is shown by then.
        m_pendingLink = assetPath;
        m_pendingLinkInNew = newPanel;
        m_pendingLinkSource = m_source;
        m_status->setText(tr("Resolving %1...").arg(usdcc::usd::displayPath(resolved)));
        return true;
    }
    if (!found) {
        m_status->setText(tr("Not found: %1").arg(usdcc::usd::displayPath(resolved)));
        return false;
    }
    if (!canPreviewUsda(resolved)) {
        // A texture, a document: the system's app. One on a server, its copy in the cache.
        if (!usdcc::usd::isLocalAssetPath(resolved.toStdString())) {
            const PXR_NS::ArResolverContext context =
                m_stage && m_stage->usdStage() ? m_stage->usdStage()->GetPathResolverContext() : PXR_NS::ArResolverContext();
            m_status->setText(tr("Downloading %1...").arg(resolved));
            usdcc::core::runOnWorker(
                this, {.category = "usdcc.usd", .what = "Downloading a linked file"},
                [context, resolved]() {
                    const PXR_NS::ArResolverContextBinder binder(context);
                    return usdcc::assets::localFile(PXR_NS::ArGetResolver().Resolve(resolved.toStdString()).GetPathString());
                },
                [this, resolved](const std::optional<std::optional<std::filesystem::path>>& downloaded) {
                    // Failed or not found: "Can't download".
                    const std::optional<std::filesystem::path> file = downloaded.value_or(std::nullopt);
                    if (file) QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdU16String(file->u16string())));
                    m_status->setText(file ? QString() : tr("Can't download %1").arg(resolved));
                    if (file) updateStatus();
                });
            return true;
        }
        QDesktopServices::openUrl(QUrl::fromLocalFile(resolved));
        return true;
    }
    const std::string path = resolved.toStdString();
    // A server's path is found with the stage's context, as resolveAsset() resolved it.
    const PXR_NS::ArResolverContextBinder binder(m_stage && m_stage->usdStage() ? m_stage->usdStage()->GetPathResolverContext()
                                                                              : PXR_NS::ArResolverContext());
    const PXR_NS::SdfLayerHandle open = PXR_NS::SdfLayer::Find(path);
    // A layer of the stack is shown as one, so Show names it; anything else as a linked file.
    Source source;
    if (open && m_stage && m_stage->usdStage()->HasLocalLayer(open)) {
        source.identifier = open->GetIdentifier();
    } else {
        source.kind = Source::Kind::File;
        source.identifier = open ? open->GetIdentifier() : path;
    }
    if (newPanel && m_host.openInNew && m_host.openInNew(source, resolved)) return true;
    navigate(source);
    return true;
}

bool UsdaView::selectPrim(const QString& text) {
    const PXR_NS::SdfPath path = primPathOf(text);
    if (path.IsEmpty()) return false;
    if (!m_host.selectPrim) return scrollToPrim(path);
    if (!m_stage || m_source.kind == Source::Kind::File) return false;  // a path in another file
    if (!m_stage->usdStage()->GetPrimAtPath(path)) return false;
    m_host.selectPrim(path);
    return true;
}

const std::unordered_map<std::string, int>& UsdaView::primLines() {
    if (!m_primLinesValid) {
        m_primLines = usda::primLines(m_text->text());
        m_primLinesValid = true;
    }
    return m_primLines;
}

bool UsdaView::scrollToPrim(const PXR_NS::SdfPath& path) {
    const auto& lines = primLines();
    const auto it = lines.find(path.StripAllVariantSelections().GetString());
    if (it == lines.end()) return false;
    m_text->setCursorPosition({it->second, 0});
    m_text->scrollToLine(it->second, /*center=*/true);
    return true;
}

UsdaView::HistoryEntry UsdaView::here() const {
    return {m_source, m_text->verticalScrollBar()->value(), m_text->horizontalScrollBar()->value()};
}

void UsdaView::navigate(const Source& source) {
    m_back.push_back(here());
    m_forward.clear();
    goTo({source, 0, 0});
}

void UsdaView::goTo(const HistoryEntry& entry) {
    m_source = entry.source;
    m_showAll = false;
    refreshShowMenu();
    refresh();
    m_text->setCursorPosition({entry.line, 0});
    m_text->verticalScrollBar()->setValue(entry.line);
    m_text->horizontalScrollBar()->setValue(entry.column);
    updateHistoryButtons();
}

void UsdaView::back() {
    if (m_back.empty()) return;
    m_forward.push_back(here());
    const HistoryEntry entry = m_back.back();
    m_back.pop_back();
    goTo(entry);
}

void UsdaView::forward() {
    if (m_forward.empty()) return;
    m_back.push_back(here());
    const HistoryEntry entry = m_forward.back();
    m_forward.pop_back();
    goTo(entry);
}

void UsdaView::updateHistoryButtons() {
    m_backButton->setEnabled(!m_back.empty());
    m_forwardButton->setEnabled(!m_forward.empty());
}

void UsdaView::onLinkActivated(const usdcc::ui::LineView::Link& link, Qt::MouseButton button,
                               Qt::KeyboardModifiers modifiers) {
    const QString target = linkTarget(link);
    // Queued: opening replaces the text the click came from.
    if (link.kind == AssetLink) {
        const bool newPanel = button == Qt::MiddleButton || (modifiers & Qt::ControlModifier);
        QMetaObject::invokeMethod(this, [this, target, newPanel]() { openLink(target, newPanel); }, Qt::QueuedConnection);
    } else if (link.kind == PrimLink) {
        selectPrim(target);
    }
}

QString UsdaView::linkToolTip(const usdcc::ui::LineView::Link& link) {
    const QString target = linkTarget(link);
    if (link.kind == AssetLink) {
        bool found = false;
        bool resolving = false;
        const QString resolved = usdcc::usd::displayPath(resolveAsset(target, &found, &resolving));
        if (resolving) return tr("Resolving %1...").arg(resolved);
        return found ? tr("%1\nClick to open, Ctrl+click to open in a new window").arg(resolved)
                     : tr("Not found: %1").arg(resolved);
    }
    const PXR_NS::SdfPath path = primPathOf(target);
    if (!m_host.selectPrim) {
        return !path.IsEmpty() && primLines().count(path.GetString()) ? tr("Click to go to its definition")
                                                                      : tr("Not defined in this text");
    }
    if (m_source.kind == Source::Kind::File) return tr("A path in this file");
    if (m_stage && !path.IsEmpty() && m_stage->usdStage()->GetPrimAtPath(path)) {
        return tr("Click to select %1").arg(qs(path.GetString()));
    }
    return tr("%1 isn't a prim of this stage").arg(target);
}

void UsdaView::populateLinkMenu(QMenu* menu, const usdcc::ui::LineView::Link& link) {
    const QString target = linkTarget(link);
    if (link.kind == PrimLink) {
        if (m_host.selectPrim) {
            QAction* select = menu->addAction(tr("Select Prim"), this, [this, target]() { selectPrim(target); });
            select->setEnabled(m_source.kind != Source::Kind::File);
        } else {
            menu->addAction(tr("Go to Definition"), this, [this, target]() { selectPrim(target); });
        }
        menu->addAction(tr("Copy Path"), this, [target]() { QApplication::clipboard()->setText(target); });
        return;
    }
    bool found = false;
    bool resolving = false;
    const QString resolved = resolveAsset(target, &found, &resolving);
    const bool layer = found && canPreviewUsda(resolved);
    auto open = [this, target](bool newPanel) {
        QMetaObject::invokeMethod(this, [this, target, newPanel]() { openLink(target, newPanel); }, Qt::QueuedConnection);
    };
    menu->addAction(tr("Open Here"), this, [open]() { open(false); })->setEnabled(found || resolving);
    if (!m_host.openInNewLabel.isEmpty()) {
        menu->addAction(m_host.openInNewLabel, this, [open]() { open(true); })->setEnabled(layer);
    }
    menu->addAction(tr("Open as Stage"), this, [resolved]() { openStageFile(resolved); })->setEnabled(layer);
    menu->addAction(tr("Show USDA"), this, [this, resolved]() { showUsdaPreview(resolved, this); })->setEnabled(layer);
    menu->addAction(tr("Show Prims"), this, [this, resolved]() { showPrimTree(resolved, this); })->setEnabled(layer);
    menu->addAction(usdcc::ui::showInFileManagerText(), this, [resolved]() { usdcc::ui::showInFileManager(resolved); })
        ->setEnabled(found && QFileInfo::exists(resolved));
    menu->addSeparator();
    menu->addAction(tr("Copy Path"), this, [target]() { QApplication::clipboard()->setText(target); });
    menu->addAction(tr("Copy Resolved Path"), this, [resolved]() {
        QApplication::clipboard()->setText(usdcc::usd::displayPath(resolved));
    })->setEnabled(found);
}

// ---- Editing (§7, phase 3) ----------------------------------------------------------------

PXR_NS::SdfLayerHandle UsdaView::shownLayer() const {
    switch (m_source.kind) {
        case Source::Kind::Layer:
            if (m_source.identifier.empty()) return m_stage ? m_stage->usdStage()->GetRootLayer() : PXR_NS::SdfLayerHandle();
            return PXR_NS::SdfLayer::Find(m_source.identifier);
        case Source::Kind::File:
            return m_fileLayer ? PXR_NS::SdfLayerHandle(m_fileLayer) : PXR_NS::SdfLayer::Find(m_source.identifier);
        default:
            return PXR_NS::SdfLayerHandle();
    }
}

bool UsdaView::canEdit(QString* why) const {
    const auto refuse = [why](const QString& reason) {
        if (why) *why = reason;
        return false;
    };
    if (!m_host.editable) return refuse(tr("This view is read-only"));
    if (savesToFile()) {
        const QFileInfo info(qs(m_source.identifier));
        if (!info.isWritable()) return refuse(tr("%1 is read-only on disk").arg(info.fileName()));
    } else {
        const PXR_NS::SdfLayerHandle layer = shownLayer();
        if (!layer) return refuse(tr("A flattened view has no layer to write to: show one of the stage's layers"));
        if (!layer->PermissionToEdit()) return refuse(tr("%1 can't be edited").arg(qs(layer->GetDisplayName())));
    }
    if (m_awaitingConvert || m_conversion) return refuse(tr("Wait for the text first"));
    if (m_truncated || m_textBytes > kEditLimitBytes) {
        return refuse(tr("Too big to edit here (more than %1)").arg(QLocale().formattedDataSize(qint64(kEditLimitBytes))));
    }
    return true;
}

std::string UsdaView::layerText(const PXR_NS::SdfLayerHandle& layer) const {
    std::string text;
    if (layer) layer->ExportToString(&text);
    return text;
}

bool UsdaView::savesToFile() const {
    if (m_source.kind != Source::Kind::File) return false;
    const QString path = qs(m_source.identifier);
    if (!QFileInfo(path).isFile() || !isTextFile(path)) return false;
    const PXR_NS::SdfLayerHandle open = PXR_NS::SdfLayer::Find(m_source.identifier);
    if (!open) return true;
    // Held by this view alone (a link it followed), with nothing unsaved: no stage has it.
    return m_fileLayer && open == PXR_NS::SdfLayerHandle(m_fileLayer) && m_fileLayer->GetCurrentCount() == 1 &&
           !m_fileLayer->IsDirty();
}

QString UsdaView::editSourceText() const {
    if (!m_editingFile) return QString::fromStdString(layerText(shownLayer()));
    // The file as it is on disk, comments and layout included (§11.2).
    QFile file(qs(m_source.identifier));
    if (!file.open(QIODevice::ReadOnly)) return QString();
    return QString::fromUtf8(file.readAll());
}

QString UsdaView::fileStamp() const {
    const QFileInfo info(qs(m_source.identifier));
    if (!info.exists()) return QString();
    return QString::number(info.lastModified().toMSecsSinceEpoch()) + u':' + QString::number(info.size());
}

usdcc::ui::Completions UsdaView::completionsAt(int position, bool explicitly) {
    usdcc::ui::Completions offered;
    QTextDocument* document = m_editor->document();
    const QTextBlock block = document->findBlock(position);
    if (!block.isValid()) return offered;
    usda::CompletionSource source;
    source.lineCount = document->blockCount();
    source.line = [document](int line) { return document->findBlockByNumber(line).text(); };
    // As the highlighter left each block: the state the next one starts in.
    source.lineState = [document](int line) {
        const QTextBlock previous = document->findBlockByNumber(line - 1);
        return previous.isValid() && previous.userState() > 0 ? usda::State(previous.userState()) : usda::Outside;
    };
    // The stage's prims for a layer of it; for a file, the ones its text defines.
    const bool stageLayer = m_stage && m_source.kind == Source::Kind::Layer;
    source.primPaths = [this, stageLayer, document]() {
        std::vector<std::string> paths;
        constexpr std::size_t kMaxPaths = 20000;
        if (stageLayer) {
            for (const PXR_NS::UsdPrim& prim : m_stage->usdStage()->TraverseAll()) {
                paths.push_back(prim.GetPath().GetString());
                if (paths.size() >= kMaxPaths) break;
            }
        } else {
            for (const auto& [path, line] : usda::primLines(document->toPlainText().toStdString())) {
                paths.push_back(path);
                if (paths.size() >= kMaxPaths) break;
            }
            std::sort(paths.begin(), paths.end());
        }
        return paths;
    };
    QString file;
    if (m_source.kind == Source::Kind::File) {
        file = qs(m_source.identifier);
    } else if (const PXR_NS::SdfLayerHandle layer = shownLayer()) {
        file = qs(layer->GetRealPath());
    }
    if (!file.isEmpty() && QFileInfo(file).isFile()) source.assetDirectory = QFileInfo(file).absolutePath();
    source.schemaFile = QFileInfo(file).fileName() == QLatin1String("schema.usda");
    const usda::CompletionResult result =
        usda::completions(source, block.blockNumber(), position - block.position(), explicitly);
    if (result.start < 0) return offered;
    offered.start = block.position() + result.start;
    for (const usda::CompletionItem& item : result.items) offered.items.append({item.text, item.kind, item.detail});
    return offered;
}

void UsdaView::watchFile() {
    QString path;
    if (m_source.kind == Source::Kind::File && QFileInfo(qs(m_source.identifier)).isFile()) path = qs(m_source.identifier);
    if (!m_fileWatcher) {
        if (path.isEmpty()) return;
        m_fileWatcher = new QFileSystemWatcher(this);
        connect(m_fileWatcher, &QFileSystemWatcher::fileChanged, this, &UsdaView::onFileChanged);
        m_fileChangeTimer = new QTimer(this);
        m_fileChangeTimer->setSingleShot(true);
        m_fileChangeTimer->setInterval(100);
        connect(m_fileChangeTimer, &QTimer::timeout, this, [this]() {
            if (m_source.kind != Source::Kind::File) return;
            const QString stamp = fileStamp();
            if (stamp.isEmpty()) return;  // gone, or not back yet
            if (!m_savedStamp.isEmpty() && stamp == m_savedStamp) return;  // the view's own Save
            m_savedStamp.clear();
            // A layer only this view holds follows the file; one a stage has is the stage's.
            if (m_fileLayer && m_fileLayer->GetCurrentCount() == 1 && !m_fileLayer->IsDirty()) m_fileLayer->Reload();
            if (m_editing) {
                if (!m_editingFile) return;
                if (!hasUnappliedEdits()) {
                    revert();  // nothing of the editor's own: it takes the new text
                    return;
                }
                m_layerChangedWhileEditing = true;
                updateEditUi();
                return;
            }
            if (m_conversion) return;
            m_outOfDate = true;
            if (autoRefreshes()) {
                if (isVisible()) {
                    m_autoRefresh->start();
                }
            } else {
                m_staleBar->setVisible(true);
            }
        });
    }
    const QStringList watched = m_fileWatcher->files();
    if (!path.isEmpty() && watched == QStringList{path}) return;
    if (!watched.isEmpty()) m_fileWatcher->removePaths(watched);
    if (!path.isEmpty()) m_fileWatcher->addPath(path);
}

void UsdaView::onFileChanged(const QString& path) {
    // A file replaced rather than written (a save through a temporary file) is watched again.
    if (!m_fileWatcher->files().contains(path) && QFileInfo::exists(path)) m_fileWatcher->addPath(path);
    if (m_source.kind != Source::Kind::File || qs(m_source.identifier) != path) return;
    m_fileChangeTimer->start();
}

bool UsdaView::startEditing() {
    QString why;
    if (!canEdit(&why)) {
        if (!why.isEmpty()) setStatusNote(why);
        return false;
    }
    // What the layer says now, as USD writes it: Apply reads it back the same way. A file
    // (savesToFile()) as it is on disk.
    m_editingFile = savesToFile();
    m_editBase = editSourceText();
    m_savedStamp = m_editingFile ? fileStamp() : QString();
    m_editor->setPlainText(m_editBase);
    m_editor->document()->setModified(false);
    const int line = m_text->cursorPosition().line;
    m_editing = true;
    m_layerChangedWhileEditing = false;
    m_editError.clear();
    m_text->setVisible(false);
    m_editor->setVisible(true);
    m_editBar->setVisible(true);
    m_staleBar->setVisible(false);
    const QTextBlock block = m_editor->document()->findBlockByNumber(std::max(0, line));
    if (block.isValid()) m_editor->setTextCursor(QTextCursor(block));
    m_editor->setFocus();
    updateEditUi();
    return true;
}

bool UsdaView::startEditingAt(const PXR_NS::SdfPath& path) {
    if (!m_editing && !startEditing()) return false;
    const std::string text = m_editor->toPlainText().toStdString();
    const std::unordered_map<std::string, int> lines = usda::primLines(text);
    const auto found = lines.find(path.GetString());
    const QTextBlock block = m_editor->document()->findBlockByNumber(found == lines.end() ? 0 : found->second);
    if (block.isValid()) {
        m_editor->setTextCursor(QTextCursor(block));
        m_editor->centerCursor();
    }
    m_editor->setFocus();
    return true;
}

bool UsdaView::hasUnappliedEdits() const { return m_editing && m_editor->toPlainText() != m_editBase; }

bool UsdaView::finishEditing() {
    if (!m_editing) return true;
    if (hasUnappliedEdits() && !apply()) return false;  // a parse error: stays, at its line
    stopEditing();
    return true;
}

bool UsdaView::cancelEditing() {
    if (!m_editing) return true;
    if (hasUnappliedEdits()) {
        const QString name = m_editingFile ? QFileInfo(qs(m_source.identifier)).fileName()
                                           : qs(shownLayer() ? shownLayer()->GetDisplayName() : std::string());
        if (QMessageBox::question(this, tr("Cancel Editing"), tr("Drop the changes to %1?").arg(name),
                                  QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Discard) {
            return false;
        }
    }
    stopEditing();
    return true;
}

bool UsdaView::confirmDiscardEdits() {
    if (!hasUnappliedEdits()) return true;
    const QString name = m_editingFile ? QFileInfo(qs(m_source.identifier)).fileName()
                                       : qs(shownLayer() ? shownLayer()->GetDisplayName() : std::string());
    const QMessageBox::StandardButton keep = m_editingFile ? QMessageBox::Save : QMessageBox::Apply;
    const QMessageBox::StandardButton answer = QMessageBox::question(
        this, tr("Unsaved Edits"),
        m_editingFile ? tr("Save the edits to %1?").arg(name) : tr("Apply the edits to %1?").arg(name),
        keep | QMessageBox::Discard | QMessageBox::Cancel, keep);
    if (answer == QMessageBox::Cancel) return false;
    if (answer == keep) return apply();
    return true;
}

bool UsdaView::apply() {
    if (!m_editing) return false;
    const PXR_NS::SdfLayerHandle layer = shownLayer();
    if (!layer && !m_editingFile) return false;
    const std::string text = m_editor->toPlainText().toStdString();
    // Parsed into a layer of its own first: an error leaves the real one untouched.
    {
        PXR_NS::TfErrorMark mark;
        const PXR_NS::SdfLayerRefPtr check = PXR_NS::SdfLayer::CreateAnonymous("usda_edit_check.usda");
        const bool parses = check && check->ImportFromString(text);
        QString message;
        for (auto it = mark.GetBegin(); it != mark.GetEnd(); ++it) {
            if (message.isEmpty()) message = qs(it->GetCommentary());
        }
        mark.Clear();
        if (!parses) {
            const int line = parseErrorLine(&message);
            m_editError = line > 0 ? tr("line %1: %2").arg(line).arg(message) : (message.isEmpty() ? tr("It doesn't parse") : message);
            if (line > 0) {
                const QTextBlock block = m_editor->document()->findBlockByNumber(line - 1);
                if (block.isValid()) m_editor->setTextCursor(QTextCursor(block));
            }
            updateEditUi();
            return false;
        }
    }
    if (m_editingFile) {
        // As typed, so the file keeps its comments and layout; through a temporary file, so a
        // failure leaves it as it was (§11.2).
        const QString path = qs(m_source.identifier);
        QSaveFile file(path);
        const QByteArray bytes = m_editor->toPlainText().toUtf8();
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
            m_editError = tr("It couldn't be saved: %1").arg(file.errorString());
            updateEditUi();
            return false;
        }
        m_savedStamp = fileStamp();
        if (m_fileLayer) m_fileLayer->Reload(/*force=*/true);
        m_editBase = m_editor->toPlainText();
        m_editor->document()->setModified(false);
        m_editError.clear();
        m_layerChangedWhileEditing = false;
        m_outOfDate = true;
        updateEditUi();
        return true;
    }
    const QString description = tr("Edit %1 as Text").arg(qs(layer->GetDisplayName()));
    const std::function<bool()> write = [&layer, &text]() { return layer->ImportFromString(text); };
    m_applying = true;
    PXR_NS::TfErrorMark mark;
    const bool written = m_host.applyEdit ? m_host.applyEdit(layer, description, write) : write();
    m_applying = false;
    if (!written) {
        QString message;
        for (auto it = mark.GetBegin(); it != mark.GetEnd(); ++it) {
            if (message.isEmpty()) message = qs(it->GetCommentary());
        }
        m_editError = message.isEmpty() ? tr("It couldn't be written to the layer") : message;
        updateEditUi();
        return false;
    }
    mark.Clear();
    // The editor now says what the layer does; the read-only text follows when editing ends.
    m_editBase = m_editor->toPlainText();
    m_editor->document()->setModified(false);
    m_editError.clear();
    m_layerChangedWhileEditing = false;
    m_outOfDate = true;
    updateEditUi();
    return true;
}

void UsdaView::revert() {
    if (!m_editing) return;
    const QTextCursor cursor = m_editor->textCursor();
    const int line = cursor.blockNumber();
    m_editBase = editSourceText();
    m_editor->setPlainText(m_editBase);
    m_editor->document()->setModified(false);
    const QTextBlock block = m_editor->document()->findBlockByNumber(line);
    if (block.isValid()) m_editor->setTextCursor(QTextCursor(block));
    m_editError.clear();
    m_layerChangedWhileEditing = false;
    updateEditUi();
}

void UsdaView::stopEditing() {
    if (!m_editing) return;
    m_completer->hide();
    const int line = m_editor->textCursor().blockNumber();
    m_editing = false;
    m_editingFile = false;
    m_editError.clear();
    m_editor->setVisible(false);
    m_editBar->setVisible(false);
    m_text->setVisible(true);
    m_pendingScrollLine = line;
    refresh();
    updateEditUi();
}

void UsdaView::updateEditUi() {
    // While editing, nothing else may be shown: Show and the history wait until editing ends.
    m_show->setEnabled(!m_editing);
    m_backButton->setEnabled(!m_editing && canGoBack());
    m_forwardButton->setEnabled(!m_editing && canGoForward());
    if (m_editButton) {
        // Edit Text only while read-only: while editing the bar has the buttons.
        QString why;
        const bool can = canEdit(&why);
        m_editButton->setVisible(m_host.editable && !m_editing);
        m_editButton->setEnabled(can);
        const QString what = savesToFile() ? tr("this file") : tr("this layer");
        m_editButton->setToolTip(can ? tr("Edit %1 as text").arg(what) : why);
    }
    if (!m_editing) return;
    // Cancel drops edits not written; with none, it's just the way back. By the document's
    // modified flag, which says when it changes, not by comparing the whole text each time.
    const bool unsaved = m_editor->document()->isModified();
    m_cancelButton->setText(unsaved ? tr("Cancel") : tr("Done"));
    m_cancelButton->setToolTip(unsaved ? tr("Back to the read-only view, without the changes not written")
                                       : tr("Back to the read-only view"));
    if (m_editingFile) {
        // A file: Save writes it (§11.2).
        const QString name = QFileInfo(qs(m_source.identifier)).fileName();
        m_applyButton->setText(tr("Save"));
        m_applyButton->setToolTip(tr("Write the text to %1 as it is (Ctrl+S)").arg(name));
        QString text;
        if (!m_editError.isEmpty()) {
            text = QString::fromUtf8("\xE2\x9A\xA0  ") + tr("Not saved: %1").arg(m_editError);  // ⚠
        } else if (m_layerChangedWhileEditing) {
            text = QString::fromUtf8("\xE2\x9A\xA0  ") +
                   tr("%1 changed on disk since editing began: Save replaces that change, Revert shows it").arg(name);
        } else if (hasUnappliedEdits()) {
            text = tr("Editing %1: Save (Ctrl+S) writes it to the file").arg(name);
        } else {
            text = tr("Editing %1").arg(name);
        }
        m_editLabel->setText(text);
        return;
    }
    m_applyButton->setText(tr("Apply"));
    m_applyButton->setToolTip(tr("Write the text to the layer (Ctrl+Return): one undo step"));
    const QString name = qs(shownLayer() ? shownLayer()->GetDisplayName() : std::string());
    QString text;
    if (!m_editError.isEmpty()) {
        text = QString::fromUtf8("\xE2\x9A\xA0  ") + tr("Not applied: %1").arg(m_editError);  // ⚠
    } else if (m_layerChangedWhileEditing) {
        text = QString::fromUtf8("\xE2\x9A\xA0  ") +
               tr("%1 changed elsewhere since editing began: Apply replaces those changes, Revert shows them").arg(name);
    } else if (hasUnappliedEdits()) {
        text = tr("Editing %1: Apply (Ctrl+Return) writes it to the layer, as one undo step").arg(name);
    } else {
        text = tr("Editing %1").arg(name);
    }
    m_editLabel->setText(text);
}

}  // namespace usdcc::usd
