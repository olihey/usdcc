#pragma once

// Asks for the arguments of a render delegate's command before it runs
// (docs/done/RENDERER_HINTS.md §2.1): "Write SVG" for the file to write. A command with one
// argument, a file or a folder, asks with the system's dialog; any other with a small form.

#include "usdcc/core/export.h"

#include "usdcc/usd/renderer_hints.h"

#include <pxr/imaging/hd/command.h>

#include <QDialog>
#include <QString>

#include <functional>
#include <map>
#include <optional>

class QPushButton;

namespace usdcc::usd {

// Where a file to write is offered first.
struct RendererCommandContext {
    PXR_NS::TfToken renderer;  // the folder used last is kept for it
    QString fileName;          // without an extension: the stage's name
    QString folder;            // while no folder was used yet; empty: the user's home
};

// The arguments the user gives `command`, by name. Nothing if they cancel. One without
// arguments asks nothing.
USDCC_USD_UI_API std::optional<PXR_NS::HdCommandArgs> askRendererCommandArgs(const RendererCommand& command,
                                                                             const RendererCommandContext& context, QWidget* parent);

// Picks the file or folder of `argument`, starting at `start`, a path; empty if the user
// cancels. The system's dialog, which asks before a file is replaced.
using RendererPathPicker =
    std::function<QString(QWidget* parent, const QString& title, const RendererCommandArgument& argument, const QString& start)>;
// Another one in its place, for tests; an empty one puts the system's back.
USDCC_USD_UI_API void setRendererPathPicker(RendererPathPicker picker);

// The form: a row for each argument, and a button that runs the command once every required
// one has a value.
class USDCC_USD_UI_API RendererCommandDialog : public QDialog {
    Q_OBJECT

public:
    RendererCommandDialog(const RendererCommand& command, const RendererCommandContext& context, QWidget* parent = nullptr);
    PXR_NS::HdCommandArgs args() const { return m_args; }

private:
    void set(const RendererCommandArgument& argument, const core::SettingValue& value);
    void updateRun();
    QWidget* makeEditor(const RendererCommandArgument& argument);

    RendererCommand m_command;
    RendererCommandContext m_context;
    PXR_NS::HdCommandArgs m_args;
    QPushButton* m_run = nullptr;
};

}  // namespace usdcc::usd
