#include "setting_sections.h"

#include "usdcc/ui/category_section.h"
#include "usdcc/ui/panel_icon_button.h"
#include "usdcc/ui/settings.h"

#include <QSettings>
#include <QVBoxLayout>

#include <utility>

namespace usdcc::render {

namespace {
// Where a section's folded state is remembered (UI state, docs/done/SETTINGS.md): only while
// it isn't what the group starts as.
QString foldedKey(const QString& stateKey, const std::string& group) {
    return QStringLiteral("RendererSettings/folded/%1/%2").arg(stateKey, QString::fromStdString(group));
}
}  // namespace

SettingSections::SettingSections(QVBoxLayout* into, QWidget* parent, QString stateKey)
    : m_into(into), m_parent(parent), m_stateKey(std::move(stateKey)) {}

ui::CategorySection* SettingSections::section(const std::string& group) {
    if (const auto found = m_sections.find(group); found != m_sections.end()) return found->second;
    const std::size_t colon = group.rfind(':');
    ui::CategorySection* outer = colon == std::string::npos ? nullptr : section(group.substr(0, colon));
    const QString name = QString::fromStdString(group);
    const QString title = QString::fromStdString(colon == std::string::npos ? group : group.substr(colon + 1));
    auto* made = new ui::CategorySection(name, title, m_parent);
    made->setObjectName(QStringLiteral("settingSection_%1").arg(name));
    const bool foldedByDefault = m_foldedByDefault.contains(group);
    bool folded = foldedByDefault;
    if (!m_stateKey.isEmpty()) folded = ui::appSettings().value(foldedKey(m_stateKey, group), foldedByDefault).toBool();
    made->setCollapsed(folded);
    if (!m_stateKey.isEmpty()) {
        const QString key = foldedKey(m_stateKey, group);
        QObject::connect(made, &ui::CategorySection::collapsedChanged, made, [key, foldedByDefault](bool collapsed) {
            QSettings settings = ui::appSettings();
            if (collapsed == foldedByDefault) {
                settings.remove(key);
            } else {
                settings.setValue(key, collapsed);
            }
        });
    }
    if (outer) {
        outer->addRow(made);
    } else {
        m_into->addWidget(made);
    }
    m_sections.emplace(group, made);
    return made;
}

QToolButton* makeSettingResetButton(QWidget* parent, const QString& name, const QString& toolTip) {
    auto* reset = new ui::PanelIconButton(QStringLiteral(":/usdcc/theme/reset.png"), toolTip, parent);
    reset->setObjectName(name);
    reset->setEnabled(false);
    return reset;
}

}  // namespace usdcc::render
