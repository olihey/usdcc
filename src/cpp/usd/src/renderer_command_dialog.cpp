#include "renderer_command_dialog.h"

#include "usdcc/ui/scaled_metrics.h"
#include "usdcc/ui/settings.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSpinBox>
#include <QStringList>

#include <limits>
#include <string>
#include <utility>
#include <variant>

namespace usdcc::usd {

namespace {
QString qs(const std::string& text) { return QString::fromStdString(text); }

// The extension of a filter's first pattern ("SVG Files (*.svg)" -> "svg"); empty for "*".
QString firstExtension(const QString& filter) {
    static const QRegularExpression pattern(QStringLiteral("\\*\\.([^\\s*?;)]+)"));
    return pattern.match(filter).captured(1);
}

QString pickWithSystem(QWidget* parent, const QString& title, const RendererCommandArgument& argument, const QString& start) {
    if (argument.path == RendererPathKind::Folder) return QFileDialog::getExistingDirectory(parent, title, start);
    QStringList filters;
    for (const std::string& filter : argument.filters) filters << qs(filter);
    if (filters.isEmpty() || argument.path == RendererPathKind::OpenFile) filters << QObject::tr("All Files (*)");
    QFileDialog dialog(parent, title);
    dialog.setNameFilters(filters);
    const QFileInfo at(start);
    if (argument.path == RendererPathKind::SaveFile) {
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setFileMode(QFileDialog::AnyFile);
        // Added by the dialog, so that it asks before replacing the file that is really written.
        dialog.setDefaultSuffix(firstExtension(filters.first()));
        QObject::connect(&dialog, &QFileDialog::filterSelected, &dialog,
                         [&dialog](const QString& filter) { dialog.setDefaultSuffix(firstExtension(filter)); });
        dialog.setDirectory(at.path());
        dialog.selectFile(at.fileName());
    } else {
        dialog.setAcceptMode(QFileDialog::AcceptOpen);
        dialog.setFileMode(QFileDialog::ExistingFile);
        dialog.setDirectory(at.isDir() ? start : at.path());
    }
    if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty()) return {};
    return dialog.selectedFiles().first();
}

RendererPathPicker& picker() {
    static RendererPathPicker current = pickWithSystem;
    return current;
}

QString folderKey(const RendererCommandContext& context, const RendererCommand& command, const RendererCommandArgument& argument) {
    return QStringLiteral("RendererCommands/%1.%2.%3")
        .arg(qs(context.renderer.GetString()), qs(command.name.GetString()), qs(argument.key.GetString()));
}

QString textOf(const PXR_NS::VtValue& value) {
    const std::optional<core::SettingValue> plain = toSettingValue(value);
    const std::string* text = plain ? std::get_if<std::string>(&*plain) : nullptr;
    return text ? qs(*text) : QString();
}

// Empty if the user cancels. `now` is where it starts, if there is something.
QString pickPath(QWidget* parent, const RendererCommandContext& context, const RendererCommand& command,
                 const RendererCommandArgument& argument, const QString& now) {
    QSettings settings = usdcc::ui::appSettings();
    const QString key = folderKey(context, command, argument);
    QString start = now;
    if (start.isEmpty()) {
        QString folder = settings.value(key).toString();
        if (folder.isEmpty() || !QDir(folder).exists()) folder = context.folder;
        if (folder.isEmpty() || !QDir(folder).exists()) folder = QDir::homePath();
        start = folder;
        if (argument.path == RendererPathKind::SaveFile) {
            const QString extension = argument.filters.empty() ? QString() : firstExtension(qs(argument.filters.front()));
            const QString name = context.fileName.isEmpty() ? QObject::tr("untitled") : context.fileName;
            start = QDir(folder).filePath(extension.isEmpty() ? name : name + QLatin1Char('.') + extension);
        }
    }
    const QString title = command.args.size() == 1 ? qs(command.label) : qs(argument.label);
    const QString chosen = picker()(parent, title, argument, start);
    if (chosen.isEmpty()) return {};
    settings.setValue(key, argument.path == RendererPathKind::Folder ? chosen : QFileInfo(chosen).absolutePath());
    return QDir::cleanPath(chosen);
}
}  // namespace

void setRendererPathPicker(RendererPathPicker other) { picker() = other ? std::move(other) : RendererPathPicker(pickWithSystem); }

std::optional<PXR_NS::HdCommandArgs> askRendererCommandArgs(const RendererCommand& command, const RendererCommandContext& context,
                                                            QWidget* parent) {
    if (command.args.empty()) return PXR_NS::HdCommandArgs();
    if (command.args.size() == 1 && command.args.front().path != RendererPathKind::None) {
        const RendererCommandArgument& argument = command.args.front();
        const QString chosen = pickPath(parent, context, command, argument, textOf(argument.defaultValue));
        if (chosen.isEmpty()) return std::nullopt;
        PXR_NS::HdCommandArgs args;
        if (const auto value = toRendererValue(chosen.toStdString(), argument.defaultValue)) args[argument.key.GetString()] = *value;
        return args;
    }
    RendererCommandDialog dialog(command, context, parent);
    if (dialog.exec() != QDialog::Accepted) return std::nullopt;
    return dialog.args();
}

RendererCommandDialog::RendererCommandDialog(const RendererCommand& command, const RendererCommandContext& context, QWidget* parent)
    : QDialog(parent), m_command(command), m_context(context) {
    setObjectName(QStringLiteral("rendererCommandDialog"));
    setWindowTitle(qs(command.label));
    auto* form = new QFormLayout(this);
    if (!command.help.empty()) {
        auto* help = new QLabel(qs(command.help), this);
        help->setWordWrap(true);
        form->addRow(help);
    }
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_run = buttons->button(QDialogButtonBox::Ok);
    m_run->setText(tr("Run"));
    for (const RendererCommandArgument& argument : m_command.args) {
        m_args[argument.key.GetString()] = argument.defaultValue;
        QWidget* editor = makeEditor(argument);
        editor->setToolTip(qs(argument.help));
        form->addRow(tr("%1:").arg(qs(argument.label)), editor);
    }
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    updateRun();
    resize(usdcc::ui::scaled::size(460, 10));
}

void RendererCommandDialog::set(const RendererCommandArgument& argument, const core::SettingValue& value) {
    if (const auto converted = toRendererValue(value, argument.defaultValue)) m_args[argument.key.GetString()] = *converted;
    updateRun();
}

void RendererCommandDialog::updateRun() {
    bool ready = true;
    for (const RendererCommandArgument& argument : m_command.args) {
        if (argument.required && textOf(m_args[argument.key.GetString()]).trimmed().isEmpty()) ready = false;
    }
    m_run->setEnabled(ready);
}

QWidget* RendererCommandDialog::makeEditor(const RendererCommandArgument& argument) {
    const QString name = QStringLiteral("commandArg_%1").arg(qs(argument.key.GetString()));
    const std::optional<core::SettingValue> fallback = toSettingValue(argument.defaultValue);
    switch (argument.type) {
        case core::SettingType::Bool: {
            auto* box = new QCheckBox(this);
            box->setObjectName(name);
            if (const bool* on = fallback ? std::get_if<bool>(&*fallback) : nullptr) box->setChecked(*on);
            connect(box, &QCheckBox::toggled, this, [this, argument](bool on) { set(argument, on); });
            return box;
        }
        case core::SettingType::Int: {
            auto* spin = new QSpinBox(this);
            spin->setObjectName(name);
            spin->setRange(argument.hasRange ? static_cast<int>(argument.minimum) : std::numeric_limits<int>::min(),
                           argument.hasRange ? static_cast<int>(argument.maximum) : std::numeric_limits<int>::max());
            if (const int* number = fallback ? std::get_if<int>(&*fallback) : nullptr) spin->setValue(*number);
            connect(spin, &QSpinBox::valueChanged, this, [this, argument](int value) { set(argument, value); });
            return spin;
        }
        case core::SettingType::Float: {
            auto* spin = new QDoubleSpinBox(this);
            spin->setObjectName(name);
            spin->setDecimals(4);
            spin->setRange(argument.hasRange ? argument.minimum : -1e9, argument.hasRange ? argument.maximum : 1e9);
            if (const double* number = fallback ? std::get_if<double>(&*fallback) : nullptr) spin->setValue(*number);
            connect(spin, &QDoubleSpinBox::valueChanged, this, [this, argument](double value) { set(argument, value); });
            return spin;
        }
        case core::SettingType::Choice: {
            auto* combo = new QComboBox(this);
            combo->setObjectName(name);
            for (const std::string& choice : argument.choices) combo->addItem(qs(choice));
            combo->setCurrentText(textOf(argument.defaultValue));
            connect(combo, &QComboBox::currentTextChanged, this,
                    [this, argument](const QString& text) { set(argument, text.toStdString()); });
            return combo;
        }
        default: break;
    }
    auto* edit = new QLineEdit(textOf(argument.defaultValue), this);
    edit->setObjectName(name);
    connect(edit, &QLineEdit::textChanged, this, [this, argument](const QString& text) { set(argument, text.toStdString()); });
    if (argument.path == RendererPathKind::None) return edit;
    auto* row = new QWidget(this);
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    // A file to write is picked, not typed: the system's dialog asks before one is replaced.
    edit->setReadOnly(argument.path == RendererPathKind::SaveFile);
    auto* browse = new QPushButton(tr("Browse..."), row);
    browse->setObjectName(name + QStringLiteral("_browse"));
    layout->addWidget(edit, 1);
    layout->addWidget(browse);
    connect(browse, &QPushButton::clicked, this, [this, argument, edit]() {
        const QString chosen = pickPath(this, m_context, m_command, argument, edit->text());
        if (!chosen.isEmpty()) edit->setText(chosen);
    });
    return row;
}

}  // namespace usdcc::usd
