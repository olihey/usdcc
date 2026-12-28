#pragma once

#include <QString>

#include <map>
#include <set>
#include <string>
#include <utility>

class QToolButton;
class QVBoxLayout;
class QWidget;

namespace usdcc::ui {
class CategorySection;
}

namespace usdcc::render {

// The collapsible sections a renderer's settings are shown in (docs/done/RENDERER_HINTS.md §4):
// one for each group, and a group named "Light Paths:Max Bounces" inside the section of
// "Light Paths". The Render Settings panel's Renderer tab and the Viewport Renderer panel
// make their rows and put them in section().
class SettingSections {
public:
    // The sections of no other group go into `into`, as children of `parent`. `stateKey`
    // says whose settings they are ("HdCyclesPlugin"): what the user folds and unfolds is
    // remembered under it. Empty: not remembered.
    SettingSections(QVBoxLayout* into, QWidget* parent, QString stateKey);

    // Groups that are folded until the user opens them. Set before section() makes them.
    void setFoldedByDefault(std::set<std::string> groups) { m_foldedByDefault = std::move(groups); }

    // The section of `group`, made when first asked for, with the sections it is inside.
    ui::CategorySection* section(const std::string& group);

private:
    QVBoxLayout* m_into;
    QWidget* m_parent;
    QString m_stateKey;
    std::set<std::string> m_foldedByDefault;
    std::map<std::string, ui::CategorySection*> m_sections;
};

// A viewport row's Reset button: always there, so a row keeps its width as values change, and
// enabled only while there is an override to drop. A square, as the panels' icon buttons are.
QToolButton* makeSettingResetButton(QWidget* parent, const QString& name, const QString& toolTip);

}  // namespace usdcc::render
