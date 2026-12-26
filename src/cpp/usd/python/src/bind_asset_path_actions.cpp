// usdcc.assets' asset path commands (docs/done/ASSET_PATH_ACTIONS.md §5): add_path_action() and the
// context a command gets. The registry is usdcc_usd's (asset_path_actions.h), so a plain Python
// sees the same commands as the app; usdcc/assets.py is the API, this its native part.
#include "usdcc/usd/python/bind_usd.h"

#include <pybind11/stl.h>

#include "usdcc/assets/context.h"
#include "usdcc/usd/asset_path_actions.h"
#include "usdcc/usd/server_actions.h"

#include <pxr/base/tf/pyUtils.h>
#include <pxr/external/boost/python/extract.hpp>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/stage.h>

#include <map>
#include <memory>
#include <stdexcept>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace py = pybind11;

namespace usdcc::usd::python {

namespace {

// A Python callable the registry holds. Let go of with the GIL, or not at all once Python has
// ended (the registry outlives it in a plain Python).
struct Held {
    py::object object;
    explicit Held(py::object o) : object(std::move(o)) {}
    ~Held() {
        if (Py_IsInitialized()) {
            const py::gil_scoped_acquire gil;
            object = py::object();
        } else {
            object.release();
        }
    }
    Held(const Held&) = delete;
    Held& operator=(const Held&) = delete;
};

// The commands Python added, by id: taken out before Python ends.
std::set<std::string>& scripted() {
    static std::set<std::string> ids;
    return ids;
}

// What a command gets: the context, and the step its rewrites are named after by default (the
// command's label, its last part, without "...").
struct PathContext {
    AssetPathContext context;
    std::string step;
};

const char* placeName(AssetPathContext::Place place) {
    switch (place) {
        case AssetPathContext::Place::AssetField: return "asset_field";
        case AssetPathContext::Place::Layer: return "layer";
        case AssetPathContext::Place::Dependency: return "dependency";
        case AssetPathContext::Place::Arc: return "arc";
        case AssetPathContext::Place::Picker: return "picker";
        case AssetPathContext::Place::Text: return "text";
    }
    return "";
}

const char* kindName(AssetPathSite::Kind kind) {
    switch (kind) {
        case AssetPathSite::Kind::Sublayer: return "sublayer";
        case AssetPathSite::Kind::Reference: return "reference";
        case AssetPathSite::Kind::Payload: return "payload";
        case AssetPathSite::Kind::Value: return "value";
    }
    return "";
}

// The step's name: the label's last part, without "...".
std::string stepOf(const std::string& label) {
    std::string step = label.substr(label.rfind('/') + 1);
    if (step.size() >= 3 && step.compare(step.size() - 3, 3, "...") == 0) step.resize(step.size() - 3);
    return step;
}

PXR_NS::UsdStageRefPtr stageOf(const py::object& pythonStage) {
    const PXR_NS::pxr_boost::python::extract<PXR_NS::UsdStagePtr> extracted(pythonStage.ptr());
    if (!extracted.check()) throw py::type_error("it isn't a Usd.Stage");
    const PXR_NS::UsdStagePtr stage = extracted();
    if (!stage) throw py::value_error("the stage is closed");
    return PXR_NS::UsdStageRefPtr(stage);
}

py::tuple rewriteResult(const AssetPathRewrite& result) {
    py::list refused;
    for (const auto& [site, why] : result.refused) {
        refused.append(py::make_tuple(kindName(site.kind), site.layer, site.path.GetString(), site.assetPath, why));
    }
    return py::make_tuple(result.changed, refused);
}

// usdcc.assets.AskingServer, which ctx.can() raises while the server hasn't said.
PyObject*& askingServerType() {
    static PyObject* type = nullptr;
    return type;
}

// A Python exception as the C++ one the registry expects: AskingServer as itself (the command
// greyed until the server says), anything else with its message.
[[noreturn]] void rethrow(py::error_already_set& error) {
    if (askingServerType() && error.matches(askingServerType())) throw AskingServer();
    throw std::runtime_error(error.what());
}

// Calls `callable` with the context and makes a C++ value of its answer, both under the GIL. A
// Python exception becomes a C++ one with its message, which the registry turns into the menu's
// toast (run) or leaves the command out for (applies, disabled).
template <typename Convert>
auto call(const Held& callable, const AssetPathContext& context, const std::string& label, Convert convert) {
    const py::gil_scoped_acquire gil;
    try {
        return convert(callable.object(PathContext{context, stepOf(label)}));
    } catch (py::error_already_set& error) {
        rethrow(error);
    }
}

// The same for several: `callable` gets a list of contexts.
void callMany(const Held& callable, const std::vector<AssetPathContext>& contexts, const std::string& label) {
    const py::gil_scoped_acquire gil;
    try {
        py::list list;
        for (const AssetPathContext& context : contexts) list.append(PathContext{context, stepOf(label)});
        callable.object(list);
    } catch (py::error_already_set& error) {
        rethrow(error);
    }
}

// The server commands Python added, by id.
std::set<std::string>& scriptedServerActions() {
    static std::set<std::string> ids;
    return ids;
}

// A server command's callable with the context, under the GIL, its exception a C++ one.
template <typename Convert>
auto callServer(const Held& callable, const ServerActionContext& context, Convert convert) {
    const py::gil_scoped_acquire gil;
    try {
        return convert(callable.object(context));
    } catch (py::error_already_set& error) {
        throw std::runtime_error(error.what());
    }
}

std::vector<AssetPathContext> contextsOf(const std::vector<PathContext>& contexts) {
    std::vector<AssetPathContext> out;
    for (const PathContext& context : contexts) out.push_back(context.context);
    return out;
}

}  // namespace

void bindAssetPathActions(py::module_& m) {
    askingServerType() = py::register_exception<AskingServer>(m, "AskingServer").ptr();
    py::class_<PathContext>(m, "AssetPathContext")
        .def_property_readonly("place", [](const PathContext& self) { return placeName(self.context.place); })
        .def_property_readonly("asset_path", [](const PathContext& self) { return self.context.assetPath; })
        // "found", "missing", "resolving" (a server hasn't answered) or "unknown".
        .def_property_readonly("state",
                               [](const PathContext& self) {
                                   switch (self.context.state) {
                                       case AssetPathContext::State::Found: return "found";
                                       case AssetPathContext::State::Missing: return "missing";
                                       case AssetPathContext::State::Resolving: return "resolving";
                                       case AssetPathContext::State::Unknown: break;
                                   }
                                   return "unknown";
                               })
        .def_property_readonly("resolved_path", [](const PathContext& self) { return self.context.resolvedPath; })
        .def_property_readonly("scheme", [](const PathContext& self) { return self.context.scheme; })
        .def_property_readonly("origin", [](const PathContext& self) { return self.context.origin; })
        .def_property_readonly("environment", [](const PathContext& self) { return self.context.environment; })
        .def_property_readonly("name", [](const PathContext& self) { return self.context.name(); })
        // OpenUSD's own Usd.Stage, or None in the Open dialog.
        .def_property_readonly("stage",
                               [](const PathContext& self) -> py::object {
                                   if (!self.context.stage) return py::none();
                                   py::module_::import("pxr.Usd");
                                   return py::reinterpret_borrow<py::object>(PXR_NS::TfPyObject(self.context.stage).ptr());
                               })
        // (kind, layer identifier, spec path, the path as written there) for each place it's written.
        .def_property_readonly("sites",
                               [](const PathContext& self) {
                                   py::list sites;
                                   for (const AssetPathSite& site : self.context.sites) {
                                       sites.append(py::make_tuple(kindName(site.kind), site.layer, site.path.GetString(),
                                                                   site.assetPath));
                                   }
                                   return sites;
                               })
        .def("why_not_rewritable", [](const PathContext& self) { return self.context.whyNotRewritable(); })
        // Never waits: AskingServer while the server hasn't said
        // (docs/done/ASSET_PATH_ACTIONS.md §6.2).
        .def(
            "can", [](const PathContext& self, const std::string& right) { return self.context.can(right); },
            py::arg("right"))
        .def("forget", [](const PathContext& self) { self.context.forget(); })
        // Under the GIL throughout: `rewrite` is Python, and the undo step's notices may call
        // into Python too.
        .def(
            "replace_path",
            [](const PathContext& self, const std::string& newPath, const std::optional<std::string>& step) {
                return rewriteResult(self.context.replacePath(step.value_or(self.step), newPath));
            },
            py::arg("new_path"), py::arg("step") = py::none())
        // `rewrite` is asked for each spelling first, so that one raising changes nothing.
        .def(
            "rewrite",
            [](const PathContext& self, py::function rewrite, const std::optional<std::string>& step) {
                std::map<std::string, std::string> rewritten;
                for (const AssetPathSite& site : self.context.sites) {
                    if (!rewritten.count(site.assetPath)) rewritten[site.assetPath] = rewrite(site.assetPath).cast<std::string>();
                }
                return rewriteResult(self.context.rewrite(step.value_or(self.step), [&rewritten](const std::string& path) {
                    const auto found = rewritten.find(path);
                    return found == rewritten.end() ? path : found->second;
                }));
            },
            py::arg("rewrite"), py::arg("step") = py::none());

    m.def(
        "asset_path_action_add",
        [](const std::string& id, const std::string& label, const std::vector<std::string>& schemes, py::object run,
           py::object applies, py::object disabled, const std::string& confirm, py::object runMany) {
            AssetPathAction action;
            action.id = id;
            action.label = label;
            action.schemes = schemes;
            action.confirm = confirm;
            auto heldRun = std::make_shared<Held>(std::move(run));
            action.run = [heldRun, label](const AssetPathContext& context) {
                call(*heldRun, context, label, [](const py::object&) { return true; });
            };
            if (!runMany.is_none()) {
                auto held = std::make_shared<Held>(std::move(runMany));
                action.runMany = [held, label](const std::vector<AssetPathContext>& contexts) {
                    callMany(*held, contexts, label);
                };
            }
            if (!applies.is_none()) {
                auto held = std::make_shared<Held>(std::move(applies));
                action.applies = [held, label](const AssetPathContext& context) {
                    return call(*held, context, label, [](const py::object& answer) { return bool(py::bool_(answer)); });
                };
            }
            if (!disabled.is_none()) {
                auto held = std::make_shared<Held>(std::move(disabled));
                action.disabled = [held, label](const AssetPathContext& context) {
                    return call(*held, context, label, [](const py::object& answer) -> std::optional<std::string> {
                        if (answer.is_none()) return std::nullopt;
                        return py::str(answer).cast<std::string>();
                    });
                };
            }
            // Thrown as a ValueError: no id, no label.
            if (!AssetPathActions::instance().add(std::move(action))) {
                throw py::value_error("an asset path command has an id, a label and something to run");
            }
            scripted().insert(id);
        },
        py::arg("id"), py::arg("label"), py::arg("schemes"), py::arg("run"), py::arg("applies"), py::arg("disabled"),
        py::arg("confirm"), py::arg("run_many") = py::none());
    m.def(
        "asset_path_action_remove",
        [](const std::string& id) {
            scripted().erase(id);
            return AssetPathActions::instance().remove(id);
        },
        py::arg("id"));
    // The plugins' commands: (id, label, schemes, confirm). The app's own are its menus' (Qt).
    m.def("asset_path_actions", []() {
        py::list actions;
        for (const AssetPathAction& action : AssetPathActions::instance().actions()) {
            actions.append(py::make_tuple(action.id, action.label, action.schemes, action.confirm));
        }
        return actions;
    });
    // What a menu for `context` would show: (id, label, why it's greyed or None). The callbacks
    // take the GIL themselves; not released here, as a menu's question is quick (§7).
    m.def(
        "asset_path_actions_applicable",
        [](const PathContext& context) {
            py::list entries;
            for (const ApplicableAssetPathAction& entry : AssetPathActions::instance().applicable(context.context)) {
                entries.append(py::make_tuple(entry.id, entry.label, entry.disabled));
            }
            return entries;
        },
        py::arg("context"));
    // The same for several contexts (several rows): those every one of them has.
    m.def(
        "asset_path_actions_applicable_many",
        [](const std::vector<PathContext>& contexts) {
            py::list entries;
            for (const ApplicableAssetPathAction& entry : AssetPathActions::instance().applicable(contextsOf(contexts))) {
                entries.append(py::make_tuple(entry.id, entry.label, entry.disabled));
            }
            return entries;
        },
        py::arg("contexts"));
    // Runs it on several: its run_many once, else run on each, stopping at the first error.
    m.def(
        "asset_path_action_run_many",
        [](const std::string& id, const std::vector<PathContext>& contexts) {
            return runAssetPathAction(id, contextsOf(contexts));
        },
        py::arg("id"), py::arg("contexts"));
    // Runs the command `id` as a menu does, without asking its question: the error, or None.
    m.def(
        "asset_path_action_run",
        [](const std::string& id, const PathContext& context) { return runAssetPathAction(id, context.context); },
        py::arg("id"), py::arg("context"));

    // The contexts of a script's own: a path alone, or an asset attribute's value.
    m.def(
        "asset_path_context_for_path",
        [](const std::string& path) { return PathContext{pickedPathContext(path), {}}; }, py::arg("path"));
    m.def(
        "asset_path_context_for_attribute",
        [](py::object pythonStage, const std::string& path, std::optional<double> time) {
            const PXR_NS::UsdStageRefPtr stage = stageOf(pythonStage);
            if (!PXR_NS::SdfPath::IsValidPathString(path)) throw py::value_error("it isn't a path: " + path);
            const PXR_NS::UsdAttribute attribute = stage->GetAttributeAtPath(PXR_NS::SdfPath(path));
            if (!attribute) throw py::value_error("there's no attribute at " + path);
            const PXR_NS::UsdTimeCode at = time ? PXR_NS::UsdTimeCode(*time) : PXR_NS::UsdTimeCode::Default();
            return PathContext{attributePathContext(attribute, at), {}};
        },
        py::arg("stage"), py::arg("path"), py::arg("time") = py::none());
    // Server commands (docs/done/ASSET_PATH_ACTIONS.md §5.5): a server as a command sees it, never
    // a secret (a credential is an id), and the context of the environment menu or a server's row.
    py::class_<usdcc::assets::Endpoint>(m, "AssetServer")
        .def_readonly("id", &usdcc::assets::Endpoint::id)
        .def_readonly("scheme", &usdcc::assets::Endpoint::scheme)
        .def_readonly("url", &usdcc::assets::Endpoint::url)
        .def_readonly("mirrors", &usdcc::assets::Endpoint::mirrors)
        .def_readonly("credential", &usdcc::assets::Endpoint::credential)
        .def_readonly("read_only", &usdcc::assets::Endpoint::readOnly)
        .def_readonly("optional", &usdcc::assets::Endpoint::optional)
        .def_readonly("options", &usdcc::assets::Endpoint::options)
        .def("__repr__", [](const usdcc::assets::Endpoint& self) {
            return "<AssetServer " + self.id + " " + self.scheme + " " + self.url + ">";
        });
    py::class_<ServerActionContext>(m, "AssetServerContext")
        // "environment" (the status bar's menu) or "server" (a row of the Asset Servers editor).
        .def_property_readonly("place",
                               [](const ServerActionContext& self) {
                                   return self.place == ServerActionContext::Place::Server ? "server" : "environment";
                               })
        .def_readonly("environment", &ServerActionContext::environment)
        .def_readonly("servers", &ServerActionContext::endpoints)
        .def(
            "server",
            [](const ServerActionContext& self, const std::string& id) -> std::optional<usdcc::assets::Endpoint> {
                const usdcc::assets::Endpoint* found = self.endpoint(id);
                if (!found) return std::nullopt;
                return *found;
            },
            py::arg("id"))
        .def("servers_of", &ServerActionContext::endpointsOf, py::arg("scheme"));
    m.def(
        "server_action_add",
        [](const std::string& id, const std::string& label, const std::vector<std::string>& schemes, py::object run,
           py::object applies) {
            ServerAction action;
            action.id = id;
            action.label = label;
            action.schemes = schemes;
            auto heldRun = std::make_shared<Held>(std::move(run));
            action.run = [heldRun](const ServerActionContext& context) {
                callServer(*heldRun, context, [](const py::object&) { return true; });
            };
            if (!applies.is_none()) {
                auto held = std::make_shared<Held>(std::move(applies));
                action.applies = [held](const ServerActionContext& context) {
                    return callServer(*held, context, [](const py::object& answer) { return bool(py::bool_(answer)); });
                };
            }
            if (!ServerActions::instance().add(std::move(action))) {
                throw py::value_error("a server command has an id, a label and something to run");
            }
            scriptedServerActions().insert(id);
        },
        py::arg("id"), py::arg("label"), py::arg("schemes"), py::arg("run"), py::arg("applies"));
    m.def(
        "server_action_remove",
        [](const std::string& id) {
            scriptedServerActions().erase(id);
            return ServerActions::instance().remove(id);
        },
        py::arg("id"));
    m.def("server_actions", []() {
        py::list actions;
        for (const ServerAction& action : ServerActions::instance().actions()) {
            actions.append(py::make_tuple(action.id, action.label, action.schemes));
        }
        return actions;
    });
    m.def(
        "server_actions_applicable",
        [](const ServerActionContext& context) {
            py::list entries;
            for (const ServerAction* action : ServerActions::instance().applicable(context)) {
                entries.append(py::make_tuple(action->id, action->label));
            }
            return entries;
        },
        py::arg("context"));
    m.def(
        "server_action_run",
        [](const std::string& id, const ServerActionContext& context) { return runServerAction(id, context); },
        py::arg("id"), py::arg("context"));
    // The context of an environment (none: the default one), as the status bar's menu has it, or
    // of one server, as its row in the editor has it; from the configuration in use.
    m.def(
        "server_context_for_environment",
        [](const std::optional<std::string>& environment) {
            const std::shared_ptr<const usdcc::assets::Config> config = usdcc::assets::defaultConfig();
            if (!config) return ServerActionContext{};
            const std::string name = environment.value_or(config->chosenEnvironment());
            if (!config->environments.count(name)) throw py::value_error("there's no asset environment " + name);
            return environmentServerContext(*config, name);
        },
        py::arg("environment") = py::none());
    m.def(
        "server_context_for_server",
        [](const std::string& id) {
            const std::shared_ptr<const usdcc::assets::Config> config = usdcc::assets::defaultConfig();
            if (!config || !config->endpoints.count(id)) throw py::value_error("there's no asset server " + id);
            return serverRowContext(config->endpoints.at(id));
        },
        py::arg("id"));
    // Taken out before Python ends: their callables are Python's.
    py::module_::import("atexit").attr("register")(py::cpp_function([]() { removeScriptedAssetPathActions(); }));
}

void removeScriptedAssetPathActions() {
    for (const std::string& id : scripted()) AssetPathActions::instance().remove(id);
    scripted().clear();
    for (const std::string& id : scriptedServerActions()) ServerActions::instance().remove(id);
    scriptedServerActions().clear();
}

}  // namespace usdcc::usd::python
