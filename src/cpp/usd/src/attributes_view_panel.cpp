#include "usdcc/usd/attributes_view_panel.h"

#include "usdcc/ui/scaled_metrics.h"
#include "usdcc/usd/prim_icons.h"
#include "usdcc/ui/settings.h"
#include "usdcc/usd/prim_actions.h"
#include "usdcc/usd/property_sheet.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/variant_editor_view_panel.h"

#include <pxr/usd/usd/prim.h>

#include <QLabel>
#include <QAction>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QEvent>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QResizeEvent>
#include <QVBoxLayout>
#include <QWidget>

#include <utility>

namespace usdcc::usd {

using namespace PXR_NS;

namespace {
constexpr auto kAuthoredOnlyKey = "AttributeEditor/authoredOnly";
constexpr auto kShowHiddenKey = "AttributeEditor/showHidden";
}  // namespace

// A prim's path and type on one line. The path loses its middle when the line is
// too narrow for it, so a long one doesn't set the panel's minimum width.
class PrimPathLabel : public QLabel {
public:
    explicit PrimPathLabel(QWidget* parent) : QLabel(parent) {
        setTextFormat(Qt::RichText);
        setTextInteractionFlags(Qt::TextSelectableByMouse);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    }

    void setPrim(const QString& path, const QString& type) {
        m_path = path;
        m_type = type;
        setToolTip(path);
        updateText();
    }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QLabel::resizeEvent(event);
        updateText();
    }

    void changeEvent(QEvent* event) override {
        QLabel::changeEvent(event);
        if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) updateText();
    }

    // Copying across the ellipsis copies the full path, not the shortened one.
    void keyPressEvent(QKeyEvent* event) override {
        if (selectionHasEllipsis() && event->matches(QKeySequence::Copy)) {
            QGuiApplication::clipboard()->setText(m_path);
            event->accept();
            return;
        }
        QLabel::keyPressEvent(event);
    }

    void contextMenuEvent(QContextMenuEvent* event) override {
        if (!selectionHasEllipsis()) {
            QLabel::contextMenuEvent(event);
            return;
        }
        QMenu menu(window());
        const QString path = m_path;
        menu.addAction(AttributesViewPanel::tr("Copy Path"),
                       [path]() { QGuiApplication::clipboard()->setText(path); });
        menu.exec(event->globalPos());
    }

private:
    bool selectionHasEllipsis() const { return m_elided && selectedText().contains(QChar(0x2026)); }

    void updateText() {
        if (m_path.isEmpty()) return;
        QFont bold = font();
        bold.setBold(true);
        const QString gap(2, QChar(QChar::Nbsp));
        // A pixel of slack: the rich text's layout measures in fractions.
        const int room = contentsRect().width() - fontMetrics().horizontalAdvance(gap + m_type) - 1;
        const QString shown = QFontMetrics(bold).elidedText(m_path, Qt::ElideMiddle, qMax(0, room));
        m_elided = shown != m_path;
        const QString html = QStringLiteral("<b>%1</b>&nbsp;&nbsp;<span style='color:#8e8e93'>%2</span>")
                                 .arg(shown.toHtmlEscaped(), m_type.toHtmlEscaped());
        if (html != text()) setText(html);
    }

    QString m_path;
    QString m_type;
    bool m_elided = false;
};

AttributesViewPanel::AttributesViewPanel(StageManager* stageManager, StageRefPtr stage,
                                         std::shared_ptr<UndoManager> undoManager, const QString& title,
                                         QWidget* parent)
    : usdcc::ui::ViewPanel(stageManager, std::move(stage), title, parent), m_undoManager(std::move(undoManager)) {
    auto* container = new QWidget(this);
    auto* layout = new QVBoxLayout(container);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* toolbar = new QWidget(container);
    toolbar->setObjectName(QStringLiteral("panelToolbar"));  // styled by theme/app.qss
    toolbar->setAttribute(Qt::WA_StyledBackground);
    auto* toolbarLayout = new QHBoxLayout(toolbar);

    m_search = new QLineEdit(toolbar);
    m_search->setPlaceholderText(tr("Search attributes"));
    m_search->setClearButtonEnabled(true);

    m_authoredOnly = new QAction(tr("Authored Only"), this);
    m_authoredOnly->setCheckable(true);
    m_showHidden = new QAction(tr("Hidden Properties"), this);
    m_showHidden->setCheckable(true);
    {
        QSettings settings = usdcc::ui::appSettings();
        m_authoredOnly->setChecked(settings.value(kAuthoredOnlyKey, false).toBool());
        m_showHidden->setChecked(settings.value(kShowHiddenKey, false).toBool());
    }

    addPanelControls(toolbarLayout);
    toolbarLayout->addWidget(m_search, 1);
    // One right edge for the whole panel: the scroll bar's width (theme/app.qss),
    // whose room is always kept, so that nothing moves when it comes and goes.
    usdcc::ui::scaled::margins(toolbarLayout, 4, 4, 10, 4);

    m_variantBanner = new VariantEditBanner(container);
    m_sheet = new PropertySheet(stageManager, m_undoManager, PropertySheet::Mode::Full, container);
    m_sheet->setAuthoredOnly(m_authoredOnly->isChecked());
    m_sheet->setShowHidden(m_showHidden->isChecked());

    m_primHeader = new QWidget(container);
    m_primHeader->setObjectName(QStringLiteral("attributesPrimHeader"));
    auto* headerLayout = new QHBoxLayout(m_primHeader);
    usdcc::ui::scaled::margins(headerLayout, 8, 4, 10, 2);
    headerLayout->setSpacing(usdcc::ui::scaled::pixels(6));
    m_primIcon = new QLabel(m_primHeader);
    m_primIcon->setObjectName(QStringLiteral("attributesPrimIcon"));
    m_primName = new PrimPathLabel(m_primHeader);
    m_primName->setObjectName(QStringLiteral("attributesPrimName"));
    headerLayout->addWidget(m_primIcon);
    headerLayout->addWidget(m_primName, 1);

    layout->addWidget(toolbar);
    layout->addWidget(m_primHeader);
    layout->addWidget(m_variantBanner);
    layout->addWidget(m_sheet, 1);
    setContentWidget(container);

    connect(m_search, &QLineEdit::textChanged, m_sheet, &PropertySheet::setSearchText);
    connect(m_sheet, &PropertySheet::rebuilt, this, &AttributesViewPanel::updatePrimHeader);
    m_iconsConnection = prim_icons::iconsChanged().connect([this]() { updatePrimHeader(); });
    connect(m_sheet, &PropertySheet::rebuilt, this, &AttributesViewPanel::updateVariantDetail);
    for (QAction* action : {m_authoredOnly, m_showHidden}) {
        connect(action, &QAction::toggled, this, [this]() {
            QSettings settings = usdcc::ui::appSettings();
            settings.setValue(kAuthoredOnlyKey, m_authoredOnly->isChecked());
            settings.setValue(kShowHiddenKey, m_showHidden->isChecked());
            m_sheet->setAuthoredOnly(m_authoredOnly->isChecked());
            m_sheet->setShowHidden(m_showHidden->isChecked());
        });
    }

    m_selectionChangedConnection = stageManager->selectionChanged.connect(
        [this](StageRefPtr changedStage, std::vector<PXR_NS::SdfPath> paths) {
            onStageSelectionChanged(changedStage, std::move(paths));
        });

    refreshStageCombo();
    // See ViewportViewPanel's constructor for why this is explicit.
    onStageChanged(currentStage());
}

usdcc::ui::ViewPanel* AttributesViewPanel::duplicate(QWidget* parent) const {
    return new AttributesViewPanel(stageManager(), currentStage(), m_undoManager, windowTitle(), parent);
}

void AttributesViewPanel::populateOptionsMenu(QMenu* menu) {
    menu->addAction(m_authoredOnly);
    menu->addAction(m_showHidden);
}

void AttributesViewPanel::populateSchemaMenu(QMenu* menu) { m_sheet->populateSchemaMenu(menu); }

void AttributesViewPanel::onStageChanged(const StageRefPtr& stage) {
    m_variantBanner->setStage(stage);
    const std::vector<SdfPath> paths = stageManager()->selectedPaths(stage);
    // The path first, so the new stage's rows are built once.
    m_sheet->blockSignals(true);
    m_sheet->setPrimPath(paths.empty() ? SdfPath() : paths.front());
    m_sheet->blockSignals(false);
    m_sheet->setStage(stage);
}

void AttributesViewPanel::onStageSelectionChanged(StageRefPtr stage, std::vector<PXR_NS::SdfPath> paths) {
    if (stage != currentStage()) {
        return;
    }
    m_sheet->setPrimPath(paths.empty() ? SdfPath() : paths.front());
}

void AttributesViewPanel::updateVariantDetail() {
    const UsdPrim prim = m_sheet->currentPrim();
    m_variantBanner->setDetail(prim && currentStage() && currentStage()->variantEdit() && !prim_actions::isEditable(prim)
                                   ? tr("%1 is outside it, so it can't be edited here.")
                                         .arg(QString::fromStdString(prim.GetPath().GetString()))
                                   : QString());
}

void AttributesViewPanel::updatePrimHeader() {
    const UsdPrim prim = m_sheet->currentPrim();
    m_primHeader->setVisible(bool(prim));
    if (!prim) return;
    const int size = usdcc::ui::scaled::pixels(16);
    m_primIcon->setPixmap(prim_icons::icon(prim).pixmap(QSize(size, size), devicePixelRatioF()));
    const QString type = prim.GetTypeName().IsEmpty() ? tr("no type") : QString::fromStdString(prim.GetTypeName().GetString());
    m_primName->setPrim(QString::fromStdString(prim.GetPath().GetString()), type);
}

}  // namespace usdcc::usd
