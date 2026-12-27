#include "usdcc/ui/settings_dialog.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/ui/theme.h"

#include "usdcc/ui/app_settings.h"
#include "usdcc/ui/category_section.h"
#include "usdcc/ui/navigation.h"
#include "usdcc/ui/scaled_metrics.h"
#include "usdcc/ui/settings.h"

#include "usdcc/assets/studio_config.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFont>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QKeyEvent>
#include <QHBoxLayout>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QSet>
#include <QSettings>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <climits>
#include <functional>
#include <memory>
#include <utility>

namespace usdcc::ui {

namespace {

using core::SettingDefinition;
using core::Settings;
using core::SettingType;

using usdcc::core::qs;

// The tree's headings and the categories the app knows under each, in order. Any
// other category (a plugin's) is listed under "Other", alphabetically.
struct Heading {
    const char* title;
    QStringList categories;
};

const std::vector<Heading>& headings() {
    static const std::vector<Heading> list = {
        {QT_TRANSLATE_NOOP("SettingsDialog", "General"),
         {QStringLiteral("Appearance"), QStringLiteral("Files"), QStringLiteral("Shortcuts"),
          QStringLiteral("Navigation"), QStringLiteral("Notifications"), QStringLiteral("Updates")}},
        {QT_TRANSLATE_NOOP("SettingsDialog", "Viewport & Rendering"),
         {QStringLiteral("Viewport"), QStringLiteral("Materials"), QStringLiteral("Color Management"),
          QStringLiteral("Renderers"), QStringLiteral("Final Render"), QStringLiteral("RTX"), QStringLiteral("Physics"),
          QStringLiteral("Audio")}},
        {QT_TRANSLATE_NOOP("SettingsDialog", "Pipeline"),
         {QStringLiteral("Tools"), QStringLiteral("Validation"), QStringLiteral("Assets"), QStringLiteral("USD"),
          QStringLiteral("Python"), QStringLiteral("Plugins"), QStringLiteral("AI")}},
        {QT_TRANSLATE_NOOP("SettingsDialog", "Collaboration"), {QStringLiteral("Peers")}},
    };
    return list;
}

const char* const kOtherHeading = QT_TRANSLATE_NOOP("SettingsDialog", "Other");

// A category lists its groups in the tree only from this many: a page of one or two
// groups is short enough to see without them.
constexpr int kListedGroups = 3;

// What a tree item is (Qt::UserRole), and a category's page (kPageRole).
enum ItemKind {
    HeadingItem = 0,
    CategoryItem = 1,
    GroupItem = 2
};
constexpr int kKindRole = Qt::UserRole;
constexpr int kPageRole = Qt::UserRole + 1;

ItemKind kindOf(const QTreeWidgetItem* item) { return ItemKind(item->data(0, kKindRole).toInt()); }

QString valueText(const core::SettingValue& value) {
    if (const bool* b = std::get_if<bool>(&value)) return *b ? QStringLiteral("on") : QStringLiteral("off");
    if (const int* i = std::get_if<int>(&value)) return QString::number(*i);
    if (const double* d = std::get_if<double>(&value)) return QString::number(*d);
    const QString text = qs(std::get<std::string>(value));
    return text.isEmpty() ? QObject::tr("none") : text;
}

// The settings a page has a row for: not the hidden ones, which something else edits.
std::vector<const SettingDefinition*> shownDefinitions(const Settings& settings, const std::string& category) {
    std::vector<const SettingDefinition*> shown = settings.definitions(category);
    std::erase_if(shown, [](const SettingDefinition* definition) { return definition->hidden; });
    return shown;
}

}  // namespace

// What a locked setting's row says (docs/done/STUDIO_CONFIG.md §5): whose it is, and that config's
// own line and support link, if it has them. The config's text is shown as plain text.
QString SettingsDialog::lockedText(const QString& source) {
    QString text = QObject::tr("Set by %1, and can't be changed here.").arg(source.toHtmlEscaped());
    if (const assets::StudioInfo* config = assets::studio().find(source.toStdString())) {
        if (!config->message.empty()) text += QLatin1Char(' ') + qs(config->message).toHtmlEscaped();
        if (!config->support.empty()) {
            text += QStringLiteral(" <a href=\"%1\">%2</a>").arg(qs(config->support).toHtmlEscaped(), QObject::tr("Help"));
        }
    }
    return text;
}

namespace {

// The other Shortcut settings that use `key`'s sequence.
QStringList shortcutConflicts(const Settings& settings, const SettingDefinition& definition) {
    const QKeySequence sequence = settingShortcut(definition.key, settings);
    QStringList labels;
    if (sequence.isEmpty()) return labels;
    for (const SettingDefinition* other : settings.definitions()) {
        if (other->key != definition.key && other->type == SettingType::Shortcut &&
            settingShortcut(other->key, settings) == sequence) {
            labels << qs(other->label.empty() ? other->key : other->label);
        }
    }
    return labels;
}

// The other MouseBinding settings of `definition`'s group that have its binding: a drag
// can only do one of them.
QStringList mouseBindingConflicts(const Settings& settings, const SettingDefinition& definition) {
    const std::string binding = settings.get<std::string>(definition.key);
    QStringList labels;
    if (binding.empty()) return labels;
    for (const SettingDefinition* other : settings.definitions(definition.category)) {
        if (other->key != definition.key && other->type == SettingType::MouseBinding &&
            other->group == definition.group && settings.get<std::string>(other->key) == binding) {
            labels << qs(other->label.empty() ? other->key : other->label);
        }
    }
    return labels;
}

// Takes a mouse binding: a click arms it, and the next press on it, with the keys held,
// is the binding. Escape, or the focus going elsewhere, leaves it as it was; Backspace
// or Delete binds nothing.
class MouseBindingEdit : public QPushButton {
public:
    explicit MouseBindingEdit(QWidget* parent) : QPushButton(parent) {
        setObjectName(QStringLiteral("settingMouseBinding"));
        setFocusPolicy(Qt::StrongFocus);
        setAutoDefault(false);
        showBinding();
    }

    std::function<void(const core::MouseBinding&)> captured;

    void setBinding(const core::MouseBinding& binding) {
        m_binding = binding;
        m_armed = false;
        showBinding();
    }
    bool isArmed() const { return m_armed; }

protected:
    void mousePressEvent(QMouseEvent* event) override {
        event->accept();
        if (!m_armed) {
            if (event->button() != Qt::LeftButton) return;
            m_armed = true;
            setFocus(Qt::MouseFocusReason);
            showBinding();
            return;
        }
        m_armed = false;
        showBinding();
        const core::MouseBinding binding = mouseBinding(event->button(), event->modifiers());
        if (binding.isSet() && captured) captured(binding);
    }
    void mouseReleaseEvent(QMouseEvent* event) override { event->accept(); }
    void mouseDoubleClickEvent(QMouseEvent* event) override { mousePressEvent(event); }
    // The right button is one to bind, not a menu's.
    void contextMenuEvent(QContextMenuEvent* event) override { event->accept(); }
    void keyPressEvent(QKeyEvent* event) override {
        if (m_armed && event->key() == Qt::Key_Escape) {
            m_armed = false;
            showBinding();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Backspace || event->key() == Qt::Key_Delete) {
            m_armed = false;
            showBinding();
            if (captured) captured(core::MouseBinding{});
            event->accept();
            return;
        }
        // The modifiers are part of the press to come.
        if (m_armed) {
            event->accept();
            return;
        }
        QPushButton::keyPressEvent(event);
    }
    void focusOutEvent(QFocusEvent* event) override {
        m_armed = false;
        showBinding();
        QPushButton::focusOutEvent(event);
    }

private:
    void showBinding() {
        if (m_armed) {
            setText(QObject::tr("Press a mouse button…"));
        } else {
            setText(m_binding.isSet() ? mouseBindingLabel(m_binding) : QObject::tr("None"));
        }
        setToolTip(QObject::tr("Click, then press the mouse button with the keys to hold. Backspace binds nothing."));
    }

    core::MouseBinding m_binding;
    bool m_armed = false;
};

// A group's section on a page, by the group's name.
const char* const kGroupProperty = "settingsGroup";

// Where a group's folded state is remembered (UI state, docs/done/SETTINGS.md).
QString collapsedKey(const QString& category, const QString& group) {
    return QStringLiteral("SettingsDialog/collapsed/%1/%2").arg(category, group);
}

void storeCollapsed(const QString& category, const QString& group, bool collapsed) {
    QSettings settings = appSettings();
    if (collapsed) {
        settings.setValue(collapsedKey(category, group), true);
    } else {
        settings.remove(collapsedKey(category, group));
    }
}

// The group sections of a page, top to bottom.
QList<CategorySection*> groupSections(const QScrollArea* page) {
    QList<CategorySection*> sections;
    if (!page || !page->widget()) return sections;
    for (CategorySection* section : page->widget()->findChildren<CategorySection*>(Qt::FindDirectChildrenOnly)) {
        if (section->property(kGroupProperty).isValid()) sections << section;
    }
    std::sort(sections.begin(), sections.end(), [](const QWidget* a, const QWidget* b) { return a->y() < b->y(); });
    return sections;
}

// The category a tree item belongs to (its own when it is one); none for a heading.
QTreeWidgetItem* categoryItem(QTreeWidgetItem* item) {
    if (!item) return nullptr;
    switch (kindOf(item)) {
        case HeadingItem: return nullptr;
        case GroupItem: return item->parent();
        case CategoryItem: break;
    }
    return item;
}

// Every one of `words` (lower case) is in `text`.
bool matches(const QString& text, const QStringList& words) {
    for (const QString& word : words) {
        if (!text.contains(word)) return false;
    }
    return true;
}

QIcon swatch(const QColor& color) {
    QPixmap pixmap(scaled::size(14, 14));
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(theme::color(theme::Token::Overlay, 60));
    painter.setBrush(color);
    painter.drawRoundedRect(QRectF(pixmap.rect()).adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
    return QIcon(pixmap);
}

// An editor for one setting: the widget, and how to show the setting's value
// in it (called on every change of the setting, wherever it came from).
struct Editor {
    QWidget* widget = nullptr;
    std::function<void()> refresh;
    // A MouseBinding's: called with why the definition refused what was pressed, and
    // with nothing once a press is taken. The page sets it, to show the reason.
    std::shared_ptr<std::function<void(const QString&)>> refused;
};

Editor makeEditor(Settings& settings, const SettingDefinition& definition, QWidget* parent) {
    const std::string key = definition.key;
    switch (definition.type) {
        case SettingType::Bool: {
            auto* box = new QCheckBox(parent);
            QObject::connect(box, &QCheckBox::toggled, box, [&settings, key](bool on) { settings.setValue(key, on); });
            return {box, [&settings, key, box]() {
                        const QSignalBlocker block(box);
                        box->setChecked(settings.get<bool>(key));
                    }};
        }
        case SettingType::Int: {
            auto* spin = new QSpinBox(parent);
            const bool ranged = definition.maximum > definition.minimum;
            spin->setRange(ranged ? int(definition.minimum) : INT_MIN, ranged ? int(definition.maximum) : INT_MAX);
            spin->setKeyboardTracking(false);
            scaled::minimumWidth(spin, 90);
            QObject::connect(spin, &QSpinBox::valueChanged, spin, [&settings, key](int value) { settings.setValue(key, value); });
            return {spin, [&settings, key, spin]() {
                        const QSignalBlocker block(spin);
                        spin->setValue(settings.get<int>(key));
                    }};
        }
        case SettingType::Float: {
            auto* spin = new QDoubleSpinBox(parent);
            const bool ranged = definition.maximum > definition.minimum;
            spin->setRange(ranged ? definition.minimum : -1e12, ranged ? definition.maximum : 1e12);
            spin->setDecimals(3);
            spin->setKeyboardTracking(false);
            scaled::minimumWidth(spin, 90);
            QObject::connect(spin, &QDoubleSpinBox::valueChanged, spin,
                             [&settings, key](double value) { settings.setValue(key, value); });
            return {spin, [&settings, key, spin]() {
                        const QSignalBlocker block(spin);
                        spin->setValue(settings.get<double>(key));
                    }};
        }
        case SettingType::Choice: {
            auto* combo = new QComboBox(parent);
            for (const std::string& choice : definition.choices) combo->addItem(qs(choice));
            scaled::minimumWidth(combo, 140);
            QObject::connect(combo, &QComboBox::activated, combo, [&settings, key, combo](int index) {
                settings.setValue(key, combo->itemText(index).toStdString());
            });
            return {combo, [&settings, key, combo]() {
                        const QSignalBlocker block(combo);
                        combo->setCurrentText(qs(settings.get<std::string>(key)));
                    }};
        }
        case SettingType::String: {
            auto* edit = new QLineEdit(parent);
            scaled::minimumWidth(edit, 200);
            QObject::connect(edit, &QLineEdit::editingFinished, edit,
                             [&settings, key, edit]() { settings.setValue(key, edit->text().toStdString()); });
            return {edit, [&settings, key, edit]() {
                        const QSignalBlocker block(edit);
                        edit->setText(qs(settings.get<std::string>(key)));
                    }};
        }
        case SettingType::Folder: {
            auto* box = new QWidget(parent);
            auto* row = new QHBoxLayout(box);
            row->setContentsMargins(0, 0, 0, 0);
            scaled::spacing(row, 4);
            auto* edit = new QLineEdit(box);
            scaled::minimumWidth(edit, 200);
            row->addWidget(edit, 1);
            auto* browse = new QToolButton(box);
            browse->setObjectName(QStringLiteral("settingBrowse"));
            browse->setText(QObject::tr("Browse..."));
            row->addWidget(browse);
            QObject::connect(edit, &QLineEdit::editingFinished, edit,
                             [&settings, key, edit]() { settings.setValue(key, edit->text().toStdString()); });
            QObject::connect(browse, &QToolButton::clicked, browse, [&settings, key, edit, box]() {
                const QString folder = QFileDialog::getExistingDirectory(box->window(), QObject::tr("Choose a Folder"), edit->text());
                if (!folder.isEmpty()) settings.setValue(key, QDir::toNativeSeparators(folder).toStdString());
            });
            return {box, [&settings, key, edit]() {
                        const QSignalBlocker block(edit);
                        edit->setText(qs(settings.get<std::string>(key)));
                    }};
        }
        case SettingType::FolderList: {
        // The value's folders, between the fixed ones that come before and after
        // them; buttons to add, remove and reorder the value's.
            auto* box = new QWidget(parent);
            auto* row = new QHBoxLayout(box);
            row->setContentsMargins(0, 0, 0, 0);
            scaled::spacing(row, 4);
            auto* list = new QListWidget(box);
            list->setObjectName(QStringLiteral("settingFolderList"));
            list->setSelectionMode(QAbstractItemView::SingleSelection);
            scaled::minimumWidth(list, 200);
            scaled::fixedHeight(list, 120);
            row->addWidget(list, 1);
            auto* buttons = new QVBoxLayout;
            buttons->setContentsMargins(0, 0, 0, 0);
            scaled::spacing(buttons, 4);
            const auto button = [box, buttons](const char* name, const QString& text, const QString& tip) {
                auto* made = new QToolButton(box);
                made->setObjectName(QString::fromLatin1(name));
                made->setText(text);
                made->setToolTip(tip);
                made->setToolButtonStyle(Qt::ToolButtonTextOnly);
                made->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
                buttons->addWidget(made);
                return made;
            };
            QToolButton* add = button("settingFolderAdd", QObject::tr("Add..."), QObject::tr("Add a folder at the end"));
            QToolButton* remove = button("settingFolderRemove", QObject::tr("Remove"), QObject::tr("Remove the selected folder"));
            QToolButton* up = button("settingFolderUp", QObject::tr("Move Up"), QObject::tr("Look in the selected folder sooner"));
            QToolButton* down = button("settingFolderDown", QObject::tr("Move Down"), QObject::tr("Look in the selected folder later"));
            buttons->addStretch(1);
            row->addLayout(buttons);

        // The value's folders, and the one to select after the next refresh.
            const auto folders = [&settings, key]() {
                QStringList result;
                for (const QString& folder : qs(settings.get<std::string>(key)).split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
                    if (!folder.trimmed().isEmpty()) result << folder.trimmed();
                }
                return result;
            };
            const auto store = [&settings, key](const QStringList& value) {
                settings.setValue(key, value.join(QLatin1Char(';')).toStdString());
            };
            auto select = std::make_shared<int>(-1);
            const auto selected = [list]() {
                const QListWidgetItem* item = list->currentItem();
                return item && item->data(Qt::UserRole).isValid() ? item->data(Qt::UserRole).toInt() : -1;
            };
            const auto updateButtons = [folders, selected, remove, up, down]() {
                const int index = selected();
                remove->setEnabled(index >= 0);
                up->setEnabled(index > 0);
                down->setEnabled(index >= 0 && index + 1 < folders().size());
            };
            QObject::connect(list, &QListWidget::currentRowChanged, list, [updateButtons]() { updateButtons(); });
            QObject::connect(add, &QToolButton::clicked, add, [folders, store, select, box]() {
                const QString chosen = QFileDialog::getExistingDirectory(box->window(), QObject::tr("Choose a Folder"));
                if (chosen.isEmpty()) return;
                QStringList value = folders();
                const QString folder = QDir::toNativeSeparators(chosen);
                if (!value.contains(folder, Qt::CaseInsensitive)) value << folder;
                *select = int(value.indexOf(folder));
                store(value);
            });
            QObject::connect(remove, &QToolButton::clicked, remove, [folders, store, selected, select]() {
                QStringList value = folders();
                const int index = selected();
                if (index < 0 || index >= value.size()) return;
                value.removeAt(index);
                *select = std::min(index, int(value.size()) - 1);
                store(value);
            });
            const auto move = [folders, store, selected, select](int by) {
                QStringList value = folders();
                const int index = selected();
                const int to = index + by;
                if (index < 0 || to < 0 || to >= value.size()) return;
                value.move(index, to);
                *select = to;
                store(value);
            };
            QObject::connect(up, &QToolButton::clicked, up, [move]() { move(-1); });
            QObject::connect(down, &QToolButton::clicked, down, [move]() { move(1); });

            const std::vector<core::SettingDefinition::FixedFolder> fixed = definition.fixedFolders;
            return {box, [folders, fixed, list, select, updateButtons]() {
                        const QSignalBlocker block(list);
                        list->clear();
                        const auto missing = [](const QString& folder) {
                            return QFileInfo(folder).isDir() ? QString() : QObject::tr(" (missing)");
                        };
                        const auto addFixed = [&](bool after) {
                            for (const auto& folder : fixed) {
                                if (folder.after != after) continue;
                                const QString path = QDir::toNativeSeparators(qs(folder.folder));
                                auto* item = new QListWidgetItem(QStringLiteral("%1: %2%3").arg(qs(folder.label), path, missing(path)), list);
                                item->setFlags(Qt::NoItemFlags);  // greyed: always there
                                item->setToolTip(QObject::tr("Always used; can't be removed"));
                            }
                        };
                        addFixed(false);
                        const QStringList value = folders();
                        for (int i = 0; i < value.size(); ++i) {
                            auto* item = new QListWidgetItem(value[i] + missing(value[i]), list);
                            item->setData(Qt::UserRole, i);
                            item->setToolTip(value[i]);
                            if (i == *select) list->setCurrentItem(item);
                        }
                        addFixed(true);
                        *select = -1;
                        updateButtons();
                    }};
        }
        case SettingType::Color: {
            auto* button = new QToolButton(parent);
            button->setObjectName(QStringLiteral("settingColorButton"));
            button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            button->setToolTip(QObject::tr("Pick a color"));
            scaled::minimumWidth(button, 110);
            QObject::connect(button, &QToolButton::clicked, button, [&settings, key, button]() {
                const QColor original = settingColor(key, settings);
                QColorDialog dialog(original, button->window());
            // Qt's own dialog: the native one doesn't report the color while
            // it is being picked, so nothing could follow it live.
                dialog.setOption(QColorDialog::DontUseNativeDialog);
                dialog.setWindowTitle(QObject::tr("Choose a Color"));
            // Restyling the whole app on every mouse move would lag: apply
            // the latest color at most every 100 ms.
                QTimer apply;
                apply.setSingleShot(true);
                apply.setInterval(100);
                QColor pending = original;
                QObject::connect(&apply, &QTimer::timeout, &dialog, [&settings, key, &pending]() {
                    settings.setValue(key, pending.name().toStdString());
                });
                QObject::connect(&dialog, &QColorDialog::currentColorChanged, &dialog, [&pending, &apply](const QColor& color) {
                    pending = color;
                    if (!apply.isActive()) apply.start();
                });
                const bool accepted = dialog.exec() == QDialog::Accepted;
                apply.stop();
                settings.setValue(key, (accepted ? dialog.selectedColor() : original).name().toStdString());
            });
            return {button, [&settings, key, button]() {
                        const QColor color = settingColor(key, settings);
                        button->setIcon(swatch(color));
                        button->setText(color.name());
                    }};
        }
        case SettingType::Shortcut: {
            auto* edit = new QKeySequenceEdit(parent);
            edit->setMaximumSequenceLength(1);
            edit->setClearButtonEnabled(true);
            scaled::minimumWidth(edit, 140);
            QObject::connect(edit, &QKeySequenceEdit::keySequenceChanged, edit,
                             [&settings, key](const QKeySequence& sequence) {
                                 settings.setValue(key, shortcutText(sequence));
                             });
            return {edit, [&settings, key, edit]() {
                        const QSignalBlocker block(edit);
                        edit->setKeySequence(settingShortcut(key, settings));
                    }};
        }
        case SettingType::MouseBinding: {
            auto* edit = new MouseBindingEdit(parent);
            scaled::minimumWidth(edit, 140);
            auto refused = std::make_shared<std::function<void(const QString&)>>();
            edit->captured = [&settings, key, refused](const core::MouseBinding& binding) {
                const std::string text = core::mouseBindingText(binding);
            // The definition as it is now: a plugin may have defined it again.
                const SettingDefinition* current = settings.definition(key);
                const std::string why = current && current->refuses && core::SettingValue(text) != current->defaultValue
                                            ? current->refuses(text)
                                            : std::string();
                if (*refused) (*refused)(qs(why));
                if (why.empty()) settings.setValue(key, text);
            };
            return {edit,
                    [&settings, key, edit]() {
                        edit->setBinding(
                            core::parseMouseBinding(settings.get<std::string>(key)).value_or(core::MouseBinding{}));
                    },
                    refused};
        }
        case SettingType::Action: {
            auto* button = new QPushButton(parent);
            button->setObjectName(QStringLiteral("settingAction"));
            QObject::connect(button, &QPushButton::clicked, button, [&settings, key]() {
            // The definition as it is now: a plugin may have defined it again.
                const SettingDefinition* current = settings.definition(key);
                if (current && current->action) current->action();
            });
            return {button, [&settings, key, button]() { button->setText(QString::fromStdString(settings.get<std::string>(key))); }};
        }
    }
    return {new QWidget(parent), []() {}};
}

}  // namespace

SettingsDialog::SettingsDialog(QWidget* parent, core::Settings& settings) : QDialog(parent), m_settings(settings) {
    setObjectName(QStringLiteral("settingsDialog"));
    setWindowTitle(tr("Settings"));
    resize(scaled::size(760, 520));

    m_search = new QLineEdit(this);
    m_search->setObjectName(QStringLiteral("settingsSearch"));
    m_search->setPlaceholderText(tr("Search settings"));
    m_search->setClearButtonEnabled(true);
    scaled::fixedWidth(m_search, 190);
    connect(m_search, &QLineEdit::textChanged, this, [this]() { applyFilter(); });

    m_categories = new QTreeWidget(this);
    m_categories->setObjectName(QStringLiteral("settingsCategories"));
    m_categories->setHeaderHidden(true);
    m_categories->setColumnCount(1);
    m_categories->setUniformRowHeights(true);
    m_categories->setIndentation(scaled::pixels(12));
    scaled::fixedWidth(m_categories, 190);
    m_pages = new QStackedWidget(this);
    connect(m_categories, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
        QTreeWidgetItem* category = categoryItem(item);
        if (!category) return;
        const int index = category->data(0, kPageRole).toInt();
        m_pages->setCurrentIndex(index);
        if (m_search->text().trimmed().isEmpty()) expandOnly(category);
        scrollPageTo(index, item == category ? QString() : item->text(0));
    });

    m_noMatches = new QLabel(tr("No settings match the search."), this);
    m_noMatches->setObjectName(QStringLiteral("propertyNote"));
    m_noMatches->setAlignment(Qt::AlignCenter);
    m_noMatches->hide();

    auto* left = new QVBoxLayout;
    scaled::spacing(left, 6);
    left->addWidget(m_search);
    left->addWidget(m_categories, 1);
    auto* right = new QVBoxLayout;
    right->setSpacing(0);
    right->addWidget(m_pages, 1);
    right->addWidget(m_noMatches, 1);

    auto* body = new QHBoxLayout;
    scaled::spacing(body, 12);
    body->addLayout(left);
    body->addLayout(right, 1);

    m_resetPage = new QPushButton(tr("Reset Page to Defaults"), this);
    // Not the default button: Enter must never reset a page.
    m_resetPage->setAutoDefault(false);
    m_resetPage->setToolTip(tr("Every setting on this page back to its default"));
    connect(m_resetPage, &QPushButton::clicked, this, [this]() {
        const QString category = currentCategory();
        if (!category.isEmpty()) m_settings.resetCategory(category.toStdString());
    });
    auto* note = new QLabel(tr("Changes apply immediately."), this);
    note->setObjectName(QStringLiteral("propertyNote"));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    // No default button: Enter in a field (the UI scale's spin box) must not
    // close the dialog — see keyPressEvent().
    buttons->button(QDialogButtonBox::Close)->setAutoDefault(false);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* bottom = new QHBoxLayout;
    bottom->addWidget(m_resetPage);
    bottom->addWidget(note, 1);
    bottom->addWidget(buttons);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(body, 1);
    layout->addLayout(bottom);

    // A plugin may define settings while the dialog is open: rebuild the
    // pages, once for a whole batch of definitions.
    m_definedConnection = m_settings.defined.connect([this](const std::string&) { scheduleRebuild(); });
    rebuild();
}

SettingsDialog::~SettingsDialog() = default;

void SettingsDialog::keyPressEvent(QKeyEvent* event) {
    // QDialog would click the default button. The editor has already
    // committed its value by now (spin boxes and line edits do on Enter), and
    // that is all Enter should do here.
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        event->accept();
        return;
    }
    // Escape clears a search before it closes the dialog.
    if (event->key() == Qt::Key_Escape && !m_search->text().isEmpty()) {
        m_search->clear();
        event->accept();
        return;
    }
    QDialog::keyPressEvent(event);
}

namespace {
std::function<void()>& beforeShow() {
    static std::function<void()> prepare;
    return prepare;
}
}  // namespace

void SettingsDialog::setBeforeShow(std::function<void()> prepare) { beforeShow() = std::move(prepare); }

SettingsDialog* SettingsDialog::showDialog(QWidget* parent) {
    static QPointer<SettingsDialog> dialog;
    if (!dialog) {
        if (beforeShow()) beforeShow()();
        dialog = new SettingsDialog(parent);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
    }
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
    return dialog;
}

QStringList SettingsDialog::categories() const {
    QStringList result;
    for (const QTreeWidgetItem* item : m_categoryItems) result << item->text(0);
    return result;
}

QString SettingsDialog::headingOf(const QString& category) {
    for (const Heading& heading : headings()) {
        if (heading.categories.contains(category)) return tr(heading.title);
    }
    return tr(kOtherHeading);
}

QString SettingsDialog::currentCategory() const {
    const QTreeWidgetItem* item = categoryItem(m_categories->currentItem());
    return item ? item->text(0) : QString();
}

QString SettingsDialog::currentGroup() const {
    const QTreeWidgetItem* item = m_categories->currentItem();
    return item && kindOf(item) == GroupItem ? item->text(0) : QString();
}

QString SettingsDialog::filterText() const { return m_search->text(); }

void SettingsDialog::setFilterText(const QString& text) { m_search->setText(text); }

QTreeWidgetItem* SettingsDialog::categoryItemAt(int index) const {
    return index >= 0 && index < int(m_categoryItems.size()) ? m_categoryItems[std::size_t(index)] : nullptr;
}

void SettingsDialog::expandOnly(QTreeWidgetItem* category) {
    for (QTreeWidgetItem* item : m_categoryItems) {
        if (item->childCount() > 0) item->setExpanded(item == category);
    }
}

bool SettingsDialog::showCategory(const QString& category, const QString& group) {
    QTreeWidgetItem* top = nullptr;
    for (QTreeWidgetItem* item : m_categoryItems) {
        if (item->text(0) == category) top = item;
    }
    if (!top) return false;
    // A page the search hides is still shown when asked for by name.
    if (top->isHidden()) m_search->clear();
    QTreeWidgetItem* target = top;
    for (int i = 0; !group.isEmpty() && i < top->childCount(); ++i) {
        if (top->child(i)->text(0) == group && !top->child(i)->isHidden()) target = top->child(i);
    }
    const int index = top->data(0, kPageRole).toInt();
    if (target == m_categories->currentItem()) {
        scrollPageTo(index, group);
    } else {
        m_categories->setCurrentItem(target);
        // A group with no branch of its own (a short page's) is still scrolled to.
        if (target == top && !group.isEmpty()) scrollPageTo(index, group);
    }
    return true;
}

void SettingsDialog::scrollPageTo(int index, const QString& group) {
    auto* scroll = qobject_cast<QScrollArea*>(m_pages->widget(index));
    if (!scroll || !scroll->widget()) return;
    // Picking a folded group unfolds it: it is what was asked to be seen.
    for (CategorySection* section : groupSections(scroll)) {
        if (!group.isEmpty() && section->property(kGroupProperty).toString() == group && section->isCollapsed()) {
            section->setCollapsed(false);
            storeCollapsed(categoryItemAt(index)->text(0), group, false);
        }
    }
    const auto apply = [this, scroll, group]() {
        int y = 0;
        if (!group.isEmpty()) {
            if (QLayout* layout = scroll->widget()->layout()) layout->activate();
            for (const CategorySection* section : groupSections(scroll)) {
                if (section->property(kGroupProperty).toString() == group) {
                    y = section->y();
                    break;
                }
            }
        }
        m_scrolling = true;
        scroll->verticalScrollBar()->setValue(y);
        m_scrolling = false;
    };
    apply();
    // A page that hasn't been shown yet isn't laid out: scroll again once it is.
    QTimer::singleShot(0, scroll, [this, index, apply]() {
        if (m_pages->currentIndex() == index) apply();
    });
}

void SettingsDialog::followScroll(int index) {
    if (m_scrolling || index != m_pages->currentIndex()) return;
    QTreeWidgetItem* category = categoryItemAt(index);
    auto* scroll = qobject_cast<QScrollArea*>(m_pages->widget(index));
    if (!category || category->childCount() == 0 || !category->isExpanded() || !scroll || !scroll->widget()) return;
    // The last section starting at or above the top of the view; the category above the first.
    const int top = scroll->verticalScrollBar()->value() + scaled::pixels(12);
    QString group;
    for (const CategorySection* section : groupSections(scroll)) {
        if (section->isVisible() && section->y() <= top) group = section->property(kGroupProperty).toString();
    }
    QTreeWidgetItem* target = category;
    for (int i = 0; !group.isEmpty() && i < category->childCount(); ++i) {
        if (category->child(i)->text(0) == group) target = category->child(i);
    }
    if (target == m_categories->currentItem()) return;
    const QSignalBlocker block(m_categories);
    m_categories->setCurrentItem(target);
}

void SettingsDialog::scheduleRebuild() {
    if (m_rebuildScheduled) return;
    m_rebuildScheduled = true;
    // Later, not inside Settings::defined: the rebuild deletes editors whose
    // own connections may be part of the notification in progress.
    QTimer::singleShot(0, this, [this]() {
        m_rebuildScheduled = false;
        rebuild();
    });
}

void SettingsDialog::rebuild() {
    const QString current = currentCategory();
    const QString group = currentGroup();

    // The categories under each heading: the known ones in their order, then the others
    // alphabetically under the last.
    std::vector<std::pair<QString, QStringList>> listed;
    QStringList known;
    for (const Heading& heading : headings()) {
        QStringList categories;
        for (const QString& category : heading.categories) {
            if (!shownDefinitions(m_settings, category.toStdString()).empty()) categories << category;
        }
        known << heading.categories;
        listed.emplace_back(tr(heading.title), categories);
    }
    QStringList others;
    for (const std::string& category : m_settings.categories()) {
        if (!known.contains(qs(category)) && !shownDefinitions(m_settings, category).empty()) others << qs(category);
    }
    std::sort(others.begin(), others.end(),
              [](const QString& a, const QString& b) { return QString::localeAwareCompare(a, b) < 0; });
    listed.emplace_back(tr(kOtherHeading), others);

    const QSignalBlocker block(m_categories);
    m_categories->clear();
    m_categoryItems.clear();
    m_rows.clear();
    while (m_pages->count() > 0) {
        QWidget* page = m_pages->widget(0);
        m_pages->removeWidget(page);
        delete page;
    }
    for (const auto& [title, categories] : listed) {
        if (categories.isEmpty()) continue;
        // A heading is a label, not a place: it can't be picked, and the arrow keys pass it.
        auto* heading = new QTreeWidgetItem(m_categories, {title});
        heading->setData(0, kKindRole, HeadingItem);
        heading->setFlags(Qt::NoItemFlags);
        QFont font = m_categories->font();
        font.setBold(true);
        font.setCapitalization(QFont::AllUppercase);
        font.setPointSizeF(font.pointSizeF() * 0.85);
        heading->setFont(0, font);
        for (const QString& category : categories) {
            auto* item = new QTreeWidgetItem(m_categories, {category});
            item->setData(0, kKindRole, CategoryItem);
            item->setData(0, kPageRole, m_pages->count());
            m_categoryItems.push_back(item);
            QStringList groups;
            m_pages->addWidget(buildPage(category.toStdString(), groups));
            if (groups.size() >= kListedGroups) {
                for (const QString& name : groups) {
                    auto* child = new QTreeWidgetItem(item, {name});
                    child->setData(0, kKindRole, GroupItem);
                }
            }
        }
    }
    const QStringList names = categories();
    const int row = std::max(0, int(names.indexOf(current)));
    if (QTreeWidgetItem* category = categoryItemAt(row)) {
        QTreeWidgetItem* target = category;
        for (int i = 0; !group.isEmpty() && i < category->childCount(); ++i) {
            if (category->child(i)->text(0) == group) target = category->child(i);
        }
        expandOnly(category);
        m_categories->setCurrentItem(target);
        m_pages->setCurrentIndex(row);
        if (target != category) scrollPageTo(row, group);
    }
    applyFilter();
}

void SettingsDialog::applyFilter() {
    const QStringList words = m_search->text().toLower().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    const bool filtering = !words.isEmpty();

    // The rows, and from them which groups and pages have something to show.
    std::vector<bool> pageShown(m_categoryItems.size(), false);
    std::vector<QSet<QString>> groupsShown(m_categoryItems.size());
    for (FilterRow& row : m_rows) {
        const bool shown = matches(row.text, words);
        *row.shown = shown;
        for (QWidget* widget : row.widgets) widget->setVisible(shown);
        row.refresh();  // the widgets that also come and go with the value
        if (shown) {
            pageShown[std::size_t(row.page)] = true;
            groupsShown[std::size_t(row.page)].insert(row.group);
        }
    }
    for (std::size_t page = 0; page < m_categoryItems.size(); ++page) {
        auto* scroll = qobject_cast<QScrollArea*>(m_pages->widget(int(page)));
        if (!scroll || !scroll->widget()) continue;
        for (CategorySection* section : groupSections(scroll)) {
            const bool shown = groupsShown[page].contains(section->property(kGroupProperty).toString());
            section->setVisible(shown);
            // What the search found is shown, folded group or not.
            section->setForceExpanded(filtering && shown);
        }
        // The settings without a group sit above the sections.
        if (QWidget* ungrouped = scroll->widget()->findChild<QWidget*>(QStringLiteral("settingsUngrouped"),
                                                                       Qt::FindDirectChildrenOnly)) {
            ungrouped->setVisible(groupsShown[page].contains(QString()));
        }
    }

    // The tree: the categories with something to show, their groups that have, and the
    // headings over them.
    const QSignalBlocker block(m_categories);
    QTreeWidgetItem* heading = nullptr;
    bool headingUsed = false;
    const auto closeHeading = [&]() {
        if (heading) heading->setHidden(!headingUsed);
    };
    for (int i = 0; i < m_categories->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = m_categories->topLevelItem(i);
        if (kindOf(item) == HeadingItem) {
            closeHeading();
            heading = item;
            headingUsed = false;
            continue;
        }
        const std::size_t page = std::size_t(item->data(0, kPageRole).toInt());
        const bool shown = pageShown[page];
        item->setHidden(!shown);
        headingUsed = headingUsed || shown;
        for (int c = 0; c < item->childCount(); ++c) {
            item->child(c)->setHidden(!groupsShown[page].contains(item->child(c)->text(0)));
        }
    }
    closeHeading();

    // Stay on the page shown if it still has something; otherwise the first that has.
    QTreeWidgetItem* current = categoryItem(m_categories->currentItem());
    if (current && current->isHidden()) current = nullptr;
    for (std::size_t i = 0; !current && i < m_categoryItems.size(); ++i) {
        if (!m_categoryItems[i]->isHidden()) current = m_categoryItems[i];
    }
    // A hidden group picked gives way to its category.
    if (current && (!m_categories->currentItem() || m_categories->currentItem()->isHidden())) {
        m_categories->setCurrentItem(current);
    }
    if (current) m_pages->setCurrentIndex(current->data(0, kPageRole).toInt());
    if (filtering) {
        // Every category the search found lists where in it.
        for (QTreeWidgetItem* item : m_categoryItems) {
            if (item->childCount() > 0) item->setExpanded(!item->isHidden());
        }
    } else {
        expandOnly(current);
    }
    m_pages->setVisible(current != nullptr);
    m_noMatches->setVisible(current == nullptr);
    m_resetPage->setEnabled(current != nullptr);
}

QWidget* SettingsDialog::buildPage(const std::string& category, QStringList& groupNames) {
    auto* scroll = new QScrollArea;
    scroll->setObjectName(QStringLiteral("settingsPage"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* content = new QWidget;
    content->setObjectName(QStringLiteral("settingsPageContent"));
    auto* layout = new QVBoxLayout(content);
    scaled::margins(layout, 4, 0, 8, 0);
    scaled::spacing(layout, 4);

    // Groups in the order their first setting was defined.
    std::vector<std::string> groups;
    const std::vector<const SettingDefinition*> definitions = shownDefinitions(m_settings, category);
    for (const SettingDefinition* definition : definitions) {
        if (std::find(groups.begin(), groups.end(), definition->group) == groups.end()) {
            groups.push_back(definition->group);
        }
    }

    const QSettings uiState = appSettings();
    for (const std::string& group : groups) {
        // A named group is a section that folds, as in the attribute editor;
        // settings without a group sit above the sections, unfolded.
        auto* rows = new QWidget(content);
        if (group.empty()) {
            rows->setObjectName(QStringLiteral("settingsUngrouped"));
            layout->addWidget(rows);
        } else {
            const QString name = qs(group);
            const QString categoryName = qs(category);
            auto* section = new CategorySection(collapsedKey(categoryName, name), name, content);
            section->setProperty(kGroupProperty, name);
            // As much room under the title bar as above it (the last section's 10 below
            // its rows, and the page's 4 between sections), so the rows don't touch it.
            section->setBodyMargins(14, 14, 0, 10);
            section->setCollapsed(uiState.value(collapsedKey(categoryName, name), false).toBool());
            connect(section, &CategorySection::collapsedChanged, this,
                    [categoryName, name](bool collapsed) { storeCollapsed(categoryName, name, collapsed); });
            section->addRow(rows);
            layout->addWidget(section);
            groupNames << name;
        }
        auto* grid = new QGridLayout(rows);
        grid->setContentsMargins(0, 0, 0, 0);
        scaled::spacing(grid, 8);
        grid->setColumnStretch(1, 1);
        int row = 0;
        for (const SettingDefinition* definition : definitions) {
            if (definition->group != group) continue;
            const std::string key = definition->key;

            auto* label = new QLabel(qs(definition->label.empty() ? key : definition->label), content);
            label->setObjectName(QStringLiteral("settingLabel"));
            label->setToolTip(qs(key));
            scaled::minimumWidth(label, 150);

            Editor editor = makeEditor(m_settings, *definition, content);
            editor.widget->setObjectName(editor.widget->objectName().isEmpty()
                                             ? QStringLiteral("settingEditor")
                                             : editor.widget->objectName());
            editor.widget->setProperty("settingKey", qs(key));
            auto* editorRow = new QHBoxLayout;
            editorRow->setContentsMargins(0, 0, 0, 0);
            // Text and paths get the room there is; the others keep their size.
            if (definition->type == SettingType::String || definition->type == SettingType::Folder ||
                definition->type == SettingType::FolderList) {
                editorRow->addWidget(editor.widget, 1);
            } else {
                editorRow->addWidget(editor.widget);
                editorRow->addStretch(1);
            }

            auto* reset = new QToolButton(content);
            reset->setObjectName(QStringLiteral("settingReset"));
            reset->setText(tr("Reset"));
            reset->setProperty("settingKey", qs(key));
            // A studio config's default says whose it is (docs/done/STUDIO_CONFIG.md §5).
            const QString defaultBy = qs(m_settings.defaultBy(key));
            reset->setToolTip(defaultBy.isEmpty()
                                  ? tr("Back to the default: %1").arg(valueText(definition->defaultValue))
                                  : tr("Back to %1's default: %2").arg(defaultBy, valueText(definition->defaultValue)));
            QSizePolicy keepSpace = reset->sizePolicy();
            keepSpace.setRetainSizeWhenHidden(true);
            reset->setSizePolicy(keepSpace);
            connect(reset, &QToolButton::clicked, this, [this, key]() { m_settings.reset(key); });

            grid->addWidget(label, row, 0, Qt::AlignLeft | Qt::AlignVCenter);
            grid->addLayout(editorRow, row, 1);
            grid->addWidget(reset, row, 2);
            ++row;

            // A setting a studio config locks: its editor is off, and the row says whose it is.
            QLabel* locked = nullptr;
            if (m_settings.isLocked(key)) {
                locked = new QLabel(lockedText(qs(m_settings.lockedBy(key))), content);
                locked->setObjectName(QStringLiteral("settingLocked"));
                locked->setProperty("settingKey", qs(key));
                locked->setWordWrap(true);
                locked->setTextFormat(Qt::RichText);
                // A support link opens in the browser, on a click only.
                locked->setOpenExternalLinks(true);
                grid->addWidget(locked, row++, 1, 1, 2);
            }
            QLabel* conflict = nullptr;
            if (definition->type == SettingType::Shortcut || definition->type == SettingType::MouseBinding) {
                conflict = new QLabel(content);
                conflict->setObjectName(QStringLiteral("settingConflict"));
                conflict->setProperty("settingKey", qs(key));
                grid->addWidget(conflict, row++, 1);
            }
            // What an action found, under its button: there while it has something to say.
            QLabel* status = nullptr;
            if (definition->type == SettingType::Action && definition->status) {
                status = new QLabel(content);
                status->setObjectName(QStringLiteral("settingStatus"));
                status->setProperty("settingKey", qs(key));
                status->setWordWrap(true);
                status->setTextInteractionFlags(Qt::TextSelectableByMouse);
                grid->addWidget(status, row++, 1, 1, 2);
            }
            QLabel* description = nullptr;
            if (!definition->description.empty()) {
                description = new QLabel(qs(definition->description), content);
                description->setObjectName(QStringLiteral("propertyNote"));
                description->setWordWrap(true);
                grid->addWidget(description, row++, 1, 1, 2);
            }
            QLabel* nextStart = nullptr;
            if (definition->appliesAtNextStart) {
                nextStart = new QLabel(tr("Takes effect at the next start."), content);
                nextStart->setObjectName(QStringLiteral("settingNextStart"));
                nextStart->setProperty("settingKey", qs(key));
                grid->addWidget(nextStart, row++, 1, 1, 2);
            }

            // Whether the search shows the row: the widgets below come and go with the
            // value too, and are only shown while both say so.
            auto shown = std::make_shared<bool>(true);
            const auto refresh = [this, key, show = editor.refresh, widget = editor.widget, reset, conflict, nextStart, locked,
                                  status, shown]() {
                show();
                if (status) {
                    // The definition as it is now: its owner may have defined it again.
                    const SettingDefinition* current = m_settings.definition(key);
                    const SettingDefinition::Status now =
                        current && current->status ? current->status() : SettingDefinition::Status{};
                    using Kind = SettingDefinition::Status::Kind;
                    if (now.lines.empty()) {
                        status->setTextFormat(Qt::PlainText);
                        status->setText(qs(now.text));
                    } else {
                        // Each in its own color; a note in the label's.
                        QStringList lines;
                        for (const SettingDefinition::Status::Line& line : now.lines) {
                            const QString text = qs(line.text).toHtmlEscaped();
                            lines << (line.kind == Kind::Note
                                          ? text
                                          : QStringLiteral("<span style=\"color:%1\">%2</span>")
                                                .arg(theme::color(line.kind == Kind::Good ? theme::Token::Success
                                                                                          : theme::Token::Error)
                                                         .name(),
                                                     text));
                        }
                        status->setTextFormat(Qt::RichText);
                        status->setText(lines.join(QStringLiteral("<br>")));
                    }
                    const QString kind = !now.lines.empty()          ? QStringLiteral("note")
                                         : now.kind == Kind::Good    ? QStringLiteral("good")
                                         : now.kind == Kind::Problem ? QStringLiteral("problem")
                                                                     : QStringLiteral("note");
                    if (status->property("kind").toString() != kind) {
                        // The theme colors it by this.
                        status->setProperty("kind", kind);
                        status->style()->unpolish(status);
                        status->style()->polish(status);
                    }
                    status->setVisible(*shown && (!now.text.empty() || !now.lines.empty()));
                }
                const bool isLocked = m_settings.isLocked(key);
                widget->setEnabled(!isLocked);
                if (locked) locked->setVisible(*shown && isLocked);
                // A row the search hides keeps no room for its Reset button.
                QSizePolicy policy = reset->sizePolicy();
                policy.setRetainSizeWhenHidden(*shown);
                reset->setSizePolicy(policy);
                reset->setVisible(*shown && !isLocked && !m_settings.isDefault(key));
                if (nextStart) nextStart->setVisible(*shown && m_settings.isPendingNextStart(key));
                if (conflict) {
                    const SettingDefinition* current = m_settings.definition(key);
                    QStringList others;
                    if (current && current->type == SettingType::MouseBinding) {
                        others = mouseBindingConflicts(m_settings, *current);
                    } else if (current) {
                        others = shortcutConflicts(m_settings, *current);
                    }
                    conflict->setText(others.isEmpty() ? QString() : tr("Also used by: %1").arg(others.join(", ")));
                    conflict->setVisible(*shown && !others.isEmpty());
                }
            };
            // What was pressed and refused, until the next press or change.
            if (editor.refused && conflict) {
                *editor.refused = [conflict, refresh](const QString& why) {
                    if (why.isEmpty()) {
                        refresh();
                    } else {
                        conflict->setText(why);
                        conflict->setVisible(true);
                    }
                };
            }
            FilterRow filterRow;
            filterRow.page = m_pages->count();  // the page's index once added
            filterRow.group = qs(group);
            filterRow.text = QStringList({label->text(), qs(key), qs(definition->description), qs(group), qs(category)})
                                 .join(QLatin1Char('\n'))
                                 .toLower();
            filterRow.shown = shown;
            filterRow.refresh = refresh;
            filterRow.widgets = {label, editor.widget};
            if (description) filterRow.widgets.push_back(description);
            m_rows.push_back(std::move(filterRow));
            if (status) onSettingStatusChanged(label, key, refresh, m_settings);
            // Shortcut conflicts depend on the other shortcuts too.
            if (conflict) {
                onSettingsChanged(label, [refresh](const std::string&) { refresh(); }, m_settings);
            } else {
                onSettingChanged(label, key, refresh, m_settings);
            }
            refresh();
        }
    }
    layout->addStretch(1);
    scroll->setWidget(content);
    const int index = m_pages->count();  // the page's index once added
    connect(scroll->verticalScrollBar(), &QScrollBar::valueChanged, this, [this, index]() { followScroll(index); });
    return scroll;
}

}  // namespace usdcc::ui
