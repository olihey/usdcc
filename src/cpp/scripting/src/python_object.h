#pragma once

// Private to usdcc_scripting_app: a Python object held by C++ that may outlive
// a single Python call (a registered panel class, a panel's Python instance).
#include <pybind11/pybind11.h>

#include "usdcc/core/log.h"

#include <utility>

namespace usdcc::scripting {

// Releases its object with the GIL held, whichever thread or call drops the
// last reference. If Python is already finalized (the app's panel registry
// outlives the interpreter), the reference is abandoned instead, since there
// is nothing left to release it to.
//
// pybind11's types are hidden (its namespace has visibility("hidden")), and GCC warns about a
// struct more visible than its field (-Wattributes). PythonObject stays visible all the same:
// the panel, tool and render panel classes usdcc_scripting_app exports hold one, and hiding it
// moves the warning to each of them, Qt classes that mustn't be hidden. It never crosses into
// another module's pybind11, so the warning is silenced here only.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wattributes"
#endif
struct PythonObject {
    pybind11::object object;

    explicit PythonObject(pybind11::object o) : object(std::move(o)) {}
    ~PythonObject() {
        if (Py_IsInitialized()) {
            pybind11::gil_scoped_acquire gil;
            object = pybind11::object();
        } else {
            object.release();
        }
    }
    PythonObject(const PythonObject&) = delete;
    PythonObject& operator=(const PythonObject&) = delete;
};
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

// What a call into Python threw, logged: for `catch (std::exception& error)` around one. Needs
// the GIL.
//
// A Python exception (py::error_already_set) is logged like any uncaught one (usdcc.log's
// excepthook: python.exception, with the traceback). Anything else is pybind11's own, most
// often py::cast_error: the Python code returned without raising, but not what C++ asked for
// (an `applies` callback that returns a str where a bool is needed). That one is not an
// error_already_set, so a handler that only catches error_already_set lets it through, into
// Qt's event loop, which ends the app. Catch std::exception.
inline void logPythonError(std::exception& error) {
    auto* raised = dynamic_cast<pybind11::error_already_set*>(&error);
    if (!raised) {
        USDCC_LOG_ERROR("python.exception", "Python code returned something unusable: {}", error.what());
        return;
    }
    try {
        // An exception raised before any code ran (a SyntaxError) has no traceback, and
        // pybind11 refuses to pass a null handle.
        const auto orNone = [](const pybind11::object& object) -> pybind11::object { return object ? object : pybind11::none(); };
        pybind11::module_::import("sys").attr("excepthook")(orNone(raised->type()), orNone(raised->value()), orNone(raised->trace()));
    } catch (std::exception& hookError) {
        USDCC_LOG_ERROR("python.exception", "{} (and the excepthook failed: {})", error.what(), hookError.what());
    }
}

}  // namespace usdcc::scripting
