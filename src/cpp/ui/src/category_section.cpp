#include "usdcc/ui/category_section.h"

#include "usdcc/ui/scaled_metrics.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QToolButton>
#include <QVBoxLayout>

namespace usdcc::ui {

CategorySection::CategorySection(const QString& key, const QString& title, QWidget* parent)
    : QWidget(parent), m_key(key) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* separator = new QFrame(this);
    separator->setObjectName(QStringLiteral("sectionSeparator"));
    separator->setFixedHeight(1);  // a hairline at every UI scale, as in the stylesheets
    layout->addWidget(separator);

    auto* headerRow = new QWidget(this);
    // Transparent unless a stylesheet gives the bar a background (the Settings dialog's does).
    headerRow->setObjectName(QStringLiteral("sectionHeaderBar"));
    headerRow->setAttribute(Qt::WA_StyledBackground);
    auto* headerLayout = new QHBoxLayout(headerRow);
    m_headerLayout = headerLayout;
    // The same on the right as the body's, so its buttons line up with the rows'.
    usdcc::ui::scaled::margins(headerLayout, 4, 4, 0, 4);
    usdcc::ui::scaled::spacing(headerLayout, 4);
    m_header = new QToolButton(headerRow);
    m_header->setObjectName(QStringLiteral("sectionHeader"));
    m_header->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_header->setArrowType(Qt::DownArrow);
    m_header->setText(title);
    m_header->setCursor(Qt::PointingHandCursor);
    headerLayout->addWidget(m_header);
    headerLayout->addStretch(1);
    layout->addWidget(headerRow);

    m_body = new QWidget(this);
    m_bodyLayout = new QVBoxLayout(m_body);
    // Nothing on the right: the scroll bar's room is the margin (AttributesViewPanel).
    usdcc::ui::scaled::margins(m_bodyLayout, 14, 2, 0, 10);
    usdcc::ui::scaled::spacing(m_bodyLayout, 6);
    layout->addWidget(m_body);

    connect(m_header, &QToolButton::clicked, this, [this]() {
        setCollapsed(!m_collapsed);
        Q_EMIT collapsedChanged(m_collapsed);
    });
}

void CategorySection::setTitle(const QString& title) { m_header->setText(title); }

void CategorySection::addRow(QWidget* row) { m_bodyLayout->addWidget(row); }

void CategorySection::addHeaderWidget(QWidget* widget) { m_headerLayout->addWidget(widget); }

void CategorySection::setBodyMargins(int left, int top, int right, int bottom) {
    usdcc::ui::scaled::margins(m_bodyLayout, left, top, right, bottom);
}

void CategorySection::setCollapsed(bool collapsed) {
    m_collapsed = collapsed;
    updateBody();
}

void CategorySection::setForceExpanded(bool force) {
    m_forceExpanded = force;
    updateBody();
}

void CategorySection::updateBody() {
    const bool open = !m_collapsed || m_forceExpanded;
    m_body->setVisible(open);
    m_header->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
}

}  // namespace usdcc::ui
