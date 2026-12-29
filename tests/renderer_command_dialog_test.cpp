// What is asked before a render delegate's command runs (docs/done/RENDERER_HINTS.md §2.1):
// nothing, one file in the system's dialog, for which a stand-in answers, or a form.
#include "test_harness.h"
#include "test_settings.h"

#include "../src/cpp/usd/src/renderer_command_dialog.h"

#include <QDir>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTemporaryDir>

#include <optional>
#include <string>

using usdcc::core::SettingType;
using usdcc::usd::askRendererCommandArgs;
using usdcc::usd::RendererCommand;
using usdcc::usd::RendererCommandArgument;
using usdcc::usd::RendererCommandContext;
using usdcc::usd::RendererCommandDialog;
using usdcc::usd::RendererPathKind;

namespace {
RendererCommandArgument fileArgument() {
    RendererCommandArgument file;
    file.key = PXR_NS::TfToken("file");
    file.label = "File";
    file.type = SettingType::String;
    file.defaultValue = PXR_NS::VtValue(std::string());
    file.path = RendererPathKind::SaveFile;
    file.filters = {"SVG Files (*.svg)"};
    file.required = true;
    return file;
}

RendererCommandArgument sizeArgument() {
    RendererCommandArgument size;
    size.key = PXR_NS::TfToken("size");
    size.label = "Size";
    size.type = SettingType::Int;
    size.defaultValue = PXR_NS::VtValue(2);
    return size;
}

// Answers for the system's dialog, and keeps where it would have started.
struct Picker {
    QString answer, start, title;
    int asked = 0;
    Picker() {
        usdcc::usd::setRendererPathPicker([this](QWidget*, const QString& t, const RendererCommandArgument&, const QString& s) {
            ++asked;
            title = t;
            start = s;
            return answer;
        });
    }
    ~Picker() { usdcc::usd::setRendererPathPicker({}); }
};

const PXR_NS::TfToken kRenderer("HdTestPlugin");
}  // namespace

USDCC_TEST(renderer_command_asks_for_a_file) {
    TestSettings testSettings;
    Picker picker;
    QTemporaryDir stageFolder, other;
    const RendererCommandContext context{kRenderer, "shot", stageFolder.path()};
    RendererCommand command{PXR_NS::TfToken("writeSvg"), "Write SVG", "", {}};
    std::optional<PXR_NS::HdCommandArgs> args = askRendererCommandArgs(command, context, nullptr);
    CHECK(args && args->empty() && picker.asked == 0, "without arguments it asks nothing");

    command.args = {fileArgument()};
    CHECK(!askRendererCommandArgs(command, context, nullptr) && picker.asked == 1, "nothing if the user cancels");
    CHECK(picker.start == QDir(stageFolder.path()).filePath("shot.svg") && picker.title == "Write SVG",
          "the stage's name beside the stage, with the filter's extension: %s", qPrintable(picker.start));

    picker.answer = QDir(other.path()).filePath("lines.svg");
    args = askRendererCommandArgs(command, context, nullptr);
    CHECK(args && args->size() == 1 && (*args)["file"] == PXR_NS::VtValue(picker.answer.toStdString()), "the file, as the delegate's type");
    askRendererCommandArgs(command, context, nullptr);
    CHECK(picker.start == QDir(other.path()).filePath("shot.svg"), "the folder used last the next time: %s", qPrintable(picker.start));
}

USDCC_TEST(renderer_command_form) {
    TestSettings testSettings;
    Picker picker;
    QTemporaryDir folder;
    const RendererCommand command{PXR_NS::TfToken("writeSvg"), "Write SVG", "Writes it.", {fileArgument(), sizeArgument()}};
    RendererCommandDialog dialog(command, {kRenderer, "shot", folder.path()});
    auto* file = dialog.findChild<QLineEdit*>("commandArg_file");
    auto* browse = dialog.findChild<QPushButton*>("commandArg_file_browse");
    auto* size = dialog.findChild<QSpinBox*>("commandArg_size");
    CHECK(file && browse && size && size->value() == 2, "a row for each, at its default");
    if (!file || !browse || !size) return;
    QPushButton* run = nullptr;
    for (QPushButton* button : dialog.findChildren<QPushButton*>()) {
        if (button->text() == "Run") run = button;
    }
    CHECK(run && !run->isEnabled(), "it can't run without the file");
    if (!run) return;
    picker.answer = QDir(folder.path()).filePath("a.svg");
    browse->click();
    CHECK(picker.title == "File" && file->text() == picker.answer && run->isEnabled(), "it can with one");
    size->setValue(5);
    PXR_NS::HdCommandArgs args = dialog.args();
    CHECK(args["file"] == PXR_NS::VtValue(picker.answer.toStdString()) && args["size"] == PXR_NS::VtValue(5), "both values");
}
