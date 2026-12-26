// The Qt side of the preferences (docs/done/SETTINGS.md): the usdcc.ini backend,
// the accent color reaching the stylesheets and palette, the Settings
// dialog's pages and editors, and the tool shortcuts — including real key
// presses through the window system, where a text field must keep its
// letters. Runs in usdcc_ui_tests (offscreen); settings stay in temporary
// files and memory (test_settings.h).
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/assets/studio_config.h"
#include "usdcc/core/settings.h"
#include "usdcc/tools/select_tool.h"
#include "usdcc/tools/tool_set.h"
#include "usdcc/ui/app_settings.h"
#include "usdcc/ui/category_section.h"
#include "usdcc/ui/scale_controller.h"
#include "usdcc/ui/settings_dialog.h"
#include "usdcc/ui/theme.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/tool_rail.h"
#include "usdcc/usd/viewport_tool_bars.h"

#include <DockManager.h>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QElapsedTimer>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QToolButton>
#include <QTreeWidget>

#include <memory>
#include <string>

using usdcc::core::SettingDefinition;
using usdcc::core::Settings;
using usdcc::core::SettingType;

namespace {

QApplication& application() { return *static_cast<QApplication*>(QCoreApplication::instance()); }

void settle() {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 60) QApplication::processEvents();
}

template <typename T>
T* withKey(QWidget* root, const QString& key, const QString& objectName = {}) {
    for (T* widget : root->findChildren<T*>()) {
        if (widget->property("settingKey").toString() == key &&
            (objectName.isEmpty() || widget->objectName() == objectName)) {
            return widget;
        }
    }
    return nullptr;
}

// A key press and release on the focus widget (or `window`), the way QTest
// sends them: through ShortcutOverride and the shortcut map first, as a real
// keyboard's would.
void type(QWidget* window, Qt::Key key) {
    QWidget* target = QApplication::focusWidget() ? QApplication::focusWidget() : window;
    QTest::keyClick(target, key);
    QApplication::processEvents();
}

}  // namespace

USDCC_TEST(settings_ini_backend) {
    QTemporaryDir temp;
    const QString file = temp.filePath(QStringLiteral("settings.ini"));
    const std::vector<SettingDefinition> definitions = {
        {.key = "A/flag", .category = "A", .type = SettingType::Bool, .defaultValue = false},
        {.key = "A/count", .category = "A", .type = SettingType::Int, .defaultValue = 1},
        {.key = "A/ratio", .category = "A", .type = SettingType::Float, .defaultValue = 0.5},
        {.key = "A/name", .category = "A", .type = SettingType::String, .defaultValue = std::string()},
        {.key = "A/color", .category = "A", .type = SettingType::Color, .defaultValue = std::string("#000000")},
        {.key = "A/key", .category = "A", .type = SettingType::Shortcut, .defaultValue = std::string("W")},
        {.key = "A/folders", .category = "A", .type = SettingType::FolderList, .defaultValue = std::string()},
        {.key = "A/list", .category = "A", .type = SettingType::String, .defaultValue = std::string(), .hidden = true},
    };
    // As the relays of Settings > Peers are kept: JSON, with what an INI file has to escape.
    const char* const kJsonList = R"([{"name":"Studio A","token":"a\\b;c=d, \"e\"","url":"wss://relay.example/x?y=1"}])";
    {
        Settings settings;
        settings.setBackend(std::make_unique<usdcc::ui::QSettingsBackend>(file));
        for (const auto& definition : definitions) settings.define(definition);
        settings.setValue("A/flag", true);
        settings.setValue("A/count", 7);
        settings.setValue("A/ratio", 0.25);
        settings.setValue("A/name", std::string("a, b; c"));
        settings.setValue("A/color", std::string("#E5484D"));
        settings.setValue("A/key", usdcc::ui::shortcutText(QKeySequence(Qt::CTRL | Qt::Key_Comma)));
        settings.setValue("A/folders", std::string("C:\\a b;D:\\c, d"));
        settings.setValue("A/list", std::string(kJsonList));
    }
    Settings settings;
    settings.setBackend(std::make_unique<usdcc::ui::QSettingsBackend>(file));
    for (const auto& definition : definitions) settings.define(definition);
    CHECK(settings.get<bool>("A/flag"), "a bool survives the INI file");
    CHECK(settings.get<int>("A/count") == 7, "an int survives (got %d)", settings.get<int>("A/count"));
    CHECK(settings.get<double>("A/ratio") == 0.25, "a float survives");
    CHECK(settings.get<std::string>("A/name") == "a, b; c", "a string with separators survives (got \"%s\")",
          settings.get<std::string>("A/name").c_str());
    CHECK(usdcc::ui::settingColor("A/color", settings) == QColor(0xe5, 0x48, 0x4d), "a color survives");
    CHECK(usdcc::ui::settingShortcut("A/key", settings) == QKeySequence(Qt::CTRL | Qt::Key_Comma),
          "a shortcut with a comma survives (got \"%s\")", settings.get<std::string>("A/key").c_str());
    CHECK(settings.get<std::string>("A/folders") == "C:\\a b;D:\\c, d", "a folder list survives (got \"%s\")",
          settings.get<std::string>("A/folders").c_str());
    CHECK(settings.get<std::string>("A/list") == kJsonList, "a JSON list survives (got \"%s\")",
          settings.get<std::string>("A/list").c_str());
    settings.reset("A/count");
    Settings again;
    again.setBackend(std::make_unique<usdcc::ui::QSettingsBackend>(file));
    for (const auto& definition : definitions) again.define(definition);
    CHECK(again.get<int>("A/count") == 1, "a reset value is gone from the file");
}

USDCC_TEST(settings_accent_color) {
    TestSettings testSettings;
    QTemporaryDir temp;
    usdcc::ui::UiScaleController scale(application(), temp.filePath(QStringLiteral("ui.ini")));
    usdcc::ui::theme::apply(application());
    QWidget window;
    ads::CDockManager docks(&window);
    usdcc::ui::theme::applyToDockManager(&docks);

    const QString tokens = QStringLiteral("a: @accent; b: rgba(@accent-rgb, 25%); c: @accent-hover;");
    const QString resolved = usdcc::ui::theme::resolveTokens(tokens, QColor(0x10, 0x20, 0x30));
    CHECK(resolved.startsWith(QStringLiteral("a: #102030; b: rgba(16, 32, 48, 25%); c: #")) &&
              !resolved.contains(QLatin1Char('@')),
          "tokens resolve: %s", qPrintable(resolved));

    auto& settings = Settings::instance();
    CHECK(settings.contains(usdcc::ui::theme::accentColorKey), "apply() defines the accent setting");
    CHECK(usdcc::ui::theme::accent() == QColor(0x3d, 0x8b, 0xfd), "the default accent is the theme's blue");
    CHECK(application().styleSheet().contains(QStringLiteral("#3d8bfd")) &&
              !application().styleSheet().contains(QStringLiteral("@accent")),
          "the app stylesheet has the accent and no unresolved token");

    settings.setValue(usdcc::ui::theme::accentColorKey, std::string("#e5484d"));
    CHECK(usdcc::ui::theme::accent() == QColor(0xe5, 0x48, 0x4d), "accent() follows the setting");
    CHECK(application().styleSheet().contains(QStringLiteral("#e5484d")) &&
              application().styleSheet().contains(QStringLiteral("229, 72, 77")) &&
              !application().styleSheet().contains(QStringLiteral("selection-background-color: #3d8bfd")),
          "the app stylesheet is reapplied with the new accent");
    CHECK(docks.styleSheet().contains(QStringLiteral("229, 72, 77")), "so is the dock stylesheet");
    CHECK(application().palette().color(QPalette::Highlight) == QColor(0xe5, 0x48, 0x4d),
          "and the palette's highlight");

    scale.setPercent(150);
    CHECK(application().styleSheet().contains(QStringLiteral("#e5484d")), "a scale change keeps the accent");
    scale.setPercent(100);
    settings.reset(usdcc::ui::theme::accentColorKey);
    CHECK(application().styleSheet().contains(QStringLiteral("selection-background-color: #3d8bfd")),
          "reset brings the blue back");
}

USDCC_TEST(settings_dialog) {
    TestSettings testSettings;
    QTemporaryDir temp;
    usdcc::ui::UiScaleController scale(application(), temp.filePath(QStringLiteral("ui.ini")));
    Settings settings;
    settings.define({.key = "Plugin/level", .category = "My Plugin", .label = "Level", .type = SettingType::Int, .defaultValue = 3, .minimum = 1, .maximum = 10});
    settings.define({.key = "Appearance/accent", .category = "Appearance", .group = "Theme", .label = "Accent", .description = "The accent.", .type = SettingType::Color, .defaultValue = std::string("#3d8bfd")});
    settings.define({.key = "Appearance/size", .category = "Appearance", .group = "Interface", .label = "Size", .type = SettingType::Int, .defaultValue = 1});
    settings.define({.key = "Appearance/font", .category = "Appearance", .group = "Fonts", .label = "Font", .description = "The typeface.", .type = SettingType::String, .defaultValue = std::string("Inter")});
    settings.define({.key = "Shortcuts/a", .category = "Shortcuts", .group = "Tools", .label = "Tool A", .type = SettingType::Shortcut, .defaultValue = std::string("W")});
    settings.define({.key = "Shortcuts/b", .category = "Shortcuts", .group = "Tools", .label = "Tool B", .type = SettingType::Shortcut, .defaultValue = std::string("E")});

    usdcc::ui::SettingsDialog dialog(nullptr, settings);
    CHECK(dialog.categories() == QStringList({"Appearance", "Shortcuts", "My Plugin"}),
          "known categories first, then others: %s", qPrintable(dialog.categories().join(", ")));
    CHECK(dialog.currentCategory() == QStringLiteral("Appearance"), "opens on the first page");
    CHECK(dialog.showCategory(QStringLiteral("My Plugin")) && !dialog.showCategory(QStringLiteral("Viewport")),
          "pages can be picked by name, and categories without settings have none");

    // The list is a tree: headings over the categories, and a category's groups under it
    // when it has enough of them to need finding.
    auto* tree = dialog.findChild<QTreeWidget*>(QStringLiteral("settingsCategories"));
    CHECK(tree, "the categories are a tree");
    if (!tree) return;
    const auto item = [tree](const QString& text) -> QTreeWidgetItem* {
        for (int i = 0; i < tree->topLevelItemCount(); ++i) {
            if (tree->topLevelItem(i)->text(0) == text) return tree->topLevelItem(i);
        }
        return nullptr;
    };
    const auto topLevel = [tree]() {
        QStringList texts;
        for (int i = 0; i < tree->topLevelItemCount(); ++i) {
            if (!tree->topLevelItem(i)->isHidden()) texts << tree->topLevelItem(i)->text(0);
        }
        return texts;
    };
    CHECK(topLevel() == QStringList({"General", "Appearance", "Shortcuts", "Other", "My Plugin"}),
          "under headings, which only show over categories there are: %s", qPrintable(topLevel().join(", ")));
    CHECK(usdcc::ui::SettingsDialog::headingOf(QStringLiteral("Viewport")) == QStringLiteral("Viewport & Rendering") &&
              usdcc::ui::SettingsDialog::headingOf(QStringLiteral("Peers")) == QStringLiteral("Collaboration") &&
              usdcc::ui::SettingsDialog::headingOf(QStringLiteral("My Plugin")) == QStringLiteral("Other"),
          "each known category has its heading; a plugin's is under Other");
    CHECK(item(QStringLiteral("General")) && item(QStringLiteral("General"))->flags() == Qt::NoItemFlags,
          "a heading can't be picked");
    QTreeWidgetItem* const appearance = item(QStringLiteral("Appearance"));
    QTreeWidgetItem* const shortcuts = item(QStringLiteral("Shortcuts"));
    QTreeWidgetItem* const myPlugin = item(QStringLiteral("My Plugin"));
    if (!appearance || !shortcuts || !myPlugin) return;
    CHECK(appearance->childCount() == 3 && appearance->child(0)->text(0) == QStringLiteral("Theme") &&
              appearance->child(1)->text(0) == QStringLiteral("Interface") &&
              appearance->child(2)->text(0) == QStringLiteral("Fonts"),
          "a category's groups are listed under it, in order");
    CHECK(shortcuts->childCount() == 0, "a category with a group or two has no branches");
    CHECK(dialog.showCategory(QStringLiteral("Appearance"), QStringLiteral("Interface")) &&
              dialog.currentCategory() == QStringLiteral("Appearance") &&
              dialog.currentGroup() == QStringLiteral("Interface"),
          "a group can be picked: %s / %s", qPrintable(dialog.currentCategory()), qPrintable(dialog.currentGroup()));
    CHECK(appearance->isExpanded(), "the page shown lists its groups");
    tree->setCurrentItem(myPlugin);
    CHECK(dialog.currentCategory() == QStringLiteral("My Plugin") && dialog.currentGroup().isEmpty(),
          "picking a category in the tree shows its page");
    CHECK(!appearance->isExpanded(), "and folds the others' groups away");
    tree->setCurrentItem(appearance);
    CHECK(appearance->isExpanded(), "which come back with their page");

    // The search narrows the tree and the pages to the settings that match.
    {
        const auto rowShown = [&dialog](const QString& key) {
            QWidget* editor = withKey<QWidget>(&dialog, key, QStringLiteral("settingEditor"));
            if (!editor) editor = withKey<QWidget>(&dialog, key);
            return editor && !editor->isHidden();
        };
        auto* search = dialog.findChild<QLineEdit*>(QStringLiteral("settingsSearch"));
        CHECK(search, "a search field above the tree");
        if (!search) return;
        search->setText(QStringLiteral("typeface"));
        CHECK(topLevel() == QStringList({"General", "Appearance"}), "only categories with a match: %s",
              qPrintable(topLevel().join(", ")));
        CHECK(appearance->child(2) && !appearance->child(2)->isHidden() && appearance->child(0)->isHidden(),
              "and only their groups with one");
        CHECK(rowShown(QStringLiteral("Appearance/font")) && !rowShown(QStringLiteral("Appearance/size")),
              "a description is searched, and the other rows hide");
        search->setText(QStringLiteral("tool B"));
        CHECK(dialog.currentCategory() == QStringLiteral("Shortcuts"), "the page follows to a match: %s",
              qPrintable(dialog.currentCategory()));
        CHECK(rowShown(QStringLiteral("Shortcuts/b")) && !rowShown(QStringLiteral("Shortcuts/a")),
              "every word has to match");
        search->setText(QStringLiteral("my plugin"));
        CHECK(topLevel() == QStringList({"Other", "My Plugin"}) && rowShown(QStringLiteral("Plugin/level")),
              "a category's name finds its whole page");
        search->setText(QStringLiteral("nothing like this"));
        CHECK(topLevel().isEmpty() && dialog.findChild<QStackedWidget*>()->isHidden(), "no match, no pages");
        search->clear();
        CHECK(topLevel().size() == 5 && rowShown(QStringLiteral("Appearance/size")) &&
                  rowShown(QStringLiteral("Shortcuts/a")),
              "clearing it shows everything again");
        CHECK(dialog.showCategory(QStringLiteral("Appearance")), "back to the first page");
    }
    CHECK(dialog.findChildren<QLabel*>(QStringLiteral("settingsPageTitle")).isEmpty(),
          "pages have no title of their own; the tree names them");

    // Each group is a section that folds from its header, as in the attribute
    // editor, and stays folded when the pages are rebuilt.
    const auto section = [&dialog](const QString& group) -> usdcc::ui::CategorySection* {
        for (auto* found : dialog.findChildren<usdcc::ui::CategorySection*>()) {
            if (found->property("settingsGroup").toString() == group) return found;
        }
        return nullptr;
    };
    auto* interfaceSection = section(QStringLiteral("Interface"));
    auto* interfaceHeader =
        interfaceSection ? interfaceSection->findChild<QToolButton*>(QStringLiteral("sectionHeader")) : nullptr;
    CHECK(interfaceHeader, "a group is a section with a header");
    if (!interfaceHeader) return;
    interfaceHeader->click();
    CHECK(interfaceSection->isCollapsed(), "which folds it");
    settings.define({.key = "Appearance/extra", .category = "Appearance", .group = "Theme", .label = "Extra", .type = SettingType::Bool, .defaultValue = false});
    settle();
    interfaceSection = section(QStringLiteral("Interface"));
    CHECK(interfaceSection && interfaceSection->isCollapsed(), "a folded group stays folded through a rebuild");
    CHECK(section(QStringLiteral("Theme")) && !section(QStringLiteral("Theme"))->isCollapsed(), "and the others open");
    dialog.showCategory(QStringLiteral("Appearance"), QStringLiteral("Interface"));
    CHECK(interfaceSection && !interfaceSection->isCollapsed(), "picking a folded group unfolds it");

    auto* level = withKey<QSpinBox>(&dialog, QStringLiteral("Plugin/level"));
    auto* levelReset = withKey<QToolButton>(&dialog, QStringLiteral("Plugin/level"), QStringLiteral("settingReset"));
    CHECK(level && levelReset, "an int setting gets a spin box and a reset button");
    if (!level || !levelReset) return;
    CHECK(level->value() == 3 && level->minimum() == 1 && level->maximum() == 10, "with its value and range");
    CHECK(levelReset->isHidden(), "reset is hidden while the value is the default");
    level->setValue(7);
    CHECK(settings.get<int>("Plugin/level") == 7, "editing applies immediately");
    CHECK(!levelReset->isHidden(), "and shows reset");
    settings.setValue("Plugin/level", 5);
    CHECK(level->value() == 5, "the editor follows changes made elsewhere");
    levelReset->click();
    CHECK(settings.get<int>("Plugin/level") == 3 && level->value() == 3 && levelReset->isHidden(), "reset works");

    // Typing a value and pressing Enter commits it and keeps the dialog open.
    dialog.show();
    settle();
    level->setFocus();
    level->selectAll();
    QTest::keyClicks(level, QStringLiteral("9"));
    QTest::keyClick(level, Qt::Key_Return);
    QApplication::processEvents();
    CHECK(settings.get<int>("Plugin/level") == 9, "Enter commits the typed value (got %d)",
          settings.get<int>("Plugin/level"));
    CHECK(dialog.isVisible(), "and doesn't close the dialog");
    QTest::keyClick(level, Qt::Key_Enter, Qt::KeypadModifier);
    CHECK(dialog.isVisible(), "nor does the keypad's Enter");
    settings.reset("Plugin/level");

    // A group's rows sit as far below its title bar as the bar sits below the group above.
    {
        dialog.showCategory(QStringLiteral("Appearance"), QStringLiteral("Theme"));
        settle();
        auto* theme = section(QStringLiteral("Theme"));
        auto* interface = section(QStringLiteral("Interface"));
        const auto bar = [](QWidget* found) { return found ? found->findChild<QWidget*>(QStringLiteral("sectionHeaderBar")) : nullptr; };
        const auto rows = [](usdcc::ui::CategorySection* found) -> QWidget* {
            QWidget* headerBar = found ? found->findChild<QWidget*>(QStringLiteral("sectionHeaderBar")) : nullptr;
            for (QWidget* child : found ? found->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly) : QList<QWidget*>()) {
                if (child != headerBar && child->objectName() != QStringLiteral("sectionSeparator")) return child;  // the body
            }
            return nullptr;
        };
        QWidget* themeBar = bar(theme);
        QWidget* themeBody = rows(theme);
        QWidget* themeRows = themeBody ? themeBody->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly).value(0) : nullptr;
        QWidget* interfaceBar = bar(interface);
        CHECK(themeBar && themeRows && interfaceBar, "the sections' bars and rows");
        if (themeBar && themeRows && interfaceBar) {
            const int below = themeRows->mapTo(&dialog, QPoint(0, 0)).y() - themeBar->mapTo(&dialog, QPoint(0, themeBar->height())).y();
            const int above = interfaceBar->mapTo(&dialog, QPoint(0, 0)).y() -
                              themeRows->mapTo(&dialog, QPoint(0, themeRows->height())).y();
            CHECK(below >= above - 1 && below <= above + 1, "room under a title bar (%d) as above it (%d)", below, above);
        }
    }

    auto* accent = withKey<QToolButton>(&dialog, QStringLiteral("Appearance/accent"), QStringLiteral("settingColorButton"));
    CHECK(accent && accent->text() == QStringLiteral("#3d8bfd"), "a color gets a swatch button with its value");
    settings.setValue("Appearance/accent", std::string("#00ff00"));
    CHECK(accent && accent->text() == QStringLiteral("#00ff00"), "which follows the setting");

    auto* toolA = withKey<QKeySequenceEdit>(&dialog, QStringLiteral("Shortcuts/a"));
    auto* conflictA = withKey<QLabel>(&dialog, QStringLiteral("Shortcuts/a"), QStringLiteral("settingConflict"));
    auto* conflictB = withKey<QLabel>(&dialog, QStringLiteral("Shortcuts/b"), QStringLiteral("settingConflict"));
    CHECK(toolA && conflictA && conflictB, "a shortcut gets a key sequence editor and a conflict note");
    if (!toolA || !conflictA || !conflictB) return;
    CHECK(toolA->keySequence() == QKeySequence(Qt::Key_W), "showing its key");
    CHECK(conflictA->isHidden() && conflictB->isHidden(), "no conflicts at first");
    toolA->setKeySequence(QKeySequence(Qt::Key_E));
    CHECK(settings.get<std::string>("Shortcuts/a") == "E", "a new key is stored as its portable text");
    CHECK(!conflictA->isHidden() && conflictA->text().contains(QStringLiteral("Tool B")) && !conflictB->isHidden(),
          "both sides of a conflict are flagged: \"%s\"", qPrintable(conflictA->text()));
    dialog.showCategory(QStringLiteral("Shortcuts"));
    for (QPushButton* button : dialog.findChildren<QPushButton*>()) {
        if (button->text() == QStringLiteral("Reset Page to Defaults")) button->click();
    }
    CHECK(settings.get<std::string>("Shortcuts/a") == "W" && conflictA->isHidden(), "Reset Page resets the page");

    // A plugin defining a setting while the dialog is open gets a page.
    settings.define({.key = "Other/on", .category = "Other", .label = "On", .type = SettingType::Bool, .defaultValue = true});
    settle();
    CHECK(dialog.categories().contains(QStringLiteral("Other")), "a new category appears");
    CHECK(dialog.currentCategory() == QStringLiteral("Shortcuts"), "and the current page stays");
    auto* on = withKey<QCheckBox>(&dialog, QStringLiteral("Other/on"));
    CHECK(on && on->isChecked(), "a bool gets a check box");
    if (on) on->setChecked(false);
    CHECK(!settings.get<bool>("Other/on", true), "which applies immediately");

    // A folder: text to edit plus a Browse button, and the "next start" note.
    settings.define({.key = "Other/folder", .category = "Other", .label = "Folder", .type = SettingType::Folder, .defaultValue = std::string("C:/a"), .appliesAtNextStart = true});
    settle();
    auto* folder = withKey<QWidget>(&dialog, QStringLiteral("Other/folder"), QStringLiteral("settingEditor"));
    auto* folderEdit = folder ? folder->findChild<QLineEdit*>() : nullptr;
    auto* browse = folder ? folder->findChild<QToolButton*>(QStringLiteral("settingBrowse")) : nullptr;
    auto* nextStart = withKey<QLabel>(&dialog, QStringLiteral("Other/folder"), QStringLiteral("settingNextStart"));
    CHECK(folderEdit && browse && nextStart, "a folder gets a field, a Browse button and a note");
    if (!folderEdit || !nextStart) return;
    CHECK(folderEdit->text() == QStringLiteral("C:/a"), "showing its value");
    CHECK(nextStart->isHidden(), "no note while it's what this session started with");
    folderEdit->setText(QStringLiteral("C:/b"));
    Q_EMIT folderEdit->editingFinished();
    CHECK(settings.get<std::string>("Other/folder") == "C:/b", "editing stores it");
    CHECK(!nextStart->isHidden(), "and says when it takes effect");
    settings.reset("Other/folder");
    CHECK(nextStart->isHidden() && folderEdit->text() == QStringLiteral("C:/a"), "reset takes both back");
}

// A list of folders (SettingType::FolderList): the fixed ones greyed before and after
// the value's, which can be removed and reordered; Reset leaves the fixed ones.
USDCC_TEST(settings_folder_list_editor) {
    TestSettings testSettings;
    QTemporaryDir temp;
    usdcc::ui::UiScaleController scale(application(), temp.filePath(QStringLiteral("ui.ini")));
    QDir(temp.path()).mkpath(QStringLiteral("one"));
    QDir(temp.path()).mkpath(QStringLiteral("two"));
    const QString one = QDir::toNativeSeparators(temp.filePath(QStringLiteral("one")));
    const QString two = QDir::toNativeSeparators(temp.filePath(QStringLiteral("two")));
    Settings settings;
    settings.define({.key = "Plugins/folders", .category = "Plugins", .label = "Plugin folders", .type = SettingType::FolderList, .defaultValue = std::string(), .fixedFolders = {{.label = "Yours", .folder = temp.path().toStdString()}, {.label = "Shipped", .folder = "C:/usdcc-no-such-folder/plugins", .after = true}}, .appliesAtNextStart = true});
    usdcc::ui::SettingsDialog dialog(nullptr, settings);
    auto* editor = withKey<QWidget>(&dialog, QStringLiteral("Plugins/folders"), QStringLiteral("settingEditor"));
    auto* list = editor ? editor->findChild<QListWidget*>(QStringLiteral("settingFolderList")) : nullptr;
    auto* remove = editor ? editor->findChild<QToolButton*>(QStringLiteral("settingFolderRemove")) : nullptr;
    auto* up = editor ? editor->findChild<QToolButton*>(QStringLiteral("settingFolderUp")) : nullptr;
    auto* down = editor ? editor->findChild<QToolButton*>(QStringLiteral("settingFolderDown")) : nullptr;
    auto* add = editor ? editor->findChild<QToolButton*>(QStringLiteral("settingFolderAdd")) : nullptr;
    CHECK(list && remove && up && down && add, "a list with Add, Remove, Move Up and Move Down");
    if (!list || !remove || !up || !down) return;

    const auto text = [list](int row) { return list->item(row) ? list->item(row)->text() : QString(); };
    CHECK(list->count() == 2 && text(0).startsWith(QStringLiteral("Yours: ")) && text(1).startsWith(QStringLiteral("Shipped: ")),
          "only the fixed folders at first, in order: %s | %s", qPrintable(text(0)), qPrintable(text(1)));
    CHECK(list->item(0)->flags() == Qt::NoItemFlags, "greyed: they can't be picked");
    CHECK(!text(0).contains(QStringLiteral("(missing)")) && text(1).endsWith(QStringLiteral("(missing)")),
          "a folder that isn't there says so");

    settings.setValue("Plugins/folders", (one + QLatin1Char(';') + two).toStdString());
    CHECK(list->count() == 4 && text(1) == one && text(2) == two && text(3).startsWith(QStringLiteral("Shipped")),
          "the value's folders go between the fixed ones: %s, %s", qPrintable(text(1)), qPrintable(text(2)));
    CHECK(!remove->isEnabled() && !up->isEnabled() && !down->isEnabled(), "nothing to do with nothing picked");
    list->setCurrentRow(0);
    CHECK(!remove->isEnabled(), "nor with a fixed folder");

    list->setCurrentRow(2);
    CHECK(remove->isEnabled() && up->isEnabled() && !down->isEnabled(), "the last one can move up");
    up->click();
    CHECK(settings.get<std::string>("Plugins/folders") == (two + QLatin1Char(';') + one).toStdString(), "Move Up reorders the value");
    CHECK(list->currentRow() == 1, "and keeps it picked");
    down->click();
    CHECK(settings.get<std::string>("Plugins/folders") == (one + QLatin1Char(';') + two).toStdString(), "Move Down too");
    remove->click();
    CHECK(settings.get<std::string>("Plugins/folders") == one.toStdString(), "Remove takes it out");
    CHECK(list->count() == 3, "and off the list");

    auto* reset = withKey<QToolButton>(&dialog, QStringLiteral("Plugins/folders"), QStringLiteral("settingReset"));
    if (reset) reset->click();
    CHECK(settings.get<std::string>("Plugins/folders").empty() && list->count() == 2, "Reset leaves only the fixed folders");
}

// An action (SettingType::Action): a button that runs it, with no Reset.
USDCC_TEST(settings_action_button) {
    TestSettings testSettings;
    QTemporaryDir temp;
    usdcc::ui::UiScaleController scale(application(), temp.filePath(QStringLiteral("ui.ini")));
    Settings settings;
    int runs = 0;
    settings.define({.key = "Assets/clear", .category = "Assets", .label = "Downloaded copies", .type = SettingType::Action, .defaultValue = std::string("Clear Cache"), .action = [&runs]() { ++runs; }});
    usdcc::ui::SettingsDialog dialog(nullptr, settings);
    auto* button = withKey<QPushButton>(&dialog, QStringLiteral("Assets/clear"), QStringLiteral("settingAction"));
    CHECK(button && button->text() == QStringLiteral("Clear Cache"), "a button with the action's text");
    if (!button) return;
    button->click();
    CHECK(runs == 1, "that runs it");
    auto* reset = withKey<QToolButton>(&dialog, QStringLiteral("Assets/clear"), QStringLiteral("settingReset"));
    CHECK(reset && reset->isHidden(), "and nothing to reset");
}

// An action that has a status: a line under its button says what the action found, colored
// by its kind, and follows Settings::statusChanged.
USDCC_TEST(settings_action_status) {
    TestSettings testSettings;
    QTemporaryDir temp;
    usdcc::ui::UiScaleController scale(application(), temp.filePath(QStringLiteral("ui.ini")));
    Settings settings;
    using Status = usdcc::core::SettingDefinition::Status;
    Status found;
    settings.define({.key = "Peers/test", .category = "Peers", .label = "Relay connection", .type = SettingType::Action, .defaultValue = std::string("Test Relay"), .action = [&]() {
                         found = {"Connected to the relay", Status::Kind::Good};
                         settings.statusChanged("Peers/test"); }, .status = [&found]() { return found; }});
    settings.define({.key = "Peers/plain", .category = "Peers", .label = "Clear", .type = SettingType::Action, .defaultValue = std::string("Clear"), .action = []() {}});
    usdcc::ui::SettingsDialog dialog(nullptr, settings);
    dialog.show();
    settle();
    auto* status = withKey<QLabel>(&dialog, QStringLiteral("Peers/test"), QStringLiteral("settingStatus"));
    CHECK(status && status->isHidden(), "a status line, hidden while the action has nothing to say");
    CHECK(!withKey<QLabel>(&dialog, QStringLiteral("Peers/plain"), QStringLiteral("settingStatus")), "no line for an action without a status");
    auto* button = withKey<QPushButton>(&dialog, QStringLiteral("Peers/test"), QStringLiteral("settingAction"));
    if (!status || !button) return;
    button->click();
    CHECK(status->isVisible() && status->text() == QStringLiteral("Connected to the relay") && status->property("kind").toString() == QStringLiteral("good"),
          "what the action found: \"%s\" (%s)", qPrintable(status->text()), qPrintable(status->property("kind").toString()));
    found = {"The relay's token is missing or wrong", Status::Kind::Problem};
    settings.statusChanged("Peers/other");
    CHECK(status->text() == QStringLiteral("Connected to the relay"), "another action's status changes nothing");
    settings.statusChanged("Peers/test");
    CHECK(status->isVisible() && status->text().contains(QStringLiteral("token")) && status->property("kind").toString() == QStringLiteral("problem"),
          "a problem: \"%s\" (%s)", qPrintable(status->text()), qPrintable(status->property("kind").toString()));
    // Several lines, each in its own color: the label's own color is a note's then.
    found = {};
    found.lines = {{"A: Connected <1>", Status::Kind::Good}, {"B: No answer", Status::Kind::Problem}, {"C: Asking", Status::Kind::Note}};
    settings.statusChanged("Peers/test");
    CHECK(!status->isHidden() && status->textFormat() == Qt::RichText && status->property("kind").toString() == "note" &&
              status->text().contains("A: Connected &lt;1&gt;</span><br>") && status->text().contains("B: No answer</span>") &&
              status->text().endsWith("<br>C: Asking") && status->text().count("color:") == 2,
          "a status of several lines: %s", qPrintable(status->text()));
    found = {"One again", Status::Kind::Good};
    settings.statusChanged("Peers/test");
    CHECK(status->textFormat() == Qt::PlainText && status->text() == "One again" && status->property("kind").toString() == "good",
          "one line after several: %s", qPrintable(status->text()));
    found = {};
    settings.statusChanged("Peers/test");
    CHECK(status->isHidden(), "gone again with nothing to say");
}

USDCC_TEST(settings_tool_shortcuts) {
    TestSettings testSettings;
    QTemporaryDir temp;
    usdcc::ui::UiScaleController scale(application(), temp.filePath(QStringLiteral("ui.ini")));
    usdcc::usd::StageManager stages;
    auto toolSet = std::make_shared<usdcc::tools::ToolSet>();
    QMainWindow window;
    auto* field = new QLineEdit;
    window.setCentralWidget(field);
    new usdcc::usd::ViewportToolBars(&window, toolSet, &stages);
    window.show();
    window.activateWindow();
    settle();

    auto& settings = Settings::instance();
    CHECK(settings.get<std::string>(usdcc::usd::toolShortcutKey("select")) == "Q" &&
              settings.get<std::string>(usdcc::usd::toolShortcutKey("move")) == "W" &&
              settings.get<std::string>(usdcc::usd::toolShortcutKey("rotate")) == "E" &&
              settings.get<std::string>(usdcc::usd::toolShortcutKey("scale")) == "R",
          "the tool shortcuts default to Q, W, E, R");

    auto* rail = window.findChild<usdcc::usd::ToolRail*>();
    QAction* move = nullptr;
    for (QAction* action : rail ? rail->actions() : QList<QAction*>()) {
        if (action->data().toString() == QStringLiteral("move")) move = action;
    }
    CHECK(move && move->shortcut() == QKeySequence(Qt::Key_W), "the rail's Move action has W");
    CHECK(move && move->toolTip() == QStringLiteral("Move (W)"), "and says so in its tooltip");

    window.setFocus();
    field->clearFocus();
    type(&window, Qt::Key_W);
    CHECK(toolSet->activeId() == "move", "W picks Move");
    type(&window, Qt::Key_E);
    CHECK(toolSet->activeId() == "rotate", "E picks Rotate");
    type(&window, Qt::Key_R);
    CHECK(toolSet->activeId() == "scale", "R picks Scale");
    type(&window, Qt::Key_Q);
    CHECK(toolSet->activeId() == "select", "Q picks Select");

    field->setFocus();
    settle();
    type(&window, Qt::Key_W);
    CHECK(field->text() == QStringLiteral("w") && toolSet->activeId() == "select",
          "in a text field W types a letter instead (text \"%s\")", qPrintable(field->text()));
    field->clearFocus();
    window.setFocus();

    settings.setValue(usdcc::usd::toolShortcutKey("move"), std::string("T"));
    CHECK(move && move->shortcut() == QKeySequence(Qt::Key_T) && move->toolTip() == QStringLiteral("Move (T)"),
          "a new key rebinds the action and its tooltip");
    type(&window, Qt::Key_W);
    CHECK(toolSet->activeId() == "select", "W no longer picks Move");
    type(&window, Qt::Key_T);
    CHECK(toolSet->activeId() == "move", "T does");

    // A plugin's tool gets a Shortcut setting too, with no key until one is set.
    toolSet->addTool("measure", "Measure", "", std::make_unique<usdcc::tools::SelectTool>());
    settle();
    const usdcc::core::SettingDefinition* measure = settings.definition(usdcc::usd::toolShortcutKey("measure"));
    CHECK(measure && measure->label == "Measure tool" && settings.get<std::string>(measure->key).empty(),
          "a plugin tool's shortcut setting, empty at first");
    CHECK(settings.get<std::string>(usdcc::usd::toolShortcutKey("move")) == "T", "the rebuilt rail keeps Move on T");
    settings.setValue(usdcc::usd::toolShortcutKey("measure"), std::string("M"));
    type(&window, Qt::Key_M);
    CHECK(toolSet->activeId() == "measure", "M picks the plugin's tool");
    type(&window, Qt::Key_T);
    CHECK(toolSet->activeId() == "move", "and T still picks Move after the rail was rebuilt");
}

// A setting a studio config locks (docs/done/STUDIO_CONFIG.md §5): its row is off, says whose it
// is with that config's own line and link, and Reset leaves it alone.
USDCC_TEST(settings_dialog_locked_rows) {
    TestSettings testSettings;
    QTemporaryDir temp;
    usdcc::ui::UiScaleController scale(application(), temp.filePath(QStringLiteral("ui.ini")));
    usdcc::assets::Studio studio;
    usdcc::assets::StudioInfo config;
    config.name = "studio-a";
    config.label = "Studio A";
    config.message = "Ask <pipeline> about it.";
    config.support = "https://wiki.studio-a.example/usdcc";
    studio.configs.push_back(config);
    usdcc::assets::setStudio(studio);

    Settings settings;
    settings.define({.key = "Plugin/level", .category = "My Plugin", .label = "Level", .type = SettingType::Int, .defaultValue = 3, .minimum = 1, .maximum = 10});
    settings.define({.key = "Plugin/free", .category = "My Plugin", .label = "Free", .type = SettingType::Int, .defaultValue = 3, .minimum = 1, .maximum = 10});
    settings.setValue("Plugin/level", 5);
    using usdcc::core::SettingValue;
    settings.setManaged({{"Plugin/level", {SettingValue(8), "Studio A"}}}, {{"Plugin/free", {SettingValue(6), "Studio A"}}});
    {
        usdcc::ui::SettingsDialog dialog(nullptr, settings);
        dialog.show();
        dialog.showCategory(QStringLiteral("My Plugin"));
        auto* level = withKey<QSpinBox>(&dialog, QStringLiteral("Plugin/level"));
        auto* levelReset = withKey<QToolButton>(&dialog, QStringLiteral("Plugin/level"), QStringLiteral("settingReset"));
        auto* note = withKey<QLabel>(&dialog, QStringLiteral("Plugin/level"), QStringLiteral("settingLocked"));
        CHECK(level && levelReset && note, "a locked setting has its row and a note");
        if (!level || !levelReset || !note) return;
        CHECK(level->value() == 8 && !level->isEnabled(), "its editor shows the studio's value and is off");
        CHECK(levelReset->isHidden(), "there is nothing to reset");
        CHECK(note->isVisible() && note->text().contains(QStringLiteral("Set by Studio A")), "the note says whose it is: %s",
              qPrintable(note->text()));
        CHECK(note->text().contains(QStringLiteral("Ask &lt;pipeline&gt; about it.")) &&
                  note->text().contains(QStringLiteral("href=\"https://wiki.studio-a.example/usdcc\"")),
              "with the config's own line as plain text, and its support link");

        auto* free = withKey<QSpinBox>(&dialog, QStringLiteral("Plugin/free"));
        auto* freeReset = withKey<QToolButton>(&dialog, QStringLiteral("Plugin/free"), QStringLiteral("settingReset"));
        CHECK(free && free->isEnabled() && free->value() == 6 && freeReset && freeReset->isHidden(),
              "a studio's default is only where the setting starts");
        CHECK(!withKey<QLabel>(&dialog, QStringLiteral("Plugin/free"), QStringLiteral("settingLocked")), "and has no note");
        if (!free || !freeReset) return;
        free->setValue(2);
        CHECK(settings.get<int>("Plugin/free") == 2 && !freeReset->isHidden() &&
                  freeReset->toolTip().contains(QStringLiteral("Studio A's default: 6")),
              "changed, Reset goes back to the studio's default and says so: %s", qPrintable(freeReset->toolTip()));

        // What Reset Page to Defaults does.
        settings.resetCategory("My Plugin");
        CHECK(settings.get<int>("Plugin/level") == 8 && settings.get<int>("Plugin/free") == 6,
              "Reset Page leaves the lock and restores the studio's default");
    }
    // Without the lock, the dialog's row is the user's again.
    settings.setManaged({}, {});
    {
        usdcc::ui::SettingsDialog dialog(nullptr, settings);
        dialog.show();
        dialog.showCategory(QStringLiteral("My Plugin"));
        auto* level = withKey<QSpinBox>(&dialog, QStringLiteral("Plugin/level"));
        CHECK(level && level->isEnabled() && level->value() == 5, "unlocked, the user's own value is back and editable");
        CHECK(!withKey<QLabel>(&dialog, QStringLiteral("Plugin/level"), QStringLiteral("settingLocked")), "with no note");
    }
    usdcc::assets::setStudio({});
}

// A hidden setting has no row, and a group or a page of hidden settings only isn't there.
USDCC_TEST(settings_dialog_hidden_settings) {
    TestSettings testSettings;
    QTemporaryDir temp;
    usdcc::ui::UiScaleController scale(application(), temp.filePath(QStringLiteral("ui.ini")));
    Settings settings;
    settings.define({.key = "Peers/name", .category = "Peers", .group = "You", .label = "Name", .type = SettingType::String, .defaultValue = std::string("usdcc")});
    settings.define({.key = "Peers/relayUrl", .category = "Peers", .group = "You", .label = "Relay", .type = SettingType::String, .defaultValue = std::string(), .hidden = true});
    settings.define({.key = "Peers/relays", .category = "Peers", .group = "Kept elsewhere", .label = "More relays", .type = SettingType::String, .defaultValue = std::string(), .hidden = true});
    settings.define({.key = "Unseen/list", .category = "Unseen", .label = "A list", .type = SettingType::String, .defaultValue = std::string(), .hidden = true});
    settings.setValue("Peers/relayUrl", std::string("wss://relay.example"));
    settings.setValue("Peers/name", std::string("Anna"));

    usdcc::ui::SettingsDialog dialog(nullptr, settings);
    dialog.show();
    settle();
    CHECK(dialog.categories() == QStringList{"Peers"}, "the pages: %s", qPrintable(dialog.categories().join(", ")));
    CHECK(withKey<QWidget>(&dialog, QStringLiteral("Peers/name")) && !withKey<QWidget>(&dialog, QStringLiteral("Peers/relayUrl")) &&
              !withKey<QWidget>(&dialog, QStringLiteral("Peers/relays")),
          "a hidden setting has a row");
    QStringList groups;
    for (const QWidget* widget : dialog.findChildren<QWidget*>()) {
        if (widget->property("settingsGroup").isValid()) groups << widget->property("settingsGroup").toString();
    }
    CHECK(groups == QStringList{"You"}, "the page's groups: %s", qPrintable(groups.join(", ")));
    dialog.setFilterText(QStringLiteral("relay"));
    settle();
    CHECK(dialog.categories() == QStringList{"Peers"} && !withKey<QWidget>(&dialog, QStringLiteral("Peers/relayUrl")),
          "a search finds a hidden setting");
    dialog.setFilterText({});

    // Reset Page to Defaults leaves what the page doesn't show.
    dialog.showCategory(QStringLiteral("Peers"));
    for (QPushButton* button : dialog.findChildren<QPushButton*>()) {
        if (button->text() == "Reset Page to Defaults") button->click();
    }
    CHECK(settings.get<std::string>("Peers/name") == "usdcc" && settings.get<std::string>("Peers/relayUrl") == "wss://relay.example",
          "the page's reset: \"%s\", \"%s\"", settings.get<std::string>("Peers/name").c_str(),
          settings.get<std::string>("Peers/relayUrl").c_str());
}
