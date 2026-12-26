// What Python sees of the app itself (docs/in-progress/MCP.md §4): pictures of the window, its
// panels and viewports, the main menu's entries, an open dialog and the log. Reads only. For
// usdcc.app and usdcc.log, which wrap these, and through them usdcc.mcp's tools.

// pybind11 (and with it Python.h) first: Python.h must precede the standard headers.
#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

#include "usdcc/scripting/app_module.h"

#include "usdcc/core/log.h"
#include "usdcc/ui/main_window.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/viewport_view_panel.h"
#include "usdcc/usd/window_preview.h"

#include <DockManager.h>
#include <DockWidget.h>

#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QImage>
#include <QMenu>
#include <QMenuBar>
#include <QWidget>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

namespace usdcc::scripting {

// Called by _usdcc_app's module (app_module.cpp).
void bindLook(pybind11::module_& m);

namespace {
namespace py = pybind11;
using usdcc::usd::ViewportViewPanel;

usdcc::ui::MainWindow& mainWindow() {
    const AppContext* context = currentAppContext();
    if (!context || !context->mainWindow) throw std::runtime_error("the usdcc app has no main window here");
    return *context->mainWindow;
}

// `image` as a PNG, scaled down to `maxSide` on its longer side (0: as it is); None for none.
py::object png(QImage image, int maxSide) {
    if (image.isNull()) return py::none();
    if (maxSide > 0 && std::max(image.width(), image.height()) > maxSide) {
        image = image.scaled(maxSide, maxSide, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    if (!image.save(&buffer, "PNG")) throw std::runtime_error("the picture couldn't be made a PNG");
    return py::bytes(bytes.constData(), static_cast<py::size_t>(bytes.size()));
}

// The panel with this object name, else the first with this title: one on screen before others.
ads::CDockWidget* panelNamed(const QString& name) {
    ads::CDockWidget* titled = nullptr;
    for (ads::CDockWidget* panel : mainWindow().dockManager()->dockWidgetsMap()) {
        if (panel->objectName() == name) return panel;
        if (panel->windowTitle() == name && (!titled || (panel->isVisible() && !titled->isVisible()))) titled = panel;
    }
    if (!titled) throw py::value_error("no panel '" + name.toStdString() + "'");
    return titled;
}

QImage panelPicture(ads::CDockWidget* panel) {
    // Hidden, it has no layout to draw.
    if (!panel->isVisible()) return {};
    if (const auto* viewport = qobject_cast<ViewportViewPanel*>(panel)) return viewport->hydraWindow()->grabFrame();
    return usdcc::usd::captureWindowPreview(panel);
}

QString withoutMnemonic(QString text) { return text.remove(QLatin1Char('&')); }

void addMenuActions(const QList<QAction*>& actions, const QString& path, py::list& entries) {
    for (const QAction* action : actions) {
        if (action->isSeparator() || !action->isVisible()) continue;
        const QString text = path + withoutMnemonic(action->text());
        if (const QMenu* menu = action->menu()) {
            addMenuActions(menu->actions(), text + QLatin1Char('/'), entries);
            continue;
        }
        py::dict entry;
        entry["path"] = text.toStdString();
        entry["enabled"] = action->isEnabled();
        entry["checked"] = action->isCheckable() ? py::object(py::bool_(action->isChecked())) : py::object(py::none());
        entry["shortcut"] = action->shortcut().toString().toStdString();
        entries.append(entry);
    }
}

double secondsOf(std::chrono::system_clock::time_point time) {
    return std::chrono::duration<double>(time.time_since_epoch()).count();
}
}  // namespace

void bindLook(py::module_& m) {
    m.def(
        "window_picture", [](int maxSide) { return png(usdcc::usd::captureWindowPreview(&mainWindow()), maxSide); },
        py::arg("max_side"));
    m.def(
        "viewport_picture",
        [](int id, int maxSide) {
            const ViewportViewPanel* viewport = ViewportViewPanel::withId(id);
            if (!viewport) throw py::value_error("viewport " + std::to_string(id) + " has been closed");
            return png(viewport->hydraWindow()->grabFrame(), maxSide);
        },
        py::arg("id"), py::arg("max_side"));
    m.def(
        "panel_picture",
        [](const std::string& name, int maxSide) { return png(panelPicture(panelNamed(QString::fromStdString(name))), maxSide); },
        py::arg("name"), py::arg("max_side"));
    // Every open panel, as (object name, title, whether it is on screen).
    m.def("panels", []() {
        std::vector<std::tuple<std::string, std::string, bool>> panels;
        for (const ads::CDockWidget* panel : mainWindow().dockManager()->dockWidgetsMap()) {
            if (panel->isClosed()) continue;
            panels.emplace_back(panel->objectName().toStdString(), panel->windowTitle().toStdString(), panel->isVisible());
        }
        return panels;
    });
    m.def("menu_actions", []() {
        py::list entries;
        addMenuActions(mainWindow().mainMenuBar()->actions(), QString(), entries);
        return entries;
    });
    m.def("open_dialog", []() -> py::object {
        const QWidget* dialog = QApplication::activeModalWidget();
        return dialog ? py::object(py::str(dialog->windowTitle().toStdString())) : py::none();
    });
    // The log's records after number `after`, from `level` up: the last `limit` of them, and
    // whether there were more before those.
    m.def(
        "log_records",
        [](std::uint64_t after, const std::string& level, std::size_t limit) {
            usdcc::core::LogLevel from{};
            if (!usdcc::core::parseLogLevel(level, &from)) {
                throw py::value_error("a level is trace, debug, info, warning, error or fatal, not '" + level + "'");
            }
            std::vector<usdcc::core::LogRecord> records = usdcc::core::LogHub::instance().snapshot();
            std::erase_if(records, [&](const usdcc::core::LogRecord& record) { return record.sequence <= after || record.level < from; });
            const std::size_t skipped = records.size() > limit ? records.size() - limit : 0;
            py::list result;
            for (std::size_t i = skipped; i < records.size(); ++i) {
                const usdcc::core::LogRecord& record = records[i];
                py::dict entry;
                entry["sequence"] = record.sequence;
                entry["time"] = secondsOf(record.time);
                entry["level"] = std::string(usdcc::core::logLevelName(record.level));
                entry["source"] = record.source;
                entry["category"] = record.category;
                entry["message"] = record.message;
                entry["details"] = record.details;
                entry["repeated"] = record.repeatCount;
                result.append(entry);
            }
            return py::make_tuple(result, skipped > 0);
        },
        py::arg("after"), py::arg("level"), py::arg("limit"));
}

}  // namespace usdcc::scripting
