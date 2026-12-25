// usdcc.assets' native part (docs/in-progress/REMOTE_ASSETS.md §10): the resolver context, and
// listing and looking up files on servers.
#include "usdcc/usd/python/bind_usd.h"

#include <pybind11/stl.h>

#include "usdcc/assets/context.h"
#include "usdcc/assets/lookup.h"
#include "usdcc/assets/server_calls.h"
#include "usdcc/assets/versioning.h"
#include "usdcc/usd/asset_servers.h"

#include <pxr/external/boost/python/class.hpp>
#include <pxr/external/boost/python/list.hpp>
#include <pxr/external/boost/python/operators.hpp>
#include <pxr/external/boost/python/scope.hpp>
#include <pxr/usd/ar/pyResolverContext.h>

#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace py = pybind11;
namespace bp = PXR_NS::pxr_boost::python;

namespace usdcc::usd::python {

namespace {

using assets::Context;

// The Python type of a Context is OpenUSD's kind, not pybind11's: Usd.Stage.Open() and
// Ar.ResolverContext() take it as they take any resolver's own.
void wrapContext() {
    static bool wrapped = false;  // under the GIL
    if (wrapped) return;
    py::module_::import("pxr.Ar");
    py::module_ module = py::module_::import("usdcc.assets");
    const bp::scope scope(bp::object(bp::handle<>(bp::borrowed(module.ptr()))));
    bp::class_<Context>("Context", bp::no_init)
        .add_property("environment", +[](const Context& self) { return self.environment(); })
        .def("names", +[](const Context& self, const std::string& scheme) {
                bp::list names;
                for (const std::string& name : self.names(scheme)) names.append(name);
                return names; })
        .def("__repr__", +[](const Context& self) { return "<usdcc.assets.Context '" + self.environment() + "'>"; })
        .def("__hash__", +[](const Context& self) { return hash_value(self); })
        .def("__eq__", +[](const Context& self, const Context& other) { return self == other; })
        .def("__ne__", +[](const Context& self, const Context& other) { return !(self == other); });
    PXR_NS::ArWrapResolverContextForPython<Context>();
    wrapped = true;
}

// The context of `environment`; empty: the one a stage opens in when none is asked for.
// Without the GIL: the configuration may come from a server.
Context contextOf(const std::string& environment) {
    const std::string chosen = environment.empty() ? defaultAssetEnvironment() : environment;
    const assets::Config config = *assets::defaultConfig();
    if (!environment.empty() && !config.environments.count(environment)) {
        throw py::value_error("there's no environment '" + environment + "'");
    }
    return Context(config, chosen);
}

py::tuple entryTuple(const assets::Entry& entry, const std::string& origin) {
    return py::make_tuple(entry.name, entry.isFolder, entry.size, entry.modified, entry.etag, origin);
}

// A versioning written in Python (usdcc.assets.register_versioning()): `parse(path)` gives
// (base, pin), `with_pin(path, pin)` the path, `revisions(path, server)` the revisions newest
// first, each with id, labels, time, by and note (a dict or an object). One that has
// `labels(server)` gives the labels its server has for revisions, each with name, description,
// unique, needs, color and retired. Called on any thread: each call takes the GIL. A call that
// raises is an error for that call, logged by the caller.
class PythonVersioning : public assets::Versioning {
public:
    explicit PythonVersioning(py::object object) : m_object(std::move(object)) {}
    PythonVersioning(const PythonVersioning&) = delete;
    PythonVersioning& operator=(const PythonVersioning&) = delete;
    ~PythonVersioning() override {
        // The last owner may be a worker that asked for revisions, without the GIL.
        if (!Py_IsInitialized()) {
            (void)m_object.release();  // Python is gone: nothing to give back
            return;
        }
        const py::gil_scoped_acquire gil;
        m_object = py::object();
    }

    assets::Pin parse(const std::string& assetPath) const override {
        const py::gil_scoped_acquire gil;
        try {
            const auto [base, pin] = m_object.attr("parse")(assetPath).cast<std::pair<std::string, std::string>>();
            return {base, pin};
        } catch (const std::exception&) {
            return {assetPath, {}};  // a pin it can't read: none
        }
    }

    std::string withPin(const std::string& assetPath, const std::string& pin) const override {
        const py::gil_scoped_acquire gil;
        try {
            return m_object.attr("with_pin")(assetPath, pin).cast<std::string>();
        } catch (const std::exception&) {
            return assetPath;
        }
    }

    assets::Revisions revisions(const assets::Endpoint& endpoint, const std::string& path, assets::Cancel&) override {
        const py::gil_scoped_acquire gil;
        try {
            std::vector<assets::Revision> made;
            for (const py::handle item : m_object.attr("revisions")(path, endpoint.url)) {
                made.push_back(revisionOf(item));
            }
            return assets::Revisions::success(std::move(made));
        } catch (const std::exception& error) {
            return assets::Revisions::failure(assets::Status::Error, error.what());
        }
    }

    assets::LabelKinds labels(const assets::Endpoint& endpoint, assets::Cancel& cancel) override {
        const py::gil_scoped_acquire gil;
        if (!py::hasattr(m_object, "labels")) return assets::Versioning::labels(endpoint, cancel);
        try {
            std::vector<assets::LabelKind> made;
            for (const py::handle item : m_object.attr("labels")(endpoint.url)) {
                assets::LabelKind kind;
                kind.name = py::str(field(item, "name")).cast<std::string>();
                if (const py::object value = field(item, "description"); !value.is_none()) kind.description = value.cast<std::string>();
                if (const py::object value = field(item, "unique"); !value.is_none()) kind.unique = value.cast<bool>();
                const py::object needs = field(item, "needs");
                kind.needs = needs.is_none() ? std::string("labels") : needs.cast<std::string>();
                if (const py::object value = field(item, "color"); !value.is_none()) kind.color = value.cast<std::string>();
                if (const py::object value = field(item, "retired"); !value.is_none()) kind.retired = value.cast<bool>();
                made.push_back(std::move(kind));
            }
            return assets::LabelKinds::success(std::move(made));
        } catch (const std::exception& error) {
            return assets::LabelKinds::failure(assets::Status::Error, error.what());
        }
    }

private:
    // A field of a dict or an attribute of an object; none when it has neither.
    static py::object field(py::handle item, const char* name) {
        if (py::isinstance<py::dict>(item)) {
            const py::dict dict = py::reinterpret_borrow<py::dict>(item);
            return dict.contains(name) ? py::reinterpret_borrow<py::object>(dict[name]) : py::none();
        }
        return py::getattr(item, name, py::none());
    }

    static assets::Revision revisionOf(py::handle item) {
        assets::Revision revision;
        revision.id = py::str(field(item, "id")).cast<std::string>();
        const py::object labels = field(item, "labels");
        if (!labels.is_none()) revision.labels = labels.cast<std::vector<std::string>>();
        const py::object time = field(item, "time");
        if (!time.is_none()) revision.time = time.cast<double>();
        const py::object by = field(item, "by");
        if (!by.is_none()) revision.by = by.cast<std::string>();
        const py::object note = field(item, "note");
        if (!note.is_none()) revision.note = note.cast<std::string>();
        return revision;
    }

    py::object m_object;
};

// The schemes Python gave a versioning, taken out before Python ends.
std::set<std::string>& scriptedVersionings() {
    static std::set<std::string> schemes;
    return schemes;
}

py::tuple revisionTuple(const assets::Revision& revision) {
    return py::make_tuple(revision.id, revision.labels, revision.time, revision.by, revision.note);
}

}  // namespace

void removeScriptedVersionings() {
    for (const std::string& scheme : scriptedVersionings()) assets::registerVersioning(scheme, nullptr);
    scriptedVersionings().clear();
}

void bindAssets(py::module_& m) {
    m.def("asset_environments", &assetEnvironments, py::call_guard<py::gil_scoped_release>());
    m.def(
        "asset_default_environment", []() { return defaultAssetEnvironment(); }, py::call_guard<py::gil_scoped_release>());
    m.def(
        "asset_context",
        [](const std::string& environment) {
            Context context;
            {
                const py::gil_scoped_release release;
                context = contextOf(environment);
            }
            wrapContext();
            const bp::object wrapped(context);
            return py::reinterpret_borrow<py::object>(wrapped.ptr());
        },
        py::arg("environment"));
    // ("", entries), or (status, message).
    m.def(
        "asset_list",
        [](const std::string& uri, const std::string& environment) -> py::tuple {
            assets::Result<std::vector<assets::ListedEntry>> listed;
            {
                const py::gil_scoped_release release;
                const Context context = contextOf(environment);
                // A process that resolved nothing yet hasn't loaded the protocols' plugins.
                assets::loadProtocolPlugins();
                listed = assets::listUri(uri, context);
            }
            if (!listed.ok()) return py::make_tuple(assets::statusName(listed.status), listed.message);
            py::list entries;
            for (const assets::ListedEntry& each : listed.value) entries.append(entryTuple(each.entry, each.origin));
            return py::make_tuple("", entries);
        },
        py::arg("uri"), py::arg("environment"));
    // ("", entry), or (status, message).
    m.def(
        "asset_stat",
        [](const std::string& uri, const std::string& environment) -> py::tuple {
            assets::Found found;
            {
                const py::gil_scoped_release release;
                const Context context = contextOf(environment);
                assets::loadProtocolPlugins();
                found = assets::findUri(uri, context);
            }
            if (found.status != assets::Status::Ok) return py::make_tuple(assets::statusName(found.status), found.message);
            return py::make_tuple("", entryTuple(found.entry, found.endpoint.id));
        },
        py::arg("uri"), py::arg("environment"));

    // A server's own operations, what the user may do, and forgetting what servers answered
    // (docs/done/ASSET_PATH_ACTIONS.md §6, §7). Each waits without the GIL; no token comes back.
    // ("", answer's JSON), or (status, message).
    m.def(
        "asset_call",
        [](const std::string& uri, const std::string& environment, const std::string& operation,
           const std::string& json) -> py::tuple {
            assets::Result<std::string> answer;
            {
                const py::gil_scoped_release release;
                const Context context = contextOf(environment);
                assets::loadProtocolPlugins();
                assets::Cancel cancel;
                answer = assets::callUri(uri, context, operation, json, cancel);
            }
            if (!answer.ok()) return py::make_tuple(assets::statusName(answer.status), answer.message);
            return py::make_tuple("", answer.value);
        },
        py::arg("uri"), py::arg("environment"), py::arg("operation"), py::arg("json"));
    m.def(
        "asset_operations",
        [](const std::string& uri) {
            const py::gil_scoped_release release;
            assets::loadProtocolPlugins();
            return assets::operationsOf(uri);
        },
        py::arg("uri"));
    // ("", [rights]), or (status, message): "not supported" for a server that doesn't say.
    m.def(
        "asset_rights",
        [](const std::string& uri, const std::string& environment, const std::string& origin) -> py::tuple {
            assets::Result<std::set<std::string>> rights;
            {
                const py::gil_scoped_release release;
                const Context context = contextOf(environment);
                assets::loadProtocolPlugins();
                assets::Endpoint endpoint;
                if (!assets::rightsEndpoint(uri, context, origin, &endpoint)) {
                    rights = assets::Result<std::set<std::string>>::failure(assets::Status::Error,
                                                                            "it isn't a server's path");
                } else {
                    assets::Cancel cancel;
                    rights = assets::askRights(endpoint, cancel);
                }
            }
            if (!rights.ok()) return py::make_tuple(assets::statusName(rights.status), rights.message);
            return py::make_tuple("", std::vector<std::string>(rights.value.begin(), rights.value.end()));
        },
        py::arg("uri"), py::arg("environment"), py::arg("origin"));
    m.def(
        "asset_forget",
        [](const std::vector<std::string>& uris, const std::string& environment) {
            const py::gil_scoped_release release;
            assets::forgetUris(uris, contextOf(environment));
        },
        py::arg("uris"), py::arg("environment"));

    // Revisions (docs/done/ASSET_PATH_ACTIONS.md §4); usdcc/assets.py wraps these. None takes the
    // scheme's versioning away.
    m.def(
        "asset_versioning_register",
        [](const std::string& scheme, py::object versioning) {
            if (versioning.is_none()) {
                scriptedVersionings().erase(scheme);
                const py::gil_scoped_release release;
                assets::registerVersioning(scheme, nullptr);
                return;
            }
            auto made = std::make_shared<PythonVersioning>(std::move(versioning));
            scriptedVersionings().insert(scheme);
            const py::gil_scoped_release release;
            assets::registerVersioning(scheme, std::move(made));
        },
        py::arg("scheme"), py::arg("versioning"));
    // (base, pin), or None when the path's scheme has no versioning (a relative path never has).
    m.def(
        "asset_versioning_parse",
        [](const std::string& path) -> py::object {
            std::shared_ptr<assets::Versioning> versioning;
            assets::Pin pin;
            {
                const py::gil_scoped_release release;
                assets::loadProtocolPlugins();
                versioning = assets::versioningOf(path);
                if (versioning) pin = versioning->parse(path);
            }
            if (!versioning) return py::none();
            return py::make_tuple(pin.base, pin.pin);
        },
        py::arg("path"));
    m.def(
        "asset_versioning_with_pin",
        [](const std::string& path, const std::string& pin) -> py::object {
            std::shared_ptr<assets::Versioning> versioning;
            std::string made;
            {
                const py::gil_scoped_release release;
                assets::loadProtocolPlugins();
                versioning = assets::versioningOf(path);
                if (versioning) made = versioning->withPin(path, pin);
            }
            if (!versioning) return py::none();
            return py::str(made);
        },
        py::arg("path"), py::arg("pin"));
    // ("", [(id, labels, time, by, note)]) newest first, or (status, message).
    m.def(
        "asset_revisions",
        [](const std::string& uri, const std::string& environment, const std::string& origin) -> py::tuple {
            assets::Revisions revisions;
            {
                const py::gil_scoped_release release;
                const Context context = contextOf(environment);
                assets::loadProtocolPlugins();
                assets::Cancel cancel;
                revisions = assets::askRevisions(uri, context, origin, cancel);
            }
            if (!revisions.ok()) return py::make_tuple(assets::statusName(revisions.status), revisions.message);
            py::list list;
            for (const assets::Revision& revision : revisions.value) list.append(revisionTuple(revision));
            return py::make_tuple("", list);
        },
        py::arg("uri"), py::arg("environment"), py::arg("origin"));
    // ("", [(name, description, unique, needs, color, retired)]) in the server's order, or
    // (status, message): "not supported" for a protocol without a list of labels.
    m.def(
        "asset_labels",
        [](const std::string& uri, const std::string& environment, const std::string& origin) -> py::tuple {
            assets::LabelKinds labels;
            {
                const py::gil_scoped_release release;
                const Context context = contextOf(environment);
                assets::loadProtocolPlugins();
                assets::Cancel cancel;
                labels = assets::askLabels(uri, context, origin, cancel);
            }
            if (!labels.ok()) return py::make_tuple(assets::statusName(labels.status), labels.message);
            py::list list;
            for (const assets::LabelKind& kind : labels.value) {
                list.append(py::make_tuple(kind.name, kind.description, kind.unique, kind.needs, kind.color, kind.retired));
            }
            return py::make_tuple("", list);
        },
        py::arg("uri"), py::arg("environment"), py::arg("origin"));
    m.def(
        "asset_parse_file_pin",
        [](const std::string& path) {
            const assets::Pin pin = assets::parseFilePin(path);
            return py::make_tuple(pin.base, pin.pin);
        },
        py::arg("path"));
    m.def("asset_with_file_pin", &assets::withFilePin, py::arg("path"), py::arg("pin"));
    py::module_::import("atexit").attr("register")(py::cpp_function([]() { removeScriptedVersionings(); }));
}

}  // namespace usdcc::usd::python
